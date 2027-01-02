// CPU contracts for simulated fire and smoke: the cells of a box, the caller's data, the steps of a frame, the
// region of the image that a box covers and the order in which volumes and blended surfaces draw.
#include "volume.hpp"
#include "../render/lights.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <cstdio>
#include <functional>
#include <limits>

namespace {
using namespace raysynapse::gpu;
using glm::vec3, glm::vec4, glm::mat4;
using detail::VolumePlan;
using Lamp = raysynapse::render::lights::Light;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "volume: FAILED %s\n", what.c_str());
        ++failures;
    }
}
void rejects(const std::function<void()>& f, const char* names) {
    try {
        f();
    } catch (const std::invalid_argument& e) {
        expect(std::string(e.what()).contains(names), std::string("message names ") + names + ": " + e.what());
        return;
    }
    expect(false, std::string("rejects ") + names);
}

void cells() {
    Volume v;
    for (const vec3 size : {vec3(.8f, 1.6f, .8f), vec3(1), vec3(10, 4.4f, 10), vec3(.1f, 6, .1f), vec3(200, 20, 50)})
        for (const unsigned most : {4096u, 65536u, 1u << 19, 1u << 21, 1u << 24}) {
            v.lower = vec3(3, -1, 2);
            v.upper = v.lower + size;
            const auto c = detail::volumeCells(v, most);
            const auto count = std::uint64_t(c.count.x) * c.count.y * c.count.z;
            expect(count <= most && glm::all(glm::lessThanEqual(c.count, glm::uvec3(detail::volumeAxis))), "a box stays within its cells");
            expect(c.count % 4u == glm::uvec3(0) && glm::all(glm::greaterThanEqual(c.count, glm::uvec3(8))), "fours of cells on each axis");
            expect(glm::all(glm::greaterThanEqual(vec3(c.count) * c.spacing, size * .998f)), "the cells cover the box");
        }
    v = {};
    const auto c = detail::volumeCells(v, 1u << 19);
    expect(c.count == glm::uvec3(64, 128, 64) && std::abs(c.spacing - .0125f) < 1e-5f && std::abs(c.scale - 1) < 1e-5f, "the default box");
    v.cells = 4096;
    expect(detail::volumeCells(v, 1u << 19).count.x == 12, "a volume may ask for fewer");
    v.scale = 4;
    expect(std::abs(detail::volumeCells(v, 1u << 19).scale - 4) < 1e-5f, "a scale of its own");
    expect(detail::reducedCells(1u << 19) == 65536 && detail::reducedCells(8192) == 4096 && detail::reducedCells(1u << 24) == 65536,
           "the reduced version keeps between 4096 and 65536 cells");
    expect(detail::volumeBytes({64, 128, 64}) < 70u << 20, "half a million cells stay under 70 MiB");
}

