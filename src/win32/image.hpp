#pragma once

#include <cstdint>
#include <cstddef>

#include <Windows.h>

namespace win32 {
    inline auto readable(const void *address, std::size_t size) noexcept -> bool {
        MEMORY_BASIC_INFORMATION info {};
        if (!VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT ||
            (info.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
            return false;
        }
        return reinterpret_cast<std::uintptr_t>(address) + size <=
               reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
    }
} // namespace win32
