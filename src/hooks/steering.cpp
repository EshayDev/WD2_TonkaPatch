#include "hooks/steering.hpp"
#include "hooks/stick.hpp"
#include "hooks/stick_filter.hpp"
#include "logger.hpp"
#include "win32/image.hpp"
#include <Xinput.h>
#include <array>
#include <atomic>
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
    if (!stick_filter.init(engine)) {
        if (const auto rva = stick_filter.mismatch_rva())
            return logger->warn("Steering helper signature mismatch at {:x}", rva);
        return logger->warn("Unsupported steering build");
    }
    const bool ubi = win32::ubisoft(engine), plus = win32::plus(engine);
    auto *base = reinterpret_cast<unsigned char *>(engine);
    config = settings;
    filter_return = uintptr_t(base) + (plus ? 0xE2F2797 : ubi ? 0xB75C517 : 0x6B6AA4E);
    setter_return = uintptr_t(base) + (plus ? 0xE2F27B3 : ubi ? 0xB75C533 : 0x6B6AA6A);
    struct Site {
        int rva;
        void (*callback)(Context &);
        std::array<unsigned char, 16> bytes;
    };
    const Site sites[] {
        {plus ? 0xD909398 : ubi ? 0xB0AE158 : 0x68D98F8, poll,
         {0x39,0x83,0x80,1,0,0,0x0F,0x84,static_cast<unsigned char>(ubi ? 0x17 : 0x44),2,0,0,0x48,0x89,0x6C,0x24}},
        ubi ? Site{0x1DB1518, filter, {0x40,0x53,0x48,0x83,0xEC,0x20,0xF3,0x0F,0x10,0x1D,0x8A,0x5C,0x7E,1,0xF3,0x0F}}
            : Site{0x6B69491, filter, {0x53,0x48,0x83,0xEC,0x20,0xF3,0x0F,0x10,0x1D,0x12,0xDD,0xA2,0xFC,0xF3,0x0F,0x10}},
        {ubi ? 0x1DC7045 : 0x6B7FBA7, setter, {0xF3,0x0F,0x11,0x81,0xAC,0,0,0,0xC6,0x81,0xC4,0,0,0,0,0xC3}},
        {ubi ? 0x1DCA52D : 0x6B83237, packet, {0xFF,0x90,0x18,3,0,0,0x48,0x8B,0x5C,0x24,0x30,0x48,0x8B,0x6C,0x24,0x38}},
    };
    decltype(installed) temp;
    for (size_t i = 0; i < temp.size(); ++i) {
        const auto &site = sites[i];
        if (!win32::readable(base + site.rva, site.bytes.size()) ||
            std::memcmp(base + site.rva, site.bytes.data(), site.bytes.size()))
            return logger->warn("Steering signature mismatch at {:x}", site.rva);
        auto hook = MidHook::create(base + site.rva, site.callback);
        if (!hook) return logger->warn("Cannot install steering hook at {:x}", site.rva);
        temp[i] = std::move(*hook);
    }
    installed = std::move(temp);
    ready = true;
    logger->info("Steering dead zone {}%, {} response", config.percent, config.linear ? "linear" : "squared");
}
