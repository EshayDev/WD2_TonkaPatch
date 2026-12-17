#include "hooks/flip_model.hpp"
#include "hooks/proxy_present.hpp"

#include <array>
#include <atomic>
#include <cstring>
#include <utility>

#include <d3d11.h>
#include <dxgi1_5.h>
#include <wrl/client.h>
#include <safetyhook/mid_hook.hpp>

#include "logger.hpp"
#include "win32/image.hpp"

namespace {
    using Microsoft::WRL::ComPtr;
    using safetyhook::Context;
    using safetyhook::MidHook;
    constexpr auto linear = DXGI_FORMAT_R8G8B8A8_UNORM;
    constexpr auto srgb = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    constexpr UINT tearing = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    bool allow_tearing {};

    // Private data follows the object's lifetime without retaining a buffer across ResizeBuffers.
    constexpr GUID marker {0x328d00d9, 0x5fbb, 0x48cc, {0xb3, 0x16, 0x13, 0x75, 0x4e, 0x44, 0x81, 0x57}};

    bool marked(auto *object, UINT &flags) {
        UINT size = sizeof(flags);
        return SUCCEEDED(object->GetPrivateData(marker, &size, &flags)) && size == sizeof(flags);
    }

    bool mark_buffer(IDXGISwapChain *chain) {
        ComPtr<ID3D11Texture2D> buffer;
        constexpr UINT value = 1;
        return SUCCEEDED(chain->GetBuffer(0, IID_PPV_ARGS(&buffer))) &&
               SUCCEEDED(buffer->SetPrivateData(marker, sizeof(value), &value));
    }

