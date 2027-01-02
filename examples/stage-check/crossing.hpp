// SPDX-License-Identifier: MIT
// Signal Crossing. This host owns the course, controls, art and replay. No
// device extensions.
#pragma once
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/stage/stage.hpp>

#include "../game/font.hpp"
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>

namespace crossing {
using namespace raysynapse;
using glm::vec3, glm::vec4, glm::mat4;
using Clock = std::chrono::steady_clock;
constexpr int ticks = 300;
constexpr std::array snapshots{29, 59, 60, 90, 119, 120, 179, 180, 239, 240, 280, 299};
enum Key : unsigned {
    left = 1,
    right = 2,
    boost = 4,
    brake = 8,
    suit = 16,
    low = 32,
    high = 64,
    orbitLeft = 128,
    orbitRight = 256,
    flight = 512,
    down = 1024,
    tiltUp = 2048,
    tiltDown = 4096,
    restart = 8192
};
inline void require(bool test, const char* message) {
    if (!test)
        throw std::runtime_error(message);
}
inline mat4 at(vec3 p) {
    return glm::translate(mat4(1), p);
}
inline vec3 colour(bool blue) {
    return blue ? vec3(.04f, .80f, 1) : vec3(1, .32f, .035f);
}
inline int lane(int gate) {
    return std::array{0, 1, -1, 0, 1, -1, 1, 0}[gate % 8];
}

// One six-metre section. Only the approaching edge is admitted while playing.
inline render::Scene district(int n) {
    render::MeshBuilder b;
    const auto steel =
        b.material({.name = "Steel", .base = {.022f, .045f, .085f, 1}, .roughness = .45f, .metallic = .45f});
    const auto tile = b.material({.name = "Porcelain", .base = {.089f, .16f, .247f, 1}, .roughness = .38f});
    const auto tower = b.material(
        {.name = "Tower",
         .base = vec4(glm::mix(vec3(.025f, .06f, .12f), vec3(.09f, .055f, .13f), float(n % 4) / 3), 1)});
    const auto gold =
        b.material({.name = "Window", .base = vec4(0, 0, 0, 1), .emissive = {3.4f, .74f, .095f}});
    const auto lamp =
        b.material({.name = "Line", .base = vec4(0, 0, 0, 1), .emissive = {.035f, .97f, 1.74f}});
    const auto unit = b.geometry(render::box());
    auto put = [&](auto material, vec3 p, vec3 size) { b.mesh(unit, material, glm::scale(at(p), size)); };
    put(steel, {0, -.26f, 0}, {6, .4f, 6});
    for (int col = -1; col <= 1; ++col)
        for (int i = -1; i <= 1; ++i)
            put(tile, {1.65f * col, -.06f, 1.99f * i}, {1.625f, .12f, 1.965f});
    for (float side : {-1.f, 1.f}) {
        // Guidance bars and inset road studs repeat at ground level.
        for (float z : {-2.f, 0.f, 2.f})
            put(lamp, {.825f * side, .004f, z}, {.035f, .008f, .42f});
        put(gold, {2.52f * side, .008f, 1}, {.055f, .012f, 2.1f});
        put(steel, {2.75f * side, .22f, 0}, {.22f, .54f, 5.99f});
        put(lamp, {2.75f * side, .5f, 0}, {.12f, .035f, 5.92f});
        put(steel, {2.75f * side, .76f, 2}, {.26f, 1.62f, .34f});
        put(gold, {2.75f * side, 1.64f, 2}, {.16f, .16f, .2f});
        for (int i = 0; i < 2; ++i) {
            const float top = 2.2f + 1.35f * float((n * 7 + i * 3 + int(side) + 1) % 6);
            const float x = side * (6.8f + float((i + n) % 3)), z = -1.5f + 3 * i;
            put(tower, {x, (top - 6) / 2, z}, {3, top + 6, 2.85f});
            put(steel, {x, top, z}, {3.1f, .25f, 2.95f});
            for (int j = 0; j < 3; ++j) {
                put((n + i + j) % 3 ? gold : steel, {x - 1.505f * side, top - .65f - j * .9f, z},
                    {.03f, .27f, 2.45f});
                put((n + i + j) % 3 ? gold : steel, {x, top - .65f - j * .9f, z + 1.43f}, {2.5f, .27f, .04f});
            }
        }
    }
    return b.finish();
}

// One fixed material index for the monitor throughout the trip.
inline render::Scene sign() {
    render::MeshBuilder b;
    const auto screen = b.material({.name = "Monitor", .unlit = true});
    const auto casework = b.material({.name = "Frame", .base = {.025f, .045f, .06f, 1}});
    b.mesh(render::plane(2.4f, 1.35f), screen);
    b.mesh(render::box(2.56f, 1.51f, .15f), casework, at({0, 0, -.08f}));
    b.mesh(render::box(.14f, 3, .12f), casework, at({-.28f, -1.5f, -.2f}));
    auto atlas = shift::font::atlas();
    atlas.name = "Crossing type";
    (void)b.texture(std::move(atlas));
    return b.finish();
}

struct Sample {
    int tick, district, score;
    unsigned width, height, mainCalls, feedCalls;
    float angle, phase;
    bool blue;
    std::uint64_t scene, upload, reserved, retiring, skin, targets;
    double interval, call;
    void print() const {
        std::printf("crossing %d %d %d %u %u %u %u %.5f %.6f %d %.0f %.0f %.0f "
                    "%.0f %.0f %.0f %.3f %.3f\n",
                    tick, district, score, width, height, mainCalls, feedCalls, angle, phase, int(blue),
                    double(scene), double(upload), double(reserved), double(retiring), double(skin),
                    double(targets), interval, call);
    }
};

class Game {
    const std::vector<std::byte> rig;
    stage::Stage world;
    stage::Object runner, monitor, ring;
    stage::Model costume;
    std::array<stage::Model, 6> blocks{};
    mat4 fit{1};
    gpu::Hud hud;
    unsigned font = 0;
    std::unique_ptr<gpu::Pipeline> pipe;
    std::array<gpu::RenderTarget, 3> targets{{{256, 144}, {960, 540}, {640, 360}}};
    std::uint64_t targetBytes = 0;
    gpu::SceneStorage storage{};
    vec3 eye{}, facing{0, 0, -1};
    float yaw = 0, pitch = 0, angle = 0, travel = 0, x = 0, clock = 0;
    bool free = false, blue = false;
    int laneIndex = 0, block = 0, gate = 0, points = 0, tick = 0;
    unsigned lastKeys = 0, view = 1;
    Clock::time_point last{};
    std::array<Sample, ticks> samples{};

