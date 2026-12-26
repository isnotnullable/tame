/* Restarts and updates at a time of day. An admin who is playing is asked in
 * chat first. All of it happens in steps from schedule_tick, and what takes a
 * while has a thread or a process of its own. */
#define WIN32_LEAN_AND_MEAN
#ifndef _CRT_SECURE_NO_WARNINGS
#  define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "launcher.h"

enum { NAMES_LIMIT = 8, PASSES = 3, DEAF_LIMIT = 3, STEAM_MINUTES = 180, STOP_MINUTES = 5, LATE_MINUTES = 60, REPLY_CAP = 8192 };

typedef enum Step {
    STEP_NONE,
    STEP_CHECK,         /* asking Steam whether there is an update */
    STEP_PLAYERS,       /* asking the servers who is playing */
    STEP_TELL,          /* saying something in chat, with g_next after it */
    STEP_ANSWER,        /* waiting for an admin */
    STEP_LATER,         /* until it is time to ask again */
    STEP_COUNTDOWN,     /* players have been warned */
    STEP_STOP, STEP_BACKUPS, STEP_UPDATE, STEP_START
} Step;

/* What one server is asked over RCON. The thread only reads and writes these. */
typedef struct Ask {
    int  wanted, good, port;
    char password[PASSWORD_CAP];
    char first[32];             /* asked before the command, unless empty */
    char command[400];
    char before[REPLY_CAP], reply[REPLY_CAP];
} Ask;

static Schedule      g_set;
static Step          g_step, g_next;
static long          g_minute = 60000;          /* milliseconds, and fewer in the tests */
static long long     g_before = -1, g_last_day = -1;
static ULONGLONG     g_until, g_poll_at;
static int           g_told_last_minute, g_players, g_pass, g_deaf;
static int           g_asked[SERVER_LIMIT];     /* by slot: it was told to stop */
static int           g_admins[SERVER_LIMIT];    /* by slot: how many admins are playing */
static char          g_admin[SERVER_LIMIT][NAMES_LIMIT][NAME_CAP];
static char          g_status[400], g_problem[400], g_old_build[24];

static Ask          *g_ask;                     /* one for each slot, once there is something to ask */
static volatile LONG g_round;                   /* 1: under way, 2: done */
static HANDLE        g_round_thread, g_steam;
static ULONGLONG     g_steam_since;

/* ---- settings -------------------------------------------------------- */

Schedule *schedule_settings(void) { return &g_set; }

static int within(int v, int low, int high) { return v < low ? low : v > high ? high : v; }

void schedule_tidy(void) {
    g_set.hour = within(g_set.hour, 0, 23);
    g_set.minute = within(g_set.minute, 0, 59);
    g_set.what = within(g_set.what, 0, SCHEDULE_RESTART);
    g_set.warn_minutes = within(g_set.warn_minutes, 0, 60);
    g_set.answer_minutes = within(g_set.answer_minutes, 1, 60);
    g_set.again_minutes = within(g_set.again_minutes, 5, 12 * 60);
}

void schedule_init(void) {
    memset(&g_set, 0, sizeof g_set);
    g_set.hour = 5;
    g_set.ask = 1;
    g_set.warn_minutes = 5;
    g_set.answer_minutes = 5;
    g_set.again_minutes = 30;
    g_step = STEP_NONE;
    g_before = g_last_day = -1;
    g_status[0] = g_problem[0] = 0;
}

void schedule_take(const char *key, const char *value) {
    if (!strcmp(key, "schedule_on"))           g_set.on = atoi(value) != 0;
    else if (!strcmp(key, "schedule_hour"))    g_set.hour = atoi(value);
    else if (!strcmp(key, "schedule_minute"))  g_set.minute = atoi(value);
    else if (!strcmp(key, "schedule_what"))    g_set.what = atoi(value);
    else if (!strcmp(key, "schedule_warn"))    g_set.warn_minutes = atoi(value);
    else if (!strcmp(key, "schedule_ask"))     g_set.ask = atoi(value) != 0;
    else if (!strcmp(key, "schedule_answer"))  g_set.answer_minutes = atoi(value);
    else if (!strcmp(key, "schedule_silent_go")) g_set.silent_go = atoi(value) != 0;
    else if (!strcmp(key, "schedule_again"))   g_set.again_minutes = atoi(value);
    else if (!strcmp(key, "schedule_admins"))  snprintf(g_set.admins, sizeof g_set.admins, "%s", value);
}

