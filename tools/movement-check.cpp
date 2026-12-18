#include "hooks/movement_policy.hpp"
#include "hooks/hacking_policy.hpp"
#include <initializer_list>
#include <cmath>

int main() {
    using namespace hooks::hacking;
    Pad pad;
    Step step{42, 0, 0, 1, 5.25f};
    for (int t = 7; t < 500; t += 7) {
        pad.update(0, true, 0, 32764, t);
        if (!pad.can_continue(step, 42, t)) return 10;
        step.time = t;
        if (t > 200) step.speed = 3.f;
    }
    if (pad.can_continue(step, 43, 500) || pad.can_continue(step, 42, 540)) return 11;
    auto released = pad;
    released.update(0, false, 0, 32764, 500);
    if (released.can_continue(step, 42, 500)) return 12;
    released.update(0, true, 0, 0, 507);
    released.update(0, true, 0, 32764, 514);
    if (released.can_continue(step, 42, 514)) return 13;
    pad.update(0, true, 15000, 28000, 500);
    if (pad.can_continue(step, 42, 500)) return 14;
    using namespace hooks::movement;
    for (int fps : {61, 72, 90, 120, 144, 165, 240, 360}) {
        double displacement = 0;
        for (int i = 0; i < fps; ++i) {
            const float push = 0.05f * strafe_scale(1.f / fps);
            if (!(push > 0 && push < 0.05f)) return 3;
            displacement += push;
        }
        if (std::abs(displacement - 3.0) > 1e-5) return 4;
    }
    for (float dt : {0.f, -1.f, 1.f / 60, 1.f / 30, 0.5f})
        if (strafe_scale(dt) != 1.f) return 2;
    if (std::abs(strafe_scale(0.005f) + strafe_scale(0.011f) - strafe_scale(0.016f)) > 1e-6f)
        return 5;
}
