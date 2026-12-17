#include "hooks/flickering.hpp"

#include <atomic>
#include <mutex>

#include <d3d11.h>
#include "hooks/dlss.hpp"

#include "hooks/sky_shader.hpp"
#include "logger.hpp"
#include "win32/image.hpp"

namespace {
    bool fix_sky {};
    bool use_dlss {};
    using CreateShader = HRESULT(STDMETHODCALLTYPE *)(ID3D11Device *, const void *, SIZE_T,
                                                     ID3D11ClassLinkage *, ID3D11ComputeShader **);
    decltype(&D3D11CreateDevice) create_device {};
    std::atomic<CreateShader> create_shader {};
    std::mutex device_mutex;

    // Publish the original before redirecting. Never overwrite a competing hook
    // installed after we sampled the slot.
    auto redirect(void **slot, void *original, void *replacement) noexcept -> bool {
        DWORD old {}, ignored {};
        if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old)) {
            return false;
        }
        const auto previous = InterlockedCompareExchangePointer(slot, replacement, original);
        if (!VirtualProtect(slot, sizeof(void *), old, &ignored)) {
            log::get()->error("Could not restore D3D11 slot protection");
        }
        return previous == original;
    }

    auto STDMETHODCALLTYPE on_shader(ID3D11Device *device, const void *data, SIZE_T size,
                                     ID3D11ClassLinkage *linkage, ID3D11ComputeShader **out) -> HRESULT {
        const auto original = create_shader.load();
        const auto code = std::span(static_cast<const uint8_t *>(data), data ? size : 0);
        const auto *variant = sky::identify(code);
        if (variant && out) {
            try {
                if (size != variant->size) {
                    log::get()->info("Sky {} already fixed by Miru. Leaving unchanged", variant->name);
                } else {
                    std::vector<uint8_t> patched;
                    if (sky::rewrite(*variant, code, patched)) {
                        const auto hr = original(device, patched.data(), patched.size(), linkage, out);
                        if (SUCCEEDED(hr)) {
                            log::get()->info("Sky {} patched: {} -> {} bytes", variant->name,
                                             size, patched.size());
                            return hr;
                        }
                        log::get()->warn("Sky {} rejected ({:#x}). Using original", variant->name,
                                         static_cast<unsigned>(hr));
                    } else {
                        log::get()->warn("Sky {} validation failed. Using original", variant->name);
                    }
                }
            } catch (...) {
                // Allocation failure must not prevent the game creating the stock shader.
            }
        }
        return original(device, data, size, linkage, out);
    }

    void watch_device(ID3D11Device *device) {
        // ID3D11Device::CreateComputeShader is slot 18. Devices normally share a
        // vtable. Don't send a different wrapper's calls to the first one's method.
        const std::scoped_lock lock(device_mutex);
        auto **slot = *reinterpret_cast<void ***>(device) + 18;
        auto *hook = reinterpret_cast<void *>(&on_shader);
        if (*slot == hook) {
            return;
        }
        const auto previous = reinterpret_cast<CreateShader>(*slot);
        if (create_shader.load() && create_shader.load() != previous) {
            log::get()->warn("Additional D3D11 device has a different shader method; not redirected");
            return;
        }
        create_shader.store(previous);
        if (redirect(slot, reinterpret_cast<void *>(previous), hook)) {
            log::get()->info("Watching D3D11 compute shader creation");
        } else {
            log::get()->warn("Cannot redirect CreateComputeShader");
        }
    }

    auto WINAPI on_device(IDXGIAdapter *adapter, D3D_DRIVER_TYPE type, HMODULE software, UINT flags,
                          const D3D_FEATURE_LEVEL *levels, UINT count, UINT sdk,
                          ID3D11Device **device, D3D_FEATURE_LEVEL *level,
                          ID3D11DeviceContext **context) -> HRESULT {
        const auto hr = create_device(adapter, type, software, flags, levels, count, sdk,
                                      device, level, context);
        if (SUCCEEDED(hr) && device && *device) {
            if (fix_sky) watch_device(*device);
            if (use_dlss) hooks::dlss::watch(*device);
        }
        return hr;
    }
} // namespace

void hooks::install_device_hooks(HMODULE engine, bool sky_enabled, bool dlss_enabled) noexcept {
    fix_sky = sky_enabled;
    use_dlss = dlss_enabled;
    // Redirect only Disrupt's D3D11CreateDevice import.
    if (!win32::supported_engine(engine)) {
        log::get()->warn("Unsupported Disrupt build");
        return;
    }
    const auto rva = win32::ubisoft(engine) ? 0x34FBA30 : 0x8443B10;
    auto **slot = reinterpret_cast<void **>(reinterpret_cast<uint8_t *>(engine) + rva);
    const auto d3d = GetModuleHandleW(L"d3d11.dll");
    const auto target = d3d ? GetProcAddress(d3d, "D3D11CreateDevice") : nullptr;
    if (!target || !win32::readable(slot, sizeof(void *)) ||
        *slot != reinterpret_cast<void *>(target)) {
        log::get()->warn("D3D11CreateDevice import unresolved or already redirected");
        return;
    }
    // Both the import and the COM vtable can be used until process shutdown.
    HMODULE pinned {};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&on_device), &pinned)) {
        log::get()->warn("Could not keep shader callbacks resident");
        return;
    }
    create_device = reinterpret_cast<decltype(create_device)>(target);
    if (redirect(slot, reinterpret_cast<void *>(target), reinterpret_cast<void *>(&on_device))) {
        log::get()->info("Waiting for D3D11 device");
    } else {
        log::get()->warn("Could not redirect D3D11CreateDevice");
    }
}
