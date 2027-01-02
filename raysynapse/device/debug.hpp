#pragma once

// Draws render::DebugLines through a Hud. CPU only. See docs/draw-tools.md.

#include "../render/debug.hpp"
#include "hud.hpp"

#include <algorithm>
#include <cstdint>

namespace raysynapse::gpu {
// Add lines seen by `camera` over the part of the window showing its image.
// Pass the camera given to prepare() and the rectangle given to Hud::target.
// Call it after drawing that target and before any panel that should cover the
// lines. The budget shrinks to the space left in the Hud, so a full Hud reports
// dropped lines and keeps its existing quads. An active Hud clip also applies,
// and quads it removes still count in the returned statistics.
inline render::DebugStats drawDebug(Hud& hud, const render::DebugLines& lines,
                                    const render::Perspective& camera, glm::vec4 viewport,
                                    render::DebugOptions options = {}) {
    const auto room = Hud::capacity - (std::min)(Hud::capacity, hud.size());
    options.maxQuads = (std::min)(options.maxQuads, static_cast<std::uint32_t>(room));
    return lines.draw(
        camera, viewport, [&](glm::vec4 rect, glm::vec4 color) { hud.rect(rect, color); }, options);
}
} // namespace raysynapse::gpu
