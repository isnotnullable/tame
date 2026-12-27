/* Compares what launchers cost while nobody touches them: with their window
 * open and minimised, with nothing set up and while watching a stand-in server.
 *
 * targets.txt, beside this program, has one launcher per line:
 *     name|program|arguments|stand-in server to start first|PROGRAMDATA to give it
 * Paths are from this folder. The last three may be empty. In settings files
 * named *.template, which become files without that ending, @WINROOT@ turns
 * into this folder, and @ROOT@ into the same with slashes, as JSON wants.
 *
 * Every launcher runs inside a job, so its child processes are counted with it
 * and only what was started here is ever closed. Nothing is clicked. */
#include "../measure.h"

#include <tlhelp32.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { PATH_CAP = 1024, TARGETS = 24, WINDOW_LIMIT_MS = 60000 };
enum { SETTLE_MS = 15000, SAMPLE_MS = 30000, MINIMISE_MS = 4000, CLOSE_MS = 3000, CONTROL_MS = 10000, BASELINE_MS = 20000 };
#define SERVER_NAME L"ArkAscendedServer.exe"

typedef struct { char name[128]; wchar_t exe[PATH_CAP], args[PATH_CAP], server[PATH_CAP], data[PATH_CAP]; } Target;
typedef struct { HANDLE job, process; } Program;
typedef struct { char name[128]; int done[2]; Measure m[2]; double window_ms; } Result;

static wchar_t g_root[PATH_CAP];
static FILE   *g_out;
static HWND    g_banner;
static wchar_t g_banner_text[256];
static Target  g_targets[TARGETS];
static Result  g_results[TARGETS];

static void say(const char *format, ...) {
    va_list a;
    va_start(a, format);
    vprintf(format, a);
    va_end(a);
    fflush(stdout);
    if (!g_out) return;
    va_start(a, format);
    vfprintf(g_out, format, a);
    va_end(a);
    fflush(g_out);
}

/* ---- the note on the screen ------------------------------------------ */

static LRESULT CALLBACK banner_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        RECT r;
        const HDC dc = BeginPaint(hwnd, &ps);
        const HFONT font = CreateFontW(-17, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        const HGDIOBJ old = SelectObject(dc, font);
        GetClientRect(hwnd, &r);
        SetDCBrushColor(dc, RGB(20, 90, 105));
        FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
        SetTextColor(dc, RGB(255, 255, 255));
        SetBkMode(dc, TRANSPARENT);
        InflateRect(&r, -12, -10);
        DrawTextW(dc, g_banner_text, -1, &r, DT_WORDBREAK);
        SelectObject(dc, old);
        DeleteObject(font);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_CLOSE) return 0;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI banner_thread(void *ready) {
    WNDCLASSW wc;
    RECT area;
    MSG msg;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = banner_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"LauncherTestNote";
    RegisterClassW(&wc);
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0)) { area.right = 1024; area.bottom = 700; }
    g_banner = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"Launcher test", WS_POPUP,
                               area.right - 520, area.bottom - 110, 510, 100, NULL, NULL, wc.hInstance, NULL);
    ShowWindow(g_banner, SW_SHOWNOACTIVATE);
    SetEvent((HANDLE)ready);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) DispatchMessageW(&msg);
    return 0;
}

static void progress(int step, int steps, double left_ms, const char *doing) {
    wchar_t wide[160];
    int minutes = (int)(left_ms / 60000.0 + 0.99);
    if (minutes < 1) minutes = 1;
    MultiByteToWideChar(CP_UTF8, 0, doing, -1, wide, 160);
    _snwprintf(g_banner_text, 255, L"LAUNCHER TEST: step %d of %d, about %d min left\n%ls\nWindows open and close by themselves. Please don't close them.", step, steps, minutes, wide);
    if (g_banner) InvalidateRect(g_banner, NULL, TRUE);
    SetConsoleTitleW(g_banner_text);
    printf("[%d/%d, about %d min left] %s\n", step, steps, minutes, doing);
    fflush(stdout);
}

