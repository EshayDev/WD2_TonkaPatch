#pragma once
#include <cstdint>

#include <format>
#include <map>
#include <stdexcept>

#include <windows.h>

#include "packs.hpp"
#include "provider.hpp"

namespace tt {
    namespace fs       = std::filesystem;
    using Path         = fs::path;
    using Key          = uint64_t;
    using U32          = uint32_t;
    constexpr U32 mask = 0x3fffffff;

    inline Key hash(std::string name) {
        Key h = 0xcbf29ce484222325ULL;
        for (unsigned char c : packs::lower(name))
            h = h * 0x100000001b3ULL ^ (c == '/' ? '\\' : c);
        return (h & 0x1fffffffffffffffULL) | 0xa000000000000000ULL;
    }

#pragma pack(push, 1)
    struct Header {
        U32 magic = 0x46415435, version = 11, flags = 0;
        Key archive      = UINT64_MAX;
        U32 dependencies = 0, count = 0;
    };
    struct Entry {
        Key  key;
        U32  size, high, codec;
        Key  offset() const { return Key(high) * 4 + (size >> 30); }
        void relocate(Key pos) {
            if (pos >= (1ULL << 34))
                throw std::runtime_error("FAT5 offset overflow");
            high = U32(pos >> 2);
            size = (size & mask) | (U32(pos) << 30);
        }
    };
#pragma pack(pop)
    static_assert(sizeof(Header) == 28 && sizeof(Entry) == 20);

    struct Input {
        Path        file;
        Entry       entry;
        std::string owner;
    };
    using Table = std::map<Key, Input>;

    inline Header archive(Path fat, const std::string &id, Table &out) {
        auto dat = fat;
        dat.replace_extension(".dat");
        auto          limit = fs::file_size(dat);
        std::ifstream f(fat, std::ios::binary);
        Header        h;
        if (!f.read(reinterpret_cast<char *>(&h), sizeof h) || h.magic != Header {}.magic ||
            h.version != 11 || h.dependencies || h.count > 2000000 ||
            (h.flags != 0 && h.flags != 0x460601))
            throw std::runtime_error("Unsupported FAT5 header: " + fat.string());
        for (U32 i = 0; i < h.count; ++i) {
            Entry e {};
            if (!f.read(reinterpret_cast<char *>(&e), sizeof e) ||
                e.offset() + (e.size & mask) > limit || ((e.codec & 3) != 0 && h.flags == 0) ||
                !out.emplace(e.key, Input {dat, e, id}).second)
                throw std::runtime_error("Invalid or duplicate entry in " + fat.string());
        }
        if (f.peek() != EOF) {
            U32 tail {};
            if (!f.read(reinterpret_cast<char *>(&tail), 4) || tail || f.peek() != EOF)
                throw std::runtime_error("Unsupported FAT trailer: " + fat.string());
        }
        return h;
    }

    // A variant group owns a disjoint set of assets. Its filename encodes
    // the switches in manifest order, so a shared asset is never overlaid
    // twice by different switches. All zeroes means no override.
    inline Table variants(const Path &folder, const packs::Pack &pack,
                          const mINI::INIStructure &manifest, const mINI::INIStructure &ini) {
        Table result;
        const auto defaults = manifest.get("Settings");
        const auto settings = ini.get(pack.title);
        const auto groups = manifest.get("Variants");
        for (const auto &[group, keys] : groups) {
            if (group.empty() || group.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos)
                throw std::runtime_error("Invalid variant group: " + group);
            std::istringstream input(keys);
            std::string bits, key;
            while (std::getline(input, key, ',')) {
                key = packs::trim(key);
                if (!defaults.has(key) || bits.size() >= 32)
                    throw std::runtime_error("Invalid variant setting: " + key);
                const auto value = settings.has(key) ? settings.get(key) : defaults.get(key);
                bits += hooks::default_parser<bool>{}(value) ? '1' : '0';
            }
            if (bits.contains('1'))
                archive(folder / "variants" / (group + "-" + bits + ".fat"), pack.id, result);
        }
        return result;
    }

