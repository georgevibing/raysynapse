// SPDX-License-Identifier: MIT
// A slanted white card is half hidden behind a black occluder. Its outline
// uses the highest style number to exercise both stencil and colour lookup.
#include "test-scene.hpp"
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {
namespace render = raysynapse::render;
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;

struct Selected : render::ScenePolicy {
    bool enabled = true;
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        if (enabled && id == 0)
            style.outline = gpu::maxOutlines;
    }
};

void check(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "marked", .base = glm::vec4(1), .unlit = true},
                       {.name = "occluder", .base = {0, 0, 0, 1}, .unlit = true}};
    auto& card = scene.nodes[0].local;
    card[0][0] = card[1][1] = .75f;
    card[1][0] = .140625f;
    auto& cover = scene.nodes[1].local;
    cover = glm::mat4(1);
    cover[0][0] = .6f;
    cover[1][1] = 1.1f;
    cover[3] = {-.6f, 0, .65f, 1};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128, .photometric = true, .outlineSamples = samples});
    std::printf("%u-sample outlines on %s\n", samples, pipeline.adapter().c_str());
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    Selected selected;
    const auto draw = [&](const char* name, unsigned count, bool clipped = false) {
        pipeline.draw(view, light, effects, selected);
        const auto state = pipeline.outlineState();
        const auto box = state.area;
        if (state.draws != count || state.samples != samples || (!count && box != glm::uvec4(0)) ||
            (count && (!box.z || !box.w || box.z > 180 || box.w > 160 || box.x + box.z > view.width ||
                       box.y + box.w > view.height || (box.x + box.z == view.width) != clipped)))
            throw std::runtime_error(std::string("Unexpected outline count, samples or bounds in ") + name);
        pipeline.capture(output / ("outline-" + std::to_string(samples) + "-" + name + ".png"));
    };
    draw("off", 0);
    auto& style = effects.outlines.back();
    style = {.line = {1, 1, 0, 1},
             .hiddenLine = {1, 0, 1, 1},
             .fill = {0, 1, 0, .5f},
             .hiddenFill = {1, 0, 0, .5f},
             .width = 6};
    draw("on", 1);
    const auto margin = effects.outlineMargin;
    effects.outlineMargin = .8f;
    draw("margin", 1);
    effects.outlineMargin = margin;
    style.width = .25f;
    try {
        pipeline.draw(view, light, effects, selected);
        throw std::runtime_error("Accepted a subminimum outline width");
    } catch (const std::invalid_argument&) {
        style.width = 6;
    }
    draw("recovered", 1);
    card[3].x = 2.0625f;
    scene.updateWorld();
    draw("clipped", 1, true);
    card[3].x = 0;
    scene.updateWorld();
    selected.enabled = false;
    draw("unmarked", 0);

    // The same card in a target of half the size, which the window shows one to one.
    const gpu::RenderTarget feed{192, 128};
    pipeline.setTargets({&feed, 1});
    auto small = view;
    small.width = feed.width;
    small.height = feed.height;
    for (const bool marked : {false, true}) {
        selected.enabled = marked;
        pipeline.renderTo(0, small, light, effects, selected);
        const auto state = pipeline.outlineState();
        if (state.draws != (marked ? 1u : 0u) || state.samples != samples || (state.area.z != 0) != marked ||
            state.area.x + state.area.z > feed.width || state.area.y + state.area.w > feed.height)
            throw std::runtime_error("Unexpected outline count, samples or bounds on the target");
        gpu::Hud panel;
        panel.target(0, {0, 0, 192, 128});
        pipeline.present(panel, {0, 0, 0, 1});
        pipeline.capture(output / ("outline-" + std::to_string(samples) + (marked ? "-target-on.png" : "-target-off.png")));
    }
}

struct Both : render::ScenePolicy {
    void configure(unsigned, const render::Material&, render::DrawStyle& style) const {
        style.outline = gpu::maxOutlines;
    }
};

