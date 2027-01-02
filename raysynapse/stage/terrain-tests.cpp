// Terrain on a Stage: chunk slots as one static model, reshaped and hidden part by part.
#include "terrain.hpp"

#include <cmath>
#include <cstring>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace raysynapse;

void check(bool value, const std::string& message) {
    if (!value)
        throw std::runtime_error(message);
}
void rejects(const std::function<void()>& operation, const std::string& field) {
    try {
        operation();
    } catch (const std::invalid_argument& e) {
        check(std::string(e.what()).find(field) != std::string::npos,
              "Message \"" + std::string(e.what()) + "\" does not name " + field);
        return;
    }
    throw std::runtime_error("Accepted invalid " + field);
}

struct Recorder {
    std::vector<render::SceneEdit::Range> vertices, draws;
    int edit(const render::SceneEdit& e) {
        vertices.assign(e.vertices.begin(), e.vertices.end());
        draws.assign(e.draws.begin(), e.draws.end());
        return 1;
    }
};

std::uint64_t count(const std::vector<render::SceneEdit::Range>& ranges) {
    std::uint64_t n = 0;
    for (const auto r : ranges)
        n += r.count;
    return n;
}
} // namespace

int main() try {
    constexpr std::uint32_t n = 129;
    std::vector<float> metres;
    for (std::uint32_t r = 0; r < n; ++r)
        for (std::uint32_t c = 0; c < n; ++c)
            metres.push_back(6 * std::exp(-((float(c) - 40) * (float(c) - 40) + (float(r) - 50) * (float(r) - 50)) / 600.f) +
                             .3f * std::sin(float(c) * .4f) * std::cos(float(r) * .3f));
    render::Terrain terrain({n, n, .5f, {-32, 0, -32}, metres}, {.chunk = 16, .chunks = 64});
    stage::Stage stage;
    rejects([&] { stage::TerrainModel bad(stage, terrain, {.name = "Glass", .blend = true}); }, "single-sided");
    stage::TerrainModel ground(stage, terrain, {.name = "Ground", .base = {.4f, .5f, .3f, 1}});
    check(stage.stats().vertexBytes == terrain.vertexBytes() && stage.stats().indexBytes == terrain.indexBytes(),
          "The stage charges the terrain's slots");
    Recorder device;
    (void)stage.sync(device);
    // Before any update every slot is hidden.
    render::Perspective top{{0, 100, 0}, {0, -1, 0}, .9f, 1, 1, 400};
    top.up = {0, 0, -1};
    top.orthoHeight = 80;
    render::Renderer<> renderer(stage.scene());
    check(renderer.prepare({.camera = top, .width = 512, .height = 512}, {}, stage.policy()).opaque.empty(),
          "Hidden terrain slots were drawn");

    render::Perspective camera{{0, 20, 30}, glm::normalize(glm::vec3(0, -.6f, -1)), .9f, 16.f / 9, .1f, 400};
    const auto cost = ground.update(camera, 720);
    check(cost.shown > 1 && cost.rebuilt == cost.shown, "Terrain on a stage chose chunks");
    (void)stage.sync(device);
    check(count(device.vertices) == std::uint64_t(cost.rebuilt) * terrain.chunkVertices(),
          "The sync sends exactly the rebuilt chunks' vertices");
    check(count(device.draws) >= cost.rebuilt, "The sync lists the rebuilt chunks' draws");
    // Every shown chunk is drawn from above, and no hidden one.
    const auto& packet = renderer.prepare({.camera = top, .width = 512, .height = 512}, {}, stage.policy());
    check(packet.opaque.size() == cost.shown, "Drawn chunks on the stage: " + std::to_string(packet.opaque.size()) +
                                                  " of " + std::to_string(cost.shown));
    // Draw bounds match what the terrain wrote.
    std::vector<render::Vertex> scratch(terrain.chunkVertices());
    std::uint32_t base = UINT32_MAX;
    for (const auto& d : stage.scene().draws) // The stage keeps a small placeholder draw of its own.
        if (d.indexCount == terrain.chunkIndices())
            base = std::min(base, d.firstIndex);
    for (std::uint32_t s = 0; s < terrain.slots(); ++s) {
        if (!terrain.shown(s))
            continue;
        const auto [low, high] = terrain.write(s, scratch);
        bool found = false;
        for (const auto& d : stage.scene().draws)
            if (d.firstIndex == base + s * terrain.chunkIndices() && d.minimum == low &&
                d.maximum == high)
                found = true;
        check(found, "A terrain chunk's draw bounds differ from its vertices");
    }
    // Hidden chunks stay hidden when the whole copy is shown again or restyled.
    const auto drawn = [&] { return renderer.prepare({.camera = top, .width = 512, .height = 512}, {}, stage.policy()).opaque.size(); };
    check(stage.show(ground.object(), true) && drawn() == cost.shown, "Showing the copy showed its hidden chunks");
    check(stage.tint(ground.object(), {1, .5f, .5f}) && drawn() == cost.shown, "A tint showed the copy's hidden chunks");
    check(stage.show(ground.object(), false) && drawn() == 0, "Hiding the copy left chunks drawn");
    check(stage.show(ground.object(), true) && drawn() == cost.shown, "Showing the copy again lost its chunks");
    // A still camera sends nothing.
    (void)ground.update(camera, 720);
    check(!stage.sync(device).has_value(), "A still camera sent an edit");
    // An edit sends only the chunks it marked.
    std::vector<float> patch(16, 2.f);
    const auto edited = ground.edit(60, 60, 4, 4, patch);
    (void)stage.sync(device);
    check(edited.rebuilt > 0 && count(device.vertices) == std::uint64_t(edited.rebuilt) * terrain.chunkVertices(),
          "A terrain edit on a stage sent other chunks");
    patch[0] = std::nanf("");
    rejects([&] { (void)ground.edit(60, 60, 4, 4, patch); }, "Terrain edit metres[0]");
    check(!stage.sync(device).has_value(), "A refused edit sent something");
    // Reshape refuses bad ranges and values by name.
    std::vector<render::Vertex> one(1, scratch[0]);
    rejects([&] { (void)stage.reshape(ground.model(), std::uint32_t(terrain.slots() * terrain.chunkVertices()), one); },
            "Stage::reshape range");
    one[0].position.x = std::nanf("");
    rejects([&] { (void)stage.reshape(ground.model(), 0, one); }, "must be finite");
    // Reshape with two copies of a model: both show the new vertices and bounds, and both are
    // sent once.
    {
        render::Scene tile;
        tile.nodes.push_back({"Tile"});
        tile.materials.push_back({.name = "Tile"});
        tile.vertices = {{{0, 0, 0}, {0, 1, 0}, {0, 0}, {1, 0, 0, 1}, glm::vec4(1)},
                         {{1, 0, 0}, {0, 1, 0}, {1, 0}, {1, 0, 0, 1}, glm::vec4(1)},
                         {{0, 0, 1}, {0, 1, 0}, {0, 1}, {1, 0, 0, 1}, glm::vec4(1)}};
        tile.indices = {0, 2, 1};
        tile.draws.push_back({0, 0, 0, 3, {0, 0, 0}, {1, 0, 1}});
        const auto model = stage.load(std::move(tile), "tile");
        const auto first = stage.spawn(model), second = stage.spawn(model, glm::translate(glm::mat4(1), glm::vec3(5, 0, 0)));
        (void)first;
        (void)second;
        (void)stage.sync(device);
        const auto before = stage.scene().draws.size();
        std::vector<render::Vertex> raised;
        for (int i = 0; i < 3; ++i)
            raised.push_back({{float(i == 1), 2, float(i == 2)}, {0, 1, 0}, {0, 0}, {1, 0, 0, 1}, glm::vec4(1)});
        check(stage.reshape(model, 0, raised), "Reshape of a model with two copies");
        (void)stage.sync(device);
        check(count(device.vertices) == 3, "Two copies of a reshaped model sent its vertices " +
                                               std::to_string(count(device.vertices)) + " times over");
        // Every scene draw of the tile, for both copies, takes the new bounds.
        std::uint32_t tileDraws = 0, raisedDraws = 0;
        for (const auto& d : stage.scene().draws)
            if (d.indexCount == 3 && d.firstIndex != 0) {
                ++tileDraws;
                raisedDraws += d.minimum.y == 2 && d.maximum.y == 2;
            }
        check(tileDraws >= 2 && raisedDraws == tileDraws && stage.scene().draws.size() == before,
              "Both copies of a reshaped model take its new bounds");
        (void)stage.unload(model);
    }
    // A moved copy is refused.
    (void)stage.move(ground.object(), glm::translate(glm::mat4(1), glm::vec3(0, 1, 0)));
    rejects([&] { (void)ground.update(camera, 720); }, "identity transform");
    std::cout << "stage terrain tests passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
