#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d9.h>
#include <d3d9on12.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include "game_contract.hpp"
#include <kt_overlay/pattern_scan.hpp>
#include <kt_overlay/vtable_hook.hpp>

#include <ktui/app/dx_overlay_host.hpp>
#include <ktui/binding/binding.hpp>
#include <ktui/widgets/widget.hpp>
#include <ktui/widgets/widgets.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

// ---------------------------------------------------------------------------
// 自写 RenderBox 2D ESP + 自瞄指示绘制层（全屏穿透鼠标点击，DPI 换算与靶子严格对齐）
// ---------------------------------------------------------------------------
class EntityEspCanvas final : public ktui::RenderBox {
public:
    void set_world(const kt_ext::GameWorld* world) noexcept { m_world = world; }
    void set_dpi_scale(float s) noexcept { m_dpi_scale = (s > 0.25f) ? s : 1.0f; }
    void set_esp_enabled(bool v) {
        if (m_esp_enabled != v) {
            m_esp_enabled = v;
            mark_needs_paint();
        }
    }
    void set_aimbot_enabled(bool v) {
        if (m_aimbot_enabled != v) {
            m_aimbot_enabled = v;
            mark_needs_paint();
        }
    }
    void set_cursor_ref(float px, float py) noexcept {
        m_cursor_px = px;
        m_cursor_py = py;
    }
    void trigger_repaint() { mark_needs_paint(); }

    void perform_layout() override {
        set_size(m_constraints.biggest());
    }

    bool hit_test(ktui::HitTestResult&, ktui::PointF) override {
        return false; // 透明绘制层永不拦截射击点击
    }

    void paint(ktui::PaintContext& ctx) override {
        if (!m_world) return;
        const float inv_dpi = 1.0f / std::max(0.5f, m_dpi_scale);

        if (m_esp_enabled) {
            const uint32_t count = std::min<uint32_t>(m_world->target_count, 24u);
            for (uint32_t i = 0; i < count; ++i) {
                const auto& t = m_world->targets[i];
                if (!t.alive) continue;

                const float lx = t.x * inv_dpi;
                const float ly = t.y * inv_dpi;
                const float lw = t.w * inv_dpi;
                const float lh = t.h * inv_dpi;
                const bool is_locked = (m_world->aimbot_locked != 0u &&
                                        m_world->locked_index == static_cast<int32_t>(i));

                const ktui::Rect box = ktui::Rect::from_xywh(lx, ly, lw, lh);
                const ktui::Color box_col = is_locked
                    ? ktui::Color{1.0f, 0.28f, 0.26f, 0.98f}
                    : ktui::Color{0.18f, 0.96f, 0.48f, 0.95f};
                ctx.draw_rect(box, box_col, 2.0f, is_locked ? 2.2f : 1.5f);

                if (is_locked) {
                    const float cx = lx + lw * 0.5f;
                    const float cy = ly + lh * 0.5f;
                    ctx.draw_rect(ktui::Rect::from_xywh(cx - 4.0f, cy - 4.0f, 8.0f, 8.0f),
                                  ktui::Color{1.0f, 0.88f, 0.25f, 0.98f}, 4.0f, 1.5f);
                }

                ctx.draw_text(t.name,
                              ktui::PointF{lx, std::max(2.0f, ly - 14.0f)},
                              11.0f,
                              is_locked ? ktui::Color{1.0f, 0.85f, 0.35f, 1.0f} : ktui::Color::white());
            }
        }

        if (m_aimbot_enabled) {
            const float ref_lx = m_cursor_px * inv_dpi;
            const float ref_ly = m_cursor_py * inv_dpi;
            const float fov_r = 180.0f;
            ctx.draw_rect(ktui::Rect::from_xywh(ref_lx - fov_r, ref_ly - fov_r, fov_r * 2.0f, fov_r * 2.0f),
                          ktui::Color{0.35f, 0.85f, 1.0f, 0.42f}, fov_r, 1.2f);

            if (m_world->aimbot_locked != 0u &&
                m_world->locked_index >= 0 &&
                static_cast<uint32_t>(m_world->locked_index) < m_world->target_count) {
                const auto& lt = m_world->targets[m_world->locked_index];
                if (lt.alive) {
                    const ktui::PointF p0{ref_lx, ref_ly};
                    const ktui::PointF p1{(lt.x + lt.w * 0.5f) * inv_dpi, (lt.y + lt.h * 0.5f) * inv_dpi};
                    ctx.draw_line(p0, p1, ktui::Color{1.0f, 0.30f, 0.28f, 0.88f}, 1.5f);
                }
            }
        }
    }

private:
    const kt_ext::GameWorld* m_world{nullptr};
    float m_dpi_scale{1.0f};
    float m_cursor_px{640.0f};
    float m_cursor_py{360.0f};
    bool m_esp_enabled{true};
    bool m_aimbot_enabled{false};
};

