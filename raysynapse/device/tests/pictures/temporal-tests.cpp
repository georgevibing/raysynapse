// SPDX-License-Identifier: MIT
// The scene can render below display size. The HUD and history stay at output resolution.
#include "../../../render/emitter.hpp"
#include "../../../render/primitives.hpp"
#include "test-scene.hpp"
#include <cstdio>
#include <string>

namespace {
namespace render = raysynapse::render;
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;
using Scale = gpu::TemporalScale;
using History = gpu::TemporalHistory;
using Technique = gpu::TemporalTechnique;

void check(gpu::Pipeline& pipeline, render::Scene& scene, const gpu::Config& config, const fs::path& output,
           const std::string& profile, Scale scale, History history, bool recover = false) {
    pipeline.selectViews({scale, history});
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}};
    gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0, .shadows = false};
    effects.recoverEdges = recover;
    auto view = gpu::test::camera(config);
    auto monitor = view;
    monitor.width = 144;
    monitor.height = 96;
    monitor.camera.eye.x = .8f;
    monitor.sampling = render::Sampling::temporal;
    const auto state = [&](const render::ViewInput& input, unsigned age, const char* name) {
        const auto actual = pipeline.temporalState();
        const bool temporal = input.sampling == render::Sampling::temporal;
        // A scheduled switch back to 67% must keep the display history.
        const bool native = effects.recoverEdges && input.jitter && scale == Scale::percent67 &&
                            history == History::output && age < 2;
        const auto selected = !temporal ? Scale::off : native ? Scale::native : scale;
        const auto percent = selected == Scale::percent67 ? 67u : selected == Scale::percent50 ? 50u : 100u;
        const auto expected = [percent](unsigned n) { return (n * percent + 99) / 100; };
        const bool finer = history == History::surface && temporal;
        const auto technique = finer      ? Technique::supersampled
                               : temporal ? Technique::shared
                                          : Technique::single;
        const auto bytes = (finer ? 80ull : temporal ? 16ull : 0ull) * input.width * input.height;
        if (actual.width != expected(input.width) || actual.height != expected(input.height) ||
            actual.scale != selected || actual.technique != technique || actual.historyFrames != age ||
            actual.historyBytes != bytes)
            throw std::runtime_error(
                profile + " " + name + " unexpected temporal state: " + std::to_string(actual.width) + "x" +
                std::to_string(actual.height) + " age " + std::to_string(actual.historyFrames) +
                " technique " + std::to_string(unsigned(actual.technique)) + " bytes " +
                std::to_string(actual.historyBytes));
    };
    const auto draw = [&](unsigned age, const char* name, bool moving = false) {
        view.time = float(age) / 60;
        view.camera.eye.x = moving ? .025f : 0;
        scene.nodes[1].local[3].x = moving ? .53f : .4f;
        scene.updateWorld();
        pipeline.draw(view, light, effects);
        state(view, age, name);
        pipeline.capture(output / ("temporal-" + profile + "-" + name + ".png"));
    };
    const auto feed = [&](unsigned age) {
        monitor.time = float(age) / 60;
        pipeline.renderTo(0, monitor, light, effects);
        state(monitor, age, "feed");
    };
#ifdef RAYSYNAPSE_VULKAN
    // Idle targets retain their stock images. Neither the declaration nor a
    // profile switch may allocate a pair before this target asks for one.
    const auto stock = uint64_t(monitor.width) * monitor.height * 40;
    const auto reserved = uint64_t(monitor.width) * monitor.height * (history == History::surface ? 80 : 16);
    if (pipeline.targetStorage(0) != stock || pipeline.rasterStorage().targets != stock)
        throw std::runtime_error(profile + " idle target already holds temporal detail");
#endif
    draw(0, "single");
    view.sampling = render::Sampling::temporal;
    draw(0, "start");
    const auto start = pipeline.temporalState();
    std::printf("%s: %ux%u scene, %ux%u output, %llu history bytes\n", profile.c_str(), start.width,
                start.height, view.width, view.height, static_cast<unsigned long long>(start.historyBytes));
    feed(0);
#ifdef RAYSYNAPSE_VULKAN
    if (pipeline.targetStorage(0) != stock + reserved || pipeline.rasterStorage().targets != stock + reserved)
        throw std::runtime_error(profile + " missing or duplicate target history pair");
