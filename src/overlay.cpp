#include <kt_overlay/overlay.hpp>
#include <kt_overlay/vtable_hook.hpp>

#include <ktui/widgets/widgets.hpp>
#include <d3d9.h>
#include <d3d9on12.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace kt::overlay {

namespace {

using DxgiPresentFn       = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using DxgiResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using D3D12ExecListsFn    = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
using D3D9EndSceneFn      = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
using D3D9ResetFn         = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using D3D9PresentFn       = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);

class DrawListRenderBox final : public ktui::RenderBox {
public:
    explicit DrawListRenderBox(const DrawList* list) : m_list(list) {}

    void perform_layout() override {
        set_size(m_constraints.biggest());
    }

    bool hit_test(ktui::HitTestResult&, ktui::PointF) override {
        return false; // 背景 2D 绘制层永不拦截鼠标点击
    }

    void trigger_repaint() { mark_needs_paint(); }

    void paint(ktui::PaintContext& ctx) override {
        if (!m_list) return;
        for (const auto& cmd : m_list->commands()) {
            switch (cmd.kind) {
            case DrawList::Command::Kind::Rect:
                ctx.draw_rect(ktui::Rect::from_xywh(cmd.x0, cmd.y0, cmd.x1, cmd.y1),
                              cmd.color, cmd.param0, cmd.thickness);
                break;
            case DrawList::Command::Kind::RectFilled:
                ctx.draw_rect(ktui::Rect::from_xywh(cmd.x0, cmd.y0, cmd.x1, cmd.y1),
                              cmd.color, cmd.param0, 0.0f);
                break;
            case DrawList::Command::Kind::Circle: {
                const float r = cmd.x1;
                ctx.draw_rect(ktui::Rect::from_xywh(cmd.x0 - r, cmd.y0 - r, r * 2.0f, r * 2.0f),
                              cmd.color, r, cmd.thickness);
                break;
            }
            case DrawList::Command::Kind::Line:
                ctx.draw_line(ktui::PointF{cmd.x0, cmd.y0}, ktui::PointF{cmd.x1, cmd.y1},
                              cmd.color, cmd.thickness);
                break;
            case DrawList::Command::Kind::Text:
                ctx.draw_text(cmd.text, ktui::PointF{cmd.x0, cmd.y0}, cmd.param0, cmd.color);
                break;
            }
        }
    }

private:
    const DrawList* m_list{nullptr};
};

class DrawListWidget final : public ktui::Widget {
public:
    explicit DrawListWidget(const DrawList* list, DrawListRenderBox** out_raw = nullptr)
        : m_list(list), m_out_raw(out_raw) {}

    [[nodiscard]] std::shared_ptr<ktui::RenderBox> create_render_node() override {
        auto box = std::make_shared<DrawListRenderBox>(m_list);
        if (m_out_raw) {
            *m_out_raw = box.get();
        }
        return box;
    }

    void update_render_node(std::shared_ptr<ktui::RenderBox>) override {}

private:
    const DrawList* m_list{nullptr};
    DrawListRenderBox** m_out_raw{nullptr};
};

struct OverlayRuntimeState {
    Config config{};
    std::atomic<bool> started{false};
    std::atomic<bool> shutting_down{false};
    std::atomic<bool> cleanup_done{false};
    HANDLE init_thread{nullptr};

    kt_ext::VTableHook dx12_present_hook;
    kt_ext::VTableHook dx12_resize_hook;
    kt_ext::VTableHook dx11_present_hook;
    kt_ext::VTableHook dx11_resize_hook;
    kt_ext::VTableHook d3d12_exec_hook;
    kt_ext::VTableHook d3d9_endscene_hook;
    kt_ext::VTableHook d3d9_reset_hook;
    kt_ext::VTableHook d3d9_present_hook;
    kt_ext::VTableHook d3d9_sw_endscene_hook;
    kt_ext::VTableHook d3d9_sw_reset_hook;
    kt_ext::VTableHook d3d9_sw_present_hook;

    std::mutex render_mutex;
    ktui::DxOverlayHost overlay;
    DrawList bg_draw_list;
    bool prev_draw_list_non_empty{false};
    DrawListRenderBox* bg_draw_box{nullptr};
    bool ui_bound_via_set_ui{false};
    bool overlay_initialized{false};
    std::atomic<bool> overlay_visible{true};
    std::atomic<GraphicsApi> detected_api{GraphicsApi::Unknown};
    bool d3d9_endscene_seen{false};

    HWND target_hwnd{nullptr};
    WNDPROC orig_wndproc{nullptr};

