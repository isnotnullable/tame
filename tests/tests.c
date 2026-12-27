/* Tests for everything behind the window. They run in a folder of their own
 * that begins with "ark-launcher-tests", with a stand-in for ARK's server, and
 * touch nothing outside it. build-tests.bat builds them, run-tests.bat runs them.
 *
 *   tests.exe            all of them
 *   tests.exe log run    only those with "log" or "run" in their name */
#define WIN32_LEAN_AND_MEAN
#ifndef _CRT_SECURE_NO_WARNINGS
#  define _CRT_SECURE_NO_WARNINGS
#endif
#include <winsock2.h>
#include <windows.h>
#include <windowsx.h>
#include <psapi.h>
#include <share.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "launcher.h"
#include "measure.h"

#define EXE    "server\\ShooterGame\\Binaries\\Win64\\ArkAscendedServer.exe"
#define SAVED  "server\\ShooterGame\\Saved\\"
#define CONFIG SAVED "Config\\WindowsServer\\"
#define GUS    CONFIG "GameUserSettings.ini"
#define GAME   CONFIG "Game.ini"
#define ISLAND SAVED "SavedArks\\TheIsland_WP\\"
#define WORLD  ISLAND "TheIsland_WP.ark"
#define LOG    SAVED "Logs\\ShooterGame.log"
#define OURS   "launcher-settings.ini"
#define GAME_SECTION "[/script/shootergame.shootergamemode]\r\n"

static char        g_root[MAX_PATH];
static const char *g_test = "setting up";
static int         g_failed, g_skipped, g_links_work;

/* ---- helpers --------------------------------------------------------- */

static void report(int line, const char *what) {
    printf("    FAILED at line %d: %s\n", line, what);
    fflush(stdout);
    g_failed++;
}
#define CHECK(x) do { if (!(x)) report(__LINE__, #x); } while (0)
#define NEED(x)  do { if (!(x)) { report(__LINE__, #x); return; } } while (0)

static const char *at(const char *rest) {
    static char text[8][MAX_PATH * 2];
    static int next;
    char *mine = text[next++ & 7];
    snprintf(mine, sizeof text[0], "%s%s", g_root, rest);
    return mine;
}

static void make_dirs(const char *path) {
    char dir[MAX_PATH * 2];
    size_t i;
    snprintf(dir, sizeof dir, "%s", path);
    for (i = strlen(g_root); dir[i]; i++) if (dir[i] == '\\') { dir[i] = 0; CreateDirectoryA(dir, NULL); dir[i] = '\\'; }
}

static void put_bytes(const char *rest, const void *data, size_t n) {
    const char *path = at(rest);
    FILE *f;
    make_dirs(path);
    f = fopen(path, "wb");
    if (!f) { report(__LINE__, rest); return; }
    fwrite(data, 1, n, f);
    fclose(f);
}

static void put(const char *rest, const char *text) { put_bytes(rest, text, strlen(text)); }

/* A whole file, to be freed. Never NULL. */
static char *get(const char *rest, size_t *size) {
    FILE *f = fopen(at(rest), "rb");
    char *text;
    size_t n = 0;
    long end = 0;
    if (f) { fseek(f, 0, SEEK_END); end = ftell(f); fseek(f, 0, SEEK_SET); }
    text = (char *)calloc(1, (size_t)end + 1);
    if (f) { n = fread(text, 1, (size_t)end, f); fclose(f); }
    if (size) *size = n;
    return text;
}

static int holds(const char *rest, const char *text) {
    char *all = get(rest, NULL);
    const int found = strstr(all, text) != NULL;
    free(all);
    return found;
}

static int is_exactly(const char *rest, const char *text) {
    char *all = get(rest, NULL);
    const int same = !strcmp(all, text);
    if (!same) printf("    %s is:\n%s\n", rest, all);
    free(all);
    return same;
}

static int there(const char *rest) { return GetFileAttributesA(at(rest)) != INVALID_FILE_ATTRIBUTES; }

/* Links go, and what they lead to stays. */
static void wipe(const char *dir) {
    char path[MAX_PATH * 2];
    WIN32_FIND_DATAA d;
    HANDLE find;
    snprintf(path, sizeof path, "%s\\*", dir);
    find = FindFirstFileA(path, &d);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (!strcmp(d.cFileName, ".") || !strcmp(d.cFileName, "..")) continue;
        snprintf(path, sizeof path, "%s\\%s", dir, d.cFileName);
        if (d.dwFileAttributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) { DeleteFileA(path); continue; }
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) wipe(path);
        RemoveDirectoryA(path);
    } while (FindNextFileA(find, &d));
    FindClose(find);
}

static void wipe_named(const char *rest) { wipe(at(rest)); RemoveDirectoryA(at(rest)); }

static void mode(const char *text) { SetEnvironmentVariableA("FAKE_MODE", text); }

/* Every process that runs from the test folder. */
static void kill_servers(void) {
    int i, k;
    core_look();
    for (i = 0; i < core_count(); i++) {
        const Server *s = core_server(i);
        for (k = 0; k < s->pid_count; k++) {
            const HANDLE p = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, s->pids[k]);
            if (!p) continue;
            TerminateProcess(p, 1);
            WaitForSingleObject(p, 5000);
            CloseHandle(p);
        }
    }
}

/* An installation with nothing but the stand-in, and no settings. */
static void fresh(void) {
    static const char *const GONE[] = { "servers", "backups", "cluster", "server\\ShooterGame\\Saved" };
    size_t i;
    kill_servers();
    core_leave();
    mode(NULL);
    for (i = 0; i < sizeof GONE / sizeof GONE[0]; i++) wipe_named(GONE[i]);
    DeleteFileA(at(OURS));
    DeleteFileA(at("launcher-settings.json"));
    DeleteFileA(at("admin-password.txt"));
    DeleteFileA(at("server\\ShooterGame\\players.txt"));
    DeleteFileA(at("server\\ShooterGame\\chat.txt"));
    put("server\\Engine\\engine.txt", "engine");
    put("server\\ShooterGame\\Content\\Maps\\map.txt", "map");
    put("server\\ShooterGame\\Plugins\\plugin.txt", "plugin");
    put("server\\ShooterGame\\Binaries\\Win64\\BattlEye\\be.dll", "be");
    put("server\\ShooterGame\\Binaries\\Win64\\logs\\own.txt", "own");
    put("server\\tier0_s64.dll", "tier");
}

/* The launcher, opened with these settings of its own. */
static Server *open_with(const char *settings) {
    if (settings) put(OURS, settings);
    core_init();
    return core_server(0);
}

static const char PLAIN[] = "[server 1]\r\nname=Test\r\nmap=TheIsland_WP\r\nport=37777\r\nrcon_port=37020\r\nadmin_password=testpw1\r\nbackup_on=0\r\n";

static void ticks(int ms) {
    const ULONGLONG end = GetTickCount64() + (ULONGLONG)ms;
    do { core_tick(); Sleep(20); } while (GetTickCount64() < end);
}

#define WAIT(x, ms) do { const ULONGLONG end_ = GetTickCount64() + (ms); while (!(x) && GetTickCount64() < end_) ticks(20); } while (0)

static int start_and_wait(Server *s) {
    const char *wrong = core_start(s);
    if (wrong) { printf("    could not start: %s\n", wrong); return 0; }
    WAIT(console_ready(s) && s->state == SERVER_RUNNING, 15000);
    Sleep(200);
    return console_ready(s) && s->state == SERVER_RUNNING;
}

static int log_holds(const Server *s, const char *text) {
    int i;
    for (i = 0; i < console_count(s); i++) if (strstr(console_line(s, i)->text, text)) return 1;
    return 0;
}

static void world(const char *text) { put(WORLD, text); }

static void set(Server *s, const char *key, const char *value) {
    const int i = option_find(key);
    if (i < 0) report(__LINE__, key);
    else option_set(s, i, value);
}

static const char *value(const Server *s, const char *key) {
    const int i = option_find(key);
    return i < 0 ? "no such option" : s->value[i];
}

static int write_options(Server *s) {
    wchar_t dir[PATH_CAP];
    core_saved_dir(s, dir);
    path_join(dir, dir, L"\\Config\\WindowsServer");
    path_make(dir);
    return options_write(s, dir);
}

/* ---- settings -------------------------------------------------------- */

static void test_settings_every_option(void) {
    Server *s = open_with(PLAIN);
    int i, k;
    CHECK(option_count() > 400);
    for (i = 0; i < option_count(); i++) {
        const Option *o = option_get(i);
        CHECK(o->key[0] && o->label[0] && o->hint[0]);
        CHECK(o->group >= 0 && o->group < option_group_count());
        for (k = 0; k < i; k++) if (option_same(option_get(k)->key, o->key)) report(__LINE__, o->key);
        option_set(s, i, o->kind == KIND_SWITCH ? "True" : o->kind == KIND_TEXT ? "some text" : "7");
    }
    CHECK(write_options(s));
    core_save_all();
    s = open_with(NULL);
    for (i = 0; i < option_count(); i++) {
        const Option *o = option_get(i);
        if (strcmp(s->value[i], o->kind == KIND_SWITCH ? "True" : o->kind == KIND_TEXT ? "some text" : "7")) report(__LINE__, o->key);
    }
}

static void test_settings_leave_the_rest_alone(void) {
    static const char BEFORE[] = "; a note\r\n[ServerSettings]\r\nXPMultiplier=1.0\r\nUnknownThing=5\r\n  TamingSpeedMultiplier = 2 \r\n\r\n"
                                 "[SessionSettings]\r\nSessionName=X\r\nXPMultiplier=99\r\n";
    static const char AFTER[]  = "; a note\r\n[ServerSettings]\r\nHarvestAmountMultiplier=4\r\nXPMultiplier=3\r\nUnknownThing=5\r\n\r\n"
                                 "[SessionSettings]\r\nSessionName=X\r\nXPMultiplier=99\r\n";
    Server *s;
    put(GUS, BEFORE);
    s = open_with(PLAIN);
    CHECK(!strcmp(value(s, "XPMultiplier"), "1.0"));
    CHECK(write_options(s));
    CHECK(is_exactly(GUS, BEFORE));             /* nothing was touched, so nothing changes */
    set(s, "XPMultiplier", "3");
    set(s, "HarvestAmountMultiplier", "4");
    set(s, "TamingSpeedMultiplier", "");
    CHECK(write_options(s));
    CHECK(is_exactly(GUS, AFTER));
    CHECK(is_exactly(GUS ".bak", BEFORE));
    CHECK(!there(GAME));                        /* and no file without need */
}

static void test_settings_edited_by_hand(void) {
    Server *s;
    put(GUS, "[ServerSettings]\r\nXPMultiplier=2\r\n");
    s = open_with(PLAIN);
    set(s, "TamingSpeedMultiplier", "5");
    core_save_all();
    put(GUS, "[ServerSettings]\r\nXPMultiplier=8\r\nTamingSpeedMultiplier=1\r\n");
    s = open_with(NULL);
    CHECK(!strcmp(value(s, "XPMultiplier"), "8"));
    CHECK(!strcmp(value(s, "TamingSpeedMultiplier"), "5"));     /* ours had not been written yet */
}

/* ARK keeps the last join password in its own file, and asks for it until it is
 * gone from there. */
