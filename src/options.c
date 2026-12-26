/* Every gameplay setting, and the servers' own .ini files that they live in. */
#define WIN32_LEAN_AND_MEAN
#ifndef _CRT_SECURE_NO_WARNINGS
#  define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "launcher.h"
#include "options_table.h"

enum { FILE_SIZE_LIMIT = 16 * 1024 * 1024 };

/* By OptionFile. */
static const char *const SECTIONS[3] = { "[ServerSettings]", "[MessageOfTheDay]", "[/script/shootergame.shootergamemode]" };

static Option g_options[OPTION_LIMIT];
static int    g_count;

/* A whole file as UTF-8 text, and how it was stored. */
typedef enum Encoding { ENC_BYTES, ENC_UTF16 } Encoding;
typedef struct Text {
    char    *s;
    size_t   n, cap;
    Encoding enc;
    int      failed;        /* out of memory at some point */
} Text;

/* ---- the list -------------------------------------------------------- */

static char *keep(const char *text) {
    const size_t n = strlen(text) + 1;
    char *mine = (char *)malloc(n);
    if (mine) memcpy(mine, text, n);
    return mine;
}

static int is_upper(char c) { return c >= 'A' && c <= 'Z'; }
static int is_lower(char c) { return c >= 'a' && c <= 'z'; }

/* "BabyMatureSpeedMultiplier" reads better as "Baby mature speed multiplier". */
static void spell_out(const char *key, char *out, size_t cap) {
    size_t n = 0, i = 0;
    if (key[0] == 'b' && is_upper(key[1])) i = 1;
    for (; key[i] && n + 3 < cap; i++) {
        const char c = key[i];
        if (!strncmp(key + i, "PvP", 3) || !strncmp(key + i, "PvE", 3)) {
            if (n + 5 >= cap) break;
            if (n) out[n++] = ' ';
            memcpy(out + n, key + i, 3);
            n += 3;
            i += 2;
            continue;
        }
        if (c == '_') continue;
        if (n && is_upper(c) && (!is_upper(key[i - 1]) || is_lower(key[i + 1]))) {
            out[n++] = ' ';
            out[n++] = is_lower(key[i + 1]) ? (char)(c + 32) : c;
        } else {
            out[n] = n ? c : (char)(is_lower(c) ? c - 32 : c);
            n++;
        }
    }
    out[n] = 0;
}

static void add_stats(const char *key, const char *what, const char *hint, const char *const normal[12]) {
    static const char *const STATS[12] = { "health", "stamina", "torpidity", "oxygen", "food", "water", "temperature",
                                           "weight", "melee damage", "movement speed", "fortitude", "crafting speed" };
    int i;
    for (i = 0; i < 12 && g_count < OPTION_LIMIT; i++) {
        char text[128];
        Option *o = &g_options[g_count++];
        memset(o, 0, sizeof *o);
        o->file = FILE_GAME;
        o->kind = KIND_NUMBER;
        o->group = option_group_count() - 1;
        o->normal = normal[i];
        o->hint = hint;
        snprintf(text, sizeof text, "%s[%d]", key, i);
        o->key = keep(text);
        snprintf(text, sizeof text, "%s: %s", what, STATS[i]);
        o->label = keep(text);
    }
}

