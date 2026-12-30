#include <cstring>
#include <atomic>
#include <mutex>
#include <cwchar>
#include <stdexcept>

#include <Windows.h>
#include <TlHelp32.h>
#include <shellapi.h>

#include "hooks/anisotropic_filtering.hpp"
#include "hooks/background_play.hpp"
#include "hooks/cpu_limit.hpp"
#include "hooks/intro_skip.hpp"
#include "hooks/impulse_triggers.hpp"
#include "hooks/movement.hpp"
#include "hooks/steering.hpp"
#include "hooks/ultrawide.hpp"
#include "hooks/driving_fov.hpp"
#include "hooks/texture_streaming.hpp"
#include "hooks/flickering.hpp"
#include "hooks/flip_model.hpp"
#include "hooks/proxy_present.hpp"
#include "hooks/collectibles.hpp"
#include "hooks/dlss.hpp"
#include "logger.hpp"
#include "win32/image.hpp"
#include "dlc/merge.hpp"
#include "dlc/profile.hpp"

namespace {
    bool unlock_dlc {};
    wchar_t save_path[32768] {};
    bool skip_intro {};
    bool background_play {};
    hooks::CpuLimit cpu_limit {};
    float trigger_strength {};
    bool fix_movement {};
    bool fix_hacking {};
    hooks::ControllerMovement walking {};
    hooks::ControllerCamera camera {};
    hooks::Steering steering {};
    bool ultrawide {};
    bool driving_fov {};
    unsigned texture_batch_limit {};
    hooks::AutoCenter auto_center {};
    bool fix_flickering {};
    bool force_af {};
    bool flip_model {};
    bool allow_tearing {};
    bool capture_enabled {};
    hooks::Collectibles collectibles {};
    using Resolver = decltype(&GetProcAddress);
    Resolver *resolver_slot {};

    auto enabled(const wchar_t *path, const wchar_t *section, const wchar_t *key = L"Enabled",
                 const wchar_t *fallback = L"true") noexcept -> bool {
        wchar_t value[16];
        GetPrivateProfileStringW(section, key, fallback, value, _countof(value), path);
        return !_wcsicmp(value, L"true") || !std::wcscmp(value, L"1");
    }

    void read_rendering(const wchar_t *path) {
        using namespace hooks::dlss;
        using proxy_present::Provider;
        wchar_t value[64] {};
        auto read = [&](const wchar_t *section, const wchar_t *key, const wchar_t *fallback = L"") {
            return GetPrivateProfileStringW(section, key, fallback, value, _countof(value), path);
        };
        auto is = [&](const wchar_t *s) { return !_wcsicmp(value, s); };
        // v0.3.0 selected DLSS by quality and enabled DLSS-G with a boolean.
        if (read(L"Upscaling", L"Method")) {
            method = is(L"DLSS") ? Method::dlss : is(L"FSR") ? Method::fsr :
                     is(L"XeSS") ? Method::xess : Method::off;
            read(L"Upscaling", L"Mode", L"Native");
        } else {
            read(L"DLSS", L"Mode", L"Off");
            method = is(L"Off") ? Method::off : Method::dlss;
        }
        if (is(L"Native") || is(L"DLAA")) mode = Mode::dlaa;
        else if (is(L"Quality")) mode = Mode::quality;
        else if (is(L"Balanced")) mode = Mode::balanced;
        else if (is(L"Performance")) mode = Mode::performance;
        else if (is(L"Ultra Performance")) mode = Mode::ultra_performance;
        else if (method == Method::xess && is(L"Ultra Quality")) mode = Mode::ultra_quality;
        else if (method == Method::xess && is(L"Ultra Quality Plus")) mode = Mode::ultra_quality_plus;
        else method = Method::off;
        if (method == Method::dlss) {
            read(L"Upscaling", L"RenderScale");
            wchar_t *end {};
            const float scale = std::wcstof(value, &end);
            if (!*end && scale >= 0.33f && scale <= 1.f) {
                // Accept rounded forms of the Ultra Performance minimum.
                render_scale = scale < 1.f / 3 ? 1.f / 3 : scale;
                if (scale == 1.f) mode = Mode::dlaa;
                else if (mode == Mode::dlaa) mode = Mode::quality;
            }
            if (read(L"Upscaling", L"DLSSPreset") == 1) {
                for (char letter : {'J', 'K', 'L', 'M'})
                    if (*value == letter || *value == letter + 32) preset = letter;
            }
        }
        if (read(L"Frame Generation", L"Mode")) {
            proxy_present::provider = is(L"DLSS") ? Provider::dlss : is(L"FSR") ? Provider::fsr :
                                      is(L"XeSS") ? Provider::xess : Provider::off;
        } else if (method != Method::off && enabled(path, L"Frame Generation", L"Enabled", L"false")) {
            proxy_present::provider = Provider::dlss;
        }
        proxy_present::enabled = proxy_present::provider != Provider::off;
    }

