#pragma once
// Ambient occlusion on both players: kit-check --occlusion. Each step draws a few frames
// and captures some of them. occlusion.mjs measures the captures against the frozen
// criteria of docs/ambient-occlusion.md, and the crease steps against the CPU reference
// of raysynapse/device/ambient-occlusion.hpp over the same analytic depth.
// Grey surfaces of albedo 0.5. The measured steps light them with ambient light only and
// read the exposed green channel (Measurement::exposed), so the ratio of two frames is exact.

#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/atmosphere.hpp>
#include <raysynapse/render/bend.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/render/terrain-layers.hpp>
#include <raysynapse/render/terrain.hpp>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace occlusion {
using namespace raysynapse;
enum Kind {
    measured, // Ambient only, exposed green channel.
    display,  // Ambient only, display codes.
    direct,   // Sun only, no ambient, environment or bounce: occlusion must change nothing.
    moving,   // Jittered history for 120 frames, still or panning. Every frame is captured.
    settled,  // One frame of the pan or the roll, held until history settles.
    refused,  // Combinations the pipeline must refuse.
    cutting,  // Three frames at one view, then a cut and one more frame. Every frame is captured.
};
// Pipelines. Each is made when a step first asks for it. bent owns a bend (Quality::computeBend),
// fogged a fog grid (Quality::fogTile) with a thin fog over the crease. layered selects the
// terrain layer program (Pipeline::setTerrainLayers) for a heightfield ground.
enum Setup { base, four, sky, cascades, bent, fogged, layered };
// Views of the analytic scene. roll keeps the camera still while the ball rolls along the wall;
// rollPan pans the camera as pan does while the ball rolls.
// contact shows the floor, the wall and the ball; bare the same without the ball. displaced
// draws a box moved onto the floor by its vertex function, placed the box there itself.
// bend draws a stalk bent by the pipeline or on the CPU (bentCpu), straight leaves it straight.
// layeredGround replaces the floor with layered terrain under the wall and the ball.
enum View { open90, open45, open15, open5, crease, ortho, post, still, pan, target, shaders, skyView, roll, contact,
            bare, displaced, placed, raised, bend, bentCpu, straight, rollPan, layeredGround };
// How the cutting steps cut at their fourth frame.
enum Cut { teleport, turn, flag, pipelineReset, resize, firstTarget };
inline constexpr std::array cutNames{"teleport", "turn", "flag", "reset", "resize", "target"};
struct Step {
    std::string name;
    Kind kind;
    View view;
    bool on;
    int frames;
    Setup setup = base;
    int at = 0;         // Frame of a settled step.
    bool centre = false; // effects.center moves 1 mm a frame, as it follows a walking player. History is kept.
    int cut = -1;       // Cut of a cutting step.
    gpu::OcclusionQuality tier = gpu::OcclusionQuality::medium;
    bool points = false; // Effects::lightPoints. All others draw LightPoints::everyPixel, with its history.
};
inline constexpr unsigned width = 960, height = 540;
inline constexpr int sequence = 120, settle = 24;
inline constexpr float radius = .5f, albedo = .5f;
inline constexpr std::array checkpoints{20, 40, 60, 80, 100, 119}; // Pan frames compared with settled views.

