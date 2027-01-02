// SPDX-License-Identifier: MIT
// Hills: the starter's robot walks over ground this file generates, with a path painted into
// the terrain's weight map and four textured ground layers (ground.hpp) blended by it. The
// window, keyboard and web page are the starter's (host/). The terrain and its layers are the
// renderer's: docs/terrain.md in the RaySynapse repository.
#include "ground.hpp"
#include "host/game.hpp"
#include "host/world.hpp"
#include "ram.hpp"
#include "raster.hpp"

#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/render/terrain.hpp>
#include <raysynapse/stage/terrain.hpp>
#include <raysynapse/text/hud.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

using namespace raysynapse;
using glm::vec2, glm::vec3, glm::vec4, glm::mat4;

namespace {
// The ground: 513 by 513 heights half a metre apart, 256 m square, centred on the origin.
constexpr std::uint32_t side = 513;
constexpr float spacing = .5f;
constexpr vec3 corner{-128, 0, -128};
constexpr float walkSpeed = 3, turnSpeed = 1.8f; // Metres and radians a second.

// HILLS=ridge,far in the environment, or ?hills=ridge,far in the browser, for check.mjs:
//   ridge  A fixed camera low in the valley, the main ridge against the sky.
//   far    A fixed camera high over the hills, level-of-detail borders at mid distance.
//   slope  A fixed camera beside the robot, which stands on a slope.
//   glass  A glass pane on the path ahead of the robot, which turns lobes on.
//   ram    A ram beside the path that watches the robot, whose paint gets a clear coat. See ram.hpp.
//   close  With ram: a camera that goes round its head. stock: the ram without material lobes.
std::string options() {
#ifdef __EMSCRIPTEN__
    return emscripten_run_script_string("new URLSearchParams(location.search).get('hills') || ''");
#else
    char* value = nullptr;
    std::size_t length = 0;
    _dupenv_s(&value, &length, "HILLS");
    const std::string out = value ? value : "";
    std::free(value);
    return out;
#endif
}

float smooth(float edge0, float edge1, float x) {
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}
// The path: a winding line across the hills, in metres.
vec2 pathAt(float t) {
    return {-110 + 220 * t, -60 * std::cos(3.1f * t) + 18 * std::sin(9 * t)};
}
float pathDistance(vec2 p) {
    float best = 1e9f;
    for (int i = 0; i <= 400; ++i)
        best = std::min(best, glm::distance(p, pathAt(float(i) / 400)));
    return best;
}

// Heights in metres: two big hills, a long ridge and smaller bumps, flattened along the path.
struct Ground {
    std::vector<float> metres;
    std::vector<std::uint8_t> weights; // RGBA8: grass, rock, path, dry earth.
};
Ground makeGround() {
    Ground g;
    g.metres.resize(std::size_t(side) * side);
    std::vector<float> path(g.metres.size());
    for (std::uint32_t r = 0; r < side; ++r)
        for (std::uint32_t c = 0; c < side; ++c) {
            const vec2 p = vec2(corner.x, corner.z) + vec2(c, r) * spacing;
            const auto hill = [&](vec2 at, float radius, float top) {
                return top * std::exp(-glm::dot(p - at, p - at) / (radius * radius));
            };
            const float ridge = 16 * std::exp(-std::pow((p.y - 70 + .25f * p.x) / 14, 2.f)) * smooth(-120, -40, p.x);
            float h = hill({-30, 10}, 38, 22) + hill({45, -45}, 30, 15) + ridge +
                      1.6f * std::sin(p.x * .11f) * std::cos(p.y * .09f) + .5f * std::sin(p.x * .43f + p.y * .31f);
            const float d = pathDistance(p);
            path[std::size_t(r) * side + c] = d;
            // The path cuts a gentle shelf: half way to the local average within 2 m of its line.
            h -= .25f * (1 - smooth(1, 3, d));
            g.metres[std::size_t(r) * side + c] = h;
        }
    g.weights.resize(g.metres.size() * 4);
    for (std::uint32_t r = 0; r < side; ++r)
        for (std::uint32_t c = 0; c < side; ++c) {
            const auto i = std::size_t(r) * side + c;
            const auto at = [&](std::uint32_t x, std::uint32_t z) {
                return g.metres[std::size_t(std::min(z, side - 1)) * side + std::min(x, side - 1)];
            };
            const float slope = glm::length(vec2(at(c + 1, r) - at(c > 0 ? c - 1 : 0, r),
                                                 at(c, r + 1) - at(c, r > 0 ? r - 1 : 0))) / (2 * spacing);
            const float onPath = 1 - smooth(.9f, 1.6f, path[i]);
            const float rock = smooth(.55f, .9f, slope) * (1 - onPath);
            const float dry = smooth(14, 20, g.metres[i]) * (1 - rock) * (1 - onPath);
            const float grass = std::max(0.f, 1 - rock - onPath - dry);
            const std::array<float, 4> w{grass, rock, onPath, dry};
            for (int k = 0; k < 4; ++k)
                g.weights[4 * i + std::size_t(k)] = std::uint8_t(std::lround(255 * w[std::size_t(k)]));
        }
    return g;
}
vec3 facing(float heading) {
    return {std::sin(heading), 0, std::cos(heading)};
}
} // namespace

