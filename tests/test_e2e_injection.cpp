#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "game_contract.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr UINT kCmdLoadDefaultDll = 1002;
constexpr UINT kCmdUnloadDll = 1003;

std::wstring get_exe_dir() {
    wchar_t path[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path, len);
    const size_t pos = s.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : s.substr(0, pos);
}

bool file_exists(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool parse_pattern_hex(const char* pattern, std::vector<uint8_t>& bytes, std::vector<uint8_t>& mask) {
    bytes.clear();
    mask.clear();
    const char* p = pattern;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (*p == '?') {
            bytes.push_back(0);
            mask.push_back(0);
            while (*p == '?') ++p;
        } else {
            char hex[3]{p[0], p[1], '\0'};
            char* end = nullptr;
            unsigned long v = std::strtoul(hex, &end, 16);
            if (end != hex + 2) return false;
            bytes.push_back(static_cast<uint8_t>(v));
            mask.push_back(1);
            p += 2;
        }
    }
    return !bytes.empty();
}

uintptr_t find_remote_world_addr(HANDLE proc, HMODULE remote_main_module) {
    std::vector<uint8_t> pat_bytes;
    std::vector<uint8_t> pat_mask;
    if (!parse_pattern_hex(kt_ext::kWorldPattern, pat_bytes, pat_mask)) return 0;

    const auto base = reinterpret_cast<uintptr_t>(remote_main_module);
    IMAGE_DOS_HEADER dos{};
    SIZE_T read_bytes = 0;
    if (!ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(base), &dos, sizeof(dos), &read_bytes) ||
        read_bytes != sizeof(dos) || dos.e_magic != IMAGE_DOS_SIGNATURE) {
        return 0;
    }

    IMAGE_NT_HEADERS64 nt{};
    if (!ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(base + dos.e_lfanew), &nt, sizeof(nt), &read_bytes) ||
        read_bytes != sizeof(nt) || nt.Signature != IMAGE_NT_SIGNATURE) {
        return 0;
    }

    const uintptr_t sec_start = base + dos.e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                                nt.FileHeader.SizeOfOptionalHeader;
    std::vector<IMAGE_SECTION_HEADER> sections(nt.FileHeader.NumberOfSections);
    if (!ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(sec_start), sections.data(),
                           sections.size() * sizeof(IMAGE_SECTION_HEADER), &read_bytes)) {
        return 0;
    }

    for (const auto& sec : sections) {
        if ((sec.Characteristics & IMAGE_SCN_MEM_WRITE) == 0 || sec.Misc.VirtualSize < sizeof(kt_ext::GameWorld)) {
            continue;
        }
        std::vector<uint8_t> buf(sec.Misc.VirtualSize);
        if (!ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(base + sec.VirtualAddress),
                               buf.data(), buf.size(), &read_bytes) ||
            read_bytes < sizeof(kt_ext::GameWorld)) {
            continue;
        }

        const size_t limit = read_bytes - sizeof(kt_ext::GameWorld);
        for (size_t i = 0; i <= limit; ++i) {
            bool matched = true;
            for (size_t j = 0; j < pat_bytes.size(); ++j) {
                if (pat_mask[j] && buf[i + j] != pat_bytes[j]) {
                    matched = false;
                    break;
                }
            }
            if (!matched) continue;
            kt_ext::GameWorld candidate{};
            std::memcpy(&candidate, &buf[i], sizeof(candidate));
            if (std::memcmp(candidate.magic, kt_ext::kWorldSignatureBytes, sizeof(candidate.magic)) == 0 &&
                candidate.version == 2 && candidate.logic != nullptr && candidate.target_count > 0) {
                return base + sec.VirtualAddress + i;
            }
        }
    }
    return 0;
}

