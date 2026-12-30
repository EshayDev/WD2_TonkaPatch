#include "hooks/dlss_camera.hpp"
#include "hooks/dlss.hpp"
#include "hooks/proxy_present.hpp"
#include <mutex>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>

#include <safetyhook/mid_hook.hpp>

#include "logger.hpp"
#include "win32/image.hpp"

namespace {
    using hooks::dlss_camera::Jitter;
    using safetyhook::Context;
    using safetyhook::MidHook;

    // Written by the viewport job and read by the render thread.
    std::atomic<Jitter> published {};
    std::atomic<bool> resolving {}, cut {};
    std::mutex view_lock;
    hooks::dlss_camera::View view {};
    thread_local bool main_view {};
    static_assert(std::atomic<Jitter>::is_always_lock_free);

    float    scaling_factor = 1;
    std::atomic<bool> native_fallback {};
    std::atomic<bool> filtering {};
    unsigned phases         = 8;

    template<class T>
    T &at(std::uintptr_t base, std::ptrdiff_t offset) {
        return *reinterpret_cast<T *>(base + offset);
    }

    float halton(unsigned index, unsigned base) {
        float result = 0, fraction = 1;
        for (; index; index /= base) {
            fraction /= static_cast<float>(base);
            result += fraction * static_cast<float>(index % base);
        }
        return result;
    }

    // xmm0 holds OutputScalingFactor, the reciprocal of the menu's Pixel Density.
    // Replacing the value here leaves the player's saved setting alone.
    void set_density(Context &ctx) {
        if (!filtering.load()) ctx.xmm0.f32[0] = native_fallback.load() ? 1.f : scaling_factor;
    }

    // About to build the scene camera. The UI camera is built earlier and stays
    // unjittered. rdx = camera, r8 = viewport size in render pixels,
    // r14 = scene viewport, rsi = its persistent state.
    void jitter_scene(Context &ctx) {
        main_view = false;
        const auto viewport = ctx.r14;
        // Leave render-to-texture views and partial back-buffer views alone.
        if (at<void *>(viewport, 0xC8) || std::abs(at<float>(viewport, 0x08)) > 0.001f ||
            std::abs(at<float>(viewport, 0x0C)) > 0.001f ||
            std::abs(at<float>(viewport, 0x10) - 1) > 0.001f ||
            std::abs(at<float>(viewport, 0x14) - 1) > 0.001f) {
            return;
        }
        const float width = at<float>(ctx.r8, 0), height = at<float>(ctx.r8, 4);
        const bool  orthographic = at<int>(ctx.rbp, -0x58) != 0;
        const bool  temporal_filtering = at<bool>(ctx.rbp, 0x948);
        if (!orthographic && filtering.exchange(temporal_filtering) != temporal_filtering && temporal_filtering)
            log::get()->warn("Temporal Filtering is enabled. Leaving resolution and jitter to the game.");
        cut.store(at<unsigned>(ctx.rsi, 0x1598) == 0);
        if (orthographic || temporal_filtering || !(width > 0) || !(height > 0)) {
            published.store({});
            if (proxy_present::wants_inputs() || hooks::dlss::method == hooks::dlss::Method::fsr) {
                std::scoped_lock lock(view_lock);
                view = {};
            }
            return;
        }

        const unsigned index = at<unsigned>(ctx.rsi, 0x1570) % phases + 1;
        const Jitter   jitter {halton(index, 2) - 0.5f, halton(index, 3) - 0.5f};
        published.store(jitter);
        main_view = proxy_present::wants_inputs() || hooks::dlss::method == hooks::dlss::Method::fsr;
        if (!resolving.load() || hooks::dlss::method == hooks::dlss::Method::off || native_fallback.load()) return;
        // The camera takes fractions of the viewport, with +y up.
        at<float>(ctx.rdx, 0x404) = jitter.x / width;
        at<float>(ctx.rdx, 0x408) = -jitter.y / height;
        // The SMAA T2x flag. From here on it only makes the engine apply this
        // frame's jitter to the previous projection, which cancels it from motion.
        at<bool>(ctx.rbp, 0x940) = true;
    }

    // BuildCamera has populated the row-vector VP. Remove the projection's
    // subpixel offset and transpose to the column-vector convention used by FG.
    void capture_view(Context &ctx) {
        if (!std::exchange(main_view, false)) return;
        const auto camera = ctx.rbp + 0x50;
        const auto &matrix = at<float[16]>(camera, 0x180);
        const auto &projection = at<float[16]>(camera, 0xC0);
        if (std::abs(projection[11]) < 0.99f) return;
        std::scoped_lock lock(view_lock);
        for (unsigned r = 0; r < 4; ++r) {
            const float offset = r < 2 ? projection[8+r] / projection[11] : 0;
            for (unsigned i = 0; i < 4; ++i)
                view.matrix[4*r+i] = matrix[4*i+r] - offset * matrix[4*i+3];
        }
        view.jitter = published.load();
        view.cut = cut.load();
    }
}

hooks::dlss_camera::View hooks::dlss_camera::snapshot() noexcept {
    std::scoped_lock lock(view_lock);
    return view;
}

Jitter hooks::dlss_camera::current() noexcept {
    return published.load();
}

void hooks::dlss_camera::set_resolving(bool active) noexcept {
    resolving.store(active);
}

