#include "hooks/impulse_triggers.hpp"
#include <limits>

int main() {
    using hooks::parse_trigger_strength;
    using hooks::trigger_level;
    if (parse_trigger_strength(L"0.625") != 0.625f ||
        parse_trigger_strength(L"-1") != 0 || parse_trigger_strength(L"5") != 4) return 1;
    if (parse_trigger_strength(L"nan") != 1 || parse_trigger_strength(L"") != 1 ||
        parse_trigger_strength(L"2.0foo") != 1) return 2;
    if (trigger_level(0.25f, 2.f) != 0.5f || trigger_level(0.75f, 4.f) != 1 ||
        trigger_level(1.f, 0.f) != 0 || trigger_level(1.f, 1.f) != 1) return 3;
    if (trigger_level(-1.f, 1.f) != 0 || trigger_level(1.1f, 1.f) != 0 ||
        trigger_level(std::numeric_limits<float>::quiet_NaN(), 1.f) != 0) return 4;
}
