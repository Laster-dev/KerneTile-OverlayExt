#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <ktui/app/dx_overlay_host.hpp>
#include <ktui/widgets/widget.hpp>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace kt::overlay {

enum class GraphicsApi : uint8_t {
    Unknown = 0,
    D3D9    = 9,
    D3D11   = 11,
    D3D12   = 12
};

/// 即时模式 2D 绘制列表（对标 ImGui::GetBackgroundDrawList()，可在 on_frame 中每帧调用）
class DrawList {
public:
    struct Command {
        enum class Kind : uint8_t { Rect, RectFilled, Circle, Line, Text };
        Kind kind{Kind::Rect};
        float x0{0.0f}, y0{0.0f}, x1{0.0f}, y1{0.0f};
        float param0{0.0f}; // rounding / radius / font_size
        float thickness{1.5f};
        ktui::Color color{};
        std::string text;
    };

    void clear() noexcept { m_commands.clear(); }

    void add_rect(float x, float y, float w, float h, ktui::Color color,
                  float rounding = 0.0f, float thickness = 1.5f) {
        m_commands.push_back({Command::Kind::Rect, x, y, w, h, rounding, thickness, color, {}});
    }

    void add_rect_filled(float x, float y, float w, float h, ktui::Color color,
                         float rounding = 0.0f) {
        m_commands.push_back({Command::Kind::RectFilled, x, y, w, h, rounding, 0.0f, color, {}});
    }

    void add_circle(float cx, float cy, float radius, ktui::Color color,
                    float thickness = 1.2f) {
        m_commands.push_back({Command::Kind::Circle, cx, cy, radius, 0.0f, 0.0f, thickness, color, {}});
    }

    void add_line(float x0, float y0, float x1, float y1, ktui::Color color,
                  float thickness = 1.5f) {
        m_commands.push_back({Command::Kind::Line, x0, y0, x1, y1, 0.0f, thickness, color, {}});
    }

    void add_text(float x, float y, std::string text,
                  ktui::Color color = ktui::Color::white(), float font_size = 12.0f) {
        m_commands.push_back({Command::Kind::Text, x, y, 0.0f, 0.0f, font_size, 0.0f, color, std::move(text)});
    }

    [[nodiscard]] const std::vector<Command>& commands() const noexcept { return m_commands; }

private:
    std::vector<Command> m_commands;
};

struct Config {
    /// 热键切换叠层显隐（默认 Insert，设为 0 禁用热键）
    UINT toggle_key = VK_INSERT;
    /// 启动时是否默认显示叠层
    bool initially_visible = true;
    /// 按需启用要探测并 Hook 的图形后端
    bool enable_d3d9  = true;
    bool enable_d3d11 = true;
    bool enable_d3d12 = true;

    /// 渲染线程首次就绪时调用一次（推荐调用 kt::overlay::set_ui(...) 构建 UI 树）
    std::function<void(ktui::DxOverlayHost& host, GraphicsApi api)> on_init;
    /// 每帧渲染前调用（可调用 background_draw_list() 绘制即时 2D 图形或更新绑定属性）
    std::function<void(ktui::DxOverlayHost& host, GraphicsApi api)> on_frame;
    /// 可选：在叠层处理 WndProc 之前拦截窗口消息；返回 true 表示已消费不再传递给游戏
    std::function<bool(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)> on_wndproc;
    /// 可选：stop() 卸载时的清理回调
    std::function<void()> on_shutdown;
};

/// 在 DllMain (DLL_PROCESS_ATTACH) 中调用：后台自动探测 DX9/DX11/DX12、安装 Hook 并接管 WndProc
bool start(HMODULE module, const Config& config);

/// 在 DllMain (DLL_PROCESS_DETACH) 或退出前调用：卸载所有 Hook、恢复 WndProc 并释放资源
void stop();

/// 设置声明式 UI 内容，并自动将 background_draw_list() 挂载在底层（鼠标全穿透）
void set_ui(ktui::WidgetPtr ui);

/// 获取每帧自动清空的背景即时 2D 绘制列表（仅限 on_frame 回调中调用）
[[nodiscard]] DrawList& background_draw_list() noexcept;

/// 查询/控制当前叠层显隐状态
[[nodiscard]] bool is_visible() noexcept;
void set_visible(bool visible) noexcept;

/// 获取当前已命中的图形 API 与目标窗口句柄
[[nodiscard]] GraphicsApi detected_api() noexcept;
[[nodiscard]] HWND target_hwnd() noexcept;

} // namespace kt::overlay
