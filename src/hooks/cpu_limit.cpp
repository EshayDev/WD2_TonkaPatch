#include "hooks/cpu_limit.hpp"
#include "logger.hpp"
#include "win32/image.hpp"

#include <bit>
#include <safetyhook/mid_hook.hpp>

namespace {
    // Keep the lowest eligible CPUs, not necessarily CPUs 0..N-1. Never
    // widen an existing affinity set by the launcher or the player.
    constexpr DWORD_PTR capped(DWORD_PTR allowed, unsigned limit) {
        DWORD_PTR result {};
        while (allowed && limit) {
            const auto remaining = allowed & (allowed - 1);
            result |= allowed ^ remaining;
            allowed = remaining;
            --limit;
        }
        return result;
    }
    static_assert(capped(0xFFFF, 15) == 0x7FFF);
    static_assert(capped(0xAA, 2) == 0xA);
    static_assert(capped(0x8000000000000001, 15) == 0x8000000000000001);

    // Storm accepts -1 for the process default, but rejects an explicit mask
    // if even one requested CPU is outside the current process affinity.
    constexpr DWORD worker_mask(DWORD requested, DWORD_PTR allowed) {
        if (requested == MAXDWORD) return requested;
        const DWORD usable = requested & static_cast<DWORD>(allowed);
        return usable && !(usable & 0x80000000u) ? usable : MAXDWORD;
    }
    static_assert(worker_mask(0xFFFFFF, 0x7FFF) == 0x7FFF);
    static_assert(worker_mask(0x42, 0xAA) == 2);
    static_assert(worker_mask(0x80, 0x7F) == MAXDWORD);
    static_assert(worker_mask(MAXDWORD, 0x7FFF) == MAXDWORD);
    static_assert(worker_mask(1, 1ull << 34) == MAXDWORD);

    safetyhook::MidHook upnp;
    void constrain_worker(safetyhook::Context &ctx) {
        DWORD_PTR allowed {}, system {};
        if (!GetProcessAffinityMask(GetCurrentProcess(), &allowed, &system) || !allowed) return;
        const auto requested = static_cast<DWORD>(ctx.r9);
        const auto mask = worker_mask(requested, allowed);
        ctx.r9 = mask;
        log::get("hooks.cpu_limit")->info("UPnP worker affinity: {:#x} -> {:#x} (process {:#x})",
                                          requested, mask, allowed);
    }
}

void hooks::install_upnp_affinity(HMODULE engine) noexcept {
    if (!win32::ubisoft(engine)) return;
    // PunchClientUpnpThread: after mov r9d,[rbp+18h], before StartThread.
    constexpr unsigned char signature[] {
        0x48,0x8B,0x45,0x67,0x45,0x8B,0x4D,0x18,0x8B,0x90,0xD8,0,0,0,
        0x41,0xB8,0,0,2,0,0x48,0x89,0xC1,0xE8};
    auto *site = reinterpret_cast<unsigned char *>(engine) +
                 (win32::plus(engine) ? 0x174070E5 : 0x12F3D2F5);
    if (!win32::readable(site, sizeof signature) || std::memcmp(site, signature, sizeof signature)) {
        log::get("hooks.cpu_limit")->warn("UPnP worker signature mismatch");
        return;
    }
    auto hook = safetyhook::MidHook::create(site + 8, constrain_worker);
    if (hook) upnp = std::move(*hook);
    else log::get("hooks.cpu_limit")->warn("Cannot hook UPnP worker affinity");
}

hooks::CpuLimit hooks::read_cpu_limit(const wchar_t *path) noexcept {
    constexpr auto section = L"CPU Core Limit";
    const auto count = GetPrivateProfileIntW(section, L"MaxCores", 15, path);
    const auto delay = GetPrivateProfileIntW(section, L"DelaySeconds", 0, path);
    if (!count || count > 64 || delay > 300) return {};
    return {count, delay};
}

void hooks::apply_cpu_limit(unsigned limit) noexcept {
    auto logger = log::get("hooks.cpu_limit");
    const auto process = GetCurrentProcess();
    DWORD_PTR allowed {}, system {};
    if (!GetProcessAffinityMask(process, &allowed, &system) || !allowed) {
        logger->warn("Cannot determine game affinity. Leaving CPU selection unchanged.");
        return;
    }
    const auto mask = capped(allowed, limit);
    if (mask == allowed) {
        logger->info("Already within limit: {} logical processors", std::popcount(allowed));
        return;
    }
    if (!SetProcessAffinityMask(process, mask)) {
        logger->warn("Cannot limit game affinity (Windows error {})", GetLastError());
        return;
    }
    logger->info("Game affinity: {} -> {} logical processors ({:#x} -> {:#x})",
                 std::popcount(allowed), std::popcount(mask), allowed, mask);
}
