#include "merge.hpp"
#include "data.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <Windows.h>

namespace {
    using namespace dlc;
    using Id = std::uint32_t;
    constexpr size_t header = 616;
    constexpr size_t max_bytes = 4 * 1024 * 1024;

    void require(bool valid) {
        if (!valid) throw std::runtime_error("Unexpected 1.save structure");
    }

    template<typename T> Bytes scalar(T value) {
        Bytes bytes(sizeof value);
        std::memcpy(bytes.data(), &value, sizeof value);
        return bytes;
    }

    Bytes text(std::string value) {
        value.push_back(0);
        return {value.begin(), value.end()};
    }

    struct Node {
        Id name {};
        std::vector<std::pair<Id, Bytes>> fields;
        std::vector<Node> children;
        Id index = UINT32_MAX;
        bool reference {};

        Node &child(Id key) {
            Node *match = nullptr;
            for (auto &node : children) {
                if (node.name != key) continue;
                require(!match && !node.reference);
                match = &node;
            }
            require(match != nullptr);
            return *match;
        }

        const Bytes &field(Id key) const {
            for (const auto &[id, value] : fields)
                if (id == key) return value;
            throw std::runtime_error("Missing DLC field");
        }
    };

    // nbCF v3 stores node references as preorder indices, but field references
    // as backward byte distances. Resolve the latter before moving any nodes.
    struct Reader {
        const Bytes &in;
        size_t pos {};
        Id objects {}, edges {};
        std::unordered_map<size_t, Bytes> values;
        size_t expanded {};

        Id word() {
            require(pos + 4 <= in.size());
            Id value;
            std::memcpy(&value, in.data() + pos, 4);
            pos += 4;
            return value;
        }

        Id count(bool &ref) {
            require(pos < in.size());
            const auto tag = in[pos++];
            ref = tag == 254;
            return tag < 254 ? tag : word();
        }

        Node read(unsigned depth = 0) {
            require(depth < 48);
            Node n;
            const auto children = count(n.reference);
            if (n.reference) {
                require(children < objects);
                n.index = children;
                return n;
            }
            require(children <= 65536 && objects < 65536 && edges <= 65536 - children);
            edges += children;
            n.index = objects++;
            n.name = word();
            bool ref {};
            const auto fields = count(ref);
            require(!ref && fields <= 65536);
            for (Id i = 0; i < fields; ++i) {
                const auto key = word();
                const auto start = pos;
                const auto size = count(ref);
                Bytes value;
                if (ref) {
                    require(size <= start && values.contains(start - size));
                    value = values.at(start - size);
                } else {
                    require(size <= in.size() - pos);
                    value.assign(in.data() + pos, in.data() + pos + size);
                    pos += size;
                }
                expanded += value.size();
                require(expanded <= max_bytes);
                values.emplace(start, value);
                n.fields.emplace_back(key, std::move(value));
            }
            for (Id i = 0; i < children; ++i) n.children.push_back(read(depth + 1));
            return n;
        }

        Node parse() {
            require(in.size() >= header + 16 && in.size() <= max_bytes && word() == 0x224);
            pos = header;
            require(word() == 0x4643626E && word() == 3);
            const auto nodes = word();
            const auto links = word();
            auto root = read();
            require(root.name == 0x52CA467A && pos == in.size() && objects == nodes && edges == links);
            return root;
        }
    };

    struct Writer {
        Bytes out;
        std::vector<Id> indices;
        Id objects {}, edges {};
        void word(Id value) {
            const auto bytes = scalar(value);
            out.insert(out.end(), bytes.begin(), bytes.end());
        }
        void count(size_t n) {
            if (n >= 254) {
                out.push_back(255);
                word(static_cast<Id>(n));
            } else out.push_back(static_cast<std::uint8_t>(n));
        }
        void write(const Node &n) {
            if (n.reference) {
                out.push_back(254);
                word(indices.at(n.index));
                return;
            }
            if (n.index != UINT32_MAX) {
                require(indices.size() == n.index);
                indices.push_back(objects);
            }
            ++objects;
            edges += static_cast<Id>(n.children.size());
            count(n.children.size());
            word(n.name);
            count(n.fields.size());
            for (const auto &[key, value] : n.fields) {
                word(key);
                count(value.size());
                out.insert(out.end(), value.begin(), value.end());
            }
            for (const auto &child : n.children) write(child);
        }
    };

