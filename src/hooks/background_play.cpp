#include "hooks/background_play.hpp"
#include "logger.hpp"
#include "win32/image.hpp"

void hooks::install_background_play(HMODULE engine) noexcept {
    auto logger = log::get("hooks.background_play");
    // Route an inactive window to the existing auto-pause cleanup at 54AC1C3.
    // Simply falling through still pauses via the renderer check. Leave the
    // real focus state and the focused renderer path intact.
    constexpr unsigned char signature[] {
        0x48,0x8B,0x05,0x0F,0x77,0xB6,0xFE,0x80,0x78,0x2D,0x00,0x74,0x09,
        0xE8,0x04,0x62,0x94,0x01,0x84,0xC0,0x74,0x73};
    auto *site = reinterpret_cast<unsigned char *>(engine) + 0x54AC13A;
    if (!win32::matches_build(engine, 0x59774D30, 0xC0B3000) ||
        !win32::readable(site, sizeof signature) || std::memcmp(site, signature, sizeof signature)) {
        logger->warn("Unsupported build or focus signature mismatch. Leaving pause behavior unchanged.");
        return;
    }
    auto *displacement = site + 12;
    DWORD old {}, ignored {};
    if (!VirtualProtect(displacement, 1, PAGE_EXECUTE_READWRITE, &old)) {
        logger->warn("Failed to patch focus check.");
        return;
    }
    *displacement = 0x7C;
    if (!VirtualProtect(displacement, 1, old, &ignored))
        logger->warn("Failed to restore focus check page protection.");
    FlushInstructionCache(GetCurrentProcess(), displacement, 1);
    logger->info("Automatic pause on focus loss disabled");
}
