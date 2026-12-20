// SPDX-License-Identifier: MIT
// Synthetic counterpart of ../light-room/room.json. The reference is rendered in
// Cycles from Blender geometry. This side builds primitives without the importer.
#pragma once

#include <engine/device/pipeline.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>
#include <array>

namespace roomcheck {
using namespace engine;
using glm::vec3;
inline constexpr unsigned width = 320, height = 180;

struct Room {
    render::Scene scene;
    std::array<unsigned, 3> divider{};
    unsigned block = 0, emitter = 0;

    static glm::mat4 at(vec3 p) { return glm::translate(glm::mat4(1), p); }
    static glm::mat4 shortBlock(float phase) {
        return glm::rotate(at(vec3(1.24f, .64f, .64f) + phase * vec3(.52f, 0, -1.65f)),
                           glm::radians(25.f), vec3(0, 1, 0));
    }
    static glm::mat4 lamp(float phase) {
        return glm::rotate(at({1.4f * phase, 3.98f, 0}), glm::radians(90.f), vec3(1, 0, 0));
    }
    Room() {
        render::MeshBuilder b;
        const auto white = b.material({.name = "White", .base = {.72f, .72f, .72f, 1}, .roughness = 1});
        const auto red = b.material({.name = "Red", .base = {.65f, .035f, .025f, 1}, .roughness = 1});
        const auto green = b.material({.name = "Green", .base = {.04f, .52f, .06f, 1}, .roughness = 1});
        const auto panel = b.material({.name = "Panel", .base = {0, 0, 0, 1}, .emissive = vec3(12)});
        const auto box = [&](auto material, vec3 centre, vec3 size) {
            return unsigned(b.mesh(b.geometry(render::box(size.x, size.y, size.z)), material, at(centre)).index());
        };
        box(white, {0, -.05f, 0}, {6, .1f, 6});
        box(white, {0, 4.05f, 0}, {6, .1f, 6});
        box(red, {-3.05f, 2, 0}, {.1f, 4, 6});
        box(green, {3.05f, 2, 0}, {.1f, 4, 6});
        divider = {box(white, {-1.8f, 2, -3.03f}, {2.4f, 4, .06f}),
                   box(white, {1.8f, 2, -3.03f}, {2.4f, 4, .06f}),
                   box(white, {0, 3.175f, -3.03f}, {1.2f, 1.65f, .06f})};
        box(white, {0, -.05f, -3.03f}, {6, .1f, .06f});
        box(white, {0, -.05f, -4.53f}, {6, .1f, 2.94f});
        box(white, {0, 4.05f, -4.53f}, {6, .1f, 2.94f});
        box(white, {0, 2, -6.05f}, {6, 4, .1f});
        for (const float x : {-3.05f, 3.05f})
            box(white, {x, 2, -4.53f}, {.1f, 4, 2.94f});
        b.mesh(b.geometry(render::box(1.48f, 2.56f, 1.48f)), white,
               glm::rotate(at({-1.26f, 1.28f, -.75f}), glm::radians(-25.f), vec3(0, 1, 0)));
        block = unsigned(b.mesh(b.geometry(render::box(1.44f, 1.28f, 1.44f)), white, shortBlock(0)).index());
        b.mesh(b.geometry(render::sphere(.53f, 48, 24)), white, at({-.59f, .53f, 1.53f}));
        emitter = unsigned(b.mesh(b.geometry(render::plane(1.6f, 1.4f)), panel, lamp(0)).index());
        scene = b.finish();
    }

    void move(float blockPhase, float lightPhase, bool removeWall = false) {
        scene.nodes[block].local = shortBlock(blockPhase);
        scene.nodes[emitter].local = lamp(lightPhase);
        for (const auto i : divider)
            scene.nodes[i].visible = !removeWall;
        scene.updateWorld();
    }
};

inline render::Perspective camera(bool doorway = false, float shift = 0) {
    const vec3 eye(.13f, 1.55f, -4.9f);
    if (doorway)
        return {eye, glm::normalize(vec3(0, .18f, -3.35f) - eye), glm::radians(70.f), 16.f / 9, .03f, 60};
    return {{shift, 2, 8.35f}, {0, 0, -1}, glm::radians(45.f), 16.f / 9, .03f, 60};
}
} // namespace roomcheck