static void test_settings_empty_join_password(void) {
    static const char BEFORE[] = "[ServerSettings]\r\nXPMultiplier=2\r\n serverpassword = old1234 \r\nServerAdminPassword=adm\r\nSpectatorPassword=spec\r\nServerPassword=old1234\r\n"
                                 "[Other]\r\nServerPassword=not ours\r\n";
    static const char AFTER[] = "[ServerSettings]\r\nXPMultiplier=2\r\nServerAdminPassword=adm\r\nSpectatorPassword=spec\r\n[Other]\r\nServerPassword=not ours\r\n";
    wchar_t dir[PATH_CAP];
    char found[PASSWORD_CAP];
    Server *s;
    int i;
    put(GUS, BEFORE);
    s = open_with(PLAIN);
    CHECK(is_exactly(GUS, BEFORE));             /* looking changes nothing */
    strcpy(s->join_password, "new1");
    CHECK(write_options(s) && is_exactly(GUS, BEFORE));     /* a new one goes with the command line */
    s->join_password[0] = 0;
    CHECK(write_options(s) && is_exactly(GUS, AFTER));
    CHECK(write_options(s) && is_exactly(GUS, AFTER));

    /* Every other server has a file of its own. */
    i = core_add(s);
    NEED(i == 1);
    s = core_server(1);
    core_saved_dir(s, dir);
    path_join(dir, dir, L"\\Config\\WindowsServer");
    path_make(dir);
    path_join(dir, dir, L"\\GameUserSettings.ini");
    {
        FILE *f = _wfopen(dir, L"wb");
        NEED(f != NULL);
        fputs(BEFORE, f);
        fclose(f);
    }
    core_saved_dir(s, dir);
    path_join(dir, dir, L"\\Config\\WindowsServer");
    options_password(dir, found, sizeof found);
    CHECK(!strcmp(found, "old1234"));
    s->join_password[0] = 0;
    CHECK(write_options(s));
    options_password(dir, found, sizeof found);
    CHECK(!found[0]);

    /* A server that had one before this launcher came keeps it. */
    put(GUS, BEFORE);
    remove(at(OURS));
    s = open_with(NULL);
    CHECK(!strcmp(s->join_password, "old1234"));
}

/* The same with a server that starts. */
static void test_run_empty_join_password(void) {
    Server *s = open_with(PLAIN);
    put(GUS, "[ServerSettings]\r\nServerPassword=old1234\r\nXPMultiplier=2\r\n");
    NEED(start_and_wait(s));
    CHECK(is_exactly(GUS, "[ServerSettings]\r\nXPMultiplier=2\r\n"));
    CHECK(!holds(SAVED "args.txt", "?ServerPassword="));
    console_stop(s);
    WAIT(s->state == SERVER_STOPPED, 15000);
    CHECK(s->state == SERVER_STOPPED);
}

/* A text is not the same when only its capitals or zeros differ. */
static void test_settings_capitals_and_zeros(void) {
    Server *s;
    put(GUS, "[ServerSettings]\r\nSpectatorPassword=007\r\n[MessageOfTheDay]\r\nMessage=hello\r\n");
    s = open_with(PLAIN);
    set(s, "SpectatorPassword", "7");
    set(s, "Message", "Hello");
    CHECK(write_options(s));
    CHECK(is_exactly(GUS, "[ServerSettings]\r\nSpectatorPassword=7\r\n[MessageOfTheDay]\r\nMessage=Hello\r\n"));
}

/* ARK reads //  outside of quotes as the start of a comment. */
static void test_settings_web_addresses(void) {
    Server *s = open_with(PLAIN);
    set(s, "BanListURL", "http://example.com/bans.txt");
    set(s, "Message", "Say \"hi\" at https://example.com\\nBye");
    set(s, "AdminListURL", "\"http://example.com/own-quotes.txt\"");
    CHECK(write_options(s));
    CHECK(holds(GUS, "BanListURL=\"http://example.com/bans.txt\"\r\n"));
    CHECK(holds(GUS, "Message=\"Say \\\"hi\\\" at https://example.com\\\\nBye\"\r\n"));
    CHECK(holds(GUS, "AdminListURL=\"http://example.com/own-quotes.txt\"\r\n"));
    core_save_all();
    s = open_with(NULL);
    CHECK(!strcmp(value(s, "BanListURL"), "http://example.com/bans.txt"));
    CHECK(!strcmp(value(s, "Message"), "Say \"hi\" at https://example.com\\nBye"));
    CHECK(!strcmp(value(s, "AdminListURL"), "http://example.com/own-quotes.txt"));
    set(s, "Message", "plain");
    CHECK(write_options(s) && holds(GUS, "Message=plain\r\n"));
}

/* Its rounding is not shown, and looking does not change the file. */
static void test_settings_as_ark_writes_them(void) {
    static const char BEFORE[] = "[ServerSettings]\r\nXPMultiplier=0.0500000007\r\nTamingSpeedMultiplier=1.66666663\r\nServerPVE=1\r\nServerCrosshair=true\r\n";
    Server *s;
    put(GUS, BEFORE);
    s = open_with(PLAIN);
    CHECK(!strcmp(value(s, "XPMultiplier"), "0.05"));
    CHECK((float)atof(value(s, "TamingSpeedMultiplier")) == 1.66666663f);
    CHECK(!strcmp(value(s, "ServerPVE"), "True"));
    CHECK(write_options(s) && is_exactly(GUS, BEFORE));
}

static void test_settings_lines_that_have_a_control(void) {
    Server *s;
    put(GAME, GAME_SECTION "MatingIntervalMultiplier=0.5\r\nKeep=1\r\n");
    s = open_with(PLAIN);
    strcpy(s->more, "[/script/shootergame.shootergamemode]\nKeep=1\nmatingintervalmultiplier = 3\nXPMultiplier=4\nOther=(A=1)");
    s->more_touched = 1;
    CHECK(write_options(s));
    CHECK(!strcmp(value(s, "MatingIntervalMultiplier"), "3") && !strcmp(value(s, "XPMultiplier"), "4"));
    CHECK(is_exactly(GAME, GAME_SECTION "Keep=1\r\nOther=(A=1)\r\nMatingIntervalMultiplier=3\r\n"));
    CHECK(holds(GUS, "XPMultiplier=4\r\n"));        /* it belongs into the other file */
}

static void test_settings_when_the_file_is_gone(void) {
    Server *s;
    put(GUS, "[ServerSettings]\r\nXPMultiplier=2\r\n");
    s = open_with(PLAIN);
    DeleteFileA(at(GUS));
    CHECK(!strcmp(value(s, "XPMultiplier"), "2"));
    CHECK(write_options(s) && holds(GUS, "XPMultiplier=2\r\n"));     /* what is shown is what the server gets */
}

static void test_settings_small_and_large_numbers(void) {
    Server *s;
    put(GUS, "[ServerSettings]\r\nXPMultiplier=0.0000001\r\nKickIdlePlayersPeriod=1209600\r\n");
    s = open_with(PLAIN);
    set(s, "XPMultiplier", "0.0000005");
    set(s, "KickIdlePlayersPeriod", "1209601");
    core_tidy(s);
    CHECK(write_options(s));
    CHECK(holds(GUS, "XPMultiplier=0.0000005\r\n") && holds(GUS, "KickIdlePlayersPeriod=1209601\r\n"));
}

static void test_run_mods_taken_off(void) {
    static const char BEFORE[] = "[ServerSettings]\r\nActiveMods=12,34\r\nXPMultiplier=2\r\n";
    Server *s;
    put(GUS, BEFORE);
    s = open_with(PLAIN);
    CHECK(write_options(s) && is_exactly(GUS, BEFORE));     /* someone else's */
    strcpy(s->mods, "12,34");
    NEED(start_and_wait(s));
    console_stop(s);
    WAIT(s->state == SERVER_STOPPED, 15000);
    s = open_with(NULL);
    s->mods[0] = 0;
    CHECK(write_options(s) && is_exactly(GUS, "[ServerSettings]\r\nXPMultiplier=2\r\n"));
}

