#pragma once

#include <Windows.h>
#include <filesystem>
#include <stdexcept>

namespace dlc {
    namespace fs = std::filesystem;

    inline fs::path connect_saves() {
        wchar_t path[32768] {};
        for (auto view : {RRF_SUBKEY_WOW6432KEY, RRF_SUBKEY_WOW6464KEY}) {
            DWORD size = sizeof path;
            if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Ubisoft\\Launcher", L"InstallDir",
                             RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | view, nullptr, path, &size) == ERROR_SUCCESS &&
                fs::path(path).is_absolute())
                return fs::path(path) / L"savegames";
        }
        const auto n = GetEnvironmentVariableW(L"ProgramFiles(x86)", path, _countof(path));
        if (!n || n >= _countof(path)) return {};
        return fs::path(path) / L"Ubisoft/Ubisoft Game Launcher/savegames";
    }

    struct Profile {
        fs::path file;
        const char *source;
    };

    Profile find_profile(const fs::path &bin, const fs::path &connect, const fs::path &override_path,
                         unsigned app, const char *account, const fs::path &documents = {});
}
