/* A server's log, its own window, and what is sent to it. */
#define WIN32_LEAN_AND_MEAN
#ifndef _CRT_SECURE_NO_WARNINGS
#  define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>
#include <psapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "launcher.h"

enum { LINE_LIMIT = 1000, TEXT_CAP = 1024, READ_MAX = 256 * 1024, HIDDEN_LIMIT = 16 };
enum { PAST_LIMIT = 1200, PAST_HALF = PAST_LIMIT / 2, PAST_STEPS = 64, COPY_MAX = 32 * 1024 * 1024 };

/* A line's key is its place in the file times this, which leaves room between
 * two lines for some of ours. */
enum { KEYS_PER_BYTE = 256 };

/* One job at a time. The thread fills in the reply, and `state` last. */
enum { JOB_NONE, JOB_WORKING, JOB_DONE };
typedef struct Job {
    volatile LONG state;
    HANDLE thread;
    int    stop;                    /* save, and then stop the server */
    int    port;
    char   password[PASSWORD_CAP];
    char   command[256];
    char   reply[4096];
    char   error[256];              /* empty when it worked */
} Job;

typedef struct Con {
    LogLine   lines[LINE_LIMIT];    /* a ring, with the oldest at `first` */
    int       first, count;
    unsigned  version;
    LogLine   past[PAST_LIMIT];     /* an older part of the file, while someone looks at it */
    int       past_count, in_past;
    int       past_first;           /* it begins where the file begins */
    LONGLONG  own_at;               /* where the last lines of ours went */
    int       own_count;
    /* the log file */
    LONGLONG  size;
    DWORD     id_high, id_low;
    LONGLONG  offset;
    int       open_before;
    int       stirred;              /* it has changed since someone asked */
    int       ready;                /* the map has been loaded */
    int       players;              /* below 0: not known */
    float     fps;                  /* the same */
    char      game_version[16];
    int       stage;                /* of the start: 0 booting, 1 loading the map, 2 nearly there */
    char      uptime[32];
    char      memory[64];
    HWND      hidden[HIDDEN_LIMIT]; /* the server's windows that we took away */
    int       hidden_count;
    ULONGLONG next_tick;
    int       stop_failed;
    Job       job;
} Con;

static Con *g_cons[SERVER_LIMIT];   /* by slot, and made when first needed */

static Con *con_of(const Server *s) {
    if (!g_cons[s->slot]) g_cons[s->slot] = (Con *)calloc(1, sizeof(Con));
    if (!g_cons[s->slot]) FatalAppExitW(0, L"There is no memory left.");
    return g_cons[s->slot];
}

/* ---- lines ----------------------------------------------------------- */

static void line_free(LogLine *l) {
    free(l->text);
    free(l->open_text);
    memset(l, 0, sizeof *l);
}

static char *keep(const char *text) {
    const size_t n = strlen(text) + 1;
    char *mine = (char *)malloc(n);
    if (mine) memcpy(mine, text, n);
    return mine;
}

/* The server writes its own command line into the log, passwords and all.
 * True when there was something to hide. */
static int hide_passwords(char *text) {
    char *p = text;
    int hid = 0;
    while ((p = strstr(p, "Password=")) != NULL) {
        char *end;
        p += 9;
        end = p + strcspn(p, "?\" \t");
        if (end != p) hid = 1;
        if (end - p >= 3) {
            memcpy(p, "***", 3);
            memmove(p + 3, end, strlen(end) + 1);
        } else {
            while (p < end) *p++ = '*';
        }
    }
    return hid;
}

/* Colours go by characters, so what is not UTF-8 must not get any further. */
static void only_utf8(char *text) {
    unsigned char *p = (unsigned char *)text;
    while (*p) {
        const int more = *p < 0x80 ? 0 : *p >= 0xC2 && *p < 0xE0 ? 1 : (*p & 0xF0) == 0xE0 ? 2 : *p >= 0xF0 && *p < 0xF5 ? 3 : -1;
        int i;
        for (i = 1; i <= more && (p[i] & 0xC0) == 0x80; i++) {}
        if (more < 0 || i <= more) *p++ = '?';
        else {
            if (*p < 32 || *p == 127) *p = ' ';
            p += more + 1;
        }
    }
}

