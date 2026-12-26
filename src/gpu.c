/* Direct3D 11, for those who want the graphics card to draw. Its libraries are
 * only loaded when it is used, because the drivers behind them take far more
 * memory than the rest of this program. */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <string.h>

#include "launcher.h"

/* ID3D11Texture2D's identifier, kept here so that no extra library is needed. */
static const GUID IID_TEXTURE2D = { 0x6f15aaf2, 0xd208, 0x4e89, { 0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c } };

static struct {
    ID3D11Device           *device;
    ID3D11DeviceContext    *context;
    IDXGISwapChain         *chain;
    ID3D11RenderTargetView *target;
} gpu;

typedef void (*AnyFn)(void);

static AnyFn from_library(const wchar_t *file, const char *name) {
    const HMODULE lib = LoadLibraryExW(file, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return lib ? (AnyFn)GetProcAddress(lib, name) : NULL;
}

/* Dear ImGui's backend calls this one by name. */
HRESULT WINAPI D3DCompile(LPCVOID text, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO *defines, ID3DInclude *include, LPCSTR entry,
                          LPCSTR target, UINT flags1, UINT flags2, ID3DBlob **code, ID3DBlob **errors) {
    const pD3DCompile compile = (pD3DCompile)from_library(L"d3dcompiler_47.dll", "D3DCompile");
    return compile ? compile(text, size, name, defines, include, entry, target, flags1, flags2, code, errors) : E_NOTIMPL;
}

static void target_make(void) {
    ID3D11Texture2D *back = NULL;
    if (FAILED(IDXGISwapChain_GetBuffer(gpu.chain, 0, &IID_TEXTURE2D, (void **)&back)) || !back) return;
    ID3D11Device_CreateRenderTargetView(gpu.device, (ID3D11Resource *)back, NULL, &gpu.target);
    ID3D11Texture2D_Release(back);
}

static void target_drop(void) {
    /* The context holds on to it as well, and then the buffers cannot be resized. */
    if (gpu.context) ID3D11DeviceContext_OMSetRenderTargets(gpu.context, 0, NULL, NULL);
    if (gpu.target) ID3D11RenderTargetView_Release(gpu.target);
    gpu.target = NULL;
}

int gpu_start(void *window) {
    static const D3D_FEATURE_LEVEL LEVELS[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    const PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN create =
        (PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN)from_library(L"d3d11.dll", "D3D11CreateDeviceAndSwapChain");
    DXGI_SWAP_CHAIN_DESC sd;
    D3D_FEATURE_LEVEL got;

    memset(&sd, 0, sizeof sd);
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = (HWND)window;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    if (create && SUCCEEDED(create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, LEVELS, 2, D3D11_SDK_VERSION,
                                   &sd, &gpu.chain, &gpu.device, &got, &gpu.context))) target_make();
    if (gpu.target) return 1;
    gpu_stop();
    return 0;
}

void gpu_stop(void) {
    target_drop();
    if (gpu.chain) IDXGISwapChain_Release(gpu.chain);
    if (gpu.context) ID3D11DeviceContext_Release(gpu.context);
    if (gpu.device) ID3D11Device_Release(gpu.device);
    memset(&gpu, 0, sizeof gpu);
}

void *gpu_device(void)  { return gpu.device; }
void *gpu_context(void) { return gpu.context; }

void gpu_resize(unsigned w, unsigned h) {
    target_drop();
    IDXGISwapChain_ResizeBuffers(gpu.chain, 0, w, h, DXGI_FORMAT_UNKNOWN, 0);
    target_make();
}

int gpu_begin(const float colour[4]) {
    if (!gpu.target) return 0;
    ID3D11DeviceContext_OMSetRenderTargets(gpu.context, 1, &gpu.target, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(gpu.context, gpu.target, colour);
    return 1;
}

void gpu_present(void) { IDXGISwapChain_Present(gpu.chain, 1, 0); }     /* waits for the screen */
