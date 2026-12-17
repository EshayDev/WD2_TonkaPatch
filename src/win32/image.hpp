#pragma once

#include <cstdint>
#include <cstring>

#include <Windows.h>

namespace win32 {
    inline auto matches_build(HMODULE module, DWORD timestamp, DWORD size) noexcept -> bool {
        if (!module) return false;
        const auto *base = reinterpret_cast<const unsigned char *>(module);
        const auto *dos  = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
        const auto *nt   = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
        return nt->FileHeader.TimeDateStamp == timestamp && nt->OptionalHeader.SizeOfImage == size;
    }

    inline auto plus(HMODULE engine) noexcept -> bool {
        return matches_build(engine, 0x5D7640FC, 0x19E7A000);
    }

    inline auto ubisoft(HMODULE engine) noexcept -> bool {
        return matches_build(engine, 0x5D5FF129, 0x153E1000) || plus(engine);
    }

    inline auto supported_engine(HMODULE engine) noexcept -> bool {
        return matches_build(engine, 0x59774D30, 0xC0B3000) || ubisoft(engine);
    }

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
