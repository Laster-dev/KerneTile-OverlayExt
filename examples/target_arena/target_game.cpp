#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <shellapi.h>
#include <d3d9.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include "game_contract.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

enum class GfxApi { D3D9 = 9, D3D11 = 11, D3D12 = 12 };

constexpr UINT kCmdLoadPickDll = 1001;
constexpr UINT kCmdLoadDefaultDll = 1002;
constexpr UINT kCmdUnloadDll = 1003;

std::wstring get_exe_dir() {
    wchar_t path[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path, len);
    const size_t pos = s.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : s.substr(0, pos);
}

std::wstring get_full_path(const std::wstring& path) {
    DWORD needed = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (needed == 0) return path;
    std::wstring out(needed, L'\0');
    DWORD written = GetFullPathNameW(path.c_str(), needed, &out[0], nullptr);
    if (written == 0) return path;
    out.resize(written);
    return out;
}

std::wstring get_basename(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? path : path.substr(pos + 1);
}

bool file_exists(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

// ---------------------------------------------------------------------------
// 启动前 DirectX 版本选择弹窗
// ---------------------------------------------------------------------------
bool prompt_dx_version_dialog(GfxApi& out_api) {
    struct DialogState {
        bool decided{false};
        bool cancelled{false};
        GfxApi selected{GfxApi::D3D11};
        HFONT font{nullptr};
        HBRUSH bg_brush{nullptr};
    } st{};

    const UINT dpi = GetDpiForSystem();
    const auto scale = [dpi](int px) -> int {
        return MulDiv(px, static_cast<int>(dpi), 96);
    };

    st.font = CreateFontW(
        -scale(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    st.bg_brush = CreateSolidBrush(RGB(245, 247, 250));

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
        auto* s = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        } else if (s) {
            switch (msg) {
                case WM_CTLCOLORSTATIC: {
                    HDC hdc = reinterpret_cast<HDC>(wp);
                    SetBkMode(hdc, TRANSPARENT);
                    SetTextColor(hdc, RGB(28, 34, 44));
                    return reinterpret_cast<LRESULT>(s->bg_brush);
                }
                case WM_COMMAND: {
                    const UINT id = LOWORD(wp);
                    if (id == 11) { s->selected = GfxApi::D3D11; s->decided = true; DestroyWindow(hwnd); return 0; }
                    if (id == 12) { s->selected = GfxApi::D3D12; s->decided = true; DestroyWindow(hwnd); return 0; }
                    if (id == 9)  { s->selected = GfxApi::D3D9;  s->decided = true; DestroyWindow(hwnd); return 0; }
                    if (id == IDCANCEL) { s->cancelled = true; s->decided = true; DestroyWindow(hwnd); return 0; }
                    break;
                }
                case WM_KEYDOWN: {
                    if (wp == VK_RETURN || wp == '1') {
                        SendMessageW(hwnd, WM_COMMAND, 11, 0);
                        return 0;
                    }
                    if (wp == '2') { SendMessageW(hwnd, WM_COMMAND, 12, 0); return 0; }
                    if (wp == '3') { SendMessageW(hwnd, WM_COMMAND, 9, 0); return 0; }
                    if (wp == VK_ESCAPE) { SendMessageW(hwnd, WM_COMMAND, IDCANCEL, 0); return 0; }
                    break;
                }
                case WM_CLOSE:
                    s->cancelled = true;
                    s->decided = true;
                    DestroyWindow(hwnd);
                    return 0;
                case WM_DESTROY:
                    PostQuitMessage(0);
                    return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"KT_DxVersionPicker_Dlg";
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = st.bg_brush;
    RegisterClassExW(&wc);

    const int client_w = scale(420);
    const int client_h = scale(152);
    RECT wr{0, 0, client_w, client_h};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    const int win_w = wr.right - wr.left;
    const int win_h = wr.bottom - wr.top;

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int wx = work.left + ((work.right - work.left) - win_w) / 2;
    const int wy = work.top + ((work.bottom - work.top) - win_h) / 2;

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME, wc.lpszClassName,
        L"TargetArenaGame - 请选择 DirectX 版本",
        style, wx, wy, win_w, win_h,
        nullptr, nullptr, wc.hInstance, &st);

    if (dlg) {
        HWND lbl = CreateWindowW(
            L"STATIC",
            L"请选择启动使用的 DirectX 渲染版本：\n进入游戏后可通过菜单栏、F9 选文件或拖拽加载任意 DLL。",
            WS_CHILD | WS_VISIBLE,
            scale(20), scale(16), scale(380), scale(44),
            dlg, nullptr, wc.hInstance, nullptr);

        const int bw = scale(116);
        const int bh = scale(38);
        const int by = scale(78);
        HWND b11 = CreateWindowW(L"BUTTON", L"DirectX 11 (推荐)",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                 scale(20), by, bw, bh, dlg, reinterpret_cast<HMENU>(11), wc.hInstance, nullptr);
        HWND b12 = CreateWindowW(L"BUTTON", L"DirectX 12",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                 scale(152), by, bw, bh, dlg, reinterpret_cast<HMENU>(12), wc.hInstance, nullptr);
        HWND b9  = CreateWindowW(L"BUTTON", L"DirectX 9",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                 scale(284), by, bw, bh, dlg, reinterpret_cast<HMENU>(9), wc.hInstance, nullptr);

        HWND tip = CreateWindowW(
            L"STATIC", L"快捷键：Enter/1 = DX11   2 = DX12   3 = DX9   Esc = 退出",
            WS_CHILD | WS_VISIBLE,
            scale(20), scale(126), scale(380), scale(20),
            dlg, nullptr, wc.hInstance, nullptr);

        if (st.font) {
            SendMessageW(lbl, WM_SETFONT, reinterpret_cast<WPARAM>(st.font), TRUE);
            SendMessageW(b11, WM_SETFONT, reinterpret_cast<WPARAM>(st.font), TRUE);
            SendMessageW(b12, WM_SETFONT, reinterpret_cast<WPARAM>(st.font), TRUE);
            SendMessageW(b9,  WM_SETFONT, reinterpret_cast<WPARAM>(st.font), TRUE);
            SendMessageW(tip, WM_SETFONT, reinterpret_cast<WPARAM>(st.font), TRUE);
        }

        ShowWindow(dlg, SW_SHOW);
        SetForegroundWindow(dlg);
        SetFocus(b11);

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (!IsDialogMessageW(dlg, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }

    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    if (st.font) DeleteObject(st.font);
    if (st.bg_brush) DeleteObject(st.bg_brush);

    if (st.cancelled || !st.decided) {
        return false;
    }
    out_api = st.selected;
    return true;
}

// ---------------------------------------------------------------------------
// 随机乱飞靶标生成与游戏世界逻辑
// ---------------------------------------------------------------------------
uint32_t g_RngState = 0x9E3779B9u;
float next_rand_01() noexcept {
    g_RngState ^= g_RngState << 13;
    g_RngState ^= g_RngState >> 17;
    g_RngState ^= g_RngState << 5;
    return static_cast<float>(g_RngState & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

float rand_range(float lo, float hi) noexcept {
    return lo + (hi - lo) * next_rand_01();
}

void spawn_flying_target(kt_ext::SimTarget& t, uint32_t idx, uint32_t w, uint32_t h) {
    const float sz = rand_range(34.0f, 52.0f);
    const float max_w = static_cast<float>(std::max<uint32_t>(240u, w));
    const float max_h = static_cast<float>(std::max<uint32_t>(200u, h));

    t = {};
    t.w = sz;
    t.h = sz;
    t.x = rand_range(36.0f, std::max(40.0f, max_w - sz - 36.0f));
    t.y = rand_range(64.0f, std::max(70.0f, max_h - sz - 36.0f));

    const float speed = rand_range(140.0f, 360.0f);
    const float angle = rand_range(0.0f, 6.2831853f);
    t.vx = std::cos(angle) * speed;
    t.vy = std::sin(angle) * speed;
    if (std::abs(t.vx) < 75.0f) t.vx = (t.vx >= 0.0f ? 95.0f : -95.0f);
    if (std::abs(t.vy) < 75.0f) t.vy = (t.vy >= 0.0f ? 95.0f : -95.0f);

    t.phase = rand_range(0.0f, 6.2831853f);
    t.hp = 1;
    t.max_hp = 1;
    t.alive = 1;
    t.respawn_timer = 0.0f;

    static constexpr uint8_t kPalette[][3] = {
        {235,  88,  72},
        { 76, 168, 245},
        {246, 178,  64},
        { 92, 212, 128},
        {214, 108, 240},
        {250, 132,  92},
    };
    const auto& c = kPalette[idx % (sizeof(kPalette) / sizeof(kPalette[0]))];
    t.color_r = c[0];
    t.color_g = c[1];
    t.color_b = c[2];
    std::snprintf(t.name, sizeof(t.name), "Drone#%02u", idx + 1u);
}

class ShooterGameLogic final : public kt_ext::IGameLogic {
public:
    void Tick(float dt) override;
    void FireShot(float aim_px_x, float aim_px_y) override;
};

ShooterGameLogic g_LogicImpl;
kt_ext::GameWorld g_World{};

void ShooterGameLogic::Tick(float dt) {
    g_World.frame_counter++;

    g_World.aimbot_locked = 0;
    g_World.locked_index = -1;
    HWND hwnd = static_cast<HWND>(g_World.game_hwnd);
    if (hwnd && IsWindowVisible(hwnd)) {
        POINT pt{};
        if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
            if (pt.x >= 0 && pt.y >= 0 &&
                pt.x < static_cast<LONG>(g_World.width) &&
                pt.y < static_cast<LONG>(g_World.height)) {
                g_World.aim_x = static_cast<float>(pt.x);
                g_World.aim_y = static_cast<float>(pt.y);
            }
        }
    }

    if (g_World.hit_flash_timer > 0.0f) {
        g_World.hit_flash_timer = std::max(0.0f, g_World.hit_flash_timer - dt);
    }

    if (g_World.infinite_ammo != 0u) {
        g_World.ammo = 999;
        g_World.reload_timer = 0.0f;
    } else if (g_World.reload_timer > 0.0f) {
        g_World.reload_timer -= dt;
        if (g_World.reload_timer <= 0.0f) {
            g_World.reload_timer = 0.0f;
            g_World.ammo = g_World.max_ammo;
        }
    }

    const float max_w = static_cast<float>(std::max(240u, g_World.width));
    const float max_h = static_cast<float>(std::max(200u, g_World.height));
    const float min_x = 24.0f;
    const float min_y = 56.0f;
    const float limit_x = std::max(min_x + 40.0f, max_w - 24.0f);
    const float limit_y = std::max(min_y + 40.0f, max_h - 24.0f);

    for (uint32_t i = 0; i < g_World.target_count && i < 24u; ++i) {
        auto& t = g_World.targets[i];
        if (!t.alive) {
            t.respawn_timer -= dt;
            if (t.respawn_timer <= 0.0f) {
                spawn_flying_target(t, i, g_World.width, g_World.height);
            }
            continue;
        }

        t.phase += dt * 3.4f;
        const float flutter_y = std::sin(t.phase) * 70.0f;
        t.x += t.vx * dt;
        t.y += (t.vy + flutter_y) * dt;

        if (t.x < min_x) { t.x = min_x; t.vx = std::abs(t.vx); }
        if (t.y < min_y) { t.y = min_y; t.vy = std::abs(t.vy); }
        if (t.x + t.w > limit_x) { t.x = limit_x - t.w; t.vx = -std::abs(t.vx); }
        if (t.y + t.h > limit_y) { t.y = limit_y - t.h; t.vy = -std::abs(t.vy); }
    }
}

void ShooterGameLogic::FireShot(float aim_px_x, float aim_px_y) {
    if (g_World.infinite_ammo == 0u) {
        if (g_World.reload_timer > 0.0f) return;
        if (g_World.ammo <= 0) {
            g_World.reload_timer = 1.1f;
            return;
        }
        g_World.ammo--;
        if (g_World.ammo <= 0) g_World.reload_timer = 1.1f;
    } else {
        g_World.ammo = 999;
        g_World.reload_timer = 0.0f;
    }

    g_World.shots_fired++;
    g_World.aim_x = aim_px_x;
    g_World.aim_y = aim_px_y;

    const uint32_t count = std::min<uint32_t>(g_World.target_count, 24u);
    for (int i = static_cast<int>(count) - 1; i >= 0; --i) {
        auto& t = g_World.targets[i];
        if (!t.alive) continue;
        if (aim_px_x >= t.x - 4.0f && aim_px_x <= t.x + t.w + 4.0f &&
            aim_px_y >= t.y - 4.0f && aim_px_y <= t.y + t.h + 4.0f) {
            t.hp--;
            g_World.shots_hit++;
            g_World.score += 100;
            g_World.hit_flash_timer = 0.20f;
            if (t.hp <= 0) {
                t.alive = 0;
                t.respawn_timer = 0.75f;
            }
            break;
        }
    }
}

void init_game_world(HWND hwnd, uint32_t w, uint32_t h) {
    for (size_t i = 0; i < sizeof(g_World.magic); ++i) {
        const uint8_t masked = static_cast<uint8_t>(kt_ext::kWorldSignatureBytes[i]) ^ 0x5Au;
        g_World.magic[i] = static_cast<char>(masked ^ 0x5Au);
    }
    g_World.version = 2;
    g_World.target_count = 12;
    g_World.logic = &g_LogicImpl;
    g_World.game_hwnd = static_cast<void*>(hwnd);
    g_World.width = w;
    g_World.height = h;
    g_World.aim_x = static_cast<float>(w) * 0.5f;
    g_World.aim_y = static_cast<float>(h) * 0.5f;
    g_World.ammo = 12;
    g_World.max_ammo = 12;
    g_World.infinite_ammo = 0;
    g_World.aimbot_locked = 0;
    g_World.locked_index = -1;
    g_World.reload_timer = 0.0f;
    g_World.hit_flash_timer = 0.0f;
    g_World.shots_fired = 0;
    g_World.shots_hit = 0;
    g_World.score = 0;
    g_World.frame_counter = 0;

    for (uint32_t i = 0; i < g_World.target_count; ++i) {
        spawn_flying_target(g_World.targets[i], i, w, h);
    }
}

struct GameRenderer {
    GfxApi api{GfxApi::D3D11};
    HWND hwnd{nullptr};
    uint32_t width{1280};
    uint32_t height{720};

    ComPtr<IDirect3D9> d3d9;
    ComPtr<IDirect3DDevice9> d3d9_dev;
    D3DPRESENT_PARAMETERS d3d9_pp{};

    ComPtr<ID3D11Device> d3d11_dev;
    ComPtr<ID3D11DeviceContext> d3d11_ctx;
    ComPtr<IDXGISwapChain> d3d11_sc;
    ComPtr<ID3D11RenderTargetView> d3d11_rtv;

    static constexpr uint32_t kBufCount = 2;
    ComPtr<IDXGIFactory4> dxgi_factory;
    ComPtr<ID3D12Device> d3d12_dev;
    ComPtr<ID3D12CommandQueue> d3d12_queue;
    ComPtr<IDXGISwapChain3> d3d12_sc;
    ComPtr<ID3D12DescriptorHeap> d3d12_rtv_heap;
    UINT d3d12_rtv_stride{0};
    ComPtr<ID3D12Resource> d3d12_bb[kBufCount];
    ComPtr<ID3D12CommandAllocator> d3d12_alloc[kBufCount];
    ComPtr<ID3D12GraphicsCommandList> d3d12_cmd;
    ComPtr<ID3D12Fence> d3d12_fence;
    HANDLE d3d12_event{nullptr};
    uint64_t d3d12_fence_vals[kBufCount]{};
    uint64_t d3d12_next_fence{1};

    ~GameRenderer() {
        wait_d3d12();
        if (d3d12_event) CloseHandle(d3d12_event);
    }

    bool init(GfxApi target_api, HWND wnd, uint32_t w, uint32_t h) {
        api = target_api;
        hwnd = wnd;
        width = std::max(1u, w);
        height = std::max(1u, h);
        if (api == GfxApi::D3D9) return init_d3d9();
        if (api == GfxApi::D3D11) return init_d3d11();
        return init_d3d12();
    }

    bool init_d3d9() {
        d3d9.Attach(Direct3DCreate9(D3D_SDK_VERSION));
        if (!d3d9) return false;
        d3d9_pp = {};
        d3d9_pp.Windowed = TRUE;
        d3d9_pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        d3d9_pp.BackBufferFormat = D3DFMT_X8R8G8B8;
        d3d9_pp.BackBufferWidth = width;
        d3d9_pp.BackBufferHeight = height;
        d3d9_pp.hDeviceWindow = hwnd;
        d3d9_pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;

        HRESULT hr = d3d9->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                        D3DCREATE_HARDWARE_VERTEXPROCESSING, &d3d9_pp, &d3d9_dev);
        if (FAILED(hr)) {
            hr = d3d9->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                    D3DCREATE_SOFTWARE_VERTEXPROCESSING, &d3d9_pp, &d3d9_dev);
        }
        if (SUCCEEDED(hr) && d3d9_dev != nullptr) {
            void** vt = *reinterpret_cast<void***>(d3d9_dev.Get());
            std::fprintf(stderr, "[TargetArenaGame] D3D9 dev=%p vtable=%p EndScene=%p Present=%p\n",
                         static_cast<void*>(d3d9_dev.Get()),
                         static_cast<void*>(vt),
                         vt ? vt[42] : nullptr,
                         vt ? vt[17] : nullptr);
            return true;
        }
        return false;
    }

    bool create_d3d11_rtv() {
        ComPtr<ID3D11Texture2D> bb;
        if (FAILED(d3d11_sc->GetBuffer(0, IID_PPV_ARGS(&bb)))) return false;
        return SUCCEEDED(d3d11_dev->CreateRenderTargetView(bb.Get(), nullptr, &d3d11_rtv));
    }

    bool init_d3d11() {
        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount = 2;
        sd.BufferDesc.Width = width;
        sd.BufferDesc.Height = height;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = hwnd;
        sd.SampleDesc.Count = 1;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        D3D_FEATURE_LEVEL fl{};
        HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                                   D3D11_SDK_VERSION, &sd, &d3d11_sc, &d3d11_dev, &fl, &d3d11_ctx);
        if (FAILED(hr)) {
            hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                                               D3D11_SDK_VERSION, &sd, &d3d11_sc, &d3d11_dev, &fl, &d3d11_ctx);
        }
        return SUCCEEDED(hr) && create_d3d11_rtv();
    }

    bool create_d3d12_rtvs() {
        if (!d3d12_rtv_heap) {
            D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kBufCount, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
            if (FAILED(d3d12_dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&d3d12_rtv_heap)))) return false;
            d3d12_rtv_stride = d3d12_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        }
        D3D12_CPU_DESCRIPTOR_HANDLE h = d3d12_rtv_heap->GetCPUDescriptorHandleForHeapStart();
        for (uint32_t i = 0; i < kBufCount; ++i) {
            if (FAILED(d3d12_sc->GetBuffer(i, IID_PPV_ARGS(&d3d12_bb[i])))) return false;
            d3d12_dev->CreateRenderTargetView(d3d12_bb[i].Get(), nullptr, h);
            h.ptr += d3d12_rtv_stride;
        }
        return true;
    }

    bool init_d3d12() {
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&dxgi_factory)))) return false;
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d3d12_dev)))) {
            ComPtr<IDXGIAdapter1> warp;
            if (FAILED(dxgi_factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) ||
                FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d3d12_dev)))) {
                return false;
            }
        }
        D3D12_COMMAND_QUEUE_DESC qd{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0};
        if (FAILED(d3d12_dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&d3d12_queue)))) return false;

        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = width;
        sd.Height = height;
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = kBufCount;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain1> sc1;
        if (FAILED(dxgi_factory->CreateSwapChainForHwnd(d3d12_queue.Get(), hwnd, &sd, nullptr, nullptr, &sc1))) return false;
        if (FAILED(sc1.As(&d3d12_sc))) return false;
        if (!create_d3d12_rtvs()) return false;

        for (uint32_t i = 0; i < kBufCount; ++i) {
            if (FAILED(d3d12_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&d3d12_alloc[i])))) return false;
        }
        if (FAILED(d3d12_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, d3d12_alloc[0].Get(), nullptr, IID_PPV_ARGS(&d3d12_cmd)))) {
            return false;
        }
        d3d12_cmd->Close();
        if (FAILED(d3d12_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&d3d12_fence)))) return false;
        d3d12_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        return d3d12_event != nullptr;
    }

    void wait_d3d12() {
        if (!d3d12_queue || !d3d12_fence || !d3d12_event) return;
        const uint64_t v = d3d12_next_fence++;
        if (SUCCEEDED(d3d12_queue->Signal(d3d12_fence.Get(), v)) && d3d12_fence->GetCompletedValue() < v) {
            d3d12_fence->SetEventOnCompletion(v, d3d12_event);
            WaitForSingleObject(d3d12_event, INFINITE);
        }
    }

    void resize(uint32_t w, uint32_t h) {
        if (w == 0 || h == 0 || (w == width && h == height)) return;
        width = w;
        height = h;
        g_World.width = w;
        g_World.height = h;
        if (api == GfxApi::D3D9 && d3d9_dev) {
            d3d9_pp.BackBufferWidth = w;
            d3d9_pp.BackBufferHeight = h;
            d3d9_dev->Reset(&d3d9_pp);
        } else if (api == GfxApi::D3D11 && d3d11_sc) {
            d3d11_rtv.Reset();
            d3d11_sc->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
            create_d3d11_rtv();
        } else if (api == GfxApi::D3D12 && d3d12_sc) {
            wait_d3d12();
            for (auto& bb : d3d12_bb) bb.Reset();
            d3d12_sc->ResizeBuffers(kBufCount, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, 0);
            create_d3d12_rtvs();
        }
    }

    template <typename FillRectFn>
    void draw_world_rects(FillRectFn&& fill_rect) const {
        auto clamped_rect = [&](LONG l, LONG t, LONG r, LONG b, float cr, float cg, float cb) {
            const LONG cl = std::max<LONG>(0, l);
            const LONG ct = std::max<LONG>(0, t);
            const LONG crr = std::min<LONG>(static_cast<LONG>(width), r);
            const LONG cb2 = std::min<LONG>(static_cast<LONG>(height), b);
            if (crr > cl && cb2 > ct) {
                fill_rect(cl, ct, crr, cb2, cr, cg, cb);
            }
        };

        const LONG hud_w = 244;
        const LONG hud_h = 20;
        const LONG hud_x = static_cast<LONG>(width) - hud_w - 20;
        const LONG hud_y = 16;
        if (hud_x > 0) {
            clamped_rect(hud_x, hud_y, hud_x + hud_w, hud_y + hud_h, 0.12f, 0.15f, 0.20f);
            const bool inf = (g_World.infinite_ammo != 0u || g_World.ammo >= 999);
            if (inf) {
                clamped_rect(hud_x + 3, hud_y + 3, hud_x + hud_w - 3, hud_y + hud_h - 3, 0.18f, 0.92f, 0.98f);
            } else if (g_World.reload_timer > 0.0f) {
                const float rp = std::clamp(1.0f - (g_World.reload_timer / 1.1f), 0.05f, 1.0f);
                const LONG rw = static_cast<LONG>((hud_w - 6) * rp);
                clamped_rect(hud_x + 3, hud_y + 3, hud_x + 3 + rw, hud_y + hud_h - 3, 0.95f, 0.45f, 0.25f);
            } else {
                const int32_t max_b = std::max(1, g_World.max_ammo);
                const int32_t cur_b = std::clamp(g_World.ammo, 0, max_b);
                const float cell_w = static_cast<float>(hud_w - 8) / static_cast<float>(max_b);
                for (int32_t b = 0; b < cur_b; ++b) {
                    const LONG bx0 = hud_x + 4 + static_cast<LONG>(b * cell_w);
                    const LONG bx1 = hud_x + 4 + static_cast<LONG>((b + 1) * cell_w) - 2;
                    clamped_rect(bx0, hud_y + 4, std::max(bx0 + 2, bx1), hud_y + hud_h - 4, 0.98f, 0.80f, 0.20f);
                }
            }
        }

        const uint32_t count = std::min<uint32_t>(g_World.target_count, 24u);
        for (uint32_t i = 0; i < count; ++i) {
            const auto& t = g_World.targets[i];
            if (!t.alive) continue;
            const LONG x0 = static_cast<LONG>(std::lround(t.x));
            const LONG y0 = static_cast<LONG>(std::lround(t.y));
            const LONG x1 = static_cast<LONG>(std::lround(t.x + t.w));
            const LONG y1 = static_cast<LONG>(std::lround(t.y + t.h));
            clamped_rect(x0, y0, x1, y1, t.color_r / 255.0f, t.color_g / 255.0f, t.color_b / 255.0f);
            const LONG inset = std::max<LONG>(8, (x1 - x0) / 3);
            clamped_rect(x0 + inset, y0 + inset, x1 - inset, y1 - inset, 0.96f, 0.97f, 0.98f);
        }

        const LONG cx = static_cast<LONG>(std::lround(g_World.aim_x));
        const LONG cy = static_cast<LONG>(std::lround(g_World.aim_y));
        float xr = 0.92f, xg = 0.95f, xb = 1.0f;
        if (g_World.hit_flash_timer > 0.0f) {
            xr = 0.25f; xg = 1.0f; xb = 0.45f;
        } else if (g_World.aimbot_locked != 0u) {
            xr = 1.0f; xg = 0.35f; xb = 0.28f;
        }
        clamped_rect(cx - 11, cy - 1, cx - 3, cy + 2, xr, xg, xb);
        clamped_rect(cx + 4,  cy - 1, cx + 12, cy + 2, xr, xg, xb);
        clamped_rect(cx - 1, cy - 11, cx + 2, cy - 3, xr, xg, xb);
        clamped_rect(cx - 1, cy + 4,  cx + 2, cy + 12, xr, xg, xb);
    }

    void render_and_present() {
        if (api == GfxApi::D3D9) {
            d3d9_dev->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(18, 24, 35), 1.0f, 0);
            if (SUCCEEDED(d3d9_dev->BeginScene())) {
                draw_world_rects([this](LONG l, LONG t, LONG r, LONG b, float cr, float cg, float cb) {
                    D3DRECT rc{l, t, r, b};
                    d3d9_dev->Clear(1, &rc, D3DCLEAR_TARGET,
                                    D3DCOLOR_XRGB(int(cr * 255), int(cg * 255), int(cb * 255)), 1.0f, 0);
                });
                d3d9_dev->EndScene();
            }
            HRESULT hr = d3d9_dev->Present(nullptr, nullptr, nullptr, nullptr);
            if (hr == D3DERR_DEVICELOST && d3d9_dev->TestCooperativeLevel() == D3DERR_DEVICENOTRESET) {
                d3d9_dev->Reset(&d3d9_pp);
            }
            return;
        }

        if (api == GfxApi::D3D11) {
            const float bg[4] = {18.0f / 255.0f, 24.0f / 255.0f, 35.0f / 255.0f, 1.0f};
            d3d11_ctx->OMSetRenderTargets(1, d3d11_rtv.GetAddressOf(), nullptr);
            d3d11_ctx->ClearRenderTargetView(d3d11_rtv.Get(), bg);
            ComPtr<ID3D11DeviceContext1> ctx1;
            if (SUCCEEDED(d3d11_ctx.As(&ctx1))) {
                draw_world_rects([&](LONG l, LONG t, LONG r, LONG b, float cr, float cg, float cb) {
                    D3D11_RECT rc{l, t, r, b};
                    const float c[4] = {cr, cg, cb, 1.0f};
                    ctx1->ClearView(d3d11_rtv.Get(), c, &rc, 1);
                });
            }
            d3d11_sc->Present(1, 0);
            return;
        }

        const UINT idx = d3d12_sc->GetCurrentBackBufferIndex();
        if (d3d12_fence->GetCompletedValue() < d3d12_fence_vals[idx]) {
            d3d12_fence->SetEventOnCompletion(d3d12_fence_vals[idx], d3d12_event);
            WaitForSingleObject(d3d12_event, INFINITE);
        }
        d3d12_alloc[idx]->Reset();
        d3d12_cmd->Reset(d3d12_alloc[idx].Get(), nullptr);

        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = d3d12_bb[idx].Get();
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        d3d12_cmd->ResourceBarrier(1, &barrier);

        D3D12_CPU_DESCRIPTOR_HANDLE rtv = d3d12_rtv_heap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(idx) * d3d12_rtv_stride;
        const float bg[4] = {18.0f / 255.0f, 24.0f / 255.0f, 35.0f / 255.0f, 1.0f};
        d3d12_cmd->ClearRenderTargetView(rtv, bg, 0, nullptr);
        draw_world_rects([&](LONG l, LONG t, LONG r, LONG b, float cr, float cg, float cb) {
            D3D12_RECT rc{l, t, r, b};
            const float c[4] = {cr, cg, cb, 1.0f};
            d3d12_cmd->ClearRenderTargetView(rtv, c, 1, &rc);
        });

        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        d3d12_cmd->ResourceBarrier(1, &barrier);
        d3d12_cmd->Close();

        ID3D12CommandList* lists[] = {d3d12_cmd.Get()};
        d3d12_queue->ExecuteCommandLists(1, lists);
        d3d12_sc->Present(1, 0);
        d3d12_fence_vals[idx] = d3d12_next_fence++;
        d3d12_queue->Signal(d3d12_fence.Get(), d3d12_fence_vals[idx]);
    }
};

