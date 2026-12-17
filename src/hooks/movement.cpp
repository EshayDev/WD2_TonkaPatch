#include "hooks/movement.hpp"
#include "hooks/movement_policy.hpp"
#include "logger.hpp"
#include "win32/image.hpp"

#include <atomic>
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
        auto *base = reinterpret_cast<unsigned char *>(engine);
        const bool ubi = win32::ubisoft(engine);
        constexpr unsigned char frame[] {
            0x48,0x89,0xE0,0xF3,0x0F,0x11,0x48,0x10,0x55,0x53,0x56,0x57,0x41,0x56,0x41,0x57,
            0x48,0x8D,0x68,0xB8,0x48,0x81,0xEC,0x18,0x01,0x00,0x00};
        constexpr unsigned char offset[] {
            0xF3,0x0F,0x10,0x05,0xA4,0x7A,0x74,0xFE,
            0xF3,0x0F,0x59,0xC8,0xF3,0x0F,0x59,0xD0,0xF3,0x0F,0x59,0xF0,
            0xF3,0x0F,0x58,0x88,0xB8,0x00,0x00,0x00};
        constexpr unsigned char ubi_frame[] {
            0x48,0x8B,0xC4,0xF3,0x0F,0x11,0x48,0x10,0x55,0x53,0x56,0x57,0x41,0x56,0x41,0x57,
            0x48,0x8D,0x68,0xB8,0x48,0x81,0xEC,0x18,0x01,0x00,0x00};
        constexpr unsigned char ubi_offset[] {
            0xF3,0x0F,0x10,0x05,0xBF,0xC4,0x0F,0x03,
            0xF3,0x0F,0x59,0xC8,0xF3,0x0F,0x59,0xD0,0xF3,0x0F,0x59,0xF0,
            0xF3,0x0F,0x58,0x88,0xB8,0x00,0x00,0x00};
        auto *site = base + (ubi ? 0x41B0C5 : 0x4DCFAE0);
        if (std::memcmp(base + (ubi ? 0x41A44C : 0x4DCEE24), ubi ? ubi_frame : frame, sizeof frame) ||
            std::memcmp(site, ubi ? ubi_offset : offset, sizeof offset)) return false;
        auto hook = MidHook::create(site + 8, scale_strafe);
        if (!hook) return false;
        strafe = std::move(*hook);
        return true;
    }
}

void hooks::install_movement(HMODULE engine) noexcept {
    auto logger = log::get(channel);
    if (!win32::supported_engine(engine)) {
        logger->warn("Unsupported build, skipping strafe correction.");
        return;
    }
    if (install_strafe(engine))
        logger->info("Frame-time strafe correction ready");
    else
        logger->warn("Strafe signature mismatch or hook failure. Leaving movement unchanged.");
}