void options_init(void) {
    static const char *const ONES[12]     = { "1", "1", "1", "1", "1", "1", "1", "1", "1", "1", "1", "1" };
    static const char *const TAMED[12]    = { "0.2", "1", "1", "1", "1", "1", "1", "1", "0.17", "1", "1", "1" };
    static const char *const ADD[12]      = { "0.14", "1", "1", "1", "1", "1", "1", "1", "0.14", "1", "1", "1" };
    static const char *const AFFINITY[12] = { "0.44", "1", "1", "1", "1", "1", "1", "1", "0.44", "1", "1", "1" };
    static const char *const MUTAGEN[12]  = { "5", "5", "0", "0", "0", "0", "0", "5", "5", "0", "0", "0" };
    static const char *const BRED[12]     = { "", "", "", "", "", "", "", "", "", "", "", "" };
    size_t i;

    g_count = 0;
    for (i = 0; i < sizeof TABLE / sizeof TABLE[0]; i++) {
        Option *o = &g_options[g_count++];
        char text[128];
        *o = TABLE[i];
        o->popular = o->label != NULL;
        if (o->label) continue;
        spell_out(o->key, text, sizeof text);
        o->label = keep(text);
    }
    add_stats("PerLevelStatsMultiplier_Player", "Player", "How much a level in this gives a player.", ONES);
    add_stats("PerLevelStatsMultiplier_DinoTamed", "Tamed", "How much a level in this gives a tamed creature.", TAMED);
    add_stats("PerLevelStatsMultiplier_DinoTamed_Add", "Tamed, at once", "How much of this a creature gains when it is tamed.", ADD);
    add_stats("PerLevelStatsMultiplier_DinoTamed_Affinity", "Tamed, by effectiveness", "How much taming effectiveness adds to this.", AFFINITY);
    add_stats("PerLevelStatsMultiplier_DinoWild", "Wild", "How much a level in this gives a wild creature.", ONES);
    add_stats("PlayerBaseStatMultipliers", "Player at level 1", "How much of this players start with.", ONES);
    add_stats("MutagenLevelBoost", "Mutagen", "Levels that mutagen adds to this for a creature that was wild.", MUTAGEN);
    add_stats("MutagenLevelBoost_Bred", "Mutagen, bred", "Levels that mutagen adds to this for a creature that was bred.", BRED);
}

int option_count(void) { return g_count; }
const Option *option_get(int i) { return &g_options[i]; }
int option_group_count(void) { return (int)(sizeof GROUPS / sizeof GROUPS[0]); }
const char *option_group(int i) { return GROUPS[i]; }

/* ---- text ------------------------------------------------------------ */

/* Put `n` bytes in place of the `gone` bytes at `at`. */
static void splice(Text *t, size_t at, size_t gone, const char *add, size_t n) {
    const size_t need = t->n - gone + n + 1;
    if (t->failed) return;
    if (need > t->cap) {
        char *more = (char *)realloc(t->s, need + 1024);
        if (!more) { t->failed = 1; return; }
        t->s = more;
        t->cap = need + 1024;
    }
    memmove(t->s + at + n, t->s + at + gone, t->n - at - gone);
    memcpy(t->s + at, add, n);
    t->n = t->n - gone + n;
    t->s[t->n] = 0;
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static int same(const char *a, size_t n, const char *b) {
    size_t i;
    for (i = 0; i < n; i++) if (!b[i] || lower(a[i]) != lower(b[i])) return 0;
    return b[n] == 0;
}

typedef struct Line { size_t from, to, next; } Line;    /* without its blanks and line end, and the line after it */

static Line line_at(const Text *t, size_t at) {
    Line l;
    l.from = at;
    while (at < t->n && t->s[at] != '\n') at++;
    l.next = at < t->n ? at + 1 : at;
    l.to = at;
    while (l.to > l.from && (t->s[l.to - 1] == '\r' || t->s[l.to - 1] == ' ' || t->s[l.to - 1] == '\t')) l.to--;
    while (l.from < l.to && (t->s[l.from] == ' ' || t->s[l.from] == '\t')) l.from++;
    return l;
}

/* Where the text begins, behind the mark that some editors put first. */
static size_t text_start(const Text *t) { return t->n >= 3 && !memcmp(t->s, "\xEF\xBB\xBF", 3) ? 3 : 0; }

/* The value of `key` on this line, as a line of its own, or 0. */
static int value_of(const Text *t, Line l, const char *key, Line *value) {
    size_t eq = l.from, end;
    while (eq < l.to && t->s[eq] != '=') eq++;
    if (eq == l.to) return 0;
    end = eq;
    while (end > l.from && (t->s[end - 1] == ' ' || t->s[end - 1] == '\t')) end--;
    if (!same(t->s + l.from, end - l.from, key)) return 0;
    value->from = eq + 1;
    value->to = l.to;
    value->next = l.next;
    while (value->from < value->to && (t->s[value->from] == ' ' || t->s[value->from] == '\t')) value->from++;
    return 1;
}

/* ---- files ----------------------------------------------------------- */

static void text_free(Text *t) { free(t->s); memset(t, 0, sizeof *t); }

/* 1: read, 0: there is no such file, -1: it could not be read. */
static int load(Text *t, const wchar_t *path) {
    HANDLE f;
    LARGE_INTEGER size;
    DWORD got = 0;
    char *raw;

    memset(t, 0, sizeof *t);
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        const DWORD why = GetLastError();
        return why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND ? 0 : -1;
    }
    if (!GetFileSizeEx(f, &size) || size.QuadPart > FILE_SIZE_LIMIT) { CloseHandle(f); return -1; }
    raw = (char *)malloc((size_t)size.QuadPart + 2);
    if (!raw || !ReadFile(f, raw, (DWORD)size.QuadPart, &got, NULL) || got != (DWORD)size.QuadPart) {
        free(raw);
        CloseHandle(f);
        return -1;
    }
    CloseHandle(f);
    raw[got] = 0;
    if (got >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE) {
        /* The server stores the file this way when a name in it needs it. */
        const int wide = (int)((got - 2) / 2);
        const int n = wide ? WideCharToMultiByte(CP_UTF8, 0, (const wchar_t *)(raw + 2), wide, NULL, 0, NULL, NULL) : 0;
        t->enc = ENC_UTF16;
        t->s = (char *)malloc((size_t)n + 1);
        if (!t->s || (wide && !n)) { free(raw); text_free(t); return -1; }
        if (n) WideCharToMultiByte(CP_UTF8, 0, (const wchar_t *)(raw + 2), wide, t->s, n, NULL, NULL);
        t->s[n] = 0;
        t->n = (size_t)n;
        t->cap = (size_t)n + 1;
        free(raw);
        return 1;
    }
    t->s = raw;
    t->n = got;
    t->cap = (size_t)got + 2;
    return 1;
}

