#include <iostream>

#include "archive.hpp"
int main() {
    using namespace tt;
    try {
        if (hash("Generated/databases/generic/cameracontext.lib") != 0xab06bb77cee8031cULL)
            return 4;
        Entry e {1, 123, 0, 0};
        e.relocate(0x342112233ULL);
        if (e.offset() != 0x342112233ULL || (e.size & mask) != 123)
            return 5;
        auto game = fs::current_path() / ("fixture-" + std::to_string(GetCurrentProcessId()) + "-" +
                                          std::to_string(GetTickCount64()));
        if (!fs::create_directory(game))
            return 6;
        auto data = game / "data_win64", root = data / "TonkaTools", config = game / "test.ini";
        fs::create_directories(root / "Loose/patch");
        fs::create_directories(root / "Pair");
        std::ofstream(root / "Loose/patch/foo") << "loose";
        std::ofstream(root / "Loose/pack.ini") << "[Pack]\nBefore=Pair\n";
        auto make = [](Path base, U32 flags, Key k, std::string value) {
            Header h;
            h.count = 1;
            h.flags = flags;
            Entry item {k, U32(value.size()), 0, 0};
            std::ofstream(base.string() + ".dat", std::ios::binary) << value;
            std::ofstream fat(base.string() + ".fat", std::ios::binary);
            fat.write(reinterpret_cast<char *>(&h), sizeof h);
            fat.write(reinterpret_cast<char *>(&item), sizeof item);
            if (flags)
                fat.write("\0\0\0\0", 4);
        };
        make(data / "patch2", 0x460601, hash("original"), "stock");
        make(root / "Pair/Pair", 0, hash("foo"), "pair");
        std::ofstream(config) << "[Loader]\nAutoLoad=true\n[Pair]\nEnabled=true\n";
        bool hit = false;
        std::string messages;
        auto run = [&]() {
            hit = false;
            messages.clear();
            mINI::INIStructure ini;
            if (!mINI::INIFile(config.string()).read(ini))
                throw std::runtime_error("test INI");
            auto result = build(game, config, ini, [&](std::string s) {
                messages += s + '\n';
                if (s.starts_with("Cache hit"))
                    hit = true;
            }, [](const char *) {});
            if (result.fat.empty())
                return std::string {};
            Table t;
            archive(result.fat, "test", t);
            auto item = t.at(hash("foo")).entry;
            if (t.size() != 2 || item.offset() != 5)
                throw std::runtime_error("bad index");
            std::ifstream dat(result.dat, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(dat), {});
        };
        if (run() != "stockloose" || hit || run() != "stockloose" || !hit)
            return 7;
        if (!messages.contains("priority 1: Loose\npriority 2: Pair\n") ||
            !messages.contains("pack Pair: 1 resource (0 active, 0.0 MB)") ||
            !messages.contains("Conflict: Loose wins over Pair (1 shared file).") ||
            !messages.contains("patch2: cached archive ready, 2 resources (1 stock)"))
            throw std::runtime_error(messages);
        std::ofstream(config) << "[Pair]\nEnabled=true\n[Loose]\nEnabled=true\n";
        if (run() != "stockpair" || hit)
            return 8;
        if (!messages.contains("Conflict: Pair wins over Loose (1 shared file).") ||
            !messages.contains("patch2: cached archive ready, 2 resources (1 stock)"))
            throw std::runtime_error(messages);
        std::ofstream(root / "Pair/Pair.dat") << "x";
        if (run() != "stockloose")
            return 9;
        std::ofstream(config) << "[Loader]\nAutoLoad=false\n[Loose]\nEnabled=false\n";
        if (!run().empty())
            return 10;
        fs::create_directories(root / "Pair/variants");
        std::ofstream(root / "Pair/pack.ini")
            << "[Variants]\nmenu=News,App\n[Settings]\nNews=true\nApp=false\n";
        make(root / "Pair/variants/menu-10", 0, hash("foo"), "news");
        make(root / "Pair/variants/menu-11", 0, hash("foo"), "both");
        std::ofstream(config) << "[Pair]\nEnabled=true\n[Loose]\nEnabled=false\n";
        if (run() != "stocknews" || run() != "stocknews" || !hit) return 11;
        std::ofstream(config) << "[Pair]\nEnabled=true\nApp=true\n[Loose]\nEnabled=false\n";
        if (run() != "stockboth" || hit) return 12;
        std::ofstream(config) << "[Pair]\nEnabled=true\nNews=false\n[Loose]\nEnabled=false\n";
        if (!run().empty()) return 13;
        std::ofstream(config) << "[Pair]\nEnabled=true\nNews=false\nApp=true\n[Loose]\nEnabled=false\n";
        if (!run().empty() || !messages.contains("Skipped Pair")) return 14;
        // A provider must never resolve outside bin/TonkaTools or fall back
        // to mounting the pack's loose cache when the companion is absent.
        std::ofstream(root / "Pair/pack.ini") << "[Pack]\nProvider=../Bad\n";
        if (!run().empty() || !messages.contains("Invalid or unavailable pack provider")) return 15;
        std::ofstream(root / "Pair/pack.ini") << "[Pack]\nProvider=MissingCompanion\n";
        if (!run().empty() || !messages.contains("Cannot load")) return 16;
        std::ofstream(config) << "[Pair]\nEnabled=false\n[Loose]\nEnabled=false\n";
        if (!run().empty() || messages.contains("Cannot load")) return 17;
        fs::remove_all(game);
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what();
        return 1;
    }
}
