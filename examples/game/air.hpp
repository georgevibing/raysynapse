// SPDX-License-Identifier: MIT
// Evening air for Night Shift. Slow dust motes in the hall and the light haze
// that goes with them. Every size, colour and speed here belongs to this
// example. The engine supplies the field, the quad storage and the fog.
#pragma once

#include <raysynapse/render/camera.hpp>
#include <raysynapse/render/gameplay.hpp>
#include <raysynapse/render/scene.hpp>
#include <raysynapse/render/weather.hpp>

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace shift::air {
namespace render = raysynapse::render;
namespace weather = raysynapse::render::weather;

inline constexpr std::uint32_t moteSlots = 420; // Quads reserved once at load, 105 KiB of vertices.
inline constexpr float lensClear = .9f;         // Motes fade out within this many metres of a camera.

// Per-pixel haze for raysynapse::gpu::Lighting. About 6 % at 3 m and 20 % at 10 m.
inline constexpr glm::vec3 hazeColor{.15f, .115f, .078f};
inline constexpr float hazeDensity = .022f;

// White texels with a round alpha that reaches zero before the border, so
// neither filtering nor wrapping can show the edge of a quad. Full mip chain.
[[nodiscard]] inline render::Texture moteTexture() {
    unsigned size = 16;
    render::Texture t{"Night Shift mote", size, size, 0, render::Format::srgb8, {}};
    std::vector<float> alpha(std::size_t{size} * size);
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x) {
            const auto p = ((glm::vec2(float(x), float(y)) + .5f) / float(size) * 2.f - 1.f) * 1.1f;
            const float a = std::max(0.f, 1 - glm::dot(p, p));
            alpha[std::size_t{y} * size + x] = a * a;
        }
    for (;;) {
        ++t.levels;
        for (std::size_t i = 0; i < std::size_t{size} * size; ++i) {
            t.bytes.insert(t.bytes.end(), 3, std::uint8_t{255});
            t.bytes.push_back(static_cast<std::uint8_t>(alpha[i] * 255 + .5f));
        }
        if (size == 1)
            return t;
        const unsigned next = size / 2;
        for (unsigned y = 0; y < next; ++y)
            for (unsigned x = 0; x < next; ++x) {
                const std::size_t i = 2 * (std::size_t{y} * size + x);
                alpha[std::size_t{y} * next + x] =
                    .25f * (alpha[i] + alpha[i + 1] + alpha[i + size] + alpha[i + size + 1]);
            }
        size = next;
    }
}

// Unlit so the vertex colour shows. Double sided because the quads face the
// player while the security camera and Tally look at them from elsewhere.
[[nodiscard]] inline render::Material moteMaterial() {
    render::Material m;
    m.name = "Night Shift dust";
    m.blend = true;
    m.doubleSided = true;
    m.unlit = true;
    return m;
}

// Centre of the box the motes live in. It is fixed to the hall, so every
// camera sees the same air and walking never drags the dust along.
inline constexpr glm::vec3 moteCentre{0, 2.1f, 2.45f};

[[nodiscard]] inline weather::Field moteField() {
    weather::Field f;
    f.count = moteSlots;
    f.halfExtent = {6.4f, 2.f, 3.1f};
    f.velocity = {.018f, -.01f, .006f};
    f.velocityJitter = {.028f, .016f, .028f};
    f.sway = .06f;
    f.swayFrequency = .07f;
    f.minLifetime = 9;
    f.maxLifetime = 18;
    f.size = {.012f, .012f};
    f.sizeVariation = .5f;
    f.color = {1, .87f, .68f, .3f};
    f.brightnessVariation = .45f;
    f.fade = {.25f, .3f, .12f};
    f.seed = 2307;
    return f;
}

// The motes as one fixed draw. Attach after all static geometry and before
// the World, renderers and Device. While off it writes and uploads nothing.
class Dust {
    weather::Stage stage;
    weather::Field field = moteField();
    std::vector<weather::Sprite> sprites; // Allocated on first use, then reused.

  public:
    // Throws when the scene cannot hold the quads and leaves it unchanged.
    void attach(render::Scene& scene, std::uint32_t node, std::uint32_t material) {
        const std::array layers{weather::Layer{node, material, moteSlots, false}};
        stage = weather::Stage::attach(scene, layers);
    }
    [[nodiscard]] bool ready() const noexcept { return stage.size() > 0; }
    [[nodiscard]] const weather::Stage& quads() const noexcept { return stage; }

    // Call once per simulation step, before World::update. The motes are a pure
    // function of seconds. All views share the quads, which face the player.
    // lenses are the other camera positions to keep clear. Returns the motes
    // written and publishes at most one scene revision.
    std::uint32_t update(render::Scene& scene, bool on, double seconds, const render::Perspective& player,
                         std::span<const glm::vec3> lenses) {
        if (!ready())
            return 0;
        if (stage.enabled(0) != on)
            stage.enable(scene, 0, on);
        std::uint32_t written = 0;
        if (on) {
            sprites.clear();
            weather::evaluate(field, seconds, moteCentre, sprites);
            for (auto& s : sprites)
                for (const auto& lens : lenses)
                    s.color.a *= glm::smoothstep(0.f, lensClear, glm::distance(s.position, lens));
            written =
                stage.write(scene, 0, sprites, weather::View::from(player), {.nearFade = lensClear}).quads;
        }
        stage.publish(scene); // Does nothing unless a quad changed.
        return written;
    }
};
} // namespace shift::air