static int write_all(const wchar_t *path, const void *head, DWORD head_n, const void *data, DWORD n) {
    const HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD done = 0;
    int good = 1;
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (head_n) good = WriteFile(f, head, head_n, &done, NULL) && done == head_n;
    if (good && n) good = WriteFile(f, data, n, &done, NULL) && done == n;
    if (!CloseHandle(f)) good = 0;
    return good;
}

/* Written beside the file first, so that a failure leaves the old one whole. */
static int store(const Text *t, const wchar_t *path, int had_file) {
    wchar_t fresh[PATH_CAP], backup[PATH_CAP];
    int good;

    path_join(fresh, path, L".new");
    path_join(backup, path, L".bak");
    if (t->enc == ENC_UTF16) {
        const int wide = MultiByteToWideChar(CP_UTF8, 0, t->s, (int)t->n, NULL, 0);
        wchar_t *w = (wchar_t *)malloc(((size_t)wide + 1) * sizeof *w);
        if (!w) return 0;
        MultiByteToWideChar(CP_UTF8, 0, t->s, (int)t->n, w, wide);
        good = write_all(fresh, "\xFF\xFE", 2, w, (DWORD)((size_t)wide * sizeof *w));
        free(w);
    } else {
        good = write_all(fresh, NULL, 0, t->s, (DWORD)t->n);
    }
    if (good && had_file) good = CopyFileW(path, backup, FALSE) != 0;
    if (good) good = MoveFileExW(fresh, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!good) DeleteFileW(fresh);
    return good;
}

/* ---- values ---------------------------------------------------------- */

static int whole_number(const char *text, double *out) {
    char *end;
    if (!*text) return 0;
    *out = strtod(text, &end);
    return end != text && !*end;
}

int option_same(const char *a, const char *b) {
    double x, y;
    if (whole_number(a, &x) && whole_number(b, &y)) {
        /* ARK writes what it holds as a float, so 0.05 comes back as 0.0500000007. */
        const double apart = x > y ? x - y : y - x, size = (x < 0 ? -x : x) + (y < 0 ? -y : y);
        return apart <= size * 0.00000005;
    }
    return same(a, strlen(a), b);
}

/* In a text, capitals count, and "007" is not "7". */
static int same_value(const Option *o, const char *a, const char *b) {
    return o->kind == KIND_TEXT ? !strcmp(a, b) : option_same(a, b);
}