inline const std::vector<Step>& steps() {
    static const std::vector<Step> list = [] {
        std::vector<Step> s;
        const auto both = [&](const std::string& name, Kind kind, View view, int frames, Setup setup = base, int at = 0,
                              bool centre = false) {
            for (const bool on : {true, false})
                s.push_back({name + (on ? "-on" : "-off"), kind, view, on, frames, setup, at, centre});
        };
        both("open-90", measured, open90, 3);
        both("open-45", measured, open45, 3);
        both("open-15", measured, open15, 3);
        both("open-5", measured, open5, 3);
        both("crease", measured, crease, 3);
        both("ortho", measured, ortho, 3);
        both("crease-4x", measured, crease, 3, four);
        both("post", display, post, 3);
        both("direct", direct, crease, 3);
        // Motion twice: with a fixed effects.center, and with the centre following the player
        // as District and the walking starter move it. A moving centre keeps history, so the
        // -centre steps must measure the same as the others.
        for (const bool centre : {false, true}) {
            const std::string run = centre ? "-centre" : "";
            both("still" + run, moving, still, sequence, base, 0, centre);
            both("pan" + run, moving, pan, sequence, base, 0, centre);
            for (const int at : checkpoints)
                both("settled" + run + "-" + std::to_string(at), settled, pan, settle, base, at, centre);
            both("roll" + run, moving, roll, sequence, base, 0, centre);
            for (const int at : checkpoints)
                both("rolled" + run + "-" + std::to_string(at), settled, roll, settle, base, at, centre);
        }
        // The camera pans while the ball rolls: object motion under camera motion.
        both("roll-pan", moving, rollPan, sequence);
        for (const int at : checkpoints)
            both("rolled-pan-" + std::to_string(at), settled, rollPan, settle, base, at);
        // Each real cut drops the field for one frame. The off view is the reference.
        for (int cut = 0; cut < int(cutNames.size()); ++cut)
            s.push_back({std::string("cut-") + cutNames[std::size_t(cut)], cutting, crease, true, 5, base, 0, false, cut});
        s.push_back({"cut-off", display, crease, false, 3});
        // 4 x: the floor beside the ball is no lighter than the floor further out.
        both("contact", display, contact, 6);
        both("contact-4x", display, contact, 6, four);
        s.push_back({"bare-off", display, bare, false, 3});
        s.push_back({"bare-4x-off", display, bare, false, 3, four});
        // Direct light stays the same at 4 x and with a local light.
        both("direct-4x", direct, crease, 3, four);
        both("direct-local", direct, contact, 3);
        // A box moved onto the floor by its vertex function, against a box placed there.
        for (const Setup setup : {base, four}) {
            const std::string at = setup == four ? "-4x" : "";
            both("displaced" + at, display, displaced, 6, setup);
            both("placed" + at, display, placed, 6, setup);
        }
        both("raised", display, raised, 6); // Where the box rests before its vertex function: a control.
        // A stalk bent by the pipeline, against the same bend on the CPU and no bend.
        both("bend", display, bend, 6, bent);
        both("bend-cpu", display, bentCpu, 6);
        both("straight", display, straight, 6);
        s.push_back({"tier-low-on", display, crease, true, 6, base, 0, false, -1, gpu::OcclusionQuality::low});
        s.push_back({"tier-high-on", display, crease, true, 6, base, 0, false, -1, gpu::OcclusionQuality::high});
        // Every other path the pipeline supports with occlusion: each must darken the crease.
        both("variant-4x", display, crease, 6, four);
        both("variant-atmosphere", display, skyView, 6, sky);
        both("variant-cascades", display, crease, 6, cascades);
        both("variant-target", display, target, 6);
        both("variant-shaders", display, shaders, 6);
        both("variant-fog", display, crease, 6, fogged);
        // Layered terrain draws without darkening; the wall and the ball beside it are darkened.
        both("layered", display, layeredGround, 6, layered);
        // The same at light points, against the frames without occlusion above. A cut draws no other way.
        const auto points = [&](const std::string& name, Kind kind, View view, int frames, Setup setup = base, int at = 0,
                                gpu::OcclusionQuality tier = gpu::OcclusionQuality::medium) {
            s.push_back({"points-" + name + "-on", kind, view, true, frames, setup, at, false, -1, tier, true});
        };
        for (const auto& [name, view] : {std::pair{"open-90", open90}, {"open-45", open45}, {"open-15", open15},
                                         {"open-5", open5}, {"crease", crease}, {"ortho", ortho}})
            points(name, measured, view, 3);
        points("post", display, post, 3);
        points("direct", direct, crease, 3);
        points("direct-local", direct, contact, 3);
        points("still", moving, still, sequence);
        points("pan", moving, pan, sequence);
        points("roll", moving, roll, sequence);
        points("roll-pan", moving, rollPan, sequence);
        for (const int at : checkpoints) {
            points("settled-" + std::to_string(at), settled, pan, settle, base, at);
            points("rolled-" + std::to_string(at), settled, roll, settle, base, at);
            points("rolled-pan-" + std::to_string(at), settled, rollPan, settle, base, at);
        }
        for (int cut = 0; cut < int(cutNames.size()); ++cut)
            s.push_back({std::string("points-cut-") + cutNames[std::size_t(cut)], cutting, crease, true, 5, base, 0, false,
                         cut, gpu::OcclusionQuality::medium, true});
        points("contact", display, contact, 6);
        points("displaced", display, displaced, 6);
        points("placed", display, placed, 6);
        points("raised", display, raised, 6);
        points("bend-cpu", display, bentCpu, 6);
        points("straight", display, straight, 6);
        points("tier-low", display, crease, 6, base, 0, gpu::OcclusionQuality::low);
        points("tier-high", display, crease, 6, base, 0, gpu::OcclusionQuality::high);
        points("variant-target", display, target, 6);
        points("variant-shaders", display, shaders, 6);
        points("crease-4x", measured, crease, 3, four);
        points("contact-4x", display, contact, 6, four);
        points("displaced-4x", display, displaced, 6, four);
        points("placed-4x", display, placed, 6, four);
        points("direct-4x", direct, crease, 3, four); // From here on with the card. See Occlusion::canPoint.
        points("variant-4x", display, crease, 6, four);
        points("bend", display, bend, 6, bent);
        points("variant-atmosphere", display, skyView, 6, sky);
        points("variant-cascades", display, crease, 6, cascades);
        points("variant-fog", display, crease, 6, fogged);
        // Layered ground cuts its own holes, so this view draws as with everyPixel.
        points("layered", display, layeredGround, 6, layered);
        s.push_back({"refused", refused, crease, false, 1});
        return s;
    }();
    return list;
}

