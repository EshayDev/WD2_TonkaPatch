#include "hooks/intro_skip.hpp"

#include <span>

#include "game/world_sites.hpp"
#include "win32/image.hpp"

auto hooks::install_intro_skip(HMODULE engine) noexcept -> const char * {
    // Ubisoft's logo runs through a thunk. Redirect its virtual method to
    // the skipped intro, which has the same result and never reads this.
    auto *intro = game::find(engine, game::video_intro_ubi);
    BYTE **logo {};
    BYTE *branches[3] {};
    if (intro) {
        auto *table = game::find(engine, game::logo_table);
        auto *body  = game::find(engine, game::video_logo_ubi);
        if (!table || !body) return "Intro Skip: startup method mismatch";
        logo = reinterpret_cast<BYTE **>(game::world_relative(table) + 0x68);
        if (!win32::readable(logo, sizeof(*logo)) || !win32::readable(*logo, 5) ||
            **logo != 0xE9 || game::world_relative(*logo + 1) != body) {
            return "Intro Skip: startup method mismatch";
        }
        branches[0] = intro + 30;
        branches[1] = game::find(engine, game::video_legal_ubi);
    } else {
        branches[0] = game::find(engine, game::video_intro);
        branches[1] = game::find(engine, game::video_logo);
        branches[2] = game::find(engine, game::video_legal);
    }
    const std::span<BYTE *> gates(branches, intro ? 2 : 3);
    for (auto *gate : gates) {
        if (!gate) return "Intro Skip: startup signature mismatch";
    }
    // Acquire all sites before writing. Two share a page, so restore in reverse order.
    DWORD       previous[3] {};
    DWORD       logo_protection {};
    if (logo && !VirtualProtect(logo, sizeof(*logo), PAGE_READWRITE, &logo_protection)) {
        return "Intro Skip: cannot write logo method";
    }
    std::size_t count = 0;
    for (auto *branch : gates) {
        if (!VirtualProtect(branch, 2, PAGE_EXECUTE_READWRITE, &previous[count])) {
            break;
        }
        ++count;
    }
    const bool ready = count == std::size(gates);
    bool       ok    = true;
    if (ready) {
        for (auto *branch : gates) {
            // NOP the JNE to the playback path, preserving the engine's normal completion result.
            branch[0] = branch[1] = 0x90;
            ok &= FlushInstructionCache(GetCurrentProcess(), branch, 2) != FALSE;
        }
        if (logo) {
            *logo = intro;
        }
    }
    while (count) {
        DWORD ignored {};
        --count;
        ok &= VirtualProtect(gates[count], 2, previous[count], &ignored) != FALSE;
    }
    if (logo) {
        DWORD ignored {};
        ok &= VirtualProtect(logo, sizeof(*logo), logo_protection, &ignored) != FALSE;
    }
    if (!ok) {
        return "Intro Skip: cache flush or protection restore failed";
    }
    return ready ? "Intro Skip: startup videos and epilepsy warning disabled"
                 : "Intro Skip: cannot write startup gates";
}
