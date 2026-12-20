// SPDX-License-Identifier: MIT
#include <engine/device/device.hpp>

int main() {
    engine::gpu::validateLighting({});
    engine::render::Scene scene;
    return engine::gpu::prepareSceneTextures(scene, {}) != 0;
}
