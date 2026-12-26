/* Stands in for ARK's server in the tests: the same places for its files, a
 * log, a window without a title, and commands over RCON. FAKE_MODE makes it
 * misbehave:
 *   nosave   does not confirm that it saved
 *   garbage  answers commands with nonsense
 *   hangup   closes the connection when it gets a command
 *   rewrite  when it stops, writes its .ini files with an XPMultiplier of 1, a
 *            message of its own, and without what is off or begins with Override */
#include <winsock2.h>
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char   g_root[MAX_PATH];     /* ...\ShooterGame\ */
static char   g_mode[32];
static FILE  *g_log;
static int    g_port = 27020;

static const char *in_root(const char *rest) {
    static char text[4][MAX_PATH * 2];
    static volatile LONG at;
    char *mine = text[InterlockedIncrement(&at) & 3];
    snprintf(mine, sizeof text[0], "%s%s", g_root, rest);
    return mine;
}

static void say(const char *text) {
    SYSTEMTIME t;
    GetSystemTime(&t);
    fprintf(g_log, "[%04d.%02d.%02d-%02d.%02d.%02d:%03d][  0]%s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, text);
    fflush(g_log);
}

/* A world that differs every time, with the same text at both ends. */
static void save_world(void) {
    FILE *f = fopen(in_root("Saved\\SavedArks\\TheIsland_WP\\TheIsland_WP.ark"), "wb");
    char block[1024];
    int i;
    if (!f) return;
    memset(block, 0, sizeof block);
    snprintf(block, sizeof block, "world of process %lu at %lu", GetCurrentProcessId(), GetTickCount());
    for (i = 0; i < 1024; i++) fwrite(block, 1, sizeof block, f);
    fclose(f);
}

static void read_text(const char *path, char *out, size_t cap, int then_delete) {
    FILE *f = fopen(path, "rb");
    size_t n = 0;
    if (f) {
        n = fread(out, 1, cap - 1, f);
        fclose(f);
        if (then_delete) DeleteFileA(path);
    }
    out[n] = 0;
}

static void rewrite(const char *path) {
    static char text[65536];
    char *p = text;
    FILE *f;
    read_text(path, text, sizeof text, 0);
    f = fopen(path, "wb");
    if (!f) return;
    while (*p) {
        const size_t n = strcspn(p, "\r\n");
        const char after = p[n];
        p[n] = 0;
        if (!strncmp(p, "XPMultiplier=", 13)) fprintf(f, "XPMultiplier=1\r\n");
        else if (!strncmp(p, "Message=", 8)) fprintf(f, "Message=from the game\r\n");
        else if (!strncmp(p, "TamingSpeedMultiplier=", 22)) fprintf(f, "TamingSpeedMultiplier=0.0500000007\r\n");
        else if (n && !strstr(p, "=False") && strncmp(p, "Override", 8)) fprintf(f, "%s\r\n", p);
        p += n + (after != 0);
    }
    fclose(f);
}

static int receive_all(SOCKET s, char *p, int n) {
    while (n > 0) {
        const int k = recv(s, p, n, 0);
        if (k <= 0) return 0;
        p += k;
        n -= k;
    }
    return 1;
}

static void reply(SOCKET s, int id, int type, const char *text) {
    char packet[4200];
    const int n = (int)strlen(text), size = n + 10;
    memcpy(packet, &size, 4);
    memcpy(packet + 4, &id, 4);
    memcpy(packet + 8, &type, 4);
    memcpy(packet + 12, text, (size_t)n + 1);
    packet[13 + n] = 0;
    send(s, packet, size + 4, 0);
}

static DWORD WINAPI talk(LPVOID given) {
    const SOCKET s = (SOCKET)given;
    char body[4096], text[4000], line[4200];
    int size, id, type;
    while (receive_all(s, (char *)&size, 4) && size >= 10 && size < (int)sizeof body && receive_all(s, body, size)) {
        const char *command = body + 8;
        memcpy(&id, body, 4);
        memcpy(&type, body + 4, 4);
        if (type == 3) { reply(s, strcmp(command, "testpw1") ? -1 : id, 2, ""); continue; }
        if (!strcmp(g_mode, "hangup")) break;
        if (!strcmp(g_mode, "garbage")) {
            memset(text, 0xFF, sizeof text);
            send(s, text, 1000, 0);
            continue;
        }
        if (strcmp(command, "GetChat") && strcmp(command, "ListPlayers")) { snprintf(line, sizeof line, "CMD %s", command); say(line); }
        reply(s, 0, 0, "Keep Alive");
        if (!strcmp(command, "SaveWorld")) {
            if (!strcmp(g_mode, "nosave")) { reply(s, id, 0, "Busy"); continue; }
            Sleep(200);
            save_world();
            say("World Save Complete");
            reply(s, id, 0, "World Saved");
        } else if (!strcmp(command, "DoExit")) {
            reply(s, id, 0, "Exiting...");
            say("Exiting");
            Sleep(200);
            if (!strcmp(g_mode, "rewrite")) {
                rewrite(in_root("Saved\\Config\\WindowsServer\\GameUserSettings.ini"));
                rewrite(in_root("Saved\\Config\\WindowsServer\\Game.ini"));
                say("Log file closed");
            }
            ExitProcess(0);
        } else if (!strcmp(command, "GetChat")) {
            read_text(in_root("chat.txt"), text, sizeof text, 1);
            reply(s, id, 0, text[0] ? text : "Server received, But no response!! \n ");
        } else if (!strcmp(command, "ListPlayers")) {
            read_text(in_root("players.txt"), text, sizeof text, 0);
            reply(s, id, 0, text[0] ? text : "No Players Connected \n ");
        } else {
            reply(s, id, 0, "Server received, But no response!! \n ");
        }
    }
    closesocket(s);
    return 0;
}

static DWORD WINAPI take_commands(LPVOID unused) {
    struct sockaddr_in at;
    WSADATA data;
    SOCKET l, s;
    (void)unused;
    WSAStartup(MAKEWORD(2, 2), &data);
    memset(&at, 0, sizeof at);
    at.sin_family = AF_INET;
    at.sin_port = htons((u_short)g_port);
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    l = socket(AF_INET, SOCK_STREAM, 0);
    if (bind(l, (struct sockaddr *)&at, sizeof at)) say("Error: the command port is taken");
    listen(l, 4);
    while ((s = accept(l, NULL, NULL)) != INVALID_SOCKET) CreateThread(NULL, 0, talk, (LPVOID)s, 0, NULL);
    return 0;
}

static DWORD WINAPI count_players(LPVOID unused) {
    (void)unused;
    for (;;) {
        char text[4000], line[100];
        const char *p;
        int n = 0;
        read_text(in_root("players.txt"), text, sizeof text, 0);
        for (p = text; (p = strchr(p, '\n')) != NULL; p++) n++;
        snprintf(line, sizeof line, "ServerPerf: fps=30 players=%d playersActive=%d", n, n);
        say(line);
        Sleep(1000);
    }
    return 0;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    static char line[9000];
    const char *port = strstr(cmd, "RCONPort=");
    WNDCLASSA wc;
    HWND window;
    FILE *f;
    MSG msg;
    int i, x = 50, y = 50;

    (void)prev;
    (void)show;
    GetModuleFileNameA(NULL, g_root, sizeof g_root);
    for (i = 0; i < 3; i++) *strrchr(g_root, '\\') = 0;
    strcat(g_root, "\\");
    GetEnvironmentVariableA("FAKE_MODE", g_mode, sizeof g_mode);
    if (port) g_port = atoi(port + 9);

    CreateDirectoryA(in_root("Saved"), NULL);
    CreateDirectoryA(in_root("Saved\\Logs"), NULL);
    CreateDirectoryA(in_root("Saved\\SavedArks"), NULL);
    CreateDirectoryA(in_root("Saved\\SavedArks\\TheIsland_WP"), NULL);
    f = fopen(in_root("Saved\\args.txt"), "wb");
    if (f) { fprintf(f, "%s", cmd); fclose(f); }
    DeleteFileA(in_root("Saved\\Logs\\ShooterGame.log"));
    g_log = fopen(in_root("Saved\\Logs\\ShooterGame.log"), "wb");
    if (!g_log) return 1;
    fprintf(g_log, "\xEF\xBB\xBF");
    say("ARK Version: 104.13");
    snprintf(line, sizeof line, "Commandline:  %s", cmd);
    say(line);

    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = inst;
    wc.lpszClassName = "FakeArkConsole";
    RegisterClassA(&wc);
    if (strstr(cmd, "-ConsoleX=32000")) {       /* as ARK does, keep a corner of it on the screen */
        x = GetSystemMetrics(SM_CXSCREEN) - 50;
        y = GetSystemMetrics(SM_CYSCREEN) - 50;
    }
    window = CreateWindowA("FakeArkConsole", "", WS_POPUP | WS_THICKFRAME, x, y, 300, 150, NULL, NULL, inst, NULL);
    for (i = 0; i < 10; i++) {                  /* a window can only be changed from outside when it listens */
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        Sleep(10);
    }
    ShowWindow(window, SW_SHOWNOACTIVATE);
    ShowWindow(window, SW_SHOWNOACTIVATE);      /* the first one can be overruled by whoever started it */
    {
        BYTE alpha = 255;
        if (GetLayeredWindowAttributes(window, NULL, &alpha, NULL) && !alpha) say("The window was see-through when it was shown");
    }

    Sleep(300);
    if (GetFileAttributesA(in_root("Saved\\SavedArks\\TheIsland_WP\\TheIsland_WP.ark")) == INVALID_FILE_ATTRIBUTES) save_world();
    CreateThread(NULL, 0, take_commands, NULL, 0, NULL);
    CreateThread(NULL, 0, count_players, NULL, 0, NULL);
    say("Full Startup: 0.30 seconds");
    while (GetMessageA(&msg, NULL, 0, 0) > 0) DispatchMessageA(&msg);
    return 0;
}
