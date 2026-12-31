#pragma once

#include "game/addresses.hpp"

namespace game {
    // Strafe frame and coefficient use.
    inline constexpr Site strafe_frame {
        "48 ? ? F3 0F 11 48 10 55 53 56 57 41 56 41 57 48 8D 68 B8 48 81 EC 18 01 00 00", 0};
    inline constexpr Site strafe_scale {
        "F3 0F 10 05 ? ? ? ? F3 0F 59 C8 F3 0F 59 D0 F3 0F 59 F0 F3 0F 58 88 B8 00 00 00", 8};

    // Include the byte before push rbx: the Ubisoft builds use a REX prefix.
    inline BYTE *push_rbx_entry(HMODULE engine, Site site) {
        auto *push = find(engine, site);
        if (!push || !site.offset) return nullptr;
        if (push[-1] == 0x40) return push - 1;
        // Steam has alignment padding rather than a prefix.
        return push[-1] == 0x00 || push[-1] == 0xCC ? push : nullptr;
    }

    inline constexpr Site stick_zone {
        "? 53 48 83 EC 70 F3 0F 10 41 04 0F 29 7C 24 50 0F 28 F9 F3 0F 10 09 48 89 CB", 1};
    inline constexpr Site stick_curve {
        "? 53 48 83 EC 70 F3 0F 10 41 04 0F 29 74 24 60 0F 29 7C 24 50 48 89 CB", 1};

    // Keep the adjacent pad and steering poll signatures independent of each other's hooks.
    inline constexpr Site pad_poll {"8B 07 C7 83 6C 03 00 00 2C 01 00 00", 0};
    inline constexpr Site pad_camera {"48 81 BB 38 01 00 00 FC 00 00 00 F3 0F 11 83 34 01 00 00 75 2A", 0};
    inline constexpr Site pad_reset {"F3 0F 11 80 B4 07 00 00 F3 0F 11 88 B8 07 00 00 E8", 0};
    inline constexpr Site pad_clear {"F3 0F 11 87 B4 07 00 00 F3 0F 11 8F B8 07 00 00 48 8B 8F 40 06 00 00", 0};
    inline constexpr Site pad_event {"48 8B 43 08 F3 0F 11 88 B4 07 00 00 F3 0F 11 90 B8 07 00 00 E9", 4};
    inline constexpr Site pad_consume {"F3 0F 11 87 90 01 00 00 E8 ? ? ? ? 8B 08 89 8F 94 01 00 00", 0};
    inline constexpr Site pad_foot {
        "0F 28 CE E8 ? ? ? ? 48 ? ? 0F 28 CE E8 ? ? ? ? 48 ? ? 0F 28 CE E8 ? ? ? ? 48 ? ? 0F 28 CE E8 ? ? ? ? 48 ? ? 0F 28 CE E8 ? ? ? ? 48 ? ? 0F 28 74 24 20", 25};
    inline constexpr Site pad_axes {"F3 0F 11 4D B0 F3 0F 11 45 B4 38 9F F9 05 00 00", 0};

    inline constexpr Site steer_poll {"39 83 80 01 00 00 0F 84 ? 02 00 00 48 89 6C 24 60 0F 29 74 24 40", 0};
    inline constexpr Site steer_filter {
        "? 53 48 83 EC 20 F3 0F 10 1D ? ? ? ? F3 0F 10 0D ? ? ? ? 0F 57 D2 48 ? ? 48 ? ? E8", 1};
    inline constexpr Site steer_setter {"F3 0F 11 81 AC 00 00 00 C6 81 C4 00 00 00 00 C3", 0};
    inline constexpr Site steer_packet {"FF 90 18 03 00 00 48 8B 5C 24 30 48 8B 6C 24 38 48 8B 74 24 40", 0};
    inline constexpr Site steer_calls {
        "E8 ? ? ? ? 49 8B 4E 10 F3 0F 10 45 7B F3 0F 10 4D 7B 0F 54 C6 F3 41 0F 11 46 18 E8 ? ? ? ? 49 8B 46 10", 5};

    inline constexpr Site vibration_setter {
        "53 48 83 EC 20 31 C0 48 8D 91 84 01 00 00 48 89 CB 89 02 38 41 24 74 ? 38 41 19 74", 0};
    inline constexpr Site vibration_mix {"48 8B 01 41 0F 28 D9 0F 28 D6 F3 44 0F 11 44 24 20 0F 28 CF FF 50 68", 0};
    inline constexpr Site vibration_output {"66 89 42 02 66 89 0A 8B 4B 08 E8 ? ? ? ? 3D AA 00 00 00 0F 94 D0", 10};
    inline constexpr Site vibration_stop {"48 8D 55 30 89 D9 E8 ? ? ? ? FF C3 83 FB 04 72 EE", 6};

    inline constexpr Site camera_request {"44 0F 28 D1 E8 ? ? ? ? 48 63 B5 10 04 00 00 41 BD ? ? ? ? 83 FE 6E", 16};
    inline constexpr Site camera_changed {
        "48 89 5C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 89 E5 48 83 EC 20 BE 01 00 00 00 31 DB 49 89 D6 48 89 CF 39 72 3C", 0};
    inline constexpr Site camera_vertical {"F3 0F 10 8F 80 00 00 00 F3 0F 59 0D ? ? ? ? F3 41 0F 59 C1 0F 2F C1", 8};
    inline constexpr Site camera_horizontal {"F3 0F 10 8F 84 00 00 00 F3 0F 59 0D ? ? ? ? 0F 2F C1 72 03 0F 28 C1", 8};
    inline constexpr Site camera_follow {"44 38 64 24 46 0F 84 ? 04 00 00 40 84 F6 0F 85", 0};

    inline constexpr Site wide_size {
        "8B 7C 24 38 8B 5C 24 40 E8 ? ? ? ? 0F 57 D2 0F 57 C9 F3 48 0F 2A D3 48 8B 5C 24 30 F3 48 0F 2A CF F3 0F 5E D1 F3 0F 59 C2", 24};
    inline constexpr Site wide_crop {"40 84 FF 74 09 44 38 AD 50 09 00 00 75 0D 44 38 A8 35 01 00 00 0F 84", 5};
    inline constexpr Site wide_lens {"38 98 33 01 00 00 74 ? 38 98 34 01 00 00 74 ? 40 B6 01 EB", 0};
    inline constexpr Site focus_pause {"48 8B 05 ? ? ? ? 80 78 2D 00 74 09 E8 ? ? ? ? 84 C0 74 ? E8", 12};
} // namespace game
