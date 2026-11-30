# KerneTile-OverlayExt

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

`KerneTile-OverlayExt` 是一个基于 [KerneTile / KTUI](https://github.com/Laster-dev/KerneTile) 的独立扩展验证工程，**专门用于验证与演示游戏外挂 / 内置叠加层（In-Game Overlay）方向的绘制、交互穿透、特征码定位与图形/逻辑 Hook 技术**。

工程内部包含一个完整自研的、无外部依赖的验证闭环：**自写射击训练靶场游戏（支持启动弹窗选择 DX9 / DX11 / DX12）+ 游戏内置 DLL 加载器 + 内存通配符特征码扫描 + VTable Hook + 2D ESP 绘制 + 自瞄/无限子弹演示 + 可自由拖拽的超薄浮动控制面板**。

> **说明**：
> - 本仓库完全独立于 `KerneTile` 主仓库之外，仅通过 CMake `KERNETILE_DIR` 引入底层 `ktui_pal` 与 `kernetile_engine` 库。
> - 所有特征码扫描与 Hook 测试均仅针对本仓库自带的 `TargetArenaGame.exe` 靶场进程，用于渲染引擎在外部 DirectX 上下文注入场景下的工程验证与技术交流。

---

## 这个项目用来做什么？（外挂方向绘制验证）

在传统的游戏安全攻防、内嵌调试器或游戏辅助工具开发中，最核心的图形需求是在**不拥有游戏源码、不重启渲染窗口**的前提下，通过 DLL 注入或加载进入游戏进程：

1. **绕过独立窗口痛点（真·进程内叠画）**：直接劫持游戏的 `Present` / `EndScene` 与 `WndProc`，将透视方框（ESP）、FOV 圆环、自瞄锁定线以及可交互参数菜单直接合成到游戏自身的 BackBuffer 上（兼容全屏/无边框/高 DPI，不依赖容易失效或闪烁的 `WS_EX_TOPMOST` 透明外框窗）。
2. **验证 KerneTile 作为 ImGui 替代方案的可行性**：传统游戏叠加层几乎清一色采用 **Dear ImGui**。本仓库完整验证了以 **KerneTile 声明式保留模式引擎（`ktui::DxOverlayHost`）** 驱动游戏内悬浮窗与 2D ESP 的实际表现、Hook 稳定性、鼠标拦截与空白区域点击穿透效果，以及安全卸载（Uninject）时清理线程和恢复 Hook 现场的完整生命周期。

---

## 核心特性

1. **自写射击训练靶场 (`TargetArenaGame.exe`)**
   - **启动后端弹窗**：交互启动时弹窗选择 **DirectX 11 / DirectX 12 / DirectX 9** 渲染后端（亦支持 CLI `--dx11` / `--dx12` / `--dx9` / `--headless` / `--dll <path>`）。
   - **靶场玩法逻辑**：12 个随机乱飞且击落后自动重生的彩色靶标，带默认 12 发分格弹匣与 `1.1s` 换弹冷却（左键 / `Space` 开火，`R` 键换弹）。
   - **内置 DLL 加载器（无需外部注入器）**：支持顶部 `DLL 加载` 菜单与快捷键 `F9`（弹出文件选择器自选 DLL）、`F8`（一键加载同目录 `KerneTileOverlay.dll`）、`F10`（安全卸载并还原状态），并支持将 `.dll` 文件**直接拖入游戏窗口**加载。

2. **可动态加载的功能与绘制 DLL (`KerneTileOverlay.dll`)**
   - **纯内存特征码扫描**：通过 PE 可写节通配符特征码 `KT_GAME_WRLD_02` 定位游戏核心数据结构 `kt_ext::GameWorld`（无导出符号依赖）。
   - **逻辑与图形 VTable Hook**：
     - 逻辑层：Hook `IGameLogic::Tick`（Slot 0）与 `IGameLogic::FireShot`（Slot 1）；
     - 图形层：Hook DX11 / DX12（`IDXGISwapChain::Present` / `ResizeBuffers`、`ID3D12CommandQueue::ExecuteCommandLists`）与 DX9（含活跃设备堆 VTable 扫描 + `EndScene` / `Reset` / `Present`）；
     - 输入层：子类化游戏 `WndProc`，按 `INSERT` 键显隐叠加层，并在卸载时安全摘除 Hook。
   - **演示辅助功能与 UI**：
     - **自动瞄准 (Aimbot)**：自动锁定距离准星最近的飞行靶标，开火时将落点校准至目标中心，并绘制视野 FOV 圆环与锁定射线；
     - **2D 方框绘制 (ESP)**：基于 DPI 准确换算靶标包围盒坐标与锁定准星标记；
     - **无限子弹 (`∞ Ammo`)**：将弹药锁定为 `999` 并消除换弹等待；
     - **可自由拖拽超薄悬浮控制面板 (`DraggablePanelRenderBox`)**：紧凑型半透明 `Expander`（支持点击标题栏展开/折叠，按住拖拽超过 `4px` 即可在视口内任意移动位置），除控制卡片本身外的所有透明区均**自动点击穿透**给游戏画面。

---

## 与 Dear ImGui 的对比：原理差异与优劣势分析

在外挂 / 游戏内嵌叠加层（Overlay）开发领域，**Dear ImGui** 是事实上的行业标准。`KerneTile & KTUI` 通过 `ktui::DxOverlayHost` 切入同一个宿主 Hook 入口，但在底层渲染模型和工程权衡上有本质区别。

### 1. 原理异同

- **相同的 Hook 与输入接管方式**：两者均通过挂钩 `Present` / `EndScene` / `ResizeBuffers` / `Reset` 注入渲染指令，并子类化 `WndProc` 判断鼠标是否悬停/捕获在面板内，从而决定消息由 UI 消费还是穿透给游戏。
- **核心渲染模型完全不同**：
  - **Dear ImGui（即时模式 IMGUI + 顶点批处理）**：每帧由业务逻辑顺序执行一次构建代码，输出裸顶点/索引缓冲（`ImDrawData`），再以经典光栅管线（Vertex/Pixel Shader + Font Atlas + Scissor）直接向 BackBuffer 执行 `DrawIndexed`。
  - **KerneTile & KTUI（保留模式声明式 UI 树 + 16×16 瓦片增量计算/光栅化）**：维护持久化的控件树与布局状态，通过 `Property` 双向绑定与脏瓦片追踪（`DirtyTileTracker`）仅重算发生变化的 16×16 屏幕瓦片；在 DX11/DX12 下使用 GPU Compute Shader 渲染并合成缓存纹理，在无 Compute Shader 的 DX9 下自动降级为同源 **CPU SIMD 脏瓦片光栅器 (`render_to_rgba8`) + 动态纹理 `DrawPrimitiveUP` 混合**。

### 2. 核心维度对比表

| 对比维度 | KerneTile (`DxOverlayHost`) | Dear ImGui |
| :--- | :--- | :--- |
| **UI 编程范式** | 声明式保留模式控件树 + `Property` 数据绑定 | 即时模式过程式调用（每帧重建） |
| **默认视觉品质** | 现代 Fluent 2 / WinUI 3 质感（解析 SDF 圆角/描边、亚像素字体抗锯齿、半透明层叠） | 传统直角工程风（圆角/阴影/排版美化需较多手工魔改） |
| **静止/低频界面开销** | **极低**：无脏瓦片时跳过计算与重绘，仅单次全屏纹理混合 | 每帧仍需重走 UI 布局代码、重新生成顶点缓冲并合批 |
| **高频动态 ESP 绘制** | 需借自定义 `RenderBox` 更新图元并触发瓦片重绘；DX9 走 CPU 软光栅 | **`DrawList` 原生强项**：无节点开销，直接吐出海量线段/矩形/文字 |
| **中文字体与图像动图** | 原生动态中文字形图集 + 内置 PNG / JPG / BMP / GIF / SVG 解码 | 默认内置英文字体，加载大型中文字库、图标与图片需自行管理图集与显存 |
| **输入穿透判定** | 框架自动对控件树执行 `hit_test_ui`，空白透明背景天然穿透 | 需依赖 `WantCaptureMouse` 或各窗口包围盒状态判断 |
| **DLL 体积与集成侵入性** | 引擎包含完整布局树、解码器与多端渲染管线，注入 DLL 体积明显更大 | 极小极轻，最小化核心+单后端仅几百 KB，便于极致瘦身 |
| **DX9 兼容性与性能** | DX9 依赖 CPU 瓦片光栅 + 纹理上传；高分辨率高频刷屏 ESP 时开销偏高 | 全图形后端统一走 GPU 固定/可编程顶点管线，DX9 几乎零额外 CPU 负载 |
| **外挂/HUD 生态储备** | 通用桌面现代 UI 框架的扩展尝试，专用辅助图元工具链仍在演进 | 极其成熟，拥有海量现成菜单模板、颜色选择器、按键绑定、骨骼/雷达示例 |

### 3. KerneTile 在叠加层方向的优势

1. **静态菜单极低 CPU/GPU 重建成本**：当参数开关没有变动、面板折叠或静止显示状态栏时，引擎只把缓存的结果纹理混合上屏，不必每帧重新排版并上传所有界面顶点。
2. **开箱即用的现代 UI 视觉与复杂中文排版**：不需要折腾 `ImGuiFreeType`、自定义毛玻璃 Shader 或繁琐的中文字库范围裁剪，直接具备细腻的解析抗锯齿圆角、卡片层次感与清晰中英混排。
3. **响应式布局与自动精准命中穿透**：借助 `ZStack`、`VStack`、`Expander`、`ToggleSwitch` 与 `DraggablePanelRenderBox` 即可组合出自适应窗口，透明区域与全屏 ESP 画布原生穿透给游戏点击开火，无需手动拼坐标算点击区域。
4. **单宿主抽象统一多渲染 API**：游戏只需一套 `ktui::DxOverlayHost` 封装，即可复用同一套声明式 UI 树同时打通 DX9、DX11 和 DX12 三个完全不同的 Hook 入口。

### 4. KerneTile 在叠加层方向的劣势（客观局限）

1. **高频全屏动态 ESP 的“树外直通绘制”效率不如 ImGui `DrawList`**：
   - 像 60/144+ FPS 满屏绘制几十上百个角色的 3D Box、骨骼连线、血条与追踪线时，ImGui 直接向 `BackgroundDrawList` 写入线性和三角形顶点是最直接、开销最低的方式；
   - KerneTile 作为保留模式瓦片引擎，在每帧大面积几何图元频繁变动时会触发大量脏瓦片重算。**尤其是 DX9 后端没有 Compute Shader，只能通过 CPU 瓦片光栅化再整块上传纹理**，在老版本 DX9 游戏叠加高刷新率大面积 ESP 时带宽和 CPU 占用会明显高于 ImGui。
2. **注入 DLL 二进制体积与内部状态更重**：
   - KerneTile 自带排版引擎、动画时钟、资源解码与多套计算后端，编出的 DLL 体积与初始化资源明显重于“精简版 ImGui + 单后端”。在极度苛刻体积控制、内存隐藏或快速热重载的辅助场景下，不如 ImGui 小巧隐蔽。
3. **复杂商业游戏渲染状态隔离的调试成本较高**：
   - ImGui 后端代码通常仅千余行，面对某些商业引擎奇葩的 D3D 状态污染、多线程渲染队列抢占或驱动兼容性问题时非常容易逐行打补丁保存/恢复状态；
   - KerneTile 在 DX11/DX12 下涉及 Compute Pipeline 状态切换、SRV/UAV 绑定及队列同步，在 DX9 下遇到按设备实例拷贝到堆上的 VTable（如 Windows `d3d9.dll` 对不同适配器/实例分配独立堆 VTable）时也需要更深入的底层适配（本项目已针对 DX9 堆 VTable 扫描做过专门修复）。
4. **外挂专用现成组件库少于 ImGui**：
   - ImGui 社区已有极丰富的“游戏辅助菜单标准件”（Keybind 键位捕获控件、HSV 拾色器、热更新配置序列化、多 Tab Cheat Menu 皮肤），而基于 KerneTile 做同类产品目前需要自行封装一部分专用控件。

> **结论选型建议**：
> - 如果追求**极限最小体积、极致老游戏（DX9）兼容、满屏高频复杂 3D ESP/骨骼顶点批处理以及现成生态** → **Dear ImGui** 依然是更稳妥高效的工业首选；
> - 如果追求**现代 Fluent 2 高颜值中文控制台、DX11/DX12 下静态面板零浪费增量更新、响应式排版、或者已经使用 KerneTile/KTUI 技术栈希望无缝复用为游戏内悬浮 HUD/调试面板** → **KerneTile (`DxOverlayHost`)** 是一条极具差异化价值的技术路线。

---

## 目录结构

- `shared/game_contract.hpp` — 游戏与功能 DLL 之间的内存契约与特征码定义（`kt_ext::kWorldPattern`、`GameWorld`、`IGameLogic`）
- `target_game/main.cpp` — 射击训练靶场游戏、DX9/11/12 启动选择弹窗与内置 DLL 选择加载器
- `overlay_dll/pattern_scan.hpp` — PE 内存可写节通配符特征码扫描器
- `overlay_dll/vtable_hook.hpp` — VTable Slot Hook 与安全摘除封装
- `overlay_dll/dll_main.cpp` — 可动态加载与卸载的绘制及功能 Hook DLL（含 `EntityEspCanvas` 与 `DraggablePanelRenderBox`）
- `tests/test_e2e_injection.cpp` — 端到端自动化验证程序（覆盖加载、Hook 生效、自瞄命中、无限子弹、自由拖拽及穿透点击、安全卸载）

---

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

---

## 快速运行

直接运行游戏即可（先弹窗选择 DX 版本，进入后可通过顶部菜单、`F9` 选文件、`F8` 快捷加载或拖入 `KerneTileOverlay.dll` 体验）：

```bat
.\build-clang\TargetArenaGame.exe
```

运行自动化端到端测试：

```bat
.\build-clang\TestE2EInjection.exe
```

---

## 开源协议

基于 [MIT License](LICENSE) 开源。
