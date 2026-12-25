#pragma once
// What a small module draws to look inside it, handed over as lists. ../src/sheet.ts gives them to `renderer.debug`.

#include "rows.hpp"

#include <engine/render/debug-draw.hpp>

#include <string>
#include <vector>

namespace package {
class Sheet {
    engine::render::DebugDraw draws;
    std::vector<engine::render::DebugRecord> records;
    std::vector<engine::render::DebugLabel> labels;
    Row row;

  public:
    // Where the records are, how many there are, and then each label: position, size, colour and depth.
    template <class F> std::uintptr_t draw(F&& all) {
        draws.clear();
        all(draws);
        draws.take(records, labels);
        row.start().add(reinterpret_cast<std::uintptr_t>(records.data()), records.size(), labels.size());
        for (const auto& label : labels)
            row.add(label.position).add(label.size, label.color.r, label.color.g, label.color.b, label.color.a, label.depth);
        return row.at();
    }
    [[nodiscard]] std::string words(unsigned index) const { return index < labels.size() ? labels[index].text : std::string(); }
};
inline Sheet sheet;
} // namespace package