static int count_cells(const char *text) {
    int n = 0;
    for (; *text; text++) if ((*text & 0xC0) != 0x80) n++;
    return n;
}

static int make_line(LogLine *l, const char *text, LogKind kind, long long key) {
    char hidden[TEXT_CAP + 32];
    memset(l, 0, sizeof *l);
    snprintf(hidden, sizeof hidden, "%s", text);
    if (kind != LOG_OURS && hide_passwords(hidden)) l->open_text = keep(text);
    l->text = keep(hidden);
    if (!l->text) { line_free(l); return 0; }
    l->kind = kind;
    l->key = key;
    l->cells = count_cells(l->text);
    return 1;
}

/* Turn a line of the file into one to show.
 * "[2026.12.25-23.22.45:852][  0]text": the time is UTC. False when there is
 * nothing to show. `con` is where news about the server goes, or NULL. */
static int read_line(Con *con, const char *raw, size_t n, long long at, LogLine *out) {
    char text[TEXT_CAP + 1], shown[TEXT_CAP + 32];
    const char *body = text;
    LogKind kind = LOG_PLAIN;
    SYSTEMTIME utc, local;
    int y, mo, d, h, mi, s, used = 0;

    while (n && (raw[n - 1] == '\r' || raw[n - 1] == ' ')) n--;
    if (n >= 3 && !memcmp(raw, "\xEF\xBB\xBF", 3)) { raw += 3; n -= 3; }
    if (!n) return 0;
    if (n > TEXT_CAP) {
        n = TEXT_CAP;
        while (n && (raw[n] & 0xC0) == 0x80) n--;
    }
    memcpy(text, raw, n);
    text[n] = 0;
    only_utf8(text);

    if (strstr(text, "ServerPerf: ")) {     /* once a minute, for as long as the server runs */
        const char *players = strstr(text, " players="), *fps = strstr(text, " fps=");
        if (con && players) con->players = atoi(players + 9);
        /* The first one also covers the start, and says 0. */
        if (con && fps && !strstr(text, " procCores=-1")) con->fps = (float)atof(fps + 5);
        return 0;
    }
    if (con) {
        const char *version = strstr(text, "ARK Version: ");
        if (version) snprintf(con->game_version, sizeof con->game_version, "%.15s", version + 13);
        if (strstr(text, "Server Initializing") || strstr(text, "Primal Game Data Took")) con->stage = 1;
        if (strstr(text, "has successfully started!")) con->stage = 2;
        if (strstr(text, "Full Startup:")) con->ready = 1;
    }
    if (strstr(text, "Error:")) kind = LOG_ERROR;
    else if (strstr(text, "Warning:")) kind = LOG_WARNING;

    if (sscanf(text, "[%d.%d.%d-%d.%d.%d:%*d][%*d]%n", &y, &mo, &d, &h, &mi, &s, &used) == 6 && used > 0) {
        memset(&utc, 0, sizeof utc);
        utc.wYear = (WORD)y; utc.wMonth = (WORD)mo; utc.wDay = (WORD)d;
        utc.wHour = (WORD)h; utc.wMinute = (WORD)mi; utc.wSecond = (WORD)s;
        body = text + used;
        if (!*body) return 0;
        if (SystemTimeToTzSpecificLocalTime(NULL, &utc, &local)) {
            snprintf(shown, sizeof shown, "%02d:%02d:%02d  %s", local.wHour, local.wMinute, local.wSecond, body);
            body = shown;
        }
    }
    return make_line(out, body, kind, at * KEYS_PER_BYTE);
}

static void push(Con *con, const LogLine *line) {
    if (con->count == LINE_LIMIT) {
        line_free(&con->lines[con->first]);
        con->first = (con->first + 1) % LINE_LIMIT;
        con->count--;
    }
    con->lines[(con->first + con->count++) % LINE_LIMIT] = *line;
    con->version++;
}