/* ---- programs -------------------------------------------------------- */

static int job_list(void *user, DWORD *pids) {
    union { JOBOBJECT_BASIC_PROCESS_ID_LIST list; char room[sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + MEASURE_PIDS * sizeof(ULONG_PTR)]; } u;
    int n = 0;
    DWORD i;
    memset(&u, 0, sizeof u);
    if (!QueryInformationJobObject((HANDLE)user, JobObjectBasicProcessIdList, &u, sizeof u, NULL) && GetLastError() != ERROR_MORE_DATA) return 0;
    for (i = 0; i < u.list.NumberOfProcessIdsInList && n < MEASURE_PIDS; i++) pids[n++] = (DWORD)u.list.ProcessIdList[i];
    return n;
}

/* The same without a stand-in server that the launcher started itself. */
static int launcher_list(void *user, DWORD *pids) {
    const int n = job_list(user, pids);
    int i, kept = 0;
    for (i = 0; i < n; i++) {
        wchar_t path[PATH_CAP], *name = NULL;
        DWORD size = PATH_CAP;
        const HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pids[i]);
        if (h) {
            if (QueryFullProcessImageNameW(h, 0, path, &size)) name = wcsrchr(path, L'\\');
            CloseHandle(h);
        }
        if (!name || lstrcmpiW(name + 1, SERVER_NAME)) pids[kept++] = pids[i];
    }
    return kept;
}

