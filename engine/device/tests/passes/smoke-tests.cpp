// SPDX-License-Identifier: MIT
#include "../../../render/lights.hpp"
#include "../../passes/smoke.hpp"
#include "recorded.hpp"
#include <glm/gtc/matrix_transform.hpp>

#include <cstdio>
#include <string_view>

// The gas of fire and smoke from its first cells to the light on it, without a graphics card. volume-tests.cpp has its plan.
namespace {
using namespace engine::gpu;
using namespace engine::gpu::passes::volume;
using namespace std::string_view_literals;
using test::Recorded;
using Pass = passes::volume::SmokePass<Recorded>;
using detail::VolumeStep;
using detail::VolumeView;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

// A pipeline with room for three volumes of 32768 cells. What it lends has numbers below zero.
struct Fires {
    Recorded gpu;
    Pass pass;
    detail::VolumePlan plan;
    detail::VolumeFrame frame;
    std::vector<Volume> list;
    std::vector<engine::render::lights::Light> lights{4};
    std::optional<Recorded::Recorder> recorder;
    Pass::Loans loans{.frame = {-1}, .lights = {{-2}}, .normals = {{.id = -3, .texel = rhi::Texel::exact}}, .lamps = {{-2}, true},
                      .pageTable = {-4}, .pageDepth = {{.id = -5, .shape = rhi::Shape::layers, .texel = rhi::Texel::depth}}};

