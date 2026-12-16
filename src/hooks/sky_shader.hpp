#pragma once

#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include "hooks/dxbc_patch.hpp"

namespace sky {
    // The two stock shader objects live in shadersobj and patch, respectively.
    // Match the whole checksum and verify it before interpreting any DXBC offsets.
    struct Variant {
        const char *name;
        size_t size;
        uint8_t stock[16];
        uint8_t miru[16];
    };

    inline constexpr Variant variants[] {
        {"h2a", 57700,
         {0xe5, 0xda, 0xdf, 0x15, 0x23, 0x05, 0x9b, 0x1e, 0xe6, 0x14, 0x0c, 0x51, 0xda, 0xa4, 0x03, 0xfd},
         {0xba, 0xd4, 0x7c, 0x7d, 0x90, 0x68, 0x4c, 0x74, 0xa5, 0xa6, 0x78, 0x70, 0xf9, 0x7a, 0x2f, 0xc4}},
        {"h3f", 57852,
         {0xe9, 0x0c, 0x68, 0x10, 0xa4, 0x86, 0x97, 0x26, 0x91, 0xb6, 0xf7, 0x98, 0xb5, 0xe2, 0xb0, 0xe0},
         {0xfd, 0x50, 0x52, 0xc3, 0xdb, 0x53, 0xcb, 0x70, 0x0d, 0x76, 0xd6, 0x82, 0x80, 0x53, 0x7b, 0xca}},
    };

    inline auto identify(std::span<const uint8_t> code) noexcept -> const Variant * {
        if (code.size() < 32 || std::memcmp(code.data(), "DXBC", 4)) {
            return nullptr;
        }
        for (const auto &v : variants) {
            if ((code.size() == v.size && !std::memcmp(code.data() + 4, v.stock, 16)) ||
                (code.size() == v.size + 32 && !std::memcmp(code.data() + 4, v.miru, 16))) {
                return &v;
            }
        }
        return nullptr;
    }

    inline auto rewrite(const Variant &variant, std::span<const uint8_t> code,
                        std::vector<uint8_t> &out) -> bool {
        if (code.size() != variant.size) {
            return false;
        }
        uint32_t sum[4];
        dxbc_patch::Checksum(code.data(), static_cast<uint32_t>(code.size()), sum);
        return !std::memcmp(sum, variant.stock, 16) &&
               dxbc_patch::RewriteSkyReduction(code.data(), code.size(), out);
    }
} // namespace sky
