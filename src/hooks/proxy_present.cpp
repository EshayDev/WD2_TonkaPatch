#include "hooks/proxy_present.hpp"

#include <cstdint>
#include <cstring>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <d3d11_4.h>
#include <d3d12.h>
#include <deque>
#include <dxgi1_6.h>
#include <mutex>
#include <utility>
#include <vector>
#include <wrl/client.h>

#include <Windows.h>

#include "logger.hpp" // IWYU pragma: keep

#include "hooks/antilag.hpp"
#include "hooks/fsr_fg.hpp"
#include "hooks/streamline_fg.hpp"
#include "hooks/xess_fg.hpp"
#include "win32/image.hpp"

// The game's side, one slot of shared textures per frame:
//   Scene resolve:     copy depth, motion and the native scene before the HUD
//   Present:           copy the back buffer; signal the shared fence; flush;
//                      queue the slot for the presenter thread and return
// Presenter thread (ours), so neither the game's job threads nor its main
// thread wait for the provider's pacing:
//   D3D12: wait for the shared fence; copy to the back buffer; prepare FG;
//   Present; signal the fence that releases the slot
// At most kQueued frames wait for the presenter; past that the game's Present waits, as a real one would.

namespace proxy_present {
    namespace {
        using Microsoft::WRL::ComPtr;
        using Clock = std::chrono::steady_clock;

