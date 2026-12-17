#include "hooks/intro_skip.hpp"

#include <iterator>
#include <span>

#include "win32/image.hpp"

auto hooks::install_intro_skip(HMODULE engine) noexcept -> const char * {
    if (!win32::supported_engine(engine)) {
        return "Intro Skip: unsupported engine build";
    }

    // CPlayVideoIntro, CPlayNvidiaLogo and CDriverLegalPrepareLoadingScreenOperation
    // each have a native "complete now" path before starting asynchronous work.
    struct Gate {
        DWORD         rva;
        unsigned char signature[16];
    };
    constexpr Gate steam[] {
        {0x550D605,
         {0xE8,
          0x26,
          0xF7,
          0x2A,
          0x00,
          0x84,
          0xC0,
          0x75,
          0x08,
          0xE8,
          0x5D,
          0x0F,
          0x3B,
          0x01,
          0xEB,
          0x53}},
        {0x550D567,
         {0xE8,
          0xC4,
          0xF7,
          0x2A,
          0x00,
          0x84,
          0xC0,
          0x75,
          0x0B,
          0xE8,
          0xFB,
          0x0F,
          0x3B,
          0x01,
          0xEB,
          0x5A}},
        {0x550B23A,
         {0xE8,
          0xF1,
          0x1A,
          0x2B,
          0x00,
          0x84,
          0xC0,
          0x75,
          0x0C,
          0xE8,
          0x28,
          0x33,
          0x3B,
          0x01,
          0xEB,
          0x57}},
    };
    constexpr Gate ubisoft[] {
        {0xAFED7F, {0xE8, 0xBC, 0xD3, 0x28, 0x00, 0x84, 0xC0, 0x75,
                    0x07, 0xE8, 0xF3, 0xC3, 0x02, 0x01, 0xEB, 0x52}},
        {0xAFCB0F, {0xE8, 0x2C, 0xF6, 0x28, 0x00, 0x84, 0xC0, 0x75,
                    0x07, 0xE8, 0x63, 0xE6, 0x02, 0x01, 0xEB, 0x52}},
    };
    auto *base = reinterpret_cast<unsigned char *>(engine);
    const bool ubi = win32::ubisoft(engine);
    const std::span<const Gate> gates = ubi ? std::span<const Gate>(ubisoft)
                                            : std::span<const Gate>(steam);
    // Ubisoft's Nvidia method has no inline gate. Both virtual methods return
    // the same completion result, and the skipped intro never dereferences this.
    auto **logo  = reinterpret_cast<unsigned char **>(base + 0x367F9D8);
    auto **intro = reinterpret_cast<unsigned char **>(base + 0x367F938);
    if (ubi && (!win32::readable(logo, sizeof(*logo)) || *logo != base + 0xAFECD0 ||
                !win32::readable(intro, sizeof(*intro)) || *intro != base + 0xAFED68)) {
        return "Intro Skip: startup method mismatch";
    }
    for (const auto &gate : gates) {
        if (!win32::readable(base + gate.rva, sizeof(gate.signature)) ||
            std::memcmp(base + gate.rva, gate.signature, sizeof(gate.signature))) {
            return "Intro Skip: startup signature mismatch";
        }
    }
    // Acquire all sites before writing. Two share a page, so restore in reverse order.
    DWORD       previous[std::size(steam)] {};
    DWORD       logo_protection {};
    if (ubi && !VirtualProtect(logo, sizeof(*logo), PAGE_READWRITE, &logo_protection)) {
        return "Intro Skip: cannot write logo method";
    }
    std::size_t count = 0;
    for (const auto &gate : gates) {
        if (!VirtualProtect(base + gate.rva + 7, 2, PAGE_EXECUTE_READWRITE, &previous[count])) {
            break;
        }
        ++count;
    }
    const bool ready = count == std::size(gates);
    bool       ok    = true;
    if (ready) {
        for (const auto &gate : gates) {
            // NOP the JNE to the playback path, preserving the engine's normal completion result.
            auto *branch = base + gate.rva + 7;
            branch[0] = branch[1] = 0x90;
            ok &= FlushInstructionCache(GetCurrentProcess(), branch, 2) != FALSE;
        }
        if (ubi) {
            *logo = *intro;
        }
    }
    while (count) {
        DWORD ignored {};
        --count;
        ok &= VirtualProtect(base + gates[count].rva + 7, 2, previous[count], &ignored) != FALSE;
    }
    if (ubi) {
        DWORD ignored {};
        ok &= VirtualProtect(logo, sizeof(*logo), logo_protection, &ignored) != FALSE;
    }
    if (!ok) {
        return "Intro Skip: cache flush or protection restore failed";
    }
    return ready ? "Intro Skip: startup videos and epilepsy warning disabled"
                 : "Intro Skip: cannot write startup gates";
}