    bool supports_tearing(IDXGIFactory *factory) {
        ComPtr<IDXGIFactory5> newer;
        BOOL supported {};
        return allow_tearing && SUCCEEDED(factory->QueryInterface(IID_PPV_ARGS(&newer))) &&
               SUCCEEDED(newer->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                                     &supported, sizeof(supported))) && supported;
    }

    HRESULT create(IDXGIFactory *factory, IUnknown *device, DXGI_SWAP_CHAIN_DESC *desc,
                   IDXGISwapChain **out) {
        if (desc->Windowed && desc->SwapEffect == DXGI_SWAP_EFFECT_DISCARD &&
            desc->BufferCount == 1 && desc->BufferDesc.Format == srgb &&
            desc->SampleDesc.Count == 1 && desc->SampleDesc.Quality == 0) {
            auto flip = *desc;
            flip.BufferDesc.Format = linear;
            flip.BufferCount = 2;
            flip.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            UINT flags = supports_tearing(factory) ? tearing : 0;
            flip.Flags |= flags;
            HWND hidden = nullptr;
            if (proxy_present::enabled) {
                hidden = proxy_present::create(device, flip.OutputWindow, flip.BufferDesc.Width,
                                               flip.BufferDesc.Height, linear, flags != 0);
                if (hidden) flip.OutputWindow = hidden;
            }
            ComPtr<IDXGISwapChain> chain;
            auto hr = factory->CreateSwapChain(device, &flip, &chain);
            if (FAILED(hr) && flags) {
                flags = 0;
                flip.Flags &= ~tearing;
                hr = factory->CreateSwapChain(device, &flip, chain.ReleaseAndGetAddressOf());
            }
            if (SUCCEEDED(hr)) {
                hr = chain->SetPrivateData(marker, sizeof(flags), &flags);
            }
            if (SUCCEEDED(hr) && mark_buffer(chain.Get())) {
                DXGI_SWAP_CHAIN_DESC actual {};
                chain->GetDesc(&actual);
                if (hidden) proxy_present::attach(chain.Get());
                log::get()->info("Flip chain: {}x{}, effect {}, format {}, buffers {}, flags {:#x}",
                                 actual.BufferDesc.Width, actual.BufferDesc.Height,
                                 int(actual.SwapEffect), int(actual.BufferDesc.Format),
                                 actual.BufferCount, actual.Flags);
                *out = chain.Detach();
                return hr;
            }
            chain.Reset();
            if (hidden) proxy_present::cancel();
            log::get()->warn("Flip creation or tagging failed ({:#x}); using stock chain", unsigned(hr));
        }
        return factory->CreateSwapChain(device, desc, out);
    }

    HRESULT resize(IDXGISwapChain *chain, UINT count, UINT width, UINT height, DXGI_FORMAT format,
                   UINT flags) {
        UINT extra {};
        if (!marked(chain, extra)) {
            return chain->ResizeBuffers(count, width, height, format, flags);
        }
        if (!width || !height) proxy_present::resize_size(chain, width, height);
        auto hr = chain->ResizeBuffers(count == 1 ? 2 : count, width, height,
                                       format == srgb ? linear : format, flags | extra);
        if (SUCCEEDED(hr) && !mark_buffer(chain)) {
            log::get()->error("Could not tag resized back buffer");
        }
        log::get()->info("ResizeBuffers {}x{}: {:#x}", width, height, unsigned(hr));
        return hr;
    }

    // Only Disrupt's recreation code needs the original descriptor. Overlays see real DXGI data.
    HRESULT describe(IDXGISwapChain *chain, DXGI_SWAP_CHAIN_DESC *desc) {
        auto hr = chain->GetDesc(desc);
        UINT extra {};
        if (SUCCEEDED(hr) && marked(chain, extra)) {
            desc->BufferDesc.Format = srgb;
            desc->BufferCount = 1;
            desc->SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
            desc->Flags &= ~extra;
            if (proxy_present::enabled) desc->OutputWindow = proxy_present::real_window(desc->OutputWindow);
        }
        return hr;
    }

    // The second recreation branch still owns the old chain on this HWND. DXGI forbids
    // a second flip chain. Return an owned reference like CreateSwapChain would.
    HRESULT reuse(IDXGISwapChain *chain, IUnknown *, DXGI_SWAP_CHAIN_DESC *desc, IDXGISwapChain **out) {
        *out = nullptr;
        auto hr = resize(chain, 0, desc->BufferDesc.Width, desc->BufferDesc.Height,
                         DXGI_FORMAT_UNKNOWN, desc->Flags);
        if (SUCCEEDED(hr)) {
            chain->AddRef();
            *out = chain;
        }
        return hr;
    }

    HRESULT game_view(ID3D11Device *device, ID3D11Resource *resource,
                      const D3D11_RENDER_TARGET_VIEW_DESC *desc, ID3D11RenderTargetView **out) {
        UINT tag {};
        if (resource && (!desc || desc->Format == linear || desc->Format == DXGI_FORMAT_UNKNOWN) &&
            marked(resource, tag)) {
            D3D11_RENDER_TARGET_VIEW_DESC view {};
            if (desc) {
                view = *desc;
            } else {
                view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            }
            view.Format = srgb;
            auto hr = device->CreateRenderTargetView(resource, &view, out);
            if (SUCCEEDED(hr)) {
                static std::atomic_flag logged {};
                if (!logged.test_and_set()) {
                    log::get()->info("Game back-buffer RTV: {} -> sRGB. Overlay default remains UNORM",
                                     desc ? int(desc->Format) : 0);
                }
                return hr;
            }
            static std::atomic_flag warned {};
            if (!warned.test_and_set()) {
                log::get()->warn("Game sRGB view rejected: {:#x}", unsigned(hr));
            }
        }
        return device->CreateRenderTargetView(resource, desc, out);
    }

    HRESULT present(IDXGISwapChain *chain, UINT interval, UINT flags) {
        UINT extra {};
        if (!marked(chain, extra)) {
            return chain->Present(interval, flags);
        }
        HRESULT result {};
        if (flags & DXGI_PRESENT_TEST) {
            return proxy_present::present(chain, interval, flags, result) ? result : chain->Present(interval, flags);
        }
        BOOL fullscreen {};
        if (extra && !interval && SUCCEEDED(chain->GetFullscreenState(&fullscreen, nullptr)) && !fullscreen) {
            flags |= DXGI_PRESENT_ALLOW_TEARING;
        }

        if (proxy_present::wants_inputs()) {
            streamline_fg::before_kick();
            if (proxy_present::present(chain, interval, flags, result)) {
                streamline_fg::after_kick();
                return result;
            }
        }
        // Successful flip presents unbind buffer zero. Keep the engine's cached OM state valid.
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        ComPtr<ID3D11DepthStencilView> depth;
        ID3D11RenderTargetView *views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] {};
        if (SUCCEEDED(chain->GetDevice(IID_PPV_ARGS(&device)))) {
            device->GetImmediateContext(&context);
            context->OMGetRenderTargets(_countof(views), views, &depth);
        }
        auto hr = chain->Present(interval, flags);
        UINT count = _countof(views);
        while (count && !views[count - 1]) {
            --count;
        }
        if (count && SUCCEEDED(hr)) {
            context->OMSetRenderTargets(count, views, depth.Get());
        }
        for (auto *view : views) {
            if (view) {
                view->Release();
            }
        }
        static std::atomic<UINT> last {~0u};
        const UINT mode = (interval << 16) | flags;
        if (last.exchange(mode) != mode) {
            log::get()->info("Present interval {}, flags {:#x}, result {:#x}", interval, flags, unsigned(hr));
        }
        return hr;
    }

    // Redirect just the imminent indirect call, not the shared COM vtable. The object's
    // methods still go through RTSS and other overlays, including when called by us.
    template <size_t Slot, auto Method>
    auto dispatch() -> uintptr_t {
        static const auto table = [] {
            std::array<decltype(Method), Slot + 1> entries {};
            entries[Slot] = Method;
            return entries;
        }();
        return reinterpret_cast<uintptr_t>(table.data());
    }

    void recreate(Context &ctx) {
        auto *old = *reinterpret_cast<IDXGISwapChain **>(ctx.rsi + 8);
        UINT extra {};
        if (old && marked(old, extra)) {
            ctx.rcx = reinterpret_cast<uintptr_t>(old);
            ctx.rax = dispatch<10, reuse>();
        } else {
            ctx.rax = dispatch<10, create>();
        }
    }

    struct Site {
        unsigned steam_rva;
        unsigned ubi_rva;
        unsigned plus_rva;
        unsigned char bytes[6];
        void (*callback)(Context &);
        const unsigned char *ubi_bytes = nullptr;
    };
    constexpr unsigned char ubi_create_jump[6] {0xff,0x50,0x50,0xe9,0x94,0x00};
    constexpr Site sites[] {
        {0x6EF2A00, 0xD125760, 0xFB7D520, {0xff,0x50,0x50,0x89,0xc1,0x89}, [](Context &c) { c.rax = dispatch<10, create>(); }},
        {0x6EFA309, 0xD145997, 0xFBA2FE7, {0xff,0x50,0x50,0xe9,0x98,0x00}, [](Context &c) { c.rax = dispatch<10, create>(); }, ubi_create_jump},
        {0x6EFA339, 0xD1459C5, 0xFBA3015, {0xff,0x50,0x50,0x48,0x8b,0x8c}, recreate},
        {0x6EFA282, 0xD145910, 0xFBA2F60, {0xff,0x50,0x60,0x44,0x39,0x74}, [](Context &c) { c.rax = dispatch<12, describe>(); }},
        {0x6EFA192, 0xD145542, 0xFBA2812, {0x41,0xff,0x52,0x68,0x89,0xc1}, [](Context &c) { c.r10 = dispatch<13, resize>(); }},
        {0x6F0DE24, 0xD1AB2CD, 0xFC1252D, {0xff,0x50,0x48,0x89,0xc1,0x89}, [](Context &c) { c.rax = dispatch<9, game_view>(); }},
        {0x6EF83DD, 0xD13E357, 0xFB9A3F7, {0xff,0x50,0x40,0x89,0xc1,0x89}, [](Context &c) { c.rax = dispatch<8, present>(); }},
    };
    using Hooks = std::array<MidHook, std::size(sites)>;
    Hooks installed;
} // namespace

