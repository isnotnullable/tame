#include "measure.h"

#include <psapi.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* ---- what NtQuerySystemInformation gives ----------------------------- */

typedef LONG (WINAPI *QuerySystemFn)(int, void *, ULONG, ULONG *);
typedef LONG (WINAPI *QueryThreadFn)(HANDLE, int, void *, ULONG, ULONG *);
typedef HRESULT (WINAPI *ThreadNameFn)(HANDLE, PWSTR *);

typedef struct { USHORT length, room; WCHAR *text; } NtString;

typedef struct {
    LARGE_INTEGER kernel, user, made;
    ULONG  wait_time;
    void  *start;
    HANDLE pid, tid;
    LONG   priority, base_priority;
    ULONG  switches, state, wait_reason;
} NtThread;

typedef struct {
    ULONG         next, thread_count;
    LARGE_INTEGER private_working_set;
    ULONG         hard_faults, most_threads;
    ULONGLONG     cycles;
    LARGE_INTEGER made, user, kernel;
    NtString      name;
    LONG          base_priority;
    HANDLE        pid, parent;
    ULONG         handles, session;
    ULONG_PTR     key;
    SIZE_T        peak_virtual, virtual_size;
    ULONG         faults;
    SIZE_T        peak_working, working, peak_paged, paged, peak_nonpaged, nonpaged, pagefile, peak_pagefile, private_pages;
    LARGE_INTEGER io[6];
    NtThread      threads[1];
} NtProcess;

enum { SYSTEM_PROCESSES = 5, THREAD_START_ADDRESS = 9, KNOWN = 1024, WATCHED = 256 };

typedef struct { DWORD pid; ULONGLONG made, cycles; char name[64]; } Seen;
typedef struct { DWORD tid, pid; HANDLE handle; ULONGLONG cycles; ULONG switches; } Watched;
typedef struct { char name[64]; double core; } Usual;

static QuerySystemFn g_query_system;
static QueryThreadFn g_query_thread;
static ThreadNameFn  g_thread_name;
static double        g_cycles_per_ms;
static Usual         g_usual[KNOWN];
static int           g_usual_count;

double measure_now_ms(void) {
    static LARGE_INTEGER rate;
    LARGE_INTEGER t;
    if (!rate.QuadPart) QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)rate.QuadPart;
}

/* Every process and thread, or NULL. The caller frees it. */
static NtProcess *snapshot(void) {
    ULONG room = 1u << 20, need = 0;
    int tries;
    for (tries = 0; tries < 8 && g_query_system; tries++) {
        void *p = malloc(room);
        LONG res;
        if (!p) return NULL;
        res = g_query_system(SYSTEM_PROCESSES, p, room, &need);
        if (res >= 0) return (NtProcess *)p;
        free(p);
        room = need > room ? need + (1u << 18) : room * 2;
    }
    return NULL;
}

static const NtProcess *next_process(const NtProcess *p) {
    return p->next ? (const NtProcess *)((const char *)p + p->next) : NULL;
}

static void narrow(const WCHAR *from, int length, char *to, int room) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, from, length, to, room - 1, NULL, NULL);
    to[n > 0 ? n : 0] = 0;
}

static void process_name(const NtProcess *p, char *to, int room) {
    if (p->name.text && p->name.length) narrow(p->name.text, p->name.length / 2, to, room);
    else snprintf(to, (size_t)room, "%s", p->pid ? "?" : "Idle");
}

static ULONGLONG process_cycles(DWORD pid) {
    ULONG64 cycles = 0;
    const HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return 0;
    if (!QueryProcessCycleTime(h, &cycles)) cycles = 0;
    CloseHandle(h);
    return cycles;
}

static double filetime_ms(const FILETIME *t) {
    return (double)(((ULONGLONG)t->dwHighDateTime << 32) | t->dwLowDateTime) / 10000.0;
}

static double process_time_ms(DWORD pid) {
    FILETIME made, ended, kernel, user;
    double ms = 0.0;
    const HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return 0.0;
    if (GetProcessTimes(h, &made, &ended, &kernel, &user)) ms = filetime_ms(&kernel) + filetime_ms(&user);
    CloseHandle(h);
    return ms;
}

