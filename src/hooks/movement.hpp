#pragma once
#include <Windows.h>

namespace hooks {
    void install_movement(HMODULE engine) noexcept;
    void install_hacking_movement(HMODULE engine) noexcept;
}