void mistakes() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto refuse = [](const std::function<void(Volume&)>& change, const char* names) {
        Volume v;
        change(v);
        rejects([&] { detail::validateVolume(v, 2); }, names);
    };
    detail::validateVolume({}, 0);
    refuse([](auto& v) { v.upper = v.lower; }, "Volume::upper");
    refuse([&](auto& v) { v.lower.x = nan; }, "Volume::upper");
    refuse([](auto& v) { v.cells = 100; }, "Volume::cells");
    refuse([](auto& v) { v.scale = -1; }, "Volume::scale");
    refuse([](auto& v) { v.rate = 5; }, "Volume::rate");
    refuse([](auto& v) { v.fade = 21; }, "fade");
    refuse([&](auto& v) { v.wind.y = nan; }, "wind");
    refuse([](auto& v) { v.flame.haze = -1; }, "FlameLook");
    refuse([](auto& v) { v.smoke.albedo.g = 1.1f; }, "SmokeLook");
    refuse([](auto& v) { v.smoke.firelight = -1; }, "firelight");
    refuse([](auto& v) { v.sparks.count = 1025; }, "VolumeSparks");
    refuse([](auto& v) { v.sparks.size = 0; }, "VolumeSparks");
    const std::vector<VolumeSource> many(9);
    refuse([&](auto& v) { v.sources = many; }, "8 sources");
    const std::array flat{VolumeSource{.radius = 0}}, wild{VolumeSource{.strength = 5}};
    refuse([&](auto& v) { v.sources = flat; }, "VolumeSource");
    refuse([&](auto& v) { v.sources = wild; }, "strength 0 to 4");
    const std::array thin{VolumeSolid{.radius = 0}}, box{VolumeSolid{.shape = VolumeShape::box, .b = {1, 0, 1}, .radius = 0}},
        bent{VolumeSolid{.turn = {2, 0, 0, 0}}};
    refuse([&](auto& v) { v.solids = thin; }, "radius above zero");
    refuse([&](auto& v) { v.solids = box; }, "half sizes");
    refuse([&](auto& v) { v.solids = bent; }, "unit quaternion");
    const std::array<std::uint8_t, 4> texels{};
    refuse([&](auto& v) { v.pattern = {texels, 3, 2, 1}; }, "VolumePattern");
    const std::array<unsigned, 1> lamp{2};
    refuse([&](auto& v) { v.lamps = lamp; }, "Volume::lamps");
    rejects([] { detail::validateVolumeGrid(17, 1u << 19); }, "Quality::volumes");
    rejects([] { detail::validateVolumeGrid(1, 100); }, "Quality::volumeCells");
    detail::validateVolumeGrid(0, 0);

    VolumePlan plan;
    plan.reserve(2, 1u << 15, false);
    std::array<Volume, 3> three;
    rejects([&] { plan.set(three, 0, 0); }, "Quality::volumes");
    three[0].id = three[1].id = 7;
    rejects([&] { plan.set(std::span(three).first(2), 0, 0); }, "Volume::id");
    rejects([&] { plan.set({}, -1, 0); }, "seconds");
    // A refused list changes nothing.
    three[1].id = 8;
    plan.set(std::span(three).first(2), 1. / 60, 0);
    three[1].scale = -1;
    rejects([&] { plan.set(std::span(three).first(2), 1. / 60, 0); }, "Volume::scale");
    expect(plan.state(1, 0).volumes == 2, "the last good list stays");
}

VolumePlan::Scene view(vec3 eye, vec3 at, glm::uvec2 size = {1280, 720}) {
    VolumePlan::Scene s;
    s.vp = glm::perspective(.7f, float(size.x) / float(size.y), .1f, 100.f) * glm::lookAt(eye, at, vec3(0, 1, 0));
    s.eye = eye;
    s.size = size;
    return s;
}
detail::VolumeFrame draw(VolumePlan& plan, const VolumePlan::Scene& scene, std::span<const Lamp> lamps = {}) {
    detail::VolumeFrame out;
    plan.frame(out, scene, lamps);
    return out;
}