    ID3D12Device* d3d12_device{nullptr};
    ID3D12CommandQueue* d3d12_queue{nullptr};
    ComPtr<ID3D12DescriptorHeap> d3d12_rtv_heap;
    UINT d3d12_rtv_stride{0};
    UINT d3d12_buf_count{0};
    std::vector<ComPtr<ID3D12Resource>> d3d12_backbuffers;
};

OverlayRuntimeState g_State;

LRESULT CALLBACK Hooked_WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_State.shutting_down.load(std::memory_order_acquire)) {
        return CallWindowProcW(g_State.orig_wndproc, hwnd, msg, wp, lp);
    }

    if (g_State.config.toggle_key != 0 && msg == WM_KEYDOWN && wp == g_State.config.toggle_key) {
        const bool next = !g_State.overlay_visible.load(std::memory_order_relaxed);
        g_State.overlay_visible.store(next, std::memory_order_relaxed);
        return 0;
    }

    if (g_State.config.on_wndproc && g_State.config.on_wndproc(hwnd, msg, wp, lp)) {
        return 0;
    }

    if (g_State.overlay_visible.load(std::memory_order_relaxed) &&
        g_State.overlay.handle_wndproc(hwnd, msg, wp, lp)) {
        return 0;
    }
    return CallWindowProcW(g_State.orig_wndproc, hwnd, msg, wp, lp);
}

void install_wndproc_subclass(HWND hwnd) {
    if (!hwnd || g_State.orig_wndproc) return;
    g_State.target_hwnd = hwnd;
    g_State.orig_wndproc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Hooked_WndProc)));
}

bool ensure_d3d12_rtvs(IDXGISwapChain* sc, ID3D12Device* dev) {
    DXGI_SWAP_CHAIN_DESC sd{};
    if (FAILED(sc->GetDesc(&sd))) return false;
    if (g_State.d3d12_rtv_heap && g_State.d3d12_buf_count == sd.BufferCount &&
        g_State.d3d12_backbuffers.size() == sd.BufferCount) {
        return true;
    }
    g_State.d3d12_backbuffers.clear();
    g_State.d3d12_rtv_heap.Reset();
    g_State.d3d12_buf_count = sd.BufferCount;

    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, sd.BufferCount, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    if (FAILED(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_State.d3d12_rtv_heap)))) return false;
    g_State.d3d12_rtv_stride = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    g_State.d3d12_backbuffers.resize(sd.BufferCount);

    D3D12_CPU_DESCRIPTOR_HANDLE h = g_State.d3d12_rtv_heap->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < sd.BufferCount; ++i) {
        if (FAILED(sc->GetBuffer(i, IID_PPV_ARGS(&g_State.d3d12_backbuffers[i])))) return false;
        dev->CreateRenderTargetView(g_State.d3d12_backbuffers[i].Get(), nullptr, h);
        h.ptr += g_State.d3d12_rtv_stride;
    }
    return true;
}

void STDMETHODCALLTYPE Hooked_ExecuteCommandLists(
    ID3D12CommandQueue* queue, UINT num_lists, ID3D12CommandList* const* lists) {
    if (queue && !g_State.d3d12_queue) {
        D3D12_COMMAND_QUEUE_DESC desc = queue->GetDesc();
        if (desc.Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
            ComPtr<ID3D12Device> qdev;
            if (SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&qdev)))) {
                if (!g_State.d3d12_device || g_State.d3d12_device == qdev.Get()) {
                    g_State.d3d12_queue = queue;
                    g_State.d3d12_device = qdev.Get();
                }
            }
        }
    }
    auto orig = g_State.d3d12_exec_hook.original<D3D12ExecListsFn>();
    if (orig) orig(queue, num_lists, lists);
}