class Hills final : public host::Game {
    std::filesystem::path content;
    const std::string asked = options();
    stage::Stage stage{{}, stage::Skin::gpu};
    Ground ground = makeGround();
    render::Terrain terrain{{side, side, spacing, corner, ground.metres, {}, 1, ground.weights},
                            {.chunk = 32, .pixelError = 2, .chunks = 256, .tiling = 4}};
    // Grass, rock, path and dry earth, in the order of the weights' red, green, blue and alpha.
    render::TerrainLayers layers = ground::layers();
    std::uint64_t layerBytes = 0;
    std::unique_ptr<stage::TerrainModel> land;
    stage::Model robot;
    stage::Object hero;
    ram::Ram beast;
    vec3 beastAt{0};
    mat4 fit{1};
    vec2 footprint{.3f, .3f}; // Half the robot's length and width, in metres.
    float contact = 0;        // Largest gap between a wheel's sample and the ground under the robot, metres.
    vec3 position{-104, 0, -50};
    float heading = 1.1f, time = 0;
    bool moving = false, tracks = true;
    vec3 lastTrack{1e9f};
    render::TerrainCost cost, change;
    text::Fonts fonts;
    text::Fonts::Id font;
    gpu::Hud hud;
    host::FreeFlight flight;
    materials::Environment sky = host::makeSky();
    std::unique_ptr<gpu::Pipeline> pipeline;
    bool scripted = false;
    unsigned tick = 0;
    double buildMs = 0;
    // Stops above the metered exposure, and what the walk meters in EV100. Low has no meter and takes its exposure from both.
    float exposureCompensation = 1, walkEv = -1.3f;

    gpu::Quality quality() const {
        auto q = raster::quality(sky, stage.scene()); // Lobes only when a material uses them.
        q.shaders = {gpu::terrainLayersShader};
        q.skinning = stage.skinning();
        return q;
    }
    void restart() {
        pipeline.reset();
        pipeline = std::make_unique<gpu::Pipeline>(stage.scene(), config, quality());
        raster::shadows(*pipeline); // The starter's sun cascades on Medium and High, fitted to the camera.
        render::checkTerrainDevice(*pipeline); // Refuses, by name, a pipeline that takes no scene edits.
        // A new pipeline starts without layers: send them again. The game keeps its copy.
        layerBytes = pipeline->setTerrainLayers(groundMaterial(), layers, terrain);
    }
    unsigned groundMaterial() {
        return unsigned(stage.material(land->model(), "Ground") - stage.scene().materials.data());
    }
    gpu::Config config;