void steps() {
    const auto near = view({0, 1, 3}, {0, .8f, 0});
    VolumePlan plan;
    plan.reserve(4, 1u << 15, false);
    std::vector<Volume> list(1);
    const auto frame = [&](double seconds) {
        plan.set(list, seconds, 0);
        const auto f = draw(plan, near);
        std::vector<detail::VolumeStep> taken;
        for (const auto& j : f.jobs)
            taken.insert(taken.end(), j.steps.begin(), j.steps.end());
        const auto job = f.jobs.empty() ? detail::VolumeJob{} : f.jobs[0];
        plan.recorded();
        return std::pair(taken, job);
    };
    auto [first, job] = frame(0);
    expect(first.size() == 1 && first[0].control.w == 1 && job.renew && job.voxels, "a new volume starts with clean air and one step, even paused");
    for (int i = 0; i < 30; ++i) {
        const auto [s, j] = frame(1. / 60);
        expect(s.size() == 1 && s[0].control.w == 0 && !j.renew && !j.voxels && std::abs(s[0].shift.w - 1.f / 60) < 1e-6f, "one step a frame at 60");
    }
    expect(frame(0).first.empty(), "no step while paused");
    unsigned taken = 0;
    for (int i = 0; i < 144; ++i) {
        const auto [s, j] = frame(1. / 144);
        taken += unsigned(s.size());
        expect(j.view.time.y >= 0 && j.view.time.y < 1.f / 59, "a frame between two steps looks a little ahead");
    }
    expect(taken >= 59 && taken <= 61, "60 steps a second at 144 frames");
    expect(frame(2).first.size() == 4, "a hitch takes no more than four steps");
    expect(frame(0).first.empty(), "and owes nothing afterwards");

    // The box moves by whole cells and keeps its gas. Its noise stays fixed in the world.
    const float h = detail::volumeCells(list[0], 1u << 15).spacing;
    const auto before = frame(1. / 60).second.view.anchor;
    list[0].lower.x += 2 * h, list[0].upper.x += 2 * h;
    const auto [moved, there] = frame(1. / 60);
    expect(moved[0].shift.x == 2 && moved[0].control.w == 0 && there.voxels && !there.renew, "a box moves by whole cells");
    expect(std::abs(there.view.anchor.x - before.x - 2 * h) < 1e-5f, "and its noise stays in the world");
    list[0].lower.x += 100, list[0].upper.x += 100;
    expect(frame(1. / 60).first[0].control.w == 1, "a box that jumps away starts again");
    list[0].lower.x -= 100, list[0].upper.x -= 100;
    (void)frame(1. / 60);
    list[0].reset = true;
    expect(frame(0).first[0].control.w == 1, "reset starts again");
    list[0].reset = false;

    // Solids and their pattern are recomputed when they change.
    const std::array wood{VolumeSolid{.a = {-.1f, .3f, 0}, .b = {.1f, .3f, 0}, .burn = 1}};
    list[0].solids = wood;
    expect(frame(1. / 60).second.voxels && !frame(1. / 60).second.voxels, "a solid is worked out once");
    std::array<std::uint8_t, 4> vents{0, 255, 0, 255};
    list[0].pattern = {vents, 2, 2, .3f};
    expect(frame(1. / 60).second.voxels && !frame(1. / 60).second.voxels, "so is a pattern");
    vents[0] = 9;
    expect(frame(1. / 60).second.voxels, "new texels count, in the same place too");

    // Two calls before a draw add up.
    plan.set(list, 1. / 60, 0);
    plan.set(list, 1. / 60, 0);
    expect(draw(plan, near).jobs[0].steps.size() == 2, "steps that no frame drew are still to do");
    plan.recorded();
    // A failed frame invalidates the state.
    plan.lost();
    const auto retry = draw(plan, near).jobs.at(0);
    expect(retry.cells.x > 0 && retry.steps.size() == 1 && retry.steps.front().control.w == 1 && retry.renew && retry.voxels,
           "loss can draw the retained volume before the next tick");
    const auto [again, fresh] = frame(1. / 60);
    expect(again[0].control.w == 1 && fresh.renew, "a lost frame starts again");
}

void places() {
    const auto near = view({0, 1, 8}, {0, .8f, 0});
    VolumePlan plan;
    plan.reserve(3, 1u << 15, false);
    std::vector<Volume> list(3);
    for (int i = 0; i < 3; ++i) {
        list[std::size_t(i)].id = 10u + unsigned(i);
        list[std::size_t(i)].lower += vec3(1.5f * float(i - 1), 0, float(-i));
        list[std::size_t(i)].upper += vec3(1.5f * float(i - 1), 0, float(-i));
    }
    plan.set(list, 1. / 60, 0);
    auto f = draw(plan, near);
    plan.recorded();
    expect(f.jobs.size() == 3 && f.jobs[0].distance > f.jobs[1].distance && f.jobs[1].distance > f.jobs[2].distance, "the farthest comes first");
    expect(plan.state(1, 5).drawn == 3 && plan.state(1, 5).bytes == 5 && plan.state(1, 5).reason.empty(), "the state counts them");
    std::array<unsigned, 3> slots{};
    for (const auto& j : f.jobs)
        slots[std::size_t(-std::lround(j.view.origin.z + .4f))] = j.slot;
    // The middle one is removed. The others keep their gas, regardless of their index in the list.
    list.erase(list.begin() + 1);
    std::swap(list[0], list[1]);
    plan.set(list, 1. / 60, 0);
    f = draw(plan, near);
    expect(f.jobs.size() == 2 && f.jobs[0].slot == slots[2] && f.jobs[1].slot == slots[0] && !f.jobs[0].renew && f.jobs[0].steps[0].control.w == 0,
           "a volume keeps its gas while the list changes");
    plan.recorded(); // The job's borrowed step span expires here.
    plan.set({}, 1. / 60, 0);
    expect(plan.empty() && draw(plan, near).jobs.empty(), "an empty list draws nothing");
}

