// Stand in for the launcher. Map the local engine without running its entry
// point or resolving dependencies. Never call the export returned below.
#include <cstdio>
#include <array>
#include <bit>
#include <cstring>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

#include <Windows.h>
#include <d3d11.h>

namespace {
    unsigned overlay_calls {};
    decltype(&D3D11CreateDevice) system_device {};

    HRESULT WINAPI overlay_device(IDXGIAdapter *, D3D_DRIVER_TYPE type, HMODULE, UINT flags,
                                  const D3D_FEATURE_LEVEL *, UINT, UINT sdk, ID3D11Device **out,
                                  D3D_FEATURE_LEVEL *, ID3D11DeviceContext **) {
        ++overlay_calls;
        if (type == D3D_DRIVER_TYPE_WARP)
            return system_device(nullptr, type, nullptr, flags, nullptr, 0, sdk, out, nullptr, nullptr);
        return type == D3D_DRIVER_TYPE_HARDWARE && flags == D3D11_CREATE_DEVICE_BGRA_SUPPORT &&
                       sdk == D3D11_SDK_VERSION ? E_ABORT : E_INVALIDARG;
    }
}

int wmain(int argc, wchar_t **argv) {
    if (argc != 4 && argc != 5) {
        return 2;
    }
    namespace fs                 = std::filesystem;
    const std::wstring_view mode = argv[3];
    const bool overlay = mode == L"sr-iat-overlay";
    const bool early_defaults = mode == L"early" || mode.starts_with(L"protected");
    const bool movement = mode.starts_with(L"movement-");
    const bool hacking = mode == L"hacking-only" || mode == L"hacking-mismatch";
    const bool walking = mode == L"walking-only" || mode == L"walking-mismatch" || mode == L"walking-invalid";
    const bool shared_movement = hacking || walking;
    const bool camera = mode == L"camera-only" || mode == L"camera-invalid" || mode == L"camera-mismatch";
    const bool steering = mode.starts_with(L"steering-");
    const bool driving_fov = mode == L"driving-fov-only" || mode == L"driving-fov-mismatch";
    const bool center = mode == L"center-only" || mode == L"center-mismatch";
    const bool pacing = mode == L"pacing-only" || mode == L"pacing-mismatch" || mode == L"pacing-invalid";
    const bool driving_camera = driving_fov || center || pacing;
    const bool wide = overlay || mode.starts_with(L"ultrawide-");
    const bool background = overlay || mode.starts_with(L"background-");
    const bool triggers = mode.starts_with(L"triggers-");
    const bool cpu = mode.starts_with(L"cpu-");
    DWORD_PTR original {}, system {};
    if (!GetProcessAffinityMask(GetCurrentProcess(), &original, &system)) return 27;
    if (mode == L"cpu-sparse" || mode == L"cpu-small") {
        auto subset = original & (mode == L"cpu-sparse" ? 0xAAAAAAAAAAAAAAAAULL : 0x3ULL);
        if (subset && !SetProcessAffinityMask(GetCurrentProcess(), subset)) return 28;
        if (subset) original = subset;
    }
    const bool silent = mode == L"silent";
    const bool dlc = mode == L"dlc-only";
    const bool af = overlay || mode == L"af-only" || mode == L"af-mismatch";
    const bool modern_fg = overlay || mode == L"fg-native" || mode == L"sr-mixed";
    const bool fg = modern_fg || mode == L"fg" || mode == L"fg-mismatch" || mode == L"fg-no-flip" || mode == L"fg-no-dlss";
    const bool flip = mode == L"flip-only" || mode == L"flip-mismatch" || (fg && mode != L"fg-no-flip");
    const bool reveal = mode == L"collectibles-only" || mode == L"gnomes-only";
    const bool dlss = mode.starts_with(L"sr-") || mode == L"dlss-only" || mode == L"dlss-mismatch" || (fg && mode != L"fg-no-dlss");
    const bool protected_session = mode == L"protected" || mode == L"protected-late";
    if (mode != L"early" && mode != L"loaded" && mode != L"disabled" && mode != L"mismatch" &&
        !protected_session && !silent && !af && !flip && !reveal && !dlss && !movement && !shared_movement && !camera && !steering && !driving_camera && !wide && !background && !triggers && !cpu && !dlc) {
        return 2;
    }
    const auto dir = fs::absolute(argv[0]).parent_path() / (argc == 5 ? L"launcher-present" : mode);
    fs::create_directories(dir);
    const auto plugin = dir / L"WD2_TonkaPatch.asi";
    fs::copy_file(argv[1], plugin, fs::copy_options::overwrite_existing);
    const auto log_path = dir / L"WD2_TonkaPatch.log";
    std::ofstream(log_path) << "previous session";
    std::ofstream(dir / L"WD2_TonkaPatch.ini")
        << "[Logging]\nEnabled=" << (silent ? "false" : "true")
        << "\n[Intro Skip]\nEnabled=" << (mode == L"disabled" || background || movement || shared_movement || camera || steering || driving_camera || wide || af || flip || reveal || dlss || triggers || cpu || dlc ? "false" : "true")
        << (early_defaults ? "" : "\n[Driving FOV Fix]\nEnabled=")
        << (early_defaults ? "" : driving_fov || mode == L"center-mismatch" ? "true" : "false")
        << (early_defaults ? "" : "\n[Disable Camera Auto-Centering]\nOnFoot=false\nDriving=")
        << (early_defaults ? "" : center ? "true" : "false")
        << (early_defaults ? "" : "\n[Texture Streaming]\nEnabled=")
        << (early_defaults ? "" : pacing ? "true" : "false")
        << (mode == L"pacing-only" ? "\nBatchLimit=5" : mode == L"pacing-invalid" ? "\nBatchLimit=6" : "")
        << (early_defaults ? "" : "\n[Ultrawide Cutscenes]\nEnabled=")
        << (early_defaults ? "" : wide ? "true" : "false")
        << (dlc || protected_session ? "\n[Unlock DLC]\nEnabled=true\nSavePath=invalid-test-path" : "")
        << (cpu || protected_session ? "\n[CPU Core Limit]\nEnabled=true" : "")
        << (mode == L"cpu-delay" ? "\nMaxCores=2\nDelaySeconds=1" : "")
        << (mode == L"cpu-sparse" || protected_session ? "\nMaxCores=2" : "")
        << (mode == L"cpu-invalid" ? "\nMaxCores=0" : "")
        << (early_defaults ? "" : "\n[Impulse Triggers]\nEnabled=")
        << (early_defaults ? "" : triggers ? "true" : "false")
        << (mode == L"triggers-zero" ? "\nStrength=0" : "")
        << (early_defaults ? "" : "\n[Disable Pause on Focus Loss]\nEnabled=")
        << (early_defaults ? "" : background ? "true" : "false")
        << (early_defaults ? "" : "\n[High FPS Movement Fix]\nEnabled=")
        << (early_defaults ? "" : movement ? "true" : "false")
        << (movement ? "\n[High FPS Vehicle Fix]\nEnabled=true" : "") // Legacy INIs must not throttle animation.
        << (movement ? "\n[High FPS Ragdoll Fix]\nEnabled=true" : "")
        << (early_defaults ? "" : "\n[Hacking Movement Fix]\nEnabled=")
        << (early_defaults ? "" : hacking ? "true" : "false")
        << (early_defaults ? "" : "\n[Controller Movement]\nEnabled=")
        << (early_defaults ? "" : walking ? "true" : "false")
        << (mode == L"walking-only" ? "\nDeadZone=2\nResponseExponent=8" : "")
        << (mode == L"walking-invalid" ? "\nDeadZone=100\nResponseExponent=0" : "")
        << (early_defaults ? "" : "\n[Controller Camera]\nEnabled=")
        << (early_defaults ? "" : camera ? "true" : "false")
        << (mode == L"camera-only" ? "\nDeadZone=2" : "")
        << (mode == L"camera-invalid" ? "\nDeadZone=100" : "")
        << (early_defaults ? "" : "\n[Controller Steering]\nEnabled=")
        << (early_defaults ? "" : steering ? "true" : "false")
        << (mode == L"steering-only" ? "\nDeadZone=2\nLinearResponse=true" : "")
        << (mode == L"steering-invalid" ? "\nDeadZone=-1" : "")
        << "\n[DLSS]\nMode=" << (dlss ? "Quality" : "Off")
        << (mode == L"sr-custom" ? "\n[Upscaling]\nMethod=DLSS\nMode=Quality\nRenderScale=0.75\nDLSSPreset=k" :
            overlay ? "\n[Upscaling]\nMethod=DLSS\nMode=Quality\n[Frame Generation]\nMode=DLSS" :
            mode == L"sr-min" ? "\n[Upscaling]\nMethod=DLSS\nMode=Native\nRenderScale=0.33" :
            mode == L"sr-rounded" ? "\n[Upscaling]\nMethod=DLSS\nMode=Quality\nRenderScale=0.333" :
            mode == L"sr-below" ? "\n[Upscaling]\nMethod=DLSS\nMode=Balanced\nRenderScale=0.329" :
            mode == L"sr-above" ? "\n[Upscaling]\nMethod=DLSS\nMode=Balanced\nRenderScale=1.01" :
            mode == L"sr-native" ? "\n[Upscaling]\nMethod=DLSS\nMode=Quality\nRenderScale=1.0" :
            mode == L"sr-decimal" ? "\n[Upscaling]\nMethod=DLSS\nMode=Quality\nRenderScale=0.67" :
            mode == L"sr-invalid" ? "\n[Upscaling]\nMethod=DLSS\nMode=Balanced\nRenderScale=0.8oops" :
            mode == L"sr-fsr" ? "\n[Upscaling]\nMethod=FSR\nMode=Balanced" :
            mode == L"sr-xess" ? "\n[Upscaling]\nMethod=XeSS\nMode=Ultra Quality Plus" :
            mode == L"sr-mixed" ? "\n[Upscaling]\nMethod=XeSS\nMode=Quality\n[Frame Generation]\nMode=FSR" :
            mode == L"fg-native" ? "\n[Upscaling]\nMethod=Off\n[Frame Generation]\nMode=XeSS" :
            fg ? "\n[Frame Generation]\nEnabled=true" : "")
        << "\n[Collectibles Reveal]\nMoneyBags=" << (mode == L"collectibles-only" ? "true" : "false")
        << "\nGnomeOutfit=" << (mode == L"gnomes-only" ? 1 : 0)
        << "\n[Flip Model]\nEnabled=" << (flip || protected_session ? "true" : "false")
        << "\n[Flickering Fix]\nEnabled=" << (overlay ? "true" : "false") << "\n[Anisotropic Filtering]\nEnabled="
        << (af ? "true" : "false") << '\n';

    const bool early = mode == L"early" || mode == L"protected-late";
    if (early && !LoadLibraryW(plugin.c_str())) {
        return 3;
    }
    auto engine = LoadLibraryExW(argv[2], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!engine) {
        std::printf("Engine mapping failed: %lu\n", GetLastError());
        return 4;
    }
    auto *base = reinterpret_cast<unsigned char *>(engine);
    auto *nt   = reinterpret_cast<IMAGE_NT_HEADERS *>(
        base + reinterpret_cast<IMAGE_DOS_HEADER *>(base)->e_lfanew);
    const bool plus = nt->OptionalHeader.SizeOfImage == 0x19E7A000 && nt->FileHeader.TimeDateStamp == 0x5D7640FC;
    const bool ubi = plus || (nt->OptionalHeader.SizeOfImage == 0x153E1000 && nt->FileHeader.TimeDateStamp == 0x5D5FF129);
    if (!ubi && (nt->OptionalHeader.SizeOfImage != 0xC0B3000 || nt->FileHeader.TimeDateStamp != 0x59774D30)) {
        return 5;
    }
    const DWORD branches[] {ubi ? 0xAFED86u : 0x550D60Cu, ubi ? 0xAFCB16u : 0x550D56Eu, 0x550B241};
    const int distances[] {ubi ? 7 : 8, ubi ? 7 : 11, 12};
    const int count = ubi ? 2 : 3;
    const auto focus = plus ? 0x8985615 : ubi ? 0x7B50DD5 : 0x54AC145;
    const auto strafe = ubi ? 0x41B0CD : 0x4DCFAE8;
    const auto hacking_sites = ubi
        ? std::array{plus ? 0xD90938C : 0xB0AE14C, 0xF626CA, 0xF78617, 0x3C0944, 0xF66A0F, 0x41FC8A, 0xF59583}
        : std::array{0x68D98EC, 0x5C4CC6B, 0x5C635FA, 0x4D726C2, 0x5C51157, 0x4DD4891, 0x5C43459};
    const auto aspect = plus ? 0xF0C2F61 : ubi ? 0xC7D7521 : 0x6DE7F71;
    const auto crop = plus ? 0xEDD2B84 : ubi ? 0xC1F95C4 : 0x6D297E0;
    const auto lens = ubi ? 0x18CB4B5 : 0x6638713;
    const auto stop = plus ? 0x5192756 : ubi ? 0x4F38606 : 0x4AFB868;
    const auto history = plus ? 0xEDD2FF9 : ubi ? 0xC1F9A39 : 0x6D29C5F;
    const auto render = plus ? std::array{0xEEA46E7, 0xEDD2E82, 0xFB6FC64, 0xF9EBB80, 0xFA2F9A1}
                        : ubi ? std::array{0xC2BB0B7, 0xC1F98C2, 0xD118D64, 0xCFCEFA0, 0xD006811}
                            : std::array{0x6D6F152, 0x6D29AE8, 0x6EF0904, 0x6EAD880, 0x6EB5890};
    const auto swap = plus ? std::array{0xFB7D520, 0xFBA2FE7, 0xFBA3015, 0xFBA2F60, 0xFBA2812, 0xFC1252D, 0xFB9A3F7}
                      : ubi ? std::array{0xD125760, 0xD145997, 0xD1459C5, 0xD145910, 0xD145542, 0xD1AB2CD, 0xD13E357}
                          : std::array{0x6EF2A00, 0x6EFA309, 0x6EFA339, 0x6EFA282, 0x6EFA192, 0x6F0DE24, 0x6EF83DD};
    const auto samplers = plus ? std::array{0xFB92D50, 0xFC46762}
                          : ubi ? std::array{0xD137850, 0xD1D6732} : std::array{0x6EF6560, 0x6F199DF};
    // DONT_RESOLVE_DLL_REFERENCES skips import resolution.
    const std::wstring original_args = GetCommandLineW();
    auto *command = reinterpret_cast<decltype(&GetCommandLineW) *>(base + 0x8442738);
    if (!ubi) {
        DWORD old {}, ignored {};
        if (!VirtualProtect(command, sizeof(*command), PAGE_READWRITE, &old)) return 40;
        *command = GetCommandLineW;
        if (!VirtualProtect(command, sizeof(*command), old, &ignored)) return 41;
    }
    auto **device = reinterpret_cast<FARPROC *>(base + (ubi ? 0x34FBA30 : 0x8443B10));
    const bool invalid_import = mode == L"sr-iat-invalid" || mode == L"sr-iat-null";
    FARPROC create_device {};
    if (dlss) {
        const auto d3d = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!d3d || !(create_device = GetProcAddress(d3d, "D3D11CreateDevice"))) return 36;
        if (overlay) {
            // Simulate a repack with unchanged code and an unknown timestamp.
            DWORD old {}, ignored {};
            auto *stamp = &nt->FileHeader.TimeDateStamp;
            if (!VirtualProtect(stamp, sizeof(*stamp), PAGE_READWRITE, &old)) return 78;
            *stamp = 0;
            if (!VirtualProtect(stamp, sizeof(*stamp), old, &ignored)) return 79;
            system_device = reinterpret_cast<decltype(system_device)>(create_device);
            create_device = reinterpret_cast<FARPROC>(&overlay_device);
        }
        // A readable data address is not a callable import.
        if (invalid_import) create_device = mode == L"sr-iat-null" ? nullptr : reinterpret_cast<FARPROC>(&overlay_calls);
        DWORD old {}, ignored {};
        if (!VirtualProtect(device, sizeof(*device), PAGE_READWRITE, &old)) return 37;
        *device = create_device;
        if (!VirtualProtect(device, sizeof(*device), old, &ignored)) return 38;
    }
    MEMORY_BASIC_INFORMATION before[3] {};
    for (int i = 0; i < count; ++i) {
        auto *branch = base + branches[i];
        if (branch[0] != 0x75 || branch[1] != distances[i] ||
            !VirtualQuery(branch, &before[i], sizeof(before[i]))) {
            return 6;
        }
    }
    const bool mismatch = mode.ends_with(L"mismatch");
    const auto camera_site = ubi ? 0x8FAF77 : 0x52EB8A8;
    const auto center_site = ubi ? 0x8CC662 : 0x52BB92B;
    const auto driving_fov_sites = ubi
        ? std::array{0x8FBA26, plus ? 0xAA8E2B0 : 0x84D25D0, 0x18CB641, 0x18CB616}
        : std::array{0x52EC39D, 0x5BFAA40, 0x66388A9, 0x663887E};
    // Item begin/end, callback begin, phase A begin/end.
    const auto pacing_sites = ubi
        ? (plus ? std::array{0xD769B9C, 0xD769BA1, 0xD767D10, 0xD7C062A, 0xD7C062F}
                : std::array{0xAF3E39C, 0xAF3E3A1, 0xAF3C3E0, 0xAF8BF3A, 0xAF8BF3F})
        : std::array{0x689C044, 0x689C049, 0x689B7B0, 0x68A659A, 0x68A659F};
    const int steering_sites[] {hacking_sites.front() + 12, ubi ? 0x1DB1518 : 0x6B69491,
                                ubi ? 0x1DC7045 : 0x6B7FBA7, ubi ? 0x1DCA52D : 0x6B83237};
    if (mismatch) {
        // Corrupt one signature and check that independent features still work.
        auto *test = mode == L"af-mismatch" ? base + samplers.back() + 7 : base + branches[count - 1] - 1;
        if (flip) {
            test = base + swap.back() + 2;
        }
        if (dlss) test = base + history;
        if (movement) test = base + strafe + 1;
        if (shared_movement) test = base + hacking_sites.back() + 2;
        if (camera) test = base + camera_site + 2;
        if (driving_fov) test = base + driving_fov_sites.back() + 2;
        if (center) test = base + center_site + 2;
        if (pacing) test = base + pacing_sites.back() + 2;
        if (steering) test = base + steering_sites[3] + 2;
        if (wide) test = base + lens + 7;
        if (background) test = base + focus - 2;
        if (triggers) test = base + stop + 7;
        DWORD old {}, ignored {};
        if (!VirtualProtect(test, 1, PAGE_READWRITE, &old)) {
            return 7;
        }
        *test ^= 1;
        VirtualProtect(test, 1, old, &ignored);
    }
    if (protected_session) {
        // Map an inert copy of this test image by name. No EAC software is run.
        const auto marker = dir / L"EasyAntiCheat_x64.dll";
        fs::copy_file(argv[0], marker, fs::copy_options::overwrite_existing);
        if (!LoadLibraryExW(marker.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES)) {
            return 11;
        }
    }
    if (!early && !LoadLibraryW(plugin.c_str())) {
        return 8;
    }
    if (!GetProcAddress(engine, "RunGameEx")) {
        return 9;
    }
    if (!ubi) {
        auto expected_args = original_args;
        if (!protected_session && argc == 4) expected_args += L" -eac_launcher";
        if (original_args != GetCommandLineW() || expected_args != (*command)()) return 42;
    }
    const bool enabled = mode == L"early" || mode == L"loaded" || silent;
    const bool defaults = mode == L"early";
    DWORD_PTR current {};
    if (!GetProcessAffinityMask(GetCurrentProcess(), &current, &system)) return 29;
    if (mode == L"cpu-delay") {
        if (current != original) return 30;
        for (int i = 0; i < 60 && current == original; ++i) {
            Sleep(50);
            if (!GetProcessAffinityMask(GetCurrentProcess(), &current, &system)) return 31;
        }
    }
    auto expected = original;
    if (cpu && mode != L"cpu-invalid") {
        int limit = mode == L"cpu-sparse" || mode == L"cpu-delay" ? 2 : 15;
        while (std::popcount(expected) > limit) expected ^= std::bit_floor(expected);
    }
    if (current != expected) return 32;
    if (ubi && (base[plus ? 0x174070ED : 0x12F3D2FD] == 0xE9) !=
                   (cpu && mode != L"cpu-invalid")) return 40;
    if (dlss && ((*device == create_device) != (mismatch || invalid_import) || (!invalid_import && !*device))) return 39;
    if (overlay) {
        const auto chained = reinterpret_cast<decltype(&D3D11CreateDevice)>(*device);
        const auto hr = chained(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                nullptr, 0, D3D11_SDK_VERSION, nullptr, nullptr, nullptr);
        if (hr != E_ABORT || overlay_calls != 1) return 73;
        ID3D11Device *warp {};
        if (FAILED(chained(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                           D3D11_SDK_VERSION, &warp, nullptr, nullptr)) || !warp) return 75;
        warp->Release();
        if (overlay_calls != 2) return 76;
    }
    if (!ubi) for (auto rva : {0x7197D50, 0x6ABB5F0, 0x6ABB2F0, 0x6ABB1D0})
        if (base[rva] == 0xE9) return 21;
    const bool keep_running = defaults || (background && !mismatch);
    const auto vibration_call = defaults || mode == L"triggers-only" ? 0xE9 : 0xE8;
    if (base[plus ? 0xD9026C5 : ubi ? 0xB0A7AF5 : 0x68D82CE] != vibration_call || base[stop] != vibration_call) return 26;
    if (base[focus] != 0x74 || base[focus+1] != (keep_running ? (ubi ? 0x7B : 0x7C) : 0x09)) return 25;
    if ((base[strafe] == 0xE9) != (defaults || (movement && !mismatch))) return 24;
    const bool camera_active = defaults || (camera && !mismatch);
    if ((base[camera_site] == 0xE9) != camera_active) return 51;
    const bool fov_active = defaults || mode == L"driving-fov-only" || mode == L"center-mismatch";
    const bool center_active = defaults || mode == L"center-only";
    const bool pacing_active = defaults || (pacing && !mismatch);
    for (auto site : pacing_sites) {
        if (site && (base[site] == 0xE9) != pacing_active) return 61;
    }
    if ((base[center_site] == 0xE9) != center_active) return 56;
    for (size_t i = 0; i < driving_fov_sites.size(); ++i) {
        // Request and event hooks are shared. Only FOV needs the two lens hooks.
        const bool expected = fov_active || (i < 2 && (center_active || pacing_active));
        if ((base[driving_fov_sites[i]] == 0xE9) != expected) return 54;
    }
    for (auto site : hacking_sites) {
        const bool camera_pad = camera_active && site == hacking_sites.front();
        if ((base[site] == 0xE9) != (defaults || (shared_movement && !mismatch) || camera_pad)) return 44;
    }
    for (auto site : {aspect, crop, lens})
        if ((base[site] == 0xE9) != (defaults || (wide && !mismatch))) return 43;
    // These are on-foot motion states, not vehicle controllers. In particular,
    // 4D71A45 and 4D737F3 bracket the player standing state's locomotion update.
    if (!ubi) for (auto rva : {0x4D71800, 0x4D7186A, 0x4D7191F, 0x4D719A0, 0x4D71A45, 0x4D71B0F,
                     0x4D71B60, 0x4D73300, 0x4D7346F, 0x4D734BE, 0x4D73635, 0x4D73684,
                     0x4D73840, 0x4D73890, 0x4D7256E, 0x4D737F3, 0x4D738F0, 0x4D7267B})
        if (base[rva] != 0x53) return 22;
    // Legacy settings must leave the wheeled controller and steering input alone.
    if (!ubi && (base[0x7090D10] != 0x53 || base[0x70939EB] != 0xF3)) return 23;
    for (auto site : steering_sites)
        if ((base[site] == 0xE9) != (defaults || (steering && !mismatch))) return 45;
    for (auto rva : render) {
        if ((base[rva] == 0xE9) != (dlss && !mismatch && !invalid_import)) {
            std::printf("Unexpected DLSS hook state at RVA %x.\n", rva);
            return 19;
        }
    }
    if ((base[history] == 0xE9) != (mode == L"fg" || modern_fg || mode == L"sr-fsr")) return 20;
    if ((base[ubi ? 0x11B5A7F : 0x5EC4650] == 0xE9) != reveal ||
        (base[ubi ? 0x1039BB5 : 0x5D30E5A] == 0xE9) != (mode == L"gnomes-only")) {
        return 18;
    }
    for (const auto rva : swap) {
        const auto stock = rva == swap[4] ? 0x41 : 0xFF;
        if (base[rva] != ((flip && mode != L"flip-mismatch") ? 0xE9 : stock)) {
            std::printf("Unexpected flip hook state at RVA %x.\n", rva);
            return 17;
        }
    }
    for (const auto rva : samplers) {
        if (base[rva] != (af && !mismatch ? 0xE9 : 0x48)) {
            std::printf("Unexpected sampler hook state at RVA %x.\n", rva);
            return 16;
        }
    }
    if (ubi && *reinterpret_cast<unsigned char **>(base + 0x367F9D8) !=
                   base + (enabled ? 0xAFED68 : 0xAFECD0)) return 35;
    for (int i = 0; i < count; ++i) {
        const auto              *branch = base + branches[i];
        MEMORY_BASIC_INFORMATION after {};
        if (!VirtualQuery(branch, &after, sizeof(after)) || before[i].Protect != after.Protect ||
            branch[0] != (enabled ? 0x90 : 0x75) || branch[1] != (enabled ? 0x90 : distances[i])) {
            std::printf("Unexpected branch or protection at RVA %lx.\n", branches[i]);
            return 10;
        }
    }
    std::ifstream log_file(log_path);
    const std::string lines(std::istreambuf_iterator<char>(log_file), {});
    if (invalid_import && lines.contains("Scene camera:")) return 74;
    if (overlay && (!lines.contains("Watching D3D11 compute shader creation") ||
                    !lines.contains("Watching D3D11 scene submission"))) return 77;
    if (lines.contains("[dlc]") != dlc) return 33;
    if ((defaults || mode == L"walking-invalid") &&
        !lines.contains("Controller movement: 10% dead zone, exponent 4")) return 48;
    if (mode == L"walking-only" && !lines.contains("Controller movement: 2% dead zone, exponent 8")) return 49;
    if ((defaults || mode == L"camera-invalid") && !lines.contains("Controller camera: 10% dead zone")) return 52;
    if (mode == L"camera-only" && !lines.contains("Controller camera: 2% dead zone")) return 53;
    if (defaults && !lines.contains("Disable camera auto-centering: on foot true, driving false")) return 57;
    if (mode == L"center-only" && !lines.contains("Disable camera auto-centering: on foot false, driving true")) return 58;
    if (lines.contains("Auto-centering signature mismatch") != (mode == L"center-mismatch")) return 59;
    if (pacing_active && !lines.contains(mode == L"pacing-only" ? "Texture streaming batch limit: 5"
                                                               : "Texture streaming batch limit: 2")) return 62;
    if ((defaults || mode == L"steering-invalid") && !lines.contains("Steering dead zone 10%, squared")) return 46;
    if (mode == L"steering-only" && !lines.contains("Steering dead zone 2%, linear")) return 47;
    if (mode == L"sr-custom" && (!lines.contains("DLSS (0.7500)") || !lines.contains("DLSS preset hint: K"))) return 63;
    if ((mode == L"sr-invalid" || mode == L"sr-below" || mode == L"sr-above") && !lines.contains("DLSS (0.5800)")) return 64;
    if ((mode == L"sr-min" || mode == L"sr-rounded") && !lines.contains("DLSS (0.3333)")) return 70;
    if (mode == L"sr-native" && !lines.contains("DLSS (1.0000)")) return 71;
    if (mode == L"sr-decimal" && !lines.contains("DLSS (0.6700)")) return 72;
    if (mode == L"sr-fsr" && !lines.contains("FSR (0.5882)")) return 65;
    if (mode == L"sr-xess" && !lines.contains("XeSS (0.7692)")) return 66;
    if (mode == L"sr-mixed" && !lines.contains("XeSS (0.5882), Frame Generation: FSR")) return 67;
    if (mode == L"fg-native" && !lines.contains("Off (1.0000), Frame Generation: XeSS")) return 68;
    if ((modern_fg || mode == L"fg") && !lines.contains("Frame Generation: pause manager bound")) return 69;
    if (dlc && !lines.contains("SavePath must be")) return 34;
    if (protected_session && !lines.contains("Skipping all patches")) {
        return 13;
    }
    if (mismatch && !lines.contains("signature mismatch")) {
        return 14;
    }
    if (early && !protected_session && !lines.contains("Waiting for RunGameEx")) {
        return 15;
    }
    if (silent ? lines != "previous session"
               : lines.contains("previous session") ||
                     !lines.contains("[src.dllmain] [info] WD2_TonkaPatch v") ||
                     !lines.contains(overlay ? "Flickering Fix: true" : "Flickering Fix: false") ||
                     (!dlss && lines.contains("D3D11CreateDevice"))) {
        return 12;
    }
    return 0;
}
