#pragma once

#include "import-camera.hpp"
#include "motion-bounds.hpp"
#include "optics.hpp"
#include "quality-plan.hpp"
#include "stage.hpp"
#include "shot-player.hpp"
#include "scene-fx.hpp"
#include "scene_view.hpp"
#include "../starter/template/host/upscaling.hpp"
#include <raysynapse/assets/pack.hpp>
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/bindings.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string_view>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace model_viewer {

#ifdef __EMSCRIPTEN__
// clang-format off
inline std::string resolveWebCanvasSelector() {
    char buffer[256]{};
    const int len = EM_ASM_INT(
        {
            var c = Module['canvas'] ||
                    (typeof document !== 'undefined' ? document.querySelector('canvas') : null);
            var sel = '#view';
            if (c) {
                if (!c.id)
                    c.id = 'rs-viewer-canvas';
                sel = '#' + c.id;
            }
            var maxLen = $1 - 1;
            var n = 0;
            for (var i = 0; i < sel.length && n < maxLen; ++i) {
                var ch = sel.charCodeAt(i);
                if (ch < 128)
                    HEAPU8[($0 >>> 0) + n++] = ch;
            }
            HEAPU8[($0 >>> 0) + n] = 0;
            return n;
        },
        buffer, static_cast<int>(sizeof(buffer)));
    return len > 0 ? std::string(buffer, static_cast<size_t>(len)) : std::string("#view");
}

inline void queryWebCanvasSize(unsigned& width, unsigned& height) {
    int dims[2]{0, 0};
    EM_ASM(
        {
            var c = Module['canvas'] ||
                    (typeof document !== 'undefined' ? document.querySelector('canvas') : null);
            if (c) {
                HEAP32[$0 >>> 2] = c.width | 0;
                HEAP32[($0 >>> 2) + 1] = c.height | 0;
            }
        },
        dims);
    if (dims[0] > 0 && dims[1] > 0) {
        width = static_cast<unsigned>(dims[0]);
        height = static_cast<unsigned>(dims[1]);
    }
}

inline void syncWebCanvasSize(unsigned width, unsigned height) {
    EM_ASM(
        {
            var c = Module['canvas'] ||
                    (typeof document !== 'undefined' ? document.querySelector('canvas') : null);
            if (c && (c.width | 0) !== $0) c.width = $0;
            if (c && (c.height | 0) !== $1) c.height = $1;
        },
        static_cast<int>(width), static_cast<int>(height));
}
// clang-format on
#endif

// Shared Windows D3D12 and Emscripten WebGPU viewer built on stock raysynapse::gpu::Pipeline.
// Destroys the active Pipeline before creating a replacement so only one swap chain /
// WebGPU canvas surface exists at any time.
class Viewer {
  public:
    CameraController camera;
#ifdef MODEL_VIEWER_METRICS
    // Compiled only by the separate measurement target. Observe the actual
    // pipeline configuration and submitted inputs before scaling up a run.
    bool metricsTiming = false, metricsStage = false;
    const raysynapse::render::Scene& metricsScene() const { return *scene; }
    const SceneEffects& metricsParticles() const { return sceneEffects; }
    unsigned metricsSamples = 1;
    mutable raysynapse::gpu::Quality metricsQuality{};
    raysynapse::gpu::Pipeline& metricsPipe() { return *pipeline; }
    raysynapse::render::ViewInput metricsView{};
    raysynapse::gpu::Effects metricsEffects{};
    raysynapse::gpu::Lighting metricsLighting{};
#endif

    Viewer(std::filesystem::path shaders, void* window = nullptr,
           int initialQuality = static_cast<int>(QualityTier::standard), unsigned initialWidth = 640u,
           unsigned initialHeight = 360u)
        : Viewer(std::move(shaders), window, presetFromQualityTier(initialQuality), initialWidth, initialHeight) {}

    Viewer(std::filesystem::path shaders, void* window, QualityPreset initialPreset,
           unsigned initialWidth = 640u, unsigned initialHeight = 360u)
        : shaderDirectory(std::move(shaders)), windowHandle(window),
          qualitySession(QualityRequest{
              .preset = initialPreset,
              .viewport = {std::max(initialWidth, 1u), std::max(initialHeight, 1u)},
              .stage = false,
              .capabilities = {.maxRenderEdge = 2048u,
                               .maxShadowResolution = 2048u,
                               .photometric4x = hasPhotometric4xShaders(shaderDirectory)},
          }),
          activeQuality(legacyQualityIndex(initialPreset)), renderWidth(std::max(initialWidth, 1u)),
          renderHeight(std::max(initialHeight, 1u)) {
        syncQualityState();
#ifdef __EMSCRIPTEN__
        canvasSelector = resolveWebCanvasSelector();
#endif
    }

    ~Viewer() {
        // Destroy pipeline before scene because Pipeline borrows scene references.
        pipeline.reset();
        scene.reset();
    }
    Viewer(const Viewer&) = delete;
    Viewer& operator=(const Viewer&) = delete;

    [[nodiscard]] bool hasScene() const noexcept { return scene != nullptr && pipeline != nullptr; }
    // A failed GPU upload may have replaced the surface. An early validation failure leaves it intact.
    [[nodiscard]] unsigned recoveryCount() const noexcept { return recoveredPipelines; }
    [[nodiscard]] const ModelBounds& modelBounds() const noexcept { return bounds; }
    [[nodiscard]] const std::string& error() const noexcept { return lastError; }
    [[nodiscard]] std::string adapter() const { return pipeline ? pipeline->adapter() : std::string{}; }
    [[nodiscard]] int qualityIndex() const noexcept { return activeQuality; }
    [[nodiscard]] const QualityPlan& qualityPlan() const noexcept { return qualitySession.plan(); }
    [[nodiscard]] QualityPreset qualityPreset() const noexcept { return qualitySession.plan().requested; }
    [[nodiscard]] std::optional<QualityPreset> effectiveQualityPreset() const noexcept {
        return qualitySession.plan().effective;
    }
    [[nodiscard]] QualityCapabilities qualityCapabilities() const noexcept {
        return qualitySession.capabilities();
    }
    [[nodiscard]] unsigned width() const noexcept { return renderWidth; }
    [[nodiscard]] unsigned height() const noexcept { return renderHeight; }
    [[nodiscard]] bool studio() const noexcept { return studioEnabled; }
    [[nodiscard]] const OpticsSettings& optics() const noexcept { return opticsSettings; }
    [[nodiscard]] const FinishSettings& finish() const noexcept { return finishSettings; }
    [[nodiscard]] float activeFovY() const noexcept {
        return studioEnabled ? verticalFovRad(opticsSettings) : kDefaultFovY;
    }
    [[nodiscard]] const FrameStats& frameStats() const noexcept { return lastStats; }

    void setStudio(bool enabled) noexcept {
        if (enabled == studioEnabled)
            return;
        studioEnabled = enabled;
        resetHistory();
    }

    void setOptics(float focalMm, float sensorHeightMm, float exposureEV) noexcept {
        const OpticsSettings next = sanitizeOptics(focalMm, sensorHeightMm, exposureEV);
        if (next == opticsSettings)
            return;
        opticsSettings = next;
        if (studioEnabled)
            resetHistory();
        else
            historyTracker.invalidate();
    }

    void setFinish(bool filmic, float temperature, float contrast, float saturation, float bloom,
                   int debug) noexcept {
        finishSettings = sanitizeFinish(filmic, temperature, contrast, saturation, bloom, debug);
    }

    void resetHistory() noexcept {
        historyTracker.invalidate();
        if (pipeline)
            pipeline->reset();
    }

    // Validate before changing the selected camera or discarding history.
    bool setImportCamera(std::optional<ImportCamera> next) {
        if (camera.isFlying())
            lastError = "Exit free flight before changing the imported camera";
        else if (next && !hasScene())
            lastError = "Load a model before selecting its camera";
        else if (next && (stage.enabled || shotPlayer.active()))
            lastError = "Use the stage camera controls for a take";
        else if (next && !next->view(bounds, float(renderWidth) / float(renderHeight)))
            lastError = "Invalid imported perspective. Check the camera axes, field of view and clipping planes";
        else {
            if (next || importedCamera) {
                importedCamera = next;
                resetHistory();
            }
            lastError.clear();
            return true;
        }
        return false;
    }

    void webFly(float dx, float dy, float dz) noexcept {
        const bool toggle = dx == 0 && dy == 0 && dz == 0;
        if (importedCamera && !camera.isFlying()) {
            if (!toggle)
                return;
            ImportCamera::startFlight(camera);
            resetHistory();
            return;
        }
        if (toggle && !camera.isFlying() && shotPlayer.active()) {
            enterTakeFlight();
            return;
        }
        camera.webFly(dx, dy, dz);
        if (toggle && importedCamera)
            resetHistory();
    }

    const Stage& presentation() const noexcept { return stage; }
    const ShotPlayer& take() const noexcept { return shotPlayer; }
    bool seekTake(unsigned frame) noexcept {
        if (camera.isFlying() || !shotPlayer.seek(stage.shots, frame)) return false;
        resetHistory();
        return true;
    }
    bool takeKey(int code) noexcept {
        if (camera.isFlying() || !shotPlayer.key(stage.shots, code)) return false;
        if (code != 'P' || shotPlayer.frame() == 0) resetHistory();
        return true;
    }
    void advanceTake(double dt) noexcept {
        if (!camera.isFlying()) shotPlayer.advance(stage.shots, dt);
    }
    void enterTakeFlight() noexcept {
        const auto pose = stage.shots.sample(shotPlayer.frame());
        camera.startFlightAt(pose.eye, pose.forward);
        resetHistory();
    }
    void setTime(float t) noexcept { if (std::isfinite(t) && t >= 0.0f) webTime = t; }
    [[nodiscard]] const ClipPlayer& playback() const noexcept { return clips; }

    bool seekClip(double seconds) {
        return clips.seek(seconds) && clips.setPlaying(false);
    }

    bool clipKey(int key, bool reverse = false) {
        const int count = clips.clipCount();
        if (!count) return false;
        switch (key) {
        case 'P': return clips.togglePlaying();
        case 'M': return count > 1 && clips.selectClip((clips.clipIndex() + (reverse ? count - 1 : 1)) % count, .25f);
        case 'N': return clips.selectClip((clips.clipIndex() + (reverse ? count - 1 : 1)) % count);
        case 'K': return clips.seek(0.0);
        case 'J':
        case 'L': {
            const double fraction = clips.normalizedTime() + (key == 'J' ? -0.1 : 0.1);
            return clips.scrubNormalized(fraction - std::floor(fraction)) && clips.setPlaying(false);
        }
        default: return false;
        }
    }

    void resetCamera() noexcept {
        importedCamera.reset();
        shotPlayer = {};
        camera.resetAll();
        if (stage.enabled) {
            camera.yaw = stage.yaw;
            camera.pitch = stage.pitch;
            camera.zoom = stage.zoom;
            camera.lightAzimuth = stage.azimuth;
        }
        resetHistory();
    }

    bool load(const std::filesystem::path& packPath, const std::filesystem::path& stagePath = {},
              const std::filesystem::path& stageRig = {},
              std::optional<raysynapse::render::Scene> generated = {}, bool varnish = false, bool keepClip = false) {
        try {
            if (generated && (!packPath.empty() || !stagePath.empty() || !stageRig.empty()))
                throw std::invalid_argument("Choose one model source");
            ClipPlayer nextClips;
            auto extension = packPath.extension().string();
            for (auto& ch : extension)
                if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
            const bool rig = extension == ".rig";
            const auto* prior = keepClip ? &clips : nullptr;
            ClipOptions options;
            if (keepClip && !rig && stageRig.empty())
                throw std::invalid_argument("Load a rig or press U to reload normally");
            if (keepClip && !clips.clipCount())
                throw std::invalid_argument("Select an animation first or press U to reload normally");
            if (!stageRig.empty() && (stagePath.empty() || rig))
                throw std::invalid_argument("A second rig input requires a static pack and its stage");
            if (rig && !stagePath.empty())
                throw std::invalid_argument("A stage requires its matching static pack");
            auto nextScene = std::make_unique<raysynapse::render::Scene>(
                generated ? std::move(*generated) :
                rig ? nextClips.loadRig(packPath, options, prior) : raysynapse::assets::loadScene(packPath, {.validateSurface = true}));
            nextScene->updateWorld();
            auto nextStage = Stage::read(stagePath, *nextScene);
            const bool keepTake = keepClip && shotPlayer.active();
            if (keepTake && nextStage.shots != stage.shots)
                throw std::invalid_argument("Camera take changed. Restore the cut and move keys or press U to restart");
            auto nextBounds = rig ? motionBounds(nextClips, *nextScene) : computeModelBounds(*nextScene);
            SceneEffects nextEffects;
            if (varnish && !nextStage.effects)
                throw std::invalid_argument("Varnish requires a stage with an fx luggage plate");
            if (nextStage.effects)
                nextEffects.prepare(*nextScene, nextStage.decal, nextStage.emitter, varnish);
            if (nextStage.surfaceDraw >= 0 && stageRig.empty())
                throw std::invalid_argument("rig-surface requires a stage rig");
            if (!stageRig.empty()) {
                // This entire scene is still private to the pending load.
                auto actor = raysynapse::animation::appendActor(*nextScene, stageRig);
                nextScene->nodes.at(actor.node).local[3] += glm::vec4(nextStage.rigOrigin, 0);
                options.prefix = nextEffects.range();
                options.surfaceDraw = nextStage.surfaceDraw;
                options.stamp = nextStage.stamp;
                nextClips.attachActor(*nextScene, std::move(actor), options, prior);
                nextBounds = motionBounds(nextClips, *nextScene);
            }
            const SceneDrawCounts nextCounts = computeSceneDrawCounts(*nextScene);
            (void)raysynapse::render::bindMaterials(*nextScene);

            unsigned targetW = qualitySession.plan().viewport.width;
            unsigned targetH = qualitySession.plan().viewport.height;
#ifdef __EMSCRIPTEN__
            if (!pipeline) {
                canvasSelector = resolveWebCanvasSelector();
                queryWebCanvasSize(targetW, targetH);
            }
#endif
            auto nextSession = qualitySession;
            auto caps = nextSession.capabilities();
            caps.photometric4x = hasPhotometric4xShaders(shaderDirectory, !nextStage.shadowed.empty());
            (void)nextSession.setCapabilities(caps);
            (void)nextSession.resize(std::max(targetW, 1u), std::max(targetH, 1u));
            const auto transition = nextSession.setStage(nextStage.enabled);
            if (!transition.plan.runnable()) {
                lastError = qualityFallbackReason(transition.plan.reason);
                return false;
            }

            // Release the active pipeline first to keep a single live surface and avoid leaks.
            pipeline.reset();

            try {
                auto nextPipeline = makePipeline(*nextScene, transition.plan, nextStage);
                failedViewport.reset();
                clips = std::move(nextClips);
                stage = std::move(nextStage);
                sceneEffects = std::move(nextEffects);
                scene = std::move(nextScene);
                pipeline = std::move(nextPipeline);
                qualitySession = nextSession;
                syncQualityState();
                bounds = nextBounds;
                sceneCounts = nextCounts;
                frameCounter = 0;
                lastStats = {};
                if (keepTake) {
                    // The resumed actor already owns the last submitted pose, including any fade.
                    // Switching clocks here would seek again and discard both animation cursors.
                    resetHistory();
                } else {
                    previousTime = webTime = 0.0f;
                    previousTake = false;
                    resetCamera();
                }
                lastError.clear();
                return true;
            } catch (const std::exception& uploadError) {
                const std::string failure = uploadError.what();
                nextScene.reset();
                restorePreviousPipeline(failure);
                return false;
            } catch (...) {
                restorePreviousPipeline("Unexpected error uploading scene");
                return false;
            }
        } catch (const std::exception& e) {
            lastError = e.what();
            return false;
        } catch (...) {
            lastError = "Unexpected error loading scene pack";
            return false;
        }
    }

    bool drawWeb(int widthPx, int heightPx, float yawRad, float pitchRad, float zoomFactor,
                 float lightAzimuthRad, int qualityIndex) {
        try {
            if (!scene)
                throw std::logic_error("No scene loaded");
            if (widthPx <= 0 || heightPx <= 0)
                throw std::invalid_argument("Viewport dimensions must be positive");
            if (!std::isfinite(yawRad) || !std::isfinite(pitchRad) || !std::isfinite(zoomFactor) ||
                zoomFactor <= 0.0f || !std::isfinite(lightAzimuthRad))
                throw std::invalid_argument("Camera and light parameters must be finite");

            if (qualityIndex < 0 || qualityIndex > static_cast<int>(QualityPreset::reference))
                throw std::invalid_argument("Invalid quality preset index");
            const auto requestedPreset = static_cast<QualityPreset>(qualityIndex);
            if (!ensurePipeline({static_cast<unsigned>(widthPx), static_cast<unsigned>(heightPx)},
                                requestedPreset)) {
                return false;
            }
            const float aspect = static_cast<float>(renderWidth) / static_cast<float>(renderHeight);
            if (importedCamera) {
                const auto perspective = importedCamera->resolve(camera, bounds, aspect, yawRad, pitchRad);
                if (!perspective)
                    throw std::invalid_argument("Imported camera cannot fit this viewport. Return to orbit");
                submitDraw(*perspective, lightAzimuthRad, webTime);
            } else {
                const auto perspective =
                    camera.resolveWebPerspective(bounds, aspect, yawRad, pitchRad, zoomFactor, activeFovY());
                submitDraw(perspective, lightAzimuthRad, webTime);
            }
            lastError.clear();
            return true;
        } catch (const std::exception& e) {
            lastError = e.what();
            return false;
        } catch (...) {
            lastError = "Unexpected error drawing frame";
            return false;
        }
    }

    // A window can keep drawing at its last good size after a failed resize.
    // Never let an offscreen capture or timing job silently use that old size.
    bool drawNative(unsigned widthPx, unsigned heightPx, float timeSeconds) {
        if (!scene)
            throw std::logic_error("No scene loaded");
        const RenderExtent viewport{widthPx, heightPx};
        if ((!pipeline || failedViewport != viewport) && !ensurePipeline(viewport, qualityPreset())) {
            if (!pipeline || !windowHandle)
                throw std::runtime_error(lastError.empty() ? "No active pipeline" : lastError);
            failedViewport = viewport;
        }
        const float aspect = static_cast<float>(renderWidth) / static_cast<float>(renderHeight);
        const auto perspective = camera.currentNativePerspective(bounds, aspect, activeFovY());
        submitDraw(perspective, camera.lightAzimuth, timeSeconds);
        return !failedViewport;
    }

    bool setQualityPreset(QualityPreset preset) {
        return ensurePipeline(failedViewport.value_or(qualityPlan().viewport), preset);
    }

    [[nodiscard]] raysynapse::gpu::UpscaleState upscaleState() const {
        auto state = pipeline ? pipeline->upscaleState() : raysynapse::gpu::UpscaleState{};
        state.requested = upscaleRequest;
        return state;
    }
    [[nodiscard]] unsigned sceneSamples() const {
        const auto state = upscaleState();
        return state.sceneSamples ? state.sceneSamples : qualityPlan().sceneSamples;
    }
    [[nodiscard]] bool upscaleEligible() const { return qualityPlan().supportsUpscaling(); }
    [[nodiscard]] const char* upscaleMessage() const {
        return upscaleEligible() ? host::upscaling::changeFailed : "Choose Cinematic to use upscaling";
    }
    bool setUpscale(raysynapse::gpu::Upscale request) {
        using namespace raysynapse::gpu;
        if (unsigned(request.mode) >= host::upscaling::modes.size() ||
            unsigned(request.technique) >= host::upscaling::techniques.size()) {
            lastError = "Upscale.mode or Upscale.technique is invalid";
            return false;
        }
        if (request.mode != UpscaleMode::off && !upscaleEligible()) {
            lastError = upscaleMessage();
            return false;
        }
        const auto previous = upscaleRequest;
        const bool prepared = upscalePrepared;
        try {
            if (upscalePrepared && upscaleEligible() && pipeline) pipeline->setUpscale(request);
            upscaleRequest = request;
            if (!upscalePrepared && request.mode != UpscaleMode::off) {
                upscalePrepared = true;
                if (scene) {
                    // First opt-in prepares programs. Later menu edits reuse this pipeline.
                    pipeline.reset();
                    pipeline = makePipeline(*scene, qualityPlan(), stage);
                    historyTracker.invalidate();
                }
            }
            lastError.clear();
            return true;
        } catch (const std::exception& error) {
            upscaleRequest = previous;
            upscalePrepared = prepared;
            if (!pipeline) restorePreviousPipeline(error.what());
            else lastError = error.what();
            return false;
        }
    }

    bool setQualityLimits(unsigned maxRenderEdge, unsigned maxShadowResolution) {
        return commitQuality([&](QualitySession& candidate) {
            return candidate.setCapabilities({maxRenderEdge, maxShadowResolution,
                                              hasPhotometric4xShaders(shaderDirectory, !stage.shadowed.empty())});
        });
    }

    void setQuality(int qualityIndex) {
        if (qualityIndex < 0 || qualityIndex > static_cast<int>(QualityPreset::reference))
            throw std::invalid_argument("Invalid quality preset index");
        if (!setQualityPreset(static_cast<QualityPreset>(qualityIndex)))
            throw std::runtime_error(lastError.empty() ? "Failed to change quality preset" : lastError);
    }

#ifndef __EMSCRIPTEN__
    void setShadows(bool enabled) noexcept {
        if (enabled == shadowsEnabled)
            return;
        shadowsEnabled = enabled;
        if (studioEnabled)
            resetHistory();
        else
            historyTracker.invalidate();
    }
    [[nodiscard]] bool shadows() const noexcept { return shadowsEnabled; }

    void capture(const std::filesystem::path& outputPath) const {
        if (!pipeline)
            throw std::logic_error("No rendered frame available for capture");
        pipeline->capture(outputPath);
    }
#endif

  private:
    void syncQualityState() noexcept {
        const auto& plan = qualitySession.plan();
        if (plan.effective) {
            activeQuality = legacyQualityIndex(*plan.effective);
            renderWidth = plan.extent.width;
            renderHeight = plan.extent.height;
        }
    }

    std::unique_ptr<raysynapse::gpu::Pipeline> makePipeline(raysynapse::render::Scene& targetScene,
                                                        const QualityPlan& plan, const Stage& recipe) const {
        if (!plan.runnable())
            throw std::invalid_argument(qualityFallbackReason(plan.reason));
        raysynapse::gpu::Config config{
            .width = plan.extent.width,
            .height = plan.extent.height,
            .shaderDirectory = shaderDirectory,
            .window = windowHandle,
            .canvas = canvasSelector.empty() ? std::string("#view") : canvasSelector,
        };
#ifndef __EMSCRIPTEN__
        // MODEL_VIEWER_VALIDATION=1 turns on the D3D12 debug layer for a test run.
        char* validation = nullptr;
        std::size_t length = 0;
        if (_dupenv_s(&validation, &length, "MODEL_VIEWER_VALIDATION") == 0 && validation) {
            config.debug = std::string_view(validation) == "1";
            std::free(validation);
        }
#endif
        raysynapse::gpu::Quality quality{
            .shadowResolution = plan.shadowResolution,
            .tracing = raysynapse::gpu::Tracing::raster,
            .sceneSamples = plan.sceneSamples,
            .photometric = plan.photometric,
            // Reduce depth ties between close, double-sided fittings in staged scenes.
            .reversedDepth = recipe.enabled,
            // Six point faces. Each face needs a coarse page and four detail pages.
            .shadowPages = static_cast<unsigned>(recipe.shadowed.size()) * 30u,
        };
        if (upscalePrepared && plan.photometric) {
            quality.upscale = upscaleRequest;
            quality.outputPass = quality.photometric;
        }
#ifdef MODEL_VIEWER_METRICS
#ifndef __EMSCRIPTEN__
        quality.benchmark = metricsTiming;
#endif
        if (metricsSamples == 4 && !metricsStage) {
            quality.photometric = true;
            quality.sceneSamples = 4;
        }
#endif
        // Glass, cloth and brushed metal from glTF (docs/surfaces.md#glass-cloth-and-brushed-metal). Only
        // for a model that uses them, so other models build no lobe programs and no scene copy.
        // The other presets draw the stock surface: anisotropy as the brush, no transmission.
        quality.lobes = quality.photometric && std::ranges::any_of(targetScene.materials, [](const auto& m) {
            return m.lobes.active();
        }) && std::filesystem::exists(shaderDirectory / lobeProgramName());
#ifdef __EMSCRIPTEN__
        syncWebCanvasSize(config.width, config.height);
#endif
        auto result = std::make_unique<raysynapse::gpu::Pipeline>(targetScene, config, quality);
        if (recipe.enabled) result->setLights(recipe.lights);
        if (!recipe.shadowed.empty())
            result->setShadowPages({.lights = recipe.shadowed});
#ifdef MODEL_VIEWER_METRICS
        metricsQuality = quality;
#endif
        return result;
    }

    void restorePreviousPipeline(const std::string& failure) {
        // resize() can fail after detaching the display images. Release the
        // damaged swap chain before opening another on the same window.
        pipeline.reset();
        if (scene && qualitySession.plan().runnable()) {
            try {
                const auto& previousPlan = qualitySession.plan();
                pipeline = makePipeline(*scene, previousPlan, stage);
                ++recoveredPipelines;
                syncQualityState();
                historyTracker.invalidate();
                lastError = failure;
                return;
            } catch (const std::exception& recoveryError) {
                pipeline.reset();
                lastError = failure + " (recovery failed: " + recoveryError.what() + ")";
                return;
            } catch (...) {
                pipeline.reset();
                lastError = failure + " (recovery failed)";
                return;
            }
        }
        lastError = failure;
    }

    bool applyPipelineTransition(const QualityTransition& transition) {
        if (!scene)
            return true;
        const auto& next = transition.plan;
        if (importedCamera && !importedCamera->view(bounds, float(next.extent.width) / float(next.extent.height))) {
            lastError = "Imported camera cannot fit this viewport. Return to orbit before resizing";
            return false;
        }
        try {
            if (!pipeline || transition.rebuildPipeline) {
                pipeline.reset();
                pipeline = makePipeline(*scene, next, stage);
            } else if (transition.resizeOnly) {
#ifdef __EMSCRIPTEN__
                syncWebCanvasSize(next.extent.width, next.extent.height);
#endif
                pipeline->resize(next.extent.width, next.extent.height);
            }
            return true;
        } catch (const std::exception& e) {
            restorePreviousPipeline(e.what());
        } catch (...) {
            restorePreviousPipeline("Failed to reconfigure quality pipeline");
        }
        return false;
    }

    bool commitQuality(auto mutate) {
        lastError.clear();
        const auto commit = tryCommitQuality(qualitySession, mutate, [&](const QualityTransition& transition) {
            return applyPipelineTransition(transition);
        });
        if (!commit.applied) {
            if (lastError.empty())
                lastError = commit.error;
            return false;
        }
        failedViewport.reset();
        syncQualityState();
        if (commit.transition.resetHistory)
            historyTracker.invalidate();
        return true;
    }

    bool ensurePipeline(RenderExtent viewport, QualityPreset preset) {
        if (pipeline && !failedViewport && qualityPlan().viewport == viewport && qualityPreset() == preset)
            return true;
        return commitQuality([&](QualitySession& candidate) { return candidate.select(preset, viewport); });
    }

    // Estimate a fixed orbit and shadow volume without following the moving subject every frame.
    struct StatsPolicy : raysynapse::render::ScenePolicy {
        unsigned temporalSample = 0;
        bool historyReset = true;

        void begin(const raysynapse::render::FrameView& frameView, const raysynapse::render::Frustum&) noexcept {
            temporalSample = frameView.sample;
            historyReset = frameView.reset;
        }
    };

    void submitDraw(raysynapse::render::Perspective perspective, float lightAzimuthRad,
                    float timeSeconds) {
        if (shotPlayer.active()) {
            timeSeconds = static_cast<float>(shotPlayer.frame() / kShotTrackFps);
            if (!camera.isFlying()) {
                const auto pose = stage.shots.sample(shotPlayer.frame());
                if (previousShot != pose.shot) resetHistory();
                previousShot = pose.shot;
                perspective.eye = pose.eye;
                perspective.forward = pose.forward;
                // Keep the frustum constant even on a long move away from the bounds.
                const float span = stage.shotDistance + glm::length(bounds.center);
                perspective.farClip = std::max(span + bounds.radius * 4, bounds.radius * 12);
                perspective.nearClip = bounds.radius * .005f;
            }
        }
        const unsigned activeShadowResolution = qualitySession.plan().shadowResolution;
        // Preserve vertex alpha when a rig cannot pack previous positions. Fall back to
        // single-frame shading for that rig instead of reusing unrelated temporal history.
        static_assert(kShadedNormalDebug == raysynapse::gpu::Finish::shadedNormals);
        static_assert(kAlbedoMipDebug == raysynapse::gpu::Finish::albedoMip);
        const bool upscaling = upscalePrepared && upscaleEligible() && upscaleRequest.mode != raysynapse::gpu::UpscaleMode::off;
        bool temporal = usesTemporalSampling(studioEnabled, finishSettings.debug) || (upscaling && !finishSettings.debug);
        if (clips.active()) {
            if (!clips.matches(*scene))
                throw std::runtime_error("Dynamic draw ranges changed after attachment");
            if (!clips.setPackedMotion(studioEnabled || upscaling))
                temporal = false;
            const double dt = std::max(0.0, double(timeSeconds) - previousTime);
            // The take owns its clock even when orbit playback was paused. A rewind
            // or clock change resamples the selected clip and cancels any live fade.
            const bool takeActive = shotPlayer.active();
            const bool resample = clips.clipCount() && stage.enabled &&
                                  (takeActive != previousTake ||
                                   ((takeActive || clips.playing()) && timeSeconds < previousTime));
            if (!(resample ? clips.seek(timeSeconds) : clips.advance(dt, takeActive)))
                throw std::runtime_error("Invalid animation interval");
            previousTake = takeActive;
            previousTime = timeSeconds;
        }
        const auto lightSetup = computeLightSetup(bounds, lightAzimuthRad);
        const auto shadowSetup = computeShadowSetup(bounds, activeShadowResolution);

        raysynapse::gpu::Lighting lighting;
        lighting.clear = lightSetup.clear;
        lighting.ambient = lightSetup.ambient;
        lighting.exposure = studioEnabled ? exposureGain(lightSetup.exposure, opticsSettings.exposureEV)
                                          : lightSetup.exposure;
        lighting.direction = lightSetup.direction;
        lighting.radiance = lightSetup.radiance;
        lighting.pointPosition = lightSetup.pointPosition;
        lighting.pointIntensity = lightSetup.pointIntensity;
        if (stage.enabled) {
            stage.animate(*scene, timeSeconds);
            if (stage.effects)
                sceneEffects.update(*scene, perspective.eye, perspective.forward, timeSeconds);
            lighting.radiance = stage.key;
            lighting.pointIntensity = {};
            lighting.ambient = {.065f, .097f, .135f};
        }

        raysynapse::gpu::Effects effects;
        effects.center = shadowSetup.center;
        effects.extent = shadowSetup.extent;
        effects.bias = shadowSetup.bias;
        effects.penumbra = shadowSetup.penumbra;
        effects.shadows = shadowsEnabled;
        effects.indirect = 0.0f;
        effects.bounceRadius = 0.0f;
        effects.feedback = temporal ? kStudioTemporalFeedback : 0.0f;
        effects.reflections = 0.0f;
        effects.samples = 1;
        effects.continuousLighting = false;
        effects.recenter = temporal && stage.enabled;
        applyStudioFinish(effects, finishSettings, studioEnabled);

        TemporalFrameKey frameKey{};
        bool cut = false;
        if (temporal) {
            frameKey = {
                .width = renderWidth,
                .height = renderHeight,
                .eye = perspective.eye,
                .forward = perspective.forward,
                .fovY = perspective.fovY,
                .lightAzimuth = lightAzimuthRad,
                .flying = camera.isFlying(),
                .studio = true,
            };
            cut = historyTracker.shouldCut(frameKey, bounds.radius);
        }

        raysynapse::render::ViewInput view{
            .camera = perspective,
            .width = renderWidth,
            .height = renderHeight,
            .time = timeSeconds,
            .sampling = temporal ? raysynapse::render::Sampling::temporal : raysynapse::render::Sampling::single,
            .gpuDriven = false,
            .jitter = temporal,
            .cut = cut,
            .period = kStudioJitterPeriod,
        };

#ifdef MODEL_VIEWER_METRICS
        metricsView = view;
        metricsEffects = effects;
        metricsEffects.packedMotion = clips.packedMotion();
        metricsEffects.firstPackedDraw = clips.firstPackedDraw();
        metricsLighting = lighting;
#endif
        StatsPolicy statsPolicy;
        try {
            clips.submit(*pipeline, *scene, view, lighting, effects, statsPolicy);
        } catch (...) {
            historyTracker.invalidate();
            throw;
        }

        if (temporal)
            historyTracker.commit(frameKey);
        else
            historyTracker.invalidate();

        ++frameCounter;
        lastStats = {
            .frameIndex = frameCounter,
            .totalDraws = sceneCounts.totalDraws,
            .opaqueDraws = sceneCounts.opaqueDraws,
            .transparentDraws = sceneCounts.transparentDraws,
            .totalTriangles = sceneCounts.totalTriangles,
            .width = renderWidth,
            .height = renderHeight,
            .temporalSample = statsPolicy.temporalSample,
            .historyReset = statsPolicy.historyReset,
            .studio = studioEnabled,
        };
    }

    std::filesystem::path shaderDirectory;
    void* windowHandle = nullptr;
    std::string canvasSelector;
    std::unique_ptr<raysynapse::render::Scene> scene;
    std::unique_ptr<raysynapse::gpu::Pipeline> pipeline;
    ModelBounds bounds;
    std::optional<ImportCamera> importedCamera;
    SceneDrawCounts sceneCounts;
    QualitySession qualitySession;
    raysynapse::gpu::Upscale upscaleRequest{};
    bool upscalePrepared = false;
    int activeQuality = static_cast<int>(QualityTier::standard);
    unsigned recoveredPipelines = 0;
    bool shadowsEnabled = true;
    bool studioEnabled = false;
    OpticsSettings opticsSettings;
    FinishSettings finishSettings;
    Stage stage;
    ShotPlayer shotPlayer;
    unsigned previousShot = 0;
    SceneEffects sceneEffects;
    ClipPlayer clips;
    float previousTime = 0;
    bool previousTake = false;
    float webTime = 0;
    TemporalCutDetector historyTracker;
    uint64_t frameCounter = 0;
    FrameStats lastStats;
    unsigned renderWidth = 640u;
    unsigned renderHeight = 360u;
    std::optional<RenderExtent> failedViewport;
    std::string lastError;
};

} // namespace model_viewer