class EntityEspWidget final : public ktui::Widget {
public:
    EntityEspWidget(const kt_ext::GameWorld* world,
                    ktui::Property<bool>& esp_enabled,
                    ktui::Property<bool>& aimbot_enabled,
                    std::shared_ptr<EntityEspCanvas>* out_node)
        : m_world(world),
          m_esp_enabled(&esp_enabled),
          m_aimbot_enabled(&aimbot_enabled),
          m_out_node(out_node) {}

    std::shared_ptr<ktui::RenderBox> create_render_node() override {
        auto node = ktui::make_render_node<EntityEspCanvas>();
        node->set_world(m_world);
        node->set_esp_enabled(m_esp_enabled->get());
        node->set_aimbot_enabled(m_aimbot_enabled->get());
        if (m_out_node) *m_out_node = node;
        std::weak_ptr<EntityEspCanvas> weak = node;
        m_esp_enabled->subscribe([weak](bool v) {
            if (auto n = weak.lock()) n->set_esp_enabled(v);
        });
        m_aimbot_enabled->subscribe([weak](bool v) {
            if (auto n = weak.lock()) n->set_aimbot_enabled(v);
        });
        return node;
    }

    void update_render_node(std::shared_ptr<ktui::RenderBox> existing) override {
        if (auto n = std::static_pointer_cast<EntityEspCanvas>(existing)) {
            n->set_world(m_world);
            n->set_esp_enabled(m_esp_enabled->get());
            n->set_aimbot_enabled(m_aimbot_enabled->get());
        }
    }

private:
    const kt_ext::GameWorld* m_world;
    ktui::Property<bool>* m_esp_enabled;
    ktui::Property<bool>* m_aimbot_enabled;
    std::shared_ptr<EntityEspCanvas>* m_out_node;
};

// ---------------------------------------------------------------------------
// 自由拖拽浮动窗口容器（不修改主仓库，全视口排版但仅卡片本体命中拦截点击）
// ---------------------------------------------------------------------------
class DraggablePanelRenderBox final : public ktui::RenderBox {
public:
    void set_child_box(std::shared_ptr<ktui::RenderBox> child) {
        if (m_child == child) return;
        if (m_child) remove_child(m_child.get());
        m_child = std::move(child);
        if (m_child) append_child(m_child.get());
        mark_needs_layout();
    }

    void set_panel_pos(ktui::Vec2 next_pos) {
        const ktui::Vec2 vp = size();
        if (vp.x > 0.0f && vp.y > 0.0f) {
            next_pos.x = std::clamp(next_pos.x, 0.0f, std::max(0.0f, vp.x - m_panel_size.x));
            next_pos.y = std::clamp(next_pos.y, 0.0f, std::max(0.0f, vp.y - m_panel_size.y));
        }
        if (std::abs(next_pos.x - m_panel_pos.x) > 0.01f ||
            std::abs(next_pos.y - m_panel_pos.y) > 0.01f) {
            m_panel_pos = next_pos;
            if (m_child) {
                m_child->set_offset(m_panel_pos);
            }
            mark_needs_layout();
        }
    }

    [[nodiscard]] ktui::Rect panel_rect() const noexcept {
        return ktui::Rect::from_xywh(m_panel_pos.x, m_panel_pos.y, m_panel_size.x, m_panel_size.y);
    }

    void perform_layout() override {
        const ktui::Vec2 vp = m_constraints.biggest();
        set_size(vp);
        if (m_child) {
            ktui::BoxConstraints cc;
            cc.min_width = 0.0f;
            cc.max_width = vp.x;
            cc.min_height = 0.0f;
            cc.max_height = vp.y;
            m_child->layout(cc, true);
            m_panel_size = m_child->size();
            m_panel_pos.x = std::clamp(m_panel_pos.x, 0.0f, std::max(0.0f, vp.x - m_panel_size.x));
            m_panel_pos.y = std::clamp(m_panel_pos.y, 0.0f, std::max(0.0f, vp.y - m_panel_size.y));
            m_child->set_offset(m_panel_pos);
        }
    }

    bool hit_test(ktui::HitTestResult& result, ktui::PointF position) override {
        if (!m_child || !bounds().contains(position)) {
            return false;
        }
        const ktui::PointF child_pos{position.x - m_panel_pos.x, position.y - m_panel_pos.y};
        if (m_child->hit_test(result, child_pos)) {
            result.add(this, position);
            return true;
        }
        return false; // 卡片之外的空白透明区域彻底穿透给游戏
    }

private:
    std::shared_ptr<ktui::RenderBox> m_child;
    ktui::Vec2 m_panel_pos{12.0f, 12.0f};
    ktui::Vec2 m_panel_size{216.0f, 140.0f};
};

class DraggablePanelWidget final : public ktui::Widget {
public:
    DraggablePanelWidget(ktui::WidgetPtr child, std::shared_ptr<DraggablePanelRenderBox>* out_node)
        : m_child_widget(std::move(child)), m_out_node(out_node) {}

    std::shared_ptr<ktui::RenderBox> create_render_node() override {
        auto node = ktui::make_render_node<DraggablePanelRenderBox>();
        if (m_child_widget) {
            m_child_box = m_child_widget->create_render_node();
            node->set_child_box(m_child_box);
        }
        if (m_out_node) *m_out_node = node;
        return node;
    }

