#include "hooks/driving_fov.hpp"
#include "hooks/texture_streaming.hpp"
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
    std::array<MidHook, 5> installed;
    hooks::AutoCenter policy {};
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

    void follow(Context &ctx) {
        if (!policy.disabled(context.load(std::memory_order_relaxed))) return;
        // The game combines FollowPitch and FollowYaw into this local flag.
        // Take its no-follow path without editing shared camera definitions.
        auto &enabled = *reinterpret_cast<unsigned char *>(ctx.rsp + 0x46);
        if (enabled == 1 && !(ctx.r12 & 0xff)) enabled = 0;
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

void hooks::install_camera_context(HMODULE engine, bool fov, AutoCenter center, unsigned batch_limit) noexcept {
    auto logger = log::get("hooks.camera_context");
    if (!win32::supported_engine(engine)) return logger->warn("Unsupported build. Keeping original camera behavior.");
    const bool ubi = win32::ubisoft(engine);
    auto *base = reinterpret_cast<unsigned char *>(engine);
    struct Site {
        int rva;
        void (*callback)(Context &);
        std::array<unsigned char, 16> bytes;
    };
    // All three features track the same camera transitions. Install the horizontal
    // hook after the vertical one so the two limits always change together.
    const Site sites[] {
        ubi ? Site{0x8FBA26, request, {0x41,0xBD,1,0,0,0,0x83,0xFE,0x6E,0x74,0x1F,0x84,0xC0,0x75,0x16,0x48}}
            : Site{0x52EC39D, request, {0x41,0xBD,0x0F,0xA2,0xC3,0x90,0x83,0xFE,0x6E,0x45,0x8D,0xAD,0xF2,0x5D,0x3C,0x6F}},
        {win32::plus(engine) ? 0xAA8E2B0 : ubi ? 0x84D25D0 : 0x5BFAA40, changed,
         {0x48,0x89,0x5C,0x24,8,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57}},
        ubi ? Site{0x18CB641, vertical, {0xF3,0x0F,0x59,0x0D,0xB7,0x1C,0xC5,1,0xF3,0x41,0x0F,0x59,0xC1,0x0F,0x2F,0xC1}}
            : Site{0x66388A9, vertical, {0xF3,0x0F,0x59,0x0D,0x4F,0x4A,0xEE,0xFC,0xF3,0x41,0x0F,0x59,0xC1,0x0F,0x2F,0xC1}},
        ubi ? Site{0x18CB616, horizontal, {0xF3,0x0F,0x59,0x0D,0xE2,0x1C,0xC5,1,0x0F,0x2F,0xC1,0x72,3,0x0F,0x28,0xC1}}
            : Site{0x663887E, horizontal, {0xF3,0x0F,0x59,0x0D,0x7A,0x4A,0xEE,0xFC,0x0F,0x2F,0xC1,0x72,3,0x0F,0x28,0xC1}},
        {ubi ? 0x8CC662 : 0x52BB92B, follow,
         {0x44,0x38,0x64,0x24,0x46,0x0F,0x84,static_cast<unsigned char>(ubi ? 2 : 0x1B),4,0,0,0x40,0x84,0xF6,0x0F,0x85}},
    };
    decltype(installed) pending;
    const auto install = [&](size_t i, const char *name) {
        const auto &site = sites[i];
        auto *address = base + site.rva;
        if (!win32::readable(address, site.bytes.size()) ||
            std::memcmp(address, site.bytes.data(), site.bytes.size())) {
            logger->warn("{} signature mismatch at {:x}", name, site.rva);
            return false;
        }
        auto hook = MidHook::create(address, site.callback);
        if (!hook) {
            logger->warn("Cannot install {} hook at {:x}", name, site.rva);
            return false;
        }
        pending[i] = std::move(*hook);
        return true;
    };
    if (!install(0, "Camera context") || !install(1, "Camera context")) return;
    if (fov) {
        if (install(2, "Driving FOV") && install(3, "Driving FOV"))
            logger->info("Driving FOV fix enabled");
        else
            pending[2] = MidHook{};
    }
    policy = center;
    if ((center.on_foot || center.driving) && install(4, "Auto-centering"))
        logger->info("Disable camera auto-centering: on foot {}, driving {}", center.on_foot, center.driving);
    const bool pacing = batch_limit && texture_streaming::install(engine, context, batch_limit);
    if (!pending[3] && !pending[4] && !pacing) return;
    installed = std::move(pending);
}