/* What the launcher adds has its place between the lines of the file. */
static void push_text(Con *con, const char *text, LogKind kind) {
    while (*text) {
        char one[TEXT_CAP + 1];
        size_t n = strcspn(text, "\r\n");
        LogLine l;
        snprintf(one, sizeof one, "%.*s", (int)(n > TEXT_CAP ? TEXT_CAP : n), text);
        only_utf8(one);
        if (con->own_at != con->offset) { con->own_at = con->offset; con->own_count = 0; }
        if (con->own_count < KEYS_PER_BYTE - 2) con->own_count++;
        if (n && make_line(&l, one, kind, (con->offset - 1) * KEYS_PER_BYTE + con->own_count)) push(con, &l);
        text += n;
        text += strspn(text, "\r\n");
    }
}

static void past_clear(Con *con) {
    int i;
    for (i = 0; i < con->past_count; i++) line_free(&con->past[i]);
    con->past_count = 0;
}

static void clear(Con *con) {
    while (con->count) {
        line_free(&con->lines[con->first]);
        con->first = (con->first + 1) % LINE_LIMIT;
        con->count--;
    }
    past_clear(con);
    con->version++;
}

/* ---- the log file ---------------------------------------------------- */

static HANDLE open_log(const Server *s) {
    wchar_t path[PATH_CAP];
    core_log_file(s, path);
    return CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
}

/* `n` bytes from `at`, or fewer. To be freed, and NULL when there are none. */
static char *read_part(HANDLE f, LONGLONG at, DWORD n, DWORD *got) {
    LARGE_INTEGER to;
    char *data = (char *)malloc((size_t)n + 1);
    to.QuadPart = at;
    *got = 0;
    if (data && SetFilePointerEx(f, to, NULL, FILE_BEGIN) && ReadFile(f, data, n, got, NULL) && *got) { data[*got] = 0; return data; }
    free(data);
    return NULL;
}

