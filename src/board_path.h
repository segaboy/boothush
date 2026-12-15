#pragma once

#include <filesystem>
#include <string>

namespace boothush::board {
// The command dispatcher, machine descriptions and public API all pass UTF-8.
// Narrow filesystem constructors on Windows use the local legacy code page.
inline std::filesystem::path board_path_utf8(const std::string &name) {
    return std::filesystem::path(std::u8string(name.begin(), name.end()));
}
inline std::string board_path_text(const std::filesystem::path &name) {
    const auto bytes = name.u8string();
    return {bytes.begin(), bytes.end()};
}
} // namespace boothush::board
