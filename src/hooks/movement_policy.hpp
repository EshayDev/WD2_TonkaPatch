#pragma once

namespace hooks::movement {
    // Match the stock 60 FPS displacement per second without dropping frames.
    constexpr float strafe_scale(float dt) {
        return dt > 0.f && dt < 1.f / 60.f ? dt * 60.f : 1.f;
    }
}
