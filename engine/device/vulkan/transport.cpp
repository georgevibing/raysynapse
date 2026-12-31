// SPDX-License-Identifier: MIT
#include "../passes/submission.hpp"
#include <iostream>
#include "../passes/rays.hpp"
#include "../passes/deform.hpp"
#include "../passes/temporal.hpp"
#include "../passes/view-constants.hpp"
#include "transport-passes.hpp"
#include "device-watch.hpp"
#include "raster-switch.hpp"
#include <type_traits>
#include "ray-shadow-pass.hpp"
#include "ray-transport.hpp"
#include "skins.hpp"
#include "capture.hpp"
#include "clusters.hpp"
#include "effects.hpp"
#include "pages.hpp"
#include "visibility.hpp"
#include "thin.hpp"
#include "lobes.hpp"
#include "terrain.hpp"
#include "field.hpp"
#include "open-sky.hpp"
#include "../../materials/sky.hpp"
#include "../../render/atmosphere.hpp"
#include "../../materials/environment.hpp"
#include "../lost-device.hpp"
#include "../diffuse-cache.hpp"
#include "../fog.hpp"
#include <cstdio>

namespace engine::gpu {
void passes::warn(const char* message) {
    std::clog << message << '\n';
}

namespace {
// Validate the public contract before creating any resources. Do not silently drop
// an effect that would change the picture. Geometry and visibility have their
// existing, observable fallback paths in Pipeline.
void checkVulkan(const render::Scene& scene, const Quality& q) {
#ifndef ENGINE_MATERIAL_MAPS
    if (q.materialMaps)
        throw std::invalid_argument("Build with ENGINE_MATERIAL_MAPS to enable map replacement");
#endif
    render::checkPoser(scene, q.skinning);
    detail::checkSkinSource(scene, q.skinning, q.computeBend);
    detail::checkShaders(scene, q.shaders.size());
}

bool tracePrograms(const Quality& q, const std::filesystem::path& directory) {
    if (q.tracing == Tracing::raster)
        return false;
    const std::string prefix = q.atmosphere ? "atmosphere-" : q.photometric ? "physical-" : "";
    const auto camera = prefix + (q.differentialMotion ? "motion-ray-ps.spv" : "ray-ps.spv");
    if (std::filesystem::exists(directory / camera) &&
        (!q.sampleCutouts || std::filesystem::exists(directory / (prefix + "coverage-ray-ps.spv"))))
        return true;
    return passes::rays::transport(q.tracing, "Required Vulkan ray transport shaders are missing. Call "
                                              "engine_stage_ray_transport for the target");
}

std::vector<uint8_t> hudModes(const vk::TextureSet& textures) {
    std::vector<uint8_t> modes;
    modes.reserve(textures.formats.size());
    for (const auto format : textures.formats)
        modes.push_back(detail::hudMode(format));
    return modes;
}
} // namespace

struct Pipeline::Impl {
    vk::Context context;
    render::Scene& scene;
    Config config;
    Quality quality;
    vk::ThinGeometry thin;
    std::string cullingFallback, clusterFallback;
    vk::EffectContext effects{context, config.shaderDirectory}; // For what is written once for every graphics API.
    vk::DepthPyramid farthest; // For clusters and hidden objects.
    vk::HiddenObjects hiding;  // Quality::occlusionCulling.
    vk::Bends bends;           // Quality::computeBend.
    vk::Skins skins;           // Quality::skinning.
    std::unique_ptr<vk::ClusterPass> picks;
    std::vector<uint8_t> moving;
    // The host may release its environment at constructor return. Keep the two
    // atlases available to build another raster profile or a replacement scene.
    std::optional<materials::Environment> environment, probe;
    std::optional<materials::SkyPicture> sky;
    std::optional<render::atmosphere::Atlas> atmosphere;
    std::unique_ptr<vk::Geometry> geometry;
    std::unique_ptr<vk::RayTransport> trace;
    std::unique_ptr<vk::Pages> pages;
    std::unique_ptr<vk::HostResolve> extension;
    std::unique_ptr<vk::TransportPasses> passes;
    std::vector<uint8_t> modes;
    Hud hud;
    std::uint64_t lastPicture = 0;
    vk::DeviceWatch<vk::Context> watch{context};
    DeviceLimits limits;
    Output request;
    OutputState display{.format = "Vulkan RGBA8 SDR"};
    passes::temporal::SampleSwitch sampleSwitch;
    passes::temporal::UpscalePolicy windowPolicy;
    std::vector<passes::temporal::UpscalePolicy> targetPolicies;
    UpscaleFormatTier tier = UpscaleFormatTier::none;
    upscaling::Limits compute;

    // A failed present may already have overwritten the window image.
    // An abandoned recording or another camera leaves its serial alone.
    [[nodiscard]] bool hasPicture() const noexcept {
        return lastPicture && lastPicture == passes->displaySerial();
    }

