#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <ktui/app/dx_overlay_host.hpp>
#include <cstdint>
#include <functional>

namespace kt::overlay {

enum class GraphicsApi : uint8_t {
    Unknown = 0,
    D3D9    = 9,
    D3D11   = 11,
    D3D12   = 12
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

    /// 渲染线程首次就绪时调用一次（用于 host.set_content(...) 构建 UI 树）
    std::function<void(ktui::DxOverlayHost& host, GraphicsApi api)> on_init;
    /// 每帧渲染前调用（用于更新绑定状态、触发局部重绘等）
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

/// 查询/控制当前叠层显隐状态
[[nodiscard]] bool is_visible() noexcept;
void set_visible(bool visible) noexcept;

/// 获取当前已命中的图形 API 与目标窗口句柄
[[nodiscard]] GraphicsApi detected_api() noexcept;
[[nodiscard]] HWND target_hwnd() noexcept;

} // namespace kt::overlay
