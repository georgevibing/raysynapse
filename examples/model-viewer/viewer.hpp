#pragma once

#include "scene_view.hpp"
#include <engine/assets/pack.hpp>
#include <engine/device/pipeline.hpp>
#include <engine/render/bindings.hpp>
#include <cmath>
#include <filesystem>
#include <memory>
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
            if (c && ((c.width | 0) !== $0 || (c.height | 0) !== $1)) {
                c.width = $0;
                c.height = $1;
            }
        },
        static_cast<int>(width), static_cast<int>(height));
}
// clang-format on
#endif

// Shared Windows D3D12 and Emscripten WebGPU viewer built on stock engine::gpu::Pipeline.
// Destroys the active Pipeline before creating a replacement so only one swap chain /
// WebGPU canvas surface exists at any time.
class Viewer {
  public:
    CameraController camera;

    Viewer(std::filesystem::path shaders, void* window = nullptr,
           int initialQuality = static_cast<int>(QualityTier::standard), unsigned initialWidth = 640u,
           unsigned initialHeight = 360u)
        : shaderDirectory(std::move(shaders)), windowHandle(window),
          activeQuality(std::clamp(initialQuality, 0, 2)), renderWidth(std::max(initialWidth, 1u)),
          renderHeight(std::max(initialHeight, 1u)) {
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
    [[nodiscard]] const ModelBounds& modelBounds() const noexcept { return bounds; }
    [[nodiscard]] const std::string& error() const noexcept { return lastError; }
    [[nodiscard]] std::string adapter() const { return pipeline ? pipeline->adapter() : std::string{}; }
    [[nodiscard]] int qualityIndex() const noexcept { return activeQuality; }
    [[nodiscard]] unsigned width() const noexcept { return renderWidth; }
    [[nodiscard]] unsigned height() const noexcept { return renderHeight; }

    bool load(const std::filesystem::path& packPath) {
        try {
            auto nextScene = std::make_unique<engine::render::Scene>(
                engine::assets::loadScene(packPath, {.validateSurface = true}));
            nextScene->updateWorld();
            const ModelBounds nextBounds = computeModelBounds(*nextScene);
            (void)engine::render::bindMaterials(*nextScene);

            unsigned targetW = renderWidth;
            unsigned targetH = renderHeight;
#ifdef __EMSCRIPTEN__
            if (!pipeline) {
                canvasSelector = resolveWebCanvasSelector();
                queryWebCanvasSize(targetW, targetH);
            }
#endif
            const auto profile = budgetProfile(activeQuality);
            const auto clamped = fitExtent(targetW, targetH, profile.maxRenderEdge);

            // Release the active pipeline first to keep a single live surface and avoid leaks.
            pipeline.reset();

            try {
                auto nextPipeline = makePipeline(*nextScene, clamped.width, clamped.height, activeQuality);
                scene = std::move(nextScene);
                pipeline = std::move(nextPipeline);
                bounds = nextBounds;
                renderWidth = clamped.width;
                renderHeight = clamped.height;
                camera.resetFlight();
                lastError.clear();
                return true;
            } catch (const std::exception& uploadError) {
                const std::string failure = uploadError.what();
                nextScene.reset();
                restorePreviousPipeline(failure);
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

            ensurePipeline(static_cast<unsigned>(widthPx), static_cast<unsigned>(heightPx), qualityIndex,
                           true);
            const float aspect = static_cast<float>(renderWidth) / static_cast<float>(renderHeight);
            const auto perspective =
                camera.resolveWebPerspective(bounds, aspect, yawRad, pitchRad, zoomFactor);
            submitDraw(perspective, lightAzimuthRad, 0.0f);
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

    void drawNative(unsigned widthPx, unsigned heightPx, float timeSeconds) {
        if (!scene)
            throw std::logic_error("No scene loaded");
        ensurePipeline(widthPx, heightPx, activeQuality, false);
        const float aspect = static_cast<float>(renderWidth) / static_cast<float>(renderHeight);
        const auto perspective = camera.currentNativePerspective(bounds, aspect);
        submitDraw(perspective, camera.lightAzimuth, timeSeconds);
    }

    void setQuality(int qualityIndex) {
        const int next = std::clamp(qualityIndex, 0, 2);
        if (next == activeQuality)
            return;
        if (!scene) {
            activeQuality = next;
            return;
        }
        const auto profile = budgetProfile(next);
        const auto extent = fitExtent(renderWidth, renderHeight, profile.maxRenderEdge);
        pipeline.reset();
        pipeline = makePipeline(*scene, extent.width, extent.height, next);
        activeQuality = next;
        renderWidth = extent.width;
        renderHeight = extent.height;
    }

#ifndef __EMSCRIPTEN__
    void setShadows(bool enabled) noexcept { shadowsEnabled = enabled; }
    [[nodiscard]] bool shadows() const noexcept { return shadowsEnabled; }

    void capture(const std::filesystem::path& outputPath) const {
        if (!pipeline)
            throw std::logic_error("No rendered frame available for capture");
        pipeline->capture(outputPath);
    }
#endif

  private:
    std::unique_ptr<engine::gpu::Pipeline> makePipeline(engine::render::Scene& targetScene, unsigned w,
                                                        unsigned h, int qualityIndex) const {
        const auto profile = budgetProfile(qualityIndex);
        engine::gpu::Config config{
            .width = w,
            .height = h,
            .shaderDirectory = shaderDirectory,
            .window = windowHandle,
            .canvas = canvasSelector.empty() ? std::string("#view") : canvasSelector,
        };
        engine::gpu::Quality quality{
            .shadowResolution = profile.shadowResolution,
            .tracing = engine::gpu::Tracing::raster,
            .sceneSamples = 1,
            .photometric = false,
            .reversedDepth = false,
            .shadowPages = 0,
        };
        return std::make_unique<engine::gpu::Pipeline>(targetScene, config, quality);
    }

    void restorePreviousPipeline(const std::string& failure) {
        if (scene) {
            try {
                pipeline = makePipeline(*scene, renderWidth, renderHeight, activeQuality);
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

    void ensurePipeline(unsigned requestedW, unsigned requestedH, int qualityIndex, bool syncCanvas) {
        const int clampedQuality = std::clamp(qualityIndex, 0, 2);
        const auto profile = budgetProfile(clampedQuality);
        const auto extent = fitExtent(requestedW, requestedH, profile.maxRenderEdge);
#ifdef __EMSCRIPTEN__
        if (syncCanvas && (extent.width != requestedW || extent.height != requestedH))
            syncWebCanvasSize(extent.width, extent.height);
#else
        (void)syncCanvas;
#endif
        if (!pipeline || clampedQuality != activeQuality) {
            pipeline.reset();
            pipeline = makePipeline(*scene, extent.width, extent.height, clampedQuality);
            activeQuality = clampedQuality;
            renderWidth = extent.width;
            renderHeight = extent.height;
        } else if (extent.width != renderWidth || extent.height != renderHeight) {
            pipeline->resize(extent.width, extent.height);
            renderWidth = extent.width;
            renderHeight = extent.height;
        }
    }

    void submitDraw(const engine::render::Perspective& perspective, float lightAzimuthRad,
                    float timeSeconds) {
        const auto profile = budgetProfile(activeQuality);
        const auto lightSetup = computeLightSetup(bounds, lightAzimuthRad);
        const auto shadowSetup = computeShadowSetup(bounds, profile.shadowResolution);

        engine::gpu::Lighting lighting;
        lighting.clear = lightSetup.clear;
        lighting.ambient = lightSetup.ambient;
        lighting.exposure = lightSetup.exposure;
        lighting.direction = lightSetup.direction;
        lighting.radiance = lightSetup.radiance;
        lighting.pointPosition = lightSetup.pointPosition;
        lighting.pointIntensity = lightSetup.pointIntensity;

        engine::gpu::Effects effects;
        effects.center = shadowSetup.center;
        effects.extent = shadowSetup.extent;
        effects.bias = shadowSetup.bias;
        effects.penumbra = shadowSetup.penumbra;
        effects.shadows = shadowsEnabled;
        effects.indirect = 0.0f;
        effects.bounceRadius = 0.0f;
        effects.feedback = 0.0f;
        effects.reflections = 0.0f;
        effects.samples = 1;

        engine::render::ViewInput view{
            .camera = perspective,
            .width = renderWidth,
            .height = renderHeight,
            .time = timeSeconds,
            .sampling = engine::render::Sampling::single,
            .gpuDriven = false,
            .jitter = false,
            .cut = false,
        };
        pipeline->draw(view, lighting, effects);
    }

    std::filesystem::path shaderDirectory;
    void* windowHandle = nullptr;
    std::string canvasSelector;
    std::unique_ptr<engine::render::Scene> scene;
    std::unique_ptr<engine::gpu::Pipeline> pipeline;
    ModelBounds bounds;
    int activeQuality = static_cast<int>(QualityTier::standard);
    bool shadowsEnabled = true;
    unsigned renderWidth = 640u;
    unsigned renderHeight = 360u;
    std::string lastError;
};

} // namespace model_viewer
