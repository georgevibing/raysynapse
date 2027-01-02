// SPDX-License-Identifier: MIT
#include "../../passes/volume.hpp"
#include "../../pipeline.hpp"
#include "../../../render/lights.hpp"
#include <glm/gtc/matrix_transform.hpp>

#include <cstdio>
#include <string>

namespace {
using namespace raysynapse::gpu::passes::volume;
using namespace raysynapse::gpu::detail;
using raysynapse::gpu::passes::volume::Batch;

void check(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}

VolumeFrame scene(std::span<const VolumeStep> steps) {
    VolumeFrame frame;
    frame.layerScale = 2;
    const auto add = [&](unsigned slot, unsigned count, VolumeRect box) {
        auto& job = frame.jobs.emplace_back();
        job.slot = slot;
        job.cells = {16, 20, 32};
        job.voxels = true;
        job.steps = steps.first(count);
        job.visible = !box.empty();
        job.rect = box;
    };
    add(2, 1, {{2, 8}, {24, 48}});
    add(0, 4, {});
    add(1, 0, {{20, 40}, {70, 90}});
    auto& jobs = frame.jobs;
    jobs[0].view.sparks.x = 65;
    jobs[2].view.up.w = 1;
    jobs[2].view.sparks.x = 1024;
    jobs[2].view.follow.x = 1;
    jobs[2].view.own.x = 2;
    frame.follows = true;
    return frame;
}

void simulation(const VolumeFrame& frame) {
    Schedule schedule;
    schedule.prepare(frame, 3, 3);
    const auto work = schedule.simulation();
    std::size_t next = 0;
    const auto expect = [&](Pass pass, unsigned mask) -> const Batch& {
        check(next < work.size() && work[next].pass == pass && work[next].jobs == mask, "kernel order and selection");
        return work[next++];
    };
    expect(Pass::voxels, 3);
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned mask = i ? 2 : 3;
        const auto& carry = expect(Pass::advect, mask);
        check(carry.gas(1) == 1 - i % 2 && carry.groups(frame.jobs[1]) == glm::uvec3(4, 5, 8), "gas ping pong");
        check(expect(Pass::diverge, mask).target == 1, "initial pressure");
        for (unsigned j = 0; j < 9; ++j)
            check(expect(Pass::pressure, mask).target == j % 2, "pressure ping pong");
        expect(Pass::project, mask);
    }
    const auto& fly = expect(Pass::fly, 1);
    check(fly.constants(frame.jobs[0]) == 0 && fly.groups(frame.jobs[0]).x == 2, "spark constants");
    check(expect(Pass::measure, 3).groups(frame.jobs[1]) == glm::uvec3(2, 3, 4), "flame groups");
    expect(Pass::settle, 3);
    expect(Pass::follow, 4);
    check(next == work.size() && schedule.follows(), "follow while paused");
    check(latest(frame.jobs[0], 1) == 0 && latest(frame.jobs[1], 1) == 1 && latest(frame.jobs[2], 0) == 0, "odd, even and paused gas");
    unsigned visible = 0;
    schedule.lighting().each(frame, [&](unsigned, const VolumeJob& job) { visible = visible * 10 + job.slot; });
    check(visible == 21, "lighting uses visible slots in view order");
    schedule.prepare(frame, 3, 2);
    check(!schedule.follows(), "invalid lamp suppressed");
    schedule.prepare(frame, 3, 0);
    check(!schedule.follows(), "removed light list");
    schedule.prepare(frame, 3, 3);
    check(schedule.follows(), "restored light list");
    schedule.prepare({}, 0, 0);
    check(schedule.simulation().empty() && !schedule.lighting().jobs, "empty input clears all selections");
}

template <class Test>
void reject(std::string_view reason, Test test) {
    try {
        test();
    } catch (const std::invalid_argument& issue) {
        if (issue.what() == reason)
            return;
        throw;
    }
    throw std::runtime_error("Malformed smoke composition accepted");
}

