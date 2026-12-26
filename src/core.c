/* The servers: their settings, and starting and finding them. No window or
 * drawing here. */
#define WIN32_LEAN_AND_MEAN
#ifndef _CRT_SECURE_NO_WARNINGS
#  define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "launcher.h"

#define SERVER_EXE_NAME L"ArkAscendedServer.exe"

/* In a server's folder. */
static const wchar_t SERVER_EXE[]   = L"\\ShooterGame\\Binaries\\Win64\\" SERVER_EXE_NAME;
static const wchar_t SERVER_BIN[]   = L"\\ShooterGame\\Binaries\\Win64";
static const wchar_t SAVED_DIR[]    = L"\\ShooterGame\\Saved";
static const wchar_t CONFIG_DIR[]   = L"\\Config\\WindowsServer";     /* in SAVED_DIR */
static const wchar_t SAVES_DIR[]    = L"\\SavedArks";

/* In this program's folder. */
static const wchar_t INSTALLED[]    = L"server";
static const wchar_t INSTALLER[]    = L"1-Install-or-Update-Server.bat";
static const wchar_t SETTINGS[]     = L"launcher-settings.ini";
static const wchar_t OLD_SETTINGS[] = L"launcher-settings.json";    /* of an earlier launcher */
static const wchar_t ADMIN_FILE[]   = L"admin-password.txt";        /* the first server's, on its own for scripts */

static const char *const MAPS[] = {
    "TheIsland_WP", "TheCenter_WP", "ScorchedEarth_WP", "Ragnarok_WP",
    "Aberration_WP", "Extinction_WP", "Astraeos_WP", "LostColony_WP"
};

enum { FIRST_PORT = 7777, PORT_STEP = 10, FIRST_RCON_PORT = 27020 };

static wchar_t   g_root[PATH_CAP];      /* this program's folder, with its last backslash */
static Server   *g_slots[SERVER_LIMIT]; /* made when first needed, as they are large. Free where the id is 0 */
static int       g_order[SERVER_LIMIT]; /* slots, as they are shown */
static int       g_count;
static int       g_show_log = 1;
static ULONGLONG g_look_at, g_search_at;    /* for the servers we know, and for others */
static ULONGLONG g_started_at[SERVER_LIMIT];    /* by slot */
static char      g_error[256];          /* for messages that carry a number or a name */
static int       g_unsaved;             /* 1: our settings could not be written. 2: and that was told */

/* ---- small helpers --------------------------------------------------- */

void path_join(wchar_t *out, const wchar_t *a, const wchar_t *b) {
    int n = 0;
    while (*a && n < PATH_CAP - 1) out[n++] = *a++;
    while (*b && n < PATH_CAP - 1) out[n++] = *b++;
    out[n] = 0;
}

int path_exists(const wchar_t *path) { return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; }

