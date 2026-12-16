#pragma once

#include <Windows.h>

namespace hooks {
    void install_flip_model(HMODULE engine, bool allow_tearing) noexcept;
}
