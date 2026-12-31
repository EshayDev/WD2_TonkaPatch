#include "hooks/movement.hpp"
#include "hooks/movement_policy.hpp"
#include "logger.hpp"
#include "game/control_sites.hpp"

#include <atomic>
#include <cstring>
#include <utility>
#include <safetyhook/mid_hook.hpp>

namespace {
    using namespace hooks::movement;
    using safetyhook::MidHook;
    constexpr auto channel = "hooks.movement";

    MidHook strafe;

    void scale_strafe(safetyhook::Context &ctx) {
        // The prologue saves dt (xmm1) at entry RSP+10h and sets RBP to
        // entry RSP-48h. Use this call's dt even on nested worker jobs.
        float dt;
        std::memcpy(&dt, reinterpret_cast<const void *>(ctx.rbp + 0x58), sizeof dt);
        const float scale = strafe_scale(dt);
        if (scale == 1.f) return;
        // Only the three side-offset multiplies consume this 0.5 coefficient.
        ctx.xmm0.f32[0] *= scale;
        static std::atomic_flag reported {};
        if (!reported.test(std::memory_order_relaxed) && !reported.test_and_set())
            log::get(channel)->info("Strafe correction active: {:.2f} ms, scale {:.3f}", dt * 1000, scale);
    }

    bool install_strafe(HMODULE engine) {
        auto *frame = game::find(engine, game::strafe_frame);
        auto *site = game::find(engine, game::strafe_scale);
        // Both encodings must save RSP in RAX before spilling dt.
        if (!frame || !site || !((frame[1] == 0x89 && frame[2] == 0xE0) ||
                                 (frame[1] == 0x8B && frame[2] == 0xC4))) return false;
        auto hook = MidHook::create(site, scale_strafe);
        if (!hook) return false;
        strafe = std::move(*hook);
        return true;
    }
}

void hooks::install_movement(HMODULE engine) noexcept {
    auto logger = log::get(channel);
    if (install_strafe(engine))
        logger->info("Frame-time strafe correction ready");
    else
        logger->warn("Strafe signature mismatch or hook failure. Leaving movement unchanged.");
}