/* Take what the server has added to its log. It starts a new file each time. */
static void read_log(Con *con, const Server *s) {
    BY_HANDLE_FILE_INFORMATION info;
    LONGLONG size;
    DWORD got = 0, i, from = 0;
    char *data;
    int skip_first = 0;
    const HANDLE f = open_log(s);

    if (f == INVALID_HANDLE_VALUE) return;
    if (!GetFileInformationByHandle(f, &info)) { CloseHandle(f); return; }
    size = ((LONGLONG)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    con->size = size;
    if (!con->open_before || info.nFileIndexHigh != con->id_high || info.nFileIndexLow != con->id_low || size < con->offset) {
        clear(con);
        con->open_before = 1;
        con->id_high = info.nFileIndexHigh;
        con->id_low = info.nFileIndexLow;
        con->offset = 0;
        con->ready = 0;
        con->players = -1;
        con->fps = -1;
        con->stage = 0;
        con->game_version[0] = 0;
        if (size > READ_MAX) {              /* the end of a long log is enough, and the version at its start */
            char *head = read_part(f, 0, 4096, &got);
            const char *version = head ? strstr(head, "ARK Version: ") : NULL;
            if (version) sscanf(version + 13, "%15[0-9.]", con->game_version);
            free(head);
            con->offset = size - READ_MAX;
            con->ready = 1;
            skip_first = 1;
        }
    }
    if (size <= con->offset) { CloseHandle(f); return; }
    if (size - con->offset > 4 * (LONGLONG)READ_MAX) {  /* a flood: go on with its end */
        con->offset = size - READ_MAX;
        skip_first = 1;
    }
    data = read_part(f, con->offset, size - con->offset > READ_MAX ? READ_MAX : (DWORD)(size - con->offset), &got);
    CloseHandle(f);
    for (i = 0; i < got; i++) {
        LogLine l;
        if (data[i] != '\n') continue;      /* the last line may still be on its way */
        if (!skip_first && read_line(con, data + from, i - from, con->offset + from, &l)) push(con, &l);
        skip_first = 0;
        from = i + 1;
    }
    if (!from && got == READ_MAX) from = got;
    con->offset += from;
    con->stirred = 1;
    free(data);
}

int console_stirred(const Server *s) {
    Con *con = con_of(s);
    const int was = con->stirred;
    con->stirred = 0;
    return was;
}

/* The lines between two places in the file, of which `from` begins a line.
 * Returns how many are in `out`: the last ones, when there are too many. */
static int read_lines(HANDLE f, LONGLONG from, LONGLONG to, LogLine *out, int cap, int keep_last) {
    DWORD got, i, start = 0;
    char *data = to > from ? read_part(f, from, (DWORD)(to - from), &got) : NULL;
    int n = 0;
    if (!data) return 0;
    for (i = 0; i <= got; i++) {
        LogLine l;
        if (i < got ? data[i] != '\n' : start == got) continue;
        if (read_line(NULL, data + start, i - start, from + start, &l)) {
            if (n == cap && !keep_last) { line_free(&l); break; }
            if (n == cap) { line_free(&out[0]); memmove(out, out + 1, (size_t)(cap - 1) * sizeof *out); n--; }
            out[n++] = l;
        }
        start = i + 1;
    }
    free(data);
    return n;
}

/* Show the part of the file around a line, instead of its end. Most of what
 * an idle server writes is not shown, so this may have to look far. */
void console_look_back(const Server *s, long long key) {
    Con *con = con_of(s);
    LONGLONG middle = key >= 0 ? key / KEYS_PER_BYTE : 0, up = middle, down = middle;
    LogLine *part = (LogLine *)calloc(PAST_HALF, sizeof *part);
    const HANDLE f = open_log(s);
    int steps;

    past_clear(con);
    if (!part || f == INVALID_HANDLE_VALUE) { free(part); if (f != INVALID_HANDLE_VALUE) CloseHandle(f); con->version++; return; }
    for (steps = 0; steps < PAST_STEPS && up > 0 && con->past_count < PAST_HALF; steps++) {
        LONGLONG from = up > READ_MAX ? up - READ_MAX : 0;
        const int room = PAST_HALF - con->past_count;
        int n;
        if (from) {                         /* begin at a line */
            DWORD got, i;
            char *data = read_part(f, from, (DWORD)(up - from), &got);
            for (i = 0; data && i + 1 < got && data[i] != '\n'; i++) {}
            if (data && i + 1 < got) from += i + 1;
            free(data);
        }
        n = read_lines(f, from, up, part, room, 1);
        memmove(con->past + n, con->past, (size_t)con->past_count * sizeof *part);
        memcpy(con->past, part, (size_t)n * sizeof *part);
        con->past_count += n;
        up = from;
    }
    con->past_first = up == 0 && con->past_count < PAST_HALF;       /* or some were left out */
    for (steps = 0; steps < PAST_STEPS && down < con->offset && con->past_count < PAST_LIMIT; steps++) {
        LONGLONG to = down + READ_MAX < con->offset ? down + READ_MAX : con->offset;
        if (to < con->offset) {             /* end at a line */
            DWORD got;
            char *data = read_part(f, down, (DWORD)(to - down), &got);
            while (data && got && data[got - 1] != '\n') got--;
            if (data && got) to = down + got;
            free(data);
        }
        con->past_count += read_lines(f, down, to, con->past + con->past_count, PAST_LIMIT - con->past_count, 0);
        down = to;
    }
    CloseHandle(f);
    free(part);
    con->in_past = 1;
    con->version++;
}

void console_look_live(const Server *s) {
    Con *con = con_of(s);
    if (!con->in_past) return;
    con->in_past = 0;
    past_clear(con);
    con->version++;
}

int            console_count(const Server *s)       { return con_of(s)->in_past ? con_of(s)->past_count : con_of(s)->count; }
const LogLine *console_line(const Server *s, int i) {
    Con *con = con_of(s);
    return con->in_past ? &con->past[i] : &con->lines[(con->first + i) % LINE_LIMIT];
}
int            console_is_live(const Server *s)     { return !con_of(s)->in_past; }
long long      console_live_from(const Server *s)   { return con_of(s)->count ? con_of(s)->lines[con_of(s)->first].key : 0; }
int            console_has_older(const Server *s) {
    const Con *con = con_of(s);
    if (con->in_past) return !con->past_first;
    return con->count == LINE_LIMIT || (con->count && con->lines[con->first].key / KEYS_PER_BYTE > READ_MAX / 2);
}
unsigned       console_version(const Server *s)     { return con_of(s)->version; }
long long      console_file_size(const Server *s)   { return con_of(s)->size; }
double         console_file_place(const Server *s, long long key) {
    const Con *con = con_of(s);
    return con->offset > 0 ? (double)key / KEYS_PER_BYTE / (double)con->offset : 1;
}
int            console_ready(const Server *s)       { return con_of(s)->ready; }
int            console_players(const Server *s)     { return con_of(s)->players; }
float          console_fps(const Server *s)         { return con_of(s)->fps; }
const char    *console_game_version(const Server *s) { return con_of(s)->game_version; }
const char    *console_uptime(const Server *s)      { return con_of(s)->uptime; }
const char    *console_stage(const Server *s) {
    const Con *con = con_of(s);
    return con->ready ? "Running" : con->stage == 0 ? "Booting" : con->stage == 1 ? "Loading map" : "Nearly ready";
}
const char    *console_memory(const Server *s)      { return con_of(s)->memory; }
int            console_busy(const Server *s)        { return con_of(s)->job.state != JOB_NONE; }
void           console_say(const Server *s, const char *text, LogKind kind) { push_text(con_of(s), text, kind); }

/* ---- copying --------------------------------------------------------- */

typedef struct Copy { char *s; size_t n, cap; int failed; } Copy;

static void copy_bytes(Copy *c, const char *p, size_t n) {
    if (c->failed) return;
    if (c->n + n + 1 > c->cap) {
        const size_t cap = (c->n + n + 1) * 2;
        char *more = (char *)realloc(c->s, cap);
        if (!more) { c->failed = 1; return; }
        c->s = more;
        c->cap = cap;
    }
    memcpy(c->s + c->n, p, n);
    c->n += n;
    c->s[c->n] = 0;
}

static int byte_of_cell(const char *text, int cell) {
    int i = 0;
    while (text[i]) {
        if ((text[i] & 0xC0) != 0x80 && cell-- == 0) break;
        i++;
    }
    return i;
}

/* The same place in the line with its passwords. One that is taken in part is
 * taken whole. */
static int open_place(const LogLine *l, int byte, int is_end) {
    int a = 0, b = 0;
    for (;;) {
        const char *p = strstr(l->text + a, "Password="), *q = strstr(l->open_text + b, "Password=");
        int shown, real;
        if (!p || !q) return b + (byte - a);
        p += 9; q += 9;
        shown = (int)strcspn(p, "?\" \t");
        real = (int)strcspn(q, "?\" \t");
        if (byte <= (int)(p - l->text)) return b + (byte - a);
        a = (int)(p - l->text) + shown;
        b = (int)(q - l->open_text) + real;
        if (byte < a) return is_end ? b : b - real;
    }
}

static void copy_line(Copy *c, const LogLine *l, LogPlace from, LogPlace to, int with_passwords) {
    const char *text = l->text;
    int a, b;
    if (l->key < from.key || l->key > to.key) return;
    a = l->key == from.key ? byte_of_cell(text, from.cell) : 0;
    b = l->key == to.key ? byte_of_cell(text, to.cell) : (int)strlen(text);
    if (with_passwords && l->open_text) {
        a = open_place(l, a, 0);
        b = open_place(l, b, 1);
        text = l->open_text;
    }
    if (c->n) copy_bytes(c, "\r\n", 2);
    if (b > a) copy_bytes(c, text + a, (size_t)(b - a));
}

char *console_copy(const Server *s, LogPlace from, LogPlace to, int with_passwords) {
    Copy c;
    const int n = console_count(s);
    int i;
    memset(&c, 0, sizeof c);
    copy_bytes(&c, "", 0);
    if (n && console_line(s, 0)->key <= from.key && console_line(s, n - 1)->key >= to.key) {
        for (i = 0; i < n; i++) copy_line(&c, console_line(s, i), from, to, with_passwords);
    } else {                                /* some of it is only in the file */
        const HANDLE f = open_log(s);
        LONGLONG at = from.key > 0 ? from.key / KEYS_PER_BYTE : 0;
        const LONGLONG end = con_of(s)->offset;
        while (f != INVALID_HANDLE_VALUE && at < end && at <= to.key / KEYS_PER_BYTE && c.n < COPY_MAX && !c.failed) {
            DWORD got, start = 0, k;
            char *data = read_part(f, at, end - at > READ_MAX ? READ_MAX : (DWORD)(end - at), &got);
            if (!data) break;
            for (k = 0; k < got; k++) {
                LogLine l;
                if (data[k] != '\n') continue;
                if (read_line(NULL, data + start, k - start, at + start, &l)) { copy_line(&c, &l, from, to, with_passwords); line_free(&l); }
                start = k + 1;
            }
            free(data);
            at += start ? start : got;
        }
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    }
    if (c.failed) { free(c.s); return NULL; }
    return c.s;
}

/* ---- the server's own window ----------------------------------------- */

/* Between a window's making and its first picture is a moment in which it can
 * be made see-through, so that it does not flash up when the server starts. A
 * thread of its own waits for that, because this program may be drawing. */
typedef struct Watch {
    HANDLE        process, thread, ready;
    DWORD         pid;
    volatile LONG hide, leave;
    HWND volatile shown[HIDDEN_LIMIT];      /* hidden here, and not known to the others yet */
} Watch;

static Watch g_watches[SERVER_LIMIT];

static int is_dialog(HWND hwnd) {
    wchar_t kind[64];
    return !GetClassNameW(hwnd, kind, 64) || !wcscmp(kind, L"#32770");
}

static void see_through(HWND hwnd, int on) {
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    BYTE alpha = 255;
    if (on) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, style | WS_EX_LAYERED);
        SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA);
    } else if ((style & WS_EX_LAYERED) && GetLayeredWindowAttributes(hwnd, NULL, &alpha, NULL) && !alpha) {
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
    }
}

