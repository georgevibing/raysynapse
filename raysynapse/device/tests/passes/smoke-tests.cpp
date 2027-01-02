// SPDX-License-Identifier: MIT
#include "../../../render/lights.hpp"
#include "../../passes/smoke.hpp"
#include "recorded.hpp"
#include <glm/gtc/matrix_transform.hpp>

#include <cstdio>
#include <string_view>

// Fire and smoke from their first cells to the picture, without a graphics card. volume-tests.cpp has the plan of both.
namespace {
using namespace raysynapse::gpu;
using namespace raysynapse::gpu::passes::volume;
using namespace std::string_view_literals;
using test::Recorded;
using Pass = passes::volume::SmokePass<Recorded>;
using detail::VolumeStep;
using detail::VolumeView;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

// The images through which a view draws, three of the layer and the scene behind the heat, and their bytes.
constexpr long layers = 3 + 1;
constexpr std::uint64_t layerBytes = 1280 * 720 * (4 + 8 + 4 + 8);

// A pipeline with room for three volumes of 32768 cells. What it lends has numbers below zero.
struct Fires {
    Recorded gpu;
    Pass pass;
    detail::VolumePlan plan;
    detail::VolumeFrame frame;
    std::vector<Volume> list;
    std::vector<raysynapse::render::lights::Light> lights{4};
    std::optional<Recorded::Recorder> recorder;
    Pass::StepLoans flames{.lamps = {{-2}, true}};
    Pass::LightLoans loans{.frame = {-1}, .lights = {{-2}}, .normals = {{.id = -3, .texel = rhi::Texel::exact}},
                           .pageTable = {-4}, .pageDepth = {{.id = -5, .shape = rhi::Shape::layers, .texel = rhi::Texel::depth}}};

    Pass::Scene over{.frame = {-1}, .air = Recorded::Source{-8}, .colour = {{-9}}, .depth = {{.id = -10, .texel = rhi::Texel::exact}},
                     .target = {.id = -9, .format = rhi::Format::rgba16f}};
    glm::uvec2 size{1280, 720};
    unsigned layerScale = 1;
    bool haze = true;
    std::vector<std::size_t> glass; // The first job of each run and the end of the last one. Without any there are no draws.
    bool deep = false;              // Something writes depth between two runs.

