#include "hooks/cpu_limit.hpp"
#include "logger.hpp"

#include <bit>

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