    void update_render_node(std::shared_ptr<ktui::RenderBox> existing) override {
        auto node = std::static_pointer_cast<DraggablePanelRenderBox>(existing);
        if (!node) return;
        if (m_out_node) *m_out_node = node;
        if (m_child_widget) {
            if (m_child_box) {
                m_child_widget->update_render_node(m_child_box);
            } else {
                m_child_box = m_child_widget->create_render_node();
                node->set_child_box(m_child_box);
            }
        }
    }

private:
    ktui::WidgetPtr m_child_widget;
    std::shared_ptr<ktui::RenderBox> m_child_box;
    std::shared_ptr<DraggablePanelRenderBox>* m_out_node;
};

struct OverlayDllState {
    HMODULE self_module{nullptr};
    HANDLE init_thread{nullptr};
    std::atomic<bool> shutting_down{false};
    std::atomic<bool> cleanup_done{false};

    // 特征码扫描定位的游戏世界与逻辑 VTable Hook
    kt_ext::GameWorld* world{nullptr};
    kt_ext::VTableHook logic_tick_hook;
    kt_ext::VTableHook logic_fire_hook;

    // 图形 API VTable Hook
    ktui::DxOverlayApi detected_api{ktui::DxOverlayApi::D3D11};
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
    bool d3d9_endscene_seen{false};
    bool d3d9_entry_logged{false};
    bool d3d9_render_logged{false};

    // 渲染与窗口子类化
    std::mutex render_mutex;
    HWND game_hwnd{nullptr};
    WNDPROC orig_wndproc{nullptr};
    bool overlay_visible{true};
    bool overlay_initialized{false};
    ktui::DxOverlayHost overlay;

    // D3D12 捕获队列与 RTV
    ID3D12Device* d3d12_device{nullptr};
    ID3D12CommandQueue* d3d12_queue{nullptr};
    ComPtr<ID3D12DescriptorHeap> d3d12_rtv_heap;
    UINT d3d12_rtv_stride{0};
    std::vector<ComPtr<ID3D12Resource>> d3d12_backbuffers;
    UINT d3d12_buf_count{0};

    // 功能开关与 UI 响应式状态
    std::atomic<bool> esp_enabled{true};
    std::atomic<bool> aimbot_enabled{true};
    std::atomic<bool> infinite_ammo{true};
    std::atomic<float> last_cursor_px{640.0f};
    std::atomic<float> last_cursor_py{360.0f};

    ktui::Property<bool> ui_esp_enabled{true};
    ktui::Property<bool> ui_aimbot_enabled{true};
    ktui::Property<bool> ui_infinite_ammo{true};
    ktui::Property<bool> ui_expander_open{true};
    ktui::Property<std::string> ui_status_text{"已注入 · 等待同步..."};
    std::shared_ptr<EntityEspCanvas> esp_canvas;
    std::shared_ptr<DraggablePanelRenderBox> drag_panel;

    // 自由浮动面板拖拽状态
    bool drag_pending{false};
    bool dragging_panel{false};
    ktui::PointF drag_start_cursor{0.0f, 0.0f};
    ktui::Vec2 drag_start_pos{0.0f, 0.0f};
    WPARAM drag_down_wp{0};
    LPARAM drag_down_lp{0};
};

OverlayDllState g_State;

using GameTickFn = void(__fastcall*)(kt_ext::IGameLogic*, float);
using GameFireFn = void(__fastcall*)(kt_ext::IGameLogic*, float, float);
using DxgiPresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using DxgiResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using D3D12ExecListsFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
using D3D9EndSceneFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*);
using D3D9ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using D3D9PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);

void update_cursor_reference(const kt_ext::GameWorld* world) {
    float cx = static_cast<float>(std::max(1u, world->width)) * 0.5f;
    float cy = static_cast<float>(std::max(1u, world->height)) * 0.5f;
    HWND hwnd = static_cast<HWND>(world->game_hwnd);
    if (hwnd && IsWindowVisible(hwnd)) {
        POINT pt{};
        if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
            if (pt.x >= 0 && pt.y >= 0 &&
                pt.x < static_cast<LONG>(world->width) &&
                pt.y < static_cast<LONG>(world->height)) {
                cx = static_cast<float>(pt.x);
                cy = static_cast<float>(pt.y);
            }
        }
    }
    g_State.last_cursor_px.store(cx, std::memory_order_relaxed);
    g_State.last_cursor_py.store(cy, std::memory_order_relaxed);
}

