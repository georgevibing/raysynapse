// SPDX-License-Identifier: MIT
// Posed bodies that Quality::virtualGeometry draws from clusters, on both players (docs/virtual-geometry.md). A trunk
// with cut-out leaves and a star (body-models.mjs) must look as they do with every triangle, at rest and while they
// move. Where clusters cannot draw a body its triangles do, and the state says why. bodies.mjs compares the frames.
//   kit-check-bodies <new folder> [--debug] [--rig <file>] [--only <shots>]
// --only draws the shots whose names start so. --rig draws another model in the place of the trunk, to look at. Its frames have no limits. bodies.mjs --cost times a
// group of bodies instead.
#include <engine/assets/pages.hpp>
#include <engine/device/pipeline.hpp>
#include <engine/materials/environment.hpp>
#include <engine/stage/stage.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#elif defined(ENGINE_STUDIO_BENCHMARK)
#include "busy.hpp"
#include <chrono>
#include <iomanip>
#endif

namespace {
using namespace engine;
namespace fs = std::filesystem;
constexpr unsigned width = 960, height = 540;

enum class Draws { clusters, levels, triangles, rule }; // `rule`: as a game does, clusters or levels.
enum class Trick { none, late, unposed, blended };
struct Look {
    const char* model = "trunk";
    const char* second = nullptr; // Another one beside it.
    float distance = 1.9f; // From the camera to the axis of the body.
    float error = .001f;   // Stage::detail, in pixels. So little asks for every triangle, and 0 would turn clusters off.
    bool gpu = true, moves = false, temporal = true, close = false, low = false;
    bool away = false, steps = false; // The camera turns away and back. The detail changes on the way.
    int bodies = 1;
    unsigned most = 256; // Quality::virtualGeometry.
    Trick trick = Trick::none;
    // So few bodies come from simpler versions, unless `few` is false. After `few` ends or begins, the picture is of
    // the frame so many later.
    bool few = false;
    int after = -1;
    bool cuts = false; // The camera cuts in the frame in which `few` changes.
    bool asked = true; // Clusters in a browser too. False is what a game gets there.
    bool front = false; // The second model stands nearer to the camera.
    bool gone = false;  // The camera looks the other way.
    bool mirror = false, glass = false; // The ground reflects. A half-clear sheet stands before the body.
    unsigned samples = 1; // Quality::sceneSamples.
    // Shadows from rays. The body takes another pose in the last frame alone. The camera sees only its shadow.
    bool rays = false, leaps = false, shadow = false;
    bool streams = false; // Clusters come from files while it draws. The shot ends when all are there.
};
struct Shot {
    std::string name;
    Look look;
    Draws draws;
    std::string state = "null";
};

// Hands over the finer levels of the images some frames after all the pieces of the meshes, whatever the disk does.
// A picture that waits for the pieces alone then has blurred images every time.
struct Late : render::clusters::Source {
    std::shared_ptr<Source> from;
    std::vector<std::uint64_t> levels; // Where they start in the file.
    int frames = 3; // Until they come.
    explicit Late(std::shared_ptr<Source> file) : from(std::move(file)) {}
    void ask(std::uint64_t at, std::uint32_t words) override { from->ask(at, words); }
    State take(std::uint64_t at, std::vector<std::uint32_t>& out) override {
        return frames > 0 && std::ranges::find(levels, at) != levels.end() ? State::reading : from->take(at, out);
    }
    void drop(std::uint64_t at) override { from->drop(at); }
    [[nodiscard]] std::string error() const override { return from->error(); }
};

struct Check {
    fs::path shaders, models;
    std::string canvas = "#view", rig;
    bool debug = false;
    materials::Environment light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<stage::Stage> place;
    std::vector<stage::Object> bodies;
    std::vector<std::shared_ptr<Late>> files; // Of the models that stream.
    std::vector<Shot> shots;
    std::vector<std::vector<glm::mat4>> before; // The matrices of every draw a frame ago, for Trick::late.
    int drawn = 0, waited = 0;
    const std::uint64_t usual = gpu::clusters::Worth::from; // Triangles from which bodies come from clusters.
    const bool chooses = gpu::clusters::Worth::chooses; // Whether a game gets them without a check.
    static constexpr int FRAMES = 24;