HRESULT handle_dxgi_resize(
    kt_ext::VTableHook& hook, IDXGISwapChain* sc,
    UINT buffer_count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    {
        std::lock_guard<std::mutex> lock(g_State.render_mutex);
        if (g_State.overlay_initialized) {
            g_State.overlay.invalidate_device_objects();
        }
        g_State.d3d12_backbuffers.clear();
        g_State.d3d12_rtv_heap.Reset();
    }
    auto orig = hook.original<DxgiResizeBuffersFn>();
    HRESULT hr = orig ? orig(sc, buffer_count, w, h, fmt, flags) : S_OK;
    if (SUCCEEDED(hr) && w > 0 && h > 0) {
        std::lock_guard<std::mutex> lock(g_State.render_mutex);
        if (g_State.overlay_initialized) {
            g_State.overlay.resize(w, h);
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hooked_Dxgi12ResizeBuffers(
    IDXGISwapChain* sc, UINT buffer_count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    return handle_dxgi_resize(g_State.dx12_resize_hook, sc, buffer_count, w, h, fmt, flags);
}

HRESULT STDMETHODCALLTYPE Hooked_Dxgi11ResizeBuffers(
    IDXGISwapChain* sc, UINT buffer_count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    return handle_dxgi_resize(g_State.dx11_resize_hook, sc, buffer_count, w, h, fmt, flags);
}

void invoke_on_init(GraphicsApi api) {
    g_State.ui_bound_via_set_ui = false;
    g_State.bg_draw_box = nullptr;
    if (g_State.config.on_init) {
        g_State.config.on_init(g_State.overlay, api);
    }
    if (!g_State.ui_bound_via_set_ui && !g_State.overlay.window()->root_render_box()) {
        set_ui(nullptr);
    }
}

void invoke_on_frame(GraphicsApi api) {
    g_State.bg_draw_list.clear();
    if (g_State.config.on_frame) {
        g_State.config.on_frame(g_State.overlay, api);
    }
    const bool has_cmds = !g_State.bg_draw_list.commands().empty();
    if (g_State.bg_draw_box && (has_cmds || g_State.prev_draw_list_non_empty)) {
        g_State.bg_draw_box->trigger_repaint();
    }
    g_State.prev_draw_list_non_empty = has_cmds;
}

HRESULT handle_dxgi_present(
    kt_ext::VTableHook& hook, IDXGISwapChain* sc, UINT sync_interval, UINT flags) {
    if (!g_State.shutting_down.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(g_State.render_mutex);
        DXGI_SWAP_CHAIN_DESC sd{};
        if (SUCCEEDED(sc->GetDesc(&sd))) {
            ComPtr<ID3D12Device> d12dev;
            ComPtr<ID3D11Device> d11dev;
            if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d12dev))) && d12dev) {
                g_State.detected_api.store(GraphicsApi::D3D12, std::memory_order_relaxed);
                g_State.d3d12_device = d12dev.Get();
                if (g_State.d3d12_queue) {
                    if (!g_State.overlay_initialized) {
                        install_wndproc_subclass(sd.OutputWindow);
                        ktui::DxOverlayInitDesc init{};
                        init.hwnd = sd.OutputWindow;
                        init.api = ktui::DxOverlayApi::D3D12;
                        init.width = sd.BufferDesc.Width;
                        init.height = sd.BufferDesc.Height;
                        init.transparent_background = true;
                        init.d3d12.device = d12dev.Get();
                        init.d3d12.command_queue = g_State.d3d12_queue;
                        init.d3d12.rtv_format = static_cast<uint32_t>(sd.BufferDesc.Format);
                        init.d3d12.frame_count = sd.BufferCount;
                        if (g_State.overlay.init(init)) {
                            invoke_on_init(GraphicsApi::D3D12);
                            g_State.overlay_initialized = true;
                        }
                    }
                    if (g_State.overlay_initialized &&
                        g_State.overlay_visible.load(std::memory_order_relaxed) &&
                        ensure_d3d12_rtvs(sc, d12dev.Get())) {
                        ComPtr<IDXGISwapChain3> sc3;
                        if (SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc3)))) {
                            const UINT idx = sc3->GetCurrentBackBufferIndex();
                            if (idx < g_State.d3d12_backbuffers.size()) {
                                D3D12_CPU_DESCRIPTOR_HANDLE rtv =
                                    g_State.d3d12_rtv_heap->GetCPUDescriptorHandleForHeapStart();
                                rtv.ptr += static_cast<SIZE_T>(idx) * g_State.d3d12_rtv_stride;
                                invoke_on_frame(GraphicsApi::D3D12);
                                kernetile::ExternalD3D12DrawParams p{};
                                p.back_buffer = g_State.d3d12_backbuffers[idx].Get();
                                p.rtv_handle = static_cast<uintptr_t>(rtv.ptr);
                                p.state_before = D3D12_RESOURCE_STATE_PRESENT;
                                p.state_after = D3D12_RESOURCE_STATE_PRESENT;
                                p.transition_back_buffer = true;
                                g_State.overlay.render_d3d12(p);
                            }
                        }
                    }
                }
            } else if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d11dev))) && d11dev) {
                g_State.detected_api.store(GraphicsApi::D3D11, std::memory_order_relaxed);
                if (!g_State.overlay_initialized) {
                    install_wndproc_subclass(sd.OutputWindow);
                    ktui::DxOverlayInitDesc init{};
                    init.hwnd = sd.OutputWindow;
                    init.api = ktui::DxOverlayApi::D3D11;
                    init.width = sd.BufferDesc.Width;
                    init.height = sd.BufferDesc.Height;
                    init.transparent_background = true;
                    init.d3d11.device = d11dev.Get();
                    if (g_State.overlay.init(init)) {
                        invoke_on_init(GraphicsApi::D3D11);
                        g_State.overlay_initialized = true;
                    }
                }
                if (g_State.overlay_initialized &&
                    g_State.overlay_visible.load(std::memory_order_relaxed)) {
                    ComPtr<ID3D11Texture2D> bb;
                    if (SUCCEEDED(sc->GetBuffer(0, IID_PPV_ARGS(&bb)))) {
                        invoke_on_frame(GraphicsApi::D3D11);
                        kernetile::ExternalD3D11DrawParams p{};
                        p.back_buffer = bb.Get();
                        p.save_and_restore_state = true;
                        g_State.overlay.render_d3d11(p);
                    }
                }
            }
        }
    }
    auto orig = hook.original<DxgiPresentFn>();
    return orig ? orig(sc, sync_interval, flags) : S_OK;
}