void schedule_save(void *file) {
    FILE *f = (FILE *)file;
    schedule_tidy();
    fprintf(f, "schedule_on=%d\r\nschedule_hour=%d\r\nschedule_minute=%d\r\nschedule_what=%d\r\n", g_set.on != 0, g_set.hour, g_set.minute, g_set.what);
    fprintf(f, "schedule_warn=%d\r\nschedule_ask=%d\r\nschedule_answer=%d\r\n", g_set.warn_minutes, g_set.ask != 0, g_set.answer_minutes);
    fprintf(f, "schedule_silent_go=%d\r\nschedule_again=%d\r\nschedule_admins=%s\r\n", g_set.silent_go != 0, g_set.again_minutes, g_set.admins);
}

void schedule_speed(long minute) { g_minute = minute; }

/* ---- telling --------------------------------------------------------- */

static ULONGLONG in_minutes(int n) { return GetTickCount64() + (ULONGLONG)n * (ULONGLONG)g_minute; }

/* For the window, and for the logs of the servers. */
static void note(LogKind kind, const char *format, ...) {
    char line[440];
    va_list list;
    int i;
    va_start(list, format);
    vsnprintf(g_status, sizeof g_status, format, list);
    va_end(list);
    snprintf(line, sizeof line, "Schedule: %s", g_status);
    for (i = 0; i < core_count(); i++) {
        const Server *s = core_server(i);
        if (s->state == SERVER_RUNNING || g_asked[s->slot]) console_say(s, line, kind);
    }
}

