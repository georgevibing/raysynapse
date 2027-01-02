// SPDX-License-Identifier: MIT
// Night Shift's colour maps. Keep the pack's normal maps and physical finishes.
#pragma once

#include <raysynapse/render/append.hpp>

#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace shift::surfaces {
namespace render = raysynapse::render;

#ifdef SHIFT_SURFACES
enum Tile { marble, travertine, walnut, brass };

#ifdef SHIFT_BAKED_SURFACES
// The web build stages the same nine levels before linking. Never silently
// display an older, unprepared map if the player and package get mixed.
inline void install(render::Texture& map, Tile) {
    if (map.width != 256 || map.height != 256 || map.levels != 9 || map.format != render::Format::srgb8)
        throw std::runtime_error("Expected baked station surfaces. Rebuild and reload the web player.");
}
#else
// Each material has a 256-entry sRGB palette and one index per texel, including
// every mip through 1x1. Expand directly into the scene's existing upload slot.
inline void install(render::Texture& map, Tile tile) {
    static constexpr std::uint8_t data[]{
#include "shift-surfaces.inc"
    };
    constexpr unsigned edge = 256, count = (4 * edge * edge - 1) / 3, stride = 768 + count;
    static_assert(sizeof(data) == 4 * stride);
    const auto* palette = data + unsigned(tile) * stride;
    const auto* indices = palette + 768;
    render::Texture image{map.name, edge, edge, 9, render::Format::srgb8, {}};
    image.bytes.resize(4 * count);
    for (unsigned i = 0; i < count; ++i) {
        std::copy_n(palette + 3 * indices[i], 3, image.bytes.data() + 4 * i);
        image.bytes[4 * i + 3] = 255;
    }
    map = std::move(image);
}
#endif

inline void apply(render::Scene& scene, const render::StaticRange& props) {
    // The exported hall has one dedicated albedo per finish. Skip missing
    // or shared maps, so a custom pack retains unrelated bindings.
    const auto materials = std::span(scene.materials).first(props.firstMaterial);
    std::vector<unsigned> users(props.firstTexture);
    for (const auto& m : materials)
        for (const int slot : {m.albedo, m.normal, m.orm})
            if (slot >= 0 && std::uint32_t(slot) < users.size())
                ++users[slot];
    const render::Material* green = nullptr;
    const render::Material* stone = nullptr;
    for (auto& m : materials) {
        if (m.albedo < 0 || std::uint32_t(m.albedo) >= users.size() || users[m.albedo] != 1)
            continue;
        auto& map = scene.textures[m.albedo];
        if (m.name == "Green marble") {
            install(map, marble);
            green = &m;
        } else if (m.name == "Walnut") {
            install(map, walnut);
        } else if (m.name == "Brushed brass") {
            install(map, brass);
        } else if (m.name.starts_with("Terrazzo ") && m.name.size() == 10 &&
                   m.name.back() >= '0' && m.name.back() <= '3') {
            install(map, travertine);
            m.base = glm::vec4(glm::vec3(.73f + .09f * float(m.name.back() - '0')), m.base.a);
            stone = &m;
        }
    }

    // The extended platform uses boxes of different sizes. Project onto each
    // face's own tangent axes at the same 85 cm repeat as the packed floor.
    for (const auto& d : std::span(scene.draws).subspan(props.firstDraw, props.drawCount)) {
        auto& m = scene.materials[d.material];
        const auto* source = m.name == "Platform verde" ? green : m.name == "Platform ash" ? stone : nullptr;
        if (!source)
            continue;
        m.albedo = source->albedo;
        m.normal = source->normal;
        m.base = source->base;
        for (auto i : std::span(scene.indices).subspan(d.firstIndex, d.indexCount)) {
            auto& v = scene.vertices[i];
            const glm::vec3 t(v.tangent), b = glm::cross(v.normal, t) * v.tangent.w;
            v.uv = glm::vec2(glm::dot(v.position, t), glm::dot(v.position, b)) / .85f;
        }
    }
}
#else
// Header-only consumers and GAME_SURFACES=OFF keep the original materials.
inline void apply(render::Scene&, const render::StaticRange&) {}
#endif
} // namespace shift::surfaces
