#include "hooks/movement_policy.hpp"
#include <initializer_list>
#include <cmath>

int main() {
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
