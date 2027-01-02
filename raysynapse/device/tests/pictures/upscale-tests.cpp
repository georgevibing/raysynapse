// SPDX-License-Identifier: MIT
// Compare the optional built-in FSR 3.1 path, its spatial fallback and the
// saved stock profile. The same view is retried during native preparation.
#include "test-scene.hpp"
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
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
const char* provider(Active active) {
    switch (active) {
    case Active::dlss: return "DLSS";
    case Active::fsr4: return "AMD runtime 4";
    case Active::fsr31Runtime: return "AMD runtime 3.1";
    case Active::fsr31: return "portable FSR 3.1";
    case Active::temporal: return "temporal";
    default: return "no upscaler";
    }
}

render::Scene cards() {
    auto scene = gpu::test::receiverAndBlocker();
    scene.nodes[0].local[0][0] = 3;
    scene.nodes[0].local[1][1] = 2;
    scene.materials[0].base = {.5f, .5f, .5f, 1};
    scene.materials[0].unlit = true;
    scene.materials[1] = {.name = "opaque", .base = {1, .25f, .125f, 1}, .unlit = true};
    // Separate vertices so the red pigment comes from the actual vertex stream.
    for (unsigned i = 0; i < 4; ++i) {
        auto vertex = scene.vertices[i];
        vertex.color = {.9f, .3f, .2f, 1};
        scene.vertices.push_back(vertex);
    }
    scene.indices.insert(scene.indices.end(), {4, 5, 6, 4, 6, 7});
    scene.draws[1].firstIndex = 6;
    scene.nodes[1].local[3].x = -.52f;
    scene.nodes.push_back({"transparent", -1, scene.nodes[1].local});
    scene.nodes[2].local[3].x = .52f;
    scene.materials.push_back({.name = "blue", .base = {.02f, .04f, 1, .5f}, .blend = true, .unlit = true});
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    return scene;
}

void state(const gpu::UpscaleState& s, const render::ViewInput& view, const std::string& name, Mode mode,
           Active active, unsigned history, Reason reason) {
    std::printf("%s active %u reason %u tier %u, %ux%u to %ux%u, frames %llu reset %u, %s\n", name.c_str(),
                unsigned(s.active), unsigned(s.reason), unsigned(s.formatTier), s.width, s.height,
                s.outputWidth, s.outputHeight, static_cast<unsigned long long>(s.historyFrames),
                unsigned(s.reset), s.detail.c_str());
    const auto size = [&](unsigned n) {
        if (active == Active::temporal)
            return (n * 67 + 99) / 100;
        return mode == Mode::performance ? n / 2 : mode == Mode::quality ? n * 2 / 3 : n;
    };
    if (s.preparing || s.heldLastPicture || s.requested != request(mode) || s.active != active ||
        s.width != size(view.width) || s.height != size(view.height) || s.outputWidth != view.width ||
        s.outputHeight != view.height || s.sceneSamples != 1 || s.requestedSamples != 1 ||
        s.historyFrames != history || (history && s.reset != (history == 1)) || s.reason != reason)
        throw std::runtime_error(name + " unexpected resolution, fallback or history");
    if (active == Active::fsr31 &&
        (!s.support.fsr.available || !s.support.fsr.modes[unsigned(mode)].available ||
         s.formatTier == gpu::UpscaleFormatTier::none || !s.gpuBytes || s.providerVersion.empty()))
        throw std::runtime_error(name + " missing FSR capability, program or allocation");
}

