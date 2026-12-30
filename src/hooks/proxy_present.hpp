#pragma once

#include <d3d11.h>
#include <dxgi.h>

#include <Windows.h>

#include "hooks/streamline_fg.hpp"

// Presents the game's D3D11 frames through a D3D12 swap chain of our own, as
// all frame generation backends use D3D12.
//
// The game's swap chain is created on a hidden window, so every call the game
// makes on it still works; its Present copies the back buffer into a texture
// shared with a D3D12 device on the same adapter and hands it to a presenter
// thread, which presents it through Streamline, FidelityFX or XeSS.
namespace proxy_present {
    enum class Provider { off, dlss, fsr, xess };
    inline Provider provider = Provider::off;
    inline bool enabled = false;
    void bind_pause_manager(HMODULE engine);
    // Creates the D3D12 device, queue and swap chain for `window`, sized and
    // formatted like the game's back buffer. Returns the hidden window the
    // game's swap chain should be created on, or nullptr to present normally.
    auto create(IUnknown *d3d11_device, HWND window, UINT width, UINT height, DXGI_FORMAT format,
                bool tearing) -> HWND;
    // The game's swap chain, once created on the hidden window.
    void attach(IUnknown *game_chain);
    // The game's swap chain could not be made on the hidden window.
    void cancel();

    // The game's window behind one of our hidden windows; others unchanged.
    auto real_window(HWND window) -> HWND;

    // Handles a Present of the attached game swap chain. Returns false for any
    // other swap chain (or before attach), which presents normally.
    auto present(IUnknown *chain, UINT sync, UINT flags, HRESULT &result) -> bool;

    // The size a ResizeBuffers with width/height 0 should take: the game's
    // window, not the hidden one.
    auto resize_size(IUnknown *chain, UINT &width, UINT &height) -> bool;

    // ---- Frame generation inputs on the immediate context between two Presents

    auto wants_inputs() -> bool;
    // The scene's depth (R32_FLOAT) and motion (R16G16_FLOAT, pixels).
    void submit_inputs(ID3D11DeviceContext *ctx, ID3D11Texture2D *depth, ID3D11Texture2D *motion,
                       UINT width, UINT height, ID3D11RenderTargetView *scene, const streamline_fg::Camera &camera);
} // namespace proxy_present