// One frame of the pan: across the crease and back, 0.2 degrees and 2 cm sideways a frame,
// so the ball and the card move across the wall and reveal it.
inline float panTime(int frame) { return float(frame < sequence / 2 ? frame : sequence - frame); }
inline glm::vec3 panForward(int frame) {
    const float yaw = glm::radians(-6.f + .2f * panTime(frame));
    return glm::normalize(glm::vec3(std::sin(yaw) * .9f, -.45f, -std::cos(yaw) * .9f));
}
inline glm::vec3 panEye(int frame) { return {-.6f + .02f * panTime(frame), 1.6f, 0}; }
// The ball rolls 1 cm a frame along the wall and back.
inline glm::vec3 rollAt(int frame) { return {.8f - .01f * panTime(frame), .4f, -2.5f}; }

inline render::Perspective lens(View view, int frame) {
    const float aspect = float(width) / height;
    const auto look = [&](glm::vec3 eye, glm::vec3 forward, float ortho = 0) {
        render::Perspective p{eye, glm::normalize(forward), .9f, aspect, .1f, 80};
        p.orthoHeight = ortho;
        return p;
    };
    // The open floor from 1.7 m up, down to 5 degrees above it.
    const auto down = [&](float degrees) {
        const float a = glm::radians(degrees);
        return look({40, 1.7f, 30}, {0, -std::sin(a), -std::cos(a)});
    };
    switch (view) {
    case open90:
        return look({40, 1.7f, 30}, {0, -1, -.0001f});
    case open45:
        return down(45);
    case open15:
        return down(15);
    case open5:
        return down(5);
    case ortho:
        return look({.3f, 3.6f, 2.6f}, {.3f, -.6f, -1}, 4);
    case post:
        return look({-30, 1.5f, 0}, {0, 0, -1});
    case pan:
    case rollPan:
    case still:
        return look(panEye(view == still ? 0 : frame), panForward(view == still ? 0 : frame));
    case skyView:
        return look({0, 1.6f, 0}, {.35f, -.2f, -1});
    default: // crease, target, shaders
        return look({0, 1.6f, 0}, {.35f, -.45f, -1});
    }
}
} // namespace occlusion

struct OcclusionCheck {
    using Step = occlusion::Step;
    raysynapse::render::Scene scene;
    int floorNode = 0, wallNode = 0, postNode = 0, farNode = 0, ballNode = 0, cardNode = 0, boxNode = 0, stalkNode = 0;
    std::vector<raysynapse::render::Vertex> stalkBind; // The stalk's vertices before any bend.
    // Layered ground: 16 m of flat heightfield in one green layer, in place of the floor.
    std::vector<float> groundMetres;
    std::vector<std::uint8_t> groundWeights;
    std::unique_ptr<raysynapse::render::Terrain> ground;
    std::unique_ptr<raysynapse::render::TerrainScene> groundScene;
    std::vector<int> groundShown; // Chunk nodes drawn at the crease view.
    std::uint32_t groundMaterial = 0;
    std::filesystem::path root;
    bool debug = false;
    occlusion::Setup current = occlusion::base;
    bool pointed = false; // The pipeline is one for light points.
    std::unique_ptr<raysynapse::render::atmosphere::Atlas> air;
    std::unique_ptr<raysynapse::gpu::Pipeline> pipeline;
    std::string refusals;