void check(const gpu::Config& config, const fs::path& output, bool reverse) {
    auto scene = cards();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .reversedDepth = reverse,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .outputPass = true,
                            .upscale = request(Mode::off)});
    const std::string prefix = reverse ? "upscale-reverse-" : "upscale-forward-";
    std::printf("%s on %s\n", prefix.c_str(), pipeline.adapter().c_str());
    const auto initial = pipeline.upscaleState();
    if (initial.active != Active::off || initial.width || initial.height || initial.historyFrames)
        throw std::runtime_error("Upscaler reported a completed picture before the first draw");
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    auto view = gpu::test::camera(config);
    auto monitor = view;
    unsigned tick = 0;
    const auto save = [&](const char* name) { pipeline.capture(output / (prefix + name + ".png")); };
    const auto draw = [&](const char* name, Mode mode, Active active, unsigned history,
                          Reason reason = Reason::none, bool feed = false) {
        scene.updateWorld();
        view.time = monitor.time = float(++tick) / 60;
        const auto deadline = gpu::test::preparationLimit(config);
        for (;;) {
            if (feed)
                pipeline.renderTo(0, monitor, {}, effects);
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, {}, effects, render::ScenePolicy{}, nullptr, &stats);
            const auto direct = pipeline.upscaleState();
            const auto other = feed ? pipeline.upscaleState(0) : gpu::UpscaleState{};
            if (stats.views && !direct.preparing && !other.preparing)
                break;
            if ((!direct.preparing && !other.preparing) || std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error(prefix + name + " could not finish preparation. " + direct.detail +
                                         other.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        state(pipeline.upscaleState(), view, prefix + name, mode, active, history, reason);
        save(name);
        view.cut = false;
    };

    draw("off", Mode::off, Active::off, 0);
    view.sampling = render::Sampling::temporal;
    pipeline.setUpscale(request(Mode::quality));
    view.cut = true;
    draw("quality", Mode::quality, Active::fsr31, 1);
    draw("held", Mode::quality, Active::fsr31, 2);
    scene.nodes[1].local[3].x = -.19f;
    scene.nodes[2].local[3].x = .77f;
    view.camera.eye.x = .035f;
    draw("moving", Mode::quality, Active::fsr31, 3);
    scene.nodes[1].local[3].x = -.52f;
    scene.nodes[2].local[3].x = .52f;
    view.camera.eye.x = 0;
    view.cut = true;
    draw("cut", Mode::quality, Active::fsr31, 1);
    try {
        pipeline.setUpscale(request(Mode(99)));
        throw std::runtime_error("Accepted invalid upscaling mode");
    } catch (const std::invalid_argument&) {
        state(pipeline.upscaleState(), view, prefix + "rejected", Mode::quality, Active::fsr31, 1,
              Reason::none);
        save("rejected");
    }
    view.jitter = false;
    draw("spatial", Mode::quality, Active::single, 0, Reason::jitterDisabled);
    view.jitter = true;
    view.sampling = render::Sampling::single;
    draw("single", Mode::quality, Active::single, 0, Reason::samplingUnsupported);
    view.sampling = render::Sampling::temporal;
    effects.exposure.mode = gpu::ExposureMode::automatic;
    effects.exposure.seconds = 1.f / 60;
    view.cut = true;
    draw("auto", Mode::quality, Active::fsr31, 1);
    const auto reading = pipeline.exposure();
    if (!reading || !std::isfinite(reading->gain) || reading->gain <= 0 || reading->gain >= .8f)
        throw std::runtime_error("Missing automatic exposure in the reconstructed picture");
    effects.exposure = {};
    pipeline.setUpscale(request(Mode::performance));
    draw("performance", Mode::performance, Active::fsr31, 1);

    const gpu::RenderTarget feed{192, 128};
    pipeline.setTargets({&feed, 1});
    pipeline.setUpscale(0, request(Mode::quality));
    monitor.width = feed.width;
    monitor.height = feed.height;
    monitor.camera.eye.x = -.25f;
    monitor.sampling = render::Sampling::temporal;
    monitor.cut = true;
    gpu::Hud hud;
    hud.target(0, {8, 8, 192, 128});
    pipeline.setHud(hud);
    draw("feed", Mode::performance, Active::fsr31, 2, Reason::none, true);
    state(pipeline.upscaleState(0), monitor, prefix + "feed target", Mode::quality, Active::fsr31, 1,
          Reason::none);
    draw("retained", Mode::performance, Active::fsr31, 3);
    state(pipeline.upscaleState(0), monitor, prefix + "retained target", Mode::quality, Active::fsr31, 1,
          Reason::none);
    pipeline.setHud({});
    pipeline.setTargets({});
    try {
        (void)pipeline.upscaleState(0);
        throw std::runtime_error("Removed target retained upscaler state");
    } catch (const std::out_of_range&) {
    }
    const auto resize = [&](unsigned width, unsigned height) {
        pipeline.resize(width, height);
        view.width = width;
        view.height = height;
        view.camera.aspect = float(width) / float(height);
    };
    pipeline.setUpscale(request(Mode::quality));
    resize(307, 209);
    draw("resized", Mode::quality, Active::fsr31, 1);
    resize(123, 87);
    draw("small", Mode::quality, Active::temporal, 1, Reason::viewSizeUnsupported);
    resize(config.width, config.height);
    draw("restored", Mode::quality, Active::fsr31, 1);
    // A vendor program that this build or adapter does not have gives its reason, and the nearest one draws.
    const auto vendor = [&](const char* name, gpu::UpscaleTechnique technique) {
        const gpu::Upscale wanted{Mode::quality, technique};
        pipeline.setUpscale(wanted);
        view.cut = true;
        const auto deadline = gpu::test::preparationLimit(config);
        gpu::UpscaleState drawn;
        for (;;) {
            view.time = float(++tick) / 60;
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, {}, effects, render::ScenePolicy{}, nullptr, &stats);
            drawn = pipeline.upscaleState();
            if (stats.views && !drawn.preparing)
                break;
            if (std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error(prefix + name + " could not finish preparation. " + drawn.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto& support =
            technique == gpu::UpscaleTechnique::dlss ? drawn.support.dlss : drawn.support.fsrRuntime;
        std::printf("Provider %s%s asked for %s: %s, reason %u, %s drew. %s\n", prefix.c_str(), name,
                    technique == gpu::UpscaleTechnique::dlss ? "DLSS" : "the AMD runtime",
                    support.available ? "available" : "refused", unsigned(drawn.reason), provider(drawn.active),
                    drawn.detail.c_str());
        // A build with the vendor files may draw with them. Only a refusal has a reason and a fallback.
        if (drawn.requested != wanted || drawn.heldLastPicture || (!support.available &&
            (support.reason == Reason::none || drawn.reason != support.reason || drawn.detail.empty() ||
             drawn.active != Active::fsr31)))
            throw std::runtime_error(prefix + name + " did not name the refused provider or its fallback");
        if (!support.available)
            save(name);
        view.cut = false;
    };
    vendor("dlss", gpu::UpscaleTechnique::dlss);
    vendor("amd", gpu::UpscaleTechnique::fsrRuntime);
    pipeline.setUpscale(request(Mode::off));
    view.sampling = render::Sampling::single;
    draw("disabled", Mode::off, Active::off, 0);
}

#ifdef RAYSYNAPSE_MATERIAL_MAPS
// A card that starts to blend needs another program. A browser shows nothing until it has compiled that one, and the maps
// of the same frame must be in the next picture.
void maps(const gpu::Config& config, const fs::path& output) {
    auto scene = cards();
    scene.materials[2].blend = false;
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .materialMaps = true,
                            .outputPass = true,
                            .upscale = request(Mode::quality)});
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    auto view = gpu::test::camera(config);
    view.sampling = render::Sampling::temporal;
    view.cut = true;
    unsigned tick = 0;
    // Returns how many frames waited for a program of the camera.
    const auto draw = [&](const char* name) {
        const auto deadline = gpu::test::preparationLimit(config);
        unsigned waited = 0;
        for (view.time = float(++tick) / 60;;) {
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, {}, effects, render::ScenePolicy{}, nullptr, &stats);
            const auto drawn = pipeline.upscaleState();
            if (stats.views && !drawn.preparing)
                break;
            waited += drawn.detail.starts_with("The browser is compiling the camera programs");
            if (std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error(std::string("upscale-maps-") + name + " could not finish preparation. " + drawn.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        pipeline.capture(output / (std::string("upscale-maps-") + name + ".png"));
        return waited;
    };
    (void)draw("off");
    const render::Texture green{"green", 1, 1, 1, render::Format::srgb8, {0, 255, 0, 255}};
    const gpu::MaterialMap map{0, gpu::Channel::albedo, &green};
    pipeline.setMaterialMaps({&map, 1});
    scene.materials[2].blend = true;
    [[maybe_unused]] const auto waited = draw("green");
#ifdef __EMSCRIPTEN__
    if (!waited)
        throw std::runtime_error("upscale-maps-green waited for no program, so it tests nothing");
#endif
    pipeline.setMaterialMaps({});
    (void)draw("reset");

    // A panel of the game that throws takes its frame away, and not the maps of that frame.
    struct Panel final : gpu::LastPass {
        void draw(const Frame&) override { throw std::runtime_error("No panel"); }
    } panel;
    auto covered = effects;
    covered.lastPass = &panel;
    pipeline.setMaterialMaps({&map, 1});
    try {
        pipeline.draw(view, {}, covered);
        throw std::logic_error("The panel of upscale-maps-again did not throw");
    } catch (const std::runtime_error& error) {
        if (error.what() != std::string_view("No panel"))
            throw;
    }
    (void)draw("again");
}
#endif
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (bool reverse : {false, true})
        check(config, argv[2], reverse);
#ifdef RAYSYNAPSE_MATERIAL_MAPS
    maps(config, argv[2]);
#endif
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Upscaling test failed. %s\n", error.what());
    return 1;
}
