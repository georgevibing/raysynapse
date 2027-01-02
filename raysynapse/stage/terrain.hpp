#pragma once
// Heightfield terrain on a Stage. The chunk slots become one static model with a part for each
// slot and one copy at the identity. update() and edit() rewrite the chunks that changed with
// Stage::reshape and hide the free slots with Stage::show(object, part, visible), so the next
// stage.sync(pipeline) sends them with everything else. See docs/terrain.md.

#include "../render/terrain.hpp"
#include "stage.hpp"

#include <string>
#include <utility>
#include <vector>

namespace raysynapse::stage {

class TerrainModel {
  public:
    // Loads the slots into the stage: the terrain's vertexBytes() and indexBytes() count against
    // the stage's budgets, and one draw for each slot against Budget::draws. `material` and
    // `textures` form the model's one material; its map indices refer to `textures`. Keep the
    // stage and the terrain alive and at the same address while this is used. Unload the model
    // with stage.unload(terrain.model()) when it is no longer wanted.
    TerrainModel(Stage& stage, render::Terrain& terrain, render::Material material,
                 std::vector<render::Texture> textures = {}, std::string name = "terrain")
        : stage_(stage), terrain_(terrain) {
        if (material.doubleSided || material.blend)
            throw std::invalid_argument("Terrain material " + material.name +
                                        " must be opaque and single-sided: skirts are wound both ways");
        const auto slots = terrain.slots(), V = terrain.chunkVertices(), I = terrain.chunkIndices();
        if (!slots)
            return;
        terrain.attach(this); // Throws before the stage changes; attached again below.
        terrain.detach(this);
        render::Scene scene;
        scene.nodes.push_back({"Terrain"});
        scene.materials.push_back(std::move(material));
        scene.textures = std::move(textures);
        const render::Vertex rest{terrain.origin(), {0, 1, 0}, {0, 0}, {1, 0, 0, -1}, glm::vec4(1)};
        scene.vertices.assign(std::size_t(slots) * V, rest);
        scene.indices.resize(std::size_t(slots) * I);
        for (std::uint32_t s = 0; s < slots; ++s) {
            terrain.indices(s * V, std::span(scene.indices).subspan(std::size_t(s) * I, I));
            scene.draws.push_back({0, 0, s * I, I, terrain.origin(), terrain.origin()});
        }
        model_ = stage.load(std::move(scene), std::move(name));
        object_ = stage.spawn(model_);
        for (std::uint32_t s = 0; s < slots; ++s)
            (void)stage.show(object_, s, false);
        shown_.assign(slots, 0);
        scratch_.resize(V);
        terrain.attach(this);
    }
    ~TerrainModel() { terrain_.detach(this); }
    TerrainModel(const TerrainModel&) = delete;
    TerrainModel& operator=(const TerrainModel&) = delete;

    [[nodiscard]] Model model() const noexcept { return model_; }
    [[nodiscard]] Object object() const noexcept { return object_; }

    // Choose detail for the camera and rewrite the chunks that changed. Call before stage.sync.
    render::TerrainCost update(const render::Perspective& camera, std::uint32_t viewHeight) {
        if (terrain_.slots() && stage_.where(object_) != glm::mat4(1))
            throw std::invalid_argument("The terrain's copy must keep the identity transform. Place the terrain "
                                        "with Heights::origin");
        auto cost = terrain_.update(camera, viewHeight);
        apply();
        return cost;
    }
    // Change heights. Throws before anything changes; the last terrain keeps drawing.
    render::TerrainCost edit(std::uint32_t column, std::uint32_t row, std::uint32_t columns, std::uint32_t rows,
                             std::span<const float> metres) {
        (void)terrain_.edit(column, row, columns, rows, metres);
        return changed();
    }
    // Change layer weights (Terrain::paint). Throws before anything changes.
    render::TerrainCost paint(std::uint32_t column, std::uint32_t row, std::uint32_t columns, std::uint32_t rows,
                              std::span<const std::uint8_t> rgba) {
        (void)terrain_.paint(column, row, columns, rows, rgba);
        return changed();
    }

  private:
    render::TerrainCost changed() {
        render::TerrainCost cost;
        cost.rebuilt = std::uint32_t(terrain_.pending().size());
        cost.bytes = std::uint64_t(cost.rebuilt) * terrain_.chunkVertices() * sizeof(render::Vertex);
        apply();
        for (const auto on : shown_)
            cost.shown += on;
        cost.triangles = std::uint64_t(cost.shown) * terrain_.chunkTriangles();
        return cost;
    }

    Stage& stage_;
    render::Terrain& terrain_;
    Model model_{};
    Object object_{};
    std::vector<std::uint8_t> shown_;
    std::vector<render::Vertex> scratch_;

    void apply() {
        const auto V = terrain_.chunkVertices();
        for (const auto s : terrain_.pending()) {
            (void)terrain_.write(s, scratch_);
            if (!stage_.reshape(model_, s * V, scratch_))
                throw std::logic_error("The terrain model was unloaded from its stage");
        }
        terrain_.written();
        for (std::uint32_t s = 0; s < terrain_.slots(); ++s) {
            const std::uint8_t on = terrain_.shown(s);
            if (on != shown_[s]) {
                (void)stage_.show(object_, s, on != 0);
                shown_[s] = on;
            }
        }
    }
};
} // namespace raysynapse::stage
