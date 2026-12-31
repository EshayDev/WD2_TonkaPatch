#include "hooks/texture_streaming.hpp"
#include "game/world_sites.hpp"
#include "logger.hpp"
#include "win32/image.hpp"

#include <array>
#include <utility>
#include <safetyhook/mid_hook.hpp>

namespace {
    using safetyhook::Context;
    using safetyhook::MidHook;
    using namespace hooks::texture_streaming;

    // The vtable points directly at the handler on Steam and at a jump
    // thunk on Ubisoft. Compare callbacks against the actual slot value.
    auto texture_handler(HMODULE engine) -> BYTE * {
        auto *ref = game::find(engine, game::texture_table);
        if (!ref) return nullptr;
        auto **slot = reinterpret_cast<BYTE **>(game::world_relative(ref) + 0x138);
        if (!win32::readable(slot, sizeof(*slot))) return nullptr;
        auto *method = *slot;
        if (!win32::readable(method, 5)) return nullptr;
        auto *body = *method == 0xE9 ? game::world_relative(method + 1) : method;
        constexpr BYTE prologue[] {0x48, 0x83, 0xEC, 0x38, 0x4C, 0x8B, 0x0D};
        constexpr BYTE arguments[] {0xC7, 0x44, 0x24, 0x20, 2, 0, 0, 0, 0x4D, 0x8B, 0x89, 0xE0, 0, 0, 0};
        if (!win32::readable(body, 11 + sizeof(arguments)) ||
            std::memcmp(body, prologue, sizeof(prologue)) ||
            std::memcmp(body + 11, arguments, sizeof(arguments))) return nullptr;
        return method;
    }
    std::array<MidHook, 5> installed;
    const std::atomic<unsigned> *camera {};
    uintptr_t middle_return {}, texture_callback {};
    unsigned batch_limit {};

    struct Pass {
        uintptr_t budget {}, manager {}, frame {};
        Batch batch {};
        bool inside {};
    };
    thread_local Pass pass;

    void begin_phase(Context &ctx) {
        pass = {};
        // Exclude unlimited drains, including loading. The budget is the
        // pump's stack-local timestamp followed by its duration in seconds.
        if (driving(camera->load(std::memory_order_relaxed)) && ctx.rdx == ctx.rsp + 0x20 &&
            *reinterpret_cast<const float *>(ctx.rdx + 8) > 0.f) {
            pass.budget = ctx.rdx;
            pass.manager = ctx.rcx;
        }
    }

    void end_phase(Context &) {
        pass = {};
    }

    void begin_item(Context &ctx) {
        pass.inside = false;
        if (!pass.budget || ctx.r15 != pass.budget || ctx.rcx != pass.manager ||
            ctx.r12 != ctx.rcx + 0x270 || ctx.rsi >= 5 || ctx.rbp + 0x4F != ctx.rsp + 0x118) return;
        // Only the middle queue has the six-item policy. Other queues and
        // unbounded passes use this same loop with different arguments.
        if (*reinterpret_cast<const uintptr_t *>(ctx.rbp + 0x4F) != middle_return ||
            *reinterpret_cast<const unsigned char *>(ctx.rbp + 0x77) != 1 ||
            *reinterpret_cast<const unsigned *>(ctx.rbp + 0x7F) != 5) return;
        pass.frame = ctx.rbp;
        pass.inside = true;
        pass.batch.hit = false;
    }

    void callback(Context &ctx) {
        if (!pass.inside) return;
        const auto method = *reinterpret_cast<const uintptr_t *>(ctx.rax + 0x138);
        pass.batch.observe(method == texture_callback, static_cast<unsigned>(ctx.r8));
    }

    void end_item(Context &ctx) {
        if (!std::exchange(pass.inside, false) || ctx.rbp != pass.frame || ctx.r12 != pass.manager + 0x270) return;
        const auto pending = *reinterpret_cast<const volatile unsigned *>(ctx.r12);
        const auto index = static_cast<unsigned>(ctx.rsi);
        if (!pass.batch.finish(batch_limit, index, pending, ctx.rbx + 24 < ctx.rdi)) return;
        // The game increments ESI, then stops when ESI > limit. Lower only
        // this invocation's stack argument. Native cleanup retains the suffix
        // in order, including any non-texture work, without blocking workers.
        *reinterpret_cast<unsigned *>(ctx.rbp + 0x7F) = index;
    }
}

bool hooks::texture_streaming::install(HMODULE engine, const std::atomic<unsigned> &context, unsigned limit) noexcept {
    if (!limit || limit > 5) return false;
    auto logger = log::get("hooks.texture_streaming");
    auto *phase = game::find(engine, game::stream_phase);
    auto *item = game::find(engine, game::stream_item);
    auto *dispatch = game::find(engine, game::stream_callback);
    auto *caller = game::find(engine, game::stream_middle);
    auto *texture = texture_handler(engine);
    // Check the loop's stack arguments, stride and cleanup before changing its limit.
    constexpr BYTE stop[] {0x80, 0x7D, 0x77, 0, 0x74, 5, 0x3B, 0x75, 0x7F, 0x7F, 0x4D, 0x48, 0x83, 0xC3, 0x18, 0x48};
    constexpr BYTE cleanup[] {0x48, 0x8D, 0x7B, 0x18, 0x49, 0xBA, 0xAB, 0xAA};
    if (!phase || !item || !dispatch || !caller || !texture ||
        !game::find(engine, game::stream_frame) || !game::find(engine, game::stream_size) ||
        !win32::readable(item, 0xA1 + sizeof(cleanup)) ||
        std::memcmp(item + 0x49, stop, sizeof(stop)) ||
        std::memcmp(item + 0xA1, cleanup, sizeof(cleanup))) {
        logger->warn("Texture streaming signature mismatch");
        return false;
    }
    camera = &context;
    texture_callback = reinterpret_cast<uintptr_t>(texture);
    middle_return = reinterpret_cast<uintptr_t>(caller);
    batch_limit = limit;
    // Arm the phase entry last so partial installation cannot change a batch.
    struct Site { BYTE *address; void (*fn)(Context &); };
    const Site sites[] {
        {item, begin_item}, {item + 5, end_item}, {dispatch, callback},
        {phase + 5, end_phase}, {phase, begin_phase}
    };
    decltype(installed) pending;
    for (size_t i = 0; i < pending.size(); ++i) {
        auto hook = MidHook::create(sites[i].address, sites[i].fn);
        if (!hook) {
            logger->warn("Cannot install texture streaming hook at {}", static_cast<void *>(sites[i].address));
            return false;
        }
        pending[i] = std::move(*hook);
    }
    installed = std::move(pending);
    logger->info("Texture streaming batch limit: {}", limit);
    return true;
}