    // Apply the same startup policy at attach and at delayed engine resolution.
    auto allow_patches() noexcept -> bool {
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

    template<class Fn>
    auto replace_import(Fn *slot, Fn expected, Fn replacement) noexcept -> bool {
        DWORD old {};
        if (!VirtualProtect(slot, sizeof(Fn), PAGE_READWRITE, &old)) return false;
        auto *previous = InterlockedCompareExchangePointer(reinterpret_cast<void *volatile *>(slot),
            reinterpret_cast<void *>(replacement), reinterpret_cast<void *>(expected));
        DWORD ignored {};
        if (!VirtualProtect(slot, sizeof(Fn), old, &ignored))
            log::get()->warn("Could not restore import table protection");
        return previous == reinterpret_cast<void *>(expected);
    }

    // RunGameEx parses GetCommandLineW itself, not the launcher's WinMain arguments.
    // Leave the process command line and other plugins' imports alone.
    wchar_t engine_args[32768] {};
    LPWSTR WINAPI engine_command_line() { return engine_args; }

    void ensure_launcher_argument(HMODULE engine) noexcept {
        const auto line = GetCommandLineW();
        int count {};
        auto args = CommandLineToArgvW(line, &count);
        if (!args) return;
        bool present = false;
        for (int i = 1; i < count; ++i)
            if (!_wcsicmp(args[i], L"-eac_launcher")) present = true;
        LocalFree(args);
        if (present) {
            log::get()->info("-eac_launcher already supplied");
            return;
        }
        constexpr wchar_t suffix[] = L" -eac_launcher";
        if (std::wcslen(line) + std::size(suffix) > std::size(engine_args)) {
            log::get()->warn("Command line too long to append -eac_launcher");
            return;
        }
        wcscpy_s(engine_args, line);
        wcscat_s(engine_args, suffix);
        auto *base = reinterpret_cast<unsigned char *>(engine);
        auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
        auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
        const auto &imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        auto *entry = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + imports.VirtualAddress);
        for (; imports.VirtualAddress && entry->Name; ++entry) {
            auto *slot = reinterpret_cast<decltype(&GetCommandLineW) *>(base + entry->FirstThunk);
            for (; *slot; ++slot) {
                if (*slot == GetCommandLineW && replace_import(slot, GetCommandLineW, engine_command_line)) {
                    log::get()->info("Added -eac_launcher to the engine command line");
                    return;
                }
            }
        }
        log::get()->warn("Could not locate the engine command line import");
    }

    using Start = int (*)(unsigned, unsigned);
    using ListSaves = int (*)(void *, void *);
    using OpenSave = int (*)(unsigned, unsigned, void *, void *);
    using Account = const char *(*)();
    Start start_client {};
    ListSaves list_saves {};
    OpenSave open_save {};
    Account current_account {};
    std::atomic_uint app_id {};
    std::once_flag checked_profile;
    std::filesystem::path game_bin;