static int program_start(Program *p, const wchar_t *exe, const wchar_t *args, const wchar_t *data) {
    static wchar_t line[PATH_CAP * 2 + 8], dir[PATH_CAP], before[PATH_CAP];
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    wchar_t *slash;
    int good;

    memset(p, 0, sizeof *p);
    _snwprintf(line, PATH_CAP * 2 + 7, L"\"%ls\" %ls", exe, args);
    wcscpy(dir, exe);
    slash = wcsrchr(dir, L'\\');
    if (slash) *slash = 0;
    p->job = CreateJobObjectW(NULL, NULL);
    if (!p->job) return 0;
    memset(&limit, 0, sizeof limit);
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(p->job, JobObjectExtendedLimitInformation, &limit, sizeof limit);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (data[0]) {
        if (!GetEnvironmentVariableW(L"PROGRAMDATA", before, PATH_CAP)) before[0] = 0;
        SetEnvironmentVariableW(L"PROGRAMDATA", data);
    }
    good = CreateProcessW(exe, line, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, dir, &si, &pi);
    if (!good) say("  could not start it (Windows error %lu)\n", GetLastError());
    if (data[0]) SetEnvironmentVariableW(L"PROGRAMDATA", before[0] ? before : NULL);
    if (good && !AssignProcessToJobObject(p->job, pi.hProcess)) {
        say("  could not watch it (Windows error %lu)\n", GetLastError());
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        good = 0;
    }
    if (!good) {
        CloseHandle(p->job);
        memset(p, 0, sizeof *p);
        return 0;
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    p->process = pi.hProcess;
    return 1;
}

typedef struct { DWORD pids[MEASURE_PIDS]; int count, close; HWND found; } Look;

static BOOL CALLBACK look(HWND hwnd, LPARAM lp) {
    Look *s = (Look *)lp;
    DWORD pid = 0;
    RECT r;
    int i;
    GetWindowThreadProcessId(hwnd, &pid);
    for (i = 0; i < s->count; i++) if (s->pids[i] == pid) break;
    if (i == s->count || !IsWindowVisible(hwnd)) return TRUE;
    if (s->close) { PostMessageW(hwnd, WM_CLOSE, 0, 0); return TRUE; }
    if (!IsIconic(hwnd) && (!GetWindowRect(hwnd, &r) || r.right - r.left < 150 || r.bottom - r.top < 100)) return TRUE;
    s->found = hwnd;
    return FALSE;
}

static HWND program_window(const Program *p, int close) {
    Look s;
    s.count = job_list(p->job, s.pids);
    s.close = close;
    s.found = NULL;
    EnumWindows(look, (LPARAM)&s);
    return s.found;
}

static void program_end(Program *p, int ask) {
    DWORD pids[MEASURE_PIDS];
    const double begin = measure_now_ms();
    if (!p->job) return;
    if (ask) {
        program_window(p, 1);
        while (launcher_list(p->job, pids) && measure_now_ms() - begin < CLOSE_MS) Sleep(20);
    }
    TerminateJobObject(p->job, 0);
    WaitForSingleObject(p->process, 2000);
    CloseHandle(p->process);
    CloseHandle(p->job);
    memset(p, 0, sizeof *p);
}

/* ---- known loads ----------------------------------------------------- */

/* Works for `busy_us` in every `period_ms`, and sleeps the rest. */
static int be_a_load(double busy_us, double period_ms) {
    const double begin = measure_now_ms();
    double next = begin;
    if (busy_us <= 0.0 || period_ms <= 0.0) return 1;
    for (;;) {
        const double from = measure_now_ms();
        double wait;
        while (measure_now_ms() - from < busy_us / 1000.0) { }
        next += period_ms;
        if (next - begin > 120000.0) return 0;
        wait = next - measure_now_ms();
        if (wait > 0.0) Sleep((DWORD)wait);
    }
}

static int check_tool(void) {
    static const struct { double busy_us, period_ms; } LOADS[3] = { { 100.0, 100.0 }, { 500.0, 50.0 }, { 2500.0, 50.0 } };
    wchar_t self[PATH_CAP], args[64];
    int i, good = 1;
    GetModuleFileNameW(NULL, self, PATH_CAP);
    say("\nChecking the tool against programs whose load is known\n");
    for (i = 0; i < 3; i++) {
        const double real = LOADS[i].busy_us / 1000.0 / LOADS[i].period_ms * 100.0;
        Program p;
        Measure m;
        int right;
        _snwprintf(args, 63, L"--load %d %d", (int)LOADS[i].busy_us, (int)LOADS[i].period_ms);
        args[63] = 0;
        if (!program_start(&p, self, args, L"")) return 0;
        Sleep(1000);
        measure_run(job_list, p.job, CONTROL_MS, &m);
        program_end(&p, 0);
        right = m.core > real * 0.8 - 0.05 && m.core < real * 1.25 + 0.1;
        if (!right) good = 0;
        say("  real load %.2f%%: measured %.3f%% by cycles, %.3f%% by processor time  %s\n", real, m.core, m.core_by_time, right ? "ok" : "WRONG");
    }
    say(good ? "  The cycle figures can be trusted.\n" : "  The cycle figures can't be trusted on this PC.\n");
    return good;
}

/* ---- one launcher ---------------------------------------------------- */

static void figure(const char *name, double v, const char *unit) {
    if (v < 0.0) say("    %-24s not available\n", name);
    else say("    %-24s %.3f %s\n", name, v, unit);
}

static void show(const char *when, const Measure *m) {
    int i;
    say("  %s, %.0f s, %d process%s\n", when, m->seconds, m->processes, m->processes == 1 ? "" : "es");
    figure("processor, by cycles", m->core, "% of one core");
    figure("processor, by time", m->core_by_time, "% of one core");
    figure("wakeups", m->wakeups, "a second");
    figure("private memory", m->private_mb, "MB");
    figure("working set", m->working_mb, "MB");
    say("    %-24s %d handles, %d GDI, %d USER\n", "objects", m->handles, m->gdi, m->user);
    figure("graphics card", m->gpu, "%");
    figure("graphics memory", m->gpu_dedicated_mb, "MB dedicated");
    figure("", m->gpu_shared_mb, "MB shared");
    if (m->came || m->went) say("    processes that came and went while measuring: %d and %d\n", m->came, m->went);
    for (i = 0; i < m->thread_count; i++) say("    thread %-62s %7.3f%%  %6.1f wakeups/s\n", m->threads[i].name, m->threads[i].core, m->threads[i].wakeups);
    for (i = 0; i < m->other_count; i++) say("    outside, more than usual: %-43s %7.3f%%\n", m->others[i].name, m->others[i].core);
}

/* 0: its window was closed, or it ended, before the end. */
static int measure_target(const Target *t, Result *r) {
    Program server, launcher;
    HWND hwnd = NULL;
    double begin;
    char title[300] = "";
    wchar_t wide[128];
    int whole = 1;

    memset(&server, 0, sizeof server);
    r->done[0] = r->done[1] = 0;
    if (GetFileAttributesW(t->exe) == INVALID_FILE_ATTRIBUTES) { say("  not found, skipped\n"); return 1; }
    if (t->server[0]) {
        if (!program_start(&server, t->server, L"", L"")) return 1;
        Sleep(8000);                        /* until its log says that it has started */
    }
    begin = measure_now_ms();
    if (!program_start(&launcher, t->exe, t->args, t->data)) { program_end(&server, 0); return 1; }
    while (!hwnd && measure_now_ms() - begin < WINDOW_LIMIT_MS) {
        DWORD pids[MEASURE_PIDS];
        hwnd = program_window(&launcher, 0);
        r->window_ms = measure_now_ms() - begin;
        if (!hwnd && !job_list(launcher.job, pids)) break;
        if (!hwnd) Sleep(5);
    }
    if (!hwnd) { say("  no window seen\n"); whole = 0; goto done; }
    Sleep(SETTLE_MS);
    hwnd = program_window(&launcher, 0);
    if (hwnd && GetWindowTextW(hwnd, wide, 128)) WideCharToMultiByte(CP_UTF8, 0, wide, -1, title, sizeof title, NULL, NULL);
    say("  window: \"%s\", after %.0f ms\n", title, r->window_ms);
    if (!hwnd) { whole = 0; goto done; }
    measure_run(launcher_list, launcher.job, SAMPLE_MS, &r->m[0]);
    if (!IsWindow(hwnd)) { whole = 0; goto done; }
    r->done[0] = 1;
    show("window open", &r->m[0]);
    ShowWindowAsync(hwnd, SW_MINIMIZE);
    Sleep(MINIMISE_MS);
    if (!IsIconic(hwnd) && IsWindowVisible(hwnd)) say("  it did not minimise, so the next figures are with it open\n");
    measure_run(launcher_list, launcher.job, SAMPLE_MS, &r->m[1]);
    if (!IsWindow(hwnd)) { whole = 0; goto done; }
    r->done[1] = 1;
    show("minimised", &r->m[1]);
done:
    program_end(&launcher, 1);
    program_end(&server, 0);
    Sleep(1500);
    return whole;
}

/* ---- getting ready --------------------------------------------------- */

/* Copies every <path>.template to <path>, with this folder filled in. */
static void fill_templates(const wchar_t *dir) {
    wchar_t pattern[PATH_CAP];
    WIN32_FIND_DATAW found;
    HANDLE h;
    _snwprintf(pattern, PATH_CAP - 1, L"%ls\\*", dir);
    pattern[PATH_CAP - 1] = 0;
    h = FindFirstFileW(pattern, &found);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        wchar_t path[PATH_CAP];
        const size_t n = wcslen(found.cFileName);
        if (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L"..")) continue;
        _snwprintf(path, PATH_CAP - 1, L"%ls\\%ls", dir, found.cFileName);
        path[PATH_CAP - 1] = 0;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { fill_templates(path); continue; }
        if (n > 9 && !wcscmp(found.cFileName + n - 9, L".template")) {
            static char text[65536];
            char root[PATH_CAP * 3], *at, *from = text, *c;
            FILE *f = _wfopen(path, L"rb"), *to;
            size_t size;
            if (!f) continue;
            size = fread(text, 1, sizeof text - 1, f);
            fclose(f);
            text[size] = 0;
            path[wcslen(path) - 9] = 0;
            to = _wfopen(path, L"wb");
            if (!to) continue;
            while ((at = strchr(from, '@')) != NULL) {
                const int plain = !strncmp(at, "@WINROOT@", 9), slashes = !strncmp(at, "@ROOT@", 6);
                fwrite(from, 1, (size_t)(at - from), to);
                from = at + (plain ? 9 : slashes ? 6 : 1);
                if (!plain && !slashes) { fputc('@', to); continue; }
                WideCharToMultiByte(CP_UTF8, 0, g_root, -1, root, sizeof root, NULL, NULL);
                for (c = root; slashes && *c; c++) if (*c == '\\') *c = '/';
                fputs(root, to);
            }
            fputs(from, to);
            fclose(to);
        }
    } while (FindNextFileW(h, &found));
    FindClose(h);
}

