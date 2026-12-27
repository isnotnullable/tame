/* Hands the window to Dear ImGui's Win32 backend. C-style C++, because that is
 * C++. */
#include "launcher.h"

#include "imgui.h"
#include "imgui_impl_win32.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* The backend leaves this out of its header on purpose. */
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

int ui_attach(void *window) {
    if (!ImGui_ImplWin32_Init(window)) return 0;
    soft_start();
    return 1;
}

void ui_detach(void) {
    soft_stop();
    ImGui_ImplWin32_Shutdown();
}

void ui_new_frame(void) { ImGui_ImplWin32_NewFrame(); }

intptr_t ui_message(void *window, unsigned msg, uintptr_t wp, intptr_t lp) {
    return (intptr_t)ImGui_ImplWin32_WndProcHandler((HWND)window, (UINT)msg, (WPARAM)wp, (LPARAM)lp);
}