int measure_init(void) {
    const HMODULE nt = GetModuleHandleW(L"ntdll.dll"), base = GetModuleHandleW(L"kernelbase.dll");
    const HANDLE me = GetCurrentThread();
    const int priority = GetThreadPriority(me);
    ULONG64 from = 0, to = 0;
    double begin, end;

    g_query_system = (QuerySystemFn)(void *)GetProcAddress(nt, "NtQuerySystemInformation");
    g_query_thread = (QueryThreadFn)(void *)GetProcAddress(nt, "NtQueryInformationThread");
    if (base) g_thread_name = (ThreadNameFn)(void *)GetProcAddress(base, "GetThreadDescription");
    SetThreadPriority(me, THREAD_PRIORITY_HIGHEST);
    begin = measure_now_ms();
    if (!QueryThreadCycleTime(me, &from)) from = 0;
    do end = measure_now_ms(); while (end - begin < 500.0);
    if (!QueryThreadCycleTime(me, &to)) to = 0;
    SetThreadPriority(me, priority);
    g_cycles_per_ms = to > from ? (double)(to - from) / (end - begin) : 0.0;
    return g_query_system && g_cycles_per_ms > 0.0;
}

/* ---- programs outside ------------------------------------------------ */

static int see_all(const NtProcess *all, Seen *seen) {
    const NtProcess *p;
    int n = 0;
    for (p = all; p && n < KNOWN; p = next_process(p)) {
        if (!p->pid) continue;
        seen[n].pid = (DWORD)(ULONG_PTR)p->pid;
        seen[n].made = (ULONGLONG)p->made.QuadPart;
        seen[n].cycles = p->cycles;
        process_name(p, seen[n].name, sizeof seen[n].name);
        n++;
    }
    return n;
}

static double usual(const char *name) {
    int i;
    for (i = 0; i < g_usual_count; i++) if (!strcmp(g_usual[i].name, name)) return g_usual[i].core;
    return 0.0;
}

/* Adds up by program name what each did between two looks. */
static int add_up(const Seen *before, int before_count, const Seen *after, int after_count, double ms, Usual *sums) {
    int i, k, n = 0;
    for (i = 0; i < after_count; i++) {
        ULONGLONG from = 0;
        for (k = 0; k < before_count; k++) {
            if (before[k].pid == after[i].pid && before[k].made == after[i].made) { from = before[k].cycles; break; }
        }
        if (after[i].cycles < from) continue;
        for (k = 0; k < n; k++) if (!strcmp(sums[k].name, after[i].name)) break;
        if (k == n) {
            if (n == KNOWN) continue;
            memcpy(sums[n].name, after[i].name, sizeof sums[n].name);
            sums[n++].core = 0.0;
        }
        sums[k].core += (double)(after[i].cycles - from) / g_cycles_per_ms / ms * 100.0;
    }
    return n;
}

void measure_baseline(DWORD ms) {
    Seen *before = (Seen *)calloc(KNOWN, sizeof *before), *after = (Seen *)calloc(KNOWN, sizeof *after);
    NtProcess *all = snapshot();
    const double begin = measure_now_ms();
    if (before && after && all && g_cycles_per_ms > 0.0) {
        const int n = see_all(all, before);
        Sleep(ms);
        free(all);
        all = snapshot();
        g_usual_count = all ? add_up(before, n, after, see_all(all, after), measure_now_ms() - begin, g_usual) : 0;
    }
    free(all);
    free(before);
    free(after);
}

/* ---- threads --------------------------------------------------------- */

static int listed(const DWORD *pids, int count, DWORD pid) {
    int i;
    for (i = 0; i < count; i++) if (pids[i] == pid) return 1;
    return 0;
}

static void thread_label(const Watched *w, char *to, int room) {
    char own[40] = "", module[64] = "?";
    void *start = NULL;
    if (g_thread_name) {
        PWSTR text = NULL;
        if (SUCCEEDED(g_thread_name(w->handle, &text)) && text) {
            narrow(text, (int)wcslen(text), own, sizeof own);
            LocalFree(text);
        }
    }
    if (g_query_thread && g_query_thread(w->handle, THREAD_START_ADDRESS, &start, sizeof start, NULL) >= 0 && start) {
        const HANDLE p = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, w->pid);
        if (p) {
            HMODULE mods[512];
            DWORD bytes = 0, i;
            if (EnumProcessModules(p, mods, sizeof mods, &bytes)) {
                if (bytes > sizeof mods) bytes = sizeof mods;
                for (i = 0; i < bytes / sizeof mods[0]; i++) {
                    MODULEINFO info;
                    WCHAR name[64];
                    if (!GetModuleInformation(p, mods[i], &info, sizeof info)) continue;
                    if ((char *)start < (char *)info.lpBaseOfDll || (char *)start >= (char *)info.lpBaseOfDll + info.SizeOfImage) continue;
                    if (GetModuleBaseNameW(p, mods[i], name, 64)) narrow(name, (int)wcslen(name), module, sizeof module);
                    break;
                }
            }
            CloseHandle(p);
        }
    }
    if (own[0]) snprintf(to, (size_t)room, "%.30s (%.28s)", own, module);
    else snprintf(to, (size_t)room, "%.60s", module);
}

