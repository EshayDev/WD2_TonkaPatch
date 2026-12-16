#include <cstring>

#include <d3d11.h>
#include <wrl/client.h>

#include "hooks/anisotropic_filtering_policy.hpp"

namespace af = hooks::anisotropic_filtering;

int main() {
    for (auto *name : {"Video",
                       "DepthSampler",
                       "ShadowSampler",
                       "Resolve",
                       "ColorClampNoAniso",
                       "ColorPointWrap",
                       "VertexClamp",
                       "GlobalNoiseSampler2D",
                       "MipMapGeneration",
                       "ColorWrap2D",
                       "Unknown"}) {
        if (af::is_material_sampler(name)) {
            return 1;
        }
    }
    for (auto *name : {"ColorWrap", "NormalClampAniso", "ColorWrapHClampV", "TerrainNormalWrap"}) {
        if (!af::is_material_sampler(name)) {
            return 2;
        }
    }
    D3D11_SAMPLER_DESC input = CD3D11_SAMPLER_DESC(D3D11_DEFAULT);
    input.AddressU           = D3D11_TEXTURE_ADDRESS_WRAP;
    input.AddressV           = D3D11_TEXTURE_ADDRESS_CLAMP;
    input.AddressW           = D3D11_TEXTURE_ADDRESS_BORDER;
    input.BorderColor[2]     = 0.5f;
    input.MipLODBias         = 4.0f;
    input.MinLOD             = 1.0f;
    input.MaxLOD             = 8.0f;
    for (auto filter : {D3D11_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR,
                        D3D11_FILTER_MINIMUM_ANISOTROPIC,
                        D3D11_FILTER_MAXIMUM_MIN_MAG_MIP_LINEAR}) {
        input.Filter = filter;
        auto desc    = input;
        if (af::upgrade(desc) || std::memcmp(&input, &desc, sizeof(desc))) {
            return 3;
        }
    }

    Microsoft::WRL::ComPtr<ID3D11Device> device;
    if (FAILED(D3D11CreateDevice(nullptr,
                                 D3D_DRIVER_TYPE_WARP,
                                 nullptr,
                                 0,
                                 nullptr,
                                 0,
                                 D3D11_SDK_VERSION,
                                 &device,
                                 nullptr,
                                 nullptr))) {
        return 4;
    }
    for (auto samples : {1u, 2u, 4u, 8u, 16u}) {
        input.Filter = samples == 1 ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_ANISOTROPIC;
        input.MaxAnisotropy = samples;
        auto desc           = input;
        if (af::upgrade(desc) != (samples != 16) || af::upgrade(desc)) {
            return 5;
        }
        auto expected          = input;
        expected.Filter        = D3D11_FILTER_ANISOTROPIC;
        expected.MaxAnisotropy = 16;
        if (std::memcmp(&desc, &expected, sizeof(desc))) {
            return 6;
        }
        Microsoft::WRL::ComPtr<ID3D11SamplerState> state;
        if (FAILED(device->CreateSamplerState(&desc, &state))) {
            return 7;
        }
        state->GetDesc(&desc);
        if (desc.Filter != D3D11_FILTER_ANISOTROPIC || desc.MaxAnisotropy != 16 ||
            desc.MipLODBias != input.MipLODBias) {
            return 8;
        }
    }
    return 0;
}
