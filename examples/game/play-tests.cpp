// SPDX-License-Identifier: MIT
// Night Shift play contract. Runs the full shift on the CPU with scripted
// input, restarts it and checks picking layers and pool limits. No device.
// Pass night-line.pack as the first argument to repeat it in the real hall.
#include "game.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace render = raysynapse::render;
constexpr float tick = 1.f / 60;

void check(bool ok, std::string_view message) {
    if (!ok) {
        std::cerr << "Night Shift check failed. " << message << '\n';
        std::exit(1);
    }
}

bool mentions(const shift::Game& game, std::string_view text) {
    for (const auto& note : game.notes())
        if (note.find(text) != std::string::npos)
            return true;
    return false;
}

void renderScale() {
    using shift::Game;
    using raysynapse::gpu::Device;
    using raysynapse::gpu::Pipeline;
    // Different sizes expose accidental inclusion of the dormant full view
    // or counting the monitor twice while toggling a retained pair.
    using Charge = std::array<std::uint64_t, 3>;
    constexpr std::array<std::uint64_t, 4> kept{11, 222, 130, 110};
    check(Game::targetCharges(kept, false, true) == Charge{233, 240, 473} &&
              Game::targetCharges(kept, true, true) == Charge{251, 222, 473},
          "A retained switch should only move bytes between active and idle");
    check(Game::targetCharges({11, 110, 130, 0}, true, false) == Charge{251, 0, 251} &&
              Game::targetCharges({11, 222, 0, 0}, false, false) == Charge{233, 0, 233},
          "Active-only layouts should charge the monitor once and report zero idle");
    check(Game::targetCharges({11, 222, 130, 0}, true, true) == Charge{} &&
              Game::targetCharges({}, false, false) == Charge{},
          "A missing configured target must invalidate the report");
    constexpr auto feedPixels = Game::feedPixels;
    check(Game::smallViews(1920, 1080, 1) && Game::smallViews(1280, 720, 1.5f),
          "Prepare both layouts within one 1080p image per layout");
    check(!Game::smallViews(1920, 1080, 1.5f) && !Game::smallViews(2560, 1440, .75f) &&
              !Game::smallViews(63, 720, 1) && !Game::smallViews(1280, 0, 1),
          "No automatic spare on oversized or invalid windows and render images");
    const auto full = Game::splitTargets(1920, 1080, {1, 1});
    check(full && (*full)[1].width == 2880 && (*full)[2].width == 1440 && (*full)[3].width == 1440,
          "Both camera layouts should fit at 1080p, at 1.5 times its size");
    const auto paired = Game::splitTargets(1920, 1080, {1, .75f});
    check(paired && (*paired)[1].width == 2880 && (*paired)[1].height == 1620 &&
              (*paired)[2].width == 1080 && (*paired)[3].width == 1080 && (*paired)[3].height == 1215,
          "Retain the full camera when split views request a different resolution");
    check(!Game::splitTargets(3840, 2160, {1, 1}), "Count every image of both layouts against the limit");
    const auto odd = Game::splitTargets(1601, 900, {1, 1});
    check(odd && (*odd)[2].width > (*odd)[3].width && (*odd)[3].width == 1200, "Keep the extra pixel on the right");
    check(!Game::splitTargets(63, 1080, {1, 1}) && !Game::splitTargets(1920, 0, {1, 1}) &&
              !Game::splitTargets(3840, 2160, {1.5f, 1.5f}),
          "Refuse a spare view if split is unavailable or both layouts exceed the budget");
    for (const bool split : {false, true}) {
        const unsigned views = split ? 2 : 1;
        const unsigned width = 3840 / views;
        const auto forward = Game::viewImage<Device>(width, 2160, 2, split);
        check(forward.width == width * 2 && forward.height == 4320, "Forward 4K should keep 2x scale");
        // The scene draws at two thirds of the image. Up to 1080p it keeps the window's own size.
        const auto normal = Game::viewImage<Pipeline>(width / 2, 1080, 1, split);
        check(normal.width == width / 2 * 3 / 2 && normal.height == 1620, "Pipeline 1080p should draw a 1.5x image");
        const auto high = Game::viewImage<Pipeline>(1280 / views, 720, 1.5f, split);
        check(high.width == 2880 / views && high.height == 1620, "Pipeline 720p should keep 1.5x scale");
        for (const unsigned height : {1440u, 2160u, 2880u, 4320u})
            for (const float scale : {1.f, 2.f}) {
                const unsigned side = height * 16 / 9 / views;
                const auto capped = Game::viewImage<Pipeline>(side, height, scale, split);
                const auto pixels = feedPixels + std::uint64_t(views) * capped.width * capped.height;
                check(pixels <= Game::imagePixels && pixels > Game::imagePixels * 99 / 100,
                      "Large windows should use the whole image budget and stay inside the mirror's limit");
                check(std::abs(double(capped.width) - double(capped.height) * side / height) < 1e-3 * capped.width,
                      "Pipeline cap must preserve each viewport's aspect");
            }
        // The lighter look keeps a 1.5x image up to 1280 x 720 and never draws more than that one.
        const auto small = Game::viewImage<Pipeline>(1280 / views, 720, 1, split, true);
        check(small.width == 1920 / views && small.height == 1080, "The lighter look should keep 720p smooth");
        for (const unsigned height : {1077u, 1440u, 2160u}) {
            const auto light = Game::viewImage<Pipeline>(height * 16 / 9 / views, height, 1, split, true);
            const auto pixels = std::uint64_t(views) * light.width * light.height;
            check(pixels <= 1920 * 1080 && pixels > 1920 * 1080 * 99 / 100, "The lighter look should stop at 1080p");
        }
        const auto less = Game::viewImage<Pipeline>(width, 2160, .75f, split);
        const auto whole = Game::viewImage<Pipeline>(width, 2160, 1, split);
        check(std::abs(less.height - .75 * whole.height) < 2, "A lower scale should draw fewer pixels at 4K too");
    }
}

