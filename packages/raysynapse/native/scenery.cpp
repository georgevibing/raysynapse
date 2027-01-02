#include "scenery.hpp"

#include "picture.hpp"

#include <raysynapse/assets/pages.hpp>

#include <cmath>
#include <stdexcept>

namespace package {
using namespace raysynapse;
using emscripten::val;

namespace {
template <class T> std::span<const T> list(Address data, std::size_t count) { return data ? std::span(reinterpret_cast<const T*>(data), count) : std::span<const T>{}; }
template <class T> Address address(const T& value) { return reinterpret_cast<Address>(&value); }
template <class Handle> double pack(const Handle& handle) { return double(handle.slot) + double(handle.version) * 4294967296.; }
template <class M> auto& at(M& all, unsigned id, const char* what) {
    const auto found = all.find(id);
    if (found == all.end())
        throw std::invalid_argument(std::string(what) + " was removed");
    return found->second;
}
} // namespace

// ---- Fire ----

gpu::Volume Scenery::Fire::whole() const {
    auto out = volume;
    out.sources = sources;
    out.solids = solids;
    out.movers = movers;
    out.lamps = lamps;
    out.pattern.texels = texels;
    return out;
}
unsigned Scenery::makeFire() {
    fires[++made].volume.id = made;
    return made;
}
Address Scenery::fireAt(unsigned fire) { return address(at(fires, fire, "This fire").volume); }
Address Scenery::firePart(unsigned fire, unsigned part, unsigned count) {
    auto& own = at(fires, fire, "This fire");
    const auto room = [&](auto& all) {
        all.assign(count, {});
        return reinterpret_cast<Address>(all.data());
    };
    return part == 0 ? room(own.sources) : part == 1 ? room(own.solids) : room(own.movers);
}
void Scenery::firePattern(unsigned fire, Address texels, unsigned width, unsigned height, float length) {
    auto& own = at(fires, fire, "This fire");
    const auto given = list<std::uint8_t>(texels, std::size_t(width) * height);
    own.texels.assign(given.begin(), given.end());
    own.volume.pattern = {.width = width, .height = height, .length = length};
}
void Scenery::fireLamps(unsigned fire, Address lamps, unsigned count) {
    const auto given = list<unsigned>(lamps, count);
    at(fires, fire, "This fire").lamps.assign(given.begin(), given.end());
}
void Scenery::removeFire(unsigned fire) { fires.erase(fire); }
std::string Scenery::checkFire(unsigned fire, unsigned lights) const {
    try {
        gpu::detail::validateVolume(at(fires, fire, "This fire").whole(), lights);
        return {};
    } catch (const std::invalid_argument& error) {
        return error.what();
    }
}

// ---- Ground ----

void Scenery::clearLayers() { layerDraft = {}; }
void Scenery::addLayer(float tiling) { layerDraft.layers.push_back({draft, tiling}); }
void Scenery::layerMap(unsigned map, unsigned width, unsigned height, Address pixels) {
    auto& material = layerDraft.layers.at(layerDraft.layers.size() - 1).material;
    (map == 0 ? material.albedo : map == 1 ? material.normal : material.orm) = int(layerDraft.textures.size());
    layerDraft.textures.push_back(picture(material.name, width, height, pixels, stage::Map(map)));
}
void Scenery::wantLayers() {
    render::checkTerrainLayers(layerDraft);
    if (layersShader >= 0)
        return;
    layersShader = int(shaders.size());
    shaders.emplace_back(gpu::terrainLayersShader);
}
unsigned Scenery::makeGround(const std::string& name, unsigned columns, unsigned rows, Address metres, Address codes, Address weights) {
    const auto count = std::size_t(columns) * rows;
    auto given = heights;
    given.columns = columns;
    given.rows = rows;
    given.metres = list<float>(metres, count);
    given.codes = list<std::uint16_t>(codes, count);
    given.weights = list<std::uint8_t>(weights, count * 4);
    Ground ground;
    ground.name = name;
    ground.layers = std::move(layerDraft);
    layerDraft = {};
    ground.terrain = std::make_unique<render::Terrain>(given, groundSettings);
    auto material = draft;
    material.name = name;
    if (!ground.layers.layers.empty()) {
        if (!ground.terrain->weighted())
            throw std::invalid_argument("Layers need weights: four bytes for each height, which say how much of each layer is there");
        material.shader = layersShader;
    }
    ground.model = std::make_unique<stage::TerrainModel>(stage, *ground.terrain, material, std::vector<render::Texture>{}, name);
    owner = ground.model->model().owner;
    grounds.emplace(++made, std::move(ground));
    return made;
}
Scenery::Ground& Scenery::groundAt(unsigned ground) { return at(grounds, ground, "This ground"); }
const Scenery::Ground& Scenery::groundAt(unsigned ground) const { return at(grounds, ground, "This ground"); }
double Scenery::groundModel(unsigned ground) const { return pack(groundAt(ground).model->model()); }
double Scenery::groundObject(unsigned ground) const { return pack(groundAt(ground).model->object()); }
Address Scenery::editGround(unsigned ground, unsigned column, unsigned row, unsigned columns, unsigned rows, Address metres) {
    auto& own = groundAt(ground);
    changed = own.model->edit(column, row, columns, rows, list<float>(metres, std::size_t(columns) * rows));
    return address(changed);
}
Address Scenery::paintGround(unsigned ground, unsigned column, unsigned row, unsigned columns, unsigned rows, Address weights) {
    auto& own = groundAt(ground);
    changed = own.model->paint(column, row, columns, rows, list<std::uint8_t>(weights, std::size_t(columns) * rows * 4));
    if (own.sent)
        own.painted.emplace_back(column, row, columns, rows);
    return address(changed);
}
Address Scenery::groundHeight(unsigned ground, float x, float z) {
    const auto& terrain = *groundAt(ground).terrain;
    const auto height = terrain.height(x, z);
    if (!height)
        return 0;
    const auto normal = terrain.normal(x, z).value_or(glm::vec3(0, 1, 0));
    answer.assign({*height, normal.x, normal.y, normal.z});
    return reinterpret_cast<Address>(answer.data());
}
Address Scenery::groundRay(unsigned ground, float x, float y, float z, float dx, float dy, float dz, float reach) {
    const auto hit = groundAt(ground).terrain->raycast({{x, y, z}, {dx, dy, dz}, reach});
    if (!hit)
        return 0;
    answer.assign({hit->distance, hit->position.x, hit->position.y, hit->position.z, hit->normal.x, hit->normal.y, hit->normal.z});
    return reinterpret_cast<Address>(answer.data());
}
Address Scenery::groundCost(unsigned ground) { return address(groundAt(ground).cost); }
Address Scenery::groundHeights(unsigned ground) const { return reinterpret_cast<Address>(groundAt(ground).terrain->heights().data()); }
void Scenery::removeGround(unsigned ground) {
    const auto model = groundAt(ground).model->model();
    grounds.erase(ground);
    (void)stage.unload(model);
}
unsigned Scenery::materialOf(const Ground& ground) const {
    return unsigned(stage.material(ground.model->model(), ground.name) - stage.scene().materials.data());
}

// ---- Levels ----

unsigned Scenery::readLevel(Address data, std::size_t bytes, const std::string& name, const std::string& pages) {
    const std::span file(reinterpret_cast<const std::byte*>(data), bytes);
    levels[made + 1] = std::make_unique<stage::Level>(stage::readLevel(file, name, pages.empty() ? nullptr : assets::openPages(pages)));
    return ++made;
}
stage::Level& Scenery::levelAt(unsigned level) const { return *at(levels, level, "This level"); }
bool Scenery::buildLevel(unsigned level, unsigned models) {
    auto& own = levelAt(level);
    const bool done = own.build(stage, models);
    if (!own.models().empty())
        owner = own.models().front().owner;
    return done;
}
val Scenery::levelNodes(unsigned level) const {
    const auto& own = levelAt(level);
    auto out = val::array();
    unsigned lamps = 0, cameras = 0;
    for (std::size_t i = 0; i < own.nodes().size(); ++i) {
        const auto& node = own.nodes()[i];
        auto one = val::object();
        one.set("name", node.name);
        one.set("parent", node.parent);
        glm::vec3 scale;
        for (int k = 0; k < 3; ++k)
            scale[k] = glm::length(glm::vec3(node.world[k]));
        if (node.mirrored())
            scale.x = -scale.x;
        const auto turn = glm::normalize(glm::quat_cast(glm::mat3(glm::vec3(node.world[0]) / scale.x, glm::vec3(node.world[1]) / scale.y, glm::vec3(node.world[2]) / scale.z)));
        const std::array<float, 10> place{node.world[3].x, node.world[3].y, node.world[3].z, turn.x, turn.y, turn.z, turn.w, scale.x, scale.y, scale.z};
        one.set("place", val::array(place.begin(), place.end()));
        const bool here = own.object(i).slot != UINT32_MAX;
        one.set("object", here ? pack(own.object(i)) : -1.);
        one.set("model", node.model);
        const bool lamp = node.light >= 0 && own.file().lights[std::size_t(node.light)].type != stage::LevelLight::Type::directional;
        one.set("light", lamp ? int(lamps++) : -1);
        one.set("camera", node.camera >= 0 ? int(cameras++) : -1);
        auto properties = val::object();
        for (const auto& p : node.properties) {
            using enum stage::LevelProperty::Type;
            properties.set(p.key, p.type == flag ? val(p.flag) : p.type == number ? val(p.number) : p.type == text ? val(p.text) : val::array(p.numbers.begin(), p.numbers.end()));
        }
        one.set("properties", properties);
        out.call<void>("push", one);
    }
    auto models = val::array();
    for (std::size_t i = 0; i < own.models().size(); ++i) {
        auto one = val::object();
        one.set("id", pack(own.models()[i]));
        one.set("name", own.file().models[i].name);
        models.call<void>("push", one);
    }
    auto all = val::object();
    all.set("name", own.file().name);
    all.set("nodes", out);
    all.set("models", models);
    return all;
}
val Scenery::levelShots(unsigned level) const {
    auto out = val::array();
    for (const auto& shot : levelAt(level).shots()) {
        auto one = val::object();
        one.set("name", shot.name);
        one.set("keys", unsigned(shot.keys.size()));
        one.set("seconds", shot.seconds);
        one.set("handheld", shot.handheld);
        one.set("frame", shot.frame);
        out.call<void>("push", one);
    }
    return out;
}
Address Scenery::levelLights(unsigned level) const { return reinterpret_cast<Address>(levelAt(level).lights().data()); }
unsigned Scenery::levelLightCount(unsigned level) const { return unsigned(levelAt(level).lights().size()); }
Address Scenery::levelSun(unsigned level) {
    const auto& sun = levelAt(level).sun();
    if (!sun)
        return 0;
    answer.assign({sun->toward.x, sun->toward.y, sun->toward.z, sun->light.x, sun->light.y, sun->light.z});
    return reinterpret_cast<Address>(answer.data());
}
Address Scenery::levelCamera(unsigned level, unsigned camera, float aspect) {
    seen = levelAt(level).camera(camera, aspect);
    return address(seen);
}
Address Scenery::levelKeys(unsigned level, unsigned shot) const { return reinterpret_cast<Address>(levelAt(level).shots()[shot].keys.data()); }
void Scenery::clearLevel(unsigned level) { (void)levelAt(level).clear(stage); }
void Scenery::removeLevel(unsigned level) {
    clearLevel(level);
    levels.erase(level);
}

// ---- Frames ----

Address Scenery::sceneryRoot(const std::string& name) {
    if (name == "groundSettings")
        return address(groundSettings = {});
    if (name == "heights")
        return address(heights = {});
    return cameraRoot(name);
}
void Scenery::reserveScenery(gpu::Quality& quality) const {
    quality.shaders = shaders;
}
void Scenery::useScenery(const gpu::Quality& quality) {
    fireRoom = quality.volumes;
    layersDrawn = layersShader >= 0 && quality.shaders.size() > std::size_t(layersShader);
    for (auto& [id, ground] : grounds)
        ground.sent = false;
    burnt = false;
}
void Scenery::updateScenery(const render::Perspective& camera, unsigned height) {
    for (auto& [id, ground] : grounds)
        ground.cost = ground.model->update(camera, height);
}
void Scenery::drawScenery(gpu::Pipeline& pipeline, float seconds, std::size_t lights) {
    for (auto& [id, ground] : grounds) {
        if (ground.layers.layers.empty())
            continue;
        if (!ground.sent)
            (void)pipeline.setTerrainLayers(materialOf(ground), ground.layers, *ground.terrain); // With the weights of now.
        else
            for (const auto& p : ground.painted)
                (void)pipeline.paintTerrainLayers(materialOf(ground), *ground.terrain, p.x, p.y, p.z, p.w);
        ground.sent = true;
        ground.painted.clear();
    }
    if (!fireRoom || (fires.empty() && !burnt))
        return;
    burning.clear();
    for (const auto& [id, fire] : fires)
        if (burning.size() < fireRoom && checkFire(id, unsigned(lights)).empty())
            burning.push_back(fire.whole());
    pipeline.setVolumes(burning, seconds);
    burnt = !burning.empty();
}
} // namespace package