int option_find(const char *key) {
    int i;
    for (i = 0; i < g_count; i++) if (same(key, strlen(key), g_options[i].key)) return i;
    return -1;
}

int option_changed(const Server *s, int i) {
    return s->value[i][0] && !option_same(s->value[i], g_options[i].normal);
}

void option_set(Server *s, int i, const char *text) {
    if (!strcmp(s->value[i], text)) return;
    snprintf(s->value[i], VALUE_CAP, "%s", text);
    s->touched[i] = 1;
}

/* Without zeros at the end that say nothing. */
static void number_text(char *out, size_t cap, double v, int whole) {
    char *p;
    snprintf(out, cap, whole ? "%.0f" : v > -1000 && v < 1000 ? "%.9f" : "%.6f", v);
    if (!strchr(out, '.')) return;
    p = out + strlen(out);
    while (p[-1] == '0') *--p = 0;
    if (p[-1] == '.') p[-1] = 0;
}

void option_set_number(Server *s, int i, double v) {
    char text[64];
    if (!(v > -1e15 && v < 1e15)) return;
    number_text(text, sizeof text, v, g_options[i].kind == KIND_WHOLE);
    option_set(s, i, text);
}

void option_tidy(Server *s, int i) {
    double v;
    char text[VALUE_CAP];
    size_t n, from = 0;
    snprintf(text, sizeof text, "%s", s->value[i]);
    n = strlen(text);
    while (n && (text[n - 1] == ' ' || text[n - 1] == '\t')) text[--n] = 0;
    while (text[from] == ' ' || text[from] == '\t') from++;
    if (g_options[i].kind == KIND_TEXT || g_options[i].kind == KIND_SWITCH) { option_set(s, i, text + from); return; }
    if (!whole_number(text + from, &v) || !(v > -1e15 && v < 1e15)) option_set(s, i, "");
    else if (s->touched[i]) option_set_number(s, i, v);
}

/* ---- how the files spell values ---------------------------------------- */

/* ARK takes // for the start of a comment, except in quotes. */
static void spell(const Option *o, const char *value, char *out, size_t cap) {
    const size_t n = strlen(value);
    size_t k = 0;
    if (o->kind != KIND_TEXT || (value[0] != '"' && !strstr(value, "//")) || (n > 1 && value[0] == '"' && strchr(value + 1, '"') == value + n - 1)) {
        snprintf(out, cap, "%s", value);
        return;
    }
    out[k++] = '"';
    for (; *value && k + 4 < cap; value++) {
        if (*value == '"' || *value == '\\') out[k++] = '\\';
        out[k++] = *value;
    }
    out[k++] = '"';
    out[k] = 0;
}

/* The other way round, in place. Numbers lose the digits that only come from
 * ARK's rounding, and switches are either True or False. */
static void unspell(const Option *o, char *text) {
    const size_t n = strlen(text);
    double v;
    if (o->kind == KIND_TEXT) {
        size_t i = 1, k = 0;
        if (n < 2 || text[0] != '"') return;
        while (i < n && text[i] != '"') i += text[i] == '\\' ? 2 : 1;
        if (i != n - 1) return;             /* more than one piece in quotes: leave it */
        for (i = 1; i < n - 1; i++) {
            if (text[i] == '\\' && (text[i + 1] == '\\' || text[i + 1] == '"')) i++;
            text[k++] = text[i];
        }
        text[k] = 0;
    } else if (o->kind == KIND_SWITCH) {
        if (same(text, n, "1") || same(text, n, "yes") || same(text, n, "on")) snprintf(text, VALUE_CAP, "True");
        else if (same(text, n, "0") || same(text, n, "no") || same(text, n, "off")) snprintf(text, VALUE_CAP, "False");
    } else if (n > 9 && whole_number(text, &v) && v > -1e6 && v < 1e6) {
        char brief[64];
        int digits;
        for (digits = 1; digits < 10; digits++) {
            snprintf(brief, sizeof brief, "%.*g", digits, v);
            if ((float)atof(brief) == (float)v) break;
        }
        if (digits < 10 && !strchr(brief, 'e')) snprintf(text, VALUE_CAP, "%s", brief);
    }
}

