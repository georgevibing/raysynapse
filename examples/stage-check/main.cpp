// SPDX-License-Identifier: MIT
// GPU check for scene edits and the stage. Models never seen before arrive, move, leave and
// are unloaded over ten steps, each growing the scene well past what the device first held.
// check.mjs then compares the frames: a scene that grew step by step must look exactly like
// the same scene built at once on a new device, through the window path, a render target
// and the second raster profile, with the sun map and with shadow pages. Everything runs
// twice: with animated copies posed on the CPU, and with their skeletons posed on the GPU.
// With --play the same steps run in a window, one every 45 frames, and the longest frame
// after each step is printed beside the usual one.
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/append.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/stage/stage.hpp>

#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#else
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#ifdef STAGE_CHECK_GAME
#include "crossing.hpp"
#endif

namespace {
using namespace raysynapse;
namespace fs = std::filesystem;
constexpr unsigned width = 960, height = 540;
constexpr int steps = 10;
// In draw order. Names become file names.
constexpr std::array phases{"empty",      "step0",     "step1",   "step2", "step3", "step4",
                            "step5",      "step6",     "step7",   "step8", "step9", "grown-feed",
                            "grown",      "grown-alt", "cleared", "again", "fresh", "fresh-feed",
                            "fresh-alt",  "history-edit", "history-plain", "some-hidden", "shown-again",
                            "shown-settled", "shape-starts", "shape-moves", "shape-plain", "shape-stops",
                            "shape-returns", "plain-grown", "plain-fresh"};
enum Phase { empty, firstStep, grownFeed = firstStep + steps, grown, grownAlt, cleared, again, fresh, freshFeed,
             freshAlt, historyEdit, historyPlain, someHidden, shownAgain, shownSettled, shapeStarts,
             shapeMoves, shapePlain, shapeStops, shapeReturns, plainGrown, plainFresh };
constexpr gpu::RasterProfile alternate{1, 512};

std::vector<std::byte> read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("Cannot read " + path.string());
    const std::vector<char> raw(std::istreambuf_iterator<char>(in), {});
    const auto bytes = std::as_bytes(std::span(raw));
    return {bytes.begin(), bytes.end()};
}

// A different mesh for every kind, larger as kinds go up. Every third one is painted.
render::Scene shape(int kind) {
    render::MeshBuilder b;
    const float hue = float(kind) * 2.4f;
    render::Material paint{.name = "Paint",
                           .base = {.5f + .4f * std::sin(hue), .5f + .4f * std::sin(hue + 2), .5f + .4f * std::sin(hue + 4), 1},
                           .roughness = .3f + .05f * float(kind % 10)};
    render::MeshBuilder::Maps maps;
    if (kind % 3 == 0) {
        const unsigned side = 32u << (kind / 3 % 6);
        render::Texture checker{"Checker", side, side, 1, render::Format::srgb8, {}};
        checker.bytes.resize(std::size_t(side) * side * 4);
        for (unsigned y = 0; y < side; ++y)
            for (unsigned x = 0; x < side; ++x) {
                const bool on = ((x * 8 / side) + (y * 8 / side)) % 2 != 0;
                auto* p = &checker.bytes[(std::size_t(y) * side + x) * 4];
                p[0] = on ? 255 : 60, p[1] = on ? 240 : 60, p[2] = on ? 200 : 90, p[3] = 255;
            }
        maps.albedo = b.texture(std::move(checker));
    }
    const auto material = b.material(paint, maps);
    const unsigned detail = 8u << std::min(kind / 4, 5);
    const auto lift = glm::translate(glm::mat4(1), glm::vec3(0, .5f, 0));
    switch (kind % 3) {
    case 0:
        (void)b.mesh(b.geometry(render::sphere(.45f, detail * 2, detail)), material, lift);
        break;
    case 1:
        (void)b.mesh(b.geometry(render::torus(.33f, .14f, detail * 2, detail)), material, lift);
        break;
    default: {
        // Two parts with their own places in the model.
        (void)b.mesh(b.geometry(render::box(.6f, .6f, .6f, detail / 4, detail / 4, detail / 4)), material,
                     glm::translate(glm::mat4(1), glm::vec3(0, .3f, 0)));
        const auto cap = b.material({.name = "Cap", .base = {.9f, .85f, .2f, 1}, .roughness = .4f});
        (void)b.mesh(b.geometry(render::cone(.3f, .4f, detail)), cap, glm::translate(glm::mat4(1), glm::vec3(0, .8f, 0)));
    }
    }
    return b.finish();
}

