#include "hooks/collectibles.hpp"

#include <cstdint>
#include <cwchar>

#include <algorithm>
#include <mutex>
#include <safetyhook.hpp>
#include <utility>

#include "logger.hpp"

#include "win32/image.hpp"

namespace {
    using Id      = std::uint64_t;
    using Address = std::uintptr_t;
    enum class Category {
        MoneyBags,
        ResearchPoints,
        KeyData,
        PaintJobs,
        ClothingItems,
        GnomeOutfit,
        UniqueVehicles
    };
    enum class Icon { BrownPaperBag, SportBag, SprayCan, ClothBox, Research, KeyData, Vehicle };

    struct Location {
        Id       id;
        Category category;
        Icon     icon;
        float    x, y, z;
    };

    constexpr Location locations[] {
#include "collectibles_data.inc"
    };
    static_assert(std::size(locations) == 353);

    // CDiscoverySettings handles, in Icon order. Gnomes share the clothing icon.
    constexpr Id handles[] {0x8000000328EAEA42,
                            0x8000000328EAEA44,
                            0x8000000328EAEA41,
                            0x8000000328EAEA43,
                            0x8000000328EAEA1E,
                            0x8000000328EAEA1C,
                            0x8000000328EB0AD3};

    enum State : std::uint8_t { hidden = 1, teased, revealed, collected };

    struct Entry {
        Id            id;
        Address       icon;
        float         x, y, z;
        State         state;
        std::uint8_t  flags {};
        std::uint16_t padding {};
        std::uint32_t link {0xFFFFFFFF};
        std::uint32_t reserved {};
    };
    static_assert(sizeof(Entry) == 0x28 && offsetof(Entry, state) == 0x1C);

    struct Node {
        std::byte header[0x20];
        Entry     entry;
        void     *marker;
    };
    static_assert(offsetof(Node, marker) == 0x48);

    struct Entries {
        Address       reserved;
        Entry        *data;
        std::uint32_t capacity, count;
    };

    struct Engine {
        void (*load)(Address, Entries *);
        Node **(*find)(Address, Node **, const Id *);
        void (*create_markers)(Address);
        void (*release)(void *);
        void (*clear)(void **);
    };

    Engine              game {};
    Address             base {};
    hooks::Collectibles options {};
    SafetyHookMid settings_created, settings_destroyed, pickups_created, pickups_destroyed, update;

    template<typename T>
    auto field(Address object, std::size_t offset) noexcept -> T {
        return *reinterpret_cast<const T *>(object + offset);
    }

    // Database handles are populated after construction. Retain only live objects,
    // then resolve the handles at world update instead of scanning the process heap.
    std::mutex               database;
    std::array<Address, 256> settings {}; // 81 in the stock database
    Address                  pickups {};

    void add_settings(SafetyHookContext &ctx) {
        std::lock_guard lock(database);
        if (auto slot = std::ranges::find(settings, 0); slot != settings.end()) {
            *slot = ctx.rbx;
        }
    }

    void remove_settings(SafetyHookContext &ctx) {
        std::lock_guard lock(database);
        std::ranges::replace(settings, ctx.rcx, Address {});
    }

    void add_pickups(SafetyHookContext &ctx) {
        std::lock_guard lock(database);
        pickups = ctx.rsi;
    }

    void remove_pickups(SafetyHookContext &ctx) {
        std::lock_guard lock(database);
        if (pickups == ctx.rcx) {
            pickups = 0;
        }
    }

    struct Snapshot {
        std::array<Address, std::size(handles)> icons {};
        std::array<bool, std::size(locations)>  taken {};
    };

