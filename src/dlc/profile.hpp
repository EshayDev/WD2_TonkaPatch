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

    inline fs::path find_profile(const fs::path &bin, const fs::path &connect, const fs::path &override_path) {
        if (!override_path.empty()) {
            if (!override_path.is_absolute() || override_path.filename() != L"1.save" ||
                !fs::is_regular_file(override_path))
                throw std::runtime_error("SavePath must be the full path to an existing 1.save");
            return override_path;
        }

        fs::path found;
        auto inspect = [&](const fs::path &root) {
            for (const auto *id : {L"3619", L"2688"}) {
                const auto file = root / id / L"1.save";
                if (!fs::is_regular_file(file)) continue;
                if (!found.empty())
                    throw std::runtime_error("Multiple WD2 profiles found. Set SavePath under [Unlock DLC]");
                found = file;
            }
        };
        inspect(bin / L"saves");
        if (!found.empty()) return found;
        if (!connect.empty() && fs::is_directory(connect)) {
            for (const auto &account : fs::directory_iterator(connect))
                if (account.is_directory()) inspect(account.path());
        }
        if (found.empty()) throw std::runtime_error("No WD2 profile found. Set SavePath under [Unlock DLC]");
        return found;
    }
}