    void check_profile() noexcept {
        std::call_once(checked_profile, [] {
            auto logger = log::get("dlc");
            try {
                auto profile = dlc::find_profile(game_bin, current_account ? dlc::connect_saves() : std::filesystem::path{},
                                                 save_path, app_id.load(),
                                                 current_account ? current_account() : nullptr);
                logger->info("Checking {} profile", profile.source);
                if (dlc::update(profile.file))
                    logger->info("Merged DLC entries into 1.save. Backup saved alongside the profile.");
                else
                    logger->info("DLC entries already present. Profile unchanged.");
            } catch (const std::exception &e) {
                logger->warn("DLC unlock skipped: {}", e.what());
            }
        });
    }

    int start_game(unsigned app, unsigned flags) {
        // Use the actual product selected by this executable, not a storefront guess.
        app_id.store(app);
        if (!current_account) check_profile();
        return start_client(app, flags);
    }

    int list_profiles(void *out, void *request) {
        check_profile();
        return list_saves(out, request);
    }

    int open_profile(unsigned id, unsigned mode, void *out, void *request) {
        check_profile();
        return open_save(id, mode, out, request);
    }

    void install_profile(HMODULE engine) {
        namespace fs = std::filesystem;
        wchar_t exe[32768] {};
        const auto length = GetModuleFileNameW(nullptr, exe, _countof(exe));
        if (!length || length >= _countof(exe)) throw std::runtime_error("Cannot locate game");
        game_bin = fs::path(exe).parent_path();
        if (save_path[0] || fs::exists(game_bin / L"CPY.ini")) {
            check_profile();
            return;
        }
        const auto client = GetModuleHandleW(L"uplay_r1_loader64.dll");
        if (!client || !win32::supported_engine(engine)) throw std::runtime_error("Unsupported client or engine");
        const bool ubi = win32::ubisoft(engine);
        auto *base = reinterpret_cast<unsigned char *>(engine);
        auto bind = [&]<class Fn>(Fn &original, Fn replacement, DWORD rva, const char *name) {
            auto slot = reinterpret_cast<Fn *>(base + rva);
            original = reinterpret_cast<Fn>(GetProcAddress(client, name));
            if (!original || !win32::readable(slot, sizeof(Fn)) || *slot != original ||
                !replace_import(slot, original, replacement))
                throw std::runtime_error(std::string("Cannot intercept ") + name);
        };
        const bool local = fs::exists(game_bin / L"upc.json");
        if (!local) {
            current_account = reinterpret_cast<Account>(GetProcAddress(client, "UPLAY_USER_GetAccountIdUtf8"));
            if (!current_account) throw std::runtime_error("Ubisoft account API unavailable");
        }
        bind(start_client, start_game, ubi ? 0x34FBB48 : 0x8443C98, "UPLAY_Start");
        if (!local) {
            // The account is available after sign-in, before the first save request.
            bind(list_saves, list_profiles, ubi ? 0x34FBBE8 : 0x8443D48, "UPLAY_SAVE_GetSavegames");
            bind(open_save, open_profile, ubi ? 0x34FBBD8 : 0x8443D58, "UPLAY_SAVE_Open");
        }
    }