int32_t find_best_aim_target(const kt_ext::GameWorld* world,
                             float ref_x, float ref_y,
                             float& out_cx, float& out_cy) {
    if (!world) return -1;
    const uint32_t count = std::min<uint32_t>(world->target_count, 24u);
    int32_t best_fov_idx = -1;
    float best_fov_d2 = 1e30f;
    int32_t best_any_idx = -1;
    float best_any_d2 = 1e30f;

    const float dpi = std::max(0.5f, g_State.overlay.dpi_scale());
    const float fov_px = 180.0f * dpi;
    const float fov_d2 = fov_px * fov_px;

    for (uint32_t i = 0; i < count; ++i) {
        const auto& t = world->targets[i];
        if (!t.alive) continue;
        const float tx = t.x + t.w * 0.5f;
        const float ty = t.y + t.h * 0.5f;
        const float dx = tx - ref_x;
        const float dy = ty - ref_y;
        const float d2 = dx * dx + dy * dy;
        if (d2 < best_any_d2) {
            best_any_d2 = d2;
            best_any_idx = static_cast<int32_t>(i);
        }
        if (d2 <= fov_d2 && d2 < best_fov_d2) {
            best_fov_d2 = d2;
            best_fov_idx = static_cast<int32_t>(i);
        }
    }

    const int32_t chosen = (best_fov_idx >= 0) ? best_fov_idx : best_any_idx;
    if (chosen >= 0) {
        const auto& t = world->targets[chosen];
        out_cx = t.x + t.w * 0.5f;
        out_cy = t.y + t.h * 0.5f;
    }
    return chosen;
}

void __fastcall Hooked_GameTick(kt_ext::IGameLogic* self, float dt) {
    auto orig = g_State.logic_tick_hook.original<GameTickFn>();
    if (orig) {
        orig(self, dt);
    }
    kt_ext::GameWorld* w = g_State.world;
    if (!w) return;

    update_cursor_reference(w);

    if (g_State.infinite_ammo.load(std::memory_order_relaxed)) {
        w->infinite_ammo = 1;
        w->ammo = 999;
        w->reload_timer = 0.0f;
    } else {
        w->infinite_ammo = 0;
        if (w->ammo > w->max_ammo) {
            w->ammo = w->max_ammo;
        }
    }

    if (g_State.aimbot_enabled.load(std::memory_order_relaxed) &&
        !g_State.overlay.want_capture_mouse()) {
        float tx = 0.0f, ty = 0.0f;
        const float rx = g_State.last_cursor_px.load(std::memory_order_relaxed);
        const float ry = g_State.last_cursor_py.load(std::memory_order_relaxed);
        const int32_t idx = find_best_aim_target(w, rx, ry, tx, ty);
        if (idx >= 0) {
            w->aim_x = tx;
            w->aim_y = ty;
            w->aimbot_locked = 1;
            w->locked_index = idx;
        } else {
            w->aimbot_locked = 0;
            w->locked_index = -1;
        }
    } else {
        w->aimbot_locked = 0;
        w->locked_index = -1;
    }
}

void __fastcall Hooked_FireShot(kt_ext::IGameLogic* self, float aim_px_x, float aim_px_y) {
    kt_ext::GameWorld* w = g_State.world;
    if (w) {
        if (g_State.infinite_ammo.load(std::memory_order_relaxed)) {
            w->infinite_ammo = 1;
            w->ammo = 999;
            w->reload_timer = 0.0f;
        }
        if (g_State.aimbot_enabled.load(std::memory_order_relaxed)) {
            float tx = aim_px_x, ty = aim_px_y;
            const float rx = g_State.last_cursor_px.load(std::memory_order_relaxed);
            const float ry = g_State.last_cursor_py.load(std::memory_order_relaxed);
            if (find_best_aim_target(w, rx, ry, tx, ty) >= 0) {
                aim_px_x = tx;
                aim_px_y = ty;
            }
        }
    }
    auto orig = g_State.logic_fire_hook.original<GameFireFn>();
    if (orig) {
        orig(self, aim_px_x, aim_px_y);
    }
}

