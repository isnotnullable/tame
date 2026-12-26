/* Copies of the worlds. Each one is a folder that is named after its time and
 * reason, and holds the world's own folder and the server's settings. It has
 * another name until it is complete. */
#define WIN32_LEAN_AND_MEAN
#ifndef _CRT_SECURE_NO_WARNINGS
#  define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "launcher.h"

enum { LIST_LIMIT = 512, TRIES = 3 };

/* By BackupWhy: in the folder's name, and for people. */
static const char *const TAGS[]  = { "auto", "start", "stop", "manual", "before-restore" };
static const char *const WORDS[] = { "Automatic", "Before a start", "After a stop", "By hand", "Before a restore" };

enum { STATE_NONE, STATE_WORKING, STATE_DONE };
enum { WENT_WELL, WENT_WRONG, NOT_NEEDED };

typedef struct Vault {
    volatile LONG state;
    HANDLE    thread;
    /* The job, for the thread alone while it works. */
    BackupWhy why;
    int       live;                 /* the server runs: have it save first */
    int       port, keep;
    char      password[PASSWORD_CAP];
    char      map[MAP_CAP];
    char      restore[64];          /* the backup to bring back, or empty */
    wchar_t   saved[PATH_CAP], store[PATH_CAP];
    int       result;
    char      text[300];
    /* For the interface. */
    char      status[300];
    ULONGLONG due;                  /* when the next automatic one is, or 0 */
    int       played;               /* someone was on the server since the last one */
    ULONGLONG listed_at;
    int       count;
    Backup    list[LIST_LIMIT];
} Vault;

static Vault *g_vaults[SERVER_LIMIT];   /* by slot, and made when first needed */

static Vault *vault_of(const Server *s) {
    if (!g_vaults[s->slot]) g_vaults[s->slot] = (Vault *)calloc(1, sizeof(Vault));
    if (!g_vaults[s->slot]) FatalAppExitW(0, L"There is no memory left.");
    return g_vaults[s->slot];
}

static void widen(const char *text, wchar_t *out, int cap) { if (!MultiByteToWideChar(CP_UTF8, 0, text, -1, out, cap)) out[0] = 0; }

static void below(wchar_t *out, const wchar_t *dir, const wchar_t *name) {
    path_join(out, dir, L"\\");
    path_join(out, out, name);
}

/* ---- files ----------------------------------------------------------- */

typedef struct Stamp { FILETIME time; ULONGLONG size; } Stamp;

static int stamp_of(const wchar_t *path, Stamp *out) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &d) || (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    out->time = d.ftLastWriteTime;
    out->size = ((ULONGLONG)d.nFileSizeHigh << 32) | d.nFileSizeLow;
    return 1;
}

static int same_stamp(const Stamp *a, const Stamp *b) { return a->size == b->size && CompareFileTime(&a->time, &b->time) == 0; }

static int ends_with(const wchar_t *text, const wchar_t *end) {
    const size_t n = wcslen(text), m = wcslen(end);
    return n >= m && !lstrcmpiW(text + n - m, end);
}

/* The server's own older copies of the world, which would double every backup. */
static int is_older_copy(const wchar_t *name) { return ends_with(name, L".arkrbf") || ends_with(name, L".bak"); }

/* Each file has to stay the same while it is copied. Players' files may come
 * and go meanwhile. */
static int copy_file(const wchar_t *from, const wchar_t *to) {
    int i;
    for (i = 0; i < TRIES; i++) {
        Stamp before, after, made;
        if (i) Sleep(1000);
        if (!stamp_of(from, &before)) return GetLastError() == ERROR_FILE_NOT_FOUND;
        if (CopyFileW(from, to, FALSE) && stamp_of(from, &after) && stamp_of(to, &made) &&
            same_stamp(&before, &after) && made.size == after.size) return 1;
    }
    return 0;
}

static int copy_dir(const wchar_t *from, const wchar_t *to, int everything) {
    wchar_t *a = (wchar_t *)malloc(PATH_CAP * sizeof *a), *b = (wchar_t *)malloc(PATH_CAP * sizeof *b);
    WIN32_FIND_DATAW d;
    HANDLE find = INVALID_HANDLE_VALUE;
    int good = a && b && path_make(to);
    if (good) {
        below(a, from, L"*");
        find = FindFirstFileW(a, &d);
        good = find != INVALID_HANDLE_VALUE;
    }
    if (good) {
        do {
            if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
            if (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
            below(a, from, d.cFileName);
            below(b, to, d.cFileName);
            if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) good = copy_dir(a, b, everything);
            else if (everything || !is_older_copy(d.cFileName)) good = copy_file(a, b);
        } while (good && FindNextFileW(find, &d));
    }
    if (find != INVALID_HANDLE_VALUE) FindClose(find);
    free(a);
    free(b);
    return good;
}

