#pragma once

struct ID3D12Device;
struct IDXGISwapChain;

namespace antilag {
    auto init(ID3D12Device *device) -> bool;
    void shutdown();                        // Before releasing the proxy device.
    void before_input(unsigned fps); // Once per real frame, before the next frame starts.
    void mark_end_of_frame_rendering(IDXGISwapChain *chain);
} // namespace antilag
