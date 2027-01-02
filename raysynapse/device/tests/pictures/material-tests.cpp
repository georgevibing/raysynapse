// SPDX-License-Identifier: MIT
// The 4x4 card projects to x=64..319, y=32..223. Each texel covers 64x48
// pixels. Padded source rows and overlapping writes exercise Pipeline::paint.
#include "test-scene.hpp"
#include "../../../render/emitter.hpp"
#include "../../../render/primitives.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;

void check(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {.6f, .6f, .6f, 1}},
                       {.name = "card", .cutoff = .5f, .unlit = true, .shader = 0},
                       {.name = "film", .base = {1, 0, 0, .5f}, .blend = true, .unlit = true}};
    auto& card = scene.nodes[1].local;
    card = glm::mat4(1);
    card[0][0] = 1.2f;
    card[1][1] = .9f;
    card[3].z = .6f;
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 256,
                            .sceneSamples = samples,
                            .photometric = true,
                            .shadowPages = samples == 4 ? 1u : 0u,
                            .pageSize = 512,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .shaders = {"painted"},
                            .hostPictures = {{4, 4, gpu::Picture::rgba8}, {4, 4, gpu::Picture::r8}},
                            // The edited scene later needs a blended draw and the host's other side.
                            .fixedMaterials = samples == 4,
                            .sunCache = false});
    if (samples == 4)
        pipeline.setSunCascades(1, 5);
    const auto profile = "material-" + std::to_string(samples) + "-";
    std::printf("%s on %s\n", profile.c_str(), pipeline.adapter().c_str());
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{
        .clear = {0, 0, 0, 1}, .ambient = glm::vec3(.08f), .direction = {1, 0, 1}, .radiance = glm::vec3(4)};
    gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0, .shadows = false};
    const auto draw = [&](const char* name) {
        scene.updateWorld();
        pipeline.draw(view, light, effects);
        pipeline.capture(output / (profile + name + ".png"));
    };
    draw("empty");
    const gpu::PictureRect middle{1, 1, 2, 2};
    std::array<std::uint8_t, 20> rgba{255, 32,  0,  96, 64,  255, 16, 128, 255, 255,
                                      255, 255, 16, 0,  255, 40,  0,  128, 64,  255};
    if (pipeline.paint(0, middle, rgba, 3) != 16)
        throw std::runtime_error("Wrong RGBA paint byte count");
    rgba.fill(0); // The caller can reuse its storage immediately.
    draw("colour");
    std::array<std::uint8_t, 6> mask{0, 255, 0, 0, 64, 192};
    if (pipeline.paint(1, middle, mask, 4) != 4)
        throw std::runtime_error("Wrong R8 paint byte count");
    mask.fill(0);
    draw("mask");
    pipeline.paint(0, {0, 3, 1, 1}, std::array<std::uint8_t, 4>{128, 0, 0, 0});
    pipeline.paint(1, {0, 3, 1, 1}, std::array<std::uint8_t, 1>{255});
    pipeline.paint(1, {0, 3, 1, 1}, std::array<std::uint8_t, 1>{32});
    draw("corner");
    const auto reject = [&](unsigned slot, gpu::PictureRect rect, unsigned stride) {
        try {
            pipeline.paint(slot, rect, mask, stride);
        } catch (const std::invalid_argument&) {
            return;
        }
        throw std::runtime_error("Invalid paint request changed a picture");
    };
    reject(2, middle, 4);
    reject(1, {3, 1, 2, 2}, 4);
    reject(1, middle, 1);
    reject(0, middle, 3);
    draw("rejected");
    scene.materials[1].parameters.x = 1;
    draw("filtered");
    scene.materials[1].parameters = {0, 0, 1, 0};
    draw("swapped");
    scene.materials[1].parameters = {};
    scene.materials[1].shader = -1;
    draw("stock");
    scene.materials[1].shader = 0;
    draw("painted");

    // Grow the scene after the upload, then cover the top left changed
    // texel with an ordinary blended draw independent of the host shader.
    glm::mat4 film(1);
    film[0][0] = film[1][1] = .1f;
    film[3] = {-.1875f, .140625f, 1.5f, 1};
    scene.nodes.push_back({"film", -1, film});
    scene.nodes.back().visible = false;
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.indices.insert(scene.indices.end(), {0, 2, 1, 0, 3, 2});
    scene.nodes.push_back({"back", -1, scene.nodes[1].local});
    scene.nodes.back().visible = false;
    scene.draws.push_back({3, 1, 6, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    const raysynapse::render::SceneEdit::Range extra{6, 6};
    pipeline.edit({.indices = {&extra, 1}});
    draw("grown");
    scene.nodes[2].visible = true;
    draw("blend");
    scene.nodes[2].visible = false;
    // The reversed winding shares the same material. D3D12 snapshots
    // sidedness at the last scene edit. Exercise the live change on Vulkan
    // and compare to the explicitly refreshed D3D12 material.
    scene.nodes[1].visible = false;
    draw("wall");
    scene.nodes[3].visible = true;
    draw("culled");
    scene.materials[1].doubleSided = true;
#ifndef RAYSYNAPSE_VULKAN
    pipeline.edit({});
#endif
    draw("two-sided");
    scene.materials[1].doubleSided = false;
#ifndef RAYSYNAPSE_VULKAN
    pipeline.edit({});
#endif
    draw("one-sided");
    scene.nodes[1].visible = true;
    scene.nodes[3].visible = false;
    effects.shadows = true;
    draw("solid");
    scene.materials[1].parameters.y = 1;
    draw("holes");
    if (samples == 4 && (!pipeline.shadowStats().updates || !pipeline.shadowStats().sunCascades))
        throw std::runtime_error("Painted holes did not update the shadow page");
    scene.materials[1].parameters.y = 0;
    effects.shadows = false;
    draw("restored");
}

// A lamp smaller than two pixels, once with a surface shader that turns the colour of its light around and once with that
// colour and no shader. Both pictures have to be the same.
void lamp(const gpu::Config& config, const fs::path& output) {
    struct Lamp : raysynapse::render::ScenePolicy {
        glm::vec3 centre{.4f, .1f, .3f};
        float radius = .012f;
        mutable const raysynapse::render::FrameView* view = nullptr;
        void begin(const raysynapse::render::FrameView& next, const raysynapse::render::Frustum&) const { view = &next; }
        void configure(unsigned id, const raysynapse::render::Material&, raysynapse::render::DrawStyle& style) const {
            if (id == 1 && !raysynapse::render::filterEmissiveSphere(style, *view, centre, radius))
                throw std::runtime_error("The lamp was drawn as an ordinary sphere");
        }
    } policy;
    auto scene = gpu::test::receiverAndBlocker();
    const auto ball = raysynapse::render::sphere(policy.radius, 16, 8);
    const auto start = unsigned(scene.vertices.size()), first = unsigned(scene.indices.size());
    scene.vertices.insert(scene.vertices.end(), ball.vertices.begin(), ball.vertices.end());
    for (const auto index : ball.indices)
        scene.indices.push_back(start + index);
    const auto r = policy.radius;
    scene.draws[1] = {1, 1, first, unsigned(ball.indices.size()), {-r, -r, -r}, {r, r, r}};
    scene.nodes[1].local = glm::translate(glm::mat4(1), policy.centre);
    scene.materials[1] = {.name = "lamp", .base = {0, 0, 0, 1}, .emissive = {3, 1, .1f}, .shader = 0, .parameters = {0, 0, 0, 1}};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .shaders = {"painted"},
                            .hostPictures = {{4, 4, gpu::Picture::rgba8}, {4, 4, gpu::Picture::r8}},
                            .sunCache = false});
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}};
    const gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0, .shadows = false};
    const auto draw = [&](const char* name) {
        pipeline.draw(gpu::test::camera(config), light, effects, policy);
        pipeline.capture(output / (std::string("material-lamp-") + name + ".png"));
    };
    draw("shader");
    scene.materials[1].shader = -1;
    scene.materials[1].emissive = {.1f, 1, 3};
    draw("stock");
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
        throw std::runtime_error("Cannot open temporary material capture " + path.string());
    std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>(in), {});
    if (bytes.empty())
        throw std::runtime_error("Temporary material capture is empty");
    return bytes;
}

