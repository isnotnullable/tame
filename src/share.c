/* Several servers out of one installation. The big folders are junctions to
 * the installed ones, which need no administrator. The program and what lies
 * beside it are hard links: the server looks for its worlds and settings from
 * where its program is, and a program behind a junction might find the first
 * server's. */
#define WIN32_LEAN_AND_MEAN
#ifndef _CRT_SECURE_NO_WARNINGS
#  define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>
#include <winioctl.h>

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "launcher.h"

/* What a server leaves beside its program while it runs. */
static const wchar_t *const OWN[] = { L"appcache", L"config", L"logs", L"userdata", L"ShooterGame" };

static char g_wrong[PATH_CAP + 200];

static const char *wrong(const char *what, const wchar_t *path) {
    char name[PATH_CAP];
    const DWORD code = GetLastError();
    name[0] = 0;
    WideCharToMultiByte(CP_UTF8, 0, path, -1, name, sizeof name, NULL, NULL);
    snprintf(g_wrong, sizeof g_wrong, "%s\n%s\nWindows error %lu.", what, name, (unsigned long)code);
    return g_wrong;
}

/* Whether both paths lead to the same file or folder. */
static int same_thing(const wchar_t *a, const wchar_t *b) {
    const wchar_t *path[2];
    BY_HANDLE_FILE_INFORMATION info[2];
    int i;
    path[0] = a;
    path[1] = b;
    for (i = 0; i < 2; i++) {
        const HANDLE f = CreateFileW(path[i], 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        const BOOL good = f != INVALID_HANDLE_VALUE && GetFileInformationByHandle(f, &info[i]);
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        if (!good) return 0;
    }
    return info[0].dwVolumeSerialNumber == info[1].dwVolumeSerialNumber && info[0].nFileIndexHigh == info[1].nFileIndexHigh &&
           info[0].nFileIndexLow == info[1].nFileIndexLow;
}

/* The layout that Windows wants, which the SDK leaves out. */
typedef struct Junction {
    DWORD tag;
    WORD  size, reserved;
    WORD  target_at, target_size, shown_at, shown_size;     /* in bytes */
    WCHAR text[PATH_CAP * 2 + 16];
} Junction;

static int make_junction(const wchar_t *at, const wchar_t *to) {
    static Junction j;
    wchar_t full[PATH_CAP], target[PATH_CAP + 8];
    size_t a, b;
    DWORD got;
    HANDLE dir;
    BOOL good;

    if (!GetFullPathNameW(to, PATH_CAP, full, NULL)) return 0;
    path_join(target, L"\\??\\", full);
    a = wcslen(target);
    b = wcslen(full);
    memset(&j, 0, sizeof j);
    j.tag = IO_REPARSE_TAG_MOUNT_POINT;
    j.target_size = (WORD)(a * sizeof(WCHAR));
    j.shown_at = (WORD)((a + 1) * sizeof(WCHAR));
    j.shown_size = (WORD)(b * sizeof(WCHAR));
    j.size = (WORD)(8 + (a + b + 2) * sizeof(WCHAR));
    memcpy(j.text, target, a * sizeof(WCHAR));
    memcpy(j.text + a + 1, full, b * sizeof(WCHAR));
    if (!CreateDirectoryW(at, NULL)) return 0;
    dir = CreateFileW(at, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    good = dir != INVALID_HANDLE_VALUE && DeviceIoControl(dir, FSCTL_SET_REPARSE_POINT, &j, (DWORD)j.size + 8, NULL, 0, &got, NULL);
    if (!good) {
        const DWORD code = GetLastError();
        if (dir != INVALID_HANDLE_VALUE) CloseHandle(dir);
        RemoveDirectoryW(at);               /* ours, and empty */
        SetLastError(code);
        return 0;
    }
    CloseHandle(dir);
    return 1;
}

static const char *share_dir(const wchar_t *from, const wchar_t *to) {
    const DWORD now = GetFileAttributesW(to);
    if (now != INVALID_FILE_ATTRIBUTES) {
        if (same_thing(from, to)) return NULL;
        if (!(now & FILE_ATTRIBUTE_REPARSE_POINT)) return wrong("There is a folder in the way of the shared files:", to);
        if (!RemoveDirectoryW(to)) return wrong("Could not renew a link to the shared files:", to);     /* the link alone */
    }
    if (!make_junction(to, from)) return wrong("Could not link to the shared files. Is this drive formatted as NTFS?", to);
    return NULL;
}

static const char *share_file(const wchar_t *from, const wchar_t *to) {
    if (path_exists(to)) {
        if (same_thing(from, to)) return NULL;
        /* An update put a new file in place of the one that was linked. */
        SetFileAttributesW(to, FILE_ATTRIBUTE_NORMAL);
        if (!DeleteFileW(to)) return wrong("Could not renew a link to the shared files:", to);
    }
    if (!CreateHardLinkW(to, from, NULL)) return wrong("Could not link to the shared files. Is this drive formatted as NTFS?", to);
    return NULL;
}

static int is_own(const wchar_t *name) {
    size_t i;
    for (i = 0; i < sizeof OWN / sizeof OWN[0]; i++) if (!lstrcmpiW(name, OWN[i])) return 1;
    return 0;
}

/* The files of a folder, and with `deep` also those in the folders in it. */
static const char *share_all(const wchar_t *from, const wchar_t *to, int deep) {
    wchar_t *a = (wchar_t *)malloc(PATH_CAP * sizeof *a), *b = (wchar_t *)malloc(PATH_CAP * sizeof *b);
    WIN32_FIND_DATAW d;
    HANDLE find = INVALID_HANDLE_VALUE;
    const char *bad = NULL;

    if (!a || !b) bad = "There is not enough memory.";
    else if (!path_make(to)) bad = wrong("Could not make a folder:", to);
    else {
        path_join(a, from, L"\\*");
        find = FindFirstFileW(a, &d);
        if (find == INVALID_HANDLE_VALUE) bad = wrong("Could not read the installed files:", from);
    }
    if (!bad) {
        do {
            const int is_dir = (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
            path_join(a, from, L"\\"); path_join(a, a, d.cFileName);
            path_join(b, to, L"\\");   path_join(b, b, d.cFileName);
            if (!is_dir) bad = share_file(a, b);
            else if (deep && !is_own(d.cFileName)) bad = share_all(a, b, 1);
        } while (!bad && FindNextFileW(find, &d));
    }
    if (find != INVALID_HANDLE_VALUE) FindClose(find);
    free(a);
    free(b);
    return bad;
}

/* A folder of the installation that is the same for every server. */
static const char *share_named(const wchar_t *installed, const wchar_t *dir, const wchar_t *name) {
    wchar_t from[PATH_CAP], to[PATH_CAP];
    path_join(from, installed, name);
    path_join(to, dir, name);
    return path_exists(from) ? share_dir(from, to) : NULL;
}

static const char *share_files(const wchar_t *installed, const wchar_t *dir, const wchar_t *name, int deep) {
    wchar_t from[PATH_CAP], to[PATH_CAP];
    path_join(from, installed, name);
    path_join(to, dir, name);
    return share_all(from, to, deep);
}

const char *share_make(const wchar_t *installed, const wchar_t *dir) {
    const char *bad = share_files(installed, dir, L"", 0);
    if (!bad) bad = share_files(installed, dir, L"\\ShooterGame", 0);
    if (!bad) bad = share_files(installed, dir, L"\\ShooterGame\\Binaries", 1);
    if (!bad) bad = share_named(installed, dir, L"\\Engine");
    if (!bad) bad = share_named(installed, dir, L"\\ShooterGame\\Content");
    if (!bad) bad = share_named(installed, dir, L"\\ShooterGame\\Plugins");
    return bad;
}
