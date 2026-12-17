// Stand in for the launcher. Map the local engine without running its entry
// point or resolving dependencies. Never call the export returned below.
#include <cstdio>
#include <bit>
#include <cstring>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

#include <Windows.h>

int wmain(int argc, wchar_t **argv) {
    if (argc != 4) {
        return 2;
    }
    namespace fs                 = std::filesystem;
    const std::wstring_view mode = argv[3];
    const bool local = mode == L"local";
    const bool early_defaults = mode == L"early" || mode.starts_with(L"protected") || local;
    const bool movement = mode.starts_with(L"movement-");
    const bool background = mode.starts_with(L"background-");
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
    const bool af = mode == L"af-only" || mode == L"af-mismatch";
    const bool fg = mode == L"fg" || mode == L"fg-mismatch" || mode == L"fg-no-flip" || mode == L"fg-no-dlss";
    const bool flip = mode == L"flip-only" || mode == L"flip-mismatch" || (fg && mode != L"fg-no-flip");
    const bool reveal = mode == L"collectibles-only" || mode == L"gnomes-only";
    const bool dlss = mode == L"dlss-only" || mode == L"dlss-mismatch" || (fg && mode != L"fg-no-dlss");
    const bool protected_session = mode == L"protected" || mode == L"protected-late" || local;
    if (mode != L"early" && mode != L"loaded" && mode != L"disabled" && mode != L"mismatch" &&
        !protected_session && !silent && !af && !flip && !reveal && !dlss && !movement && !background && !triggers && !cpu && !dlc) {
        return 2;
    }
    const auto dir = fs::absolute(argv[0]).parent_path() / mode;
    fs::create_directories(dir);
    const auto plugin = dir / L"WD2_TonkaPatch.asi";
    fs::copy_file(argv[1], plugin, fs::copy_options::overwrite_existing);
    const auto log_path = dir / L"WD2_TonkaPatch.log";
    std::ofstream(log_path) << "previous session";
    std::ofstream(dir / L"WD2_TonkaPatch.ini")
        << "[Logging]\nEnabled=" << (silent ? "false" : "true")
        << "\n[Intro Skip]\nEnabled=" << (mode == L"disabled" || background || movement || af || flip || reveal || dlss || triggers || cpu || dlc ? "false" : "true")
        << (dlc || (protected_session && !local) ? "\n[Unlock DLC]\nEnabled=true\nSavePath=invalid-test-path" : "")
        << (cpu || (protected_session && !local) ? "\n[CPU Core Limit]\nEnabled=true" : "")
        << (mode == L"cpu-delay" ? "\nMaxCores=2\nDelaySeconds=1" : "")
        << (mode == L"cpu-sparse" || (protected_session && !local) ? "\nMaxCores=2" : "")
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
        << "\n[DLSS]\nMode=" << (dlss ? "Quality" : "Off")
        << (fg ? "\n[Frame Generation]\nEnabled=true" : "")
        << "\n[Collectibles Reveal]\nMoneyBags=" << (mode == L"collectibles-only" ? "true" : "false")
        << "\nGnomeOutfit=" << (mode == L"gnomes-only" ? 1 : 0)
        << "\n[Flip Model]\nEnabled=" << (flip || protected_session ? "true" : "false")
        << "\n[Flickering Fix]\nEnabled=false\n[Anisotropic Filtering]\nEnabled="
        << (af ? "true" : "false") << '\n';
    if (protected_session) {
        // The file beside the ASI should not count; only the isolated test host's bin does.
        fs::copy_file(plugin, dir / L"dbdata.dll", fs::copy_options::overwrite_existing);
    }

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
    if (nt->OptionalHeader.SizeOfImage != 0xC0B3000 || nt->FileHeader.TimeDateStamp != 0x59774D30) {
        return 5;
    }
    constexpr DWORD          branches[] {0x550D60C, 0x550D56E, 0x550B241};
    constexpr unsigned char  distances[] {8, 11, 12};
    MEMORY_BASIC_INFORMATION before[3] {};
    for (int i = 0; i < 3; ++i) {
        auto *branch = base + branches[i];
        if (branch[0] != 0x75 || branch[1] != distances[i] ||
            !VirtualQuery(branch, &before[i], sizeof(before[i]))) {
            return 6;
        }
    }
    const bool mismatch = mode.ends_with(L"mismatch");
    if (mismatch) {
        // A mismatch in the last signature must leave the first two untouched too.
        auto *test = mode == L"af-mismatch" ? base + 0x6F199E6 : base + branches[2] - 1;
        if (flip) {
            test = base + 0x6EF83DF;
        }
        if (dlss) test = base + 0x6D29C5F;
        if (movement) test = base + 0x4DCFAE9;
        if (background) test = base + 0x54AC143;
        if (triggers) test = base + 0x4AFB86F;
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
    const bool enabled = mode == L"early" || mode == L"loaded" || local || silent;
    const bool defaults = mode == L"early" || local;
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
    for (auto rva : {0x7197D50, 0x6ABB5F0, 0x6ABB2F0, 0x6ABB1D0})
        if (base[rva] == 0xE9) return 21;
    const bool keep_running = defaults || (background && !mismatch);
    const auto vibration_call = defaults || mode == L"triggers-only" ? 0xE9 : 0xE8;
    if (base[0x68D82CE] != vibration_call || base[0x4AFB868] != vibration_call) return 26;
    if (base[0x54AC145] != 0x74 || base[0x54AC146] != (keep_running ? 0x7C : 0x09)) return 25;
    if ((base[0x4DCFAE8] == 0xE9) != (defaults || (movement && !mismatch))) return 24;
    // These are on-foot motion states, not vehicle controllers. In particular,
    // 4D71A45 and 4D737F3 bracket the player standing state's locomotion update.
    for (auto rva : {0x4D71800, 0x4D7186A, 0x4D7191F, 0x4D719A0, 0x4D71A45, 0x4D71B0F,
                     0x4D71B60, 0x4D73300, 0x4D7346F, 0x4D734BE, 0x4D73635, 0x4D73684,
                     0x4D73840, 0x4D73890, 0x4D7256E, 0x4D737F3, 0x4D738F0, 0x4D7267B})
        if (base[rva] != 0x53) return 22;
    // Legacy settings must leave the wheeled controller and steering input alone.
    if (base[0x7090D10] != 0x53 || base[0x70939EB] != 0xF3 || base[0x6B7FBA7] != 0xF3) return 23;
    for (auto rva : {0x6D6F152, 0x6D29AE8, 0x6EF0904, 0x6EAD880, 0x6EB5890}) {
        if ((base[rva] == 0xE9) != (dlss && !mismatch)) {
            std::printf("Unexpected DLSS hook state at RVA %x.\n", rva);
            return 19;
        }
    }
    if ((base[0x6D29C5F] == 0xE9) != (mode == L"fg")) return 20;
    if ((base[0x5EC4650] == 0xE9) != reveal ||
        (base[0x5D30E5A] == 0xE9) != (mode == L"gnomes-only")) {
        return 18;
    }
    for (const auto rva : {0x6EF2A00, 0x6EFA309, 0x6EFA339, 0x6EFA282, 0x6EFA192, 0x6F0DE24, 0x6EF83DD}) {
        const auto stock = rva == 0x6EFA192 ? 0x41 : 0xFF;
        if (base[rva] != ((flip && mode != L"flip-mismatch") || local ? 0xE9 : stock)) {
            std::printf("Unexpected flip hook state at RVA %x.\n", rva);
            return 17;
        }
    }
    for (const auto rva : {0x6EF6560, 0x6F199DF}) {
        if (base[rva] != (mode == L"af-only" ? 0xE9 : 0x48)) {
            std::printf("Unexpected sampler hook state at RVA %x.\n", rva);
            return 16;
        }
    }
    for (int i = 0; i < 3; ++i) {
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
    if (lines.contains("[dlc]") != dlc) return 33;
    if (dlc && !lines.contains("SavePath must be")) return 34;
    if (protected_session && !local && !lines.contains("Skipping all patches")) {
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
                     !lines.contains("Flickering Fix: false") ||
                     (!dlss && lines.contains("D3D11CreateDevice"))) {
        return 12;
    }
    return 0;
}