#ifdef SHIFT_SURFACES
void checkFinishes(const render::Scene& scene) {
    const auto finish = [&](std::string_view name) -> const render::Material& {
        const auto it = std::ranges::find(scene.materials, name, &render::Material::name);
        check(it != scene.materials.end() && it->albedo >= 0 && it->normal >= 0, "Missing station finish");
        const auto& t = scene.textures.at(it->albedo);
        check(t.width == 256 && t.height == 256 && t.format == render::Format::srgb8 && t.levels == 9 &&
                  t.bytes.size() == 87381 * 4 && t.bytes.back() == 255,
              "Incomplete colour mip chain");
        return *it;
    };
    const auto& green = finish("Green marble");
    const auto& wood = finish("Walnut");
    const auto& gold = finish("Brushed brass");
    check(scene.textures[green.albedo].bytes != scene.textures[wood.albedo].bytes &&
              scene.textures[wood.albedo].bytes != scene.textures[gold.albedo].bytes,
          "Distinct finishes should have distinct colours");
    check(finish("Platform verde").albedo == green.albedo, "The platform should reuse the marble");
    const auto& stone = finish("Platform ash");
    bool shared = false;
    for (int i = 0; i < 4; ++i)
        shared |= finish("Terrazzo " + std::to_string(i)).albedo == stone.albedo;
    check(shared, "The platform should reuse the limestone");
}
#endif

// A caller-built stand-in hall with the floor material the emblem looks for.
render::Scene stubHall(const char* floorName) {
    render::MeshBuilder b;
    const auto floor = b.material({.name = floorName, .base = {.1f, .1f, .1f, 1}});
    const auto counter = b.material({.name = "Counter", .base = {.5f, .3f, .1f, 1}, .roughness = .4f});
    auto tiles = render::plane(14, 9, 14, 9);
    shift::props::transform(tiles,
                            shift::props::at({0, 0, 1.5f}) * shift::props::turnX(-shift::props::pi / 2));
    b.mesh(std::move(tiles), floor);
    b.mesh(render::box(4.29f, shift::layout::counterTop, shift::layout::counterDepth), counter,
           shift::props::at({0, .5f * shift::layout::counterTop, .5f * shift::layout::counterDepth}));
    b.group(glm::translate(glm::mat4(1), glm::vec3(0, 3.6f, .5f)), {}, "Seconds");
    return b.finish();
}

shift::Input press(bool shift::Input::*button) {
    shift::Input in;
    in.*button = true;
    return in;
}

// Returns the step count to the win, with the state at that moment.
struct Run {
    unsigned steps = 0;
    glm::vec3 eye{0};
    std::uint64_t ticks = 0;
};
Run finish(shift::Game& game, unsigned limit = 900) {
    Run run;
    while (!game.won() && run.steps < limit) {
        game.step(game.autopilot(), tick);
        ++run.steps;
    }
    check(game.won(), "Scripted play did not clear the line");
    run.eye = game.eye();
    run.ticks = game.status().ticks;
    return run;
}

glm::mat4 world(shift::Game& game, std::string_view name) {
    for (const auto& node : game.scene().nodes)
        if (node.name == name)
            return node.world;
    throw std::runtime_error("Missing scene node " + std::string(name));
}

void cutaway() {
    render::MeshBuilder builder;
    const auto steel = builder.material({.name = "Blued steel"});
    auto geometry = render::box(.2f, 2.f, .2f);
    shift::props::transform(geometry, shift::props::at({3.7f, 1, 4.47f}));
    shift::props::append(geometry, render::box(.2f, .2f, .2f));
    builder.mesh(std::move(geometry), steel);
    auto scene = builder.finish();
    const auto size = scene.indices.size();
    shift::Cutaway cut;
    cut.prepare(scene, scene.draws.size());
    check(scene.draws.size() == 2 && scene.indices.size() == size &&
              scene.draws[0].indexCount + scene.draws[1].indexCount == size,
          "The cutaway must keep all triangles and separate the pillar from other steel");
    render::game::World world(scene, shift::layer::world);
    const auto base = world.policy(shift::layer::outside);
    const glm::vec3 aisle{3.065f, 0, 3.47f};
    const auto view = cut.policy(base, aisle);
    check(cut.columns[0] == 0 && cut.columns[1] == 2 && view.hidden == 2 &&
              cut.policy(base, aisle, false).hidden == 0 && cut.policy(base, {0, 0, 2.3f}).hidden == 0,
          "Only an obstructing pillar in the split view should disappear");
}

void clerkAndCamera(shift::Game& game) {
    namespace clerk = shift::props::clerk;
    const auto camera = press(&shift::Input::portrait);
    const auto reset = press(&shift::Input::reset);
    game.step(reset, tick);
    const auto home = game.eye();
    const auto hip = [&] {
        return glm::vec3(world(game, "Clerk Pelvis") * glm::vec4(clerk::pivots[clerk::pelvis], 1));
    };
    const auto hand = [&] {
        return glm::vec3(world(game, "Clerk Glove.R") * glm::vec4(clerk::pivots[clerk::gloveR], 1));
    };
    const auto start = hip();
    for (int i = 0; i < 60; ++i)
        game.step({}, tick);
    check(glm::length(hip() - start) > .001f, "Idle must move the clerk");
    check(hand().y < 1.f, "The clerk must start with gloves down");
    game.step(camera, tick);
    check(game.status().fly && game.eye().z < home.z - .5f, "C frames the clerk from the counter");
    for (int i = 0; i < 83; ++i)
        game.step({}, tick);
    check(hand().y > 1.32f, "The salute should bring the right glove to the cap");
    check(game.focusDistance() > .70f && game.focusDistance() < .80f, "Portrait should focus on the face");
    const auto onTiles = world(game, "Night Shift body shadow")[3];
    for (int i = 0; i < 125; ++i)
        game.step({.up = 1}, tick);
    check(game.focusDistance() == 1.85f, "Leaving the portrait should restore the normal focus");
    check(game.eye().y > 3 && hip().y < .85f && hand().y < 1.f &&
              world(game, "Night Shift body shadow")[3] == onTiles,
          "Flight must leave a grounded, resting clerk");
    game.step(camera, tick);
    check(!game.status().fly && game.eye() == home && game.status().target == shift::Target::key,
          "C must restore the walking camera and aim");
    game.step(press(&shift::Input::split), tick);
    bool liftedL = false, liftedR = false;
    for (int i = 0; i < 72; ++i) {
        game.step({.right = 1}, tick);
        const auto height = [&](std::string_view name, float x) {
            const auto m = world(game, name);
            const auto centre = m * glm::vec4(x, 0, .035f, 1);
            return centre.y - std::hypot(m[0].y * .05f, m[2].y * .10f);
        };
        const float left = height("Clerk Boot.L", .088f), right = height("Clerk Boot.R", -.088f);
        check(std::abs(std::min(left, right)) < .0001f, "One boot must meet the floor in every stride");
        liftedL |= left > .05f;
        liftedR |= right > .05f;
    }
    check(liftedL && liftedR && hip().x > 1.f, "Both feet must take steps across the hall");
    game.step(press(&shift::Input::split), tick);
    game.step(reset, tick);

    // Gaze also works from ordinary flight without the portrait shortcut.
    clerk::Motion motion;
    const auto gaze = [&](float frameTime) {
        motion.advance({0, 0, 0}, 0, frameTime, {0, 1.31f, 1}, {0, 0, -1}, true, false);
    };
    gaze(.1f);
    gaze(.1f);
    check(motion.greet > 3.f, "A passing glance must not restart a gesture");
    gaze(.05f);
    check(motion.greet == 0.f, "Looking back at the clerk should trigger a greeting");
    for (int i = 0; i < 12; ++i)
        gaze(.1f);
    motion.advance({0, 0, 0}, 0, tick, {0, 1.31f, 1}, {0, 0, -1}, true, true);
    check(motion.greet > 1.f, "A second cue must not interrupt a salute");
    for (int i = 0; i < 28; ++i)
        gaze(.1f);
    check(motion.greet > 3.f, "Watching the clerk must not loop the salute");
}