void hooks::dlss_camera::set_native(bool fallback) noexcept {
    native_fallback.store(fallback);
    resolving.store(false);
}

bool hooks::dlss_camera::camera_cut() noexcept {
    return cut.load();
}

bool hooks::dlss_camera::install(HMODULE engine, float ratio) noexcept {
    if (!(ratio > 0 && ratio <= 1) || !win32::supported_engine(engine)) {
        log::get()->warn("Unsupported engine or render ratio {}; leaving the camera unchanged", ratio);
        return false;
    }
    // clang-format off
    // call GetOutputScalingFactor; cmp [rbx+0x1C8F], r15b; jne
    constexpr unsigned char density[] {
        0xe8, 0xde, 0x71, 0xb9, 0xff, 0x44, 0x38, 0xbb, 0x8f, 0x1c, 0x00, 0x00, 0x75, 0x78
    };
    constexpr unsigned char ubi_density[] {
        0xe8, 0xa9, 0x37, 0x8b, 0xf5, 0x44, 0x38, 0xbb, 0x8f, 0x1c, 0x00, 0x00, 0x75, 0x72
    };
    constexpr unsigned char plus_density[] {
        0xe8, 0x79, 0xa1, 0xcc, 0xf2, 0x44, 0x38, 0xbb, 0x8f, 0x1c, 0x00, 0x00, 0x75, 0x72
    };
    // lea r8, [rbp+0x950]; lea rdx, [rbp+0x50]; lea rcx, [rbp-0x58]; movaps xmm3, xmm9; call BuildCamera
    constexpr unsigned char camera[] {
        0x4c, 0x8d, 0x85, 0x50, 0x09, 0x00, 0x00, 0x48, 0x8d, 0x55, 0x50, 0x48, 0x8d, 0x4d, 0xa8,
        0x41, 0x0f, 0x28, 0xd9, 0xe8, 0x23, 0x3f, 0xf4, 0xff
    };
    constexpr unsigned char ubi_camera[] {
        0x4c, 0x8d, 0x85, 0x50, 0x09, 0x00, 0x00, 0x48, 0x8d, 0x55, 0x50, 0x48, 0x8d, 0x4d, 0xa8,
        0x41, 0x0f, 0x28, 0xd9, 0xe8, 0xc9, 0xcd, 0xca, 0xf5
    };
    constexpr unsigned char plus_camera[] {
        0x4c, 0x8d, 0x85, 0x50, 0x09, 0x00, 0x00, 0x48, 0x8d, 0x55, 0x50, 0x48, 0x8d, 0x4d, 0xa8,
        0x41, 0x0f, 0x28, 0xd9, 0xe8, 0x09, 0x38, 0x0d, 0xf3
    };
    // cmp [rbp+0x948], r13b; jne; cmp [rbp+0x940], r13b; je
    constexpr unsigned char history[] {
        0x44, 0x38, 0xad, 0x48, 0x09, 0x00, 0x00, 0x75, 0x0d,
        0x44, 0x38, 0xad, 0x40, 0x09, 0x00, 0x00, 0x0f, 0x84, 0x8d, 0x00, 0x00, 0x00
    };
    // clang-format on
    auto      *base    = reinterpret_cast<unsigned char *>(engine);
    const auto matches = [base](std::uintptr_t rva, const auto &bytes) {
        return win32::readable(base + rva, sizeof(bytes)) &&
               !std::memcmp(base + rva, bytes, sizeof(bytes));
    };
    const bool ubi = win32::ubisoft(engine);
    const bool plus = win32::plus(engine);
    const auto density_site = plus ? 0xEEA46E2 : ubi ? 0xC2BB0B2 : 0x6D6F14D;
    const auto camera_site = plus ? 0xEDD2E6F : ubi ? 0xC1F98AF : 0x6D29AD5;
    const auto history_site = plus ? 0xEDD2FF9 : ubi ? 0xC1F9A39 : 0x6D29C5F;
    if (!matches(density_site, plus ? plus_density : ubi ? ubi_density : density) ||
        !matches(camera_site, plus ? plus_camera : ubi ? ubi_camera : camera) || !matches(history_site, history)) {
        log::get()->warn("Camera signature mismatch; leaving the camera unchanged");
        return false;
    }

    scaling_factor = 1 / ratio;
    phases         = static_cast<unsigned>(std::ceil(8 / (ratio * ratio) - 0.01f));

    static MidHook density_hook, camera_hook;
    static MidHook view_hook;
    auto scale  = MidHook::create(base + density_site + 5, &set_density, MidHook::StartDisabled);
    auto jitter = MidHook::create(base + camera_site + 0x13, &jitter_scene, MidHook::StartDisabled);
    if (!scale || !jitter || !scale->enable() || !jitter->enable()) {
        log::get()->error("Could not hook the scene camera");
        return false; // Destroying the local hooks restores any bytes already patched.
    }
    density_hook = std::move(*scale);
    camera_hook  = std::move(*jitter);
    if (proxy_present::enabled || dlss::method == dlss::Method::fsr) {
        auto capture = MidHook::create(base + history_site, &capture_view);
        if (capture) view_hook = std::move(*capture);
        else {
            log::get()->warn("Could not capture the scene camera. Skipping Frame Generation.");
            proxy_present::enabled = false;
        }
    }
    log::get()->info("Scene camera: {:.3f} render ratio, {} jitter phases", ratio, phases);
    return true;
}
