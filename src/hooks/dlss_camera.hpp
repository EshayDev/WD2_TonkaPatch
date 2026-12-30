#pragma once

#include <Windows.h>
#include <array>

namespace hooks::dlss_camera {
    // Render pixels within the current scene viewport: +x right, +y down.
    struct Jitter {
        float x = 0, y = 0;
    };

    // ratio is render size / output size, in (0, 1]. 1 keeps native size (DLAA).
    // Call once, before the renderer starts. All hooks are armed or none.
    bool install(HMODULE engine, float ratio) noexcept;

    // Offset of the frame being submitted. Read it while that frame's command
    // lists execute; by Present the engine may have prepared the next camera.
    // Zero means the main view was left unjittered.
    Jitter current() noexcept;
    void set_resolving(bool active) noexcept;
    void set_native(bool fallback) noexcept;
    bool camera_cut() noexcept;
    struct View {
        std::array<float, 16> matrix {};
        Jitter jitter {};
        bool cut {};
    };
    View snapshot() noexcept;
}