// A frozen camera can move, but no scene node (including the clock, held
// key, clerk joints, train and particles) may advance, even on a transition.
void freezeRoundTrip(shift::Game& game, bool backtick = false) {
    const auto& status = game.status();
    const auto before = status;
    const std::string message(before.message);
    const auto eye = game.eye();
    const auto zoom = game.zoom();
    const auto revision = game.scene().deform.revision;
    const auto snapshot = [&] {
        std::vector<std::pair<glm::mat4, bool>> nodes;
        for (const auto& node : game.scene().nodes)
            nodes.emplace_back(node.world, node.visible);
        return nodes;
    };
    const auto saved = snapshot();
    const auto unchanged = [&] {
        check(status.ticks == before.ticks && status.step == before.step && status.target == before.target &&
                  status.holding == before.holding && status.inspecting == before.inspecting &&
                  status.parcels == before.parcels && status.parcelAimed == before.parcelAimed &&
                  status.sparks == before.sparks && status.flashlight == before.flashlight &&
                  status.weather == before.weather && status.motes == before.motes &&
                  status.split == before.split && status.message == message,
              "Freeze must not advance the shift or consume game actions");
        check(snapshot() == saved && game.scene().deform.revision == revision,
              "Freeze changed a world transform, visibility or dynamic geometry");
    };
    auto controls = press(&shift::Input::freeze);
    controls.zoom = zoom > 1; // Preserve the live button through a partial zoom.
    controls.interact = controls.remove = controls.spawn = controls.weather = controls.split = true;
    controls.flashlight = controls.portrait = true;
    controls.forward = controls.up = 1;
    controls.yaw = .07f;
    controls.pitch = .03f;
    game.step(controls, .1f);
    check(status.frozen && status.fly && game.zoom() == zoom, "P should preserve the current lens");
    const auto start = game.eye();
    check(start.x == eye.x && start.z == eye.z && std::abs(start.y - eye.y) <= .0121f,
          "Frozen flight must begin at the player camera including walking bob");
    unchanged();
    game.step(shift::Input{.zoom = controls.zoom}, .1f);
    check(game.eye() == start && game.zoom() == zoom, "Frozen camera inherited velocity or zoom drift");
    controls.freeze = false;
    controls.zoom = !controls.zoom;
    for (int i = 0; i < 7; ++i)
        game.step(controls, .1f);
    check(status.frozen && game.eye().y > start.y + .2f && game.zoom() == (controls.zoom ? 2 : 1),
          "Movement and zoom must work from a frozen view, even during inspection");
    unchanged();
    controls.fly = backtick;
    controls.freeze = !backtick;
    game.step(controls, .1f);
    check(!status.frozen && status.fly == before.fly && game.eye() == eye && game.zoom() == zoom,
          "Return should restore the exact prior camera mode, eye and zoom");
    unchanged();
}

void freezeInMotion(shift::Game& game) {
    const auto reset = press(&shift::Input::reset);
    const auto replay = [&](bool freeze) {
        game.step(reset, tick);
        game.step(press(&shift::Input::interact), tick);
        shift::Input move;
        move.right = .8f;
        move.yaw = .1f;
        move.pitch = .03f;
        move.zoom = true;
        move.spawn = true;
        game.step(move, .08f);
        check(game.status().holding && game.status().parcels == 1 && game.zoom() > 1 && game.zoom() < 2,
              "Freeze control needs a falling parcel, walking inertia and a partial zoom");
        const auto key = world(game, "Night Shift key");
        if (freeze)
            freezeRoundTrip(game);
        game.step({}, tick);
        check(game.status().ticks == 3 && world(game, "Night Shift key") != key, "The shift must resume");
        return world(game, "Night Shift key"); // Tracks eye, heading, pitch, sway and zoom.
    };
    const auto control = replay(false);
    check(replay(true) == control, "First resumed step diverged from uninterrupted play");
    game.step(press(&shift::Input::freeze), tick);
    game.step(reset, tick);
    check(!game.status().frozen && !game.status().fly && !game.status().ticks && !game.status().holding &&
              !game.status().parcels && game.eye() == shift::layout::start && game.zoom() == 1,
          "Reset must discard a paused shift");
}

