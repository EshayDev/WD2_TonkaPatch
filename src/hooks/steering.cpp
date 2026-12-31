#include "hooks/steering.hpp"
#include "hooks/stick.hpp"
#include "hooks/stick_filter.hpp"
#include "logger.hpp"
#include "game/control_sites.hpp"

#include <Xinput.h>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <safetyhook/mid_hook.hpp>

namespace {
    using hooks::Steering;
    using safetyhook::Context;
    using safetyhook::MidHook;
    std::array<MidHook, 4> installed;
    Steering config;
    uintptr_t filter_return, setter_return;
    hooks::StickFilter stick_filter;
    std::atomic_bool ready {};
    std::mutex guard;
    struct Pad {
        short lx {};
        ULONGLONG time {};
    };
    std::array<Pad, XUSER_MAX_COUNT> pads;
    struct Pair { float y, x; };
    thread_local Pair incoming {};
    struct Command {
        uintptr_t owner {};
        ULONGLONG time {};
        Pair axes {};
        float stock {};
        unsigned slot {XUSER_MAX_COUNT};
    } command;

    template<class T> T read(uintptr_t address) {
        T result;
        std::memcpy(&result, reinterpret_cast<const void *>(address), sizeof result);
        return result;
    }

    // After the hacking fix's poll site, but before the unchanged-packet branch.
    void poll(Context &ctx) {
        const auto slot = read<DWORD>(ctx.rbx + 8);
        if (slot >= pads.size()) return;
        std::lock_guard lock(guard);
        pads[slot] = {read<XINPUT_STATE>(ctx.rdi).Gamepad.sThumbLX, GetTickCount64()};
    }

    void filter(Context &ctx) {
        if (read<uintptr_t>(ctx.rsp) == filter_return) incoming = read<Pair>(ctx.rdx);
    }

    void setter(Context &ctx) {
        std::lock_guard lock(guard);
        if (read<uintptr_t>(ctx.rsp) != setter_return) {
            if (ctx.rcx == command.owner) command = {};
            return;
        }
        // Only bind a pad after an actual steering event identifies it.
        const auto now = GetTickCount64();
        auto slot = command.owner == ctx.rcx && now - command.time <= 150 ? command.slot : XUSER_MAX_COUNT;
        if (incoming.x != 0.f) {
            slot = XUSER_MAX_COUNT;
            for (unsigned i = 0; i < pads.size(); ++i) {
                if (now - pads[i].time > 50 || !hooks::stick::matches(pads[i].lx, incoming.x)) continue;
                if (slot != XUSER_MAX_COUNT) {
                    command = {};
                    return;
                }
                slot = i;
            }
        }
        command = {ctx.rcx, now, incoming, ctx.xmm0.f32[0], slot};
    }

    // The game still sends a packet every frame inside the shared XInput
    // cutoff. Change only its steering component, never the shared stick.
    void packet(Context &ctx) {
        if (!ready.load()) return;
        std::lock_guard lock(guard);
        if (command.owner != ctx.rbx || command.slot >= pads.size()) return;
        const auto pad = pads[command.slot];
        const auto now = GetTickCount64();
        if (now - command.time > 150 || now - pad.time > 50 ||
            !read<unsigned char>(ctx.rbx + 0xD1) || read<unsigned char>(ctx.rbx + 0x114)) {
            command = {};
            return;
        }
        command.time = now;
        if (read<float>(ctx.rdx + 8) != command.stock || !hooks::stick::matches(pad.lx, command.axes.x)) return;
        const float zone = config.percent / 100.f;
        float axes[] {command.axes.y, hooks::stick::normalize(pad.lx)};
        if (std::abs(axes[1]) <= zone) {
            axes[1] = 0.f;
        } else {
            stick_filter.apply(axes, zone, config.linear ? 1.f : 2.f);
        }
        if (std::abs(axes[1]) <= 1.f)
            std::memcpy(reinterpret_cast<void *>(ctx.rdx + 8), &axes[1], sizeof(float));
    }
}

void hooks::install_steering(HMODULE engine, Steering settings) noexcept {
    auto logger = log::get("hooks.steering");
    if (!stick_filter.init(engine)) return logger->warn("Steering helper signature mismatch");
    auto *calls = game::find(engine, game::steer_calls);
    if (!calls) return logger->warn("Steering caller signature mismatch");
    config = settings;
    filter_return = reinterpret_cast<uintptr_t>(calls);
    setter_return = reinterpret_cast<uintptr_t>(calls + 28); // Return from the second call in steer_calls.
    struct Site {
        BYTE *address;
        void (*callback)(Context &);
    };
    const Site sites[] {
        {game::find(engine, game::steer_poll), poll},
        {game::push_rbx_entry(engine, game::steer_filter), filter},
        {game::find(engine, game::steer_setter), setter},
        {game::find(engine, game::steer_packet), packet},
    };
    decltype(installed) temp;
    for (size_t i = 0; i < temp.size(); ++i) {
        const auto &site = sites[i];
        if (!site.address) return logger->warn("Steering signature mismatch at site {}", i);
        auto hook = MidHook::create(site.address, site.callback);
        if (!hook) return logger->warn("Cannot install steering hook at site {}", i);
        temp[i] = std::move(*hook);
    }
    installed = std::move(temp);
    ready = true;
    logger->info("Steering dead zone {}%, {} response", config.percent, config.linear ? "linear" : "squared");
}