void distance() {
    VolumePlan plan;
    plan.reserve(2, 1u << 15, false);
    std::vector<Volume> list(2);
    list[0].lower.z -= 90, list[0].upper.z -= 90; // Small on screen.
    list[1].lower.z += 50, list[1].upper.z += 50; // Behind the camera.
    const auto run = [&] {
        unsigned steps = 0;
        for (int i = 0; i < 120; ++i) {
            plan.set(list, 1. / 60, 0);
            const auto f = draw(plan, view({0, 1, 3}, {0, 1, 0}));
            for (const auto& j : f.jobs)
                steps += unsigned(j.steps.size());
            plan.recorded();
        }
        return steps;
    };
    const auto lazy = run();
    expect(lazy >= 58 && lazy <= 66 && plan.state(1, 0).slowed == 2, "far and unseen fires take a quarter of the steps");
    list[0].steady = list[1].steady = true;
    const auto all = run();
    expect(all >= 239 && all <= 241 && plan.state(1, 0).slowed == 0, "steady ones take them all");
}

void rays() {
    // The constants of the frame as the shaders use them: a pixel and an axial depth reconstruct the point, and
    // depth gives the axis.
    VolumePlan plan;
    plan.reserve(1, 1u << 15, false);
    const std::array one{Volume{}};
    const vec3 eye(1.2f, 1.9f, 2.6f), at(0, .7f, 0);
    const auto look = glm::lookAt(eye, at, vec3(0, 1, 0));
    const auto shifted = glm::translate(mat4(1), vec3(.0013f, -.0021f, 0)); // The subpixel shift.
    mat4 reversed(1);
    reversed[2][2] = -1, reversed[3][2] = 1;
    for (const bool parallel : {false, true})
        for (const bool turned : {false, true}) {
            auto scene = view(eye, at);
            auto lens = parallel ? glm::orthoRH_ZO(-1.6f, 1.6f, -.9f, .9f, .1f, 100.f) : glm::perspectiveRH_ZO(.7f, 1280.f / 720, .1f, 100.f);
            scene.vp = (turned ? reversed : mat4(1)) * shifted * lens * look;
            scene.orthographic = parallel;
            plan.set(one, 1. / 60, 0);
            const auto f = draw(plan, scene);
            plan.recorded();
            const auto& v = f.jobs.at(0).view;
            float worst = 0, axis = 0;
            for (const vec3 p : {vec3(0, .8f, 0), vec3(.3f, .2f, -.3f), vec3(-.35f, 1.5f, .1f)}) {
                const auto clip = scene.vp * vec4(p, 1);
                const vec3 ndc = vec3(clip) / clip.w;
                const vec3 across = vec3(v.right) * ndc.x + vec3(v.up) * ndc.y;
                const vec3 start = vec3(v.eye) + (parallel ? across : vec3(0)), ray = vec3(v.forward) + (parallel ? vec3(0) : across);
                const float depth = -(look * vec4(p, 1)).z;
                const vec3 back = vec3(v.origin) + v.origin.w * (start + ray * (depth / v.origin.w));
                worst = std::max(worst, glm::length(back - p));
                const float d = (v.depth.y - ndc.z * v.depth.w) / (ndc.z * v.depth.z - v.depth.x);
                axis = std::max(axis, std::abs(d - depth));
            }
            expect(worst < 2e-3f, "a ray meets the point it was made for, " + std::to_string(worst));
            expect(axis < 4e-3f, "depth gives the axial distance, " + std::to_string(axis));
        }
    // The region of the image that a box covers.
    const auto rect = [&](vec3 from, vec3 to) {
        plan.set(one, 1. / 60, 0);
        const auto f = draw(plan, view(from, to));
        plan.recorded();
        return f.jobs.at(0).rect;
    };
    const auto small = rect({0, .8f, 12}, {0, .8f, 0});
    expect(!small.empty() && small.low.x > 560 && small.high.x < 720 && small.low.y > 220 && small.high.y < 500, "a far box covers a few pixels");
    expect(rect({0, .8f, 12}, {0, .8f, 20}).empty() && rect({0, .8f, 6}, {8, .8f, 6}).empty(), "one behind or beside the view covers none");
    const auto inside = rect({0, .8f, .1f}, {0, .8f, -5});
    expect(inside.low == glm::ivec2(0) && inside.high == glm::ivec2(1280, 720), "from inside it covers all");
}