void shiftAndRestart(shift::Game& game) {
    check(!game.won() && game.status().step == shift::Step::findKey, "A new shift starts at the key");
    check(game.status().target == shift::Target::key, "The key starts under the crosshair");
    const auto parked = world(game, "Night Meridian express");
    const auto first = finish(game);
    check(world(game, "Night Meridian express") == parked, "Wait for the route before departing");
    check(game.status().sparks == shift::sparkSlots, "The lever should throw its sparks");
    freezeRoundTrip(game);
    for (int i = 0; i < 150; ++i)
        game.step({}, tick);
    check(world(game, "Night Meridian express")[3].x > parked[3].x + .5f,
          "The train must leave platform seven");
    check(game.won() && game.status().sparks == 0, "Sparks must expire and the win must hold");
    const auto train = world(game, "Night Meridian express");
    freezeRoundTrip(game, true);
    game.step({}, tick);
    check(world(game, "Night Meridian express")[3].x > train[3].x, "The train must depart again after P");

    game.step(press(&shift::Input::reset), tick);
    check(!game.won() && game.status().step == shift::Step::findKey && game.status().ticks == 0,
          "Reset returns to the start");
    check(world(game, "Night Meridian express") == parked, "Reset should return the sleeper");
    const auto second = finish(game);
    check(first.steps == second.steps && first.ticks == second.ticks && first.eye == second.eye,
          "The same input must replay the same shift");
    std::cout << "  cleared in " << first.steps << " steps, repeated after reset\n";
    game.step(press(&shift::Input::reset), tick);
    freezeInMotion(game);
}

// Check handedness independently of the projector. A mirrored print would
// otherwise pass the area check.
void ticketGeometry(const render::Scene& scene, const render::Draw& draw) {
    const auto& ink = scene.textures.at(scene.materials[draw.material].albedo);
    check(ink.width == 384 && ink.height == 256 && ink.levels == 9 && ink.format == render::Format::srgb8,
          "The parcel print needs its complete sRGB mip chain");
    const auto red = [&](unsigned x, unsigned y) {
        const auto i = 4 * (y * ink.width + x);
        return ink.bytes[i] > ink.bytes[i + 1] + 90;
    };
    check(red(24, 115) && !red(359, 115), "Track panel must be on the left");
    const auto vertex = [&](unsigned i) {
        const auto& v = scene.vertices.at(scene.indices.at(draw.firstIndex + i));
        const float u = (v.uv.x - .5f) * .128f, z = (v.uv.y - .5f) * (.128f / 1.5f);
        const float c = std::cos(.035f), s = std::sin(.035f);
        const glm::vec3 expected{.084f + c * u - s * z, .1104f, .064f + s * u + c * z};
        check(glm::length(v.position - expected) < .00001f && v.normal.y > .99f,
              "Print should lie upright on the wrapper with its header towards -Z");
        return v.position;
    };
    float area = 0;
    for (unsigned i = 0; i < draw.indexCount; i += 3) {
        const auto a = vertex(i);
        const auto n = glm::cross(vertex(i + 1) - a, vertex(i + 2) - a);
        check(n.y > 0, "Ticket must face up");
        area += .5f * n.y;
    }
    check(std::abs(area - .128f * .128f / 1.5f) < 1e-7f, "Ticket coverage is missing or duplicated");
}

std::vector<int> ticketRoots(const render::Scene& scene, unsigned expected) {
    std::vector<bool> shown;
    scene.updateVisibility(shown);
    std::vector<int> roots, active;
    const render::Draw* first = nullptr;
    for (const auto& d : scene.draws) {
        if (scene.materials[d.material].name != "Night Shift parcel label")
            continue;
        if (!first) {
            first = &d;
            ticketGeometry(scene, d);
        }
        check(d.firstIndex == first->firstIndex && d.indexCount == first->indexCount,
              "Slots should reuse the same clipped triangles");
        const auto& label = scene.nodes[d.node];
        check(label.parent >= 0 && std::ranges::find(roots, label.parent) == roots.end(),
              "A slot must have exactly one ticket");
        roots.push_back(label.parent);
        const auto wrapper = std::ranges::find_if(scene.draws, [&](const auto& other) {
            return scene.nodes[other.node].parent == label.parent &&
                   scene.materials[other.material].name == "Night Shift parcel paper";
        });
        check(wrapper != scene.draws.end() && shown[d.node] == shown[wrapper->node] &&
                  label.world == scene.nodes[wrapper->node].world,
              "Ticket and wrapper must move and hide together");
        if (shown[d.node])
            active.push_back(label.parent);
    }
    check(roots.size() == shift::parcelSlots && active.size() == expected, "Unexpected ticket count");
    return active;
}

void ticketFinish(const shift::Crew& crew) {
    shift::Game matte(render::Scene{}, crew), gloss(render::Scene{}, crew, true);
    const auto material = [](const render::Scene& scene) -> const render::Material& {
        for (const auto& draw : scene.draws)
            if (scene.materials[draw.material].name == "Night Shift parcel label")
                return scene.materials[draw.material];
        throw std::runtime_error("Missing parcel label");
    };
    const auto& original = material(matte.scene());
    const auto& printed = material(gloss.scene());
    check(original.orm == -1 && printed.orm >= 0 && printed.roughness == original.roughness &&
              matte.scene().textures.size() + 1 == gloss.scene().textures.size(),
          "Only the glossy ticket should add one shared map");
    const auto& ink = gloss.scene().textures.at(printed.albedo);
    const auto& orm = gloss.scene().textures.at(printed.orm);
    check(ink.bytes == matte.scene().textures.at(original.albedo).bytes &&
              orm.format == render::Format::rgba8 && orm.levels == 9 && orm.width == 384 &&
              orm.height == 256 && orm.bytes.size() == ink.bytes.size(),
          "The same artwork needs a separate linear roughness chain");

    // Independent bake from the final sRGB print. All printed colours stay
    // below red code 220, even with grain. The untouched stock stays above.
    std::size_t offset = 0;
    for (unsigned level = 0; level < orm.levels; ++level) {
        const auto w = orm.width >> level, h = orm.height >> level;
        const auto dx = orm.width / w, dy = orm.height / h;
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x, offset += 4) {
                unsigned covered = 0;
                for (unsigned j = y * dy; j < (y + 1) * dy; ++j)
                    for (unsigned i = x * dx; i < (x + 1) * dx; ++i)
                        covered += ink.bytes[4 * (j * orm.width + i)] < 220;
                const auto expected = std::lround(255.0 * (1.0 - (1.0 - .38f) * covered / (dx * dy)));
                check(orm.bytes[offset + 1] == expected && orm.bytes[offset] == 255 &&
                          orm.bytes[offset + 2] == 255 && orm.bytes[offset + 3] == 255,
                      "Gloss must follow ink coverage, including cutouts and the last 3x2 reduction");
            }
    }
}