    struct Tricks : stage::Policy {
        const Check* check;
        Trick trick;
        Tricks(const stage::Policy& of, const Check& from, Trick kind) : Policy(of), check(&from), trick(kind) {}
        void configure(unsigned id, const render::Material& material, render::DrawStyle& style) const {
            Policy::configure(id, material, style);
            if (style.joints.empty())
                return;
            if (trick == Trick::late && id < check->before.size() && check->before[id].size() == style.joints.size())
                style.joints = check->before[id];
            if (trick == Trick::unposed)
                style.joints = {};
            if (trick == Trick::blended)
                style.blend = true;
        }
    };

    Check(fs::path programs, fs::path folder, bool debugLayer, std::string file = {})
        : shaders(std::move(programs)), models(std::move(folder)), rig(std::move(file)), debug(debugLayer) {
        const auto add = [&](const std::string& name, const Look& look, bool levels = false) {
            shots.push_back({name, look, Draws::clusters});
            if (levels)
                shots.push_back({name + "-levels", look, Draws::levels});
            shots.push_back({name + "-full", look, Draws::triangles});
        };
        // Every triangle, from clusters and as ever.
        add("rest", {});
        add("sharp", {.temporal = false});
        add("moving", {.moves = true});
        add("cpu", {.gpu = false, .moves = true});
        add("star", {.model = "star", .moves = true});
        add("star-cpu", {.model = "star", .gpu = false});
        // With detail that fits the distance.
        add("near", {.error = 1, .moves = true}, true);
        add("far", {.distance = 9, .error = 1, .moves = true}, true);
        add("many", {.distance = 5, .error = 1, .moves = true, .bodies = 12}, true);
        add("small", {.error = 1, .moves = true, .most = 1}, true);
        // Vertices that nobody reads are not posed. They have to be there, with their motion, as soon as somebody does.
        add("back", {.error = 1, .moves = true, .away = true}, true);
        add("steps", {.error = 1, .moves = true, .steps = true}, true);
        // Beside other techniques that draw the body, or over it.
        add("mirror", {.error = 1, .moves = true, .mirror = true}, true);
        add("glass", {.error = 1, .moves = true, .glass = true}, true);
        add("samples", {.error = 1, .moves = true, .temporal = false, .samples = 4}, true);
        // Rays meet every triangle of a body, whatever the camera and the shadow maps draw.
        add("rays", {.error = 1, .moves = true, .rays = true}, true);
        add("rays-leap", {.error = 1, .temporal = false, .rays = true, .leaps = true}, true);
        add("rays-shadow", {.error = 1, .temporal = false, .low = true, .rays = true, .leaps = true, .shadow = true}, true);
#ifndef __EMSCRIPTEN__ // The page has no files beside it.
        // From an empty store, so that the pool grows in the middle of a frame.
        add("stream", {.second = "stump", .error = 1, .temporal = false, .streams = true}, true);
#endif
        // The edge between a body and its shadow, which comes from the simpler versions.
        add("edge", {.distance = .7f, .error = 1, .temporal = false, .close = true, .low = true}, true);
        add("edge-moving", {.distance = .7f, .error = 1, .moves = true, .close = true, .low = true}, true);
        add("edge-star", {.model = "star", .distance = .8f, .error = 1, .temporal = false, .close = true, .low = true}, true);
        add("edge-star-moving", {.model = "star", .distance = .8f, .error = 1, .moves = true, .close = true, .low = true}, true);
        for (int i = 0; i < 12; ++i) // Away from the camera, so that both change their detail on the way.
            add("walk-" + std::to_string(i), {.model = i % 2 ? "star" : "trunk", .distance = 1.2f * std::pow(1.19f, float(i)), .error = 1, .temporal = false, .low = true}, true);
        // The rule that chooses between clusters and simpler versions, and the frames in which it changes its mind.
        add("few", {.error = 1, .moves = true, .few = true}, true);
        add("default", {.error = 1, .moves = true, .asked = false}, true);
        add("beside", {.second = "stump", .distance = 3, .error = 1, .moves = true, .few = true}, true);
        add("default-beside", {.second = "stump", .distance = 3, .error = 1, .moves = true, .few = true, .asked = false}, true);
        for (int i = 0; i < 4; ++i)
            add("begin-" + std::to_string(i), {.error = 1, .moves = true, .few = false, .after = i}, true);
        for (int i = 0; i < 3; ++i)
            add("end-" + std::to_string(i), {.error = 1, .moves = true, .few = true, .after = i}, true);
        for (int i = 0; i < 3; ++i)
            add("cut-" + std::to_string(i), {.error = 1, .moves = true, .few = false, .after = i, .cuts = true}, true);
        // What the state says when the first model has a reason of its own, and when none is in view.
        add("few-shapes", {.second = "stalk", .distance = 3, .error = 1, .moves = true, .few = true, .front = true}, true);
        add("gone", {.error = 1, .moves = true, .few = true, .gone = true}, true);
        // These draw triangles and say why.
        add("shapes", {.second = "stalk", .distance = 3});
        add("unposed", {.trick = Trick::unposed});
        add("blended", {.trick = Trick::blended});
        // A control: the joints of the frame before. It has to fail.
        shots.push_back({"late", {.moves = true, .trick = Trick::late}, Draws::clusters});
        if (!rig.empty())
            std::erase_if(shots, [](const Shot& s) { return !s.name.starts_with("near") && !s.name.starts_with("edge") && !s.name.starts_with("far") && !s.name.starts_with("moving") && !s.name.starts_with("begin") && !s.name.starts_with("end"); });
    }

