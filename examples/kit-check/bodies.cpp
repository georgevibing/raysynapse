// SPDX-License-Identifier: MIT
// Posed bodies that Quality::virtualGeometry draws from clusters, on both players (docs/virtual-geometry.md). A trunk
// with cut-out leaves and a star (body-models.mjs) must look as they do with every triangle, at rest and while they
// move. Where clusters cannot draw a body its triangles do, and the state says why. bodies.mjs compares the frames.
//   kit-check-bodies <new folder> [--debug] [--rig <file>] [--only <shots>]
// --only draws the shots whose names start so. --rig draws another model in the place of the trunk, to look at. Its frames have no limits. bodies.mjs --cost times a
// group of bodies instead.
#include <raysynapse/assets/pages.hpp>
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/stage/stage.hpp>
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
#elif defined(RAYSYNAPSE_STUDIO_BENCHMARK)
#include "busy.hpp"
#include <chrono>
#include <iomanip>
#endif

namespace {
using namespace raysynapse;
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
    int more = 0; // Number of bodies added in frame 8, of a model that is new to the stage.
    unsigned most = 256; // Quality::virtualGeometry.
    Trick trick = Trick::none;
    // So few bodies come from simpler versions, unless `few` is false. After `few` ends or begins, the picture is of
    // the frame so many later.
    bool few = false;
    int after = -1;
    bool cuts = false; // The camera cuts in the frame in which `few` changes.
    bool front = false; // The second model stands nearer to the camera.
    bool gone = false;  // The camera looks the other way.
    bool mirror = false, glass = false; // The ground reflects. A half-clear sheet stands before the body.
    unsigned samples = 1; // Quality::sceneSamples.
    // Shadows from rays. The body takes another pose in the last frame alone. The camera sees only its shadow.
    bool rays = false, leaps = false, shadow = false; // `leaps` goes with `moves` as well.
    gpu::DiffuseLight bounce = gpu::DiffuseLight::off;
    bool rests = false; // Half of the frames show no shadow, up to the last one.
    bool streams = false; // Clusters come from files while it draws. The shot ends when all are there.
    // Quality::bakedLight. The ground has values for its vertices, and each body has one that changes in every frame, as
    // if it walked out of a dark room. The others are what draws beside it.
    bool baked = false;
    bool outlined = false, host = false, lobed = false, opens = false, contact = false, keeps = false;
    bool dressed = false; // One host shader keeps the cloth of its material. Another could move its vertices, so it draws from triangles.
    bool sees = false; // The host shader looks behind its surface.
    bool lamps = false; // The lamps of `baked` where nothing is baked.
    bool rises = false; // The sun grows brighter in every frame.
    int beside = 0; // A render target looks from elsewhere. 1 keeps the window, 2 shows the target.
    int comes = 0; // With `beside`: in the last frame alone the window (1) or the target (2) sees the body from close by.
};
struct Shot {
    std::string name;
    Look look;
    Draws draws;
    std::string state = "null";
    int from = 0;    // A shot that goes on after the frames of the one before it, with a cut, for refused.mjs.
    int without = 0; // Frames without clusters.
};

