cmake_minimum_required(VERSION 3.20)
project(KerneTileOverlayExt VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    if (MSVC)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
        string(REPLACE "/GR" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
        add_compile_definitions(_CRT_SECURE_NO_WARNINGS _HAS_EXCEPTIONS=0 _HAS_STATIC_RTTI=0)
        if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            add_compile_options(/W3 /utf-8 /EHs-c- /GR- -Wno-missing-field-initializers)
        else()
            add_compile_options(/W4 /permissive- /utf-8 /EHs-c- /GR-)
        endif()
    endif()
endif()

# ==================== 自动引入 KerneTile (KTUI + KerneTile-Core) ====================
include(FetchContent)
set(KERNETILE_DIR "" CACHE PATH "Optional local path to KerneTile repository")
set(KERNETILE_GIT_REPOSITORY "https://github.com/Laster-dev/KerneTile.git" CACHE STRING "KerneTile Git repository URL")
set(KERNETILE_GIT_TAG "main" CACHE STRING "KerneTile Git tag or branch")

set(KERNETILE_BUILD_KTUI ON CACHE BOOL "" FORCE)
set(KERNETILE_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)

if (KERNETILE_DIR)
    FetchContent_Declare(kernetile_dep SOURCE_DIR "${KERNETILE_DIR}")
else()
    FetchContent_Declare(
        kernetile_dep
        GIT_REPOSITORY "${KERNETILE_GIT_REPOSITORY}"
        GIT_TAG        "${KERNETILE_GIT_TAG}"
        GIT_SHALLOW    TRUE
    )
endif()
FetchContent_MakeAvailable(kernetile_dep)

# ==================== 开箱即用叠层库 (KerneTile::overlay_ext) ====================
add_library(kt_overlay_ext STATIC
    src/overlay.cpp
)
add_library(KerneTile::overlay_ext ALIAS kt_overlay_ext)
target_include_directories(kt_overlay_ext PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(kt_overlay_ext PUBLIC
    ktui_pal
    kernetile_engine
    d3d9.lib d3d11.lib d3d12.lib dxgi.lib user32.lib
)

# ==================== 示例与靶场 Demo (可选) ====================
option(KT_OVERLAY_BUILD_EXAMPLES "Build MinimalOverlay and TargetArenaGame examples" ON)
if (KT_OVERLAY_BUILD_EXAMPLES)
    # 1. 极简开箱示例 DLL（~55 行代码，含 set_ui + background_draw_list）
    add_library(MinimalOverlay SHARED
        examples/minimal_overlay/main.cpp
    )
    target_link_libraries(MinimalOverlay PRIVATE KerneTile::overlay_ext)

    # 2. 纯手动 Hook 示例 DLL（不走内置 VTableHook，直接调用 ktui::DxOverlayHost）
    add_library(ManualHookDX11Overlay SHARED
        examples/manual_hook_dx11/main.cpp
    )
    target_link_libraries(ManualHookDX11Overlay PRIVATE ktui_pal kernetile_engine d3d11.lib dxgi.lib user32.lib)

    # 2. 靶场训练游戏 (内置 DLL 加载菜单与热键)
    add_executable(TargetArenaGame
        examples/target_arena/target_game.cpp
    )
    target_include_directories(TargetArenaGame PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/target_arena"
    )
    target_link_libraries(TargetArenaGame PRIVATE
        d3d9.lib d3d11.lib d3d12.lib dxgi.lib user32.lib gdi32.lib comdlg32.lib shell32.lib
    )

    # 3. 靶场配套 ESP/自瞄示例 DLL
    add_library(KerneTileOverlay SHARED
        examples/target_arena/arena_overlay_dll.cpp
    )
    target_include_directories(KerneTileOverlay PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/target_arena"
    )
    target_link_libraries(KerneTileOverlay PRIVATE KerneTile::overlay_ext)
endif()

# ==================== 自动化 E2E 验证测试 (可选) ====================
option(KT_OVERLAY_BUILD_TESTS "Build E2E injection verification test" ON)
if (KT_OVERLAY_BUILD_TESTS)
    add_executable(TestE2EInjection
        tests/test_e2e_injection.cpp
    )
    target_include_directories(TestE2EInjection PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/target_arena"
    )
    target_link_libraries(TestE2EInjection PRIVATE user32.lib)
endif()
