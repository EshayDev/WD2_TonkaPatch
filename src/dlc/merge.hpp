#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace dlc {
    using Bytes = std::vector<std::uint8_t>;
    // Returns an empty buffer if all entries are present. Throws on unknown formats.
    Bytes merge(const Bytes &save);
    bool update(const std::filesystem::path &file);
}