/* Never follows a link. */
static int remove_dir(const wchar_t *dir) {
    wchar_t *a = (wchar_t *)malloc(PATH_CAP * sizeof *a);
    WIN32_FIND_DATAW d;
    HANDLE find;
    int good = a != NULL;
    if (!good) return 0;
    below(a, dir, L"*");
    find = FindFirstFileW(a, &d);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
            below(a, dir, d.cFileName);
            if (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) good = 0;
            else if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) good = remove_dir(a);
            else good = DeleteFileW(a) != 0;
        } while (good && FindNextFileW(find, &d));
        FindClose(find);
    }
    free(a);
    return good && RemoveDirectoryW(dir);
}

static ULONGLONG size_of_dir(const wchar_t *dir) {
    wchar_t *a = (wchar_t *)malloc(PATH_CAP * sizeof *a);
    WIN32_FIND_DATAW d;
    HANDLE find;
    ULONGLONG sum = 0;
    if (!a) return 0;
    below(a, dir, L"*");
    find = FindFirstFileW(a, &d);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..") || (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { below(a, dir, d.cFileName); sum += size_of_dir(a); }
            else sum += ((ULONGLONG)d.nFileSizeHigh << 32) | d.nFileSizeLow;
        } while (FindNextFileW(find, &d));
        FindClose(find);
    }
    free(a);
    return sum;
}

/* ---- the list -------------------------------------------------------- */

/* "2026-12-25_18-30-00_auto", and nothing else, is one of our folders. */
static int read_name(const char *name, Backup *out) {
    int y, mo, d, h, mi, s, i, used = 0;
    size_t k;
    for (k = 0; k < 19; k++) {
        const char want = "dddd-dd-dd_dd-dd-dd"[k];
        if (want == 'd' ? name[k] < '0' || name[k] > '9' : name[k] != want) return 0;
    }
    if (sscanf(name, "%d-%d-%d_%d-%d-%d_%n", &y, &mo, &d, &h, &mi, &s, &used) != 6 || used != 20) return 0;
    for (i = 0; i < (int)(sizeof TAGS / sizeof TAGS[0]); i++) if (!strcmp(name + 20, TAGS[i])) break;
    if (i == (int)(sizeof TAGS / sizeof TAGS[0])) return 0;
    memset(out, 0, sizeof *out);
    snprintf(out->folder, sizeof out->folder, "%s", name);
    snprintf(out->when, sizeof out->when, "%.10s  %.2s:%.2s", name, name + 11, name + 14);
    out->why = (BackupWhy)i;
    return 1;
}

static int newest_first(const void *a, const void *b) { return strcmp(((const Backup *)b)->folder, ((const Backup *)a)->folder); }

/* How many there are. `out` has room for LIST_LIMIT. */
static int read_list(const wchar_t *store, Backup *out) {
    wchar_t path[PATH_CAP];
    WIN32_FIND_DATAW d;
    HANDLE find;
    int n = 0;
    below(path, store, L"*");
    find = FindFirstFileW(path, &d);
    if (find == INVALID_HANDLE_VALUE) return 0;
    do {
        char name[64];
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (!WideCharToMultiByte(CP_UTF8, 0, d.cFileName, -1, name, sizeof name, NULL, NULL)) continue;
        if (n < LIST_LIMIT && read_name(name, &out[n])) n++;
    } while (FindNextFileW(find, &d));
    FindClose(find);
    qsort(out, (size_t)n, sizeof *out, newest_first);
    return n;
}

/* The map is the name of the one folder in SavedArks. */
static void find_map(const wchar_t *store, Backup *b) {
    wchar_t dir[PATH_CAP], name[64];
    WIN32_FIND_DATAW d;
    HANDLE find;
    widen(b->folder, name, 64);
    below(dir, store, name);
    b->megabytes = (double)size_of_dir(dir) / (1024.0 * 1024.0);
    path_join(dir, dir, L"\\SavedArks\\*");
    find = FindFirstFileW(dir, &d);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || d.cFileName[0] == L'.') continue;
        if (!WideCharToMultiByte(CP_UTF8, 0, d.cFileName, -1, b->map, sizeof b->map, NULL, NULL)) b->map[0] = 0;
    } while (FindNextFileW(find, &d));
    FindClose(find);
}

