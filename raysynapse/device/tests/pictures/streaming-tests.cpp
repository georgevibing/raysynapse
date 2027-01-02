// SPDX-License-Identifier: MIT
// Public partial scene edits. The unedited green image comes from a counted source.
#include "test-scene.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {
namespace render = raysynapse::render;
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;
using Range = render::SceneEdit::Range;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

struct Green final : render::TextureSource {
    mutable unsigned reads = 0;
    std::size_t size() const noexcept override { return 4; }
    void read(std::span<std::uint8_t> bytes) const override {
        require(bytes.size() == size(), "Unexpected texture read size");
        ++reads;
        bytes[0] = bytes[2] = 0;
        bytes[1] = bytes[3] = 255;
    }
};

void check(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    const auto kept = std::make_shared<Green>();
    scene.textures = {{"changing", 1, 1, 1, render::Format::srgb8, {255, 0, 0, 255}},
                      {"kept", 1, 1, 1, render::Format::srgb8, {}, {}, kept}};
    scene.materials = {{.name = "left", .albedo = 0, .unlit = true},
                       {.name = "right", .albedo = 1, .unlit = true}};
    const auto square = scene.vertices;
    scene.vertices.insert(scene.vertices.end(), square.begin(), square.end());
    scene.indices.insert(scene.indices.end(), {4, 5, 6, 4, 6, 7});
    scene.draws[1].firstIndex = 6;
    for (unsigned i = 0; i < 2; ++i) {
        auto& transform = scene.nodes[i].local;
        transform = glm::mat4(1);
        transform[0][0] = transform[1][1] = .5625f;
        transform[3].x = i ? 1.125f : -1.125f;
    }
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true});
    std::printf("Streaming on %s\n", pipeline.adapter().c_str());
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const gpu::RenderTarget feed{96, 64};
    auto monitor = view;
    monitor.width = feed.width;
    monitor.height = feed.height;
    pipeline.setTargets({&feed, 1});
    pipeline.renderTo(0, monitor, light, effects);
    gpu::Hud hud;
    hud.target(0, {8, 8, 96, 64});
    pipeline.setHud(hud);
    const auto draw = [&](const char* name) {
        pipeline.draw(view, light, effects);
        pipeline.capture(output / (std::string("stream-") + name + ".png"));
        require(kept->reads == 1, "Re-uploaded the unedited green texture");
    };
    draw("initial");
    const Range left{0, 1}, bottom{0, 2}, corner{5, 1};
    scene.vertices[0].position.y = scene.vertices[1].position.y = 0;
    const auto vertices = pipeline.edit({.vertices = {&bottom, 1}, .draws = {&left, 1}});
    require(!vertices.grew && vertices.reserved && vertices.uploaded == 2 * sizeof(render::Vertex),
            "Expected just two vertices to upload in place");
    draw("vertices");
    scene.indices[5] = 0;
    const auto indices = pipeline.edit({.indices = {&corner, 1}, .draws = {&left, 1}});
    require(!indices.grew && indices.reserved == vertices.reserved &&
                indices.uploaded == sizeof(std::uint32_t),
            "Expected just one index to upload in place");
    draw("indices");
    scene.vertices[0].position.y = scene.vertices[1].position.y = -1;
    scene.indices[5] = 3;
    pipeline.edit({.vertices = {&bottom, 1}, .indices = {&corner, 1}, .draws = {&left, 1}});
    draw("restored");

    // The full-resolution texture adds detail around the same 1x1 mip.
    const std::uint32_t changing = 0;
    scene.textures[0].bytes = {0, 0, 188, 255};
    const auto images = pipeline.edit({.textures = {&changing, 1}});
    require(images.uploaded >= 4 && images.reserved == vertices.reserved, "Missing replacement image");
    draw("coarse");
    const auto coarse = scene.textures[0];
    scene.textures[0] = {"changing", 2, 2, 2, render::Format::srgb8, {0,   0,   255, 255, 0,   0,  0,
                                                                      255, 0,   0,   255, 255, 0,  0,
                                                                      0,   255, 0,   0,   188, 255}};
    const render::SceneEdit levels{.textures = {&changing, 1}, .levelsOnly = true};
    const auto fine = pipeline.edit(levels);
    require(fine.uploaded >= 20 && fine.reserved == vertices.reserved, "Missing finer levels");
    draw("fine");
    const auto reject = [&](render::SceneEdit edit, const char* failure) {
        try {
            pipeline.edit(edit);
        } catch (const std::invalid_argument&) {
            return;
        }
        throw std::runtime_error(failure);
    };
    const Range invalid{7, 2}, wrap{UINT32_MAX, 2};
    const std::array<std::uint32_t, 2> duplicates{0, 0};
    reject({.vertices = {&invalid, 1}}, "Accepted a partial vertex overrun");
    reject({.indices = {&wrap, 1}}, "Accepted an overflowing index range");
    reject({.textures = duplicates}, "Accepted a duplicate replacement");
    reject({.textures = levels.textures, .draws = {&left, 1}, .levelsOnly = true},
           "Accepted geometry in an image-only edit");
    draw("rejected");
    scene.textures[0] = coarse;
    pipeline.edit(levels);
    draw("demoted");
    pipeline.renderTo(0, monitor, light, effects);
    draw("refreshed");

    // Grow both buffers. Only the new square is listed, so the first two
    // depend on the copies of the live device data.
    scene.vertices.insert(scene.vertices.end(), square.begin(), square.end());
    scene.indices.insert(scene.indices.end(), {8, 9, 10, 8, 10, 11});
    const auto image = std::uint32_t(scene.textures.size()); // Binding can append fallback maps.
    scene.textures.push_back({"new", 1, 1, 1, render::Format::srgb8, {255, 255, 0, 255}});
    scene.materials.push_back({.name = "centre", .albedo = int(image), .unlit = true});
    scene.nodes.push_back({"centre"});
    scene.nodes[2].local[0][0] = scene.nodes[2].local[1][1] = .3125f;
    scene.draws.push_back({2, 2, 12, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    const Range moreVertices{8, 4}, moreIndices{12, 6};
    reject({.vertices = {&moreVertices, 1}, .indices = {&moreIndices, 1}},
           "Accepted an unlisted appended image");
    const auto growth = pipeline.edit(
        {.vertices = {&moreVertices, 1}, .indices = {&moreIndices, 1}, .textures = {&image, 1}});
    require(growth.grew && growth.reserved > vertices.reserved &&
                growth.uploaded >= 4 * sizeof(render::Vertex) + 6 * sizeof(std::uint32_t) + 4,
            "Missing vertex, index or image growth");
    draw("growth");
    pipeline.renderTo(0, monitor, light, effects);
    draw("new-feed");

    // Rebind an existing material to another resident texture without editing images.
    scene.materials[0].albedo = 1;
    const auto rebound = pipeline.edit({});
    require(!rebound.uploaded && rebound.reserved == growth.reserved, "Unexpected upload on material rebind");
#ifdef RAYSYNAPSE_VULKAN
    require(!rebound.grew, "Unexpected growth on material rebind");
#endif
    draw("rebound");
    scene.materials[0].albedo = 0;
    const auto restoredMap = pipeline.edit({});
    require(!restoredMap.uploaded, "Unexpected upload on material restore");
    draw("rebound-off");
    scene.materials[0].albedo = 1;
    require(!pipeline.edit({}).uploaded, "Unexpected upload on the second material rebind");
    draw("rebound-again");
    std::puts("State replace-instance on stream-rebound, off stream-rebound-off, again stream-rebound-again: "
              "1, 0, 1 replaced, 0 bytes uploaded");
    scene.materials[0].albedo = 0;
    pipeline.edit({});

    // Queue multiple in-place edits immediately after a draw without waiting for capture,
    // then verify FIFO overwrite order and that a subsequent growth preserves deferred writes.
    pipeline.draw(view, light, effects);
    scene.vertices[0].position.y = scene.vertices[1].position.y = 0.5f;
    const auto queuedA = pipeline.edit({.vertices = {&bottom, 1}, .draws = {&left, 1}});
    require(!queuedA.grew && queuedA.uploaded == 2 * sizeof(render::Vertex),
            "Expected first queued vertex edit in place");
    scene.vertices[0].position.y = scene.vertices[1].position.y = 0.f;
    scene.indices[5] = 0;
    const auto queuedB =
        pipeline.edit({.vertices = {&bottom, 1}, .indices = {&corner, 1}, .draws = {&left, 1}});
    require(!queuedB.grew && queuedB.uploaded == 2 * sizeof(render::Vertex) + sizeof(std::uint32_t),
            "Expected second queued edit in place");
    draw("queued");

    // Restore left square, then queue an in-place edit followed by buffer growth that
    // omits the earlier edited vertex range so growth must preserve the deferred write.
    scene.vertices[0].position.y = scene.vertices[1].position.y = -1.f;
    scene.indices[5] = 3;
    pipeline.edit({.vertices = {&bottom, 1}, .indices = {&corner, 1}, .draws = {&left, 1}});
    pipeline.draw(view, light, effects);
    scene.vertices[0].position.y = scene.vertices[1].position.y = 0.f;
    const auto beforeGrow = pipeline.edit({.vertices = {&bottom, 1}, .draws = {&left, 1}});
    require(!beforeGrow.grew && beforeGrow.uploaded == 2 * sizeof(render::Vertex),
            "Expected deferred edit before growth");
    const auto extraFirst = std::uint32_t(scene.vertices.size());
    const auto extraIndexFirst = std::uint32_t(scene.indices.size());
    while (scene.vertices.size() * sizeof(render::Vertex) <= growth.reserved)
        scene.vertices.insert(scene.vertices.end(), square.begin(), square.end());
    scene.indices.insert(scene.indices.end(), {extraFirst, extraFirst + 1, extraFirst + 2, extraFirst,
                                               extraFirst + 2, extraFirst + 3});
    const Range appendedVertices{extraFirst, std::uint32_t(scene.vertices.size() - extraFirst)};
    const Range appendedIndices{extraIndexFirst, 6};
    const auto afterGrow =
        pipeline.edit({.vertices = {&appendedVertices, 1}, .indices = {&appendedIndices, 1}});
    require(afterGrow.grew && afterGrow.reserved > growth.reserved, "Expected growth after deferred edit");
    draw("deferred-grow");

#ifdef RAYSYNAPSE_VULKAN
    // Validate bounds on changed and appended index rows without rescanning unchanged indices.
    const auto savedIndex = scene.indices[5];
    scene.indices[5] = std::uint32_t(scene.vertices.size());
    reject({.indices = {&corner, 1}}, "Accepted an out-of-range edited index");
    scene.indices[5] = savedIndex;
    scene.indices.push_back(std::uint32_t(scene.vertices.size()));
    reject({}, "Accepted an out-of-range appended index");
    scene.indices.pop_back();
    scene.materials.push_back({.name = "extra-levels-only", .albedo = 0, .unlit = true});
    reject(levels, "Accepted material growth in an image-only edit");
    scene.materials.pop_back();
#endif
    draw("after-reject");

    std::printf("Partial updates: %llu vertex bytes, %llu index bytes, %u kept-image read\n",
                static_cast<unsigned long long>(vertices.uploaded),
                static_cast<unsigned long long>(indices.uploaded), kept->reads);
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
        throw std::runtime_error("Cannot open temporary capture " + path.string());
    std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>(in), {});
    require(!bytes.empty(), "Temporary capture is empty");
    return bytes;
}