static void keep_thread(Measure *out, const MeasureThread *t) {
    int i = out->thread_count;
    if (i == MEASURE_THREADS && t->core <= out->threads[i - 1].core) return;
    if (i < MEASURE_THREADS) out->thread_count++;
    else i--;
    while (i > 0 && out->threads[i - 1].core < t->core) { out->threads[i] = out->threads[i - 1]; i--; }
    out->threads[i] = *t;
}

/* ---- graphics -------------------------------------------------------- */

/* Adds up a counter over the instances of these processes: pid_<number>_... */
static double counter_sum(PDH_HCOUNTER counter, const DWORD *pids, int count) {
    DWORD size = 0, n = 0, i;
    PDH_FMT_COUNTERVALUE_ITEM_W *items;
    double sum = 0.0;
    if (!counter || PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &n, NULL) != (PDH_STATUS)PDH_MORE_DATA) return -1.0;
    items = (PDH_FMT_COUNTERVALUE_ITEM_W *)malloc(size);
    if (!items) return -1.0;
    if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &n, items) != ERROR_SUCCESS) { free(items); return -1.0; }
    for (i = 0; i < n; i++) {
        unsigned long pid = 0;
        if (swscanf(items[i].szName, L"pid_%lu_", &pid) == 1 && listed(pids, count, pid)) sum += items[i].FmtValue.doubleValue;
    }
    free(items);
    return sum;
}

static PDH_HCOUNTER counter_add(PDH_HQUERY query, const wchar_t *path) {
    PDH_HCOUNTER c = NULL;
    return PdhAddEnglishCounterW(query, path, 0, &c) == ERROR_SUCCESS ? c : NULL;
}

/* ---- the measurement ------------------------------------------------- */

