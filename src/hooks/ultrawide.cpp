#include "hooks/ultrawide.hpp"
#include "logger.hpp"
#include "win32/image.hpp"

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
    if (!win32::supported_engine(engine) || GetModuleHandleW(L"WD2UltrawideRose.asi")) {
        logger->warn("Unsupported build or Rose's Ultrawide Fix already loaded. Keeping existing framing.");
        return;
    }
    const bool ubi = win32::ubisoft(engine), plus = win32::plus(engine);
    auto *base = reinterpret_cast<unsigned char *>(engine);
    auto *size = base + (plus ? 0xF0C2F61 : ubi ? 0xC7D7521 : 0x6DE7F71);
    auto *crop = base + (plus ? 0xEDD2B84 : ubi ? 0xC1F95C4 : 0x6D297E0);
    auto *fov = base + (ubi ? 0x18CB4B5 : 0x6638713);
    constexpr unsigned char size_code[] {
        0xF3,0x48,0x0F,0x2A,0xD3,0x48,0x8B,0x5C,0x24,0x30,0xF3,0x48,0x0F,0x2A,0xCF,
        0xF3,0x0F,0x5E,0xD1,0xF3,0x0F,0x59,0xC2};
    constexpr unsigned char crop_code[] {
        0x40,0x84,0xFF,0x74,0x09,0x44,0x38,0xAD,0x50,0x09,0,0,0x75,0x0D,
        0x44,0x38,0xA8,0x35,0x01,0,0,0x0F,0x84};
    const unsigned char fov_code[] {
        0x38,0x98,0x33,0x01,0,0,0x74,static_cast<unsigned char>(ubi ? 0x0D : 0x0E),
        0x38,0x98,0x34,0x01,0,0,0x74,static_cast<unsigned char>(ubi ? 5 : 6),0x40,0xB6,1};
    const auto matches = [](auto *address, const auto &code) {
        return win32::readable(address, sizeof code) && !std::memcmp(address, code, sizeof code);
    };
    if (!matches(size - 5, size_code) || !matches(crop - 5, crop_code) || !matches(fov, fov_code)) {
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