static void take_path(const char *field, wchar_t *to) {
    wchar_t wide[PATH_CAP];
    to[0] = 0;
    if (!field[0]) return;
    MultiByteToWideChar(CP_UTF8, 0, field, -1, wide, PATH_CAP);
    _snwprintf(to, PATH_CAP - 1, L"%ls%ls", g_root, wide);
    to[PATH_CAP - 1] = 0;
}

static int read_targets(void) {
    wchar_t path[PATH_CAP];
    char line[2048];
    int n = 0;
    FILE *f;
    _snwprintf(path, PATH_CAP - 1, L"%lstargets.txt", g_root);
    f = _wfopen(path, L"rb");
    if (!f) return 0;
    while (n < TARGETS && fgets(line, sizeof line, f)) {
        const char *field[5] = { line, "", "", "", "" };
        char *c;
        int k = 1;
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#') continue;
        for (c = line; *c; c++) if (*c == '|' && k < 5) { *c = 0; field[k++] = c + 1; }
        snprintf(g_targets[n].name, sizeof g_targets[n].name, "%s", field[0]);
        take_path(field[1], g_targets[n].exe);
        MultiByteToWideChar(CP_UTF8, 0, field[2], -1, g_targets[n].args, PATH_CAP);
        take_path(field[3], g_targets[n].server);
        take_path(field[4], g_targets[n].data);
        n++;
    }
    fclose(f);
    return n;
}

