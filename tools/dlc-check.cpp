#include "dlc/merge.hpp"
#include "dlc/profile.hpp"
#include <Windows.h>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using dlc::Bytes;

Bytes fixture() {
    Bytes save(616);
    save[0] = 0x24;
    save[1] = 2;
    auto word = [&](unsigned n) {
        for (int i = 0; i < 4; ++i) save.push_back(static_cast<unsigned char>(n >> (8 * i)));
    };
    auto node = [&](unsigned char count, unsigned id) {
        save.push_back(count);
        word(id);
        save.push_back(0);
    };
    word(0x4643626E); word(3); word(9); word(9);
    node(3, 0x52CA467A);
    node(1, 0xD83E3350);
    node(5, 0xC6B2CD1B);
    node(0, 0xF5DD53D2);
    node(0, 0x6FFA4737);
    node(0, 0x36AABAD5);
    node(0, 0xCE569FB2);
    node(0, 0x08B218FE);
    node(0, 0xABCD);
    save.push_back(254);
    word(8);
    return save;
}

Bytes read(const fs::path &path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}

int wmain(int argc, wchar_t **argv) {
    auto dir = fs::current_path() / ("dlc-test-" + std::to_string(GetCurrentProcessId()));
    if (!fs::create_directory(dir)) return 1;
    const auto file = dir / "1.save";
    const auto original = argc > 1 ? read(argv[1]) : fixture();
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char *>(original.data()), original.size());
    auto truncated = original;
    truncated.pop_back();
    try { dlc::merge(truncated); return 2; } catch (const std::runtime_error &) {}
    const bool changed = dlc::update(file);
    auto result = read(file);
    if (changed && read(dir / "1.save.TonkaPatch.bak") != original) return 3;
    if (argc == 1 && !changed) return 4;
    if (argc == 1 && (result[result.size() - 5] != 254 ||
        result[result.size() - 4] != 248)) return 7; // 8 + 209 records + 31 nested products.
    if (!std::equal(original.begin(), original.begin() + 616, result.begin())) return 5;
    if (dlc::update(file) || read(file) != result) return 6;
    const auto bin = dir / "bin";
    const auto connect = dir / "Ubisoft Connect/savegames";
    const auto steam = connect / "account-a/3619/1.save";
    const auto ubi = connect / "account-b/2688/1.save";
    const auto local = bin / "saves/3619/1.save";
    auto add = [&](const fs::path &path) {
        fs::create_directories(path.parent_path());
        fs::copy_file(file, path);
    };
    auto refuses = [&](const fs::path &path) {
        try { dlc::find_profile(bin, connect, path); }
        catch (const std::runtime_error &) { return true; }
        return false;
    };
    if (!refuses({})) return 8;
    add(steam);
    if (dlc::find_profile(bin, connect, {}) != steam || !refuses(ubi)) return 9;
    add(ubi);
    if (!refuses({}) || dlc::find_profile(bin, connect, ubi) != ubi) return 10;
    fs::remove(steam);
    if (dlc::find_profile(bin, connect, {}) != ubi) return 11;
    add(local);
    if (dlc::find_profile(bin, connect, {}) != local || dlc::find_profile(bin, connect, ubi) != ubi) return 12;
    fs::remove_all(bin);
    fs::remove_all(dir / "Ubisoft Connect");
    std::cout << original.size() << " -> " << result.size() << " bytes\n";
    if (argc > 1) std::cout << file << '\n';
    else {
        fs::remove(file);
        fs::remove(dir / "1.save.TonkaPatch.bak");
        fs::remove(dir);
    }
}
