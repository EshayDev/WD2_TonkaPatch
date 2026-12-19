#pragma once

#include <Windows.h>
#include <atomic>
#include <string_view>

namespace hooks::texture_streaming {
    constexpr unsigned parse(std::wstring_view value) noexcept {
        return value.size() == 1 && value[0] >= L'1' && value[0] <= L'5' ? unsigned(value[0] - L'0') : 2u;
    }

    constexpr bool driving(unsigned mode) noexcept {
        return mode == 0x08 || mode == 0x09 || mode == 0x0B || mode == 0x0E || mode == 0x21 || mode == 0x43;
    }

    // Count qualifying items, not all resources in the shared queue. The
    // game can run more than one callback while processing a single item.
    struct Batch {
        unsigned large {};
        bool hit {};

        void observe(bool texture, unsigned bytes) noexcept {
            if (texture && bytes >= 2 * 1024 * 1024) hit = true;
        }

        bool finish(unsigned limit, unsigned index, unsigned pending, bool more) noexcept {
            if (!hit) return false;
            hit = false;
            ++large;
            return limit && large >= limit && index < 5 && more && pending <= 24;
        }
    };

    bool install(HMODULE engine, const std::atomic<unsigned> &context, unsigned limit) noexcept;
}
