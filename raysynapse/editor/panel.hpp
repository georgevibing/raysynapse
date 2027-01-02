#pragma once

#include "document.hpp"
#include <algorithm>
#include <optional>

namespace raysynapse::editor {
// Immediate-mode hosts keep only indices between input events. Resolve each
// slider against the active selection so changing a row never retains a pointer.
enum class Section { settings, material, softness };
inline std::optional<Slider> resolve(const Document& doc, Section group, size_t index, size_t selection = 0) {
    const auto& model = doc.bindings();
    switch (group) {
    case Section::settings:
        if (index < model.settings.size())
            return doc.setting(index);
        break;
    case Section::material:
        if (selection < model.materials.size() && index < doc.FACTORS.size())
            return doc.surface(selection, index);
        break;
    case Section::softness:
        if (selection < model.lights.size() && model.lights[selection].softness)
            return Slider{doc.SOFTNESS, *model.lights[selection].softness};
        break;
    }
    return std::nullopt;
}

// Reserve a navigation row only when the content exceeds the available rows.
struct Page {
    size_t first, end, number, count;
};
inline Page page(size_t items, size_t rows, size_t index) {
    if (items <= rows || rows < 2)
        return {0, items, 0, 1};
    const auto capacity = rows - 1;
    const auto count = 1 + (items - 1) / capacity;
    const auto number = index % count;
    const auto first = number * capacity;
    return {first, std::min(items, first + capacity), number, count};
}
} // namespace raysynapse::editor
