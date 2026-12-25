// SPDX-License-Identifier: MIT
#pragma once
// Pipeline::edit on both players. kit-check --edits draws a town after small changes of every kind, and once more
// with a new pipeline that never saw an edit. The two pictures must be the same byte for byte. kit-check --edits-cost
// and check.mjs --edits --cost time what such a change costs in every frame of play.
#include <engine/device/pipeline.hpp>
#include <engine/materials/environment.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>
#include <engine/stage/stage.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#if !defined(__EMSCRIPTEN__)
#include <thread>
#endif

namespace editcheck {
using namespace engine;
inline constexpr unsigned width = 960, height = 540;

// One edit of each kind that a game makes during play.
enum class Change { nothing, place, vertices, material, draws };
inline constexpr std::array changes{"nothing", "one place", "100 vertices", "one material", "one draw in, one out"};
// What the pipeline has reserved: the least, and lobes, probe light, baked light and a render target.
enum class Setup { plain, full };
inline constexpr std::array setups{"plain", "full"};

using Clock = std::chrono::steady_clock;
inline double since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

struct Town {
    static constexpr unsigned KINDS = 48, PARTS = 4, COLUMNS = 40, ROWS = 25; // 4,000 draws, 192 materials.
    materials::Environment light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
    stage::Stage place;
    std::unique_ptr<gpu::Pipeline> pipeline;
    gpu::Config config;
    Setup setup;
    bool probes;
    std::vector<stage::Model> kinds;
    std::vector<stage::Object> things;
    stage::Model crate, patch;
    std::vector<stage::Object> crates;
    stage::Object lone;
    std::uint32_t loneDraw = 0, patchVertex = 0, patchMaterial = 0;
    std::vector<render::Vertex> flat;

    static glm::mat4 at(glm::vec3 p) { return glm::translate(glm::mat4(1), p); }
    static render::Texture image(unsigned seed, render::Format format) {
        render::Texture t{.name = "Image " + std::to_string(seed), .width = 16, .height = 16, .levels = 1, .format = format, .bytes = {}};
        t.bytes.resize(16 * 16 * 4);
        for (unsigned i = 0; i < 256; ++i) {
            const bool check = ((i % 16 / 4) ^ (i / 64)) & 1;
            for (unsigned c = 0; c < 3; ++c)
                t.bytes[4 * i + c] = std::uint8_t((format == render::Format::srgb8 ? 70 : 200) + (seed * (37 + 20 * c) + (check ? 40 : 0)) % 56);
            t.bytes[4 * i + 3] = 255;
        }
        return t;
    }
    stage::Model model(std::vector<render::Geometry> shapes, unsigned seed, const char* name) {
        render::MeshBuilder b;
        for (unsigned i = 0; i < shapes.size(); ++i) {
            const auto colour = b.texture(image(3 * (seed + i), render::Format::srgb8));
            const auto surface = b.texture(image(3 * (seed + i) + 1, render::Format::rgba8));
            const auto material = b.material({.name = "Part " + std::to_string(i), .roughness = .7f}, {.albedo = colour, .orm = surface});
            (void)b.mesh(b.geometry(std::move(shapes[i])), material, at({0, .35f + .5f * float(i), 0}));
        }
        return place.load(b.finish(), name);
    }

