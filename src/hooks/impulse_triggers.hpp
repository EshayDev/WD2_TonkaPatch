#pragma once

#include <Windows.h>
#include <cmath>
#include <cwchar>

namespace hooks {
    inline float parse_trigger_strength(const wchar_t *text) noexcept {
        wchar_t *end {};
        const float value = std::wcstof(text, &end);
        if (end == text || *end || !std::isfinite(value)) return 1.f;
        return value < 0.f ? 0.f : value > 4.f ? 4.f : value;
    }

    constexpr float trigger_level(float value, float strength) noexcept {
        if (!(value > 0.f && value <= 1.f)) return 0.f;
        const float scaled = value * strength;
        return scaled > 1.f ? 1.f : scaled;
    }

    void install_impulse_triggers(HMODULE engine, float strength) noexcept;
}
