// SPDX-License-Identifier: MIT
// Exercise public Pipeline state changes on a private offscreen device.
#include "test-scene.hpp"
#include "../../../render/terrain-layers.hpp"
#include "../../../render/terrain.hpp"
#include <cmath>
#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace {
namespace render = engine::render;
namespace gpu = engine::gpu;
namespace fs = std::filesystem;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class Error, class F> void reject(F&& attempt, const char* message) {
    try {
        attempt();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error(message);
}

render::Scene triangle() {
    render::Scene scene;
    scene.vertices = {
        {{-1.42f, -.75f, 0}, {0, 0, 1}, {0, 1}, {1, 0, 0, 1}, glm::vec4(1)},
        {{-.08f, -.75f, 0}, {0, 0, 1}, {1, 1}, {1, 0, 0, 1}, glm::vec4(1)},
        {{-.75f, .85f, 0}, {0, 0, 1}, {.5f, 0}, {1, 0, 0, 1}, glm::vec4(1)},
    };
    scene.indices = {0, 1, 2};
    scene.textures = {{"white", 1, 1, 1, render::Format::srgb8, {255, 255, 255, 255}}};
    scene.materials = {{.name = "paper", .albedo = 0, .unlit = true}};
    scene.nodes = {{"triangle"}};
    scene.draws = {{0, 0, 0, 3, {-1.42f, -.75f, 0}, {-.08f, .85f, 0}}};
    scene.updateWorld();
    return scene;
}

render::ViewInput view(unsigned width = 288, unsigned height = 192) {
    return {
        .camera = {{0, 0, 3}, {0, 0, -1}, 2 * std::atan(.5f), float(width) / float(height), .1f, 10},
        .width = width,
        .height = height,
    };
}
const gpu::Lighting light{.clear = {0, 0, 0, 1}};
const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};

void draw(gpu::Pipeline& pipeline, const fs::path& output, const char* name) {
    pipeline.draw(view(), light, effects);
    pipeline.capture(output / (std::string("state-") + name + ".png"));
}

std::uint64_t measured(const gpu::Pipeline& pipeline) {
    const auto report = pipeline.memory();
    require(report.tracked && report.bytes && report.peak >= report.bytes, "Invalid graphics memory totals");
    std::uint64_t sum = 0;
    bool image = false, buffer = false;
    for (const auto& use : report.uses) {
        require(!use.name.empty() && use.count && use.peak >= use.bytes, "Invalid graphics memory entry");
        sum += use.bytes;
        image |= use.kind == render::MemoryKind::texture && use.bytes;
        buffer |= use.kind == render::MemoryKind::buffer && use.bytes;
    }
    require(image && buffer && sum == report.bytes,
            "Missing textures, buffers or bytes in graphics memory report");
    std::printf("Tracked %llu bytes, peak %llu\n", static_cast<unsigned long long>(sum),
                static_cast<unsigned long long>(report.peak));
    return sum;
}

void moveRight(render::Scene& scene) {
    for (auto& vertex : scene.vertices)
        vertex.position.x += 1.5f;
    scene.draws[0].minimum.x += 1.5f;
    scene.draws[0].maximum.x += 1.5f;
}

// The calls that change what a pipeline draws. This one was not made for most of them, and says so while it can draw.
// Once its device is lost, that comes first.
void change(gpu::Pipeline& pipeline, bool lost) {
    const std::array<float, 81> metres{};
    const std::array<std::uint8_t, 4 * 81> weights{};
    const render::Terrain ground({.columns = 9, .rows = 9, .metres = metres, .weights = weights}, {.chunk = 8, .chunks = 1});
    const std::array<std::uint8_t, 4> texel{};
    const std::pair<const char*, std::function<void()>> calls[]{
        {"setOutput", [&] { pipeline.setOutput({}); }},
        {"setTargets", [&] { pipeline.setTargets({}); }},
        {"setMaterialMaps", [&] { pipeline.setMaterialMaps({}); }},
        {"setTerrainLayers", [&] { (void)pipeline.setTerrainLayers(0, {}, ground); }},
        {"paintTerrainLayers", [&] { (void)pipeline.paintTerrainLayers(0, ground, 0, 0, 1, 1); }},
        {"paint", [&] { (void)pipeline.paint(0, {0, 0, 1, 1}, texel); }},
    };
    for (const auto& [name, call] : calls) {
        std::string reason;
        try {
            call();
        } catch (const gpu::DeviceLost& exception) {
            reason = exception.report().reason;
        } catch (const std::invalid_argument&) {
        }
        if (lost != !reason.empty() || (lost && reason != pipeline.lost()->reason))
            throw std::runtime_error(std::string(name) + (lost ? " did not report the lost device" : " reported a loss on a working device"));
    }
}

