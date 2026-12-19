#include "hooks/movement_policy.hpp"
#include "hooks/hacking_policy.hpp"
#include "hooks/movement.hpp"
#include <initializer_list>
#include <cmath>
#include <algorithm>

int main() {
    using namespace hooks::stick;
    if (parse(L"0") || parse(L"99") != 99 || parse(L"100") != 10 || parse(L"2x") != 10) return 20;
    using Walk = hooks::ControllerMovement;
    if (Walk::parse_exponent(L"1") != 1 || Walk::parse_exponent(L"8") != 8 ||
        Walk::parse_exponent(L"0") != 4 || Walk::parse_exponent(L"9") != 4 ||
        Walk::parse_exponent(L"bad") != 4 || Walk{}.filter_exponent() != 1.f ||
        Walk{true, 25, 8}.filter_exponent() != 2.f) return 22;
    Sample sample{4000, -16384, 100};
    if (!sample.current(0, -.5f, 150) || sample.current(0, -.5f, 151) ||
        sample.current(0, 0, 105) || sample.current(.3f, -.5f, 105)) return 23;
    for (int i = -32768; i <= 32767; ++i) {
        const auto lx = static_cast<short>(i);
        const float x = normalize(lx);
        if (!matches(lx, std::abs(i) <= 7848 ? 0.f : x) ||
            matches(lx, 0.f) != (std::abs(i) <= 7848) ||
            (std::abs(x) <= .1f) != (std::abs(i) <= 3276)) return 21;
    }
    if (!Sample{8688,-8688,100}.current(0,0,110,8688) ||
        Sample{8689,0,100}.current(0,0,110,8688)) return 24;
    for (float zone : {0.f, .1f, .25f, .99f}) {
        for (int i = -32768; i <= 32767; ++i) {
            for (int j : {0, i, -1500}) {
                Sample right{static_cast<short>(i), static_cast<short>(j), 100};
                float pitch, yaw;
                camera_input(right, zone, pitch, yaw);
                const float x = normalize(right.x), y = normalize(right.y);
                const float radius = std::hypot(x, y);
                const float expected = std::clamp((radius-zone)/(1.f-zone), 0.f, 1.f);
                const float actual = std::clamp((std::hypot(pitch,yaw)-.25f)/.75f, 0.f, 1.f);
                if (!(std::abs(actual-expected) < .00002f) || pitch*y < 0 || yaw*x > 0 ||
                    std::abs(pitch*x+yaw*y) > .000001f) return 25;
            }
        }
    }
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