static int real_ark_running(void) {
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e;
    int found = 0;
    if (snap == INVALID_HANDLE_VALUE) return 0;
    memset(&e, 0, sizeof e);
    e.dwSize = sizeof e;
    if (Process32FirstW(snap, &e)) do {
        if (!lstrcmpiW(e.szExeFile, SERVER_NAME) || !lstrcmpiW(e.szExeFile, L"ArkAscended.exe")) found = 1;
    } while (Process32NextW(snap, &e));
    CloseHandle(snap);
    return found;
}

static void computer(void) {
    char cpu[128] = "unknown", gpu[256] = "unknown";
    DWORD size = sizeof cpu;
    MEMORYSTATUSEX m;
    SYSTEM_INFO info;
    DISPLAY_DEVICEW d;
    RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString", RRF_RT_REG_SZ, NULL, cpu, &size);
    memset(&m, 0, sizeof m);
    m.dwLength = sizeof m;
    GlobalMemoryStatusEx(&m);
    GetSystemInfo(&info);
    memset(&d, 0, sizeof d);
    d.cb = sizeof d;
    if (EnumDisplayDevicesW(NULL, 0, &d, 0)) WideCharToMultiByte(CP_UTF8, 0, d.DeviceString, -1, gpu, sizeof gpu, NULL, NULL);
    say("Processor: %s (%lu threads)\nMemory: %.0f GB\nGraphics: %s\nARK or its server running at the start: %s\n",
        cpu, info.dwNumberOfProcessors, (double)m.ullTotalPhys / 1073741824.0, gpu, real_ark_running() ? "yes" : "no");
}