struct AppContext {
    GameRenderer renderer;
    GfxApi api{GfxApi::D3D11};
    bool headless{false};
    HMENU menu{nullptr};
    HMODULE loaded_dll{nullptr};
    std::wstring loaded_dll_name;
    bool pending_unload{false};
    bool pending_pick_dll{false};
    std::wstring pending_load_path;

    void process_pending_dll_ops(HWND hwnd) {
        if (pending_unload) {
            pending_unload = false;
            unload_dll(hwnd);
        }
        if (pending_pick_dll) {
            pending_pick_dll = false;
            pick_and_load_dll(hwnd);
        }
        if (!pending_load_path.empty()) {
            std::wstring path = std::move(pending_load_path);
            pending_load_path.clear();
            load_dll(hwnd, path);
        }
    }

    void update_title_and_menu(HWND hwnd) const {
        const wchar_t* dx_tag = (api == GfxApi::D3D9) ? L"DX9" : (api == GfxApi::D3D12 ? L"DX12" : L"DX11");
        wchar_t title[512]{};
        if (loaded_dll) {
            std::swprintf(title, 512,
                          L"TargetArenaGame [%ls] - 射击训练场 | 已加载: %ls (F9换 / F10卸)",
                          dx_tag, loaded_dll_name.c_str());
        } else {
            std::swprintf(title, 512,
                          L"TargetArenaGame [%ls] - 射击训练场 | 未加载 DLL (F9选文件 / F8默认加载 / 支持拖入)",
                          dx_tag);
        }
        SetWindowTextW(hwnd, title);
        if (menu) {
            EnableMenuItem(menu, kCmdUnloadDll,
                           MF_BYCOMMAND | (loaded_dll ? MF_ENABLED : MF_GRAYED));
            DrawMenuBar(hwnd);
        }
    }

