#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <cstring>
#include <vector>

namespace kt_ext {

struct PatternByte {
    uint8_t value{0};
    bool wildcard{false};
};

inline std::vector<PatternByte> parse_ida_pattern(const char* pattern) {
    std::vector<PatternByte> out;
    if (!pattern) return out;
    const char* p = pattern;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (*p == '?') {
            out.push_back(PatternByte{0, true});
            while (*p == '?') ++p;
        } else {
            auto hex_val = [](char ch) -> int {
                if (ch >= '0' && ch <= '9') return ch - '0';
                if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
                if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
                return -1;
            };
            int hi = hex_val(p[0]);
            int lo = p[1] ? hex_val(p[1]) : -1;
            if (hi >= 0 && lo >= 0) {
                out.push_back(PatternByte{static_cast<uint8_t>((hi << 4) | lo), false});
                p += 2;
            } else {
                ++p;
            }
        }
    }
    return out;
}

template <typename Pred>
inline uint8_t* scan_module_sections(HMODULE module, const char* pattern_str, bool writable_only, Pred&& pred) {
    if (!module || !pattern_str) return nullptr;
    const auto pattern = parse_ida_pattern(pattern_str);
    if (pattern.empty()) return nullptr;

    auto* base = reinterpret_cast<uint8_t*>(module);
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;

    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    const size_t pat_len = pattern.size();

    for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s) {
        if (writable_only && (sec[s].Characteristics & IMAGE_SCN_MEM_WRITE) == 0) {
            continue;
        }
        const size_t sec_size = sec[s].Misc.VirtualSize ? sec[s].Misc.VirtualSize : sec[s].SizeOfRawData;
        if (sec_size < pat_len) continue;
        uint8_t* start = base + sec[s].VirtualAddress;
        const size_t limit = sec_size - pat_len;
        for (size_t i = 0; i <= limit; ++i) {
            bool matched = true;
            for (size_t j = 0; j < pat_len; ++j) {
                if (!pattern[j].wildcard && start[i + j] != pattern[j].value) {
                    matched = false;
                    break;
                }
            }
            if (matched && pred(start + i)) {
                return start + i;
            }
        }
    }
    return nullptr;
}

// 供 .text 相对寻址指令解析 RIP + rel32 目标地址 (例如 lea rax, [rip + disp32])
inline uintptr_t resolve_rip_rel32(uintptr_t instr_addr, size_t disp_offset, size_t instr_len) noexcept {
    const int32_t disp = *reinterpret_cast<const int32_t*>(instr_addr + disp_offset);
    return static_cast<uintptr_t>(static_cast<intptr_t>(instr_addr + instr_len) + disp);
}

} // namespace kt_ext
