#include "game/addresses.hpp"
#include <array>
#include <cstdio>

int wmain(int argc, wchar_t **argv) {
    if (argc != 2) return 1;
    const auto engine = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!engine) return 2;
    auto *base = reinterpret_cast<BYTE *>(engine);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
    // Reference addresses are test oracles only, never production fallbacks.
    const auto stamp = nt->FileHeader.TimeDateStamp;
    if (stamp != 0x59774D30 && stamp != 0x5D5FF129 && stamp != 0x5D7640FC) return 3;
    const auto expected = stamp == 0x59774D30
        ? std::array{0x8443B10, 0x8443C98, 0x8443D48, 0x8443D58}
        : std::array{0x34FBA30, 0x34FBB48, 0x34FBBE8, 0x34FBBD8};
    constexpr std::array sites{game::create_device_call, game::start_call,
                               game::list_saves_call, game::open_save_call};
    for (size_t i = 0; i < sites.size(); ++i) {
        if (game::import_slot(engine, sites[i]) != reinterpret_cast<void **>(base + expected[i])) {
            std::printf("Unexpected import location for site %zu\n", i);
            return 4;
        }
    }
    if (game::find(engine, {"CC CC", 0}) || game::find(engine, {"? ?", 0}) ||
        game::find(engine, {"48 QQ", 0}) || game::find(engine, {"48 89", 2})) return 5;
    return 0;
}
