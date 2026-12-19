#include "hooks/texture_streaming.hpp"
#include "logger.hpp"
#include "win32/image.hpp"

#include <array>
#include <utility>
#include <safetyhook/mid_hook.hpp>

namespace {
    using safetyhook::Context;
    using safetyhook::MidHook;
    using namespace hooks::texture_streaming;

    struct Layout {
        unsigned phase, item, callback, caller, texture, frame, size_load;
        uint64_t phase_bytes, after_phase, item_bytes, call_bytes, method_bytes;
    };
    // Ubisoft vtables contain a thunk rather than the texture handler body.
    constexpr Layout steam {
        0x68A659A, 0x689C044, 0x689B7B0, 0x689AD83, 0x6E4DD60, 0x689BF0C, 0x689BCC5,
        0x4c8d48ffff4721e8, 0xa615ff60244c8d48, 0xff41f0fffffb87e8, 0x00116de820244488, 0xe50d8b4c38ec8348
    };
    constexpr Layout uplay {
        0xAF8BF3A, 0xAF3E39C, 0xAF3C3E0, 0xAF3A58D, 0x2077760, 0xAF3E24C, 0xAF3D0D2,
        0x4c8d48f6b7e1b1e8, 0xce15ff60244c8d48, 0xff41f0f6bccbcfe8, 0xbd0ce3e820244488, 0xcccccc0aa8833be9
    };
    constexpr Layout plus {
        0xD7C062A, 0xD769B9C, 0xD767D10, 0xD765BDD, 0x2077760, 0xD769A4C, 0xD769232,
        0x4c8d48f4349ac1e8, 0xde15ff60244c8d48, 0xff41f0f43a13cfe8, 0x3a5693e820244488, 0xcccccc0d4026fbe9
    };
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
    if (!win32::supported_engine(engine) || !limit || limit > 5) return false;
    const auto &s = win32::plus(engine) ? plus : win32::ubisoft(engine) ? uplay : steam;
    auto *base = reinterpret_cast<unsigned char *>(engine);
    auto logger = log::get("hooks.texture_streaming");
    struct Guard { unsigned rva; uint64_t bytes; };
    const Guard guards[] {
        {s.phase - 8, 0xf189482024548d48}, {s.phase, s.phase_bytes}, {s.phase + 5, s.after_phase},
        {s.item, s.item_bytes}, {s.item + 5, 0x4c8d48240cff41f0}, {s.callback, 0xc7890000013890ff},
        {s.caller - 17, 0x00000005282444c7}, {s.caller - 9, s.call_bytes},
        {s.frame, 0xf0ec8148b1688d48}, {s.size_load, 0x4800000088878b44},
        {s.item + 0x49, 0x753b057400777d80}, {s.item + 0x51, 0x4818c383484d7f7f},
        {s.item + 0xA1, 0xaaabba49187b8d48}, {s.texture, s.method_bytes}
    };
    for (const auto &guard : guards) {
        if (!win32::readable(base + guard.rva, 8) || std::memcmp(base + guard.rva, &guard.bytes, 8)) {
            logger->warn("Texture streaming signature mismatch at {:x}", guard.rva);
            return false;
        }
    }
    camera = &context;
    texture_callback = reinterpret_cast<uintptr_t>(base + s.texture);
    middle_return = reinterpret_cast<uintptr_t>(base + s.caller);
    batch_limit = limit;
    // Arm the phase entry last so partial installation cannot change a batch.
    struct Site { unsigned rva; void (*fn)(Context &); };
    const Site sites[] {
        {s.item, begin_item}, {s.item + 5, end_item}, {s.callback, callback},
        {s.phase + 5, end_phase}, {s.phase, begin_phase}
    };
    decltype(installed) pending;
    for (size_t i = 0; i < pending.size(); ++i) {
        auto hook = MidHook::create(base + sites[i].rva, sites[i].fn);
        if (!hook) {
            logger->warn("Cannot install texture streaming hook at {:x}", sites[i].rva);
            return false;
        }
        pending[i] = std::move(*hook);
    }
    installed = std::move(pending);
    logger->info("Texture streaming batch limit: {}", limit);
    return true;
}