HRESULT STDMETHODCALLTYPE Hooked_Dxgi12Present(IDXGISwapChain* sc, UINT sync_interval, UINT flags) {
    return handle_dxgi_present(g_State.dx12_present_hook, sc, sync_interval, flags);
}

HRESULT STDMETHODCALLTYPE Hooked_Dxgi11Present(IDXGISwapChain* sc, UINT sync_interval, UINT flags) {
    return handle_dxgi_present(g_State.dx11_present_hook, sc, sync_interval, flags);
}

void render_d3d9_overlay_on_device(IDirect3DDevice9* dev, bool wrap_begin_end) {
    if (g_State.shutting_down.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(g_State.render_mutex);
    g_State.detected_api.store(GraphicsApi::D3D9, std::memory_order_relaxed);
    if (!g_State.overlay_initialized) {
        D3DDEVICE_CREATION_PARAMETERS cp{};
        ComPtr<IDirect3DSurface9> bb;
        D3DSURFACE_DESC sdesc{};
        if (SUCCEEDED(dev->GetCreationParameters(&cp)) &&
            SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) &&
            bb && SUCCEEDED(bb->GetDesc(&sdesc))) {
            HWND target_hwnd = cp.hFocusWindow;
            install_wndproc_subclass(target_hwnd);
            ktui::DxOverlayInitDesc init{};
            init.hwnd = target_hwnd;
            init.api = ktui::DxOverlayApi::D3D9;
            init.width = sdesc.Width;
            init.height = sdesc.Height;
            init.transparent_background = true;
            init.d3d9.device = dev;
            if (g_State.overlay.init(init)) {
                invoke_on_init(GraphicsApi::D3D9);
                g_State.overlay_initialized = true;
            }
        }
    }
    if (g_State.overlay_initialized && g_State.overlay_visible.load(std::memory_order_relaxed)) {
        invoke_on_frame(GraphicsApi::D3D9);
        if (wrap_begin_end) {
            if (SUCCEEDED(dev->BeginScene())) {
                g_State.overlay.render_d3d9({true});
                auto orig_end = g_State.d3d9_endscene_hook.original<D3D9EndSceneFn>();
                if (orig_end) orig_end(dev);
                else dev->EndScene();
            }
        } else {
            g_State.overlay.render_d3d9({true});
        }
    }
}

