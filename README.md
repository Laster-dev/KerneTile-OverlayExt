# KerneTile-OverlayExt

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

`KerneTile-OverlayExt` 是一个基于 [KerneTile / KTUI](https://github.com/Laster-dev/KerneTile) 的独立外置拓展验证工程，用于完整演示与端到端测试 **自写射击训练靶子游戏 + 启动选 DX9/DX11/DX12 + 内置 DLL 选择加载器 + 内存特征码扫描 + VTable Hook + 可拖拽自由浮动叠加窗口**。

> 本仓库完全独立于 `KerneTile` 主仓库之外，仅通过 CMake `KERNETILE_DIR` 引入底层 `ktui_pal` 与 `kernetile_engine` 库。

## 核心特性

1. **自写射击训练场 (`TargetArenaGame.exe`)**
   - 启动时先弹窗选择渲染后端（**DirectX 11 / DirectX 12 / DirectX 9**），支持 CLI `--dx11` / `--dx12` / `--dx9` / `--headless` / `--dll <path>`。
   - 12 个随机乱飞且击落后自动重生的彩色靶标，带默认 12 发分格弹匣与 `1.1s` 换弹冷却（左键/`Space` 开火，`R` 键换弹）。
   - **内置 DLL 加载器（无需外部注入器）**：顶部 `DLL 加载` 菜单与快捷键 `F9`（`GetOpenFileNameW` 选文件）、`F8`（一键加载同目录 `KerneTileOverlay.dll`）、`F10`（安全卸载并还原状态），并支持直接将 `.dll` 文件**拖入游戏窗口**加载。

2. **可动态加载的功能与绘制 DLL (`KerneTileOverlay.dll`)**
   - **纯内存特征码扫描**：通过 PE 可写节通配符特征码 `KT_GAME_WRLD_02` 定位 `kt_ext::GameWorld`（无导出表依赖）。
   - **逻辑与图形 VTable Hook**：
     - Hook `IGameLogic::Tick`（Slot 0）与 `IGameLogic::FireShot`（Slot 1）；
     - Hook DX11 / DX12（`IDXGISwapChain::Present` / `ResizeBuffers`、`ID3D12CommandQueue::ExecuteCommandLists`）与 DX9（含活跃设备堆 VTable 扫描 + `EndScene` / `Reset` / `Present`）；
     - 子类化 `WndProc`，`INSERT` 键显隐叠加层。
   - **演示功能**：
     - **自动瞄准 (Aimbot)**：锁定最近飞行靶标并在开火时校准落点，同时绘制 FOV 圆环与锁定连线；
     - **方框绘制 (ESP)**：DPI 精确换算的 2D 靶标边框与锁定准星标记；
     - **无限子弹 (`∞ Ammo`)**：锁定 `ammo = 999` 并跳过换弹等待；
     - **可自由拖拽超薄浮动窗口 (`DraggablePanelRenderBox`)**：按住标题栏可在视口内任意拖动位置（轻点标题栏或右侧箭头仍可折叠/展开 `Expander`），面板外空白透明区点击完全穿透给游戏开火。

## 目录结构

- `shared/game_contract.hpp` — 游戏与功能 DLL 之间的内存契约与特征码定义
- `target_game/main.cpp` — 射击训练靶子游戏、DX 版本启动弹窗与内置 DLL 选择加载器
- `overlay_dll/pattern_scan.hpp` — PE 内存通配符特征码扫描器
- `overlay_dll/vtable_hook.hpp` — VTable Slot Hook 封装
- `overlay_dll/dll_main.cpp` — 可加载绘制与功能 Hook DLL（含自由拖拽浮动窗）
- `tests/test_e2e_injection.cpp` — 端到端自动化验证程序（覆盖加载、自瞄命中、无限子弹、窗口自由拖拽后点击命中/穿透与安全卸载）

## 构建方法（Windows + Ninja + clang-cl）

需要预先克隆 `KerneTile` 主仓库（默认路径 `D:/KerneTile`，可通过 `-DKERNETILE_DIR=...` 指定）。在 VS Developer Command Prompt 中运行：

```bat
cmake -B build-clang -G Ninja ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_C_COMPILER=clang-cl.exe ^
  -DCMAKE_CXX_COMPILER=clang-cl.exe ^
  -DKERNETILE_DIR=D:/KerneTile
cmake --build build-clang -j 8
```

## 快速运行

直接运行游戏即可（先弹窗选择 DX 版本，进入后按 `F9` 自选 DLL 或 `F8` 加载 `KerneTileOverlay.dll`）：

```bat
.\build-clang\TargetArenaGame.exe
```

运行自动化端到端测试：

```bat
.\build-clang\TestE2EInjection.exe
```

## 开源协议

基于 [MIT License](LICENSE) 开源。