LRESULT CALLBACK Hooked_WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN && wp == VK_INSERT) {
        g_State.overlay_visible = !g_State.overlay_visible;
        return 0;
    }
    if (msg == WM_KEYDOWN && (wp == VK_F8 || wp == VK_F9 || wp == VK_F10)) {
        return CallWindowProcW(g_State.orig_wndproc, hwnd, msg, wp, lp);
    }

    auto to_logical = [](LPARAM lparam) noexcept -> ktui::PointF {
        const float inv_dpi = 1.0f / std::max(0.5f, g_State.overlay.dpi_scale());
        return ktui::PointF{
            static_cast<float>(static_cast<short>(LOWORD(lparam))) * inv_dpi,
            static_cast<float>(static_cast<short>(HIWORD(lparam))) * inv_dpi
        };
    };

    if (msg == WM_CAPTURECHANGED || msg == WM_KILLFOCUS) {
        g_State.drag_pending = false;
        g_State.dragging_panel = false;
    } else if (g_State.overlay_visible && g_State.drag_panel) {
        if (msg == WM_LBUTTONDOWN) {
            const ktui::PointF pt = to_logical(lp);
            const ktui::Rect pr = g_State.drag_panel->panel_rect();
            // 标题栏左侧 28px 箭头之外区域支持直接按住自由拖拽；轻点 (<4px) 自动还原展开/折叠点击
            if (pt.x >= pr.min_x && pt.x <= pr.max_x - 28.0f &&
                pt.y >= pr.min_y && pt.y <= pr.min_y + 30.0f) {
                g_State.drag_pending = true;
                g_State.dragging_panel = false;
                g_State.drag_start_cursor = pt;
                g_State.drag_start_pos = ktui::Vec2{pr.min_x, pr.min_y};
                g_State.drag_down_wp = wp;
                g_State.drag_down_lp = lp;
                if (IsWindowVisible(hwnd)) {
                    SetCapture(hwnd);
                }
                return 0;
            }
        } else if (msg == WM_MOUSEMOVE && (g_State.drag_pending || g_State.dragging_panel)) {
            const ktui::PointF pt = to_logical(lp);
            const float dx = pt.x - g_State.drag_start_cursor.x;
            const float dy = pt.y - g_State.drag_start_cursor.y;
            if (!g_State.dragging_panel && (dx * dx + dy * dy >= 16.0f)) {
                g_State.dragging_panel = true;
            }
            if (g_State.dragging_panel) {
                g_State.drag_panel->set_panel_pos(
                    ktui::Vec2{g_State.drag_start_pos.x + dx, g_State.drag_start_pos.y + dy});
            }
            return 0;
        } else if (msg == WM_LBUTTONUP && (g_State.drag_pending || g_State.dragging_panel)) {
            if (GetCapture() == hwnd) {
                ReleaseCapture();
            }
            const bool was_dragging = g_State.dragging_panel;
            g_State.drag_pending = false;
            g_State.dragging_panel = false;
            if (!was_dragging) {
                g_State.overlay.handle_wndproc(hwnd, WM_LBUTTONDOWN, g_State.drag_down_wp, g_State.drag_down_lp);
                g_State.overlay.handle_wndproc(hwnd, WM_LBUTTONUP, wp, lp);
            }
            return 0;
        }
    }

    if (g_State.overlay_visible && g_State.overlay.handle_wndproc(hwnd, msg, wp, lp)) {
        return 0;
    }
    return CallWindowProcW(g_State.orig_wndproc, hwnd, msg, wp, lp);
}

void build_overlay_ui() {
    const bool test_autolock = (GetEnvironmentVariableW(L"KT_OVERLAY_TEST_AUTOLOCK", nullptr, 0) > 0);
    const bool init_aim = true;
    const bool init_esp = true;
    const bool init_inf = test_autolock ? true : true;

    g_State.aimbot_enabled.store(init_aim);
    g_State.esp_enabled.store(init_esp);
    g_State.infinite_ammo.store(init_inf);
    g_State.ui_aimbot_enabled.set(init_aim);
    g_State.ui_esp_enabled.set(init_esp);
    g_State.ui_infinite_ammo.set(init_inf);

    g_State.ui_esp_enabled.subscribe([](bool v) {
        g_State.esp_enabled.store(v, std::memory_order_relaxed);
    });
    g_State.ui_aimbot_enabled.subscribe([](bool v) {
        g_State.aimbot_enabled.store(v, std::memory_order_relaxed);
    });
    g_State.ui_infinite_ammo.subscribe([](bool v) {
        g_State.infinite_ammo.store(v, std::memory_order_relaxed);
    });

    auto esp_widget = std::make_shared<EntityEspWidget>(
        g_State.world, g_State.ui_esp_enabled, g_State.ui_aimbot_enabled, &g_State.esp_canvas);

    auto floating_card = ktui::Box {
        .width = 216.0f,
        .background_color = ktui::Color{0.07f, 0.09f, 0.13f, 0.68f},
        .border_color = ktui::Color{1.0f, 1.0f, 1.0f, 0.16f},
        .border_width = 1.0f,
        .corner_radius = 6.0f,
        .padding = ktui::EdgeInsets(0.0f),
        .child = ktui::Expander {
            .header = "⠿ KT Overlay · 拖拽/INSERT",
            .subtitle = "",
            .is_expanded = true,
            .compact = true,
            .content_padding = ktui::EdgeInsets(6.0f, 8.0f),
            .child = ktui::VStack {
                .align_items = ktui::AlignItems::Stretch,
                .spacing = 4.0f,
                .children = {
                    ktui::Text {
                        .font_size = 11.0f,
                        .color = ktui::Color{0.68f, 0.88f, 1.0f, 1.0f}
                    }.bind(&ktui::RenderText::set_text, g_State.ui_status_text),
                    ktui::ToggleSwitch {
                        .label = "自动瞄准 (Aimbot)",
                        .track_width = 30.0f,
                        .track_height = 16.0f,
                        .font_size = 11.5f,
                        .gap = 6.0f
                    }.bind_two_way(g_State.ui_aimbot_enabled),
                    ktui::ToggleSwitch {
                        .label = "方框绘制 (ESP)",
                        .track_width = 30.0f,
                        .track_height = 16.0f,
                        .font_size = 11.5f,
                        .gap = 6.0f
                    }.bind_two_way(g_State.ui_esp_enabled),
                    ktui::ToggleSwitch {
                        .label = "无限子弹 (∞ Ammo)",
                        .track_width = 30.0f,
                        .track_height = 16.0f,
                        .font_size = 11.5f,
                        .gap = 6.0f
                    }.bind_two_way(g_State.ui_infinite_ammo)
                }
            }
        }.bind_two_way(g_State.ui_expander_open)
    };

    auto draggable_window = std::make_shared<DraggablePanelWidget>(
        std::move(floating_card), &g_State.drag_panel);

    g_State.overlay.set_content(ktui::ZStack {
        .children = {
            esp_widget,
            draggable_window
        }
    });

    if (g_State.esp_canvas) {
        g_State.esp_canvas->set_dpi_scale(g_State.overlay.dpi_scale());
    }
}