    void loadBlock(int index) {
        auto& handle = blocks[(index + 1) % int(blocks.size())];
        if (world.loaded(handle))
            require(world.unload(handle), "Could not release a district");
        handle = world.load(district(index + 1), "Canal");
        (void)world.spawn(handle, at({0, 0, -6.f * index - 3}));
    }
    // A replacement actor with different PBR finishes. Keep the animation clock
    // across the swap.
    void dress(bool next) {
        const auto model = world.load(rig, "Courier");
        for (const auto* name : {"Shell", "Cream", "Eye"})
            require(world.material(model, name), "Missing courier material");
        auto& shell = *world.material(model, "Shell");
        shell.base = vec4(colour(next), 1);
        shell.roughness = next ? .27f : .78f;
        shell.metallic = next ? .48f : 0;
        world.material(model, "Cream")->base = next ? vec4(.04f, .12f, .28f, 1) : vec4(.96f, .86f, .58f, 1);
        world.material(model, "Eye")->emissive = 3.f * colour(next);
        if (!world.alive(runner)) {
            vec3 lo, hi;
            require(world.bounds(model, world.clip(model, "Idle"), 0, lo, hi), "Missing rest pose");
            const vec3 foot((lo.x + hi.x) / 2, lo.y, (lo.z + hi.z) / 2);
            fit = glm::translate(glm::scale(mat4(1), vec3(1.48f / (hi.y - lo.y))), -foot);
        }
        const auto fresh = world.spawn(model, at({x, 0, -travel}) * fit);
        require(world.play(fresh, "Walk"), "Missing Walk clip");
        if (auto* previous = world.player(runner)) {
            const auto time = previous->time();
            auto* now = world.player(fresh);
            require(now && now->seek(time) && std::abs(time - now->time()) < 1.e-5,
                    "Costume lost the current pose");
            require(world.unload(costume) && !world.alive(runner), "Costume leaked an actor");
        }
        blue = next;
        costume = model;
        runner = fresh;
    }

    void reset() {
        for (auto& h : blocks)
            if (world.loaded(h))
                (void)world.unload(h);
        block = gate = points = laneIndex = 0;
        travel = x = angle = clock = 0;
        free = false;
        for (int i = -1; i <= 4; ++i)
            loadBlock(i);
        dress(false);
        require(world.player(runner)->seek(0), "Courier cannot restart");
    }