void editAndLose(render::Scene& scene, const gpu::Config& config, const fs::path& output) {
    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true});
    std::printf("State on %s\n", pipeline.adapter().c_str());
    if (const auto room = pipeline.localMemoryHeadroom())
        std::printf("Local heap headroom %llu bytes\n", static_cast<unsigned long long>(*room));
    else
        std::puts("No local heap budget reported");
    draw(pipeline, output, "initial");
    const render::SceneEdit::Range invalid{1, 1};
    reject<std::invalid_argument>(
        [&] {
            (void)pipeline.edit({.draws = {&invalid, 1}});
        },
        "Accepted a missing draw");
    // Rewrite the vertices, leaving the node transform unchanged.
    moveRight(scene);
    const render::SceneEdit::Range vertices{0, 3}, draws{0, 1};
    const auto storage = pipeline.edit({.vertices = {&vertices, 1}, .draws = {&draws, 1}});
    require(storage.uploaded && storage.reserved, "Scene edit reported no geometry upload");
    draw(pipeline, output, "edited");
    const auto before = measured(pipeline);

    // Under the pixel limit, but two single-sample HDR views and their
    // histories exceed the shared 768 MiB attachment budget.
    const std::array<gpu::RenderTarget, 2> oversized{{{3328, 3328}, {3328, 3328}}};
    reject<std::length_error>([&] { pipeline.setTargets(oversized); }, "Accepted excess HDR storage");
    require(measured(pipeline) == before, "Refused targets changed live storage");
    const gpu::RenderTarget feed{144, 96};
    pipeline.setTargets({&feed, 1});
    require(pipeline.targetStorage(0) && !pipeline.targetStorage(1) && measured(pipeline) > before,
            "Offscreen target did not allocate tracked images");
    gpu::Hud hud;
    hud.target(0, {8, 8, 144, 96});
    hud.rect({8, 128, 64, 32}, {.2f, .4f, .6f, 1});
    pipeline.setHud(hud);
    reject<std::logic_error>([&] { pipeline.draw(view(), light, effects); },
                             "Displayed a feed before its first draw");
    pipeline.renderTo(0, view(feed.width, feed.height), light, effects);
    reject<std::invalid_argument>([&] { pipeline.draw(view(287, 192), light, effects); },
                                  "Accepted the wrong window size");
    pipeline.capture(output / "state-rejected.png");
    draw(pipeline, output, "hud");
    draw(pipeline, output, "retained");
    pipeline.setHud({});
    pipeline.setTargets({});
    require(!pipeline.targetStorage(0), "Forgotten target still charged");
    draw(pipeline, output, "restored");

    change(pipeline, false);
    draw(pipeline, output, "unchanged");
    require(!pipeline.lost(), "Device lost before simulation");
    pipeline.loseDevice();
    std::this_thread::sleep_for(std::chrono::milliseconds(50)); // A browser reports the loss in a later task.
    for (unsigned i = 0; i != 2; ++i) {
        try {
            pipeline.draw(view(), light, effects);
            throw std::runtime_error("Draw succeeded on a lost device");
        } catch (const gpu::DeviceLost& exception) {
            const auto report = pipeline.lost();
            require(report && !report->reason.empty() && report->adapter == pipeline.adapter() &&
                        report->reason == exception.report().reason,
                    "Device loss missing from diagnostics");
            if (!i)
                std::printf("Forced loss %s\n", report->reason.c_str());
        }
    }
    change(pipeline, true);
}