static void test_settings_that_cannot_be_saved(void) {
    Server *s = open_with(PLAIN);
    const char *said;
    HANDLE f = CreateFileA(at(OURS), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    strcpy(s->name, "Changed");
    core_save_all();
    said = core_tick();
    CHECK(said && strstr(said, "could not be saved"));
    core_save_all();
    CHECK(!core_tick());                        /* once is enough */
    CloseHandle(f);
    core_save_all();
    CHECK(holds(OURS, "name=Changed"));
}

static void test_run_extra_options_with_question_marks(void) {
    Server *s = open_with(PLAIN);
    strcpy(s->extra_args, "-One ?XPMultiplier=3?Unknown=5 -Two=\"a b\" ?serverpve=true");
    NEED(start_and_wait(s));
    CHECK(!strcmp(s->extra_args, "-One ?Unknown=5 -Two=\"a b\""));
    CHECK(holds(GUS, "XPMultiplier=3\r\n") && !strcmp(value(s, "ServerPVE"), "true"));
    CHECK(holds(SAVED "args.txt", "?Unknown=5?ServerAdminPassword="));
    CHECK(holds(SAVED "args.txt", " -One -Two=\"a b\""));
    console_stop(s);
    WAIT(s->state == SERVER_STOPPED, 15000);
}

/* What ARK does to its files must not undo what was set here. */
static void to_be_dropped(Server *s) {
    set(s, "XPMultiplier", "5");
    set(s, "TamingSpeedMultiplier", "0.05");
    set(s, "ServerCrosshair", "False");
    set(s, "Message", "ours");
    strcpy(s->more, "OverrideA=(1)\nOverrideA=(2)\nKeep=1");
    s->more_touched = 1;
}

static void check_dropped(Server *s) {
    CHECK(!strcmp(value(s, "XPMultiplier"), "5") && !strcmp(value(s, "ServerCrosshair"), "False"));
    CHECK(!strcmp(value(s, "TamingSpeedMultiplier"), "0.05") && !s->touched[option_find("TamingSpeedMultiplier")]);
    CHECK(!strcmp(value(s, "Message"), "from the game"));       /* an admin can set it in the game */
    CHECK(!strcmp(s->more, "OverrideA=(1)\nOverrideA=(2)\nKeep=1\n"));
    CHECK(!there(GUS ".started") && !there(GAME ".started"));
    CHECK(write_options(s));
    CHECK(holds(GUS, "XPMultiplier=5\r\n") && holds(GUS, "ServerCrosshair=False\r\n") && holds(GAME, "OverrideA=(1)\r\nOverrideA=(2)\r\n"));
}

static void test_run_what_ark_drops(void) {
    Server *s = open_with(PLAIN);
    mode("rewrite");
    to_be_dropped(s);
    NEED(start_and_wait(s));
    set(s, "HarvestAmountMultiplier", "9");     /* while it runs */
    console_stop(s);
    WAIT(s->state == SERVER_STOPPED, 15000);
    CHECK(!holds(GUS, "ServerCrosshair") && holds(GUS, "XPMultiplier=1\r\n"));
    CHECK(log_holds(s, "ARK changed or left out 3 settings"));
    check_dropped(s);
    CHECK(holds(GUS, "HarvestAmountMultiplier=9\r\n"));
}

static void test_run_what_ark_drops_while_closed(void) {
    int round;
    for (round = 0; round < 2; round++) {
        Server *s = open_with(PLAIN);
        mode("rewrite");
        to_be_dropped(s);
        NEED(start_and_wait(s));
        console_send(s, "DoExit");
        Sleep(1500);                            /* no launcher looks */
        CHECK(holds(GUS, "XPMultiplier=1\r\n"));
        if (round) {                            /* edited by hand after that, which counts */
            Sleep(5000);
            put(GUS, "[ServerSettings]\r\nXPMultiplier=8\r\n");
        }
        s = open_with(NULL);
        if (!round) check_dropped(s);
        else CHECK(!strcmp(value(s, "XPMultiplier"), "8") && !value(s, "ServerCrosshair")[0]);
        fresh();
    }
}

static void test_settings_max_level(void) {
    Server *s = open_with(PLAIN);
    set(s, "OverrideOfficialDifficulty", "10");
    CHECK(write_options(s));
    CHECK(holds(GUS, "OverrideOfficialDifficulty=10\r\n") && holds(GUS, "DifficultyOffset=1.0\r\n"));
}

static void test_settings_other_game_lines(void) {
    static const char BEFORE[] = "[other]\r\nA=1\r\n\r\n" GAME_SECTION "OverrideNamedEngramEntries=(A=\"b\",C=2)\r\nMatingIntervalMultiplier=0.5\r\nOverrideNamedEngramEntries=(A=\"c\",C=3)\r\n";
    Server *s;
    put(GAME, BEFORE);
    s = open_with(PLAIN);
    CHECK(!strcmp(s->more, "OverrideNamedEngramEntries=(A=\"b\",C=2)\nOverrideNamedEngramEntries=(A=\"c\",C=3)\n"));
    CHECK(!strcmp(value(s, "MatingIntervalMultiplier"), "0.5"));
    strcpy(s->more, "One=1\n\nTwo=(x)");
    s->more_touched = 1;
    core_save_all();
    s = open_with(NULL);
    CHECK(!strcmp(s->more, "One=1\nTwo=(x)\n"));
    CHECK(write_options(s));
    CHECK(is_exactly(GAME, "[other]\r\nA=1\r\n\r\n" GAME_SECTION "One=1\r\nTwo=(x)\r\nMatingIntervalMultiplier=0.5\r\n"));
}

static void test_settings_wide_file(void) {
    static const wchar_t TEXT[] = L"\xFEFF[ServerSettings]\r\nXPMultiplier=1\r\n[SessionSettings]\r\nSessionName=\x00DCml\x00E4ut \x5E73\r\n";
    static const wchar_t WANT[] = L"\xFEFF[ServerSettings]\r\nXPMultiplier=2.5\r\n[SessionSettings]\r\nSessionName=\x00DCml\x00E4ut \x5E73\r\n";
    Server *s;
    char *got;
    size_t n;
    put_bytes(GUS, TEXT, sizeof TEXT - sizeof(wchar_t));
    s = open_with(PLAIN);
    set(s, "XPMultiplier", "2.5");
    CHECK(write_options(s));
    got = get(GUS, &n);
    CHECK(n == sizeof WANT - sizeof(wchar_t) && !memcmp(got, WANT, n));
    free(got);
}

static void test_settings_file_that_cannot_be_written(void) {
    static const char BEFORE[] = "[ServerSettings]\r\nXPMultiplier=1\r\n";
    Server *s;
    HANDLE f;
    put(GUS, BEFORE);
    s = open_with(PLAIN);
    set(s, "XPMultiplier", "2");
    f = CreateFileA(at(GUS), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);     /* open elsewhere */
    CHECK(!write_options(s));
    CHECK(core_start(s) != NULL);
    CloseHandle(f);
    CHECK(is_exactly(GUS, BEFORE));
    CHECK(s->touched[option_find("XPMultiplier")]);         /* it is tried again the next time */
    CHECK(write_options(s));
    CHECK(holds(GUS, "XPMultiplier=2\r\n"));
}

static void test_settings_nonsense_values(void) {
    static const char *const BAD[] = { "-", "abc", "1e999", "nan", "inf", "1.2.3", " " };
    Server *s = open_with(PLAIN);
    size_t i;
    for (i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        set(s, "XPMultiplier", BAD[i]);
        core_tidy(s);
        CHECK(!value(s, "XPMultiplier")[0]);
    }
    set(s, "XPMultiplier", " 2.500 ");
    core_tidy(s);
    CHECK(!strcmp(value(s, "XPMultiplier"), "2.5"));
    s->port = -5; s->rcon_port = 99999; s->max_players = 0; s->backup_minutes = 0; s->backup_keep = -1;
    core_tidy(s);
    CHECK(s->port == 1024 && s->rcon_port == 65535 && s->max_players == 1 && s->backup_minutes == 5 && s->backup_keep == 1);
}

/* ---- carrying over ---------------------------------------------------- */

static void test_carry_over_first_launcher(void) {
    Server *s;
    put("launcher-settings.json", "{\r\n \"ServerName\": \"Caf\\u00e9 \\\"x\\\"\",\r\n \"Map\": \"Ragnarok_WP\",\r\n \"MaxPlayers\": 25,\r\n"
                                  " \"JoinPassword\": \"join\",\r\n \"AdminPassword\": \"admin1\",\r\n \"Mods\": \"12,34\",\r\n \"BattlEye\": false\r\n}");
    s = open_with(NULL);
    CHECK(core_count() == 1 && s->id == 1);
    CHECK(!strcmp(s->name, "Caf\xC3\xA9 \"x\"") && !strcmp(s->map, "Ragnarok_WP") && s->max_players == 25);
    CHECK(!strcmp(s->join_password, "join") && !strcmp(s->admin_password, "admin1") && !strcmp(s->mods, "12,34") && !s->battleye);
}

static void test_carry_over_one_server_launcher(void) {
    static const char OLD[] = "server_name=Mine\r\nmap=TheIsland_WP\r\nmax_players=12\r\njoin_password=j\r\nadmin_password=testpw1\r\nmods=\r\n"
                              "battleye=0\r\nshow_window=1\r\nserver_pid=4\r\nserver_password=testpw1\r\nrules_changed=%d\r\n"
                              "OverrideOfficialDifficulty=5.000000\r\nServerPVE=1.000000\r\nXPMultiplier=1.000000\r\nTamingSpeedMultiplier=3.500000\r\n";
    char text[1024];
    Server *s;
    world("precious");
    put(GUS, "[ServerSettings]\r\nXPMultiplier=1.0\r\nTamingSpeedMultiplier=9\r\n");
    snprintf(text, sizeof text, OLD, 0);
    s = open_with(text);
    CHECK(core_count() == 1 && s->id == 1 && !strcmp(s->name, "Mine") && s->max_players == 12 && !s->battleye && s->show_window);
    CHECK(s->port == 7777 && s->rcon_port == 27020 && s->backup_on);
    CHECK(!strcmp(value(s, "TamingSpeedMultiplier"), "9"));     /* the server's own file is the truth */
    CHECK(!strcmp(value(s, "ServerPVE"), ""));
    snprintf(text, sizeof text, OLD, 1);                        /* changed there, and not used yet */
    s = open_with(text);
    CHECK(!strcmp(value(s, "TamingSpeedMultiplier"), "3.5") && !strcmp(value(s, "ServerPVE"), "True"));
    CHECK(!strcmp(value(s, "OverrideOfficialDifficulty"), "5"));
    core_save_all();
    s = open_with(NULL);
    CHECK(!strcmp(value(s, "TamingSpeedMultiplier"), "3.5") && !strcmp(s->name, "Mine"));
    CHECK(is_exactly(WORLD, "precious"));
}

static void test_carry_over_password_file(void) {
    put("admin-password.txt", "fromfile\r\n");
    CHECK(!strcmp(open_with(NULL)->admin_password, "fromfile"));
}

/* ---- damaged files ---------------------------------------------------- */

static void use_everything(void) {
    int i, k;
    for (i = 0; i < core_count(); i++) {
        Server *s = core_server(i);
        core_tidy(s);
        core_check(s);
        for (k = 0; k < option_count(); k++) option_changed(s, k);
        write_options(s);
        backup_count(s);
    }
    core_tick();
    core_save_all();
}

static void test_damaged_empty_and_odd_files(void) {
    static char zeros[5000], letters[300000];
    int i;
    memset(letters, 'x', sizeof letters);
    letters[100] = '=';
    put_bytes(OURS, zeros, 0);            core_init(); CHECK(core_count() == 1); use_everything();
    put_bytes(OURS, zeros, sizeof zeros); core_init(); CHECK(core_count() == 1); use_everything();
    put_bytes(OURS, letters, sizeof letters); core_init(); CHECK(core_count() == 1); use_everything();
    put(OURS, "[server 0]\r\nname=a\r\n[server -3]\r\nname=b\r\n[server 2]\r\nname=c\r\n[server 2]\r\nname=d\r\n");
    core_init();
    CHECK(core_count() == 2 && core_server(0)->id == 1 && core_server(1)->id == 2 && !strcmp(core_server(1)->name, "c"));
    put(OURS, "");
    {
        FILE *f = fopen(at(OURS), "wb");
        for (i = 1; i < 40; i++) fprintf(f, "[server %d]\r\nname=n%d\r\nport=%d\r\n", i, i, 7000 + i);
        fclose(f);
    }
    core_init();
    CHECK(core_count() == SERVER_LIMIT);
    use_everything();
    put("launcher-settings.json", "{\"ServerName\":\"\\u12");
    DeleteFileA(at(OURS));
    core_init();
    use_everything();
    for (i = 0; i < 2; i++) {
        put_bytes(i ? GAME : GUS, zeros, sizeof zeros);   core_init(); use_everything();
        put_bytes(i ? GAME : GUS, letters, sizeof letters); core_init(); use_everything();
        put_bytes(i ? GAME : GUS, "\xFF\xFE", 2);         core_init(); use_everything();
        put_bytes(i ? GAME : GUS, "\xFF\xFE[", 3);        core_init(); use_everything();
        put_bytes(i ? GAME : GUS, "\xEF\xBB\xBF", 3);     core_init(); use_everything();
    }
}

/* Hundreds of files with random damage. Whatever they do, nothing may crash. */
static void test_damaged_at_random(void) {
    static const char GOOD_GUS[] = "[ServerSettings]\r\nXPMultiplier=1.0\r\nServerCrosshair=True\r\nTamingSpeedMultiplier=2\r\n[MessageOfTheDay]\r\nMessage=hi\r\nDuration=5\r\n";
    static const char GOOD_GAME[] = GAME_SECTION "PerLevelStatsMultiplier_Player[7]=2.0\r\nConfigOverrideItemMaxQuantity=(A=\"b\",C=(D=1))\r\nbDisableFriendlyFire=True\r\n";
    static const char GOOD_OURS[] = "[launcher]\r\nshow_log=1\r\n[server 1]\r\nname=Test\r\noption.XPMultiplier=2\r\nmore_touched=1\r\nmore=A=1\r\n[server 2]\r\nname=Two\r\nport=7787\r\n";
    const char *good[3];
    const char *names[3];
    int round;
    good[0] = GOOD_GUS; good[1] = GOOD_GAME; good[2] = GOOD_OURS;
    names[0] = GUS; names[1] = GAME; names[2] = OURS;
    srand(1);
    for (round = 0; round < 400; round++) {
        int i, k;
        for (i = 0; i < 3; i++) {
            char text[1024];
            size_t n = strlen(good[i]);
            memcpy(text, good[i], n);
            for (k = rand() % 6; k > 0; k--) {
                const size_t p = (size_t)rand() % n;
                const int what = rand() % 4;
                if (what == 0) text[p] = (char)rand();
                else if (what == 1) text[p] = "=[]\r\n\0\"."[rand() % 8];
                else if (what == 2) n = p + 1;
                else { const size_t m = (size_t)rand() % (n - p); memmove(text + p, text + p + m, n - p - m); n -= m; if (!n) n = 1; }
            }
            put_bytes(names[i], text, n);
        }
        core_init();
        if (core_count() < 1 || core_server(0)->id != 1) report(__LINE__, "the first server is gone");
        use_everything();
    }
}

/* ---- running ---------------------------------------------------------- */

/* The server's hidden window, for when it is shown again: at least 100 pixels
 * each way are on a screen, whichever that is. */
static int window_is_in_sight(const Server *s, char *where, size_t cap) {
    const HWND hwnd = FindWindowW(L"FakeArkConsole", NULL);
    MONITORINFO on;
    DWORD pid = 0;
    RECT r, seen;
    memset(&on, 0, sizeof on);
    memset(&r, 0, sizeof r);
    on.cbSize = sizeof on;
    GetWindowThreadProcessId(hwnd, &pid);
    GetWindowRect(hwnd, &r);
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &on);
    snprintf(where, cap, "window %ld,%ld to %ld,%ld on a screen of %ld,%ld to %ld,%ld, visible %d, of the server %d, %d screens", r.left, r.top, r.right, r.bottom,
             on.rcWork.left, on.rcWork.top, on.rcWork.right, on.rcWork.bottom, IsWindowVisible(hwnd) != 0, pid == s->started_pid, GetSystemMetrics(SM_CMONITORS));
    return hwnd && pid == s->started_pid && !IsWindowVisible(hwnd) && IntersectRect(&seen, &r, &on.rcWork) && seen.right - seen.left >= 100 && seen.bottom - seen.top >= 100;
}