int path_make(const wchar_t *path) {
    wchar_t dir[PATH_CAP];
    int i;
    path_join(dir, path, L"");
    for (i = 3; dir[i]; i++) {
        if (dir[i] != L'\\') continue;
        dir[i] = 0;
        CreateDirectoryW(dir, NULL);
        dir[i] = L'\\';
    }
    return CreateDirectoryW(dir, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}

static void in_root(wchar_t *out, const wchar_t *rest) { path_join(out, g_root, rest); }

void core_root_file(wchar_t *out, const wchar_t *name) { in_root(out, name); }

static void server_dir(const Server *s, wchar_t *out) {
    wchar_t name[48];
    if (s->id == 1) { in_root(out, INSTALLED); return; }
    _snwprintf(name, 48, L"servers\\server-%d", s->id);
    in_root(out, name);
}

static void in_server(const Server *s, wchar_t *out, const wchar_t *rest) {
    server_dir(s, out);
    path_join(out, out, rest);
}

void core_saved_dir(const Server *s, wchar_t *out) { in_server(s, out, SAVED_DIR); }

void core_log_file(const Server *s, wchar_t *out) { in_server(s, out, L"\\ShooterGame\\Saved\\Logs\\ShooterGame.log"); }

static void config_dir(const Server *s, wchar_t *out) {
    core_saved_dir(s, out);
    path_join(out, out, CONFIG_DIR);
}

void core_backup_dir(const Server *s, wchar_t *out) {
    wchar_t name[48];
    _snwprintf(name, 48, L"backups\\server-%d", s->id);
    in_root(out, name);
}

static void copy(char *out, size_t cap, const char *text) {
    size_t n = 0;
    if (!cap) return;
    while (text[n] && n + 1 < cap) { out[n] = text[n]; n++; }
    out[n] = 0;
}

static void add(char *out, size_t cap, const char *text) {
    const size_t n = strlen(out);
    if (n < cap) copy(out + n, cap - n, text);
}

static void add_number(char *out, size_t cap, int v) {
    char text[16];
    snprintf(text, sizeof text, "%d", v);
    add(out, cap, text);
}

static int is_letter_or_digit(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

/* Not empty, and nothing but letters and digits, and `extra` if that is not 0. */
static int is_plain(const char *text, char extra) {
    if (!*text) return 0;
    for (; *text; text++) if (!is_letter_or_digit(*text) && !(extra && *text == extra)) return 0;
    return 1;
}

/* Numbers with single commas between them. */
static int is_number_list(const char *text) {
    int digits = 0;
    for (; *text; text++) {
        if (*text >= '0' && *text <= '9') { digits++; continue; }
        if (*text != ',' || !digits) return 0;
        digits = 0;
    }
    return digits > 0;
}

static void trim(char *text) {
    size_t n = strlen(text), from = 0;
    while (n && (text[n - 1] == ' ' || text[n - 1] == '\t' || text[n - 1] == '\r' || text[n - 1] == '\n')) text[--n] = 0;
    while (text[from] == ' ' || text[from] == '\t') from++;
    if (from) memmove(text, text + from, n - from + 1);
}

static void drop_spaces(char *text) {
    char *out = text;
    for (; *text; text++) if (*text != ' ' && *text != '\t') *out++ = *text;
    *out = 0;
}

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ---- the list of servers ---------------------------------------------- */

int core_log_shown(void) { return g_show_log; }
void core_show_log(int on) { g_show_log = on != 0; core_save_all(); }

int core_count(void) { return g_count; }
Server *core_server(int i) { return g_slots[g_order[i]]; }

static void defaults(Server *s) {
    copy(s->name, sizeof s->name, "My ARK Server");
    copy(s->map, sizeof s->map, MAPS[0]);
    s->max_players = 10;
    s->battleye = 1;
    s->port = FIRST_PORT;
    s->rcon_port = FIRST_RCON_PORT;
    s->backup_on = 1;
    s->backup_minutes = 60;
    s->backup_keep = 30;
}

/* An empty place at the end of the list, or NULL when there is none. */
static Server *new_server(int id) {
    int slot;
    Server *s;
    for (slot = 0; slot < SERVER_LIMIT && g_slots[slot] && g_slots[slot]->id; slot++) {}
    if (slot == SERVER_LIMIT) return NULL;
    if (!g_slots[slot]) g_slots[slot] = (Server *)malloc(sizeof *s);
    s = g_slots[slot];
    if (!s) return NULL;
    memset(s, 0, sizeof *s);
    s->slot = slot;
    s->id = id;
    defaults(s);
    g_order[g_count++] = slot;
    g_started_at[slot] = 0;
    console_reset(s);
    backup_reset(s);
    return s;
}

static int port_taken(int port, int rcon) {
    int i;
    for (i = 0; i < g_count; i++) {
        const Server *s = core_server(i);
        if (rcon ? s->rcon_port == port : s->port <= port + 1 && port <= s->port + 1) return 1;
    }
    return 0;
}

int core_add(const Server *like) {
    wchar_t dir[PATH_CAP];
    Server probe, *s;
    int id, port, rcon, i, k;

    /* A folder that is still there from a server that was taken off the list
     * may hold a world, so leave it alone. */
    memset(&probe, 0, sizeof probe);
    for (id = 2;; id++) {
        for (i = 0; i < g_count && core_server(i)->id != id; i++) {}
        probe.id = id;
        server_dir(&probe, dir);
        if (i == g_count && !path_exists(dir)) break;
    }
    for (port = FIRST_PORT; port_taken(port, 0); port += PORT_STEP) {}
    for (rcon = FIRST_RCON_PORT; port_taken(rcon, 1); rcon++) {}
    s = new_server(id);
    if (!s) return -1;
    if (like) {
        const int slot = s->slot;
        *s = *like;
        s->slot = slot;
        s->id = id;
        s->started_pid = 0;
        s->started_password[0] = 0;
        s->started_mods[0] = 0;
        s->pid_count = s->ours = s->kept = 0;
        s->state = SERVER_STOPPED;
        for (k = 0; k < option_count(); k++) s->touched[k] = s->value[k][0] != 0;
        s->more_touched = s->more[0] != 0;
        s->more_too_long = 0;
    }
    snprintf(s->name, sizeof s->name, "My ARK Server %d", id);
    s->port = port;
    s->rcon_port = rcon;
    core_look();
    core_save_all();
    return g_count - 1;
}

const char *core_remove(int i) {
    Server *s = core_server(i);
    if (s->id == 1) return "The first server holds the installed files that the others share, so it stays.";
    core_look();
    if (s->state == SERVER_RUNNING) return "Stop this server before removing it.";
    if (schedule_working()) return "A scheduled restart or update is under way. Try again when it is done.";
    if (backup_busy(s) || console_busy(s)) return "This server is still busy. Try again in a moment.";
    console_reset(s);
    backup_reset(s);
    s->id = 0;
    for (g_count--; i < g_count; i++) g_order[i] = g_order[i + 1];
    core_save_all();
    return NULL;
}

/* ---- an earlier launcher's settings --------------------------------- */

static int hex4(const char *p) {
    int i, v = 0;
    for (i = 0; i < 4; i++) {
        const char c = p[i];
        if (c >= '0' && c <= '9') v = v * 16 + (c - '0');
        else if (c >= 'a' && c <= 'f') v = v * 16 + (c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v = v * 16 + (c - 'A' + 10);
        else return -1;
    }
    return v;
}

/* Where the value of `key` begins in a flat JSON object, or NULL. `key` comes
 * with its quotes. */
static const char *json_find(const char *json, const char *key) {
    const char *p = strstr(json, key);
    if (!p) return NULL;
    p += strlen(key);
    while (*p == ' ' || *p == '\t') p++;
    if (*p++ != ':') return NULL;
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

/* Leaves `out` alone when the key is missing or the text does not fit. */
static void json_text(const char *json, const char *key, char *out, size_t cap) {
    const char *p = json_find(json, key);
    char text[512];
    size_t n = 0;

    if (!p || *p++ != '"') return;
    while (*p && *p != '"') {
        int c = (unsigned char)*p++;
        if (n + 4 > sizeof text) return;
        if (c != '\\') { text[n++] = (char)c; continue; }
        c = (unsigned char)*p;
        if (!c) return;
        p++;
        if (c != 'u') {
            if (c != '"' && c != '\\' && c != '/') return;   /* control characters have no place here */
            text[n++] = (char)c;
            continue;
        }
        c = hex4(p);
        if (c < 32 || (c >= 0xD800 && c < 0xE000)) return;
        p += 4;
        if (c < 0x80) text[n++] = (char)c;
        else if (c < 0x800) {
            text[n++] = (char)(0xC0 | (c >> 6));
            text[n++] = (char)(0x80 | (c & 63));
        } else {
            text[n++] = (char)(0xE0 | (c >> 12));
            text[n++] = (char)(0x80 | ((c >> 6) & 63));
            text[n++] = (char)(0x80 | (c & 63));
        }
    }
    if (*p != '"' || n >= cap) return;
    text[n] = 0;
    copy(out, cap, text);
}

static void load_old(Server *s) {
    wchar_t path[PATH_CAP];
    char json[4096];
    const char *p;
    size_t n;
    FILE *f;

    in_root(path, OLD_SETTINGS);
    f = _wfopen(path, L"rb");
    if (!f) return;
    n = fread(json, 1, sizeof json - 1, f);
    fclose(f);
    json[n] = 0;
    json_text(json, "\"ServerName\"", s->name, sizeof s->name);
    json_text(json, "\"Map\"", s->map, sizeof s->map);
    json_text(json, "\"JoinPassword\"", s->join_password, sizeof s->join_password);
    json_text(json, "\"AdminPassword\"", s->admin_password, sizeof s->admin_password);
    json_text(json, "\"Mods\"", s->mods, sizeof s->mods);
    p = json_find(json, "\"MaxPlayers\"");
    if (p) s->max_players = atoi(p);
    p = json_find(json, "\"BattlEye\"");
    if (p) s->battleye = strncmp(p, "false", 5) != 0;
}

/* ---- loading and saving ----------------------------------------------- */

static void take_setting(Server *s, const char *key, const char *value) {
    int i;
    if (!strcmp(key, "name") || !strcmp(key, "server_name")) copy(s->name, sizeof s->name, value);
    else if (!strcmp(key, "map"))             copy(s->map, sizeof s->map, value);
    else if (!strcmp(key, "max_players"))     s->max_players = atoi(value);
    else if (!strcmp(key, "port"))            s->port = atoi(value);
    else if (!strcmp(key, "rcon_port"))       s->rcon_port = atoi(value);
    else if (!strcmp(key, "join_password"))   copy(s->join_password, sizeof s->join_password, value);
    else if (!strcmp(key, "admin_password"))  copy(s->admin_password, sizeof s->admin_password, value);
    else if (!strcmp(key, "mods"))            copy(s->mods, sizeof s->mods, value);
    else if (!strcmp(key, "cluster"))         copy(s->cluster, sizeof s->cluster, value);
    else if (!strcmp(key, "extra_args"))      copy(s->extra_args, sizeof s->extra_args, value);
    else if (!strcmp(key, "battleye"))        s->battleye = atoi(value) != 0;
    else if (!strcmp(key, "show_window"))     s->show_window = atoi(value) != 0;
    else if (!strcmp(key, "backup_on"))       s->backup_on = atoi(value) != 0;
    else if (!strcmp(key, "backup_minutes"))  s->backup_minutes = atoi(value);
    else if (!strcmp(key, "backup_keep"))     s->backup_keep = atoi(value);
    else if (!strcmp(key, "started_pid") || !strcmp(key, "server_pid")) s->started_pid = strtoul(value, NULL, 10);
    else if (!strcmp(key, "started_password") || !strcmp(key, "server_password")) copy(s->started_password, sizeof s->started_password, value);
    else if (!strcmp(key, "started_map"))     copy(s->started_map, sizeof s->started_map, value);
    else if (!strcmp(key, "started_mods"))    copy(s->started_mods, sizeof s->started_mods, value);
    else if (!strcmp(key, "started_rcon_port")) s->started_rcon_port = atoi(value);
    else if (!strcmp(key, "more_touched"))    s->more_touched = atoi(value) != 0;
    else if (!strcmp(key, "more")) {
        const size_t n = strlen(s->more);
        if (n + strlen(value) + 2 < sizeof s->more) snprintf(s->more + n, sizeof s->more - n, "%s\n", value);
    } else if (!strncmp(key, "option.", 7) && (i = option_find(key + 7)) >= 0) {
        copy(s->value[i], VALUE_CAP, value);
        s->touched[i] = option_get(i)->file != FILE_LAUNCH;
    }
}

/* Settings of the launcher that knew one server and few options. They only
 * count when they had not reached the server's own files yet. */
static void take_old_rule(Server *s, const char *key, const char *value) {
    const int i = option_find(key);
    if (i < 0) return;
    if (option_get(i)->kind == KIND_SWITCH) option_set(s, i, atof(value) != 0 ? "True" : "False");
    else option_set_number(s, i, atof(value));
    if (option_same(s->value[i], option_get(i)->normal)) s->value[i][0] = 0;
}

static char *read_whole(const wchar_t *path) {
    FILE *f = _wfopen(path, L"rb");
    char *text;
    long size;
    size_t n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    text = size >= 0 ? (char *)malloc((size_t)size + 1) : NULL;
    if (text) {
        n = fread(text, 1, (size_t)size, f);
        text[n] = 0;
    }
    fclose(f);
    return text;
}

static void load_all(void) {
    wchar_t path[PATH_CAP];
    char *text, *p;
    Server *s = NULL;
    int old, rules, i;

    in_root(path, SETTINGS);
    text = read_whole(path);
    if (!text) {                            /* the first start of this launcher */
        s = new_server(1);
        load_old(s);
        if (s && !s->join_password[0]) {    /* a server that was set up without it stays closed */
            config_dir(s, path);
            options_password(path, s->join_password, sizeof s->join_password);
        }
        return;
    }
    old = strstr(text, "[server ") == NULL;
    rules = old && strstr(text, "rules_changed=1") != NULL;
    if (old) s = new_server(1);
    for (p = text; *p;) {
        char *line = p, *value;
        p += strcspn(p, "\n");
        if (*p) *p++ = 0;
        trim(line);
        if (!strncmp(line, "[server ", 8)) {
            const int id = atoi(line + 8);
            for (i = 0; i < g_count && core_server(i)->id != id; i++) {}
            s = id > 0 && i == g_count ? new_server(id) : NULL;
            continue;
        }
        value = strchr(line, '=');
        if (!value) continue;
        *value++ = 0;
        if (!s) {
            if (!strcmp(line, "show_log")) g_show_log = atoi(value) != 0;
            else schedule_take(line, value);
            continue;
        }
        if (rules) take_old_rule(s, line, value);
        take_setting(s, line, value);
    }
    free(text);
    for (i = 0; i < g_count && core_server(i)->id != 1; i++) {}
    if (i == g_count) {                     /* the installed one always has a place, and the first */
        if (!new_server(1)) return;
        for (; i > 0; i--) { const int slot = g_order[i]; g_order[i] = g_order[i - 1]; g_order[i - 1] = slot; }
    }
}

static void read_options(Server *s) {
    wchar_t dir[PATH_CAP];
    config_dir(s, dir);
    options_read(s, dir);
}

void core_init(void) {
    wchar_t path[PATH_CAP];
    DWORD n = GetModuleFileNameW(NULL, g_root, PATH_CAP);
    char *text;
    int i;

    g_count = 0;
    for (i = 0; i < SERVER_LIMIT; i++) if (g_slots[i]) g_slots[i]->id = 0;
    if (n >= PATH_CAP) n = 0;
    while (n && g_root[n - 1] != L'\\' && g_root[n - 1] != L'/') n--;
    g_root[n] = 0;
    options_init();
    rcon_init();
    schedule_init();
    load_all();
    schedule_tidy();

    /* A password that a script put there. */
    if (!core_server(0)->admin_password[0]) {
        in_root(path, ADMIN_FILE);
        text = read_whole(path);
        if (text) {
            text[strcspn(text, "\r\n")] = 0;
            trim(text);
            if (is_plain(text, 0)) copy(core_server(0)->admin_password, PASSWORD_CAP, text);
            free(text);
        }
    }
    for (i = 0; i < g_count; i++) {
        Server *s = core_server(i);
        if (!s->map[0]) copy(s->map, sizeof s->map, MAPS[0]);
        if (!s->started_rcon_port) s->started_rcon_port = FIRST_RCON_PORT;
        read_options(s);
        core_tidy(s);
        s->kept = 1;                        /* it may have stopped while no launcher was open */
    }
    core_look();
}

int core_map_count(void) { return (int)(sizeof MAPS / sizeof MAPS[0]); }
const char *core_map_name(int i) { return i >= 0 && i < core_map_count() ? MAPS[i] : ""; }

void core_tidy(Server *s) {
    int i;
    trim(s->name);
    trim(s->map);
    trim(s->join_password);
    trim(s->admin_password);
    trim(s->cluster);
    trim(s->extra_args);
    drop_spaces(s->mods);
    s->max_players = clamp(s->max_players, PLAYERS_MIN, PLAYERS_MAX);
    s->port = clamp(s->port, 1024, 65534);
    s->rcon_port = clamp(s->rcon_port, 1024, 65535);
    s->backup_minutes = clamp(s->backup_minutes, 5, 24 * 60);
    s->backup_keep = clamp(s->backup_keep, 1, 500);
    for (i = 0; i < option_count(); i++) option_tidy(s, i);
}

static void save_server(FILE *f, const Server *s) {
    int i;
    fprintf(f, "[server %d]\r\nname=%s\r\nmap=%s\r\nmax_players=%d\r\n", s->id, s->name, s->map, s->max_players);
    fprintf(f, "port=%d\r\nrcon_port=%d\r\n", s->port, s->rcon_port);
    fprintf(f, "join_password=%s\r\nadmin_password=%s\r\n", s->join_password, s->admin_password);
    fprintf(f, "mods=%s\r\ncluster=%s\r\nextra_args=%s\r\n", s->mods, s->cluster, s->extra_args);
    fprintf(f, "battleye=%d\r\nshow_window=%d\r\n", s->battleye != 0, s->show_window != 0);
    fprintf(f, "backup_on=%d\r\nbackup_minutes=%d\r\nbackup_keep=%d\r\n", s->backup_on != 0, s->backup_minutes, s->backup_keep);
    fprintf(f, "started_pid=%lu\r\nstarted_password=%s\r\nstarted_rcon_port=%d\r\n", s->started_pid, s->started_password, s->started_rcon_port);
    fprintf(f, "started_map=%s\r\nstarted_mods=%s\r\n", s->started_map, s->started_mods);
    /* What is in the server's own files already is not repeated here. */
    for (i = 0; i < option_count(); i++) {
        const Option *o = option_get(i);
        if (o->file == FILE_LAUNCH ? s->value[i][0] != 0 : s->touched[i]) fprintf(f, "option.%s=%s\r\n", o->key, s->value[i]);
    }
    if (s->more_touched) {
        const char *p = s->more;
        fprintf(f, "more_touched=1\r\n");
        while (*p) {
            const size_t n = strcspn(p, "\r\n");
            if (n) fprintf(f, "more=%.*s\r\n", (int)n, p);
            p += n;
            p += strspn(p, "\r\n");
        }
    }
    fprintf(f, "\r\n");
}

void core_save_all(void) {
    wchar_t path[PATH_CAP], fresh[PATH_CAP];
    FILE *f;
    int i, good = 0;

    in_root(path, SETTINGS);
    path_join(fresh, path, L".new");
    f = _wfopen(fresh, L"wb");
    if (f) {
        fprintf(f, "[launcher]\r\nshow_log=%d\r\n", g_show_log);
        schedule_save(f);
        fprintf(f, "\r\n");
        for (i = 0; i < g_count; i++) save_server(f, core_server(i));
        good = !ferror(f);
        if (fclose(f)) good = 0;
        if (good) good = MoveFileExW(fresh, path, MOVEFILE_REPLACE_EXISTING) != 0;
        if (!good) DeleteFileW(fresh);
    }
    if (good) g_unsaved = 0;
    else if (!g_unsaved) g_unsaved = 1;
    for (i = 0; i < g_count && core_server(i)->id != 1; i++) {}
    if (i < g_count && is_plain(core_server(i)->admin_password, 0)) {
        in_root(path, ADMIN_FILE);
        f = _wfopen(path, L"wb");
        if (f) {
            fprintf(f, "%s\r\n", core_server(i)->admin_password);
            fclose(f);
        }
    }
}

/* ---- finding the servers ---------------------------------------------- */

typedef struct Found { DWORD pid, parent; } Found;

static void claim(Server *s, Found *f) {
    if (s->pid_count < PROCESS_LIMIT) s->pids[s->pid_count++] = f->pid;
    f->pid = 0;
}

/* Whether this process runs the program of this server. Another ARK server on
 * the same PC is none of our business. -1: Windows does not tell. */
static int runs_from(DWORD pid, const Server *s) {
    wchar_t running[PATH_CAP], exe[PATH_CAP], real[PATH_CAP];
    DWORD n = PATH_CAP;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    BOOL good;
    if (!h) return -1;
    good = QueryFullProcessImageNameW(h, 0, running, &n);
    CloseHandle(h);
    if (!good) return -1;
    in_server(s, exe, SERVER_EXE);
    if (!lstrcmpiW(running, exe)) return 1;
    /* The folder may be reached by another name, such as a drive letter for it. */
    h = CreateFileW(exe, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    n = GetFinalPathNameByHandleW(h, real, PATH_CAP, FILE_NAME_NORMALIZED);
    CloseHandle(h);
    return n > 4 && n < PATH_CAP && !lstrcmpiW(running, real + 4);      /* it begins with \\?\ */
}

/* The server has stopped, and wrote its files while it did. */
static void after_run(Server *s) {
    wchar_t dir[PATH_CAP], log[PATH_CAP];
    char text[160];
    int n;
    config_dir(s, dir);
    core_log_file(s, log);
    read_options(s);
    n = options_restore(s, dir, log);
    s->kept = 0;
    if (!n) return;
    snprintf(text, sizeof text, "ARK changed or left out %d setting%s when it stopped. The next start puts %s back.", n, n == 1 ? "" : "s", n == 1 ? "it" : "them");
    console_say(s, text, LOG_OURS);
    core_save_all();
}

void core_look(void) {
    Found found[SERVER_LIMIT * PROCESS_LIMIT];
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry;
    wchar_t exe[PATH_CAP];
    int count = 0, i, k, installed;

    /* Going through every process on the PC is the most that this program does
     * when nothing happens, so only do it often while a server is starting.
     * Otherwise a server that ends, or that writes to its log, is a reason. */
    g_look_at = GetTickCount64() + 1000;
    g_search_at = g_look_at + 30000;
    for (i = 0; i < g_count; i++) if (core_server(i)->started_pid && GetTickCount64() - g_started_at[core_server(i)->slot] < 30000) g_search_at = g_look_at;
    if (snap == INVALID_HANDLE_VALUE) return;       /* what was known stays */
    memset(&entry, 0, sizeof entry);
    entry.dwSize = sizeof entry;
    if (Process32FirstW(snap, &entry)) {
        do {
            if (lstrcmpiW(entry.szExeFile, SERVER_EXE_NAME) || count == (int)(sizeof found / sizeof found[0])) continue;
            found[count].pid = entry.th32ProcessID;
            found[count++].parent = entry.th32ParentProcessID;
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);

    for (i = 0; i < g_count; i++) {
        Server *s = core_server(i);
        s->pid_count = s->ours = 0;
        /* The server can start itself a second time. */
        for (k = 0; k < count && s->started_pid; k++) {
            if (found[k].pid && (found[k].pid == s->started_pid || found[k].parent == s->started_pid)) { claim(s, &found[k]); s->ours = 1; }
        }
    }
    /* Started without the launcher, or by one that lost its settings. */
    for (i = 0; i < g_count; i++) {
        Server *s = core_server(i);
        if (s->ours) continue;
        for (k = 0; k < count; k++) {
            const int from = found[k].pid ? runs_from(found[k].pid, s) : 0;
            if (from > 0 || (from < 0 && s->id == 1)) claim(s, &found[k]);
        }
    }

    in_root(exe, INSTALLED);
    path_join(exe, exe, SERVER_EXE);
    installed = path_exists(exe);
    for (i = 0; i < g_count; i++) {
        Server *s = core_server(i);
        const ServerState before = s->state;
        s->state = s->pid_count ? SERVER_RUNNING : installed ? SERVER_STOPPED : SERVER_MISSING;
        if (s->state == SERVER_RUNNING) continue;
        if (s->started_pid && GetTickCount64() - g_started_at[s->slot] > 30000) s->started_pid = 0;    /* the number may come back */
        if (before == SERVER_RUNNING || (s->kept && !s->started_pid)) after_run(s);
        if (before != SERVER_RUNNING) continue;
        if (s->backup_on) backup_now(s, BACKUP_STOP);
    }
}

/* False when one of the processes that we know has ended, or when a server that
 * seems to be stopped writes to its log. */
static int still_there(void) {
    int i, k, there = 1;
    for (i = 0; i < g_count; i++) {
        const Server *s = core_server(i);
        if (console_stirred(s) && !s->pid_count) there = 0;
        for (k = 0; k < s->pid_count; k++) {
            const HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, s->pids[k]);
            if (!h) { if (GetLastError() != ERROR_ACCESS_DENIED) there = 0; continue; }
            if (WaitForSingleObject(h, 0) == WAIT_OBJECT_0) there = 0;
            CloseHandle(h);
        }
    }
    return there;
}

const char *core_tick(void) {
    const char *say = NULL, *last;
    int i;
    if (GetTickCount64() >= g_look_at) {
        g_look_at = GetTickCount64() + 1000;
        if (GetTickCount64() >= g_search_at || !still_there()) core_look();
    }
    for (i = 0; i < g_count; i++) {
        const char *one = console_tick(core_server(i));
        const char *two = backup_tick(core_server(i));
        if (!say) say = one ? one : two;
    }
    last = schedule_tick();
    if (!last && !say && g_unsaved == 1) {
        g_unsaved = 2;
        say = "Your changes could not be saved. Is launcher-settings.ini open elsewhere, read-only, or the drive full?";
    }
    return last ? last : say;
}

void core_leave(void) {
    int i;
    schedule_leave();
    backup_leave();
    for (i = 0; i < g_count; i++) console_leave(core_server(i));
}

const char *core_password(const Server *s) { return s->started_password[0] ? s->started_password : s->admin_password; }

/* ---- starting --------------------------------------------------------- */

/* The next word of the extra launch options, which may have blanks in quotes. */
static const char *next_word(const char *p, size_t *n) {
    int quoted = 0;
    size_t i = 0;
    while (*p == ' ' || *p == '\t') p++;
    for (; p[i] && (quoted || (p[i] != ' ' && p[i] != '\t')); i++) if (p[i] == '"') quoted = !quoted;
    *n = i;
    return *p ? p : NULL;
}

/* What begins with ? only counts right behind the map, and the - switches only
 * after that. */
static void add_extras(const Server *s, char *out, size_t cap, int behind_map) {
    const char *p = s->extra_args;
    char word[ARGS_CAP];
    size_t n;
    for (; (p = next_word(p, &n)) != NULL; p += n) {
        if ((*p == '?' && !memchr(p, '"', n)) != behind_map) continue;
        snprintf(word, sizeof word, "%.*s", (int)n, p);
        if (!behind_map) add(out, cap, " ");
        add(out, cap, word);
    }
}

/* Of the ?name=value ones, those that TAME has a setting for become that
 * setting. ARK writes them into its files, so they would not go away again. */
static void take_extras(Server *s) {
    char left[ARGS_CAP], word[ARGS_CAP];
    const char *p = s->extra_args;
    size_t n;
    left[0] = 0;
    for (; (p = next_word(p, &n)) != NULL; p += n) {
        char *part = word;
        int first = 1;
        snprintf(word, sizeof word, "%.*s", (int)n, p);
        if (word[0] != '?' || strchr(word, '"')) {
            if (left[0]) add(left, sizeof left, " ");
            add(left, sizeof left, word);
            continue;
        }
        while (*part) {
            const size_t len = strcspn(++part, "?");
            const char after = part[len];
            part[len] = 0;
            if (len && !option_take(s, part, len)) {
                if (first && left[0]) add(left, sizeof left, " ");
                add(left, sizeof left, "?");
                add(left, sizeof left, part);
                first = 0;
            }
            part += len;
            *part = after;
        }
    }
    copy(s->extra_args, sizeof s->extra_args, left);
}

const char *core_check(const Server *s) {
    int i;
    if (!s->name[0]) return "Enter a server name.";
    if (strchr(s->name, '?') || strchr(s->name, '"')) return "The server name cannot contain ? or \" characters.";
    if (!is_plain(s->map, '_')) return "Choose a map from the list, or type the map's own name.";
    if (s->join_password[0] && !is_plain(s->join_password, 0)) return "The join password can only use letters and numbers.";
    if (!s->admin_password[0]) return "Choose an admin password. It is for admin commands inside the game.";
    if (!is_plain(s->admin_password, 0)) return "The admin password can only use letters and numbers.";
    if (s->mods[0] && !is_number_list(s->mods)) return "Mod IDs must be numbers with commas between them.";
    if (s->cluster[0] && !is_plain(s->cluster, '-')) return "The cluster name can only use letters, numbers and dashes.";
    if (s->rcon_port == s->port || s->rcon_port == s->port + 1) return "The command port must differ from the game port and the one after it.";
    for (i = 0; i < option_count(); i++) {
        if (option_get(i)->file == FILE_LAUNCH && strchr(s->value[i], '"')) return "Launch options cannot contain \" characters.";
    }
    for (i = 0; i < g_count; i++) {
        const Server *o = core_server(i);
        if (o == s || o->state != SERVER_RUNNING) continue;
        if ((s->port <= o->port + 1 && o->port <= s->port + 1) || s->rcon_port == o->started_rcon_port ||
            s->rcon_port == o->port || s->rcon_port == o->port + 1 || o->started_rcon_port == s->port || o->started_rcon_port == s->port + 1) {
            snprintf(g_error, sizeof g_error, "%s is running on the same port. Choose another one on the Advanced page.", o->name);
            return g_error;
        }
    }
    return NULL;
}

/* The map and its ?options come first, with the admin password last of those,
 * and then the -switches. */
static void make_arguments(const Server *s, char *out, size_t cap) {
    int i;
    out[0] = 0;
    add(out, cap, "\"");
    add(out, cap, s->map);
    add(out, cap, "?listen?SessionName=");
    add(out, cap, s->name);
    if (s->join_password[0]) {
        add(out, cap, "?ServerPassword=");
        add(out, cap, s->join_password);
    }
    add(out, cap, "?RCONEnabled=True?RCONPort=");
    add_number(out, cap, s->rcon_port);
    add_extras(s, out, cap, 1);
    add(out, cap, "?ServerAdminPassword=");
    add(out, cap, s->admin_password);
    add(out, cap, "\" -port=");
    add_number(out, cap, s->port);
    add(out, cap, " -WinLiveMaxPlayers=");
    add_number(out, cap, s->max_players);
    add(out, cap, " -log");
    /* ARK keeps at least a corner of its window on the screen. Starting it in
     * that corner leaves nothing to flash up before it is hidden. */
    if (!s->show_window) add(out, cap, " -ConsoleX=32000 -ConsoleY=32000");
    if (s->mods[0]) {
        add(out, cap, " -mods=");
        add(out, cap, s->mods);
    }
    if (!s->battleye) add(out, cap, " -NoBattlEye");
    for (i = 0; i < option_count(); i++) {
        const Option *o = option_get(i);
        if (o->file != FILE_LAUNCH || !s->value[i][0] || (o->kind == KIND_SWITCH && !option_same(s->value[i], "True"))) continue;
        add(out, cap, " -");
        add(out, cap, o->key);
        if (o->kind == KIND_SWITCH) continue;
        add(out, cap, "=");
        if (strchr(s->value[i], ' ')) add(out, cap, "\"");
        add(out, cap, s->value[i]);
        if (strchr(s->value[i], ' ')) add(out, cap, "\"");
    }
    add_extras(s, out, cap, 0);
}

const char *core_start(Server *s) {
    static char options[8192];
    static wchar_t wide[8192], line[PATH_CAP * 2 + 8192];
    wchar_t exe[PATH_CAP], dir[PATH_CAP], path[PATH_CAP];
    STARTUPINFOW start;
    PROCESS_INFORMATION made;
    const char *wrong;

    if (schedule_working()) return "A scheduled restart or update is under way. It starts the servers again by itself.";
    core_tidy(s);
    core_look();
    if (s->state == SERVER_RUNNING) return "The server is already running.";
    if (s->state == SERVER_MISSING) return "The server is not installed yet. Click Install server first.";
    if (backup_busy(s)) return "A backup of this world is under way. Try again in a moment.";
    wrong = core_check(s);
    if (wrong) return wrong;
    if (s->id != 1) {
        in_root(path, INSTALLED);
        server_dir(s, dir);
        wrong = share_make(path, dir);
        if (wrong) return wrong;
    }
    in_server(s, exe, SERVER_EXE);
    in_server(s, dir, SERVER_BIN);

    read_options(s);
    take_extras(s);
    config_dir(s, path);
    path_make(path);
    if (!options_write(s, path)) return "Could not write the gameplay settings. Is one of the server's .ini files open or read-only?";
    options_keep(path);
    s->kept = 1;
    if (s->backup_on) backup_at_start(s);

    make_arguments(s, options, sizeof options);
    if (strlen(options) + 1 >= sizeof options) return "The launch options are too long.";
    if (!MultiByteToWideChar(CP_UTF8, 0, options, -1, wide, (int)(sizeof wide / sizeof wide[0]))) {
        return "The server name has characters that Windows could not read.";
    }
    _snwprintf(line, sizeof line / sizeof line[0], L"\"%ls\" %ls", exe, wide);
    if (s->cluster[0]) {
        wchar_t cluster[PATH_CAP + 96];
        const size_t n = wcslen(line);
        in_root(path, L"cluster");
        path_make(path);
        _snwprintf(cluster, PATH_CAP + 96, L" -clusterid=%hs -ClusterDirOverride=\"%ls\"", s->cluster, path);
        if (n + wcslen(cluster) < sizeof line / sizeof line[0]) wcscpy(line + n, cluster);
    }

    memset(&start, 0, sizeof start);
    start.cb = sizeof start;
    if (!s->show_window) {                  /* the launcher shows the log itself */
        start.dwFlags = STARTF_USESHOWWINDOW;
        start.wShowWindow = SW_HIDE;
    }
    memset(&made, 0, sizeof made);
    if (!CreateProcessW(exe, line, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, dir, &start, &made)) {
        snprintf(g_error, sizeof g_error, "Windows could not start the server (error %lu).", (unsigned long)GetLastError());
        return g_error;
    }
    console_watch(s, made.hProcess, made.dwProcessId);
    ResumeThread(made.hThread);
    s->started_pid = made.dwProcessId;
    s->started_rcon_port = s->rcon_port;
    copy(s->started_map, sizeof s->started_map, s->map);
    copy(s->started_mods, sizeof s->started_mods, s->mods);
    copy(s->started_password, sizeof s->started_password, s->admin_password);
    g_started_at[s->slot] = GetTickCount64();
    CloseHandle(made.hThread);
    CloseHandle(made.hProcess);
    core_save_all();
    core_look();
    return NULL;
}

/* ShellExecute answers with a number above 32 when it worked. */
static int shell_open(const wchar_t *what) {
    return (INT_PTR)ShellExecuteW(NULL, L"open", what, NULL, g_root, SW_SHOWNORMAL) > 32;
}

const char *core_update(void) {
    wchar_t bat[PATH_CAP];
    int i;
    if (schedule_working()) return "A scheduled restart or update is under way. It starts the servers again by itself.";
    core_look();
    for (i = 0; i < g_count; i++) {
        if (core_server(i)->state == SERVER_RUNNING) return g_count > 1 ? "Stop every server first. They all use the same installed files." : "Stop the server before updating it.";
    }
    in_root(bat, INSTALLER);
    if (!path_exists(bat)) return "1-Install-or-Update-Server.bat is missing from this folder.";
    if (!shell_open(bat)) return "Windows could not start the installer.";
    return NULL;
}

const char *core_open(const Server *s, Folder which) {
    wchar_t dir[PATH_CAP];
    if (which == FOLDER_BACKUPS) {
        core_backup_dir(s, dir);
        path_make(dir);
    } else if (which == FOLDER_LOGS || which == LOG_FILE) {
        core_log_file(s, dir);
        if (which == FOLDER_LOGS) *wcsrchr(dir, L'\\') = 0;
        if (!path_exists(dir)) return "There is no log yet. The server makes it when it starts.";
    } else if (which == FOLDER_CONFIG) {
        config_dir(s, dir);
    } else {
        core_saved_dir(s, dir);
        path_join(dir, dir, SAVES_DIR);
    }
    if (!path_exists(dir)) {
        return which == FOLDER_CONFIG ? "The settings folder is created the first time the server runs."
                                      : "The saves folder is created the first time the server runs.";
    }
    if (!shell_open(dir)) return "Windows could not open it.";
    return NULL;
}
