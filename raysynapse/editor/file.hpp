#pragma once

#include "document.hpp"
#include <filesystem>
#include <fstream>

namespace raysynapse::editor {
inline std::string loadLookFile(const std::filesystem::path& path, Document& editor) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const std::streamoff size = input.tellg();
    if (!input || size < 0)
        return "Cannot open this look. Check the file and permissions.";
    if (size == 0 || size > static_cast<std::streamoff>(Document::MAX_BYTES))
        return "Choose a non-empty JSON look up to 256 KiB.";
    std::string json(static_cast<size_t>(size), '\0');
    input.seekg(0);
    if (!input.read(json.data(), size) || input.peek() != std::char_traits<char>::eof())
        return "Cannot read the complete look. Try again.";
    return editor.load(json);
}
} // namespace raysynapse::editor
