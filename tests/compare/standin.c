/* A stand-in for ARK's server: a process with its name, in its place, that
 * writes a log line every two seconds. It opens no network port, shows no
 * window and ends by itself after half an hour. */
#ifndef UNICODE
#  define UNICODE
#endif
#include <windows.h>
#include <stdio.h>
#include <wchar.h>

enum { LINE_MS = 2000, LAST_LINE = 900 };

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    static wchar_t path[1024], dir[1100];
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE log;
    DWORD n = GetModuleFileNameW(NULL, path, 1024), wrote;
    int i, up = 0;

    (void)inst; (void)prev; (void)cmd; (void)show;
    if (!n || n >= 1024) return 1;
    while (n && up < 3) if (path[--n] == L'\\') up++;   /* from Binaries\Win64\x.exe to ShooterGame */
    path[n] = 0;
    _snwprintf(dir, 1099, L"%ls\\Saved", path);
    CreateDirectoryW(dir, NULL);
    _snwprintf(dir, 1099, L"%ls\\Saved\\Logs", path);
    CreateDirectoryW(dir, NULL);
    _snwprintf(dir, 1099, L"%ls\\Saved\\Logs\\ShooterGame.log", path);
    log = CreateFileW(dir, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, CREATE_ALWAYS, 0, NULL);
    for (i = 0; i < LAST_LINE; i++) {
        SYSTEMTIME t;
        char line[160];
        int len;
        GetSystemTime(&t);
        len = snprintf(line, sizeof line, "[%04d.%02d.%02d-%02d.%02d.%02d:%03d][%3d]Stand-in server for the launcher test, line %d\r\n",
                       t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, i, i);
        if (log != INVALID_HANDLE_VALUE) WriteFile(log, line, (DWORD)len, &wrote, NULL);
        if (out && out != INVALID_HANDLE_VALUE) WriteFile(out, line, (DWORD)len, &wrote, NULL);
        if (i == 3) {       /* what the real one says once players can join */
            len = snprintf(line, sizeof line, "[%04d.%02d.%02d-%02d.%02d.%02d:%03d][%3d]Server has completed startup and is now advertising for join. (6.00)\r\n",
                           t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, i);
            if (log != INVALID_HANDLE_VALUE) WriteFile(log, line, (DWORD)len, &wrote, NULL);
            if (out && out != INVALID_HANDLE_VALUE) WriteFile(out, line, (DWORD)len, &wrote, NULL);
        }
        Sleep(LINE_MS);
    }
    return 0;
}