/* A hidden server's window was started in a corner of the screen. ARK remembers
 * where its window was, so put it back in sight, whether or not it is shown. */
static void bring_in(HWND hwnd) {
    MONITORINFO on;
    RECT r;
    on.cbSize = sizeof on;
    if (!GetWindowRect(hwnd, &r) || !GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &on)) return;
    if (r.left < on.rcWork.right - 100 && r.top < on.rcWork.bottom - 100) return;
    SetWindowPos(hwnd, NULL, on.rcWork.left + 80, on.rcWork.top + 80, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
}

static void CALLBACK window_event(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child, DWORD thread, DWORD time) {
    Watch *w = NULL;
    DWORD pid = 0;
    int i;
    (void)hook; (void)thread; (void)time;
    if (!hwnd || object != OBJID_WINDOW || child != CHILDID_SELF || GetAncestor(hwnd, GA_ROOT) != hwnd) return;
    GetWindowThreadProcessId(hwnd, &pid);
    for (i = 0; i < SERVER_LIMIT; i++) if (g_watches[i].thread && g_watches[i].pid == pid) w = &g_watches[i];
    if (!w || is_dialog(hwnd)) return;
    if (event == EVENT_OBJECT_CREATE) {
        if (w->hide) see_through(hwnd, 1);
    } else if (event == EVENT_OBJECT_SHOW) {
        if (!w->hide) { see_through(hwnd, 0); return; }
        see_through(hwnd, 1);
        ShowWindowAsync(hwnd, SW_HIDE);
        bring_in(hwnd);
        for (i = 0; i < HIDDEN_LIMIT; i++) if (!InterlockedCompareExchangePointer((void *volatile *)&w->shown[i], hwnd, NULL) || w->shown[i] == hwnd) break;
    }
}