// The baked light of a body, `out` of a dark room: 0 inside and 1 outside.
void walk(render::DrawStyle& style, float out) {
    style.baked = render::bakeLight(glm::mix(glm::vec3(.01f, .01f, .02f), glm::vec3(.5f, .42f, .3f), out), .02f + .98f * out, {out, 1 - out, 1, 1});
    style.bakedLean = {.bounce = {.9f * out, .4f, 0}, .sky = {0, .9f * (1 - out), .3f}};
}
struct Walk : stage::Policy {
    float time; // From 0 to 1. The light changes most towards the end, where the pictures are taken.
    unsigned firstBody;
    Walk(const stage::Policy& of, const render::Scene& scene, float at) : Policy(of), time(at), firstBody(scene.deform.firstDraw) {}
    void configure(unsigned id, const render::Material& material, render::DrawStyle& style) const {
        Policy::configure(id, material, style);
        if (id >= firstBody) { // Without simpler versions a body has no joints here.
            const float t = glm::clamp(time - .05f * float((id - firstBody) % 5), 0.f, 1.f);
            walk(style, t * t * t);
        }
    }
};
// Values for the vertices of what stands still, brighter to one side.
void bakeGround(render::Scene& scene) {
    scene.baked.assign(std::min(scene.vertices.size(), std::size_t(scene.deform.firstVertex)), {});
    for (std::size_t i = 0; i < scene.baked.size(); ++i) {
        const float light = .5f + .5f * std::sin(.8f * scene.vertices[i].position.x + .5f * scene.vertices[i].position.z);
        scene.baked[i] = render::bakeLight(glm::vec3(.2f, .15f, .1f) * light, .2f + .8f * light, {light, 1, 1, 1});
    }
}
// A lamp whose shadows are baked, and one that no body stands in the way of.
std::array<render::lights::Light, 2> lamps(bool baked = true) {
    std::array<render::lights::Light, 2> out;
    out[0].position = {1.5f, 2.4f, 1.6f}, out[0].range = 12, out[0].intensity = {9, 6, 3}, out[0].bakedLamp = baked ? 0 : -1;
    out[1].position = {-2, 2, 1}, out[1].range = 12, out[1].intensity = {1, 2, 4};
    return out;
}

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
    bool clusterLayer = false;
    materials::Environment light = materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<stage::Stage> place;
    std::vector<stage::Object> bodies;
    std::vector<std::shared_ptr<Late>> files; // Of the models that stream.
    std::vector<Shot> shots;
    std::vector<std::vector<glm::mat4>> before; // The matrices of every draw a frame ago, for Trick::late.
    int drawn = 0, waited = 0;
    const std::uint64_t usual = gpu::clusters::Worth::from; // Triangles from which bodies come from clusters.
    static constexpr int FRAMES = 24;
#ifdef __EMSCRIPTEN__
    static constexpr int LATER = 3; // Frames until a browser says that it has the memory.
#else
    static constexpr int LATER = 0;
#endif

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
            if (name == "near" || name == "more")
                shots.push_back({.name = name + "-on", .look = look, .draws = Draws::clusters, .from = FRAMES});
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
        add("more", {.distance = 9, .error = 1, .moves = true, .more = 40}, true);
        // Vertices that nobody reads are not posed. They have to be there, with their motion, as soon as somebody does.
        add("back", {.error = 1, .moves = true, .away = true}, true);
        add("steps", {.error = 1, .moves = true, .steps = true}, true);
        // Beside other techniques that draw the body, or over it.
        add("mirror", {.error = 1, .moves = true, .mirror = true}, true);
        add("glass", {.error = 1, .moves = true, .glass = true}, true);
        add("samples", {.error = 1, .moves = true, .temporal = false, .samples = 4}, true);
        // Rays have trees of their own, whatever the camera and the shadow maps draw: every triangle of a body that is large in the
        // picture, and a simpler version of one that is not.
        add("rays", {.error = 1, .moves = true, .rays = true}, true);
        add("rays-leap", {.error = 1, .temporal = false, .rays = true, .leaps = true}, true);
        add("rays-far", {.distance = 5, .error = 1, .moves = true, .rays = true}, true);
        add("rays-far-leap", {.distance = 5, .error = 1, .temporal = false, .rays = true, .leaps = true}, true);
        add("rays-shadow", {.error = 1, .temporal = false, .low = true, .rays = true, .leaps = true, .shadow = true}, true);
        // Two views in a frame. The target draws first. Where the window then comes close, it builds the tree anew that the target
        // has just traced.
        add("rays-beside", {.distance = 5, .error = 1, .moves = true, .rays = true, .beside = 1, .comes = 1}, true);
        add("rays-beside-shown", {.distance = 5, .error = 1, .moves = true, .rays = true, .beside = 2, .comes = 1}, true);
        add("rays-target", {.distance = 5, .error = 1, .moves = true, .rays = true, .beside = 1, .comes = 2}, true);
        add("rays-target-shown", {.distance = 5, .error = 1, .moves = true, .rays = true, .beside = 2, .comes = 2}, true);
        // Only its shadow is in view, from the pose of this very frame.
        const Look behind{.moves = true, .temporal = false, .low = true, .leaps = true, .shadow = true};
        add("behind", behind, true);
        // Probe light leaves the vertices alone. The other bounce light reads those of every body, so its shadow comes from them too.
        for (const auto& [name, light] : {std::pair{"behind-probes", gpu::DiffuseLight::probes}, std::pair{"behind-enhanced", gpu::DiffuseLight::enhanced}}) {
            auto look = behind;
            look.bounce = light;
            add(name, look, true);
        }
        auto lit = behind; // Baked light changes nothing about who casts.
        lit.baked = true;
        add("behind-lit", lit, true);