    void append(Node &list, Bytes value) {
        for (const auto &item : list.children) {
            require(!item.reference && item.name == list.name);
            if (item.field(list.name) == value) return;
        }
        list.children.push_back(Node{list.name, {{list.name, std::move(value)}}, {}});
    }

    bool add_missing(Node &root) {
        auto &dlc = root.child(0xD83E3350).child(0xC6B2CD1B);
        auto &items = dlc.child(0xF5DD53D2);
        auto &extras = dlc.child(0x6FFA4737);
        auto &products = dlc.child(0x36AABAD5);
        auto &owned = dlc.child(0xCE569FB2);
        auto &installed = dlc.child(0x08B218FE);
        auto total = [&] {
            return items.children.size() + extras.children.size() + products.children.size() +
                   owned.children.size() + installed.children.size();
        };
        const auto before = total();
        for (auto id : data::items) append(items, scalar(id));
        for (auto id : data::extras) append(extras, scalar(id));
        for (auto [name, id] : data::products) {
            const auto key = text(name);
            const auto number = scalar(id);
            const auto found = std::ranges::any_of(products.children, [&](Node &entry) {
                require(entry.name == products.name);
                auto &product = entry.child(products.name);
                return product.field(0x53D9428C) == key || product.field(0x08BF1C57) == number;
            });
            if (!found) {
                Node product{products.name, {{0x53D9428C, key}, {0x08BF1C57, number}}, {}};
                products.children.push_back(Node{products.name, {}, {std::move(product)}});
            }
        }
        for (auto id : data::owned) append(owned, text(std::to_string(id)));
        for (auto id : data::installed) append(installed, text(std::to_string(id)));
        return total() != before;
    }
}

dlc::Bytes dlc::merge(const Bytes &save) {
    auto root = Reader{save, 0, 0, 0, {}}.parse();
    if (!add_missing(root)) return {};
    Writer writer{{save.begin(), save.begin() + header + 16}, {}};
    writer.write(root);
    std::memcpy(writer.out.data() + header + 8, &writer.objects, 4);
    std::memcpy(writer.out.data() + header + 12, &writer.edges, 4);
    auto check = Reader{writer.out, 0, 0, 0, {}}.parse();
    require(!add_missing(check));
    return std::move(writer.out);
}

bool dlc::update(const std::filesystem::path &file) {
    namespace fs = std::filesystem;
    auto read = [&] {
        std::ifstream input(file, std::ios::binary | std::ios::ate);
        if (!input) throw std::runtime_error("Cannot open 1.save");
        const auto size = input.tellg();
        require(size > 0 && size <= static_cast<std::streamoff>(max_bytes));
        Bytes bytes(static_cast<size_t>(size));
        require(bool(input.seekg(0).read(reinterpret_cast<char *>(bytes.data()), size)));
        return bytes;
    };
    const auto original = read();
    const auto merged = merge(original);
    if (merged.empty()) return false;

    // Never overwrite an earlier backup. Stage on the same volume and only
    // replace the profile if it still matches the snapshot we parsed.
    auto backup = file;
    backup += L".tonka";
    if (fs::exists(backup)) {
        backup = file;
        backup += L"." + std::to_wstring(GetTickCount64()) + L".tonka";
    }
    if (!CopyFileW(file.c_str(), backup.c_str(), TRUE))
        throw std::runtime_error("Cannot back up 1.save");
    auto temp = file;
    temp += L".tmp";
    HANDLE output = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot stage 1.save");
    DWORD written {};
    const bool ok = WriteFile(output, merged.data(), static_cast<DWORD>(merged.size()), &written, nullptr)
                    && written == merged.size() && FlushFileBuffers(output);
    CloseHandle(output);
    try {
        if (!ok || read() != original ||
            !ReplaceFileW(file.c_str(), temp.c_str(), nullptr, 0, nullptr, nullptr))
            throw std::runtime_error("Cannot safely replace 1.save");
    } catch (...) {
        DeleteFileW(temp.c_str());
        throw;
    }
    return true;
}
