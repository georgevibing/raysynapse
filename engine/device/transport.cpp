#include "transport.hpp"
#include "passes/submission.hpp"
#include "passes/temporal.hpp"
#include "passes/weather.hpp"
#include "../render/sun-tiles.hpp"
#include "raster-options.hpp"
#include "terrain-layers.hpp"
#include "../materials/sky.hpp"
#include "../render/atmosphere.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <iterator>

namespace engine::gpu {
namespace {
constexpr PictureLayerName layerNames[] = {
    {PictureLayer::finished, "finished", "The finished picture"},
    {PictureLayer::baseColor, "baseColor", "Colour without light"},
    {PictureLayer::roughness, "roughness", "Roughness. Black is smooth"},
    {PictureLayer::metalness, "metalness", "Metal is white"},
    {PictureLayer::occlusion, "occlusion", "Occlusion of the materials"},
    {PictureLayer::emission, "emission", "Light that surfaces send out"},
    {PictureLayer::normals, "normals", "The way surfaces face, with normal maps"},
    {PictureLayer::light, "light", "The light alone, on matte grey"},
    {PictureLayer::sunMaps, "sunMaps", "Shadow maps of the sun, one colour each"},
    {PictureLayer::triangles, "triangles", "Triangles, by the way they face"},
    {PictureLayer::facing, "facing", "Front sides blue, back sides red"},
    {PictureLayer::objects, "objects", "A colour for each instance"},
    {PictureLayer::clusters, "clusters", "Clusters of virtual geometry, one colour each"},
    {PictureLayer::textureSpace, "textureSpace", "Texture coordinates, eight fields for one repeat"},
    {PictureLayer::textureDetail, "textureDetail", "Texture levels. Cyan is the sharpest"},
    {PictureLayer::overdraw, "overdraw", "Surfaces drawn over each other"},
    {PictureLayer::brightness, "brightness", "Light after exposure. Blue is dark, red is bright"},
    {PictureLayer::headroom, "headroom", "Light above the screen's white"},
    {PictureLayer::depth, "depth", "Distance. Near is white"},
    {PictureLayer::motion, "motion", "Movement since the last frame"},
    {PictureLayer::history, "history", "Reuse of earlier frames. Red has none"},
    {PictureLayer::faults, "faults", "Light that is no number or below zero, in magenta"},
};
} // namespace
std::span<const PictureLayerName> pictureLayers() noexcept { return layerNames; }
const char* pictureLayerName(PictureLayer layer) noexcept {
    const auto found = std::ranges::find(layerNames, layer, &PictureLayerName::layer);
    return found == std::end(layerNames) ? "" : found->name;
}
std::optional<PictureLayer> pictureLayerNamed(std::string_view name) noexcept {
    for (const auto& entry : layerNames)
        if (name == entry.name)
            return entry.layer;
    return {};
}
bool Pipeline::submit(const Packet& packet, const Lighting& light, const Effects& effects,
                      FrameStats::Totals* stats, EnvironmentReport&& report) {
    // Bind this attempt to one view before any queue work. A driver may
    // accept a prefix and still have no new camera picture to publish.
    const bool window = packet.target == UINT32_MAX;
    auto& history = window ? direct : views.at(packet.target)->history;
    const auto slot = window ? 0u : packet.target + 1;
    auto result = encodeView(packet, light, effects, slot, stats);
    if (const auto* const why = packet.hidden.refused()) { // Known only while the view was recorded.
        cullingViews.at(slot).reason = why;
        cullingViews[slot].tested = false;
    }
    if (!result.picture) {
        if (packet.upscalePrepared)
            result.pending.report(history.upscale->state);
        return false;
    }

    auto& picture = *result.picture;
    activeDiffuse = picture.technique(packet.diffuseOffset != 0, packet.diffuseField);
    activeDiffuseBytes = picture.diffuseBytes;
    activePoints = picture.points;
    activeContact = picture.contact;
    activeContactLamps = picture.lamps;
    activeRays = std::move(picture.rays);
    activeScatter = picture.scatter;
    activeLayer = picture.layer;
    if (picture.volumeScale)
        volumeLayer = *picture.volumeScale;
    volumeStorage = picture.volumeBytes;
    report.weather.bytes = picture.weatherBytes;
    picture.sky.publish(report.sky, cloudsShown);
    activeSky = std::move(report.sky);
    activeWeather = std::move(report.weather);
    if (weatherReserved) {
        weatherTrack = report.track;
        weatherEyes[slot] = report.eye;
    }
    return true;
}

bool Pipeline::shows(PictureLayer layer) const {
    if (!*pictureLayerName(layer))
        return false;
    const auto finish = Finish{.debug = int(layer)};
    if (tracing() && finish.inspectsSurface())
        return false;
    return layer != PictureLayer::overdraw || layerInspection;
}
PictureLayer Pipeline::layerAfter(PictureLayer layer) const {
    const auto count = std::size(layerNames);
    auto at = size_t(std::ranges::find(layerNames, layer, &PictureLayerName::layer) - std::begin(layerNames));
    for (size_t step = 0; step < count; ++step) {
        at = (at + 1) % count;
        if (shows(layerNames[at].layer))
            break;
    }
    return at < count ? layerNames[at].layer : PictureLayer::finished;
}

void Pipeline::reserveMirror(Packet& packet, size_t count) const {
    if (!planes.empty()) {
        packet.mirrorDraws.reserve(count);
        packet.mirrorBounds.resize(count);
    }
}

void Pipeline::prepareMirror(Packet& packet, const ScreenReflections& settings) const {
    auto& mirror = packet.mirror;
    const auto& camera = packet.camera;
    const render::Frustum visible(packet.view.viewProjection);
    float nearest = camera.farClip;
    constexpr float tolerance = .002f;
    for (unsigned index = 0; index < planes.size(); ++index) {
        const auto& p = planes[index];
        const auto side = glm::cross(p.normal, p.tangent);
        const auto extent = glm::abs(p.tangent) * p.halfExtent.x + glm::abs(side) * p.halfExtent.y;
        const auto distance = glm::dot(camera.eye - p.center, p.normal);
        if (distance <= 0 || distance >= nearest || !visible.intersects({p.center, extent}))
            continue;
        // Conservative for textured roughness, host surfaces, padded geometry and occlusion.
        // The per-pixel check uses the actual shaded normal, roughness and rectangle.
        const auto receiver = [&](unsigned id) {
            const auto& inst = packet.instances[id];
            const auto& mat = shadowScene->materials[shadowScene->draws[id].material];
            if (inst.detail.w != 0 ||
                (mapState.empty() && mat.orm < 0 && mat.shader < 0 && !mat.lobes.active() &&
                 inst.surface.x > std::min(settings.maxRoughness, p.maxRoughness) + .001f))
                return false;
            const auto& box = packet.mirrorBounds[id];
            const auto delta = box.center - p.center;
            const auto overlaps = [&](glm::vec3 axis, float radius) {
                return std::abs(glm::dot(delta, axis)) <= glm::dot(box.half, glm::abs(axis)) + radius;
            };
            return overlaps(p.normal, tolerance) && overlaps(p.tangent, p.halfExtent.x) && overlaps(side, p.halfExtent.y);
        };
        if (std::ranges::any_of(packet.opaque, receiver) || std::ranges::any_of(packet.transparent, receiver)) {
            nearest = distance;
            mirror.index = index;
            mirror.plane = p;
        }
    }
    if (mirror.index == UINT32_MAX)
        return;
    mirror.size = detail::mirrorExtent(packet.temporal.width, packet.temporal.height, settings.quality);
    const auto normal = mirror.plane.normal;
    mirror.transform = detail::mirrorTransform(mirror.plane);
    const render::Frustum reflected(packet.view.viewProjection * mirror.transform);
    const auto eye = glm::vec3(mirror.transform * glm::vec4(camera.eye, 1));
    const auto forward = glm::vec3(mirror.transform * glm::vec4(camera.forward, 0));
    const auto reach = settings.maxDistance * (settings.quality == ReflectionQuality::high ? 1.f : .75f);
    std::erase_if(packet.mirrorDraws, [&](unsigned id) {
        const auto& box = packet.mirrorBounds[id];
        return glm::dot(normal, box.center - mirror.plane.center) + glm::dot(glm::abs(normal), box.half) <= 0 ||
               glm::dot(forward, box.center - eye) - glm::dot(glm::abs(forward), box.half) > reach ||
               !reflected.intersects(box);
    });
    // Narrow the current-geometry path to a shared camera footprint. Never
    // crop a second source off the mirror or infer motion from camera travel.
    if (activeRaster.sceneSamples != 1 || packet.view.sampling != render::Sampling::temporal ||
        packet.view.reset || packet.mirrorDraws.empty() || !packet.transparent.empty())
        return;
    const glm::uvec2 scene(packet.temporal.width, packet.temporal.height);
    const auto mirrorCap = detail::mirrorExtent(packet.upscale.output.width, packet.upscale.output.height);
    const bool reduced = packet.temporal.scale == TemporalScale::percent67 ||
                         packet.temporal.scale == TemporalScale::percent50 ||
                         (packet.upscalePrepared && packet.upscale.active == UpscaleActive::fsr31 &&
                          scene.x <= mirrorCap.x && scene.y <= mirrorCap.y) ||
                         (packet.upscalePrepared &&
                          (packet.upscale.active == UpscaleActive::dlss ||
                           packet.upscale.active == UpscaleActive::fsr31Runtime ||
                           packet.upscale.active == UpscaleActive::fsr4) &&
                          scene.x <= mirrorCap.x && scene.y <= mirrorCap.y);
    const auto dense = reduced ? scene : detail::mirrorExtent(scene.x, scene.y);
    const auto physical = packet.view.viewProjection;
    auto flip = glm::mat4(1);
    flip[0][0] = -1;
    const auto crop = detail::mirrorCrop(scene, dense) * flip * physical * mirror.transform;
    bool moving = false;
    for (const auto id : packet.mirrorDraws) {
        const auto& box = packet.mirrorBounds[id];
        const auto& inst = packet.instances[id];
        const auto& mat = shadowScene->materials[shadowScene->draws[id].material];
        // A flat receiver can straddle the mathematical plane by a few ulps.
        if (std::abs(glm::dot(normal, box.center - mirror.plane.center)) +
                glm::dot(glm::abs(normal), box.half) <= tolerance &&
            inst.world == inst.previous)
            continue;
        if (!detail::enclosed(crop, box.center, box.half) || !detail::enclosed(physical, box.center, box.half) ||
            id >= packet.firstDynamic || mat.shader >= 0 || mat.blend || mat.lobes.active() ||
            inst.previous[3].w != 1 || inst.detail.w == 2)
            return;
        moving |= inst.world != inst.previous;
    }
    if (moving) {
        mirror.size = dense;
        mirror.moving = true;
    }
}

// What a caller asked for. Each device then adds what it prepared, and its own reasons for a refusal.
void Pipeline::adopt(const Quality& quality) {
    outputPass = quality.outputPass;
    bloomPyramid = quality.bloomPyramid;
    focusReserved = quality.focusBlur;
    outlineSamples = quality.outlineSamples;
    patchesReserved = quality.indirectSurfaces;
    screenReflections = quality.screenReflections;
    geometryAsked = quality.virtualGeometry != 0;
    fixedScene = quality.computeBend || quality.materialMaps;
    if (quality.diffuseGrid && quality.environment)
        distantLight = detail::environmentLobes(*quality.environment);
}

void Pipeline::initShadows(const render::Scene& scene, const Quality& quality) {
    fieldProgram = quality.field;
    if (quality.reflectionTechnique == ReflectionTechnique::automatic && !quality.reflectionPlanes.empty()) {
        planes.assign(quality.reflectionPlanes.begin(), quality.reflectionPlanes.end());
        for (auto& p : planes) {
            p.normal = glm::normalize(p.normal);
            p.tangent = glm::normalize(p.tangent - p.normal * glm::dot(p.tangent, p.normal));
        }
        reserveMirror(renderer.output(), scene.draws.size());
    }
    customResolve = quality.resolve != nullptr;
    render::checkPoser(scene, quality.skinning);
    preparedOptions = detail::rasterOptions(quality);
    reconstruction = quality.temporalScale != TemporalScale::off || (quality.photometric && quality.upscale.has_value());
    activeViews = wantedViews = {quality.temporalScale, quality.temporalHistory, quality.screenReflections};
    skinningSetup = quality.skinning;
    bakedLight = quality.bakedLight;
    bakedDraws.begin(scene);
    diffuseMost = quality.diffuseDraws;
    diffuseTextureMips = quality.diffuseTextureMips && !quality.materialMaps;
    thinVertices = scene.thin.size();
    if (thinVertices) {
        thinRanges.reserve(scene.draws.size());
        for (const auto& draw : scene.draws)
            thinRanges.push_back(detail::thinRange(draw));
    }
    activeRaster = {quality.sceneSamples, quality.shadowResolution};
    spareRaster = quality.alternateRaster;
    shadowScene = &scene;
    volumePlan.reserve(quality.volumes, quality.volumeCells, quality.volumeTechnique == VolumeTechnique::reduced);
    reversedDepth = quality.reversedDepth;
    layerInspection = quality.layerInspection;
    shaderCount = quality.shaders.size();
    pictures = quality.hostPictures;
    for (std::size_t i = 0; i < quality.shaders.size(); ++i)
        if (quality.shaders[i] == terrainLayersShader)
            terrainShader = int(i);
    gpuDeformation = quality.computeBend || quality.skinning != nullptr;
    renderer.output().firstDynamic = scene.deform.firstDraw;
    if (quality.materialMaps) {
        mapState.resize(scene.materials.size());
        for (size_t i = 0; i < mapState.size(); ++i)
            mapState[i].normal = scene.materials[i].normal >= 0;
    }
    if (quality.atmosphere)
        atmosphereHeight = float(render::atmosphere::profile(*quality.atmosphere).height);
    weatherReserved = quality.weather;
    if (weatherReserved)
        renderer.output().casters.resize(scene.draws.size());
    if (!quality.shadowPages)
        return;
    automaticPages = quality.tracing == Tracing::automatic;
    pagesSelected = automaticPages;
    shadowSet = std::make_unique<render::shadows::Set>(quality.movingShadows);
    sunCache = quality.sunCache;
    keepStill = quality.movingShadows;
    directionalRefinement = quality.directionalRefinement;
    pageCount = reservedPageCount = quality.shadowPages;
    pageSize = reservedPageSize = quality.pageSize;
    if (quality.sunCascades) {
        setSunCascades(quality.sunCascades, quality.sunDistance, quality.sunReach);
        selectPagePool(pageSize, quality.sunPoolMiB);
    }
    renderer.output().casters.resize(scene.draws.size());
}

const char* detail::geometryObstacle(const Quality& quality, const render::Scene& scene, const std::filesystem::path& shaders) {
    if (!quality.photometric || quality.tracing != Tracing::raster)
        return "It needs photometric raster";
    if (!quality.shadowPages)
        return "It needs Quality::shadowPages";
    const std::array others{
        std::pair{quality.directionalRefinement, "Quality::directionalRefinement"},
        std::pair{quality.jointFiltering, "Quality::jointFiltering"},
        std::pair{quality.differentialMotion, "Quality::differentialMotion"},
        std::pair{quality.sampleCutouts, "Quality::sampleCutouts"},
        std::pair{quality.materialMaps, "Quality::materialMaps"},
        std::pair{quality.atmosphere != nullptr, "Quality::atmosphere"},
        std::pair{quality.computeBend, "Quality::computeBend"},
        std::pair{!scene.thin.empty(), "Scene::thin"},
    };
    for (const auto& [set, name] : others)
        if (set)
            return name;
#ifdef __EMSCRIPTEN__
    if (!std::filesystem::exists(shaders / "cluster-records.wgsl"))
        return "Its shaders are not staged. Call engine_stage_virtual_geometry";
    if (quality.bakedLight && !std::filesystem::exists(shaders / "baked-cluster-scene-vs.wgsl"))
        return "Its shaders for Quality::bakedLight are not staged. Call engine_stage_baked_light after engine_stage_virtual_geometry";
#elif defined(ENGINE_VULKAN)
    for (const char* name : {"cluster-records", "cluster-groups", "cluster-later", "cluster-step",
                             "cluster-plan", "cluster-again", "cluster-retry", "cluster-bins",
                             "cluster-indices", "cluster-draws", "cluster-scene-vs", "cluster-page-vs",
                             "depth-pyramid", "depth-pyramid4", "depth-pyramid-reduce"})
        if (!std::filesystem::exists(shaders / (std::string(name) + ".spv")))
            return "Its shaders are not staged. Call engine_stage_virtual_geometry";
    if (quality.bakedLight && !std::filesystem::exists(shaders / "baked-cluster-scene-vs.spv"))
        return "Its shaders for Quality::bakedLight are not staged. Call engine_stage_baked_light after engine_stage_virtual_geometry";
#else
    if (!std::filesystem::exists(shaders / "cluster-records.dxil") ||
        !std::filesystem::exists(shaders / "cluster-layer-vs.dxil"))
        return "Its shaders are not staged. Call engine_stage_virtual_geometry";
    if (quality.bakedLight && (!std::filesystem::exists(shaders / "baked-cluster-scene-vs.dxil") ||
                               !std::filesystem::exists(shaders / "baked-cluster-layer-vs.dxil")))
        return "Its shaders for Quality::bakedLight are not staged. Call engine_stage_baked_light after engine_stage_virtual_geometry";
#endif
    return nullptr;
}

const char* detail::cullingObstacle(const Quality& quality, const render::Scene& scene, const std::filesystem::path& shaders) {
    if (!quality.occlusionCulling)
        return "Quality::occlusionCulling is off";
    if (!quality.photometric || quality.tracing != Tracing::raster)
        return "It needs photometric raster";
    if (!quality.shadowPages)
        return "It needs Quality::shadowPages";
    const std::array others{
        std::pair{quality.directionalRefinement, "Quality::directionalRefinement"},
        std::pair{quality.jointFiltering, "Quality::jointFiltering"},
        std::pair{quality.differentialMotion, "Quality::differentialMotion"},
        std::pair{quality.sampleCutouts, "Quality::sampleCutouts"},
        std::pair{!scene.thin.empty(), "Scene::thin"},
    };
    for (const auto& [set, name] : others)
        if (set)
            return name;
#ifdef __EMSCRIPTEN__
    const char* const program = "hidden-draws.wgsl";
#elif defined(ENGINE_VULKAN)
    const char* const program = "hidden-draws.spv";
#else
    const char* const program = "hidden-draws.dxil";
#endif
    return std::filesystem::exists(shaders / program) ? nullptr : "Its shaders are not staged. Call engine_stage_occlusion_culling";
}

void Pipeline::prepareLobes(Packet& packet, const render::Scene& scene) {
    const auto keeps = [&](const render::Material& m) { return packet.keepsLobes(m); };
    if (std::ranges::none_of(scene.materials, keeps))
        return;
    // Behind the lights, and behind the body shade where there is some, which stands in the same list.
    if (packet.lightWords.data() != shadeWords.data())
        shadeWords.assign(packet.lightWords.begin(), packet.lightWords.end());
    packet.lobeOffset = detail::appendLobes(shadeWords, scene, packet.instances, keeps);
    packet.lightWords = shadeWords;
}
void Pipeline::prepareHidden(Packet& packet, const Effects& effects) {
    const render::Zone scope("Prepare occlusion");
    const auto& scene = renderer.source();
    auto& plan = packet.hidden;
    plan.begin(cullingRuns ? scene.draws.size() : 0);
    if (!cullingRuns)
        return;
    const auto slot = packet.target == UINT32_MAX ? 0 : 1 + packet.target;
    if (cullingViews.size() <= slot)
        cullingViews.resize(slot + 1);
    auto& view = cullingViews[slot];
    cullingReason.clear();
    if (const auto* const wait = cullingWaits(slot))
        cullingReason = wait; // For memory, because its programs are there.
    else if (effects.finish.debug == Finish::layers)
        cullingReason = "Finish::layers counts every surface";
    else if (scene.draws.size() > hidden::MOST)
        cullingReason = "The scene has more than " + std::to_string(hidden::MOST) + " draws";
    if (cullingReason.empty()) {
        const auto draws = packet.ranges.empty() ? std::span<const render::Draw>(scene.draws) : std::span<const render::Draw>(packet.ranges);
        const auto standing = packet.picked.of(clusters::Lists::CAMERA); // Clusters have a test of their own.
        for (const auto id : packet.opaque) {
            const unsigned triangles = draws[id].indexCount / 3;
            // A small emitter draws larger than its box.
            if (triangles >= hidden::LEAST && packet.instances[id].detail.w != 2 &&
                (!packet.store || std::ranges::none_of(standing, [&](const auto& bin) { return bin.draw == id; })))
                plan.add(id, packet.viewBounds[id], triangles);
        }
    }
    view.reason = cullingReason;
    view.tested = plan.active();
    if (view.tested && !view.pace.tests(cullingCounts(slot), std::uint64_t(packet.temporal.width) * packet.temporal.height, packet.store && packet.picked.active() ? hidden::COST_BESIDE_CLUSTERS : hidden::COST))
        plan.begin(0);
}

// Everything that reads the posed vertices of this frame. Whatever comes from clusters does not: those pose their own
// corners. Nor do contact shadows, light points, fog, body shade and the blur of skin, which read depth or joints.
// Rays meet the whole mesh. The views of one window frame share the pose of the first, which cannot know the others.
const char* Pipeline::posesAll(const Packet& packet, const Effects& effects) const {
    return packet.target != UINT32_MAX                       ? "A render target poses every triangle"
           : tracing() || automaticPages                     ? "Quality::tracing poses every triangle"
           : effects.diffuseLight == DiffuseLight::enhanced  ? "DiffuseLight::enhanced poses every triangle"
           : effects.finish.debug == Finish::layers          ? "Finish::layers poses every triangle"
           : !renderer.source().thin.empty()                 ? "Scene::thin poses every triangle"
                                                             : nullptr;
}

// Traced shadows meet a version of each body, wherever it stands, and the maps beside them cast from triangles too.
const char* Pipeline::posesCasters(const Packet& packet, const Lighting& light, const Effects& effects) const {
    const auto& rays = effects.rayShadows;
    const bool traces = rays.enabled && raysReady() && !effects.jointFiltering && !packet.shadowWords.empty() &&
                        (glm::any(glm::greaterThan(light.radiance, glm::vec3(0))) || (rays.lamps > 0 && detail::contactPages(packet.shadowWords)));
    return traces ? "Effects::rayShadows poses triangles for its rays" : nullptr;
}

// Which animated draws the rays of this view meet, and the simplest version of each that looks the same where it stands and
// wherever its shadow falls. One whose clusters stream keeps its map.
void Pipeline::chooseRays(Packet& packet, const Lighting& light, const Effects& effects) {
    const render::Zone scope("Select ray shadows");
    packet.rayBodies.clear(), packet.rayLevels.clear();
    const auto& scene = renderer.source();
    const auto first = scene.deform.firstDraw;
    if (first >= packet.casters.size() || !posesCasters(packet, light, effects))
        return;
    const auto lamps = effects.rayShadows.lamps;
    const auto& view = packet.view;
    const glm::vec3 eye(view.eyeTime);
    render::ShadowScale scale(view.viewProjection, glm::vec2(view.screen), eye);
    if (glm::any(glm::greaterThan(light.radiance, glm::vec3(0))))
        scale.sun(light.direction);
    if (lamps && detail::contactPages(packet.shadowWords)) {
        const auto some = detail::contactLamps(packet.lightWords, packet.shadowWords, view.viewProjection, eye, unsigned(view.screen.x), unsigned(view.screen.y), lamps);
        for (unsigned i = 0; i < some.count; ++i)
            scale.lamp(some.lamps[i].position, some.lamps[i].range);
    }
    rayCasters.clear();
    for (auto id = first; id < packet.casters.size(); ++id) {
        const auto& caster = packet.casters[id];
        const auto mesh = packet.store && !packet.choices.empty() ? packet.choices[id].mesh : render::clusters::NONE;
        if (!caster.visible || !caster.castsShadow || (mesh != render::clusters::NONE && !scene.clusters.meshes[mesh]->away.empty()))
            continue;
        packet.rayBodies.push_back(id);
        if (caster.levels.empty())
            continue;
        const auto& draw = scene.draws[id];
        const auto& world = packet.instances[id].world;
        const auto box = render::worldBounds(draw.minimum, draw.maximum, world);
        rayCasters.push_back({id - first, caster.levels, draw.indexCount / 3, render::ErrorScale::stretch(world) * scale.pixels(box), caster.levelError, scale.metre(box)});
    }
    rayVersions.choose(rayCasters, view.picture, view.reset);
    packet.rayLevels.assign(packet.casters.size() - first, 0);
    for (const auto& caster : rayCasters)
        packet.rayLevels[caster.id] = std::uint8_t(rayVersions.level(caster.id));
}

void Pipeline::preparePose(Packet& packet, const Effects& effects) {
    const auto& scene = renderer.source();
    packet.pose.all = posesAll(packet, effects);
    if (packet.pose.all)
        return;
    poseNeed.begin(scene, skinningSetup);
    const std::span<const render::Draw> chosen = packet.ranges.empty() ? std::span<const render::Draw>(scene.draws) : std::span<const render::Draw>(packet.ranges);
    const auto add = [&](std::span<const unsigned> ids, std::span<const render::Draw> draws) {
        for (const auto id : ids)
            poseNeed.add(scene, id, draws[id]);
    };
    // A draw that stands for those from clusters in a view stays in its list. It reads no vertices.
    const auto rest = [&](std::span<const unsigned> ids, std::span<const render::Draw> draws, unsigned view) {
        const auto standing = packet.store ? packet.picked.of(view) : std::span<const clusters::Lists::Bin>();
        for (const auto id : ids)
            if (id >= scene.deform.firstDraw && std::ranges::none_of(standing, [&](const auto& bin) { return bin.draw == id; }))
                poseNeed.add(scene, id, draws[id]);
    };
    rest(packet.opaque, chosen, clusters::Lists::CAMERA);
    add(packet.transparent, chosen);
    if (packet.collectMirror)
        add(packet.mirrorDraws, chosen);
    add(packet.outline.draws, chosen);
    add(packet.shadows[0], chosen);
    if (shadowSet)
        for (std::size_t i = 0; i < packet.changes.size(); ++i)
            for (const bool movers : {false, true}) {
                const auto& page = packet.changes[i];
                rest(movers ? page.movers : page.draws, page.ranges.empty() ? chosen : page.ranges, clusters::Lists::page(i, movers));
            }
    for (const auto id : packet.rayBodies)
        poseNeed.add(scene, id, detail::rayDraw(scene, packet.casters[id], packet.rayLevels, id));
    poseNeed.end(packet.pose);
}

CullingState Pipeline::occlusionCulling(unsigned target) const {
    CullingState out;
    const auto slot = target == UINT32_MAX ? 0 : 1 + target;
    out.reason = cullingRuns && slot < cullingViews.size() ? cullingViews[slot].reason : cullingReason;
    if (!cullingRuns || !out.reason.empty())
        return out;
    out.technique = CullingTechnique::occlusion;
    out.bytes = cullingBytes();
    if (slot < cullingViews.size() && cullingViews[slot].tested) {
        const auto counts = cullingCounts(slot);
        out.tested = counts[hidden::BOXES], out.hidden = counts[hidden::OBJECTS], out.triangles = counts[hidden::TRIANGLES];
    }
    return out;
}

void Pipeline::prepareGeometry(Packet& packet, const Effects& effects, bool reflecting) {
    const render::Zone scope("Choose clusters");
    using clusters::Worth;
    packet.store = packet.feed = nullptr;
    packet.picked.begin(0, 0);
    geometryComing = 0;
    geometryCasts = false;
    if (packet.target == UINT32_MAX)
        geometryShadows = {};
    if (!clusterStore)
        return;
    const auto& scene = renderer.source();
    const auto& meshes = scene.clusters.meshes;
    clusterStore->follow(scene.clusters);
    if (scene.clusters.empty()) {
        geometryWait = UNDRAWN; // For models that come later. Until then virtualGeometry() says there are none.
        return;
    }
    const auto slot = packet.target == UINT32_MAX ? 0 : 1 + packet.target;
    if (geometryDraws.size() <= slot)
        geometryDraws.resize(slot + 1), geometryKept.resize(slot + 1), geometryBodies.resize(slot + 1), geometryWorth.resize(slot + 1);
    // What the view has of them.
    bool must = false, seen = false, ready = true;
    std::uint64_t triangles = 0, detail = 0;
    float places = 0; // In the lists, for the simplest versions of all of them.
    posedDraws.clear();
    for (const auto id : packet.opaque) {
        const auto mesh = packet.choices[id].mesh;
        seen |= mesh < meshes.size() && meshes[mesh] && meshes[mesh]->body;
        if (!clusterStore->has(mesh))
            continue;
        detail += clusterStore->triangles(mesh);
        places += clusterStore->needs(mesh).places;
        must |= !clusterStore->data(mesh).body || clusterStore->streams();
        if (clusterStore->data(mesh).body) {
            triangles += (packet.ranges.empty() ? scene.draws : packet.ranges)[id].indexCount / 3;
            ready &= clusterStore->settled(mesh);
            posedDraws.push_back(id);
        }
    }
    auto& worth = geometryWorth[slot];
    const bool alone = clusterStore->bodiesAlone(), wants = worth.wants(must, triangles, packet.view.reset);
    // The first clusters wait for the pieces of every body in view and for the longest list, so that all of that does
    // not arrive in one frame. After a cut they wait for the pieces alone. Nobody sees a slow frame there.
    const bool early = alone && !(worth.hurries |= packet.view.reset);
    ready &= !early || geometryBegun();
    const bool coming = wants && !must && !worth.posed && !ready, draws = wants && !coming;
    const bool idle = alone && !draws; // The programs and their buffers can wait for a view that gains from them.
    if (draws || (coming && clusterStore->fits)) { // Who has to ask for the room asks early.
        std::ranges::sort(posedDraws); // Whoever finds no room then does not change with the camera.
        std::size_t joints = 0;
        const glm::mat4* last = nullptr;
        const auto count = [&](const Packet::Body* body) {
            if (body && body->joints.data() != std::exchange(last, body->joints.data()))
                joints += body->joints.size();
        };
        if (shadowSet && !posesAll(packet, effects)) { // A body that the view does not show may still cast a shadow into it.
            for (const auto& body : packet.bodies)
                count(&body);
        } else {
            for (const auto id : posedDraws)
                count(packet.body(id));
        }
        clusterStore->hold(joints);
    }
    const auto objects = std::size_t(std::ceil(places));
    geometryWait = alone && !wants ? nullptr : geometryWaits(slot, {packet.temporal.width, packet.temporal.height}, detail, objects, early && coming);
    if (!geometryWait && effects.finish.debug == Finish::layers)
        geometryWait = "Finish::layers counts the detail levels";
    const bool levels = geometryWait;
    if (!alone) { // What detail levels drew into the shadow pages stays there until something in a page changes.
        const auto absent = std::exchange(geometryAbsent, levels ? UINT32_MAX : clusterStore->missing() + clusterStore->coming());
        geometryStale |= absent > geometryAbsent;
    }
    worth.hurries &= coming;
    // A body that streams would show coarse pieces first at a later change, so it changes at once.
    const bool first = !std::exchange(worth.posed, draws && !levels) && !packet.view.reset && !clusterStore->streams();
    geometryCasts = draws && !levels && !first;
    const char* const whole = !wants ? FEW : coming ? COMING : first ? FEW : nullptr; // Why no body in view draws from clusters.
    geometryBodies[slot] = alone || (seen && !must) ? whole : nullptr;
    if (levels)
        return;
    if (wants && clusterStore->owes())
        packet.feed = clusterStore;
    if (!idle) {
        packet.store = clusterStore;
        packet.picked.begin(scene.draws.size(), scene.materials.size(), clusterStore->joints());
    }
    Kept kept;
    const auto keep = [&](const char* why, unsigned count = 1) {
        if (why && count && !kept.draws)
            kept.why = why;
        kept.draws += why ? count : 0;
    };
    for (const auto* list : {&packet.opaque, &packet.transparent})
        for (const auto id : *list) {
            const auto& choice = packet.choices[id];
            if (choice.mesh == clusters::NONE)
                keep(choice.refused);
            else if (!clusterStore->has(choice.mesh))
                keep(clusterStore->coming() ? clusters::COMING : "Its clusters found no room");
            else if (!draws && clusterStore->data(choice.mesh).body)
                keep(whole);
        }
    if (draws)
        for (const auto id : posedDraws) {
            const auto& choice = packet.choices[id];
            const auto* const body = choice.joints ? packet.body(id) : nullptr;
            const char* why = body ? packet.picked.pose(*clusterStore, id, choice, body->joints, body->fresh || packet.view.reset) : "DrawStyle::joints is empty";
            const bool settled = clusterStore->settled(choice.mesh);
            if (!why && (first || !settled)) // The next frame then knows how it moved.
                packet.picked.leave(id), why = settled ? FEW : COMING;
            keep(why);
        }
    geometryDraws[slot] = 0;
    if (!idle) {
        const float limit = effects.screenReflections.maxRoughness;
        const detail::Holes holes(packet.instances, std::ranges::any_of(effects.cutaways, &Cutaway::opens));
        // Whether it cuts holes or can reflect decides which program draws it.
        packet.picked.add(*clusterStore, geometryHolds(objects, 4), scene, packet.instances, packet.choices, packet.opaque, [&](unsigned id) {
            const auto& instance = packet.instances[id];
            return unsigned(holes(id)) +
                   2u * unsigned(reflecting && detail::canReflect(scene, instance, id, limit, !mapState.empty(),
                                                                    weatherReserved && effects.groundWater.shines()));
        });
        geometryDraws[slot] = unsigned(packet.picked.parts[clusters::PICTURE].seeds.size());
        keep("The view has more draws with clusters than its lists hold", packet.picked.crowded);
    }
    geometryKept[slot] = kept;
}

GeometryState Pipeline::virtualGeometry(unsigned target) const {
    GeometryState out;
    if (!geometryAsked)
        return out;
    const char* wait = !clusterStore ? nullptr : renderer.source().clusters.empty() ? "No model in the scene has clusters" : geometryWait;
    out.technique = clusterStore && !wait ? GeometryTechnique::clusters : GeometryTechnique::levels;
    out.reason = wait ? wait : geometryReason;
    if (!clusterStore || wait) {
        out.waiting = geometryComing;
        return out;
    }
    out.working = geometryBytes();
    out.capacity = clusterStore->poolBytes();
    out.used = clusterStore->used();
    out.missing = clusterStore->missing();
    out.waiting = clusterStore->waiting() + clusterStore->coming();
    out.failed = clusterStore->failed();
    if (out.failed)
        out.error = clusterStore->error();
    const auto slot = target == UINT32_MAX ? 0 : 1 + target;
    out.draws = slot < geometryDraws.size() ? geometryDraws[slot] : 0;
    if (slot < geometryKept.size() && geometryKept[slot].draws)
        out.reason = std::to_string(geometryKept[slot].draws) + (geometryKept[slot].draws == 1 ? " draw" : " draws") + " from triangles: " + geometryKept[slot].why +
                     (geometryReason.empty() ? "" : ". " + geometryReason);
    if (!slot && geometryShadows.draws)
        out.reason += (out.reason.empty() ? "" : ". ") + std::to_string(geometryShadows.draws) +
                      (geometryShadows.draws == 1 ? " shadow" : " shadows") + " from triangles: " + geometryShadows.why;
    if (slot < geometryBodies.size() && geometryBodies[slot]) { // The counters are those of an older frame.
        out.technique = GeometryTechnique::levels, out.reason = geometryBodies[slot];
        return out;
    }
    const auto& all = geometryCounts(slot);
    for (unsigned turn = 0; turn < clusters::TURNS; ++turn) {
        const auto& counts = all[turn];
        auto& coarser = turn == clusters::PICTURE ? out.coarser : out.coarserShadows;
        out.clusters += counts[clusters::DRAWN_TAIL];
        out.triangles += counts[clusters::SHOWN];
        coarser = (std::max)(coarser, std::bit_cast<float>(counts[clusters::COARSER]));
        out.full |= counts[clusters::FULL] != 0;
    }
    // A shadow page keeps what it shows until it draws again.
    for (unsigned i = 0; shadowSet && i < pageCount; ++i)
        if (shadowSet->holds(i)) {
            out.full |= geometryPages.torn(i);
            out.coarserShadows = (std::max)(out.coarserShadows, geometryPages.error(i));
        }
    return out;
}

void Pipeline::prepareGeometryPages(Packet& packet, const Lighting& light, const Effects& effects, bool tiled) {
    const render::Zone scope("Prepare cluster shadows");
    auto& picked = packet.picked;
    picked.changes.assign(packet.changes.begin(), packet.changes.end());
    // Bodies cast from clusters where the view draws them from clusters and nothing else reads their vertices. One that the
    // view does not show hands over its matrices here, with those of this frame that the view has already.
    if (geometryCasts) {
        const char* const all = posesAll(packet, effects);
        const char* const whole = all ? all : posesCasters(packet, light, effects);
        picked.casts = !whole;
        // With no posed body every lookup would fail, including offscreen casters.
        if (!packet.bodies.empty()) {
            castSeen.assign(packet.choices.size(), false);
            for (const auto& change : picked.changes)
                for (const auto* ids : {&change.draws, &change.movers})
                    for (const auto id : *ids) {
                        const auto& choice = packet.choices[id];
                        const auto* const body = choice.joints && packet.store->has(choice.mesh) && !castSeen[id] ? packet.body(id) : nullptr;
                        if (!body)
                            continue;
                        castSeen[id] = true;
                        // Without room for its matrices its triangles cast.
                        const char* const why = whole                                 ? whole
                                                : !packet.store->settled(choice.mesh) ? COMING
                                                : picked.posed(id)                    ? nullptr
                                                                                      : picked.pose(*packet.store, id, choice, body->joints, body->fresh || packet.view.reset);
                        if (why && packet.target == UINT32_MAX && !geometryShadows.draws++)
                            geometryShadows.why = why;
                    }
        }
    }
    picked.side = float(packet.shadowWords.front());
    const auto aim = clusters::aim(clusters::SHADOWS, geometryRoom());
    const detail::Holes holes(packet.instances); // Two draws of one material may differ in DrawStyle::cutoffScale.
    for (auto& change : picked.changes) {
        // Warm tiles can outlive the fitted maps that receivers still sample during admission.
        if (tiled)
            geometryPages.casters(change, packet.choices);
        // A page that never drew may take a triangle for each texel, and no more than its draws have.
        const auto still = picked.weight(*packet.store, packet.choices, change.draws), moving = picked.weight(*packet.store, packet.choices, change.movers);
        const float guess = (std::min)(float(still.triangles + moving.triangles), picked.side * picked.side);
        picked.page(std::size_t(&change - picked.changes.data()), geometryPages.expects(change.slot, guess), aim, geometryPages.begins(change.slot, change.key));
        // The pages of a turn share a list. Casters without clusters take no place in it, so they ask for no longer one.
        const auto room = geometryHolds(picked.parts[picked.turns() - 1].seeds.size() + still.draws + moving.draws);
        for (auto* ids : {&change.draws, &change.movers})
            picked.add(*packet.store, room, renderer.source(), packet.instances, packet.choices, *ids,
                       [&](unsigned id) { return unsigned(holes(id)); });
    }
    if (tiled && !picked.changes.empty()) {
        // A cached silhouette can last for many frames. Request at most one texel
        // of error and allow the extra retry for fine shadows if the list fills.
        for (auto& entry : picked.entries)
            entry.scale.y = (std::max)(entry.scale.y, entry.scale.z);
        for (unsigned turn = clusters::SHADOWS; turn < picked.turns(); ++turn)
            picked.parts[turn].fine = true;
    }
    picked.serial = geometryPages.drew(picked, packet.store->arrivals());
    packet.changes = picked.changes;
}

void Pipeline::prepareMaps(std::span<const MaterialMap> maps) const {
    preparedOptions.call(detail::Option::Pipeline_setMaterialMaps);
    detail::checkOverrides(maps, mapState.size(), [&](unsigned i) { return mapState[i].normal; });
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
    if (automaticPages)
        throw std::invalid_argument(
            "Automatic shadow pages are internal. Use Tracing::raster and reserve Quality::shadowPages for manual selection");
    preparedOptions.call(detail::Option::Pipeline_setShadowPages);
    // A lamp list must fit even when the optional sun pool is released.
    detail::validatePages(reservedPageCount, reservedPageSize, directionalRefinement, options);
    (void)render::shadows::requirePages(reservedPageCount, options, sources);
    if (options != shadowOptions) {
        if (batch || preparing)
            throw std::logic_error("Draw or present the window before changing shadow pages");
        shadowOptions = options;
        reset();
    }
    pagesSelected = true;
}

RasterStorage Pipeline::rasterStorage() const noexcept {
    RasterStorage out;
    // Both transports share equal-sized sun maps and equal-sample window images.
    const auto charge = [&](RasterProfile profile, bool camera, bool light) {
        if (camera) {
            const auto pixels = std::uint64_t(width) * height;
            out.window += pixels * 20 * profile.sceneSamples; // HDR, motion and depth
            out.histories += pixels * 16;
        }
        if (light)
            out.sun += std::uint64_t(profile.shadowResolution) * profile.shadowResolution * 20; // normals, flux and depth
    };
    charge(activeRaster, true, true);
    if (spareRaster)
        charge(*spareRaster, !upscaleInitial && spareRaster->sceneSamples != activeRaster.sceneSamples,
               spareRaster->shadowResolution != activeRaster.shadowResolution);
    if (activeViews.screenReflections)
        out.window += detail::reflectionBytes(width, height);
    if (!planes.empty() && mirrorAvailable(UINT32_MAX))
        out.window += detail::mirrorBytes(width, height, activeRaster.sceneSamples, reconstruction);
    out.pages = std::uint64_t(pageCount) * pageSize * pageSize * (keepStill ? 8 : 4);
    for (const auto& target : targets) {
        out.targets += std::uint64_t(target.width) * target.height * (20 * activeRaster.sceneSamples + 16 + 4);
        if (activeViews.screenReflections)
            out.targets += detail::reflectionBytes(target.width, target.height);
        if (!planes.empty() && mirrorAvailable(unsigned(&target - targets.data())))
            out.targets += detail::mirrorBytes(target.width, target.height, activeRaster.sceneSamples, reconstruction);
    }
    if (reconstruction || !planes.empty() || preparedOptions.active[unsigned(detail::Option::Quality_scatterBlur)])
        chargeViewStorage(out);
    return out;
}

bool Pipeline::selectRaster(RasterProfile profile) {
    if (batch || preparing)
        throw std::logic_error("Change the raster profile between frames");
    if (activeRaster == profile) {
        if (upscaleInitial) upscaleOffRaster = profile;
        return true;
    }
    if (spareRaster != profile)
        return false;
    if (!switchRaster()) return false;
    std::swap(activeRaster, *spareRaster);
    if (upscaleInitial) upscaleOffRaster = profile;
    reset();
    return true;
}

void Pipeline::selectPagePool(unsigned side, unsigned budgetMiB) {
    using namespace render::shadows;
    const auto select = [&](unsigned count, unsigned size, bool optional) {
        if (count == pageCount && size == pageSize)
            return true;
        if (!resizePages(count, size, optional))
            return false;
        pageCount = count;
        pageSize = size;
        shadowSet->reset();
        reset();
        return true;
    };
    // Budget the whole replacement while the last usable pool is still live.
    const bool asked = budgetMiB && sunCache && shadowOptions.sunDistance > 0 && reservedPageCount < TILE_COUNT;
    const unsigned need = SUN_POOL_MIB * (keepStill ? 2 : 1);
    const bool room = asked && budgetMiB >= need &&
                      (pageCount == TILE_COUNT || localMemoryHeadroom().value_or(0) >= (std::uint64_t(need) << 20));
    const bool granted = room && select(TILE_COUNT, TILE_SIDE, true);
    if (!granted)
        select(reservedPageCount, side, false);
    sunPoolRefused = asked && !granted;
}

void Pipeline::selectRaster(RasterProfile profile, unsigned cascades, float distance, unsigned pageSide,
                            float reach, unsigned sunPoolMiB) {
    if (batch || preparing)
        throw std::logic_error("Change the raster profile between frames");
    if (activeRaster != profile && spareRaster != profile)
        throw std::invalid_argument("Pipeline::selectRaster needs a prepared Quality::alternateRaster. Keep the current profile or reserve this one at construction");
    if (cascades > reservedPageCount || cascades > 4 || !std::isfinite(distance) ||
        (cascades ? distance <= 0 : distance != 0))
        throw std::invalid_argument("Pipeline::selectRaster needs enough Quality::shadowPages for 1..4 cascades and positive metres, or both zero");
    if (reach != 0 && (!cascades || !std::isfinite(reach) || reach <= distance || cascades + render::shadows::WIDE_MAPS > reservedPageCount))
        throw std::invalid_argument("Pipeline::selectRaster needs a reach beyond the distance of its cascades and two more of Quality::shadowPages, or zero");
    // Without reserved pages there is nothing to size, so a level that casts no sun may name any size.
    const auto side = pageSide && pageCount ? pageSide : reservedPageSize;
    if (side > reservedPageSize || (pageSide && !render::shadows::capacity(pageSide)))
        throw std::invalid_argument("Pipeline::selectRaster needs a supported pageSide within Quality::pageSize. Use zero for the reserved size");
    if (shadowSet) {
        setSunCascades(cascades, distance, reach);
        selectPagePool(side, sunPoolMiB);
    }
    (void)selectRaster(profile);
}

void Pipeline::initializeUpscale(const Quality& quality, bool sceneReaders) {
    upscaleInitial = quality.upscale;
    upscaleSceneReaders = sceneReaders;
    upscaleClouds = quality.openSky;
    upscaleOffRaster = upscalePreparedOffRaster;
    upscaleNativeProfile = activeViews;
    if (!upscaleInitial)
        return;
    direct.upscale = std::make_unique<upscaling::View>();
    auto& view = *direct.upscale;
    view.requested = view.state.requested = *upscaleInitial;
    view.state.requestedSamples = upscaleRequestedSamples;
    upscaling::PlanInput input;
    input.request = photometric ? Upscale{} : *upscaleInitial; // Query the complete menu without creating active histories.
    input.photometric = photometric;
    input.compositeSnapshot = hasLobes() || !lobedHosts.empty() || upscaleSceneReaders || volumePlan.capacity() || activeViews.screenReflections || upscaleClouds;
    input.output = {width, height};
    input.requestedSamples = upscaleRequestedSamples;
    input.offSamples = activeRaster.sceneSamples;
    input.temporalSampling = false; // No view asks for a history yet.
    (void)planUpscale(UINT32_MAX, input, view);
}
upscaling::Choice Pipeline::planUpscale(unsigned target, const upscaling::PlanInput& input, upscaling::View& view) {
    return photometric ? prepareUpscale(target, input, view) : passes::temporal::UpscalePolicy::plain(input, view.state);
}
void Pipeline::setUpscale(Upscale request) {
    upscaling::validate(request);
    if (batch || preparing)
        throw std::logic_error("Pipeline::setUpscale must run between frames");
    if (!direct.upscale)
        throw std::invalid_argument("Pipeline::setUpscale requires Quality::upscale and engine_stage_upscaling at construction");
    auto& view = *direct.upscale;
    if (view.requested == request)
        return;
    view.requested = view.state.requested = request;
    ++view.edits;
    view.reset = true;
}
void Pipeline::setUpscale(unsigned target, Upscale request) {
    upscaling::validate(request);
    if (target >= views.size())
        throw std::out_of_range("Pipeline::setUpscale target is out of range");
    if (batch || preparing)
        throw std::logic_error("Pipeline::setUpscale must run between frames");
    auto* view = views[target]->history.upscale.get();
    if (!view)
        throw std::invalid_argument("Pipeline::setUpscale requires Quality::upscale and engine_stage_upscaling at construction");
    if (view->requested == request)
        return;
    view->requested = view->state.requested = request;
    ++view->edits;
    view->reset = true;
}
UpscaleState Pipeline::upscaleState() const {
    return direct.upscale ? direct.upscale->state : UpscaleState{};
}
UpscaleState Pipeline::upscaleState(unsigned target) const {
    if (target >= views.size())
        throw std::out_of_range("Pipeline::upscaleState target is out of range");
    const auto& view = views[target]->history.upscale;
    return view ? view->state : UpscaleState{};
}
upscaling::PlanInput Pipeline::upscaleInput(const render::ViewInput& view, const Effects& effects, const FieldFrame& field,
                                           const upscaling::View& up, unsigned w, unsigned h) const {
    upscaling::PlanInput input;
    input.request = up.requested;
    input.photometric = photometric;
    input.output = {w, h};
    input.requestedSamples = upscaleRequestedSamples;
    input.offSamples = activeRaster.sceneSamples;
    input.jitterEnabled = view.jitter;
    input.temporalSampling = view.sampling == render::Sampling::temporal;
    input.compositeSnapshot = hasLobes() || !lobedHosts.empty() || upscaleSceneReaders || volumePlan.capacity() || activeViews.screenReflections || upscaleClouds;
    // These combinations keep the existing renderer until each has its own path.
    // Colour grading/display encoding remain supported on the plain finish.
    if (activeRaster.sceneSamples != 1 && (!spareRaster || spareRaster->sceneSamples != 1)) {
        input.allowSuperResolution = false;
        input.requiresNativeSize = true;
        input.combinationReason = UpscaleReason::combinationUnsupported;
    } else if (!photometric || tracing() || customResolve || fieldProgram.enabled() || !field.inputs.empty() || effects.resolve.enabled) {
        input.allowSuperResolution = false;
        input.requiresNativeSize = true;
        input.combinationDetail = "Full ray tracing, a custom resolve and custom field passes need the scene at native size";
    } else if (view.camera.orthographic()) {
        input.allowSuperResolution = false;
        input.combinationReason = UpscaleReason::projectionUnsupported;
    } else if (effects.finish.debug || effects.measurement != Measurement::none) {
        input.allowSuperResolution = false;
        input.requiresNativeSize = true;
        input.combinationReason = UpscaleReason::inspection;
    } else if (effects.openSky.enabled() &&
               (effects.openSky.clouds.any() || effects.openSky.highClouds.any() || cloudsShown > 0) &&
               upscaling::renderSize({w, h}, up.requested.mode).width < 256) {
        input.allowSuperResolution = false;
        input.combinationDetail = "Open sky clouds below 256 render pixels use the shared whole-sky picture without per-view cloud masks; this view keeps its existing renderer. Increase the render size for FSR.";
    }
    const bool foreground = stripWidths || solidWidths;
    const bool localBloom = effects.finish.bloom > 0 && effects.finish.bloomFilter == BloomFilter::local;
    const bool compactBlur = (!focusReserved && effects.finish.defocus > 0) || effects.finish.shutter > 0;
    input.spatialNeedsDepth = foreground || (detail::focusTechnique(detail::defocuses(effects), focusReserved) == FocusTechnique::layered) || outlineSamples || effects.debugDraw || activeViews.screenReflections || weatherReserved || atmosphereHeight > 0;
    // Marked thin foreground with lens effects, capped solids and coverage
    // bloom keep their stock fallbacks.
    if (solidWidths) {
        input.allowSuperResolution = false;
        input.requiresNativeSize = true;
        input.combinationReason = UpscaleReason::thinForegroundUnsupported;
        input.combinationDetail = "Marked thin solids with unmarked caps need the native-size stock depth test to keep their cap and shaft together";
    } else if (foreground && (compactBlur || localBloom)) {
        input.allowSuperResolution = false;
        input.combinationDetail = "Compact focus blur, motion blur and local bloom with marked thin foreground need the stock resolve";
    } else if (localBloom && effects.finish.coverageBloom) {
        input.allowSuperResolution = false;
        input.combinationDetail = "Coverage bloom needs per-sample coverage, while the FSR result carries physical depth; disable coverageBloom to use FSR";
    }
    input.allowTemporal = photometric && !tracing() && !customResolve && !fieldProgram.enabled();
    const bool compatible = input.allowTemporal && !(solidWidths && !stripWidths) &&
                            !(activeViews.screenReflections && !planes.empty() && (stripWidths || solidWidths || hasLobes()));
    for (auto& path : input.temporal)
        path = {reconstruction, compatible, true, compatible ? UpscaleReason::none : UpscaleReason::combinationUnsupported};
    return input;
}

void Pipeline::selectViews(const ViewProfile& profile) {
    if (batch || preparing)
        throw std::logic_error("Select views between frames");
    if (profile.temporalScale < TemporalScale::off || profile.temporalScale > TemporalScale::percent50 ||
        profile.temporalHistory < TemporalHistory::automatic || profile.temporalHistory > TemporalHistory::surface)
        throw std::invalid_argument("Pipeline::selectViews needs a TemporalScale and a TemporalHistory");
    if (profile.temporalScale != TemporalScale::off && !reconstruction)
        throw std::invalid_argument("Pipeline::selectViews needs Quality::temporalScale at construction to reconstruct detail");
    if (profile.screenReflections && !screenReflections)
        throw std::invalid_argument("Pipeline::selectViews needs Quality::screenReflections at construction to reflect");
    if (profile == wantedViews)
        return;
    const bool ready = configureViews(profile);
    wantedViews = profile;
    if (ready)
        acceptViews(profile);
}

void Pipeline::acceptViews(const ViewProfile& profile) {
    activeViews = profile;
    ++viewSet;
    upscaleNativeProfile = profile;
    reset();
}

void Pipeline::reset() {
    renderer.reset();
    direct.exposureFresh = true;
    if (direct.upscale) direct.upscale->reset = true;
    for (auto& view : views) {
        view->renderer.reset();
        view->history.exposureFresh = true;
        if (view->history.upscale) view->history.upscale->reset = true;
    }
}

void Pipeline::setOutput(const Output& output) {
    requireDrawable();
    detail::validateOutput(output);
    if (output.hdr != Hdr::off && !outputPass)
        throw std::invalid_argument("Output::hdr requires Quality::outputPass");
    if (batch || preparing)
        throw std::logic_error("Draw or present the window before changing the output");
    applyOutput(output);
    hdrRequested = output.hdr != Hdr::off;
}

OutputState Pipeline::output() const {
    auto state = outputState();
    state.width = width;
    state.height = height;
    return state;
}

std::optional<ExposureReading> Pipeline::manualReading(const History& history) const {
    if (!history.frames)
        return std::nullopt;
    const double ev = detail::evOf(history.light.exposure);
    return ExposureReading{float(ev), history.light.exposure, float(ev), history.frames};
}

std::optional<ExposureReading> Pipeline::exposure() const {
    requireHistory();
    if (direct.effects.exposure.mode == ExposureMode::manual)
        return manualReading(direct);
    return reading(0);
}

std::optional<ExposureReading> Pipeline::exposure(unsigned target) const {
    if (target >= views.size())
        throw std::invalid_argument("Render target out of range");
    requireHistory();
    const auto& history = views[target]->history;
    if (history.effects.exposure.mode == ExposureMode::manual)
        return manualReading(history);
    return reading(1 + target);
}

void Pipeline::setTriangleOrder(std::optional<render::TriangleOrderLimits> limits) {
    if (batch)
        throw std::logic_error("Draw or present the window before changing triangle ordering");
    if (limits)
        preparedOptions.call(detail::Option::Pipeline_setTriangleOrder);
    order = limits ? std::make_unique<render::TriangleOrder>(*shadowScene, *limits) : nullptr;
    lastOrder = {};
    reset();
}

void Pipeline::setTargets(std::span<const RenderTarget> list) {
    requireDrawable();
    if (batch || preparing)
        throw std::logic_error("Draw or present the window before changing render targets");
    if (!list.empty() && (customResolve || fieldProgram.enabled()))
        throw std::invalid_argument("Programmable fields and resolves need the primary window");
    detail::validateTargets(list, shadowScene->materials.size(), 16384);
    if (std::ranges::equal(list, targets))
        return;
    if (!list.empty()) {
        auto options = preparedOptions;
        // Optional upscaling prepares the camera and target attachments together.
        // All other target restrictions still apply.
        if (upscaleInitial) options[detail::Option::Quality_alternateRaster] = false;
        options.call(detail::Option::Pipeline_setTargets);
        if (!photometric || tracing())
            throw std::invalid_argument("Pipeline::setTargets needs Quality::photometric with Tracing::raster");
    }
    std::vector<RenderTarget> specs(list.begin(), list.end());
    std::vector<std::unique_ptr<View>> next;
    next.reserve(list.size());
    for (size_t i = 0; i < list.size(); ++i)
        next.emplace_back(std::make_unique<View>(*shadowScene, shadowSet != nullptr || weatherReserved, renderer.output().motion));
    for (auto& view : next) {
        reserveMirror(view->renderer.output(), shadowScene->draws.size());
        if (upscaleInitial) {
            view->history.upscale = std::make_unique<upscaling::View>();
            auto& up = *view->history.upscale;
            up.requested = up.state.requested = *upscaleInitial;
            up.state.requestedSamples = upscaleRequestedSamples;
        }
    }
    ++targetTries; // Before the change of the samples: another set is another try.
#ifdef __EMSCRIPTEN__
    configureTargets(list);
#else
    const bool retirePair = upscaleInitial && !list.empty() && spareRaster;
    const bool switchPair = retirePair && activeRaster.sceneSamples != 1 && spareRaster->sceneSamples == 1 && switchRaster(true);
    if (switchPair) {
        std::swap(activeRaster, *spareRaster);
    }
    try {
        configureTargets(list);
    } catch (...) {
        if (switchPair && switchRaster(true)) {
            std::swap(activeRaster, *spareRaster);
        }
        throw;
    }
    if (retirePair) {
        spareRaster.reset();
        upscaleOffRaster = activeRaster;
        preparedOptions[detail::Option::Quality_alternateRaster] = false;
        reset();
    }
#endif
    targets.swap(specs);
    views.swap(next);
    ++targetSet;
    batch.configure(targets.size());
#ifndef __EMSCRIPTEN__
    if (upscaleInitial) {
        for (unsigned i = 0; i < views.size(); ++i) {
            auto& view = views[i]->history.upscale;
            upscaling::PlanInput input;
            input.request = photometric ? Upscale{} : view->requested;
            input.photometric = photometric;
            input.compositeSnapshot = hasLobes() || !lobedHosts.empty() || upscaleSceneReaders || volumePlan.capacity() || activeViews.screenReflections || upscaleClouds;
            input.output = {targets[i].width, targets[i].height};
            input.requestedSamples = upscaleRequestedSamples;
            input.offSamples = activeRaster.sceneSamples;
            input.temporalSampling = false; // No view asks for a history yet.
            (void)planUpscale(i, input, *view);
        }
    }
#endif
}

bool Pipeline::holdWindow(uint32_t shown) {
    if (!batch.holds(shown))
        return false;
    if (direct.upscale)
        upscaling::held(*direct.upscale);
    endBatch();
    return true;
}

void Pipeline::endBatch() {
    const auto drawn = batch.end();
    for (size_t i = 0; i < views.size(); ++i)
        if (!(drawn >> i & 1)) {
            views[i]->renderer.reset();
            if (views[i]->history.upscale) views[i]->history.upscale->skipped = true;
        }
#ifndef __EMSCRIPTEN__
    finishVendorFrame();
#endif
}

void Pipeline::setHud(const Hud& hud) {
    // Any declared target will do here. It can get its picture between now and the draw.
    std::array<uint8_t, maxTargets> declared;
    declared.fill(1);
    storeHud(hud, std::span(declared).first(targets.size()));
    shownTargets = detail::Batch::shown(hud.quads());
}

void Pipeline::present(const Hud& hud, glm::vec4 clear) {
#ifdef __EMSCRIPTEN__
    settleWindow();
    if (upscaleInitial && !prepareTargetFrame())
        return;
#endif
    if (holdWindow(detail::Batch::shown(hud.quads())))
        return;
    // With no view drawn the window shows the clear colour and the HUD: a loading screen.
    if (!batch && (!photometric || tracing() || !mapState.empty() || bendSize))
        throw std::logic_error("A present without views needs photometric raster with fixed maps and no compute "
                               "bend. Otherwise draw a view with setHud");
    presentTargets(hud, clear);
    endBatch();
    renderer.reset();
    windowLight = DiffuseLight::off; // The targets have the store of bounce light to themselves.
}

void Pipeline::setSunCascades(unsigned cascades, float distance, float reach) {
    preparedOptions.call(detail::Option::Pipeline_setSunCascades);
    auto options = shadowOptions;
    if (cascades == 0) {
        options.directional = false;
        options.sunDistance = options.sunReach = 0;
    } else {
        options.directional = true;
        options.cascades = cascades;
        options.sunDistance = distance;
        options.sunReach = reach;
        if (!(distance > 0))
            throw std::invalid_argument("Pipeline::setSunCascades needs a positive distance in metres");
    }
    setShadowPages(options);
}

bool Pipeline::prepareShadows(Packet& packet, const Lighting& light, const Effects& effects,
                              const render::Perspective& camera, unsigned target) {
    const render::Zone scope("Prepare shadows");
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
    // The transparent caster threshold changes with the active lobe program.
    if (effects.disableLobes)
        for (auto& caster : packet.casters)
            caster.revision ^= uint64_t(1) << 63;
    // A surface that moves with time redraws the shadow pages its padded bounds touch.
    for (unsigned i = 0; i < packet.casters.size(); ++i)
        if (packet.motion.moved(i)) {
            packet.casters[i].revision += detail::VertexMotion::revision(packet.view.eyeTime.w);
            packet.casters[i].moves = packet.casters[i].otherTriangles = true;
        }
    const bool active = effects.shadows && effects.measurement != Measurement::illuminance;
    if (active && !pagesSelected) {
        constexpr auto reason =
            "Quality::shadowPages reserved but unused. Set Quality::sunCascades with Quality::sunDistance, "
            "call Pipeline::setShadowPages or Pipeline::setSunCascades, or set shadowPages to zero. Using the sun map.";
        passes::warn(reason);
        pagesSelected = true;
    }
    render::shadows::Options fallback;
    if (automaticPages && active) {
        fallback.divisions = 1;
        fallback.point = glm::any(glm::greaterThan(light.pointIntensity, glm::vec3(0)));
        if (effects.traceLocalShadows)
            for (unsigned i = 0; i < std::min<std::size_t>(7, sources.size()); ++i)
                fallback.lights.push_back(i);
    }
    const auto& selected = automaticPages ? fallback : shadowOptions;
    // A planar mirror shades points outside the view, and fog reads the sun in the air.
    const auto readers = packet.mirror.index != UINT32_MAX ? render::shadows::Readers::anywhere
                         : effects.fog.enabled() || packet.weather.misty ? render::shadows::Readers::view
                                                                                 : render::shadows::Readers::surfaces;
    const unsigned viewId = target == UINT32_MAX ? 0u : target + 1;
    const clusters::Store* dependencies = nullptr;
    using render::shadows::SunFallback;
    const bool supported = selected.cache && !selected.allPages && !selected.refineDirectional &&
                           !camera.orthographic() && viewId < 0x3fff &&
                           std::ranges::none_of(selected.directionalDivisions, [](unsigned n) { return n > 1; });
    const auto reason = !sunCache ? SunFallback::disabled
                      : sunPoolRefused ? SunFallback::memory
                      : !supported ? SunFallback::unsupported
                      : pageCount <= 16 ? SunFallback::capacity : SunFallback::none;
    bool tiled = reason == SunFallback::none && selected.directional && selected.sunDistance > camera.nearClip;
    if (tiled && packet.store) {
        packet.store->trackTiles();
        dependencies = packet.store;
    }
    if (packet.store) {
        if (std::exchange(geometryStale, false) && !tiled)
            for (unsigned slot = 0; slot < pageCount; ++slot)
                shadowSet->redraw(slot);
        const auto finished = geometryFinished(target == UINT32_MAX ? 0 : 1 + target);
        for (const auto slot : geometryPages.again(finished, clusters::aim(clusters::SHADOWS, geometryRoom()),
                                                    packet.store->arrivals(), packet.store->quiet(), dependencies))
            shadowSet->redraw(slot);
    }
    if (!active) {
        shadowSet->rest(pageCount, pageSize, sources);
        packet.shadowWords = shadowSet->words();
        packet.changes = {};
        return false;
    }
    if (tiled) {
        const auto detail = [&](unsigned id) -> std::uint64_t {
            if (!packet.store || !packet.store->has(packet.choices[id].mesh))
                return 0;
            const auto& choice = packet.choices[id];
            return (std::uint64_t(choice.mesh + 1) << 32) | std::bit_cast<unsigned>(choice.texels);
        };
        tiled = render::shadows::detail::SunTiles::build(*shadowSet, pageCount, pageSize, selected, *shadowScene,
                                                        packet.instances, packet.casters, light.direction, packet.view, camera,
                                                        viewId, sources, detail, light.pointPosition, readers);
    }
    if (!tiled) {
        if (render::shadows::detail::ScrollAccess::forceFullRedrawForTest())
            for (unsigned slot = 0; slot < pageCount; ++slot)
                shadowSet->redraw(slot);
        shadowSet->build(pageCount, pageSize, selected, *shadowScene,
                         packet.instances, packet.casters, sources, light.direction, light.pointPosition,
                         effects.center, effects.extent, packet.view, &camera,
                         viewId, readers);
        if (selected.directional && selected.sunDistance > 0)
            render::shadows::detail::SunTiles::fellBack(*shadowSet, reason);
    }
    packet.shadowWords = shadowSet->words();
    packet.changes = shadowSet->updates();
    return tiled;
}

void Pipeline::prepareWeather(Packet& packet, const Effects& effects, unsigned target, glm::uvec2 size, bool cut,
                              EnvironmentReport& pending) {
    auto& report = pending.weather;
    auto& work = packet.weather;
    const auto& weather = effects.weather;
    const auto slot = target == UINT32_MAX ? 0u : 1 + target;
    const auto numbers = render::weather::derive(weather);
    auto looks = numbers; // Of the drops alone, so that visibility means what it says.
    looks.rain *= effects.weatherLook.veil;
    const bool shown = effects.measurement != Measurement::illuminance && !effects.finish.inspectsSurface();
    weatherEyes.resize(std::max<std::size_t>(weatherEyes.size(), slot + 1));
    const passes::weather::Exposure exposure(weatherEyes[slot], weather, looks, effects.weatherLook,
                                              packet.camera, size, cut, shown);
    pending.eye = exposure.next;
    work = {};
    work.drops = exposure.drops;
    work.ground = shown && effects.groundWater.any();
    auto lean = detail::fallLean(weather, numbers);
    if (work.drops.count || work.ground) {
        // What has fallen stays where it fell when the wind turns later.
        if (weather.precipitation <= 0 && pending.eye.lastLean)
            lean = *pending.eye.lastLean;
        pending.eye.lastLean = lean;
        work.shelter = &shelterPlan.update(slot, *shadowScene, packet.instances, packet.casters, drawRevision, packet.camera.eye, lean);
    }
    work.header = detail::groundHeader(effects.groundWater, weather, numbers, lean);
    work.medium = detail::weatherMedium(detail::weatherAir(weather, numbers, work.drops.count > 0, effects.openSky.enabled() ? &effects.openSky.air : nullptr), packet.camera, {});
    work.misty = shown && detail::weatherInAir(work.medium.air);
    report.numbers = numbers;
    report.drops = work.drops.drops;
    report.sheltered = work.shelter != nullptr;
    report.reason = weather.precipitation <= 0 || work.drops.count ? ""
                           : packet.camera.orthographic()                 ? "Drops need a perspective camera"
                           : !shown                                       ? "This view shows a measurement or a layer of its surfaces"
                                                                          : "WeatherLook::detail is zero, so rain is in the air alone";
}

std::uint64_t Pipeline::setTerrainLayers(unsigned material, const render::TerrainLayers& layers,
                                         const render::Terrain& terrain) {
    requireDrawable();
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
    requireDrawable();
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

std::uint64_t Pipeline::paint(unsigned picture, const PictureRect& where, std::span<const std::uint8_t> pixels,
                              unsigned stride) {
    requireDrawable();
    if (batch || preparing)
        throw std::logic_error("Paint pictures between frames");
    const auto row = detail::checkPaint(pictures, picture, where, pixels.size(), stride);
    paintPicture(picture, where, pixels, row);
    return std::uint64_t(where.width) * where.height * detail::texelBytes(pictures[picture].format);
}

SceneStorage Pipeline::edit(const render::SceneEdit& change) {
    if (batch || preparing)
        throw std::logic_error("Edit the scene between frames");
    const auto& scene = renderer.source();
    render::checkPoser(scene, skinningSetup);
    detail::checkSkinWrites(skinningSetup, change.vertices);
    detail::checkThinLayout(scene, thinVertices, change, thinRanges);
    preparedOptions.call(detail::Option::Pipeline_edit);
    detail::checkBaked(scene, bakedLight, change.vertices);
    if (!editable())
        throw std::logic_error("Scene edits need Tracing::raster, Quality::computeBend = false and "
                               "Quality::materialMaps = false");
    if (change.levelsOnly)
        return editLevels(change);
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
    renderer.checkGrowth(true);
    for (const auto& view : views)
        view->renderer.checkGrowth(true);
    const auto storage = store(change);
    poseNeed.edited(change);
    bakedDraws.edited(change);
    editDiffuse(change);
    const auto refresh = [&](render::Renderer<1, Packet>& view) {
        view.grow(true);
        view.output().diffuseCells = 0; // Even an unchanged draw ID can now name another mesh.
        for (const auto& r : change.draws)
            for (auto id = r.first; id < r.first + r.count; ++id)
                view.restart(id);
        view.output().firstDynamic = scene.deform.firstDraw;
        view.output().motion.grow(count);
        reserveMirror(view.output(), count);
        if (shadowSet || weatherReserved)
            view.output().casters.resize(count);
    };
    refresh(renderer);
    for (auto& view : views)
        refresh(view->renderer);
    if (shadowSet || weatherReserved) {
        drawRevision.resize(count);
        for (const auto& r : change.draws)
            for (auto id = r.first; id < r.first + r.count; ++id)
                ++drawRevision[id];
    }
    return storage;
}

// Images that show the same with other mip levels. Nothing on screen starts again. Only the shadow of a surface that an
// image cuts out can look different.
SceneStorage Pipeline::editLevels(const render::SceneEdit& change) {
    const auto& scene = renderer.source();
    if (!change.vertices.empty() || !change.indices.empty() || !change.draws.empty() ||
        scene.draws.size() != renderer.output().instances.size())
        throw std::invalid_argument("SceneEdit::levelsOnly takes images alone");
    detail::checkImages(scene, change.textures);
    const auto storage = store(change);
    if (shadowSet) {
        std::vector<bool> cut(scene.materials.size());
        bool any = false;
        for (std::size_t i = 0; i < cut.size(); ++i) {
            const auto& m = scene.materials[i];
            cut[i] = m.cutoff > 0 && m.albedo >= 0 && std::ranges::find(change.textures, std::uint32_t(m.albedo)) != change.textures.end();
            any |= cut[i];
        }
        for (std::size_t id = 0; any && id < scene.draws.size(); ++id)
            drawRevision[id] += cut[scene.draws[id].material];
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
        (void)render::shadows::requirePages(reservedPageCount, shadowOptions, lights);
    sources.assign(lights.begin(), lights.end());
    selection = options;
    layeredLamps = std::ranges::any_of(lights, [](const auto& source) {
        return (~source.layers & render::lights::LAYERS) != 0;
    });
    reconstructedList = options.reconstructSpots && !lights.empty() &&
                        std::ranges::all_of(lights, [](const auto& source) { return source.outer > 0; });
    direct.lightsChanged = true;
    for (auto& view : views)
        view->history.lightsChanged = true;
}

void Pipeline::setVolumes(std::span<const Volume> volumes, double seconds) {
    preparedOptions.call(detail::Option::Pipeline_setVolumes);
    volumePlan.set(volumes, seconds, sources.size());
}

VolumeState Pipeline::volumeState() const {
    return volumePlan.state(volumeLayer, volumeStorage);
}

void Pipeline::setBodyShade(std::span<const render::shade::Capsule> capsules, const render::shade::Options& options) {
    if (!photometric)
        throw std::logic_error("Body shade requires the photometric pipeline");
    render::shade::validate(capsules, options);
    shadeCapsules.assign(capsules.begin(), capsules.end());
    shadeOptions = options;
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
        // Lobes beside a host shader are fine: without LOBES it draws the material without them. A game
        // can switch a lobed model to a host shader and back.
        render::lobes::validate(material.lobes, material.name);
    }
}
void Pipeline::checkShaders(const render::Scene& scene) const {
    detail::checkThinLayout(scene, thinVertices);
    detail::checkBaked(scene, bakedLight, {});
    detail::checkShaders(scene, shaderCount);
}

Lighting Pipeline::skyLighting(const Lighting& given, const Effects& effects, glm::vec3 eye, unsigned target,
                               render::SkyTier asked, OpenSkyState& report) {
    report.asked = asked, report.tier = effects.openSky.tier;
    report.reason = asked == report.tier ? "" : "The sky has one tier for all views of a frame, that of the window";
    if (!effects.openSky.enabled()) {
        report.light = {};
        return given;
    }
    // Every view of a frame has the sun of the window, or shadow pages that they share would differ.
    const bool window = target == UINT32_MAX;
    if (window || !skyWindow)
        skyEye = eye.y;
    skyWindow |= window;
    report.light = render::openSkyLight(effects.openSky, skyEye);
    auto lighting = given;
    lighting.direction = report.light.direction;
    lighting.radiance = report.light.radiance;
    if (weatherReserved && effects.weather.any()) { // Thick weather spreads the sun over the whole sky, where clouds let it through.
        const auto numbers = render::weather::derive(effects.weather);
        const auto light = detail::weatherLight(detail::weatherAir(effects.weather, numbers, false, &effects.openSky.air), skyEye, lighting.direction, lighting.radiance);
        lighting.radiance *= light.beam;
        lighting.ambient += light.spread * detail::sunPastClouds(effects.openSky, {eye.x, eye.z});
    }
    return lighting;
}
void Pipeline::checkProfile(const render::ViewInput& input, const Lighting& lighting,
                            const Effects& effects) const {
    detail::validateResolve(customResolve, effects);
    detail::frameOptions(preparedOptions, effects, bool(shadowOptions.directional)).check();
    if (effects.diffuseLight < DiffuseLight::off || effects.diffuseLight > DiffuseLight::probes)
        throw std::invalid_argument("Unknown Effects::diffuseLight technique");
    if (effects.probeTracing != ProbeTracing::software && effects.probeTracing != ProbeTracing::preferHardware)
        throw std::invalid_argument("Unknown Effects::probeTracing value");
    if (effects.lightPoints != LightPoints::automatic && effects.lightPoints != LightPoints::everyPixel)
        throw std::invalid_argument("Unknown Effects::lightPoints value");
    if (effects.diffuseSamples != 4 && effects.diffuseSamples != 8 && effects.diffuseSamples != 16)
        throw std::invalid_argument("Effects::diffuseSamples must be 4, 8 or 16");
    if (effects.indirectGrid < 1 || effects.indirectGrid > 8)
        throw std::invalid_argument("Effects::indirectGrid must be 1..8");
    detail::validateFinish(effects.finish);
    detail::validateExposure(effects.exposure);
    if (effects.ambientOcclusion.enabled)
        detail::validateOcclusion(effects.ambientOcclusion);
    if (effects.contactShadows.enabled)
        detail::validateContact(effects.contactShadows);
    if (effects.rayShadows.enabled)
        detail::validateRays(effects.rayShadows);
    if (hdrRequested && effects.measurement != Measurement::none)
        throw std::invalid_argument("Effects::measurement cannot use HDR. Choose SDR with Pipeline::setOutput");
    if (effects.finish.debug == Finish::layers && !layerInspection)
        throw std::invalid_argument("Enable Quality::layerInspection when creating the raster pipeline");
    if (effects.finish.inspectsSurface() &&
        (tracing() || effects.measurement != Measurement::none || effects.filterNormals ||
         effects.jointFiltering || input.sampling != render::Sampling::single))
        throw std::invalid_argument("A layer of the surfaces requires raster without Effects::measurement");
    effects.probes.validate();
    if (lighting.spotOuterCos > -1)
        throw std::invalid_argument("Use Pipeline::setLights to supply photometric spots");
    if (patchesReserved && lighting.fogDensity > 0)
        throw std::invalid_argument("Quality::indirectSurfaces cannot use Lighting::fogDensity. Set the density to zero or disable indirect surfaces");
    if (lighting.fogDensity > 0 && (!photometric || atmosphereHeight > 0))
        throw std::invalid_argument("Simple fog requires photometric rendering without atmosphere");
    detail::validateFog(effects.fog);
    if (effects.openSky.enabled())
        render::validateOpenSky(effects.openSky);
    render::weather::validate(effects.weather);
    render::weather::validate(effects.groundWater);
    detail::validateLook(effects.weatherLook);
    detail::validateOutlines(effects.outlines, effects.outlineMargin);
    detail::validateCutaways(effects.cutaways);
    if (screenReflections)
        detail::validateReflections(effects.reflections, effects.screenReflections);
    if (effects.fog.enabled() && lighting.fogDensity > 0)
        throw std::invalid_argument("Effects::fog cannot be combined with Lighting::fogDensity. Choose one fog");
    if (effects.guardHistory && (!photometric || tracing()))
        throw std::invalid_argument("History guarding requires photometric raster");
    if (effects.finish.coverageBloom && effects.finish.bloom > 0 && tracing())
        throw std::invalid_argument("Coverage bloom requires raster sample data");
    // Off in a debug view and at zero, where the combinations below are allowed.
    if (detail::sharpens(effects.finish)) {
        if (!outputPass)
            throw std::invalid_argument("Finish::sharpen requires Quality::outputPass");
        if (effects.measurement != Measurement::none)
            throw std::invalid_argument("Finish::sharpen cannot be combined with Effects::measurement");
    }
    if (effects.finish.bloomFilter == BloomFilter::pyramid) {
        if (!bloomPyramid)
            throw std::invalid_argument("Finish::bloomFilter pyramid requires Quality::bloomPyramid");
        // With bloom 0 or a debug view the pyramid is off, and the combinations below are allowed.
        if (effects.finish.coverageBloom && detail::pyramidBloom(effects.finish))
            throw std::invalid_argument("Finish::bloomFilter pyramid cannot be combined with Finish::coverageBloom");
        if (effects.measurement != Measurement::none && detail::pyramidBloom(effects.finish))
            throw std::invalid_argument("Finish::bloomFilter pyramid cannot be combined with Effects::measurement");
    }
    if (effects.recenter && (!photometric || tracing() ||
                             input.sampling != render::Sampling::temporal || !input.jitter))
        throw std::invalid_argument("Recentring requires jittered photometric raster colour without atmosphere");
    if (effects.exposedPeak != 0 &&
        (!photometric || !(effects.exposedPeak > 0 && effects.exposedPeak <= 65000)))
        throw std::invalid_argument("Exposed peak must be in (0, 65000] on a photometric pipeline");
    if (effects.jointFiltering && effects.measurement == Measurement::illuminance)
        throw std::invalid_argument(
            "Effects::jointFiltering requires Quality::jointFiltering and Effects::filterNormals. Disable Effects::measurement illuminance");
    if (!photometric &&
        (effects.measurement != Measurement::none || effects.traceLocalShadows || effects.filterNormals ||
         effects.continuousLighting || effects.environmentScale != 1))
        throw std::invalid_argument("Enable the photometric pipeline for this effect");
    if ((effects.preciseShadowDepth || effects.extendSunReceivers) && (!photometric || tracing()))
        throw std::invalid_argument("Reflective shadow options require photometric raster lighting");
    if (atmosphereHeight > 0) {
        const float altitude = input.camera.eye.y - effects.seaLevel;
        if (!(altitude >= 0 && altitude <= atmosphereHeight) || !effects.atmosphereSteps ||
            effects.atmosphereSteps > 128)
            throw std::invalid_argument(
                "Atmosphere requires an in-shell camera and 1 to 128 integration steps");
    }
    if (photometric && !(lighting.exposure >= std::numeric_limits<float>::min()))
        throw std::invalid_argument("Physical pre-exposure requires positive gain");
    if (!(effects.environmentScale >= 0 && std::isfinite(effects.environmentScale)) || effects.channel > 2 ||
        effects.measurement < Measurement::none || effects.measurement > Measurement::exposed)
        throw std::invalid_argument("Invalid environment scale or meter");
    if (effects.traceLocalShadows && !tracing() && !automaticPages)
        throw std::invalid_argument("Effects::traceLocalShadows needs Tracing::automatic without differentialMotion or active DXR");
    if (effects.measurement != Measurement::none && input.sampling != render::Sampling::single)
        throw std::invalid_argument("Use a single sample for linear measurements");
}

// Which of the marked draws show an outline here, in the order of the outlines, and where they are.
void Pipeline::prepareOutlines(Packet& packet, const Effects& effects, const render::Perspective& camera,
                               glm::uvec2 size) {
    auto& marked = packet.outlined;
    std::erase_if(marked, [&](const auto& mark) { return !effects.outlines[mark.outline - 1].shows(); });
    if (marked.empty())
        return;
    std::ranges::stable_sort(marked, {}, &detail::Outlined::outline);
    const auto& draws = renderer.source().draws;
    std::vector<render::Bounds> bounds;
    for (const auto& mark : marked) {
        bounds.push_back(render::worldBounds(draws[mark.draw].minimum, draws[mark.draw].maximum,
                                             packet.instances[mark.draw].world));
        bounds.back().half += mark.padding;
    }
    auto& work = packet.outline;
    const auto view = detail::steadyView(packet.view.viewProjection, glm::vec2(packet.view.jitter));
    const float reach = detail::outlineReach(effects.outlines, marked);
    work.area = detail::outlineArea(view, bounds, size, reach);
    if (!work.area.z)
        return;
    work.matrix = detail::outlineMatrix(view, camera, size, work.area);
    work.frame = detail::outlineFrame(effects.outlines, effects.outlineMargin, camera, work.area, reach, 0);
    for (const auto& mark : marked) {
        if (work.runs.empty() || work.runs.back().outline != mark.outline)
            work.runs.push_back({mark.outline, unsigned(work.draws.size()), 0});
        work.draws.push_back(mark.draw);
        ++work.runs.back().count;
    }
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
Quality& prepareQuality(Quality& quality, bool rasterPair) {
    resolveCascades(quality);
    if (quality.upscale) {
        upscaling::validate(*quality.upscale);
        // A caller's pair remains theirs, including two four-sample profiles.
        // Only an empty spare can reserve the single-sample upscaling path.
        if (quality.photometric && quality.sceneSamples == 4 && !quality.alternateRaster) {
            auto paired = quality;
            paired.alternateRaster = RasterProfile{1, quality.shadowResolution};
            if (rasterPair) {
                try {
                    validateQuality(paired); // The same complete pair rules as an explicit alternate.
                    quality.alternateRaster = paired.alternateRaster;
                } catch (const std::invalid_argument&) {
                }
            }
            if (!quality.alternateRaster) {
                // Unsupported pairs retain the documented one-sample fallback.
                // Scene::thin also disallows a pair. The normal validation below
                // still rejects unrelated bad settings.
                quality.sceneSamples = 1;
                quality.sampleCutouts = quality.separateCoverage = quality.jointFiltering = quality.differentialMotion = false;
            }
        }
    }
    validateQuality(quality);
    if (quality.sunCascades) {
        const auto sun = render::shadows::Options::sun(quality.sunCascades, quality.sunDistance, quality.sunReach);
        validatePages(quality.shadowPages, quality.pageSize, quality.directionalRefinement, sun);
        (void)render::shadows::requirePages(quality.shadowPages, sun, {});
    }
    return quality;
}
RasterProfile startRaster(Quality& quality) {
    const RasterProfile off{quality.sceneSamples, quality.shadowResolution};
    if (quality.photometric && quality.upscale && quality.upscale->mode != UpscaleMode::off && quality.sceneSamples != 1 &&
        quality.alternateRaster && quality.alternateRaster->sceneSamples == 1) {
        const auto first = *quality.alternateRaster;
        quality.alternateRaster = off;
        quality.sceneSamples = first.sceneSamples;
        quality.shadowResolution = first.shadowResolution;
    }
    return off;
}
// Validate the full borrowed descriptions before allocating device resources.
static void validateImage(const ResolveTexture& image) {
    const auto size = [](unsigned w, unsigned h) {
        if (!w || !h || w > 8192 || h > 8192)
            throw std::invalid_argument("Resolve dimensions must be in [1,8192]");
        return size_t(w) * h * 4;
    };
    if (image.layers.empty()) {
        const auto components = size(image.width, image.height);
        if (image.rgba16f.empty() == image.rgba8.empty() ||
            (!image.rgba16f.empty() && image.rgba16f.size() != components) ||
            (!image.rgba8.empty() && image.rgba8.size() != components))
            throw std::invalid_argument("Provide one tightly packed RGBA8 or RGBA16F resolve image");
        for (auto v : image.rgba16f)
            if ((v & 0x7c00) == 0x7c00)
                throw std::invalid_argument("Resolve image requires finite RGBA16F values");
        return;
    }
    if (image.width || image.height || !image.rgba16f.empty() || !image.rgba8.empty() ||
        image.layers.size() > 256)
        throw std::invalid_argument("Use 1..256 matching resolve layers without a separate image");
    const auto& base = image.layers.front();
    size(base.width, base.height);
    if (!base.levels || base.levels > unsigned(std::bit_width(std::max(base.width, base.height))) ||
        (base.format != render::Format::rgba8 && base.format != render::Format::srgb8 &&
         base.format != render::Format::rgba16f))
        throw std::invalid_argument("Invalid mip count or resolve format");
    const bool half = base.format == render::Format::rgba16f;
    size_t bytes = 0;
    for (unsigned i = 0; i < base.levels; ++i)
        bytes += size(std::max(1u, base.width >> i), std::max(1u, base.height >> i)) * (half ? 2 : 1);
    for (const auto& layer : image.layers) {
        if (layer.width != base.width || layer.height != base.height || layer.format != base.format ||
            layer.levels != base.levels || layer.bytes.size() != bytes)
            throw std::invalid_argument("Resolve layer or mip chain does not match");
        if (half)
            for (size_t i = 1; i < bytes; i += 2)
                if ((layer.bytes[i] & 0x7c) == 0x7c)
                    throw std::invalid_argument("Resolve layer requires finite RGBA16F values");
    }
}

void validateResolve(bool staged, const Effects& effects) {
    if (!effects.resolve.enabled)
        return;
    if (!staged || effects.measurement == Measurement::illuminance)
        throw std::invalid_argument("Custom resolve requires a staged program and colour or radiance output");
    for (const auto& p : effects.resolve.parameters)
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || !std::isfinite(p.w))
            throw std::invalid_argument("Resolve parameters must be finite");
}

void validateQuality(const Quality& quality) {
    if (quality.upscale) upscaling::validate(*quality.upscale);
    const auto f = quality.field;
    if (f.inputs || f.states || f.graph) {
        if (!f.inputs || !f.states || f.inputs > FieldProgram::maxRecords ||
            f.states > FieldProgram::maxRecords)
            throw std::invalid_argument("Use 1..4194240 field input and state records, or zero for both");
        if (!quality.photometric || quality.tracing != Tracing::raster || quality.atmosphere || quality.resolve)
            throw std::invalid_argument(
                "Fields require photometric raster without custom resolve or atmosphere");
    }
    if (const auto* program = quality.resolve) {
        if (!quality.photometric || quality.tracing != Tracing::raster || quality.atmosphere)
            throw std::invalid_argument("Custom resolve requires photometric raster without atmosphere");
        if (program->textures.size() > ResolveProgram::maxTextures ||
            program->samplers.size() > ResolveProgram::maxSamplers)
            throw std::invalid_argument("Resolve supports up to 12 images and 4 custom samplers");
        for (auto sampler : program->samplers)
            if (sampler < ResolveSampler::nearestClamp || sampler > ResolveSampler::anisotropicRepeat)
                throw std::invalid_argument("Unknown resolve sampler");
        for (const auto& image : program->textures)
            validateImage(image);
    }
    if ((quality.resolve || f.enabled()) &&
        (quality.alternateRaster || quality.outputPass || quality.temporalScale != TemporalScale::off))
        throw std::invalid_argument("Custom shading requires one raster profile with stock output and temporal scale off");

    rasterOptions(quality).check();
    if (quality.temporalScale < TemporalScale::off || quality.temporalScale > TemporalScale::percent50)
        throw std::invalid_argument("Unknown Quality::temporalScale. Select off, native, percent67 or percent50");
    if (quality.temporalHistory != TemporalHistory::automatic && quality.temporalHistory != TemporalHistory::output &&
        quality.temporalHistory != TemporalHistory::surface)
        throw std::invalid_argument("Unknown Quality::temporalHistory. Select automatic, output or surface");
    // Pair exclusions are shared with the portable test and the compatibility guide.
    if (quality.indirectSurfaces && !quality.photometric)
        throw std::invalid_argument("Quality::indirectSurfaces requires Quality::photometric");
    if (quality.indirectSurfaces && quality.tracing != Tracing::raster)
        throw std::invalid_argument("Quality::indirectSurfaces requires raster. Disable Tracing::automatic or Tracing::required");
    if (const auto& other = quality.alternateRaster) {
        if (!quality.photometric || quality.tracing != Tracing::raster)
            throw std::invalid_argument("Quality::alternateRaster requires Quality::photometric and Tracing::raster");
        if (other->sceneSamples != 1 && other->sceneSamples != 4)
            throw std::invalid_argument("Use one or four alternate scene samples");
        if (other->shadowResolution < 32 || other->shadowResolution > 8192)
            throw std::invalid_argument("Alternate light map resolution must be 32 to 8192");
        if (*other == RasterProfile{quality.sceneSamples, quality.shadowResolution})
            throw std::invalid_argument("Choose a distinct alternate raster profile or omit it");
        // The reflection programs and view images are built for one sample count.
        if (quality.screenReflections && other->sceneSamples != quality.sceneSamples)
            throw std::invalid_argument("Quality::screenReflections needs the same sceneSamples in Quality::alternateRaster");
    }
    if (quality.ambientOcclusion && !quality.photometric)
        throw std::invalid_argument("Quality::ambientOcclusion requires Quality::photometric");
    if (quality.ambientOcclusion && quality.tracing != Tracing::raster)
        throw std::invalid_argument("Quality::ambientOcclusion requires raster. Disable Tracing::automatic or Tracing::required");
    if (quality.contactShadows && !quality.photometric)
        throw std::invalid_argument("Quality::contactShadows requires Quality::photometric");
    if (quality.contactShadows && quality.tracing != Tracing::raster)
        throw std::invalid_argument("Quality::contactShadows requires raster. Disable Tracing::automatic or Tracing::required");
    if (quality.rayShadows && !quality.photometric)
        throw std::invalid_argument("Quality::rayShadows requires Quality::photometric");
    if (quality.rayShadows && quality.tracing != Tracing::raster)
        throw std::invalid_argument("Quality::rayShadows requires raster. Disable Tracing::automatic or Tracing::required");
    if (quality.outputPass && !quality.photometric)
        throw std::invalid_argument("Quality::outputPass requires Quality::photometric");
    if (quality.outputPass && quality.tracing != Tracing::raster)
        throw std::invalid_argument("Quality::outputPass cannot be combined with Tracing::automatic or Tracing::required");
    if (quality.outlineSamples != 0 && quality.outlineSamples != 1 && quality.outlineSamples != 4)
        throw std::invalid_argument("Quality::outlineSamples must be 0, 1 or 4");
    if (!quality.diffuseDraws || quality.diffuseDraws > 2048)
        throw std::invalid_argument("Quality::diffuseDraws must be 1 to 2048");
    detail::validateFogGrid(quality.fogTile, quality.fogSlices);
    if (quality.fogTile && (!quality.photometric || quality.tracing != Tracing::raster))
        throw std::invalid_argument("Quality::fogTile requires Quality::photometric and Tracing::raster");
    detail::validateVolumeGrid(quality.volumes, quality.volumeCells);
    if (quality.volumes && (!quality.photometric || quality.tracing != Tracing::raster))
        throw std::invalid_argument("Quality::volumes requires Quality::photometric and Tracing::raster");
    if (quality.volumes && quality.volumeTechnique != VolumeTechnique::full && quality.volumeTechnique != VolumeTechnique::reduced)
        throw std::invalid_argument("Quality::volumeTechnique must be full or reduced. Set Quality::volumes to zero for none");
    if (!quality.reflectionPlanes.empty() && !quality.screenReflections)
        throw std::invalid_argument("Quality::reflectionPlanes needs Quality::screenReflections");
    for (const auto& p : quality.reflectionPlanes)
        validatePlane(p);
    if (quality.reflectionTechnique != ReflectionTechnique::automatic &&
        quality.reflectionTechnique != ReflectionTechnique::screen)
        throw std::invalid_argument("Quality::reflectionTechnique must be automatic or screen");
    if (quality.screenReflections && (!quality.photometric || quality.tracing != Tracing::raster))
        throw std::invalid_argument("Quality::screenReflections requires Quality::photometric and Tracing::raster");
    if (quality.layerInspection && quality.tracing != Tracing::raster)
        throw std::invalid_argument("Quality::layerInspection requires Tracing::raster");
    if (quality.differentialMotion && !quality.photometric)
        throw std::invalid_argument("Quality::differentialMotion requires Quality::photometric");
    if (quality.jointFiltering && (!quality.photometric || quality.tracing != Tracing::raster))
        throw std::invalid_argument("Quality::jointFiltering requires Quality::photometric and Tracing::raster");
#ifndef ENGINE_MATERIAL_MAPS
    if (quality.materialMaps)
        throw std::invalid_argument("Build with ENGINE_MATERIAL_MAPS to enable map replacement");
#endif
    if (quality.materialMaps && !quality.photometric)
        throw std::invalid_argument("Live material maps require photometry");
    if (quality.pageFilter != PageFilter::soft && !quality.photometric)
        throw std::invalid_argument("Quality::pageFilter needs Quality::photometric. Use PageFilter::soft");
    if (quality.separateCoverage && !quality.photometric)
        throw std::invalid_argument("Quality::separateCoverage needs Quality::photometric");
    if (quality.sampleCutouts && !quality.photometric)
        throw std::invalid_argument("Quality::sampleCutouts needs Quality::photometric");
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
    if (quality.openSky) {
        if (!quality.photometric || quality.tracing != Tracing::raster)
            throw std::invalid_argument("Quality::openSky requires Quality::photometric and Tracing::raster");
        if (quality.sky || quality.atmosphere)
            throw std::invalid_argument(std::string("Quality::openSky draws the sky itself. Leave out Quality::") +
                                        (quality.sky ? "sky" : "atmosphere"));
    }
    if (quality.weather) {
        if (!quality.photometric || quality.tracing != Tracing::raster || quality.atmosphere)
            throw std::invalid_argument("Quality::weather requires Quality::photometric and Tracing::raster, without Quality::atmosphere");
        if (!quality.outputPass)
            throw std::invalid_argument("Quality::weather requires Quality::outputPass. Stage engine_stage_output");
    }
    if (quality.sky) {
        if (!quality.photometric || quality.tracing != Tracing::raster || !quality.environment)
            throw std::invalid_argument("Quality::sky requires Quality::photometric, Quality::environment and Tracing::raster");
        materials::validateSkyPicture(*quality.sky);
    }
    if (quality.environment) {
        if (!quality.photometric)
            throw std::invalid_argument("Environment lighting requires the photometric pipeline");
        materials::validateEnvironment(*quality.environment);
    }
    if (const auto* local = quality.probeEnvironment) {
        const auto* sky = quality.environment;
        if (!sky || sky->width != local->width || sky->height != local->height)
            throw std::invalid_argument("Quality::probeEnvironment needs Quality::environment with the same width and height");
        try {
            materials::validateEnvironment(*local);
        } catch (const std::invalid_argument&) {
            throw std::invalid_argument("Invalid Quality::probeEnvironment. Supply a complete prefiltered atlas");
        }
    }
    if (!quality.shaders.empty()) {
        if (!quality.photometric || quality.tracing != Tracing::raster)
            throw std::invalid_argument("Quality::shaders requires Quality::photometric and Tracing::raster");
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
    detail::checkPictures(quality.hostPictures);
    if (quality.lobes) {
        if (!quality.photometric || quality.tracing != Tracing::raster)
            throw std::invalid_argument("Quality::lobes requires Quality::photometric with Tracing::raster");
        if (quality.shaders.size() >= maxShaders)
            throw std::invalid_argument("Quality::lobes needs one of the 16 host shader slots. Use at most 15 "
                                        "host shaders");
    }
    if (quality.scatterBlur && !quality.lobes)
        throw std::invalid_argument("Quality::scatterBlur requires Quality::lobes");
    if (quality.shadowResolution < 32 || quality.shadowResolution > 8192)
        throw std::invalid_argument("Light map resolution must be 32 to 8192");
}
EnvironmentUpload environmentUpload(const Quality& quality, std::vector<uint16_t>& storage) {
    static constexpr std::array<uint16_t, 4> black{};
    const auto* sky = quality.environment;
    if (!sky)
        return {1, 1, black};
    const auto* local = quality.probeEnvironment;
    if (!local)
        return {sky->width, sky->height, sky->rgba16f};
    // Stack complete 4 x 3 atlases vertically, retaining their seam margins.
    storage.clear();
    storage.reserve(sky->rgba16f.size() + local->rgba16f.size());
    storage.insert(storage.end(), sky->rgba16f.begin(), sky->rgba16f.end());
    storage.insert(storage.end(), local->rgba16f.begin(), local->rgba16f.end());
    return {sky->width, sky->height * 2, storage};
}
void configureAtmosphere(Constants& frame, const Effects& effects) {
    frame.reserved[2].y = 1;
    // The shared resolve carries its output dimensions in reserved[2].zw.
    // Sky programs never read the simple distance fog.
    auto& p = frame.finishBloom.w >= 4 ? frame.fog : frame.reserved[2];
    p.z = frame.eyeTime.y - effects.seaLevel;
    p.w = float(effects.atmosphereSteps);
}
void configurePhotometry(Constants& frame, const Effects& effects, bool environment, bool local,
                         bool reconstruct, bool hair) {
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
    frame.reserved[3] = {effects.preciseShadowDepth || hair ? 1.f : 0.f, effects.extendSunReceivers ? 1.f : 0.f,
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
        !(finish.sharpen >= 0.f && finish.sharpen <= 1.f) ||
        !*pictureLayerName(PictureLayer(finish.debug)) || !(finish.focusDistance > 0 && std::isfinite(finish.focusDistance)) ||
        !(finish.defocus >= 0 && finish.defocus <= render::LensBlur::widest) || !(finish.shutter >= 0 && finish.shutter <= render::LensBlur::longest) ||
        !(finish.maxBlurPixels >= 1 && finish.maxBlurPixels <= render::LensBlur::widest))
        throw std::invalid_argument("Invalid display finish parameters");
}
bool showsHistory(const Constants& frame) noexcept {
    return frame.ambientExposure.w == 1.f && frame.reserved[0].y == 0.f && frame.finishBloom.x == 0.f &&
           frame.finishBloom.y == 0.f && frame.optics.y <= 0.f && frame.optics.z <= 0.f;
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
    // The golden ratio spreads the turns evenly, however many frames the resolve keeps.
    const float turn = temporal ? glm::fract(float(view.sample % 1024) * .61803399f) : 0.f;
    const float temporalFlags = (effects.recenter ? 1.f : 0.f) + (effects.guardHistory ? 2.f : 0.f);
    return {view.viewProjection,
            view.previousVP,
            sun,
            glm::inverse(sun),
            view.eyeTime,
            glm::vec4(lighting.ambient, lighting.exposure),
            glm::vec4(glm::normalize(lighting.direction), 0),
            glm::vec4(lighting.radiance, layerWord(lighting)),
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
            {f.luminanceShoulder ? 2.f : f.filmic ? 1.f : 0.f, f.temperature, f.contrast, f.saturation},
            // The pyramid runs in the output pass. The resolve then adds no glow of its own.
            {pyramidBloom(f) ? 0.f : f.bloom, float(f.debug), finishMode, temporalFlags},
            {lighting.fogColor, lighting.fogDensity},
            {f.focusDistance, f.defocus, f.shutter, f.maxBlurPixels},
            effects.probes,
            {},
            cutawayData(effects.cutaways, turn)};
}
} // namespace detail
} // namespace engine::gpu