void composition(const VolumeFrame& frame) {
    constexpr glm::uvec2 size{81, 101};
    const auto initial = [](unsigned slot) { return unsigned(slot == 1); };
    Composition layers;
    struct Interrupted {};
    std::string work;
    unsigned order = 0, speaker = 0, first = 0;
    std::vector<VolumeRect> depths, marches, copies, joins;
    const auto draw = [&](unsigned begin, unsigned end, char fail = 0) {
        work.clear();
        depths.clear();
        marches.clear();
        copies.clear();
        joins.clear();
        order = 0;
        const auto mark = [&](char phase) {
            work += phase;
            if (phase == fail)
                throw Interrupted{};
        };
        layers.record(begin, end,
            [&](const Group& group, auto rects) {
                mark('D');
                first = group.first;
                depths.assign(rects.begin(), rects.end());
            },
            [&](const Group& group) {
                mark('M');
                group.march([&](unsigned, const Plume& job, const VolumeRect& rect) {
                    check(job.gas == 1, "wrong gas after an odd step or a pause");
                    order = 10 * order + job.slot;
                    marches.push_back(rect);
                });
            },
            [&](auto rects) {
                mark('H');
                copies.assign(rects.begin(), rects.end());
            },
            [&](const Group& group) {
                mark('J');
                speaker = group.speaker;
                check(group.haze == !copies.empty(), "join uses an unwritten heat snapshot");
                joins.assign(group.here.begin(), group.here.end());
                group.sparks([&](unsigned i, unsigned slot, unsigned instances) {
                    mark('S');
                    check((i == 0 && slot == 2 && instances == 65) || (i == 2 && slot == 1 && instances == 1024),
                          "wrong spark job, slot or count");
                });
            });
    };

    layers.open(frame, size, initial);
    check(layers.extent() == glm::uvec2(41, 51), "odd layer size");
    draw(1, 2);
    check(work.empty(), "offscreen run touched depth");
    draw(0, 2);
    check(work == "DMJS" && first == 0 && speaker == 0 && order == 2, "cold smoke behind glass");
    check(depths.size() == 1 && depths.front().low == glm::ivec2(1, 4) && depths.front().high == glm::ivec2(35, 45),
          "joint depth interval");
    draw(1, 3);
    check(work == "MHJS" && speaker == 2 && order == 1, "blends preserve depth");
    check(copies.size() == 1 && copies.front().low == glm::ivec2(0, 14) && copies.front().high == glm::ivec2(81, 101),
          "heat margin clipped to scene");
    layers.depthChanged(); // Glass or an opaque background reader wrote depth.
    draw(1, 3);
    check(work == "DMHJS" && first == 2 && depths.at(0).low == glm::ivec2(1, 4), "depth rebuild for late group");
    draw(0, 3);
    check(work == "MHJSS" && order == 21 && speaker == 2 && marches.size() == 2 && joins.size() == 1 &&
          marches[0].high == glm::ivec2(12, 24) && marches[1].low == glm::ivec2(10, 20) &&
          joins[0].high == glm::ivec2(70, 90), "back-to-front march and single full-size join");

    // Stop at each native boundary, including failure with warm depth.
    for (const char fail : std::string("DMHJS")) {
        if (fail == 'D')
            layers.depthChanged();
        try {
            draw(0, 3, fail);
            throw std::runtime_error("recording failure ignored");
        } catch (const Interrupted&) {
            check(work.back() == fail, "recording continued after failure");
        }
        draw(0, 3);
        check(work == "DMHJSS", "abandoned group leaked a valid depth layer");
    }
    reject("Invalid smoke layer interval", [&] { draw(2, 4); });
    check(work.empty(), "invalid run reached recorder");

    reject("Invalid smoke gas index", [&] { layers.open(frame, size, [](unsigned) { return 2u; }); });
    auto other = frame;
    other.jobs[2].view.sparks.x = -1;
    reject("Invalid spark or lamp count", [&] { layers.open(other, size, initial); });
    other.jobs[2].view.sparks.x = 0;
    other.jobs[2].rect.high.x = 82;
    reject("Invalid smoke bounds", [&] { layers.open(other, size, initial); });
    reject("Invalid smoke layer interval", [&] { draw(0, 3); });
    check(work.empty(), "refused view drew the previous one");

    other.layerScale = 1;
    other.jobs[2].rect = {{56, 70}, {80, 100}};
    other.jobs[2].view.up.w = 0;
    layers.open(other, size, initial);
    other.jobs.clear(); // The draw cannot consult the mutable input again.
    draw(2, 3);
    check(work == "DMJ" && first == 2 && depths.size() == 2 && depths[0].low == glm::ivec2(2, 8) &&
          depths[1].high == glm::ivec2(80, 100) && joins.size() == 1 && joins.front().low == glm::ivec2(56, 70),
          "a disjoint plume postponed until after glass needs depth even in the first run");
    draw(0, 1);
    check(work == "MJS", "wrong disjoint depth cache");
    layers.open({}, size, initial);
    draw(0, 0);
    check(work.empty(), "empty view drew stale plumes");
}