    explicit Fires(bool pages = true, unsigned samples = 1) {
        over.colour.source.samples = over.depth.source.samples = over.target.samples = samples;
        pass.create(gpu, 3, 3, "sky-", pages, samples);
        plan.reserve(3, 1u << 15, false);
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
        scene.eye = {0, 1, 3}, scene.size = size, scene.shown = shown;
        scene.layerScale = layerScale, scene.haze = haze;
        scene.vp = glm::perspective(.9f, 16.f / 9, .1f, 100.f) * glm::lookAt(scene.eye, glm::vec3(0, .8f, 0), glm::vec3(0, 1, 0));
        recorder.emplace(gpu);
        Pending pending;
        frame.jobs.clear();
        if (!plan.empty())
            plan.frame(frame, scene, std::span<const raysynapse::render::lights::Light>(lights));
        const bool fits = pass.reserve(gpu, frame, plan, lights.size(), size);
        if (fits) {
            pass.step(gpu, *recorder, camera, frame, plan, flames, pending);
            pass.shine(gpu, *recorder, camera, frame, loans);
            for (std::size_t i = 0; frame.any() && i + 1 < glass.size(); ++i) {
                if (i && deep)
                    pass.depthChanged();
                pass.draw(gpu, *recorder, camera, glass[i], glass[i + 1], over);
            }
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
    // The programs in their order, with a run of the same one as one. Those before the first draw can stay out.
    [[nodiscard]] std::string story(bool drawn = false) const {
        std::string all;
        const auto first = std::ranges::find(recorder->work, "open", &Recorded::Recorder::Work::kernel);
        for (std::string_view last; const auto& each : std::ranges::subrange(drawn ? first : recorder->work.begin(), recorder->work.end()))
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
    require(fires.count("zero") == 5 && fires.count("volume-pressure") == 9 && gpu.requests == 3 && !gpu.waits, "The cost of a first step");
    const auto n = fires.frame.jobs[0].cells;
    require(fires.at("volume-advect").groups.y == n.y / 4 && fires.at("volume-sparks").groups.x == 2 &&
                fires.at("sky-volume-light-pages").groups.y == (n.y + 7) / 8, "Groups");
    const auto memory = fires.pass.bytes();
    // The stand-in keeps the solids in four channels, as Vulkan and a browser do.
    require(memory == detail::volumeBytes(n) + layerBytes && gpu.alive() == 2 + 9 + 3 + layers, "The memory of a volume");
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
    require(gpu.fills == steady && gpu.requests == 3 && !gpu.waits, "A steady fire binds or waits again");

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
    gpu.world->memory = gpu.bytes() + (memory - layerBytes) / 2;
    fires.pass_time();
    require(fires.view() && gpu.waits == 1 && gpu.alive() == 2 + 9 + 3 + layers && fires.count("zero") == 5 && fires.frame.jobs[0].cells != n, "A larger box");
    // It goes, and its cells wait for the next one.
    fires.list.clear();
    fires.pass_time();
    require(fires.view() && fires.work().empty(), "A fire that went still burns");
    fires.add(8).upper.y = 3;
    fires.pass_time();
    require(fires.view() && gpu.requests == 4 && gpu.waits == 1 && fires.count("volume-voxels") == 1 &&
                fires.at("volume-advect").block<VolumeStep>().control.w == 1, "A new fire in the old place");
}

// A table that cannot be filled costs its frame alone.
void tables() {
    for (const int which : {1, 2, 20}) {
        Fires fires;
        fires.add(7);
        fires.pass_time();
        fires.gpu.refuseOther = which;
        try {
            (void)fires.view();
            require(false, "The cells of a fire fill fewer tables");
        } catch (const std::runtime_error& issue) {
            require(issue.what() == "Allocation failed"sv, issue.what());
        }
        fires.gpu.abandon();
        fires.pass_time();
        require(fires.view() && fires.count("volume-advect") && fires.count("sky-volume-light-pages") == 1, "A fire stays away after one refusal");
    }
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
    gpu.world->memory += layerBytes;
    require(fires.view() && fires.count("volume-advect") == 2 && gpu.requests == 6, "Fewer cells fit");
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

// Heat has an image of its own. A fire whose heat comes on draws without it until the browser has answered, and is counted.
void hazeLater() {
    Fires fires;
    auto& gpu = fires.gpu;
    gpu.world->slow = true;
    fires.add(1, -1).flame.haze = 0, fires.add(2, 1).flame.haze = 0;
    fires.glass = {0, 2};
    const auto state = [&] { return fires.plan.state(1, 0); };
    fires.pass_time(0);
    require(fires.view() && state().waiting == 2 && !state().hazeWaiting, "Smoke that waits does not wait for heat too");
    require(fires.view() && fires.count("volume-join") && !fires.count("volume-scene") && !state().waiting && !state().hazeWaiting, "Fires without heat");

    fires.list[1].flame.haze = 1;
    fires.pass_time();
    require(fires.view() && fires.count("volume-join") && !fires.count("volume-scene"), "A use of an image that may still be refused");
    require(state().hazeWaiting == 1 && !state().waiting && state().drawn == 2 && state().steps == 2, "The state of heat that waits");
    require(fires.view() && fires.count("volume-scene") && !fires.count("volume-advect") && !state().hazeWaiting, "Heat comes with the answer");
    fires.pass_time();
    require(fires.view() && fires.count("volume-scene") && !state().hazeWaiting, "Heat stays");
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
    require(gpu.requests == 3 + 2 && !gpu.waits, "Views share the cells");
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

// The way over the scene: how far it is, the gas in a layer, the scene behind the heat, and all of it at once with the sparks.
void drawn(unsigned samples, unsigned scale) {
    Fires fires(true, samples);
    auto& gpu = fires.gpu;
    const std::string four = samples == 4 ? "4" : "";
    fires.layerScale = scale, fires.glass = {0, 1};
    fires.add(1).sparks.count = 65;
    fires.pass_time(0);
    require(fires.view(), "There is room");
    const auto passes = "open volume-layer" + four + " open sky-volume-march open volume-scene" + four + " open volume-join" + four + " sky-volume-spark-ps" + four;
    require(fires.story(true) == passes && fires.recorder->labels.back() == "Smoke over the scene", "The order of the draws");
    const rhi::Area whole{0, 0, 1280, 720}, layer{0, 0, 1280 / scale, 720 / scale};
    const auto rect = fires.frame.jobs[0].rect, small = rect.over(int(scale));
    const auto area = [](const detail::VolumeRect& of) {
        return rhi::Area{unsigned(of.low.x), unsigned(of.low.y), unsigned(of.high.x - of.low.x), unsigned(of.high.y - of.low.y)};
    };
    require(fires.at("open", 0).area == layer && fires.at("open", 1).area == layer && fires.at("open", 2).area == whole && fires.at("open", 3).area == whole,
            "The sizes of the targets");
    require(fires.at("volume-layer" + four).area == area(small) && fires.at("sky-volume-march").area == area(small) &&
                fires.at("volume-join" + four).area == area(rect), "The parts of the targets that the gas covers");
    require(fires.at("open", 0).cleared && fires.at("open", 1).cleared && !fires.at("open", 0).alpha && fires.at("open", 1).alpha == 1 && !fires.at("open", 3).cleared,
            "The layer starts empty and the scene stays");
    const auto &march = fires.at("sky-volume-march"), &join = fires.at("volume-join" + four), &fly = fires.at("sky-volume-spark-ps" + four);
    require(fires.at("volume-layer" + four).reads.back() == -10 && march.reads[3] == fires.at("open", 0).writes[0] && march.writes == fires.at("open", 1).writes, "The gas ends at the scene");
    require(march.reads[4] == fires.at("volume-advect").writes[1] && march.reads[6] == fires.at("sky-volume-light-pages").writes[0], "The march sees the gas and the light of this frame");
    require(join.reads[1] == -10 && join.reads[2] == march.reads[3] && join.reads[3] == march.writes[0] && join.reads[4] == march.writes[1] &&
                join.reads[5] == fires.at("volume-scene" + four).writes[0] && join.writes[0] == -9, "All of the layer goes over the scene");
    require(fly.vertices.each == 6 && fly.vertices.many == 65 && fly.area == whole && fly.reads.back() == fires.at("volume-sparks").writes[0] && fly.reads[1] == -8, "Sparks");
    require(fires.at("volume-scene" + four).reads[0] == -9 && fires.pass.bytes() == detail::volumeBytes(fires.frame.jobs[0].cells) + 1280 * 720 / scale / scale * 16 + 1280 * 720 * 8,
            "The images of a view");

    // Without heat the scene behind the smoke is not needed, and the air can be missing.
    for (unsigned i = 0; i < 8; ++i)
        fires.pass_time(), fires.view();
    const auto steady = gpu.fills;
    for (unsigned i = 0; i < 6; ++i)
        fires.pass_time(), fires.view();
    require(gpu.fills == steady && gpu.requests == 3 && !gpu.waits, "A steady view binds or waits again");
    fires.haze = false, fires.over.air.reset();
    fires.pass_time();
    fires.view();
    const auto& calm = fires.at("volume-join" + four);
    require(!fires.count("volume-scene" + four) && calm.reads[5] == calm.reads[3], "A copy of the scene without heat");
    require(fires.at("sky-volume-march").reads[1] == fires.at("sky-volume-march").reads[2], "Air that is not there has no fog");

    // The images grow with the view, and a smaller one keeps them.
    const auto alive = gpu.alive();
    fires.size = {640, 360};
    fires.pass_time();
    fires.view();
    require(fires.at("open", 0).area.width == 640 / scale && !gpu.waits && gpu.requests == 3, "A smaller view");
    fires.size = {1000, 900}, fires.haze = true;
    fires.pass_time();
    fires.view();
    require(gpu.waits && gpu.requests == 5 && gpu.alive() == alive && fires.story(true) == passes &&
                fires.pass.bytes() == detail::volumeBytes(fires.frame.jobs[0].cells) + 1280 / scale * (900 / scale) * 16 + 1280 * 900 * 8, "A higher view");
}

// Glass stands between two fires. All that comes before it and behind it shares one layer.
void behindGlass() {
    Fires fires;
    fires.add(1, -1), fires.add(2), fires.add(3, 1);
    fires.list[0].lower.z -= 3, fires.list[0].upper.z -= 3; // The farthest one.
    fires.glass = {0, 1, 3};
    fires.pass_time();
    fires.view();
    constexpr auto run = "open sky-volume-march open volume-scene open volume-join"sv;
    require(fires.story(true) == "open volume-layer " + std::string(run) + " " + std::string(run), "Glass leaves the depth as it was");
    require(fires.count("sky-volume-march") == 3 && std::ranges::count(fires.recorder->labels, "Smoke over the scene") == 2, "Each fire once");
    require(fires.at("sky-volume-march", 1).writes == fires.at("sky-volume-march").writes, "Both runs share the layer");
    fires.deep = true;
    fires.pass_time();
    fires.view();
    require(fires.count("volume-layer") >= 2 && fires.count("open") == 8, "Something wrote depth between the two");

    // Views of other sizes share the images, and each has tables of its own.
    fires.deep = false;
    const auto alive = fires.gpu.alive();
    for (unsigned i = 0; i < 9; ++i) {
        fires.size = i % 3 ? glm::uvec2(400, 300) : glm::uvec2(1280, 720);
        fires.pass_time(i % 3 ? 0 : 1. / 60);
        fires.view(i % 3, i != 4); // One of them is never submitted.
        require(fires.count("sky-volume-march") == 3 && fires.gpu.alive() == alive && !fires.gpu.waits, "Views share the layer");
    }
}

// The images of a view are as optional as the cells.
void withoutImages() {
    Fires fires;
    auto& gpu = fires.gpu;
    fires.glass = {0, 1};
    fires.add(1);
    fires.pass_time();
    fires.view(0, true, false);
    require(!fires.count("open") && gpu.requests == 1 && gpu.alive() == 2 + 9 + 3, "A fire out of sight has a layer");
    gpu.world->memory = gpu.bytes() + layerBytes / 2;
    fires.pass_time();
    require(!fires.view() && fires.work().empty() && gpu.alive() == 2 && fires.plan.reduced() && !fires.plan.empty(), "No room for the layer");
    fires.pass_time();
    require(!fires.view() && gpu.alive() == 2 && fires.plan.empty(), "Nor beside fewer cells");
    const auto asked = gpu.requests;
    fires.pass_time();
    require(fires.view() && fires.work().empty() && gpu.requests == asked, "It asks again");

    // A browser answers later. Smoke waits for its first images and heat for its own, but nothing goes out for larger ones.
    Fires slow;
    auto& page = slow.gpu;
    page.world->slow = true;
    slow.glass = {0, 1}, slow.haze = false;
    slow.add(1);
    slow.pass_time();
    slow.view(0, true, false), slow.view(0, true, false);
    require(slow.count("volume-advect") == 2 && page.requests == 1, "The gas flows out of sight");
    slow.pass_time();
    require(slow.view() && !slow.count("open") && slow.plan.state(1, 0).waiting == 1, "Images that may still be refused");
    require(slow.view() && slow.count("volume-join") == 1 && slow.count("volume-advect") == 1, "Smoke comes with the answer and loses no step");
    slow.haze = true;
    slow.pass_time();
    require(slow.view() && slow.count("volume-join") == 1 && !slow.count("volume-scene") && slow.at("volume-join").block<VolumeView>().up.w == 0,
            "Heat waits, and smoke does not");
    require(slow.view() && slow.count("volume-scene") == 1 && slow.at("volume-join").block<VolumeView>().up.w > 0, "Heat");
    slow.size = {1920, 1080};
    slow.pass_time();
    require(slow.view() && slow.count("volume-scene") == 1 && page.waits, "Smoke goes out while a window grows");
    slow.size = {2560, 1440};
    page.world->memory = page.bytes();
    slow.pass_time();
    (void)slow.view();
    slow.pass_time();
    require(!slow.view() && page.alive() == 2 && slow.plan.reduced(), "A late refusal of the layer keeps nothing");
}

// The light from everywhere that only the graphics card knows goes into the view of what is in sight.
void sky() {
    Fires fires;
    fires.flames.around = Recorded::Source{.id = -6, .at = 64};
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
    fires.glass = {0, 1};
    const auto check = [&](Recorded::Source& loan, const char* message) {
        const auto lit = [&](const Recorded::Source& from) {
            loan.memory = from.memory;
            fires.pass_time();
            fires.view();
            loan.memory.reset();
        };
        require(!test::comesBack(fires.gpu, lit, [] {}), "The test does not see who holds on to a loan");
        require(test::comesBack(fires.gpu, lit, [&] { fires.pass.unbind(); }) && !fires.gpu.waits, message);
    };
    check(fires.loans.lights.source, "Smoke keeps the old light buffer");
    check(fires.flames.lamps.source, "The lamps of a fire keep the old light buffer");
    check(fires.loans.pageDepth.source, "Smoke keeps the old shadow pages");
    check(fires.over.depth.source, "Smoke keeps the old depth of the scene");
    check(fires.over.colour.source, "Heat keeps the old scene");
    check(*fires.over.air, "Smoke keeps the old air");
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
        tables();
        later();
    hazeLater();
        abandoned();
        views();
        for (const unsigned samples : {1u, 4u})
            for (const unsigned scale : {1u, 2u})
                drawn(samples, scale);
        behindGlass();
        withoutImages();
        sky();
        lettingGo();
        off();
        std::puts("Cells, steps, light, layers, refusals and lost frames of smoke passed");
        return 0;
    } catch (const std::exception& issue) {
        std::fprintf(stderr, "%s\n", issue.what());
        return 1;
    }
}