    inline Table pack(const Path &root, const std::string &id) {
        Table table;
        auto  folder = root / id;
        if (!fs::is_directory(folder)) {
            archive(root / (id + ".fat"), id, table);
            return table;
        }
        auto fat = folder / (id + ".fat");
        if (!fs::exists(fat))
            fat = folder / "patch3.fat";
        if (fs::exists(fat)) {
            archive(fat, id, table);
            return table;
        }
        for (const auto &item : fs::recursive_directory_iterator(folder)) {
            if (!item.is_regular_file() || item.is_symlink())
                continue;
            auto       file = item.path();
            auto       name = packs::lower(file.lexically_relative(folder).generic_string());
            const auto ext  = packs::lower(file.extension().string());
            if (name == "pack.ini" || name == "edits.json" || name == "info.txt" ||
                packs::lower(file.filename().string()) == "desktop.ini" ||
                name == "readmeordie.txt" || ext == ".asi" || ext == ".dll" || ext == ".exe")
                continue;
            if (ext == ".fat" || ext == ".dat")
                throw std::runtime_error("Unpaired archive: " + name);
            if (name.starts_with("patch/"))
                name.erase(0, 6);
            auto size = item.file_size();
            if (size > mask)
                throw std::runtime_error("Asset too large: " + name);
            auto k = hash(name);
            if (!table.emplace(k, Input {file, {k, U32(size), 0, 0}, id}).second)
                throw std::runtime_error("Duplicate asset: " + name);
        }
        return table;
    }

    struct Result {
        Path fat, dat;
    };
    inline bool flag(const mINI::INIStructure &ini, std::string section, std::string key) {
        auto s = ini.get(section);
        return !s.has(key) || hooks::default_parser<bool> {}(s.get(key));
    }

