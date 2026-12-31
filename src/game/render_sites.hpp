#pragma once

#include "game/addresses.hpp"

namespace game {
    // Override effective AA only, then observe the completed scene submission.
    inline constexpr Site sample_count {"83 B9 8C 01 00 00 00 75 22 8B 81 84 01 00 00 FF C8 83 F8 05", 0};
    inline constexpr Site txaa {
        "53 48 83 EC 20 48 89 CB 48 8B 0D ? ? ? ? 48 8B 01 FF 10 48 85 C0 74 16 8B 83 84 01 00 00", 0};
    inline constexpr Site after_submit {
        "48 8B 95 D0 00 00 00 45 31 C0 48 89 F9 FF 90 D0 01 00 00 48 8D 4E 08 E8", 19};

    // After GetOutputScalingFactor, at BuildCamera, and before the history checks.
    inline constexpr Site render_density {"E8 ? ? ? ? 44 38 BB 8F 1C 00 00 75 ? 48 8B 4B 18 83 79 78 01", 5};
    inline constexpr Site scene_camera {"4C 8D 85 50 09 00 00 48 8D 55 50 48 8D 4D A8 41 0F 28 D9 E8", 19};
    inline constexpr Site view_history {
        "44 38 AD 48 09 00 00 75 0D 44 38 AD 40 09 00 00 0F 84 8D 00 00 00", 0};
    inline constexpr Site pause_manager_slot {
        "41 B0 01 44 88 C2 EB 47 48 8B 3D ? ? ? ? 8B 1D ? ? ? ? 48 8D 54 24 30 48 8D 8F 98 00 00 00 89 5C 24 30 E8 ? ? ? ? 4C 8B 87 A8 00 00 00", 8};

    // Intercept the game's DXGI calls, not the shared COM vtables.
    inline constexpr Site swap_create {"F2 0F 11 44 24 70 48 8B 01 FF 50 50 89 C1 89 C3 E8", 9};
    inline constexpr Site swap_create_window {"4C 8D 4E 08 48 8B 01 4C 8D 44 24 30 FF 50 50 E9", 12};
    inline constexpr Site swap_recreate {"4C 8D 44 24 30 FF 50 50 48 8B 8C 24 B0 00 00 00 85 C0 79", 5};
    inline constexpr Site swap_describe {"FF 50 60 44 39 74 24 30 75 0A 39 6C 24 34 0F 84", 0};
    inline constexpr Site swap_resize {"8B 83 B0 01 00 00 89 44 24 20 41 FF 52 68 89 C1 89 C3 E8", 10};
    inline constexpr Site swap_view {"4D 8D 4E 50 4C 8D 44 24 50 48 8B 01 FF 50 48 89 C1 89 C7 E8", 12};
    inline constexpr Site swap_present {"44 38 87 95 01 00 00 48 8B 01 41 0F 95 D0 FF 50 40 89 C1 89 C3 E8", 14};

    inline constexpr Site sampler_group {
        "48 89 5C 24 10 55 56 57 41 56 41 57 48 83 EC 20 4D 89 C7 48 89 D5 49 89 CE 48 89 CB BE", 0};
    inline constexpr Site sampler_create {
        "4C 8D 47 28 48 8D 54 24 20 48 8B 01 48 89 5C 24 70 FF 90 B8 00 00 00", 12};
} // namespace game
