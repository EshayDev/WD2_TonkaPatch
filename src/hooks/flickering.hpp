#pragma once
#include <Windows.h>

namespace hooks {
    void install_device_hooks(HMODULE engine, bool sky_enabled, bool dlss_enabled) noexcept;
}
