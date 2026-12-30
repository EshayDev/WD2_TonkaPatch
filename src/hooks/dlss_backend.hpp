#pragma once

#include <d3d11.h>

namespace hooks::dlss {
    enum class Method { off, dlss, fsr, xess };
    inline Method method = Method::off;
    inline char preset = 0; // Uppercase NGX preset letter, or zero for the SDK default.
    enum class Mode { dlaa, quality, balanced, performance, ultra_performance,
                      ultra_quality, ultra_quality_plus };

    struct Frame {
        ID3D11Texture2D *color = nullptr;
        ID3D11Texture2D *depth = nullptr;
        ID3D11Texture2D *motion = nullptr;
        ID3D11Texture2D *output = nullptr;
        Mode mode = Mode::quality;
        // Active top-left input rectangle in pixels. Zero uses the color texture size.
        UINT width = 0, height = 0;
        float jitter_x = 0, jitter_y = 0; // Render pixels, not NDC.
        float mv_scale_x = 1, mv_scale_y = 1; // Convert motion to current-to-previous pixels.
        bool reset = false;
        bool inverted_depth = false;
        bool hdr = true;
        bool jittered_motion = false;
        bool full_res_motion = false;
        float pre_exposure = 1;
        const float *view_proj = nullptr; // Unjittered row-major clip = M * world, borrowed for FSR.
    };

    // Serialize on the render thread. Inputs need SRV binding, separate output needs UAV.
    // Consume output only on success. Otherwise run the original resolve.
    [[nodiscard]] bool evaluate(ID3D11DeviceContext *context, const Frame &frame,
                                bool clean_context = false) noexcept;
    void shutdown() noexcept; // Before device destruction, never from DllMain.
}
