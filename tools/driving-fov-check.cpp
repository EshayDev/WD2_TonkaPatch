#include "hooks/driving_fov.hpp"
#include <initializer_list>
#include <limits>

int main() {
    using namespace hooks::driving_fov;
    if (!limited(interior, 75.f, 46.692f) || !limited(chase, 70.f, 42.996f)) return 1;
    // Switching back from the dashboard at speed can latch a wider limit.
    if (!limited(chase, 92.629f, 60.989f) || !limited(chase, 92.819f, 61.155f)) return 2;
    for (unsigned id = 0; id <= no_request; ++id) {
        for (const auto foot : {false, true}) {
            for (const auto driving : {false, true}) {
                const hooks::AutoCenter policy{foot, driving};
                const bool expected = id == 2 || id == 4 ? foot : id == 8 || id == 33 ? driving : false;
                if (policy.disabled(id) != expected) return 6;
            }
        }
        if (limited(id, 180.f, 180.f) || limited(id, 70.f, 46.692f)) return 3;
        if (id != chase && id != interior && limited(id, 75.f, 46.692f)) return 4;
    }
    constexpr auto nan = std::numeric_limits<float>::quiet_NaN();
    if (limited(chase, 0, 0) || limited(chase, nan, 45) || limited(chase, 75, nan)) return 5;
    return 0;
}
