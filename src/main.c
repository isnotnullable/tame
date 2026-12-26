/* The window. Everything that is drawn comes from ui.cpp. */
#ifndef UNICODE
#  define UNICODE
#endif
#ifndef _UNICODE
#  define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#include "launcher.h"
#include "resource.h"

#define WINDOW_CLASS L"ArkServerLauncher"
#define WINDOW_TITLE L"TAME - ARK: Survival Ascended servers"

/* The window at 96 DPI: at first, and at least. */
enum { BASE_WIDTH = 1240, BASE_HEIGHT = 780, LEAST_WIDTH = 940, LEAST_WITHOUT_LOG = 450, LEAST_HEIGHT = 600 };

/* How close to an edge the mouse takes hold of it, at 96 DPI. */
enum { EDGE = 6 };

/* How many frames follow the last input, so that the panels settle. */
enum { FRAMES_AFTER_INPUT = 3 };

/* Milliseconds from one frame to the next, at least. A mouse that only passes
 * over the window needs fewer than dragging and typing do. After it has come to
 * rest there are a few more, because the tips wait for that. */
enum { PACE = 4, PACE_MOUSE = 12, GATHER = 8, MOUSE_RESTS = 100, LOOKS_FOR_TIPS = 3 };

/* Names that older SDKs lack. */
enum { ATTR_DARK_MODE = 20, ATTR_CORNERS = 33, ATTR_BORDER_COLOUR = 34, CORNERS_ROUND = 2 };
#ifndef WM_DPICHANGED
#  define WM_DPICHANGED 0x02E0
#endif

static struct {
    HWND     hwnd;
    float    scale;             /* 1 at 96 DPI */
    int      on_gpu;            /* the graphics card draws, and not the processor */
    UINT     resize_w, resize_h;    /* a new size for the graphics card to take before the next frame */
    int      focused;
    int      ui_ready;
    int      log_shown;         /* the window is as wide as that needs */
    int      frames;            /* to draw before resting */
    int      follow;            /* how many more may come, for as long as the picture changes */
    int      only_mouse;        /* those are for a mouse that passes over the window */
    int      passed;            /* the mouse has just passed over the window */
    int      tips;              /* how many looks for tips are still to come */
    double   tips_at;           /* when the next one is */
    double   ticked_at;         /* when the servers were last looked after */
    double   drawn_at;          /* the last frame, in milliseconds */
    int      draw_all;          /* in the next frame, and not only what has changed */
    int      drawing;           /* inside frame() */
    UiLayout layout;            /* of the last frame */
} app;

static int fail(const wchar_t *text) {
    MessageBoxW(NULL, text, L"TAME", MB_OK | MB_ICONERROR);
    return 1;
}

/* The launcher's own icon, in the size that this metric asks for. A build without
 * launcher.rc has none and gets the system's. */
static HICON own_icon(HINSTANCE inst, int across, int down) {
    const HICON icon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(ICON_LAUNCHER), IMAGE_ICON,
                                         GetSystemMetrics(across), GetSystemMetrics(down), LR_SHARED);
    return icon ? icon : LoadIconW(NULL, IDI_APPLICATION);
}

/* ---- display scale --------------------------------------------------- */

typedef void (*AnyFn)(void);
typedef BOOL (WINAPI *SetDpiContextFn)(HANDLE);
typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);

/* Functions that Windows versions before 10 do not have. */
static AnyFn user32(const char *name) {
    const HMODULE lib = GetModuleHandleW(L"user32.dll");
    return lib ? (AnyFn)GetProcAddress(lib, name) : NULL;
}

/* Without this, Windows stretches the picture on scaled displays and it blurs. */
static void dpi_aware(void) {
    const SetDpiContextFn set = (SetDpiContextFn)user32("SetProcessDpiAwarenessContext");
    if (set && set((HANDLE)(INT_PTR)-4)) return;    /* each monitor by itself, version 2 */
    SetProcessDPIAware();
}

