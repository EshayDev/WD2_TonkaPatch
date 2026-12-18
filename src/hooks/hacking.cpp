#include "hooks/movement.hpp"
#include "hooks/hacking_policy.hpp"
#include "logger.hpp"
#include "win32/image.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <utility>
#include <Xinput.h>
#include <safetyhook/mid_hook.hpp>

namespace {
    using namespace hooks::hacking;
    using safetyhook::Context;
    using safetyhook::MidHook;
    std::array<MidHook, 7> hooks_installed;
    std::mutex guard;
    Pad pad;
    Step pending, standing;
    std::uintptr_t reset_owner {}, consumer {};

    auto now_ms() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    template<class T> T read(std::uintptr_t address) {
        T value;
        std::memcpy(&value, reinterpret_cast<const void *>(address), sizeof value);
        return value;
    }

    void poll(Context &ctx) {
        // Successful XInputGetState, before the unchanged-packet shortcut.
        const auto slot = read<DWORD>(ctx.rbx + 8);
        if (slot >= XUSER_MAX_COUNT) return;
        const auto input = read<XINPUT_STATE>(ctx.rdi).Gamepad;
        std::lock_guard lock(guard);
        pad.update(slot, (input.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0,
                   input.sThumbLX, input.sThumbLY, now_ms());
    }

    // Distinguish the transient input reset from a real movement event
    // (including stick release) and from a full input context teardown.
    void reset(Context &ctx) {
        std::lock_guard lock(guard);
        reset_owner = ctx.rax;
    }
    void movement_event(Context &ctx) {
        std::lock_guard lock(guard);
        if (reset_owner == ctx.rax) reset_owner = 0;
    }
    void clear(Context &ctx) {
        std::lock_guard lock(guard);
        if (reset_owner == ctx.rdi) reset_owner = 0;
        standing = pending = {};
        consumer = 0;
    }

    void axes(Context &ctx) {
        std::unique_lock lock(guard);
        const auto command = read<std::uintptr_t>(ctx.rdi + 0x640);
        auto &x = ctx.xmm1.f32[0];
        auto &y = ctx.xmm0.f32[0];
        const auto now = now_ms();
        const bool restore = x == 0 && y == 0 && ctx.rdi == reset_owner &&
                             read<unsigned char>(ctx.rdi + 0x5F9) && pad.can_continue(standing, command, now);
        if (restore) {
            // Only the local direction. The game's own magnitude calculation,
            // sprint transition and subsequent speed limits still run.
            x = standing.x;
            y = standing.y;
        }
        pending = {command, now, x, y};
        consumer = 0;
        lock.unlock();
        static std::atomic_flag reported {};
        if (restore && !reported.test_and_set())
            log::get("hooks.hacking")->info("Restored forward movement during LB input reset");
    }

    void consume(Context &ctx) {
        std::lock_guard lock(guard);
        if (ctx.rbx == pending.command) consumer = ctx.rdi;
    }
    void on_foot(Context &ctx) {
        std::lock_guard lock(guard);
        if (ctx.rcx != consumer) return;
        standing = pending;
        standing.speed = read<float>(ctx.rcx + 0x190);
        consumer = 0;
    }
}

void hooks::install_hacking_movement(HMODULE engine) noexcept {
    auto logger = log::get("hooks.hacking");
    if (!win32::supported_engine(engine)) {
        logger->warn("Unsupported build. Keeping original hacking movement.");
        return;
    }
    const bool ubi = win32::ubisoft(engine);
    struct Site {
        int rva;
        void (*callback)(Context &);
        std::array<unsigned char, 16> signature;
    };
    const Site sites[] {
        {win32::plus(engine) ? 0xD90938C : ubi ? 0xB0AE14C : 0x68D98EC, poll,
         {0x8B,7,0xC7,0x83,0x6C,3,0,0,0x2C,1,0,0,0x39,0x83,0x80,1}},
        {ubi ? 0xF626CA : 0x5C4CC6B, reset,
         {0xF3,0x0F,0x11,0x80,0xB4,7,0,0,0xF3,0x0F,0x11,0x88,0xB8,7,0,0}},
        {ubi ? 0xF66A0F : 0x5C51157, clear,
         {0xF3,0x0F,0x11,0x87,0xB4,7,0,0,0xF3,0x0F,0x11,0x8F,0xB8,7,0,0}},
        {ubi ? 0xF59583 : 0x5C43459, movement_event,
         {0xF3,0x0F,0x11,0x88,0xB4,7,0,0,0xF3,0x0F,0x11,0x90,0xB8,7,0,0}},
        ubi ? Site{0x41FC8A, consume, {0xF3,0x0F,0x11,0x87,0x90,1,0,0,0xE8,0x35,0x9E,0x8D,1,0x8B,8,0x89}}
            : Site{0x4DD4891, consume, {0xF3,0x0F,0x11,0x87,0x90,1,0,0,0xE8,0x94,0x43,0xCD,1,0x8B,8,0x89}},
        ubi ? Site{0x3C0944, on_foot, {0xE8,3,0x9B,5,0,0x48,0x8B,0xCB,0x0F,0x28,0xCE,0xE8,0x1C,0xAD,5,0}}
            : Site{0x4D726C2, on_foot, {0xE8,0x5D,0xC7,5,0,0x48,0x89,0xD9,0x0F,0x28,0xCE,0xE8,0xDE,0xD9,5,0}},
        {ubi ? 0xF78617 : 0x5C635FA, axes,
         {0xF3,0x0F,0x11,0x4D,0xB0,0xF3,0x0F,0x11,0x45,0xB4,0x38,0x9F,0xF9,5,0,0}},
    };
    auto *base = reinterpret_cast<unsigned char *>(engine);
    for (const auto &site : sites) {
        if (!win32::readable(base + site.rva, site.signature.size()) ||
            std::memcmp(base + site.rva, site.signature.data(), site.signature.size())) {
            logger->warn("Hacking movement signature mismatch at {:x}", site.rva);
            return;
        }
    }
    // The only hook that can change input is installed last.
    std::array<MidHook, std::size(sites)> installed;
    for (size_t i = 0; i < installed.size(); ++i) {
        auto hook = MidHook::create(base + sites[i].rva, sites[i].callback);
        if (!hook) {
            logger->warn("Cannot install hacking movement hook at {:x}", sites[i].rva);
            return;
        }
        installed[i] = std::move(*hook);
    }
    hooks_installed = std::move(installed);
    logger->info("Controller hacking movement fix enabled");
}
