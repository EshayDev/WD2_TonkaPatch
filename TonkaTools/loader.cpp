#include <atomic>
#include <chrono>
#include <mutex>
#include <windows.h>

#include <tlhelp32.h>

#include <safetyhook/inline_hook.hpp>

#include "archive.hpp"
#include "logger.hpp"
#include "win32/dbdata.hpp"

namespace {
    using namespace tt;
    Path   bin, data;
    Result files;
    bool   local_build {};
    void   note(const std::string &s) {
        log::get("loader")->info("{}", s);
    }
    auto allow_patches() noexcept -> bool {
        if (local_build) {
            return true;
        }
        if (GetModuleHandleW(L"EasyAntiCheat_x64.dll")) {
            note("Easy Anti-Cheat loaded. Skipping all patches.");
            return false;
        }
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) {
            note("Cannot check Easy Anti-Cheat status. Skipping all patches.");
            return false;
        }
        PROCESSENTRY32W process {};
        process.dwSize = sizeof(process);
        for (BOOL valid = Process32FirstW(snapshot, &process); valid;
             valid      = Process32NextW(snapshot, &process)) {
            if (!_wcsicmp(process.szExeFile, L"EAC.exe") ||
                !_wcsicmp(process.szExeFile, L"EasyAntiCheat.exe") ||
                !_wcsicmp(process.szExeFile, L"EasyAntiCheat_EOS.exe") ||
                !_wcsicmp(process.szExeFile, L"EasyAntiCheat_Setup.exe")) {
                CloseHandle(snapshot);
                note("Easy Anti-Cheat process detected. Skipping all patches.");
                return false;
            }
        }
        const bool complete = GetLastError() == ERROR_NO_MORE_FILES;
        CloseHandle(snapshot);
        if (!complete) {
            note("Incomplete Easy Anti-Cheat check. Skipping all patches.");
        }
        return complete;
    }

    // Ultimate ASI Loader calls InitializeASI before RunGameEx, outside loader lock.
    safetyhook::InlineHook wide, ansi;
    thread_local bool      nested {};
    struct Guard {
        Guard() { nested = true; }
        ~Guard() { nested = false; }
    };

    const wchar_t *lookup(const wchar_t *name) {
        const auto n = wcslen(name);
        if (n < 10 ||
            (_wcsicmp(name + n - 10, L"patch2.fat") && _wcsicmp(name + n - 10, L"patch2.dat")))
            return nullptr;
        auto full = fs::absolute(name).lexically_normal();
        if (_wcsicmp(full.parent_path().c_str(), data.c_str()))
            return nullptr;
        bool fat = !_wcsicmp(full.filename().c_str(), L"patch2.fat");
        return (fat ? files.fat : files.dat).c_str();
    }

    template<class Char>
    HANDLE WINAPI open_file(const Char           *name,
                            DWORD                 access,
                            DWORD                 share,
                            LPSECURITY_ATTRIBUTES sa,
                            DWORD                 mode,
                            DWORD                 flags,
                            HANDLE                tmpl) {
        if (!nested && name && mode == OPEN_EXISTING &&
            !(access & (GENERIC_WRITE | GENERIC_ALL | DELETE | FILE_WRITE_DATA))) {
            Guard guard;
            try {
                auto n = std::char_traits<Char>::length(name);
                if (n >= 10 && name[n - 4] == '.' && name[n - 5] == '2') {
                    if (auto path = lookup(Path(name).c_str())) {
                        auto handle =
                            wide.unsafe_call<HANDLE>(path, access, share, sa, mode, flags, tmpl);
                        auto                    error = GetLastError();
                        static std::atomic_flag seen[2] {};
                        bool                    fat = path == files.fat.c_str();
                        if (handle == INVALID_HANDLE_VALUE)
                            log::get("loader")->error("Cannot open cached archive: {}", error);
                        else if (!seen[fat].test_and_set())
                            note(fat ? "patch2.fat: opened cached index" : "patch2.dat: opened cached data");
                        SetLastError(error);
                        return handle;
                    }
                }
            } catch (...) {
            }
        }
        auto &hook = sizeof(Char) == 1 ? ansi : wide;
        return hook.unsafe_call<HANDLE>(name, access, share, sa, mode, flags, tmpl);
    }

    void start() {
        wchar_t path[32768] {};
        auto    n = GetModuleFileNameW(nullptr, path, _countof(path));
        if (!n || n >= _countof(path) || _wcsicmp(Path(path).filename().c_str(), L"WatchDogs2.exe"))
            return;
        bin         = Path(path).parent_path();
        data        = bin.parent_path() / "data_win64";
        local_build = win32::unsigned_dbdata((bin / "dbdata.dll").c_str());
        auto               iniPath = bin / "WD2_TonkaTools.ini";
        mINI::INIStructure ini;
        if (!mINI::INIFile(iniPath.string()).read(ini))
            return;
        if (flag(ini, "Logging", "Enabled"))
            log::init((bin / "WD2_TonkaTools.log").c_str());
        note("WD2_TonkaTools loaded");
        if (local_build) note("Unsigned dbdata.dll in game directory: skipping plugin EAC check");
        if (!allow_patches())
            return;
        auto mutex = CreateMutexW(nullptr, FALSE, L"Local\\WD2_TonkaTools_cache_v1");
        if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
            if (mutex)
                CloseHandle(mutex);
            log::get("loader")->warn("Cache in use. Loading stock data.");
            return;
        }
        const auto begin = std::chrono::steady_clock::now();
        files = build(bin.parent_path(), iniPath, ini, note);
        const auto elapsed = std::chrono::steady_clock::now() - begin;
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
        log::get("loader")->info("build took {} ms", ms.count());
        if (files.fat.empty() || !allow_patches())
            return;
        using Hook = safetyhook::InlineHook;
        auto w     = Hook::create(CreateFileW, &open_file<wchar_t>, Hook::StartDisabled);
        auto a     = Hook::create(CreateFileA, &open_file<char>, Hook::StartDisabled);
        if (!w || !a) {
            log::get("loader")->error("Cannot prepare file hooks");
            return;
        }
        wide = std::move(*w);
        ansi = std::move(*a);
        if (!wide.enable() || !ansi.enable()) {
            ansi.reset();
            wide.reset();
            log::get("loader")->error("Cannot enable file hooks");
            return;
        }
        note("File hooks ready");
    }
} // namespace

extern "C" __declspec(dllexport) void InitializeASI() {
    static std::once_flag once;
    std::call_once(once, [] {
        try {
            start();
        } catch (const std::exception &e) {
            log::get("loader")->error("{}", e.what());
        }
    });
}