    stage::Model load(const std::string& name) {
        const auto path = name.starts_with("trunk") && !rig.empty() ? fs::path(rig) : models / name;
        std::ifstream file(path, std::ios::binary);
        const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
        if (bytes.empty())
            throw std::runtime_error("No file " + path.string());
        if (!name.contains("-s."))
            return place->load(std::as_bytes(std::span(bytes)), name);
        const auto late = files.emplace_back(std::make_shared<Late>(assets::openPages(fs::path(path).replace_extension(".pages"))));
        const auto model = place->load(std::as_bytes(std::span(bytes)), name, late);
        for (const auto& image : place->scene().textures)
            if (image.finer && image.finer->source == late)
                for (const auto* some : {&image.finer->away, &image.finer->bc7})
                    for (const auto& level : *some)
                        late->levels.push_back(level.at);
        return model;
    }
    void begin(const Shot& shot) {
        const auto& look = shot.look;
        pipeline = nullptr;
        bodies.clear();
        before.clear();
        files.clear();
        place = std::make_unique<stage::Stage>(stage::Budget{}, look.gpu ? stage::Skin::gpu : stage::Skin::cpu);
        const auto plate = load("plate.pack");
        (void)place->spawn(plate);
        if (look.mirror)
            place->materials(plate)[0].metallic = 1, place->materials(plate)[0].roughness = .05f;
        if (look.glass) {
            const auto sheet = place->spawn(plate, glm::scale(glm::rotate(glm::translate(glm::mat4(1), {.3f, 1, .8f}), .5f * glm::pi<float>(), {1, 0, 0}), glm::vec3(.03f)));
            (void)place->opacity(sheet, .5f);
        }
        const std::string apart = look.streams && shot.draws == Draws::clusters ? "-s" : "";
        const auto body = load(look.model + apart + ".rig");
        for (int i = 0; i < look.bodies; ++i) {
            const float side = look.bodies == 1 ? 0.f : 1.1f * float(i % 4) - 1.6f;
            bodies.push_back(place->spawn(body, glm::rotate(glm::translate(glm::mat4(1), {side, 0, -1.5f * float(i / 4)}), .9f * float(i), {0, 1, 0})));
            (void)place->play(bodies.back(), 0, true, 0);
        }
        if (look.second) {
            const bool still = std::string_view(look.second) == "stump";
            const auto other = place->spawn(load(look.second + apart + (still ? ".pack" : ".rig")), glm::translate(glm::mat4(1), {look.front ? .7f : 1.f, 0, look.front ? 1.f : 0.f}));
            if (!still)
                (void)place->play(other, 0, true, 0);
        }
        (void)place->update(.31f + (look.moves ? 0.f : float(FRAMES) / 60));
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .environment = &light};
        if (look.temporal)
            q.temporalScale = gpu::TemporalScale::native;
        q.sunCascades = 3, q.pageSize = 512, q.sunDistance = 40;
        q.virtualGeometry = shot.draws == Draws::clusters ? look.most : 0;
        q.sceneSamples = look.samples;
        q.rayShadows = look.rays;
        static const gpu::ReflectionPlane ground{{0, 0, 0}, {0, 1, 0}, {1, 0, 0}, {12, 12}, .5f};
        if (look.mirror)
            q.screenReflections = true, q.reflectionPlanes = {&ground, 1};
        q.skinning = place->skinning();
        place->detail(shot.draws == Draws::triangles && look.trick == Trick::none ? 0.f : look.error);
        pipeline = std::make_unique<gpu::Pipeline>(
            place->scene(), gpu::Config{.width = width, .height = height, .shaderDirectory = shaders, .canvas = canvas.c_str(), .debug = debug, .repeatable = true}, q);
    }
    void remember() {
        before.assign(place->scene().draws.size(), {});
        for (unsigned id = 0; id < before.size(); ++id) {
            render::DrawStyle style{};
            place->policy().configure(id, place->scene().materials[place->scene().draws[id].material], style);
            before[id].assign(style.joints.begin(), style.joints.end());
        }
    }
    // Draws one frame, as a page must so that answers of the graphics card arrive. False when the shot is done.
    bool draw(std::size_t index) {
        auto& shot = shots.at(index);
        const auto& look = shot.look;
        gpu::clusters::Worth::from = look.few != (drawn + look.after < FRAMES - 1 && look.after >= 0) ? usual : 0;
        gpu::clusters::Worth::hold = 0;
        gpu::clusters::Worth::chooses = chooses || look.asked;
        if (!drawn)
            begin(shot);
        if (look.trick == Trick::late)
            remember();
        (void)place->update(look.moves ? 1 / 60.f : look.leaps && drawn + 1 == FRAMES ? .4f : 0.f);
        if (look.steps && shot.draws != Draws::triangles)
            place->detail(look.error * std::array{3.f, 1.f, .3f, 3.f, 1.f}[std::size_t(drawn / 5)]);
        (void)place->sync(*pipeline);
        gpu::Lighting l;
        l.direction = glm::normalize(look.low ? glm::vec3(.9f, .32f, .35f) : glm::vec3(.45f, .62f, .35f));
        l.radiance = {3.4f, 3.1f, 2.7f};
        l.ambient = glm::vec3(0);
        l.clear = {.42f, .48f, .58f, 1};
        gpu::Effects e;
        e.extent = 40;
        e.indirect = e.bounceRadius = 0;
        e.reflections = look.mirror ? 1.f : 0.f;
        e.samples = 1;
        e.rayShadows.enabled = look.rays;
        const glm::vec3 aim(0, look.close && std::string_view(look.model) == "trunk" ? 1.5f : 1.f, 0), eye = aim + glm::normalize(glm::vec3(.25f, look.close ? .1f : .22f, 1)) * look.distance;
        render::ViewInput view{.camera = {eye, glm::normalize(aim - eye), look.close ? .7f : 1.1f, float(width) / height, .05f, 200},
                               .width = width, .height = height, .time = 2,
                               .sampling = look.temporal ? render::Sampling::temporal : render::Sampling::single};
        view.cut = drawn == 0 || (look.cuts && drawn + look.after == FRAMES - 1);
        if (look.shadow) // It falls to the left, and the body stands behind the right edge of the picture.
            view.camera.eye = {-3.6f, 2.2f, 1.2f}, view.camera.forward = glm::normalize(glm::vec3(-.25f, -1, -1.2f));
        if (look.gone || (look.away && drawn >= 8 && drawn < 22))
            view.camera.forward = -view.camera.forward;
        if (look.trick == Trick::none)
            pipeline->draw(view, l, e, place->policy());
        else
            pipeline->draw(view, l, e, Tricks(place->policy(), *this, look.trick));
        const auto s = pipeline->virtualGeometry();
        std::ostringstream text;
        text << R"({"technique":")" << (s.technique == gpu::GeometryTechnique::clusters ? "clusters" : s.technique == gpu::GeometryTechnique::levels ? "levels" : "off")
             << R"(","reason":")" << s.reason << R"(","draws":)" << s.draws << R"(,"triangles":)" << s.triangles
             << R"(,"used":)" << s.used << R"(,"working":)" << s.working << R"(,"missing":)" << s.missing << R"(,"waiting":)" << s.waiting << R"(,"coarser":)" << s.coarser << R"(,"full":)" << (s.full ? "true" : "false");
        if (look.streams)
            text << R"(,"blurred":)" << place->images().waiting;
        if (look.rays)
            text << R"(,"rays":")" << (pipeline->rayShadows().drawn ? "" : pipeline->rayShadows().reason) << '"';
        text << '}';
        shot.state = text.str();
        if (!s.waiting && drawn + 1 == FRAMES)
            for (const auto& file : files)
                --file->frames;
        if (const auto blurred = place->images().waiting; look.streams && (s.waiting || blurred) && drawn + 1 == FRAMES) {
            if (++waited > 12000)
                throw std::runtime_error(shot.name + ": " + std::to_string(s.waiting) + " pieces and the levels of " + std::to_string(blurred) + " images are still on their way");
            return true;
        }
        waited = 0;
        drawn = (drawn + 1) % FRAMES;
        return drawn != 0;
    }
    [[nodiscard]] std::string describe() const {
        std::ostringstream text;
        text << R"({"browser":)" << (chooses ? "false" : "true") << R"(,"shots":[)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << '"';
        text << R"(],"states":{)";
        for (std::size_t i = 0; i < shots.size(); ++i)
            text << (i ? "," : "") << '"' << shots[i].name << "\":" << shots[i].state;
        text << "}}";
        return text.str();
    }
};

