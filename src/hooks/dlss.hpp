#pragma once
#include "hooks/dlss_backend.hpp"

namespace hooks::dlss {
    void watch(ID3D11Device *device) noexcept;
    bool install(HMODULE engine) noexcept;
    inline Mode mode = Mode::quality;
    inline float ratio() {
        switch (mode) {
            case Mode::dlaa: return 1.f;
            case Mode::quality: return 2.f / 3;
            case Mode::balanced: return 0.58f;
            case Mode::performance: return 0.5f;
            case Mode::ultra_performance: return 1.f / 3;
        }
        return 1.f;
    }
}