    // Evaluate only at a frame boundary. Keep the existing render targets and
    // histories live if either WSI negotiation or display allocation fails.
    void evaluate(const Output& next) {
        context.wait();
        auto chosen = context.evaluate(next, display);
        try {
            passes->configureOutput(chosen);
        } catch (const DeviceLost&) {
            throw; // Trying to restore a stopped device could mask the original failure.
        } catch (...) {
            auto restore = request;
            restore.hdr = display.hdr ? Hdr::always : Hdr::off;
            (void)context.evaluate(restore, display);
            throw;
        }
        if (display.hdr != chosen.hdr)
            lastPicture = 0;
        display = std::move(chosen);
        request = next;
        context.outputCheck.applied();
    }
    void followDisplay(bool window = true) {
        if (context.outputCheck.due(request.hdr, window))
            evaluate(request);
    }

    Impl(render::Scene& source, const Config& cfg, const Quality& options)
        : context(cfg, options.rayShadows || options.tracing != Tracing::raster), scene(source), config(cfg),
          quality(options), thin(context, scene, quality) {
        config.vulkanSurface = nullptr;
        if (quality.upscale) {
            tier = vk::Fsr31::supported(context);
            compute = vk::Fsr31::limits(context);
        }
        if (const auto* reason = detail::cullingObstacle(quality, scene, config.shaderDirectory))
            cullingFallback = reason;
        quality.occlusionCulling = cullingFallback.empty();
        moving = detail::movingShaders(config.shaderDirectory, quality);
        if (quality.virtualGeometry) {
            if (const auto* reason =
                    vk::ClusterPass::obstacle(context, quality, scene, config.shaderDirectory)) {
                clusterFallback = reason;
                quality.virtualGeometry = 0;
            } else {
                picks = std::make_unique<vk::ClusterPass>(context, effects, config, quality);
            }
        }
        if (quality.environment)
            quality.environment = &environment.emplace(*quality.environment);
        if (quality.probeEnvironment)
            quality.probeEnvironment = &probe.emplace(*quality.probeEnvironment);
        if (quality.sky)
            quality.sky = &sky.emplace(*quality.sky);
        if (quality.atmosphere)
            quality.atmosphere = &atmosphere.emplace(*quality.atmosphere);
        VkPhysicalDeviceMaintenance3Properties max{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
        VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &max};
        vkGetPhysicalDeviceProperties2(context.physical, &props);
        limits = {max.maxMemoryAllocationSize, context.properties.limits.maxStorageBufferRange,
                  context.properties.limits.maxImageDimension2D};
        if (quality.lobes) {
            // Reserve all three defaults before the geometry uploads its texture set.
            (void)render::bindMaterials(scene);
            (void)render::bindLobeMaps(scene);
        }
        geometry = std::make_unique<vk::Geometry>(context, scene, config, &quality);
        const auto& most = context.properties.limits;
        if (quality.computeBend) {
            const auto pose = geometry->skin.bindPose();
            bends.create(effects, pose, pose.size(), {.slots = 1 + unsigned(maxTargets), .binding = most.maxStorageBufferRange, .groups = most.maxComputeWorkGroupCount[0]});
        }
        if (quality.skinning) {
            skins.create(effects, *quality.skinning, scene, 1 + unsigned(maxTargets),
                         {.direct = detail::fitsSkinOutput(quality.skinning, most.minStorageBufferOffsetAlignment, most.maxStorageBufferRange),
                          .retained = quality.temporalScale != TemporalScale::off || (quality.photometric && quality.upscale),
                          .binding = most.maxStorageBufferRange, .groups = most.maxComputeWorkGroupCount[0]});
        }
        if (tracePrograms(quality, config.shaderDirectory))
            trace = vk::RayTransport::create(context, *geometry, quality);
        detail::resolveShadowFallback(quality, bool(trace));
        if (quality.lobes) {
            geometry->lobes = std::make_shared<vk::LobeMaps>(context, scene, geometry->textures, config);
            geometry->rememberLobes(scene);
        }
        if (!quality.hostPictures.empty())
            geometry->pictures = std::make_shared<vk::Pictures>(context, quality.hostPictures);
        if (std::ranges::find(quality.shaders, terrainLayersShader) != quality.shaders.end())
            geometry->terrain = std::make_shared<vk::TerrainLayers>(context, effects, geometry->pictures.get(), config.forceUncompressedTextures);
        if (quality.resolve || quality.field.enabled()) {
            extension = std::make_unique<vk::HostResolve>(context, effects, config, quality);
            quality.resolve = nullptr;
        }
        modes = hudModes(geometry->textures);
        if (quality.shadowPages)
            pages = std::make_unique<vk::Pages>(context, config, quality, *geometry);
        passes = std::make_unique<vk::TransportPasses>(context, effects, farthest, hiding, bends, skins, config, quality, *geometry, thin, pages.get(),
                                                       trace.get());
    }

