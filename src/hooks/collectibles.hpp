#pragma once

#include <array>

#include <Windows.h>

namespace hooks {
    struct Collectibles {
        std::array<bool, 7> enabled {};

        [[nodiscard]] auto any() const noexcept -> bool {
            for (bool value : enabled) {
                if (value) {
                    return true;
                }
            }
            return false;
        }
    };

    auto read_collectibles(const wchar_t *path) noexcept -> Collectibles;
    void install_collectibles(HMODULE engine, const Collectibles &options) noexcept;
} // namespace hooks