// One host shader moves its card 64 pixels to the right, the other cuts a
// hole into its card. The outline follows the shape on the screen.
void hostShapes(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "moved",
                        .base = glm::vec4(1),
                        .unlit = true,
                        .shader = 0,
                        .parameters = {0, 0, 0, 2},
                        .displacement = 2},
                       {.name = "pierced", .base = glm::vec4(1), .cutoff = .5f, .unlit = true, .shader = 1}};
    auto &moved = scene.nodes[0].local, &pierced = scene.nodes[1].local;
    moved = pierced = glm::mat4(1);
    moved[0][0] = .375f;
    moved[1][1] = pierced[0][0] = pierced[1][1] = .75f;
    moved[3].x = -1.5f;
    pierced[3].x = 1.125f;
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shaders = {"outline_shift", "outline_hole"},
                            .fixedMaterials = samples == 4,
                            .outlineSamples = samples});
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    effects.outlines.back() = {.line = {1, 1, 0, 1}, .fill = {0, 1, 0, .5f}, .width = 6};
    pipeline.draw(view, light, effects, Both{});
    if (pipeline.outlineState().draws != 2)
        throw std::runtime_error("Expected two outlined host surfaces");
    pipeline.capture(output / ("outline-" + std::to_string(samples) + "-hosts.png"));
}

// Thin wires go over the picture after the resolve, and an outline lies over both. In HDR they go into a linear picture
// first, and the outline has a program of its own.
void overWire(const gpu::Config& config, const fs::path& output, unsigned samples) {
    render::Scene scene;
    scene.materials = {{.name = "card", .base = {0, 0, 1, 1}, .unlit = true},
                       {.name = "wire", .base = {1, 0, 0, 1}, .unlit = true}};
    gpu::test::rectangle(scene, {192, 128}, {128, 80}, -.5f, 0);
    gpu::test::rectangle(scene, {160.5f, 128}, {.5f, 160}, 0, 1);
    scene.nodes = {{"card"}, {"wire"}};
    scene.draws = {{0, 0, 0, 6, {-.9f, -.6f, -.5f}, {.9f, .6f, -.5f}}, {1, 1, 6, 6, {-.4f, -1, 0}, {-.3f, 1, 0}}};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .outputPass = true,
                            .outlineSamples = samples});
    auto view = gpu::test::camera(config);
    view.sampling = render::Sampling::temporal;
    view.cut = true;
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    effects.outlines.back() = {.line = {1, 1, 0, 1}, .fill = {0, 1, 0, .5f}, .width = 6};
    Selected selected;
    for (const char* name : {"on", "off", "again", "hdr-on", "hdr-off", "hdr-again"}) {
        const std::string wanted(name);
        const bool hdr = wanted.starts_with("hdr");
        if (hdr != pipeline.output().hdr)
            pipeline.setOutput({.hdr = gpu::Hdr::always, .paperWhite = 160, .peak = 800});
        selected.enabled = !wanted.ends_with("off");
        pipeline.draw(view, light, effects, selected);
        if (pipeline.outlineState().draws != unsigned(selected.enabled) || pipeline.output().hdr != hdr)
            throw std::runtime_error("Unexpected outline count or display over a thin wire");
        pipeline.capture(output / ("outline-" + std::to_string(samples) + "-wire-" + name + ".png"));
    }
}

struct TempCapture {
    fs::path path;
    ~TempCapture() {
        std::error_code ec;
        fs::remove(path, ec);
    }
};

std::vector<std::uint8_t> captureBytes(const gpu::Pipeline& pipeline, const fs::path& path) {
    pipeline.capture(path);
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("Cannot open temporary outline capture " + path.string());
    std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>(in), {});
    if (bytes.empty())
        throw std::runtime_error("Temporary outline capture is empty");
    return bytes;
}

