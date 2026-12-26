#pragma once
// Ground from heights, live fire and whole levels of the npm package, behind the calls of src/scenery.ts.
// scenery.cpp is built for size, like the cameras.
#include "cameras.hpp"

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
class Scenery : public Cameras {
  public:
    Scenery(engine::stage::Stage& scene, engine::gpu::Effects& look) : Cameras(scene, look), stage(scene) {}

    // Fire. The lists of a volume are filled by the page, so they live beside it.
    unsigned makeFire();
    Address fireAt(unsigned fire);
    Address firePart(unsigned fire, unsigned part, unsigned count); // 0 sources, 1 solids, 2 movers.
    void firePattern(unsigned fire, Address texels, unsigned width, unsigned height, float length);
    void fireLamps(unsigned fire, Address lamps, unsigned count);
    void removeFire(unsigned fire);
    std::string checkFire(unsigned fire, unsigned lights) const; // Empty, or what is wrong with it.

    // Surface shaders in the order of Quality::shaders. The one for layers of ground joins them when it is needed.
    void addShader(const std::string& name) { shaders.push_back(name); }

    // Ground. The layers wait in a draft until the ground is made.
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
    Address groundHeight(unsigned ground, float x, float z); // Height and normal, or 0 outside.
    Address groundRay(unsigned ground, float x, float y, float z, float dx, float dy, float dz, float reach); // Distance, place and normal.
    Address groundCost(unsigned ground);
    Address groundHeights(unsigned ground) const;
    void removeGround(unsigned ground);

    // Levels. A level is read and stays until it is removed.
    unsigned readLevel(Address data, std::size_t bytes, const std::string& name, const std::string& pages);
    bool buildLevel(unsigned level, unsigned models);
    emscripten::val levelNodes(unsigned level) const;
    emscripten::val levelShots(unsigned level) const;
    Address levelLights(unsigned level) const;
    unsigned levelLightCount(unsigned level) const;
    Address levelSun(unsigned level); // Where it shines from and its light, or 0.
    Address levelCamera(unsigned level, unsigned camera, float aspect);
    Address levelKeys(unsigned level, unsigned shot) const; // struct Key of the camera shots.
    void clearLevel(unsigned level);
    void removeLevel(unsigned level);

  protected:
    Address sceneryRoot(const std::string& name);
    // For the pipeline: what it has to reserve, what it reserved, and the content of the next frame.
    void reserveScenery(engine::gpu::Quality& quality) const;
    void useScenery(const engine::gpu::Quality& quality); // This pipeline draws from now on.
    unsigned firesWanted() const { return unsigned(fires.size()) > fireRoom ? unsigned(fires.size()) : 0; }
    void updateScenery(const engine::render::Perspective& camera, unsigned height); // Before the stage is sent.
    void drawScenery(engine::gpu::Pipeline& pipeline, float seconds, std::size_t lights); // After that.
    std::uint64_t owner = 0; // Of every handle of this stage.
    engine::render::Material draft; // Of the next mesh, ground or layer.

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
        engine::render::TerrainLayers layers; // Kept, because each new pipeline starts without them.
        engine::render::TerrainCost cost;
        std::string name;
        bool sent = false; // To the pipeline that draws.
        std::vector<glm::uvec4> painted; // Column, row, columns and rows since the last frame.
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
    engine::render::TerrainCost changed; // By the last edit.
    std::vector<float> answer = std::vector<float>(8);
    std::vector<std::string> shaders;
    unsigned made = 0, fireRoom = 0;
    int layersShader = -1; // Its place in shaders.
    bool layersDrawn = false, burnt = false;
};
} // namespace package