void lamps() {
    VolumePlan plan;
    plan.reserve(1, 1u << 15, false);
    const std::array own{0u, 2u};
    std::vector<Volume> list(1);
    list[0].lamps = own;
    list[0].lampScale = 3;
    std::vector<Lamp> all(8, Lamp{.range = 20, .intensity = vec3(1)});
    for (std::size_t i = 0; i < all.size(); ++i)
        all[i].position = {float(i) + 1, .8f, 0};
    all[7].intensity = vec3(1000);    // Distant but intense.
    all[1].range = .2f;               // Adjacent, but out of range.
    plan.set(list, 0, all.size());
    const auto f = draw(plan, view({0, 1, 5}, {0, .8f, 0}), all);
    const auto& v = f.jobs.at(0).view;
    expect(f.follows && v.follow.x == 2 && v.follow.y == 3 && v.follow.z == 6 && v.own.x == 0 && v.own.y == 2, "its own lamps follow the flame");
    expect(std::abs(v.beside[1].x * v.origin.w + v.origin.x - 3) < 1e-4f, "each has a place in the box");
    expect(v.ambient.w == 4 && v.lamps[0] == 7 && v.lamps[1] == 3 && v.lamps[2] == 4 && v.lamps[3] == 5, "the strongest others light the smoke");
}

void fallback() {
    VolumePlan plan;
    expect(plan.state(1, 0).technique == VolumeTechnique::off && !plan.state(1, 0).reason.empty(), "off says why");
    plan.reserve(1, 1u << 19, false);
    const std::array one{Volume{}};
    {
        const std::array sources{VolumeSource{}};
        std::array<VolumeMover, 2> movers{};
        movers[0].a = movers[0].b = glm::vec3(500);
        movers[1].velocity.x = 2;
        const std::array borrowed{Volume{.sources = sources, .movers = movers}};
        plan.set(borrowed, 0, 0);
    }
    expect(plan.state(1, 0).technique == VolumeTechnique::full && plan.state(1, 0).cells == glm::uvec3(64, 128, 64), "the full version");
    plan.shrink("No memory");
    const auto retry = draw(plan, view({0, 1, 3}, {0, .8f, 0})).jobs.at(0);
    expect(retry.renew && retry.voxels && retry.cells == glm::uvec3(32, 64, 32) && retry.steps.size() == 1 && retry.steps.front().control.w == 1,
           "reduced gas can restart without another setVolumes");
    expect(!retry.steps.empty() && retry.steps.front().counts.x == 1 && retry.steps.front().counts.z == 1 &&
               retry.steps.front().mover[2].x == 2,
           "recovery owns the original source and the selected mover");
    plan.set(one, 0, 0);
    const auto less = plan.state(2, 0);
    expect(less.technique == VolumeTechnique::reduced && less.reason == "No memory" && less.cells == glm::uvec3(32, 64, 32), "a full card gets the reduced one");
    plan.shrink("Still none");
    plan.set(one, 0, 0);
    expect(plan.state(2, 0).technique == VolumeTechnique::off && plan.empty(), "and then none, without an error");
    plan.reserve(1, 1u << 19, true);
    expect(plan.reduced() && !plan.state(2, 0).reason.empty(), "a choice is reported too");
}