void layersAndPools(shift::Game& game) {
    using shift::Target;
    const auto& status = game.status();
    // The lever is locked without the key, and the key leaves the picks once held.
    check(status.target == Target::key, "Expected the key in view");
    game.step(press(&shift::Input::interact), tick);
    check(status.holding && status.step == shift::Step::throwLever, "E takes the key");
    game.step({}, tick);
    check(status.target != Target::key, "A held key must not be pickable");
    namespace layer = shift::layer;
    check(game.playerLayers() == layer::firstPerson, "The visitor should see the key in the hand");
    game.step(press(&shift::Input::portrait), tick);
    check(status.fly && game.playerLayers() == layer::outside, "The view of the clerk should not show the held key");
    game.step(press(&shift::Input::portrait), tick);
    check(!status.fly && status.holding && game.playerLayers() == layer::firstPerson, "The key should return to the hand");

    // Eight parcels fit, a ninth is refused with a message, X removes them.
    ticketRoots(game.scene(), 0);
    for (unsigned i = 0; i < shift::parcelSlots; ++i)
        game.step(press(&shift::Input::spawn), tick);
    check(status.parcels == shift::parcelSlots, "All parcel slots should fill");
    game.step(press(&shift::Input::spawn), tick);
    check(status.parcels == shift::parcelSlots && status.message.find("X REMOVES") != std::string_view::npos,
          "A full shelf must refuse and say why");

    // Face the settled stack. X sees parcels, E does not.
    shift::Input down;
    down.pitch = -.4f;
    game.step(down, tick);
    for (int i = 0; i < 120; ++i)
        game.step({}, tick);
    check(status.parcelAimed && status.target != Target::parcel, "Parcels answer only to X");
    const auto full = ticketRoots(game.scene(), shift::parcelSlots);
    const auto draws = game.scene().draws.size();
    game.step(press(&shift::Input::remove), tick);
    const auto left = ticketRoots(game.scene(), shift::parcelSlots - 1);
    const auto removed = std::ranges::find_if(full, [&](int id) {
        return std::ranges::find(left, id) == left.end();
    });
    check(removed != full.end(), "X should hide the aimed slot");
    const auto& slot = game.scene().nodes.at(*removed);
    const auto axis = slot.world[0];
    auto turn = press(&shift::Input::spawn);
    turn.yaw = 1.f;
    game.step(turn, tick);
    check(slot.visible && glm::length(slot.world[0] - axis) > .5f && game.scene().draws.size() == draws,
          "The released slot should rotate with the next parcel without adding a draw");
    check(ticketRoots(game.scene(), shift::parcelSlots) == full, "Reusing a slot must restore one ticket");
    turn.spawn = false;
    turn.yaw = -1.f;
    game.step(turn, tick);
    for (int i = 0; i < 120; ++i)
        game.step({}, tick);
    check(status.parcelAimed, "The original stack should still be in sight");
    for (unsigned i = shift::parcelSlots; i > 0; --i) {
        game.step(press(&shift::Input::remove), tick);
        check(status.parcels == i - 1, "X should remove one parcel");
        if (i == shift::parcelSlots)
            check(slot.visible, "X on the stack must spare the newest off-axis ticket");
    }
    ticketRoots(game.scene(), 0);
    game.step(press(&shift::Input::remove), tick);
    check(status.parcels == 0 && status.message.find("NO PARCELS") != std::string_view::npos,
          "Removing from an empty floor must explain itself");
}

// Backtick must stow an inspected key both ways, or inspection locks the new camera.
void inspectAndFly(shift::Game& game) {
    const auto& status = game.status();
    const auto use = press(&shift::Input::interact), fly = press(&shift::Input::fly);
    shift::Input away, ahead, turn, rise, both = fly;
    away.yaw = shift::props::pi;
    ahead.forward = rise.up = 1;
    turn.yaw = .5f * shift::props::pi;
    both.interact = true;
    const auto repeat = [&](const shift::Input& in, int count) {
        for (int i = 0; i < count; ++i)
            game.step(in, tick);
    };
    const auto worlds = [&] {
        std::vector<glm::mat4> all;
        for (const auto& node : game.scene().nodes)
            all.push_back(node.world);
        return all;
    };
    game.step(press(&shift::Input::reset), tick);
    const auto home = game.eye();
    game.step(use, tick);
    game.step(away, tick);
    repeat(ahead, 15);
    game.step({}, 0); // Zero-length steps freeze the clock, so only input moves anything.
    const auto walked = game.eye();
    const auto carried = worlds();
    check(status.holding && walked.z > home.z + .2f, "The held key must not block walking");

    const auto inspect = [&] {
        game.step(use, 0);
        check(status.inspecting && status.holding, "E should inspect the held key");
        const auto shown = worlds();
        game.step(turn, 0);
        check(worlds() != shown, "Look should turn the inspected key");
    };
    for (const auto& toggle : {fly, both})
        for (const bool open : {true, false})
            for (const bool flying : {true, false}) {
                if (open)
                    inspect();
                game.step(toggle, 0);
                check(status.fly == flying && status.holding && !status.inspecting && worlds() == carried,
                      "Backtick should leave the key in the hand and the pose unchanged");
            }

    inspect();
    game.step(fly, tick);
    repeat(rise, 45);
    const auto hover = game.eye();
    check(hover.y > walked.y + 1, "Space should climb after inspection");
    game.step(turn, tick);
    repeat(ahead, 20);
    check(std::abs(game.eye().x - hover.x) > .5f, "Look and W should steer the flight");
    inspect();
    freezeRoundTrip(game, true);
    game.step(fly, tick);
    check(!status.fly && !status.inspecting && status.holding && glm::length(game.eye() - walked) < .001f,
          "Landing should stow the key at the walking position");
    repeat(ahead, 15);
    check(game.eye().z > walked.z + .2f, "Walking should resume along the old heading");
    (void)finish(game);
    game.step(press(&shift::Input::reset), tick);
    check(!status.holding && !status.fly && game.eye() == home && status.target == shift::Target::key,
          "Reset should restore the original start");
}