    void simulate(unsigned keys, float dt, bool scripted) {
        const auto pressed = keys & ~lastKeys;
        lastKeys = keys;
        if (pressed & restart)
            reset();
        if (pressed & flight) {
            free = !free;
            yaw = std::atan2(facing.x, -facing.z);
            pitch = std::asin(facing.y);
        }
        const auto axis = [&](unsigned positive, unsigned negative) {
            return float(bool(keys & positive)) - float(bool(keys & negative));
        };
        if (free) {
            yaw += 1.8f * dt * axis(orbitRight, orbitLeft);
            pitch = glm::clamp(pitch + 1.8f * dt * axis(tiltUp, tiltDown), -1.45f, 1.45f);
            facing = {std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)};
            const vec3 side(std::cos(yaw), 0, std::sin(yaw));
            eye += 6.f * dt *
                   (facing * axis(boost, brake) + side * axis(right, left) + vec3(0, axis(suit, down), 0));
            return;
        }
        clock += dt;
        travel = scripted ? tick * .1f : travel + dt * (4.f + 2.f * axis(boost, brake));
        const int next = scripted ? tick / 60 : int(travel / 6);
        if (next > block) {
            block = next;
            loadBlock(block + 4);
            if (scripted) {
                laneIndex = lane(block);
                dress((block % 2) != 0);
                if (block == 1 || block == 3)
                    view = 3 - view;
            }
        }
        if (pressed & suit)
            dress(!blue);
        if (pressed & low)
            view = 2;
        if (pressed & high)
            view = 1;
        laneIndex = std::clamp(laneIndex + int(bool(pressed & right)) - int(bool(pressed & left)), -1, 1);
        x += glm::clamp(1.65f * laneIndex - x, -8.f * dt, 8.f * dt);
        if (travel >= gate * 6.f + 4) {
            if (std::abs(x - 1.65f * lane(gate)) < .7f && blue == bool(gate % 2))
                ++points;
            ++gate;
        }
        const vec3 player(x, 0, -travel);
        if (scripted)
            angle = .44f * std::sin(tick * .052359878f);
        else
            angle = std::remainder(angle + 1.4f * dt * axis(orbitRight, orbitLeft), glm::two_pi<float>());
        eye = player + vec3(5 * std::sin(angle), 2.72f, 5 * std::cos(angle));
        facing = glm::normalize(player + vec3(0, .82f, 0) - eye);
        require(world.move(runner, at(player) * glm::rotate(mat4(1), glm::pi<float>(), vec3(0, 1, 0)) * fit),
                "Lost runner");
        const auto gateAt = at({1.65f * lane(gate), 1, -gate * 6.f - 4});
        require(world.move(ring, gateAt) && world.glow(ring, colour(bool(gate % 2)) * 5.f), "Lost signal");
        // The camera drone tracks the runner continuously across block boundaries.
        const float signZ = -travel - 6.5f;
        require(world.move(monitor, at({-3.55f, 1.65f, signZ}) * glm::rotate(mat4(1), .47f, vec3(0, 1, 0))),
                "Lost screen");
    }

    void compose() {
        hud.clear();
        hud.target(view, {0, 0, 960, 540});
        // The line below the mirror shows the active suit colour.
        hud.rect({738, 14, 208, 122}, {.025f, .045f, .08f, .94f});
        hud.target(0, {742, 18, 200, 112});
        hud.rect({742, 130, 200, 3}, vec4(colour(blue), 1));
        hud.rect({16, 420, 214, 60}, {.018f, .031f, .065f, .94f});
        hud.rect({16, 420, 3, 60}, vec4(colour(blue), 1));
        hud.text(font, "SIGNAL CROSSING", {32, 431}, {12, 16}, vec4(1));
        hud.text(font, "SCORE " + std::to_string(points), {32, 456}, {9, 12}, {.99f, .79f, .42f, 1});
        hud.text(font, view == 1 ? "540P" : "360P", {177, 456}, {9, 12}, {.46f, .86f, 1, 1});
        const std::string_view help =
            free ? "FLIGHT   WASD MOVE    ARROWS LOOK    SPACE / SHIFT HEIGHT    BACKTICK RETURN"
                 : "MATCH THE RING    A/D LANE    SPACE SUIT    W/S SPEED    1/2 SCALE    R RESET";
        const float w = shift::font::width(help, 1.5f);
        hud.rect({480 - w / 2 - 14, 492, w + 28, 32}, {.018f, .031f, .065f, .92f});
        hud.text(font, help, {480 - w / 2, 502}, {9, 12}, vec4(.9f, .95f, 1, 1));
        pipe->present(hud);
    }