// What the stage must hold. Written by the steps and read by a rebuild from nothing.
struct Wanted {
    struct Copy {
        int kind; // -1 is the animated ribbon.
        glm::vec3 at;
        glm::vec3 tint;
        int born;
    };
    std::vector<Copy> copies;
};

struct Check {
    bool pages, skinned; // Shadow pages instead of the sun map. Animated copies posed on the GPU.
    bool fitted;         // With pages, the sun in cascades fitted to the camera.
    fs::path root;
    gpu::Config config;
    std::vector<std::byte> rig;
    std::unique_ptr<stage::Stage> stage;
    std::unique_ptr<gpu::Pipeline> pipeline;
    Wanted wanted;
    struct Live {
        int kind, born;
        stage::Object object;
    };
    std::vector<std::pair<int, stage::Model>> models;
    std::vector<Live> live;
    double worst = 0;
    bool close = false;  // The camera stands before one animated copy.
    float stretched = 0; // The shape key of that copy.

    Check(const fs::path& root, bool pages, bool skinned, bool debug, void* window = nullptr, bool fitted = false)
        : pages(pages), skinned(skinned), fitted(fitted), root(root) {
        config = {.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        config.window = window;
        rig = read(root / "ribbon.rig");
        renew();
    }
    // A new stage and a new device. With `filled` the stage holds the whole record before
    // the device is created, so the device uploads it at once and never grows.
    void renew(bool filled = false) {
        pipeline.reset(); // A canvas has one owner at a time.
        models.clear();
        live.clear();
        stage = std::make_unique<stage::Stage>(stage::Budget{}, skinned ? stage::Skin::gpu : stage::Skin::cpu);
        if (filled)
            match();
        gpu::Quality quality{.photometric = true, .shadowPages = pages ? 24u : 0u};
        if (skinned) {
            // A pipeline that would draw the rest pose must not come to life.
            try {
                gpu::Pipeline wrong(stage->scene(), config, quality);
                throw std::logic_error("A pipeline without the skinning setup accepted a stage posed on the GPU");
            } catch (const std::invalid_argument&) {
            }
        }
        quality.skinning = stage->skinning();
        if (!pages)
            quality.alternateRaster = alternate; // A pipeline has either a second profile or render targets.
        pipeline = std::make_unique<gpu::Pipeline>(stage->scene(), config, quality);
        if (pages) {
            const glm::vec3 from(-6, 9, 7);
            const render::lights::Light spot{.position = from, .range = 30, .intensity = glm::vec3(700),
                                             .direction = glm::normalize(glm::vec3(0, .4f, 0) - from),
                                             .outer = .8f, .inner = .6f};
            pipeline->setLights(std::span(&spot, 1));
            render::shadows::Options options;
            options.lights = {0};
            options.directional = true;
            options.bias = .01f;
            pipeline->setShadowPages(options);
            if (fitted)
                pipeline->setSunCascades(3, 40); // Keeps the spot light's page.
        }
    }
    stage::Model model(int kind) {
        for (const auto& [known, handle] : models)
            if (known == kind)
                return handle;
        models.emplace_back(kind, kind < 0 ? stage->load(rig, "ribbon")
                                           : kind == 1000 ? stage->load(floor(), "floor") : stage->load(made(kind)));
        return models.back().second;
    }
    // Meshes are made before the clock starts, so a step times the stage and not the fixture.
    std::vector<std::pair<int, render::Scene>> ready;
    render::Scene made(int kind) {
        for (auto& [known, scene] : ready)
            if (known == kind && !scene.draws.empty())
                return std::move(scene);
        return shape(kind);
    }
    void prepare() {
        ready.clear();
        for (const auto& copy : wanted.copies)
            if (copy.kind >= 0 && copy.kind < 1000 &&
                std::ranges::none_of(models, [&](const auto& m) { return m.first == copy.kind; }) &&
                std::ranges::none_of(ready, [&](const auto& m) { return m.first == copy.kind; }))
                ready.emplace_back(copy.kind, shape(copy.kind));
    }
    static render::Scene floor() {
        render::MeshBuilder b;
        (void)b.mesh(b.geometry(render::plane(30, 30)), b.material({.name = "Floor", .base = {.5f, .5f, .52f, 1}, .roughness = .9f}),
                     glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0}));
        return b.finish();
    }
    void put(const Wanted::Copy& copy) {
        const auto object = stage->spawn(model(copy.kind), glm::translate(glm::mat4(1), copy.at));
        (void)stage->tint(object, copy.tint);
        live.push_back({copy.kind, copy.born, object});
    }
    // One step of the story: three models never seen before, copies of them, and older
    // things moving out. The record in `wanted` changes with it.
    void step(int s) {
        auto& copies = wanted.copies;
        if (s == 0)
            copies.push_back({1000, {0, 0, 0}, {1, 1, 1}, -10});
        // Copies from two steps back leave, every other one. Models from three steps back are unloaded.
        std::erase_if(copies, [&, n = 0](const Wanted::Copy& c) mutable { return c.born == s - 2 && n++ % 2 == 0; });
        std::erase_if(copies, [&](const Wanted::Copy& c) { return c.kind >= 0 && c.kind < 1000 && c.kind == 3 * (s - 3); });
        for (auto& c : copies)
            if (c.born == s - 1)
                c.at.y += .25f;
        for (int k = 0; k < 3; ++k)
            for (int n = 0; n < 5; ++n)
                copies.push_back({3 * s + k, {float(n * 3 + k) * .8f - 5.5f, 0, float(s) * 1.1f - 6.f},
                                  n == 4 ? glm::vec3(1, .4f, .4f) : glm::vec3(1), s});
        if (s % 3 == 1)
            for (int n = 0; n < 2; ++n)
                copies.push_back({-1, {6.2f + float(n) * 1.2f, .2f, float(s) - 5.f}, {1, 1, 1}, s});
    }
    // Bring the stage to the record with the fewest calls: remove, unload, move, then add.
    void match() {
        auto rest = wanted.copies;
        std::erase_if(live, [&](const Live& item) {
            const auto found = std::ranges::find_if(rest, [&](const Wanted::Copy& c) { return c.kind == item.kind && c.born == item.born; });
            if (found == rest.end()) {
                (void)stage->remove(item.object);
                return true;
            }
            (void)stage->move(item.object, glm::translate(glm::mat4(1), found->at));
            (void)stage->tint(item.object, found->tint);
            rest.erase(found);
            return false;
        });
        std::erase_if(models, [&](const auto& entry) {
            if (std::ranges::any_of(wanted.copies, [&](const Wanted::Copy& c) { return c.kind == entry.first; }))
                return false;
            (void)stage->unload(entry.second);
            return true;
        });
        for (const auto& copy : rest)
            put(copy);
    }
    void clear() {
        for (const auto& entry : models)
            (void)stage->unload(entry.second);
        models.clear();
        live.clear();
    }
    void reveal(bool visible) {
        for (int n = 0; const auto& item : live)
            if (item.kind < 0 && n++ % 2 == 0)
                (void)stage->show(item.object, visible);
    }
    // Every animated copy in one known pose, so two stages with different pasts agree.
    void settle() {
        for (const auto& item : live)
            if (auto* player = stage->player(item.object))
                (void)player->seek(.3);
        stage->update(0);
        stage->update(0);
    }
    // A frame in which only a shape key moves, by so much. No joint knows of it.
    void stretch(float by, bool temporal = true) {
        stretched += by;
        auto& player = *stage->player(live.back().object);
        const std::vector<animation::Transform> joints(player.locals().begin(), player.locals().end());
        if (!player.drive(joints, std::span(&stretched, 1)))
            throw std::logic_error("The fixture has one shape key");
        stage->update(1 / 60.f);
        draw(Route::window, temporal);
    }
    render::ViewInput camera(bool temporal = false) const {
        const auto eye = close ? glm::vec3(1.8f, 1.6f, 1.8f) : glm::vec3(0, 7.5f, 9.5f);
        const auto target = close ? glm::vec3(0, 1.1f, .5f) : glm::vec3(0, .2f, -.5f);
        return {.camera = {eye, glm::normalize(target - eye), .8f, float(width) / height, .1f, 60},
                .width = width, .height = height,
                .sampling = temporal ? render::Sampling::temporal : render::Sampling::single, .jitter = temporal};
    }
    enum class Route { window, feed, alternate };
    void draw(Route route = Route::window, bool temporal = false) {
        if (route == (pages ? Route::alternate : Route::feed))
            route = Route::window;
        const auto start = std::chrono::steady_clock::now();
        const auto storage = stage->sync(*pipeline);
        gpu::Lighting light;
        light.direction = glm::normalize(glm::vec3(.5f, 1, .35f));
        light.radiance = glm::vec3(pages ? .8f : 2.6f);
        light.ambient = glm::vec3(.35f);
        gpu::Effects effects{.extent = 14, .indirect = 0, .reflections = 0, .samples = 1};
        effects.feedback = temporal ? .9f : 0;
        // Stage marks its previous positions. Exercise inference on both CPU and GPU poses.
        if (!pages)
            (void)pipeline->selectRaster(route == Route::alternate ? alternate : gpu::RasterProfile{});
        if (route == Route::feed) {
            const gpu::RenderTarget view{width, height};
            gpu::Hud hud;
            hud.target(0, {0, 0, width, height});
            pipeline->setHud({});
            pipeline->setTargets(std::span(&view, 1));
            pipeline->renderTo(0, camera(), light, effects, stage->policy());
            pipeline->present(hud);
        } else {
            pipeline->setTargets({});
            pipeline->draw(camera(temporal), light, effects, stage->policy());
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        worst = std::max(worst, ms);
        if (storage)
            std::printf("  edit %.2f ms frame, %.2f MiB sent, %.2f MiB held, %.2f MiB retiring, %.2f MiB for skinning%s\n",
                        ms, double(storage->uploaded) / 1048576, double(storage->reserved) / 1048576,
                        double(storage->retiring) / 1048576, double(storage->skinning) / 1048576,
                        storage->grew ? ", storage grew" : "");
    }
    // The same edit without the stage: a scene of the caller, appended to by hand and drawn
    // with the default policy. With `whole` the scene is complete before its device exists.
    render::Scene plain;
    void drawPlain(bool whole) {
        pipeline.reset();
        plain = floor();
        const auto add = [&](int kind, glm::vec3 at) {
            auto mesh = shape(kind);
            for (auto& node : mesh.nodes)
                if (node.parent < 0)
                    node.local = glm::translate(glm::mat4(1), at) * node.local;
            const auto part = render::appendStatic(plain, std::move(mesh));
            plain.updateWorld();
            return part;
        };
        (void)add(1, {-2, 0, 0});
        const auto create = [&] {
            gpu::Quality quality{.photometric = true, .shadowPages = pages ? 24u : 0u};
            pipeline = std::make_unique<gpu::Pipeline>(plain, config, quality);
            if (fitted)
                pipeline->setShadowPages({.directional = true, .cascades = 3, .sunDistance = 40});
        };
        gpu::Lighting light;
        light.direction = glm::normalize(glm::vec3(.5f, 1, .35f));
        light.radiance = glm::vec3(2.6f);
        light.ambient = glm::vec3(.35f);
        const gpu::Effects effects{.extent = 14, .indirect = 0, .reflections = 0, .samples = 1};
        if (!whole) {
            create();
            pipeline->draw(camera(), light, effects);
            const auto nothing = pipeline->edit({});
            if (nothing.uploaded || nothing.grew)
                throw std::runtime_error("An empty edit sent something");
        }
        // A painted sphere and a two-part box: new vertices, indices, textures, materials, nodes and draws.
        for (const auto& [kind, at] : {std::pair(0, glm::vec3(0, 0, 0)), std::pair(2, glm::vec3(2, 0, 0))}) {
            const auto part = add(kind, at);
            if (whole)
                continue;
            const render::SceneEdit::Range vertices{part.firstVertex, part.vertexCount}, indices{part.firstIndex, part.indexCount};
            std::vector<std::uint32_t> textures(part.textureCount);
            for (std::uint32_t i = 0; i < part.textureCount; ++i)
                textures[i] = part.firstTexture + i;
            const render::SceneEdit::Range outside{part.firstVertex, part.vertexCount + 1};
            try {
                (void)pipeline->edit({.vertices = {&outside, 1}, .textures = textures});
                throw std::runtime_error("An edit outside the scene was accepted");
            } catch (const std::invalid_argument&) {
            }
            (void)pipeline->edit({.vertices = {&vertices, 1}, .indices = {&indices, 1}, .textures = textures});
        }
        if (whole)
            create();
        pipeline->draw(camera(), light, effects);
    }

    // One frame of play. Returns false after the last step was reported.
    struct Play {
        int frame = 0;
        std::chrono::steady_clock::time_point last;
        double call = 0, worst = 0;
        std::vector<double> quiet;
    } playing;
    bool play() {
        constexpr int lead = 60, gap = 45;
        auto& p = playing;
        const auto route = pages ? Route::feed : Route::window;
        if (p.frame == 0) {
            for (int kind = 0; kind < 3 * steps; ++kind)
                ready.emplace_back(kind, shape(kind)); // Made ahead, as a game would have its files read.
            draw(route);
            p.last = std::chrono::steady_clock::now();
        }
        const auto now = std::chrono::steady_clock::now();
        const double interval = std::chrono::duration<double, std::milli>(now - p.last).count();
        p.last = now;
        const int s = (p.frame - lead) / gap, since = p.frame < lead ? -1 : (p.frame - lead) % gap;
        if (since >= 1 && since <= 8)
            p.worst = std::max(p.worst, interval);
        else if (since > 20 || since == 0)
            p.quiet.push_back(interval);
        if (since == 9) {
            std::ranges::sort(p.quiet);
            const auto stats = stage->stats();
            std::printf("play step %d: %.2f ms worst frame, %.2f ms usual frame, %.2f ms in the call, %u models, "
                        "%u objects, %u draws, %.2f MiB scene\n",
                        s, p.worst, p.quiet.empty() ? 0. : p.quiet[p.quiet.size() / 2], p.call, stats.models,
                        stats.objects, stats.draws, double(stats.sceneBytes) / 1048576);
            p.worst = 0;
            p.quiet.clear();
            if (s == steps - 1)
                return false;
        }
        ++p.frame;
        if (since == 0) {
            step(s);
            const auto start = std::chrono::steady_clock::now();
            match();
            stage->update(1 / 60.f);
            draw(route);
            p.call = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        } else {
            stage->update(1 / 60.f);
            draw(route);
        }
        return true;
    }
    void run(Phase phase) {
        if (phase == empty)
            return draw();
        if (phase >= firstStep && phase < grownFeed) {
            const int s = phase - firstStep;
            // Later steps edit the scene while the second profile or a render target is in use.
            const auto route = s < 3 ? Route::window : pages ? Route::feed : Route::alternate;
            step(s);
            prepare();
            const auto start = std::chrono::steady_clock::now();
            worst = 0;
            match();
            stage->update(1 / 60.f);
            const double made = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            draw(route);
            const double first = worst;
            for (int i = 0; i < 3; ++i) {
                stage->update(1 / 60.f);
                draw(route);
            }
            const auto stats = stage->stats();
            std::printf("step %d: %.2f ms to load and spawn, %.2f ms first frame, %.2f ms worst frame, %u models, %u objects, "
                        "%u draws, %.2f MiB scene\n",
                        s, made, first, worst, stats.models, stats.objects, stats.draws, double(stats.sceneBytes) / 1048576);
            return;
        }
        switch (phase) {
        case grownFeed:
            settle();
            return draw(Route::feed);
        case grown:
            return draw();
        case grownAlt:
            return draw(Route::alternate);
        case cleared:
            clear();
            return draw();
        case again:
            match();
            settle();
            return draw();
        case fresh:
            renew(true);
            settle();
            return draw();
        case freshFeed:
            return draw(Route::feed);
        case freshAlt:
            return draw(Route::alternate);
        case historyEdit:
            // History gathered before an edit must still be there after it. The new model stays
            // hidden, so the only difference between the two runs is when the device learned of it.
            renew();
            match();
            settle();
            for (int i = 0; i < 8; ++i)
                draw(Route::window, true);
            (void)stage->show(stage->spawn(stage->load(shape(99))), false);
            return draw(Route::window, true);
        case historyPlain:
            renew();
            match();
            settle();
            (void)stage->show(stage->spawn(stage->load(shape(99))), false);
            for (int i = 0; i < 9; ++i)
                draw(Route::window, true);
            return;
        case someHidden:
            // Every other animated copy is hidden while the rest move on. On the GPU the hidden
            // ones are not posed, so the device works on several separate parts of the tail.
            reveal(false);
            for (int i = 0; i < 12; ++i) {
                stage->update(1 / 60.f);
                draw(Route::window, true);
            }
            return draw();
        case shownAgain:
            reveal(true);
            for (int i = 0; i < 3; ++i) {
                stage->update(1 / 60.f);
                draw(Route::window, true);
            }
            return;
        case shownSettled:
            settle();
            return draw();
        // The edge of one body moves by five to ten pixels a frame, and its joints rest.
        case shapeStarts:
            renew();
            close = true, stretched = 0;
            put({1000, {0, 0, 0}, {1, 1, 1}, 0});
            put({5, {-.7f, 0, -.6f}, {1, 1, 1}, 0});
            put({-1, {0, .7f, 0}, {1, 1, 1}, 0});
            for (int i = 0; i < 6; ++i)
                stretch(0);
            return stretch(.25f);
        case shapeMoves:
            for (int i = 0; i < 6; ++i)
                stretch(.25f);
            return;
        case shapePlain:
            return stretch(0, false);
        case shapeStops:
            for (int i = 0; i < 6; ++i)
                stretch(-.25f);
            return stretch(0);
        case shapeReturns:
            (void)stage->show(live.back().object, false);
            for (int i = 0; i < 3; ++i)
                stretch(.25f);
            (void)stage->show(live.back().object, true);
            for (int i = 0; i < 2; ++i)
                stretch(.25f);
            close = false;
            return;
        case plainGrown:
            return drawPlain(false);
        default:
            return drawPlain(true);
        }
    }
};
} // namespace

