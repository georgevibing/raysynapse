// Terrain on a Stage: chunk slots as one static model, reshaped and hidden part by part.
#include "terrain.hpp"

#include <cmath>
#include <cstring>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace engine;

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
    // A moved copy is refused.
    (void)stage.move(ground.object(), glm::translate(glm::mat4(1), glm::vec3(0, 1, 0)));
    rejects([&] { (void)ground.update(camera, 720); }, "identity transform");
    std::cout << "stage terrain tests passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
