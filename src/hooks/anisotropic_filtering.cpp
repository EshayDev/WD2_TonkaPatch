#include "hooks/anisotropic_filtering.hpp"

#include <cstdint>
#include <cstring>

#include <utility>

#include <safetyhook/mid_hook.hpp>

#include "logger.hpp"

#include "hooks/anisotropic_filtering_policy.hpp"
#include "win32/image.hpp"

namespace {
    namespace af = hooks::anisotropic_filtering;
    safetyhook::InlineHook group_hook;
    safetyhook::MidHook    create_hook;

    struct Group {
        unsigned requested {};
        unsigned changed {};
    };
    thread_local Group *active {};

    void before_create(safetyhook::Context &ctx) {
        // Disrupt's stack-local D3D11_SAMPLER_DESC, just before CreateSamplerState.
        if (active && ctx.rdx) {
            auto &desc = *reinterpret_cast<D3D11_SAMPLER_DESC *>(ctx.rdx);
            if (af::is_ordinary_filter(desc.Filter)) {
                ++active->requested;
                active->changed += af::upgrade(desc);
            }
        }
    }

    void load_group(std::uintptr_t *slots, const char *name, void *xml) {
        Group group;
        auto *previous =
            std::exchange(active, name && af::is_material_sampler(name) ? &group : nullptr);
        group_hook.unsafe_call<void>(slots, name, xml);
        active = previous;
        if (!group.requested || !log::get()->should_log(spdlog::level::info)) {
            return;
        }

        // 189.2 loads up to five quality variants. The COM object is at +28h,
        // not +30h as in WD1. Aliases share the completed group.
        unsigned verified = 0;
        for (unsigned i = 0; i < 5; ++i) {
            if (!slots[i]) {
                continue;
            }
            auto *state = *reinterpret_cast<ID3D11SamplerState **>(slots[i] + 0x28);
            if (state) {
                D3D11_SAMPLER_DESC desc {};
                state->GetDesc(&desc);
                verified += desc.Filter == D3D11_FILTER_ANISOTROPIC && desc.MaxAnisotropy == 16;
            }
        }
        log::get()->log(verified == group.requested ? spdlog::level::info : spdlog::level::warn,
                        "{}: {} upgraded, {}/{} verified at 16x",
                        name,
                        group.changed,
                        verified,
                        group.requested);
    }
} // namespace

void hooks::install_anisotropic_filtering(HMODULE engine) noexcept {
    if (!win32::supported_engine(engine)) {
        log::get()->warn("Unsupported Disrupt build");
        return;
    }
    auto *base   = reinterpret_cast<unsigned char *>(engine);
    const bool ubi = win32::ubisoft(engine);
    const bool plus = win32::plus(engine);
    auto *loader = base + (plus ? 0xFB92D50 : ubi ? 0xD137850 : 0x6EF6560);
    auto *setup  = base + (plus ? 0xFC46756 : ubi ? 0xD1D6726 : 0x6F199D3);
    // clang-format off
    constexpr unsigned char entry[] {
        0x48, 0x89, 0x5c, 0x24, 0x10, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57,
        0x48, 0x83, 0xec, 0x20, 0x4d, 0x89, 0xc7, 0x48, 0x89, 0xd5, 0x49, 0x89, 0xce
    };
    constexpr unsigned char create[] {
        0x4c, 0x8d, 0x47, 0x28, 0x48, 0x8d, 0x54, 0x24, 0x20, 0x48, 0x8b, 0x01,
        0x48, 0x89, 0x5c, 0x24, 0x70, 0xff, 0x90, 0xb8, 0x00, 0x00, 0x00
    };
    // clang-format on
    if (!win32::readable(loader, sizeof(entry)) || std::memcmp(loader, entry, sizeof(entry)) ||
        !win32::readable(setup, sizeof(create)) || std::memcmp(setup, create, sizeof(create))) {
        log::get()->warn("Sampler signature mismatch; leaving filtering unchanged");
        return;
    }

    auto group =
        safetyhook::InlineHook::create(loader, &load_group, safetyhook::InlineHook::StartDisabled);
    auto mid = safetyhook::MidHook::create(setup + 12, &before_create);
    if (!group || !mid) {
        log::get()->error("Could not hook sampler creation");
        return;
    }
    group_hook = std::move(*group);
    if (!group_hook.enable()) {
        group_hook.reset();
        log::get()->error("Could not enable sampler group hook");
        return;
    }
    create_hook = std::move(*mid);
    log::get()->info("16x material filtering enabled");
}