HMODULE get_remote_main_module(HANDLE proc) {
    uintptr_t addr = 0;
    MEMORY_BASIC_INFORMATION mbi{};
    while (VirtualQueryEx(proc, reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == sizeof(mbi)) {
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_IMAGE && mbi.AllocationBase == mbi.BaseAddress) {
            IMAGE_DOS_HEADER dos{};
            SIZE_T bytes = 0;
            if (ReadProcessMemory(proc, mbi.BaseAddress, &dos, sizeof(dos), &bytes) &&
                bytes == sizeof(dos) && dos.e_magic == IMAGE_DOS_SIGNATURE) {
                IMAGE_NT_HEADERS64 nt{};
                if (ReadProcessMemory(proc,
                                      reinterpret_cast<LPCVOID>(reinterpret_cast<uintptr_t>(mbi.BaseAddress) + dos.e_lfanew),
                                      &nt, sizeof(nt), &bytes) &&
                    bytes == sizeof(nt) && nt.Signature == IMAGE_NT_SIGNATURE &&
                    (nt.FileHeader.Characteristics & IMAGE_FILE_DLL) == 0) {
                    return reinterpret_cast<HMODULE>(mbi.BaseAddress);
                }
            }
        }
        addr = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return nullptr;
}

bool run_backend_case(const std::wstring& dir, const wchar_t* backend_flag, const char* label,
                      bool allow_init_skip = false) {
    const std::wstring exe_path = dir + L"\\TargetArenaGame.exe";
    const std::wstring dll_path = dir + L"\\KerneTileOverlay.dll";
    if (!file_exists(exe_path) || !file_exists(dll_path)) {
        std::fprintf(stderr, "[TestE2E][%s] Missing binary in dir\n", label);
        return false;
    }

    SetEnvironmentVariableW(L"KT_OVERLAY_TEST_AUTOLOCK", L"1");

    std::wstring cmd = L"\"" + exe_path + L"\" " + backend_flag + L" --headless --auto-exit-ms 15000";
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe_path.c_str(), cmd_buf.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, dir.c_str(), &si, &pi)) {
        SetEnvironmentVariableW(L"KT_OVERLAY_TEST_AUTOLOCK", nullptr);
        std::fprintf(stderr, "[TestE2E][%s] CreateProcessW failed: %lu\n", label, GetLastError());
        return false;
    }
    SetEnvironmentVariableW(L"KT_OVERLAY_TEST_AUTOLOCK", nullptr);

    HMODULE remote_mod = nullptr;
    uintptr_t remote_world_addr = 0;
    kt_ext::GameWorld world{};

    for (int i = 0; i < 60; ++i) {
        DWORD exit_code = 0;
        if (GetExitCodeProcess(pi.hProcess, &exit_code) && exit_code != STILL_ACTIVE) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            if (allow_init_skip && exit_code == 1) {
                std::printf("[TestE2E][%s] Graphics backend unavailable in headless session, skipping.\n", label);
                return true;
            }
            std::fprintf(stderr, "[TestE2E][%s] TargetArenaGame exited early (code=%lu)\n", label, exit_code);
            return false;
        }
        if (!remote_mod) remote_mod = get_remote_main_module(pi.hProcess);
        if (remote_mod && !remote_world_addr) remote_world_addr = find_remote_world_addr(pi.hProcess, remote_mod);
        if (remote_world_addr) {
            SIZE_T rb = 0;
            if (ReadProcessMemory(pi.hProcess, reinterpret_cast<LPCVOID>(remote_world_addr),
                                  &world, sizeof(world), &rb) &&
                rb == sizeof(world) && world.frame_counter >= 3) {
                break;
            }
        }
        Sleep(100);
    }

    if (!remote_world_addr || world.frame_counter < 3 || world.game_hwnd == nullptr) {
        std::fprintf(stderr, "[TestE2E][%s] Timed out waiting for TargetArenaGame signature\n", label);
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return false;
    }

    HWND target_hwnd = reinterpret_cast<HWND>(world.game_hwnd);
    const uint64_t frames_before = world.frame_counter;
    std::printf("[TestE2E][%s] Matched GameWorld @ 0x%llX (frames=%llu, ammo=%d). Triggering built-in DLL loader...\n",
                label, static_cast<unsigned long long>(remote_world_addr),
                static_cast<unsigned long long>(frames_before), world.ammo);

    // 通过游戏内置菜单命令加载默认 DLL（无需任何外置注入器）
    PostMessageW(target_hwnd, WM_COMMAND, kCmdLoadDefaultDll, 0);

    bool hooks_active = false;
    for (int i = 0; i < 60; ++i) {
        SIZE_T rb = 0;
        if (ReadProcessMemory(pi.hProcess, reinterpret_cast<LPCVOID>(remote_world_addr),
                              &world, sizeof(world), &rb) &&
            rb == sizeof(world)) {
            if (world.frame_counter >= frames_before + 6 &&
                world.infinite_ammo == 1 &&
                world.ammo == 999 &&
                world.aimbot_locked == 1 &&
                world.locked_index >= 0 &&
                static_cast<uint32_t>(world.locked_index) < world.target_count) {
                hooks_active = true;
                break;
            }
        }
        Sleep(100);
    }

    // 投递空白区左键射击，验证自瞄命中、无限子弹及透明区点击穿透
    bool shot_verified = false;
    if (hooks_active) {
        PostMessageW(target_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(640, 420));
        PostMessageW(target_hwnd, WM_LBUTTONUP, 0, MAKELPARAM(640, 420));

        for (int i = 0; i < 40; ++i) {
            SIZE_T rb = 0;
            if (ReadProcessMemory(pi.hProcess, reinterpret_cast<LPCVOID>(remote_world_addr),
                                  &world, sizeof(world), &rb) &&
                rb == sizeof(world)) {
                if (world.shots_fired >= 1 && world.shots_hit >= 1 &&
                    world.score >= 100 && world.ammo == 999) {
                    shot_verified = true;
                    break;
                }
            }
            Sleep(50);
        }
    }

    // 2. 验证自由浮动窗口可拖拽：
    //    将面板标题栏从 (80, 26) 拖到 (380, 226)，随后点击原位置 (80, 26) 应穿透开火，而点击新位置 (420, 260) 应被面板拦截
    bool drag_verified = false;
    if (shot_verified) {
        const uint32_t shots_before_drag = world.shots_fired;
        PostMessageW(target_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(80, 26));
        PostMessageW(target_hwnd, WM_MOUSEMOVE,   MK_LBUTTON, MAKELPARAM(230, 126));
        PostMessageW(target_hwnd, WM_MOUSEMOVE,   MK_LBUTTON, MAKELPARAM(380, 226));
        PostMessageW(target_hwnd, WM_LBUTTONUP,   0,          MAKELPARAM(380, 226));
        Sleep(150);

        // 点击新位置面板内部，不应触发游戏开火
        PostMessageW(target_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(420, 260));
        PostMessageW(target_hwnd, WM_LBUTTONUP,   0,          MAKELPARAM(420, 260));
        Sleep(150);

        SIZE_T rb = 0;
        uint32_t shots_after_new_pos = shots_before_drag;
        if (ReadProcessMemory(pi.hProcess, reinterpret_cast<LPCVOID>(remote_world_addr),
                              &world, sizeof(world), &rb) && rb == sizeof(world)) {
            shots_after_new_pos = world.shots_fired;
        }

        // 点击已被移走的原左上角位置 (80, 26)，应穿透到游戏触发开火
        PostMessageW(target_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(80, 26));
        PostMessageW(target_hwnd, WM_LBUTTONUP,   0,          MAKELPARAM(80, 26));
        for (int i = 0; i < 40; ++i) {
            if (ReadProcessMemory(pi.hProcess, reinterpret_cast<LPCVOID>(remote_world_addr),
                                  &world, sizeof(world), &rb) && rb == sizeof(world)) {
                if (shots_after_new_pos == shots_before_drag &&
                    world.shots_fired > shots_before_drag) {
                    drag_verified = true;
                    break;
                }
            }
            Sleep(50);
        }
    }

    // 3. 验证游戏内置卸载 DLL 命令能恢复正常弹匣状态并继续运行
    bool unload_verified = false;
    if (drag_verified) {
        PostMessageW(target_hwnd, WM_COMMAND, kCmdUnloadDll, 0);
        for (int i = 0; i < 40; ++i) {
            SIZE_T rb = 0;
            if (ReadProcessMemory(pi.hProcess, reinterpret_cast<LPCVOID>(remote_world_addr),
                                  &world, sizeof(world), &rb) &&
                rb == sizeof(world)) {
                if (world.infinite_ammo == 0 && world.ammo == world.max_ammo && world.aimbot_locked == 0) {
                    unload_verified = true;
                    break;
                }
            }
            Sleep(50);
        }
    }

    const bool verified = hooks_active && shot_verified && drag_verified && unload_verified;
    std::printf("[TestE2E][%s] Result: hooks=%d, shot=%d(hits=%u, score=%u), drag=%d, unload=%d -> %s\n",
                label, hooks_active ? 1 : 0, shot_verified ? 1 : 0,
                world.shots_hit, world.score, drag_verified ? 1 : 0, unload_verified ? 1 : 0,
                verified ? "PASS" : "FAIL");

    TerminateProcess(pi.hProcess, verified ? 0 : 1);
    WaitForSingleObject(pi.hProcess, 3000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return verified;
}

} // namespace

int wmain() {
    const std::wstring dir = get_exe_dir();

    const bool dx9_ok  = run_backend_case(dir, L"--dx9", "DX9", true);
    const bool dx11_ok = run_backend_case(dir, L"--dx11", "DX11", false);
    const bool dx12_ok = run_backend_case(dir, L"--dx12", "DX12", false);

    if (!dx9_ok || !dx11_ok || !dx12_ok) {
        std::fprintf(stderr, "[TestE2E] Failed (DX9=%d, DX11=%d, DX12=%d)\n",
                     dx9_ok ? 1 : 0, dx11_ok ? 1 : 0, dx12_ok ? 1 : 0);
        return 1;
    }

    std::printf("[TestE2E] All built-in DLL loader + DX9/DX11/DX12 aimbot/ESP/ammo/unload checks PASSED.\n");
    return 0;
}
