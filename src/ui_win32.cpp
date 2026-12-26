/* Hands the window, and the graphics device if there is one, to Dear ImGui's
 * Win32 and Direct3D 11 backends. C-style C++, because those are C++. */
#include "launcher.h"

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>

/* The backend leaves this out of its header on purpose. */
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

static bool g_on_gpu;

int ui_attach(void *window, void *device, void *context) {
    if (!ImGui_ImplWin32_Init(window)) return 0;
    g_on_gpu = device != NULL;
    if (!g_on_gpu) { soft_start(); return 1; }
    /* It makes its shaders with the first frame, and does without a word when it cannot. */
    if (ImGui_ImplDX11_Init((ID3D11Device *)device, (ID3D11DeviceContext *)context)) {
        if (ImGui_ImplDX11_CreateDeviceObjects()) return 1;
        ImGui_ImplDX11_Shutdown();
    }
    ImGui_ImplWin32_Shutdown();
    return 0;
}

void ui_detach(void) {
    if (g_on_gpu) ImGui_ImplDX11_Shutdown();
    else soft_stop();
    ImGui_ImplWin32_Shutdown();
}

void ui_new_frame(void) {
    if (g_on_gpu) ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
}

void ui_draw_on_gpu(void) { ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData()); }

intptr_t ui_message(void *window, unsigned msg, uintptr_t wp, intptr_t lp) {
    return (intptr_t)ImGui_ImplWin32_WndProcHandler((HWND)window, (UINT)msg, (WPARAM)wp, (LPARAM)lp);
}
