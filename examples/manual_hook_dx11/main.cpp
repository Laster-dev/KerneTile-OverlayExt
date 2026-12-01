// 示例：已有自建 Hook（如 MinHook / Detours）时，如何像 ImGui_ImplWin32 + ImGui_ImplDX11 一样
// 在自己的 Present / ResizeBuffers / WndProc 中直接调用 ktui::DxOverlayHost

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <ktui/app/dx_overlay_host.hpp>
#include <ktui/widgets/widgets.hpp>
#include <mutex>

using Microsoft::WRL::ComPtr;

namespace {

std::mutex g_mtx;
ktui::DxOverlayHost g_host;
bool g_initialized = false;
bool g_visible = true;
WNDPROC g_orig_wndproc = nullptr;

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using ResizeFn  = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
PresentFn g_orig_present = nullptr;
ResizeFn  g_orig_resize  = nullptr;

LRESULT CALLBACK MyWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN && wp == VK_INSERT) {
        g_visible = !g_visible;
        return 0;
    }
    // 对标 ImGui_ImplWin32_WndProcHandler
    if (g_visible && g_host.handle_wndproc(hwnd, msg, wp, lp)) {
        return 0;
    }
    return CallWindowProcW(g_orig_wndproc, hwnd, msg, wp, lp);
}

} // namespace

// 在你自己的 DX11 Present Hook 中调用
HRESULT STDMETHODCALLTYPE MyHooked_Present(IDXGISwapChain* sc, UINT sync_interval, UINT flags) {
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        if (!g_initialized) {
            DXGI_SWAP_CHAIN_DESC sd{};
            ComPtr<ID3D11Device> dev;
            if (SUCCEEDED(sc->GetDesc(&sd)) && SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&dev)))) {
                g_orig_wndproc = reinterpret_cast<WNDPROC>(
                    SetWindowLongPtrW(sd.OutputWindow, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(MyWndProc)));

                ktui::DxOverlayInitDesc init{};
                init.hwnd = sd.OutputWindow;
                init.api = ktui::DxOverlayApi::D3D11;
                init.width = sd.BufferDesc.Width;
                init.height = sd.BufferDesc.Height;
                init.transparent_background = true;
                init.d3d11.device = dev.Get();
                if (g_host.init(init)) {
                    g_host.set_content(ktui::Box {
                        .padding = ktui::EdgeInsets(16.0f),
                        .child = ktui::Text { .text = "Manual DX11 Hook Overlay", .font_size = 15.0f }
                    });
                    g_initialized = true;
                }
            }
        }
        if (g_initialized && g_visible) {
            ComPtr<ID3D11Texture2D> bb;
            if (SUCCEEDED(sc->GetBuffer(0, IID_PPV_ARGS(&bb)))) {
                kernetile::ExternalD3D11DrawParams p{};
                p.back_buffer = bb.Get();
                p.save_and_restore_state = true;
                g_host.render_d3d11(p);
            }
        }
    }
    return g_orig_present ? g_orig_present(sc, sync_interval, flags) : S_OK;
}

// 在你自己的 DX11 ResizeBuffers Hook 中调用
HRESULT STDMETHODCALLTYPE MyHooked_ResizeBuffers(
    IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    {
        std::lock_guard<std::mutex> lock(g_mtx);
        if (g_initialized) g_host.invalidate_device_objects();
    }
    HRESULT hr = g_orig_resize ? g_orig_resize(sc, count, w, h, fmt, flags) : S_OK;
    if (SUCCEEDED(hr) && w > 0 && h > 0) {
        std::lock_guard<std::mutex> lock(g_mtx);
        if (g_initialized) g_host.resize(w, h);
    }
    return hr;
}
