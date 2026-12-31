// SPDX-License-Identifier: MIT
#pragma once
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace hardware {
// The check copies only the two programs of the triangle beside this one, so it brings the third with it.
inline std::filesystem::path packed(const std::filesystem::path& folder) {
    static constexpr unsigned char code[]{
#include "pack.inc"
    };
    std::ofstream file(folder / PACK, std::ios::binary);
    file.write(reinterpret_cast<const char*>(code), sizeof(code));
    file.close();
    if (!file)
        throw std::runtime_error("Cannot write " PACK);
    return folder;
}
} // namespace hardware
