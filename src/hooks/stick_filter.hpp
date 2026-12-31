#pragma once

#include "game/control_sites.hpp"

namespace hooks {
    struct StickFilter {
        bool init(HMODULE engine) noexcept {
            *this = {};
            auto *zone = game::push_rbx_entry(engine, game::stick_zone);
            auto *curve = game::push_rbx_entry(engine, game::stick_curve);
            if (!zone || !curve) return false;
            radial = reinterpret_cast<decltype(radial)>(zone);
            response = reinterpret_cast<decltype(response)>(curve);
            return true;
        }

        // Keep the caller's axis order. Pass the dead zone as a fraction.
        void apply(float *pair, float zone, float exponent) const {
            if (!radial || !response) return;
            radial(pair, zone, 0.f, 45.f);
            response(pair, exponent, .92f);
        }

    private:
        void (*radial)(float *, float, float, float) {};
        void (*response)(float *, float, float) {};
    };
} // namespace hooks