// --cost: what a group of bodies costs at 1920 x 1080 and High, from every triangle, from the simpler versions, from
// clusters and from what the renderer chooses. They stand in rows of six, a step apart, and move. The first row is `distance` metres from the camera.
// With `world`, a folder of reference/dense-scene.mjs, they stand in a street whose still objects always come from
// clusters. Each file of a body is then a way of its own: one without clusters draws as it did before.
struct Cost {
    static constexpr unsigned WIDE = 1920, HIGH = 1080;
    fs::path shaders;
    std::string canvas = "#view";
    materials::Environment light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
    std::unique_ptr<stage::Stage> place;
    std::unique_ptr<gpu::Pipeline> pipeline;
    fs::path plate, world;
    int count = 1, drawn = 0;
    std::uint64_t seen = 0; // Triangles that the simpler versions of the bodies have, or the bodies. The renderer chooses by that.
    float distance = 3;
    static constexpr float STREET = 60; // Where the first row stands in the world.
    float turned = 0; // The camera, away from the bodies, in radians.
    bool rays = false; // For the shadows.

    Cost(fs::path programs, fs::path floor, fs::path town, int many, float away) : shaders(std::move(programs)), plate(std::move(floor)), world(std::move(town)), count(many), distance(away) {}
    void spawn(const fs::path& body) {
        place = std::make_unique<stage::Stage>(stage::Budget{.vertexBytes = 2ull << 30, .indexBytes = 1ull << 30}, stage::Skin::gpu);
        const auto load = [&](const fs::path& path, const std::string& name) {
            std::ifstream file(path, std::ios::binary);
            const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
            if (bytes.empty())
                throw std::runtime_error("No file " + path.string());
            return place->load(std::as_bytes(std::span(bytes)), name);
        };
        if (world.empty())
            (void)place->spawn(load(plate, "plate"));
        else { // As dense-scene.hpp reads it.
            std::ifstream text(world / "scene.txt");
            float unused = 0;
            for (int i = 0; i < 15; ++i)
                text >> unused;
            std::size_t kinds = 0, objects = 0, which = 0;
            text >> kinds;
            std::vector<stage::Model> models(std::min<std::size_t>(kinds, 64));
            for (auto& model : models) {
                std::string name;
                text >> name;
                model = load(world / (name + ".pack"), name);
            }
            text >> objects;
            for (glm::vec4 at{}; objects && text >> which >> at.x >> at.y >> at.z >> at.w >> unused; --objects)
                (void)place->spawn(models.at(which), glm::scale(glm::rotate(glm::translate(glm::mat4(1), glm::vec3(at)), at.w, {0, 1, 0}), glm::vec3(unused)));
            if (!text)
                throw std::runtime_error("No scene.txt from reference/dense-scene.mjs in " + world.string());
        }
        const auto model = load(body, "body");
        for (int i = 0; i < count; ++i) {
            const float side = count == 1 ? 0.f : (world.empty() ? .9f : .6f) * (float(i % 6) - 2.5f), back = (world.empty() ? 0 : STREET) - float(i / 6);
            const auto one = place->spawn(model, glm::rotate(glm::translate(glm::mat4(1), {side, 0, back}), .5f * float(i % 5) - 1, {0, 1, 0}));
            (void)place->play(one, 0, true, 0);
        }
    }
    void open(Draws draws, const fs::path& body) {
        static const auto usual = gpu::clusters::Worth::from;
        gpu::clusters::Worth::from = draws == Draws::clusters ? 0 : usual;
        gpu::clusters::Worth::chooses = true; // The rule is what this measures, in a browser too.
        pipeline = nullptr;
        spawn(body);
        drawn = 0;
        place->detail(draws == Draws::triangles ? 0.f : 1.f);
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .environment = &light};
        q.temporalScale = gpu::TemporalScale::native;
        q.sunCascades = 4, q.pageSize = 1024, q.sunDistance = 80;
        q.virtualGeometry = draws == Draws::levels || draws == Draws::triangles ? 0 : world.empty() ? 256 : 1024;
        q.occlusionCulling = true;
        q.rayShadows = rays;
        q.skinning = place->skinning();
#ifdef ENGINE_STUDIO_BENCHMARK
        q.benchmark = true;
#endif
        pipeline = std::make_unique<gpu::Pipeline>(place->scene(), gpu::Config{.width = WIDE, .height = HIGH, .shaderDirectory = shaders, .canvas = canvas.c_str(), .repeatable = true}, q);
    }
    void frame() {
        (void)place->update(1 / 60.f);
        (void)place->sync(*pipeline);
        gpu::Lighting l;
        l.direction = glm::normalize(glm::vec3(.45f, .62f, .35f));
        l.radiance = {3.4f, 3.1f, 2.7f};
        l.ambient = glm::vec3(0);
        l.clear = {.42f, .48f, .58f, 1};
        gpu::Effects e;
        e.extent = 80;
        e.indirect = e.bounceRadius = e.reflections = 0;
        e.samples = 1;
        e.rayShadows.enabled = rays;
        const float street = world.empty() ? 0 : STREET;
        const glm::vec3 eye(0, 1.7f, street + distance), aim(0, .9f, street - .5f * float((count - 1) / 6));
        const glm::vec3 ahead = glm::mat3(glm::rotate(glm::mat4(1), turned, {0, 1, 0})) * glm::normalize(aim - eye);
        render::ViewInput view{.camera = {eye, ahead, distance > 10 ? .5f : 1.1f, float(WIDE) / HIGH, .05f, 200},
                               .width = WIDE, .height = HIGH, .time = float(drawn) / 60, .sampling = render::Sampling::temporal};
        view.cut = drawn++ == 0;
        const auto policy = place->policy();
        pipeline->draw(view, l, e, policy);
        const auto& scene = place->scene();
        seen = 0;
        for (unsigned id = scene.deform.firstDraw; id < scene.draws.size(); ++id) {
            render::DrawStyle style{};
            policy.configure(id, scene.materials[scene.draws[id].material], style);
            seen += (style.indexCount ? style.indexCount : scene.draws[id].indexCount) / 3;
        }
    }
    [[nodiscard]] std::string state() const {
        const auto s = pipeline->virtualGeometry();
        std::ostringstream text;
        text << seen << " in view, " << s.draws << " bodies' parts from clusters, " << s.reason << (s.reason.empty() ? "" : ", ") << s.triangles << " triangles with nothing left out, " << s.waiting << " waiting" << (s.full ? ", FULL" : "");
        if (rays)
            text << ", " << (pipeline->rayShadows().drawn ? "rays, " + std::to_string(pipeline->rayShadows().bytes >> 20) + " MiB of trees" : pipeline->rayShadows().reason);
        return text.str();
    }
};
} // namespace

