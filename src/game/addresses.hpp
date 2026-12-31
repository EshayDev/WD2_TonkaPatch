#pragma once

#include <cstddef>
#include <string_view>
#include <Windows.h>

namespace game {
    struct Site {
        std::string_view bytes;
        size_t           offset;
    };

    // Only a unique match in the engine's executable sections is usable.
    BYTE *find(HMODULE engine, Site site);
    void **import_slot(HMODULE engine, Site call);

    // Calls through linker thunks. The protected builds don't expose the
    // original names in the loader's import directory.
    inline constexpr Site create_device_call {
        "45 31 C0 C7 44 24 28 01 00 00 00 48 89 44 24 20 E8 ? ? ? ? 85 C0 0F 89 ? ? ? ? 8B 54 24 6C", 16};
    inline constexpr Site start_call {
        "F6 D8 19 C9 31 D2 81 E1 A3 03 00 00 81 C1 80 0A 00 00 E8 ? ? ? ? 85 C0 74 ? FF C8 74 ? FF C8", 18};
    inline constexpr Site list_saves_call {
        "48 83 EC 20 48 89 CA 48 83 C1 38 31 DB 48 83 C2 10 48 89 19 E8 ? ? ? ? 85 C0 0F 95 D0 48 83 C4 20 5B C3", 20};
    inline constexpr Site open_save_call {
        "8B 51 58 48 ? ? 4C 8D 49 10 4C 8D 41 5C 8B 49 50 E8 ? ? ? ? ? D2 85 C0 89 53 38 0F 95", 17};
}