static DWORD WINAPI watch(LPVOID given) {
    Watch *w = (Watch *)given;
    const HWINEVENTHOOK hook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_SHOW, NULL, window_event, w->pid, 0, WINEVENT_OUTOFCONTEXT);
    MSG msg;
    SetEvent(w->ready);
    while (hook && !w->leave && MsgWaitForMultipleObjects(1, &w->process, FALSE, 500, QS_ALLINPUT) != WAIT_OBJECT_0) {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
    if (hook) UnhookWinEvent(hook);
    return 0;
}

static void watch_end(Watch *w) {
    if (!w->thread) return;
    w->leave = 1;
    WaitForSingleObject(w->thread, 5000);
    CloseHandle(w->thread);
    CloseHandle(w->process);
    CloseHandle(w->ready);
    memset(w, 0, sizeof *w);
}

void console_watch(const Server *s, void *process, unsigned long pid) {
    Watch *w = &g_watches[s->slot];
    watch_end(w);
    if (!DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &w->process, 0, FALSE, DUPLICATE_SAME_ACCESS)) { w->process = NULL; return; }
    w->pid = pid;
    w->hide = !s->show_window;
    w->ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    w->thread = CreateThread(NULL, 0, watch, w, 0, NULL);
    if (w->thread) { WaitForSingleObject(w->ready, 2000); return; }
    CloseHandle(w->process);
    if (w->ready) CloseHandle(w->ready);
    memset(w, 0, sizeof *w);
}

