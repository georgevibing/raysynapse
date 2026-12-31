// SPDX-License-Identifier: MIT
#pragma once

#include "scene-view.hpp"

// The steps of frame-order.hpp that draw the scene.
namespace engine::gpu::passes::scene {

// The reflective shadow map: what the sun sees, with the light that leaves from there. It is cleared without a caster too.
template<SceneView View>
void sun(View& view, const Shaders& shaders, Draws casters) {
    auto& to = view.open({.label = "Reflective shadow map", .place = rhi::Place::sun, .depth = {.after = false}});
    shaders.runs(casters, [&](Draws run, const material::Program& shader) { draw(view, to, rhi::Look::sun, shader, run); });
    view.close();
}

} // namespace engine::gpu::passes::scene