void movers() {
    VolumePlan plan;
    plan.reserve(1, 1u << 15, false);
    std::vector<VolumeMover> all(40);
    for (std::size_t i = 0; i < all.size(); ++i) { // Small and slow ones first.
        all[i].a = all[i].b = {0, .5f, 0};
        all[i].radius = .01f;
        all[i].velocity = {0, 0, float(i) * 1e-3f};
    }
    for (unsigned i = 30; i < 34; ++i) // A body behind them in the list.
        all[i].radius = .2f, all[i].velocity = {3, 0, 0};
    all[39].a = all[39].b = glm::vec3(500); // Out of reach.
    std::vector<Volume> list(1);
    const auto step = [&](std::size_t count) {
        list[0].movers = std::span(all).first(count);
        plan.set(list, 1. / 60, 0);
        return draw(plan, view({0, 1, 3}, {0, .8f, 0})).jobs.at(0).steps[0];
    };
    const auto few = step(16);
    expect(few.counts.z == 16 && few.mover[2].z == 0 && plan.state(1, 0).moversSkipped == 0, "sixteen movers all count, in the order of the list");
    const auto most = step(all.size());
    expect(most.counts.z == 16 && plan.state(1, 0).moversSkipped == 23, "the state counts the movers beyond sixteen");
    unsigned fast = 0;
    for (unsigned i = 0; i < 16; ++i)
        fast += most.mover[3 * i + 2].x > 1;
    expect(fast == 4, "a large fast body counts wherever it stands in the list");
    expect(most.mover[2].z < most.mover[5].z, "the chosen movers keep the order of the list");
    all.resize(5000);
    (void)step(all.size());
    expect(plan.state(1, 0).moversSkipped == 4999 - 16, "the list has no limit of its own");
}

// A view that accumulates static frames must detect whether the smoke changes.
void rest() {
    VolumePlan plan;
    const auto near = view({0, 1, 3}, {0, .8f, 0});
    std::uint64_t seen = 0;
    std::vector<Volume> list;
    const auto rests = [&](double seconds) { // Result for a view before it draws the list.
        plan.set(list, seconds, 1);
        const bool same = plan.rests(seen);
        seen = plan.version();
        (void)draw(plan, near);
        plan.recorded();
        return same;
    };
    expect(plan.rests(0), "no smoke rests without a list");
    plan.reserve(2, 1u << 15, false);
    expect(rests(1. / 60) && rests(1. / 60), "an empty list rests while time goes on");
    list.resize(1);
    expect(!rests(0) && rests(0) && rests(0), "a new volume shows once, and then the same without time");
    expect(!rests(1. / 60) && !rests(1. / 60), "gas moves with time");
    expect(!rests(1e-4) && plan.state(1, 0).steps == 0, "and between two steps");
    expect(rests(0) && plan.rests(seen), "it rests when time stops, also without a new list");
    plan.set(list, 1. / 60, 1);
    (void)draw(plan, near);
    plan.recorded();
    expect(!plan.rests(seen), "another view has taken the step");
    (void)rests(0);
    const auto changes = [&](const std::function<void(Volume&)>& change, const char* what) {
        change(list[0]);
        expect(!rests(0) && rests(0), what);
    };
    changes([](auto& v) { v.flame.brightness = 2; }, "a brighter flame");
    changes([](auto& v) { v.smoke.density = 2; }, "thicker smoke");
    const std::array lamp{0u};
    changes([&](auto& v) { v.lamps = lamp; }, "a lamp that follows the flame");
    changes([](auto& v) { v.reset = true; v.reset = false; v.scale = 2; }, "another scale");
    list.emplace_back();
    expect(!rests(0) && rests(0), "a second volume");
    list.clear();
    expect(!rests(0) && rests(0), "no volume any more");
    list.resize(1);
    (void)rests(0), (void)rests(0);
    plan.shrink("No memory");
    expect(!plan.rests(seen), "a device that lost the gas starts it again");
    (void)draw(plan, near);
    plan.recorded();
    expect(!plan.rests(seen), "also for a view that draws after another");
    plan.set(list, 0, 1);
    auto hot = draw(plan, near);
    hot.jobs.at(0).view.up.w = 1;
    plan.waitForHaze(hot);
    plan.recorded();
    expect(!plan.rests(plan.version()), "haze that still waits comes later");
}

