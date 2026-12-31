// SPDX-License-Identifier: MIT
#include "../../passes/scene-table.hpp"
#include "../../pipeline.hpp"
#include "../../../render/atmosphere.hpp"
#include <cstdio>
#include <stdexcept>
#include <string>

// What the programs of the scene find where, for every setting that decides about it. All adapters make their layouts from
// this list. tools/scene-table.test.mjs compares it with the shaders and with what each adapter binds.
namespace {
using namespace engine;
using namespace engine::gpu;
using namespace engine::gpu::passes::scene;
using enum rhi::BindingAccess;

std::string shown(const SceneTable& table) {
    std::string text;
    table.each([&](const Row& row) { text += (text.empty() ? "" : ", ") + std::to_string(row.slot.number) + " " + std::string(row.name); });
    return text;
}
void same(const char* what, const SceneTable& table, const std::string& expected) {
    if (shown(table) != expected)
        throw std::runtime_error(std::string(what) + " has " + shown(table) + ", not " + expected);
}
void check(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}

void settings() {
    const render::atmosphere::Atlas air;
    const std::string depth = "0 frame, 1 instances, 2 wrap", sun = ", 3 normalDepth, 4 radianceMap", lit = ", 5 lightSet, 6 irradianceAtlas",
                      pages = ", 7 shadowTable, 8 shadowAtlas, 9 shadowCompare, 10 shadowNearest", fog = ", 12 fogVolume",
                      field = ", 13 occlusionField", mirror = ", 14 reflectionImage", copy = ", 18 sceneColour", moved = ", 19 reflectedMotion";
    same("The shadow page", depthTable, depth);
    Quality quality;
    same("The sun map", sunTable(quality), depth);
    same("A plain camera", cameraTable(quality, false, false), depth + sun);
    quality.photometric = true;
    same("A lit camera", cameraTable(quality, false, false), depth + sun + lit + fog + mirror + moved);
    same("A lit camera of rays", cameraTable(quality, true, false), depth + lit);
    same("A shader that looks behind its surface", cameraTable(quality, false, true), depth + sun + lit + fog + mirror + copy + moved);
    quality.ambientOcclusion = true;
    same("Ambient occlusion", cameraTable(quality, false, false), depth + sun + lit + fog + field + mirror + moved);
    quality.shadowPages = 4;
    same("Pages with ambient occlusion", cameraTable(quality, false, false), depth + sun + lit + pages + fog + field + mirror + moved);
    quality.ambientOcclusion = false, quality.lobes = true;
    same("Pages with lobes", cameraTable(quality, false, false), depth + sun + lit + pages + fog + field + mirror + copy + moved);
    quality.atmosphere = &air, quality.lobes = false; // Together they are refused, see raster-options-tests.cpp.
    same("Pages in an atmosphere", cameraTable(quality, false, false), depth + sun + lit + pages + ", 11 atmosphereAtlas");
    quality.shadowPages = 0;
    same("An atmosphere", cameraTable(quality, false, false), depth + sun + lit + ", 11 atmosphereAtlas");
    same("Rays in an atmosphere", cameraTable(quality, true, false), depth + lit + ", 11 atmosphereAtlas");
    same("The sun map in an atmosphere", sunTable(quality), depth + ", 11 atmosphereAtlas");
}

// Devices limit what one stage reads. A browser gives 16 images, and Vulkan promises four storage buffers.
void limits() {
    unsigned images = 0, buffers = 0;
    for (unsigned given = 0; given < 128; ++given) {
        const bool air = given & Needs::air, hazy = given & Needs::atmosphere;
        if (air && hazy)
            continue;
        images = (std::max)(images, SceneTable(given).count(sample)), buffers = (std::max)(buffers, SceneTable(given).count(storageRead));
    }
    check(images == 7 && buffers == 5, "The scene reads another number of images or buffers. Look at the limits of each device first");
}

void parts() {
    const SceneTable all(~0u), rest = all.without({Reads::frame, Reads::reflectionImage});
    check(all.has(Reads::frame) && !rest.has(Reads::frame) && !rest.has(Reads::reflectionImage) && rest.has(Reads::reflectedMotion), "without() leaves out others");
    unsigned kept = 0;
    rest.each([&](const Row&) { ++kept; });
    check(kept == rows.size() - 2 && all.without({}) == all && SceneTable{}.count(uniform) == 0, "without() loses some");
    check(all.count(uniform) == 1 && all.count(sampler) == 3, "count() counts another kind");
}
} // namespace

int main() try {
    settings();
    limits();
    parts();
    std::puts("scene table: ok");
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
