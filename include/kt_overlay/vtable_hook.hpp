#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>

namespace kt_ext {

class VTableHook {
public:
    VTableHook() = default;
    ~VTableHook() { uninstall(); }

    VTableHook(const VTableHook&) = delete;
    VTableHook& operator=(const VTableHook&) = delete;

    bool install(void* object_or_vtable, size_t slot_index, void* detour_fn, bool is_object_ptr = true) {
        if (!object_or_vtable || !detour_fn) return false;
        void** vtable = is_object_ptr
            ? *reinterpret_cast<void***>(object_or_vtable)
            : reinterpret_cast<void**>(object_or_vtable);
        if (!vtable) return false;

        void** slot = &vtable[slot_index];
        if (m_installed && m_slot == slot) return true;
        if (*slot == detour_fn) return false;

        DWORD old_protect = 0;
        if (!VirtualProtect(slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old_protect)) {
            return false;
        }
        m_slot = slot;
        m_detour = detour_fn;
        m_original = InterlockedExchangePointer(slot, detour_fn);
        VirtualProtect(slot, sizeof(void*), old_protect, &old_protect);
        m_installed = (m_original != nullptr);
        return m_installed;
    }

    void uninstall() {
        if (!m_installed || !m_slot || !m_original) return;
        DWORD old_protect = 0;
        if (VirtualProtect(m_slot, sizeof(void*), PAGE_EXECUTE_READWRITE, &old_protect)) {
            if (*m_slot == m_detour) {
                InterlockedExchangePointer(m_slot, m_original);
            }
            VirtualProtect(m_slot, sizeof(void*), old_protect, &old_protect);
        }
        m_installed = false;
        m_slot = nullptr;
        m_original = nullptr;
        m_detour = nullptr;
    }

    template <typename FnT>
    FnT original() const noexcept {
        return reinterpret_cast<FnT>(m_original);
    }

    [[nodiscard]] bool is_installed() const noexcept { return m_installed; }
    [[nodiscard]] void** slot() const noexcept { return m_slot; }

    static void** vtable_slot(void* object_ptr, size_t slot_index) noexcept {
        if (!object_ptr) return nullptr;
        void** vtable = *reinterpret_cast<void***>(object_ptr);
        return vtable ? &vtable[slot_index] : nullptr;
    }

private:
    void** m_slot{nullptr};
    void* m_original{nullptr};
    void* m_detour{nullptr};
    bool m_installed{false};
};

} // namespace kt_ext