void hooks::install_flip_model(HMODULE engine, bool enable_tearing) noexcept {
    if (!win32::supported_engine(engine)) {
        log::get()->warn("Unsupported Disrupt build");
        return;
    }
    Hooks pending;
    const bool ubi = win32::ubisoft(engine);
    const bool plus = win32::plus(engine);
    for (size_t i = 0; i < pending.size(); ++i) {
        const auto &site = sites[i];
        const auto rva = plus ? site.plus_rva : ubi ? site.ubi_rva : site.steam_rva;
        const auto *bytes = ubi && site.ubi_bytes ? site.ubi_bytes : site.bytes;
        auto *address = reinterpret_cast<unsigned char *>(engine) + rva;
        if (!win32::readable(address, sizeof(site.bytes)) ||
            std::memcmp(address, bytes, sizeof(site.bytes))) {
            log::get()->warn("Flip model signature mismatch at {:#x}", rva);
            return;
        }
        auto hook = MidHook::create(address, site.callback, MidHook::StartDisabled);
        if (!hook) {
            log::get()->error("Cannot hook flip model at {:#x}", rva);
            return;
        }
        pending[i] = std::move(*hook);
    }
    allow_tearing = enable_tearing;
    for (auto &hook : pending) {
        if (!hook.enable()) {
            log::get()->error("Cannot enable flip model hooks");
            return;
        }
    }
    installed = std::move(pending);
    log::get()->info("Waiting for windowed swap chain");
}