    explicit OcclusionCheck(const std::filesystem::path& directory, bool debugLayer) : root(directory), debug(debugLayer) {
        using namespace raysynapse;
        render::MeshBuilder b;
        const auto grey = b.material({.name = "Grey", .base = {occlusion::albedo, occlusion::albedo, occlusion::albedo, 1},
                                      .roughness = 1});
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        const auto up = glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0});
        floorNode = int(b.mesh(b.geometry(render::plane(160, 160, 4, 4)), grey, up).index());
        // The crease: a wall meeting the floor 3 m ahead of the eye at the origin.
        wallNode = int(b.mesh(b.geometry(render::plane(12, 5)), grey, at({0, 2.5f, -3})).index());
        // A post 10 cm wide 2 m ahead of an eye at (-30, 1.5, 0), and a wall 20 m behind it.
        postNode = int(b.mesh(b.geometry(render::box(.1f, 12, .1f)), grey, at({-30, 6, -2})).index());
        farNode = int(b.mesh(b.geometry(render::plane(60, 30)), grey, at({-30, 15, -22})).index());
        // A host surface shader and a cutout beside the crease.
        const auto toon = b.material({.name = "Toon", .base = {.6f, .3f, .2f, 1}, .roughness = .6f, .shader = 0});
        ballNode = int(b.mesh(b.geometry(render::sphere(.4f, 48, 24)), toon, at({.8f, .4f, -2.5f})).index());
        const auto cut = b.material({.name = "Cutout", .base = {.3f, .5f, .3f, 1}, .roughness = 1, .cutoff = .5f,
                                     .doubleSided = true});
        cardNode = int(b.mesh(b.geometry(render::plane(.8f, .8f)), cut, at({-.6f, .4f, -2.6f})).index());
        // A box the wave shader (wave.slang, shader 1) moves down onto the floor beside the wall.
        boxNode = int(b.mesh(b.geometry(render::box(.3f, .3f, .3f)), b.material({.name = "Box", .base = {.4f, .4f, .6f, 1},
                                                                                  .roughness = 1}),
                             at(boxHigh)).index());
        scene = b.finish();
        // The layered ground, added before the animated range. Its chunks are chosen once for the
        // crease view and hidden in every other step.
        constexpr std::uint32_t samples = 33;
        groundMetres.assign(samples * samples, 0.f);
        for (std::uint32_t i = 0; i < samples * samples; ++i)
            groundWeights.insert(groundWeights.end(), {255, 0, 0, 0});
        ground = std::make_unique<render::Terrain>(
            render::Heights{samples, samples, .5f, {-8, 0, -12}, groundMetres, {}, 1, groundWeights},
            render::TerrainSettings{.chunk = 16});
        scene.materials.push_back({.name = "Layered ground", .roughness = 1});
        groundMaterial = std::uint32_t(scene.materials.size() - 1);
        groundScene = std::make_unique<render::TerrainScene>(scene, *ground, groundMaterial);
        (void)groundScene->update(occlusion::lens(occlusion::crease, 0), occlusion::height);
        for (std::uint32_t s = 0; s < ground->slots(); ++s)
            if (scene.nodes[groundScene->firstNode() + s].visible)
                groundShown.push_back(int(groundScene->firstNode() + s));
        // The stalk is the deformed tail: bent by the pipeline (computeBend) or on the CPU.
        const auto shape = render::box(.1f, 1.2f, .1f);
        scene.deform.firstDraw = std::uint32_t(scene.draws.size());
        scene.deform.firstVertex = std::uint32_t(scene.vertices.size());
        const auto first = std::uint32_t(scene.indices.size()), offset = std::uint32_t(scene.vertices.size());
        for (const auto index : shape.indices)
            scene.indices.push_back(offset + index);
        stalkBind = shape.vertices;
        scene.vertices.insert(scene.vertices.end(), stalkBind.begin(), stalkBind.end());
        scene.nodes.push_back({.name = "Stalk"});
        scene.nodes.back().local = at(stalkAt);
        scene.materials.push_back({.name = "Stalk", .base = {.5f, .5f, .5f, 1}, .roughness = 1});
        stalkNode = int(scene.nodes.size() - 1);
        scene.draws.push_back({std::uint32_t(stalkNode), std::uint32_t(scene.materials.size() - 1), first,
                               std::uint32_t(shape.indices.size()), glm::vec3(-1.5f), glm::vec3(1.5f)});
        scene.updateWorld();
    }
    static constexpr glm::vec3 boxHigh{2.2f, 1.f, -2.6f}, boxLow{2.2f, .15f, -2.6f}, stalkAt{1.6f, .6f, -2.6f};
    // The stalk leans by bending above a collar at its foot.
    static raysynapse::render::Bend stalkBend() {
        return {.pivotScale = {0, -.6f, 0, 1}, .reach = {1 / 1.2f, -10, .3f, .2f}, .top = {0, .5f, 0, 0},
                .collar = .02f};
    }

    // Direct3D draws light points with the shadow page programs only. In the browser a cut-out is not
    // in the depth pass at 4 x, so the card of the crease view leads back to every pixel there.
    bool canPoint(occlusion::Setup setup, bool card = false) const {
#ifdef __EMSCRIPTEN__
        return setup != occlusion::layered && !(setup == occlusion::four && card);
#else
        (void)card;
        return setup == occlusion::base || setup == occlusion::four || setup == occlusion::cascades ||
               setup == occlusion::fogged;
#endif
    }
    void use(occlusion::Setup setup, bool points = false) {
        using namespace raysynapse;
        if (pipeline && setup == current && points == pointed)
            return;
        pointed = points;
        pipeline.reset(); // One pipeline per window.
        gpu::Config config{.width = occlusion::width, .height = occlusion::height, .shaderDirectory = root / "shaders",
                           .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.photometric = true, .outputPass = true, .ambientOcclusion = true};
        if (setup == occlusion::base || setup == occlusion::four || setup == occlusion::fogged)
            quality.shaders = {"toon", "wave"};
        if (setup == occlusion::fogged)
            quality.fogTile = 16;
        if (setup == occlusion::cascades || setup == occlusion::bent) // A bend refuses a moving shader.
            quality.shaders = {"toon"};
        if (setup == occlusion::layered)
            quality.shaders = {"toon", gpu::terrainLayersShader};
        scene.materials[groundMaterial].shader = setup == occlusion::layered ? 1 : -1;
        quality.computeBend = setup == occlusion::bent;
        // The bend pipeline takes the stalk's vertices as its bind pose.
        std::copy(stalkBind.begin(), stalkBind.end(), scene.vertices.begin() + scene.deform.firstVertex);
        ++scene.deform.revision;
        if (setup == occlusion::four)
            quality.sceneSamples = 4;
        if (setup == occlusion::sky) {
            if (!air)
                air = std::make_unique<render::atmosphere::Atlas>(render::atmosphere::bake());
            quality.atmosphere = air.get();
        }
        if (setup == occlusion::cascades)
            quality.shadowPages = 6;
#ifndef __EMSCRIPTEN__
        if (points && canPoint(setup))
            quality.shadowPages = 6;
#endif
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (setup == occlusion::cascades)
            pipeline->setSunCascades(3, 30);
        if (setup == occlusion::layered) {
            render::TerrainLayers layers;
            layers.layers.push_back({{.name = "Green layer", .base = {.08f, .45f, .1f, 1}, .roughness = 1}, 2});
            (void)pipeline->setTerrainLayers(groundMaterial, layers, *ground);
        }
        current = setup;
    }

    void show(std::initializer_list<int> nodes) {
        for (auto& n : scene.nodes)
            n.visible = false;
        for (const int n : nodes)
            scene.nodes[std::size_t(n)].visible = true;
        // The ball's host shader exists only where the pipeline has one.
        auto& ball = scene.materials[scene.draws[std::size_t(ballNode)].material];
        ball.shader = current == occlusion::sky ? -1 : 0;
    }
    // The box high up and moved down by wave.slang (shift mode), placed low, or left high.
    void placeBox(occlusion::View view) {
        auto& m = scene.materials[scene.draws[std::size_t(boxNode)].material];
        const bool shader = view == occlusion::displaced && (current == occlusion::base || current == occlusion::four);
        m.shader = shader ? 1 : -1;
        m.parameters = {boxLow.y - boxHigh.y, 0, 0, glm::half_pi<float>()};
        m.displacement = shader ? boxHigh.y - boxLow.y : 0;
        scene.nodes[std::size_t(boxNode)].local = glm::translate(glm::mat4(1), view == occlusion::placed ? boxLow : boxHigh);
        scene.updateWorld();
    }

    // Draw frame i of a step.
    void draw(const Step& step, int i) {
        using namespace raysynapse;
        using namespace occlusion;
        if (step.kind == refused) {
            refusals = refuse();
            return;
        }
        if (step.kind == cutting && step.cut == resize && i == 0) {
            use(step.setup, step.points);
            pipeline->resize(width - 160, height - 90);
        }
        if (step.kind == cutting && step.cut == firstTarget && i == 0)
            pipeline.reset(); // Targets from an earlier step would not be fresh.
        use(step.setup, step.points);
        gpu::Lighting light;
        light.clear = {0, 0, 0, 1};
        light.radiance = glm::vec3(0);
        light.ambient = glm::vec3(1);
        light.exposure = .6f;
        gpu::Effects effects{.extent = 30, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.ambientOcclusion = {.enabled = step.on, .radius = radius, .quality = step.tier};
        effects.lightPoints = step.points ? gpu::LightPoints::automatic : gpu::LightPoints::everyPixel;
        if (step.setup == fogged)
            effects.fog.extinction = .1f; // A quarter of the light from the crease 3 m away is lost.
        // As District and the walking starter move it. Since 7444827 this keeps history.
        if (step.centre)
            effects.center = glm::vec3(.001f * float(i), 0, 0);
        const int frame = step.kind == settled ? step.at : i;
        render::ViewInput view{.camera = lens(step.view, frame), .width = width, .height = height,
                               .sampling = render::Sampling::single, .jitter = false, .cut = i == 0};
        show({floorNode, wallNode, ballNode, cardNode});
        scene.nodes[std::size_t(ballNode)].local = glm::translate(glm::mat4(1), step.view == roll || step.view == rollPan ? rollAt(frame) : rollAt(0));
        scene.updateWorld();
        if (step.kind == cutting) {
            // Frames 0 to 2 at the view before the cut, already occluded; frame 3 cuts.
            view.cut = i == 0;
            if (i < 3 && step.cut == teleport)
                view.camera.eye.x += .4f;
            if (i < 3 && step.cut == turn) {
                const float a = glm::radians(25.f);
                const auto f = view.camera.forward;
                view.camera.forward = glm::normalize(glm::vec3(f.x * std::cos(a) - f.z * std::sin(a), f.y,
                                                               f.x * std::sin(a) + f.z * std::cos(a)));
            }
            if (i == 3 && step.cut == flag)
                view.cut = true;
            if (i == 3 && step.cut == pipelineReset)
                pipeline->reset();
            if (i == 3 && step.cut == resize)
                pipeline->resize(width, height);
            if (i < 3 && step.cut == resize) {
                view.width = width - 160;
                view.height = height - 90;
                view.camera.aspect = float(view.width) / float(view.height);
            }
        }
        switch (step.view) {
        case contact:
            show({floorNode, wallNode, ballNode});
            break;
        case bare:
            show({floorNode, wallNode});
            break;
        case layeredGround:
            show({wallNode, ballNode});
            for (const int n : groundShown)
                scene.nodes[std::size_t(n)].visible = true;
            break;
        case displaced:
        case placed:
        case raised:
            show({floorNode, wallNode, boxNode});
            placeBox(step.view);
            break;
        case bend:
        case bentCpu:
        case straight: {
            show({floorNode, wallNode, stalkNode});
            const auto field = stalkBend();
            auto& node = scene.nodes[std::size_t(stalkNode)];
            node.local = glm::translate(glm::mat4(1), stalkAt) * (step.view == straight ? glm::mat4(1) : field.carrier());
            if (step.view == bentCpu && i == 0) {
                const auto out = std::span(scene.vertices).subspan(scene.deform.firstVertex, stalkBind.size());
                std::copy(stalkBind.begin(), stalkBind.end(), out.begin());
                field.apply(stalkBind, out);
                ++scene.deform.revision;
            }
            scene.updateWorld();
            break;
        }
        default:
            break;
        }
        switch (step.kind) {
        case measured:
            if (step.view <= open5)
                show({floorNode});
            else
                show({floorNode, wallNode});
            effects.measurement = gpu::Measurement::exposed;
            effects.channel = 1;
            break;
        case display:
            if (step.view == post)
                show({floorNode, postNode, farNode});
            break;
        case direct:
            light.ambient = glm::vec3(0);
            light.radiance = glm::vec3(3);
            light.direction = glm::normalize(glm::vec3(.4f, 1, .6f));
            if (step.view == contact) { // A local light instead of the sun.
                light.radiance = glm::vec3(0);
                light.pointPosition = {.2f, .6f, -2};
                light.pointIntensity = glm::vec3(2);
            }
            break;
        case cutting:
            break;
        case moving:
        case settled:
            view.sampling = render::Sampling::temporal;
            view.jitter = true;
            effects.feedback = .9f;
            break;
        case refused:
            break;
        }
        if (step.setup == sky) {
            light.radiance = glm::vec3(2);
            light.direction = glm::normalize(glm::vec3(.3f, .4f, -.5f));
        }
        if (step.setup == cascades) {
            light.radiance = glm::vec3(1);
            light.direction = glm::normalize(glm::vec3(.4f, 1, .6f));
        }
        if (step.view == bend) {
            const auto field = stalkBend();
            effects.packedMotion = true; // A bend pipeline requires it.
            pipeline->draw(view, light, effects, render::ScenePolicy{}, &field);
            checkPoints(step);
            return;
        }
        if (step.view == target || (step.kind == cutting && step.cut == firstTarget && i >= 3)) {
            // A render target with its own history, shown full screen.
            const gpu::RenderTarget shape{width, height};
            if (i == 0 || (step.kind == cutting && i == 3))
                pipeline->setTargets(std::span(&shape, 1));
            pipeline->renderTo(0, view, light, effects);
            checkPoints(step);
            gpu::Hud hud;
            hud.target(0, {0, 0, float(width), float(height)});
            pipeline->present(hud);
            return;
        }
        pipeline->draw(view, light, effects);
        checkPoints(step);
    }
    // The technique that drew must be the one the step asks for, or the captures measure nothing.
    void checkPoints(const Step& step) const {
        if (pipeline->lightPoints().occlusion != (step.on && step.points && canPoint(step.setup, step.view == occlusion::crease && step.kind != occlusion::measured)))
            throw std::runtime_error("Occlusion drew with the wrong technique in " + step.name);
    }

    // Each refusal must name both settings. Returns them as a JSON array.
    std::string refuse() {
        using namespace raysynapse;
        pipeline.reset();
        gpu::Config config{.width = 64, .height = 64, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        std::string out = "[";
        const auto attempt = [&](const char* name, gpu::Quality quality, bool effectsOnly = false) {
            std::string message = "accepted";
            try {
                gpu::Pipeline p(scene, config, quality);
                if (effectsOnly) {
                    gpu::Effects effects;
                    effects.ambientOcclusion.enabled = true;
                    p.draw({.camera = occlusion::lens(occlusion::crease, 0), .width = 64, .height = 64}, {}, effects);
                }
            } catch (const std::exception& e) {
                message = e.what();
            }
            std::string quoted;
            for (const char c : message)
                quoted += c == '"' ? std::string("\\\"") : std::string(1, c);
            out += std::string(out.size() > 1 ? "," : "") + R"({"case":")" + name + R"(","message":")" + quoted + "\"}";
        };
        const gpu::Quality on{.photometric = true, .ambientOcclusion = true};
        auto q = on;
        q.alternateRaster = gpu::RasterProfile{4, 1024};
        attempt("alternateRaster", q);
        q = on;
        q.differentialMotion = true;
        attempt("differentialMotion", q);
        q = on;
        q.tracing = gpu::Tracing::automatic;
        attempt("tracing", q);
        q = on;
        q.jointFiltering = true;
        attempt("jointFiltering", q);
        q = on;
        q.materialMaps = true;
        attempt("materialMaps", q);
        q = on;
        q.sampleCutouts = true;
        attempt("sampleCutouts", q);
        q = on;
        q.separateCoverage = true;
        attempt("separateCoverage", q);
        q = on;
        q.directionalRefinement = true;
        attempt("directionalRefinement", q);
        q = on;
        q.pageFilter = gpu::PageFilter::compact;
        attempt("pageFilter", q);
        q = on;
        q.photometric = false;
        attempt("photometric", q);
        attempt("effects", {.photometric = true}, true);
        return out + "]";
    }

    // The CPU reference at pixels near the crease: [x, y, visibility, gap], as JSON.
    static std::string reference(occlusion::View view) {
        using namespace raysynapse;
        const auto p = occlusion::lens(view, 0);
        gpu::detail::OcclusionImage image;
        image.width = occlusion::width;
        image.height = occlusion::height;
        image.forward = glm::dvec3(p.forward);
        image.right = glm::normalize(glm::cross(image.forward, glm::dvec3(0, 1, 0)));
        image.up = glm::cross(image.right, image.forward);
        image.parallel = p.orthographic();
        image.focal = image.parallel ? double(image.height) / p.orthoHeight : .5 * image.height / std::tan(.5 * p.fovY);
        image.positions.resize(std::size_t(image.width) * image.height);
        const glm::dvec3 eye(p.eye);
        for (unsigned y = 0; y < image.height; ++y)
            for (unsigned x = 0; x < image.width; ++x) {
                const double sx = (x + .5 - .5 * image.width) / image.focal;
                const double sy = (.5 * image.height - y - .5) / image.focal;
                glm::dvec3 o(0), d = image.forward + image.right * sx + image.up * sy;
                if (image.parallel) {
                    o = image.right * sx + image.up * sy;
                    d = image.forward;
                }
                // The floor (y = 0) and the wall (z = -3, 12 m wide, 5 m tall), relative to the eye.
                double best = 1e300;
                if (d.y < 0)
                    best = std::min(best, (-eye.y - o.y) / d.y);
                if (d.z < 0) {
                    const double t = (-3 - eye.z - o.z) / d.z;
                    const glm::dvec3 hit = eye + o + d * t;
                    if (std::abs(hit.x) <= 6 && hit.y >= 0 && hit.y <= 5)
                        best = std::min(best, t);
                }
                if (best < 1e300 && best > 0)
                    image.positions[std::size_t(y) * image.width + x] = o + d * best;
            }
        std::string out = "[";
        for (unsigned y = 6; y < image.height - 6; y += 6)
            for (unsigned x = 6; x < image.width - 6; x += 6) {
                const auto& at = image.at(int(x), int(y));
                if (!at)
                    continue;
                const glm::dvec3 world = *at + eye;
                const bool floor = std::abs(world.y) < 1e-6;
                const double gap = floor ? world.z + 3 : world.y;
                if (gap > 1.5 * occlusion::radius || gap < .02)
                    continue;
                const double visible = gpu::detail::referenceVisibility(image, int(x), int(y),
                                                                       floor ? glm::dvec3(0, 1, 0) : glm::dvec3(0, 0, 1),
                                                                       occlusion::radius, 24, 128);
                char item[96];
                std::snprintf(item, sizeof(item), "%s[%u,%u,%.5f,%.4f]", out.size() > 1 ? "," : "", x, y, visible, gap);
                out += item;
            }
        return out + "]";
    }

    // Steps, captures and references for occlusion.mjs.
    static std::string describe() {
        std::string out = R"({"radius":)" + std::to_string(occlusion::radius) + R"(,"albedo":)" +
                          std::to_string(occlusion::albedo) + R"(,"steps":[)";
        bool first = true;
        for (const auto& step : occlusion::steps()) {
            out += std::string(first ? "" : ",") + R"({"name":")" + step.name + R"(","kind":)" +
                   std::to_string(int(step.kind)) + R"(,"frames":)" + std::to_string(step.frames) + "}";
            first = false;
        }
        return out + R"(],"crease":)" + reference(occlusion::crease) + R"(,"ortho":)" + reference(occlusion::ortho) +
               "}";
    }
};
