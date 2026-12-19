#pragma once

#include <Windows.h>
#include <cmath>
#include <numbers>

namespace hooks {
    struct AutoCenter {
        bool on_foot, driving;

        constexpr bool disabled(unsigned mode) const noexcept {
            // Normal and sprint, or normal and classic chase cameras only.
            return (on_foot && (mode == 0x02 || mode == 0x04)) ||
                   (driving && (mode == 0x08 || mode == 0x21));
        }
    };

    void install_camera_context(HMODULE engine, bool fov, AutoCenter center, unsigned batch_limit) noexcept;

    namespace driving_fov {
        constexpr unsigned chase = 0x08, interior = 0x43, no_request = 0x6E;

        inline bool limited(unsigned mode, float horizontal, float vertical) {
            if (mode != chase && mode != interior) return false;
            if (!(horizontal > 0.f && horizontal < 150.f)) return false;
            // The game latches a pair of 16:9 limits on camera entry. The
            // angle depends on speed at that instant, not just the view.
            constexpr float degrees = 360.f / std::numbers::pi_v<float>;
            const float expected = degrees * std::atan(std::tan(horizontal / degrees) * (9.f / 16.f));
            return std::abs(vertical - expected) < .02f;
        }
    }
}