static void finish(const char *text, int is_problem) {
    char when[40], line[400];
    SYSTEMTIME t;
    GetLocalTime(&t);
    snprintf(line, sizeof line, "%s", text);
    note(is_problem ? LOG_ERROR : LOG_OURS, "%s", line);
    snprintf(when, sizeof when, "%04d-%02d-%02d %02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    snprintf(g_status, sizeof g_status, "Last time, %s: %s", when, line);
    if (is_problem) snprintf(g_problem, sizeof g_problem, "Scheduled restart: %s", line);
    g_step = STEP_NONE;
}

/* ---- asking the servers ---------------------------------------------- */

static DWORD WINAPI ask_all(LPVOID unused) {
    char error[256];
    int i;
    (void)unused;
    for (i = 0; i < SERVER_LIMIT; i++) {
        Ask *a = &g_ask[i];
        Rcon r;
        if (!a->wanted) continue;
        r = rcon_open(a->port, a->password, error, sizeof error);
        if (!r) continue;
        a->good = (!a->first[0] || rcon_ask(r, a->first, a->before, sizeof a->before)) && rcon_ask(r, a->command, a->reply, sizeof a->reply);
        rcon_close(r);
    }
    InterlockedExchange(&g_round, 2);
    return 0;
}

/* Send this to every running server, or to those where an admin plays. */
static void ask_begin(const char *first, const char *command, int only_admins) {
    int i;
    for (i = 0; i < SERVER_LIMIT; i++) g_ask[i].wanted = g_ask[i].good = 0;
    for (i = 0; i < core_count(); i++) {
        const Server *s = core_server(i);
        Ask *a = &g_ask[s->slot];
        if (s->state != SERVER_RUNNING || (only_admins && !g_admins[s->slot])) continue;
        a->wanted = 1;
        a->port = s->started_rcon_port;
        a->reply[0] = 0;
        if (first) a->before[0] = 0;
        snprintf(a->password, sizeof a->password, "%s", core_password(s));
        snprintf(a->first, sizeof a->first, "%s", first ? first : "");
        snprintf(a->command, sizeof a->command, "%s", command);
    }
    g_round = 1;
    g_round_thread = CreateThread(NULL, 0, ask_all, NULL, 0, NULL);
    if (!g_round_thread) g_round = 2;
}

/* True once, when every answer is there. */
static int ask_done(void) {
    int i;
    if (g_round != 2) return 0;
    if (g_round_thread) {
        WaitForSingleObject(g_round_thread, INFINITE);
        CloseHandle(g_round_thread);
        g_round_thread = NULL;
    }
    for (i = 0; i < SERVER_LIMIT; i++) SecureZeroMemory(g_ask[i].password, sizeof g_ask[i].password);
    g_round = 0;
    return 1;
}

static void tell(const char *text, int only_admins, Step next) {
    char command[400];
    snprintf(command, sizeof command, "ServerChat %s", text);
    g_step = STEP_TELL;
    g_next = next;
    ask_begin(only_admins ? "GetChat" : NULL, command, only_admins);
}

/* ---- who is playing -------------------------------------------------- */

static void trim(char *text) {
    size_t n = strspn(text, " \t\r\n");
    memmove(text, text + n, strlen(text + n) + 1);
    n = strlen(text);
    while (n && strchr(" \t\r\n", text[n - 1])) text[--n] = 0;
}

/* Take the next line off `*text`, or the next part before a comma. */
static int next_part(const char **text, char end, char *out, size_t cap) {
    size_t n = 0;
    if (!**text) return 0;
    while (**text && **text != end) {
        if (n + 1 < cap) out[n++] = **text;
        (*text)++;
    }
    if (**text) (*text)++;
    out[n] = 0;
    trim(out);
    return 1;
}

/* The game's own list of admins, by their account numbers. */
static int in_admin_file(const Server *s, const char *id) {
    wchar_t path[PATH_CAP];
    char line[200];
    FILE *f;
    int found = 0;
    core_saved_dir(s, path);
    path_join(path, path, L"\\AllowedCheaterAccountIDs.txt");
    f = _wfopen(path, L"rb");
    if (!f) return 0;
    while (!found && fgets(line, sizeof line, f)) {
        trim(line);
        if (*line) found = !_stricmp(line, id);
    }
    fclose(f);
    return found;
}

static int is_admin(const Server *s, const char *name, const char *id) {
    const char *list = g_set.admins;
    char one[128];
    while (next_part(&list, ',', one, sizeof one)) if (*one && (!_stricmp(one, name) || !_stricmp(one, id))) return 1;
    return *id && in_admin_file(s, id);
}

/* Lines such as "0. Bob, 0002a1b2c3". Returns how many. */
static int read_players(const Server *s, const char *text) {
    char line[256];
    int n = 0;
    g_admins[s->slot] = 0;
    while (next_part(&text, '\n', line, sizeof line)) {
        char *name = strstr(line, ". "), *id = strrchr(line, ',');
        if (!name || strspn(line, "0123456789") != (size_t)(name - line) || name == line) continue;
        name += 2;
        if (id > name) *id++ = 0; else id = line + strlen(line);
        trim(name);
        trim(id);
        n++;
        if (is_admin(s, name, id) && g_admins[s->slot] < NAMES_LIMIT) snprintf(g_admin[s->slot][g_admins[s->slot]++], NAME_CAP, "%s", name);
    }
    return n;
}

/* ---- the answer ------------------------------------------------------ */

typedef enum Answer { ANSWER_NONE, ANSWER_YES, ANSWER_NO, ANSWER_LATER } Answer;

static Answer answer_in(const char *said) {
    static const struct { const char *word; Answer means; } WORDS[] = {
        { "yes", ANSWER_YES }, { "y", ANSWER_YES }, { "yeah", ANSWER_YES }, { "yep", ANSWER_YES }, { "ok", ANSWER_YES }, { "okay", ANSWER_YES }, { "sure", ANSWER_YES },
        { "no", ANSWER_NO }, { "n", ANSWER_NO }, { "nope", ANSWER_NO }, { "nah", ANSWER_NO },
        { "later", ANSWER_LATER }, { "wait", ANSWER_LATER }
    };
    size_t n, i;
    said += strspn(said, " \t");
    for (n = 0; (said[n] >= 'a' && said[n] <= 'z') || (said[n] >= 'A' && said[n] <= 'Z'); n++) {}
    for (i = 0; i < sizeof WORDS / sizeof WORDS[0]; i++) if (strlen(WORDS[i].word) == n && !_strnicmp(said, WORDS[i].word, n)) return WORDS[i].means;
    return ANSWER_NONE;
}

/* What this line of chat says when `name` said it, or NULL. It is either
 * "Bob: yes" or, with the name of Bob's survivor, "Bob (Rob): yes". */
static const char *said_by(const char *line, const char *name) {
    const size_t n = strlen(name);
    const char *said;
    if (!n || strncmp(line, name, n)) return NULL;
    if (line[n] == ':') return line + n + 1;
    if (strncmp(line + n, " (", 2)) return NULL;
    said = strstr(line + n, "): ");
    return said ? said + 3 : NULL;
}

/* A no counts for more than a yes. */
static Answer find_answer(char *who, size_t cap) {
    Answer best = ANSWER_NONE;
    char line[600];
    int i, k;
    for (i = 0; i < core_count(); i++) {
        const int slot = core_server(i)->slot;
        const Ask *a = &g_ask[slot];
        const char *text = a->reply;
        const size_t old = strlen(a->before);
        if (!a->wanted || !a->good) continue;
        if (old && !strncmp(text, a->before, old)) text += old;     /* it was there before the question */
        while (next_part(&text, '\n', line, sizeof line)) {
            for (k = 0; k < g_admins[slot]; k++) {
                const char *said = said_by(line, g_admin[slot][k]);
                const Answer now = said ? answer_in(said) : ANSWER_NONE;
                if (now == ANSWER_NONE || best == ANSWER_NO || (best != ANSWER_NONE && now == ANSWER_YES)) continue;
                best = now;
                snprintf(who, cap, "%s", g_admin[slot][k]);
            }
        }
    }
    return best;
}

/* ---- Steam ----------------------------------------------------------- */

static int steam_begin(const wchar_t *arguments, int from_new) {
    static wchar_t line[PATH_CAP * 2 + 256];
    wchar_t exe[PATH_CAP], dir[PATH_CAP], server[PATH_CAP], log[PATH_CAP];
    SECURITY_ATTRIBUTES pass_on;
    PROCESS_INFORMATION made;
    STARTUPINFOW start;
    HANDLE out, in;
    BOOL good;

    core_root_file(dir, L"steamcmd");
    core_root_file(exe, L"steamcmd\\steamcmd.exe");
    core_root_file(server, L"server");
    core_root_file(log, L"update-log.txt");
    if (!path_exists(exe)) return 0;
    memset(&pass_on, 0, sizeof pass_on);
    pass_on.nLength = sizeof pass_on;
    pass_on.bInheritHandle = TRUE;
    out = CreateFileW(log, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &pass_on, from_new ? CREATE_ALWAYS : OPEN_ALWAYS, 0, NULL);
    if (out == INVALID_HANDLE_VALUE) return 0;
    in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &pass_on, OPEN_EXISTING, 0, NULL);
    _snwprintf(line, sizeof line / sizeof line[0], L"\"%ls\" +force_install_dir \"%ls\" +login anonymous %ls +quit", exe, server, arguments);
    memset(&start, 0, sizeof start);
    start.cb = sizeof start;
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdInput = in;
    start.hStdOutput = start.hStdError = out;
    good = CreateProcessW(exe, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, dir, &start, &made);
    CloseHandle(out);
    if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
    if (!good) return 0;
    CloseHandle(made.hThread);
    g_steam = made.hProcess;
    g_steam_since = GetTickCount64();
    return 1;
}

