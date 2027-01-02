// SPDX-License-Identifier: MIT
#include "../../passes/bend.hpp"
#include "recorded.hpp"
#include <iostream>
#include <vector>

namespace {
using namespace raysynapse;
using namespace raysynapse::gpu;
using test::Recorded;
using passes::deform::Bend;
using Pass = passes::deform::BendPass<Recorded>;
constexpr std::uint64_t VERTEX = sizeof(render::Vertex);

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template<class Error>
void reject(std::string_view reason, auto test) {
    try {
        test();
    } catch (const Error& issue) {
        require(std::string_view(issue.what()).contains(reason), issue.what());
        return;
    }
    throw std::runtime_error("Expected a refusal: " + std::string(reason));
}

void ranges() {
    auto job = render::BendProfile::pose({}, {}, 129);
    job.inputBase = 1;
    job.outputBase = 2;
    const Bend work(job, 130, 131, 3 * VERTEX, 132 * VERTEX);
    require(work.groups == 2 && work.copy == rhi::CopyRegion{2 * VERTEX, 3 * VERTEX, 129 * VERTEX}, "Bend source, result and scene offsets");
    reject<std::invalid_argument>("Invalid bend range", [&] { Bend(job, 130, 130, 3 * VERTEX, 132 * VERTEX); });
    reject<std::invalid_argument>("Invalid bend target", [&] { Bend(job, 130, 131, 3 * VERTEX, 132 * VERTEX - 1); });
    reject<std::invalid_argument>("Invalid bend target", [&] { Bend(job, 130, 131, 3 * VERTEX + 4, 140 * VERTEX); });
}

// Two views, then two ranges of one list, into a vertex buffer that another object owns.
void frames() {
    std::vector<render::Vertex> pose(300);
    pose[7].position.x = 7;
    Recorded gpu;
    Pass pass;
    pass.create(gpu, pose, 200, {.slots = 2});
    require(gpu.kernels == 1 && gpu.loads.size() == 1 && gpu.loads[0].piece.bytes.size() == pose.size() * VERTEX &&
                std::ranges::equal(gpu.loads[0].piece.bytes, std::as_bytes(std::span(pose))), "The pose loads before the first frame");
    const Recorded::Lent scene{.source = {.id = -1}, .written = true};
    const auto made = gpu.alive();
    const auto frame = [&](unsigned slot, float turn, auto&& after) {
        const auto job = render::BendProfile::pose({.top = {turn, 0, 0, 0}}, {}, 200);
        pass.prepare(gpu, slot, job, 4 * VERTEX, 1000 * VERTEX);
        Recorded::Recorder recorder(gpu);
        pass.record(gpu, recorder, scene);
        after(recorder);
        recorder.done();
        require(recorder.work[0].kernel == "bend" && recorder.work[0].groups == rhi::Groups{2} && recorder.work[0].block<render::BendProfile>().top.x == turn &&
                    recorder.work[1].kernel == "copy" && recorder.work[1].writes[0] == -1 &&
                    recorder.work[1].regions == std::vector<rhi::CopyRegion>{{0, 4 * VERTEX, 200 * VERTEX}}, "A bend, then the copy of its range");
        gpu.next();
    };
    for (int i = 0; i < 6; ++i)
        for (const unsigned view : {0u, 1u})
            frame(view, .01f * float(i + 1), [&](Recorded::Recorder& recorder) { require(recorder.work.size() == 2, "More than a bend and its copy"); });
    require(gpu.alive() == made, "A steady view makes something");
    frame(0, .5f, [&](Recorded::Recorder& recorder) {
        auto second = render::BendProfile::pose({}, {}, 100);
        second.inputBase = 200;
        second.outputBase = 100;
        pass.prepare(gpu, 1, second, 600 * VERTEX, 1000 * VERTEX);
        pass.record(gpu, recorder, scene, true);
        require(recorder.work.size() == 4 && recorder.work[2].groups == rhi::Groups{1} && recorder.work[2].block<render::BendProfile>().inputBase == 200 &&
                    recorder.work[3].regions == std::vector<rhi::CopyRegion>{{100 * VERTEX, 600 * VERTEX, 100 * VERTEX}}, "A second range of the same list");
    });
    // The first range of a list cannot follow another one.
    pass.prepare(gpu, 0, render::BendProfile::pose({}, {}, 10), 0, 10 * VERTEX);
    Recorded::Recorder recorder(gpu);
    reject<std::logic_error>("did not open", [&] { pass.record(gpu, recorder, scene, true); });
    gpu.abandon();
}

void refusals() {
    const std::vector<render::Vertex> pose(300);
    const auto job = render::BendProfile::pose({}, {}, 300);
    {
        Recorded gpu;
        Pass pass;
        const auto refused = [&](const char* reason, std::size_t count, std::size_t most, const passes::deform::BendOptions& options) {
            reject<std::invalid_argument>(reason, [&] { pass.create(gpu, std::span(pose).first(count), most, options); });
        };
        refused("Invalid bend allocation", 0, 1, {});
        refused("Invalid bend allocation", 300, 0, {});
        refused("Invalid bend allocation", 300, 300, {.slots = 0});
        refused("300 of 300 vertices exceeds", 300, 300, {.binding = 300 * VERTEX - 1});
        refused("257 of 300 vertices exceeds", 300, 257, {.groups = 2});
        require(!gpu.kernels && !gpu.alive(), "A refused bend made something");
        pass.create(gpu, pose, 256, {.binding = 300 * VERTEX, .groups = 2});
        refused("Invalid bend allocation", 300, 256, {});
        // A range that is refused leaves nothing to record.
        reject<std::invalid_argument>("Invalid bend range", [&] { pass.prepare(gpu, 0, job, 0, 1000 * VERTEX); });
        Recorded::Recorder recorder(gpu);
        reject<std::logic_error>("Stale or unordered", [&] { pass.record(gpu, recorder, {.source = {.id = -1}, .written = true}); });
    }
    {
        Recorded gpu;
        Pass pass; // Quality::computeBend is off.
        require(!gpu.kernels && !gpu.alive() && gpu.loads.empty(), "A bend that is off costs something");
    }
}
} // namespace

int main() try {
    ranges();
    frames();
    refusals();
    std::cout << "Bend ranges, views, two ranges in a list and refusals passed\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