int backup_count(Server *s) {
    Vault *v = vault_of(s);
    wchar_t store[PATH_CAP];
    int i;
    if (v->state == STATE_WORKING || (v->listed_at && GetTickCount64() - v->listed_at < 10000)) return v->count;
    core_backup_dir(s, store);
    v->count = read_list(store, v->list);
    for (i = 0; i < v->count; i++) find_map(store, &v->list[i]);
    v->listed_at = GetTickCount64();
    return v->count;
}

const Backup *backup_get(Server *s, int i) { return &vault_of(s)->list[i]; }
const char *backup_why(BackupWhy why) { return WORDS[why]; }
int backup_busy(const Server *s) { return vault_of(s)->state != STATE_NONE; }
const char *backup_status(const Server *s) { return vault_of(s)->status; }

/* ---- making one ------------------------------------------------------ */

static int fail(Vault *v, const char *text) {
    snprintf(v->text, sizeof v->text, "%s", text);
    return WENT_WRONG;
}

static void world_dir(const Vault *v, const char *map, wchar_t *out) {
    wchar_t name[MAP_CAP];
    widen(map, name, MAP_CAP);
    path_join(out, v->saved, L"\\SavedArks\\");
    path_join(out, out, name);
}

static void world_file(const wchar_t *dir, const char *map, wchar_t *out) {
    wchar_t name[MAP_CAP];
    widen(map, name, MAP_CAP);
    below(out, dir, name);
    path_join(out, out, L".ark");
}

/* True once the world has kept still for two seconds. */
static int wait_still(const wchar_t *ark) {
    Stamp a, b;
    int i;
    if (!stamp_of(ark, &a)) return 0;
    for (i = 0; i < 60; i++) {
        Sleep(2000);
        if (!stamp_of(ark, &b)) return 0;
        if (same_stamp(&a, &b)) return 1;
        a = b;
    }
    return 0;
}

/* Whether the newest backup of this map already holds this very world. */
static int have_it(const Vault *v, const Backup *list, int n, const wchar_t *ark) {
    Stamp now, then;
    int i;
    if (!stamp_of(ark, &now)) return 0;
    for (i = 0; i < n; i++) {
        wchar_t dir[PATH_CAP], file[PATH_CAP], name[64], map[MAP_CAP];
        widen(list[i].folder, name, 64);
        widen(v->map, map, MAP_CAP);
        below(dir, v->store, name);
        path_join(dir, dir, L"\\SavedArks\\");
        path_join(dir, dir, map);
        world_file(dir, v->map, file);
        if (stamp_of(file, &then)) return same_stamp(&now, &then);
    }
    return 0;
}

/* Only those that made themselves are ever thrown away. */
static void prune(const Vault *v, Backup *list) {
    const int n = read_list(v->store, list);
    int i, kept = 0;
    for (i = 0; i < n; i++) {
        wchar_t dir[PATH_CAP], name[64];
        if (list[i].why == BACKUP_MANUAL || list[i].why == BACKUP_BEFORE_RESTORE || ++kept <= v->keep) continue;
        widen(list[i].folder, name, 64);
        below(dir, v->store, name);
        remove_dir(dir);
    }
}

