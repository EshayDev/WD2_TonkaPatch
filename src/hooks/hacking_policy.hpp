#pragma once

#include <cmath>
#include <cstdint>

namespace hooks::hacking {
    // Monotonic milliseconds. Only carry a direction over from a completed
    // on-foot update, never from an unconsumed or partially written command.
    struct Step {
        std::uintptr_t command {};
        std::int64_t time {};
        float x {}, y {}, speed {};
    };

    struct Pad {
        unsigned slot {};
        bool down {}, cancelled {};
        std::int64_t pressed {}, polled {};
        int horizontal {};

        void update(unsigned index, bool lb, int x, int y, std::int64_t now) {
            if (index != slot && down && now - polled < 50) return;
            if (lb && !down) {
                pressed = now;
                cancelled = false;
            } else if (index != slot || now - polled > 50) {
                cancelled = true;
            }
            // A release or substantial turn cancels this hold, even if the
            // stick returns to full forward before LB comes back up.
            if (y < 24000 || std::abs(x) > 20000) cancelled = true;
            slot = index;
            down = lb;
            polled = now;
            horizontal = x;
        }

        bool can_continue(const Step &step, std::uintptr_t command, std::int64_t now) const {
            return down && !cancelled && now - polled <= 33 && now - pressed <= 3000 &&
                   command && command == step.command && now - step.time <= 50 &&
                   step.speed > 0 && step.y > .75f && step.y <= 1.001f &&
                   std::abs(step.x - horizontal / 32767.f) <= .32f;
        }
    };
}
