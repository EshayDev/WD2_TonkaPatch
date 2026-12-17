#pragma once

#include <Windows.h>

namespace hooks {
    struct CpuLimit {
        unsigned max_cores {};
        unsigned delay_seconds {};
    };

    CpuLimit read_cpu_limit(const wchar_t *path) noexcept;
    void install_upnp_affinity(HMODULE engine) noexcept;
    void apply_cpu_limit(unsigned limit) noexcept;
}