void measure_run(MeasureList list, void *user, DWORD ms, Measure *out) {
    static const double MB = 1048576.0;
    DWORD first[MEASURE_PIDS], last[MEASURE_PIDS];
    ULONGLONG cycles[MEASURE_PIDS];
    double times[MEASURE_PIDS], begin, took, sum_cycles = 0.0, sum_time = 0.0;
    PDH_HQUERY query = NULL;
    PDH_HCOUNTER engine = NULL, dedicated = NULL, shared = NULL;
    NtProcess *all;
    const NtProcess *p;
    Watched *watched = (Watched *)calloc(WATCHED, sizeof *watched);
    Seen *before = (Seen *)calloc(KNOWN, sizeof *before), *after = (Seen *)calloc(KNOWN, sizeof *after);
    Usual *sums = (Usual *)calloc(KNOWN, sizeof *sums);
    int first_count, last_count, watch_count = 0, before_count = 0, i, k;
    ULONG t;

    memset(out, 0, sizeof *out);
    out->core = -1.0;
    if (!watched || !before || !after || !sums) goto done;

    if (PdhOpenQueryW(NULL, 0, &query) == ERROR_SUCCESS) {
        engine = counter_add(query, L"\\GPU Engine(*)\\Utilization Percentage");
        dedicated = counter_add(query, L"\\GPU Process Memory(*)\\Dedicated Usage");
        shared = counter_add(query, L"\\GPU Process Memory(*)\\Shared Usage");
        PdhCollectQueryData(query);
    }
    first_count = list(user, first);
    all = snapshot();
    if (all) before_count = see_all(all, before);
    for (p = all; p; p = next_process(p)) {
        const DWORD pid = (DWORD)(ULONG_PTR)p->pid;
        if (!listed(first, first_count, pid)) continue;
        for (t = 0; t < p->thread_count && watch_count < WATCHED; t++) {
            Watched *w = &watched[watch_count];
            ULONG64 c = 0;
            w->tid = (DWORD)(ULONG_PTR)p->threads[t].tid;
            w->pid = pid;
            w->switches = p->threads[t].switches;
            w->handle = OpenThread(THREAD_QUERY_INFORMATION, FALSE, w->tid);
            if (!w->handle) continue;
            QueryThreadCycleTime(w->handle, &c);
            w->cycles = c;
            watch_count++;
        }
    }
    free(all);
    begin = measure_now_ms();
    for (i = 0; i < first_count; i++) { cycles[i] = process_cycles(first[i]); times[i] = process_time_ms(first[i]); }

    Sleep(ms);

    last_count = list(user, last);
    took = measure_now_ms() - begin;
    out->seconds = took / 1000.0;
    out->processes = last_count;
    for (i = 0; i < last_count; i++) {
        double c = (double)process_cycles(last[i]), s = process_time_ms(last[i]);
        PROCESS_MEMORY_COUNTERS_EX m;
        DWORD held = 0;
        HANDLE h;
        for (k = 0; k < first_count; k++) if (first[k] == last[i]) break;
        if (k < first_count) { c -= (double)cycles[k]; s -= times[k]; }
        else out->came++;
        if (c > 0.0) sum_cycles += c;
        if (s > 0.0) sum_time += s;
        h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, last[i]);
        if (!h) continue;
        memset(&m, 0, sizeof m);
        m.cb = sizeof m;
        if (GetProcessMemoryInfo(h, (PROCESS_MEMORY_COUNTERS *)&m, sizeof m)) {
            out->private_mb += (double)m.PrivateUsage / MB;
            out->working_mb += (double)m.WorkingSetSize / MB;
        }
        if (GetProcessHandleCount(h, &held)) out->handles += (int)held;
        CloseHandle(h);
        h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, last[i]);
        if (!h) continue;
        out->gdi += (int)GetGuiResources(h, GR_GDIOBJECTS);
        out->user += (int)GetGuiResources(h, GR_USEROBJECTS);
        CloseHandle(h);
    }
    for (i = 0; i < first_count; i++) if (!listed(last, last_count, first[i])) out->went++;
    if (g_cycles_per_ms > 0.0) out->core = sum_cycles / g_cycles_per_ms / took * 100.0;
    out->core_by_time = sum_time / took * 100.0;

    all = snapshot();
    for (i = 0; i < watch_count; i++) {
        MeasureThread one;
        ULONG64 c = 0;
        memset(&one, 0, sizeof one);
        if (!QueryThreadCycleTime(watched[i].handle, &c) || c < watched[i].cycles) c = watched[i].cycles;
        if (g_cycles_per_ms > 0.0) one.core = (double)(c - watched[i].cycles) / g_cycles_per_ms / took * 100.0;
        for (p = all; p; p = next_process(p)) {
            if ((DWORD)(ULONG_PTR)p->pid != watched[i].pid) continue;
            for (t = 0; t < p->thread_count; t++) {
                if ((DWORD)(ULONG_PTR)p->threads[t].tid == watched[i].tid) one.wakeups = (double)(p->threads[t].switches - watched[i].switches) * 1000.0 / took;
            }
        }
        out->wakeups += one.wakeups;
        if (one.core > 0.0 || one.wakeups > 0.0) {
            thread_label(&watched[i], one.name, sizeof one.name);
            keep_thread(out, &one);
        }
    }

    /* What programs outside did more than usual: the window manager, say. */
    if (all && g_cycles_per_ms > 0.0) {
        const int n = add_up(before, before_count, after, see_all(all, after), took, sums);
        for (k = 0; k < MEASURE_OTHERS; k++) {
            int best = -1;
            double most = 0.1;              /* less than this is noise */
            for (i = 0; i < n; i++) {
                const double more = sums[i].core - usual(sums[i].name);
                int ours = 0, j;
                for (j = 0; j < last_count; j++) {
                    int a;
                    for (a = 0; a < KNOWN && after[a].pid; a++) if (after[a].pid == last[j] && !strcmp(after[a].name, sums[i].name)) ours = 1;
                }
                if (!ours && more > most) { most = more; best = i; }
            }
            if (best < 0) break;
            memcpy(out->others[k].name, sums[best].name, sizeof out->others[k].name);
            out->others[k].core = most;
            out->other_count++;
            sums[best].core = -1e9;
        }
    }
    free(all);

    if (query) PdhCollectQueryData(query);
    out->gpu = counter_sum(engine, last, last_count);
    out->gpu_dedicated_mb = counter_sum(dedicated, last, last_count);
    out->gpu_shared_mb = counter_sum(shared, last, last_count);
    if (out->gpu_dedicated_mb > 0.0) out->gpu_dedicated_mb /= MB;
    if (out->gpu_shared_mb > 0.0) out->gpu_shared_mb /= MB;

done:
    if (query) PdhCloseQuery(query);
    for (i = 0; i < watch_count; i++) CloseHandle(watched[i].handle);
    free(watched);
    free(before);
    free(after);
    free(sums);
}
