#pragma once
#include "../render/frame.hpp"
#include "../render/material.hpp"
#include "../render/renderer.hpp"
#include <bit>
#include <cstdint>
#include <vector>

namespace raysynapse::gpu::detail {
// Previous parameters of draws whose host shader defines materialVertex (see
// shaders/material-vertex.slang). One per view, beside its renderer. Each frame the change
// of DrawStyle::parameters since the draw's last frame goes into the fourth row of
// Instance::previous, (dx, dy, dz, 1 + dw). The host vertex programs read it and restore the
// affine row. A restarted draw or a cut stores no change, so its last frame moves with the
// current parameters. Moving draws stay bounded shadow-page casters: their padded bounds
// decide which pages they touch, and prepareShadows adds revision(time) so those pages
// are drawn again whenever the time changes. Empty, and free, when no host shader moves vertices.
class VertexMotion {
    std::vector<std::uint8_t> moving; // By Quality::shaders index. 2 when it also moves clusters.
    std::vector<glm::vec4> last;      // By draw.
    std::vector<std::uint8_t> known;  // By draw. last holds the previous frame.
    std::vector<int> active;          // By draw. Moving shader index, or -1.

  public:
    void configure(std::vector<std::uint8_t> shaders, std::size_t draws) {
        moving = std::move(shaders);
        last.assign(moving.empty() ? 0 : draws, glm::vec4(0));
        known.assign(last.size(), 0);
        active.assign(last.size(), -1);
    }
    // After the scene grew. New draws start without history.
    void grow(std::size_t draws) {
        if (!moving.empty()) {
            last.resize(draws);
            known.resize(draws);
            active.resize(draws, -1);
        }
    }
    [[nodiscard]] const std::vector<std::uint8_t>& shaders() const noexcept { return moving; }
    [[nodiscard]] bool moves(int shader) const noexcept {
        return shader >= 0 && std::size_t(shader) < moving.size() && moving[std::size_t(shader)];
    }
    [[nodiscard]] bool movesClusters(int shader) const noexcept { return moves(shader) && moving[std::size_t(shader)] == 2; }
    // True when the draw ran a vertex function in the latest update.
    [[nodiscard]] bool moved(unsigned id) const noexcept { return id < active.size() && active[id] >= 0; }
    [[nodiscard]] bool switched(unsigned id, int shader) const noexcept {
        return id < active.size() && active[id] != (moves(shader) ? shader : -1);
    }
    // Added to shadows::State::revision of a moving draw. A new time changes the caster's
    // stamp, so only the shadow pages its padded bounds touch are drawn again.
    [[nodiscard]] static std::uint64_t revision(float time) noexcept {
        return std::uint64_t(std::bit_cast<std::uint32_t>(time)) << 32;
    }
    // True when the draw runs a vertex function. Call once per prepared draw.
    bool update(unsigned id, const render::Material& material, const render::DrawStyle& style, bool restart,
                render::Instance& instance) {
        if (!moves(material.shader)) {
            if (id < known.size()) {
                known[id] = 0;
                active[id] = -1;
            }
            return false;
        }
        active[id] = material.shader;
        const glm::vec4 change = restart || !known[id] ? glm::vec4(0) : style.parameters - last[id];
        last[id] = style.parameters;
        known[id] = 1;
        instance.previous[0][3] = change.x;
        instance.previous[1][3] = change.y;
        instance.previous[2][3] = change.z;
        instance.previous[3][3] = 1 + change.w;
        return true;
    }
};
} // namespace raysynapse::gpu::detail