static void test_run_start_command_stop(void) {
    char where[300];
    Server *s = open_with(PLAIN);
    set(s, "NoDinos", "True");
    set(s, "ActiveEvent", "WinterWonderland");
    strcpy(s->join_password, "secret1");
    strcpy(s->extra_args, "-Extra");
    NEED(start_and_wait(s));
    CHECK(s->ours && core_start(s) != NULL);        /* not twice */
    CHECK(core_update() != NULL);
    CHECK(holds(SAVED "args.txt", "\"TheIsland_WP?listen?SessionName=Test?ServerPassword=secret1?RCONEnabled=True?RCONPort=37020?ServerAdminPassword=testpw1\" -port=37777"));
    CHECK(holds(SAVED "args.txt", " -NoDinos") && holds(SAVED "args.txt", " -ActiveEvent=WinterWonderland") && holds(SAVED "args.txt", " -Extra"));
    CHECK(!strcmp(console_game_version(s), "104.13") && !strcmp(console_stage(s), "Running") && console_uptime(s)[0] && console_memory(s)[0]);
    CHECK(log_holds(s, "Commandline:") && !log_holds(s, "secret1") && !log_holds(s, "testpw1"));
    WAIT(log_holds(s, "Hid ARK's own window"), 3000);
    CHECK(log_holds(s, "Hid ARK's own window"));
    CHECK(log_holds(s, "see-through when it was shown"));           /* so it did not flash up */
    CHECK(holds(SAVED "args.txt", " -ConsoleX=32000 -ConsoleY=32000"));
    WAIT(window_is_in_sight(s, where, sizeof where), 3000);
    if (!window_is_in_sight(s, where, sizeof where)) { report(__LINE__, "ARK remembers where its window was, so that is in sight"); printf("    %s\n", where); }
    CHECK(console_send(s, "ListPlayers") && !console_send(s, "again"));
    WAIT(!console_busy(s), 5000);
    CHECK(log_holds(s, "No Players Connected"));
    CHECK(console_stop(s));
    WAIT(s->state != SERVER_RUNNING, 10000);
    CHECK(s->state == SERVER_STOPPED && holds(LOG, "CMD SaveWorld") && holds(LOG, "CMD DoExit"));
}

static void test_run_launcher_closed_and_opened(void) {
    Server *s = open_with(PLAIN);
    unsigned long pid;
    NEED(start_and_wait(s));
    pid = s->pids[0];
    core_leave();
    s = open_with(NULL);
    CHECK(s->state == SERVER_RUNNING && s->ours && s->pids[0] == pid);
    DeleteFileA(at(OURS));                          /* even without its settings it is found */
    core_init();
    CHECK(core_server(0)->state == SERVER_RUNNING && core_server(0)->pids[0] == pid);
}

static void test_run_server_dies(void) {
    Server *s = open_with(PLAIN);
    s->backup_on = 1;
    NEED(start_and_wait(s));
    console_send(s, "ListPlayers");
    {
        const HANDLE p = OpenProcess(PROCESS_TERMINATE, FALSE, s->pids[0]);
        TerminateProcess(p, 3);
        CloseHandle(p);
    }
    WAIT(s->state == SERVER_STOPPED && !console_busy(s) && !backup_busy(s) && backup_count(s) > 0, 15000);
    CHECK(s->state == SERVER_STOPPED && !console_busy(s));
    ticks(300);
    CHECK(backup_count(s) == 1 && backup_get(s, 0)->why == BACKUP_STOP);
    CHECK(start_and_wait(s));                       /* and it starts again */
}

static void test_run_unconfirmed_save_keeps_it_running(void) {
    Server *s = open_with(PLAIN);
    mode("nosave");
    NEED(start_and_wait(s));
    CHECK(console_stop(s));
    WAIT(!console_busy(s), 8000);
    ticks(1500);
    CHECK(s->state == SERVER_RUNNING && !holds(LOG, "CMD DoExit"));
    CHECK(backup_now(s, BACKUP_MANUAL));
    WAIT(!backup_busy(s), 8000);
    CHECK(backup_count(s) == 0 && strstr(backup_status(s), "No backup was made"));
}

static void test_run_nonsense_replies(void) {
    static const char *const MODES[] = { "garbage", "hangup" };
    int i;
    for (i = 0; i < 2; i++) {
        Server *s = open_with(PLAIN);
        mode(MODES[i]);
        NEED(start_and_wait(s));
        CHECK(console_send(s, "ListPlayers"));
        WAIT(!console_busy(s), 8000);
        CHECK(!console_busy(s) && log_holds(s, "The server did not answer"));
        CHECK(console_stop(s));
        WAIT(!console_busy(s), 8000);
        ticks(1200);
        CHECK(s->state == SERVER_RUNNING);
        fresh();
    }
}

static void test_run_wrong_password_and_no_server(void) {
    Server *s = open_with(PLAIN);
    char error[256] = "";
    CHECK(!rcon_open(37020, "testpw1", error, sizeof error) && error[0]);
    strcpy(s->admin_password, "other1");
    NEED(start_and_wait(s));
    CHECK(console_send(s, "ListPlayers"));
    WAIT(!console_busy(s), 5000);
    CHECK(log_holds(s, "did not accept the admin password"));
}

/* ---- the log ----------------------------------------------------------- */

static SIZE_T memory_now(void) {
    PROCESS_MEMORY_COUNTERS m;
    memset(&m, 0, sizeof m);
    K32GetProcessMemoryInfo(GetCurrentProcess(), &m, sizeof m);
    return m.PagefileUsage;
}

static void append_lines(const char *text, int n, int number_them) {
    FILE *f = fopen(at(LOG), "ab");
    int i;
    for (i = 0; i < n; i++) {
        if (number_them) fprintf(f, "[2026.12.25-23.22.45:852][  0]%d %s\r\n", i, text);
        else fputs(text, f);
    }
    fclose(f);
}

static void test_log_very_long(void) {
    static char big[1024 * 1024];
    Server *s = open_with(PLAIN);
    const SIZE_T before = memory_now();
    ULONGLONG started;
    FILE *f;
    int i;

    for (i = 0; i < (int)sizeof big; i++) big[i] = i % 200 == 199 ? '\n' : 'a';
    put(LOG, "\xEF\xBB\xBFstart\r\n");
    f = fopen(at(LOG), "ab");
    for (i = 0; i < 300; i++) fwrite(big, 1, sizeof big, f);
    fclose(f);
    append_lines("last", 1, 1);
    started = GetTickCount64();
    ticks(400);
    CHECK(GetTickCount64() - started < 1500);
    CHECK(console_count(s) == 1000);
    CHECK(strstr(console_line(s, console_count(s) - 1)->text, "0 last") != NULL);

    f = fopen(at(LOG), "ab");                       /* a flood of 100 MB while it is open */
    for (i = 0; i < 100; i++) fwrite(big, 1, sizeof big, f);
    fclose(f);
    append_lines("after the flood", 1, 1);
    ticks(1000);
    CHECK(console_count(s) == 1000 && log_holds(s, "after the flood"));
    CHECK(memory_now() < before + 16 * 1024 * 1024);
    DeleteFileA(at(LOG));
}

static void test_log_line_without_end(void) {
    static char big[1024 * 1024];
    Server *s = open_with(PLAIN);
    int i;
    memset(big, 'b', sizeof big - 1);
    put(LOG, "first\r\n");
    ticks(400);
    for (i = 0; i < 3; i++) { append_lines(big, 1, 0); ticks(700); }
    append_lines("\r\nnext\r\n", 1, 0);
    ticks(2500);
    CHECK(log_holds(s, "next"));
    for (i = 0; i < console_count(s); i++) CHECK(strlen(console_line(s, i)->text) <= 1100);
}

static void test_log_junk_and_new_files(void) {
    static char junk[100000];
    Server *s = open_with(PLAIN);
    size_t i;
    srand(2);
    for (i = 0; i < sizeof junk; i++) junk[i] = (char)rand();
    put_bytes(LOG, junk, sizeof junk);
    ticks(400);
    put(LOG, "[2026.12.25-23.22.45:852][  0]Password=\r\nServerPassword=a?ServerAdminPassword=longone\r\n[9999.99.99-99.99.99:999][  0]odd\r\n[2026.12.25-23.22.45:852][  0]Full Startup: 1\r\n[2026.12.25-23.22.45:852][  0]ServerPerf: players=3 x\r\n");
    ticks(700);                                     /* smaller than before, so it is a new one */
    CHECK(!log_holds(s, "longone") && !log_holds(s, "Password=a?") && log_holds(s, "odd"));
    CHECK(console_ready(s) && console_players(s) == 3);
    put(LOG, "short\r\n");
    ticks(700);
    CHECK(console_count(s) == 1 && !console_ready(s));
}

static const LogLine *line_with(const Server *s, const char *text) {
    int i;
    for (i = 0; i < console_count(s); i++) if (strstr(console_line(s, i)->text, text)) return console_line(s, i);
    return NULL;
}

static void test_log_scroll_back(void) {
    Server *s = open_with(PLAIN);
    FILE *f;
    int i, steps = 0, seen, last;
    put(LOG, "");
    f = fopen(at(LOG), "ab");
    for (i = 0; i < 20000; i++) {
        fprintf(f, "[2026.12.25-23.22.45:852][  0]line %d of the log\r\n", i);
        if (i > 5000 && i < 9000) fprintf(f, "[2026.12.25-23.22.45:852][  0]ServerPerf: fps=30.0 procCores=0.1 players=0 and all that it says besides to take up room\r\n");
    }
    fprintf(f, "[2026.12.25-23.22.45:852][  0]ServerPerf: fps=29.9 procCores=0.1 players=0\r\n[2026.12.25-23.22.45:852][  0]ServerPerf: fps=0.0 procCores=-1.0 players=0\r\n");
    fclose(f);
    ticks(1500);
    CHECK(console_is_live(s) && console_count(s) == 1000 && line_with(s, "line 19999 "));
    CHECK(console_fps(s) > 29.8f);
    CHECK(console_file_size(s) > 1000000);
    /* All the way up, and no line may be missing or come twice. */
    seen = 19000;
    while (console_has_older(s) && steps++ < 200) {
        const long long first = console_line(s, 0)->key;
        const int before = atoi(strstr(console_line(s, 0)->text, "line ") + 5);
        CHECK(before <= seen);
        seen = before;
        console_look_back(s, first);
        CHECK(!console_is_live(s) && console_count(s) <= 1200);
        for (i = 0, last = -1; i < console_count(s); i++) {
            const int now = atoi(strstr(console_line(s, i)->text, "line ") + 5);
            if (last >= 0 && now != last + 1) { report(__LINE__, "a line is missing"); return; }
            if (i && console_line(s, i)->key <= console_line(s, i - 1)->key) { report(__LINE__, "keys do not grow"); return; }
            last = now;
        }
        CHECK(last >= before);
    }
    CHECK(strstr(console_line(s, 0)->text, "line 0 ") != NULL);
    append_lines("while reading", 3, 1);
    ticks(400);
    CHECK(strstr(console_line(s, 0)->text, "line 0 ") != NULL);     /* it does not move */
    console_look_live(s);
    CHECK(line_with(s, "2 while reading") && console_count(s) == 1000);
}

