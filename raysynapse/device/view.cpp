// SPDX-License-Identifier: MIT
#include "pipeline.hpp"
#include "passes/lighting.hpp"

namespace raysynapse::gpu {

void Pipeline::validateView(ViewRequest& view) {
    auto& input = view.input;
    auto& effects = view.effects;
    const auto& field = view.field;
    const auto* bend = view.bend;
    detail::revealLayer(input, effects);
    effects.disableLobes |= simpleLobes;
    field.validate(fieldProgram);
    input.cut |= input.shot && input.shot != view.history.shot;
    input.cut |= effects.openSky.enabled() && cloudsArrive(view.target);
    if (!field.inputs.empty() && effects.measurement != Measurement::none)
        throw std::invalid_argument("Disable the field for photometric measurement");
    if ((!field.inputs.empty() || effects.resolve.enabled) &&
        (input.camera.orthographic() || effects.finish.inspectsSurface()))
        throw std::invalid_argument("Use a perspective camera without surface inspection for custom shading");
    input.cut |= field.reset || (field.inputs.empty() != lastBypass);
    effects.packedMotion.infer(gpuDeformation || view.active.source().packedMotion ||
                               effects.firstPackedDraw != UINT32_MAX);
    effects.filterNormals.infer(effects.jointFiltering);
    if (input.camera.orthographic() && (!photometric || tracing() || reversedDepth || atmosphereHeight > 0))
        throw std::invalid_argument("Use a perspective camera or turn off Quality::reversedDepth and Quality::atmosphere for orthographic photometric raster");
    if (input.width != view.size.x || input.height != view.size.y || input.gpuDriven ||
        input.sampling == render::Sampling::progressive)
        throw std::invalid_argument("Pipeline requires a matching single or temporal view");
    if ((bend != nullptr) != (bendSize != 0) ||
        (bend && (!effects.packedMotion || effects.firstPackedDraw != UINT32_MAX)))
        throw std::invalid_argument("Bend pipeline requires its field and packed motion");
    (void)effects.motionStart(view.active.output().firstDynamic, view.active.output().instances.size());
    if (bend) {
        bend->validate();
        input.cut |= !bend->compatible(lastBend);
    }
    checkProfile(input, view.given, effects);
}

bool Pipeline::prepareProvider(ViewRequest& view) {
    auto& output = view.active.output();
    auto* const up = view.history.upscale.get();
    output.upscalePrepared = up != nullptr;
    output.upscale = {};
    output.upscalePhaseCount = 0;
    output.upscaleDetailBias = 0;
    if (!up)
        return true;

    auto& input = view.input;
#ifndef __EMSCRIPTEN__
    // A legal pre-existing pair retains four samples for the saved off path.
    const unsigned samples = !photometric || up->requested.mode == UpscaleMode::off ? upscaleOffRaster.sceneSamples : 1;
    if (activeRaster.sceneSamples != samples && spareRaster && spareRaster->sceneSamples == samples) {
        if (!switchRaster()) {
            upscaling::abandoned(*up);
            return false;
        }
        std::swap(activeRaster, *spareRaster);
        input.cut = true;
    }
#endif
    output.upscale = planUpscale(view.target, upscaleInput(input, view.effects, view.field, *up,
                                                            view.size.x, view.size.y), *up);
    output.upscale.sceneSamples = activeRaster.sceneSamples;
    if (up->requested.mode == UpscaleMode::off && upscaleRequestedSamples == 4 &&
        activeRaster.sceneSamples == 1 &&
#ifndef __EMSCRIPTEN__
        (!spareRaster || spareRaster->sceneSamples != 4) &&
#endif
        output.upscale.reason == UpscaleReason::none) {
        output.upscale.reason = UpscaleReason::combinationUnsupported;
        up->state.detail = spareRaster && spareRaster->sceneSamples == 4
            ? "Another view requests upscaling; this batch uses one scene sample"
            : "Four requested scene samples are unavailable in the saved off profile; this combination uses one sample";
    }
    if (photometric && up->requested.mode != UpscaleMode::off && activeRaster.sceneSamples != 1 && !up->state.preparing) {
        output.upscale.reason = UpscaleReason::combinationUnsupported;
        up->state.detail = oneSampleRefused
            ? "No memory for one scene sample, so the scene keeps four samples and cannot provide upscaling inputs"
            : "The retained raster profile has four samples and cannot provide one-sample upscaling inputs";
    }
    if (!output.upscale.draw) {
        // A failed replacement retains the preceding submitted image.
        // Do not advance the renderer, exposure, pose or provider history.
        up->state.reason = output.upscale.reason;
        upscaling::abandoned(*up);
        return false;
    }
    const auto next = upscaling::stamp(*up, output.upscale, input.time, input.cut, view.target == UINT32_MAX ? 0 : targetSet);
    input.cut |= upscaling::needsReset(up->previous, next);
    return true;
}

void Pipeline::planViewport(ViewRequest& view, ViewPlan& plan) {
    auto& input = view.input;
    auto& output = view.active.output();
    const auto target = view.target;
    const unsigned w = view.size.x, h = view.size.y;
    const auto* up = view.history.upscale.get();
    const bool temporal = input.sampling == render::Sampling::temporal;
    const bool upscaleActive = up && !output.upscale.restoreOffProfile && output.upscale.active != UpscaleActive::off;
    const bool superResolution = upscaleActive && (output.upscale.active == UpscaleActive::fsr31 ||
        output.upscale.active == UpscaleActive::dlss || output.upscale.active == UpscaleActive::fsr4 ||
        output.upscale.active == UpscaleActive::fsr31Runtime);
    const auto temporalScale = upscaleActive
        ? (output.upscale.active == UpscaleActive::temporal
            ? output.upscale.temporal == upscaling::TemporalSize::native ? TemporalScale::native
              : output.upscale.temporal == upscaling::TemporalSize::percent67 ? TemporalScale::percent67 : TemporalScale::percent50
            : TemporalScale::off)
        : temporal && prepareDetail(target) ? activeViews.temporalScale : TemporalScale::off;
    // An entirely unsupported width stream leaves narrow surfaces in
    // the scene depth test. At 67% this can pulse even with a fixed
    // camera. Keep the whole view on stock so motion never changes tier.
    const bool stockWidths = temporalScale == TemporalScale::percent67 && activeRaster.sceneSamples == 1 &&
                             solidWidths && !stripWidths;
    const bool stockMirror = temporal && detail::stockMirror(temporalScale, activeRaster.sceneSamples,
                                                             output.collectMirror, hasLobes(),
                                                             stripWidths || solidWidths);
    const auto scale = temporal && !stockWidths && !stockMirror ? temporalScale : TemporalScale::off;
    plan.requested = temporalScale;
    plan.scale = scale;
    plan.stockMirror = stockMirror;
    output.temporal = detail::temporalViewport(scale, w, h);
    if (temporal)
        output.temporal.technique = scale == TemporalScale::off ? TemporalTechnique::stock : TemporalTechnique::shared;
    if (upscaleActive) {
        output.temporal.width = output.upscale.render.width;
        output.temporal.height = output.upscale.render.height;
        if (!output.upscale.jitter) {
            input.jitter = false;
            view.effects.feedback = 0;
            output.temporal.technique = TemporalTechnique::single;
        }
        if (superResolution) {
            const auto phases = upscaling::jitterPhaseCount(output.upscale.render.width, w);
            input.period = phases;
            input.sobol = false;
            input.movingPeriod = 0;
            input.jitterScale = 1;
            output.upscalePhaseCount = upscaling::advancePhaseCount(up->phaseCount, phases, input.cut);
            output.upscaleDetailBias = upscaling::detailBias(output.upscale.render.width, w);
            output.temporal.technique = TemporalTechnique::single; // Stock colour TAA must not stack.
        }
    }
    if (scale != TemporalScale::off || upscaleActive) {
        input.width = output.temporal.width;
        input.height = output.temporal.height;
        // Two different output sizes can round to the same scene viewport.
        input.cut |= view.history.size != view.size;
    }
    if (up && !upscaleActive) {
        output.upscale.render = {output.temporal.width, output.temporal.height};
        output.upscale.history = temporal;
        output.upscale.jitter = temporal && input.jitter;
    }
    // Continuous lighting keeps the earlier single weight. Splitting
    // coverage during a light change can drop contrast on a dark strip.
    output.temporal.radialCoverage = radialWidths && scale != TemporalScale::off && activeRaster.sceneSamples == 1;
    output.temporal.splitCoverage = stripWidths && !output.temporal.radialCoverage && scale != TemporalScale::off &&
                                    activeRaster.sceneSamples == 1 && !view.effects.continuousLighting;
}

void Pipeline::prepareSceneInputs(const ViewRequest& view, bool diffuse) {
    auto& active = view.active;
    auto& history = view.history;
    auto& output = active.output();
    // No probe passes until this draw supplies a field. Preparation can be skipped or find no receivers.
    output.diffuseOffset = output.diffuseCells = output.diffuseField = output.distantWord = 0;
    output.reservation = diffuseReservation; // Even an unlit view must leave room for the previous view's trees.
    output.nextFieldEpoch = 0;
    output.diffuseReuse = output.diffuseLimited = false;
    output.probeMasks.clear();
    output.probeRanges.clear();
    output.diffuseUpload = {};
    if (diffuse) {
        output.masks.resize(active.source().draws.size());
        output.diffuseMasks = true;
        output.camera = view.input.camera;
        output.nearby.clear();
        output.diffuseProbes = view.effects.diffuseLight == DiffuseLight::probes;
        output.diffuseDraws = active.source().draws;
    } else if (output.diffuseMasks) {
        output.masks.clear();
        output.diffuseMasks = false;
    }
    // A light list that another view set in between is not a change for this one.
    history.lightsChanged = history.lightsChanged && !(history.frames && history.selection == selection &&
                                                       std::ranges::equal(history.lights, sources));
    output.choices.resize(clusterStore ? active.source().draws.size() : 0);
    output.baked = bakedLight ? &bakedDraws : nullptr;
    if (cullingAsked && !cullingRuns) {
        const auto* const wait = cullingWaits(0);
        cullingRuns = !wait;
        cullingReason = wait ? wait : "";
    }
    output.viewBounds.resize(cullingRuns ? active.source().draws.size() : 0);
}

void Pipeline::planHistory(ViewRequest& view, ViewPlan& plan, const render::Perspective& lastCamera) {
    auto& input = view.input;
    auto& output = view.active.output();
    const auto& history = view.history;
    const auto& effects = view.effects;
    const auto& lighting = plan.lighting;
    const auto scale = plan.scale;
    // Automatic exposure adapts every frame. Its pre-exposure is not a lighting change.
    const bool adapting = effects.exposure.mode == ExposureMode::automatic;
    auto compared = history.light;
    if (adapting)
        compared.exposure = lighting.exposure;
    // Nor is the continuous motion of the sun in an open sky. Only a discontinuity is.
    const bool sameSky = lighting.direction == compared.direction && lighting.radiance == compared.radiance && lighting.ambient == compared.ambient;
    if (effects.openSky.enabled() && history.effects.openSky.enabled())
        detail::followSky(compared, lighting, view.given.ambient == history.ambient);
    plan.hostCut = plan.weatherCut || input.cut;
    // Manual and automatic exposure store history at different pre-exposures and the
    // stock resolve cannot rescale it, so a change of mode starts history again.
    input.cut |= history.stockMirror != plan.stockMirror;
    input.cut |= !effects.sharesHistory(history.effects, activeViews.screenReflections) || lighting.exposure != compared.exposure ||
                 history.effects.exposure.mode != effects.exposure.mode ||
                 selection.reconstructSpots != history.reconstruction ||
                 (!effects.continuousLighting && (lighting != compared || history.lightsChanged));
    // Preserve the display grid across exactly one scheduled change of the scene grid.
    // Cuts, real resizes, projection changes and history switches still invalidate it.
    output.recoverEdges = effects.recoverEdges && scale == TemporalScale::percent67 && input.jitter &&
                          activeViews.temporalHistory == TemporalHistory::output && !history.upscale && !stripWidths &&
                          !solidWidths && activeRaster.sceneSamples == 1;
    plan.startNative = output.recoverEdges && (input.cut || !history.frames || !history.age);
    output.resumeOutput = {};
    if (plan.startNative) {
        output.temporal.scale = TemporalScale::native;
        output.temporal.width = input.width = view.size.x;
        output.temporal.height = input.height = view.size.y;
    } else if (output.recoverEdges && history.nativeStart && history.size == view.size) {
        output.resumeOutput = history.size;
    }
    // After one complete unchanged frame a static view can integrate
    // actual raster observations. Keep the same full footprint through
    // the transition so the first still frame does not restart the cycle.
    const auto& camera = input.camera;
    output.unchangedSurfaces =
        activeViews.temporalHistory == TemporalHistory::surface && scale != TemporalScale::off && history.finer && !input.cut && !view.bend &&
        input.jitter && input.period == render::ViewInput{}.period && effects.feedback > 0 &&
        !history.lightsChanged && lighting == compared && sameSky && detail::sameStill(history.effects, effects, cloudsShown > 0) &&
        volumePlan.rests(history.smoke) &&
        camera.eye == lastCamera.eye && camera.forward == lastCamera.forward && camera.up == lastCamera.up &&
        camera.fovY == lastCamera.fovY && camera.aspect == lastCamera.aspect &&
        camera.orthoHeight == lastCamera.orthoHeight && camera.nearClip == lastCamera.nearClip &&
        camera.farClip == lastCamera.farClip;
    plan.integrate = output.unchangedSurfaces && history.steady;
    plan.smoke = volumePlan.version(); // A device without the memory can restart the simulation while this view draws.
    detail::cameraJitter(input, output.temporal, activeViews.temporalHistory, activeRaster.sceneSamples,
                         solidWidths && !stripWidths);
}

std::optional<Pipeline::ViewPlan> Pipeline::prepareView(ViewRequest& view, EnvironmentReport& report) {
    // Only the caller's cut persists. A provider reset need not break motion.
    view.input.cut |= view.history.pendingCut;
    validateView(view);
    ViewPlan plan;
    const auto target = view.target;
    auto& effects = view.effects;
    auto& output = view.active.output();
    const auto slot = target == UINT32_MAX ? 0u : target + 1;
    if (weatherReserved) {
        report.track = weatherTrack;
        report.track.advance(effects.weather);
        if (effects.openSky.enabled())
            detail::weatherHaze(effects.openSky, effects.weather);
    }
    const auto tier = effects.openSky.tier;
    effects.openSky.tier = skyTiers.choose(slot, tier, bool(batch));
    plan.lighting = skyLighting(view.given, effects, view.input.camera.eye, target, tier, report.sky);
    checkShaders(view.active.source());
    // The window owns the store of bounce light. A render target beside it reads the window's
    // probes. A surface grid fits only one view, so without probes the target uses the lighting
    // without DiffuseLight.
    if (target != UINT32_MAX && windowLight != DiffuseLight::off && effects.diffuseLight != DiffuseLight::off)
        effects.diffuseLight = windowLight == DiffuseLight::probes ? DiffuseLight::probes : DiffuseLight::off;
    plan.diffuse = effects.diffuseLight != DiffuseLight::off && effects.indirect > 0;
    output.mirror.index = UINT32_MAX;
    output.mirror.moving = false;
    output.mirrorDraws.clear();
    plan.reflecting = activeViews.screenReflections && effects.reflections > 0 &&
                            effects.measurement != Measurement::illuminance && !effects.finish.inspectsSurface();
    const bool mirrors = plan.reflecting && !planes.empty() && effects.screenReflections.quality != ReflectionQuality::low;
    if (mirrors && !mirrorAvailable(target))
        returnMirror(target);
    output.collectMirror = mirrors && mirrorAvailable(target);

    // A provider can discard its own history on refusal. Rain still
    // measures motion from the last accepted camera, even in Off mode.
    const auto& history = view.history;
    plan.weatherCut = detail::hostCut(view.input.cut, history.exposureFresh, history.size, view.size,
                                      history.effects.exposure.mode, effects.exposure.mode);
    if (!prepareProvider(view))
        return std::nullopt;
    planViewport(view, plan);
    const auto lastCamera = output.camera;
    prepareSceneInputs(view, plan.diffuse);
    plan.sun = lightView(plan.lighting, effects);
    planHistory(view, plan, lastCamera);

    output.lobedHosts = std::span(std::as_const(lobedHosts)).first(effects.disableLobes ? 0 : lobedHosts.size());
    output.outlined.clear();
    output.outline.clear();
    output.bodies.clear();
    output.debug.clear();
    output.view.picture = slot;
    output.view.pictureSet = targetSet;
    return plan;
}

void Pipeline::preparePacket(const ViewRequest& view, const ViewPlan& plan, EnvironmentReport& report) {
    const auto& input = view.input;
    const auto& effects = view.effects;
    const auto& lighting = plan.lighting;
    auto& output = view.active.output();
    checkShaders(view.active.source()); // The policy may have edited the scene.
    if (std::ranges::any_of(output.wireframe, [](bool value) { return value; }))
        throw std::invalid_argument("Pipeline requires filled geometry");
    if (order)
        lastOrder = order->order(output.transparent, output.instances, input.camera);
    // Backend validation and presentation use output dimensions. The scene
    // constants, viewport and light selection use the prepared internal size.
    if (effects.resolve.enabled && !output.transparent.empty())
        throw std::invalid_argument("Custom resolve needs opaque or cutout geometry");
    output.field = view.field;
    output.target = view.target;
    output.windowFrame = batch.frame();
    output.clipPlanes = {input.camera.nearClip, input.camera.farClip};
    output.camera = input.camera;
    prepareGeometry(output, effects, plan.reflecting);
    prepareHidden(output, effects);
    if (!output.outlined.empty())
        prepareOutlines(output, effects, input.camera, view.size);
    if (effects.debugDraw)
        output.debug.prepare(*effects.debugDraw, input.camera, view.size);
    output.receivers.clear();
    output.panes.clear();
    if (plan.reflecting)
        output.collectReceivers(view.active.source(), effects.screenReflections.maxRoughness, !mapState.empty(),
                                weatherReserved && effects.groundWater.shines());
    if (output.collectMirror && output.captureFront())
        prepareMirror(output, effects.screenReflections);
    output.volumes = volumePlan.capacity() ? &volumePlan : nullptr;
    output.distant = distantLight;
    output.lamps = sources;
    output.hostCut = plan.hostCut;
    output.effectCut = plan.hostCut || (plan.requested != TemporalScale::off && output.view.reset);
    if (photometric) {
        localSet.build(output.view, sources, selection);
        output.lightWords = localSet.words();
        output.generalLamps = render::lights::detail::general(localSet);
        output.shadeOffset = 0;
        if (!shadeCapsules.empty()) {
            shadeWords.assign(localSet.words().begin(), localSet.words().end());
            output.shadeOffset = shadeSet.append(shadeWords, shadeCapsules, shadeOptions);
            output.lightWords = shadeWords;
        }
        output.lobeOffset = 0;
        if (!output.lobedHosts.empty())
            prepareLobes(output, view.active.source());
        if (plan.diffuse)
            prepareDiffuse(output, lighting, effects);
        else if (patchesReserved)
            prepareIndirect(output, lighting, effects);
        output.reconstructSpots = selection.reconstructSpots;
        output.layeredLamps = layeredLamps;
        output.plainSpots = reconstructedList && shadowOptions.lights.empty() && !automaticPages;
    }
    if (weatherReserved)
        prepareWeather(output, effects, view.target, view.size, plan.weatherCut, report);
    if (shadowSet) {
        const bool tiled = prepareShadows(output, lighting, effects, input.camera, view.target);
        if (!detail::needsSunMap(output.shadowWords, effects, output.diffuseOffset))
            output.shadows[0].clear();
        if (output.store)
            prepareGeometryPages(output, lighting, effects, tiled);
    }
#ifndef __EMSCRIPTEN__ // Ray tracing is not available in a browser.
    chooseRays(output, lighting, effects);
#endif
    if (skinningSetup)
        preparePose(output, effects);
}

void Pipeline::acceptView(const ViewRequest& view, const ViewPlan& plan) {
    auto& history = view.history;
    const auto& effects = view.effects;
    const auto target = view.target;
    auto& packet = view.active.output();
    if (packet.nextFieldEpoch)
        fieldEpoch = packet.nextFieldEpoch;
    if (packet.diffuseField) {
        probeView = packet.nextProbeView;
        if (packet.diffuseLeads) {
            ++fieldUpdate;
            moversPending = false;
        }
    }
    if (auto* up = history.upscale.get()) {
        const auto next = upscaling::stamp(*up, packet.upscale, view.input.time, packet.view.reset,
                                         target == UINT32_MAX ? 0 : targetSet);
        upscaling::completed(*up, packet.upscale, next, packet.view.reset, packet.upscalePhaseCount);
    }
    packet.picked.bodies.drew();
    activeTemporal = packet.temporal;
    activeTemporal.recovering = packet.view.recovering;
    activeTemporal.solidFallback = solidWidths;
    const auto technique = packet.mirror.index != UINT32_MAX ? ReflectionTechnique::planar
                           : plan.reflecting ? ReflectionTechnique::screen : ReflectionTechnique::off;
    const bool filtered = activeRaster.sceneSamples == 1 || plan.scale != TemporalScale::off;
    activeReflection = {technique, plan.reflecting && effects.probes.center.w > 0, target, packet.mirror.index,
                        technique == ReflectionTechnique::planar && filtered &&
                            packet.mirror.plane.maxRoughness > .25f};
    activeReflection.movingMirror = packet.mirror.moving;
    if (plan.reflecting && !planes.empty() && effects.screenReflections.quality != ReflectionQuality::low && !mirrorAvailable(target))
        activeReflection.missingMirrorBytes =
            detail::mirrorBytes(view.size.x, view.size.y, activeRaster.sceneSamples, reconstruction);
    activeFocus = detail::focusTechnique(detail::defocuses(effects), focusReserved);
    activeDebug = packet.debug.stats;
    activeReflection.draws = unsigned(packet.receivers.size() + packet.panes.size());
    for (const auto* list : {&packet.receivers, &packet.panes})
        for (const auto id : *list)
            activeReflection.triangles +=
                (packet.ranges.empty() ? view.active.source().draws : packet.ranges)[id].indexCount / 3;
    activeReflection.glassFallback = plan.reflecting && plan.scale != TemporalScale::off && hasLobes() &&
                                     !effects.disableLobes;
    if (activeTemporal.technique == TemporalTechnique::shared) {
        reportTemporal(activeTemporal);
        if (packet.accumulate && activeTemporal.technique == TemporalTechnique::supersampled)
            activeTemporal.coverage = activeRaster.sceneSamples == 4 ? TemporalCoverage::samples
                                                                     : TemporalCoverage::estimated;
    }
    // The first view after a fallback to the stock resolve starts a new history.
    const bool rebuilt = activeTemporal.technique == TemporalTechnique::shared || activeTemporal.technique == TemporalTechnique::supersampled;
    const bool starts = !std::exchange(history.rebuilt, rebuilt) && rebuilt;
    history.age = detail::historyAge(history.age, activeTemporal.technique, packet.view.reset || starts);
    activeTemporal.historyFrames = history.age;
    history.nativeStart = plan.startNative;
    history.finer = activeTemporal.technique == TemporalTechnique::supersampled;
    history.steady = packet.unchangedSurfaces;
    history.accumulated = activeTemporal.coverage != TemporalCoverage::none;
    activeDiffuseLimited = packet.diffuseLimited;
    activeTraced = effects.ambientOcclusion.enabled && packet.diffuseField &&
                   effects.ambientOcclusion.quality == OcclusionQuality::traced;
    activePoints.panel = activeTraced && activePoints.probes && activePoints.occlusion &&
                         (packet.lightWords[packet.diffuseOffset + packet.bounceFlags] & packet.bouncePanel);
    surfaceBytes = packet.diffuseOffset ? packet.pointsBegin() - render::lights::MAX_BYTES : 0;
    if (target == UINT32_MAX)
        windowLight = packet.diffuseOffset ? effects.diffuseLight : DiffuseLight::off;
    if (packet.diffuseOffset) {
        diffuseReservation = packet.reservation;
        diffuseUploaded = unsigned(diffuseGeometry.size());
        diffusePass = packet.diffusePass;
        lastDiffuse.swap(diffuseWords);
        if (packet.diffuseLeads)
            diffuseView = target;
    } else if (diffuseView == target) {
        lastDiffuse.clear();
        fieldUpdate = 0; // Probe light becomes outdated while the field is off.
    }
}

void Pipeline::countView(glm::uvec2 size, FrameStats::Totals& stats, render::Profiler* profiler) const {
    const auto pixels = std::uint64_t(size.x) * size.y;
    if (stats.opaque.saturated || stats.transparent.saturated || pixels > FrameStats::limit)
        return;
    stats.views = 1;
    stats.pixels = pixels;
    if (!profiler)
        return;
    profiler->count("Draws", double(stats.opaque.calls + stats.transparent.calls));
    profiler->count("Triangles", double(stats.opaque.triangles + stats.transparent.triangles));
    profiler->count("Objects", double(stats.opaque.instances + stats.transparent.instances));
    if (const auto bytes = graphicsBytes())
        profiler->count("Graphics MB", bytes / 1048576);
    if (const auto waiting = compiling())
        profiler->count("Shaders to compile", double(waiting));
}

// A skipped surface and an exception both abandon the prepared packet.
// The previous picture, including its public diagnostics, remains current.
void Pipeline::discardView(const ViewRequest& view, FrameStats::Totals* stats) {
    // The renderer restarts below, so the next view reads no earlier image, regardless of their content.
    auto& history = view.history;
    history.finer = history.steady = history.accumulated = false;
    history.age = 0;
    if (auto* up = history.upscale.get())
        upscaling::abandoned(*up);
    auto& output = view.active.output();
    output.field = {};
    if (output.missedProbeStart())
        fieldUpdate = 0;
    if (stats)
        *stats = {};
    if (shadowSet)
        shadowSet->reset();
    view.active.reset();
}

// A skipped surface must preserve shot, size and exposure changes until
// the first accepted picture. Otherwise a retry can hide a real cut.
void Pipeline::rememberView(const ViewRequest& view, const ViewPlan& plan, float struck) {
    auto& history = view.history;
    lastBypass = view.field.inputs.empty();
    if (view.bend)
        lastBend = *view.bend;
    if (std::exchange(history.lightsChanged, false)) {
        history.lights = sources;
        history.selection = selection;
    }
    history.reconstruction = selection.reconstructSpots;
    history.stockMirror = plan.stockMirror;
    history.effects = view.effects;
    history.light = plan.lighting;
    history.struck = struck;
    history.ambient = view.given.ambient;
    history.shot = view.input.shot;
    history.pendingCut = false;
    history.exposureFresh = false;
    history.size = view.size;
    history.smoke = plan.smoke;
    ++history.frames;
}

bool Pipeline::submitView(const ViewRequest& view, const ViewPlan& plan, EnvironmentReport&& report,
                          FrameStats::Totals* stats, render::Profiler* profiler) {
    auto& history = view.history;
    auto& output = view.active.output();
    // Selection may have invalidated the stationary-surface prediction.
    output.accumulate = plan.integrate && output.unchangedSurfaces;
    output.resetDetail = output.accumulate != history.accumulated;
    // Reflections show the previous frame, so the light of a flash reaches them one frame later.
    const float struck = detail::flashMemory(history.effects.openSky, view.effects.openSky, glm::vec3(output.view.eyeTime));
    output.memory = std::min({detail::turningMemory(history.light.direction, plan.lighting.direction), struck, history.struck});
    if (view.bend)
        output.bend = render::BendProfile::pose(*view.bend, lastBend, bendSize, output.view.reset);
    bool drew = false;
    try {
        preparePacket(view, plan, report);
        render::Zone recording("Record commands");
        drew = submit(output, plan.lighting, view.effects, stats, std::move(report));
        recording.end();
        if (drew) {
            acceptView(view, plan);
            if (stats)
                countView(view.size, *stats, profiler);
            output.field = {};
        } else {
            if (passes::lighting::replacesGrid(output))
                lastDiffuse.clear();
            if (view.field.copy.tag)
                throw std::runtime_error("No field copy submitted. Retry when the surface is available");
            discardView(view, stats);
        }
    } catch (...) {
        lastDiffuse.clear();
        discardView(view, stats);
        throw;
    }
    if (drew)
        rememberView(view, plan, struck);
    return drew;
}

} // namespace raysynapse::gpu