/* ---- reading and writing ---------------------------------------------- */

static int is_header(const Text *t, Line l) { return l.from < l.to && t->s[l.from] == '['; }

/* The option of `file` that this line sets, or -1. */
static int option_on(const Text *t, Line l, int file, Line *value) {
    int i;
    for (i = 0; i < g_count; i++) if ((int)g_options[i].file == file && value_of(t, l, g_options[i].key, value)) return i;
    return -1;
}

/* The lines of Game.ini that no option stands for. False when they do not fit. */
static int gather_more(const Text *t, char *out, size_t cap) {
    size_t at = text_start(t), n = 0;
    int inside = 0;
    out[0] = 0;
    while (at < t->n) {
        const Line l = line_at(t, at);
        Line v;
        at = l.next;
        if (is_header(t, l)) { inside = same(t->s + l.from, l.to - l.from, SECTIONS[FILE_GAME]); continue; }
        if (!inside || l.from == l.to || option_on(t, l, FILE_GAME, &v) >= 0) continue;
        if (n + (l.to - l.from) + 2 > cap) { out[0] = 0; return 0; }
        memcpy(out + n, t->s + l.from, l.to - l.from);
        n += l.to - l.from;
        out[n++] = '\n';
        out[n] = 0;
    }
    return 1;
}

static void read_section(Server *s, const Text *t, int file) {
    size_t at = text_start(t);
    int inside = 0, i;
    for (i = 0; i < g_count; i++) if ((int)g_options[i].file == file && !s->touched[i]) s->value[i][0] = 0;
    while (at < t->n) {
        const Line l = line_at(t, at);
        Line v;
        at = l.next;
        if (is_header(t, l)) { inside = same(t->s + l.from, l.to - l.from, SECTIONS[file]); continue; }
        if (!inside || (i = option_on(t, l, file, &v)) < 0 || s->touched[i]) continue;
        if (v.to - v.from >= VALUE_CAP) continue;       /* left alone when writing, too */
        memcpy(s->value[i], t->s + v.from, v.to - v.from);
        s->value[i][v.to - v.from] = 0;
        unspell(&g_options[i], s->value[i]);
    }
}

/* `end` comes after the files' names. */
static void read_files(Server *s, const wchar_t *config_dir, const wchar_t *end) {
    wchar_t path[PATH_CAP];
    Text t;
    path_join(path, config_dir, L"\\GameUserSettings.ini");
    path_join(path, path, end);
    if (load(&t, path) == 1) {
        read_section(s, &t, FILE_SETTINGS);
        read_section(s, &t, FILE_MESSAGE);
        text_free(&t);
    }
    path_join(path, config_dir, L"\\Game.ini");
    path_join(path, path, end);
    if (load(&t, path) == 1) {
        read_section(s, &t, FILE_GAME);
        if (!s->more_touched) s->more_too_long = !gather_more(&t, s->more, sizeof s->more);
        text_free(&t);
    }
}

void options_read(Server *s, const wchar_t *config_dir) { read_files(s, config_dir, L""); }

/* ---- what the server was started with ----------------------------------- */

static const wchar_t *const FILES[2] = { L"\\GameUserSettings.ini", L"\\Game.ini" };
static const wchar_t KEPT[] = L".started";

void options_keep(const wchar_t *config_dir) {
    int i;
    for (i = 0; i < 2; i++) {
        wchar_t path[PATH_CAP], kept[PATH_CAP];
        path_join(path, config_dir, FILES[i]);
        path_join(kept, path, KEPT);
        if (!CopyFileW(path, kept, FALSE)) DeleteFileW(kept);
    }
}

static int has_key(const char *lines, const char *key, size_t n) {
    while (*lines) {
        const size_t len = strcspn(lines, "\n"), k = strcspn(lines, "=\n");
        size_t i = 0;
        while (i < n && i < k && lower(lines[i]) == lower(key[i])) i++;
        if (i == n && i == k) return 1;
        lines += len + (lines[len] == '\n');
    }
    return 0;
}

