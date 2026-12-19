#include "hooks/movement.hpp"
#include "hooks/hacking_policy.hpp"
#include "hooks/stick_filter.hpp"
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
    MidHook poll_hook, camera_hook;
    std::array<MidHook, 6> movement_hooks;
    std::mutex guard;
    Pad pad;
    hooks::ControllerMovement walking;
    hooks::StickFilter filter;
    bool fix_hacking {};
    std::array<hooks::stick::Sample, XUSER_MAX_COUNT> sticks {};
    std::array<hooks::stick::Sample, XUSER_MAX_COUNT> right_sticks {};
    float camera_zone {};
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
        const auto now = now_ms();
        sticks[slot] = {input.sThumbLX, input.sThumbLY, now};
        right_sticks[slot] = {input.sThumbRX, input.sThumbRY, now};
        if (fix_hacking)
            pad.update(slot, (input.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0,
                       input.sThumbLX, input.sThumbLY, now);
    }

    void look(Context &ctx) {
        // AL gates camera input. The mouse path (0xFC) bypasses the radial filter.
        if (!(ctx.rax & 0xFF) || ctx.rdi != ctx.rbx + 0xD08 ||
            read<std::uintptr_t>(ctx.rbx + 0x138) == 0xFC) return;
        auto &pitch = *reinterpret_cast<float *>(ctx.rdi);
        auto &yaw = *reinterpret_cast<float *>(ctx.rdi + 8);
        std::lock_guard lock(guard);
        const auto now = now_ms();
        const hooks::stick::Sample *source = nullptr;
        for (const auto &sample : right_sticks) {
            if (!sample.current(-yaw, pitch, now, 8688)) continue;
            if (source) return;
            source = &sample;
        }
        if (source) hooks::stick::camera_input(*source, camera_zone, pitch, yaw);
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

    void adjust_walk(std::uintptr_t owner, std::int64_t now, float &x, float &y) {
        const auto event_x = read<float>(owner + 0x7B4);
        const auto event_y = read<float>(owner + 0x7B8);
        const hooks::stick::Sample *source = nullptr;
        for (const auto &sample : sticks) {
            if (!sample.current(event_x, event_y, now)) continue;
            if (source) return; // Ambiguous controller ownership.
            source = &sample;
        }
        if (!source) return;
        float pair[] {hooks::stick::normalize(source->x), hooks::stick::normalize(source->y)};
        filter.apply(pair, walking.percent / 100.f, walking.filter_exponent());
        x = pair[0];
        y = pair[1];
    }

    void axes(Context &ctx) {
        std::unique_lock lock(guard);
        const auto command = read<std::uintptr_t>(ctx.rdi + 0x640);
        auto &x = ctx.xmm1.f32[0];
        auto &y = ctx.xmm0.f32[0];
        const auto now = now_ms();
        const bool active = read<unsigned char>(ctx.rdi + 0x5F9) != 0;
        // Only recover small inputs for a recently consumed on-foot command.
        // Never refill a movement reset from raw stick data.
        if (walking.enabled && active && ctx.rdi != reset_owner && command &&
            command == standing.command && now - standing.time <= 50)
            adjust_walk(ctx.rdi, now, x, y);
        const bool restore = fix_hacking && active && x == 0 && y == 0 && ctx.rdi == reset_owner &&
                             pad.can_continue(standing, command, now);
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

void hooks::install_controller_input(HMODULE engine, ControllerMovement settings, bool hacking_fix,
                                     ControllerCamera camera) noexcept {
    auto logger = log::get("hooks.controller");
    if (!win32::supported_engine(engine)) {
        logger->warn("Unsupported build. Keeping original controller movement.");
        return;
    }
    const bool ubi = win32::ubisoft(engine);
    walking = settings;
    fix_hacking = hacking_fix;
    if (walking.enabled && !filter.init(engine)) {
        logger->warn("Movement helper signature mismatch at {:x}", filter.mismatch_rva());
        walking.enabled = false;
        if (!fix_hacking && !camera.enabled) return;
    }
    struct Site {
        int rva;
        void (*callback)(Context &);
        std::array<unsigned char, 16> signature;
    };
    const Site pad_site {win32::plus(engine) ? 0xD90938C : ubi ? 0xB0AE14C : 0x68D98EC, poll,
                         {0x8B,7,0xC7,0x83,0x6C,3,0,0,0x2C,1,0,0,0x39,0x83,0x80,1}};
    const Site camera_site {ubi ? 0x8FAF77 : 0x52EB8A8, look,
                            {0x48,0x81,0xBB,0x38,1,0,0,0xFC,0,0,0,0xF3,0x0F,0x11,0x83,0x34}};
    const Site sites[] {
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
    const auto install = [&](const Site &site, MidHook &target) {
        if (!win32::readable(base + site.rva, site.signature.size()) ||
            std::memcmp(base + site.rva, site.signature.data(), site.signature.size())) {
            logger->warn("Controller signature mismatch at {:x}", site.rva);
            return false;
        }
        auto hook = MidHook::create(base + site.rva, site.callback);
        if (!hook) {
            logger->warn("Cannot install controller hook at {:x}", site.rva);
            return false;
        }
        target = std::move(*hook);
        return true;
    };
    // Keep the shared poll only if at least one independent consumer succeeded.
    MidHook polling;
    if (!install(pad_site, polling)) return;
    if (camera.enabled) {
        camera_zone = camera.percent / 100.f;
        if (install(camera_site, camera_hook)) {
            poll_hook = std::move(polling);
            logger->info("Controller camera: {}% dead zone", camera.percent);
        }
    }
    if (!fix_hacking && !walking.enabled) return;
    std::array<MidHook, std::size(sites)> installed;
    for (size_t i = 0; i < installed.size(); ++i)
        if (!install(sites[i], installed[i])) return;
    movement_hooks = std::move(installed);
    if (polling) poll_hook = std::move(polling);
    if (fix_hacking) logger->info("Controller hacking movement fix enabled");
    if (walking.enabled)
        logger->info("Controller movement: {}% dead zone, exponent {}", walking.percent, walking.exponent);
}
