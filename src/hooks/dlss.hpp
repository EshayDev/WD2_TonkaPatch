#pragma once
#include "hooks/dlss_backend.hpp"

namespace hooks::dlss {
    void watch(ID3D11Device *device) noexcept;
    bool install(HMODULE engine) noexcept;
    inline Mode mode = Mode::quality;
    inline float render_scale {};
    inline const char *name() {
        return method == Method::dlss ? "DLSS" : method == Method::fsr ? "FSR" :
               method == Method::xess ? "XeSS" : "Off";
    }
    inline float ratio() {
        if (method == Method::off) return 1.f;
        if (render_scale > 0) return render_scale;
        if (method == Method::xess) {
            switch (mode) {
                case Mode::ultra_quality_plus: return 1.f / 1.3f;
                case Mode::ultra_quality: return 1.f / 1.5f;
                case Mode::quality: return 1.f / 1.7f;
                case Mode::balanced: return 0.5f;
                case Mode::performance: return 1.f / 2.3f;
                default: break;
            }
        }
        switch (mode) {
            case Mode::dlaa: return 1.f;
            case Mode::quality: return 2.f / 3;
            case Mode::balanced: return method == Method::fsr ? 1.f / 1.7f : 0.58f;
            case Mode::performance: return 0.5f;
            case Mode::ultra_performance: return 1.f / 3;
            default: break;
        }
        return 1.f;
    }
}
