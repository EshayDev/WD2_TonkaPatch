#include "hooks/background_play.hpp"
#include "logger.hpp"
#include "win32/image.hpp"

void hooks::install_background_play(HMODULE engine) noexcept {
    auto logger = log::get("hooks.background_play");
    // Route an inactive window to the renderer branch's auto-pause cleanup.
    // Simply falling through still pauses via the renderer check. Leave the
    // real focus state and the focused renderer path intact.
    constexpr unsigned char signature[] {
        0x48,0x8B,0x05,0x0F,0x77,0xB6,0xFE,0x80,0x78,0x2D,0x00,0x74,0x09,
        0xE8,0x04,0x62,0x94,0x01,0x84,0xC0,0x74,0x73};
    constexpr unsigned char ubi_signature[] {
        0x48,0x8B,0x05,0x7F,0x2A,0x4C,0xFC,0x80,0x78,0x2D,0x00,0x74,0x09,
        0xE8,0x04,0xDB,0x4C,0xFA,0x84,0xC0,0x74,0x72};
    constexpr unsigned char plus_signature[] {
        0x48,0x8B,0x05,0x3F,0xE2,0x68,0xFB,0x80,0x78,0x2D,0x00,0x74,0x09,
        0xE8,0xC4,0x92,0x69,0xF9,0x84,0xC0,0x74,0x72};
    const bool ubi = win32::ubisoft(engine);
    const bool plus = win32::plus(engine);
    auto *site = reinterpret_cast<unsigned char *>(engine) + (plus ? 0x898560A : ubi ? 0x7B50DCA : 0x54AC13A);
    if (!win32::supported_engine(engine) ||
        !win32::readable(site, sizeof signature) ||
        std::memcmp(site, plus ? plus_signature : ubi ? ubi_signature : signature, sizeof signature)) {
        logger->warn("Unsupported build or focus signature mismatch. Leaving pause behavior unchanged.");
        return;
    }
    auto *displacement = site + 12;
    DWORD old {}, ignored {};
    if (!VirtualProtect(displacement, 1, PAGE_EXECUTE_READWRITE, &old)) {
        logger->warn("Failed to patch focus check.");
        return;
    }
    *displacement = ubi ? 0x7B : 0x7C;
    if (!VirtualProtect(displacement, 1, old, &ignored))
        logger->warn("Failed to restore focus check page protection.");
    FlushInstructionCache(GetCurrentProcess(), displacement, 1);
    logger->info("Automatic pause on focus loss disabled");
}
