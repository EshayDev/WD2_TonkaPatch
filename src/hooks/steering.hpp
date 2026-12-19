#pragma once
#include <Windows.h>

namespace hooks {
    struct Steering {
        bool enabled {}, linear {};
        unsigned percent {10};

    };
    void install_steering(HMODULE engine, Steering settings) noexcept;
}
