#include <cstring>
#include <cwchar>
#include <stdexcept>

#include <Windows.h>
#include <TlHelp32.h>

#include "hooks/anisotropic_filtering.hpp"
#include "hooks/background_play.hpp"
#include "hooks/cpu_limit.hpp"
#include "hooks/intro_skip.hpp"
#include "hooks/impulse_triggers.hpp"
#include "hooks/movement.hpp"
#include "hooks/flickering.hpp"
#include "hooks/flip_model.hpp"
#include "hooks/proxy_present.hpp"
#include "hooks/collectibles.hpp"
#include "hooks/dlss.hpp"
#include "logger.hpp"
#include "win32/dbdata.hpp"
#include "win32/image.hpp"
#include "dlc/merge.hpp"
#include "dlc/profile.hpp"

namespace {
    bool local_build {};
    bool unlock_dlc {};
    wchar_t save_path[32768] {};
    bool skip_intro {};
    bool background_play {};
    hooks::CpuLimit cpu_limit {};
    float trigger_strength {};
    bool fix_movement {};
    bool fix_flickering {};
    bool force_af {};
    bool flip_model {};
    bool allow_tearing {};
    bool dlss_enabled {};
    hooks::Collectibles collectibles {};
    using Resolver = decltype(&GetProcAddress);
    Resolver *resolver_slot {};

    auto enabled(const wchar_t *path, const wchar_t *section, const wchar_t *key = L"Enabled",
                 const wchar_t *fallback = L"true") noexcept -> bool {
        wchar_t value[16];
        GetPrivateProfileStringW(section, key, fallback, value, _countof(value), path);
        return !_wcsicmp(value, L"true") || !std::wcscmp(value, L"1");
    }