#ifdef __EMSCRIPTEN__
namespace {
std::unique_ptr<Cost> cost;
std::unique_ptr<Check> check;
std::string text;
Check& open() {
    if (!check)
        check = std::make_unique<Check>("/shaders", "/bodies", false, fs::exists("/other.rig") ? "/other.rig" : "");
    return *check;
}
} // namespace
extern "C" EMSCRIPTEN_KEEPALIVE int drawBodies(int shot) try {
    return open().draw(std::size_t(shot)) ? 2 : 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
// A group of bodies, then one of its ways to draw with one of the page's files, then its frames. See Cost.
extern "C" EMSCRIPTEN_KEEPALIVE int costGroup(int count, float distance) try {
    cost = nullptr;
    cost = std::make_unique<Cost>("/shaders", "/bodies/plate.pack", fs::exists("/world") ? "/world" : "", count, distance);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE int costOpen(int draws, int file) try {
    const auto other = "/other" + std::to_string(file) + ".rig";
    cost->open(Draws(draws), fs::exists(other) ? other : "/bodies/star.rig");
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE int costFrame() try {
    cost->frame();
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* costState() {
    text = cost->state();
    return text.c_str();
}
extern "C" EMSCRIPTEN_KEEPALIVE const char* bodiesLog() {
    text = open().describe();
    return text.c_str();
}
#else
int main(int argc, char** argv) try {
    std::vector<std::string_view> args(argv + 1, argv + argc);
    const bool debug = std::erase(args, "--debug") > 0;
    std::vector<std::string> rigs;
    std::string world;
    const auto take = [&](std::string_view name, auto use) {
        for (auto at = std::ranges::find(args, name); at != args.end() && at + 1 != args.end(); at = std::ranges::find(args, name)) {
            use(std::string(*(at + 1)));
            args.erase(at, at + 2);
        }
    };
    std::string only;
    take("--rig", [&](std::string file) { rigs.push_back(std::move(file)); });
    take("--only", [&](std::string name) { only = std::move(name); });
#ifdef ENGINE_STUDIO_BENCHMARK
    // In a build with -DKIT_CHECK_COST=ON: --cost <bodies> <metres> [--rig <file>]... [--world <folder>]. Each way to
    // draw twice, in turns.
    // --ways names some of them.
    // --arrive <bodies> <metres> [--rig <file>]: the camera turns to the bodies. The worst frame from there on, for the
    // processor and for the graphics card, with simpler versions and with what the renderer chooses.
    std::string some;
    take("--world", [&](std::string folder) { world = std::move(folder); });
    take("--ways", [&](std::string names) { some = std::move(names); });
    if (args.size() == 3 && args[0] == "--arrive") {
        const fs::path root = fs::absolute(argv[0]).parent_path();
        Cost cost(root / "shaders", root / "bodies/plate.pack", world, std::stoi(std::string(args[1])), std::stof(std::string(args[2])));
        costcheck::Busy busy;
        std::cout << std::fixed << std::setprecision(2);
        for (int half = 0; half < 6; ++half) {
            const bool rule = half % 2;
            cost.open(rule ? Draws::rule : Draws::levels, rigs.empty() ? (root / "bodies/star.rig").string() : rigs[0]);
            constexpr int before = 90, turning = 12, frames = 240;
            std::array<double, 2> worst{};
            std::array<int, 2> when{};
            int began = -1;
            std::vector<double> steady;
            for (int i = -before; i < frames; ++i) {
                cost.turned = i < 0 ? glm::pi<float>() : glm::pi<float>() * std::max(0.f, 1 - float(i + 1) / turning);
                const auto from = std::chrono::steady_clock::now();
                cost.frame();
                const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
                cost.pipeline->benchmarkWait();
                const std::array sample{took, cost.pipeline->benchmarkSample().gpuMs};
                if (i >= 0)
                    for (std::size_t k = 0; k < 2; ++k)
                        if (sample[k] > worst[k])
                            worst[k] = sample[k], when[k] = i;
                if (i >= frames - 60)
                    steady.push_back(took);
                if (began < 0 && cost.pipeline->virtualGeometry().draws)
                    began = i;
                busy();
            }
            std::ranges::sort(steady);
            std::cout << "ARRIVE " << args[1] << ' ' << (rule ? "rule" : "levels") << " worst frame " << worst[0] << " ms on the processor at " << when[0] << ", " << worst[1]
                      << " ms on the card at " << when[1] << ", then " << steady[steady.size() / 2] << " ms. Clusters from " << began << " | " << cost.state() << " | " << cost.pipeline->adapter() << std::endl;
        }
        return 0;
    }
    if (args.size() == 3 && args[0] == "--cost") {
        const fs::path root = fs::absolute(argv[0]).parent_path();
        if (rigs.empty())
            rigs.push_back((root / "bodies/star.rig").string());
        struct Way {
            Draws draws;
            std::string name, rig;
            bool rays = false;
        };
        std::vector<Way> ways;
        if (world.empty())
            ways = {{Draws::triangles, "triangles", rigs[0]}, {Draws::levels, "levels", rigs[0]}, {Draws::clusters, "clusters", rigs[0]}, {Draws::rule, "rule", rigs[0]}};
        if (some.contains("-rays")) // Only when --ways names them.
            ways.insert(ways.end(), {{Draws::levels, "levels-rays", rigs[0], true}, {Draws::clusters, "clusters-rays", rigs[0], true}});
        else
            for (const auto& file : rigs)
                ways.push_back({Draws::rule, fs::path(file).stem().string(), file});
        if (!some.empty())
            std::erase_if(ways, [&](const Way& way) { return !("," + some + ",").contains("," + way.name + ","); });
        Cost cost(root / "shaders", root / "bodies/plate.pack", world, std::stoi(std::string(args[1])), std::stof(std::string(args[2])));
        costcheck::Busy busy;
        std::cout << std::fixed << std::setprecision(2);
        for (int half = 0; half < 2; ++half, std::ranges::reverse(ways)) // The other way round, so that no way always comes first.
            for (const auto& [draws, name, file, rays] : ways) {
                cost.rays = rays;
                cost.open(draws, file);
                std::vector<double> whole, light, scene, sent;
                for (int i = world.empty() ? -20 : -60; i < 60; ++i) {
                    const auto from = std::chrono::steady_clock::now();
                    cost.frame();
                    const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
                    cost.pipeline->benchmarkWait();
                    if (i >= 0) {
                        const auto sample = cost.pipeline->benchmarkSample();
                        whole.push_back(sample.gpuMs), light.push_back(sample.lightMs), scene.push_back(sample.sceneMs), sent.push_back(took);
                    }
                    busy();
                }
                const auto part = [](std::vector<double>& list, double share) {
                    std::ranges::sort(list);
                    return list[std::size_t(share * double(list.size() - 1))];
                };
                std::cout << "COST " << args[1] << ' ' << args[2] << ' ' << name << ' ' << half << ' ' << part(whole, .5) << ' ' << part(whole, .95) << ' ' << part(light, .5) << ' ' << part(scene, .5) << ' '
                          << part(sent, .5) << ' ' << part(sent, .95) << " | " << cost.state() << " | " << cost.pipeline->adapter() << std::endl;
            }
        return 0;
    }
#endif
    if (args.size() != 1 || args[0].starts_with("--"))
        throw std::runtime_error("Usage: kit-check-bodies <new folder> [--debug] [--rig <file>] [--only <shots>]");
    const fs::path out(args[0]), root = fs::absolute(argv[0]).parent_path();
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh folder");
    Check check(root / "shaders", root / "bodies", debug, rigs.empty() ? "" : rigs[0]);
    std::erase_if(check.shots, [&](const Shot& shot) { return !shot.name.starts_with(only); });
    for (std::size_t i = 0; i < check.shots.size(); ++i) {
        while (check.draw(i)) {
        }
        check.pipeline->capture(out / (check.shots[i].name + ".png"));
    }
    std::ofstream(out / "bodies.json") << check.describe();
    std::cout << "bodies " << check.shots.size() << " shots " << check.pipeline->adapter() << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
