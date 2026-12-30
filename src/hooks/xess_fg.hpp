#pragma once

#include <cstdint>

#include <dxgi1_5.h>

struct ID3D12CommandQueue;
struct ID3D12Device;
namespace streamline_fg {
    struct Inputs;
}

// XeSS Frame Generation with the Xe Low Latency it requires. Runs on any GPU
// with Shader Model 6.4 and does not need XeSS upscaling. libxess_fg.dll and
// libxell.dll load at run time from beside the ASI.
namespace xess_fg {
    // Standalone XeLL for FidelityFX on Intel. No XeSS FG runtime required.
    auto create_latency(ID3D12Device *device) -> bool;
    // Frame generation needs the depth direction up front; a camera that
    // disagrees with it later is presented without generated frames.
    auto create(ID3D12Device                *device,
                IDXGIFactory4               *factory,
                ID3D12CommandQueue          *queue,
                HWND                         window,
                const DXGI_SWAP_CHAIN_DESC1 &desc,
                bool                         depth_inverted,
                IDXGISwapChain3            **out) -> bool;
    auto active() -> bool;

    // ---- the game's main thread, around handing the simulated frame to the
    // renderer. after_kick() starts the next frame: XeLL sleeps in it.
    void before_kick();
    void after_kick();

    // ---- the game's Present: the id of the frame being presented, or 0 for
    // one from outside the main loop (loading screens, videos).
    auto take_frame() -> std::uint32_t;

    // Only while the GPU is idle. Zero disables the limit.
    auto set_interval(unsigned microseconds) -> bool;

    // ---- presenter thread. Inputs must stay valid until Present returns.
    void prepare(std::uint32_t id, const streamline_fg::Inputs *inputs, bool generate);
    void present_start(std::uint32_t id);
    void present_end(std::uint32_t id);

    void pause();    // Frame generation off until the next prepare().
    void shutdown(); // After releasing the swap chain and its buffers, GPU idle.
} // namespace xess_fg
