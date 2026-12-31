#include "hooks/anisotropic_filtering.hpp"

#include <cstdint>

#include <utility>

#include <safetyhook/mid_hook.hpp>

#include "logger.hpp"

#include "hooks/anisotropic_filtering_policy.hpp"
#include "game/render_sites.hpp"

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
    auto *loader = game::find(engine, game::sampler_group);
    auto *setup  = game::find(engine, game::sampler_create);
    if (!loader || !setup) {
        log::get()->warn("Sampler signature mismatch; leaving filtering unchanged");
        return;
    }

    auto group =
        safetyhook::InlineHook::create(loader, &load_group, safetyhook::InlineHook::StartDisabled);
    auto mid = safetyhook::MidHook::create(setup, &before_create);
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
