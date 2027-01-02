// SPDX-License-Identifier: MIT
#include "../../passes/terrain-layers.hpp"
#include "recorded.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace {
using namespace raysynapse;
using namespace raysynapse::gpu;
using passes::terrain::Layers;
using test::Recorded;

void check(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}
template<class Error = std::invalid_argument>
void refused(const char* what, auto call) {
    try {
        call();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error(std::string("Accepted ") + what);
}

// Four by three weights, and maps of 8 by 8 with two levels.
constexpr std::uint64_t WEIGHTS = 4 * 3 * 4, FACTORS = sizeof(detail::TerrainPlacementData), MAP = (8 * 8 + 4 * 4) * 4;
render::Texture map(const char* name, std::uint8_t value, render::Format format = render::Format::srgb8) {
    return {name, 8, 8, 2, format, std::vector<std::uint8_t>(MAP, value)};
}
detail::TerrainPack pack(std::uint8_t weight = 0) {
    return {.columns = 4, .rows = 3, .weights = std::vector<std::uint8_t>(WEIGHTS, weight)};
}
std::vector<std::uint8_t> colour(unsigned width, unsigned height, std::uint8_t value) {
    return std::vector<std::uint8_t>(std::size_t(width) * height * 4, value);
}
struct Terrain {
    Recorded gpu;
    Layers<Recorded> layers;
    Terrain() { layers.create(gpu, {.bc = true}); }
    // A view records its strokes, and its draws read the layers of a material.
    std::vector<Recorded::Recorder::Work> frame(unsigned material, bool lost = false) {
        Recorded::Recorder recorder(gpu);
        layers.record(gpu, recorder);
        for (const auto& source : layers.sources(gpu, layers.slot(material)))
            gpu.world->use(gpu.world->items.at(source.id));
        if (lost)
            gpu.abandon();
        else
            layers.submitted(), gpu.next();
        return recorder.work;
    }
};

void contents() {
    Terrain t;
    auto& [gpu, layers] = t;
    const auto white = layers.sources(gpu, 0);
    check(gpu.alive() == 5 && gpu.bytes() == 3 * 4 * 4 + 4 + FACTORS, "without layers there are single texels alone");
    for (unsigned kind = 0; kind < 3; ++kind)
        check(white[kind].shape == rhi::Shape::layers, "the program reads pictures with layers");
    check(white[3].shape == rhi::Shape::flat && layers.slot(7) == 0 && layers.sources(gpu, 3) == white, "others show the white slot");

    const auto one = map("one", 1), two = map("two", 2);
    auto two_layers = pack(9);
    two_layers.maps[0] = {&one, &two};
    check(layers.place(gpu, 7, 1, two_layers) == 2 * MAP + WEIGHTS + FACTORS, "the caller learns what was sent");
    const auto shown = layers.sources(gpu, layers.slot(7));
    check(layers.slot(7) == 2 && layers.slot(1) == 0 && shown[0] != white[0] && shown[1] == white[1] && shown[2] == white[2] &&
              shown[3] != white[3] && shown[4] != white[4], "a kind without maps shows the white one");
    const auto& picture = gpu.world->items.at(shown[0].id);
    check(picture.depth == 4 && picture.parts.size() == 2 && picture.format == rhi::Format::srgb8 && picture.bytes == 4 * MAP &&
              picture.constants.size() == 2 * MAP && picture.constants[MAP] == std::byte(2), "the last map counts for the layers without one");
    check(gpu.loads.back().buffer == shown[4].id, "the factors arrive with the maps");
    layers.place(gpu, 9, detail::maxTerrainMaterials - 1, pack());
    check(detail::maxTerrainMaterials == 32 && layers.slot(9) == 32, "the last material gets its own slot");
}

void wettings() {
    using render::Wetting;
    constexpr Wetting said[] = {Wetting::foliage, Wetting::automatic, Wetting::porous, Wetting::sealed};
    render::TerrainLayers layers;
    for (const auto wetting : said)
        layers.layers.push_back({{.base = {.25f, .5f, .75f, .1f}, .wetting = wetting}});
    const std::vector<float> metres(4);
    const std::vector<std::uint8_t> weights(4 * 4, 255);
    const auto packed = detail::packTerrain(layers, render::Terrain({.columns = 2, .rows = 2, .metres = metres, .weights = weights}));
    for (unsigned i = 0; i < 4; ++i)
        check(packed.placement.layers[i].base == glm::vec4(.25f, .5f, .75f, float(said[i])), "a layer says how it takes water");
    for (const auto& layer : detail::terrainDefaultPlacement().layers)
        check(layer.base == glm::vec4(1, 1, 1, 0), "the white slot says nothing");
}

void order() {
    Terrain t;
    auto& [gpu, layers] = t;
    layers.place(gpu, 0, 0, pack());
    layers.place(gpu, 1, 1, pack());
    const auto first = layers.sources(gpu, 1)[3].id, second = layers.sources(gpu, 2)[3].id;
    check(t.frame(0).empty(), "a frame without paint records nothing");
    check(layers.paint(1, {0, 0, 2, 2}, colour(2, 2, 1)) == 16 && layers.paint(0, {1, 1, 2, 1}, colour(2, 1, 2)) == 8 &&
              layers.paint(0, {2, 0, 2, 3}, colour(2, 3, 3)) == 24, "the caller learns what a stroke sends");
    const auto work = t.frame(0);
    check(work.size() == 2 && work[0].writes == std::vector{first} && work[1].writes == std::vector{second} && work[0].areas.size() == 2 &&
              work[0].areas[0].left == 1 && work[0].areas[1].left == 2 && work[0].constants[0] == std::byte(2) &&
              work[0].constants[8] == std::byte(3), "strokes keep their order, for each material apart");
    check(t.frame(0).empty(), "each stroke goes once");
    // One that lies under a later one is not worth sending.
    layers.paint(0, {1, 1, 1, 1}, colour(1, 1, 4));
    layers.paint(0, {0, 0, 1, 1}, colour(1, 1, 5));
    layers.paint(0, {1, 0, 2, 3}, colour(2, 3, 6));
    const auto fewer = t.frame(0);
    check(fewer.size() == 1 && fewer[0].areas.size() == 2 && fewer[0].areas[0].left == 0 && fewer[0].areas[1].width == 2,
          "a stroke replaces those under it");
}

void lostFrames() {
    Terrain t;
    auto& [gpu, layers] = t;
    layers.place(gpu, 0, 0, pack());
    layers.paint(0, {0, 0, 1, 1}, colour(1, 1, 1));
    check(t.frame(0, true).size() == 1, "a lost frame keeps its strokes");
    layers.paint(0, {3, 2, 1, 1}, colour(1, 1, 2));
    const auto again = t.frame(0);
    check(again.size() == 1 && again[0].areas.size() == 2 && again[0].areas[0].left == 0 && again[0].areas[1].left == 3 && t.frame(0).empty(),
          "the next one repeats them before the new ones");
}

void edits() {
    Terrain t;
    auto& [gpu, layers] = t;
    const auto alive = gpu.alive();
    layers.place(gpu, 0, 0, pack());
    t.frame(0);
    layers.paint(0, {0, 0, 1, 1}, colour(1, 1, 1));
    auto before = layers.sources(gpu, 1);
    const auto waits = gpu.waits;

    // Refusals and a lack of memory leave the slot, and what was painted there.
    auto wrong = map("wrong", 1, render::Format::astc4x4);
    wrong.bytes.resize((4 + 1) * 16);
    const auto good = map("good", 1), other = map("other", 1, render::Format::rgba8);
    auto next = pack(2);
    next.maps[0] = {&good}, next.maps[2] = {&wrong};
    refused("a format that the graphics card cannot read", [&] { layers.place(gpu, 0, 0, next); });
    next.maps[2] = {&good, &other};
    refused("layers of two formats", [&] { layers.place(gpu, 0, 0, next); });
    next.maps[2] = {&other};
    for (int at = 1; at <= 4; ++at) {
        gpu.refuse = at;
        refused<std::runtime_error>("layers without memory", [&] { layers.place(gpu, 0, 0, next); });
        check(gpu.refuse == 0, "each part of a slot can fail");
    }
    check(gpu.waits == waits && layers.sources(gpu, 1) == before && gpu.alive() == alive + 2, "a failure changes nothing");
    refused("paint past the edge", [&] { layers.paint(0, {3, 2, 2, 1}, colour(2, 1, 1)); });
    refused("paint of nothing", [&] { layers.paint(0, {0, 0, 0, 1}, {}); });
    refused("paint of another size", [&] { layers.paint(0, {0, 0, 2, 2}, colour(2, 1, 1)); });
    refused("paint without layers", [&] { layers.paint(2, {0, 0, 1, 1}, colour(1, 1, 1)); });

    check(t.frame(0, true).size() == 1, "a refusal keeps the paint");

    // New layers replace those that the last frame may still read, together with the paint on them.
    layers.place(gpu, 0, 0, next);
    check(gpu.waits == waits + 1 && layers.sources(gpu, 1)[3] != before[3], "new layers wait for the old ones");
    before = {}; // A source keeps what it shows.
    check(gpu.alive() == alive + 4, "the old ones are gone");
    check(t.frame(0).empty(), "a frame draws with them, without the paint on the old ones");
    layers.place(gpu, 0, 0, pack());
    check(gpu.alive() == alive + 2, "the maps of a slot go with it");
}

void release() {
    Recorded gpu;
    {
        Layers<Recorded> off;
        Recorded::Recorder recorder(gpu);
        off.record(gpu, recorder);
        off.submitted();
        check(!off && recorder.work.empty() && !gpu.world->made, "without the program nothing is made or recorded");
        off.create(gpu, {});
        check(bool(off) && gpu.alive() == 5, "the program makes the white slot");
    }
    check(!gpu.alive(), "all of it goes with its owner");
    gpu.next();
}
} // namespace

int main() try {
    contents();
    wettings();
    order();
    lostFrames();
    edits();
    release();
    std::puts("terrain layers: ok");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
