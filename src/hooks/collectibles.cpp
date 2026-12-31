#include "hooks/collectibles.hpp"

#include <cstdint>
#include <cwchar>

#include <algorithm>
#include <mutex>
#include <safetyhook.hpp>
#include <utility>

#include "game/world_sites.hpp"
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

    Engine              api {};
    Address             settings_table {}, pickups_table {};
    const Address      *active_manager {};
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
            if (!object || field<Address>(object, 0) != settings_table) {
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
        if (pickups && field<Address>(pickups, 0) == pickups_table) {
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
            api.find(table, &node, &item.id);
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
                    api.release(node->marker);
                    api.clear(&node->marker);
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
            api.load(manager, &entries);
        }
        if (count || refresh) {
            api.create_markers(manager);
        }
    }

    void on_update(SafetyHookContext &ctx) {
        // Run on the discovery thread after its active-world check, before it
        // iterates FSMs. +0x48 is set at marker creation and reset on teardown.
        static ULONGLONG next {};
        const auto       now = GetTickCount64();
        if (now < next || ctx.rdi != *active_manager || !ctx.rdi ||
            !field<std::uint8_t>(ctx.rdi, 0x48)) {
            return;
        }
        next = now + 1000;
        reveal(ctx.rdi, snapshot());
    }

    auto install_hooks(HMODULE engine, bool gnomes) -> bool {
        auto *settings_ctor = game::find(engine, game::settings_created);
        const bool ubi = !settings_ctor;
        if (ubi) settings_ctor = game::find(engine, game::settings_created_ubi);
        auto *settings_dtor = game::find(engine, ubi ? game::settings_destroyed_ubi : game::settings_destroyed);
        auto *tick = game::find(engine, game::discovery_tick);
        auto *load = game::find(engine, game::discovery_load);
        auto *find = game::find(engine, game::discovery_find);
        auto *create = game::find(engine, ubi ? game::markers_create_ubi : game::markers_create);
        auto *pickups_ctor = game::find(engine, game::pickups_created);
        auto *pickups_dtor = game::find(engine, game::pickups_destroyed);
        auto *release = game::find(engine, ubi ? game::marker_release_ubi : game::marker_release);
        auto *clear = game::find(engine, ubi ? game::marker_clear_ubi : game::marker_clear);
        auto *manager = game::find(engine, game::discovery_manager);
        if (!settings_ctor || !settings_dtor || !tick || !load || !find || !create ||
            !pickups_ctor || !pickups_dtor || !release || !clear || !manager) {
            return false;
        }
        // Both settings methods install the same vtable. The pickups destructor
        // installs the primary table before the secondary one at this + 0x60.
        auto *settings_vft = game::world_relative(settings_ctor - 31);
        auto *pickups_vft = game::world_relative(pickups_dtor + 30);
        active_manager = reinterpret_cast<const Address *>(game::world_relative(manager));
        if (settings_vft != game::world_relative(settings_dtor + (ubi ? 9 : 8)) ||
            !win32::readable(settings_vft, sizeof(Address)) ||
            !win32::readable(pickups_vft, sizeof(Address)) ||
            !win32::readable(active_manager, sizeof(Address))) {
            return false;
        }
        settings_table = reinterpret_cast<Address>(settings_vft);
        pickups_table  = reinterpret_cast<Address>(pickups_vft);
        api               = {reinterpret_cast<decltype(api.load)>(load),
                              reinterpret_cast<decltype(api.find)>(find),
                              reinterpret_cast<decltype(api.create_markers)>(create),
                              reinterpret_cast<decltype(api.release)>(release),
                              reinterpret_cast<decltype(api.clear)>(clear)};
        settings_created   = safetyhook::create_mid(settings_ctor, add_settings);
        settings_destroyed = safetyhook::create_mid(settings_dtor, remove_settings);
        if (gnomes) {
            pickups_created   = safetyhook::create_mid(pickups_ctor, add_pickups);
            pickups_destroyed = safetyhook::create_mid(pickups_dtor, remove_pickups);
        }
        if (settings_created && settings_destroyed &&
            (!gnomes || (pickups_created && pickups_destroyed))) {
            update = safetyhook::create_mid(tick, on_update);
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
    if (!install_hooks(engine, options.enabled[std::to_underlying(Category::GnomeOutfit)])) {
        log::get()->warn("Could not install collectible map hooks. Skipping reveal.");
        return;
    }
    log::get()->info("Collectible map hooks installed");
}
