#include "hooks/driving_fov.hpp"
#include "logger.hpp"
#include "win32/image.hpp"

#include <array>
#include <atomic>
#include <utility>
#include <safetyhook/mid_hook.hpp>

namespace {
    using safetyhook::Context;
    using safetyhook::MidHook;
    using namespace hooks::driving_fov;
    std::array<MidHook, 4> installed;
    std::atomic<unsigned> context {no_request};
    thread_local std::uintptr_t selected {};

    void request(Context &ctx) {
        const auto id = static_cast<unsigned>(ctx.rsi);
        if (id < no_request) context.store(id, std::memory_order_relaxed);
    }

    void changed(Context &ctx) {
        const auto *event = reinterpret_cast<const unsigned *>(ctx.rdx + 0x38);
        if (event[1] == 1 && event[0] < no_request) context.store(event[0], std::memory_order_relaxed);
    }

    // Use the normal unrestricted limits for this calculation only. The
    // slider, aspect conversion, speed changes and final 150 degree cap stay native.
    void horizontal(Context &ctx) {
        selected = 0;
        const auto mode = context.load(std::memory_order_relaxed);
        auto &limit = ctx.xmm1.f32[0];
        if (!limited(mode, limit, *reinterpret_cast<const float *>(ctx.rdi + 0x80))) return;
        selected = ctx.rdi;
        limit = 180.f;
    }

    void vertical(Context &ctx) {
        if (std::exchange(selected, 0) == ctx.rdi) ctx.xmm1.f32[0] = 180.f;
    }
}

void hooks::install_driving_fov(HMODULE engine) noexcept {
    auto logger = log::get("hooks.driving_fov");
    if (!win32::supported_engine(engine)) return logger->warn("Unsupported build. Keeping original driving FOV.");
    const bool ubi = win32::ubisoft(engine);
    auto *base = reinterpret_cast<unsigned char *>(engine);
    struct Site {
        int rva;
        void (*callback)(Context &);
        std::array<unsigned char, 16> bytes;
    };
    // Install the horizontal hook last so the two limits always change together.
    const Site sites[] {
        ubi ? Site{0x8FBA26, request, {0x41,0xBD,1,0,0,0,0x83,0xFE,0x6E,0x74,0x1F,0x84,0xC0,0x75,0x16,0x48}}
            : Site{0x52EC39D, request, {0x41,0xBD,0x0F,0xA2,0xC3,0x90,0x83,0xFE,0x6E,0x45,0x8D,0xAD,0xF2,0x5D,0x3C,0x6F}},
        {win32::plus(engine) ? 0xAA8E2B0 : ubi ? 0x84D25D0 : 0x5BFAA40, changed,
         {0x48,0x89,0x5C,0x24,8,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57}},
        ubi ? Site{0x18CB641, vertical, {0xF3,0x0F,0x59,0x0D,0xB7,0x1C,0xC5,1,0xF3,0x41,0x0F,0x59,0xC1,0x0F,0x2F,0xC1}}
            : Site{0x66388A9, vertical, {0xF3,0x0F,0x59,0x0D,0x4F,0x4A,0xEE,0xFC,0xF3,0x41,0x0F,0x59,0xC1,0x0F,0x2F,0xC1}},
        ubi ? Site{0x18CB616, horizontal, {0xF3,0x0F,0x59,0x0D,0xE2,0x1C,0xC5,1,0x0F,0x2F,0xC1,0x72,3,0x0F,0x28,0xC1}}
            : Site{0x663887E, horizontal, {0xF3,0x0F,0x59,0x0D,0x7A,0x4A,0xEE,0xFC,0x0F,0x2F,0xC1,0x72,3,0x0F,0x28,0xC1}},
    };
    for (const auto &site : sites) {
        if (!win32::readable(base + site.rva, site.bytes.size()) ||
            std::memcmp(base + site.rva, site.bytes.data(), site.bytes.size()))
            return logger->warn("Driving FOV signature mismatch at {:x}", site.rva);
    }
    decltype(installed) pending;
    for (size_t i = 0; i < pending.size(); ++i) {
        auto hook = MidHook::create(base + sites[i].rva, sites[i].callback);
        if (!hook) return logger->warn("Cannot install driving FOV hook at {:x}", sites[i].rva);
        pending[i] = std::move(*hook);
    }
    installed = std::move(pending);
    logger->info("Driving FOV fix enabled");
}
