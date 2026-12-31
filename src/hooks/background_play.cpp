#include "hooks/background_play.hpp"
#include "logger.hpp"
#include "game/control_sites.hpp"

void hooks::install_background_play(HMODULE engine) noexcept {
    auto logger = log::get("hooks.background_play");
    // Route an inactive window to the renderer branch's auto-pause cleanup.
    // Simply falling through still pauses via the renderer check. Leave the
    // real focus state and the focused renderer path intact.
    auto *displacement = game::find(engine, game::focus_pause);
    if (!displacement || (displacement[9] != 0x72 && displacement[9] != 0x73)) {
        logger->warn("Focus signature mismatch. Leaving pause behavior unchanged.");
        return;
    }
    DWORD old {}, ignored {};
    if (!VirtualProtect(displacement, 1, PAGE_EXECUTE_READWRITE, &old)) {
        logger->warn("Failed to patch focus check.");
        return;
    }
    // Both short branches should land on the same cleanup block.
    *displacement = static_cast<BYTE>(9 + displacement[9]);
    if (!VirtualProtect(displacement, 1, old, &ignored))
        logger->warn("Failed to restore focus check page protection.");
    FlushInstructionCache(GetCurrentProcess(), displacement, 1);
    logger->info("Automatic pause on focus loss disabled");
}