static int has_line(const char *lines, const char *line, size_t n) {
    while (*lines) {
        const size_t len = strcspn(lines, "\n");
        if (len == n && !memcmp(lines, line, n)) return 1;
        lines += len + (lines[len] == '\n');
    }
    return 0;
}

/* The lines from before, and those of now with other names. */
static int more_back(Server *s, const Server *was) {
    const char *p;
    size_t n = strlen(was->more);
    char *all;
    int lost = 0;
    if (s->more_touched || s->more_too_long || was->more_too_long) return 0;
    for (p = was->more; *p; p += strcspn(p, "\n") + 1) lost |= !has_line(s->more, p, strcspn(p, "\n"));
    if (!lost) return 0;
    all = (char *)malloc(n + strlen(s->more) + 1);
    if (!all) return 0;
    memcpy(all, was->more, n);
    for (p = s->more; *p;) {
        const size_t len = strcspn(p, "\n") + 1;
        if (!has_key(was->more, p, strcspn(p, "=\n"))) { memcpy(all + n, p, len); n += len; }
        p += len;
    }
    all[n] = 0;
    lost = n < sizeof s->more;
    if (lost) { memcpy(s->more, all, n + 1); s->more_touched = 1; }
    free(all);
    return lost;
}

static int written_at(const wchar_t *path, ULONGLONG *when) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &d)) return 0;
    *when = (ULONGLONG)d.ftLastWriteTime.dwHighDateTime << 32 | d.ftLastWriteTime.dwLowDateTime;
    return 1;
}

int options_restore(Server *s, const wchar_t *config_dir, const wchar_t *log) {
    const ULONGLONG LATER = 50000000;       /* 5 seconds. ARK writes its files just before it closes the log */
    wchar_t path[2][PATH_CAP], kept[2][PATH_CAP];
    ULONGLONG ended, when;
    int by_ark[2], i, count = 0;
    Server *was;

    for (i = 0; i < 2; i++) {
        path_join(path[i], config_dir, FILES[i]);
        path_join(kept[i], path[i], KEPT);
        by_ark[i] = path_exists(kept[i]) && written_at(log, &ended) && written_at(path[i], &when) && when < ended + LATER;
    }
    was = by_ark[0] || by_ark[1] ? (Server *)calloc(1, sizeof *was) : NULL;
    if (was) {
        read_files(was, config_dir, KEPT);
        for (i = 0; i < g_count; i++) {
            const Option *o = &g_options[i];
            /* The message can be set by an admin in the game, so ARK's is the newer one. */
            if ((o->file != FILE_SETTINGS && o->file != FILE_GAME) || !by_ark[o->file == FILE_GAME]) continue;
            if (s->touched[i] || !was->value[i][0] || same_value(o, s->value[i], was->value[i])) continue;
            option_set(s, i, was->value[i]);
            count++;
        }
        if (by_ark[1]) count += more_back(s, was);
        free(was);
    }
    for (i = 0; i < 2; i++) DeleteFileW(kept[i]);
    return count;
}

/* Put text in at the start of a section, and make the section if there is none. */
static void put_in_section(Text *t, const char *section, const char *text) {
    size_t at = text_start(t);
    char head[128];
    while (at < t->n) {
        const Line l = line_at(t, at);
        at = l.next;
        if (!is_header(t, l) || !same(t->s + l.from, l.to - l.from, section)) continue;
        if (t->s[l.next - 1] != '\n') { splice(t, t->n, 0, "\r\n", 2); at = t->n; }
        splice(t, at, 0, text, strlen(text));
        return;
    }
    snprintf(head, sizeof head, "%s%s\r\n", t->n == text_start(t) ? "" : t->s[t->n - 1] == '\n' ? "\r\n" : "\r\n\r\n", section);
    splice(t, t->n, 0, head, strlen(head));
    splice(t, t->n, 0, text, strlen(text));
}

/* ARK writes the join password it was started with into its file, and goes on
 * asking for that one when a later start names none. */
static const char PASSWORD_KEY[] = "ServerPassword";
static const char MODS_KEY[] = "ActiveMods";