    Town(const std::filesystem::path& shaders, Setup which, bool probeLight, unsigned w, unsigned h, bool debug, const char* canvas)
        : config{.width = w, .height = h, .shaderDirectory = shaders, .canvas = canvas, .debug = debug, .repeatable = true}, setup(which),
          probes(probeLight) {
        const auto ground = model({render::plane(90, 60, 8, 8)}, 5000, "Ground");
        (void)place.spawn(ground, glm::rotate(at({0, 0, -18}), -1.5707964f, glm::vec3(1, 0, 0)));
        for (unsigned k = 0; k < KINDS; ++k) {
            std::vector<render::Geometry> parts;
            for (unsigned p = 0; p < PARTS; ++p)
                parts.push_back(p % 2 ? render::sphere(.3f, 24 + k % 7, 16) : render::box(.6f, .5f, .6f, 6, 6, 6));
            kinds.push_back(model(std::move(parts), 10 + PARTS * k, "Thing"));
        }
        crate = model({render::box(.7f, .7f, .7f)}, 6000, "Crate");
        patchVertex = std::uint32_t(place.scene().vertices.size()), patchMaterial = std::uint32_t(place.scene().materials.size());
        patch = model({render::sphere(.8f, 20, 12)}, 6100, "Patch");
        flat.assign(place.scene().vertices.begin() + patchVertex, place.scene().vertices.begin() + patchVertex + 100);
        for (unsigned i = 0; i < COLUMNS * ROWS; ++i)
            things.push_back(place.spawn(kinds[i % KINDS], at({1.4f * (float(i % COLUMNS) - 19.5f), 0, -2.f - 1.4f * float(i / COLUMNS)})));
        loneDraw = std::uint32_t(place.scene().draws.size());
        lone = place.spawn(crate, at({-2, .2f, 0}));
        (void)place.spawn(patch, at({1.2f, .5f, 0}));
        for (int i = 0; i < 4; ++i)
            crates.push_back(place.spawn(crate, crateAt(i)));
        place.scene().instanceRuns = true;
        if (which == Setup::full)
            for (const auto& v : place.scene().vertices)
                place.scene().baked.push_back(render::bakeLight(glm::abs(v.position) * .1f, .8f));
    }
    static glm::mat4 crateAt(int i) { return at({3.f + .8f * float(i % 4), .1f + .7f * float(i / 4 % 3), .4f * float(i % 3)}); }

    // Uploads the scene as it is now.
    void open() {
        pipeline = nullptr;
        gpu::Quality q{.photometric = true, .reversedDepth = true, .environment = &light};
        q.sunCascades = 3, q.pageSize = 1024, q.sunDistance = 60;
        if (setup == Setup::full)
            q.lobes = q.bakedLight = q.ambientOcclusion = true, q.diffuseGrid = probes;
        pipeline = std::make_unique<gpu::Pipeline>(place.scene(), config, q);
        if (setup == Setup::full) {
            const gpu::RenderTarget screen{.width = 160, .height = 90, .clearHint = {0, 0, 0, 1}};
            pipeline->setTargets({&screen, 1});
        }
    }

