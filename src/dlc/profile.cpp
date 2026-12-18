#include "profile.hpp"
#include <ShlObj.h>
#include <roapi.h>
#include <fstream>
#include <winrt/Windows.Data.Json.h>

namespace dlc {
    namespace {
        fs::path documents_folder() {
            PWSTR path {};
            if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &path)))
                throw std::runtime_error("Cannot locate Documents");
            fs::path result(path);
            CoTaskMemFree(path);
            return result;
        }

        std::wstring setting(const fs::path &ini, const wchar_t *key) {
            std::wstring value(32768, L'\0');
            auto n = GetPrivateProfileStringW(L"Settings", key, L"", value.data(),
                                              static_cast<DWORD>(value.size()), ini.c_str());
            if (!n || n >= value.size() - 1) throw std::runtime_error("Missing or invalid CPY.ini setting");
            value.resize(n);
            return value;
        }

        bool component(const std::wstring &name) {
            return !name.empty() && name.find_first_of(L"\\/:*?\"<>|") == name.npos &&
                   name.back() != L'.' && name.back() != L' ';
        }

        fs::path upc_folder(const fs::path &config, unsigned app) {
            std::ifstream input(config, std::ios::binary);
            if (!input || fs::file_size(config) > 4 * 1024 * 1024)
                throw std::runtime_error("Cannot read upc.json");
            std::string text(std::istreambuf_iterator<char>(input), {});
            if (text.starts_with("\xef\xbb\xbf")) text.erase(0, 3);
            struct Apartment {
                HRESULT result = RoInitialize(RO_INIT_MULTITHREADED);
                ~Apartment() { if (SUCCEEDED(result)) RoUninitialize(); }
            } apartment;
            try {
                // Do not cache a factory beyond the lifetime of this apartment.
                using namespace winrt::Windows::Data::Json;
                IJsonObjectStatics factory{nullptr};
                const winrt::hstring type(L"Windows.Data.Json.JsonObject");
                winrt::check_hresult(RoGetActivationFactory(
                    static_cast<HSTRING>(winrt::get_abi(type)), winrt::guid_of<IJsonObjectStatics>(),
                    winrt::put_abi(factory)));
                auto json = factory.Parse(winrt::to_hstring(text));
                auto path = json.GetNamedString(L"SavePath");
                if (path.empty() || wcslen(path.c_str()) != path.size())
                    throw std::runtime_error("Invalid SavePath in upc.json");
                fs::path root(path.c_str());
                if (!root.is_absolute() && (root.has_root_name() || root.has_root_directory()))
                    throw std::runtime_error("Incomplete SavePath in upc.json");
                if (json.GetNamedBoolean(L"UseAppIdInName")) {
                    if (!app) throw std::runtime_error("No active WD2 app ID");
                    root /= std::to_wstring(app);
                }
                return config.parent_path() / root;
            } catch (const winrt::hresult_error &) {
                throw std::runtime_error("Invalid upc.json or missing SavePath/UseAppIdInName");
            }
        }
    }

    Profile find_profile(const fs::path &bin, const fs::path &connect, const fs::path &override_path,
                         unsigned app, const char *account, const fs::path &documents) {
        if (!override_path.empty()) {
            if (!override_path.is_absolute() || override_path.filename() != L"1.save" ||
                !fs::is_regular_file(override_path))
                throw std::runtime_error("SavePath must be the full path to an existing 1.save");
            return {override_path, "configured"};
        }
        const auto cpy = bin / L"CPY.ini", upc = bin / L"upc.json";
        Profile profile {};
        if (fs::exists(cpy)) {
            auto root = setting(cpy, L"SavePath");
            auto player = setting(cpy, L"PlayerName");
            auto id = setting(cpy, L"AppID");
            if (!component(player) || id.find_first_not_of(L"0123456789") != id.npos)
                throw std::runtime_error("Invalid CPY player or app ID");
            fs::path base = !_wcsicmp(root.c_str(), L"%DEFAULT_CPY_DIR%")
                ? (documents.empty() ? documents_folder() : documents) / L"CPY_SAVES"
                : bin / root;
            profile = {base / player / L"UPLAY" / id / L"1.save", "CPY"};
        } else if (fs::exists(upc)) {
            profile = {upc_folder(upc, app) / L"1.save", "UPC"};
        } else {
            if (!account || !component(fs::path(account).wstring()) || !app || connect.empty())
                throw std::runtime_error("No active Ubisoft Connect account or app ID");
            profile = {connect / account / std::to_wstring(app) / L"1.save", "Ubisoft Connect"};
        }
        if (!fs::is_regular_file(profile.file))
            throw std::runtime_error(std::string("No 1.save for current ") + profile.source + " profile");
        return profile;
    }
}