    // Apply the same startup policy at attach and at delayed engine resolution.
    auto allow_patches() noexcept -> bool {
        if (local_build) {
            return true;
        }
        if (GetModuleHandleW(L"EasyAntiCheat_x64.dll")) {
            log::get()->warn("Easy Anti-Cheat loaded. Skipping all patches.");
            return false;
        }
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) {
            log::get()->warn("Cannot check Easy Anti-Cheat status. Skipping all patches.");
            return false;
        }
        PROCESSENTRY32W process {};
        process.dwSize = sizeof(process);
        for (BOOL valid = Process32FirstW(snapshot, &process); valid;
             valid = Process32NextW(snapshot, &process)) {
            if (!_wcsicmp(process.szExeFile, L"EAC.exe") ||
                !_wcsicmp(process.szExeFile, L"EasyAntiCheat.exe") ||
                !_wcsicmp(process.szExeFile, L"EasyAntiCheat_EOS.exe") ||
                !_wcsicmp(process.szExeFile, L"EasyAntiCheat_Setup.exe")) {
                CloseHandle(snapshot);
                log::get()->warn("Easy Anti-Cheat process detected. Skipping all patches.");
                return false;
            }
        }
        const bool complete = GetLastError() == ERROR_NO_MORE_FILES;
        CloseHandle(snapshot);
        if (!complete) {
            log::get()->warn("Incomplete Easy Anti-Cheat check. Skipping all patches.");
        }
        return complete;
    }

    DWORD WINAPI delayed_cpu_limit(void *) {
        Sleep(cpu_limit.delay_seconds * 1000);
        if (allow_patches()) hooks::apply_cpu_limit(cpu_limit.max_cores);
        return 0;
    }

    void install(HMODULE engine) noexcept {
        const char *build = !win32::supported_engine(engine) ? "unknown" :
                            win32::plus(engine) ? "Ubisoft+" :
                            win32::ubisoft(engine) ? "Ubisoft Connect" : "Steam";
        log::get()->info("Disrupt_64.dll at {} ({})", static_cast<void *>(engine), build);
        if (unlock_dlc) {
            auto logger = log::get("dlc");
            try {
                wchar_t exe[32768] {};
                const auto length = GetModuleFileNameW(nullptr, exe, _countof(exe));
                if (!length || length >= _countof(exe)) throw std::runtime_error("Cannot locate game");
                const auto save = dlc::find_profile(std::filesystem::path(exe).parent_path(),
                                                    dlc::connect_saves(), save_path);
                logger->info("Checking {} profile in {}", save_path[0] ? "configured" :
                             save.parent_path().parent_path().filename() == L"saves" ? "local" : "Ubisoft Connect",
                             save.parent_path().filename().string());
                if (dlc::update(save))
                    logger->info("Merged DLC entries into 1.save. Backup saved alongside the profile.");
                else
                    logger->info("DLC entries already present. Profile unchanged.");
            } catch (const std::exception &e) {
                logger->warn("DLC unlock skipped: {}", e.what());
            }
        }
        if (cpu_limit.max_cores) {
            hooks::install_upnp_affinity(engine);
            if (!cpu_limit.delay_seconds) {
                hooks::apply_cpu_limit(cpu_limit.max_cores);
            } else if (HANDLE thread = CreateThread(nullptr, 0, delayed_cpu_limit, nullptr, 0, nullptr)) {
                CloseHandle(thread);
            } else {
                log::get()->warn("Could not schedule CPU core limit");
            }
        }
        if (skip_intro) {
            log::get("hooks.intro_skip")->info("{}", hooks::install_intro_skip(engine));
        }
        if (background_play) hooks::install_background_play(engine);
        if (trigger_strength > 0) hooks::install_impulse_triggers(engine, trigger_strength);
        if (fix_movement) hooks::install_movement(engine);
        if (proxy_present::enabled && (!dlss_enabled || !flip_model)) {
            log::get()->warn("Frame Generation requires Flip Model and a working DLSS or DLAA mode");
            proxy_present::enabled = false;
        }
        if (dlss_enabled) dlss_enabled = hooks::dlss::install(engine);
        if (!dlss_enabled) proxy_present::enabled = false;
        if (proxy_present::enabled) {
            // RTSS selects its renderer before swap-chain creation. Make D3D12
            // visible at startup without requiring it when FG is disabled.
            if (!LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
                proxy_present::enabled = false;
        }
        if (fix_flickering || dlss_enabled) {
            hooks::install_device_hooks(engine, fix_flickering, dlss_enabled);
        }
        if (force_af) {
            hooks::install_anisotropic_filtering(engine);
        }
        if (flip_model) {
            hooks::install_flip_model(engine, allow_tearing);
        }
        if (collectibles.any()) {
            hooks::install_collectibles(engine, collectibles);
        }
    }

    auto replace_resolver(Resolver expected, Resolver replacement) noexcept -> bool {
        DWORD old {};
        if (!VirtualProtect(resolver_slot, sizeof(Resolver), PAGE_READWRITE, &old)) {
            return false;
        }
        auto *previous =
            InterlockedCompareExchangePointer(reinterpret_cast<void *volatile *>(resolver_slot),
                                              reinterpret_cast<void *>(replacement),
                                              reinterpret_cast<void *>(expected));
        DWORD ignored {};
        if (!VirtualProtect(resolver_slot, sizeof(Resolver), old, &ignored)) {
            log::get()->warn("Could not restore import table protection");
        }
        return previous == reinterpret_cast<void *>(expected);
    }

    auto WINAPI resolve_export(HMODULE module, LPCSTR name) noexcept -> FARPROC {
        auto result = GetProcAddress(module, name);
        if (result && !IS_INTRESOURCE(name) && std::strcmp(name, "RunGameEx") == 0 &&
            module == GetModuleHandleW(L"Disrupt_64.dll")) {
            if (replace_resolver(resolve_export, GetProcAddress)) {
                resolver_slot = nullptr;
            }
            if (allow_patches()) {
                install(module);
            }
        }
        return result;
    }

    // The launcher resolves RunGameEx immediately after LoadLibraryW returns.
    // Catch that lookup instead of racing the engine on a polling thread.
    auto arm_launcher(HMODULE host) noexcept -> bool {
        auto       *base    = reinterpret_cast<unsigned char *>(host);
        auto       *dos     = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
        auto       *nt      = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
        const auto &imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (!imports.VirtualAddress) {
            return false;
        }
        auto *entry = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + imports.VirtualAddress);
        for (; entry->Name; ++entry) {
            if (_stricmp(reinterpret_cast<char *>(base + entry->Name), "kernel32.dll") != 0) {
                continue;
            }
            auto *slot = reinterpret_cast<Resolver *>(base + entry->FirstThunk);
            for (; *slot; ++slot) {
                if (*slot == GetProcAddress) {
                    resolver_slot = slot;
                    return replace_resolver(GetProcAddress, resolve_export);
                }
            }
        }
        return false;
    }

    void attach(HMODULE self) noexcept {
        static wchar_t path[32768];
        const auto     length = GetModuleFileNameW(nullptr, path, _countof(path));
        if (!length || length >= _countof(path)) {
            return;
        }
        auto *name = std::wcsrchr(path, L'\\');
        if (!name || _wcsicmp(name + 1, L"WatchDogs2.exe") != 0) {
            return;
        }
        // Resolve against WatchDogs2.exe, not the ASI directory or current directory.
        wcscpy_s(name + 1, _countof(L"WatchDogs2.exe"), L"dbdata.dll");
        local_build = win32::unsigned_dbdata(path);

        const auto size = GetModuleFileNameW(self, path, _countof(path));
        if (size < 4 || size >= _countof(path)) {
            return;
        }
        wcscpy_s(path + size - 4, 5, L".ini");
        skip_intro = enabled(path, L"Intro Skip");
        unlock_dlc = enabled(path, L"Unlock DLC", L"Enabled", L"false");
        if (unlock_dlc && GetPrivateProfileStringW(L"Unlock DLC", L"SavePath", L"", save_path,
                                                   _countof(save_path), path) == _countof(save_path) - 1)
            unlock_dlc = false;
        const bool limit_cpu = enabled(path, L"CPU Core Limit", L"Enabled", L"false");
        if (limit_cpu) cpu_limit = hooks::read_cpu_limit(path);
        background_play = enabled(path, L"Disable Pause on Focus Loss");
        if (enabled(path, L"Impulse Triggers")) {
            wchar_t value[32] {};
            GetPrivateProfileStringW(L"Impulse Triggers", L"Strength", L"1.0", value, _countof(value), path);
            trigger_strength = hooks::parse_trigger_strength(value);
        }
        fix_movement = enabled(path, L"High FPS Movement Fix");
        fix_flickering = enabled(path, L"Flickering Fix");
        force_af = enabled(path, L"Anisotropic Filtering");
        flip_model = enabled(path, L"Flip Model");
        allow_tearing = enabled(path, L"Flip Model", L"AllowTearing");
        collectibles = hooks::read_collectibles(path);
        proxy_present::enabled = enabled(path, L"Frame Generation", L"Enabled", L"false");
        wchar_t mode[32] {};
        GetPrivateProfileStringW(L"DLSS", L"Mode", L"Off", mode, _countof(mode), path);
        constexpr const wchar_t *modes[] {L"DLAA", L"Quality", L"Balanced", L"Performance", L"Ultra Performance"};
        for (size_t i = 0; i < std::size(modes); ++i) {
            if (!_wcsicmp(mode, modes[i])) {
                hooks::dlss::mode = static_cast<hooks::dlss::Mode>(i);
                dlss_enabled = true;
            }
        }
        if (enabled(path, L"Logging")) {
            wcscpy_s(path + size - 4, 5, L".log");
            log::init(path);
            log::get()->info("WD2_TonkaPatch v{} initializing (PID {})", PATCH_VERSION, GetCurrentProcessId());
            log::get()->info("Intro Skip: {}", skip_intro);
            if (limit_cpu && !cpu_limit.max_cores)
                log::get()->warn("Invalid CPU Core Limit settings. Leaving affinity unchanged.");
            else if (limit_cpu)
                log::get()->info("CPU Core Limit: {}, delay {} s", cpu_limit.max_cores, cpu_limit.delay_seconds);
            log::get()->info("Disable Pause on Focus Loss: {}", background_play);
            log::get()->info("Impulse Triggers: strength {}", trigger_strength);
            log::get()->info("High FPS Movement Fix: {}", fix_movement);
            log::get()->info("Flickering Fix: {}", fix_flickering);
            log::get()->info("Anisotropic Filtering: {}", force_af);
            log::get()->info("Flip Model: {}, AllowTearing: {}", flip_model, allow_tearing);
            if (local_build) {
                log::get()->info("Unsigned dbdata.dll in game directory: skipping plugin EAC check");
            }
        }
        if (!allow_patches() || (!skip_intro && !fix_flickering && !force_af && !flip_model &&
                                 !collectibles.any() && !dlss_enabled && !fix_movement && !background_play &&
                                 trigger_strength == 0 && !cpu_limit.max_cores && !unlock_dlc)) {
            return;
        }
        if (auto engine = GetModuleHandleW(L"Disrupt_64.dll")) {
            install(engine);
        } else if (arm_launcher(GetModuleHandleW(nullptr))) {
            log::get()->info("Waiting for RunGameEx");
        } else {
            log::get()->warn("Could not locate launcher resolver");
        }
    }
} // namespace

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        attach(self);
    } else if (reason == DLL_PROCESS_DETACH && !reserved && resolver_slot) {
        replace_resolver(resolve_export, GetProcAddress);
    }
    return TRUE;
}