static void drop_setting(Text *t, const char *key) {
    size_t at = text_start(t);
    int inside = 0;
    while (at < t->n && !t->failed) {
        const Line l = line_at(t, at);
        Line v;
        if (is_header(t, l)) inside = same(t->s + l.from, l.to - l.from, SECTIONS[FILE_SETTINGS]);
        else if (inside && value_of(t, l, key, &v)) { splice(t, at, l.next - at, "", 0); continue; }
        at = l.next;
    }
}

void options_password(const wchar_t *config_dir, char *out, size_t cap) {
    wchar_t path[PATH_CAP];
    size_t at;
    int inside = 0;
    Text t;
    out[0] = 0;
    path_join(path, config_dir, L"\\GameUserSettings.ini");
    if (load(&t, path) != 1) return;
    for (at = text_start(&t); at < t.n;) {
        const Line l = line_at(&t, at);
        Line v;
        at = l.next;
        if (is_header(&t, l)) { inside = same(t.s + l.from, l.to - l.from, SECTIONS[FILE_SETTINGS]); continue; }
        if (!inside || !value_of(&t, l, PASSWORD_KEY, &v) || v.to - v.from >= cap) continue;
        memcpy(out, t.s + v.from, v.to - v.from);
        out[v.to - v.from] = 0;
    }
    text_free(&t);
}

/* Only what was touched here, so that nothing else in the file can get lost.
 * Lines that say the same already stay as they are written. */
static void write_section(const Server *s, Text *t, int file) {
    static char found[OPTION_LIMIT];
    size_t at = text_start(t);
    int inside = 0, i;

    memset(found, 0, sizeof found);
    while (at < t->n && !t->failed) {
        Line l = line_at(t, at), v;
        if (is_header(t, l)) {
            inside = same(t->s + l.from, l.to - l.from, SECTIONS[file]);
        } else if (inside && (i = option_on(t, l, file, &v)) >= 0 && s->touched[i]) {
            char want[VALUE_CAP * 2 + 4], now[VALUE_CAP];
            spell(&g_options[i], s->value[i], want, sizeof want);
            found[i] = 1;
            if (!*want) { splice(t, at, l.next - at, "", 0); continue; }
            now[0] = 0;
            if (v.to - v.from < VALUE_CAP) {
                memcpy(now, t->s + v.from, v.to - v.from);
                now[v.to - v.from] = 0;
            }
            if (!same_value(&g_options[i], now, want)) {
                splice(t, v.from, v.to - v.from, want, strlen(want));
                l = line_at(t, at);
            }
        }
        at = l.next;
    }
    for (i = g_count - 1; i >= 0 && !t->failed; i--) {
        char want[VALUE_CAP * 2 + 4], line[sizeof want + 128];
        if ((int)g_options[i].file != file || found[i] || !s->touched[i] || !s->value[i][0]) continue;
        spell(&g_options[i], s->value[i], want, sizeof want);
        snprintf(line, sizeof line, "%s=%s\r\n", g_options[i].key, want);
        put_in_section(t, SECTIONS[file], line);
    }
}

/* Make the lines that no option stands for the ones in s->more. */
static void write_more(const Server *s, Text *t) {
    static char now[MORE_CAP];
    Text add;
    size_t at;
    const char *p = s->more;
    int inside = 0;

    memset(&add, 0, sizeof add);
    splice(&add, 0, 0, "", 0);
    while (*p) {
        const size_t n = strcspn(p, "\r\n");
        if (n) { splice(&add, add.n, 0, p, n); splice(&add, add.n, 0, "\n", 1); }
        p += n;
        p += strspn(p, "\r\n");
    }
    if (add.failed) { t->failed = 1; text_free(&add); return; }
    if (!gather_more(t, now, sizeof now) || !strcmp(now, add.s)) { text_free(&add); return; }

    at = text_start(t);
    while (at < t->n && !t->failed) {
        const Line l = line_at(t, at);
        Line v;
        if (is_header(t, l)) inside = same(t->s + l.from, l.to - l.from, SECTIONS[FILE_GAME]);
        else if (inside && l.from < l.to && option_on(t, l, FILE_GAME, &v) < 0) { splice(t, at, l.next - at, "", 0); continue; }
        at = l.next;
    }
    for (at = 0; at < add.n; at++) if (add.s[at] == '\n') { splice(&add, at, 1, "\r\n", 2); at++; }
    if (add.failed) t->failed = 1;
    else if (add.n) put_in_section(t, SECTIONS[FILE_GAME], add.s);
    text_free(&add);
}