static float window_scale(HWND hwnd) {
    const GetDpiForWindowFn get = (GetDpiForWindowFn)user32("GetDpiForWindow");
    UINT dpi = get ? get(hwnd) : 0;
    if (!dpi) {
        const HDC dc = GetDC(NULL);
        if (dc) {
            dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX);
            ReleaseDC(NULL, dc);
        }
    }
    return dpi ? (float)dpi / 96.0f : 1.0f;
}

/* ---- the window ------------------------------------------------------ */

/* The system draws no title bar here, so keep its shadow and, on Windows 11,
 * the round corners and a border in our colour. Older versions refuse what
 * they do not know. */
static void frame_look(HWND hwnd) {
    MARGINS sliver;
    const BOOL dark = TRUE;
    const DWORD corners = CORNERS_ROUND;
    COLORREF border;
    float c[4];

    memset(&sliver, 0, sizeof sliver);
    sliver.cyTopHeight = 1;
    DwmExtendFrameIntoClientArea(hwnd, &sliver);
    DwmSetWindowAttribute(hwnd, ATTR_DARK_MODE, &dark, sizeof dark);
    DwmSetWindowAttribute(hwnd, ATTR_CORNERS, &corners, sizeof corners);
    ui_backdrop(c);
    border = RGB((int)(c[0] * 255.0f + 0.5f), (int)(c[1] * 255.0f + 0.5f), (int)(c[2] * 255.0f + 0.5f));
    DwmSetWindowAttribute(hwnd, ATTR_BORDER_COLOUR, &border, sizeof border);
}

static RECT work_area(HWND hwnd) {
    MONITORINFO info;
    RECT r;

    memset(&info, 0, sizeof info);
    info.cbSize = sizeof info;
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info)) return info.rcWork;
    r.left = r.top = 0;
    r.right = GetSystemMetrics(SM_CXSCREEN);
    r.bottom = GetSystemMetrics(SM_CYSCREEN);
    return r;
}