    auto snapshot() -> Snapshot {
        Snapshot        result {};
        std::lock_guard lock(database);
        for (auto object : settings) {
            if (!object || field<Address>(object, 0) != base + 0x3767C30) {
                continue;
            }
            const auto handle = field<Id>(object, 8);
            for (std::size_t i = 0; i < std::size(handles); ++i) {
                if (handle == handles[i]) {
                    result.icons[i] = field<Address>(object, 0x48);
                }
            }
        }

        // The sorted pickup list is recreated per save. The game doesn't mark
        // gnome discoveries complete, so check actual pickups, never proximity.
        if (pickups && field<Address>(pickups, 0) == base + 0x3731320) {
            const auto *ids   = field<const Id *>(pickups, 0x248);
            const auto  count = field<std::uint32_t>(pickups, 0x254) & 0x7FFFFFFFu;
            if (ids && count && count <= field<std::uint32_t>(pickups, 0x250) && count <= 100000) {
                for (std::size_t i = 0; i < std::size(locations); ++i) {
                    if (locations[i].category == Category::GnomeOutfit) {
                        result.taken[i] = std::binary_search(ids, ids + count, locations[i].id);
                    }
                }
            }
        }
        return result;
    }

    void reveal(Address manager, const Snapshot &data) {
        const auto    table = manager + 0x58;
        Entry         pending[std::size(locations)];
        std::uint32_t count {};
        bool          refresh {};
        for (std::size_t i = 0; i < std::size(locations); ++i) {
            const auto &item = locations[i];
            if (!options.enabled[std::to_underlying(item.category)]) {
                continue;
            }
            const auto icon = data.icons[std::to_underlying(item.icon)];
            Node      *node {};
            game.find(table, &node, &item.id);
            if (reinterpret_cast<Address>(node) == table) {
                if (icon && !data.taken[i]) {
                    pending[count++] = {item.id, icon, item.x, item.y, item.z, revealed};
                }
                continue;
            }
            if (!node || node->entry.id != item.id || node->entry.state == collected) {
                continue;
            }
            auto &entry = node->entry;
            if (data.taken[i]) {
                if (node->marker) {
                    game.release(node->marker);
                    game.clear(&node->marker);
                }
                entry.icon  = 0;
                entry.state = collected;
            } else if (icon && (entry.state == hidden || entry.state == teased)) {
                entry.icon  = icon;
                entry.state = revealed;
                refresh     = true;
            } else if (item.category == Category::UniqueVehicles && entry.state == revealed &&
                       entry.icon && !node->marker) {
                // Streaming out the vehicle releases its marker but keeps its discovery.
                refresh = true;
            }
        }
        if (count) {
            Entries entries {0, pending, count, count};
            game.load(manager, &entries);
        }
        if (count || refresh) {
            game.create_markers(manager);
        }
    }

    void on_update(SafetyHookContext &ctx) {
        // Run on the discovery thread after its active-world check, before it
        // iterates FSMs. +0x48 is set at marker creation and reset on teardown.
        static ULONGLONG next {};
        const auto       now = GetTickCount64();
        if (now < next || ctx.rdi != field<Address>(base, 0x3FE50A8) || !ctx.rdi ||
            !field<std::uint8_t>(ctx.rdi, 0x48)) {
            return;
        }
        next = now + 1000;
        reveal(ctx.rdi, snapshot());
    }