    ~Impl() {
        try {
            context.wait();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
        }
    }
};

Pipeline::Pipeline(render::Scene& scene, const Config& config, Quality quality)
    : upscaleRequestedSamples(quality.sceneSamples),
      upscalePreparedOffRaster(detail::startRaster(detail::prepareQuality(quality, scene.thin.empty()))),
      impl_([&] {
          checkVulkan(scene, quality);
          // Later Pipeline::edit calls validate only the listed vertex ranges.
          detail::checkBaked(scene, quality.bakedLight);
          detail::checkPicturesRead(config.shaderDirectory, quality);
#ifdef ENGINE_STUDIO_BENCHMARK
          if (quality.benchmark && !config.trackMemory) {
              auto tracked = config;
              tracked.trackMemory = true;
              return std::make_unique<Impl>(scene, tracked, quality);
          }
#endif
          return std::make_unique<Impl>(scene, config, quality);
      }()),
      renderer(scene), width(config.width), height(config.height),
      bendSize(quality.computeBend ? impl_->geometry->skin.bindPose().size() : 0),
      photometric(quality.photometric) {
    adopt(quality);
    if (quality.diffuseGrid) {
        const auto scratch = std::max(detail::pointLayout(width, height).bytes(),
                                      detail::probeSnapshotBytes(fieldCount * fieldLevels));
        if (diffuseEnd(quality.diffuseDraws) + scratch > std::min(limits().buffer, limits().storage))
            quality.diffuseDraws = std::min(quality.diffuseDraws, Quality{}.diffuseDraws);
    }
    solidWidths = impl_->thin.draws.solidFallback;
    radialWidths = impl_->thin.draws.radialCoverage;
    stripWidths = impl_->thin.enabled;
    lobedHosts = detail::lobedShaders(config.shaderDirectory, quality);
    // The device and the public frame planner must use the same fallback.
    detail::resolveShadowFallback(quality, tracing());
    initShadows(scene, quality);
    if (tracing())
        renderer.output().masks.resize(scene.draws.size());
    // Profile replacements outlive the caller's span.
    impl_->quality.reflectionPlanes = planes;
    geometryReason = impl_->clusterFallback;
    if (impl_->picks)
        clusterStore = &impl_->picks->store;
    renderer.output().motion.configure(impl_->moving, scene.draws.size());
    cullingAsked = impl_->hiding.ready();
    cullingReason = impl_->cullingFallback;
    initializeUpscale(quality, !detail::seeingShaders(config.shaderDirectory, quality).empty());
}
Pipeline::~Pipeline() = default;
std::string Pipeline::adapter() const {
    return impl_->context.properties.deviceName;
}
std::optional<LostDevice> Pipeline::lost() const {
    return impl_->watch.report();
}
void Pipeline::loseDevice() {
    impl_->watch.simulate();
}
DeviceLimits Pipeline::limits() const noexcept {
    return impl_->limits;
}
bool Pipeline::directSkinning() const noexcept {
    return impl_->skins.direct();
}
TextureStats Pipeline::textureStats() const {
    return impl_->geometry->textures.stats;
}
std::optional<std::uint64_t> Pipeline::localMemoryHeadroom() const noexcept {
    return impl_->watch.stopped() ? std::nullopt : impl_->context.headroom();
}
render::MemoryReport Pipeline::memory() const {
    render::MemoryReport report;
    if (const auto& book = impl_->context.memory)
        book->write(report);
    return report;
}
double Pipeline::graphicsBytes() const {
    return double(memory().bytes);
}
bool Pipeline::coatMapsLimited() const noexcept {
    const auto& maps = impl_->geometry->lobes;
    return maps && maps->coatMapsLimited;
}
unsigned Pipeline::compiling() const noexcept {
    return 0;
}
ProgramState Pipeline::programState() const {
    return {};
}
bool Pipeline::tracing() const {
    return bool(impl_->trace);
}
bool Pipeline::raysReady() const {
    return impl_->passes->raysReady();
}
bool Pipeline::cloudsArrive(unsigned target) const {
    const auto* sky = impl_->passes->sky();
    return sky && sky->arrives(target == UINT32_MAX ? 0 : target + 1);
}
void Pipeline::finishVendorFrame() noexcept {}

void Pipeline::resize(unsigned w, unsigned h) try {
    if (!w || !h || w > limits().texture || h > limits().texture)
        throw std::invalid_argument("Invalid Vulkan drawable size");
    impl_->watch.require();
    if (hdrRequested)
        impl_->evaluate(impl_->request);
    if (w == width && h == height)
        return;
    impl_->passes->resize({w, h});
    width = impl_->config.width = w;
    height = impl_->config.height = h;
    impl_->lastPicture = 0;
    reset();
} catch (const DeviceLost& e) {
    impl_->watch.stop(e);
}

bool Pipeline::switchRaster(bool) try { // Every try waits for the queue.
    impl_->watch.require();
    auto& memory = impl_->sampleSwitch;
    auto* view = direct.upscale.get();
    if (view)
        memory.ask({{width, height}, view->edits, targetTries, viewSet});
    if (!view || !memory.rests()) {
        impl_->context.wait();
        impl_->geometry->flush();
    }
    return vk::replaceRaster(memory, view, [&] {
        auto q = impl_->quality;
        q.shadowResolution = spareRaster->shadowResolution;
        q.sceneSamples = spareRaster->sceneSamples;
        q.alternateRaster = activeRaster;
        auto next = std::make_unique<vk::TransportPasses>(impl_->context, impl_->effects, impl_->farthest, impl_->hiding, impl_->bends, impl_->skins, impl_->config, q, *impl_->geometry,
                                                          impl_->thin, impl_->pages.get());
        next->configureOutput(impl_->display);
        next->configureViews(activeViews);
        if (!targets.empty())
            next->setTargets(targets, *impl_->geometry);
        next->retainLights(*impl_->passes);
        static_assert(std::is_nothrow_move_assignable_v<Quality>);
        impl_->passes = std::move(next);
        impl_->quality = std::move(q);
        impl_->lastPicture = 0;
    });
} catch (const DeviceLost& e) {
    impl_->watch.stop(e);
}
SceneStorage Pipeline::store(const render::SceneEdit& edit) try {
    if (!editable())
        throw std::logic_error("Scene edits need raster rendering without compute bends or map replacement");
    impl_->watch.require();
    checkVulkan(impl_->scene, impl_->quality);
    impl_->skins.follows(impl_->scene);
    vk::SceneUpdate update(impl_->context, *impl_->geometry, impl_->scene, edit, impl_->quality,
                           impl_->config);
    const auto summary = update.summary();
    std::vector<uint8_t> modes;
    if (summary.texturesChanged)
        modes = hudModes(update.textures());
    impl_->passes->edit(*impl_->geometry, summary, [&](bool waited) { update.commit(waited); });
    if (summary.instancesGrew && impl_->pages)
        impl_->pages->rebind(*impl_->geometry);
    if (impl_->picks)
        impl_->picks->edited(impl_->farthest);
    impl_->hiding.wait.retry();
    if (!edit.levelsOnly)
        impl_->skins.edited();
    update.storage.skinning = impl_->skins.reserved();
    if (summary.texturesChanged)
        impl_->modes = std::move(modes);
    return update.storage;
} catch (const DeviceLost& e) {
    impl_->watch.stop(e);
}
void Pipeline::setMaterialMaps(std::span<const MaterialMap> maps) try {
    prepareMaps(maps);
    impl_->watch.require();
    auto& g = *impl_->geometry;
    impl_->context.wait();
    g.flush();
    if (maps.empty())
        g.edited = {};
    else {
        const detail::MapSet plan(g.maps.size(), maps);
        g.edited = g.bind(impl_->context, &plan, impl_->config);
    }
    g.useEdited = true;
    commitMaps(maps);
} catch (const DeviceLost& e) {
    impl_->watch.stop(e);
}
bool Pipeline::selectResidentMaps(bool enabled) {
    auto& g = *impl_->geometry;
    if (g.edited.sets.empty())
        return false;
    g.useEdited = enabled;
    return true;
}

void Pipeline::storeHud(const Hud& hud, std::span<const uint8_t> declared) {
    detail::checkHud(hud.quads(), impl_->modes, declared, impl_->geometry->textures.formats);
    impl_->hud = hud;
}
void Pipeline::configureTargets(std::span<const RenderTarget> list) try {
    impl_->watch.require();
    std::vector<passes::temporal::UpscalePolicy> fresh(upscaleInitial ? list.size() : 0);
    impl_->passes->setTargets(list, *impl_->geometry);
    impl_->targetPolicies.swap(fresh);
} catch (const DeviceLost& e) {
    impl_->watch.stop(e);
}
void Pipeline::presentTargets(const Hud& hud, glm::vec4 clear) try {
    validateLighting({.clear = clear});
    impl_->watch.require();
    impl_->context.wait();
    impl_->followDisplay();
    impl_->passes->present(hud, clear, *impl_->geometry);
    impl_->lastPicture = impl_->passes->displaySerial();
} catch (const DeviceLost& e) {
    impl_->watch.stop(e);
}
std::uint64_t Pipeline::targetStorage(unsigned i) const noexcept {
    if (i >= targets.size())
        return 0;
    return passes::temporal::targetBytes(targets[i], activeRaster.sceneSamples, false) + // Reflections are among the extra ones.
           impl_->passes->extraTargetBytes(i) + impl_->passes->upscaleBytes(i + 1);
}
void Pipeline::chargeViewStorage(RasterStorage& storage) const noexcept {
    impl_->passes->chargeViewStorage(storage);
    if (upscaleInitial) {
        storage.histories += impl_->passes->upscaleBytes(0);
        for (unsigned i = 0; i < targets.size(); ++i)
            storage.targets += impl_->passes->upscaleBytes(i + 1);
    }
}
void Pipeline::reportTemporal(TemporalState& state) const noexcept {
    impl_->passes->reportTemporal(state);
}
void Pipeline::configureViews(const ViewProfile& profile) {
    impl_->watch.run([&] { impl_->passes->configureViews(profile); });
}
bool Pipeline::prepareDetail(unsigned target) {
    // The policy of an upscaling view has asked for the pair already, within its budgets.
    if (upscaleInitial && photometric)
        return impl_->passes->hasDetail(target == UINT32_MAX ? 0 : target + 1);
    return impl_->watch.run([&] { return impl_->passes->prepareDetail(target); });
}
bool Pipeline::mirrorAvailable(unsigned target) const noexcept {
    return impl_->passes->mirrorAvailable(target);
}
void Pipeline::applyOutput(const Output& o) {
    impl_->watch.run([&] { impl_->evaluate(o); });
}
OutputState Pipeline::outputState() const {
    return impl_->display;
}
void Pipeline::requireHistory() const {
    impl_->watch.require();
}
std::optional<ExposureReading> Pipeline::reading(unsigned slot) const {
    return impl_->watch.run([&] { return impl_->passes->reading(slot); });
}

passes::Submission Pipeline::encodeView(const Packet& packet, const Lighting& light, const Effects& effects,
                                        unsigned slot, FrameStats::Totals* stats) try {
    impl_->watch.require();
    if (impl_->extension)
        impl_->extension->preflight(packet.field);
    auto& g = *impl_->geometry;
    const bool directView = packet.target == UINT32_MAX;
    const auto pose = impl_->passes->beginPose(packet.windowFrame, !directView, packet.view.reset, impl_->geometry->skin);
    impl_->followDisplay(directView);
    if (packet.hidden.active()) {
        // Decide from the actual raster extent. A smaller temporal view can
        // still fit on a device which cannot hold the full output pyramid.
        const pyramid::Pyramid pyramid({packet.temporal.width, packet.temporal.height});
        if (4ull * pyramid.texels > std::min(limits().storage, limits().buffer))
            packet.hidden.refuse("The depth pyramid exceeds the Vulkan buffer limit");
    }
    auto* picks = packet.store && packet.picked.active() ? impl_->picks.get() : nullptr;
    // Without photometric light no view has a policy, and none has a smaller scene to enlarge.
    const bool stockOnly = photometric && packet.upscalePrepared &&
                           (slot ? impl_->targetPolicies.at(slot - 1) : impl_->windowPolicy).stockOnly();
    const bool feeds = packet.feed;
    // prepareUpscale has settled which views keep the stock resolve. Those have no smaller scene to enlarge.
    const auto route = passes::temporal::route(
        packet.upscale.active, packet.upscalePrepared, stockOnly, [] { return false; },
        [&] { return packet.upscale.render != packet.upscale.output; });
    const vk::UpscaleFrame scale{route == passes::mixed::Resolve::upscale, packet.upscalePhaseCount, packet.clipPlanes};
    const bool enlarged = route != passes::mixed::Resolve::stock;
    const bool hasExtension =
        impl_->extension && (!packet.field.inputs.empty() || packet.field.copy.tag || effects.resolve.enabled);
    const auto flightPlan = impl_->passes->beginFlight(
        g, {.view = slot,
            .directView = directView,
            .ownsDeform = impl_->quality.computeBend ||
                          (impl_->quality.skinning && pose.owns(impl_->quality.skinning->vertices())),
            .hasHud = directView && !impl_->hud.empty(),
            .hasTrace = impl_->trace != nullptr,
            .hasPicks = picks != nullptr,
            .hasFeed = feeds,
            .enlarged = enlarged,
            .hasDrops = packet.weather.drops.count != 0,
            .hasShelter = packet.weather.shelter != nullptr,
            .hasDebug = packet.debug.active(),
            .hasExtension = hasExtension,
            .hasLastPass = directView && effects.lastPass != nullptr,
            .openSkyEnabled = effects.openSky.enabled(),
            .rayShadowsEnabled = effects.rayShadows.enabled});
    impl_->effects.begin(flightPlan.flight);
    auto exposed = light;
    exposed.exposure = impl_->passes->beginExposure(slot, light.exposure, packet.hostCut, effects);
    auto view = impl_->passes->viewState(slot, packet.temporal, enlarged);
    view.shadowResolution = activeRaster.shadowResolution;
    view.firstDraw = g.skin.firstDraw();
    view.fsr = scale.fsr;
    view.defocused = impl_->quality.outputPass &&
                     detail::focusTechnique(detail::defocuses(effects), focusReserved) == FocusTechnique::layered;
    view.photometric = photometric;
    view.environment = impl_->quality.environment != nullptr ||
                       (impl_->quality.openSky && effects.openSky.enabled());
    view.strands = photometric && impl_->quality.lobes &&
                   detail::anyHair(g.source, detail::LobeRoute{int(impl_->quality.shaders.size()), lobedHosts});
    const auto frame = detail::viewConstants(packet, exposed, effects, view);
    if (!flightPlan.stagePending)
        g.flush();
    if (packet.bend.count)
        impl_->bends.prepare(impl_->effects, slot, packet.bend, g.skin.offset(), g.vertices.size);
    if (const auto job = impl_->skins.profile(effects.packedMotion, effects.firstPackedDraw); job.count) {
        const auto offset = g.skin.offset();
        const auto tail = vk::Skins::tail(impl_->effects, g.vertices, offset, g.skin.bindPose().size());
        if (flightPlan.ownsDeform)
            (void)impl_->skins.prepare(impl_->effects, slot, {job, packet.pose, pose.reset, !directView, g.vertices.size - offset}, tail);
    }
    if (impl_->trace)
        impl_->trace->prepare(g, packet.instances, packet.masks);
    if (impl_->pages)
        impl_->pages->prepare(packet.shadowWords, packet.changes, flightPlan.flight);
    auto& farthest = impl_->farthest;
    auto& hiding = impl_->hiding;
    auto& shared = impl_->effects;
    const glm::uvec2 pixels(packet.view.screen);
    if (hiding.ready())
        hiding.collect(shared, slot);
    const bool looks = (picks || packet.hidden.active()) && farthest.reserve(shared, slot, pixels) == rhi::Fit::yes;
    if (packet.hidden.active() && !(looks && hiding.reserve(shared, slot, packet.hidden.boxes.size(), packet.hidden.words()) == rhi::Fit::yes))
        hiding.wait.refuse(packet.hidden); // Every object draws.
    pyramid::Seen seen;
    if (picks || packet.hidden.active())
        seen = farthest.begin(shared, slot, pixels, reversedDepth, frame.vp, packet.view.reset, looks);
    if (packet.hidden.active())
        hiding.begin(shared, slot, packet.hidden, frame.vp, pixels, reversedDepth, seen);
    if (picks)
        picks->begin(shared, picks->store, farthest,
                     {slot, packet.picked, frame.vp, pixels, activeRaster.sceneSamples, reversedDepth, seen,
                      packet.picked.plain(packet.ranges.empty() ? g.draws : packet.ranges, packet.opaque), looks});
    else if (feeds)
        impl_->picks->feed(shared, impl_->picks->store, slot);
    impl_->passes->render(
        packet, frame, exposed, effects, g, slot, directView ? &impl_->hud : nullptr,
        impl_->quality.diffuseGrid ? diffuseEnd(diffuseMost) : render::lights::MAX_BYTES,
        impl_->extension.get(), picks || feeds ? impl_->picks.get() : nullptr, enlarged ? &scale : nullptr, stats, flightPlan);
    if (directView)
        impl_->lastPicture = impl_->passes->displaySerial();
    auto rays = impl_->passes->rayShadows();
    if (effects.rayShadows.enabled && !impl_->quality.rayShadows)
        rays.reason = "Quality::rayShadows is off";
    const auto* sky = impl_->passes->sky();
    const auto probeBytes = packet.diffuseOffset && packet.diffuseField && !packet.diffuseReuse
                                ? detail::probeSnapshotBytes(packet.diffuseCells)
                                : 0;
    return passes::Submission::Picture{
        .diffuseBytes = std::max<std::uint64_t>(probeBytes, impl_->passes->pointBytes()),
        .points = impl_->passes->points(),
        .contact = impl_->passes->contactShadows(),
        .lamps = impl_->passes->contactLamps(),
        .rays = std::move(rays),
        .scatter = impl_->passes->scatterMode(),
        .layer = PictureLayer(effects.finish.debug),
        .volumeScale = packet.volumes && !packet.volumes->empty() ? std::optional{impl_->passes->volumeLayer()} : std::nullopt,
        .volumeBytes = impl_->passes->volumeBytes(),
        .weatherBytes = impl_->passes->weatherBytes(),
        .sky = {sky ? sky->memory() : 0, sky ? float(sky->age()) : 0.f,
                sky && sky->waits(), sky && sky->cloudy(), {}}};
} catch (const DeviceLost& e) {
    impl_->watch.stop(e);
}

#ifdef ENGINE_STUDIO_BENCHMARK
void Pipeline::benchmarkWait() const {
    impl_->watch.run([&] {
        if (!impl_->hasPicture())
            throw std::logic_error("Render a Vulkan studio frame before waiting for a benchmark result");
        impl_->context.wait();
    });
}

BenchmarkSample Pipeline::benchmarkSample() const {
    benchmarkWait();
    return impl_->watch.run([&] {
        auto result = impl_->passes->benchmarkSample();
        result.videoBytes = memory().bytes;
        return result;
    });
}
#endif

void Pipeline::capture(const std::filesystem::path& path) const {
    impl_->watch.run([&] {
        if (!impl_->hasPicture())
            throw std::logic_error("Draw a frame before Vulkan capture");
        vk::capture(impl_->context, impl_->passes->display(), path, impl_->display.paperWhite);
    });
}

const char* Pipeline::geometryWaits(unsigned slot, glm::uvec2 pixels, std::uint64_t detail,
                                    std::size_t objects, bool) {
    return impl_->watch.run([&]() -> const char* {
        auto& my = *impl_;
        auto& picks = *my.picks;
        const std::uint64_t limit = my.context.properties.limits.maxStorageBufferRange;
        if (picks.store.treeBytes() > limit || 4ull * pyramid::Pyramid(pixels).texels > limit)
            return "The cluster tree or depth pyramid exceeds the Vulkan buffer limit";
        if (!picks.create())
            return clusters::SHORT;
        const auto fit = picks.reserve(my.effects, my.farthest, slot, picks.store, pixels, detail, objects);
        geometryStale |= picks.widened();
        return fit == rhi::Fit::yes ? nullptr : clusters::SHORT;
    });
}
bool Pipeline::geometryBegun() const {
    return true; // Its buffers come together.
}
const clusters::Room& Pipeline::geometryRoom() const {
    return impl_->picks->room();
}
unsigned Pipeline::geometryHolds(std::size_t objects, unsigned share) {
    return impl_->picks->holds(impl_->effects, objects, share);
}
std::uint64_t Pipeline::geometryBytes() const {
    return impl_->picks->bytes() + impl_->farthest.bytes();
}
const clusters::Counts& Pipeline::geometryCounts(unsigned slot) const {
    return impl_->picks->last(slot);
}
std::span<const clusters::Counts> Pipeline::geometryFinished(unsigned slot) const {
    return impl_->picks->finished(slot);
}
const char* Pipeline::cullingWaits(unsigned) {
    auto& hiding = impl_->hiding;
    if (const auto* const wait = hiding.ready() ? hiding.wait.next() : impl_->cullingFallback.c_str())
        return wait;
    impl_->farthest.retry(), hiding.retry();
    return nullptr;
}
std::span<const unsigned> Pipeline::cullingCounts(unsigned slot) const {
    return impl_->hiding.last(slot);
}
std::uint64_t Pipeline::cullingBytes() const {
    const auto& hiding = impl_->hiding;
    return hiding.ready() ? hiding.bytes() + (vk::Context::maxFlights - 1) * hiding.written() + impl_->farthest.bytes() : 0;
}
bool Pipeline::resizePages(unsigned count, unsigned size, bool optional) try {
    impl_->watch.require();
    impl_->context.wait();
    impl_->geometry->flush();
    auto q = impl_->quality;
    q.shadowPages = count;
    q.pageSize = size;
    try {
        auto pool = std::make_unique<vk::Pages>(impl_->context, impl_->config, q, *impl_->geometry);
        // The layout is independent of page dimensions. Only retire the old
        // pool after all of its readers have been rebound. In particular keep
        // feed colours, live volumes and exposure state across this change.
        impl_->passes->replacePages(*pool);
        impl_->pages = std::move(pool);
        impl_->quality.shadowPages = count;
        impl_->quality.pageSize = size;
        return true;
    } catch (const DeviceLost&) {
        throw;
    } catch (const std::runtime_error&) {
        if (optional)
            return false;
        throw;
    }
} catch (const DeviceLost& e) {
    impl_->watch.stop(e);
}
bool Pipeline::pollField(uint64_t tag, std::span<glm::vec4> destination) {
    return impl_->watch.run([&] {
        if (!impl_->extension)
            throw std::invalid_argument("No field was reserved on the Vulkan pipeline");
        return impl_->extension->poll(tag, destination);
    });
}
std::uint64_t Pipeline::layTerrain(unsigned material, unsigned slot, const detail::TerrainPack& pack) {
    return impl_->watch.run([&] { return impl_->geometry->terrain->place(impl_->effects, material, slot, pack); });
}
std::uint64_t Pipeline::paintTerrain(unsigned slot, uint32_t x, uint32_t y, uint32_t widthInCells,
                                     uint32_t heightInCells, std::span<const uint8_t> pixels) {
    return impl_->watch.run(
        [&] { return impl_->geometry->terrain->paint(slot, {x, y, widthInCells, heightInCells}, pixels); });
}
void Pipeline::paintPicture(unsigned id, const PictureRect& r, std::span<const uint8_t> pixels,
                            unsigned stride) {
    impl_->watch.run([&] { impl_->geometry->pictures->paint(id, r, pixels, stride); });
}
namespace {
// An allocation that the driver refuses is an answer. Only a stopped device ends the frame.
template <class Change> passes::temporal::UpscaleHost::Answer answer(Change&& change) {
    using Answer = passes::temporal::UpscaleHost::Answer;
    try {
        change();
        return {};
    } catch (const DeviceLost&) {
        throw;
    } catch (const vk::OutOfMemory& e) {
        return {Answer::State::refused, UpscaleReason::memoryRefused, e.what()};
    } catch (const std::runtime_error& e) {
        return {Answer::State::refused, UpscaleReason::programMissing, e.what()};
    }
}
} // namespace
upscaling::Choice Pipeline::prepareUpscale(unsigned target, upscaling::PlanInput input, upscaling::View& owner) try {
    using Policy = passes::temporal::UpscalePolicy;
    impl_->watch.require();
    const unsigned slot = target == UINT32_MAX ? 0u : target + 1;
    // Allocations of one view. UpscalePolicy decides. Every change here waits for the one submission first, so
    // nothing is prepared in the background and no answer has to hold the view.
    struct Host final : passes::temporal::UpscaleHost {
        Pipeline& pipeline;
        vk::TransportPasses& passes;
        Policy& policy;
        const unsigned slot;

        Host(Pipeline& owner, Policy& rules, unsigned index)
            : pipeline(owner), passes(*owner.impl_->passes), policy(rules), slot(index) {}

        void edited(bool) override {}
        Offer open() override {
            const auto& p = *pipeline.impl_;
            const auto temporal = !pipeline.reconstruction ? UpscaleReason::notPrepared
                                  : p.context.features.fragmentStoresAndAtomics ? UpscaleReason::none
                                                                                : UpscaleReason::historyUnavailable;
            return {.tier = passes.supportsUpscale() ? p.tier : UpscaleFormatTier::none,
                    .limits = p.compute,
                    .temporal = temporal,
                    .history = pipeline.activeViews.temporalHistory,
                    .restores = pipeline.activeViews.temporalScale != TemporalScale::off,
                    .historyLimit = passes.detailLimit()};
        }
        bool refresh(bool) override { return false; }
        // A view never gives up its stock pictures: every resolve pass draws into them.
        Memory memory() override {
            std::uint64_t live = 0;
            for (unsigned i = 0; i <= pipeline.targets.size(); ++i)
                live += passes.stockBytes(i) + passes.upscaleBytes(i);
            const auto part = passes.upscaleBytes(slot);
            return {.live = live, .own = passes.stockBytes(slot) + part, .released = part};
        }
        // Less what other passes still allocate at their first use.
        std::optional<std::uint64_t> headroom() override {
            const auto free = pipeline.localMemoryHeadroom();
            if (!free)
                return free;
            std::uint64_t pending = 0;
            for (unsigned i = 0; i <= pipeline.targets.size(); ++i)
                pending += passes.pendingViewBytes(i);
            return *free - std::min(pending, *free);
        }
        Answer attempt(upscaling::Choice& choice, const upscaling::PlanInput& input) override {
            return answer([&] {
                passes.prepareUpscale(slot, choice.render, choice.output, choice.formatTier, input.availableBytes,
                                      input.compositeSnapshot);
            });
        }
        Live live() override {
            const bool fields = passes.hasDetail(slot);
            return {.pictures = true,
                    .fields = fields,
                    .unmade = !fields,
                    .filter = true,
                    .share = slot ? std::optional(passes.detailShare(slot)) : std::nullopt};
        }
        std::uint64_t pictureBytes() override { return 0; }
        Answer restore(const Wanted& wanted) override {
            return answer([&] { passes.makeDetail(slot, wanted.field); });
        }
        Answer filter(const upscaling::Choice& choice) override {
            return choice.render == choice.output ? Answer{} : answer([&] {
                passes.prepareUpscale(slot, choice.render, choice.output, UpscaleFormatTier::none, 0);
            });
        }
        void release() override { passes.releaseUpscale(slot, true); }
        void settled(const upscaling::Choice& choice) override {
            if (choice.active != UpscaleActive::single || choice.render == choice.output)
                passes.releaseUpscale(slot);
        }
        std::uint64_t bytes() override { return passes.stockBytes(slot) + passes.upscaleBytes(slot); }
    } host(*this, slot ? impl_->targetPolicies.at(target) : impl_->windowPolicy, slot);
    return host.policy.prepare(std::move(input), owner, host);
} catch (const DeviceLost& e) {
    impl_->watch.stop(e);
}
} // namespace engine::gpu
