#pragma once
#include <cmath>
#include <cstdint>
#include <string_view>

namespace hooks::stick {
    inline unsigned parse(std::wstring_view value, unsigned fallback = 10) {
        if (value.empty() || value.size() > 2) return fallback;
        unsigned result = 0;
        for (auto digit : value) {
            if (digit < L'0' || digit > L'9') return fallback;
            result = 10 * result + (digit - L'0');
        }
        return result;
    }

    inline float normalize(short raw) {
        return raw / (raw < 0 ? 32768.f : 32767.f);
    }

    // The shared controller driver discards each axis through +/-7848.
    inline bool matches(short raw, float event) {
        return std::abs(int(raw)) <= 7848 ? event == 0.f : std::abs(event - normalize(raw)) < .001f;
    }

    struct Sample {
        short x {}, y {};
        std::int64_t time {};

        bool current(float event_x, float event_y, std::int64_t now) const {
            return time && now - time <= 50 && matches(x, event_x) && matches(y, event_y);
        }
    };
}