    void unload_dll(HWND hwnd) {
        if (!loaded_dll) return;
        HMODULE mod = loaded_dll;
        loaded_dll = nullptr;
        loaded_dll_name.clear();

        using PrepareUnloadFn = void(__stdcall*)();
        if (auto prep = reinterpret_cast<PrepareUnloadFn>(GetProcAddress(mod, "KerneTileOverlay_PrepareUnload"))) {
            prep();
        }
        FreeLibrary(mod);

        g_World.infinite_ammo = 0;
        g_World.ammo = g_World.max_ammo;
        g_World.aimbot_locked = 0;
        g_World.locked_index = -1;
        g_World.reload_timer = 0.0f;

        if (hwnd) update_title_and_menu(hwnd);
    }

    bool load_dll(HWND hwnd, const std::wstring& raw_path) {
        const std::wstring full = get_full_path(raw_path);
        if (!file_exists(full)) {
            if (!headless) {
                std::wstring msg = L"找不到 DLL 文件：\n" + full;
                MessageBoxW(hwnd, msg.c_str(), L"加载 DLL 失败", MB_OK | MB_ICONWARNING);
            } else {
                std::fwprintf(stderr, L"[GameLoader] DLL not found: %ls\n", full.c_str());
            }
            return false;
        }

        if (loaded_dll) {
            unload_dll(hwnd);
        }

        HMODULE mod = LoadLibraryW(full.c_str());
        if (!mod) {
            const DWORD err = GetLastError();
            if (!headless) {
                wchar_t msg[512]{};
                std::swprintf(msg, 512, L"LoadLibraryW 失败 (错误码 %lu)：\n%ls", err, full.c_str());
                MessageBoxW(hwnd, msg, L"加载 DLL 失败", MB_OK | MB_ICONERROR);
            } else {
                std::fwprintf(stderr, L"[GameLoader] LoadLibraryW failed (%lu): %ls\n", err, full.c_str());
            }
            return false;
        }

        loaded_dll = mod;
        loaded_dll_name = get_basename(full);
        if (hwnd) update_title_and_menu(hwnd);
        return true;
    }