    explicit Fires(bool pages = true, unsigned cells = 1u << 15) {
        pass.create(gpu, 3, 3, "sky-", pages);
        plan.reserve(3, cells, false);
        gpu.next();
    }
    Volume& add(std::uint64_t id, float x = 0) {
        auto& next = list.emplace_back();
        next.id = id, next.steady = true;
        next.lower.x += x, next.upper.x += x;
        return next;
    }
    void pass_time(double seconds = 1. / 60) { plan.set(list, seconds, lights.size()); }
    // Records a view. Returns whether there was room.
    bool view(unsigned camera = 0, bool sent = true, bool shown = true) {
        detail::VolumePlan::Scene scene;
        scene.eye = {0, 1, 3}, scene.size = {1280, 720}, scene.shown = shown;
        scene.vp = glm::perspective(.9f, 16.f / 9, .1f, 100.f) * glm::lookAt(scene.eye, glm::vec3(0, .8f, 0), glm::vec3(0, 1, 0));
        recorder.emplace(gpu);
        Pending pending;
        frame.jobs.clear();
        if (!plan.empty())
            plan.frame(frame, scene, std::span<const engine::render::lights::Light>(lights));
        const bool fits = pass.reserve(gpu, frame, plan, lights.size());
        if (fits) {
            pass.step(gpu, *recorder, camera, frame, plan, loans, pending);
            pass.shine(gpu, *recorder, camera, frame, loans);
            recorder->done();
        } else
            plan.shrink("no memory");
        if (sent)
            pending.submitted(), gpu.next();
        else
            gpu.abandon();
        return fits;
    }
    [[nodiscard]] auto& work() const { return recorder->work; }
    [[nodiscard]] unsigned count(std::string_view kernel) const {
        return unsigned(std::ranges::count(recorder->work, kernel, &Recorded::Recorder::Work::kernel));
    }
    [[nodiscard]] const Recorded::Recorder::Work& at(std::string_view kernel, unsigned skip = 0) const {
        for (const auto& each : recorder->work)
            if (each.kernel == kernel && !skip--)
                return each;
        throw std::runtime_error("Missing " + std::string(kernel));
    }
    // The programs in their order, with a run of the same one as one.
    [[nodiscard]] std::string story() const {
        std::string all;
        for (std::string_view last; const auto& each : recorder->work)
            if (each.kernel != std::exchange(last, each.kernel))
                all += (all.empty() ? "" : " ") + each.kernel;
        return all;
    }
};

void life() {
    Fires fires;
    auto& gpu = fires.gpu;
    require(gpu.alive() == 2 && fires.pass.bytes() == 0, "Volumes that nobody set take memory");
    const std::array lamps{2u};
    fires.add(7).sparks.count = 65;
    fires.list[0].lamps = lamps;
    fires.pass_time(0); // A new fire always takes one step.
    const auto fills = gpu.fills;
    require(fires.view(), "There is room");
    require(fires.story() == "zero load volume-voxels volume-advect volume-diverge volume-pressure volume-project volume-sparks volume-measure "
                             "volume-settle volume-follow sky-volume-light-pages", "The order of a first step");
    require(fires.recorder->labels == std::vector<std::string>{"Fire and smoke", "Light on smoke"}, "The names in a profile");
    require(fires.count("zero") == 5 && fires.count("volume-pressure") == 9 && gpu.requests == 1 && !gpu.waits, "The cost of a first step");
    const auto n = fires.frame.jobs[0].cells;
    require(fires.at("volume-advect").groups.y == n.y / 4 && fires.at("volume-sparks").groups.x == 2 &&
                fires.at("sky-volume-light-pages").groups.y == (n.y + 7) / 8, "Groups");
    const auto memory = fires.pass.bytes();
    // The stand-in keeps the solids in four channels, as Vulkan and a browser do.
    require(memory == detail::volumeBytes(n) && gpu.alive() == 2 + 9 + 3, "The memory of a volume");
    require(fires.at("volume-advect").block<VolumeStep>().control.w == 1, "The first step starts with clean air");
    require(fires.at("volume-settle").block<VolumeView>().grid.x == float(n.x), "The view of a volume");

    const auto first = fires.at("volume-advect").writes[1];
    require(std::ranges::contains(fires.at("sky-volume-light-pages").reads, first), "The light reads the gas of this step");
    const auto filled = gpu.fills;
    require(filled > fills, "Tables come with the cells");
    fires.pass_time();
    fires.view();
    require(!fires.count("zero") && !fires.count("volume-voxels") && fires.count("load") == 1, "A second step begins where the first one ended");
    require(fires.at("volume-advect").reads[2] == first && fires.at("volume-advect").writes[1] != first, "The two images take turns");
    for (unsigned i = 0; i < 6; ++i)
        fires.pass_time(), fires.view();
    const auto steady = gpu.fills;
    for (unsigned i = 0; i < 6; ++i)
        fires.pass_time(), fires.view();
    require(gpu.fills == steady && gpu.requests == 1 && !gpu.waits, "A steady fire binds or waits again");

    // Four steps at once, each with its own constants.
    fires.pass_time(4. / 60);
    fires.view();
    require(fires.count("volume-advect") == 4 && fires.count("volume-pressure") == 36 && fires.count("volume-measure") == 1, "Four steps");
    require(fires.at("volume-advect", 3).block<VolumeStep>().wind.w > fires.at("volume-advect", 0).block<VolumeStep>().wind.w &&
                fires.at("volume-sparks").block<VolumeStep>().wind.w == fires.at("volume-advect", 3).block<VolumeStep>().wind.w, "The time of each step");

    // While time stands still only the lamps, which every frame starts again, and the light have work.
    fires.pass_time(0);
    fires.view();
    require(fires.story() == "load volume-follow sky-volume-light-pages", "A pause");
    fires.list[0].lamps = {};
    fires.pass_time(0);
    fires.view(0, true, false);
    require(fires.work().empty() && fires.recorder->labels.empty(), "A pause out of sight costs something");

    // It grows. The old cells go before the new ones come, so both never take memory at once.
    fires.list[0].upper.y = 3;
    gpu.world->memory = gpu.bytes() + memory / 2;
    fires.pass_time();
    require(fires.view() && gpu.waits == 1 && gpu.alive() == 2 + 9 + 3 && fires.count("zero") == 5 && fires.frame.jobs[0].cells != n, "A larger box");
    // It goes, and its cells wait for the next one.
    fires.list.clear();
    fires.pass_time();
    require(fires.view() && fires.work().empty(), "A fire that went still burns");
    fires.add(8).upper.y = 3;
    fires.pass_time();
    require(fires.view() && gpu.requests == 2 && gpu.waits == 1 && fires.count("volume-voxels") == 1 &&
                fires.at("volume-advect").block<VolumeStep>().control.w == 1, "A new fire in the old place");
}

void refusal() {
    Fires fires;
    auto& gpu = fires.gpu;
    fires.add(1, -1), fires.add(2, 1);
    fires.pass_time();
    const auto one = detail::volumeBytes(detail::volumeCells(fires.list[0], 1u << 15).count);
    gpu.world->memory = gpu.bytes() + one * 3 / 2; // For one of them.
    require(!fires.view() && fires.work().empty() && gpu.alive() == 2 && gpu.requests == 2, "A refusal keeps nothing");
    require(fires.plan.reduced() && !fires.plan.empty(), "Fewer cells come next");
    require(fires.view() && fires.count("volume-advect") == 2 && gpu.requests == 4, "Fewer cells fit");
    gpu.world->room = 1;
    fires.list[0].upper.y = 3;
    fires.pass_time();
    require(!fires.view() && gpu.alive() == 2 && fires.plan.empty(), "Without room for those there is no smoke");
    const auto asked = gpu.requests;
    for (unsigned i = 0; i < 3; ++i) {
        fires.pass_time();
        require(fires.view() && fires.work().empty(), "Smoke without cells");
    }
    require(gpu.requests == asked, "It asks again");
}

// A browser answers after the frame that asked was sent. A volume waits for that alone and loses no step.
void later() {
    Fires fires;
    auto& gpu = fires.gpu;
    gpu.world->slow = true;
    const std::array<std::uint8_t, 6> vents{0, 255, 0, 255, 0, 255};
    fires.add(1, -1);
    fires.pass_time(0);
    require(fires.view() && fires.work().empty(), "A use of cells that may still be refused");
    const auto state = [&] { return fires.plan.state(1, 0); };
    require(state().waiting == 1 && !state().drawn && !state().steps && state().volumes == 1, "The state of a volume that waits");
    require(fires.view() && fires.count("volume-advect") == 1 && fires.at("volume-advect").block<VolumeStep>().control.w == 1, "It starts with the answer");
    require(!state().waiting && state().drawn == 1 && state().steps == 1, "The state after it");

    // Another one comes, and the first goes on.
    fires.add(2, 1).pattern = {vents, 3, 2};
    fires.pass_time();
    require(fires.view() && fires.count("volume-advect") == 1 && state().waiting == 1 && state().drawn == 1, "One waits and one burns");
    fires.pass_time(0); // Now it asks for its picture.
    require(fires.view() && !fires.count("volume-voxels") && state().waiting == 1, "Solids without their picture");
    fires.pass_time(0);
    require(fires.view() && fires.count("volume-voxels") == 1 && fires.count("strokes") == 1 && !state().waiting, "It starts with its picture");
    // A picture of another size. The solids keep the earlier one meanwhile.
    fires.list[1].pattern = {vents, 2, 3};
    fires.pass_time();
    require(fires.view() && fires.count("volume-advect") == 2 && !fires.count("strokes") && !state().waiting, "Nothing waits for another picture");
    fires.pass_time();
    require(fires.view() && fires.count("volume-voxels") == 1 && fires.count("strokes") == 1, "The other picture");
    fires.pass_time();
    require(fires.view() && !fires.count("volume-voxels"), "Solids that stand still");
    // One that changes its mind.
    fires.list[1].pattern = {vents, 6, 1};
    fires.pass_time(), fires.view();
    fires.list[1].pattern = {};
    fires.pass_time();
    const auto alive = gpu.alive();
    require(fires.view() && fires.count("volume-voxels") == 1 && gpu.alive() == alive - 2, "Both pictures go");

    fires.list[0].upper.y = 3;
    gpu.world->memory = gpu.bytes();
    fires.pass_time();
    gpu.idle();
    require(fires.view() && fires.count("volume-advect") == 1 && !fires.plan.reduced(), "The other one still burns");
    fires.pass_time();
    require(!fires.view() && fires.work().empty() && gpu.alive() == 2 && fires.plan.reduced(), "A late refusal keeps nothing");
    require(state().technique == VolumeTechnique::reduced && state().reason == "no memory", "The state after a refusal");
}

void abandoned() {
    Fires fires;
    const std::array<std::uint8_t, 6> vents{0, 255, 0, 255, 0, 255};
    const std::array<std::uint8_t, 6> others{255, 0, 255, 0, 255, 0};
    fires.add(1).pattern = {vents, 3, 2};
    fires.pass_time(0);
    fires.view(0, false);
    const auto told = fires.story();
    const auto wrote = fires.at("volume-advect").writes;
    require(told.starts_with("zero strokes load volume-voxels"), "The picture comes before the solids that it is on");
    fires.view();
    require(fires.story() == told && fires.at("volume-advect").writes == wrote && !fires.gpu.waits, "A lost frame comes again");
    fires.pass_time();
    fires.view();
    require(!fires.count("strokes") && !fires.count("zero") && fires.at("volume-advect").writes != wrote, "A step after it");
    fires.pass_time();
    fires.view(0, false);
    const auto lost = fires.at("volume-advect").writes;
    fires.pass_time();
    fires.view();
    require(fires.count("volume-advect") == 2 && fires.at("volume-advect").writes == lost, "The steps of a lost frame are still to do");

    // Another picture. Tables and texels that work on its way reads stay until that is over.
    const auto alive = fires.gpu.alive();
    fires.list[0].pattern = {others, 3, 2};
    fires.pass_time();
    fires.view(0, false);
    fires.view();
    require(fires.count("strokes") == 1 && fires.at("strokes").constants.front() == std::byte(255) && fires.gpu.waits == 1 && fires.gpu.alive() == alive, "Another picture of one size");
    fires.list[0].pattern = {others, 2, 3};
    fires.pass_time();
    fires.view();
    require(fires.count("strokes") == 1 && fires.gpu.waits == 2 && fires.gpu.alive() == alive, "Another size");
    fires.list[0].pattern = {};
    fires.pass_time();
    fires.view();
    require(!fires.count("strokes") && fires.count("volume-voxels") == 1 && fires.gpu.alive() == alive - 1, "No picture");
}

void views() {
    Fires fires(false);
    auto& gpu = fires.gpu;
    fires.add(1, -1), fires.add(2), fires.add(3, 1);
    for (auto& each : fires.list)
        each.sparks.count = 10;
    for (unsigned i = 0; i < 6; ++i) {
        fires.pass_time(i ? 1. / 60 : 0);
        for (unsigned camera = 0; camera < 3; ++camera) {
            fires.view(camera);
            require(fires.count("volume-advect") == (camera ? 0u : 3u) && fires.count("sky-volume-light") == 3, "The gas moves on once for all views");
        }
    }
    require(gpu.requests == 3 && !gpu.waits, "Views share the cells");
    const auto alive = gpu.alive();
    gpu.idle();
    fires.pass.release(2);
    require(gpu.alive() == alive, "A view that goes takes no gas with it");
    fires.pass_time();
    fires.view(0);
    // Three volumes wait together: before each program there is one order for all of them.
    const auto fly = std::ranges::find(fires.work(), "volume-sparks", &Recorded::Recorder::Work::kernel);
    require(fly[1].kernel == "volume-sparks" && fly[2].kernel == "volume-sparks" && fly[3].kernel == "volume-measure", "All volumes in one go");
}

// The light from everywhere that only the graphics card knows goes into the view of what is in sight.
void sky() {
    Fires fires;
    fires.loans.around = Recorded::Source{.id = -6, .at = 64};
    fires.loans.clouds = Recorded::Source{.id = -7};
    fires.add(1), fires.add(2, 500);
    fires.pass_time();
    fires.view();
    const auto& pieces = fires.at("load").pieces;
    const auto own = std::ranges::find(pieces, -6, &Recorded::Recorder::Work::Loaded::from);
    require(pieces.size() == 4 && std::ranges::count(pieces, -6, &Recorded::Recorder::Work::Loaded::from) == 1 && own->size == 12 &&
                own->at % 512 == offsetof(VolumeView, ambient), "The light from everywhere");
    require(std::ranges::contains(fires.at("sky-volume-light-pages").reads, -7) && fires.count("sky-volume-light-pages") == 1, "The shadow of the clouds");
}

// The light buffer grows or the pool of shadow pages gets another size, and no smoke is in sight after that.
void lettingGo() {
    Fires fires;
    const std::array lamps{2u};
    fires.add(1).lamps = lamps;
    const auto check = [&](Recorded::Lent& loan, const char* message) {
        const auto lit = [&](const Recorded::Source& from) {
            loan.source.memory = from.memory;
            fires.pass_time();
            fires.view();
            loan.source.memory.reset();
        };
        require(!test::comesBack(fires.gpu, lit, [] {}), "The test does not see who holds on to a loan");
        require(test::comesBack(fires.gpu, lit, [&] { fires.pass.unbind(); }) && !fires.gpu.waits, message);
    };
    check(fires.loans.lights, "Smoke keeps the old light buffer");
    check(fires.loans.lamps, "The lamps of a fire keep the old light buffer");
    check(fires.loans.pageDepth, "Smoke keeps the old shadow pages");
}

// A pipeline without volumes makes nothing, and one without a fire records nothing.
void off() {
    Pass none;
    require(!none.ready() && none.bytes() == 0, "Smoke that is off is there");
    Fires fires;
    const auto fills = fires.gpu.fills;
    fires.pass_time();
    require(fires.view() && fires.work().empty() && !fires.gpu.requests && fires.gpu.fills == fills, "No fire costs something");
}
} // namespace

int main() {
    try {
        life();
        refusal();
        later();
        abandoned();
        views();
        sky();
        lettingGo();
        off();
        std::puts("Cells, steps, light, refusals and lost frames of smoke passed");
        return 0;
    } catch (const std::exception& issue) {
        std::fprintf(stderr, "%s\n", issue.what());
        return 1;
    }
}