/* 1: it has ended, 0: not yet, -1: it took far too long and was ended. */
static int steam_done(void) {
    int late = 0;
    if (WaitForSingleObject(g_steam, 0) != WAIT_OBJECT_0) {
        if (GetTickCount64() - g_steam_since < (ULONGLONG)STEAM_MINUTES * (ULONGLONG)g_minute) return 0;
        TerminateProcess(g_steam, 1);
        WaitForSingleObject(g_steam, 5000);
        late = 1;
    }
    CloseHandle(g_steam);
    g_steam = NULL;
    return late ? -1 : 1;
}

/* A text file in this program's folder, to be freed, or NULL. */
static char *read_file(const wchar_t *name) {
    wchar_t path[PATH_CAP];
    char *text = NULL;
    FILE *f;
    long n;
    core_root_file(path, name);
    f = _wfopen(path, L"rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n >= 0 && n < 64 * 1024 * 1024) text = (char *)calloc(1, (size_t)n + 1);
    if (text && fread(text, 1, (size_t)n, f) != (size_t)n) { free(text); text = NULL; }
    fclose(f);
    return text;
}

/* The number in  "buildid"  "12345"  after all of these words, in order. */
static int find_build(const wchar_t *file, const char *const *words, char *out, size_t cap) {
    char *text = read_file(file);
    const char *p = text;
    size_t n;
    out[0] = 0;
    for (; p && *words; words++) {
        p = strstr(p, *words);
        if (p) p += strlen(*words);
    }
    if (p) {
        p += strspn(p, " \t\r\n\"");
        n = strspn(p, "0123456789");
        if (n && n < cap) { memcpy(out, p, n); out[n] = 0; }
    }
    free(text);
    return out[0] != 0;
}

static int installed_build(char *out, size_t cap) {
    static const char *const WORDS[] = { "\"buildid\"", NULL };
    return find_build(L"server\\steamapps\\appmanifest_2430930.acf", WORDS, out, cap);
}

static int newest_build(char *out, size_t cap) {
    static const char *const WORDS[] = { "\"branches\"", "\"public\"", "\"buildid\"", NULL };
    return find_build(L"update-log.txt", WORDS, out, cap);
}

static int update_worked(void) {
    char *text = read_file(L"update-log.txt");
    const int good = text && strstr(text, "Success! App '2430930'") != NULL;
    free(text);
    return good;
}

/* ---- the steps ------------------------------------------------------- */

static const wchar_t CHECK_ARGUMENTS[]  = L"+app_info_update 1 +app_info_print 2430930";
static const wchar_t UPDATE_ARGUMENTS[] = L"+app_update 2430930 validate";

static const char *what_for(void) { return g_set.what == SCHEDULE_RESTART ? "to restart" : "to restart for an update"; }

static int count_running(void) {
    int i, n = 0;
    for (i = 0; i < core_count(); i++) n += core_server(i)->state == SERVER_RUNNING;
    return n;
}

static void ask_players(void) {
    note(LOG_OURS, "looking who is playing.");
    g_step = STEP_PLAYERS;
    ask_begin(NULL, "ListPlayers", 0);
}

static void later(const char *why) {
    note(LOG_OURS, "%s Trying again in %d minutes.", why, g_set.again_minutes);
    g_step = STEP_LATER;
    g_until = in_minutes(g_set.again_minutes);
}

static void warn(void) {
    char text[200];
    g_told_last_minute = g_set.warn_minutes <= 1;
    g_until = in_minutes(g_set.warn_minutes);
    if (!g_players || !g_set.warn_minutes) { g_step = STEP_STOP; g_until = in_minutes(STOP_MINUTES); return; }
    snprintf(text, sizeof text, "The server is going %s in %d minute%s. The world is saved first.", what_for(), g_set.warn_minutes, g_set.warn_minutes == 1 ? "" : "s");
    note(LOG_OURS, "told the players that it is in %d minute%s.", g_set.warn_minutes, g_set.warn_minutes == 1 ? "" : "s");
    tell(text, 0, STEP_COUNTDOWN);
}

static void question(void) {
    char text[380], end[120];
    if (g_set.silent_go) snprintf(end, sizeof end, "Without an answer it goes ahead in %d minutes.", g_set.answer_minutes);
    else snprintf(end, sizeof end, "Without an answer I ask again later.");
    snprintf(text, sizeof text, "Admin: the server wants %s. Type yes to allow it, no to skip it today, or later to be asked again in %d minutes. %s",
             what_for(), g_set.again_minutes, end);
    note(LOG_OURS, "an admin is playing. Asked them in chat.");
    g_until = in_minutes(g_set.answer_minutes);
    g_poll_at = 0;
    tell(text, 1, STEP_ANSWER);
}

static void step_players(void) {
    char text[160];
    int i, admins = 0;
    if (!ask_done()) return;
    g_players = 0;
    memset(g_admins, 0, sizeof g_admins);
    for (i = 0; i < core_count(); i++) {
        const Server *s = core_server(i);
        const Ask *a = &g_ask[s->slot];
        if (!a->wanted || s->state != SERVER_RUNNING) continue;
        if (!a->good) {
            snprintf(text, sizeof text, "%s does not take commands from here.", s->name);
            if (++g_deaf >= DEAF_LIMIT) finish(text, 1);
            else later(text);
            return;
        }
        g_players += read_players(s, a->reply);
        admins += g_admins[s->slot];
    }
    if (admins && g_set.ask) question();
    else warn();
}

static void step_answer(void) {
    const ULONGLONG now = GetTickCount64();
    char who[NAME_CAP], text[200];
    if (g_round) {
        Answer answer;
        if (!ask_done()) return;
        answer = find_answer(who, sizeof who);
        if (answer == ANSWER_YES) {
            note(LOG_OURS, "%s said yes.", who);
            warn();
            return;
        }
        if (answer == ANSWER_NO) {
            snprintf(text, sizeof text, "%s said no, so it was skipped.", who);
            finish(text, 0);
            tell("OK, not today.", 1, STEP_NONE);
            return;
        }
        if (answer == ANSWER_LATER) {
            snprintf(text, sizeof text, "%s said later.", who);
            later(text);
            tell("OK, I will ask again.", 1, STEP_LATER);
            return;
        }
        if (now >= g_until) {
            if (!g_set.silent_go) { later("Nobody answered."); return; }
            note(LOG_OURS, "nobody answered, so it goes ahead.");
            warn();
            return;
        }
    }
    if (now < g_poll_at) return;
    g_poll_at = now + (ULONGLONG)g_minute / 12;
    ask_begin(NULL, "GetChat", 1);
}

static void step_countdown(void) {
    const ULONGLONG now = GetTickCount64();
    if (now >= g_until) {
        g_step = STEP_STOP;
        g_until = in_minutes(STOP_MINUTES);
    } else if (!g_told_last_minute && g_until - now <= (ULONGLONG)g_minute) {
        g_told_last_minute = 1;
        tell("The server restarts in 1 minute. The world is saved first.", 0, STEP_COUNTDOWN);
    }
}

/* Every server is saved and stopped. When one cannot save, nothing is updated
 * and those that did stop are started again. */
static void step_stop(void) {
    int i, waiting = 0;
    for (i = 0; i < core_count(); i++) {
        const Server *s = core_server(i);
        if (s->state != SERVER_RUNNING) continue;
        if (g_asked[s->slot] && console_stop_failed(s)) {
            if (!g_problem[0]) snprintf(g_problem, sizeof g_problem, "%s did not save its world, so it was left running and nothing was updated.", s->name);
            continue;
        }
        waiting++;
        if (!g_asked[s->slot] && !g_problem[0] && !console_busy(s)) g_asked[s->slot] = console_stop(s);
        else if (!g_asked[s->slot] && g_problem[0]) waiting--;
    }
    if (waiting && GetTickCount64() >= g_until) {
        if (!g_problem[0]) snprintf(g_problem, sizeof g_problem, "A server did not stop, so nothing was updated.");
        waiting = 0;
    }
    if (!waiting) g_step = STEP_BACKUPS;
}

static void step_backups(void) {
    int i;
    for (i = 0; i < core_count(); i++) if (backup_busy(core_server(i))) return;
    g_step = STEP_START;
    if (g_problem[0] || g_set.what == SCHEDULE_RESTART) return;
    g_pass = 1;
    installed_build(g_old_build, sizeof g_old_build);
    if (steam_begin(UPDATE_ARGUMENTS, 1)) {
        g_step = STEP_UPDATE;
        note(LOG_OURS, "updating the server files.");
    } else {
        snprintf(g_problem, sizeof g_problem, "SteamCMD could not be started, so nothing was updated.");
    }
}

static void step_update(void) {
    const int ended = steam_done();
    if (!ended) return;
    if (ended > 0 && !update_worked() && g_pass < PASSES && steam_begin(UPDATE_ARGUMENTS, 0)) { g_pass++; return; }
    if (!update_worked()) snprintf(g_problem, sizeof g_problem, "Steam did not finish the update. What it said is in update-log.txt.");
    g_step = STEP_START;
}

static void step_start(void) {
    char text[400], build[24];
    int i, n = 0;
    snprintf(text, sizeof text, "%s", g_problem);
    for (i = 0; i < core_count(); i++) {
        Server *s = core_server(i);
        const char *wrong;
        if (!g_asked[s->slot] || s->state == SERVER_RUNNING) continue;
        wrong = core_start(s);
        if (!wrong) { n++; continue; }
        snprintf(text + strlen(text), sizeof text - strlen(text), "%s%s could not be started again: %s", *text ? " " : "", s->name, wrong);
    }
    if (*text) { finish(text, 1); return; }
    if (g_set.what != SCHEDULE_RESTART) {
        installed_build(build, sizeof build);
        if (strcmp(build, g_old_build)) snprintf(text, sizeof text, "Updated from build %s to %s. ", g_old_build[0] ? g_old_build : "unknown", build);
        else snprintf(text, sizeof text, "The server files are up to date. ");
    }
    snprintf(text + strlen(text), sizeof text - strlen(text), "%d server%s restarted.", n, n == 1 ? "" : "s");
    finish(text, 0);
}

static void step_check(void) {
    char have[24], newest[24];
    const int ended = steam_done();
    if (!ended) return;
    if (!newest_build(newest, sizeof newest) || !installed_build(have, sizeof have)) {
        if (ended > 0 && g_pass < PASSES && steam_begin(CHECK_ARGUMENTS, 1)) { g_pass++; return; }
        finish("Steam did not tell whether there is an update. What it said is in update-log.txt.", 1);
    } else if (!strcmp(have, newest)) {
        finish("There was no update.", 0);
    } else {
        note(LOG_OURS, "there is an update, from build %s to %s.", have, newest);
        ask_players();
    }
}

/* A question that did not reach anyone is no question. */
static void step_tell(void) {
    int i, good = 0;
    if (!ask_done()) return;
    g_step = g_next;
    for (i = 0; i < SERVER_LIMIT; i++) good += g_ask[i].wanted && g_ask[i].good;
    if (g_next == STEP_ANSWER && !good) later("The question did not get through.");
}

/* ---- public ---------------------------------------------------------- */

int schedule_active(void)  { return g_step != STEP_NONE; }
int schedule_working(void) { return g_step == STEP_STOP || g_step == STEP_BACKUPS || g_step == STEP_UPDATE; }
const char *schedule_status(void) { return g_status; }

const char *schedule_run(void) {
    wchar_t exe[PATH_CAP];
    if ((g_step != STEP_NONE && g_step != STEP_LATER) || g_round || g_steam) return "It is under way already.";
    if (!g_ask) g_ask = (Ask *)calloc(SERVER_LIMIT, sizeof *g_ask);
    if (!g_ask) return "There is no memory left.";
    schedule_tidy();
    memset(g_asked, 0, sizeof g_asked);
    g_problem[0] = 0;
    g_step = STEP_NONE;
    g_deaf = 0;
    if (g_set.what == SCHEDULE_RESTART) {
        if (!count_running()) { finish("No server was running, so there was nothing to restart.", 0); return NULL; }
    } else {
        core_root_file(exe, L"steamcmd\\steamcmd.exe");
        if (!path_exists(exe)) { finish("SteamCMD is missing. Use Update server once, which downloads it.", 0); return "SteamCMD is missing. Use Update server once, which downloads it."; }
    }
    if (g_set.what == SCHEDULE_IF_NEW) {
        g_pass = 1;
        if (!steam_begin(CHECK_ARGUMENTS, 1)) { finish("SteamCMD could not be started.", 0); return "SteamCMD could not be started."; }
        g_step = STEP_CHECK;
        note(LOG_OURS, "asking Steam whether there is an update.");
    } else {
        ask_players();
    }
    return NULL;
}

void schedule_cancel(void) {
    if (g_step == STEP_NONE || schedule_working()) return;
    if (g_steam) { TerminateProcess(g_steam, 1); CloseHandle(g_steam); g_steam = NULL; }
    if (g_step == STEP_COUNTDOWN && !g_round) {
        finish("Cancelled.", 0);
        tell("The restart is off.", 0, STEP_NONE);
        return;
    }
    finish("Cancelled.", 0);
}

/* Minutes of local time. The time of day has to pass while this program is
 * open, or it was asleep for less than an hour. */
int schedule_due(const Schedule *set, long long before, long long now) {
    long long due = now - now % (24 * 60) + set->hour * 60 + set->minute;
    if (due > now) due -= 24 * 60;
    return due > before && now - due <= LATE_MINUTES;
}

static void look_at_clock(void) {
    ULARGE_INTEGER wide;
    SYSTEMTIME local;
    FILETIME file;
    long long now, day;
    GetLocalTime(&local);
    if (!SystemTimeToFileTime(&local, &file)) return;
    wide.LowPart = file.dwLowDateTime;
    wide.HighPart = file.dwHighDateTime;
    now = (long long)(wide.QuadPart / 600000000u);
    if (g_before < 0) g_before = now;
    if (now == g_before) return;
    /* Once a day, even when the clock is put back. */
    day = (now - g_set.hour * 60 - g_set.minute) / (24 * 60);       /* the one it was last due on */
    if (g_set.on && schedule_due(&g_set, g_before, now) && day != g_last_day) {
        g_last_day = day;
        schedule_run();
    }
    g_before = now;
}

const char *schedule_tick(void) {
    static char say[400];
    look_at_clock();
    if (g_step == STEP_NONE || g_step == STEP_LATER) ask_done();    /* the last word, or a cancelled question */
    switch (g_step) {
    case STEP_CHECK:     step_check(); break;
    case STEP_PLAYERS:   step_players(); break;
    case STEP_TELL:      step_tell(); break;
    case STEP_ANSWER:    step_answer(); break;
    case STEP_LATER:     if (!g_round && GetTickCount64() >= g_until) ask_players(); break;
    case STEP_COUNTDOWN: step_countdown(); break;
    case STEP_STOP:      step_stop(); break;
    case STEP_BACKUPS:   step_backups(); break;
    case STEP_UPDATE:    step_update(); break;
    case STEP_START:     step_start(); break;
    default: break;
    }
    if (g_step != STEP_NONE || !g_problem[0]) return NULL;
    snprintf(say, sizeof say, "%s", g_problem);
    g_problem[0] = 0;
    return say;
}

void schedule_leave(void) {
    if (g_round_thread) WaitForSingleObject(g_round_thread, 65000);
    if (g_round_thread) CloseHandle(g_round_thread);
    if (g_steam) CloseHandle(g_steam);      /* an update goes on by itself */
    g_round_thread = g_steam = NULL;
    g_round = 0;
    g_step = STEP_NONE;
    free(g_ask);
    g_ask = NULL;
}