// Zoom is held, takes the same time at any step rate and leaves the key in
// frame.
void zoom(shift::Game& game) {
    const auto& status = game.status();
    const auto held = press(&shift::Input::zoom), reset = press(&shift::Input::reset);
    const auto repeat = [&](const shift::Input& in, int count, float dt) {
        for (int i = 0; i < count; ++i)
            game.step(in, dt);
    };
    // A small vertical miss is close enough for aim assist at 1x. The prompt
    // must use the lens being drawn, even partway through the zoom.
    game.step(reset, tick);
    shift::Input offset{};
    offset.pitch = .06f;
    game.step(offset, tick);
    check(status.target == shift::Target::key, "Aim assist should find the key before zoom");
    game.step(held, .1f);
    const auto during = status.target;
    game.step(held, 0);
    check(during == status.target && during != shift::Target::key,
          "Zoom and the interaction prompt disagree");
    for (const int rate : {30, 60, 120}) {
        const float dt = 1.f / float(rate);
        game.step(reset, dt);
        game.step({}, dt);
        check(game.zoom() == 1, "The default view must stay at exactly 1x");
        repeat(held, rate / 10, dt);
        check(std::abs(game.zoom() - 1.58299f) < 1e-3f, "Zoom must not depend on the step rate");
        repeat(held, rate / 10, dt);
        check(game.zoom() == 2, "Holding zoom should reach exactly 2x within .2 s");
        repeat({}, rate / 5, dt);
        check(game.zoom() == 1, "Releasing zoom should return to exactly 1x within .2 s");
    }
    repeat(held, 5, tick);
    auto both = held;
    both.reset = true;
    game.step(both, tick);
    check(game.zoom() == 1, "Reset must clear the zoom");

    // The shift starts looking straight at the key, which gives its node and the
    // view axis.
    const auto& nodes = game.scene().nodes;
    const auto counter = shift::props::at(shift::layout::key) * shift::props::turnY(shift::layout::keyYaw);
    std::size_t key = 0;
    const auto matches = [&](const glm::mat4& world) {
        float most = 0;
        for (int i = 0; i < 4; ++i)
            most = std::max(most, glm::length(world[i] - counter[i]));
        return most < 1e-4f;
    };
    while (key < nodes.size() && !matches(nodes[key].world))
        ++key;
    check(key < nodes.size(), "The key should start on the counter");
    const auto axis = glm::normalize(shift::layout::key - game.eye());
    const auto onScreen = [&] { // Offset from the crosshair as a tangent, magnified by the lens.
        const auto to = glm::vec3(nodes[key].world[3]) - game.eye();
        const float depth = glm::dot(to, axis);
        return (to - depth * axis) * (game.zoom() / depth);
    };
    game.step(press(&shift::Input::interact), tick);
    check(status.holding, "E takes the key");
    repeat({}, 30, tick); // It travels from the counter to the hand.
    const auto normal = onScreen();
    repeat(held, 12, tick);
    check(game.zoom() == 2 && glm::length(onScreen() - normal) < .05f,
          "The held key should keep its place on screen at 2x");

    // Inspection overrides a held zoom. Stowing the key hands it back.
    auto away = held, use = held;
    away.yaw = shift::props::pi;
    use.interact = true;
    game.step(away, tick);
    game.step(use, tick);
    check(status.inspecting, "E should inspect the held key while zoomed");
    repeat(held, 12, tick);
    check(status.inspecting && game.zoom() == 1, "Inspection must return to 1x");
    game.step(use, tick);
    repeat(held, 12, tick);
    check(!status.inspecting && game.zoom() == 2, "A held zoom should resume after inspection");
    game.step(reset, tick);
}

void freezeDust(shift::Game& game) {
    const auto& status = game.status();
    const auto& scene = game.scene();
    const auto centre = [&](unsigned q) {
        const auto i = scene.deform.firstVertex + q * 4;
        return (scene.vertices.at(i).position + scene.vertices.at(i + 2).position) * .5f;
    };
    std::vector<glm::vec3> before;
    for (unsigned q = 0; q < status.motes; ++q)
        before.push_back(centre(q));
    const auto ticks = status.ticks;
    const auto revision = scene.deform.revision;
    game.step(shift::Input{.zoom = true, .freeze = true}, tick);
    const auto start = game.eye();
    check(status.frozen && game.zoom() == 1, "P + Z must start on the live lens");
    const auto zoom = press(&shift::Input::zoom);
    for (int i = 0; i < 12; ++i)
        game.step(zoom, tick);
    check(game.zoom() == 2 && scene.deform.revision == revision,
          "Holding the simultaneous Z should zoom without rewriting stationary dust");
    auto move = zoom;
    move.right = 1;
    move.yaw = .25f;
    for (int i = 0; i < 5; ++i)
        game.step(move, .1f);
    check(glm::length(game.eye() - start) > .5f && scene.deform.revision > revision,
          "Moving the frozen camera must refresh the dust");
    unsigned matched = 0;
    for (unsigned q = 0; q < status.motes; ++q) {
        const auto p = centre(q);
        const auto normal = scene.vertices.at(scene.deform.firstVertex + q * 4).normal;
        check(glm::dot(normal, glm::normalize(game.eye() - p)) > .999f, "Dust still faces the old lens");
        // The near fade may reveal previously hidden motes by the old camera.
        if (glm::distance(p, start) > shift::air::lensClear + .01f) {
            check(std::ranges::any_of(before, [&](glm::vec3 v) { return glm::distance(v, p) < 1e-5f; }),
                  "Frozen motes must not advance in world space");
            ++matched;
        }
    }
    check(matched > 0, "No common dust samples");
    game.step(press(&shift::Input::freeze), tick);
    check(!status.frozen && status.ticks == ticks && game.zoom() == 1 && status.motes == before.size(),
          "Returning must restore the original lens and dust coverage");
    for (unsigned q = 0; q < status.motes; ++q)
        check(centre(q) == before[q], "The original dust order and positions must return exactly");
}

