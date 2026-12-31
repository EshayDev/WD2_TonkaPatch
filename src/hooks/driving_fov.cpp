#include "hooks/driving_fov.hpp"
#include "hooks/texture_streaming.hpp"
#include "logger.hpp"
#include "game/control_sites.hpp"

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
    struct Site {
        game::Site signature;
        void (*callback)(Context &);
    };
    // All three features track the same camera transitions. Install the horizontal
    // hook after the vertical one so the two limits always change together.
    const Site sites[] {
        {game::camera_request, request},
        {game::camera_changed, changed},
        {game::camera_vertical, vertical},
        {game::camera_horizontal, horizontal},
        {game::camera_follow, follow},
    };
    decltype(installed) pending;
    const auto install = [&](size_t i, const char *name) {
        const auto &site = sites[i];
        auto *address = game::find(engine, site.signature);
        if (!address) {
            logger->warn("{} signature mismatch", name);
            return false;
        }
        auto hook = MidHook::create(address, site.callback);
        if (!hook) {
            logger->warn("Cannot install {} hook", name);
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