    // Passes edits on and keeps how long they took.
    struct Timed {
        gpu::Pipeline& pipeline;
        double& ms;
        [[nodiscard]] render::CompressionSupport compressionSupport() const { return pipeline.compressionSupport(); }
        gpu::SceneStorage edit(const render::SceneEdit& change) {
            const auto start = Clock::now();
            const auto result = pipeline.edit(change);
            ms += since(start);
            return result;
        }
    };
    void bend(int step) { // Inward, so that the bounds still hold.
        for (std::uint32_t i = 0; i < 100; ++i)
            place.scene().vertices[patchVertex + i].position = flat[i].position * (.85f + .15f * std::cos(.7f * float(step) + .3f * float(i)));
    }
    // One change and its edit. Returns the milliseconds inside Pipeline::edit.
    double change(Change what, int step) {
        double ms = 0;
        Timed device{*pipeline, ms};
        const auto one = [](std::uint32_t first, std::uint32_t count) { return render::SceneEdit::Range{first, count}; };
        switch (what) {
        case Change::nothing:
            break;
        case Change::place: {
            (void)place.move(lone, at({-2 + .5f * std::sin(.3f * float(step)), .2f, 0}));
            const auto range = one(loneDraw, 1);
            (void)device.edit({.draws = {&range, 1}});
            break;
        }
        case Change::vertices: {
            bend(step);
            const auto range = one(patchVertex, 100);
            (void)device.edit({.vertices = {&range, 1}});
            break;
        }
        case Change::material: {
            auto& m = place.scene().materials[patchMaterial];
            m.albedo = place.scene().materials[std::size_t(1 + step % 100)].albedo;
            (void)device.edit({});
            break;
        }
        case Change::draws: {
            auto& oldest = crates[std::size_t(step) % crates.size()];
            if (!place.remove(oldest))
                throw std::runtime_error("A crate had gone already");
            if (place.move(oldest, glm::mat4(1)))
                throw std::runtime_error("A removed crate moved");
            oldest = place.spawn(crate, crateAt(step));
            (void)place.sync(device);
            break;
        }
        }
        return ms;
    }
    void draw(int step, bool cut) {
        gpu::Lighting l;
        l.direction = glm::normalize(glm::vec3(.45f, .62f, .35f));
        l.radiance = {3.4f, 3.1f, 2.7f};
        l.ambient = glm::vec3(.1f);
        l.clear = {.42f, .48f, .58f, 1};
        gpu::Effects e;
        e.extent = 40, e.indirect = e.bounceRadius = 0, e.reflections = 0, e.samples = 1;
        if (setup == Setup::full) {
            e.ambientOcclusion.enabled = true;
            if (probes)
                e.indirect = 1, e.diffuseLight = gpu::DiffuseLight::probes;
        }
        render::ViewInput view{.camera = {{0, 5.5f, 8}, glm::normalize(glm::vec3(0, -.42f, -1)), .9f, float(config.width) / float(config.height), .05f, 200},
                               .width = config.width, .height = config.height, .time = float(step) / 60, .sampling = render::Sampling::single};
        view.cut = cut;
        place.update(1 / 60.f);
        if (setup == Setup::full) {
            auto small = view;
            small.width = 160, small.height = 90;
            small.camera.eye = {4, 3, 6};
            pipeline->renderTo(0, small, l, e, place.policy());
            gpu::Hud hud;
            hud.target(0, {20, 20, 320, 180});
            pipeline->setHud(hud);
        }
        pipeline->draw(view, l, e, place.policy());
    }
};

// Frames of one setup. frame() is what a page calls between two of its own.
struct Cost {
    Town town;
    int step = 0;
    double edit = 0, call = 0, drawing = 0; // Milliseconds of the last frame. `call` has the work of the stage too.
    Cost(const std::filesystem::path& shaders, Setup setup, const char* canvas = "#view") : town(shaders, setup, true, width, height, false, canvas) {
        town.open();
        (void)town.place.sync(*town.pipeline);
        town.draw(0, true);
    }
    void frame(Change what) {
        ++step;
        const auto start = Clock::now();
        edit = town.change(what, step);
        call = since(start);
        const auto drawn = Clock::now();
        town.draw(step, false);
        drawing = since(drawn);
    }
};
#if !defined(__EMSCRIPTEN__)
// The processor alone, so any build can tell. Frames start 5 ms apart, so that none waits for the graphics card.
inline void cost(const std::filesystem::path& shaders, int rounds = 10) {
    std::cout << std::fixed << std::setprecision(3) << "Milliseconds of the processor. 4,000 draws, " << rounds * 100 << " frames of each kind in turns\n";
    for (const auto setup : {Setup::plain, Setup::full}) {
        Cost trial(shaders, setup);
        if (setup == Setup::plain)
            std::cout << trial.town.pipeline->adapter() << '\n';
        struct Times {
            std::vector<double> edit, call, drawing;
        };
        std::array<Times, changes.size()> all;
        auto next = Clock::now();
        for (int round = -1; round < rounds; ++round) // The first one does not count.
            for (std::size_t i = 0; i < changes.size(); ++i) {
                const auto which = round % 2 ? changes.size() - 1 - i : i;
                for (int k = 0; k < 105; ++k) {
                    while (Clock::now() < next)
                        std::this_thread::yield();
                    next = std::max(next, Clock::now() - std::chrono::milliseconds(1)) + std::chrono::milliseconds(5);
                    trial.frame(Change(which));
                    if (round < 0 || k < 5) // Nor do the first frames after another kind.
                        continue;
                    all[which].edit.push_back(trial.edit), all[which].call.push_back(trial.call), all[which].drawing.push_back(trial.drawing);
                }
            }
        std::cout << "  " << setups[std::size_t(setup)] << "                      edit median   95%      longest  over 1 ms   call median   draw median\n";
        for (std::size_t i = 0; i < changes.size(); ++i) {
            auto& t = all[i];
            const auto slow = std::ranges::count_if(t.edit, [](double ms) { return ms > 1; });
            for (auto* list : {&t.edit, &t.call, &t.drawing})
                std::ranges::sort(*list);
            const auto of = [](const std::vector<double>& list, double share) { return list[std::min(list.size() - 1, std::size_t(share * double(list.size())))]; };
            std::cout << "    " << std::left << std::setw(24) << changes[i] << std::right << std::setw(9) << of(t.edit, .5) << std::setw(9) << of(t.edit, .95)
                      << std::setw(11) << t.edit.back() << std::setw(8) << slow << std::setw(15) << of(t.call, .5) << std::setw(14) << of(t.drawing, .5) << '\n';
        }
    }
}
#endif

// The pictures. Every shot has a twin from a new pipeline.
struct Check {
    struct Shot {
        std::string name;
        Setup setup;
        std::function<void(Town&)> play; // Null for the twin of the shot before.
    };
    std::vector<Shot> shots;
    std::filesystem::path shaders;
    bool debug;
    std::string canvas;
    std::unique_ptr<Town> town;
    gpu::Pipeline* pipeline = nullptr;