static void test_log_copy(void) {
    Server *s = open_with(PLAIN);
    LogPlace a, b;
    const LogLine *l;
    char *text;
    int i;
    put(LOG, "alpha beta\r\nx?ServerPassword=hunter22?ServerAdminPassword=ab?Z=1\r\ncaf\xC3\xA9 end\r\n");
    ticks(400);
    NEED(console_count(s) == 3);
    a.key = console_line(s, 0)->key; a.cell = 6;
    b.key = console_line(s, 2)->key; b.cell = 4;
    text = console_copy(s, a, b, 0);
    CHECK(text && !strcmp(text, "beta\r\nx?ServerPassword=***?ServerAdminPassword=**?Z=1\r\ncaf\xC3\xA9"));
    free(text);
    text = console_copy(s, a, b, 1);
    CHECK(text && !strcmp(text, "beta\r\nx?ServerPassword=hunter22?ServerAdminPassword=ab?Z=1\r\ncaf\xC3\xA9"));
    free(text);
    l = console_line(s, 1);
    a.key = b.key = l->key;
    for (a.cell = 0; a.cell <= l->cells; a.cell++) for (b.cell = a.cell; b.cell <= l->cells; b.cell++) {
        text = console_copy(s, a, b, 0);
        CHECK(text && !strstr(text, "hunter") && (int)strlen(text) == b.cell - a.cell);
        free(text);
        text = console_copy(s, a, b, 1);
        CHECK(text && strlen(text) <= strlen(l->open_text));
        free(text);
    }
    append_lines("of many", 5000, 1);               /* a selection that has left the memory */
    ticks(1500);
    a.key = 0; a.cell = 0;
    l = console_line(s, console_count(s) - 1);
    b.key = l->key; b.cell = l->cells;
    text = console_copy(s, a, b, 0);
    CHECK(text && !strncmp(text, "alpha beta", 10) && !strstr(text, "hunter"));
    for (i = 0; i < 5000 && text; i += 999) { char want[40]; snprintf(want, sizeof want, "  %d of many", i); CHECK(strstr(text, want) != NULL); }
    free(text);
    console_say(s, "from the launcher", LOG_OURS);
    CHECK(console_line(s, console_count(s) - 1)->key > b.key);
}

static void test_log_no_leaks(void) {
    DWORD before = 0, after = 0;
    Server *s = open_with(PLAIN);
    SIZE_T memory;
    int i;
    put(LOG, "x\r\n");
    for (i = 0; i < 50; i++) { core_look(); core_tick(); }
    GetProcessHandleCount(GetCurrentProcess(), &before);
    memory = memory_now();
    for (i = 0; i < 1500; i++) { core_look(); core_tick(); if (i % 100 == 0) { append_lines("more", 200, 1); Sleep(310); } }
    GetProcessHandleCount(GetCurrentProcess(), &after);
    CHECK(after <= before + 5);
    CHECK(memory_now() < memory + 8 * 1024 * 1024);
    CHECK(console_count(s) == 1000);
}

/* ---- backups ----------------------------------------------------------- */

static int backed_up(Server *s, BackupWhy why) {
    if (!backup_now(s, why)) return 0;
    WAIT(!backup_busy(s), 30000);
    return !backup_busy(s);
}

static const char *in_backup(Server *s, int i, const char *rest) {
    static char text[MAX_PATH];
    snprintf(text, sizeof text, "backups\\server-%d\\%s\\%s", s->id, backup_get(s, i)->folder, rest);
    return text;
}

static void test_backup_and_restore(void) {
    Server *s = open_with(PLAIN);
    char first[64];
    CHECK(backed_up(s, BACKUP_MANUAL) && backup_count(s) == 0);     /* no world yet */
    world("one");
    put(ISLAND "player.arkprofile", "me");
    put(ISLAND "old.arkrbf", "old");
    put(GUS, "[ServerSettings]\r\n");
    NEED(backed_up(s, BACKUP_MANUAL) && backup_count(s) == 1);
    snprintf(first, sizeof first, "%s", backup_get(s, 0)->folder);
    CHECK(!strcmp(backup_get(s, 0)->map, "TheIsland_WP"));
    CHECK(is_exactly(in_backup(s, 0, "SavedArks\\TheIsland_WP\\TheIsland_WP.ark"), "one"));
    CHECK(is_exactly(in_backup(s, 0, "SavedArks\\TheIsland_WP\\player.arkprofile"), "me"));
    CHECK(!there(in_backup(s, 0, "SavedArks\\TheIsland_WP\\old.arkrbf")) && there(in_backup(s, 0, "Config\\GameUserSettings.ini")));

    Sleep(1100);
    world("two");
    DeleteFileA(at(ISLAND "player.arkprofile"));
    put(ISLAND "newcomer.arkprofile", "new");
    NEED(backup_restore(s, first));
    CHECK(core_start(s) != NULL);                   /* not in the middle of that */
    WAIT(!backup_busy(s), 30000);
    CHECK(is_exactly(WORLD, "one") && is_exactly(ISLAND "player.arkprofile", "me") && !there(ISLAND "newcomer.arkprofile"));
    CHECK(!there(SAVED "SavedArks\\TheIsland_WP.restoring") && !there(SAVED "SavedArks\\TheIsland_WP.replaced"));
    NEED(backup_count(s) == 2 && backup_get(s, 0)->why == BACKUP_BEFORE_RESTORE);
    CHECK(is_exactly(in_backup(s, 0, "SavedArks\\TheIsland_WP\\TheIsland_WP.ark"), "two"));
    CHECK(is_exactly(in_backup(s, 0, "SavedArks\\TheIsland_WP\\old.arkrbf"), "old"));       /* that one is whole */
    Sleep(1100);
    NEED(backup_restore(s, backup_get(s, 0)->folder));              /* and back again */
    WAIT(!backup_busy(s), 30000);
    CHECK(is_exactly(WORLD, "two") && there(ISLAND "newcomer.arkprofile"));
}

static void test_backup_restore_that_fails_keeps_the_world(void) {
    Server *s = open_with(PLAIN);
    HANDLE f;
    world("one");
    NEED(backed_up(s, BACKUP_MANUAL) && backup_count(s) == 1);
    world("two");
    f = CreateFileA(at(WORLD), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);     /* in use */
    Sleep(1100);
    NEED(backup_restore(s, backup_get(s, 0)->folder));
    WAIT(!backup_busy(s), 60000);
    CloseHandle(f);
    CHECK(is_exactly(WORLD, "two") || (g_links_work == 0 && is_exactly(WORLD, "one")));     /* Wine moves open files */

    world("three");
    CHECK(backup_restore(s, "2020-01-01_00-00-00_auto"));           /* it is not there */
    WAIT(!backup_busy(s), 30000);
    CHECK(is_exactly(WORLD, "three"));
    put("backups\\server-1\\2020-01-01_00-00-01_auto\\SavedArks\\TheIsland_WP\\readme.txt", "no world in here");
    Sleep(1100);
    CHECK(backup_restore(s, "2020-01-01_00-00-01_auto"));
    WAIT(!backup_busy(s), 30000);
    CHECK(is_exactly(WORLD, "three"));
}

static void test_backup_leftovers_of_a_crash(void) {
    Server *s = open_with(PLAIN);
    world("one");
    put("backups\\server-1\\2026-01-01_00-00-00_auto.part\\SavedArks\\TheIsland_WP\\TheIsland_WP.ark", "half");
    put(SAVED "SavedArks\\TheIsland_WP.restoring\\x", "half");
    put(SAVED "SavedArks\\TheIsland_WP.replaced\\x", "half");
    CHECK(backup_count(s) == 0);                    /* half a backup is none */
    NEED(backed_up(s, BACKUP_MANUAL));
    ticks(20);
    NEED(backup_count(s) == 1);
    world("two");
    Sleep(1100);
    NEED(backup_restore(s, backup_get(s, 0)->folder));
    WAIT(!backup_busy(s), 30000);
    CHECK(is_exactly(WORLD, "one") && !there(ISLAND "x"));
}

static void test_backup_pruning(void) {
    Server *s = open_with(PLAIN);
    char name[MAX_PATH];
    int i, autos = 0, others = 0;
    for (i = 0; i < 12; i++) {
        snprintf(name, sizeof name, "backups\\server-1\\2026-01-%02d_00-00-00_%s\\SavedArks\\TheIsland_WP\\TheIsland_WP.ark", i + 1,
                 i == 2 ? "manual" : i == 5 ? "before-restore" : i % 2 ? "auto" : "stop");
        put(name, "old");
    }
    put("backups\\server-1\\my own notes\\keep.txt", "mine");
    put("backups\\server-1\\2026-01-01_00-00-00_mine\\keep.txt", "mine");
    s->backup_keep = 3;
    world("a newer one");                           /* a file of the same size and time counts as the same world */
    CHECK(backed_up(s, BACKUP_AUTO));
    for (i = 0; i < backup_count(s); i++) {
        const BackupWhy why = backup_get(s, i)->why;
        if (why == BACKUP_MANUAL || why == BACKUP_BEFORE_RESTORE) others++;
        else autos++;
    }
    CHECK(autos == 3 && others == 2);
    CHECK(there("backups\\server-1\\my own notes\\keep.txt") && there("backups\\server-1\\2026-01-01_00-00-00_mine\\keep.txt"));
    Sleep(1100);
    CHECK(backed_up(s, BACKUP_AUTO));               /* the same world is not copied again */
    CHECK(backup_count(s) == 5);
}

static void test_backup_while_it_runs(void) {
    Server *s = open_with(PLAIN);
    char *live, *copy;
    size_t n, m;
    NEED(start_and_wait(s));
    CHECK(backed_up(s, BACKUP_MANUAL));
    NEED(backup_count(s) == 1);
    CHECK(holds(LOG, "CMD SaveWorld") && s->state == SERVER_RUNNING);
    live = get(WORLD, &n);
    copy = get(in_backup(s, 0, "SavedArks\\TheIsland_WP\\TheIsland_WP.ark"), &m);
    CHECK(n > 1000000 && n == m && !memcmp(live, copy, n));
    free(live);
    free(copy);
    CHECK(!backup_restore(s, backup_get(s, 0)->folder));    /* never under a running server */
}

static void test_backup_at_start_and_stop(void) {
    Server *s = open_with(PLAIN);
    s->backup_on = 1;
    world("from before");
    NEED(start_and_wait(s));
    CHECK(backup_count(s) == 1 && backup_get(s, 0)->why == BACKUP_START);
    Sleep(1100);
    CHECK(console_stop(s));
    WAIT(s->state != SERVER_RUNNING, 10000);
    WAIT(!backup_busy(s), 10000);
    ticks(50);
    CHECK(backup_count(s) == 2 && backup_get(s, 0)->why == BACKUP_STOP);
}

/* ---- several servers --------------------------------------------------- */

/* Wine cannot make junctions, so there the links are only checked on Windows. */
static int can_link(void) {
    if (g_links_work) return 1;
    printf("    skipped: this system cannot make junctions\n");
    g_skipped++;
    return 0;
}

