#include "hooks/ultrawide.hpp"
#include "logger.hpp"
#include "game/control_sites.hpp"

#include <atomic>
#include <cmath>
#include <utility>
#include <safetyhook/mid_hook.hpp>

namespace {
    using safetyhook::MidHook;
    constexpr float reference = 16.f / 9.f;
    std::atomic<float> aspect {reference};
    std::uintptr_t check_video {};
    MidHook dimensions, viewport, camera;

    void capture_dimensions(safetyhook::Context &ctx) {
        // Width has already been converted. EDI is the height used by the next divide.
        const auto height = static_cast<unsigned>(ctx.rdi);
        const float ratio = height ? ctx.xmm2.f32[0] / static_cast<float>(height) : reference;
        aspect.store(ratio, std::memory_order_relaxed);
    }

    void expand_viewport(safetyhook::Context &ctx) {
        // Skip only the cinematic crop. Keep the separate +135h override.
        if (aspect.load(std::memory_order_relaxed) > reference) ctx.rip = check_video;
    }

    void expand_camera(safetyhook::Context &ctx) {
        const float ratio = aspect.load(std::memory_order_relaxed);
        if (!(ratio > reference)) return;
        const auto *flags = reinterpret_cast<const unsigned char *>(ctx.rax);
        if (!flags[0x133] || !flags[0x134]) return;
        // Preserve the vertical angle of the original 16:9 shot.
        auto &angle = ctx.xmm8.f32[0];
        angle = 2.f * std::atan(std::tan(angle * 0.5f) * (ratio / reference));
    }
}

void hooks::install_ultrawide(HMODULE engine) noexcept {
    auto logger = log::get("hooks.ultrawide");
    if (GetModuleHandleW(L"WD2UltrawideRose.asi")) {
        logger->warn("Rose's Ultrawide Fix already loaded. Keeping existing framing.");
        return;
    }
    auto *size = game::find(engine, game::wide_size);
    auto *crop = game::find(engine, game::wide_crop);
    auto *fov = game::find(engine, game::wide_lens);
    // The two flag checks must branch to the same fallback.
    if (!size || !crop || !fov || (fov[15] != 5 && fov[15] != 6) || fov[7] != fov[15] + 8) {
        logger->warn("Ultrawide signature mismatch. Keeping original framing.");
        return;
    }
    check_video = reinterpret_cast<std::uintptr_t>(crop + 9);
    // Install the producer last so neither consumer can activate on a partial install.
    auto view = MidHook::create(crop, expand_viewport);
    auto lens = MidHook::create(fov, expand_camera);
    if (view && lens) {
        if (auto source = MidHook::create(size, capture_dimensions)) {
            viewport = std::move(*view);
            camera = std::move(*lens);
            dimensions = std::move(*source);
            logger->info("Ultrawide cutscene correction installed");
            return;
        }
    }
    logger->warn("Cannot install ultrawide hooks. Keeping original framing.");
}