    // Refused with this kind of error, and nothing has changed.
    template <class Error> static void refuse(Town& town, const char* what, const render::SceneEdit& change) {
        try {
            (void)town.pipeline->edit(change);
        } catch (const Error&) {
            return;
        }
        throw std::runtime_error(std::string("Accepted: ") + what);
    }

    Check(const std::filesystem::path& programs, bool debugLayer, std::string selector = "#view")
        : shaders(programs), debug(debugLayer), canvas(std::move(selector)) {
        const auto add = [&](const char* name, std::function<void(Town&)> play) {
            for (const auto setup : {Setup::plain, Setup::full}) {
                const auto full = std::string(name) + '-' + setups[std::size_t(setup)];
                shots.push_back({full, setup, play});
                shots.push_back({full + "-new", setup, nullptr});
            }
        };
        const auto each = [](Change what) {
            return [what](Town& t) {
                for (int i = 1; i <= 9; ++i) {
                    (void)t.change(what, i);
                    t.draw(i, false);
                }
            };
        };
        add("place", each(Change::place));
        add("vertices", each(Change::vertices));
        add("material", each(Change::material));
        add("draws", each(Change::draws));
        add("several", [](Town& t) { // Many edits in each frame, and the last word on the same vertices counts.
            for (int i = 1; i <= 9; ++i) {
                for (int k = 0; k < 3; ++k)
                    for (const auto what : {Change::vertices, Change::draws, Change::material, Change::place, Change::vertices})
                        (void)t.change(what, 100 * i + 7 * k + int(what));
                (void)t.pipeline->edit({});
                t.draw(i, false);
            }
        });
        add("early", [](Town& t) { // Before the first frame. Its pipeline is new again and has drawn nothing.
            t.open();
            for (const auto what : {Change::vertices, Change::draws, Change::material, Change::place})
                (void)t.change(what, 5);
        });
        add("grown", [](Town& t) { // Buffers and tables grow between two changes of one frame.
            for (int i = 1; i <= 5; ++i) {
                (void)t.change(Change::vertices, i);
                const auto more = t.model({render::sphere(.3f, 200 + 60 * unsigned(i), 160), render::box(.4f, .4f, .4f)}, 7000 + 10 * unsigned(i), "Late");
                (void)t.place.spawn(more, Town::at({-6.f + float(i), .3f, 1}));
                (void)t.change(Change::draws, i);
                (void)t.change(Change::vertices, i + 40);
                (void)t.change(Change::material, i);
                if (i % 2) // Twice without a frame between.
                    t.draw(i, false);
            }
        });
        add("image", [](Town& t) { // An image that changes, also twice for one frame.
            for (int i = 1; i <= 6; ++i) {
                for (int k = 0; k < 2; ++k) {
                    if (!t.place.retexture(t.crate, "Part 0", Town::image(9000 + 10 * unsigned(i) + unsigned(k), render::Format::srgb8)))
                        throw std::runtime_error("The crate took no image");
                    (void)t.place.sync(*t.pipeline);
                }
                t.draw(i, false);
            }
        });
        add("waiting", [](Town& t) { // Edits without a frame, as behind a loading screen.
            const auto count = std::uint32_t(t.place.scene().vertices.size());
            std::uint64_t most = 0;
            for (int i = 1; i <= 60; ++i) {
                (void)t.change(Change::vertices, i);
                const render::SceneEdit::Range all{0, count};
                most = std::max(most, t.pipeline->edit({.vertices = {&all, 1}}).retiring);
            }
            if (most > (std::uint64_t(1) << 30))
                throw std::runtime_error("Edits without a frame keep " + std::to_string(most >> 20) + " MiB");
        });
        add("refused", [](Town& t) { // What cannot be used changes nothing, and the next good edit works.
            auto& scene = t.place.scene();
            (void)t.change(Change::vertices, 3);
            const render::SceneEdit::Range beyond{std::uint32_t(scene.vertices.size()) - 5, 6}, lost{std::uint32_t(scene.draws.size()), 1};
            const std::array twice{0u, 0u};
            refuse<std::invalid_argument>(t, "vertices outside", {.vertices = {&beyond, 1}});
            refuse<std::invalid_argument>(t, "draws outside", {.draws = {&lost, 1}});
            refuse<std::invalid_argument>(t, "an image twice", {.textures = twice});
            auto& m = scene.materials[t.patchMaterial];
            const auto albedo = std::exchange(m.albedo, int(scene.textures.size()));
            refuse<std::invalid_argument>(t, "a map outside", {});
            m.albedo = albedo;
            auto& d = scene.draws[t.loneDraw];
            const auto kept = std::exchange(d.indexCount, std::uint32_t(scene.indices.size()) + 3);
            refuse<std::invalid_argument>(t, "a draw outside", {});
            d.indexCount = kept;
            const auto material = std::exchange(d.material, std::uint32_t(scene.materials.size()));
            refuse<std::invalid_argument>(t, "a draw without its material", {});
            d.material = material;
#if !defined(__EMSCRIPTEN__)
            // Found only while the images are sent. The vertices beside it must not arrive either.
            const std::array images{std::uint32_t(m.albedo), std::uint32_t(m.orm)};
            const render::SceneEdit::Range bent{t.patchVertex, 100};
            for (std::uint32_t i = 0; i < 100; ++i)
                scene.vertices[t.patchVertex + i].position *= 3.f;
            auto cut = scene.textures[images[1]].bytes;
            scene.textures[images[1]].bytes.resize(cut.size() / 2);
            refuse<std::runtime_error>(t, "half an image", {.vertices = {&bent, 1}, .textures = images});
            scene.textures[images[1]].bytes = std::move(cut);
            for (std::uint32_t i = 0; i < 100; ++i)
                scene.vertices[t.patchVertex + i].position /= 3.f;
#endif
            t.draw(1, false);
            (void)t.change(Change::place, 4);
            (void)t.change(Change::draws, 4);
        });
#if !defined(__EMSCRIPTEN__)
        add("lost", [](Town& t) { // The graphics card goes away with an edit that waits. The next one says so.
            (void)t.change(Change::vertices, 3);
            t.pipeline->loseDevice();
            refuse<gpu::DeviceLost>(t, "an edit without a graphics card", {});
            const render::SceneEdit::Range bent{t.patchVertex, 100};
            refuse<gpu::DeviceLost>(t, "vertices without a graphics card", {.vertices = {&bent, 1}});
            t.open();
            (void)t.change(Change::vertices, 6);
        });
#endif
    }
    void draw(std::size_t index) {
        const auto& shot = shots.at(index);
        if (shot.play) {
            town = nullptr;
            town = std::make_unique<Town>(shaders, shot.setup, false, width, height, debug, canvas.c_str());
            town->open();
            (void)town->place.sync(*town->pipeline);
            town->draw(0, true);
            shot.play(*town);
        } else {
            town->open();
        }
        pipeline = town->pipeline.get();
        town->draw(20, true);
    }
    std::string describe() const {
        std::ostringstream text;
        text << R"({"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"equal":[)";
        for (std::size_t i = 0; i < shots.size(); i += 2)
            text << (i ? "," : "") << "[\"" << shots[i].name << "\",\"" << shots[i + 1].name << "\",0]";
        text << R"(],"reads":[],"patches":[]})";
        return text.str();
    }
};
} // namespace editcheck