void recreate(render::Scene& scene, const gpu::Config& config, const fs::path& output) {
    const gpu::RasterProfile single{1, 128}, multi{4, 256};
    gpu::Pipeline pipeline(
        scene, config,
        {.shadowResolution = single.shadowResolution, .photometric = true, .alternateRaster = multi});
    require(!pipeline.lost() && pipeline.rasterProfile() == single,
            "Recreation did not restore the primary profile");
    draw(pipeline, output, "recreated");
    require(!pipeline.selectRaster({4, 512}) && pipeline.rasterProfile() == single,
            "Selected an unprepared profile");
    require(pipeline.selectRaster(multi) && pipeline.rasterProfile() == multi, "Could not switch to 4x");
    draw(pipeline, output, "msaa");
    require(pipeline.selectRaster(single) && pipeline.rasterProfile() == single,
            "Could not switch back to 1x");
    draw(pipeline, output, "single");
}

// A profile with another sun map, chosen in play while reflections draw and a card moves in front of a wall. From then on the
// camera has to read the map that the sun draws. Pipelines that had the same profile all along draw the same pictures.
void changedMap(const gpu::Config& config, const fs::path& output) {
    const gpu::RasterProfile small{1, 512}, large{1, 2048};
    const auto place = [](float x, float y, glm::vec3 at) {
        return glm::mat4(glm::vec4(x, 0, 0, 0), glm::vec4(0, y, 0, 0), glm::vec4(0, 0, 1, 0), glm::vec4(at, 1));
    };
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials.push_back({.name = "mirror", .roughness = .08f, .metallic = 1}); // Without one nothing reflects.
    scene.nodes.push_back({"mirror", -1, place(.2f, .2f, {-1.4f, -.8f, .3f})});
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    auto& card = scene.nodes[1].local = place(.24f, .36f, {0, 0, .65f});
    const gpu::Lighting sun{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(.1f), .direction = {1, 0, 1}, .radiance = glm::vec3(4)};
    const gpu::Effects shown{.extent = 3, .indirect = 0, .reflections = 1};
    const auto run = [&](gpu::RasterProfile first, std::optional<gpu::RasterProfile> second, const std::string& after) {
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = first.shadowResolution, .photometric = true, .alternateRaster = second, .screenReflections = true});
        // The shadow of the card falls 0.65 m to its left. See state() in tests/vulkan-images.mjs.
        for (const auto& [name, x, wanted] : {std::tuple{"", -.5f, small}, {"large", .3f, large}, {"small", 1.f, small}}) {
            if (!second)
                pipeline.reset(); // As a change of the profile does.
            else
                require(pipeline.selectRaster(wanted) && pipeline.rasterProfile() == wanted, "Could not switch the sun map");
            for (unsigned i = 0; i < 3; ++i) {
                card[3].x = x + .1f * float(i);
                scene.updateWorld();
                pipeline.draw(view(), sun, shown);
            }
            require(pipeline.reflectionState().technique == gpu::ReflectionTechnique::screen, "Nothing reflects beside the sun map");
            if (*name && (second || wanted == first))
                pipeline.capture(output / (std::string("state-shadow-") + name + after + ".png"));
        }
    };
    run(small, large, "");
    run(large, {}, "-always");
    run(small, {}, "-always");
}

#ifdef ENGINE_MATERIAL_MAPS
void versions(render::Scene& scene, const gpu::Config& config, const fs::path& output) {
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128, .photometric = true, .materialMaps = true});
    gpu::MaterialMapVersion version;
    {
        const render::Texture green{"green", 1, 1, 1, render::Format::srgb8, {0, 255, 0, 255}};
        const gpu::MaterialMap map{0, gpu::Channel::albedo, &green};
        version = pipeline.cacheMaterialMaps({&map, 1});
    }
    draw(pipeline, output, "green");
    require(pipeline.selectMaterialMaps(version, false), "Could not switch to initial bindings");
    draw(pipeline, output, "disabled");
    require(pipeline.selectMaterialMaps(version, true), "Could not switch to cached maps");
    draw(pipeline, output, "enabled");
    pipeline.setMaterialMaps({});
    require(!pipeline.selectMaterialMaps(version, true), "Reactivated stale material bindings");
    draw(pipeline, output, "reset");
    // The table of options refuses, on every graphics API and also for a scene that starts with nothing to draw.
    const auto fixed = [](gpu::Pipeline& of) {
        require(!of.editable(), "Offered to edit a scene with live maps");
        try {
            (void)of.edit({});
        } catch (const std::invalid_argument& refusal) {
            require(std::string_view(refusal.what()).starts_with("Pipeline::edit cannot be combined with Quality::materialMaps"), refusal.what());
            return;
        }
        throw std::runtime_error("Edited a scene with live maps");
    };
    fixed(pipeline);
    render::Scene nothing;
    gpu::Pipeline empty(nothing, config, {.shadowResolution = 128, .photometric = true, .materialMaps = true});
    fixed(empty);
}
#endif

