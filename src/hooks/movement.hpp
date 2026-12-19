#pragma once
#include <Windows.h>
#include "hooks/stick.hpp"

namespace hooks {
    void install_movement(HMODULE engine) noexcept;
    struct ControllerMovement {
        bool enabled {};
        unsigned percent {10}, exponent {4};

        static unsigned parse_exponent(std::wstring_view value) {
            const auto n = stick::parse(value, 4);
            return n >= 1 && n <= 8 ? n : 4;
        }

        // The game raises the filtered magnitude to the fourth power.
        float filter_exponent() const { return exponent / 4.f; }
    };
    struct ControllerCamera {
        bool enabled {};
        unsigned percent {10};
    };
    void install_controller_input(HMODULE engine, ControllerMovement settings, bool hacking_fix,
                                  ControllerCamera camera) noexcept;
}
