#pragma once
#include <Windows.h>

namespace hooks {
    // Returns whether scene capture was installed. The sky fix is independent.
    bool install_device_hooks(HMODULE engine, bool sky_enabled, bool capture) noexcept;
}
