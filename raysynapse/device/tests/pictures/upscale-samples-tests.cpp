// SPDX-License-Identifier: MIT
// Compare FSR profile switching and the two incompatible 4x requests:
// an implicit spare normalizes the coverage options, an explicit pair stays.
#include "test-scene.hpp"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;
using Active = gpu::UpscaleActive;
using Mode = gpu::UpscaleMode;
using Reason = gpu::UpscaleReason;
constexpr gpu::Upscale request(Mode mode) {
    return {mode, gpu::UpscaleTechnique::fsr};
}
constexpr gpu::RasterProfile native{4, 128}, single{1, 128}, alternate{1, 256};

render::Scene cards() {
    auto scene = gpu::test::receiverAndBlocker();
    // Hidden magenta distinguishes ordinary bilinear sampling from the
    // premultiplied cutout program. A slanted red edge measures sample count.
    scene.textures = {{"mask", 2, 1, 1, render::Format::srgb8, {255, 255, 255, 255, 255, 0, 255, 0}}};
    for (auto& vertex : scene.vertices)
        vertex.uv.x *= 5;
    scene.materials = {
        {.name = "stripes", .cutoff = .5f, .albedo = 0, .unlit = true},
        {.name = "slant", .base = {1, 0, 0, 1}, .unlit = true},
        {.name = "green", .base = {0, 1, 0, .5f}, .blend = true, .unlit = true},
    };
    scene.nodes.push_back({"transparent", -1, scene.nodes[1].local});
    scene.nodes[2].local[3].x = -.75f;
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    return scene;
}

