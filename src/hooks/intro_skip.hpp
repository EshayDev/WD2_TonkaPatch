#pragma once

#include <Windows.h>

namespace hooks {
    auto install_intro_skip(HMODULE engine) noexcept -> const char *;
}
