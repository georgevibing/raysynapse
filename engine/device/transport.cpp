#include "transport.hpp"
#include "terrain-layers.hpp"
#include "../materials/environment.hpp"
#include "../render/atmosphere.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

namespace engine::gpu {
namespace detail {
// The forward Device draws the stock surface. It keeps glTF anisotropy as the stock brush
// and refuses the lobes it would drop. See docs/meshes.md#glass-cloth-and-brushed-metal.
void checkForwardLobes(const render::Scene& scene) {
    for (const auto& m : scene.materials) {
        const auto& l = m.lobes;
        const char* field = l.transmission > 0                                        ? "transmission"
                            : l.ior != 1.5f                                            ? "ior"
                            : l.sheenColour != glm::vec3(0)                            ? "sheenColour"
                            : l.specular != 1 || l.specularColour != glm::vec3(1)      ? "specular"
                                                                                       : nullptr;
        const auto maps = l.maps();
        for (size_t i = 0; i < maps.size() && !field; ++i)
            if (maps[i] >= 0)
                field = render::MaterialLobes::mapNames[i];
        if (field)
            throw std::invalid_argument("Material '" + m.name + "': the forward Device does not draw MaterialLobes::" +
                                        field + ". Use a Pipeline with Quality::lobes");
    }
}
} // namespace detail

void Device::initMaps([[maybe_unused]] const render::Scene& scene, bool enabled) {
    render::checkPoser(scene, nullptr); // The forward Device has no GPU skinning.
    detail::checkForwardLobes(scene);
    if (!enabled)
        return;
#ifndef ENGINE_MATERIAL_MAPS
    throw std::invalid_argument("Build with ENGINE_MATERIAL_MAPS to enable map replacement");
#else
    mapNormals.reserve(scene.materials.size());
    for (const auto& material : scene.materials)
        mapNormals.push_back(material.normal >= 0);
#endif
}

namespace {
template <class Normal>
void checkOverrides(std::span<const MaterialMap> maps, size_t count, Normal hasNormal) {
    if (!count)
        throw std::logic_error("Enable material maps at construction");
    if (maps.size() > count * 3)
        throw std::invalid_argument("Too many material maps");
    for (const auto& map : maps) {
        if (map.material >= count)
            throw std::invalid_argument("Invalid material slot");
        if (map.channel == Channel::normal && !hasNormal(map.material))
            throw std::invalid_argument("Assign an initial normal before overriding it");
    }
}
} // namespace

void Device::prepareMaps(std::span<const MaterialMap> maps) const {
    checkOverrides(maps, mapNormals.size(), [&](unsigned i) { return mapNormals[i]; });
}

void Pipeline::initShadows(const render::Scene& scene, const Quality& quality) {
    render::checkPoser(scene, quality.skinning);
    skinningSetup = quality.skinning;
    activeRaster = {quality.sceneSamples, quality.shadowResolution};
    spareRaster = quality.alternateRaster;
    shadowScene = &scene;
    reversedDepth = quality.reversedDepth;
    layerInspection = quality.layerInspection;
    shaderCount = quality.shaders.size();
    for (std::size_t i = 0; i < quality.shaders.size(); ++i)
        if (quality.shaders[i] == terrainLayersShader)
            terrainShader = int(i);
    hasEnvironment = quality.environment != nullptr;
    gpuDeformation = quality.computeBend || quality.skinning != nullptr;
    renderer.output().firstDynamic = scene.deform.firstDraw;
    if (quality.materialMaps) {
        mapState.resize(scene.materials.size());
        for (size_t i = 0; i < mapState.size(); ++i)
            mapState[i].normal = scene.materials[i].normal >= 0;
    }
    if (quality.atmosphere)
        atmosphereHeight = float(render::atmosphere::profile(*quality.atmosphere).height);
    if (!quality.shadowPages)
        return;
    shadowSet = std::make_unique<render::shadows::Set>();
    directionalRefinement = quality.directionalRefinement;
    pageCount = quality.shadowPages;
    pageSize = quality.pageSize;
    renderer.output().casters.resize(scene.draws.size());
}

void Pipeline::prepareMaps(std::span<const MaterialMap> maps) const {
    checkOverrides(maps, mapState.size(), [&](unsigned i) { return mapState[i].normal; });
}

void Pipeline::commitMaps(std::span<const MaterialMap> maps) noexcept {
    cachedAlbedo.reset();
    // Keep only the final request. Superseded, never-drawn masks cannot
    // change visibility. Omission of an active mask restores the original.
    if (shadowSet) {
        for (auto& state : mapState)
            state.pendingAlpha = false;
        for (const auto& map : maps)
            if (map.channel == Channel::albedo || shaderCount) // A host shader can cut with any map.
                mapState[map.material].pendingAlpha = true;
        pendingMasks = true;
    }
    reset();
}

MaterialMapVersion Pipeline::cacheMaterialMaps(std::span<const MaterialMap> maps) {
    if (maps.empty())
        throw std::invalid_argument("A material map version requires a nonempty replacement");
    prepareMaps(maps);
    // Allocate the identity and shadow metadata before committing anything.
    // The device already owns the snapshot. No CPU texels or caller pointers survive here.
    auto albedo = std::make_shared<std::vector<unsigned>>();
    if (shadowSet)
        for (const auto& map : maps)
            if (map.channel == Channel::albedo || shaderCount)
                albedo->push_back(map.material);
    setMaterialMaps(maps);
    cachedAlbedo = std::move(albedo);
    MaterialMapVersion version;
    version.generation = cachedAlbedo;
    return version;
}

bool Pipeline::selectMaterialMaps(const MaterialMapVersion& version, bool enabled) {
    if (!cachedAlbedo || version.generation.lock() != cachedAlbedo || !selectResidentMaps(enabled))
        return false;
    if (shadowSet) {
        for (auto& state : mapState)
            state.pendingAlpha = false;
        if (enabled)
            for (auto slot : *cachedAlbedo)
                mapState[slot].pendingAlpha = true;
        pendingMasks = true;
    }
    reset();
    return true;
}

void Pipeline::setShadowPages(const render::shadows::Options& options) {
    if (!shadowSet)
        throw std::logic_error("Reserve a shadow page pool on the photometric raster pipeline");
    detail::validatePages(pageCount, pageSize, directionalRefinement, options);
    (void)render::shadows::requirePages(pageCount, options, sources);
    if (options != shadowOptions) {
        if (batch || preparing)
            throw std::logic_error("Present offscreen views before changing shadow pages");
        shadowOptions = options;
        reset();
    }
}

bool Pipeline::selectRaster(RasterProfile profile) {
    if (batch || preparing)
        throw std::logic_error("Change the raster profile between frames");
    if (activeRaster == profile)
        return true;
    if (spareRaster != profile)
        return false;
    switchRaster();
    std::swap(activeRaster, *spareRaster);
    reset();
    return true;
}

void Pipeline::reset() {
    renderer.reset();
    direct.exposureFresh = true;
    for (auto& view : views) {
        view->renderer.reset();
        view->history.exposureFresh = true;
    }
}

void Pipeline::setOutput(const Output& output) {
    detail::validateOutput(output);
    if (output.hdr != Hdr::off && !outputPass)
        throw std::invalid_argument("Output::hdr requires Quality::outputPass");
    if (batch || preparing)
        throw std::logic_error("Present the active batch before changing the output");
    applyOutput(output);
    hdrRequested = output.hdr != Hdr::off;
}

OutputState Pipeline::output() const {
    return outputState();
}

std::optional<ExposureReading> Pipeline::manualReading(const History& history) const {
    if (!history.frames)
        return std::nullopt;
    const double ev = detail::evOf(history.light.exposure);
    return ExposureReading{float(ev), history.light.exposure, float(ev), history.frames};
}

std::optional<ExposureReading> Pipeline::exposure() const {
    if (direct.effects.exposure.mode == ExposureMode::manual)
        return manualReading(direct);
    return reading(0);
}

std::optional<ExposureReading> Pipeline::exposure(unsigned target) const {
    if (target >= views.size())
        throw std::invalid_argument("Render target out of range");
    const auto& history = views[target]->history;
    if (history.effects.exposure.mode == ExposureMode::manual)
        return manualReading(history);
    return reading(1 + target);
}

void Pipeline::setTriangleOrder(std::optional<render::TriangleOrderLimits> limits) {
    if (batch)
        throw std::logic_error("Present offscreen views before changing triangle ordering");
    if (limits && gpuDeformation)
        throw std::logic_error("Triangle ordering requires CPU-visible geometry");
    order = limits ? std::make_unique<render::TriangleOrder>(*shadowScene, *limits) : nullptr;
    lastOrder = {};
    reset();
}

void Pipeline::setTargets(std::span<const RenderTarget> list) {
    if (batch || preparing)
        throw std::logic_error("Present the active batch before changing render targets");
    detail::validateTargets(list, shadowScene->materials.size(), 16384);
    if (std::ranges::equal(list, targets))
        return;
    if (!list.empty() && spareRaster)
        throw std::logic_error("Prepared raster profiles require direct rendering without offscreen targets");
    if (!list.empty() && (!photometric || tracing() || !mapState.empty() || bendSize))
        throw std::logic_error("Use photometric raster with fixed maps and no compute bend for render targets");
    std::vector<RenderTarget> specs(list.begin(), list.end());
    std::vector<std::unique_ptr<View>> next;
    next.reserve(list.size());
    for (size_t i = 0; i < list.size(); ++i)
        next.emplace_back(std::make_unique<View>(*shadowScene, shadowSet != nullptr, renderer.output().motion));
    configureTargets(list);
    targets.swap(specs);
    views.swap(next);
    renderer.reset();
}

void Pipeline::present(const Hud& hud, glm::vec4 clear) {
    // With no view drawn the window shows the clear colour and the HUD: a loading screen.
    if (!batch && (!photometric || tracing() || !mapState.empty() || bendSize))
        throw std::logic_error("A present without views needs photometric raster with fixed maps and no compute "
                               "bend. Otherwise draw a view with setHud");
    presentTargets(hud, clear);
    for (auto& view : views) {
        if (!view->used)
            view->renderer.reset();
        view->used = false;
    }
    renderer.reset();
    batch = false;
}

void Pipeline::setSunCascades(unsigned cascades, float distance) {
    auto options = shadowOptions;
    if (cascades == 0) {
        options.directional = false;
        options.sunDistance = 0;
    } else {
        options.directional = true;
        options.cascades = cascades;
        options.sunDistance = distance;
        if (!(distance > 0))
            throw std::invalid_argument("Pipeline::setSunCascades needs a positive distance in metres");
    }
    setShadowPages(options);
}

void Pipeline::prepareShadows(Packet& packet, const Lighting& light, const Effects& effects,
                              const render::Perspective& camera, unsigned target) {
    if (pendingMasks) {
        for (auto& state : mapState) {
            state.revision += state.overrideAlpha || state.pendingAlpha;
            state.overrideAlpha = state.pendingAlpha;
        }
        pendingMasks = false;
    }
    if (!mapState.empty()) {
        for (size_t i = 0; i < packet.casters.size(); ++i)
            packet.casters[i].revision = mapState[shadowScene->draws[i].material].revision;
    }
    for (size_t i = 0; i < drawRevision.size(); ++i)
        packet.casters[i].revision += drawRevision[i];
    // A surface that moves with time redraws the shadow pages its padded bounds touch.
    for (unsigned i = 0; i < packet.casters.size(); ++i)
        if (packet.motion.moved(i))
            packet.casters[i].revision += detail::VertexMotion::revision(packet.view.eyeTime.w);
    const bool active = effects.shadows && effects.measurement != Measurement::illuminance;
    shadowSet->build(pageCount, pageSize, active ? shadowOptions : render::shadows::Options{}, *shadowScene,
                     packet.instances, packet.casters, sources, light.direction, light.pointPosition,
                     effects.center, effects.extent, packet.view, &camera,
                     target == UINT32_MAX ? 0u : target + 1);
    packet.shadowWords = shadowSet->words();
    packet.changes = shadowSet->updates();
}

std::uint64_t Pipeline::setTerrainLayers(unsigned material, const render::TerrainLayers& layers,
                                         const render::Terrain& terrain) {
    if (batch || preparing)
        throw std::logic_error("Set terrain layers between frames");
    const auto& scene = renderer.source();
    if (material >= scene.materials.size())
        throw std::invalid_argument("Pipeline::setTerrainLayers material " + std::to_string(material) +
                                    " is not in the scene");
    const auto& m = scene.materials[material];
    if (terrainShader < 0 || m.shader != terrainShader)
        throw std::invalid_argument("Pipeline::setTerrainLayers material " + m.name +
                                    " must select the terrain layer program: list \"terrain_layers\" in "
                                    "Quality::shaders, stage engine_stage_terrain_layers and set Material::shader to "
                                    "its index");
    if (tracing() || !mapState.empty())
        throw std::invalid_argument("Pipeline::setTerrainLayers needs Tracing::raster and Quality::materialMaps = "
                                    "false");
    auto pack = detail::packTerrain(layers, terrain);
    terrainSlots.resize(std::max(terrainSlots.size(), scene.materials.size()), -1);
    int slot = terrainSlots[material];
    if (slot < 0) {
        slot = int(std::ranges::count_if(terrainSlots, [](int s) { return s >= 0; }));
        if (slot >= int(detail::maxTerrainMaterials))
            throw std::invalid_argument("Pipeline::setTerrainLayers takes at most 4 materials; " + m.name +
                                        " would be the fifth");
    }
    const auto bytes = layTerrain(material, unsigned(slot), pack);
    terrainSlots[material] = slot;
    return bytes;
}

std::uint64_t Pipeline::paintTerrainLayers(unsigned material, const render::Terrain& terrain, std::uint32_t column,
                                           std::uint32_t row, std::uint32_t columns, std::uint32_t rows) {
    if (batch || preparing)
        throw std::logic_error("Paint terrain layers between frames");
    if (material >= terrainSlots.size() || terrainSlots[material] < 0)
        throw std::invalid_argument("Pipeline::paintTerrainLayers material " + std::to_string(material) +
                                    " has no terrain layers: call setTerrainLayers first");
    if (!terrain.weighted() || columns == 0 || rows == 0 || column >= terrain.columns() || row >= terrain.rows() ||
        columns > terrain.columns() - column || rows > terrain.rows() - row)
        throw std::invalid_argument("Pipeline::paintTerrainLayers region (column " + std::to_string(column) + ", row " +
                                    std::to_string(row) + ", " + std::to_string(columns) + " by " +
                                    std::to_string(rows) + ") lies outside the terrain's weight map");
    const auto rgba = detail::terrainWeights(terrain, column, row, columns, rows);
    return paintTerrain(unsigned(terrainSlots[material]), column, row, columns, rows, rgba);
}

SceneStorage Pipeline::edit(const render::SceneEdit& change) {
    if (batch || preparing)
        throw std::logic_error("Edit the scene between frames");
    const auto& scene = renderer.source();
    render::checkPoser(scene, skinningSetup);
    if (tracing() || bendSize || !mapState.empty())
        throw std::logic_error("Scene edits need Tracing::raster, Quality::computeBend = false and "
                               "Quality::materialMaps = false");
    const auto before = renderer.output().instances.size();
    const auto count = scene.draws.size();
    if (count < before || count > UINT32_MAX)
        throw std::invalid_argument("A scene can only grow under its device");
    for (const auto& r : change.draws)
        if (r.first > count || r.count > count - r.first)
            throw std::invalid_argument("Edited draws are outside the scene");
    render::checkTopology(scene);
    detail::checkShaders(scene, shaderCount);
    detail::checkImages(scene, change.textures);
    // Everything that can refuse the edit has to do it before the device changes.
    renderer.checkGrowth();
    for (const auto& view : views)
        view->renderer.checkGrowth();
    const auto storage = store(change);
    const auto refresh = [&](render::Renderer<1, Packet>& view) {
        view.grow();
        for (const auto& r : change.draws)
            for (auto id = r.first; id < r.first + r.count; ++id)
                view.restart(id);
        view.output().firstDynamic = scene.deform.firstDraw;
        view.output().motion.grow(count);
        if (shadowSet)
            view.output().casters.resize(count);
    };
    refresh(renderer);
    for (auto& view : views)
        refresh(view->renderer);
    if (shadowSet) {
        drawRevision.resize(count);
        for (const auto& r : change.draws)
            for (auto id = r.first; id < r.first + r.count; ++id)
                ++drawRevision[id];
    }
    return storage;
}

void Pipeline::setLights(std::span<const render::lights::Light> lights, render::lights::Options options) {
    if (!photometric)
        throw std::logic_error("Local light lists require the photometric pipeline");
    render::lights::validate(lights, options);
    if (options == selection && std::ranges::equal(sources, lights))
        return;
    if (shadowSet)
        (void)render::shadows::requirePages(pageCount, shadowOptions, lights);
    sources.assign(lights.begin(), lights.end());
    selection = options;
    reconstructedList = options.reconstructSpots && !lights.empty() &&
                        std::ranges::all_of(lights, [](const auto& source) { return source.outer > 0; });
    direct.lightsChanged = true;
    for (auto& view : views)
        view->history.lightsChanged = true;
}

void detail::checkImages(const render::Scene& scene, std::span<const std::uint32_t> ids) {
    for (const auto id : ids) {
        if (id >= scene.textures.size())
            throw std::invalid_argument("Edited textures are outside the scene");
        const auto& image = scene.textures[id];
        if (!render::isKnownFormat(image.format))
            throw std::invalid_argument("Pipeline::edit does not support texture format " +
                                        render::formatName(image.format) + " in " + image.name);
        const bool block = render::isBlockFormat(image.format);
        if (!image.width || !image.height || !image.levels ||
            image.levels > static_cast<unsigned>(std::bit_width(std::max(image.width, image.height))) ||
            (block && (image.width % 4 || image.height % 4)))
            throw std::invalid_argument("Texture " + image.name + " has an unusable size or mip count");
    }
}

void detail::checkShaders(const render::Scene& scene, std::size_t count) {
    for (const auto& material : scene.materials) {
        if (material.shader < -1 || (material.shader >= 0 && size_t(material.shader) >= count))
            throw std::invalid_argument("Material shader index is outside Quality::shaders");
        // A host surface shader owns the instance lanes, so it draws the material without its
        // lobes. A game can switch a lobed model to a host shader and back.
        render::lobes::validate(material.lobes, material.name);
    }
}
void Pipeline::checkShaders(const render::Scene& scene) const {
    detail::checkShaders(scene, shaderCount);
}

void Pipeline::checkProfile(const render::ViewInput& input, const Lighting& lighting,
                            const Effects& effects) const {
    detail::validateFinish(effects.finish);
    detail::validateExposure(effects.exposure);
    if (effects.ambientOcclusion.enabled) {
        detail::validateOcclusion(effects.ambientOcclusion);
        if (!occlusionReserved)
            throw std::invalid_argument("Effects::ambientOcclusion requires Quality::ambientOcclusion");
    }
    const bool automatic = effects.exposure.mode == ExposureMode::automatic;
    if (automatic && !outputPass)
        throw std::invalid_argument("Effects::exposure automatic requires Quality::outputPass");
    if ((automatic || hdrRequested) && effects.measurement != Measurement::none)
        throw std::invalid_argument(
            "Effects::measurement cannot be combined with automatic exposure or HDR output");
    if (effects.finish.debug == Finish::layers && !layerInspection)
        throw std::invalid_argument("Enable Quality::layerInspection when creating the raster pipeline");
    if (effects.finish.inspectsSurface() &&
        (tracing() || effects.measurement != Measurement::none || effects.filterNormals ||
         effects.jointFiltering || input.sampling != render::Sampling::single))
        throw std::invalid_argument("Surface inspection requires single-frame raster without meters or footprint "
                                    "integration");
    effects.probes.validate();
    if (effects.probes != materials::Probes{} && !hasEnvironment)
        throw std::invalid_argument("Local probes require a baked environment");
    if (lighting.spotOuterCos > -1)
        throw std::invalid_argument("Use Pipeline::setLights to supply photometric spots");
    if (lighting.fogDensity > 0 && (!photometric || atmosphereHeight > 0))
        throw std::invalid_argument("Simple fog requires photometric rendering without atmosphere");
    detail::validateFog(effects.fog);
    if (effects.fog.enabled() && !fogTile)
        throw std::invalid_argument("Effects::fog requires Quality::fogTile");
    if (screenReflections)
        detail::validateReflections(effects.reflections, effects.screenReflections);
    else if (effects.screenReflections != ScreenReflections{})
        throw std::invalid_argument("Effects::screenReflections requires Quality::screenReflections");
    if (effects.fog.enabled() && lighting.fogDensity > 0)
        throw std::invalid_argument("Effects::fog cannot be combined with Lighting::fogDensity. Choose one fog");
    if (effects.guardHistory && (!photometric || tracing()))
        throw std::invalid_argument("History guarding requires photometric raster");
    if (effects.finish.coverageBloom && effects.finish.bloom > 0 && tracing())
        throw std::invalid_argument("Coverage bloom requires raster sample data");
    if (effects.finish.bloomFilter == BloomFilter::pyramid) {
        if (!bloomPyramid)
            throw std::invalid_argument("Finish::bloomFilter pyramid requires Quality::bloomPyramid");
        // With bloom 0 or a debug view the pyramid is off, and the combinations below are allowed.
        if (effects.finish.coverageBloom && detail::pyramidBloom(effects.finish))
            throw std::invalid_argument("Finish::bloomFilter pyramid cannot be combined with Finish::coverageBloom");
        if (effects.measurement != Measurement::none && detail::pyramidBloom(effects.finish))
            throw std::invalid_argument("Finish::bloomFilter pyramid cannot be combined with Effects::measurement");
    }
    if (effects.recenter && (!photometric || tracing() || atmosphereHeight > 0 ||
                             effects.measurement != Measurement::none ||
                             input.sampling != render::Sampling::temporal || !input.jitter))
        throw std::invalid_argument("Recentring requires jittered photometric raster colour without atmosphere");
    if (effects.exposedPeak != 0 &&
        (!photometric || !(effects.exposedPeak > 0 && effects.exposedPeak <= 65000)))
        throw std::invalid_argument("Exposed peak must be in (0, 65000] on a photometric pipeline");
    if (effects.jointFiltering &&
        (!jointFiltering || !effects.filterNormals || effects.measurement == Measurement::illuminance))
        throw std::invalid_argument(
            "Joint filtering requires its pipeline, normal filtering and colour output");
    if (!photometric &&
        (effects.measurement != Measurement::none || effects.traceLocalShadows || effects.filterNormals ||
         effects.continuousLighting || effects.environmentScale != 1))
        throw std::invalid_argument("Enable the photometric pipeline for this effect");
    if ((effects.preciseShadowDepth || effects.extendSunReceivers) && (!photometric || tracing()))
        throw std::invalid_argument("Reflective shadow options require photometric raster lighting");
    if (effects.extendSunReceivers && shadowOptions.directional)
        throw std::invalid_argument("Extended receivers require the directional reflective map");
    if (atmosphereHeight > 0) {
        const float altitude = input.camera.eye.y - effects.seaLevel;
        if (!(altitude >= 0 && altitude <= atmosphereHeight) || !effects.atmosphereSteps ||
            effects.atmosphereSteps > 128)
            throw std::invalid_argument(
                "Atmosphere requires an in-shell camera and 1 to 128 integration steps");
    } else if (effects.seaLevel != 0 || effects.atmosphereSteps != 24)
        throw std::invalid_argument("Supply a baked atmosphere to change sky integration");
    if (photometric && !(lighting.exposure >= std::numeric_limits<float>::min()))
        throw std::invalid_argument("Physical pre-exposure requires positive gain");
    if (!(effects.environmentScale >= 0 && std::isfinite(effects.environmentScale)) || effects.channel > 2 ||
        effects.measurement < Measurement::none || effects.measurement > Measurement::exposed)
        throw std::invalid_argument("Invalid environment scale or meter");
    if (effects.traceLocalShadows && !tracing())
        throw std::invalid_argument("Local ray shadows require active DXR");
    if (effects.measurement != Measurement::none && input.sampling != render::Sampling::single)
        throw std::invalid_argument("Use a single sample for linear measurements");
}

render::ShadowView lightView(const Lighting& light, const Effects& effects) {
    validateLighting(light);
    detail::validateFinish(effects.finish);
    const auto valid = [](float f) { return f >= 0 && std::isfinite(f); };
    if (!std::isfinite(effects.center.x) || !std::isfinite(effects.center.y) ||
        !std::isfinite(effects.center.z) || !valid(effects.extent) || effects.extent < .001f ||
        !valid(effects.bias) || !valid(effects.penumbra) || !valid(effects.indirect) ||
        !valid(effects.bounceRadius) || !valid(effects.feedback) || effects.feedback >= 1 ||
        !valid(effects.reflections) || !effects.samples || effects.samples > 64)
        throw std::invalid_argument("Invalid bounds, shadow, indirect or temporal parameters");
    const auto dir = glm::normalize(light.direction);
    const auto up = std::abs(dir.y) < .98f ? glm::vec3(0, 1, 0) : glm::vec3(0, 0, 1);
    const auto d = effects.extent;
    const auto view = glm::lookAtRH(effects.center + dir * d, effects.center, up);
    return {glm::orthoRH_ZO(-d, d, -d, d, 0.f, 2 * d) * view, true};
}

namespace detail {
void reverseDepth(Constants& frame, glm::vec2 planes) {
    // At clip w=d, z=n*(f-d)/(f-n). Form z directly from w. Subtracting
    // the already rounded forward projection from 1 loses the precision.
    const auto nearZ = double(planes.x), farZ = double(planes.y);
    const auto scale = nearZ / (farZ - nearZ);
    for (int i = 0; i < 4; ++i)
        frame.vp[i].z = float(((i == 3 ? farZ : 0.) - frame.vp[i].w) * scale);
}
void validatePages(unsigned count, unsigned size, bool directionalRefinement,
                   const render::shadows::Options& options) {
    if (options.refineDirectional && !directionalRefinement)
        throw std::invalid_argument("Enable Quality::directionalRefinement when creating the pipeline");
    render::shadows::validate(count, size, options);
}
void validateQuality(const Quality& quality) {
    if (std::ranges::count(quality.shaders, std::string(terrainLayersShader)) &&
        (quality.tracing != Tracing::raster || quality.computeBend || quality.materialMaps ||
         quality.alternateRaster || quality.atmosphere))
        throw std::invalid_argument("Quality::shaders lists terrain_layers, which needs Tracing::raster, "
                                    "Quality::computeBend = false, Quality::materialMaps = false, no "
                                    "Quality::alternateRaster and no Quality::atmosphere");
    if (const auto& other = quality.alternateRaster) {
        if (quality.shadowPages)
            throw std::invalid_argument("Quality::alternateRaster does not support Quality::shadowPages. Choose one "
                                        "raster profile when shadow pages or fitted sun cascades are on");
        if (!quality.photometric || quality.tracing != Tracing::raster || quality.computeBend ||
            quality.shadowPages || quality.materialMaps || quality.atmosphere ||
            quality.sampleCutouts || quality.jointFiltering || quality.differentialMotion ||
            quality.separateCoverage || quality.layerInspection)
            throw std::invalid_argument(
                "Prepared profiles require direct photometric raster without bends and with fixed maps");
        if (other->sceneSamples != 1 && other->sceneSamples != 4)
            throw std::invalid_argument("Use one or four alternate scene samples");
        if (other->shadowResolution < 32 || other->shadowResolution > 8192)
            throw std::invalid_argument("Alternate light map resolution must be 32 to 8192");
        if (*other == RasterProfile{quality.sceneSamples, quality.shadowResolution})
            throw std::invalid_argument("Choose a distinct alternate raster profile or omit it");
    }
    if (quality.ambientOcclusion) {
        // Each refusal is a row of docs/game-api.md#which-features-work-together.
        const auto refuse = [](const char* other) {
            throw std::invalid_argument(std::string("Quality::ambientOcclusion cannot be combined with ") + other +
                                        ". See docs/ambient-occlusion.md");
        };
        if (!quality.photometric)
            throw std::invalid_argument("Quality::ambientOcclusion requires Quality::photometric");
        if (quality.tracing != Tracing::raster)
            refuse("Tracing::automatic or Tracing::required");
        if (quality.alternateRaster)
            refuse("Quality::alternateRaster");
        if (quality.differentialMotion)
            refuse("Quality::differentialMotion");
        if (quality.jointFiltering)
            refuse("Quality::jointFiltering");
        if (quality.materialMaps)
            refuse("Quality::materialMaps");
        if (quality.sampleCutouts)
            refuse("Quality::sampleCutouts");
        if (quality.separateCoverage)
            refuse("Quality::separateCoverage");
        if (quality.directionalRefinement)
            refuse("Quality::directionalRefinement");
        if (quality.pageFilter != PageFilter::soft)
            refuse("PageFilter::compact or PageFilter::hard");
    }
    if (quality.outputPass && !quality.photometric)
        throw std::invalid_argument("Quality::outputPass requires Quality::photometric");
    if (quality.outputPass && quality.tracing != Tracing::raster)
        throw std::invalid_argument("Quality::outputPass cannot be combined with Tracing::automatic or Tracing::required");
    detail::validateFogGrid(quality.fogTile, quality.fogSlices);
    if (quality.fogTile) {
        if (!quality.photometric || quality.tracing != Tracing::raster)
            throw std::invalid_argument("Quality::fogTile requires Quality::photometric and Tracing::raster");
        if (quality.atmosphere)
            throw std::invalid_argument("Quality::fogTile cannot be combined with Quality::atmosphere");
        if (quality.alternateRaster)
            throw std::invalid_argument("Quality::fogTile cannot be combined with Quality::alternateRaster");
        if (quality.sampleCutouts || quality.jointFiltering || quality.differentialMotion)
            throw std::invalid_argument("Quality::fogTile cannot be combined with Quality::sampleCutouts, "
                                        "jointFiltering or differentialMotion");
    }
    if (quality.bloomPyramid && !quality.outputPass)
        throw std::invalid_argument("Quality::bloomPyramid requires Quality::outputPass");
    if (quality.screenReflections) {
        // Each refusal names the row in docs/game-api.md#which-features-work-together.
        if (!quality.photometric || quality.tracing != Tracing::raster)
            throw std::invalid_argument("Quality::screenReflections requires Quality::photometric and Tracing::raster");
        if (quality.atmosphere)
            throw std::invalid_argument("Quality::screenReflections cannot be combined with Quality::atmosphere");
        if (quality.alternateRaster)
            throw std::invalid_argument("Quality::screenReflections cannot be combined with Quality::alternateRaster");
        if (quality.sampleCutouts || quality.jointFiltering || quality.differentialMotion)
            throw std::invalid_argument("Quality::screenReflections cannot be combined with Quality::sampleCutouts, "
                                        "jointFiltering or differentialMotion");
        if (quality.shadowPages && (quality.directionalRefinement || quality.pageFilter != PageFilter::soft))
            throw std::invalid_argument("Quality::screenReflections cannot be combined with "
                                        "Quality::directionalRefinement or a compact or hard Quality::pageFilter");
        // No program both traces and occludes yet: the occlusion must darken the environment
        // fallback once and leave the traced reflection alone.
        if (quality.ambientOcclusion)
            throw std::invalid_argument("Quality::screenReflections cannot be combined with Quality::ambientOcclusion "
                                        "yet: turn one of them off");
    }
    if (quality.layerInspection && (quality.tracing != Tracing::raster || quality.separateCoverage))
        throw std::invalid_argument("Layer inspection requires raster without separate transparent coverage");
    if (quality.differentialMotion) {
        if (!quality.photometric)
            throw std::invalid_argument("Differential motion requires photometric rendering");
        if (quality.shadowPages || quality.directionalRefinement)
            throw std::invalid_argument("Differential motion does not support shadow pages");
        if (quality.atmosphere)
            throw std::invalid_argument("Differential motion does not support atmosphere");
        if (quality.sampleCutouts)
            throw std::invalid_argument("Differential motion does not support per-sample cutouts");
        if (quality.jointFiltering)
            throw std::invalid_argument("Differential motion does not support joint filtering");
    }
    if (quality.jointFiltering && (!quality.photometric || quality.tracing != Tracing::raster ||
                                   quality.shadowPages || quality.atmosphere))
        throw std::invalid_argument(
            "Joint filtering requires photometric raster without pages or atmosphere");
#ifndef ENGINE_MATERIAL_MAPS
    if (quality.materialMaps)
        throw std::invalid_argument("Build with ENGINE_MATERIAL_MAPS to enable map replacement");
#endif
    if (quality.materialMaps && !quality.photometric)
        throw std::invalid_argument("Live material maps require photometry");
    if (quality.directionalRefinement && !quality.shadowPages)
        throw std::invalid_argument("Directional refinement requires shadow pages");
    if (quality.pageFilter != PageFilter::soft &&
        (!quality.photometric || !quality.shadowPages || quality.atmosphere || quality.sampleCutouts ||
         quality.directionalRefinement))
        throw std::invalid_argument("Compact and hard page filters require a photometric page pool without atmosphere, "
                                    "cutout coverage or directional refinement");
    if (quality.separateCoverage && (!quality.photometric || quality.sceneSamples != 4))
        throw std::invalid_argument("Separate transparent coverage requires four photometric scene samples");
    if (quality.sampleCutouts && (!quality.photometric || quality.sceneSamples != 4))
        throw std::invalid_argument("Cutout coverage requires four photometric scene samples");
    if (quality.sceneSamples != 1 && !(quality.photometric && quality.sceneSamples == 4))
        throw std::invalid_argument("Use one sample or four with photometric resolve");
    if (quality.shadowPages) {
        if (!quality.photometric || quality.tracing != Tracing::raster)
            throw std::invalid_argument("Shadow pages require the photometric raster pipeline");
        render::shadows::validate(quality.shadowPages, quality.pageSize, {});
    }
    if (quality.atmosphere) {
        if (!quality.photometric)
            throw std::invalid_argument("Atmospheric scattering requires the photometric pipeline");
        render::atmosphere::validate(*quality.atmosphere);
    }
    if (quality.environment) {
        if (!quality.photometric)
            throw std::invalid_argument("Environment lighting requires the photometric pipeline");
        materials::validateEnvironment(*quality.environment);
    }
    if (!quality.shaders.empty()) {
        if (!quality.photometric || quality.tracing != Tracing::raster || quality.atmosphere ||
            quality.sampleCutouts || quality.directionalRefinement || quality.jointFiltering ||
            quality.differentialMotion || quality.separateCoverage)
            throw std::invalid_argument("Host shaders require photometric raster without atmosphere, cutout coverage, "
                                        "directional refinement, joint filtering, differential motion or separate "
                                        "coverage");
        if (quality.shaders.size() > maxShaders)
            throw std::invalid_argument("Use at most 16 host shaders");
        for (size_t i = 0; i < quality.shaders.size(); ++i) {
            const auto& name = quality.shaders[i];
            const bool valid = !name.empty() && name.size() <= 32 && std::ranges::all_of(name, [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
            });
            if (!valid || std::find(quality.shaders.begin(), quality.shaders.begin() + std::ptrdiff_t(i), name) !=
                              quality.shaders.begin() + std::ptrdiff_t(i))
                throw std::invalid_argument("Name host shaders with unique a-z, 0-9 and _ of at most 32 characters");
        }
    }
    if (quality.lobes) {
        if (!quality.photometric || quality.tracing != Tracing::raster)
            throw std::invalid_argument("Quality::lobes requires Quality::photometric with Tracing::raster");
        const std::pair<bool, const char*> refused[]{
            {quality.atmosphere != nullptr, "Quality::atmosphere"},
            {quality.sampleCutouts, "Quality::sampleCutouts"},
            {quality.directionalRefinement, "Quality::directionalRefinement"},
            {quality.jointFiltering, "Quality::jointFiltering"},
            {quality.differentialMotion, "Quality::differentialMotion"},
            {quality.separateCoverage, "Quality::separateCoverage"},
            {quality.alternateRaster.has_value(), "Quality::alternateRaster"},
            {quality.pageFilter != PageFilter::soft, "Quality::pageFilter compact or hard"},
            {quality.materialMaps, "Quality::materialMaps"},
            {quality.computeBend, "Quality::computeBend"},
        };
        for (const auto& [on, name] : refused)
            if (on)
                throw std::invalid_argument(std::string("Quality::lobes cannot be combined with ") + name);
        // The reflection history adds two textures to the lobed pass's 14 (16 of the 16 WebGPU
        // allows per stage), and the lobe programs have no reflection variant.
        if (quality.screenReflections)
            throw std::invalid_argument("Quality::lobes cannot be combined with Quality::screenReflections: on WebGPU "
                                        "the lobed pass would need 16 of the 16 sampled textures a stage allows, and "
                                        "lobed surfaces have no reflection variant. Turn one of them off");
        if (quality.shaders.size() >= maxShaders)
            throw std::invalid_argument("Quality::lobes needs one of the 16 host shader slots. Use at most 15 "
                                        "host shaders");
    }
    if (quality.shadowResolution < 32 || quality.shadowResolution > 8192)
        throw std::invalid_argument("Light map resolution must be 32 to 8192");
}
void configureAtmosphere(Constants& frame, const Effects& effects) {
    auto& p = frame.reserved[2];
    p.y = 1;
    p.z = frame.eyeTime.y - effects.seaLevel;
    p.w = float(effects.atmosphereSteps);
}
void configurePhotometry(Constants& frame, const Effects& effects, bool environment, bool local,
                         bool reconstruct) {
    const float gain = frame.ambientExposure.w;
    // The light pass and scene pass both store exposed radiance. The
    // resolved history and background must use exactly the same scale.
    frame.reserved[0] = {local ? 1.f : 0.f, float(effects.measurement), effects.traceLocalShadows ? 1.f : 0.f,
                         environment ? effects.environmentScale : 0.f};
    // A power of two preserves linear source-over and the significand.
    // Undo this attachment scale before clear, sky, display and temporal reuse.
    float scale = 1;
    if (effects.exposedPeak > 0 && effects.measurement != Measurement::illuminance)
        scale = std::ldexp(1.f, std::min(16, std::ilogb(65000. / double(effects.exposedPeak))));
    frame.reserved[1] = {gain, float(effects.channel), effects.filterNormals ? 1.f : 0.f, scale};
    frame.reserved[3] = {effects.preciseShadowDepth ? 1.f : 0.f, effects.extendSunReceivers ? 1.f : 0.f,
                         local && reconstruct ? 1.f : 0.f, 0};
    if (environment)
        frame.ambientExposure = {0, 0, 0, 1};
    else
        frame.ambientExposure.w = 1;
    frame.clear = effects.measurement != Measurement::illuminance
                      ? glm::vec4(glm::vec3(frame.clear) * gain, frame.clear.w)
                      : glm::vec4(0);
}
void validateFinish(const Finish& finish) {
    if (!std::isfinite(finish.temperature) || finish.temperature < -1.f || finish.temperature > 1.f ||
        !std::isfinite(finish.contrast) || finish.contrast < .5f || finish.contrast > 2.f ||
        !std::isfinite(finish.saturation) || finish.saturation < 0.f || finish.saturation > 2.f ||
        !std::isfinite(finish.bloom) || finish.bloom < 0.f || finish.bloom > 1.f || finish.debug < 0 ||
        finish.debug > Finish::layers || !(finish.focusDistance > 0 && std::isfinite(finish.focusDistance)) ||
        !(finish.defocus >= 0 && finish.defocus <= 32) || !(finish.shutter >= 0 && finish.shutter <= 1) ||
        !(finish.maxBlurPixels >= 1 && finish.maxBlurPixels <= 32))
        throw std::invalid_argument("Invalid display finish parameters");
}
bool pyramidBloom(const Finish& finish) noexcept {
    return finish.bloomFilter == BloomFilter::pyramid && finish.bloom > 0 && finish.debug == 0;
}
bool finishEnabled(const Finish& finish) noexcept {
    return finish.filmic || finish.temperature != 0.f || finish.contrast != 1.f ||
           finish.saturation != 1.f || finish.bloom != 0.f || finish.debug != 0 || finish.defocus > 0 || finish.shutter > 0;
}
Constants constants(const render::FramePacket<1>& packet, const Lighting& lighting, const Effects& effects,
                    unsigned resolution, unsigned firstDraw) {
    validateFinish(effects.finish);
    const auto& view = packet.view;
    const auto& sun = packet.shadowVP[0];
    const bool temporal = view.sampling == render::Sampling::temporal;
    const auto& f = effects.finish;
    // Keep the frame ABI. z is 0 for disabled, 1 for stock, 2 for per-sample extraction.
    const float finishMode = f.coverageBloom && f.bloom > 0 ? 2.f : finishEnabled(f) ? 1.f : 0.f;
    const float temporalFlags = (effects.recenter ? 1.f : 0.f) + (effects.guardHistory ? 2.f : 0.f);
    return {view.viewProjection,
            view.previousVP,
            sun,
            glm::inverse(sun),
            view.eyeTime,
            glm::vec4(lighting.ambient, lighting.exposure),
            glm::vec4(glm::normalize(lighting.direction), 0),
            glm::vec4(lighting.radiance, 0),
            glm::vec4(lighting.pointPosition, 1),
            glm::vec4(lighting.pointIntensity, view.previousTime), // w: last time for materialVertex.
            view.screen,
            {float(resolution), effects.extent, effects.bias, effects.shadows ? effects.penumbra : -1.f},
            {effects.indirect, effects.bounceRadius, effects.reflections, float(effects.samples)},
            {temporal && !view.reset ? effects.feedback : 0, temporal ? float(view.sample % 1024) : 0,
             effects.motionStart(firstDraw, packet.instances.size()), 0},
            lighting.clear,
            view.jitter,
            {},
            {f.filmic ? 1.f : 0.f, f.temperature, f.contrast, f.saturation},
            // The pyramid runs in the output pass. The resolve then adds no glow of its own.
            {pyramidBloom(f) ? 0.f : f.bloom, float(f.debug), finishMode, temporalFlags},
            {lighting.fogColor, lighting.fogDensity},
            {f.focusDistance, f.defocus, f.shutter, f.maxBlurPixels},
            effects.probes};
}
SkinUpload::SkinUpload(const render::Scene& source)
    : scene(source), count(scene.vertices.size()), draws(scene.draws.size()), first(scene.deform.firstVertex),
      draw(scene.deform.firstDraw), revision(scene.deform.revision) {
    if ((first == UINT32_MAX) != (draw == UINT32_MAX) ||
        (first != UINT32_MAX && (first >= count || draw >= scene.draws.size())))
        throw std::invalid_argument("Deformation must describe an existing vertex and draw range");
}
void SkinUpload::rebind() {
    const auto& deform = scene.deform;
    if ((deform.firstVertex == UINT32_MAX) != (deform.firstDraw == UINT32_MAX) ||
        (deform.firstVertex != UINT32_MAX &&
         (deform.firstVertex >= scene.vertices.size() || deform.firstDraw >= scene.draws.size())))
        throw std::invalid_argument("Deformation must describe an existing vertex and draw range");
    if (scene.vertices.size() < count || scene.draws.size() < draws)
        throw std::invalid_argument("A scene can only grow under its device");
    count = scene.vertices.size();
    draws = scene.draws.size();
    first = deform.firstVertex;
    draw = deform.firstDraw;
}
std::span<const std::byte> SkinUpload::changed() const {
    if (count != scene.vertices.size() || draws != scene.draws.size() ||
        first != scene.deform.firstVertex || draw != scene.deform.firstDraw)
        throw std::invalid_argument("Rebuild the device when the vertex range changes");
    if (first == UINT32_MAX || revision == scene.deform.revision)
        return {};
    return std::as_bytes(std::span(scene.vertices).subspan(first));
}
SkinUpload::Ranges SkinUpload::ranges() const {
    Ranges result;
    const auto tail = changed(); // Also enforces the fixed topology.
    if (tail.empty())
        return result;
    const auto whole = [&] {
        result.items[0] = {offset(), tail};
        result.count = 1;
        result.bytes = tail.size();
        return result;
    };
    using History = render::Scene::Deformation;
    const auto& deform = scene.deform;
    // The ring describes the latest revision only when it was the last one recorded.
    if (deform.revision != deform.recorded || deform.revision < revision ||
        deform.revision - revision > uint64_t{History::HISTORY})
        return whole();
    struct Span {
        size_t begin, end;
    };
    std::array<Span, History::HISTORY> spans{};
    size_t n = 0;
    for (uint64_t r = revision + 1, last = deform.revision;; ++r) {
        const auto& change = deform.history[History::index(r)];
        if (change.count == 0 || change.firstVertex < first || change.firstVertex >= count ||
            change.count > count - change.firstVertex)
            return whole(); // Unrecorded, overwritten or invalid history.
        const Span next{change.firstVertex, size_t(change.firstVertex) + change.count};
        size_t at = n++;
        for (; at > 0 && spans[at - 1].begin > next.begin; --at)
            spans[at] = spans[at - 1];
        spans[at] = next;
        if (r == last)
            break;
    }
    size_t merged = 0; // Union overlapping and adjacent ranges.
    for (size_t i = 1; i < n; ++i) {
        if (spans[i].begin <= spans[merged].end)
            spans[merged].end = std::max(spans[merged].end, spans[i].end);
        else
            spans[++merged] = spans[i];
    }
    n = merged + 1;
    while (n > MAX_RANGES) { // Close the smallest gap to bound copy commands.
        size_t best = 0;
        for (size_t i = 1; i + 1 < n; ++i)
            if (spans[i + 1].begin - spans[i].end < spans[best + 1].begin - spans[best].end)
                best = i;
        spans[best].end = spans[best + 1].end;
        std::copy(spans.begin() + best + 2, spans.begin() + n, spans.begin() + best + 1);
        --n;
    }
    for (size_t i = 0; i < n; ++i) {
        const auto vertices =
            std::span(scene.vertices).subspan(spans[i].begin, spans[i].end - spans[i].begin);
        const auto bytes = std::as_bytes(vertices);
        result.items[i] = {spans[i].begin * sizeof(render::Vertex), bytes};
        result.bytes += bytes.size();
    }
    result.count = n;
    // Nearly whole-tail updates (>= 3/4) are cheaper as one copy. No multiplication
    // so 32-bit size_t (wasm) cannot overflow.
    return result.bytes >= tail.size() - tail.size() / 4 ? whole() : result;
}
std::span<const render::Vertex> SkinUpload::bindPose() const {
    if (!changed().empty() || first == UINT32_MAX || count - first > 65535u * 128u)
        throw std::invalid_argument("GPU bends require an immutable deformation range");
    return std::span<const render::Vertex>(scene.vertices).subspan(first);
}
} // namespace detail
} // namespace engine::gpu