struct TempCapture {
    fs::path path;
    ~TempCapture() {
        std::error_code ec;
        fs::remove(path, ec);
    }
};

std::vector<char> captureBytes(const gpu::Pipeline& pipeline, const fs::path& path) {
    pipeline.capture(path);
    std::ifstream in(path, std::ios::binary);
    require(bool(in), "Cannot read temporary capture");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

render::GlyphQuad paintGlyph(render::GlyphSheet& sheet, unsigned x, unsigned y, unsigned w, unsigned h,
                             float dstX, float dstY) {
    for (unsigned row = 0; row < h; ++row)
        for (unsigned col = 0; col < w; ++col)
            sheet.coverage[std::size_t(y + row) * sheet.size + (x + col)] = 255;
    sheet.writes.push_back({x, y, w, h});
    const float inv = 1.f / float(sheet.size);
    return {{dstX, dstY, float(w), float(h)}, {float(x) * inv, float(y) * inv, float(w) * inv, float(h) * inv}};
}

void inlineGlyphUploads(render::Scene& scene, const gpu::Config& config, const fs::path& output) {
    const TempCapture scratch{output / ".state-glyphs-tmp.png"};
    auto sheet = std::make_shared<render::GlyphSheet>();
    sheet->size = render::GlyphSheet::minSize;
    sheet->coverage.assign(std::size_t(sheet->size) * sheet->size, 0);

    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true});
    pipeline.draw(view(), light, effects);
    const auto base = captureBytes(pipeline, scratch.path);

    // Initial glyph upload followed by incremental row addition.
    std::vector<render::GlyphQuad> quads;
    quads.push_back(paintGlyph(*sheet, 8, 8, 16, 16, 12, 12));
    gpu::Hud hud;
    hud.glyphs(sheet, quads, {0, 0}, {1, 0, 0, 1});
    pipeline.setHud(hud);
    pipeline.draw(view(), light, effects);
    const auto one = captureBytes(pipeline, scratch.path);
    require(one != base, "Initial HUD glyph upload produced no visible pixels");

    quads.push_back(paintGlyph(*sheet, 8, 64, 16, 16, 40, 12));
    hud.clear();
    hud.glyphs(sheet, quads, {0, 0}, {1, 0, 0, 1});
    pipeline.setHud(hud);
    pipeline.draw(view(), light, effects);
    const auto two = captureBytes(pipeline, scratch.path);
    require(two != one, "Incremental HUD glyph upload did not update coverage");

    // Append another row, fail a draw, then retry and verify byte-exact match against a fresh pipeline.
    quads.push_back(paintGlyph(*sheet, 8, 128, 16, 16, 68, 12));
    hud.clear();
    hud.glyphs(sheet, quads, {0, 0}, {1, 0, 0, 1});
    pipeline.setHud(hud);
    reject<std::invalid_argument>([&] { pipeline.draw(view(config.width - 1, config.height), light, effects); },
                                  "Accepted wrong viewport during dirty glyph upload");
    pipeline.draw(view(), light, effects);
    const auto three = captureBytes(pipeline, scratch.path);
    require(three != two, "Retried HUD glyph upload dropped pending rows");
    {
        gpu::Pipeline fresh(scene, config, {.shadowResolution = 128, .photometric = true});
        fresh.setHud(hud);
        fresh.draw(view(), light, effects);
        require(three == captureBytes(fresh, scratch.path),
                "Incremental HUD glyph uploads diverged from full sheet upload");
    }

    // Sheet growth, HUD-only present(), window resize and incremental upload on present().
    auto bigger = std::make_shared<render::GlyphSheet>();
    bigger->size = 512;
    bigger->coverage.assign(std::size_t(bigger->size) * bigger->size, 0);
    std::vector<render::GlyphQuad> bigQuads;
    bigQuads.push_back(paintGlyph(*bigger, 16, 16, 20, 20, 16, 48));
    hud.clear();
    hud.glyphs(bigger, bigQuads, {0, 0}, {0, 1, 0, 1});
    pipeline.present(hud, {0, 0, 0, 1});
    const auto firstPresent = captureBytes(pipeline, scratch.path);

    bigQuads.push_back(paintGlyph(*bigger, 16, 280, 20, 20, 56, 48));
    hud.clear();
    hud.glyphs(bigger, bigQuads, {0, 0}, {0, 1, 0, 1});
    pipeline.resize(320, 192);
    pipeline.present(hud, {0, 0, 0, 1});
    const auto resizedPresent = captureBytes(pipeline, scratch.path);
    require(resizedPresent != firstPresent, "Resized incremental HUD present did not update output");
    {
        auto resizedConfig = config;
        resizedConfig.width = 320;
        resizedConfig.height = 192;
        gpu::Pipeline fresh(scene, resizedConfig, {.shadowResolution = 128, .photometric = true});
        fresh.present(hud, {0, 0, 0, 1});
        require(resizedPresent == captureBytes(fresh, scratch.path),
                "Resized incremental HUD present diverged from fresh present");
    }
    std::puts("Inline HUD glyph uploads matched full uploads across draw, retry, present and resize");
}