    void pick_and_load_dll(HWND hwnd) {
        const std::wstring init_dir = get_exe_dir();
        wchar_t file_buf[MAX_PATH * 2]{};
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = L"动态链接库 (*.dll)\0*.dll\0所有文件 (*.*)\0*.*\0";
        ofn.lpstrFile = file_buf;
        ofn.nMaxFile = static_cast<DWORD>(sizeof(file_buf) / sizeof(file_buf[0]));
        ofn.lpstrInitialDir = init_dir.c_str();
        ofn.lpstrTitle = L"选择要加载到游戏的绘制/功能 DLL";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&ofn)) {
            load_dll(hwnd, file_buf);
        }
    }

    void load_default_dll(HWND hwnd) {
        load_dll(hwnd, get_exe_dir() + L"\\KerneTileOverlay.dll");
    }
};

} // namespace

int main() {
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);

    GfxApi api = GfxApi::D3D11;
    bool api_specified = false;
    uint32_t auto_exit_ms = 0;
    bool headless = false;
    std::wstring startup_dll;

    if (wargv) {
        for (int i = 1; i < wargc; ++i) {
            std::wstring arg(wargv[i]);
            if (arg == L"--dx9") { api = GfxApi::D3D9; api_specified = true; }
            else if (arg == L"--dx11") { api = GfxApi::D3D11; api_specified = true; }
            else if (arg == L"--dx12") { api = GfxApi::D3D12; api_specified = true; }
            else if (arg == L"--headless") { headless = true; }
            else if (arg == L"--auto-exit-ms" && i + 1 < wargc) {
                auto_exit_ms = static_cast<uint32_t>(std::wcstoul(wargv[++i], nullptr, 10));
            } else if (arg == L"--dll" && i + 1 < wargc) {
                startup_dll = wargv[++i];
            }
        }
        LocalFree(wargv);
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // 交互启动且未在命令行显式指定版本时，先弹窗询问使用的 DirectX 版本
    if (!headless && !api_specified) {
        if (!prompt_dx_version_dialog(api)) {
            return 0;
        }
    }

    AppContext ctx{};
    ctx.api = api;
    ctx.headless = headless;

    HMENU menubar = CreateMenu();
    HMENU dll_menu = CreatePopupMenu();
    AppendMenuW(dll_menu, MF_STRING, kCmdLoadPickDll, L"选择并加载 DLL... (&O)\tF9");
    AppendMenuW(dll_menu, MF_STRING, kCmdLoadDefaultDll, L"一键加载 KerneTileOverlay.dll (&D)\tF8");
    AppendMenuW(dll_menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(dll_menu, MF_STRING | MF_GRAYED, kCmdUnloadDll, L"卸载当前 DLL (&U)\tF10");
    AppendMenuW(menubar, MF_POPUP, reinterpret_cast<UINT_PTR>(dll_menu), L"DLL 加载(&L)");
    ctx.menu = menubar;

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = [](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
        auto* c = reinterpret_cast<AppContext*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        } else if (c) {
            switch (msg) {
                case WM_SIZE:
                    if (wp != SIZE_MINIMIZED) {
                        c->renderer.resize(LOWORD(lp), HIWORD(lp));
                    }
                    break;
                case WM_COMMAND: {
                    const UINT cmd = LOWORD(wp);
                    if (cmd == kCmdLoadPickDll)    { c->pending_pick_dll = true; return 0; }
                    if (cmd == kCmdLoadDefaultDll) { c->pending_load_path = get_exe_dir() + L"\\KerneTileOverlay.dll"; return 0; }
                    if (cmd == kCmdUnloadDll)      { c->pending_unload = true;   return 0; }
                    break;
                }
                case WM_DROPFILES: {
                    HDROP drop = reinterpret_cast<HDROP>(wp);
                    wchar_t drop_path[MAX_PATH * 2]{};
                    if (DragQueryFileW(drop, 0, drop_path, static_cast<UINT>(sizeof(drop_path) / sizeof(drop_path[0]))) > 0) {
                        c->pending_load_path = drop_path;
                    }
                    DragFinish(drop);
                    return 0;
                }
                case WM_MOUSEMOVE:
                    g_World.aim_x = static_cast<float>(GET_X_LPARAM(lp));
                    g_World.aim_y = static_cast<float>(GET_Y_LPARAM(lp));
                    break;
                case WM_LBUTTONDOWN:
                    if (g_World.logic) {
                        g_World.logic->FireShot(g_World.aim_x, g_World.aim_y);
                    }
                    return 0;
                case WM_KEYDOWN:
                    if (wp == VK_F9)  { c->pending_pick_dll = true; return 0; }
                    if (wp == VK_F8)  { c->pending_load_path = get_exe_dir() + L"\\KerneTileOverlay.dll"; return 0; }
                    if (wp == VK_F10) { c->pending_unload = true;   return 0; }
                    if (wp == VK_SPACE && g_World.logic) {
                        g_World.logic->FireShot(g_World.aim_x, g_World.aim_y);
                        return 0;
                    }
                    if ((wp == 'R' || wp == 'r') && g_World.infinite_ammo == 0u &&
                        g_World.ammo < g_World.max_ammo && g_World.reload_timer <= 0.0f) {
                        g_World.reload_timer = 1.1f;
                        return 0;
                    }
                    break;
                case WM_DESTROY:
                    PostQuitMessage(0);
                    return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"KT_TargetArenaGame_Wnd";
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32515));
    RegisterClassExW(&wc);

    RECT wr{0, 0, 1280, 720};
    AdjustWindowRectEx(&wr, WS_OVERLAPPEDWINDOW, TRUE, 0);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"TargetArenaGame", WS_OVERLAPPEDWINDOW,
                                CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
                                nullptr, menubar, wc.hInstance, &ctx);
    if (!hwnd) return 1;

    DragAcceptFiles(hwnd, TRUE);
    ctx.update_title_and_menu(hwnd);

    RECT rc{};
    GetClientRect(hwnd, &rc);
    const uint32_t cw = static_cast<uint32_t>(std::max<LONG>(1, rc.right - rc.left));
    const uint32_t ch = static_cast<uint32_t>(std::max<LONG>(1, rc.bottom - rc.top));
    if (!ctx.renderer.init(api, hwnd, cw, ch)) {
        if (!headless) {
            wchar_t msg[256]{};
            std::swprintf(msg, 256, L"初始化 DirectX %d 渲染器失败。", static_cast<int>(api));
            MessageBoxW(hwnd, msg, L"启动失败", MB_OK | MB_ICONERROR);
        } else {
            std::fprintf(stderr, "TargetArenaGame: Failed to init DX%d.\n", static_cast<int>(api));
        }
        return 1;
    }

    init_game_world(hwnd, cw, ch);
    if (!startup_dll.empty()) {
        ctx.load_dll(hwnd, startup_dll);
    }
    if (!headless) {
        ShowWindow(hwnd, SW_SHOW);
    }

    auto start_tp = std::chrono::steady_clock::now();
    auto prev_tp = start_tp;
    MSG msg{};
    bool running = true;
    while (running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running) break;

        // 在 DispatchMessageW 调用栈外部执行 DLL 加载/热切换/卸载，避免 FreeLibrary 时仍在 Hooked_WndProc 栈内
        ctx.process_pending_dll_ops(hwnd);

        auto now = std::chrono::steady_clock::now();
        float dt = std::clamp(std::chrono::duration<float>(now - prev_tp).count(), 0.0f, 0.05f);
        prev_tp = now;

        if (g_World.logic) {
            g_World.logic->Tick(dt);
        }
        ctx.renderer.render_and_present();

        if (auto_exit_ms > 0) {
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_tp).count();
            if (elapsed >= static_cast<long long>(auto_exit_ms)) {
                break;
            }
        }
    }

    ctx.unload_dll(nullptr);
    return 0;
}