static int make_backup(Vault *v, BackupWhy why, const char *map) {
    const int everything = why == BACKUP_BEFORE_RESTORE;
    wchar_t world[PATH_CAP], ark[PATH_CAP], part[PATH_CAP], done[PATH_CAP], to[PATH_CAP], from[PATH_CAP], name[64], wide_map[MAP_CAP];
    char text[64];
    Backup *list;
    SYSTEMTIME t;
    Stamp before, after;
    int i, n, good = 0;

    world_dir(v, map, world);
    world_file(world, map, ark);
    if (!path_exists(ark)) {
        snprintf(v->text, sizeof v->text, "There is no world yet for %s.", map);
        return NOT_NEEDED;
    }
    list = (Backup *)malloc(LIST_LIMIT * sizeof *list);
    if (!list) return fail(v, "There is not enough memory for a backup.");
    n = read_list(v->store, list);
    if (why != BACKUP_MANUAL && !everything && have_it(v, list, n, ark)) {
        free(list);
        snprintf(v->text, sizeof v->text, "The newest backup already holds this world.");
        return NOT_NEEDED;
    }

    GetLocalTime(&t);
    snprintf(text, sizeof text, "%04d-%02d-%02d_%02d-%02d-%02d_%s", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, TAGS[why]);
    widen(text, name, 64);
    widen(map, wide_map, MAP_CAP);
    below(done, v->store, name);
    path_join(part, done, L".part");
    path_make(v->store);
    for (i = 0; i < TRIES && !good; i++) {
        if (path_exists(part) && !remove_dir(part)) break;
        path_join(to, part, L"\\SavedArks\\");
        path_join(to, to, wide_map);
        good = stamp_of(ark, &before) && copy_dir(world, to, everything) && stamp_of(ark, &after) && same_stamp(&before, &after);
        if (!good) Sleep(2000);
    }
    if (good) {
        path_join(from, v->saved, L"\\Config\\WindowsServer");
        path_join(to, part, L"\\Config");
        if (path_exists(from)) good = copy_dir(from, to, 1);
    }
    if (good) good = MoveFileW(part, done) != 0;
    if (!good) {
        const DWORD code = GetLastError();
        if (path_exists(part)) remove_dir(part);
        free(list);
        snprintf(v->text, sizeof v->text, "The backup did not work (Windows error %lu). Is the drive full?", (unsigned long)code);
        return WENT_WRONG;
    }
    prune(v, list);
    free(list);
    snprintf(v->text, sizeof v->text, "Backup made at %02d:%02d.", t.wHour, t.wMinute);
    return WENT_WELL;
}

static int save_and_back_up(Vault *v) {
    wchar_t ark[PATH_CAP];
    if (v->live) {
        char error[200];
        const Rcon r = rcon_open(v->port, v->password, error, sizeof error);
        const int saved = r && rcon_save_world(r, error, sizeof error);
        rcon_close(r);
        if (!saved) {
            snprintf(v->text, sizeof v->text, "No backup was made. %s", error);
            return WENT_WRONG;
        }
        world_dir(v, v->map, ark);
        world_file(ark, v->map, ark);
        if (!wait_still(ark)) return fail(v, "No backup was made, because the world's file did not settle.");
    }
    return make_backup(v, v->why, v->map);
}

/* The world of now is backed up whole first, and only leaves its place once
 * the old one is there in full. */
static int bring_back(Vault *v) {
    wchar_t from[PATH_CAP], world[PATH_CAP], fresh[PATH_CAP], aside[PATH_CAP], name[64], ark[PATH_CAP];
    Backup b;
    memset(&b, 0, sizeof b);
    snprintf(b.folder, sizeof b.folder, "%s", v->restore);
    find_map(v->store, &b);
    if (!b.map[0]) return fail(v, "That backup holds no world.");
    if (make_backup(v, BACKUP_BEFORE_RESTORE, b.map) == WENT_WRONG) return WENT_WRONG;

    widen(v->restore, name, 64);
    below(from, v->store, name);
    path_join(from, from, L"\\SavedArks\\");
    widen(b.map, name, 64);
    path_join(from, from, name);
    world_file(from, b.map, ark);
    if (!path_exists(ark)) return fail(v, "That backup holds no world.");
    world_dir(v, b.map, world);
    path_join(fresh, world, L".restoring");
    path_join(aside, world, L".replaced");
    if ((path_exists(fresh) && !remove_dir(fresh)) || (path_exists(aside) && !remove_dir(aside)) || !copy_dir(from, fresh, 1)) {
        return fail(v, "The backup could not be copied back. The world is as it was.");
    }
    if (path_exists(world) && !MoveFileW(world, aside)) {
        remove_dir(fresh);
        return fail(v, "The world's folder is in use. Close what uses it and try again. The world is as it was.");
    }
    if (!MoveFileW(fresh, world)) {
        MoveFileW(aside, world);
        return fail(v, "The backup could not be put in place. The world is as it was.");
    }
    if (path_exists(aside)) remove_dir(aside);
    snprintf(v->text, sizeof v->text, "The %s world of %.10s %.2s:%.2s is back.", b.map, v->restore, v->restore + 11, v->restore + 14);
    return WENT_WELL;
}

