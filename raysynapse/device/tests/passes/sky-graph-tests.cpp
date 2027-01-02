// SPDX-License-Identifier: MIT
#include "../../../materials/sky.hpp"
#include "../../passes/sky-graph.hpp"
#include "../../sky-work.hpp"
#include "recorded.hpp"
#include <cstdio>
#include <cstring>
#include <set>

// The graph that runs the passes of the clouds, with the lists that a game gets and with a few made up ones.
namespace {
using namespace raysynapse::gpu;
using namespace raysynapse::gpu::detail;
using raysynapse::gpu::test::Recorded;
using Graph = passes::sky::Graph<Recorded>;
namespace render = raysynapse::render;

void check(bool ok, const std::string& what) {
    if (!ok)
        throw std::runtime_error(what);
}
void refused(std::string_view reason, auto call) {
    try {
        call();
    } catch (const std::exception& issue) {
        return check(std::string_view(issue.what()).contains(reason), issue.what());
    }
    check(false, "Not refused: " + std::string(reason));
}

// The pictures of the sky, then the depth of the surfaces.
void give(Graph& graph, unsigned samples) {
    for (std::uint32_t id = 0; id < CLOUD_GIVEN; ++id) {
        Recorded::Source source{.id = -1 - int(id)};
        if (id == CLOUD_DEPTH)
            source.texel = rhi::Texel::exact, source.samples = samples;
        graph.give(id, source);
    }
}
bool transfers(const SkyPass& pass) { return pass.program >= clouds::programs.size(); }

struct Player {
    Recorded gpu;
    Graph graph{clouds::programs, CLOUD_GIVEN};
    SkyWork work;
    render::OpenSky sky;
    std::set<unsigned> shown;
    std::set<std::string> ran;
    std::size_t most = 0, passes = 0;
    long peak = 0;