HRESULT handle_d3d9_reset(kt_ext::VTableHook& hook, IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    {
        std::lock_guard<std::mutex> lock(g_State.render_mutex);
        if (g_State.overlay_initialized) {
            g_State.overlay.invalidate_device_objects();
        }
    }
    auto orig = hook.original<D3D9ResetFn>();
    HRESULT hr = orig ? orig(dev, pp) : S_OK;
    if (SUCCEEDED(hr) && pp && pp->BackBufferWidth > 0 && pp->BackBufferHeight > 0) {
        std::lock_guard<std::mutex> lock(g_State.render_mutex);
        if (g_State.overlay_initialized) {
            g_State.overlay.resize(pp->BackBufferWidth, pp->BackBufferHeight);
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE Hooked_D3D9Reset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    return handle_d3d9_reset(g_State.d3d9_reset_hook, dev, pp);
}

HRESULT STDMETHODCALLTYPE Hooked_D3D9SwReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    return handle_d3d9_reset(g_State.d3d9_sw_reset_hook, dev, pp);
}

HRESULT STDMETHODCALLTYPE Hooked_D3D9EndScene(IDirect3DDevice9* dev) {
    g_State.d3d9_endscene_seen = true;
    render_d3d9_overlay_on_device(dev, false);
    auto orig = g_State.d3d9_endscene_hook.original<D3D9EndSceneFn>();
    return orig ? orig(dev) : S_OK;
}

HRESULT STDMETHODCALLTYPE Hooked_D3D9SwEndScene(IDirect3DDevice9* dev) {
    g_State.d3d9_endscene_seen = true;
    render_d3d9_overlay_on_device(dev, false);
    auto orig = g_State.d3d9_sw_endscene_hook.original<D3D9EndSceneFn>();
    return orig ? orig(dev) : S_OK;
}

bool install_d3d9_vtable_from_device(IDirect3DDevice9* dev);

HRESULT handle_d3d9_present(
    kt_ext::VTableHook& hook, IDirect3DDevice9* dev,
    const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty) {
    if (!g_State.d3d9_endscene_seen) {
        render_d3d9_overlay_on_device(dev, true);
        install_d3d9_vtable_from_device(dev);
    }
    g_State.d3d9_endscene_seen = false;
    auto orig = hook.original<D3D9PresentFn>();
    return orig ? orig(dev, src, dst, wnd, dirty) : S_OK;
}

HRESULT STDMETHODCALLTYPE Hooked_D3D9Present(
    IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty) {
    return handle_d3d9_present(g_State.d3d9_present_hook, dev, src, dst, wnd, dirty);
}

HRESULT STDMETHODCALLTYPE Hooked_D3D9SwPresent(
    IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty) {
    return handle_d3d9_present(g_State.d3d9_sw_present_hook, dev, src, dst, wnd, dirty);
}

bool install_d3d9_vtable_ptr(void** vt) {
    if (!vt) return false;
    void** end_slot = &vt[42];
    void** rst_slot = &vt[16];
    void** prs_slot = &vt[17];
    if (!g_State.d3d9_endscene_hook.is_installed()) {
        return g_State.d3d9_endscene_hook.install(vt, 42, reinterpret_cast<void*>(Hooked_D3D9EndScene), false) &&
               g_State.d3d9_reset_hook.install(vt, 16, reinterpret_cast<void*>(Hooked_D3D9Reset), false) &&
               g_State.d3d9_present_hook.install(vt, 17, reinterpret_cast<void*>(Hooked_D3D9Present), false);
    }
    if (end_slot == g_State.d3d9_endscene_hook.slot()) {
        return true;
    }
    if (!g_State.d3d9_sw_endscene_hook.is_installed()) {
        bool ok = g_State.d3d9_sw_endscene_hook.install(vt, 42, reinterpret_cast<void*>(Hooked_D3D9SwEndScene), false);
        if (rst_slot && rst_slot != g_State.d3d9_reset_hook.slot()) {
            g_State.d3d9_sw_reset_hook.install(vt, 16, reinterpret_cast<void*>(Hooked_D3D9SwReset), false);
        }
        if (prs_slot && prs_slot != g_State.d3d9_present_hook.slot()) {
            g_State.d3d9_sw_present_hook.install(vt, 17, reinterpret_cast<void*>(Hooked_D3D9SwPresent), false);
        }
        return ok;
    }
    return false;
}

bool install_d3d9_vtable_from_device(IDirect3DDevice9* dev) {
    if (!dev) return false;
    return install_d3d9_vtable_ptr(*reinterpret_cast<void***>(dev));
}

size_t hook_matching_live_d3d9_vtables(void** sample_vt) {
    if (!sample_vt) return 0;
    void* const fn0  = sample_vt[0];
    void* const fn1  = sample_vt[1];
    void* const fn2  = sample_vt[2];
    void* const fn3  = sample_vt[3];
    void* const fn16 = sample_vt[16];
    void* const fn17 = sample_vt[17];
    void* const fn41 = sample_vt[41];
    void* const fn42 = sample_vt[42];

    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    uintptr_t cursor = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
    const uintptr_t max_addr = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);

    size_t hits = 0;
    MEMORY_BASIC_INFORMATION mbi{};
    while (cursor < max_addr && VirtualQuery(reinterpret_cast<LPCVOID>(cursor), &mbi, sizeof(mbi)) == sizeof(mbi)) {
        const uintptr_t next = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        const DWORD prot = mbi.Protect & 0xFFu;
        const bool readable = (prot == PAGE_READWRITE || prot == PAGE_READONLY ||
                               prot == PAGE_WRITECOPY || prot == PAGE_EXECUTE_READ ||
                               prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY);
        if (mbi.State == MEM_COMMIT &&
            (mbi.Type == MEM_PRIVATE || mbi.Type == MEM_IMAGE) &&
            readable &&
            (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0 &&
            mbi.RegionSize >= 43 * sizeof(void*) &&
            mbi.RegionSize <= 64ull * 1024ull * 1024ull) {
            auto* ptrs = reinterpret_cast<void**>(mbi.BaseAddress);
            const size_t count = mbi.RegionSize / sizeof(void*);
            for (size_t k = 42; k < count; ++k) {
                if (ptrs[k] != fn42) continue;
                if (ptrs[k - 1] != fn41 || ptrs[k - 25] != fn17 || ptrs[k - 26] != fn16 ||
                    ptrs[k - 39] != fn3 || ptrs[k - 40] != fn2 || ptrs[k - 41] != fn1 ||
                    ptrs[k - 42] != fn0) {
                    continue;
                }
                void** cand_vt = &ptrs[k - 42];
                if (cand_vt == sample_vt) continue;
                if (install_d3d9_vtable_ptr(cand_vt)) {
                    ++hits;
                }
            }
        }
        if (next <= cursor) break;
        cursor = next;
    }
    return hits;
}

HWND create_dummy_window(WNDCLASSEXW& out_wc, const wchar_t* class_name) {
    out_wc = {sizeof(out_wc)};
    out_wc.lpfnWndProc = DefWindowProcW;
    out_wc.hInstance = GetModuleHandleW(nullptr);
    out_wc.lpszClassName = class_name;
    RegisterClassExW(&out_wc);
    return CreateWindowExW(0, out_wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW,
                           0, 0, 100, 100, nullptr, nullptr, out_wc.hInstance, nullptr);
}

bool install_dx12_hooks() {
    WNDCLASSEXW wc{};
    HWND dummy = create_dummy_window(wc, L"KT_Dummy_DX12_Wnd");
    if (!dummy) return false;

    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<ID3D12Device> dev;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<IDXGISwapChain1> sc1;
    bool ok = false;

    if (SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev)))) {
            if (SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)))) {
                D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev));
            }
        }
        if (dev) {
            D3D12_COMMAND_QUEUE_DESC qd{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0};
            if (SUCCEEDED(dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) {
                DXGI_SWAP_CHAIN_DESC1 sd{};
                sd.Width = 64; sd.Height = 64; sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                sd.BufferCount = 2; sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
                if (SUCCEEDED(factory->CreateSwapChainForHwnd(queue.Get(), dummy, &sd, nullptr, nullptr, &sc1))) {
                    ok = g_State.d3d12_exec_hook.install(queue.Get(), 10, reinterpret_cast<void*>(Hooked_ExecuteCommandLists));
                    if (ok && kt_ext::VTableHook::vtable_slot(sc1.Get(), 8) != g_State.dx11_present_hook.slot()) {
                        ok = g_State.dx12_present_hook.install(sc1.Get(), 8, reinterpret_cast<void*>(Hooked_Dxgi12Present)) &&
                             g_State.dx12_resize_hook.install(sc1.Get(), 13, reinterpret_cast<void*>(Hooked_Dxgi12ResizeBuffers));
                    }
                }
            }
        }
    }
    DestroyWindow(dummy);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return ok;
}