void update_overlay_frame_state() {
    if (g_State.esp_canvas) {
        g_State.esp_canvas->set_dpi_scale(g_State.overlay.dpi_scale());
        g_State.esp_canvas->set_cursor_ref(
            g_State.last_cursor_px.load(std::memory_order_relaxed),
            g_State.last_cursor_py.load(std::memory_order_relaxed));
        if (g_State.esp_enabled.load(std::memory_order_relaxed) ||
            g_State.aimbot_enabled.load(std::memory_order_relaxed)) {
            g_State.esp_canvas->trigger_repaint();
        }
    }
    if (g_State.world && (g_State.world->frame_counter % 8u) == 0u) {
        char buf[96]{};
        std::snprintf(buf, sizeof(buf),
                      "DX%d · 弹药:%d · 命中:%u/%u",
                      static_cast<int>(g_State.detected_api),
                      g_State.world->ammo,
                      g_State.world->shots_hit,
                      g_State.world->shots_fired);
        g_State.ui_status_text.set(buf);
    }
}

void install_wndproc_subclass(HWND hwnd) {
    if (!hwnd || g_State.orig_wndproc) return;
    g_State.game_hwnd = hwnd;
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

HRESULT handle_dxgi_present(
    kt_ext::VTableHook& hook, IDXGISwapChain* sc, UINT sync_interval, UINT flags) {
    if (!g_State.shutting_down.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> lock(g_State.render_mutex);
        DXGI_SWAP_CHAIN_DESC sd{};
        if (SUCCEEDED(sc->GetDesc(&sd))) {
            ComPtr<ID3D12Device> d12dev;
            ComPtr<ID3D11Device> d11dev;
            if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d12dev))) && d12dev) {
                g_State.detected_api = ktui::DxOverlayApi::D3D12;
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
                            build_overlay_ui();
                            g_State.overlay_initialized = true;
                        }
                    }
                    if (g_State.overlay_initialized && g_State.overlay_visible &&
                        ensure_d3d12_rtvs(sc, d12dev.Get())) {
                        ComPtr<IDXGISwapChain3> sc3;
                        if (SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc3)))) {
                            const UINT idx = sc3->GetCurrentBackBufferIndex();
                            if (idx < g_State.d3d12_backbuffers.size()) {
                                D3D12_CPU_DESCRIPTOR_HANDLE rtv =
                                    g_State.d3d12_rtv_heap->GetCPUDescriptorHandleForHeapStart();
                                rtv.ptr += static_cast<SIZE_T>(idx) * g_State.d3d12_rtv_stride;
                                update_overlay_frame_state();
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
                g_State.detected_api = ktui::DxOverlayApi::D3D11;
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
                        build_overlay_ui();
                        g_State.overlay_initialized = true;
                    }
                }
                if (g_State.overlay_initialized && g_State.overlay_visible) {
                    ComPtr<ID3D11Texture2D> bb;
                    if (SUCCEEDED(sc->GetBuffer(0, IID_PPV_ARGS(&bb)))) {
                        update_overlay_frame_state();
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
    if (!g_State.d3d9_entry_logged) {
        g_State.d3d9_entry_logged = true;
        void** vt = dev ? *reinterpret_cast<void***>(dev) : nullptr;
        std::fprintf(stderr, "[KerneTileOverlay] D3D9 hook entered: dev=%p vtable=%p wrap=%d\n",
                     static_cast<void*>(dev), static_cast<void*>(vt), wrap_begin_end ? 1 : 0);
    }
    g_State.detected_api = ktui::DxOverlayApi::D3D9;
    if (!g_State.overlay_initialized) {
        D3DDEVICE_CREATION_PARAMETERS cp{};
        ComPtr<IDirect3DSurface9> bb;
        D3DSURFACE_DESC sdesc{};
        const HRESULT hr_cp = dev->GetCreationParameters(&cp);
        const HRESULT hr_bb = dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
        const HRESULT hr_sd = (SUCCEEDED(hr_bb) && bb) ? bb->GetDesc(&sdesc) : E_FAIL;
        if (SUCCEEDED(hr_cp) && SUCCEEDED(hr_bb) && SUCCEEDED(hr_sd)) {
            HWND target_hwnd = cp.hFocusWindow;
            if (!target_hwnd && g_State.world) {
                target_hwnd = static_cast<HWND>(g_State.world->game_hwnd);
            }
            install_wndproc_subclass(target_hwnd);
            ktui::DxOverlayInitDesc init{};
            init.hwnd = target_hwnd;
            init.api = ktui::DxOverlayApi::D3D9;
            init.width = sdesc.Width;
            init.height = sdesc.Height;
            init.transparent_background = true;
            init.d3d9.device = dev;
            if (g_State.overlay.init(init)) {
                build_overlay_ui();
                g_State.overlay_initialized = true;
                std::fprintf(stderr, "[KerneTileOverlay] D3D9 overlay initialized (%ux%u, hwnd=%p)\n",
                             sdesc.Width, sdesc.Height, static_cast<void*>(target_hwnd));
            } else {
                std::fprintf(stderr, "[KerneTileOverlay] D3D9 overlay.init() failed (%ux%u, hwnd=%p)\n",
                             sdesc.Width, sdesc.Height, static_cast<void*>(target_hwnd));
            }
        } else {
            std::fprintf(stderr, "[KerneTileOverlay] D3D9 device query failed: cp=0x%08lX bb=0x%08lX sd=0x%08lX\n",
                         static_cast<unsigned long>(hr_cp),
                         static_cast<unsigned long>(hr_bb),
                         static_cast<unsigned long>(hr_sd));
        }
    }
    if (g_State.overlay_initialized && g_State.overlay_visible) {
        update_overlay_frame_state();
        bool rendered = false;
        if (wrap_begin_end) {
            if (SUCCEEDED(dev->BeginScene())) {
                rendered = g_State.overlay.render_d3d9({true});
                auto orig_end = g_State.d3d9_endscene_hook.original<D3D9EndSceneFn>();
                if (orig_end) orig_end(dev);
                else dev->EndScene();
            }
        } else {
            rendered = g_State.overlay.render_d3d9({true});
        }
        if (!g_State.d3d9_render_logged) {
            g_State.d3d9_render_logged = true;
            std::fprintf(stderr, "[KerneTileOverlay] D3D9 first render_d3d9=%d\n", rendered ? 1 : 0);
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
        // 若游戏主设备使用的是未预命中 EndScene 的另一张 VTable，直接兜底从 Present 补挂并绘制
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
                if (cand_vt == sample_vt) continue; // 跳过临时设备自身所在堆块
                if (install_d3d9_vtable_ptr(cand_vt)) {
                    ++hits;
                    std::fprintf(stderr, "[KerneTileOverlay] D3D9 hooked live vtable=%p (hits=%zu)\n",
                                 static_cast<void*>(cand_vt), hits);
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
    auto try_create_and_hook = [&](const char* tag, IDirect3D9* d3d9, D3DFORMAT fmt, DWORD vp_flags) {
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
        std::fprintf(stderr, "[KerneTileOverlay] D3D9 probe [%s]: hr=0x%08lX dev=%p vtable=%p EndScene=%p\n",
                     tag, static_cast<unsigned long>(hr), static_cast<void*>(dev.Get()),
                     static_cast<void*>(vt), vt ? vt[42] : nullptr);
        if (SUCCEEDED(hr) && dev && vt) {
            // 先在 dummy_dev 仍存活时扫描并 Hook 进程内其他活跃 D3D9 设备实例的堆上 VTable
            const size_t live_hits = hook_matching_live_d3d9_vtables(vt);
            if (live_hits > 0) {
                hooked_any = true;
            } else if (install_d3d9_vtable_ptr(vt)) {
                // 若当前驱动使用全局共享 .rdata VTable，则回退直接 Hook 该样本 VTable
                hooked_any = true;
            }
        }
    };

    ComPtr<IDirect3D9> d3d9;
    d3d9.Attach(Direct3DCreate9(D3D_SDK_VERSION));
    if (d3d9) {
        try_create_and_hook("HAL_HW_X8R8G8B8", d3d9.Get(), D3DFMT_X8R8G8B8, D3DCREATE_HARDWARE_VERTEXPROCESSING);
        try_create_and_hook("HAL_HW_UNKNOWN",  d3d9.Get(), D3DFMT_UNKNOWN,  D3DCREATE_HARDWARE_VERTEXPROCESSING);
        try_create_and_hook("HAL_SW_X8R8G8B8", d3d9.Get(), D3DFMT_X8R8G8B8, D3DCREATE_SOFTWARE_VERTEXPROCESSING);
        try_create_and_hook("HAL_SW_UNKNOWN",  d3d9.Get(), D3DFMT_UNKNOWN,  D3DCREATE_SOFTWARE_VERTEXPROCESSING);
    }

    // 同步尝试 D3D9On12（覆盖 Windows 11 D3D9On12 与无头 WARP 会话）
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
                try_create_and_hook("9ON12_HW", d3d9_12.Get(), D3DFMT_X8R8G8B8, D3DCREATE_HARDWARE_VERTEXPROCESSING);
                try_create_and_hook("9ON12_SW", d3d9_12.Get(), D3DFMT_UNKNOWN,  D3DCREATE_SOFTWARE_VERTEXPROCESSING);
            }
        }
    }

    DestroyWindow(dummy);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return hooked_any;
}

DWORD WINAPI overlay_bootstrap_thread(LPVOID) {
    if (GetEnvironmentVariableW(L"KT_OVERLAY_TEST_AUTOLOCK", nullptr, 0) > 0) {
        // 自动化验证模式下必须等对应 DX 渲染 Hook 实际触发 build_overlay_ui() 才解锁，确保真实测试到 DX9/DX11/DX12 渲染链路
        g_State.aimbot_enabled.store(false, std::memory_order_relaxed);
        g_State.infinite_ammo.store(false, std::memory_order_relaxed);
    }

    HMODULE exe_mod = GetModuleHandleW(nullptr);
    // 1. 特征码扫描定位目标射击游戏世界结构
    for (int attempt = 0; attempt < 150 && !g_State.shutting_down.load(); ++attempt) {
        uint8_t* found = kt_ext::scan_module_sections(exe_mod, kt_ext::kWorldPattern, true, [](uint8_t* addr) {
            auto* w = reinterpret_cast<const kt_ext::GameWorld*>(addr);
            return w->version == 2 && w->logic != nullptr && w->target_count <= 24u;
        });
        if (found) {
            g_State.world = reinterpret_cast<kt_ext::GameWorld*>(found);
            break;
        }
        Sleep(30);
    }

    if (g_State.world && g_State.world->logic) {
        const bool t_ok = g_State.logic_tick_hook.install(g_State.world->logic, 0, reinterpret_cast<void*>(Hooked_GameTick));
        const bool f_ok = g_State.logic_fire_hook.install(g_State.world->logic, 1, reinterpret_cast<void*>(Hooked_FireShot));
        std::fprintf(stderr, "[KerneTileOverlay] World=%p TickHook=%d FireHook=%d\n",
                     static_cast<void*>(g_State.world), t_ok ? 1 : 0, f_ok ? 1 : 0);
    } else {
        std::fprintf(stderr, "[KerneTileOverlay] Failed to scan GameWorld signature!\n");
    }

    // 2. 安装 DX12 / DX11 / DX9 VTable Hook
    bool dx12_tried = false;
    bool dx11_tried = false;
    bool dx9_tried = false;
    for (int attempt = 0; attempt < 150 && !g_State.shutting_down.load(); ++attempt) {
        const bool has_dx12 = (GetModuleHandleW(L"d3d12.dll") != nullptr && GetModuleHandleW(L"dxgi.dll") != nullptr);
        const bool has_dx11 = (GetModuleHandleW(L"d3d11.dll") != nullptr && GetModuleHandleW(L"dxgi.dll") != nullptr);
        const bool has_dx9  = (GetModuleHandleW(L"d3d9.dll") != nullptr);

        if (!dx12_tried && has_dx12) {
            dx12_tried = install_dx12_hooks();
        }
        if (!dx11_tried && has_dx11) {
            dx11_tried = install_dx11_hooks();
        }
        if (!dx9_tried && has_dx9) {
            dx9_tried = install_dx9_hooks();
        }
        if ((!has_dx12 || dx12_tried) && (!has_dx11 || dx11_tried) && (!has_dx9 || dx9_tried)) {
            break;
        }
        Sleep(30);
    }
    std::fprintf(stderr, "[KerneTileOverlay] GfxHooks: DX12=%d DX11=%d DX9=%d\n",
                 dx12_tried ? 1 : 0, dx11_tried ? 1 : 0, dx9_tried ? 1 : 0);
    return 0;
}

void uninstall_all_hooks_and_wndproc() {
    if (g_State.game_hwnd && g_State.orig_wndproc) {
        SetWindowLongPtrW(g_State.game_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_State.orig_wndproc));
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
    g_State.logic_fire_hook.uninstall();
    g_State.logic_tick_hook.uninstall();
}

void shutdown_overlay_runtime(bool under_loader_lock) {
    if (g_State.cleanup_done.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    g_State.shutting_down.store(true, std::memory_order_release);

    if (!under_loader_lock && g_State.init_thread) {
        WaitForSingleObject(g_State.init_thread, 2000);
        CloseHandle(g_State.init_thread);
        g_State.init_thread = nullptr;
    }

    std::lock_guard<std::mutex> lock(g_State.render_mutex);
    uninstall_all_hooks_and_wndproc();

    if (g_State.world) {
        g_State.world->infinite_ammo = 0;
        g_State.world->aimbot_locked = 0;
        g_State.world->locked_index = -1;
    }

    if (!under_loader_lock) {
        g_State.d3d12_backbuffers.clear();
        g_State.d3d12_rtv_heap.Reset();
        g_State.drag_panel.reset();
        g_State.esp_canvas.reset();
        g_State.overlay.shutdown();
        g_State.overlay_initialized = false;
    }
}

} // namespace

extern "C" __declspec(dllexport) void __stdcall KerneTileOverlay_PrepareUnload() {
    shutdown_overlay_runtime(false);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID lpvReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_State.self_module = hModule;
        g_State.init_thread = CreateThread(nullptr, 0, overlay_bootstrap_thread, nullptr, 0, nullptr);
    } else if (reason == DLL_PROCESS_DETACH) {
        if (!g_State.cleanup_done.load(std::memory_order_acquire)) {
            if (g_State.init_thread && lpvReserved == nullptr) {
                CloseHandle(g_State.init_thread);
                g_State.init_thread = nullptr;
            }
            shutdown_overlay_runtime(true);
        }
    }
    return TRUE;
}