void order() {
    detail::VolumeFrame f;
    const auto job = [](float distance, bool visible) {
        detail::VolumeJob j;
        j.distance = distance;
        j.visible = visible;
        return j;
    };
    f.jobs = {job(9, true), job(8, true), job(7, false), job(5, true), job(1, true)};
    expect(!f.needsSceneCopy(), "smoke without heat haze needs no HDR scene copy");
    f.jobs[2].view.up.w = 1;
    expect(!f.needsSceneCopy(), "haze outside the camera does not request the scene");
    f.jobs.back().view.up.w = .01f;
    expect(f.needsSceneCopy(), "even the last group in front of glass can need the scene");
    f.jobs.back().view.up.w = 0;
    f.jobs.front().view.up.w = .1f;
    expect(f.needsSceneCopy(), "haze behind glass also needs the scene");
    const std::array<unsigned, 4> ids{0, 1, 2, 3};
    const std::array<float, 4> at{10, 6, 5.5f, 3};
    std::string said;
    const auto play = [&](std::span<const unsigned> some, std::size_t first) {
        said.clear();
        detail::interleave(some, f, first, [&](unsigned id) { return at[id]; },
                           [&](std::span<const unsigned> run) {
                               for (const auto id : run)
                                   said += char('a' + id);
                           },
                           [&](std::size_t from, std::size_t to) { said += std::to_string(from) + "-" + std::to_string(to) + " "; });
        return said;
    };
    expect(play(ids, 0) == "a0-3 bc3-4 d4-5 ", "back to front, with neighbours together: " + said);
    expect(play({}, 0) == "0-5 ", "without surfaces one pass is enough: " + said);
    expect(play(ids, 2) == "abc3-4 d4-5 ", "those behind glass are done: " + said);
    f.jobs.clear();
    expect(!f.needsSceneCopy(), "no scene copy without volumes");
    expect(play(ids, 0) == "abcd", "without volumes the surfaces draw as ever");

    std::vector<detail::VolumeRect> rects{{{0, 0}, {10, 10}}, {{20, 0}, {30, 10}}, {{9, 9}, {21, 12}}, {{50, 50}, {50, 60}}, {{40, 40}, {45, 45}}};
    detail::joinRects(rects);
    expect(rects.size() == 2 && rects[0].low == glm::ivec2(0) && rects[0].high == glm::ivec2(30, 12), "rectangles that touch become one, and empty ones go");
    expect(detail::VolumeRect{{1, 3}, {5, 6}}.over(2).high == glm::ivec2(3, 3), "a layer pixel covers what it touches");
}

void repeats() {
    const auto run = [] {
        VolumePlan plan;
        plan.reserve(1, 1u << 15, false);
        std::array one{Volume{}};
        std::vector<std::byte> all;
        for (int i = 0; i < 90; ++i) {
            one[0].wind.x = float(i) * .01f;
            plan.set(one, 1. / 75, 0);
            for (const auto& s : draw(plan, view({0, 1, 3}, {0, 1, 0})).jobs.at(0).steps) {
                const auto bytes = std::as_bytes(std::span(&s, 1));
                all.insert(all.end(), bytes.begin(), bytes.end());
            }
            plan.recorded();
        }
        return all;
    };
    expect(run() == run(), "the same input gives the same steps");
}
} // namespace

int main() {
    cells();
    mistakes();
    steps();
    places();
    distance();
    rays();
    lamps();
    fallback();
    movers();
    rest();
    order();
    repeats();
    if (failures)
        return 1;
    std::puts("volume: all checks passed");
    return 0;
}