// A late canvas timeout submits simulation, but returns false for the picture.
// Retry the same list with no setVolumes between the attempts.
void visible() {
    raysynapse::gpu::Effects view;
    check(shown(view), "ordinary view lost its smoke");
    view.measurement = raysynapse::gpu::Measurement::illuminance;
    check(!shown(view), "smoke covered a light meter");
    view.measurement = raysynapse::gpu::Measurement::exposed;
    check(shown(view), "exposed measurement lost its smoke");
    view.measurement = {};
    for (int layer : {raysynapse::gpu::Finish::shadedNormals, raysynapse::gpu::Finish::albedoMip, raysynapse::gpu::Finish::layers}) {
        view.finish.debug = layer;
        check(!shown(view), "smoke covered an inspected surface");
    }
    view.finish.debug = int(raysynapse::gpu::PictureLayer::light);
    check(shown(view), "a layer of light lost its smoke");
}

void retry() {
    VolumePlan plan;
    plan.reserve(1, 1u << 19, false);
    std::array<raysynapse::gpu::Volume, 1> list{};
    list[0].steady = true;
    VolumePlan::Scene view;
    view.eye = {0, 1, 3};
    view.size = {1280, 720};
    view.vp = glm::perspective(.7f, 16.f / 9, .1f, 100.f) * glm::lookAt(view.eye, glm::vec3(0, .8f, 0), glm::vec3(0, 1, 0));
    Schedule schedule;
    Gas gas;
    enum class Result { shown, earlyWait, timeout, abandoned };
    const auto draw = [&](Result result, unsigned expected, bool reset = false) {
        Pending pending;
        if (result == Result::earlyWait) {
            pending.submitted();
            return false;
        }
        VolumeFrame frame;
        plan.frame(frame, view, std::span<const raysynapse::render::lights::Light>{});
        schedule.prepare(frame, 1, 3);
        const auto& job = frame.jobs.at(0);
        check(job.visible && job.steps.size() == expected, "warm frame or retry has unexpected steps");
        if (expected)
            check((job.steps.front().control.w != 0) == reset, "unexpected volume restart");
        pending.encoded(plan, frame, [&](unsigned slot) -> Gas& {
            check(!slot, "wrong gas slot");
            return gas;
        });
        if (result == Result::abandoned)
            return false;
        pending.submitted();
        pending.submitted(); // The display list can follow an accepted scene.
        return result == Result::shown;
    };
    plan.set(list, 0, 0);
    check(draw(Result::shown, 1, true) && gas.now == 1, "cold gas");
    plan.set(list, 1. / 60, 0);
    check(!draw(Result::earlyWait, 0) && gas.now == 1, "wait before simulation");
    check(!draw(Result::timeout, 1) && gas.now == 0, "accepted prefix advances once");
    check(draw(Result::shown, 0) && gas.now == 0, "retry reuses the accepted prefix");
    plan.set(list, 1. / 60, 0);
    check(!draw(Result::abandoned, 1) && gas.now == 0, "throw before submission");
    check(draw(Result::shown, 1) && gas.now == 1, "retry abandoned steps");
    plan.set(list, 2. / 60, 0);
    check(!draw(Result::timeout, 2) && gas.now == 1 && draw(Result::shown, 0), "even steps");
    plan.shrink("allocation refused");
    check(draw(Result::shown, 1, true), "reduced same-list restart");
    plan.set(list, 1. / 60, 0);
    check(draw(Result::shown, 1), "next tick resumes");
}

void refusal(const VolumeFrame& original, std::span<const VolumeStep> steps) {
    Schedule schedule;
    const auto reject = [&](auto change) {
        auto frame = original;
        change(frame.jobs[0]);
        schedule.prepare(original, 3, 3);
        try {
            schedule.prepare(frame, 3, 3);
        } catch (const std::invalid_argument&) {
            check(schedule.simulation().empty() && !schedule.lighting().jobs, "stale dispatches after refusal");
            return;
        }
        throw std::runtime_error("malformed job accepted");
    };
    reject([](auto& job) { job.cells.y = 13; });
    reject([](auto& job) { job.slot = 3; });
    reject([](auto& job) { job.slot = 0; });
    reject([&](auto& job) { job.steps = steps; });
    reject([](auto& job) { job.view.sparks.x = 1025; });
    reject([](auto& job) { job.view.follow.x = 5; });
}
} // namespace

int main() {
    try {
        std::array<VolumeStep, 5> constants{};
        const auto frame = scene(constants);
        simulation(frame);
        visible();
        retry();
        composition(frame);
        refusal(frame, constants);
        std::puts("volume schedule: ok");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