bool install_dx11_hooks() {
    WNDCLASSEXW wc{};
    HWND dummy = create_dummy_window(wc, L"KT_Dummy_DX11_Wnd");
    if (!dummy) return false;

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 64; sd.BufferDesc.Height = 64;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = dummy;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    ComPtr<IDXGISwapChain> sc;
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    D3D_FEATURE_LEVEL fl{};
    bool ok = false;

    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                               D3D11_SDK_VERSION, &sd, &sc, &dev, &fl, &ctx);
    if (FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                                           D3D11_SDK_VERSION, &sd, &sc, &dev, &fl, &ctx);
    }
    if (SUCCEEDED(hr) && sc) {
        if (kt_ext::VTableHook::vtable_slot(sc.Get(), 8) == g_State.dx12_present_hook.slot() &&
            g_State.dx12_present_hook.is_installed()) {
            ok = true;
        } else {
            ok = g_State.dx11_present_hook.install(sc.Get(), 8, reinterpret_cast<void*>(Hooked_Dxgi11Present)) &&
                 g_State.dx11_resize_hook.install(sc.Get(), 13, reinterpret_cast<void*>(Hooked_Dxgi11ResizeBuffers));
        }
    }
    DestroyWindow(dummy);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return ok;
}

bool install_dx9_hooks() {
    WNDCLASSEXW wc{};
    HWND dummy = create_dummy_window(wc, L"KT_Dummy_D3D9_Wnd");
    if (!dummy) return false;

    bool hooked_any = false;
    auto try_create_and_hook = [&](IDirect3D9* d3d9, D3DFORMAT fmt, DWORD vp_flags) {
        if (!d3d9 || hooked_any) return;
        D3DPRESENT_PARAMETERS pp{};
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.BackBufferFormat = fmt;
        pp.BackBufferWidth = 64;
        pp.BackBufferHeight = 64;
        pp.hDeviceWindow = dummy;
        pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
        ComPtr<IDirect3DDevice9> dev;
        const HRESULT hr = d3d9->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, dummy, vp_flags, &pp, &dev);
        void** vt = (SUCCEEDED(hr) && dev) ? *reinterpret_cast<void***>(dev.Get()) : nullptr;
        if (SUCCEEDED(hr) && dev && vt) {
            const size_t live_hits = hook_matching_live_d3d9_vtables(vt);
            if (live_hits > 0 || install_d3d9_vtable_ptr(vt)) {
                hooked_any = true;
            }
        }
    };

    ComPtr<IDirect3D9> d3d9;
    d3d9.Attach(Direct3DCreate9(D3D_SDK_VERSION));
    if (d3d9) {
        try_create_and_hook(d3d9.Get(), D3DFMT_X8R8G8B8, D3DCREATE_HARDWARE_VERTEXPROCESSING);
        try_create_and_hook(d3d9.Get(), D3DFMT_UNKNOWN,  D3DCREATE_HARDWARE_VERTEXPROCESSING);
        try_create_and_hook(d3d9.Get(), D3DFMT_X8R8G8B8, D3DCREATE_SOFTWARE_VERTEXPROCESSING);
        try_create_and_hook(d3d9.Get(), D3DFMT_UNKNOWN,  D3DCREATE_SOFTWARE_VERTEXPROCESSING);
    }

    HMODULE d3d9_mod = GetModuleHandleW(L"d3d9.dll");
    using Direct3DCreate9On12Fn = IDirect3D9* (WINAPI*)(UINT, D3D9ON12_ARGS*, UINT);
    auto create9on12 = d3d9_mod
        ? reinterpret_cast<Direct3DCreate9On12Fn>(GetProcAddress(d3d9_mod, "Direct3DCreate9On12"))
        : nullptr;
    if (create9on12) {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter1> warp;
        ComPtr<ID3D12Device> dev12;
        ComPtr<ID3D12CommandQueue> q12;
        D3D12_COMMAND_QUEUE_DESC qd{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0};
        if (SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) &&
            SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dev12))) &&
            SUCCEEDED(dev12->CreateCommandQueue(&qd, IID_PPV_ARGS(&q12)))) {
            D3D9ON12_ARGS args{};
            args.Enable9On12 = TRUE;
            args.pD3D12Device = dev12.Get();
            args.ppD3D12Queues[0] = q12.Get();
            args.NumQueues = 1;
            ComPtr<IDirect3D9> d3d9_12;
            d3d9_12.Attach(create9on12(D3D_SDK_VERSION, &args, 1));
            if (d3d9_12) {
                try_create_and_hook(d3d9_12.Get(), D3DFMT_X8R8G8B8, D3DCREATE_HARDWARE_VERTEXPROCESSING);
                try_create_and_hook(d3d9_12.Get(), D3DFMT_UNKNOWN,  D3DCREATE_SOFTWARE_VERTEXPROCESSING);
            }
        }
    }

    DestroyWindow(dummy);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return hooked_any;
}