#ifdef __EMSCRIPTEN__
namespace {
// Bit 0 of the mode chooses shadow pages, bit 1 skinning on the GPU and bit 2 fitted sun cascades.
Check& shared(int mode) {
    static Check check("/", (mode & 1) != 0, (mode & 2) != 0, false, nullptr, (mode & 4) != 0);
    return check;
}
template <class F> int guarded(F&& body) try {
    const int result = body();
    std::fflush(stdout);
    return result;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return -1;
}
} // namespace
extern "C" EMSCRIPTEN_KEEPALIVE int drawPhase(int mode, int phase) {
    return guarded([&] { return shared(mode).run(Phase(phase)), 1; });
}
// 1 while the play runs, 0 when it is over and -1 when it failed.
extern "C" EMSCRIPTEN_KEEPALIVE int playFrame(int mode) {
    return guarded([&] { return int(shared(mode).play()); });
}
#ifdef STAGE_CHECK_GAME
extern "C" EMSCRIPTEN_KEEPALIVE int crossingFrame(int keys, int scripted, int cpu) {
    return guarded([&] {
        static crossing::Game game(
            read("/courier.rig"),
            {.width = width, .height = height, .shaderDirectory = "/shaders", .canvas = "#view", .repeatable = true}, !cpu);
        return int(game.frame(unsigned(keys), scripted != 0));
    });
}
#endif
#else
namespace {
#ifdef STAGE_CHECK_GAME
int drive(const fs::path& root, bool debug, bool cpu, bool scripted, const fs::path& out) {
    HWND window = nullptr;
    if (out.empty()) {
        WNDCLASSW type{};
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpfnWndProc = DefWindowProcW;
        type.lpszClassName = L"SignalCrossing";
        type.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        RegisterClassW(&type);
        RECT rect{0, 0, LONG(width), LONG(height)};
        const auto style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        AdjustWindowRect(&rect, style, FALSE);
        window = CreateWindowW(type.lpszClassName,
                               L"Signal Crossing   |   Match the gate   A/D lane   Space suit   W/S speed   "
                               L"1/2 scale   R reset   ` fly",
                               style, CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left,
                               rect.bottom - rect.top, nullptr, nullptr, type.hInstance, nullptr);
        if (!window)
            throw std::runtime_error("Cannot create Signal Crossing window");
        ShowWindow(window, scripted ? SW_SHOWNOACTIVATE : SW_SHOW);
    } else if (!fs::create_directories(out)) {
        throw std::runtime_error("Choose a fresh capture directory");
    }
    {
        crossing::Game game(read(root / "courier.rig"),
                            {.width = width,
                             .height = height,
                             .shaderDirectory = root / "shaders",
                             .window = window,
                             .debug = debug, .repeatable = true},
                            !cpu);
        constexpr std::array<int, 14> controls{'A',     'D',      'W',      'S',      VK_SPACE, '1',     '2',
                                               VK_LEFT, VK_RIGHT, VK_OEM_3, VK_SHIFT, VK_UP,    VK_DOWN, 'R'};
        int i = 0;
        for (;;) {
            for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);)
                DispatchMessageW(&message);
            if (window && !IsWindow(window))
                break;
            unsigned keys = 0;
            if (!scripted && GetForegroundWindow() == window) {
                if (GetAsyncKeyState(VK_ESCAPE) & 0x8000)
                    break;
                for (size_t j = 0; j < controls.size(); ++j)
                    if (GetAsyncKeyState(controls[j]) & 0x8000)
                        keys |= 1u << j;
            }
            const bool more = game.frame(keys, scripted);
            if (!out.empty() && std::ranges::find(crossing::snapshots, i) != crossing::snapshots.end())
                game.capture(out / (std::to_string(i) + ".png"));
            if (!more)
                break;
            if (scripted)
                ++i;
        }
    }
    if (window && IsWindow(window))
        DestroyWindow(window);
    return 0;
}
#endif
// A plain window, presented with vsync as a game would be.
void play(const fs::path& root, bool debug) {
    WNDCLASSW type{};
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpfnWndProc = DefWindowProcW;
    type.lpszClassName = L"StageCheck";
    RegisterClassW(&type);
    RECT rect{0, 0, LONG(width), LONG(height)};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    for (const int mode : {0, 1, 2, 3}) {
        const bool pages = mode & 1, skinned = mode & 2;
        const HWND window = CreateWindowW(type.lpszClassName, L"Stage check", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                          CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top, nullptr,
                                          nullptr, type.hInstance, nullptr);
        if (!window)
            throw std::runtime_error("Cannot create a window");
        ShowWindow(window, SW_SHOWNOACTIVATE);
        {
            Check check(root, pages, skinned, debug, window);
            std::cout << (pages ? "shadow pages " : "sun map ") << (skinned ? "skinned on the GPU " : "")
                      << check.pipeline->adapter() << '\n';
            for (bool running = true; running;) {
                for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);)
                    DispatchMessageW(&message);
                running = check.play();
            }
        }
        DestroyWindow(window);
    }
}
} // namespace
int main(int argc, char** argv) try {
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    const bool debug = std::ranges::find(args, "--debug") != args.end();
    const auto root = fs::absolute(argv[0]).parent_path();
#ifdef STAGE_CHECK_GAME
    if (!args.empty() && args[0] == "--crossing") {
        bool cpu = false, scripted = false;
        fs::path capture;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--cpu")
                cpu = true;
            else if (args[i] == "--route")
                scripted = true;
            else if (args[i] == "--capture" && i + 1 < args.size()) {
                scripted = true;
                capture = args[++i];
            } else if (args[i] != "--debug")
                throw std::invalid_argument(
                    "Usage: stage-check --crossing [--cpu] [--route | --capture <new folder>] [--debug]");
        }
        return drive(root, debug, cpu, scripted, capture);
    }
#endif
    if (args.size() == 1u + debug && args[0] == "--play")
        return play(root, debug), 0;
    if (args.size() != 1u + debug || args[0].starts_with("--"))
        throw std::invalid_argument("Usage: stage-check <new directory> [--debug]\n       stage-check --play [--debug]");
    const fs::path out(args[0]);
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh capture directory");
    for (const int mode : {0, 1, 2, 3, 5, 7}) {
        const bool pages = mode & 1, skinned = mode & 2, fitted = mode & 4;
        Check check(root, pages, skinned, debug, nullptr, fitted);
        std::cout << (fitted ? "sun cascades " : pages ? "shadow pages " : "sun map ") << (skinned ? "skinned on the GPU " : "")
                  << check.pipeline->adapter() << '\n';
        const std::string prefix =
            std::string(fitted ? "cascades-" : pages ? "pages-" : "sun-") + (skinned ? "gpu-" : "");
        for (std::size_t i = 0; i < phases.size(); ++i) {
            check.run(Phase(i));
            check.pipeline->capture(out / (prefix + std::string(phases[i]) + ".png"));
        }
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
