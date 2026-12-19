#pragma once

#include "win32/image.hpp"
#include <initializer_list>

namespace hooks {
    struct StickFilter {
        bool init(HMODULE engine) noexcept {
            *this = {};
            if (!win32::supported_engine(engine)) return false;
            const bool ubi = win32::ubisoft(engine), plus = win32::plus(engine);
            auto *base = reinterpret_cast<unsigned char *>(engine);
            const auto zone = plus ? 0xD246970 : ubi ? 0xADB9660 : 0x685FC30;
            const auto curve = plus ? 0xD245FB0 : ubi ? 0xADB9430 : 0x685FB30;
            const unsigned char helper[] {0x40,0x53,0x48,0x83,0xEC,0x70,0xF3,0x0F,0x10,0x41,4,0x0F,0x29};
            for (int rva : {zone, curve}) {
                auto *entry = base + rva;
                if (!win32::readable(entry, 16) || std::memcmp(entry, helper + !ubi, sizeof helper - !ubi) ||
                    entry[sizeof helper - !ubi] != (rva == zone ? 0x7C : 0x74)) {
                    mismatch = rva;
                    return false;
                }
            }
            radial = reinterpret_cast<decltype(radial)>(base + zone);
            response = reinterpret_cast<decltype(response)>(base + curve);
            return true;
        }

        int mismatch_rva() const noexcept { return mismatch; }

        // Keep the caller's axis order. Pass the dead zone as a fraction.
        void apply(float *pair, float zone, float exponent) const {
            if (!radial || !response) return;
            radial(pair, zone, 0.f, 45.f);
            response(pair, exponent, .92f);
        }

    private:
        int mismatch {};
        void (*radial)(float *, float, float, float) {};
        void (*response)(float *, float, float) {};
    };
} // namespace hooks
