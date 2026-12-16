// Stand in for the launcher. Map the local engine without running its entry
// point or resolving dependencies. Never call the export returned below.
#include <cstdio>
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
    const bool silent = mode == L"silent";
    const bool protected_session = mode == L"protected" || mode == L"protected-late" || local;
    if (mode != L"early" && mode != L"loaded" && mode != L"disabled" && mode != L"mismatch" &&
        !protected_session && !silent) {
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
        << "\n[Intro Skip]\nEnabled=" << (mode == L"disabled" ? "false" : "true")
        << "\n[Flickering Fix]\nEnabled=false\n";
    if (protected_session) {
        // The file beside the ASI should not count; only the isolated test host's bin does.
        std::ofstream(dir / L"doges.dll").close();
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
    if (mode == L"mismatch") {
        // A mismatch in the last signature must leave the first two untouched too.
        auto *test = base + branches[2] - 1;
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
    if (protected_session && !local && !lines.contains("Skipping all patches")) {
        return 13;
    }
    if (mode == L"mismatch" && !lines.contains("signature mismatch")) {
        return 14;
    }
    if (early && !protected_session && !lines.contains("Waiting for RunGameEx")) {
        return 15;
    }
    if (silent ? lines != "previous session"
               : lines.contains("previous session") ||
                     !lines.contains("[src.dllmain] [info] WD2_TonkaPatch v") ||
                     !lines.contains("Flickering Fix: false") ||
                     lines.contains("D3D11CreateDevice")) {
        return 12;
    }
    return 0;
}