void gradeControls() {
    using shift::Grade;
    constexpr Grade stock{};
    check(stock.valid() && stock.exposure() == 1.12f && stock.temperature == 0 &&
              stock.contrast == 1.13f && stock.saturation == 1.07f,
          "Omitted controls must preserve the authored Night Shift grade");
    constexpr Grade low{-4, -1, .5f, 0}, high{4, 1, 1.8f, 2};
    check(low.valid() && high.valid() && low.exposure() == 1.12f / 16 && high.exposure() == 1.12f * 16,
          "Studio endpoints should use the same exposure stops");
    Grade value;
    const auto& options = shift::gradeOptions;
    check(options[0].parse(value, "-.5") && options[1].parse(value, "0.25") &&
              options[2].parse(value, "1.8") && options[3].parse(value, "0") &&
              value == Grade{-.5f, .25f, 1.8f, 0},
          "Parsing one grade field should preserve all other fields");
    const auto saved = value;
    for (const auto& option : options)
        for (auto token : {"", " 1", "1.0x", "1 ", "nan", "-inf", "1e999", "0x1"})
            check(!option.parse(value, token) && value == saved, "A malformed grade token must be atomic");
    check(!options[0].parse(value, "4.0000001") && !options[1].parse(value, "-1.00001") &&
              !options[2].parse(value, "1.80000001") && !options[3].parse(value, "-.00001") &&
              value == saved,
          "Reject out-of-range grade values before narrowing");
    raysynapse::gpu::Finish finish;
    finish.bloom = .14f;
    finish.shutter = .32f;
    finish.defocus = 3.f;
    const auto expected = finish;
    value.apply(finish);
    check(finish.temperature == .25f && finish.contrast == 1.8f && finish.saturation == 0,
          "The supplied display settings should replace the existing values");
    stock.apply(finish);
    auto original = expected;
    original.contrast = 1.13f;
    original.saturation = 1.07f;
    check(finish == original, "Restoring the original grade changed unrelated finish fields");
}

void liveGrade(shift::Game& game) {
    using shift::Grade;
    const auto toggle = press(&shift::Input::grade);
    const auto reset = press(&shift::Input::reset);
    check(!game.toggleGrade() && !game.gradeEnabled(), "J requires an explicit grade");
    constexpr Grade selected{1, -.25f, 1.25f, .8f};
    check(game.setGrade(selected) && game.gradeEnabled() && game.currentGrade() == selected,
          "A Pipeline grade should become active immediately");
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    for (const auto bad : {Grade{nan, 0, 1, 1}, Grade{0, inf, 1, 1}, Grade{0, 0, nan, 1},
                           Grade{0, 0, 1, -inf}, Grade{-5, 0, 1, 1}, Grade{0, -2, 1, 1},
                           Grade{0, 0, .49f, 1}, Grade{0, 0, 1, 2.1f}})
        check(!game.setGrade(bad) && game.gradeEnabled() && game.currentGrade() == selected,
              "An invalid live edit should preserve the last valid grade");
    game.step(press(&shift::Input::freeze), tick);
    const auto ticks = game.status().ticks;
    game.step(toggle, tick);
    check(game.status().frozen && game.status().ticks == ticks && !game.gradeEnabled() &&
              game.currentGrade() == Grade{},
          "J must restore the authored grade without advancing the shot");
    check(!game.setGrade({0, 0, 1, nan}) && !game.gradeEnabled(), "Invalid input enabled a disabled grade");
    game.step(toggle, tick);
    check(game.status().ticks == ticks && game.currentGrade() == selected, "J lost the saved grade");
    game.step(reset, tick);
    check(game.gradeEnabled() && game.currentGrade() == selected, "R must preserve an applied grade");
    game.step(toggle, tick);
    check(!game.gradeEnabled() && !game.status().frozen, "J should work during play too");
}

void layerView(shift::Game& game) {
    const auto toggle = press(&shift::Input::layers);
    game.step(toggle, tick);
    check(!game.layersEnabled(), "I must do nothing on Pipeline without layer inspection");
    game.configureLighting(false, true, true);
    check(game.layersEnabled(), "Layer inspection should start enabled on request");
    if (!game.status().split)
        game.step(press(&shift::Input::split), tick);
    game.step(press(&shift::Input::freeze), tick);
    const auto ticks = game.status().ticks;
    const auto eye = game.eye();
    game.step(toggle, tick);
    check(!game.layersEnabled() && game.status().frozen && game.status().split &&
              game.status().ticks == ticks && game.eye() == eye,
          "I must restore normal shading without moving the frozen split view");
    game.step(toggle, tick);
    check(game.layersEnabled() && game.status().ticks == ticks, "I must return to the same frozen frame");
    game.step(press(&shift::Input::reset), tick);
    check(game.layersEnabled() && !game.status().frozen, "R must preserve inspection");
    game.step(toggle, tick);
    check(!game.layersEnabled(), "I must work during ordinary play");
}

void keepPreference(shift::Game& game) {
    const auto toggle = press(&shift::Input::keep);
    const auto reset = press(&shift::Input::reset);
#ifdef SHIFT_KEEP_SPLIT_TARGETS
    constexpr bool startup = true;
#else
    constexpr bool startup = false;
#endif
    check(game.keepSplit() == startup, "The build option should only set the starting preference");
    game.step(toggle, tick);
    check(game.keepSplit() == startup, "K must not change a forward session");
    game.step(press(&shift::Input::layers), tick);
    check(!game.layersEnabled(), "I must not enable layer inspection on forward");
    check(!game.setGrade({1, 0, 1, 1}) && !game.toggleGrade(), "Forward must not accept a grade");
    check(!game.emitterFilter(), "Forward must use the unfiltered signal mesh");
    game.configureLighting(false, false, false, /*spotShadows=*/true, /*filter=*/false);
    check(!game.emitterFilter(), "Pipeline must honor the signal filter bypass");
    game.configureLighting(false, false);
    check(game.emitterFilter(), "Pipeline must resolve the signal lamp draw by default");
    game.setKeepSplit(false);
    game.step(press(&shift::Input::freeze), tick);
    const auto ticks = game.status().ticks;
    game.step(toggle, tick);
    check(game.keepSplit() && game.status().frozen && game.status().ticks == ticks,
          "K must change the layout preference without leaving a frozen view");
    check(!game.splitReady() && game.targetBytes(0) == -1 && game.targetBytes(1) == -1 &&
              game.targetBytes(2) == -1 && game.targetBytes(3) == -1,
          "A request without a device cannot report allocated targets");
    game.step(reset, tick);
    check(game.keepSplit() && !game.status().frozen, "R should preserve the player's target preference");
    game.step(toggle, tick);
    check(!game.keepSplit(), "K should release a retained layout on the next draw");
    liveGrade(game);
    layerView(game);
}