    template<class Log>
    Result build(const Path &game, const Path &iniPath, const mINI::INIStructure &ini, Log log,
                 ProviderLog provider_log = nullptr) {
        if (!flag(ini, "Loader", "Enabled")) {
            log("Loader disabled");
            return {};
        }
        Path folder = ini.get("Loader").get("Folder");
        if (folder.empty())
            folder = "data_win64/TonkaTools";
        auto root = game / folder;
        if (!fs::is_directory(root)) {
            log("Pack folder not found: " + root.string());
            return {};
        }
        std::vector<std::string> ids;
        for (const auto &i : fs::directory_iterator(root)) {
            if (i.is_directory())
                ids.push_back(i.path().filename().string());
            else if (packs::lower(i.path().extension().string()) == ".fat")
                ids.push_back(i.path().stem().string());
        }
        std::sort(ids.begin(), ids.end());
        auto enabled =
            packs::arrange(iniPath, root, ids, ini, flag(ini, "Loader", "AutoLoad"), log);
        for (size_t i = 0; i < enabled.size(); ++i)
            log(std::format("priority {}: {}", i + 1, enabled[i].id));
        log(std::format("folder {}, packs {}", root.string(), enabled.size()));
        std::map<std::pair<std::string, std::string>, size_t> conflicts;
        Table mods;
        for (auto &p : enabled) {
            Table items;
            try {
                if (!p.asis.empty()) throw std::runtime_error("ASI packs are not supported");
                mINI::INIStructure manifest;
                const auto meta = root / p.id / "pack.ini";
                if (!p.provider.empty()) {
                    if (!provider_log || !fs::is_directory(meta.parent_path()) ||
                        p.provider.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos)
                        throw std::runtime_error("Invalid or unavailable pack provider");
                    const auto dll = meta.parent_path() / (p.provider + ".dll");
                    // Providers may own hooks for the lifetime of the engine.
                    const auto module = LoadLibraryExW(dll.c_str(), nullptr,
                        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
                    if (!module) throw std::runtime_error("Cannot load " + dll.string());
                    auto prepare = reinterpret_cast<PrepareV1>(GetProcAddress(module, "PreparePackV1"));
                    auto activate = reinterpret_cast<ActivateV1>(GetProcAddress(module, "ActivatePackV1"));
                    if (!prepare || !activate) throw std::runtime_error("Incompatible pack provider");
                    if (!prepare(meta.parent_path().c_str(), iniPath.c_str(), provider_log)) continue;
                    archive(meta.parent_path() / "generated.fat", p.id, items);
                    // A partial database set can reference missing banks or strings.
                    for (const auto &[key, item] : items)
                        if (mods.contains(key))
                            throw std::runtime_error("Required asset already supplied by " + mods.at(key).owner);
                    if (items.empty() || !activate(GetModuleHandleW(L"Disrupt_64.dll"), provider_log))
                        throw std::runtime_error("Provider did not activate");
                } else if (fs::is_regular_file(meta) && mINI::INIFile(meta.string()).read(manifest) &&
                    manifest.has("Variants"))
                    items = variants(root / p.id, p, manifest, ini);
                else
                    items = pack(root, p.id);
            } catch (const std::exception &e) {
                log("Skipped " + p.id + ": " + e.what());
                continue;
            }
            auto before = mods.size();
            Key bytes {};
            for (auto &[key, input] : items) {
                auto [it, inserted] = mods.try_emplace(key, std::move(input));
                if (inserted) {
                    bytes += it->second.entry.size & mask;
                } else {
                    const auto &winner = it->second.owner;
                    ++conflicts[{winner, p.id}];
                    log(std::format("overlap {:#018x}: {} wins over {}", key, winner, p.id));
                }
            }
            log(std::format("pack {}: {} {} ({} active, {:.1f} MB)",
                            p.id, items.size(), items.size() == 1 ? "resource" : "resources",
                            mods.size() - before, bytes / 1048576.0));
        }
        for (const auto &[pair, count] : conflicts)
            log(std::format("Conflict: {} wins over {} ({} shared {}).", pair.first, pair.second,
                            count, count == 1 ? "file" : "files"));
        if (mods.empty())
            return {};
        auto  data = game / "data_win64";
        Table stock;
        auto  header = archive(data / "patch2.fat", "stock", stock);
        if (header.flags != 0x460601 || stock.empty())
            throw std::runtime_error("Not stock patch2");
        if (fs::exists(data / "patch3.fat"))
            log("External patch3 may override packs; move it into its own pack to order it.");
        auto cache = game / "bin" / "WD2_TonkaTools.cache";
        fs::create_directories(cache);
        Result             out {cache / "merged.fat", cache / "merged.dat"};
        auto               stamp = cache / "sources";
        std::ostringstream list;
        list << "WD2-11-v1\n";
        std::set<Path> sources {data / "patch2.fat", data / "patch2.dat"};
        for (auto &[k, i] : mods) {
            sources.insert(i.file);
            list << k << ' ' << i.file.string() << ' ' << i.entry.offset() << ' ' << i.entry.size
                 << ' ' << i.entry.codec << '\n';
        }
        for (auto &p : sources)
            list << p.string() << ' ' << fs::file_size(p) << ' '
                 << fs::last_write_time(p).time_since_epoch().count() << '\n';
        Key length = fs::file_size(data / "patch2.dat");
        for (auto &[k, i] : mods) {
            auto e = i.entry;
            e.relocate(length);
            length += e.size & mask;
            stock.insert_or_assign(k, Input {i.file, e, i.owner});
        }
        header.count = static_cast<U32>(stock.size());
        auto ready = [&] {
            log(std::format("patch2: cached archive ready, {} resources ({} stock), patch2.dat {:.1f} MB",
                            stock.size(), stock.size() - mods.size(), length / 1048576.0));
            return out;
        };
        auto valid   = [&] {
            return fs::exists(out.dat) && fs::exists(out.fat) && fs::file_size(out.dat) == length &&
                   fs::file_size(out.fat) == sizeof(Header) + sizeof(Entry) * stock.size() + 4;
        };
        if (valid() && fs::exists(stamp)) {
            std::ifstream f(stamp, std::ios::binary);
            std::ifstream index(out.fat, std::ios::binary);
            auto          matches = [&](const auto &value) {
                auto disk = value;
                return index.read(reinterpret_cast<char *>(&disk), sizeof disk) &&
                       std::memcmp(&disk, &value, sizeof disk) == 0;
            };
            if (std::string(std::istreambuf_iterator<char>(f), {}) == list.str() &&
                matches(header) &&
                std::ranges::all_of(stock,
                                    [&](const auto &pair) { return matches(pair.second.entry); }) &&
                matches(U32 {})) {
                log("Cache hit: " + std::to_string(mods.size()) + " mod assets");
                return ready();
            }
        }
        // No game archive is ever opened for writing. The stamp commits both files.
        fs::remove(stamp);
        auto write = [](const Path &p) {
            std::ofstream f;
            f.exceptions(std::ios::badbit | std::ios::failbit);
            f.open(p, std::ios::binary | std::ios::trunc);
            return f;
        };
        auto              dat = write(out.dat);
        std::vector<char> buf(1024 * 1024);
        auto              copy = [&](const Path &p, Key pos, Key count) {
            std::ifstream f;
            f.exceptions(std::ios::badbit | std::ios::failbit);
            f.open(p, std::ios::binary);
            f.seekg(pos);
            while (count) {
                auto n = std::min<Key>(count, buf.size());
                f.read(buf.data(), n);
                dat.write(buf.data(), n);
                count -= n;
            }
        };
        copy(data / "patch2.dat", 0, fs::file_size(data / "patch2.dat"));
        for (auto &[k, i] : mods)
            copy(i.file, i.entry.offset(), i.entry.size & mask);
        dat.close();
        auto fat = write(out.fat);
        fat.write(reinterpret_cast<char *>(&header), sizeof header);
        for (auto &[k, i] : stock)
            fat.write(reinterpret_cast<char *>(&i.entry), sizeof(Entry));
        fat.write("\0\0\0\0", 4);
        fat.close();
        if (!valid())
            throw std::runtime_error("Incomplete cache");
        auto done = write(stamp);
        done << list.str();
        done.close();
        log(std::format("Built {} entries including {} mod assets", stock.size(), mods.size()));
        return ready();
    }
} // namespace tt