static void test_several_at_once(void) {
    Server *a = open_with(PLAIN), *b;
    int i;
    world("first world");
    i = core_add(a);
    NEED(i == 1 && core_count() == 2);
    b = core_server(1);
    CHECK(b->id == 2 && b->port != a->port && b->rcon_port != a->rcon_port && !strcmp(b->admin_password, "testpw1"));
    b->port = a->port + 10;
    b->rcon_port = a->rcon_port + 1;
    if (!can_link()) return;
    NEED(start_and_wait(a) && start_and_wait(b));
    CHECK(a->pid_count == 1 && b->pid_count == 1 && a->pids[0] != b->pids[0]);
    CHECK(there("servers\\server-2\\ShooterGame\\Saved\\SavedArks\\TheIsland_WP\\TheIsland_WP.ark"));
    CHECK(is_exactly(WORLD, "first world"));                        /* the other one keeps to its own */
    CHECK(is_exactly("servers\\server-2\\Engine\\engine.txt", "engine") && there("servers\\server-2\\ShooterGame\\Content\\Maps\\map.txt"));
    CHECK(there("servers\\server-2\\ShooterGame\\Binaries\\Win64\\BattlEye\\be.dll") && !there("servers\\server-2\\ShooterGame\\Binaries\\Win64\\logs"));
    CHECK(core_remove(1) != NULL && core_remove(0) != NULL);
    CHECK(console_stop(b));
    WAIT(b->state != SERVER_RUNNING, 10000);
    CHECK(b->state == SERVER_STOPPED && a->state == SERVER_RUNNING);
    b->port = a->port + 1;
    CHECK(core_start(b) != NULL);                                   /* the port is taken */
    CHECK(core_remove(1) == NULL && core_count() == 1);
    CHECK(there("servers\\server-2\\ShooterGame\\Saved\\SavedArks\\TheIsland_WP\\TheIsland_WP.ark"));
    CHECK(core_add(a) == 1 && core_server(1)->id == 3);             /* and never on top of that one */
}

static void test_several_after_an_update(void) {
    Server *a = open_with(PLAIN), *b;
    char *program;
    size_t n;
    NEED(core_add(a) == 1);
    b = core_server(1);
    b->rcon_port = 37021;
    if (!can_link()) return;
    NEED(start_and_wait(b));
    kill_servers();
    ticks(1200);
    program = get(EXE, &n);                                         /* a new file in place of the old */
    DeleteFileA(at("server\\tier0_s64.dll"));
    put("server\\tier0_s64.dll", "newer");
    put("server\\ShooterGame\\Content\\Maps\\new.txt", "new map");
    free(program);
    NEED(start_and_wait(b));
    CHECK(is_exactly("servers\\server-2\\tier0_s64.dll", "newer"));
    CHECK(there("servers\\server-2\\ShooterGame\\Content\\Maps\\new.txt"));
}

static void test_several_up_to_the_limit(void) {
    Server *a = open_with(PLAIN);
    int i, k;
    for (i = 1; i < SERVER_LIMIT; i++) CHECK(core_add(a) == i);
    CHECK(core_add(a) == -1);
    for (i = 0; i < SERVER_LIMIT; i++) for (k = 0; k < i; k++) {
        CHECK(core_server(i)->id != core_server(k)->id && core_server(i)->rcon_port != core_server(k)->rcon_port);
        CHECK(abs(core_server(i)->port - core_server(k)->port) > 1);
    }
    CHECK(core_remove(3) == NULL && core_count() == SERVER_LIMIT - 1);
    core_save_all();
    core_init();
    CHECK(core_count() == SERVER_LIMIT - 1);
}

/* ---- the window -------------------------------------------------------- */

static BOOL CALLBACK find_window(HWND hwnd, LPARAM lp) {
    HWND *out = (HWND *)lp;
    wchar_t kind[64];
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == (DWORD)(ULONG_PTR)out[0] && GetClassNameW(hwnd, kind, 64) && !wcscmp(kind, L"ArkServerLauncher") && IsWindowVisible(hwnd)) { out[1] = hwnd; return FALSE; }
    return TRUE;
}

