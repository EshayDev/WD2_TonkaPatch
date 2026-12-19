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

    // XInput discards each axis independently (7848 left, 8688 right).
    inline bool matches(short raw, float event, int cutoff = 7848) {
        return std::abs(int(raw)) <= cutoff ? event == 0.f : std::abs(event - normalize(raw)) < .001f;
    }

    struct Sample {
        short x {}, y {};
        std::int64_t time {};

        bool current(float event_x, float event_y, std::int64_t now, int cutoff = 7848) const {
            return time && now - time <= 50 && matches(x, event_x, cutoff) && matches(y, event_y, cutoff);
        }
    };

    // Encode the requested radius for the camera's existing 25% radial
    // filter. Leave angular processing, sensitivity and zoom curves intact.
    inline void camera_input(const Sample &pad, float zone, float &pitch, float &yaw) {
        const float x = normalize(pad.x), y = normalize(pad.y);
        const float radius = std::sqrt(x*x + y*y);
        const float scale = radius <= zone ? 0.f : radius >= 1.f ? 1.f :
                            (.25f + .75f * (radius - zone) / (1.f - zone)) / radius;
        pitch = y * scale;
        yaw = -x * scale;
    }
}