        double refresh_rate(HMONITOR monitor) {
            MONITORINFOEXW info {};
            info.cbSize = sizeof(info);
            if (!monitor || !GetMonitorInfoW(monitor, &info))
                return 0;
            // Preserve fractional rates: EnumDisplaySettings can report 179.98 as 179.
            UINT32 count {}, modes {};
            if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &count, &modes) == ERROR_SUCCESS) {
                std::vector<DISPLAYCONFIG_PATH_INFO> paths(count);
                std::vector<DISPLAYCONFIG_MODE_INFO> config(modes);
                if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,
                                       &count,
                                       paths.data(),
                                       &modes,
                                       config.data(),
                                       nullptr) == ERROR_SUCCESS) {
                    paths.resize(count);
                    for (const auto &path : paths) {
                        DISPLAYCONFIG_SOURCE_DEVICE_NAME name {};
                        name.header     = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
                                           sizeof(name),
                                           path.sourceInfo.adapterId,
                                           path.sourceInfo.id};
                        const auto rate = path.targetInfo.refreshRate;
                        if (rate.Denominator && rate.Numerator &&
                            DisplayConfigGetDeviceInfo(&name.header) == ERROR_SUCCESS &&
                            wcscmp(name.viewGdiDeviceName, info.szDevice) == 0)
                            return static_cast<double>(rate.Numerator) / rate.Denominator;
                    }
                }
            }
            DEVMODEW mode {};
            mode.dmSize = sizeof(mode);
            return EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)
                       ? mode.dmDisplayFrequency
                       : 0;
        }

        unsigned output_limit(double hz) {
            const double fps = std::round(hz - 0.00028 * hz * hz);
            return fps > 1 ? static_cast<unsigned>(fps) : 0;
        }

        constexpr UINT        kBuffers = 3;
        constexpr UINT        kSlots   = 6;
        constexpr std::size_t kQueued  = 1;
        constexpr DWORD       kWaitMs  = 2000;
        // Scene frames in a row before frames are generated (after a menu or load).
        constexpr int kWarmup = 10;

        const unsigned char *const volatile *pause_manager {};

        // Disrupt still submits a full 3D scene under the map and pause UI.
        // Check requests too: a session may continue simulating behind a menu.
        bool in_menu() {
            const auto *manager = pause_manager ? *pause_manager : nullptr;
            if (!manager) return false;
            // WD2's pause update (Steam 67FA833, Ubisoft ABCC57B) uses the
            // upper half of the packed array metadata and masks its flag bit.
            const auto requests = *reinterpret_cast<const std::uint32_t *>(manager + 0xac) & 0x7fffffffU;
            const bool paused = manager[0xe0] || manager[0xe5];
            return paused || (requests && !manager[0xe6]);
        }

        auto failed(HRESULT hr, const char *what) -> bool {
            if (SUCCEEDED(hr)) {
                return false;
            }
            log::get()->error("ProxyPresent: {} failed (0x{:08X})",
                              what,
                              static_cast<std::uint32_t>(hr));
            return true;
        }

        auto identity(IUnknown *p) -> void * {
            IUnknown *id = nullptr;
            if (p != nullptr && SUCCEEDED(p->QueryInterface(IID_PPV_ARGS(&id)))) {
                id->Release();
            }
            return id;
        }

        // One texture in both APIs.
        struct Shared {
            ComPtr<ID3D12Resource>  tex12;
            ComPtr<ID3D11Texture2D> tex11;
        };

        struct Slot {
            Shared color;
            Shared depth;
            Shared motion;
            Shared hudless;
            UINT width {}, height {};
            // Filled since the last Present; guarded by State::mutex.
            bool                  has_inputs  = false;
            streamline_fg::Camera camera;
        };

        struct Frame {
            UINT                  slot         = 0;
            std::uint64_t         shared_value = 0;
            UINT                  sync         = 0;
            bool                  tear         = false;
            std::uint32_t         id           = 0;
            bool                  has_inputs   = false;
            bool                  generate     = false;
            streamline_fg::Camera camera;
        };

        struct State {
            std::mutex        mutex;
            bool              ready  = false;
            bool              broken = false; // resize failed; skip presents until the next one
            HWND              window = nullptr;
            void             *device = nullptr; // identity of the game's D3D11 device
            std::vector<HWND> hidden;

            ComPtr<ID3D11Device5>        dev11;
            ComPtr<ID3D11DeviceContext4> ctx11;
            ComPtr<ID3D11Fence>          fence11;

            ComPtr<IDXGIFactory4>      factory;
            ComPtr<ID3D12Device>       dev12;
            ComPtr<ID3D12CommandQueue> queue;
            ComPtr<IDXGISwapChain3>    chain;
            ComPtr<ID3D12Fence>        shared12; // signalled by D3D11, waited on by D3D12
            std::uint64_t              shared_value = 0;
            ComPtr<ID3D12Fence>        fence;
            std::uint64_t              fence_value = 0; // presenter, or any thread after drain()

            std::array<ComPtr<ID3D12CommandAllocator>, kBuffers> allocators;
            std::array<std::uint64_t, kBuffers>                  allocator_busy {};
            ComPtr<ID3D12GraphicsCommandList>                    list;
            std::array<ComPtr<ID3D12Resource>, kBuffers>         backbuffers;
            std::array<Slot, kSlots>                             slots;
            UINT                                                 current = 0;
            bool opened = false; // the current slot is free to write

            UINT        width   = 0;
            UINT        height  = 0;
            DXGI_FORMAT format  = DXGI_FORMAT_UNKNOWN;
            bool        tearing = false;
            HANDLE      event   = nullptr; // game side
            int         warm    = 0;       // scene frames in a row
            unsigned    output_cap = 0;
            unsigned    xell_interval = 0;
            Clock::time_point refresh_at {};
            std::atomic<bool> fsr_generating {false};

            // Game -> presenter thread. The presenter never takes `mutex`.
            std::mutex                        qmutex;
            std::condition_variable           qcv;
            std::deque<Frame>                 pending;
            bool                              presenting = false; // presenter has a frame
            std::array<std::uint64_t, kSlots> slot_busy {};       // D3D12 fence: done with it
            HRESULT                           presented       = S_OK;
            HANDLE                            presenter_event = nullptr;
            int                               odd_results     = 0;
        };

        auto state() -> State & {
            // Workers live until process exit; never destroy their locks under loader lock.
            static auto *s = new State;
            return *s;
        }

        // Read without locks by every Present in the process.
        std::atomic<void *> g_game {nullptr};       // identity of the game's swap chain
        std::atomic<bool>   g_running {false};      // game's chain attached

        void wait_fence(State &s, std::uint64_t value, HANDLE event) {
            if (value == 0 || s.fence->GetCompletedValue() >= value) {
                return;
            }
            if (SUCCEEDED(s.fence->SetEventOnCompletion(value, event))) {
                WaitForSingleObject(event, kWaitMs);
            }
        }

        // Until the presenter thread has nothing queued or in hand; it then
        // leaves every D3D12 object alone until the next frame is queued.
        void drain(State &s) {
            std::unique_lock q(s.qmutex);
            s.qcv.wait(q, [&] { return s.pending.empty() && !s.presenting; });
        }

        void wait_idle(State &s) {
            if (s.queue && s.fence && SUCCEEDED(s.queue->Signal(s.fence.Get(), ++s.fence_value))) {
                wait_fence(s, s.fence_value, s.event);
            }
        }

        void drop_sized(State &s) {
            for (auto &slot : s.slots) {
                slot = {};
            }
            for (auto &b : s.backbuffers) {
                b.Reset();
            }
            s.slot_busy = {};
            s.opened    = false;
            s.warm      = 0;
        }

        void finish_d3d11(State &s) {
            if (!s.ctx11 || !s.fence11) {
                return;
            }
            s.ctx11->Signal(s.fence11.Get(), ++s.shared_value);
            s.ctx11->Flush();
            if (s.shared12->GetCompletedValue() < s.shared_value &&
                SUCCEEDED(s.shared12->SetEventOnCompletion(s.shared_value, s.event))) {
                WaitForSingleObject(s.event, kWaitMs);
            }
        }

        void pause_generation(State &s) {
            drain(s);
            finish_d3d11(s);
            streamline_fg::pause();
            xess_fg::pause();
            wait_idle(s);
            if (provider == Provider::fsr) {
                s.fsr_generating.store(false);
                fsr_fg::pause();
            }
        }

        void release(State &s) {
            g_running.store(false);
            g_game.store(nullptr);
            pause_generation(s);
            streamline_fg::detach();
            drop_sized(s);
            s.chain.Reset();
            if (provider == Provider::fsr) {
                fsr_fg::shutdown();
                antilag::shutdown();
            }
            xess_fg::shutdown();
            s.output_cap = s.xell_interval = 0;
            s.refresh_at = {};
            s.list.Reset();
            for (auto &a : s.allocators) {
                a.Reset();
            }
            s.allocator_busy = {};
            s.fence.Reset();
            s.shared12.Reset();
            s.fence11.Reset();
            s.queue.Reset();
            s.dev12.Reset();
            s.factory.Reset();
            s.ctx11.Reset();
            s.dev11.Reset();
            s.ready  = false;
            s.broken = false;
            s.device = nullptr;
        }

        auto swap_chain_flags(const State &s) -> UINT {
            return s.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0U;
        }

        auto create_shared(State &s, DXGI_FORMAT format, Shared &out, UINT w = 0, UINT h = 0) -> bool {
            const D3D12_HEAP_PROPERTIES heap {D3D12_HEAP_TYPE_DEFAULT,
                                              D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                              D3D12_MEMORY_POOL_UNKNOWN,
                                              0,
                                              0};
            D3D12_RESOURCE_DESC desc {};
            desc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width            = w ? w : s.width;
            desc.Height           = h ? h : s.height;
            desc.DepthOrArraySize = 1;
            desc.MipLevels        = 1;
            desc.Format           = format;
            desc.SampleDesc       = {1, 0};
            desc.Layout           = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            desc.Flags            = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET |
                         D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
            if (failed(s.dev12->CreateCommittedResource(&heap,
                                                        D3D12_HEAP_FLAG_SHARED,
                                                        &desc,
                                                        D3D12_RESOURCE_STATE_COMMON,
                                                        nullptr,
                                                        IID_PPV_ARGS(&out.tex12)),
                       "CreateCommittedResource (shared)")) {
                return false;
            }
            HANDLE handle = nullptr;
            if (failed(s.dev12->CreateSharedHandle(out.tex12.Get(),
                                                   nullptr,
                                                   GENERIC_ALL,
                                                   nullptr,
                                                   &handle),
                       "CreateSharedHandle")) {
                return false;
            }
            const HRESULT hr = s.dev11->OpenSharedResource1(handle, IID_PPV_ARGS(&out.tex11));
            CloseHandle(handle);
            return !failed(hr, "OpenSharedResource1");
        }

        auto create_sized(State &s) -> bool {
            for (UINT i = 0; i < kBuffers; ++i) {
                if (failed(s.chain->GetBuffer(i, IID_PPV_ARGS(&s.backbuffers.at(i))),
                           "GetBuffer")) {
                    return false;
                }
            }
            for (auto &slot : s.slots) {
                if (!create_shared(s, s.format, slot.color) ||
                    !create_shared(s, s.format, slot.hudless)) {
                    return false;
                }
            }
            return true;
        }

        auto init(State &s, IUnknown *device, HWND window) -> bool {
            if (s.event == nullptr) {
                s.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            }
            if (failed(device->QueryInterface(IID_PPV_ARGS(&s.dev11)), "ID3D11Device5")) {
                return false;
            }
            ComPtr<ID3D11DeviceContext3> ctx3;
            s.dev11->GetImmediateContext3(&ctx3);
            if (!ctx3 || failed(ctx3.As(&s.ctx11), "ID3D11DeviceContext4")) {
                return false;
            }
            ComPtr<IDXGIDevice>  dxgi_device;
            ComPtr<IDXGIAdapter> game_adapter;
            DXGI_ADAPTER_DESC    adesc {};
            if (failed(s.dev11.As(&dxgi_device), "IDXGIDevice") ||
                failed(dxgi_device->GetAdapter(&game_adapter), "IDXGIDevice::GetAdapter") ||
                failed(game_adapter->GetDesc(&adesc), "IDXGIAdapter::GetDesc")) {
                return false;
            }
            const bool dlss = provider == Provider::dlss;
            const bool fsr = provider == Provider::fsr;
            const bool started = (dlss || (fsr && adesc.VendorId == 0x10de)) &&
                                 streamline_fg::start(fsr);
            if (dlss && !started) {
                return false;
            }

            HMODULE    d3d12 = GetModuleHandleW(L"d3d12.dll");
            const auto create_device =
                d3d12 != nullptr ? reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(
                                       GetProcAddress(d3d12, "D3D12CreateDevice"))
                                 : nullptr;
            if (create_device == nullptr) {
                log::get()->error("ProxyPresent: d3d12.dll not available");
                return false;
            }
            ComPtr<IDXGIAdapter1> adapter;
            if (failed(CreateDXGIFactory2(0, IID_PPV_ARGS(&s.factory)), "CreateDXGIFactory2") ||
                failed(s.factory->EnumAdapterByLuid(adesc.AdapterLuid, IID_PPV_ARGS(&adapter)),
                       "EnumAdapterByLuid") ||
                failed(create_device(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&s.dev12)),
                       "D3D12CreateDevice")) {
                return false;
            }
            const bool reflex = started && streamline_fg::attach(s.dev12.Get());
            if (dlss && !reflex) {
                return false;
            }
            if (fsr && !reflex &&
                !(adesc.VendorId == 0x1002 && antilag::init(s.dev12.Get())) &&
                !(adesc.VendorId == 0x8086 && xess_fg::create_latency(s.dev12.Get()))) {
                log::get()->warn("FSR FG: no native latency provider, VRR cap unavailable");
            }
            // Streamline's factory from here: the swap chain it makes is the
            // one DLSS-G works on.
            if (dlss) {
                void      *p  = s.factory.Detach();
                const bool ok = streamline_fg::upgrade(&p);
                s.factory.Attach(static_cast<IDXGIFactory4 *>(p));
                if (!ok) {
                    return false;
                }
            }

            D3D12_COMMAND_QUEUE_DESC qdesc {};
            qdesc.Type     = D3D12_COMMAND_LIST_TYPE_DIRECT;
            qdesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
            if (failed(s.dev12->CreateCommandQueue(&qdesc, IID_PPV_ARGS(&s.queue)),
                       "CreateCommandQueue") ||
                failed(s.dev12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&s.fence)),
                       "CreateFence")) {
                return false;
            }
            s.fence_value = 0;
            for (auto &a : s.allocators) {
                if (failed(s.dev12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                           IID_PPV_ARGS(&a)),
                           "CreateCommandAllocator")) {
                    return false;
                }
            }
            if (failed(s.dev12->CreateCommandList(0,
                                                  D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                  s.allocators[0].Get(),
                                                  nullptr,
                                                  IID_PPV_ARGS(&s.list)),
                       "CreateCommandList")) {
                return false;
            }
            s.list->Close();

            // The fence D3D11 signals when a frame is copied out, waited on by D3D12.
            if (failed(s.dev12->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&s.shared12)),
                       "CreateFence (shared)")) {
                return false;
            }
            s.shared_value = 0;
            HANDLE handle  = nullptr;
            if (failed(s.dev12->CreateSharedHandle(s.shared12.Get(),
                                                   nullptr,
                                                   GENERIC_ALL,
                                                   nullptr,
                                                   &handle),
                       "CreateSharedHandle (fence)")) {
                return false;
            }
            const HRESULT hr = s.dev11->OpenSharedFence(handle, IID_PPV_ARGS(&s.fence11));
            CloseHandle(handle);
            if (failed(hr, "OpenSharedFence")) {
                return false;
            }

            DXGI_SWAP_CHAIN_DESC1 desc {};
            desc.Width       = s.width;
            desc.Height      = s.height;
            desc.Format      = s.format;
            desc.SampleDesc  = {1, 0};
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.BufferCount = kBuffers;
            desc.Scaling     = DXGI_SCALING_STRETCH;
            desc.SwapEffect  = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            desc.AlphaMode   = DXGI_ALPHA_MODE_IGNORE;
            desc.Flags       = swap_chain_flags(s);
            ComPtr<IDXGISwapChain1> created;
            if (fsr) {
                if (!fsr_fg::create(s.factory.Get(), s.queue.Get(), window, desc, &s.chain))
                    return false;
            } else if (provider == Provider::xess) {
                // WD2's scene depth is reversed Z, including at native resolution.
                if (!xess_fg::create(s.dev12.Get(), s.factory.Get(), s.queue.Get(), window,
                                     desc, true, &s.chain))
                    return false;
            } else if (failed(s.factory->CreateSwapChainForHwnd(s.queue.Get(), window, &desc,
                                                                nullptr, nullptr, &created),
                              "CreateSwapChainForHwnd") ||
                       failed(created.As(&s.chain), "IDXGISwapChain3")) {
                return false;
            }
            s.factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
            if (!create_sized(s)) {
                return false;
            }
            log::get()->info(
                "ProxyPresent: presenting {}x{} format {} through D3D12 (tearing {}, {} buffers, {} slots)",
                s.width,
                s.height,
                static_cast<int>(s.format),
                s.tearing,
                kBuffers,
                kSlots);
            return true;
        }

        // The hidden windows live on a thread of ours that pumps messages.
        // Windows sends messages to every top-level window (and waits for the
        // reply) on display and setting changes; a window owned by a game
        // thread that never pumps would hang whoever sent them. It would also
        // be destroyed with that thread.
        constexpr UINT       kMakeWindow = WM_APP + 1;
        const wchar_t *const kClass      = L"TonkaPatchProxyPresent";
        HWND                 g_manager   = nullptr; // message-only, on the window thread

        auto CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            if (hwnd == g_manager && msg == kMakeWindow) {
                // Never shown: the game's swap chain lives on it so its calls
                // keep working, while our swap chain owns the real window.
                return reinterpret_cast<LRESULT>(
                    CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                    kClass,
                                    L"TonkaPatch proxy",
                                    WS_POPUP,
                                    0,
                                    0,
                                    static_cast<int>(wp),
                                    static_cast<int>(lp),
                                    nullptr,
                                    nullptr,
                                    GetModuleHandleW(nullptr),
                                    nullptr));
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        }

        DWORD WINAPI window_thread(LPVOID ready) {
            WNDCLASSEXW wc {};
            wc.cbSize        = sizeof(wc);
            wc.lpfnWndProc   = window_proc;
            wc.hInstance     = GetModuleHandleW(nullptr);
            wc.lpszClassName = kClass;
            RegisterClassExW(&wc);
            g_manager = CreateWindowExW(0,
                                        kClass,
                                        L"",
                                        0,
                                        0,
                                        0,
                                        0,
                                        0,
                                        HWND_MESSAGE,
                                        nullptr,
                                        GetModuleHandleW(nullptr),
                                        nullptr);
            SetEvent(static_cast<HANDLE>(ready));
            MSG msg {};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            return 0;
        }

        auto hidden_window(State &s, UINT width, UINT height) -> HWND {
            static std::once_flag once;
            std::call_once(once, [] {
                HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr); // kept for the process
                if (HANDLE t = CreateThread(nullptr, 0, &window_thread, ready, 0, nullptr)) {
                    WaitForSingleObject(ready, 5000);
                    CloseHandle(t);
                }
            });
            if (g_manager == nullptr) {
                log::get()->error("ProxyPresent: window thread failed");
                return nullptr;
            }
            // A new one per game swap chain: the old chain may still be alive
            // on the previous one while the game makes its replacement.
            DWORD_PTR result = 0;
            if (SendMessageTimeoutW(g_manager,
                                    kMakeWindow,
                                    width,
                                    static_cast<LPARAM>(height),
                                    SMTO_BLOCK,
                                    5000,
                                    &result) == 0 ||
                result == 0) {
                log::get()->error("ProxyPresent: hidden window failed ({})", GetLastError());
                return nullptr;
            }
            HWND hwnd = reinterpret_cast<HWND>(result); // NOLINT
            s.hidden.push_back(hwnd);
            return hwnd;
        }

        auto resize(State &s, UINT width, UINT height, DXGI_FORMAT format) -> bool {
            pause_generation(s);
            s.refresh_at = {};
            drop_sized(s);
            s.allocator_busy = {};
            s.broken         = true;
            const HRESULT hr =
                s.chain->ResizeBuffers(kBuffers, width, height, format, swap_chain_flags(s));
            log::get()->info("ProxyPresent: resizing to {}x{} format {} (0x{:08X})",
                             width,
                             height,
                             static_cast<int>(format),
                             static_cast<std::uint32_t>(hr));
            if (failed(hr, "ResizeBuffers")) {
                return false;
            }
            s.width  = width;
            s.height = height;
            s.format = format;
            if (!create_sized(s)) {
                return false;
            }
            s.broken = false;
            return true;
        }

        // The current slot, once D3D12 is done with the frame it held last.
        // There are more slots than frames that can be queued or presenting, so
        // it is never one the presenter still has to show.
        auto open_slot(State &s) -> Slot & {
            Slot &slot = s.slots.at(s.current);
            if (!s.opened) {
                std::uint64_t busy = 0;
                {
                    const std::scoped_lock q(s.qmutex);
                    busy = s.slot_busy.at(s.current);
                }
                wait_fence(s, busy, s.event);
                slot.has_inputs  = false;
                s.opened         = true;
            }
            return slot;
        }

        // One queued frame on the presenter thread: the D3D12 half of a Present.
        void present_frame(State &s, const Frame &f) {
            const Slot &slot = s.slots.at(f.slot);
            s.queue->Wait(s.shared12.Get(), f.shared_value);
            const UINT index = s.chain->GetCurrentBackBufferIndex();
            wait_fence(s, s.allocator_busy.at(index), s.presenter_event);
            auto &alloc = s.allocators.at(index);
            alloc->Reset();
            s.list->Reset(alloc.Get(), nullptr);
            D3D12_RESOURCE_BARRIER barrier {};
            barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource   = s.backbuffers.at(index).Get();
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
            barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_COPY_DEST;
            s.list->ResourceBarrier(1, &barrier);
            s.list->CopyResource(s.backbuffers.at(index).Get(), slot.color.tex12.Get());
            std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
            s.list->ResourceBarrier(1, &barrier);
            streamline_fg::Inputs in;
            in.depth   = slot.depth.tex12.Get();
            in.motion  = slot.motion.tex12.Get();
            in.hudless = slot.hudless.tex12.Get();
            in.width   = slot.width;
            in.height  = slot.height;
            in.output_width = s.width;
            in.output_height = s.height;
            in.camera  = f.camera;
            const auto *inputs = f.has_inputs ? &in : nullptr;
            if (provider == Provider::fsr)
                s.fsr_generating.store(fsr_fg::prepare(s.list.Get(), inputs, f.generate));

            s.list->Close();
            ID3D12CommandList *const lists[] {s.list.Get()};
            s.queue->ExecuteCommandLists(1, lists);
            s.queue->Signal(s.fence.Get(), ++s.fence_value);
            s.allocator_busy.at(index) = s.fence_value;

            if (provider == Provider::dlss)
                streamline_fg::prepare(f.id, inputs, f.generate);
            else if (provider == Provider::xess)
                xess_fg::prepare(f.id, inputs, f.generate);
            else
                antilag::mark_end_of_frame_rendering(s.chain.Get());

            streamline_fg::present_start(f.id);
            xess_fg::present_start(f.id);
            const HRESULT hr = s.chain->Present(f.sync, f.tear ? DXGI_PRESENT_ALLOW_TEARING : 0U);
            xess_fg::present_end(f.id);
            streamline_fg::present_end(f.id);
            // Keep the shared slot alive through work submitted during Present.
            s.queue->Signal(s.fence.Get(), ++s.fence_value);

            if (hr != S_OK && hr != s.presented && s.odd_results < 50) {
                ++s.odd_results;
                log::get()->info("ProxyPresent: Present returned 0x{:08X}",
                                 static_cast<std::uint32_t>(hr));
            }
            {
                const std::scoped_lock q(s.qmutex);
                s.slot_busy.at(f.slot) = s.fence_value;
                s.presented            = hr;
            }
        }

        // DLSS-G and XeSS FG apply their own multiplier. With FidelityFX the
        // latency library sees only real frames, including in ungenerated menus.
        auto update_pacing(State &s) -> unsigned {
            const auto now = Clock::now();
            if (now >= s.refresh_at) {
                s.refresh_at = now + std::chrono::seconds(2);
                const auto monitor = MonitorFromWindow(s.window, MONITOR_DEFAULTTONEAREST);
                const auto limit = output_limit(refresh_rate(monitor));
                if (limit != s.output_cap) {
                    s.output_cap = limit;
                    log::get()->info("ProxyPresent: VRR output target {} FPS", limit);
                }
            }
            const unsigned multiplier = s.fsr_generating.load() ? 2U : 1U;
            const unsigned cap = s.output_cap;
            const unsigned interval = cap ? (1'000'000U * multiplier + cap / 2) / cap : 0;
            if (xess_fg::active() && interval != s.xell_interval) {
                // XeLL permits changes only when the GPU is idle.
                drain(s);
                finish_d3d11(s);
                wait_idle(s);
                if (xess_fg::set_interval(interval))
                    log::get()->info("XeLL: frame interval {} us", interval);
                // Don't drain every frame if the driver rejected this interval.
                s.xell_interval = interval;
            }
            streamline_fg::set_interval(interval);
            return cap / multiplier; // Anti-Lag 2 only accepts whole FPS.
        }

        DWORD WINAPI presenter_thread(LPVOID /*unused*/) {
            SetThreadDescription(GetCurrentThread(), L"TonkaPatch presenter");
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
            auto &s = state();
            for (;;) {
                Frame f {};
                {
                    std::unique_lock q(s.qmutex);
                    s.qcv.wait(q, [&] { return !s.pending.empty(); });
                    f = s.pending.front();
                    s.pending.pop_front();
                    s.presenting = true;
                }
                s.qcv.notify_all();
                present_frame(s, f);
                {
                    const std::scoped_lock q(s.qmutex);
                    s.presenting = false;
                }
                s.qcv.notify_all();
            }
        }

        void start_presenter(State &s) {
            static std::once_flag once;
            std::call_once(once, [&] {
                s.presenter_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                if (HANDLE t = CreateThread(nullptr, 0, &presenter_thread, nullptr, 0, nullptr)) {
                    CloseHandle(t);
                } else {
                    CloseHandle(s.presenter_event);
                    s.presenter_event = nullptr;
                }
            });
        }

    } // namespace

    void bind_pause_manager(HMODULE engine) {
        // Resolve the singleton from the focus-loss cleanup path, independent
        // of whether the background-play patch changed the earlier branch.
        const auto offset = win32::plus(engine) ? 0x8985692 : win32::ubisoft(engine) ? 0x7B50E52 : 0x54AC1C3;
        const auto *site = reinterpret_cast<const unsigned char *>(engine) + offset;
        constexpr unsigned char array[] {0x48,0x8d,0x8f,0x98,0,0,0};
        constexpr unsigned char size[] {0x4c,0x8b,0x87,0xa8,0,0,0};
        if (!win32::supported_engine(engine) || !win32::readable(site, 41) ||
            std::memcmp(site, "\x48\x8b\x3d", 3) || std::memcmp(site + 18, array, sizeof array) ||
            std::memcmp(site + 34, size, sizeof size)) {
            log::get()->warn("Pause manager signature mismatch. Menu detection unavailable.");
            return;
        }
        std::int32_t displacement {};
        std::memcpy(&displacement, site + 3, sizeof displacement);
        const auto *slot = site + 7 + displacement;
        if (!win32::readable(slot, sizeof(void *))) return;
        pause_manager = reinterpret_cast<const unsigned char *const volatile *>(slot);
        log::get()->info("Frame Generation: pause manager bound");
    }

    auto create(IUnknown *d3d11_device, HWND window, UINT width, UINT height, DXGI_FORMAT format,
                bool tearing) -> HWND {
        auto                  &s = state();
        const std::scoped_lock lock(s.mutex);
        ComPtr<ID3D11Device>   check;
        if (provider == Provider::off || d3d11_device == nullptr || !window || !IsWindow(window) ||
            FAILED(d3d11_device->QueryInterface(IID_PPV_ARGS(&check)))) {
            return nullptr;
        }
        g_running.store(false);
        g_game.store(nullptr);
        if (width == 0 || height == 0) {
            RECT rc {};
            GetClientRect(window, &rc);
            width  = width != 0 ? width : static_cast<UINT>(std::max<LONG>(rc.right - rc.left, 1));
            height =
                height != 0 ? height : static_cast<UINT>(std::max<LONG>(rc.bottom - rc.top, 1));
        }
        // The game remakes its swap chain on a resolution change: ours stays,
        // and is resized at the first Present of the new one.
        const bool keep = s.ready && s.device == identity(d3d11_device) && s.window == window;
        if (s.ready && !keep) {
            log::get()->info("ProxyPresent: new device or window, starting over");
            release(s);
        }
        if (!keep) {
            s.window  = window;
            s.width   = width;
            s.height  = height;
            s.format  = format;
            s.tearing = tearing;
            if (!init(s, d3d11_device, window)) {
                log::get()->error("ProxyPresent: unavailable, the game presents normally");
                release(s);
                return nullptr;
            }
        }
        HWND hidden = hidden_window(s, width, height);
        if (hidden == nullptr) {
            release(s);
            return nullptr;
        }
        start_presenter(s);
        if (!s.presenter_event) { release(s); return nullptr; }
        s.ready  = true;
        s.device = identity(d3d11_device);
        return hidden;
    }

    void attach(IUnknown *game_chain) {
        auto                  &s = state();
        const std::scoped_lock lock(s.mutex);
        if (s.ready) {
            g_game.store(identity(game_chain));
            g_running.store(true);
        }
    }

    void cancel() {
        auto                  &s = state();
        const std::scoped_lock lock(s.mutex);
        if (s.ready) {
            log::get()->warn("ProxyPresent: the game's swap chain failed on the hidden window");
            release(s);
        }
    }

    auto real_window(HWND window) -> HWND {
        auto                  &s = state();
        const std::scoped_lock lock(s.mutex);
        return std::ranges::find(s.hidden, window) != s.hidden.end() ? s.window : window;
    }

    auto present(IUnknown *chain, UINT sync, UINT flags, HRESULT &result) -> bool {
        if (!g_running.load(std::memory_order_acquire) || identity(chain) != g_game.load()) {
            return false;
        }
        auto                  &s = state();
        std::unique_lock lock(s.mutex);
        if (!s.ready) {
            return false;
        }
        result = S_OK;
        if ((flags & DXGI_PRESENT_TEST) != 0) {
            const std::scoped_lock q(s.qmutex);
            result = s.presented == DXGI_STATUS_OCCLUDED ? DXGI_STATUS_OCCLUDED : S_OK;
            return true;
        }
        ComPtr<IDXGISwapChain>  sc;
        ComPtr<ID3D11Texture2D> bb;
        if (FAILED(chain->QueryInterface(IID_PPV_ARGS(&sc))) ||
            FAILED(sc->GetBuffer(0, IID_PPV_ARGS(&bb)))) {
            return true;
        }
        D3D11_TEXTURE2D_DESC bd {};
        bb->GetDesc(&bd);
        if (s.broken || bd.Width != s.width || bd.Height != s.height || bd.Format != s.format) {
            if (!resize(s, bd.Width, bd.Height, bd.Format)) {
                return true;
            }
        }
        xess_fg::before_kick();
        const auto id = xess_fg::active() ? xess_fg::take_frame() : streamline_fg::take_frame();
        const auto base_cap = update_pacing(s);

        // Back-pressure: wait while the presenter is a frame behind, as the
        // game's own Present would block on a full queue.
        HRESULT last = S_OK;
        {
            std::unique_lock q(s.qmutex);
            s.qcv.wait(q, [&] { return s.pending.size() < kQueued; });
            last = s.presented;
        }
        Slot &slot = open_slot(s);

        s.ctx11->CopyResource(slot.color.tex11.Get(), bb.Get());
        s.ctx11->Signal(s.fence11.Get(), ++s.shared_value);
        s.ctx11->Flush();

        Frame f;
        f.slot         = s.current;
        f.shared_value = s.shared_value;
        f.sync         = provider == Provider::xess ? std::min(sync, 1U) : sync;
        f.tear         = s.tearing && sync == 0 && (flags & DXGI_PRESENT_ALLOW_TEARING) != 0;
        f.id           = id;
        f.has_inputs   = slot.has_inputs && !in_menu();
        f.camera       = slot.camera;
        const bool scene = f.has_inputs && !slot.camera.reset && GetForegroundWindow() == s.window;
        s.warm           = scene ? std::min(s.warm + 1, kWarmup) : 0;
        f.generate = s.warm >= kWarmup;
        {
            const std::scoped_lock q(s.qmutex);
            s.pending.push_back(f);
        }
        s.qcv.notify_all();

        s.current = (s.current + 1) % kSlots;
        s.opened  = false;
        result = FAILED(last) ? last : S_OK;
        lock.unlock();
        xess_fg::after_kick();
        antilag::before_input(base_cap);
        return true;
    }

    auto resize_size(IUnknown *chain, UINT &width, UINT &height) -> bool {
        if (!g_running.load() || identity(chain) != g_game.load()) {
            return false;
        }
        auto                  &s = state();
        const std::scoped_lock lock(s.mutex);
        RECT                   rc {};
        if (GetClientRect(s.window, &rc) == FALSE) {
            return false;
        }
        if (width == 0) {
            width = static_cast<UINT>(std::max<LONG>(rc.right - rc.left, 1));
        }
        if (height == 0) {
            height = static_cast<UINT>(std::max<LONG>(rc.bottom - rc.top, 1));
        }
        return true;
    }

    auto wants_inputs() -> bool {
        return g_running.load(std::memory_order_acquire);
    }

    void submit_inputs(ID3D11DeviceContext         *ctx,
                       ID3D11Texture2D             *depth,
                       ID3D11Texture2D             *motion,
                       UINT                         width,
                       UINT                         height,
                       ID3D11RenderTargetView      *scene,
                       const streamline_fg::Camera &camera) {
        if (!wants_inputs()) {
            return;
        }
        auto                  &s = state();
        const std::scoped_lock lock(s.mutex);
        if (!s.ready || s.broken || !scene) return;
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> color;
        scene->GetResource(&resource);
        if (FAILED(resource.As(&color))) return;
        D3D11_TEXTURE2D_DESC desc {};
        color->GetDesc(&desc);
        if (desc.Width != s.width || desc.Height != s.height || desc.Format != s.format ||
            desc.SampleDesc.Count != 1) return;
        Slot &slot = open_slot(s);
        // Motion and depth remain in render pixels. Only HUD-less color is native.
        if (slot.width != width || slot.height != height) {
            Shared z, mv;
            if (!create_shared(s, DXGI_FORMAT_R32_FLOAT, z, width, height) ||
                !create_shared(s, DXGI_FORMAT_R16G16_FLOAT, mv, width, height)) return;
            slot.depth = std::move(z);
            slot.motion = std::move(mv);
            slot.width = width;
            slot.height = height;
        }
        ctx->CopyResource(slot.depth.tex11.Get(), depth);
        ctx->CopyResource(slot.motion.tex11.Get(), motion);
        ctx->CopyResource(slot.hudless.tex11.Get(), color.Get());
        slot.camera = camera;
        slot.has_inputs = true;
    }
} // namespace proxy_present
