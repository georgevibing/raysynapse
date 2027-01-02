#pragma once
// Debug drawing of an optional module as lists of records and labels. ../src/sheet.ts passes them to `renderer.debug`.

#include "rows.hpp"

#include <raysynapse/render/debug-draw.hpp>

#include <string>
#include <vector>

namespace package {
class Sheet {
    raysynapse::render::DebugDraw draws;
    std::vector<raysynapse::render::DebugRecord> records;
    std::vector<raysynapse::render::DebugLabel> labels;
    Row row;

  public:
    // Returns a row with the address and number of the records and the number of labels, followed by the position,
    // size, colour and depth of each label.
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