    auto install_hooks(HMODULE engine, bool gnomes) -> bool {
        struct Site {
            DWORD         rva;
            unsigned char bytes[8];
        };
        constexpr Site steam[] {
            {0x5E7F986, {0x48, 0x89, 0xD8, 0x48, 0x83, 0xC4, 0x20, 0x5B}},
            {0x5E86928, {0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8D, 0x05}},
            {0x5EC4650, {0x48, 0x89, 0xF9, 0xE8, 0x27, 0x14, 0x00, 0x00}},
            {0x5EB15D6, {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74}},
            {0x6FEEB8B, {0x48, 0x8B, 0x41, 0x10, 0x45, 0x31, 0xC9, 0x48}},
            {0x5E9FE4A, {0x53, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x48}},
            {0x5D30E5A, {0x48, 0x89, 0xF0, 0x49, 0x8B, 0x73, 0x20, 0x4C}},
            {0x5D340E9, {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74}},
            {0x55F751D, {0x53, 0x48, 0x83, 0xEC, 0x20, 0x80, 0x79, 0x30}},
            {0x56327EF, {0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x89, 0xCB}},
        };
        constexpr Site ubisoft[] {
            {0x11744BF, {0x48, 0x8B, 0xC3, 0x48, 0x83, 0xC4, 0x20, 0x5B}},
            {0x117B254, {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8D}},
            {0x11B5A7F, {0x48, 0x8B, 0xCF, 0xE8, 0xCD, 0x13, 0x00, 0x00}},
            {0x11A3374, {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74}},
            {0x2201068, {0x48, 0x8B, 0x41, 0x10, 0x45, 0x33, 0xC9, 0x48}},
            {0x1193954, {0x40, 0x53, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x20}},
            {0x1039BB5, {0x48, 0x8B, 0xC6, 0x49, 0x8B, 0x73, 0x20, 0x49}},
            {0x103C2E4, {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74}},
            {0xBDE174, {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x80, 0x79}},
            {0xC17094, {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B}},
        };
        const auto &sites = win32::ubisoft(engine) ? ubisoft : steam;
        for (const auto &site : sites) {
            if (std::memcmp(reinterpret_cast<void *>(base + site.rva),
                            site.bytes,
                            sizeof(site.bytes))) {
                return false;
            }
        }
        const auto &[settings_ctor, settings_dtor, tick, load, find, create,
                     pickups_ctor, pickups_dtor, release, clear] = sites;
        game               = {reinterpret_cast<decltype(game.load)>(base + load.rva),
                              reinterpret_cast<decltype(game.find)>(base + find.rva),
                              reinterpret_cast<decltype(game.create_markers)>(base + create.rva),
                              reinterpret_cast<decltype(game.release)>(base + release.rva),
                              reinterpret_cast<decltype(game.clear)>(base + clear.rva)};
        settings_created   = safetyhook::create_mid(base + settings_ctor.rva, add_settings);
        settings_destroyed = safetyhook::create_mid(base + settings_dtor.rva, remove_settings);
        if (gnomes) {
            pickups_created   = safetyhook::create_mid(base + pickups_ctor.rva, add_pickups);
            pickups_destroyed = safetyhook::create_mid(base + pickups_dtor.rva, remove_pickups);
        }
        if (settings_created && settings_destroyed &&
            (!gnomes || (pickups_created && pickups_destroyed))) {
            update = safetyhook::create_mid(base + tick.rva, on_update);
        }
        if (!update) {
            settings_created.reset();
            settings_destroyed.reset();
            pickups_created.reset();
            pickups_destroyed.reset();
            return false;
        }
        return true;
    }
} // namespace

auto hooks::read_collectibles(const wchar_t *path) noexcept -> Collectibles {
    constexpr const wchar_t *keys[] {L"MoneyBags",
                                     L"ResearchPoints",
                                     L"KeyData",
                                     L"PaintJobs",
                                     L"ClothingItems",
                                     L"GnomeOutfit",
                                     L"UniqueVehicles"};
    Collectibles             result {};
    static_assert(std::size(keys) == result.enabled.size());
    for (std::size_t i = 0; i < std::size(keys); ++i) {
        wchar_t value[16] {};
        GetPrivateProfileStringW(L"Collectibles Reveal",
                                 keys[i],
                                 L"false",
                                 value,
                                 _countof(value),
                                 path);
        result.enabled[i] = !_wcsicmp(value, L"true") || !std::wcscmp(value, L"1");
    }
    return result;
}

void hooks::install_collectibles(HMODULE engine, const Collectibles &config) noexcept {
    if (!config.any() || update) {
        return;
    }
    options = config;
    base    = reinterpret_cast<Address>(engine);
    if (!win32::supported_engine(engine) ||
        !install_hooks(engine, options.enabled[std::to_underlying(Category::GnomeOutfit)])) {
        log::get()->warn("Could not install collectible map hooks. Skipping reveal.");
        return;
    }
    log::get()->info("Collectible map hooks installed");
}