static void summary(int count) {
    int i, k;
    say("\nSUMMARY (processor: percent of one core, by cycles)\n");
    say("%-44s %9s %9s %10s %10s %10s\n", "", "open", "minimised", "wakeups/s", "memory MB", "gpu MB");
    for (i = 0; i < count; i++) {
        const Result *r = &g_results[i];
        say("%-44s", r->name);
        for (k = 0; k < 2; k++) {
            if (r->done[k]) say(" %9.3f", r->m[k].core);
            else say(" %9s", "-");
        }
        if (r->done[0]) say(" %10.1f %10.1f %10.1f", r->m[0].wakeups, r->m[0].private_mb, r->m[0].gpu_dedicated_mb);
        say("\n");
    }
}

int main(int argc, char **argv) {
    static const double TARGET_MS = SETTLE_MS + 2.0 * SAMPLE_MS + MINIMISE_MS + 8000.0;
    wchar_t path[PATH_CAP];
    HANDLE ready;
    DWORD n;
    int i, count, steps, trusted;

    if (argc == 4 && !strcmp(argv[1], "--load")) return be_a_load(atof(argv[2]), atof(argv[3]));
    n = GetModuleFileNameW(NULL, g_root, PATH_CAP);
    if (!n || n >= PATH_CAP) return 1;
    while (n && g_root[n - 1] != L'\\') n--;
    g_root[n] = 0;
    CreateMutexW(NULL, FALSE, L"Local\\LauncherCompare");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(NULL, L"The launcher test is already running.", L"Launcher test", MB_OK | MB_TOPMOST);
        return 1;
    }
    _snwprintf(path, PATH_CAP - 1, L"%lscpu-results.txt", g_root);
    g_out = _wfopen(path, L"wb");
    if (!g_out) { printf("Could not write cpu-results.txt here.\n"); return 1; }
    count = read_targets();
    if (!count) { say("targets.txt is missing or empty.\n"); return 1; }
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
    fill_templates(g_root[0] ? g_root : L".");
    ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    CreateThread(NULL, 0, banner_thread, ready, 0, NULL);
    WaitForSingleObject(ready, 3000);

    steps = count + 1;
    progress(1, steps, count * TARGET_MS + 60000.0, "Checking the measuring tool itself");
    computer();
    if (!measure_init()) say("This PC gives no cycle counts, so only processor times are measured.\n");
    trusted = check_tool();
    measure_baseline(BASELINE_MS);
    for (i = 0; i < count; i++) {
        int tries;
        snprintf(g_results[i].name, sizeof g_results[i].name, "%s", g_targets[i].name);
        progress(i + 2, steps, (count - i) * TARGET_MS, g_targets[i].name);
        say("\n%s\n", g_targets[i].name);
        for (tries = 0; tries < 2; tries++) {
            if (measure_target(&g_targets[i], &g_results[i])) break;
            say("  it was closed before the end%s\n", tries ? ", so its figures are missing" : ", trying once more");
        }
    }
    summary(count);
    if (!trusted) say("The tool failed its own check, so don't trust the figures by cycles.\n");
    say("\nFinished.\n");
    fclose(g_out);
    g_out = NULL;
    if (g_banner) ShowWindow(g_banner, SW_HIDE);
    SetConsoleTitleW(L"Launcher test: FINISHED");
    if (argc < 2 || strcmp(argv[1], "--quiet")) {
        MessageBoxW(NULL, L"Finished. You can close everything now.\n\nThe results are in cpu-results.txt.", L"Launcher test",
                    MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);
    }
    return 0;
}