  public:
    Game(std::vector<std::byte> data, const gpu::Config& config, bool gpuSkin)
        : rig(std::move(data)), world({.vertexBytes = 16u << 20,
                                       .indexBytes = 8u << 20,
                                       .textureBytes = 4u << 20,
                                       .draws = 1024,
                                       .materials = 128},
                                      gpuSkin ? stage::Skin::gpu : stage::Skin::cpu) {
        const auto signModel = world.load(sign(), "Display");
        monitor = world.spawn(signModel);
        const auto& images = world.scene().textures;
        auto found = std::ranges::find(images, "Crossing type", &render::Texture::name);
        require(found != images.end(), "Missing HUD font");
        font = unsigned(found - images.begin());
        const auto* screen = world.material(signModel, "Monitor");
        require(screen, "Screen material missing");
        targets[0].material = unsigned(screen - world.scene().materials.data());
        render::MeshBuilder b;
        b.mesh(render::torus(1, .067f, 48, 10),
               b.material({.name = "Signal", .base = {.08f, .08f, .08f, 1}}));
        ring = world.spawn(world.load(b.finish(), "Gate"));
        reset();
        gpu::Quality quality{.photometric = true};
        quality.skinning = world.skinning();
        pipe = std::make_unique<gpu::Pipeline>(world.scene(), config, quality);
        require(!pipe->tracing(), "Expected raster rendering");
        pipe->setTargets(targets);
        for (unsigned i = 0; i < targets.size(); ++i)
            targetBytes += pipe->targetStorage(i);
        require(targetBytes > 0 && targetBytes < (256ull << 20), "Target allocation outside budget");
        std::cout << "Crossing " << (gpuSkin ? "GPU " : "CPU ") << pipe->adapter() << '\n';
    }
    bool frame(unsigned keys, bool scripted) {
        const auto start = Clock::now();
        const double elapsed =
            last == Clock::time_point{} ? 0 : std::chrono::duration<double>(start - last).count();
        last = start;
        const float dt = scripted ? 1.f / 60 : float(std::min(elapsed, .05));
        simulate(keys, dt, scripted);
        const auto updated = world.update(free ? 0.f : dt);
        if (!updated)
            throw std::runtime_error(std::string(updated.message()));
        const auto edited = world.sync(*pipe);
        if (edited)
            storage = *edited;
        const auto* skin = world.skinning();
        if (skin)
            require(skin->vertices() > 0 && storage.skinning > 0, "GPU skinning inactive");
        const auto stats = world.stats();
        require(stats.models == 9 && stats.objects == 9 && stats.sceneBytes < (32ull << 20),
                "Unexpected live model count or scene storage");
        require(storage.reserved + storage.retiring + storage.skinning < (96ull << 20),
                "Edit storage exceeded budget");
        gpu::Lighting sun;
        sun.ambient = {.10f, .14f, .28f};
        sun.direction = glm::normalize(vec3(.62f, 1, .26f));
        sun.radiance = {3.8f, 2.2f, 1.45f};
        sun.fogDensity = .055f;
        sun.fogColor = {.014f, .038f, .105f};
        sun.clear = vec4(sun.fogColor, 1);
        // Paint the approaching gate onto the tiles and keep a soft rim on the moving courier.
        const std::array lights{
            render::lights::Light{.position = {1.65f * lane(gate), 1.25f, -gate * 6.f - 4},
                                  .range = 4,
                                  .intensity = colour(bool(gate % 2)) * 10.f},
            render::lights::Light{
                .position = {x - 1.6f, 2.7f, -travel + 1.25f}, .range = 5, .intensity = {3, 8, 17}}};
        pipe->setLights(lights);
        const gpu::Effects effects{.center = {0, 0, -travel},
                                   .extent = 10,
                                   .indirect = 0,
                                   .feedback = 0,
                                   .reflections = 0,
                                   .samples = 1,
                                   .packedMotion = true,
                                   .finish = {.contrast = 1.09f, .saturation = 1.12f, .bloom = .18f}};
        auto draw = [&](unsigned id, vec3 from, vec3 direction) {
            const auto& t = targets[id];
            gpu::FrameStats::Totals report;
            const render::Perspective c{from, direction, .76f, float(t.width) / t.height, .05f, 80};
            pipe->renderTo(
                id, {.camera = c, .width = t.width, .height = t.height, .time = clock, .jitter = false}, sun,
                effects, world.policy(), &report);
            require(report.views == 1 && report.pixels == t.width * t.height,
                    "Missing or incorrectly sized camera submission");
            return unsigned(report.opaque.calls);
        };
        const auto rear = draw(0, {x, 1.18f, -travel - 2.65f}, glm::normalize(vec3(0, -.14f, 1)));
        const auto calls = draw(view, eye, facing);
        compose();
        if (!scripted)
            return true;
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        samples[tick] = {tick,
                         block,
                         points,
                         targets[view].width,
                         targets[view].height,
                         calls,
                         rear,
                         angle,
                         float(world.player(runner)->time()),
                         blue,
                         stats.sceneBytes,
                         edited ? edited->uploaded : 0,
                         storage.reserved,
                         edited ? edited->retiring : 0,
                         storage.skinning,
                         targetBytes,
                         elapsed * 1000.,
                         ms};
        if (++tick < ticks)
            return true;
        for (const auto& row : samples)
            row.print();
        return false;
    }
#ifndef __EMSCRIPTEN__
    void capture(const std::filesystem::path& out) { pipe->capture(out); }
#endif
};
} // namespace crossing
