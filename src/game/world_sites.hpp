#pragma once

#include "game/addresses.hpp"
#include <cstdint>
#include <cstring>

namespace game {
    inline BYTE *world_relative(BYTE *operand) noexcept {
        std::int32_t displacement;
        std::memcpy(&displacement, operand, sizeof(displacement));
        return operand + sizeof(displacement) + displacement;
    }

    inline constexpr Site upnp_worker {
        "48 8B 45 67 45 8B 4D 18 8B 90 D8 00 00 00 41 B8 00 00 02 00 48 89 C1 E8", 8};

    inline constexpr Site video_intro {"E8 ? ? ? ? 84 C0 75 08 E8 ? ? ? ? EB 53 ? 83 64 24 28 00", 7};
    inline constexpr Site video_logo {"E8 ? ? ? ? 84 C0 75 0B E8 ? ? ? ? EB 5A ? ? ? ? 83 64 24 28 00", 7};
    inline constexpr Site video_legal {"E8 ? ? ? ? 84 C0 75 0C E8 ? ? ? ? EB 57 ? ? ? ? ? 83 64 24 28 00", 7};
    inline constexpr Site video_intro_ubi {
        "CC CC CC CC 48 89 5C 24 08 57 48 83 EC 60 48 8B F9 48 8B 0D ? ? ? ? 48 8B DA E8 ? ? ? ? 84 C0 75 07 E8 ? ? ? ? EB 52", 4};
    inline constexpr Site video_legal_ubi {
        "48 83 C4 70 5F 5E 5D C3 48 89 5C 24 08 57 48 83 EC 60 48 8B F9 48 8B 0D ? ? ? ? 48 8B DA E8 ? ? ? ? 84 C0 75 07 E8 ? ? ? ? EB 52", 38};
    inline constexpr Site video_logo_ubi {
        "48 89 5C 24 08 57 48 83 EC 60 48 89 CF 48 8B 0D ? ? ? ? 48 89 D3 E8 ? ? ? ? 84 C0 75 07 E8 ? ? ? ? EB 56", 0};
    inline constexpr Site logo_table {
        "48 85 C0 74 22 48 8B C8 E8 ? ? ? ? 48 8D 05 ? ? ? ? 48 89 03 48 8D 05 ? ? ? ? 48 89 83 B0 00 00 00 EB 03 48 8B DF", 16};

    inline constexpr Site stream_phase {
        "48 8D 54 24 20 48 89 F1 E8 ? ? ? ? 48 8D 4C 24 60 FF 15 ? ? ? ? 41 0F 2F F0 76 2B", 8};
    inline constexpr Site stream_item {
        "4C 8B 40 08 48 8B 13 E8 ? ? ? ? F0 41 FF 0C 24 48 8D 4C 24 40 FF C6 FF 15", 7};
    inline constexpr Site stream_callback {
        "48 8B 01 48 89 CB FF 90 38 01 00 00 89 C7 83 F8 02 74 21 4C 8B 03 31 D2", 6};
    inline constexpr Site stream_middle {
        "4C 8D 83 70 02 00 00 48 8D 93 58 01 00 00 49 89 F1 48 89 D9 C7 44 24 28 05 00 00 00 88 44 24 20 E8 ? ? ? ? 40 38 BB 68 02 00 00", 37};
    inline constexpr Site texture_table {
        "48 8D 05 ? ? ? ? B2 05 48 89 03 31 C0 48 89 D9 48 89 43 50 48 89 43 58 48 89 43 60 E8", 3};
    inline constexpr Site stream_frame {
        "48 8D 68 B1 48 81 EC F0 00 00 00 0F 29 70 C8 F2 0F 10 35 ? ? ? ? 4D 89 CF 0F 29 78 B8", 0};
    inline constexpr Site stream_size {
        "44 8B 87 88 00 00 00 48 8B 57 48 48 89 D9 E8 ? ? ? ? 83 F8 02 75 2C", 0};