// Consecutive unmarked offscreen + marked main frames with moving instances
// between views, plus consecutive outlined main views. Catches flight-0
// instance aliasing in the marks of outlines, and frames that overwrite shared outline images too early.
void overlapOutline(const gpu::Config& config, const fs::path& output) {
    const TempCapture temp{output / ".overlap-outline-tmp.png"};
    const auto run = [&](bool serialize) {
        auto scene = gpu::test::receiverAndBlocker();
        scene.materials = {{.name = "marked", .base = glm::vec4(1), .unlit = true},
                           {.name = "occluder", .base = {0, 0, 0, 1}, .unlit = true}};
        auto& card = scene.nodes[0].local;
        card[0][0] = card[1][1] = .75f;
        card[1][0] = .140625f;
        auto& cover = scene.nodes[1].local;
        cover = glm::mat4(1);
        cover[0][0] = .6f;
        cover[1][1] = 1.1f;
        cover[3] = {-.6f, 0, .65f, 1};
        scene.updateWorld();
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128,
                                .sceneSamples = 1,
                                .photometric = true,
                                .outlineSamples = 1});
        const gpu::RenderTarget feed{96, 64};
        pipeline.setTargets({&feed, 1});
        auto mainView = gpu::test::camera(config);
        auto altView = mainView;
        altView.width = feed.width;
        altView.height = feed.height;
        const gpu::Lighting light{.clear = {0, 0, 0, 1}};
        gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
        effects.outlines.back() = {.line = {1, 1, 0, 1},
                                   .hiddenLine = {1, 0, 1, 1},
                                   .fill = {0, 1, 0, .5f},
                                   .hiddenFill = {1, 0, 0, .5f},
                                   .width = 6};
        Selected selected;

        const auto checkMain = [&](const char* stage) {
            const auto state = pipeline.outlineState();
            const auto box = state.area;
            if (state.draws != 1 || state.samples != 1 || !box.z || !box.w ||
                box.x + box.z > mainView.width || box.y + box.w > mainView.height)
                throw std::runtime_error(std::string("Unexpected main outline state at ") + stage);
        };

        // Warmup establishes valid capture state before serialized renderTo calls.
        selected.enabled = false;
        pipeline.renderTo(0, altView, light, effects, selected);
        if (pipeline.outlineState().draws != 0 || pipeline.outlineState().area != glm::uvec4(0))
            throw std::runtime_error("Unexpected offscreen outline state at warmup");
        selected.enabled = true;
        pipeline.draw(mainView, light, effects, selected);
        checkMain("warmup");
        const auto startPng = captureBytes(pipeline, temp.path);

        for (unsigned tick = 1; tick <= 4; ++tick) {
            card[3].x = -.35f - .03f * float(tick);
            scene.updateWorld();
            altView.time = float(tick) / 60.f;
            selected.enabled = false;
            pipeline.renderTo(0, altView, light, effects, selected);
            const auto altState = pipeline.outlineState();
            if (altState.draws != 0 || altState.samples != 1 || altState.area != glm::uvec4(0))
                throw std::runtime_error("Unexpected offscreen outline state in overlap burst");
            if (serialize)
                pipeline.capture(temp.path);

            card[3].x = .12f * float(tick);
            scene.updateWorld();
            mainView.time = float(tick) / 60.f;
            selected.enabled = true;
            pipeline.draw(mainView, light, effects, selected);
            checkMain("burst");
            if (serialize)
                pipeline.capture(temp.path);
        }

        // Consecutive outlined main draws with moved instances share the images of the outlines.
        card[3].x = .55f;
        scene.updateWorld();
        mainView.time = 5.f / 60.f;
        selected.enabled = true;
        pipeline.draw(mainView, light, effects, selected);
        checkMain("consecutive");
        return std::pair{startPng, captureBytes(pipeline, temp.path)};
    };

    const auto [overlappedStart, overlappedFinal] = run(false);
    const auto [serializedStart, serializedFinal] = run(true);
    if (overlappedStart != serializedStart)
        throw std::runtime_error("Outline overlap warmup diverged from serialized baseline");
    if (overlappedFinal == overlappedStart)
        throw std::runtime_error("Outline overlap output stayed on the initial frame");
    if (overlappedFinal != serializedFinal)
        throw std::runtime_error("Overlapped offscreen+main outline output diverged from serialized path");
    std::puts("Overlapped offscreen+main outlines matched serialized output");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = raysynapse::gpu::test::captureConfig(argc, argv);
    for (const auto samples : {1u, 4u}) {
        check(config, argv[2], samples);
        hostShapes(config, argv[2], samples);
        overWire(config, argv[2], samples);
    }
    overlapOutline(config, argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Outlines: %s\n", e.what());
    return 1;
}