    explicit Player(unsigned views) {
        sky.tier = render::SkyTier::medium;
        work.track = SkyTrack(views), work.clouds = CloudWork(views);
    }
    void plan(unsigned view, glm::uvec2 size, bool many) {
        render::Perspective camera{{0, 1.7f, -60}, {0, 0, -1}, 1.f, 16.f / 9.f, .1f, 1000.f};
        sky.time += 1 / 60., sky.driftX += .2;
        SkyWork::Inputs in{.size = size, .cut = shown.insert(view).second || work.clouds.arrives(view), .many = many, .ready = true};
        work.plan(view, sky, camera, in);
    }
    Recorded::Recorder record(unsigned view, bool many = false) {
        const auto& list = work.clouds.list;
        give(graph, many ? 4 : 1);
        graph.begin(gpu, view, work.clouds.items, list);
        Recorded::Recorder recorder(gpu);
        recorder.disjoint = true; // The stand-in still wants another program to wait.
        graph.run(gpu, recorder, list.before, "Clouds and their light");
        recorder.done();
        // The passes run in their order, and each reads its own constants.
        const auto same = [&](std::size_t first, const std::vector<SkyPass>& wanted) {
            std::vector<Recorded::Recorder::Work> found;
            for (std::size_t i = first; i < recorder.work.size(); ++i)
                if (recorder.work[i].kernel != "zero")
                    found.push_back(recorder.work[i]);
            check(found.size() == wanted.size(), "Another number of passes ran");
            for (std::size_t i = 0; i < wanted.size(); ++i) {
                const auto& pass = wanted[i];
                if (transfers(pass)) {
                    check(found[i].kernel == (pass.program == SkyPass::COPY ? "copy" : "fill"), "A copy left its place");
                    continue;
                }
                const auto& program = clouds::programs[pass.program];
                check(found[i].kernel == program.name && found[i].groups == rhi::Groups{pass.groups.x, pass.groups.y, pass.groups.z},
                      "Another program ran");
                ran.insert(program.name);
                std::uint32_t last = 0;
                skyUses(program, pass, [&](const SkyBinding& bind, const SkyUse& use) {
                    if (bind.kind == SkyBind::constants)
                        last = use.id;
                });
                const auto held = std::span(list.constants).subspan(last);
                const auto count = std::min<std::size_t>({SkyList::BLOCK, held.size(), found[i].constants.size()});
                check(count && std::ranges::equal(held.first(count), std::span(found[i].constants).first(count)), "A pass read other constants");
            }
        };
        same(0, list.before);
        const auto middle = recorder.work.size();
        graph.run(gpu, recorder, list.after, "Clouds");
        recorder.done();
        same(middle, list.after);
        most = std::max(most, list.before.size() + list.after.size()), passes += list.before.size() + list.after.size();
        peak = std::max(peak, gpu.alive());
        return recorder;
    }
    void frame(unsigned view, glm::uvec2 size, bool many = false) {
        plan(view, size, many);
        graph.next(gpu);
        record(view, many);
        gpu.next();
    }
    std::uint64_t wanted() const {
        std::uint64_t sum = 0;
        for (std::size_t i = CLOUD_GIVEN; i < work.clouds.items.size(); ++i)
            sum += work.clouds.items[i].bytes();
        return sum;
    }
    // Those of the graph, and three blocks for each view.
    long resources(unsigned views) const {
        return long(std::ranges::count_if(std::span(work.clouds.items).subspan(CLOUD_GIVEN), [](const auto& item) { return item.wanted(); })) +
               long(views * Recorded::flights);
    }
};

// Two views through a change of the weather, a storm, high clouds, another size and four samples.
void weather() {
    Player player(2);
    auto& sky = player.sky;
    const auto play = [&](unsigned frames, glm::uvec2 size, bool many = false) {
        for (unsigned i = 0; i < frames; ++i)
            player.frame(i % 3 == 2, i % 3 == 2 ? glm::uvec2(256, 256) : size, many);
        check(player.graph.memory() == player.wanted(), "The graph counts other bytes than it holds");
    };
    play(6, {640, 360});
    check(player.graph.memory() == 0 && player.gpu.kernels == 0 && player.gpu.alive() == 0 && !player.passes, "A clear sky costs something");
    sky.clouds.cover = .5f;
    play(400, {640, 360});
    sky.highClouds.cirrus = .6f, sky.highClouds.ripples = .5f;
    play(300, {640, 360});
    sky.clouds.storms[0] = {.x = 6000, .z = -9000, .radius = 5000, .flashes = 20}, sky.clouds.cover = .9f;
    play(400, {960, 540});
    play(60, {960, 540}, true);
    const auto fills = player.gpu.fills;
    const auto passes = player.passes;
    play(120, {960, 540}, true);
    std::printf("programs %zu of %zu, most passes %zu, tables bound again %.2f of %.2f passes a frame\n", player.ran.size(), clouds::programs.size(),
                player.most, double(player.gpu.fills - fills) / 120, double(player.passes - passes) / 120);
    sky.clouds = {}, sky.highClouds = {};
    play(900, {960, 540});
    for (unsigned i = 0; i <= Recorded::flights; ++i)
        player.gpu.next();
    player.graph.next(player.gpu);
    check(player.gpu.alive() == player.resources(2), "Images stay that no weather needs");
    check(player.gpu.waits == 0, "A frame waited for the graphics card");
}

// A list that never ran gives back what it replaced, with all that is in it.
void lost() {
    Player player(1);
    player.sky.clouds.cover = .5f;
    for (unsigned i = 0; i < 300; ++i)
        player.frame(0, {640, 360});
    for (const auto size : {glm::uvec2(1280, 720), glm::uvec2(640, 360)}) {
        const auto before = player.work;
        const auto bytes = player.graph.memory();
        player.plan(0, size, false);
        player.graph.next(player.gpu);
        player.record(0);
        player.gpu.idle();
        player.gpu.abandon();
        player.work = before;
        player.graph.lost();
        check(player.graph.memory() == bytes, "A lost list left its images behind");
        for (unsigned i = 0; i < 5; ++i)
            player.frame(0, size);
    }
    // One that only was planned changed nothing.
    const auto bytes = player.graph.memory();
    player.graph.next(player.gpu);
    player.graph.lost();
    check(player.graph.memory() == bytes, "A plan alone took something back");
    // What the first list clears is not clear when that one is lost.
    Player other(1);
    other.sky.clouds.cover = .5f;
    other.plan(0, {640, 360}, false);
    other.graph.next(other.gpu);
    other.record(0);
    other.gpu.idle();
    other.gpu.abandon();
    other.graph.lost();
    other.graph.next(other.gpu);
    const auto again = other.record(0);
    check(std::ranges::count(again.work, "zero", &Recorded::Recorder::Work::kernel) == other.resources(0), "The next list has to clear all of them again");
}

constexpr SkyBinding FROM{1, SkyBind::reads, 0}, TO{2, SkyBind::writes, 0, SkyShape::flat, SkyFormat::half4},
    SUMS{3, SkyBind::reads, 1, SkyShape::numbers, SkyFormat::half4, 16}, SUM{4, SkyBind::writes, 1, SkyShape::numbers, SkyFormat::half4, 16},
    BLOCK{0, SkyBind::constants, 0};
constexpr std::array paint{BLOCK, TO}, add{FROM, SUM}, show{SUMS, TO};
constexpr std::array turn{BLOCK, FROM, TO};
constexpr std::array<SkyProgram, 4> few{{{"paint", "cs", paint}, {"turn", "cs", turn}, {"add", "cs", add}, {"show", "cs", show}}};
enum { PAINT, TURN, ADD, SHOW };

struct Bench {
    Recorded gpu;
    Graph graph{few, 1};
    std::vector<SkyItem> items{{"Given"}, {"Map", SkyShape::flat, SkyFormat::half4, {8, 8, 1}}, {"Chain", SkyShape::flat, SkyFormat::half4, {8, 8, 1}, 3},
                               {"Sums", SkyShape::numbers, SkyFormat::half4, {64, 1, 1}}};
    SkyList list;
    void add(std::uint32_t program, std::initializer_list<SkyUse> uses) { list.before.push_back(SkyList::pass(program, uses, {1, 1, 1})); }
    Recorded::Recorder run(bool disjoint = true) {
        graph.next(gpu);
        graph.begin(gpu, 0, items, list);
        Recorded::Recorder recorder(gpu);
        recorder.disjoint = disjoint;
        graph.run(gpu, recorder, list.before, "Small");
        recorder.done();
        gpu.next();
        return recorder;
    }
};

// Tiles of one program do not wait for each other. All else does, one level at a time.
void order() {
    Bench bench;
    bench.graph.give(0, {.id = -1});
    const auto block = bench.list.add(glm::vec4(1)), other = bench.list.add(glm::vec4(2));
    bench.add(PAINT, {{block}, {1}});
    bench.add(PAINT, {{other}, {1}});
    refused("does not wait for the writes before it", [&] { bench.run(false); });

    Bench chain;
    chain.graph.give(0, {.id = -1});
    const auto values = chain.list.add(glm::vec4(3));
    chain.add(PAINT, {{values}, {2, 0}});
    chain.add(TURN, {{values}, {2, 0}, {2, 1}});
    chain.add(TURN, {{values}, {2, 1}, {2, 2}});
    chain.add(ADD, {{2}, {3}});
    chain.add(SHOW, {{3}, {1}});
    chain.add(TURN, {{values}, {0}, {1}}); // Over what another program wrote.
    for (unsigned frame = 0; frame < 5; ++frame) {
        const auto recorder = chain.run();
        check(recorder.parts == std::vector<std::string>{"paint", "turn", "add", "show", "turn"}, "The parts for a lost device");
        check(std::ranges::count(recorder.work, "zero", &Recorded::Recorder::Work::kernel) == (frame ? 0 : 3), "Zeros are written once");
    }
    check(chain.gpu.fills == 6 * int(Recorded::flights), "A steady list bound its tables again");
    check(chain.gpu.kernels == 4, "A program was made twice");

    // Tables keep what they bind alive on some devices. So all of them let go when an image is replaced, and when that is taken back.
    const auto binds = [&] {
        const auto fills = chain.gpu.fills;
        for (unsigned frame = 0; frame < 2 * Recorded::flights; ++frame)
            chain.run();
        return chain.gpu.fills - fills;
    };
    const int all = 6 * int(Recorded::flights);
    chain.items[1].size = {16, 16, 1};
    check(binds() == all && binds() == 0, "A table held on to an image that was replaced");
    chain.items[1].size = {8, 8, 1};
    chain.graph.next(chain.gpu);
    chain.graph.begin(chain.gpu, 0, chain.items, chain.list);
    Recorded::Recorder recorder(chain.gpu);
    recorder.disjoint = true;
    chain.graph.run(chain.gpu, recorder, chain.list.before, "Small");
    recorder.done();
    chain.items[1].size = {16, 16, 1};
    chain.gpu.idle();
    chain.gpu.abandon();
    chain.graph.lost();
    check(binds() == all, "A table held on to an image of a lost list");
}

// The first list that runs passes can be one of a later frame than the one that made the images. It clears them, and when it never
// runs, the next one does.
void clearing() {
    Bench bench;
    bench.graph.give(0, {.id = -1});
    const auto block = bench.list.add(glm::vec4(1));
    bench.add(PAINT, {{block}, {1}});
    const auto begin = [&] {
        bench.graph.next(bench.gpu);
        bench.graph.begin(bench.gpu, 0, bench.items, bench.list);
    };
    begin();
    bench.gpu.next();
    for (const bool lost : {true, true, false}) {
        begin();
        Recorded::Recorder recorder(bench.gpu);
        recorder.disjoint = true;
        bench.graph.run(bench.gpu, recorder, bench.list.before, "Late");
        recorder.done();
        check(std::ranges::count(recorder.work, "zero", &Recorded::Recorder::Work::kernel) == std::ranges::count_if(bench.items, &SkyItem::wanted),
              "A list that never ran cleared an image");
        if (!lost)
            break;
        bench.gpu.idle();
        bench.gpu.abandon();
        bench.graph.lost();
    }
}

// Longer constants and a larger map while frames are on their way, then a view that lets go of everything.
void growth() {
    Bench bench;
    bench.graph.give(0, {.id = -1});
    for (unsigned frame = 0; frame < 12; ++frame) {
        for (unsigned i = 0; i < 6 * frame; ++i)
            bench.list.add(glm::vec4(float(i)));
        const auto last = bench.list.add(glm::vec4(float(100 + frame)));
        bench.list.before.clear();
        for (unsigned i = 0; i <= frame / 2; ++i)
            bench.add(PAINT, {{last}, {1}});
        bench.items[1].size.x = 8 + frame / 4 * 8;
        const auto recorder = bench.run();
        glm::vec4 read;
        std::memcpy(&read, recorder.work.back().constants.data(), sizeof(read));
        check(read.x == float(100 + frame), "The last block of a long list");
        if (frame % 5 == 4)
            bench.graph.release(0);
    }
    check(bench.gpu.waits == 0, "Growing waited for the graphics card");
}

// A list that finds no room for its tables says so each time, and goes on once there is room.
void room() {
    Bench bench;
    bench.graph.give(0, {.id = -1});
    const auto block = bench.list.add(glm::vec4(1));
    bench.add(PAINT, {{block}, {1}});
    bench.gpu.full = true;
    for (unsigned frame = 0; frame < 2; ++frame) {
        refused("No room for tables", [&] { bench.run(); });
        bench.gpu.idle();
        bench.gpu.abandon();
        bench.graph.lost();
    }
    bench.gpu.full = false;
    bench.run();
}

// Programs come beside the frames. One that never comes says why.
void programs() {
    Bench bench;
    check(!bench.graph.want(bench.gpu) && bench.graph.fault().empty() && bench.gpu.kernels == 4, "The programs are on their way");
    bench.list.before.push_back(SkyList::pass(ADD, {{0}, {3}}, {1, 1, 1}));
    bench.graph.give(0, {.id = -1});
    refused("before it is ready", [&] { bench.run(); });
    for (const auto* name : {"paint", "turn", "add"})
        bench.gpu.world->later[name] = rhi::Compiled::ready;
    check(!bench.graph.want(bench.gpu), "One is missing");
    bench.gpu.world->later["show"] = rhi::Compiled::ready;
    check(bench.graph.want(bench.gpu) && bench.graph.want(bench.gpu) && bench.gpu.kernels == 4, "All are there");

    Bench other;
    (void)other.graph.want(other.gpu);
    other.gpu.world->later["turn"] = rhi::Compiled::refused;
    check(!other.graph.want(other.gpu) && !other.graph.fault().empty() && !other.graph.want(other.gpu), "One that never comes");
}
} // namespace

int main() {
    try {
        order();
        growth();
        room();
        programs();
        lost();
        clearing();
        weather();
        std::puts("Sky graph: order, growth, no room, lost lists, programs and the lists of the clouds passed");
        return 0;
    } catch (const std::exception& issue) {
        std::printf("%s\n", issue.what());
        return 1;
    }
}