typedef struct Search { const Server *server; Con *con; int show; } Search;

static void remember(Con *con, HWND hwnd) {
    char line[200], name[128];
    wchar_t kind[64];
    int i;
    for (i = 0; i < con->hidden_count; i++) if (con->hidden[i] == hwnd) return;
    if (i == HIDDEN_LIMIT || !GetClassNameW(hwnd, kind, 64)) return;
    con->hidden[con->hidden_count++] = hwnd;
    name[0] = 0;
    WideCharToMultiByte(CP_UTF8, 0, kind, -1, name, sizeof name, NULL, NULL);
    snprintf(line, sizeof line, "Hid ARK's own window (%s).", name);
    push_text(con, line, LOG_OURS);
}

/* Its log window has no title that Windows knows of, because the server draws
 * that itself. So take every window of the server, but leave dialogs alone: a
 * message about a crash has to stay visible. */
static BOOL CALLBACK look(HWND hwnd, LPARAM lp) {
    const Search *s = (const Search *)lp;
    Con *con = s->con;
    DWORD pid = 0;
    RECT r;
    int i;

    GetWindowThreadProcessId(hwnd, &pid);
    for (i = 0; i < s->server->pid_count; i++) if (s->server->pids[i] == pid) break;
    if (i == s->server->pid_count) return TRUE;
    if (s->show >= 0) {
        for (i = 0; i < con->hidden_count; i++) {
            if (con->hidden[i] != hwnd || IsWindowVisible(hwnd)) continue;
            see_through(hwnd, 0);
            bring_in(hwnd);
            ShowWindowAsync(hwnd, s->show);
        }
        return TRUE;
    }
    if (!IsWindowVisible(hwnd) || is_dialog(hwnd)) return TRUE;
    if (!GetWindowRect(hwnd, &r) || r.right <= r.left || r.bottom <= r.top) return TRUE;
    remember(con, hwnd);
    ShowWindowAsync(hwnd, SW_HIDE);
    bring_in(hwnd);
    return TRUE;
}

/* `show` is how to bring back the windows that were hidden, or -1 to hide them. */
static void server_windows(const Server *server, int show) {
    Search s;
    s.server = server;
    s.con = con_of(server);
    s.show = show;
    if (server->pid_count) EnumWindows(look, (LPARAM)&s);
}

static void read_memory(const Server *server) {
    Con *con = con_of(server);
    SIZE_T most = 0;
    LONGLONG oldest = 0;
    FILETIME born, unused;
    int i;
    for (i = 0; i < server->pid_count; i++) {
        PROCESS_MEMORY_COUNTERS m;
        const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, server->pids[i]);
        if (!p) continue;
        if (K32GetProcessMemoryInfo(p, &m, sizeof m) && m.WorkingSetSize > most) most = m.WorkingSetSize;
        if (GetProcessTimes(p, &born, &unused, &unused, &unused)) {
            const LONGLONG then = ((LONGLONG)born.dwHighDateTime << 32) | born.dwLowDateTime;
            if (!oldest || then < oldest) oldest = then;
        }
        CloseHandle(p);
    }
    con->uptime[0] = 0;
    if (oldest) {
        GetSystemTimeAsFileTime(&born);
        i = (int)(((((LONGLONG)born.dwHighDateTime << 32) | born.dwLowDateTime) - oldest) / 10000000);
        if (i < 60) snprintf(con->uptime, sizeof con->uptime, "%d s", i);
        else if (i < 3600) snprintf(con->uptime, sizeof con->uptime, "%d min", i / 60);
        else if (i < 86400) snprintf(con->uptime, sizeof con->uptime, "%d h %02d min", i / 3600, i / 60 % 60);
        else snprintf(con->uptime, sizeof con->uptime, "%d d %d h", i / 86400, i / 3600 % 24);
    }
    con->memory[0] = 0;
    if (most) snprintf(con->memory, sizeof con->memory, "%.1f GB", (double)most / (1024.0 * 1024.0 * 1024.0));
}