static void test_window_opens_resizes_and_closes(void) {
    STARTUPINFOA start;
    PROCESS_INFORMATION made;
    HWND found[2];
    DWORD code = 99;
    int i;
    if (!there("TAME.exe")) { printf("    skipped: there is no launcher beside the tests\n"); g_skipped++; return; }
    put(OURS, PLAIN);
    memset(&start, 0, sizeof start);
    start.cb = sizeof start;
    NEED(CreateProcessA(at("TAME.exe"), NULL, NULL, NULL, FALSE, 0, NULL, g_root, &start, &made));
    found[0] = (HWND)(ULONG_PTR)made.dwProcessId;
    found[1] = NULL;
    for (i = 0; i < 200 && !found[1]; i++) { Sleep(50); EnumWindows(find_window, (LPARAM)found); }
    CHECK(found[1] != NULL);
    for (i = 0; i < 25 && found[1]; i++) {
        SetWindowPos(found[1], NULL, 0, 0, 300 + i * 97 % 1500, 200 + i * 61 % 900, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        Sleep(30);
    }
    if (found[1]) {
        ShowWindow(found[1], SW_MINIMIZE);
        Sleep(300);
        ShowWindow(found[1], SW_RESTORE);
        Sleep(300);
        PostMessageW(found[1], WM_CLOSE, 0, 0);
    }
    if (WaitForSingleObject(made.hProcess, 10000) != WAIT_OBJECT_0) { CHECK(!"it closes"); TerminateProcess(made.hProcess, 1); }
    GetExitCodeProcess(made.hProcess, &code);
    CHECK(code == 0);
    CloseHandle(made.hThread);
    CloseHandle(made.hProcess);
}

/* ---- restarts and updates at a time of day --------------------------- */

#define STEAM(x) put("steamcmd\\steam.txt", x)
#define PLAYERS(x) put("server\\ShooterGame\\players.txt", x)
#define CHAT(x) put("server\\ShooterGame\\chat.txt", x)
#define WAIT_FOR_SCHEDULE(ms) WAIT(!schedule_active(), ms)
static const char BOB[] = "0. Ann, 0002aaa\n1. Bob, 0002bbb\n";

/* A minute takes 600 ms. */
static Server *schedule_open(const char *more) {
    char text[1000];
    snprintf(text, sizeof text, "[launcher]\r\nschedule_admins=bob\r\nschedule_warn=2\r\nschedule_answer=5\r\nschedule_again=5\r\n%s\r\n%s", more, PLAIN);
    DeleteFileA(at("steamcmd\\calls.txt"));
    DeleteFileA(at("steamcmd\\again.txt"));
    DeleteFileA(at("update-log.txt"));
    put("server\\steamapps\\appmanifest_2430930.acf", "\"AppState\"\n{\n\t\"buildid\"\t\t\"100\"\n}\n");
    STEAM("101");
    schedule_speed(600);
    return open_with(text);
}

static void test_schedule_when_it_is_due(void) {
    Schedule set;
    const long long day = 24 * 60, midnight = 1000 * day;
    memset(&set, 0, sizeof set);
    set.hour = 5;
    CHECK(!schedule_due(&set, midnight + 298, midnight + 299));
    CHECK(schedule_due(&set, midnight + 299, midnight + 300));
    CHECK(!schedule_due(&set, midnight + 300, midnight + 301));             /* only once */
    CHECK(schedule_due(&set, midnight + 100, midnight + 330));              /* the PC slept, and woke soon after */
    CHECK(!schedule_due(&set, midnight + 100, midnight + 700));             /* much later is too late */
    set.hour = 23; set.minute = 59;
    CHECK(schedule_due(&set, midnight - 2, midnight + 1));                  /* across midnight */
    set.hour = set.minute = 0;
    CHECK(schedule_due(&set, midnight - 1, midnight) && !schedule_due(&set, midnight, midnight + 1));
}

static void test_schedule_settings_are_kept(void) {
    Schedule *set;
    open_with(PLAIN);
    set = schedule_settings();
    CHECK(!set->on && set->ask && !set->silent_go && set->hour == 5);       /* off, and it waits for an answer */
    set->on = 1; set->hour = 4; set->minute = 30; set->what = SCHEDULE_IF_NEW; set->warn_minutes = 7; set->ask = 0;
    set->answer_minutes = 9; set->silent_go = 1; set->again_minutes = 45;
    strcpy(set->admins, "Bob, Ann = Lee");
    core_save_all();
    open_with(NULL);
    CHECK(set->on && set->hour == 4 && set->minute == 30 && set->what == SCHEDULE_IF_NEW && set->warn_minutes == 7 && !set->ask);
    CHECK(set->answer_minutes == 9 && set->silent_go && set->again_minutes == 45 && !strcmp(set->admins, "Bob, Ann = Lee"));
    open_with("[launcher]\r\nschedule_hour=99\r\nschedule_minute=-4\r\nschedule_what=12\r\nschedule_answer=x\r\n[server 1]\r\nname=T\r\n");
    CHECK(set->hour == 23 && set->minute == 0 && set->what == SCHEDULE_RESTART && set->answer_minutes == 1);
}

static void test_schedule_updates_and_restarts(void) {
    Server *s = schedule_open("");
    unsigned long pid;
    NEED(start_and_wait(s));
    pid = s->started_pid;
    s->backup_on = 1;
    CHECK(!schedule_run() && schedule_run());                               /* not twice */
    WAIT(schedule_working(), 10000);
    CHECK(schedule_working() && core_start(s) && core_update());
    WAIT_FOR_SCHEDULE(20000);
    CHECK(s->state == SERVER_RUNNING && s->started_pid != pid && backup_count(s) > 0);
    CHECK(strstr(schedule_status(), "from build 100 to 101") && strstr(schedule_status(), "1 server restarted"));
    CHECK(is_exactly("steamcmd\\calls.txt", "update\r\n") && !holds(LOG, "CMD ServerChat"));     /* nobody was there to warn */
}

static void test_schedule_only_when_there_is_an_update(void) {
    Server *s = schedule_open("schedule_what=1");
    unsigned long pid;
    NEED(start_and_wait(s));
    pid = s->started_pid;
    STEAM("100");
    CHECK(!schedule_run());
    WAIT_FOR_SCHEDULE(15000);
    CHECK(strstr(schedule_status(), "There was no update") && s->started_pid == pid && s->state == SERVER_RUNNING);
    STEAM("100 mute");
    CHECK(!schedule_run());
    WAIT_FOR_SCHEDULE(15000);
    CHECK(strstr(schedule_status(), "did not tell") && s->started_pid == pid && s->state == SERVER_RUNNING);
    STEAM("101");
    CHECK(!schedule_run());
    WAIT_FOR_SCHEDULE(20000);
    CHECK(strstr(schedule_status(), "from build 100 to 101") && s->started_pid != pid && s->state == SERVER_RUNNING);
}

static void test_schedule_failed_update_still_starts(void) {
    Server *s = schedule_open("");
    NEED(start_and_wait(s));
    STEAM("101 second");
    CHECK(!schedule_run());
    WAIT_FOR_SCHEDULE(20000);
    CHECK(strstr(schedule_status(), "from build 100 to 101") && is_exactly("steamcmd\\calls.txt", "update\r\nupdate\r\n") && s->state == SERVER_RUNNING);
    WAIT(console_ready(s), 10000);
    STEAM("102 fail");
    CHECK(!schedule_run());
    WAIT_FOR_SCHEDULE(25000);
    CHECK(strstr(schedule_status(), "did not finish the update") && s->state == SERVER_RUNNING);
}

static void test_schedule_players_are_warned(void) {
    Server *s = schedule_open("schedule_what=2");
    NEED(start_and_wait(s));
    PLAYERS("0. Ann, 0002aaa\n1. Bobby, 0002bbb\n");                         /* no admin among them */
    CHECK(!schedule_run());
    WAIT(holds(LOG, "restarts in 1 minute"), 8000);
    CHECK(holds(LOG, "CMD ServerChat The server is going to restart in 2 minutes") && holds(LOG, "restarts in 1 minute") && !holds(LOG, "Admin:"));
    DeleteFileA(at("server\\ShooterGame\\players.txt"));
    WAIT_FOR_SCHEDULE(15000);
    CHECK(strstr(schedule_status(), "1 server restarted") && !there("steamcmd\\calls.txt") && s->state == SERVER_RUNNING);
}

static void test_schedule_admin_answers(void) {
    Server *s = schedule_open("schedule_what=2");
    unsigned long pid;
    NEED(start_and_wait(s));
    pid = s->started_pid;
    PLAYERS(BOB);
    CHECK(!schedule_run());
    CHAT("Bob (Rob): yes\n");                                               /* said before the question */
    WAIT(holds(LOG, "Admin: the server wants to restart"), 5000);
    CHECK(holds(LOG, "Admin: the server wants to restart"));
    CHAT("Ann (Annie): yes\nBob (Rob): yesterday was fun\nBob 2 (Rob): yes\nSERVER: yes\n");
    ticks(600);
    CHECK(strstr(schedule_status(), "Asked them") != NULL);
    CHAT("Bob (Rob): No, we are in a cave\n");
    WAIT_FOR_SCHEDULE(5000);
    CHECK(strstr(schedule_status(), "Bob said no") && s->state == SERVER_RUNNING && s->started_pid == pid);
    WAIT(holds(LOG, "OK, not today"), 3000);
    CHECK(holds(LOG, "OK, not today"));

    CHECK(!schedule_run());
    WAIT(strstr(schedule_status(), "Asked them"), 5000);
    CHAT("Bob: later\n");
    WAIT(strstr(schedule_status(), "Bob said later"), 5000);
    CHECK(strstr(schedule_status(), "Bob said later") && schedule_active());
    WAIT(strstr(schedule_status(), "Asked them"), 6000);
    CHECK(strstr(schedule_status(), "Asked them") != NULL);                 /* again */
    CHAT("Ann (Annie): no\nBob (Rob): YES\n");
    WAIT(holds(LOG, "going to restart in 2 minutes"), 5000);
    CHECK(holds(LOG, "going to restart in 2 minutes"));
    WAIT_FOR_SCHEDULE(15000);
    CHECK(strstr(schedule_status(), "1 server restarted") && s->state == SERVER_RUNNING && s->started_pid != pid);
}

static void test_schedule_nobody_answers(void) {
    Server *s = schedule_open("schedule_what=2\r\nschedule_admins=");
    unsigned long pid;
    NEED(start_and_wait(s));
    pid = s->started_pid;
    PLAYERS(BOB);
    put(SAVED "AllowedCheaterAccountIDs.txt", "0002ccc\r\n0002bbb\r\n");    /* the game's own list */
    CHECK(!schedule_run());
    WAIT(strstr(schedule_status(), "Nobody answered"), 8000);
    CHECK(strstr(schedule_status(), "Nobody answered") && schedule_active() && s->started_pid == pid);
    schedule_cancel();
    CHECK(!schedule_active() && s->state == SERVER_RUNNING);
    schedule_settings()->silent_go = 1;
    schedule_settings()->warn_minutes = 0;
    WAIT(!schedule_run(), 3000);
    WAIT_FOR_SCHEDULE(15000);
    CHECK(strstr(schedule_status(), "1 server restarted") && s->started_pid != pid);
}

static void test_schedule_no_admin_is_left_to_ask(void) {
    Server *s = schedule_open("schedule_what=2");
    NEED(start_and_wait(s));
    PLAYERS(BOB);
    CHECK(!schedule_run());
    WAIT(strstr(schedule_status(), "Nobody answered"), 8000);
    DeleteFileA(at("server\\ShooterGame\\players.txt"));                    /* Bob left without an answer */
    WAIT_FOR_SCHEDULE(15000);
    CHECK(strstr(schedule_status(), "1 server restarted") != NULL);
}

static void test_schedule_unsaved_world_is_left_alone(void) {
    Server *s;
    unsigned long pid;
    const char *told = NULL;
    ULONGLONG end;
    s = schedule_open("");
    mode("nosave");
    NEED(start_and_wait(s));
    pid = s->started_pid;
    CHECK(!schedule_run());
    for (end = GetTickCount64() + 15000; schedule_active() && GetTickCount64() < end; Sleep(20)) {
        const char *now = core_tick();
        if (now && strstr(now, "Scheduled restart")) told = now;
    }
    CHECK(told && strstr(schedule_status(), "did not save its world"));
    CHECK(s->state == SERVER_RUNNING && s->started_pid == pid && !there("steamcmd\\calls.txt"));
}

static void test_schedule_odd_situations(void) {
    Server *s = schedule_open("schedule_what=2");
    CHECK(!schedule_run() && !schedule_active() && strstr(schedule_status(), "nothing to restart"));
    schedule_settings()->what = SCHEDULE_UPDATE;                            /* nothing runs, and nothing gets started */
    CHECK(!schedule_run());
    WAIT_FOR_SCHEDULE(10000);
    CHECK(strstr(schedule_status(), "0 servers restarted") && s->state == SERVER_STOPPED);
    mode("garbage");
    NEED(start_and_wait(s));
    CHECK(!schedule_run());
    WAIT_FOR_SCHEDULE(20000);
    CHECK(strstr(schedule_status(), "does not take commands") && s->state == SERVER_RUNNING);
}

/* ---- what it costs ------------------------------------------------------ */

/* The real launcher, measured from outside. On Windows these also fail when it
 * has become heavier than about twice what it took on a Threadripper 2990WX
 * when this was written. Wine does much of a program's work
 * elsewhere, so only growth counts there. Every figure goes into cost-log.txt
 * too, to compare versions. */

typedef struct Opened { HANDLE process; DWORD pid; HWND hwnd; double ms; } Opened;

static int on_wine(void) { return GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version") != NULL; }

static int open_launcher(Opened *o, const char *arguments) {
    char line[MAX_PATH * 2 + 64];
    STARTUPINFOA start;
    PROCESS_INFORMATION made;
    HWND found[2];
    double begin;
    memset(o, 0, sizeof *o);
    if (!there("TAME.exe")) { printf("    skipped: there is no launcher beside the tests\n"); g_skipped++; return 0; }
    snprintf(line, sizeof line, "\"%s\" %s", at("TAME.exe"), arguments);
    memset(&start, 0, sizeof start);
    start.cb = sizeof start;
    begin = measure_now_ms();
    if (!CreateProcessA(at("TAME.exe"), line, NULL, NULL, FALSE, 0, NULL, g_root, &start, &made)) { report(__LINE__, "TAME.exe starts"); return 0; }
    CloseHandle(made.hThread);
    o->process = made.hProcess;
    o->pid = made.dwProcessId;
    found[0] = (HWND)(ULONG_PTR)o->pid;
    found[1] = NULL;
    while (!found[1] && measure_now_ms() - begin < 15000 && WaitForSingleObject(o->process, 2) == WAIT_TIMEOUT) EnumWindows(find_window, (LPARAM)found);
    o->ms = measure_now_ms() - begin;
    o->hwnd = found[1];
    return 1;
}

static void close_launcher(Opened *o) {
    if (o->hwnd) PostMessageW(o->hwnd, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(o->process, 15000) != WAIT_OBJECT_0) { CHECK(!"it closes"); TerminateProcess(o->process, 1); }
    CloseHandle(o->process);
}

/* Shortcuts from before 0.9.1 may still say who draws the window. */
static void test_window_opens_with_options_that_are_gone(void) {
    static const char *const GONE[] = { "-gpu", "-nogpu" };
    int i;
    put(OURS, PLAIN);
    for (i = 0; i < 2; i++) {
        Opened o;
        if (!open_launcher(&o, GONE[i])) return;
        CHECK(o.hwnd != NULL);
        close_launcher(&o);
    }
}

static int only_it(void *user, DWORD *pids) { pids[0] = ((Opened *)user)->pid; return 1; }

static void cost_line(const char *format, ...) {
    char text[300];
    SYSTEMTIME t;
    va_list list;
    FILE *f;
    va_start(list, format);
    vsnprintf(text, sizeof text, format, list);
    va_end(list);
    printf("    %s\n", text);
    f = fopen(at("cost-log.txt"), "a");
    if (!f) return;
    GetLocalTime(&t);
    fprintf(f, "%04d-%02d-%02d %02d:%02d %s: %s\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, g_test, text);
    fclose(f);
}

/* At most this much of one core, and this many megabytes. */
static void cost(Opened *o, const char *when, int ms, double core, double megabytes) {
    static Measure m;
    static int ready;
    int i;
    if (!ready) { measure_init(); ready = 1; }
    measure_run(only_it, o, (DWORD)ms, &m);
    if (m.core < 0) m.core = m.core_by_time;
    cost_line("%s: %.2f%% of one core, %.0f wakeups a second, %.1f MB private, %.1f MB working set", when, m.core, m.wakeups, m.private_mb, m.working_mb);
    if (on_wine()) return;
    if (m.core > core) {
        printf("    too much, above %.2f%% of one core. Its busiest threads:\n", core);
        for (i = 0; i < m.thread_count && i < 3; i++) printf("      %s: %.2f%%, %.0f wakeups a second\n", m.threads[i].name, m.threads[i].core, m.threads[i].wakeups);
    }
    CHECK(m.core <= core);
    CHECK(m.private_mb <= megabytes);
}

static void test_cost_start_and_idle(void) {
    Opened o;
    double first = 0, best = 1e9;
    int i;
    put(OURS, PLAIN);
    for (i = 0; i < 4; i++) {
        if (!open_launcher(&o, "")) return;
        if (!o.hwnd) { CHECK(!"it opens"); close_launcher(&o); return; }
        if (!i) first = o.ms;
        if (o.ms < best) best = o.ms;
        if (i < 3) { Sleep(200); close_launcher(&o); }
    }
    cost_line("window after %.0f ms at first, %.0f ms at best", first, best);
    if (!on_wine()) CHECK(best < 500);
    Sleep(2000);
    cost(&o, "open, nothing runs", 8000, 0.2, 6);
    ShowWindow(o.hwnd, SW_MINIMIZE);
    Sleep(1000);
    cost(&o, "minimised, nothing runs", 8000, 0.1, 6);
    close_launcher(&o);
}

static void test_cost_eight_servers(void) {
    char text[3000];
    Opened o;
    int i;
    text[0] = 0;
    for (i = 1; i <= 8; i++) {
        snprintf(text + strlen(text), sizeof text - strlen(text), "[server %d]\r\nname=S%d\r\nport=%d\r\nrcon_port=%d\r\nadmin_password=testpw1\r\n", i, i, 37777 + i * 10, 37020 + i);
    }
    put(OURS, text);
    if (!open_launcher(&o, "")) return;
    Sleep(2000);
    cost(&o, "open, eight servers", 5000, 0.3, 9);
    close_launcher(&o);
}

static volatile LONG g_writing;

/* About 100 lines a second, which is far more than ARK writes. */
static DWORD WINAPI write_much(LPVOID unused) {
    int n = 0;
    (void)unused;
    while (g_writing) {
        FILE *f = _fsopen(at(LOG), "ab", _SH_DENYNO);
        int i;
        if (f) {
            for (i = 0; i < 10; i++) fprintf(f, "[2026.12.25-23.22.45:852][  0]LogBusy: Warning: \"thing %d\" took %d.5 ms at x=%d\r\n", n, n % 90, n * 7), n++;
            fclose(f);
        }
        Sleep(100);
    }
    return 0;
}

static void test_cost_running_with_a_busy_log(void) {
    Server *s = open_with(PLAIN);
    HANDLE writer;
    Opened o;
    NEED(start_and_wait(s));
    core_save_all();
    if (!open_launcher(&o, "")) return;
    Sleep(2000);
    cost(&o, "open, a server runs", 6000, 1.2, 7);
    g_writing = 1;
    writer = CreateThread(NULL, 0, write_much, NULL, 0, NULL);
    cost(&o, "open, 100 lines a second", 6000, 3, 7);
    ShowWindow(o.hwnd, SW_MINIMIZE);
    Sleep(500);
    cost(&o, "minimised, 100 lines a second", 6000, 0.5, 7);
    g_writing = 0;
    WaitForSingleObject(writer, 5000);
    CloseHandle(writer);
    close_launcher(&o);
}

typedef struct Holds { DWORD handles, gdi, user; double megabytes; } Holds;

static Holds holds_now(const Opened *o) {
    PROCESS_MEMORY_COUNTERS_EX m;
    Holds h;
    memset(&h, 0, sizeof h);
    memset(&m, 0, sizeof m);
    m.cb = sizeof m;
    GetProcessHandleCount(o->process, &h.handles);
    h.gdi = GetGuiResources(o->process, GR_GDIOBJECTS);
    h.user = GetGuiResources(o->process, GR_USEROBJECTS);
    if (GetProcessMemoryInfo(o->process, (PROCESS_MEMORY_COUNTERS *)&m, sizeof m)) h.megabytes = (double)m.PrivateUsage / 1048576.0;
    return h;
}

/* Hours of use in half a minute: resizing, scrolling, hovering, minimising,
 * and a log that goes on. Whatever is not given back adds up. */
static void test_cost_does_not_grow(void) {
    Server *s = open_with(PLAIN);
    Holds first, last;
    HANDLE writer;
    Opened o;
    int round, i;
    memset(&first, 0, sizeof first);
    NEED(start_and_wait(s));
    core_save_all();
    if (!open_launcher(&o, "")) return;
    if (!o.hwnd) { CHECK(!"it opens"); close_launcher(&o); return; }
    g_writing = 1;
    writer = CreateThread(NULL, 0, write_much, NULL, 0, NULL);
    for (round = 0; round < 24; round++) {
        for (i = 0; i < 20; i++) {
            SetWindowPos(o.hwnd, NULL, 0, 0, 960 + (i * 97 + round * 31) % 700, 620 + (i * 61 + round * 17) % 400, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            PostMessageW(o.hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(100 + i * 40, 90 + i * 25));
            PostMessageW(o.hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(i < 10 ? WHEEL_DELTA * 5 : -WHEEL_DELTA * 5)), 0);
            Sleep(40);
        }
        ShowWindow(o.hwnd, SW_MINIMIZE);
        Sleep(60);
        ShowWindow(o.hwnd, SW_RESTORE);
        SetWindowPos(o.hwnd, NULL, 0, 0, 1240, 780, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        Sleep(200);
        if (round == 7) first = holds_now(&o);      /* by now it has all that it needs */
    }
    last = holds_now(&o);
    g_writing = 0;
    WaitForSingleObject(writer, 5000);
    CloseHandle(writer);
    cost_line("handles %lu to %lu, GDI objects %lu to %lu, window objects %lu to %lu, %.1f to %.1f MB", first.handles, last.handles, first.gdi, last.gdi,
              first.user, last.user, first.megabytes, last.megabytes);
    if (!last.handles) { printf("    skipped: this system does not tell what another program holds\n"); g_skipped++; }
    CHECK(last.handles <= first.handles + 8 && last.gdi <= first.gdi + 4 && last.user <= first.user + 4);
    CHECK(last.megabytes <= first.megabytes + 2);
    close_launcher(&o);
}

/* What a hand on the mouse and keyboard costs. The real pointer moves, as fast
 * as a good mouse does, because Windows takes back a made-up move when the
 * pointer is elsewhere. It goes back to its place afterwards. */
typedef enum Doing { DOING_MOVE, DOING_REST, DOING_SCROLL, DOING_TYPE } Doing;
static volatile LONG g_doing;

static DWORD WINAPI use_it(LPVOID given) {
    const HWND hwnd = (HWND)given;
    POINT at;
    RECT r;
    int n = 0;
    GetClientRect(hwnd, &r);
    while (g_doing >= 0) {
        n++;
        if (g_doing == DOING_MOVE) {            /* round and round over the whole window */
            const int t = n % 400, x = t < 200 ? t : 400 - t, y = (n * 3) % 800;
            at.x = r.right * (10 + x * 9 / 10) / 200;
            at.y = r.bottom * (40 + (y < 400 ? y : 800 - y)) / 480;
            ClientToScreen(hwnd, &at);
            SetCursorPos(at.x, at.y);
            Sleep(4);
        } else if (g_doing == DOING_REST) {     /* a mouse that trembles over the log */
            at.x = r.right * 7 / 10 + n % 2;
            at.y = r.bottom / 2;
            ClientToScreen(hwnd, &at);
            SetCursorPos(at.x, at.y);
            Sleep(4);
        } else if (g_doing == DOING_SCROLL) {
            at.x = r.right * 7 / 10;
            at.y = r.bottom / 2;
            ClientToScreen(hwnd, &at);
            SetCursorPos(at.x, at.y);
            PostMessageW(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(n % 80 < 40 ? WHEEL_DELTA : -WHEEL_DELTA)), 0);
            Sleep(30);
        } else {
            PostMessageW(hwnd, WM_CHAR, n % 30 ? 'a' + n % 26 : 8, 0);
            Sleep(100);
        }
    }
    return 0;
}

static void test_cost_in_use(void) {
    Server *s = open_with(PLAIN);
    HANDLE hand;
    POINT before, at;
    LPARAM box;
    Opened o;
    RECT r;
    int i;
    NEED(start_and_wait(s));
    core_save_all();
    for (i = 0; i < 10; i++) append_lines("Added Explorer Note Entry: \"DEARJANE\" took 0.5 seconds at x=100", 100, 1);
    if (!open_launcher(&o, "")) return;
    if (!o.hwnd) { CHECK(!"it opens"); close_launcher(&o); return; }
    SetWindowPos(o.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    GetCursorPos(&before);
    Sleep(1500);
    g_doing = DOING_REST;
    hand = CreateThread(NULL, 0, use_it, o.hwnd, 0, NULL);
    cost(&o, "the mouse trembles over the log", 5000, 5, 8);
    g_doing = DOING_MOVE;
    cost(&o, "the mouse goes all over the window", 5000, 20, 8);
    g_doing = DOING_SCROLL;
    cost(&o, "scrolling the log", 5000, 50, 8);
    /* Into the box for commands, which is near the bottom of the log's card. */
    GetClientRect(o.hwnd, &r);
    box = MAKELPARAM(r.right * 6 / 10, r.bottom - 53 * r.bottom / 780);
    g_doing = DOING_TYPE;
    at.x = GET_X_LPARAM(box);
    at.y = GET_Y_LPARAM(box);
    ClientToScreen(o.hwnd, &at);
    SetCursorPos(at.x, at.y);
    Sleep(200);
    PostMessageW(o.hwnd, WM_LBUTTONDOWN, MK_LBUTTON, box);
    Sleep(100);
    PostMessageW(o.hwnd, WM_LBUTTONUP, 0, box);
    cost(&o, "typing", 5000, 8, 8);
    g_doing = -1;
    SetCursorPos(before.x, before.y);
    WaitForSingleObject(hand, 5000);
    CloseHandle(hand);
    close_launcher(&o);
}

static void test_cost_of_a_frame(void) {
    float whole, whole_most, same, same_most;
    const double times = on_wine() ? 4 : 1;
    char *text;
    Opened o;
    put(OURS, PLAIN);
    DeleteFileA(at("measure.txt"));
    if (!open_launcher(&o, "-measure")) return;
    WaitForSingleObject(o.process, 30000);
    close_launcher(&o);
    text = get("measure.txt", NULL);
    CHECK(sscanf(text, "whole %f %f unchanged %f %f", &whole, &whole_most, &same, &same_most) == 4);
    free(text);
    cost_line("%.2f ms for a whole frame (%.2f at most), %.2f ms when nothing changed (%.2f at most)", whole, whole_most, same, same_most);
    CHECK(whole < 12 * times && same < 3 * times);
}

/* ---- all of them -------------------------------------------------------- */

typedef struct Test { const char *name; void (*run)(void); } Test;
#define T(x) { #x, test_##x }
static const Test TESTS[] = {
    T(settings_every_option), T(settings_leave_the_rest_alone), T(settings_edited_by_hand), T(settings_max_level), T(settings_empty_join_password),
    T(settings_capitals_and_zeros), T(settings_web_addresses), T(settings_as_ark_writes_them), T(settings_lines_that_have_a_control),
    T(settings_when_the_file_is_gone), T(settings_small_and_large_numbers), T(run_mods_taken_off), T(settings_that_cannot_be_saved),
    T(settings_other_game_lines), T(settings_wide_file), T(settings_file_that_cannot_be_written), T(settings_nonsense_values),
    T(carry_over_first_launcher), T(carry_over_one_server_launcher), T(carry_over_password_file),
    T(damaged_empty_and_odd_files), T(damaged_at_random),
    T(run_start_command_stop), T(run_empty_join_password), T(run_extra_options_with_question_marks), T(run_what_ark_drops), T(run_what_ark_drops_while_closed),
    T(run_launcher_closed_and_opened), T(run_server_dies), T(run_unconfirmed_save_keeps_it_running),
    T(run_nonsense_replies), T(run_wrong_password_and_no_server),
    T(log_very_long), T(log_line_without_end), T(log_junk_and_new_files), T(log_scroll_back), T(log_copy), T(log_no_leaks),
    T(backup_and_restore), T(backup_restore_that_fails_keeps_the_world), T(backup_leftovers_of_a_crash), T(backup_pruning),
    T(backup_while_it_runs), T(backup_at_start_and_stop),
    T(several_at_once), T(several_after_an_update), T(several_up_to_the_limit),
    T(schedule_when_it_is_due), T(schedule_settings_are_kept), T(schedule_updates_and_restarts), T(schedule_only_when_there_is_an_update),
    T(schedule_failed_update_still_starts), T(schedule_players_are_warned), T(schedule_admin_answers), T(schedule_nobody_answers),
    T(schedule_no_admin_is_left_to_ask), T(schedule_unsaved_world_is_left_alone), T(schedule_odd_situations),
    T(window_opens_resizes_and_closes), T(window_opens_with_options_that_are_gone),
    T(cost_start_and_idle), T(cost_eight_servers), T(cost_running_with_a_busy_log), T(cost_in_use), T(cost_does_not_grow), T(cost_of_a_frame)
};

static LONG WINAPI crashed(EXCEPTION_POINTERS *e) {
    printf("    CRASHED in %s: error %08lx at %p\n", g_test, (unsigned long)e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    fflush(stdout);
    ExitProcess(2);
}

/* Whether a junction can be made at all in this folder. */
static int try_links(void) {
    wchar_t from[PATH_CAP], to[PATH_CAP];
    int good;
    MultiByteToWideChar(CP_ACP, 0, at("server"), -1, from, PATH_CAP);
    MultiByteToWideChar(CP_ACP, 0, at("servers\\try"), -1, to, PATH_CAP);
    good = share_make(from, to) == NULL;
    wipe_named("servers");
    return good;
}

int main(int argc, char **argv) {
    const char *name;
    int i, ran = 0, bad = 0;

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(crashed);
    GetModuleFileNameA(NULL, g_root, sizeof g_root);
    *strrchr(g_root, '\\') = 0;
    name = strrchr(g_root, '\\');
    if (!name || strncmp(name + 1, "ark-launcher-tests", 18)) {     /* they clear the folder that they are in */
        printf("Run these through run-tests.bat.\n");
        return 2;
    }
    strcat(g_root, "\\");
    if (!there(EXE)) { printf("The stand-in for the server is missing.\n"); return 2; }

    core_init();
    fresh();
    g_links_work = try_links();
    for (i = 0; i < (int)(sizeof TESTS / sizeof TESTS[0]); i++) {
        const int before = g_failed;
        int k = 1;
        while (k < argc && !strstr(TESTS[i].name, argv[k])) k++;
        if (argc > 1 && k == argc) continue;
        g_test = TESTS[i].name;
        printf("%s\n", g_test);
        fflush(stdout);
        fresh();
        TESTS[i].run();
        ran++;
        if (g_failed != before) bad++;
    }
    g_test = "cleaning up";
    fresh();
    printf("\n%d tests: %d passed, %d failed, %d skipped a part.\n", ran, ran - bad, bad, g_skipped);
    return bad ? 1 : 0;
}