// Consecutive offscreen + main frames with live host picture paints between
// frames (before each view pair begins, after the previous main draw ended
// its batch logically, with no GPU waits on the overlap path), sampling both
// hostPicture0 and hostPicture1 via painted.slang. Verifies per-flight
// transfer buffers and barriers match serialized output bit-for-bit.
void overlapPaint(const gpu::Config& config, const fs::path& output) {
    const TempCapture temp{output / ".overlap-material-tmp.png"};
    const auto run = [&](bool serialize) {
        auto scene = gpu::test::receiverAndBlocker();
        scene.materials = {{.name = "wall", .base = {.6f, .6f, .6f, 1}},
                           {.name = "card", .cutoff = .5f, .unlit = true, .shader = 0}};
        auto& card = scene.nodes[1].local;
        card = glm::mat4(1);
        card[0][0] = 1.2f;
        card[1][1] = .9f;
        card[3].z = .6f;
        scene.updateWorld();
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128,
                                .sceneSamples = 1,
                                .photometric = true,
                                .virtualGeometry = 0,
                                .occlusionCulling = false,
                                .shaders = {"painted"},
                                .hostPictures = {{4, 4, gpu::Picture::rgba8}, {4, 4, gpu::Picture::r8}},
                                .sunCache = false});
        const gpu::RenderTarget feed{96, 64};
        pipeline.setTargets({&feed, 1});
        auto mainView = gpu::test::camera(config);
        auto altView = mainView;
        altView.width = feed.width;
        altView.height = feed.height;
        const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(.08f)};
        const gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0, .shadows = false};

        const auto paintView = [&](unsigned x, unsigned y, unsigned seed) {
            const std::array<std::uint8_t, 16> rgba{
                std::uint8_t((seed * 47u + 30u) & 255u),  std::uint8_t((seed * 89u + 15u) & 255u),
                std::uint8_t((seed * 137u + 60u) & 255u), std::uint8_t((seed * 73u + 90u) & 255u),
                std::uint8_t((seed * 61u + 10u) & 255u),  std::uint8_t((seed * 101u + 40u) & 255u),
                std::uint8_t((seed * 31u + 110u) & 255u), 255u,
                std::uint8_t((seed * 19u + 140u) & 255u), std::uint8_t((seed * 113u + 25u) & 255u),
                std::uint8_t((seed * 59u + 80u) & 255u),  192u,
                std::uint8_t((seed * 127u + 50u) & 255u), std::uint8_t((seed * 43u + 170u) & 255u),
                std::uint8_t((seed * 83u + 20u) & 255u),  224u};
            const std::array<std::uint8_t, 4> mask{
                std::uint8_t((seed * 37u + 48u) & 255u), std::uint8_t((seed * 67u + 96u) & 255u),
                std::uint8_t((seed * 97u + 144u) & 255u), std::uint8_t((seed * 131u + 192u) & 255u)};
            if (pipeline.paint(0, {x, y, 2, 2}, rgba) != rgba.size() ||
                pipeline.paint(1, {x, y, 2, 2}, mask) != mask.size())
                throw std::runtime_error("Unexpected host picture paint byte count in material overlap test");
        };

        // Warmup establishes initial painted texels and valid capture state.
        paintView(1, 1, 1);
        gpu::FrameStats::Totals altStats{}, mainStats{};
        pipeline.renderTo(0, altView, light, effects, raysynapse::render::ScenePolicy{}, &altStats);
        pipeline.draw(mainView, light, effects, raysynapse::render::ScenePolicy{}, nullptr, &mainStats);
        if (altStats.views != 1 || altStats.opaque.calls != 2 || mainStats.views != 1 ||
            mainStats.opaque.calls != 2)
            throw std::runtime_error("Unexpected warmup counts in material overlap test");
        const auto startPng = captureBytes(pipeline, temp.path);

        for (unsigned tick = 1; tick <= 4; ++tick) {
            // Paint between frames (after the previous draw ended its batch, with no GPU wait).
            paintView(tick % 3u, (tick / 2u) % 3u, tick * 2u);
            altView.time = float(tick) / 60.f;
            pipeline.renderTo(0, altView, light, effects, raysynapse::render::ScenePolicy{}, &altStats);
            if (altStats.views != 1 || altStats.opaque.calls != 2)
                throw std::runtime_error("Unexpected offscreen counts in material overlap test");
            if (serialize)
                pipeline.capture(temp.path);

            card[3].x = .04f * float(tick);
            scene.updateWorld();
            mainView.time = float(tick) / 60.f;
            pipeline.draw(mainView, light, effects, raysynapse::render::ScenePolicy{}, nullptr, &mainStats);
            if (mainStats.views != 1 || mainStats.opaque.calls != 2)
                throw std::runtime_error("Unexpected main counts in material overlap test");
            if (serialize)
                pipeline.capture(temp.path);
        }

        // Back-to-back main-only frame with a fresh paint exercises upload on the alternate flight too.
        paintView(1, 2, 11u);
        card[3].x = .2f;
        scene.updateWorld();
        mainView.time = 5.f / 60.f;
        pipeline.draw(mainView, light, effects, raysynapse::render::ScenePolicy{}, nullptr, &mainStats);
        if (mainStats.views != 1 || mainStats.opaque.calls != 2)
            throw std::runtime_error("Unexpected final main counts in material overlap test");
        return std::pair{startPng, captureBytes(pipeline, temp.path)};
    };

    const auto [overlappedStart, overlappedFinal] = run(false);
    const auto [serializedStart, serializedFinal] = run(true);
    if (overlappedStart != serializedStart)
        throw std::runtime_error("Material paint overlap warmup diverged from serialized baseline");
    if (overlappedFinal == overlappedStart)
        throw std::runtime_error("Material paint overlap output stayed on the initial frame");
    if (overlappedFinal != serializedFinal)
        throw std::runtime_error("Overlapped offscreen+main host paint output diverged from serialized path");
    std::puts("Overlapped offscreen+main dynamic host paint matched serialized output");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    check(config, argv[2], 1);
    check(config, argv[2], 4);
    lamp(config, argv[2]);
    overlapPaint(config, argv[2]);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Material test failed. %s\n", error.what());
    return 1;
}