/* ---- commands -------------------------------------------------------- */

static DWORD WINAPI work(LPVOID given) {
    Job *job = (Job *)given;
    char reply[256];
    const Rcon r = rcon_open(job->port, job->password, job->error, sizeof job->error);
    if (r) {
        if (!job->stop) {
            if (!rcon_ask(r, job->command, job->reply, sizeof job->reply)) snprintf(job->error, sizeof job->error, "The server did not answer.");
        } else if (!rcon_save_world(r, job->error, sizeof job->error)) {
            const size_t n = strlen(job->error);
            snprintf(job->error + n, sizeof job->error - n, " It was left running.");
        } else {
            rcon_ask(r, "DoExit", reply, sizeof reply);     /* it may be gone before it answers */
        }
        rcon_close(r);
    }
    InterlockedExchange(&job->state, JOB_DONE);
    return 0;
}

static int begin(const Server *s, const char *command, int stop) {
    Con *con = con_of(s);
    Job *job = &con->job;
    char line[300];
    if (job->state != JOB_NONE) return 0;
    job->stop = stop;
    job->port = s->started_rcon_port;
    job->reply[0] = job->error[0] = 0;
    snprintf(job->password, sizeof job->password, "%s", core_password(s));
    snprintf(job->command, sizeof job->command, "%s", command);
    snprintf(line, sizeof line, "> %s", stop ? "Save and stop" : command);
    push_text(con, line, LOG_OURS);
    job->state = JOB_WORKING;
    job->thread = CreateThread(NULL, 0, work, job, 0, NULL);
    if (!job->thread) { job->state = JOB_NONE; return 0; }
    con->stop_failed = 0;
    return 1;
}

int console_send(const Server *s, const char *command) { return begin(s, command, 0); }
int console_stop(const Server *s) { return begin(s, "", 1); }
int console_stop_failed(const Server *s) { return con_of(s)->stop_failed; }

/* ---- public ---------------------------------------------------------- */

const char *console_tick(const Server *s) {
    static char wrong[400];
    Con *con = con_of(s);
    Job *job = &con->job;
    const ULONGLONG now = GetTickCount64();
    const char *say = NULL;
    int i;

    if (job->state == JOB_DONE) {
        WaitForSingleObject(job->thread, INFINITE);
        CloseHandle(job->thread);
        SecureZeroMemory(job->password, sizeof job->password);
        push_text(con, job->reply, LOG_OURS);
        if (job->error[0]) {
            push_text(con, job->error, LOG_ERROR);
            if (job->stop) { con->stop_failed = 1; snprintf(wrong, sizeof wrong, "%s\n%s", s->name, job->error); say = wrong; }
        } else if (job->stop) {
            push_text(con, "The server is stopping.", LOG_OURS);
        }
        job->state = JOB_NONE;
    }
    if (now < con->next_tick) return say;
    con->next_tick = now + 300;
    read_log(con, s);
    read_memory(s);
    g_watches[s->slot].hide = !s->show_window;
    for (i = 0; i < HIDDEN_LIMIT; i++) {
        const HWND hwnd = (HWND)InterlockedExchangePointer((void *volatile *)&g_watches[s->slot].shown[i], NULL);
        if (hwnd) remember(con, hwnd);
    }
    if (!s->pid_count) con->hidden_count = 0;
    /* Only a server that this launcher can also stop. */
    else if (s->show_window) server_windows(s, SW_SHOWNOACTIVATE);
    else if (s->ours) server_windows(s, -1);
    return say;
}

void console_reset(const Server *s) {
    Con *con = con_of(s);
    watch_end(&g_watches[s->slot]);
    clear(con);
    con->open_before = con->ready = con->hidden_count = 0;
    con->in_past = 0;
    con->players = -1;
    con->fps = -1;
    con->size = 0;
    con->memory[0] = 0;
    con->next_tick = 0;
}

void console_leave(const Server *s) {
    Con *con = con_of(s);
    if (con->job.state == JOB_WORKING) WaitForSingleObject(con->job.thread, 65000);
    watch_end(&g_watches[s->slot]);
    server_windows(s, SW_SHOWMINNOACTIVE);
    clear(con);
}