static void first_size(HWND hwnd) {
    const RECT room = work_area(hwnd);
    int w = (int)((float)BASE_WIDTH * app.scale + 0.5f), h = (int)((float)BASE_HEIGHT * app.scale + 0.5f);
    if (w > room.right - room.left) w = room.right - room.left;
    if (h > room.bottom - room.top) h = room.bottom - room.top;
    SetWindowPos(hwnd, NULL, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

static void centre(HWND hwnd) {
    const RECT room = work_area(hwnd);
    RECT r;
    GetWindowRect(hwnd, &r);
    SetWindowPos(hwnd, NULL, room.left + ((room.right - room.left) - (r.right - r.left)) / 2,
                 room.top + ((room.bottom - room.top) - (r.bottom - r.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* Follow the live log as it comes and goes, and stay on the display. */
static void fit_log(void) {
    const RECT room = work_area(app.hwnd);
    RECT r;
    int w;
    if (app.log_shown == core_log_shown()) return;
    app.log_shown = core_log_shown();
    GetWindowRect(app.hwnd, &r);
    w = (int)(ui_width((float)(r.right - r.left), app.log_shown) + 0.5f);
    if (w > room.right - room.left) w = room.right - room.left;
    if (r.left + w > room.right) r.left = room.right - w;
    SetWindowPos(app.hwnd, NULL, r.left, r.top, w, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    app.frames = FRAMES_AFTER_INPUT;
}

/* `all`: draw it all, and not only what has changed. Returns whether the picture
 * is another one now. The graphics card cannot tell, so that it always is. */
static int frame(int show, int all) {
    int changed = 1;
    app.drawing = 1;
    if (app.on_gpu && app.resize_w && app.resize_h) gpu_resize(app.resize_w, app.resize_h);
    app.resize_w = app.resize_h = 0;
    ui_new_frame();
    ui_build(app.focused, &app.layout);
    if (app.on_gpu) {
        float colour[4];
        ui_backdrop(colour);
        if (gpu_begin(colour)) {
            ui_draw_on_gpu();
            if (show) gpu_present();
        }
    } else {
        changed = soft_draw(show ? app.hwnd : NULL, all);
    }
    if (app.layout.close) PostMessageW(app.hwnd, WM_CLOSE, 0, 0);
    if (app.layout.minimize) PostMessageW(app.hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
    fit_log();
    app.drawing = 0;
    return changed;
}

/* GetTickCount only moves every 16 ms. */
static double now_ms(void) {
    LARGE_INTEGER now, each_second;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&each_second);
    return (double)now.QuadPart * 1000.0 / (double)each_second.QuadPart;
}

/* Wait until the screen has been put together, so that the next time finds the
 * picture finished. */
static void pace(void) {
    const double least = app.only_mouse ? PACE_MOUSE : PACE;
    int tries = 0;
    do {
        if (app.on_gpu ? tries > 0 : FAILED(DwmFlush())) Sleep(10);
        else if (tries >= 4) Sleep(1);      /* it does not wait here */
        tries++;
    } while (now_ms() - app.drawn_at < least);
    app.drawn_at = now_ms();
}

/* What a message asks for. Most need a few frames. A mouse that passes over the
 * window, with no button down, needs none as long as it stays over the same
 * things, and else one, and more only if that changed something. So does the wheel. */
static void wake(const MSG *msg) {
    const int passes = (msg->message == WM_MOUSEMOVE && !(msg->wParam & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) || msg->message == WM_NCMOUSEMOVE;
    POINT p;
    if (msg->message == WM_MOUSEWHEEL && app.frames < 1) { app.frames = 1; app.follow = FRAMES_AFTER_INPUT - 1; app.only_mouse = 0; return; }
    if (!passes) { app.frames = FRAMES_AFTER_INPUT; app.only_mouse = 0; return; }
    app.passed = 1;
    app.tips = LOOKS_FOR_TIPS;
    app.tips_at = now_ms() + MOUSE_RESTS;
    p.x = GET_X_LPARAM(msg->lParam);
    p.y = GET_Y_LPARAM(msg->lParam);
    if (msg->message == WM_NCMOUSEMOVE) ScreenToClient(app.hwnd, &p);
    if (!ui_mouse_matters(p.x, p.y)) return;
    app.follow = FRAMES_AFTER_INPUT - 1;
    if (app.frames < 1) { app.frames = 1; app.only_mouse = 1; }
}

/* Which edge or corner is at this place in the window, or HTNOWHERE. */
static LRESULT edge_at(HWND hwnd, POINT p) {
    const int near_by = (int)((float)EDGE * app.scale + 0.5f);
    RECT r;
    int left, right, top, bottom;
    if (IsZoomed(hwnd)) return HTNOWHERE;
    GetClientRect(hwnd, &r);
    left = p.x < near_by;
    right = p.x >= r.right - near_by;
    top = p.y < near_by;
    bottom = p.y >= r.bottom - near_by;
    if (top) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
    if (bottom) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
    return left ? HTLEFT : right ? HTRIGHT : HTNOWHERE;
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (app.ui_ready && ui_message(hwnd, msg, wp, lp)) return 1;

    switch (msg) {
    case WM_NCCALCSIZE:
        return 0;                           /* all of the window is ours to draw in */
    case WM_GETMINMAXINFO: {
        MINMAXINFO *info = (MINMAXINFO *)lp;
        const float scale = app.scale > 0 ? app.scale : 1.0f;
        info->ptMinTrackSize.x = (LONG)((float)(core_log_shown() ? LEAST_WIDTH : LEAST_WITHOUT_LOG) * scale);
        info->ptMinTrackSize.y = (LONG)((float)LEAST_HEIGHT * scale);
        return 0;
    }
    case WM_NCHITTEST: {
        LRESULT edge;
        POINT p;
        p.x = GET_X_LPARAM(lp);
        p.y = GET_Y_LPARAM(lp);
        ScreenToClient(hwnd, &p);
        edge = edge_at(hwnd, p);
        if (edge != HTNOWHERE) return edge;
        /* The strip moves the window, except where its buttons are. */
        if (p.x >= 0 && p.y >= 0 && (float)p.y < app.layout.title_height && (float)p.x < app.layout.buttons_left) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_NCACTIVATE:
        return DefWindowProcW(hwnd, msg, wp, -1);   /* or Windows paints a title bar of its own */
    case WM_ACTIVATE:
        app.focused = LOWORD(wp) != WA_INACTIVE;
        break;
    case WM_SIZE:
        /* The main loop rests while an edge is being dragged. */
        app.draw_all = 1;
        app.resize_w = (UINT)LOWORD(lp);
        app.resize_h = (UINT)HIWORD(lp);
        if (wp != SIZE_MINIMIZED && app.ui_ready && !app.drawing && IsWindowVisible(hwnd)) frame(1, 1);
        return 0;
    case WM_PAINT: {                        /* Windows lost the picture, or a part of it */
        PAINTSTRUCT paint;
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        app.draw_all = 1;
        if (app.ui_ready && !app.drawing) frame(1, 1);
        return 0;
    }
    case WM_DPICHANGED: {                   /* moved to a display with another scale */
        const RECT *r = (const RECT *)lp;
        app.scale = (float)HIWORD(wp) / 96.0f;
        if (app.ui_ready) ui_rescale(app.scale);
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_KEYMENU) return 0;  /* Alt alone opens no menu */
        break;
    case WM_CLOSE:
        if (schedule_working() && MessageBoxW(hwnd, L"A scheduled restart or update is under way. When TAME closes now, the servers stay stopped until you start them.\n\nClose it anyway?",
                                              WINDOW_TITLE, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_ENDSESSION:                     /* Windows closes, and nothing after this is sure to run */
        if (wp) core_save_all();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* -measure: how long the frames take, for the tests. Goes into measure.txt. */
static void measure(void) {
    enum { FRAMES = 200 };
    static const char *const WHAT[2] = { "whole", "unchanged" };
    LARGE_INTEGER second, a, b;
    wchar_t path[PATH_CAP];
    FILE *f;
    int i, k;
    core_root_file(path, L"measure.txt");
    f = _wfopen(path, L"w");
    if (!f) return;
    QueryPerformanceFrequency(&second);
    for (k = 0; k < 2; k++) {
        double sum = 0, most = 0;
        for (i = 0; i < FRAMES; i++) {
            double ms;
            QueryPerformanceCounter(&a);
            frame(1, !k);
            QueryPerformanceCounter(&b);
            ms = (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)second.QuadPart;
            sum += ms;
            if (ms > most) most = ms;
        }
        fprintf(f, "%s %.3f %.3f\n", WHAT[k], sum / FRAMES, most);
    }
    fclose(f);
}

/* Whether this word is on the command line. */
static int told(const char *cmd, const char *word) {
    const size_t n = strlen(word);
    while (*cmd) {
        cmd += strspn(cmd, " \t\"");
        if (!_strnicmp(cmd, word, n) && (!cmd[n] || strchr(" \t\"", cmd[n]))) return 1;
        cmd += strcspn(cmd, " \t\"");
    }
    return 0;
}

/* Two of these over the same servers would get in each other's way. True when
 * another one from this folder is open already, which then comes forward. */
static int open_already(void) {
    wchar_t path[1024], name[64];
    unsigned hash = 2166136261u;
    DWORD i, n = GetModuleFileNameW(NULL, path, 1024);
    HWND other;
    while (n && path[n - 1] != L'\\') n--;
    for (i = 0; i < n; i++) hash = (hash ^ (unsigned)towlower(path[i])) * 16777619u;
    wsprintfW(name, L"Local\\ArkServerLauncher-%08x", hash);
    if (!CreateMutexW(NULL, FALSE, name) || GetLastError() != ERROR_ALREADY_EXISTS) return 0;  /* ours until this program ends */
    other = FindWindowW(WINDOW_CLASS, NULL);
    if (other) {
        if (IsIconic(other)) ShowWindow(other, SW_RESTORE);
        SetForegroundWindow(other);
    }
    return 1;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    WNDCLASSEXW wc;
    int i, running = 1, some_run;
    DWORD rest;

    (void)prev;
    if (open_already()) return 0;
    dpi_aware();
    core_init();

    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = own_icon(inst, SM_CXICON, SM_CYICON);
    wc.hIconSm = own_icon(inst, SM_CXSMICON, SM_CYSMICON);
    wc.lpszClassName = WINDOW_CLASS;
    if (!RegisterClassExW(&wc)) return fail(L"Could not set up the window.");

    /* A caption in name only: it keeps the shadow and the taskbar behaviour,
     * and WM_NCCALCSIZE takes the system's title bar away. */
    app.hwnd = CreateWindowExW(0, WINDOW_CLASS, WINDOW_TITLE, WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME,
                               0, 0, BASE_WIDTH, BASE_HEIGHT, NULL, NULL, inst, NULL);
    if (!app.hwnd) return fail(L"Could not open a window.");
    app.scale = window_scale(app.hwnd);
    app.focused = 1;
    first_size(app.hwnd);

    /* The processor draws, unless the graphics card is asked for and works. */
    app.on_gpu = told(cmd, "-gpu") && !told(cmd, "-nogpu") && gpu_start(app.hwnd);
    ui_create(app.scale, app.on_gpu);
    if (app.on_gpu && !ui_attach(app.hwnd, gpu_device(), gpu_context())) {
        ui_destroy();
        gpu_stop();
        app.on_gpu = 0;
        ui_create(app.scale, 0);
    }
    if (!app.on_gpu && !ui_attach(app.hwnd, NULL, NULL)) {
        ui_destroy();
        return fail(L"Could not start the interface.");
    }
    app.log_shown = 1;
    app.ui_ready = 1;
    frame_look(app.hwnd);

    /* The panels take a few frames to settle. Get that over with before anyone
     * looks. */
    for (i = 0; i < 4; i++) frame(0, 0);
    centre(app.hwnd);
    ShowWindow(app.hwnd, show == SW_HIDE ? SW_SHOWNORMAL : show);
    UpdateWindow(app.hwnd);
    app.frames = FRAMES_AFTER_INPUT;
    if (told(cmd, "-measure")) { measure(); running = 0; }

    while (running) {
        double now, due;
        MSG msg;

        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { running = 0; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            wake(&msg);
        }
        if (!running) break;
        if (app.frames > 0 && !IsIconic(app.hwnd)) {
            const int all = app.draw_all;
            app.frames--;
            app.draw_all = 0;
            pace();
            if (frame(1, all) && app.follow > 0 && app.frames < 1) { app.frames = 1; app.follow--; }
            continue;
        }
        /* A mouse can move a thousand times a second. Let that gather for a moment. */
        if (app.passed) {
            app.passed = 0;
            Sleep(GATHER);
            continue;
        }
        /* Nothing is happening. Wake for input, and now and then to look after
         * the servers. Draw only when there is something new to see. */
        for (i = 0, some_run = schedule_active(); i < core_count(); i++) some_run |= core_server(i)->state == SERVER_RUNNING;
        rest = IsIconic(app.hwnd) ? (some_run ? 1000 : 2000) : app.layout.busy && app.focused ? 250 : some_run ? 500 : 1000;
        now = now_ms();
        due = app.ticked_at + rest;             /* also when the mouse never stops */
        if (app.tips && app.tips_at < due) due = app.tips_at;
        if (due > now && MsgWaitForMultipleObjects(0, NULL, FALSE, (DWORD)(due - now) + 1, QS_ALLINPUT) != WAIT_TIMEOUT) continue;
        now = now_ms();
        if (app.tips && now >= app.tips_at) {
            app.tips--;
            app.tips_at = now + MOUSE_RESTS;
            app.frames = 1;
        }
        if (now >= app.ticked_at + rest) {
            const char *wrong = core_tick();
            app.ticked_at = now;
            if (wrong) ui_say(wrong);
            if (ui_stale() || app.layout.busy) app.frames = 1;
        }
    }

    for (i = 0; i < core_count(); i++) core_tidy(core_server(i));
    core_save_all();
    ShowWindow(app.hwnd, SW_HIDE);
    core_leave();                           /* a backup or a command may still have to finish */
    app.ui_ready = 0;
    ui_detach();
    ui_destroy();
    if (app.on_gpu) gpu_stop();
    return 0;
}