// Active offscreen + main view pair over consecutive frames with no intermediate
// wait or readback, interleaved with deferred FIFO CPU edits, texture/material
// changes, buffer growth and reset. Compare bit-exact against a serialized run.
void overlapPair(const gpu::Config& config, const fs::path& output) {
    const TempCapture temp{output / ".overlap-streaming-tmp.png"};
    const auto run = [&](bool serialize) {
        auto scene = gpu::test::receiverAndBlocker();
        const auto kept = std::make_shared<Green>();
        scene.textures = {{"changing", 1, 1, 1, render::Format::srgb8, {255, 0, 0, 255}},
                          {"kept", 1, 1, 1, render::Format::srgb8, {}, {}, kept}};
        scene.materials = {{.name = "left", .albedo = 0, .unlit = true},
                           {.name = "right", .albedo = 1, .unlit = true}};
        const auto square = scene.vertices;
        scene.vertices.insert(scene.vertices.end(), square.begin(), square.end());
        scene.indices.insert(scene.indices.end(), {4, 5, 6, 4, 6, 7});
        scene.draws[1].firstIndex = 6;
        for (unsigned i = 0; i < 2; ++i) {
            auto& transform = scene.nodes[i].local;
            transform = glm::mat4(1);
            transform[0][0] = transform[1][1] = .5625f;
            transform[3].x = i ? 1.125f : -1.125f;
        }
        scene.updateWorld();
        gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true});
        const gpu::Lighting light{.clear = {0, 0, 0, 1}};
        const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
        const gpu::RenderTarget feed{96, 64};
        auto view = gpu::test::camera(config);
        view.sampling = render::Sampling::temporal;
        auto monitor = view;
        monitor.width = feed.width;
        monitor.height = feed.height;
        pipeline.setTargets({&feed, 1});
        gpu::Hud hud;
        hud.target(0, {8, 8, feed.width, feed.height});
        hud.rect({8, 80, 32, 16}, {.2f, .4f, .6f, 1});
        pipeline.setHud(hud);

        const auto step = [&](unsigned tick, unsigned expectedAge, unsigned expectedDraws, bool waitEach) {
            scene.nodes[0].local[3].y = .04f * float(tick);
            scene.nodes[1].local[3].y = -.03f * float(tick);
            scene.updateWorld();
            monitor.camera.eye.x = -.02f * float(tick);
            view.camera.eye.x = .02f * float(tick);
            monitor.time = view.time = float(tick) / 60.f;
            gpu::FrameStats::Totals targetStats{}, mainStats{};
            pipeline.renderTo(0, monitor, light, effects, render::ScenePolicy{}, &targetStats);
            const auto tState = pipeline.temporalState();
            require(targetStats.views == 1 && targetStats.opaque.calls == expectedDraws &&
                        tState.width == monitor.width && tState.height == monitor.height &&
                        tState.historyFrames == expectedAge &&
                        tState.technique == gpu::TemporalTechnique::stock,
                    "Unexpected overlapped target stats or temporal state");
            if (waitEach)
                pipeline.capture(temp.path);
            pipeline.draw(view, light, effects, render::ScenePolicy{}, nullptr, &mainStats);
            const auto mState = pipeline.temporalState();
            require(mainStats.views == 1 && mainStats.opaque.calls == expectedDraws &&
                        mState.width == view.width && mState.height == view.height &&
                        mState.historyFrames == expectedAge &&
                        mState.technique == gpu::TemporalTechnique::stock,
                    "Unexpected overlapped main stats or temporal state");
            if (waitEach)
                pipeline.capture(temp.path);
            require(kept->reads == 1, "Overlapped run re-uploaded the unedited green texture");
        };

        // Warmup so Pipeline::capture is valid before serialized renderTo calls,
        // then reset so both paths start the measured burst from identical state.
        step(0, 0, 2, false);
        const auto startPng = captureBytes(pipeline, temp.path);
        pipeline.reset();

        // Consecutive wait-free frames interleaved with deferred FIFO CPU edits.
        step(0, 0, 2, serialize);
        step(1, 1, 2, serialize);
        const Range left{0, 1}, bottom{0, 2}, corner{5, 1};
        scene.vertices[0].position.y = scene.vertices[1].position.y = .5f;
        scene.indices[5] = 0;
        const auto editA =
            pipeline.edit({.vertices = {&bottom, 1}, .indices = {&corner, 1}, .draws = {&left, 1}});
        require(!editA.grew && editA.uploaded == 2 * sizeof(render::Vertex) + sizeof(std::uint32_t),
                "Expected in-place deferred edit during overlapped pair");
        step(2, 2, 2, serialize);
        scene.vertices[0].position.y = scene.vertices[1].position.y = 0.f;
        const auto editB = pipeline.edit({.vertices = {&bottom, 1}, .draws = {&left, 1}});
        require(!editB.grew && editB.uploaded == 2 * sizeof(render::Vertex),
                "Expected second FIFO in-place edit during overlapped pair");
        step(3, 3, 2, serialize);

        // Interleave texture replacement, material rebind and buffer growth.
        const std::uint32_t changing = 0;
        scene.textures[0].bytes = {0, 0, 188, 255};
        const auto replaced = pipeline.edit({.textures = {&changing, 1}});
        require(replaced.uploaded >= 4, "Missing texture replacement during overlapped pair");
        scene.materials[0].albedo = 1;
        require(!pipeline.edit({}).uploaded, "Unexpected upload on overlapped material rebind");
        step(4, 4, 2, serialize);

        scene.materials[0].albedo = 0;
        scene.vertices.insert(scene.vertices.end(), square.begin(), square.end());
        scene.indices.insert(scene.indices.end(), {8, 9, 10, 8, 10, 11});
        const auto image = std::uint32_t(scene.textures.size());
        scene.textures.push_back({"new", 1, 1, 1, render::Format::srgb8, {255, 255, 0, 255}});
        scene.materials.push_back({.name = "centre", .albedo = int(image), .unlit = true});
        scene.nodes.push_back({"centre"});
        scene.nodes[2].local[0][0] = scene.nodes[2].local[1][1] = .3125f;
        scene.draws.push_back({2, 2, 12, 6, {-1, -1, 0}, {1, 1, 0}});
        scene.updateWorld();
        const Range moreVertices{8, 4}, moreIndices{12, 6};
        const auto grown = pipeline.edit(
            {.vertices = {&moreVertices, 1}, .indices = {&moreIndices, 1}, .textures = {&image, 1}});
        require(grown.grew && grown.reserved > editA.reserved,
                "Expected buffer growth during overlapped pair");
        step(5, 5, 3, serialize);

        // Mid-run reset with no prior wait, followed by consecutive overlapped frames.
        pipeline.reset();
        step(6, 0, 3, serialize);
        step(7, 1, 3, serialize);
        step(8, 2, 3, serialize);

        return std::pair{startPng, captureBytes(pipeline, temp.path)};
    };

    const auto [overlappedStart, overlappedFinal] = run(false);
    const auto [serializedStart, serializedFinal] = run(true);
    require(overlappedStart == serializedStart, "Overlap warmup capture diverged from serialized baseline");
    require(overlappedFinal != overlappedStart, "Overlapped multi-frame output stayed on the initial frame");
    require(overlappedFinal == serializedFinal,
            "Overlapped offscreen+main multi-frame output diverged from serialized path");
    std::puts("Overlapped offscreen+main pair matched serialized output across edits, growth and reset");
}
// A game may start with nothing to draw. Its first mesh, added as an edit, looks like the scene loaded whole.
void emptyStart(const gpu::Config& config, const fs::path& output) {
    const TempCapture temp{output / ".empty-start-tmp.png"};
    const auto picture = [&](gpu::Pipeline& pipeline) {
        pipeline.draw(gpu::test::camera(config), {.clear = {.1f, .2f, .3f, 1}}, {.indirect = 0, .reflections = 0, .shadows = false});
        return captureBytes(pipeline, temp.path);
    };
    const gpu::Quality quality{.shadowResolution = 128, .photometric = true};
    const auto square = gpu::test::receiverAndBlocker();
    std::vector<std::uint8_t> nothing, added;
    {
        render::Scene scene;
        gpu::Pipeline pipeline(scene, config, quality);
        nothing = picture(pipeline);
        // Binding has appended its own maps to the scene by now, so only the rest comes from the other one.
        scene.vertices = square.vertices;
        scene.indices = square.indices;
        scene.materials = square.materials;
        scene.nodes = square.nodes;
        scene.draws = square.draws;
        const Range vertices{0, std::uint32_t(scene.vertices.size())}, indices{0, std::uint32_t(scene.indices.size())};
        require(pipeline.edit({.vertices = {&vertices, 1}, .indices = {&indices, 1}}).grew, "The first mesh found room in an empty scene");
        added = picture(pipeline);
    }
    auto scene = square;
    gpu::Pipeline pipeline(scene, config, quality);
    require(added == picture(pipeline), "The first mesh of an empty scene differs from the scene loaded whole");
    require(added != nothing, "The first mesh of an empty scene does not show");
    std::puts("An empty scene starts, and its first mesh looks like the scene loaded whole");
}
// Render targets that come after an edit show the same images as those that were there during it.
void newTargets(const gpu::Config& config, const fs::path& output) {
    const TempCapture temp{output / ".new-targets-tmp.png"};
    auto scene = gpu::test::receiverAndBlocker();
    scene.textures = {{"changing", 1, 1, 1, render::Format::srgb8, {255, 0, 0, 255}},
                      {"kept", 1, 1, 1, render::Format::srgb8, {0, 255, 0, 255}}};
    scene.materials = {{.name = "left", .albedo = 0, .unlit = true}, {.name = "right", .albedo = 1, .unlit = true}};
    for (unsigned i = 0; i < 2; ++i) {
        auto& transform = scene.nodes[i].local;
        transform = glm::mat4(1);
        transform[0][0] = transform[1][1] = .5625f;
        transform[3].x = i ? 1.125f : -1.125f;
    }
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true});
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const gpu::RenderTarget feed{96, 64};
    const std::array both{feed, gpu::RenderTarget{64, 64}};
    const auto view = gpu::test::camera(config);
    auto monitor = view;
    monitor.width = feed.width;
    monitor.height = feed.height;
    pipeline.setTargets({&feed, 1});
    gpu::Hud hud;
    hud.target(0, {8, 8, 96, 64});
    pipeline.setHud(hud);
    const auto picture = [&] {
        pipeline.renderTo(0, monitor, light, effects);
        pipeline.draw(view, light, effects);
        return captureBytes(pipeline, temp.path);
    };
    std::vector<std::uint8_t> last;
    const auto compare = [&](const char* unchanged, const char* different) {
        auto now = picture();
        require(now != last, unchanged);
        pipeline.setTargets(both); // Made while the old set is alive, so it cannot get the memory of its tables.
        require(picture() == now, different);
        pipeline.setTargets({&feed, 1});
        require(picture() == now, different);
        last = std::move(now);
    };
    compare("The first picture is empty", "New render targets differ without an edit");

    const std::uint32_t changing = 0;
    scene.textures[0].bytes = {0, 0, 188, 255};
    pipeline.edit({.textures = {&changing, 1}});
    compare("A replaced image does not show", "New render targets show an image that an edit replaced");

    scene.materials[0].albedo = 1;
    pipeline.edit({});
    compare("Another map does not show", "New render targets show the map that a material had before");

    const auto added = std::uint32_t(scene.textures.size());
    scene.textures.push_back({"new", 1, 1, 1, render::Format::srgb8, {255, 255, 0, 255}});
    scene.materials.push_back({.name = "new", .albedo = int(added), .unlit = true});
    scene.draws[1].material = std::uint32_t(scene.materials.size() - 1);
    const Range right{1, 1};
    pipeline.edit({.textures = {&added, 1}, .draws = {&right, 1}});
    compare("A new material does not show", "New render targets miss a material that an edit added");
    std::puts("Render targets made after an edit matched those made before it");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = raysynapse::gpu::test::captureConfig(argc, argv);
    check(config, argv[2]);
    overlapPair(config, argv[2]);
    emptyStart(config, argv[2]);
    newTargets(config, argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Scene streaming: %s\n", e.what());
    return 1;
}