    // Stand the robot on the ground: its height is the mean of four wheel samples and it tilts
    // to the plane through them, so every wheel touches a slope.
    mat4 placed(vec3 at, float turn) {
        const vec3 ahead = facing(turn), right(ahead.z, 0, -ahead.x);
        const auto under = [&](vec3 p) { return terrain.height(p.x, p.z).value_or(0.f); };
        const float front = under(at + ahead * footprint.x), back = under(at - ahead * footprint.x);
        const float left = under(at - right * footprint.y), rightH = under(at + right * footprint.y);
        const float y = (front + back + left + rightH) / 4;
        const vec3 f = glm::normalize(ahead * (2 * footprint.x) + vec3(0, front - back, 0));
        const vec3 r = glm::normalize(right * (2 * footprint.y) + vec3(0, rightH - left, 0));
        const vec3 up = glm::normalize(glm::cross(f, r));
        const vec3 across = glm::normalize(glm::cross(up, f));
        // Where the plane through the samples leaves each wheel: zero on a flat or evenly
        // sloped patch, the ground's curvature over the footprint elsewhere.
        contact = 0;
        for (const auto& [p, h] : std::array<std::pair<vec3, float>, 4>{
                 {{at + ahead * footprint.x, front}, {at - ahead * footprint.x, back},
                  {at - right * footprint.y, left}, {at + right * footprint.y, rightH}}}) {
            const vec3 d = p - vec3(at.x, y, at.z);
            const float plane = y - (up.x * d.x + up.z * d.z) / up.y;
            contact = std::max(contact, std::abs(plane - h));
        }
        mat4 m(1);
        m[0] = vec4(across, 0);
        m[1] = vec4(up, 0);
        m[2] = vec4(f, 0);
        m[3] = vec4(at.x, y, at.z, 1);
        return m * fit;
    }
    render::Perspective camera(float aspect) const {
        if (asked.contains("ridge"))
            return look({-60, *terrain.height(-60, 30) + 2.5f, 30}, {-80, 18, 75}, aspect);
        if (asked.contains("far"))
            return look({-120, 60, -120}, {10, 0, 10}, aspect);
        if (asked.contains("close")) { // Round the head of the ram, once in 20 seconds.
            const float turn = heading + 3.6f + .9f * std::sin(time * .314f);
            const vec3 at = beastAt + vec3(0, .86f, 0) + facing(heading + 3.6f) * .42f;
            return look(at + facing(turn) * .72f + vec3(0, .10f, 0), at, aspect);
        }
        if (asked.contains("slope")) {
            // From the side, low, kept above the ground: the wheels against the slope.
            const vec3 at = position + vec3(0, *terrain.height(position.x, position.z), 0);
            vec3 eye = at + facing(heading + glm::half_pi<float>()) * 2.6f;
            eye.y = std::max(at.y, terrain.height(eye.x, eye.z).value_or(0.f)) + .5f;
            return look(eye, at + vec3(0, .35f, 0), aspect);
        }
        const vec3 feet = position + vec3(0, *terrain.height(position.x, position.z), 0);
        vec3 eye = feet - facing(heading) * 5.f + vec3(0, 2.4f, 0);
        eye.y = std::max(eye.y, terrain.height(eye.x, eye.z).value_or(0.f) + 1.2f); // Never under a hill.
        return look(eye, feet + vec3(0, 1, 0), aspect);
    }
    static render::Perspective look(vec3 eye, vec3 at, float aspect) {
        return {eye, glm::normalize(at - eye), .8f, aspect, .1f, 400};
    }
    // Leave tracks: paint the path layer under the robot every half metre.
    void paintTracks() {
        if (!tracks || glm::distance(position, lastTrack) < .5f)
            return;
        lastTrack = position;
        const int c = int(std::lround((position.x - corner.x) / spacing)), r = int(std::lround((position.z - corner.z) / spacing));
        if (c < 1 || r < 1 || c + 2 >= int(side) || r + 2 >= int(side))
            return;
        std::array<std::uint8_t, 4 * 9> rgba{};
        for (std::size_t i = 0; i < 9; ++i)
            rgba[4 * i + 2] = 255; // All path.
        change = land->paint(std::uint32_t(c - 1), std::uint32_t(r - 1), 3, 3, rgba);
        // The layers read the weight map as a texture: send the 3 x 3 samples there too.
        (void)pipeline->paintTerrainLayers(groundMaterial(), terrain, std::uint32_t(c - 1), std::uint32_t(r - 1), 3, 3);
    }