void modes(shift::Game& game) {
    const auto& status = game.status();
    game.step(press(&shift::Input::reset), tick);
    const auto home = game.eye();
    game.step(press(&shift::Input::fly), tick);
    shift::Input rise;
    rise.up = 1;
    for (int i = 0; i < 60; ++i)
        game.step(rise, tick);
    check(status.fly && game.eye().y > home.y + 1, "Space should climb in free flight");
    game.step(press(&shift::Input::fly), tick);
    check(!status.fly && glm::length(game.eye() - home) < .001f, "Backtick returns to the walking camera");

    // Walking straight ahead stops at the counter.
    shift::Input ahead;
    ahead.forward = 1;
    for (int i = 0; i < 240; ++i)
        game.step(ahead, tick);
    check(game.eye().z >= shift::layout::walkMin.y - .001f, "The counter must stop the player");

    // Bad input is neutral rather than fatal.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    shift::Input bad;
    bad.forward = bad.yaw = bad.pitch = nan;
    const auto before = game.eye();
    game.step(bad, nan);
    check(glm::length(game.eye() - before) < .01f, "Nonfinite input must not move the player");

    // The built-in effect is opt-in. A host can replace it or veto a toggle.
    check(!status.weather && !status.motes, "The shift starts with clear air");
    game.step(press(&shift::Input::weather), tick);
    check(status.weather && status.motes > 0, "T should stage dust in the default hall");
    freezeDust(game);
    game.step(press(&shift::Input::weather), tick);
    check(!status.weather && !status.motes, "Clearing the air must retire the motes");
    game.onWeather([](bool) { return false; });
    game.step(press(&shift::Input::weather), tick);
    check(!status.weather && !status.motes, "A rejected custom toggle should keep the air clear");
    game.onWeather([](bool) { return true; });
    game.step(press(&shift::Input::weather), tick);
    check(status.weather, "The weather hook should switch on");
    game.step(press(&shift::Input::reset), tick);
    check(status.weather && status.step == shift::Step::findKey, "Reset keeps view and weather choices");
}

void play(const char* name, render::Scene hall, const shift::Crew& crew, bool projected) {
    std::cout << name << '\n';
    shift::Game game(std::move(hall), crew);
    check(mentions(game, "No floor tiles") != projected, "Unexpected emblem path");
    check(game.scene().draws.size() > 40 && game.scene().textures.size() >= 2, "Props are missing");
    clerkAndCamera(game);
    shiftAndRestart(game);
    layersAndPools(game);
    inspectAndFly(game);
    zoom(game);
    modes(game);
    keepPreference(game);
}

// The joints of both arms through one salute, which author/coat.py uses to move the cloth.
void writeSalute(const char* path) {
    namespace c = shift::props::clerk;
    constexpr std::array arms{c::upperR, c::foreR, c::gloveR, c::upperL, c::foreL, c::gloveL};
    c::Motion clerk;
    clerk.greet = 4;
    for (int i = 0; i < 60; ++i) // Stand still first.
        clerk.advance({0, 0, 0}, 0, 1 / 60.f, {0, 1.5f, 2}, {0, 0, -1}, true, false);
    std::ofstream out(path);
    out << "{\n\"about\": \"The clerk's arms through one salute, written by game-play-tests --salute. Each row holds "
           "the time in seconds, how far the hand is raised, then a quaternion (x, y, z, w) and the joint position "
           "in metres for every name, in the frame of the chest.\",\n"
           "\"names\": [\"Arm.R\", \"Forearm.R\", \"Glove.R\", \"Arm.L\", \"Forearm.L\", \"Glove.L\"],\n\"rows\": [\n";
    const auto number = [&](double value) { out << ',' << std::round(value * 1e4) / 1e4; };
    constexpr int last = 87;
    for (int i = 0; i <= last; ++i) {
        clerk.greet = float(i) / 30;
        const auto frame = clerk.frame(2);
        const auto chest = glm::inverse(frame.parts[c::chest]);
        out << '[' << std::round(clerk.greet * 1e4) / 1e4;
        out << ',' << std::round(frame.salute * 1e3) / 1e3;
        for (const auto joint : arms) {
            const auto place = chest * frame.parts[joint];
            auto turn = glm::normalize(glm::quat_cast(place));
            turn = turn.w < 0 ? -turn : turn;
            const glm::vec3 at = place * glm::vec4(c::pivots[joint], 1);
            for (const double value : {turn.x, turn.y, turn.z, turn.w, at.x, at.y, at.z})
                number(value);
        }
        out << (i < last ? "],\n" : "]\n");
    }
    out << "]\n}\n";
    if (!out.flush())
        throw std::runtime_error(std::string("Cannot write ") + path);
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--salute") {
            writeSalute(argv[2]);
            return 0;
        }
        if (argc != 3)
            throw std::invalid_argument("Usage: game-play-tests night-line.pack folder-with-night-shift.pack, or --salute FILE.json");
        const auto crew = shift::loadCrew(argv[2]);
        renderScale();
        gradeControls();
        ticketFinish(crew);
        cutaway();
        play("Stub hall with terrazzo", stubHall("Terrazzo 0"), crew, true);
        play("Stub hall with plain floor", stubHall("Concrete"), crew, false);
        play("Empty hall", {}, crew, false);
        const std::filesystem::path pack = argv[1];
        std::cout << "Night Line pack\n";
        shift::Game game(pack, argv[2]);
        for (const auto& note : game.notes())
            std::cout << "  note " << note << '\n';
        check(!mentions(game, "No floor tiles"), "The emblem should project onto the hall floor");
#ifdef SHIFT_SURFACES
        checkFinishes(game.scene());
#endif
        clerkAndCamera(game);
        shiftAndRestart(game);
        layersAndPools(game);
        inspectAndFly(game);
        zoom(game);
        modes(game);
        keepPreference(game);
    } catch (const std::exception& error) {
        std::cerr << "Night Shift play failed. " << error.what() << '\n';
        return 1;
    }
    std::cout << "Night Shift play checks passed\n";
}