// Textures that an edit adds once the HUD has drawn show as in a pipeline that had them from the start.
void spriteOfAnEdit(render::Scene scene, const gpu::Config& config, const fs::path& output) {
    const TempCapture scratch{output / ".state-sprite-tmp.png"};
    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true});
    const auto show = [&](gpu::Pipeline& shown, unsigned texture) {
        gpu::Hud hud;
        hud.sprite(texture, {12, 12, 64, 64});
        shown.setHud(hud);
        shown.draw(view(), light, effects);
        return captureBytes(shown, scratch.path);
    };
    const auto first = show(pipeline, 0);

    // Two pictures of four colours. The second one is the first one turned by half.
    const std::array<std::array<std::uint8_t, 4>, 4> colours{{{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 0, 255}}};
    std::array<std::uint32_t, 2> added{};
    for (unsigned turned = 0; turned != 2; ++turned) {
        render::Texture picture{turned ? "turned" : "upright", 4, 4, 1, render::Format::srgb8, {}};
        for (unsigned i = 0; i != 16; ++i) {
            const auto quarter = i / 8 * 2 + i % 4 / 2;
            const auto& colour = colours[turned ? 3 - quarter : quarter];
            picture.bytes.insert(picture.bytes.end(), colour.begin(), colour.end());
        }
        added[turned] = std::uint32_t(scene.textures.size());
        scene.textures.push_back(std::move(picture));
    }
    (void)pipeline.edit({.textures = added});
    const auto upright = show(pipeline, added[0]), turned = show(pipeline, added[1]);
    pipeline.capture(output / "state-sprite.png");
    require(upright != first && turned != first && turned != upright, "A sprite of an added texture shows another one");
    gpu::Pipeline fresh(scene, config, {.shadowResolution = 128, .photometric = true});
    require(upright == show(fresh, added[0]) && turned == show(fresh, added[1]),
            "A sprite of an added texture differs from one that was there from the start");
    require(first == show(pipeline, 0), "An edit changed the sprite of an older texture");
    std::puts("Sprites of textures that an edit added matched a new pipeline");
}
} // namespace

int main(int argc, char** argv) try {
    auto config = engine::gpu::test::captureConfig(argc, argv);
    config.width = 288;
    config.height = 192;
    config.trackMemory = true;
    auto scene = triangle();
#ifdef __EMSCRIPTEN__
    // Only a new Wasm module goes on after a loss (../webgpu/README.md), so the loss comes last. The other
    // tests start from the scene that it leaves.
    auto edited = scene;
    moveRight(edited);
#else
    editAndLose(scene, config, argv[2]);
    auto& edited = scene;
#endif
    recreate(edited, config, argv[2]);
    changedMap(config, argv[2]);
#ifdef ENGINE_MATERIAL_MAPS
    versions(edited, config, argv[2]);
#endif
    inlineGlyphUploads(edited, config, argv[2]);
    spriteOfAnEdit(edited, config, argv[2]);
#ifdef __EMSCRIPTEN__
    editAndLose(scene, config, argv[2]);
#endif
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Pipeline state test failed. %s\n", error.what());
    return 1;
}
