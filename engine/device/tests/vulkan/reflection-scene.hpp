// SPDX-License-Identifier: MIT
#pragma once
#include "../../vulkan/test-scene.hpp"

namespace engine::gpu::test {
inline render::Scene markerOverFloor() {
    auto scene = receiverAndBlocker();
    scene.materials = {{.name = "metal", .roughness = .08f, .metallic = 1},
                       {.name = "marker", .base = {1, 0, 0, 1}, .emissive = {3, 0, 0}, .unlit = true}};
    auto& floor = scene.nodes[0].local;
    floor[0] = {2.5f, 0, 0, 0};
    floor[1] = {0, 0, -1.75f, 0};
    floor[2] = {0, 1, 0, 0};
    floor[3] = {0, -.55f, .25f, 1};
    auto& marker = scene.nodes[1].local;
    marker = glm::mat4(1);
    marker[0][0] = marker[1][1] = .32f;
    marker[3] = {-.52f, -.1f, 0, 1};
    scene.updateWorld();
    return scene;
}
} // namespace engine::gpu::test
