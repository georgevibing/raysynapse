#pragma once

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace raysynapse::render {
// Append-only coverage image shared by a glyph cache and the HUD backends. A cache
// starts a new sheet instead of moving or overwriting glyphs, so a HUD that holds an
// older one still draws the right text.
struct GlyphSheet {
    static constexpr unsigned minSize = 256, maxSize = 4096;
    struct Rect {
        unsigned x, y, width, height;
    };
    unsigned size = 0;                  // Square, a power of two.
    std::vector<std::uint8_t> coverage; // size * size, row-major from the top left.
    std::vector<Rect> writes;           // One entry per added glyph, in order.

    [[nodiscard]] bool valid() const noexcept {
        return size >= minSize && size <= maxSize && (size & (size - 1)) == 0 &&
               coverage.size() == std::size_t(size) * size;
    }
};

// Pixels relative to the text origin, and the matching sheet region in [0, 1].
struct GlyphQuad {
    glm::vec4 rect, uv;
};
} // namespace raysynapse::render
