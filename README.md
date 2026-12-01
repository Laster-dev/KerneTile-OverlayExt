# KerneTile-OverlayExt

**像 Dear ImGui 一样开箱即用的 Windows 外部 DirectX（DX9 / DX9on12 / DX11 / DX12）叠层 UI 扩展库。**

提供封装好的 `KerneTile::overlay_ext` 静态库：自动探测游戏/应用图形后端、安装 SwapChain/Device VTable Hook、接管 `WndProc` 输入与热键显隐，并直接驱动 `ktui::DxOverlayHost` 渲染。

---

## 30 秒上手（像 ImGui 一样接入）

```cpp
#include <kt_overlay/overlay.hpp>
#include <ktui/widgets/widgets.hpp>

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID lpvReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        kt::overlay::Config cfg;
        cfg.toggle_key = VK_INSERT;
        cfg.on_init = [](ktui::DxOverlayHost& host, kt::overlay::GraphicsApi api) {
            host.set_content(ktui::Box {
                .padding = ktui::EdgeInsets(16.0f),
                .child = ktui::Text { .text = "Hello KerneTile Overlay!", .font_size = 16.0f }
            });
        };
        kt::overlay::start(hModule, cfg);
    } else if (reason == DLL_PROCESS_DETACH && lpvReserved == nullptr) {
        kt::overlay::stop();
    }
    return TRUE;
}
```

完整可运行模板见 [examples/minimal_overlay/main.cpp](examples/minimal_overlay/main.cpp)。

---

## 目录说明

```text
KerneTile-OverlayExt/
├── include/kt_overlay/
│   ├── overlay.hpp        # 开箱即用总入口 (Config / start / stop / is_visible)
│   ├── vtable_hook.hpp    # 轻量级 VTable Hook 工具
│   └── pattern_scan.hpp   # 模块节区特征码扫描工具
├── src/
│   └── overlay.cpp        # DX9 / DX9on12 / DX11 / DX12 Hook + WndProc + DxOverlayHost 运行时
├── examples/
│   ├── minimal_overlay/   # 极简开箱示例 DLL (~45 行)
│   └── target_arena/      # 靶场训练游戏 + 完整 ESP/自瞄示例 DLL
├── tests/
│   └── test_e2e_injection.cpp  # 自动化端到端注入验证
└── CMakeLists.txt         # 导出 KerneTile::overlay_ext (自动 FetchContent 拉取 KerneTile)
```

---

## 在你的 CMake 项目中使用

```cmake
include(FetchContent)
FetchContent_Declare(
    kt_overlay_ext
    GIT_REPOSITORY https://github.com/Laster-dev/KerneTile-OverlayExt.git
    GIT_TAG        main
)
set(KT_OVERLAY_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(KT_OVERLAY_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(kt_overlay_ext)

add_library(MyOverlay SHARED my_overlay.cpp)
target_link_libraries(MyOverlay PRIVATE KerneTile::overlay_ext)
```

## 本地构建示例与测试

```powershell
cmake -S . -B build
cmake --build build --config Release -j 8
```

> 本地联调时可追加 `-DKERNETILE_DIR=d:/KerneTile -DKERNETILE_CORE_LOCAL_DIR=d:/KerneTile-Core` 跳过网络拉取。