static void run(Vault *v) {
    v->text[0] = 0;
    v->result = v->restore[0] ? bring_back(v) : save_and_back_up(v);
}

static DWORD WINAPI work(LPVOID given) {
    Vault *v = (Vault *)given;
    run(v);
    InterlockedExchange(&v->state, STATE_DONE);
    return 0;
}

/* ---- public ---------------------------------------------------------- */

static void prepare(Server *s, BackupWhy why, const char *restore) {
    Vault *v = vault_of(s);
    v->why = why;
    v->live = s->state == SERVER_RUNNING;
    v->port = s->started_rcon_port;
    v->keep = s->backup_keep;
    snprintf(v->password, sizeof v->password, "%s", core_password(s));
    snprintf(v->map, sizeof v->map, "%s", (v->live || why == BACKUP_STOP) && s->started_map[0] ? s->started_map : s->map);
    snprintf(v->restore, sizeof v->restore, "%s", restore);
    core_saved_dir(s, v->saved);
    core_backup_dir(s, v->store);
}

static int begin(Server *s, BackupWhy why, const char *restore) {
    Vault *v = vault_of(s);
    if (v->state != STATE_NONE) return 0;
    prepare(s, why, restore);
    snprintf(v->status, sizeof v->status, "%s", restore[0] ? "Bringing the world back..." : "Making a backup...");
    v->state = STATE_WORKING;
    v->thread = CreateThread(NULL, 0, work, v, 0, NULL);
    if (!v->thread) { v->state = STATE_NONE; return 0; }
    return 1;
}

int backup_now(Server *s, BackupWhy why) { return begin(s, why, ""); }

int backup_restore(Server *s, const char *folder) {
    if (s->state == SERVER_RUNNING) return 0;
    return begin(s, BACKUP_BEFORE_RESTORE, folder);
}

static void finished(Server *s, Vault *v) {
    char line[320];
    SecureZeroMemory(v->password, sizeof v->password);
    snprintf(v->status, sizeof v->status, "%s", v->text);
    v->listed_at = 0;
    if (v->result == NOT_NEEDED && v->why != BACKUP_MANUAL) return;
    snprintf(line, sizeof line, "%s", v->text);
    console_say(s, line, v->result == WENT_WRONG ? LOG_ERROR : LOG_OURS);
}

void backup_at_start(Server *s) {
    Vault *v = vault_of(s);
    if (v->state != STATE_NONE) return;
    prepare(s, BACKUP_START, "");
    run(v);
    finished(s, v);
}

const char *backup_tick(Server *s) {
    static char say[400];
    Vault *v = vault_of(s);
    const ULONGLONG now = GetTickCount64(), every = (ULONGLONG)s->backup_minutes * 60000;

    if (v->state == STATE_DONE) {
        WaitForSingleObject(v->thread, INFINITE);
        CloseHandle(v->thread);
        v->state = STATE_NONE;
        finished(s, v);
        v->due = now + (v->result == WENT_WRONG && every > 300000 ? 300000 : every);
        if (v->result == WENT_WELL) v->played = 0;
        if (v->why == BACKUP_MANUAL || v->restore[0] || (v->result == WENT_WRONG && v->why == BACKUP_STOP)) {
            snprintf(say, sizeof say, "%s", v->text);
            return v->result == WENT_WELL && !v->restore[0] ? NULL : say;
        }
        return NULL;
    }
    if (v->state != STATE_NONE) return NULL;
    if (s->state != SERVER_RUNNING || !s->ours || !s->backup_on || !console_ready(s)) { v->due = 0; return NULL; }
    if (console_players(s) != 0) v->played = 1;     /* or it is not known */
    if (!v->due || v->due > now + every) v->due = now + every;
    if (now < v->due) return NULL;
    if (!v->played) {
        snprintf(v->status, sizeof v->status, "Nobody has played since the last backup, so there was no new one.");
        v->due = now + every;
        return NULL;
    }
    backup_now(s, BACKUP_AUTO);
    return NULL;
}

void backup_reset(const Server *s) {
    Vault *v = vault_of(s);
    v->status[0] = 0;
    v->due = v->listed_at = 0;
    v->played = v->count = 0;
}

void backup_leave(void) {
    int i;
    for (i = 0; i < SERVER_LIMIT; i++) if (g_vaults[i] && g_vaults[i]->state == STATE_WORKING) WaitForSingleObject(g_vaults[i]->thread, INFINITE);
}