#ifndef __EMSCRIPTEN__ // The page has no files beside it.
        // From an empty store, so that the pool grows in the middle of a frame.
        add("stream", {.second = "stump", .error = 1, .temporal = false, .streams = true}, true);
#endif
        // The edge between a body and its shadow.
        add("edge", {.distance = .7f, .error = 1, .temporal = false, .close = true, .low = true}, true);
        add("edge-moving", {.distance = .7f, .error = 1, .moves = true, .close = true, .low = true}, true);
        add("edge-star", {.model = "star", .distance = .8f, .error = 1, .temporal = false, .close = true, .low = true}, true);
        add("edge-star-moving", {.model = "star", .distance = .8f, .error = 1, .moves = true, .close = true, .low = true}, true);
        for (int i = 0; i < 12; ++i) // Away from the camera, so that both change their detail on the way.
            add("walk-" + std::to_string(i), {.model = i % 2 ? "star" : "trunk", .distance = 1.2f * std::pow(1.19f, float(i)), .error = 1, .temporal = false, .low = true}, true);
        add("star-near", {.model = "star", .error = 1, .moves = true}, true);
        // The star with and without baked light in one frame of its own, with light that rises over a history, and at next to no error.
        add("star-raw", {.model = "star", .error = 1, .moves = true, .temporal = false, .lamps = true}, true);
        add("star-rise", {.model = "star", .error = 1, .moves = true, .lamps = true, .rises = true}, true);
        add("lit-raw", {.model = "star", .error = 1, .moves = true, .temporal = false, .baked = true}, true);
        add("lit-fine", {.model = "star", .moves = true, .baked = true});
        // Baked light, alone and beside what it has to work with.
        add("lit", {.error = 1, .moves = true, .baked = true}, true);
        add("lit-sharp", {.error = 1, .temporal = false, .baked = true}, true);
        add("lit-samples", {.error = 1, .moves = true, .temporal = false, .samples = 4, .baked = true}, true);
        add("lit-cpu", {.error = 1, .gpu = false, .moves = true, .baked = true}, true);
        add("lit-many", {.distance = 5, .error = 1, .moves = true, .bodies = 12, .baked = true}, true);
        add("lit-star", {.model = "star", .second = "stump", .error = 1, .moves = true, .baked = true}, true);
        add("lit-outline", {.distance = 3, .error = 1, .moves = true, .bodies = 3, .baked = true, .outlined = true}, true);
        add("lit-host", {.error = 1, .moves = true, .baked = true, .host = true}, true);
        add("lit-kept", {.error = 1, .moves = true, .baked = true, .dressed = true}, true);
        add("lit-behind", {.error = 1, .moves = true, .baked = true, .sees = true}, true);
        add("lit-lobes", {.error = 1, .moves = true, .baked = true, .lobed = true}, true);
        add("lit-cutaway", {.error = 1, .moves = true, .baked = true, .opens = true}, true);
        add("lit-contact", {.error = 1, .moves = true, .low = true, .baked = true, .contact = true}, true);
        add("lit-keeps", {.second = "stump", .error = 1, .moves = true, .baked = true, .keeps = true}, true);
        add("lit-mirror", {.error = 1, .moves = true, .mirror = true, .baked = true}, true);
        add("lit-rays", {.error = 1, .moves = true, .rays = true, .baked = true}, true);
        add("lit-beside", {.error = 1, .moves = true, .baked = true, .beside = 1}, true);
        add("lit-shown", {.error = 1, .moves = true, .baked = true, .beside = 2}, true);
        add("lit-small", {.error = 1, .moves = true, .most = 1, .baked = true}, true);
        // The rule that chooses between clusters and simpler versions, and the frames in which it changes its mind.
        add("few", {.error = 1, .moves = true, .few = true}, true);
        add("beside", {.second = "stump", .distance = 3, .error = 1, .moves = true, .few = true}, true);
        // Two views in one frame, each with its own pieces and motion.
        add("window", {.distance = 3, .error = 1, .moves = true, .beside = 1}, true);
        add("target", {.distance = 3, .error = 1, .moves = true, .beside = 2}, true);
        for (int i = 0; i < 4 + LATER; ++i)
            add("begin-" + std::to_string(i), {.error = 1, .moves = true, .few = false, .after = i}, true);
        for (int i = 0; i < 3; ++i)
            add("end-" + std::to_string(i), {.error = 1, .moves = true, .few = true, .after = i}, true);
        for (int i = 0; i < 3 + LATER; ++i)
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
        shots.push_back({"behind-late", behind, Draws::clusters});
        shots.back().look.trick = Trick::late;
        // The first shadow after frames without any has the pose of its own frame.
        shots.push_back({"behind-rests", behind, Draws::clusters});
        shots.back().look.rests = true;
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
        for (auto& material : place->materials(body)) {
            if (look.host)
                material.shader = 0, material.parameters.x = .5f;
            if (look.lobed)
                material.lobes.specular = .5f;
            if (look.sees)
                material.shader = 0, material.parameters = {1, .6f, .6f, 0};
            if (look.dressed) {
                const bool first = &material == &place->materials(body).front();
                material.shader = first ? 0 : 1, material.parameters = {1, 1, 1, 0};
                if (first)
                    material.lobes.sheenColour = {.5f, .6f, .3f}, material.lobes.sheenRoughness = .4f;
                else
                    material.displacement = .01f; // What its shader could move at most.
            }
        }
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
        if (look.outlined)
            (void)place->outline(bodies.front(), 1);
        if (look.opens)
            (void)place->cutaway(bodies.front(), true);
        (void)place->update(.31f + (look.moves ? 0.f : float(FRAMES) / 60));
        if (look.baked)
            bakeGround(place->scene());
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .environment = &light};
        if (look.temporal)
            q.temporalScale = gpu::TemporalScale::native;
        q.sunCascades = 3, q.pageSize = 512, q.sunDistance = 40;
        q.virtualGeometry = shot.draws == Draws::clusters ? look.most : 0;
        q.sceneSamples = look.samples;
        q.rayShadows = look.rays;
        q.diffuseGrid = look.bounce != gpu::DiffuseLight::off;
        static const gpu::ReflectionPlane ground{{0, 0, 0}, {0, 1, 0}, {1, 0, 0}, {12, 12}, .5f};
        if (look.mirror)
            q.screenReflections = true, q.reflectionPlanes = {&ground, 1};
        q.bakedLight = look.baked;
        q.lobes = look.lobed || look.dressed;
        q.movingShadows = look.keeps;
        q.contactShadows = look.contact;
        q.outlineSamples = look.outlined;
        if (look.dressed)
            q.shaders = {"kept", "kept_behind"};
        if (look.sees)
            q.shaders = {"kept_seen"};
        if (look.host)
            q.shaders = {"plain"};
        q.skinning = place->skinning();
        place->detail(shot.draws == Draws::triangles && look.trick == Trick::none ? 0.f : look.error);
        pipeline = std::make_unique<gpu::Pipeline>(
            place->scene(), gpu::Config{.width = width, .height = height, .shaderDirectory = shaders, .canvas = canvas.c_str(), .debug = debug, .repeatable = true}, q);
        if (look.baked || look.lamps)
            pipeline->setLights(lamps(look.baked));
        const gpu::RenderTarget shape{.width = width, .height = height, .clearHint = {0, 0, 0, 1}};
        if (look.beside)
            pipeline->setTargets({&shape, 1});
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
        if (!drawn) {
            if (!shot.from)
                begin(shot);
            drawn = shot.from;
        }
        if (look.more && drawn == 8) {
            const auto star = load("star.rig");
            for (int i = 0; i < look.more; ++i) {
                bodies.push_back(place->spawn(star, glm::scale(glm::translate(glm::mat4(1), {.8f * float(i % 10) - 3.6f, 0, -1.2f - 1.5f * float(i / 10)}), glm::vec3(.6f))));
                (void)place->play(bodies.back(), 0, true, 0);
            }
        }
        if (look.trick == Trick::late)
            remember();
        (void)place->update(look.leaps && drawn + 1 == FRAMES ? .4f : look.moves ? 1 / 60.f : 0.f);
        if (look.steps && shot.draws != Draws::triangles)
            place->detail(look.error * std::array{3.f, 1.f, .3f, 3.f, 1.f}[std::size_t(drawn / 5)]);
        (void)place->sync(*pipeline);
        gpu::Lighting l;
        l.direction = glm::normalize(look.low ? glm::vec3(.9f, .32f, .35f) : glm::vec3(.45f, .62f, .35f));
        l.radiance = {3.4f, 3.1f, 2.7f};
        if (look.rises)
            l.radiance *= .1f + .9f * std::pow(float(drawn) / FRAMES, 3.f);
        l.ambient = glm::vec3(0);
        l.clear = {.42f, .48f, .58f, 1};
        gpu::Effects e;
        e.extent = 40;
        e.indirect = e.bounceRadius = 0;
        e.reflections = look.mirror ? 1.f : 0.f;
        e.samples = 1;
        if (clusterLayer)
            e.finish.layer = gpu::PictureLayer::clusters;
        e.rayShadows.enabled = look.rays;
        e.contactShadows.enabled = look.contact;
        if (look.outlined)
            e.outlines[0] = {.line = {1, .5f, .1f, 1}, .width = 3};
        if (look.opens)
            e.cutaways[0] = {.position = {-.25f, .8f, -1}, .radius = .3f, .margin = .1f}; // Behind the body.
        e.shadows = !look.rests || drawn < FRAMES / 2 || drawn + 1 == FRAMES;
        if (look.bounce != gpu::DiffuseLight::off)
            e.indirect = 1, e.diffuseLight = look.bounce;
        const glm::vec3 aim(0, look.close && std::string_view(look.model) == "trunk" ? 1.5f : 1.f, 0), eye = aim + glm::normalize(glm::vec3(.25f, look.close ? .1f : .22f, 1)) * look.distance;
        render::ViewInput view{.camera = {eye, glm::normalize(aim - eye), look.close ? .7f : 1.1f, float(width) / height, .05f, 200},
                               .width = width, .height = height, .time = 2,
                               .sampling = look.temporal ? render::Sampling::temporal : render::Sampling::single};
        view.cut = drawn == shot.from || (look.cuts && drawn + look.after == FRAMES - 1);
        if (look.shadow) // It falls to the left, and the body stands behind the right edge of the picture.
            view.camera.eye = {-3.6f, 2.2f, 1.2f}, view.camera.forward = glm::normalize(glm::vec3(-.25f, -1, -1.2f));
        if (look.gone || (look.away && drawn >= 8 && drawn < 22))
            view.camera.forward = -view.camera.forward;
        const auto trees = pipeline->rayShadows().triangles; // After the last frame.
        const bool shown = look.beside == 2;
        if (shown && !drawn) {
            gpu::Hud hud;
            hud.target(0, {0, 0, float(width), float(height)});
            pipeline->setHud(hud);
        }
        if (look.comes) {
            auto close = view;
            if (drawn + 1 == FRAMES)
                close.camera.eye = aim + (eye - aim) * (1.9f / look.distance);
            pipeline->renderTo(0, look.comes == 2 ? close : view, l, e, place->policy());
            pipeline->draw(look.comes == 1 ? close : view, l, e, place->policy());
        } else if (look.baked || look.beside) {
            auto away = view;
            away.camera.eye = aim + glm::vec3(-1.6f, .5f, 1.1f), away.camera.forward = glm::normalize(aim - away.camera.eye);
            const auto both = [&](const auto& policy) {
                if (look.beside)
                    pipeline->renderTo(0, shown ? view : away, l, e, policy);
                pipeline->draw(shown ? away : view, l, e, policy);
            };
            if (look.baked)
                both(Walk(place->policy(), place->scene(), float(drawn) / FRAMES));
            else
                both(place->policy());
        } else if (look.trick == Trick::none) {
            pipeline->draw(view, l, e, place->policy());
        } else {
            pipeline->draw(view, l, e, Tricks(place->policy(), *this, look.trick));
        }
        const auto s = shown && !look.comes ? pipeline->virtualGeometry(0) : pipeline->virtualGeometry();
        shot.without += s.technique != gpu::GeometryTechnique::clusters;
        std::ostringstream text;
        text << R"({"technique":")" << (s.technique == gpu::GeometryTechnique::clusters ? "clusters" : s.technique == gpu::GeometryTechnique::levels ? "levels" : "off")
             << R"(","reason":")" << s.reason << R"(","draws":)" << s.draws << R"(,"triangles":)" << s.triangles
             << R"(,"used":)" << s.used << R"(,"working":)" << s.working << R"(,"missing":)" << s.missing << R"(,"waiting":)" << s.waiting << R"(,"coarser":)" << s.coarser << R"(,"full":)" << (s.full ? "true" : "false")
             << R"(,"culling":")" << pipeline->occlusionCulling().reason << R"(","without":)" << shot.without;
        if (look.streams)
            text << R"(,"blurred":)" << place->images().waiting;
        if (look.rays)
            text << R"(,"rays":")" << (pipeline->rayShadows().drawn ? "" : pipeline->rayShadows().reason) << R"(","trees":)" << pipeline->rayShadows().triangles << R"(,"before":)" << trees;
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
        if (++drawn == (shot.from ? shot.from + 64 : FRAMES))
            drawn = 0;
        return drawn != 0;
    }
    [[nodiscard]] std::string describe() const {
        std::ostringstream text;
#ifdef __EMSCRIPTEN__
        text << R"({"browser":true,"shots":[)";
#else
        text << R"({"browser":false,"shots":[)";
#endif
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
    bool baked = false; // Quality::bakedLight, as in Look::baked.
    glm::uvec2 feed{}; // A render target of this size shows the same view in a corner of the window. See refused.mjs.
    glm::uvec2 window{WIDE, HIGH};
    std::shared_ptr<render::GlyphSheet> white; // Of this pipeline. Its pixels go to the graphics card once.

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
    // `game`: a browser compiles in the background, as in a game.
    void open(Draws draws, const fs::path& body, bool game = false) {
        static const auto usual = gpu::clusters::Worth::from;
        gpu::clusters::Worth::from = draws == Draws::clusters ? 0 : usual;
        pipeline = nullptr;
        spawn(body);
        drawn = 0, window = {WIDE, HIGH}, white = nullptr;
        place->detail(draws == Draws::triangles ? 0.f : 1.f);
        gpu::Quality q{.shadowResolution = 128, .photometric = true, .environment = &light};
        q.temporalScale = gpu::TemporalScale::native;
        q.sunCascades = 4, q.pageSize = 1024, q.sunDistance = 80;
        q.virtualGeometry = draws == Draws::levels || draws == Draws::triangles ? 0 : world.empty() ? 256 : 1024;
        q.occlusionCulling = true;
        q.rayShadows = rays;
        q.bakedLight = baked;
        if (baked && world.empty())
            bakeGround(place->scene());
        q.skinning = place->skinning();
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        q.benchmark = true;
#endif
        pipeline = std::make_unique<gpu::Pipeline>(place->scene(), gpu::Config{.width = WIDE, .height = HIGH, .shaderDirectory = shaders, .canvas = canvas.c_str(), .repeatable = !game}, q);
        if (baked)
            pipeline->setLights(lamps());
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
        render::ViewInput view{.camera = {eye, ahead, distance > 10 ? .5f : 1.1f, float(window.x) / float(window.y), .05f, 200},
                               .width = window.x, .height = window.y, .time = float(drawn) / 60, .sampling = render::Sampling::temporal};
        view.cut = drawn++ == 0;
        const auto policy = place->policy();
        const auto& scene = place->scene();
        if (feed.x) {
            auto beside = view;
            beside.width = feed.x, beside.height = feed.y;
            pipeline->renderTo(0, beside, l, e, policy);
        }
        const auto draw = [&](const auto& with) {
            pipeline->draw(view, l, e, with);
            seen = 0;
            for (unsigned id = scene.deform.firstDraw; id < scene.draws.size(); ++id) {
                render::DrawStyle style{};
                with.configure(id, scene.materials[scene.draws[id].material], style); // The one that drew knows the view.
                seen += (style.indexCount ? style.indexCount : scene.draws[id].indexCount) / 3;
            }
        };
        if (baked)
            draw(Walk(policy, scene, float(drawn % 60) / 60));
        else
            draw(policy);
    }
    void show(glm::uvec2 size) {
        feed = size;
        gpu::Hud hud;
        pipeline->setHud(hud);
        const gpu::RenderTarget shape{.width = size.x, .height = size.y};
        pipeline->setTargets({&shape, size.x ? 1u : 0u});
        if (size.x)
            hud.target(0, {64, 64, 480, 270});
        pipeline->setHud(hud);
    }
    // Another size of the window, with a white glyph in its upper right part.
    void resize(glm::uvec2 size) {
        window = size;
        if (!white) {
            white = std::make_shared<render::GlyphSheet>();
            white->size = render::GlyphSheet::minSize;
            white->coverage.assign(std::size_t(white->size) * white->size, 255);
        }
        const render::GlyphQuad mark{glm::vec4(.9f, .1f, .05f, .1f) * glm::vec4(size, size), {0, 0, 1, 1}};
        gpu::Hud hud;
        hud.glyphs(white, {&mark, 1}, {});
        pipeline->setHud(hud);
        pipeline->resize(size.x, size.y);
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
extern "C" EMSCRIPTEN_KEEPALIVE int costOpen(int draws, int file, int baked, int game) try {
    cost->baked = baked;
    const auto other = "/other" + std::to_string(file) + ".rig";
    cost->open(Draws(draws), fs::exists(other) ? other : "/bodies/star.rig", game);
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE void costTurn(float away) { cost->turned = away; }
// Shadow pages of another size, and what the pipeline says of them. See refused.mjs.
extern "C" EMSCRIPTEN_KEEPALIVE int costPages(int side) try {
    cost->pipeline->selectRaster(cost->pipeline->rasterProfile(), 4, 80, unsigned(side));
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE double costPageBytes() { return double(cost->pipeline->rasterStorage().pages); }
extern "C" EMSCRIPTEN_KEEPALIVE const char* costReason() {
    text = cost->pipeline->output().imagesReason;
    return text.c_str();
}
// Another render target, or none, and the bytes of the one that is there. See refused.mjs.
extern "C" EMSCRIPTEN_KEEPALIVE int costTarget(int width, int height) try {
    cost->show({width, height});
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE double costTargetBytes() { return double(cost->pipeline->targetStorage(0)); }
// Another size of the window, and the size at which its scene draws. See refused.mjs.
extern "C" EMSCRIPTEN_KEEPALIVE int costResize(int width, int height) try {
    cost->resize({width, height});
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE int costWidth() { return int(cost->pipeline->output().width); }
// How the last view was resolved, the bytes of its finer history and how many frames it goes on from.
extern "C" EMSCRIPTEN_KEEPALIVE const char* costTemporal() {
    const auto state = cost->pipeline->temporalState();
    text = std::array{"single", "stock", "shared", "supersampled"}[std::size_t(state.technique)];
    text += ' ' + std::to_string(state.historyBytes) + ' ' + std::to_string(state.historyFrames);
    return text.c_str();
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
    const bool clusterLayer = std::erase(args, "--cluster-layer") > 0;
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
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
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
            bool rays = false, baked = false;
        };
        std::vector<Way> ways;
        if (world.empty())
            ways = {{Draws::triangles, "triangles", rigs[0]}, {Draws::levels, "levels", rigs[0]}, {Draws::clusters, "clusters", rigs[0]}, {Draws::rule, "rule", rigs[0]}};
        if (some.contains("-baked"))
            for (const auto& [draws, name] : {std::pair{Draws::triangles, "triangles-baked"}, {Draws::levels, "levels-baked"}, {Draws::clusters, "clusters-baked"}})
                ways.push_back({draws, name, rigs[0], false, true});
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
            for (const auto& [draws, name, file, rays, baked] : ways) {
                cost.rays = rays, cost.baked = baked;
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
    check.clusterLayer = clusterLayer;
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