  public:
    Hills(const gpu::Config& config, const std::filesystem::path& content)
        : content(content), font(fonts.add(host::readFile(content / "fonts/NotoSans.ttf"))), config(config) {
        const auto start = std::chrono::steady_clock::now();
        const render::Material earth{.name = "Ground", .base = vec4(1), .roughness = .9f, .shader = 0};
        land = std::make_unique<stage::TerrainModel>(stage, terrain, earth);
        buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        robot = stage.load(host::readFile(content / "robot.rig"), "Robot");
        vec3 low, high;
        if (!stage.bounds(robot, stage.clip(robot, "Idle"), 0, low, high))
            throw std::runtime_error("robot.rig has no clip called Idle");
        const float scale = 1.2f / (high.y - low.y);
        fit = glm::scale(mat4(1), vec3(scale)) * glm::translate(mat4(1), -vec3((low.x + high.x) / 2, low.y, (low.z + high.z) / 2));
        footprint = vec2(high.z - low.z, high.x - low.x) * scale * .4f;
        if (asked.contains("slope"))
            position = {-46, 0, 2}, heading = .4f; // On the big hill's west flank.
        hero = stage.spawn(robot, placed(position, heading));
        (void)stage.play(hero, "Idle");
        if (asked.contains("glass")) { // Glass tinted by absorption, beside the path ahead of the robot.
            render::Material glass{.name = "Glass", .base = vec4(1), .roughness = .05f};
            glass.lobes = {.transmission = 1, .ior = 1.5f, .thickness = .06f, .attenuationColour = {.4f, .75f, .65f},
                           .attenuationDistance = .06f};
            render::MeshBuilder b;
            (void)b.mesh(b.geometry(render::box(1.6f, 1.2f, .06f)), b.material(glass), mat4(1));
            const vec3 ahead = facing(heading), at = position + ahead * 3.f + vec3(ahead.z, 0, -ahead.x) * 1.1f;
            const vec3 base(at.x, terrain.height(at.x, at.z).value_or(0.f) + .6f, at.z);
            (void)stage.spawn(stage.load(b.finish(), "Glass pane"),
                              glm::rotate(glm::translate(mat4(1), base), heading, vec3(0, 1, 0)));
        }
        if (asked.contains("ram")) {
            const bool lobes = !asked.contains("stock");
            const vec3 ahead = facing(heading);
            beastAt = position + ahead * 4.f + vec3(ahead.z, 0, -ahead.x) * 1.5f;
            beastAt.y = terrain.height(beastAt.x, beastAt.z).value_or(0.f);
            beast = ram::Ram(stage, glm::rotate(glm::translate(mat4(1), beastAt), heading + 3.6f, vec3(0, 1, 0)), lobes);
            if (lobes)
                for (const char* part : {"Shell", "Cream"})
                    if (auto* paint = stage.material(robot, part))
                        paint->coat = 1, paint->lobes.coatRoughness = .04f;
        }
        restart();
    }
    gpu::Pipeline& renderer() override { return *pipeline; }
    void choose() override { restart(); }

    // A walk up the path and over the first hill, the same every time. check.mjs plays it.
    host::Input script(unsigned frame) override {
        const auto bit = [](host::Key key) { return 1u << unsigned(key); };
        host::Input input;
        if (!asked.contains("ridge") && !asked.contains("far") && !asked.contains("slope") && !asked.contains("close"))
            input.held = bit(host::Key::w) | (frame % 240 > 200 ? bit(host::Key::d) : 0);
        scripted = true;
        tick = frame;
        return input;
    }

    void update(const host::Input& input, float seconds) override {
        if (scripted)
            seconds = 1.f / 60;
        time += seconds;
        if (input.pressed(host::Key::digit1))
            tracks = !tracks;
        if (input.pressed(host::Key::digit2)) {
            // Dig: lower a 4 m square under the robot by half a metre.
            const int c = int((position.x - corner.x) / spacing) - 4, r = int((position.z - corner.z) / spacing) - 4;
            if (c >= 0 && r >= 0 && c + 9 < int(side) && r + 9 < int(side)) {
                std::vector<float> dug(81);
                for (std::uint32_t z = 0; z < 9; ++z)
                    for (std::uint32_t x = 0; x < 9; ++x)
                        dug[z * 9 + x] = terrain.heights()[std::size_t(r + int(z)) * side + std::size_t(c + int(x))] - .5f;
                change = land->edit(std::uint32_t(c), std::uint32_t(r), 9, 9, dug);
            }
        }
        // W and S walk, A and D turn. Backtick flies the camera and returns.
        const bool flying = flight.update(input, seconds, camera(1));
        const vec2 move = flying ? vec2(0) : input.move();
        heading -= move.x * turnSpeed * seconds;
        const vec3 next = glm::clamp(position + facing(heading) * (move.y * walkSpeed * seconds),
                                     vec3(corner.x + 2, 0, corner.z + 2), vec3(-corner.x - 2, 0, -corner.z - 2));
        position = next;
        if (std::exchange(moving, move.y != 0) != moving)
            (void)stage.play(hero, moving ? "Walk" : "Idle");
        (void)stage.move(hero, placed(position, heading));
        paintTracks();
        if (asked.contains("ram"))
            beast.update(stage, position + vec3(0, *terrain.height(position.x, position.z) + .9f, 0), seconds);
        stage.update(seconds);
    }