DWORD WINAPI bootstrap_thread(LPVOID) {
    bool dx12_tried = !g_State.config.enable_d3d12;
    bool dx11_tried = !g_State.config.enable_d3d11;
    bool dx9_tried  = !g_State.config.enable_d3d9;

    for (int attempt = 0; attempt < 150 && !g_State.shutting_down.load(std::memory_order_acquire); ++attempt) {
        const bool has_dx12 = g_State.config.enable_d3d12 &&
                              (GetModuleHandleW(L"d3d12.dll") != nullptr && GetModuleHandleW(L"dxgi.dll") != nullptr);
        const bool has_dx11 = g_State.config.enable_d3d11 &&
                              (GetModuleHandleW(L"d3d11.dll") != nullptr && GetModuleHandleW(L"dxgi.dll") != nullptr);
        const bool has_dx9  = g_State.config.enable_d3d9 &&
                              (GetModuleHandleW(L"d3d9.dll") != nullptr);

        if (!dx12_tried && has_dx12) dx12_tried = install_dx12_hooks();
        if (!dx11_tried && has_dx11) dx11_tried = install_dx11_hooks();
        if (!dx9_tried  && has_dx9)  dx9_tried  = install_dx9_hooks();

        if ((!g_State.config.enable_d3d12 || dx12_tried) &&
            (!g_State.config.enable_d3d11 || dx11_tried) &&
            (!g_State.config.enable_d3d9  || dx9_tried)) {
            break;
        }
        Sleep(30);
    }
    return 0;
}

