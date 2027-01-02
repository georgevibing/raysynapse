#pragma once
// Terrain, fire volumes and levels of the npm package, called from src/scenery.ts. scenery.cpp is optimised for size,
// like cameras.cpp.
#include "living.hpp"

#include <engine/device/pipeline.hpp>
#include <engine/render/terrain-layers.hpp>
#include <engine/stage/level.hpp>
#include <engine/stage/terrain.hpp>

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace package {
class Scenery : public Living {
  public:
    Scenery(engine::stage::Stage& scene, engine::gpu::Effects& look) : Living(scene, look), stage(scene) {}

    // Fire. The page writes the lists of a volume, so each Fire owns their storage.
    unsigned makeFire();
    Address fireAt(unsigned fire);
    Address firePart(unsigned fire, unsigned part, unsigned count); // 0 sources, 1 solids, 2 movers.
    void firePattern(unsigned fire, Address texels, unsigned width, unsigned height, float length);
    void fireLamps(unsigned fire, Address lamps, unsigned count);
    void removeFire(unsigned fire);
    std::string checkFire(unsigned fire, unsigned lights) const; // Empty when valid, otherwise the error.

    // Surface shaders in the order of Quality::shaders. wantLayers() adds the one for terrain layers.
    void addShader(const std::string& name) { shaders.push_back(name); }

    // Terrain. Layers collect in a draft until makeGround() takes them.
    void clearLayers();
    void addLayer(float tiling);
    void layerMap(unsigned map, unsigned width, unsigned height, Address pixels);
    void wantLayers();
    bool layersReady() const { return layersDrawn; }
    unsigned makeGround(const std::string& name, unsigned columns, unsigned rows, Address metres, Address codes, Address weights);
    double groundModel(unsigned ground) const;
    double groundObject(unsigned ground) const;
    Address editGround(unsigned ground, unsigned column, unsigned row, unsigned columns, unsigned rows, Address metres);
    Address paintGround(unsigned ground, unsigned column, unsigned row, unsigned columns, unsigned rows, Address weights);
    Address groundHeight(unsigned ground, float x, float z); // Height and normal, or 0 outside the terrain.
    Address groundRay(unsigned ground, float x, float y, float z, float dx, float dy, float dz, float reach); // Distance, position and normal.
    Address groundCost(unsigned ground);
    Address groundHeights(unsigned ground) const;
    void removeGround(unsigned ground);

    // Levels. A level stays in memory until removeLevel().
    unsigned readLevel(Address data, std::size_t bytes, const std::string& name, const std::string& pages);
    bool buildLevel(unsigned level, unsigned models);
    emscripten::val levelNodes(unsigned level) const;
    emscripten::val levelShots(unsigned level) const;
    Address levelLights(unsigned level) const;
    unsigned levelLightCount(unsigned level) const;
    Address levelSun(unsigned level); // Direction towards the sun and its light, or 0.
    Address levelCamera(unsigned level, unsigned camera, float aspect);
    Address levelKeys(unsigned level, unsigned shot) const; // struct Key of the camera shots.
    void clearLevel(unsigned level);
    void removeLevel(unsigned level);

  protected:
    Address sceneryRoot(const std::string& name);
    // Pipeline steps: what a new pipeline must reserve, what the active one has reserved, and the content of a frame.
    void reserveScenery(engine::gpu::Quality& quality) const;
    void useScenery(const engine::gpu::Quality& quality); // Call when a new pipeline becomes active.
    unsigned firesWanted() const { return unsigned(fires.size()) > fireRoom ? unsigned(fires.size()) : 0; }
    void updateScenery(const engine::render::Perspective& camera, unsigned height); // Before the stage is uploaded.
    void drawScenery(engine::gpu::Pipeline& pipeline, float seconds, std::size_t lights); // After the upload.
    engine::render::Material draft; // Material of the next mesh, terrain or layer.

  private:
    struct Fire {
        engine::gpu::Volume volume;
        std::vector<engine::gpu::VolumeSource> sources;
        std::vector<engine::gpu::VolumeSolid> solids;
        std::vector<engine::gpu::VolumeMover> movers;
        std::vector<std::uint8_t> texels;
        std::vector<unsigned> lamps;
        [[nodiscard]] engine::gpu::Volume whole() const;
    };
    struct Ground {
        std::unique_ptr<engine::render::Terrain> terrain;
        std::unique_ptr<engine::stage::TerrainModel> model;
        engine::render::TerrainLayers layers; // Kept because each new pipeline needs them again.
        engine::render::TerrainCost cost;
        std::string name;
        bool sent = false; // The active pipeline has the layers.
        std::vector<glm::uvec4> painted; // Regions since the last frame: column, row, columns, rows.
    };
    Ground& groundAt(unsigned ground);
    const Ground& groundAt(unsigned ground) const;
    engine::stage::Level& levelAt(unsigned level) const;
    unsigned materialOf(const Ground& ground) const;

    engine::stage::Stage& stage;
    std::map<unsigned, Fire> fires;
    std::map<unsigned, Ground> grounds;
    std::map<unsigned, std::unique_ptr<engine::stage::Level>> levels;
    std::vector<engine::gpu::Volume> burning;
    engine::render::TerrainLayers layerDraft;
    engine::render::TerrainSettings groundSettings;
    engine::render::Heights heights;
    engine::render::Perspective seen;
    engine::render::TerrainCost changed; // Cost of the last edit.
    std::vector<float> answer = std::vector<float>(8);
    std::vector<std::string> shaders;
    unsigned made = 0, fireRoom = 0;
    int layersShader = -1; // Index in shaders, or -1.
    bool layersDrawn = false, burnt = false;
};
} // namespace package
