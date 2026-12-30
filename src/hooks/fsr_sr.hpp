#pragma once

#include "hooks/dlss_backend.hpp"

struct ID3D12Device;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;

namespace fsr_sr {
    using Inputs = hooks::dlss::Frame;

    // Borrowed for one dispatch. Leave inputs in NON_PIXEL_SHADER_RESOURCE and output in UAV.
    struct Frame {
        ID3D12Device              *device;
        ID3D12GraphicsCommandList *list;
        ID3D12Resource            *color, *depth, *motion, *output;
        unsigned                   width, height, output_width, output_height;
        float                      jitter_x, jitter_y;
        bool                       reset, inverted;
        bool                       hdr;
        hooks::dlss::Mode          mode;
    };

    using Record = bool (*)(const Frame &);
    // Immediate context only. A null callback selects FidelityFX Super Resolution.
    auto evaluate(ID3D11DeviceContext *context, const Inputs &inputs, Record record = nullptr)
        -> bool;
    void shutdown();
} // namespace fsr_sr