    void install(HMODULE engine) noexcept {
        const char *build = !win32::supported_engine(engine) ? "unknown" :
                            win32::plus(engine) ? "Ubisoft+" :
                            win32::ubisoft(engine) ? "Ubisoft Connect" : "Steam";
        log::get()->info("Disrupt_64.dll at {} ({})", static_cast<void *>(engine), build);
        if (win32::supported_engine(engine) && !GetModuleHandleW(L"EasyAntiCheat_x64.dll"))
            ensure_launcher_argument(engine);
        if (unlock_dlc) {
            try {
                install_profile(engine);
            } catch (const std::exception &e) {
                log::get("dlc")->warn("DLC unlock skipped: {}", e.what());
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
        if (fix_hacking || walking.enabled || camera.enabled)
            hooks::install_controller_input(engine, walking, fix_hacking, camera);
        if (steering.enabled) hooks::install_steering(engine, steering);
        if (ultrawide) hooks::install_ultrawide(engine);
        if (driving_fov || auto_center.on_foot || auto_center.driving || texture_batch_limit)
            hooks::install_camera_context(engine, driving_fov, auto_center, texture_batch_limit);
        if (proxy_present::enabled && !flip_model) {
            log::get()->warn("Frame Generation requires Flip Model");
            proxy_present::enabled = false;
        }
        capture_enabled = hooks::dlss::method != hooks::dlss::Method::off || proxy_present::enabled;
        if (capture_enabled) capture_enabled = hooks::dlss::install(engine);
        if (!capture_enabled) proxy_present::enabled = false;
        if (proxy_present::enabled) {
            proxy_present::bind_pause_manager(engine);
            // RTSS selects its renderer before swap-chain creation. Make D3D12
            // visible at startup without requiring it when FG is disabled.
            if (!LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
                proxy_present::enabled = false;
        }
        if (fix_flickering || capture_enabled) {
            hooks::install_device_hooks(engine, fix_flickering, capture_enabled);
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
        return replace_import(resolver_slot, expected, replacement);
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
        fix_hacking = enabled(path, L"Hacking Movement Fix");
        steering.enabled = enabled(path, L"Controller Steering");
        steering.linear = enabled(path, L"Controller Steering", L"LinearResponse", L"false");
        wchar_t zone[16];
        GetPrivateProfileStringW(L"Controller Steering", L"DeadZone", L"10", zone, _countof(zone), path);
        steering.percent = hooks::stick::parse(zone);
        walking.enabled = enabled(path, L"Controller Movement");
        GetPrivateProfileStringW(L"Controller Movement", L"DeadZone", L"10", zone, _countof(zone), path);
        walking.percent = hooks::stick::parse(zone);
        GetPrivateProfileStringW(L"Controller Movement", L"ResponseExponent", L"4", zone, _countof(zone), path);
        walking.exponent = hooks::ControllerMovement::parse_exponent(zone);
        camera.enabled = enabled(path, L"Controller Camera");
        GetPrivateProfileStringW(L"Controller Camera", L"DeadZone", L"10", zone, _countof(zone), path);
        camera.percent = hooks::stick::parse(zone);
        ultrawide = enabled(path, L"Ultrawide Cutscenes");
        driving_fov = enabled(path, L"Driving FOV Fix");
        if (enabled(path, L"Texture Streaming")) {
            wchar_t limit[16];
            GetPrivateProfileStringW(L"Texture Streaming", L"BatchLimit", L"2", limit, _countof(limit), path);
            texture_batch_limit = hooks::texture_streaming::parse(limit);
        }
        auto_center.on_foot = enabled(path, L"Disable Camera Auto-Centering", L"OnFoot");
        auto_center.driving = enabled(path, L"Disable Camera Auto-Centering", L"Driving", L"false");
        fix_flickering = enabled(path, L"Flickering Fix");
        force_af = enabled(path, L"Anisotropic Filtering");
        flip_model = enabled(path, L"Flip Model");
        allow_tearing = enabled(path, L"Flip Model", L"AllowTearing");
        collectibles = hooks::read_collectibles(path);
        read_rendering(path);
        if (enabled(path, L"Logging")) {
            wcscpy_s(path + size - 4, 5, L".log");
            log::init(path);
            log::get()->info("WD2_TonkaPatch v{} initializing (PID {})", PATCH_VERSION, GetCurrentProcessId());
            log::get()->info("Upscaling: {} ({:.4f}), Frame Generation: {}", hooks::dlss::name(),
                             hooks::dlss::ratio(), proxy_present::provider == proxy_present::Provider::dlss ? "DLSS" :
                             proxy_present::provider == proxy_present::Provider::fsr ? "FSR" :
                             proxy_present::provider == proxy_present::Provider::xess ? "XeSS" : "Off");
            log::get()->info("Intro Skip: {}", skip_intro);
            if (hooks::dlss::preset) log::get()->info("DLSS preset hint: {}", hooks::dlss::preset);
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
        }
        if (!allow_patches()) return;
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
