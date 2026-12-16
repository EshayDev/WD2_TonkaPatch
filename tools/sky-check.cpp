// Offline validation against a local DXBC blob (no four-byte Disrupt prefix).
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

#include "hooks/sky_shader.hpp"

int wmain(int argc, wchar_t **argv) {
    if (argc != 2) {
        return 1;
    }
    std::ifstream file(argv[1], std::ios::binary);
    const std::vector<uint8_t> source(std::istreambuf_iterator<char>(file), {});
    if (source.size() < 32 || source.size() > 1024 * 1024) {
        return 2;
    }
    uint32_t checksum[4];
    dxbc_patch::Checksum(source.data(), static_cast<uint32_t>(source.size()), checksum);
    if (std::memcmp(checksum, source.data() + 4, 16)) {
        std::printf("Invalid input checksum: %08x\n", checksum[0]);
        return 3;
    }
    std::vector<uint8_t> patched, second;
    const auto *variant = sky::identify(source);
    if (!variant || !sky::rewrite(*variant, source, patched) || sky::identify(patched) ||
        dxbc_patch::RewriteSkyReduction(patched.data(), patched.size(), second)) {
        return 4;
    }
    auto corrupt = source;
    corrupt.back() ^= 1;
    if (sky::rewrite(*variant, corrupt, second)) {
        return 7;
    }
    // Neither a third-party shader nor the already-fixed Miru variant should be rewritten.
    corrupt[4] ^= 1;
    if (sky::identify(corrupt)) {
        return 8;
    }
    corrupt.resize(variant->size + 32);
    std::memcpy(corrupt.data() + 4, variant->miru, 16);
    if (sky::identify(corrupt) != variant || sky::rewrite(*variant, corrupt, second)) {
        return 9;
    }
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                                 D3D11_SDK_VERSION, &device, nullptr, nullptr))) {
        return 5;
    }
    for (const auto &code : {source, patched}) {
        Microsoft::WRL::ComPtr<ID3D11ComputeShader> shader;
        const auto hr = device->CreateComputeShader(code.data(), code.size(), nullptr, &shader);
        std::printf("%zu bytes: WARP 0x%08lx\n", code.size(), hr);
        if (FAILED(hr)) {
            return 6;
        }
    }
    return 0;
}
