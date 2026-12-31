#include "hooks/flickering.hpp"

#include <atomic>
#include <mutex>

#include <d3d11.h>
#include "hooks/dlss.hpp"

#include "hooks/sky_shader.hpp"
#include "logger.hpp"
#include "game/addresses.hpp"

namespace {
    bool fix_sky {};
    std::atomic<bool> use_dlss {};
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

bool hooks::install_device_hooks(HMODULE engine, bool sky_enabled, bool capture) noexcept {
    // Redirect only Disrupt's D3D11CreateDevice import.
    auto **slot = game::import_slot(engine, game::create_device_call);
    if (!slot) {
        log::get()->warn("D3D11CreateDevice import signature mismatch");
        return false;
    }
    const std::scoped_lock lock(device_mutex);
    if (create_device) return use_dlss.load();
    auto *hook = reinterpret_cast<void *>(&on_device);
    auto *target = *slot;
    // An overlay may already own the import, including via a private trampoline.
    MEMORY_BASIC_INFORMATION page {};
    constexpr DWORD executable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if (!target || target == hook || !VirtualQuery(target, &page, sizeof(page)) ||
        page.State != MEM_COMMIT || (page.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
        !(page.Protect & executable)) {
        log::get()->warn("D3D11CreateDevice import unresolved or not callable");
        return false;
    }
    // Both the import and the COM vtable can be used until process shutdown.
    HMODULE pinned {};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&on_device), &pinned)) {
        log::get()->warn("Could not keep shader callbacks resident");
        return false;
    }
    fix_sky = sky_enabled;
    create_device = reinterpret_cast<decltype(create_device)>(target);
    if (!redirect(slot, target, hook)) {
        create_device = nullptr;
        log::get()->warn("Could not redirect D3D11CreateDevice");
        return false;
    }
    const auto d3d = GetModuleHandleW(L"d3d11.dll");
    if (d3d && target != reinterpret_cast<void *>(GetProcAddress(d3d, "D3D11CreateDevice")))
        log::get()->info("Chaining existing D3D11CreateDevice hook");

    // Install before RunGameEx. Never scale the camera without a device hook.
    use_dlss = capture && dlss::install(engine);
    if (!sky_enabled && !use_dlss) {
        if (!redirect(slot, hook, target))
            log::get()->warn("D3D11CreateDevice changed during rollback; leaving the chain intact");
        return false;
    }
    log::get()->info("Waiting for D3D11 device");
    return use_dlss.load();
}