void uninstall_all_hooks_and_wndproc() {
    if (g_State.target_hwnd && g_State.orig_wndproc) {
        SetWindowLongPtrW(g_State.target_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_State.orig_wndproc));
        g_State.orig_wndproc = nullptr;
    }
    g_State.d3d9_sw_present_hook.uninstall();
    g_State.d3d9_sw_endscene_hook.uninstall();
    g_State.d3d9_sw_reset_hook.uninstall();
    g_State.d3d9_present_hook.uninstall();
    g_State.d3d9_endscene_hook.uninstall();
    g_State.d3d9_reset_hook.uninstall();
    g_State.dx11_present_hook.uninstall();
    g_State.dx11_resize_hook.uninstall();
    g_State.dx12_present_hook.uninstall();
    g_State.dx12_resize_hook.uninstall();
    g_State.d3d12_exec_hook.uninstall();
}

} // namespace

bool start(HMODULE module, const Config& config) {
    if (g_State.started.exchange(true, std::memory_order_acq_rel)) {
        return false;
    }
    if (module) {
        DisableThreadLibraryCalls(module);
    }
    g_State.config = config;
    g_State.overlay_visible.store(config.initially_visible, std::memory_order_relaxed);
    g_State.shutting_down.store(false, std::memory_order_release);
    g_State.cleanup_done.store(false, std::memory_order_release);
    g_State.init_thread = CreateThread(nullptr, 0, bootstrap_thread, nullptr, 0, nullptr);
    return g_State.init_thread != nullptr;
}

void stop() {
    if (!g_State.started.load(std::memory_order_acquire)) return;
    if (g_State.cleanup_done.exchange(true, std::memory_order_acq_rel)) return;

    g_State.shutting_down.store(true, std::memory_order_release);
    if (g_State.init_thread) {
        WaitForSingleObject(g_State.init_thread, 2000);
        CloseHandle(g_State.init_thread);
        g_State.init_thread = nullptr;
    }

    std::lock_guard<std::mutex> lock(g_State.render_mutex);
    uninstall_all_hooks_and_wndproc();
    if (g_State.config.on_shutdown) {
        g_State.config.on_shutdown();
    }
    g_State.d3d12_backbuffers.clear();
    g_State.d3d12_rtv_heap.Reset();
    g_State.bg_draw_box = nullptr;
    g_State.bg_draw_list.clear();
    g_State.prev_draw_list_non_empty = false;
    g_State.ui_bound_via_set_ui = false;
    g_State.overlay.shutdown();
    g_State.overlay_initialized = false;
    g_State.started.store(false, std::memory_order_release);
}

void set_ui(ktui::WidgetPtr ui) {
    g_State.bg_draw_box = nullptr;
    auto bg_widget = std::make_shared<DrawListWidget>(&g_State.bg_draw_list, &g_State.bg_draw_box);
    if (ui) {
        g_State.overlay.set_content(ktui::ZStack {
            .children = {
                bg_widget,
                std::move(ui)
            }
        });
    } else {
        g_State.overlay.set_content(bg_widget);
    }
    g_State.ui_bound_via_set_ui = true;
}

DrawList& background_draw_list() noexcept {
    return g_State.bg_draw_list;
}

bool is_visible() noexcept {
    return g_State.overlay_visible.load(std::memory_order_relaxed);
}

void set_visible(bool visible) noexcept {
    g_State.overlay_visible.store(visible, std::memory_order_relaxed);
}

GraphicsApi detected_api() noexcept {
    return g_State.detected_api.load(std::memory_order_relaxed);
}

HWND target_hwnd() noexcept {
    return g_State.target_hwnd;
}

} // namespace kt::overlay