    void draw(unsigned width, unsigned height) override {
        (void)fonts.beginFrame();
        const float aspect = float(width) / float(height);
        const auto view = flight.active() ? flight.camera(aspect) : camera(aspect);
        cost = land->update(view, height); // Chunks for this view, before the stage is sent.
        hud.clear();
        const float unit = std::min({float(height) / 720, float(width) / 400, 10.f});
        const auto write = [&](const std::string& words, vec2 at, float size) {
            const text::Style style{.size = size * unit, .width = float(width) - 2 * at.x * unit};
            if (style.size < 4 || style.width <= 0)
                return;
            text::draw(hud, fonts, font, words, (at + vec2(0, 2)) * unit, style, {0, 0, 0, .5f});
            text::draw(hud, fonts, font, words, at * unit, style, vec4(1));
        };
        char status[160];
        std::snprintf(status, sizeof status, "%u chunks, %.1fk triangles, %u rewritten this frame.  Tracks %s",
                      cost.shown, double(cost.triangles) / 1000, cost.rebuilt + change.rebuilt, tracks ? "on" : "off");
        write("Hills", {32, 22}, 40);
        write(status, {34, 78}, 20);
        write("W S walk   A D turn   1 tracks   2 dig   ` fly", {34, 680}, 18);

        gpu::Lighting light;
        if (!raster::level().autoExposure)
            light.exposure = 1 / (1.2f * std::exp2(walkEv - exposureCompensation));
        light.clear = vec4(.42f, .58f, .82f, 1);
        light.direction = glm::normalize(vec3(-.55f, .42f, .5f));
        light.radiance = vec3(3.3f, 3.1f, 2.8f);
        gpu::Effects effects;
        // On Low the sun map covers the ground around what the camera looks at. Cascades follow the camera.
        effects.center = asked.contains("ridge") ? vec3(-75, 12, 60) : asked.contains("far") ? vec3(-20, 0, -20) : position;
        effects.extent = asked.contains("far") ? 120.f : asked.contains("ridge") ? 60.f : 40.f;
        effects.bias = .01f;
        effects.indirect = effects.bounceRadius = effects.reflections = 0;
        effects.samples = 1;
        effects.packedMotion = true;
        effects.environmentScale = .6f;
        effects.finish = {.filmic = true, .contrast = 1.05f, .saturation = 1.1f, .bloom = raster::level().bloom};
        raster::bloom(effects, false); // The pyramid on Medium and High, as in the starter.
        effects.contactShadows.enabled = raster::level().contactShadows;
        effects.rayShadows.enabled = raster::level().rayShadows;
        // Automatic exposure on Medium and High, as in the starter, compensated for this ground.
        effects.exposure = {.mode = raster::level().autoExposure ? gpu::ExposureMode::automatic : gpu::ExposureMode::manual,
                            .compensation = exposureCompensation};
        pipeline->resize(width, height);
        pipeline->setHud(hud);
        (void)stage.sync(*pipeline);
        const render::ViewInput input{.camera = view, .width = width, .height = height, .time = time,
                                      .sampling = render::Sampling::temporal};
        pipeline->draw(input, light, effects, stage.policy());
        if (scripted && (tick % 60 == 0 || tick < 2)) {
            const auto metered = pipeline->exposure();
            std::printf("hills frame=%u shown=%u rebuilt=%u bytes=%llu triangles=%llu worst=%.2f limited=%d painted=%u "
                        "contact=%.4f build=%.1f metered=%.2f layers=%llu scatter=%d\n",
                        tick, cost.shown, cost.rebuilt, (unsigned long long)cost.bytes,
                        (unsigned long long)cost.triangles, double(cost.worstError), int(cost.limited), change.rebuilt,
                        double(contact), buildMs, metered ? double(metered->metered) : 0.0,
                        (unsigned long long)layerBytes, int(pipeline->scatterMode()));
        }
        change = {};
        std::fflush(stdout);
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<Hills>(config, content);
}