    inline constexpr Site discovery_manager {
        "4C 8B 05 ? ? ? ? 4D 85 C0 74 2F 48 8B 91 90 01 00 00 48 8B 81 98 01 00 00", 3};
    inline constexpr Site settings_created {
        "48 8D 05 ? ? ? ? 48 89 4B 10 66 89 4B 18 88 4B 1A 83 4B 24 FF 48 8D 4B 28 48 89 03 E8 ? ? ? ? 48 89 D8 48 83 C4 20 5B C3 53 48 83 EC 20 48 89 CB E8 ? ? ? ? 48 83 A3 88 03 00 00 00", 34};
    inline constexpr Site settings_created_ubi {
        "48 8D 05 ? ? ? ? 48 89 4B 10 66 89 4B 18 88 4B 1A 83 4B 24 FF 48 8D 4B 28 48 89 03 E8 ? ? ? ? 48 8B C3 48 83 C4 20 5B C3 40 53 48 83 EC 20 48 8B D9 E8 ? ? ? ? 48 83 A3 88 03 00 00 00", 34};
    inline constexpr Site settings_destroyed {
        "53 48 83 EC 20 48 8D 05 ? ? ? ? 48 89 CB 48 89 01 48 83 E9 80 44 8A 01 48 8B 11 41 80 E0 01", 0};
    inline constexpr Site settings_destroyed_ubi {
        "40 53 48 83 EC 20 48 8D 05 ? ? ? ? 48 8B D9 48 89 01 48 83 E9 80 44 8A 01 48 8B 11 41 80 E0 01", 0};
    inline constexpr Site discovery_tick {
        "0F 28 F1 E8 ? ? ? ? 84 C0 74 ? 48 ? ? E8 ? ? ? ? 48 8B 87 C0 00 00 00 48 8B 9F B8 00 00 00", 12};
    inline constexpr Site discovery_load {
        "48 89 5C 24 08 48 89 74 24 18 55 57 41 56 48 8D 6C 24 B9 48 81 EC C0 00 00 00 F3 0F 10 05", 0};
    inline constexpr Site discovery_find {
        "48 8B 41 10 45 ? C9 48 85 C0 74 ? 4D 8B 00 4C 39 40 20 72 ? ? ? ? 48 8B 00 EB", 0};
    inline constexpr Site markers_create {
        "53 56 57 48 83 EC 20 48 8D 79 58 48 8B 1F 48 39 FB 0F 84 ? ? ? ? 48 83 7B 48 00", 0};
    inline constexpr Site markers_create_ubi {
        "40 53 56 57 48 83 EC 20 48 8D 79 58 48 8B 1F 48 3B DF 0F 84 ? ? ? ? 48 83 7B 48 00", 0};
    inline constexpr Site pickups_created {
        "48 89 44 24 48 E8 ? ? ? ? 4C 8D 5C 24 60 49 8B 5B 10 49 8B 6B 18 48 ? ? 49 8B 73 20", 23};
    inline constexpr Site pickups_destroyed {
        "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 55 41 56 41 57 48 ? ? 48 83 EC 70 48 8D 05 ? ? ? ? 48 ? ? 48 89 01 48 8D 05 ? ? ? ? 48 89 41 60", 0};
    inline constexpr Site marker_release {
        "53 48 83 EC 20 80 79 30 00 48 89 CB 74 57 48 8B 01 FF 50 30 48 89 D9 E8", 0};
    inline constexpr Site marker_release_ubi {
        "40 53 48 83 EC 20 80 79 30 00 48 8B D9 74 57 48 8B 01 FF 50 30 48 8B CB E8", 0};
    inline constexpr Site marker_clear {
        "53 48 83 EC 20 48 89 CB 48 8B 09 48 85 C9 74 18 E8 ? ? ? ? 48 8B 13 48 8B 0D ? ? ? ? E8 ? ? ? ? 48 83 23 00", 0};
    inline constexpr Site marker_clear_ubi {
        "40 53 48 83 EC 20 48 8B D9 48 8B 09 48 85 C9 74 18 E8 ? ? ? ? 48 8B 13 48 8B 0D ? ? ? ? E8 ? ? ? ? 48 83 23 00", 0};
} // namespace game