#endif
    draw(1, "hold");
    gpu::Hud hud;
    hud.target(0, {8, 8, 144, 96});
    pipeline.setHud(hud);
    feed(1);
    draw(2, "monitor");
    pipeline.setHud({});
    draw(3, "move", true);
    // Replay the same ticks with no second camera or HUD. The main view
    // must not have read or advanced the monitor's history.
    if (recover)
        view.cut = true;
    else
        pipeline.reset();
    draw(0, "reset");
    view.cut = false;
    draw(1, "alone");
    draw(2, "plain");
    draw(3, "repeat", true);
    view.sampling = render::Sampling::single;
    draw(0, "off");
    view.sampling = render::Sampling::temporal;
    draw(0, "again");
    std::printf("State temporal on temporal-%s-hold, off temporal-%s-off, again temporal-%s-again\n", profile.c_str(),
                profile.c_str(), profile.c_str());
    if (profile == "67") {
        // The scale alone, so that the full-size picture keeps its history and needs no enlargement.
        scale = Scale::native;
        pipeline.selectViews({scale, history});
        draw(0, "full");
        draw(1, "full-hold");
        scale = Scale::percent67;
        pipeline.selectViews({scale, history});
        draw(0, "scaled");
        draw(1, "scaled-hold");
        std::puts("State reconstruction on temporal-67-hold, off temporal-67-full-hold, again temporal-67-scaled-hold");
    }
    if (!recover)
        return;

    // Turning the option off invalidates history and returns directly to 67%.
    effects.recoverEdges = false;
    draw(0, "disabled");
    view.jitter = false;
    draw(0, "fixed");
    effects.recoverEdges = true;
    draw(0, "fixed-requested");
    view.jitter = true;
    scale = Scale::percent50;
    pipeline.selectViews({scale, history});
    draw(0, "half");
    scale = Scale::percent67;
    history = History::surface;
    pipeline.selectViews({scale, history});
    draw(0, "surface");

    // Reach a warm 67% frame again. A real resize alone must restart the pair.
    history = History::output;
    pipeline.selectViews({scale, history});
    draw(0, "restart");
    draw(1, "warm");
    draw(2, "reduced");
    pipeline.resize(307, 209);
    view.width = 307;
    view.height = 209;
    view.camera.aspect = float(view.width) / float(view.height);
    draw(0, "resize");
    draw(1, "resize-hold");
    draw(2, "resumed");

    // A frame that fails takes the history with it. The next one starts as after a cut, with native samples.
    scene.materials[0].wireframe = true;
    bool failed = false;
    try {
        pipeline.draw(view, light, effects);
    } catch (const std::invalid_argument&) {
        failed = true;
    }
    scene.materials[0].wireframe = false;
    if (!failed)
        throw std::runtime_error(profile + " drew a wire");
    draw(0, "failed");
    draw(1, "failed-hold");
    draw(2, "failed-resumed");
}

void run(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .temporalScale = Scale::native,
                            .temporalHistory = History::output});
    std::printf("Temporal reconstruction on %s\n", pipeline.adapter().c_str());
    const gpu::RenderTarget feed{144, 96};
    pipeline.setTargets({&feed, 1});
    check(pipeline, scene, config, output, "native", Scale::native, History::output);
    check(pipeline, scene, config, output, "67", Scale::percent67, History::output);
    check(pipeline, scene, config, output, "50", Scale::percent50, History::output);
    check(pipeline, scene, config, output, "surface", Scale::percent67, History::surface);
    check(pipeline, scene, config, output, "native-surface", Scale::native, History::surface);
    check(pipeline, scene, config, output, "recover", Scale::percent67, History::output, true);
}

// A lamp smaller than two pixels jumps to another place on a wall. Its light belongs to the frame that draws it. So the frame
// after the jump has to show it as bright as a frame without a past, and leave nothing where it was.
struct Lamp : render::ScenePolicy {
    glm::vec3 centre{0};
    float radius = .012f;
    mutable const render::FrameView* view = nullptr;
    void begin(const render::FrameView& next, const render::Frustum&) const { view = &next; }
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        if (id == 1 && !render::filterEmissiveSphere(style, *view, centre, radius))
            throw std::runtime_error("The lamp was drawn as an ordinary sphere");
    }
};

void lamp(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    Lamp policy;
    const auto ball = render::sphere(policy.radius, 16, 8);
    const auto start = unsigned(scene.vertices.size()), first = unsigned(scene.indices.size());
    scene.vertices.insert(scene.vertices.end(), ball.vertices.begin(), ball.vertices.end());
    for (const auto index : ball.indices)
        scene.indices.push_back(start + index);
    scene.materials[1] = {.name = "lamp", .base = {0, 0, 0, 1}, .emissive = {3, 2, .5f}};
    const auto r = policy.radius;
    scene.draws[1] = {1, 1, first, unsigned(ball.indices.size()), {-r, -r, -r}, {r, r, r}};
    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true, .temporalScale = Scale::native,
                                           .temporalHistory = History::output});
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}};
    const gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0, .shadows = false};
    auto view = gpu::test::camera(config);
    view.sampling = render::Sampling::temporal;
    view.jitter = false;
    const auto draw = [&](float x, const char* name) {
        policy.centre = {x, .1f, .3f};
        scene.nodes[1].local = glm::translate(glm::mat4(1), policy.centre);
        scene.updateWorld();
        pipeline.draw(view, light, effects, policy);
        pipeline.capture(output / (std::string("temporal-lamp-") + name + ".png"));
    };
    draw(-.4f, "start");
    draw(-.4f, "hold");
    draw(.4f, "moved");
    pipeline.reset();
    draw(.4f, "fresh");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = raysynapse::gpu::test::captureConfig(argc, argv);
    run(config, argv[2]);
    lamp(config, argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Temporal reconstruction: %s\n", e.what());
    return 1;
}