// A raster change restarts adaptation, but it does not create a new window.
// Keep the most recent reading visible and count each submitted view once.
void checkMeter(const gpu::Config& config, gpu::Quality quality) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.nodes[0].local[0][0] = 3;
    scene.nodes[0].local[1][1] = 2;
    scene.nodes[1].visible = false;
    scene.materials[0].unlit = true;
    scene.materials[0].base = {.5f, .5f, .5f, 1};
    scene.updateWorld();
    quality.outputPass = true;
    quality.alternateRaster = single;
    gpu::Pipeline p(scene, config, quality);
    auto view = gpu::test::camera(config);
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    effects.exposure.mode = gpu::ExposureMode::automatic;
    effects.exposure.seconds = 0; // A new luminance takes effect only at a cut.
    unsigned frames = 0;
    const auto sample = [&](gpu::RasterProfile expected, float ev, Active provider = Active::off) {
        view.sampling = provider == Active::off ? render::Sampling::single : render::Sampling::temporal;
        view.time = float(frames + 1) / 60;
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        for (;;) {
            gpu::FrameStats::Totals stats{};
            p.draw(view, {}, effects, render::ScenePolicy{}, nullptr, &stats);
            const auto state = p.upscaleState();
            if (stats.views) {
                if (state.preparing && std::chrono::steady_clock::now() < limit) {
                    // A browser shows the profile before until the new one is ready. Its views count too.
                    view.time = float(++frames + 1) / 60;
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    continue;
                }
                if (p.rasterProfile() != expected || state.active != provider)
                    throw std::runtime_error("Meter used the wrong raster profile");
                break;
            }
            if (!state.preparing || std::chrono::steady_clock::now() >= limit)
                throw std::runtime_error("Meter could not switch raster profiles. " + state.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        ++frames;
        const auto readLimit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        auto reading = p.exposure();
        while ((!reading || reading->frame < frames) && std::chrono::steady_clock::now() < readLimit) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            reading = p.exposure();
        }
        if (!reading || reading->frame != frames || !std::isfinite(reading->ev100) ||
            std::abs(reading->ev100 - ev) > .02f)
            throw std::runtime_error("Lost exposure or cut at raster frame " + std::to_string(frames));
    };
    sample(native, 2);
    sample(native, 2);
    sample(native, 2);
    const auto change = [&](gpu::RasterProfile profile, float luminance) {
        // A browser confirms new images behind the call, so the first use of a profile there is still preparing.
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (!p.selectRaster(profile)) {
            if (!p.upscaleState().preparing || std::chrono::steady_clock::now() >= limit)
                throw std::runtime_error("Completed window refused a reserved raster profile");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto held = p.exposure();
        if (!held || held->frame != frames)
            throw std::runtime_error("Raster change discarded the last completed exposure");
        scene.materials[0].base = {luminance, luminance, luminance, 1};
        scene.updateWorld();
    };
    change(single, .25f);
    sample(single, 1);
    change(native, .5f);
    sample(native, 2);
    p.setUpscale(request(Mode::quality));
    sample(single, 2, Active::fsr31);
    p.setUpscale(request(Mode::off));
    sample(native, 2);
    std::printf("Exposure retained across manual and FSR raster changes, %u frames\n", frames);
}

void check(const gpu::Config& config, const fs::path& output) {
    auto scene = cards();
    auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    unsigned frame = 0;
    const auto draw = [&](gpu::Pipeline& pipeline, const std::string& name, gpu::RasterProfile raster,
                          Active active, Reason reason = Reason::none, unsigned history = 0) {
        const bool fsr = active == Active::fsr31;
        view.time = float(++frame) / 60;
        view.sampling = fsr ? render::Sampling::temporal : render::Sampling::single;
        view.cut = history <= 1;
        scene.updateWorld();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        for (;;) {
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, light, effects, render::ScenePolicy{}, nullptr, &stats);
            const auto state = pipeline.upscaleState();
            if (!state.preparing && stats.views) {
                const auto size = [&](unsigned pixels) { return fsr ? 2 * pixels / 3 : pixels; };
                const auto want = request(active == Active::off ? Mode::off : Mode::quality);
                std::printf("%s on %s, %ux scene, %u shadow, provider %u, reason %u. %s\n", name.c_str(),
                            pipeline.adapter().c_str(), state.sceneSamples,
                            pipeline.rasterProfile().shadowResolution, unsigned(state.active),
                            unsigned(state.reason), state.detail.c_str());
                if (pipeline.rasterProfile() != raster || state.requestedSamples != native.sceneSamples ||
                    state.sceneSamples != raster.sceneSamples || state.heldLastPicture ||
                    state.active != active || state.requested != want || state.reason != reason ||
                    (reason != Reason::none && state.detail.empty()) || state.historyFrames != history ||
                    state.width != size(view.width) || state.height != size(view.height) ||
                    state.outputWidth != view.width || state.outputHeight != view.height ||
                    (fsr && (!state.gpuBytes || state.reset != (history == 1))))
                    throw std::runtime_error(name + " wrong sample profile, history or provider");
                // The normalized one-sample path must not replay a four-sample transparency mask.
                if (stats.views != 1 || stats.opaque.calls != 2 || stats.transparent.calls != 1)
                    throw std::runtime_error(name + " unexpected cutout or transparency count");
                break;
            }
            if (!state.preparing || std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error(name + " raster switch failed. " + state.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        pipeline.capture(output / ("upscale-samples-" + name + ".png"));
    };

    const gpu::Quality base{.shadowResolution = native.shadowResolution,
                            .sceneSamples = native.sceneSamples,
                            .photometric = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .upscale = request(Mode::off)};
    {
        gpu::Pipeline p(scene, config, base);
        draw(p, "native", native, Active::off);
        p.setUpscale(request(Mode::quality));
        draw(p, "scaled", single, Active::fsr31, Reason::none, 1);
        draw(p, "held", single, Active::fsr31, Reason::none, 2);
        p.setUpscale(request(Mode::off));
        draw(p, "restored", native, Active::off);
    }
    {
        auto q = base;
        q.reversedDepth = true;
        q.alternateRaster = alternate;
        q.upscale = request(Mode::quality);
        gpu::Pipeline p(scene, config, q);
        if (p.rasterProfile() != alternate)
            throw std::runtime_error("Initial FSR request lost the caller's alternate shadow size");
        draw(p, "initial", alternate, Active::fsr31, Reason::none, 1);
        p.setUpscale(request(Mode::off));
        draw(p, "saved", native, Active::off);
        p.setUpscale(request(Mode::quality));
        draw(p, "again", alternate, Active::fsr31, Reason::none, 1);
    }
    {
        auto q = base;
        q.sampleCutouts = q.separateCoverage = true;
        q.alternateRaster = alternate;
        bool rejected = false;
        try {
            gpu::Pipeline invalid(scene, config, q);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        if (!rejected)
            throw std::runtime_error("Accepted an explicit pair with four-sample-only coverage");
        q.alternateRaster.reset();
        gpu::Pipeline p(scene, config, q);
        if (p.selectRaster(native))
            throw std::runtime_error("Normalized cutout profile incorrectly retained a four-sample spare");
        draw(p, "normalized", single, Active::off, Reason::combinationUnsupported);
        p.setUpscale(request(Mode::quality));
        draw(p, "cutouts", single, Active::fsr31, Reason::none, 1);
        p.setUpscale(request(Mode::off));
        draw(p, "normalized-again", single, Active::off, Reason::combinationUnsupported);
    }
    {
        auto q = base;
        q.reversedDepth = true;
        q.alternateRaster = gpu::RasterProfile{4, 256};
        q.upscale = request(Mode::quality);
        gpu::Pipeline p(scene, config, q);
        draw(p, "retained", native, Active::single, Reason::combinationUnsupported);
        p.setUpscale(request(Mode::off));
        draw(p, "retained-off", native, Active::off);
    }
    checkMeter(config, base);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    check(config, argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Upscale samples test failed. %s\n", e.what());
    return 1;
}