static int write_file(const Server *s, const wchar_t *path, int game) {
    Text t, before;
    const int had = load(&t, path);
    int good = 1;

    if (had < 0) return 0;
    memset(&before, 0, sizeof before);
    splice(&before, 0, 0, t.s ? t.s : "", t.n);
    if (!t.s) splice(&t, 0, 0, "", 0);
    if (game) {
        write_section(s, &t, FILE_GAME);
        if (s->more_touched) write_more(s, &t);
    } else {
        write_section(s, &t, FILE_SETTINGS);
        write_section(s, &t, FILE_MESSAGE);
        /* Without a join password there must be none in the file either, and
         * mods that were taken off the list must not come back from there. */
        if (!s->join_password[0]) drop_setting(&t, PASSWORD_KEY);
        if (s->started_mods[0] && strcmp(s->started_mods, s->mods)) drop_setting(&t, MODS_KEY);
    }
    if (t.failed || before.failed) good = 0;
    else if (t.n != before.n || memcmp(t.s, before.s, t.n)) good = store(&t, path, had);
    text_free(&t);
    text_free(&before);
    return good;
}

int option_take(Server *s, const char *text, size_t n) {
    char value[VALUE_CAP];
    Text t;
    Line l, v;
    int file;
    memset(&t, 0, sizeof t);
    t.s = (char *)text;                     /* only looked at */
    t.n = n;
    l = line_at(&t, 0);
    for (file = FILE_SETTINGS; file <= FILE_GAME; file++) {
        const int i = option_on(&t, l, file, &v);
        if (i < 0 || v.to - v.from >= VALUE_CAP) continue;
        memcpy(value, text + v.from, v.to - v.from);
        value[v.to - v.from] = 0;
        unspell(&g_options[i], value);
        option_set(s, i, value);
        return 1;
    }
    return 0;
}

/* A line that a control stands for belongs there. Beside it, the line would
 * be a second one with the same name, or be in the wrong file. */
static void sort_more(Server *s) {
    char *p = s->more, *out = s->more;
    while (*p) {
        const size_t n = strcspn(p, "\r\n"), blank = strspn(p, " \t"), len = n + (p[n] != 0);
        if (p[blank] != '[' && !option_take(s, p, n)) { memmove(out, p, len); out += len; }
        p += len;
    }
    *out = 0;
}

/* What is shown for a file that is gone has to go into the new one. */
static void touch_all(Server *s, const wchar_t *config_dir) {
    int gone[2], i;
    for (i = 0; i < 2; i++) {
        wchar_t path[PATH_CAP];
        path_join(path, config_dir, FILES[i]);
        gone[i] = !path_exists(path);
    }
    for (i = 0; i < g_count; i++) if (g_options[i].file != FILE_LAUNCH && gone[g_options[i].file == FILE_GAME] && s->value[i][0]) s->touched[i] = 1;
    if (gone[1] && s->more[0]) s->more_touched = 1;
}

int options_write(Server *s, const wchar_t *config_dir) {
    wchar_t path[PATH_CAP];
    const int level = option_find("OverrideOfficialDifficulty"), offset = option_find("DifficultyOffset");

    touch_all(s, config_dir);
    if (s->more_touched) sort_more(s);

    /* A level of its own only counts in full with the offset at 1. The server
     * may not take 1 for granted, so it has to be in the file. */
    path_join(path, config_dir, L"\\GameUserSettings.ini");
    if (level >= 0 && offset >= 0 && s->touched[level] && atof(s->value[level]) > 0 && !s->value[offset][0]) option_set(s, offset, "1.0");
    if (!write_file(s, path, 0)) return 0;
    path_join(path, config_dir, L"\\Game.ini");
    if (!write_file(s, path, 1)) return 0;
    memset(s->touched, 0, sizeof s->touched);
    s->more_touched = 0;
    return 1;
}
