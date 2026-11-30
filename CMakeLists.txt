cmake_minimum_required(VERSION 3.20)
project(KerneTileOverlayExt VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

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

# 指向主仓库 KerneTile 根目录
set(KERNETILE_DIR "D:/KerneTile" CACHE PATH "Path to KerneTile repository")
if (NOT EXISTS "${KERNETILE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "KerneTile repository not found at KERNETILE_DIR=${KERNETILE_DIR}")
endif()

# 仅引入 KerneTile + KTUI 库，不编入主仓库的示例与测试
set(KERNETILE_BUILD_KTUI ON CACHE BOOL "" FORCE)
set(KERNETILE_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory("${KERNETILE_DIR}" kernetile_build)

# 1. 自写射击训练游戏 (内置 DLL 选择/加载菜单、文件选择框与热键，无需外置注入器)
add_executable(TargetArenaGame
    target_game/main.cpp
)
target_include_directories(TargetArenaGame PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/shared"
)
target_link_libraries(TargetArenaGame PRIVATE
    d3d9.lib d3d11.lib d3d12.lib dxgi.lib user32.lib gdi32.lib comdlg32.lib shell32.lib
)

# 2. 可选加载的绘制 DLL (特征码扫描 + VTable Hook + KerneTile/KTUI Overlay)
add_library(KerneTileOverlay SHARED
    overlay_dll/dll_main.cpp
)
target_include_directories(KerneTileOverlay PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/shared"
    "${CMAKE_CURRENT_SOURCE_DIR}/overlay_dll"
    "${KERNETILE_DIR}/KTUI/include"
    "${KERNETILE_DIR}/include"
)
target_link_libraries(KerneTileOverlay PRIVATE
    ktui_pal
    kernetile_engine
    d3d9.lib d3d11.lib d3d12.lib dxgi.lib user32.lib
)

# 3. 自动化端到端加载验证测试
add_executable(TestE2EInjection
    tests/test_e2e_injection.cpp
)
target_include_directories(TestE2EInjection PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/shared"
)
target_link_libraries(TestE2EInjection PRIVATE user32.lib)
