// SPDX-License-Identifier: MIT
#include "../../passes/depth-pyramid.hpp"
#include "../../passes/hidden-objects.hpp"
#include "../../passes/cluster-walk.hpp"
#include "draw-lists.hpp"
#include "recorded.hpp"
#include <iostream>

namespace {
using namespace raysynapse::gpu;
namespace vis = passes::visibility;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template<class Error = std::invalid_argument, class Test>
void reject(std::string_view reason, Test test) {
    try {
        test();
    } catch (const Error& issue) {
        if (issue.what() == reason)
            return;
        throw;
    }
    throw std::runtime_error("Expected a refused visibility pass");
}

void levels() {
    for (const auto pixels : {glm::uvec2{1, 1}, glm::uvec2{17, 7}, glm::uvec2{1919, 1080}, glm::uvec2{65536, 1}}) {
        const pyramid::Pyramid shape(pixels);
        for (const auto samples : {1u, 4u}) {
            unsigned next = 0;
            auto size = pixels;
            std::uint64_t cursor = 0;
            const auto check = [&](vis::Depth::Level level) {
                size = (size + 1u) / 2u;
                require(level.index == next++ && level.x == (size.x + 7) / 8 && level.y == (size.y + 7) / 8 &&
                            level.output == rhi::ByteRange{cursor, 4ull * size.x * size.y},
                        "Mip dispatch and byte range");
                cursor += level.output.size;
            };
            vis::Depth(samples).record(shape, 4ull * shape.texels, [&](auto first, bool four) {
                require(!next && four == (samples == 4), "First kernel sample count");
                check(first);
            }, [&](auto reduction) {
                require(next != 0, "Reduction before input");
                check(reduction);
            });
            require(next == shape.levels && cursor == 4ull * shape.texels, "Incomplete reduction");
        }
    }

    unsigned issued = 0;
    pyramid::Pyramid shape({27, 21});
    auto tryDepth = [&](unsigned samples = 1) {
        vis::Depth(samples).record(shape, 4ull * shape.texels, [&](auto, bool) { ++issued; }, [&](auto) { ++issued; });
    };
    reject("Unsupported depth pyramid sample count", [&] { tryDepth(2); });
    --shape.texels;
    reject("Incomplete depth pyramid storage", [&] { tryDepth(); });
    ++shape.texels;
    ++shape.mips[shape.levels - 1].x;
    reject("Invalid depth pyramid layout", [&] { tryDepth(); });
    shape.levels = 0;
    reject("Invalid depth pyramid level count", [&] { tryDepth(); });
    require(!issued, "Invalid final mip must not issue an earlier dispatch");
}

// A refused allocation costs a view its object test and never the frame.
void memory() {
    struct Refused : std::runtime_error {
        using std::runtime_error::runtime_error;
    };
    hidden::Plan plan;
    vis::MemoryWait wait;
    const auto fill = [&] {
        plan.begin(3);
        for (unsigned id = 0; id < 3; ++id)
            plan.add(id, {}, hidden::LEAST);
    };
    fill();
    require(!wait.next() && wait.reserve<Refused>([] {}) && plan.active() && !wait.next(),
            "Lists that fit must keep the object test");
    require(!plan.refused(), "Lists that fit must report nothing");
    require(!wait.reserve<Refused>([] { throw Refused("lists"); }) && wait.rests(), "A refusal must rest");
    wait.refuse(plan);
    require(!plan.active() && !plan.looks(), "A refusal left objects to test");
    require(plan.refused() == std::string_view(vis::MemoryWait::noMemory), "The view of a refusal must name its reason");
    plan.enter(hidden::BOTH);
    require(plan.ask(0, 3, 0, 36).way == hidden::Plan::Way::direct, "A refusal must draw every object");
    for (unsigned view = 1; view < vis::MemoryWait::pause; ++view)
        require(wait.next() != nullptr, "The next request came too early");
    require(!wait.next() && !wait.next(), "The object test must ask for memory again");
    wait.refuse(plan);
    wait.retry();
    require(!wait.next(), "A scene edit must ask again at once");
    require(plan.refused(), "Every way to refuse must name the reason");
    fill();
    require(!plan.refused(), "The next view must not repeat an old reason");
    reject<std::logic_error>("lists in use", [&] {
        (void)wait.reserve<Refused>([] { throw std::logic_error("lists in use"); });
    });
    require(!wait.next(), "Another error must not count as missing memory");

    // rests() foretells the next view, for a choice that comes before it.
    wait.refuse();
    for (unsigned view = 0; view < 2 * vis::MemoryWait::pause; ++view) {
        const bool rests = wait.rests();
        require(rests == (wait.next() != nullptr), "A rest that the next view did not take");
    }
}

// A window that finds no memory for its object test, beside a monitor that does.
void viewMemory() {
    constexpr unsigned window = 0, monitor = 1, pause = vis::MemoryWait::pause;
    struct Views {
        vis::ViewWaits waits;
        bool full = true; // For the window. The monitor always finds room.
        std::array<unsigned, 2> asked{}, tested{};
        // As the native APIs: one frame of a view. Returns why it tests nothing, or null.
        const char* view(unsigned slot) {
            if (const auto* const why = waits.of(slot).next())
                return why;
            ++asked[slot];
            hidden::Plan plan;
            plan.begin(1);
            plan.add(0, {}, hidden::LEAST);
            if (full && slot == window)
                waits.of(slot).refuse(plan);
            tested[slot] += plan.active();
            return plan.refused();
        }
    } views;
    const auto frames = [&](unsigned count) {
        for (unsigned i = 0; i < count; ++i) {
            require(views.view(window) == std::string_view(vis::MemoryWait::noMemory), "The refused view must say why in every frame");
            require(!views.view(monitor), "A refusal of one view must not reach another");
        }
    };
    frames(pause);
    require(views.asked[window] == 1 && views.tested[monitor] == pause, "The refused view rests alone");
    frames(1);
    require(views.asked[window] == 2, "The refused view must ask again after its rest");
    frames(9);
    views.waits.retry();
    frames(1);
    require(views.asked[window] == 3, "The refused view must ask again after a scene edit");
    frames(pause - 1);
    require(views.asked[window] == 3, "A scene edit must not shorten the next rest");
    views.full = false;
    require(!views.view(window) && views.tested[window] == 1, "The view must test again once there is memory");

    // Another target in the place of a refused one starts without its rest.
    views.waits.of(monitor).refuse();
    views.waits.of(window).refuse();
    views.waits.release(monitor);
    require(!views.view(monitor) && views.view(window), "A new target must not take over the rest of the last one");

    // As in a browser, where a refusal is stored until the next request.
    vis::ViewWaits late;
    for (unsigned i = 0; i < pause; ++i)
        require(!late.of(window).again(true) && !late.of(monitor).again(false), "A browser asked again too early");
    require(late.of(window).again(true) && !late.of(monitor).again(false), "Only the refused view has to ask again");
}

// A window whose images come from a browser. Sizes above `room` are refused, and an answer takes two views.
void lateImages() {
    struct Window {
        vis::LateImages<unsigned> rule;
        unsigned held = 10, room = 100, asked = 0, due = 0, tries = 0, given = 0;
        void view(unsigned wanted) {
            using Late = decltype(rule);
            if (due && --due)
                require(rule.next(held, wanted, Late::Answer::later) == Late::Step::stay, "A request in progress must not be followed by another");
            else
                for (auto answer = !asked ? Late::Answer::none : asked > room ? Late::Answer::no : Late::Answer::yes;; answer = Late::Answer::none) {
                    const auto step = rule.next(held, wanted, answer);
                    if (step == Late::Step::stay)
                        break;
                    if (step == Late::Step::ask) {
                        ++tries, asked = wanted, due = 2;
                        break;
                    }
                    require(asked, "Nothing was asked for that could be taken or given back");
                    if (step == Late::Step::take) {
                        require(answer == Late::Answer::yes, "Images were taken before the browser had granted them");
                        held = asked;
                        rule.done();
                    } else
                        ++given;
                    asked = 0;
                }
            require(held <= room, "A refused size draws");
        }
    };
    Window calm;
    for (unsigned view = 0; view < 9; ++view)
        calm.view(10);
    require(!calm.tries, "The size in use was asked for again");
    calm.view(20);
    calm.view(20);
    require(calm.held == 10 && calm.tries == 1, "The old size must draw until the answer is there");
    calm.view(20);
    require(calm.held == 20 && calm.tries == 1, "The granted size must draw at once");
    calm.view(30);
    for (unsigned view = 0; view < 4; ++view)
        calm.view(20); // Back before the answer.
    require(calm.held == 20 && calm.tries == 2 && calm.given == 1, "A size that nobody wants any more must be given back");

    Window dragged;
    for (unsigned size = 11; size <= 90; ++size) {
        dragged.view(size);
        require(size - dragged.held <= 4, "A window that is dragged must follow");
    }

    Window full;
    const auto after = [&](unsigned views, unsigned wanted) {
        const auto before = full.tries;
        for (unsigned view = 0; view < views; ++view)
            full.view(wanted);
        return full.tries - before;
    };
    require(after(1, 200) == 1 && after(1, 200) == 0 && !full.rule.refused(), "One request and no refusal yet");
    require(after(vis::MemoryWait::pause - 1, 200) == 0 && full.rule.refused() && full.held == 10 && full.given == 1,
            "A refused size must keep the old one and rest");
    require(after(3 * vis::MemoryWait::pause, 200) == 3, "A refused size must be asked for once in each rest");
    full.rule.retry();
    require(after(3, 200) == 1, "A scene edit must ask again at once");
    require(after(3, 300) == 1 && full.rule.refused(), "Another size is another request");
    require(after(3, 60) == 1 && full.held == 60 && !full.rule.refused(), "A size that fits must end the refusal");
    (void)after(4, 200);
    require(full.rule.refused() && after(1, 60) == 0 && !full.rule.refused(), "The old size again must end the refusal");
    (void)after(4, 200);
    full.room = 200; // Another program closed.
    require(after(vis::MemoryWait::pause + 3, 200) == 1 && full.held == 200 && !full.rule.refused(), "Free memory must be found after a rest");
}

// Memory that stays exhausted over three retry delays. D3D12 and Vulkan report it immediately, a browser two views later.
void fullCard() {
    struct Refused {};
    constexpr unsigned views = 3 * vis::MemoryWait::pause;
    for (const unsigned edit : {0u, 7u, 450u}) { // The view that changes the scene, if any.
        unsigned asked = 0, reasons = 0, answers = 0;
        vis::MemoryWait driver, browser;
        bool refused = false; // What the buffers of a browser remember.
        unsigned due = 0;     // Views until its answer comes.
        for (unsigned view = 0; view < views; ++view) {
            const bool edited = edit && view == edit;
            if (edited)
                driver.retry(), browser.retry(), refused = false;
            const auto before = asked;
            if (const auto* why = driver.next("full"))
                reasons += why == std::string_view("full");
            else if (!driver.reserve<Refused>([&] { ++asked; throw Refused{}; }))
                ++reasons;
            require(!edited || asked == before + 1, "An edit must ask at once");
            if (due && !--due)
                refused = true;
            const auto sent = answers;
            if (browser.again(refused))
                refused = false;
            if (!refused && !due)
                ++answers, due = 2;
            require(!edited || answers == sent + 1, "An edit must ask the browser at once");
        }
        const auto times = edit ? 4u : 3u;
        require(asked == times && reasons == views, "A full card must be asked once for each rest");
        require(answers == times, "A browser must be asked as often as a driver");
    }
    vis::MemoryWait wait;
    for (unsigned view = 0; view < views; ++view)
        require(wait.reserve<Refused>([] {}) && !wait.again(false) && !wait.rests(), "Memory that is there needs no rest");
}

void rounds() {
    test::DrawLists scene;
    const auto lists = scene.picked();
    // What the draws of a step take: the round of the clusters, if there are any, and that of the objects. The last frame
    // showed object 0 and not object 1.
    const auto takes = [&] {
        using enum hidden::Plan::Way;
        using enum clusters::Current::Rounds;
        const auto way = [&](unsigned id) { return scene.plan.ask(id, 1, 0, 3).way; };
        const char objects = way(0) == nothing ? '2' : way(1) == nothing ? '1' : way(1) == direct ? 'a' : 'b';
        const auto now = scene.now.rounds;
        return std::string{!scene.now.any() ? '-' : now == first ? '1' : now == second ? '2' : now == both ? 'b' : '0', objects};
    };
    const auto view = [&](vis::Recovery plan, bool picking) {
        scene.collect(clusters::Current::Rounds::both); // What the last view left behind.
        scene.test(hidden::BOTH, 1);
        if (!plan.objects)
            scene.plan.refuse("No test");
        return std::make_unique<vis::Rounds>(scene.now, picking ? &lists : nullptr, scene.plan, scene.scene.draws.size(), plan);
    };
    const auto trace = [&](vis::Recovery plan, bool picking, bool shown = false) {
        const auto rounds = view(plan, picking);
        if (shown)
            scene.test(hidden::NONE, ~0u); // The last frame showed all of them.
        auto order = takes();
        const auto step = [&](const char* name) { order += name + takes(); };
        rounds->recover([&] { step(" D"); }, [&] { order += " P"; }, [&] { order += " C"; }, [&] { order += " H"; },
                        [&](bool again) { step(again ? " R" : " S"); });
        step(" O");
        return order;
    };
    // The order, and what each depth and the camera draw. An object that showed needs no second round.
    for (const auto& [order, wanted] : {
             std::pair{trace({false, false}, false), "-a O-a"},
             {trace({false, false}, true), "-a O1a"}, // Nothing can hide these clusters.
             {trace({true, false}, true), "-a D1a P C R2a Oba"},
             {trace({false, true}, false), "-a D-1 P H R-2 O-b"},
             {trace({false, true}, false, true), "-a D-a P H S-2 O-a"},
             {trace({false, true}, true), "-a D11 P H R02 O1b"},
             {trace({true, true}, true), "-a D11 P C H R22 Obb"},
             {trace({true, true, false}, true), "-a D11 P C H S22 Obb"}}) // No pass can load this depth.
        require(order == wanted, order.c_str());
    // A shadow page has clusters of its own, and nothing hides a caster.
    {
        const auto rounds = view({true, true}, true);
        rounds->camera();
        for (const bool movers : {false, true}) {
            rounds->page(0, movers);
            require(takes() == "1a" && (scene.now.bin(9) == clusters::NONE) == movers && (scene.now.bin(10) == clusters::NONE) != movers,
                    "A shadow page takes the draws of another view");
        }
        rounds->camera();
        rounds->untested();
        require(takes() == "ba", "The end of the object test takes the clusters away");
        rounds->leave();
        require(takes() == "-a", "A view without lists of its own keeps those of the camera");
    }
    struct Change { glm::mat4 matrix; };
    const std::array pages{Change{glm::mat4(2)}, Change{glm::mat4(3)}};
    std::array<clusters::View, clusters::VIEWS> rows;
    auto mirrored = glm::mat4(1);
    mirrored[0][0] = -1;
    vis::views(rows, mirrored, {19, 9}, std::span<const Change>{}, []() -> unsigned {
        throw std::runtime_error("Read absent shadow table");
    });
    require(rows[0].vp == mirrored && rows[0].depths.z == 9.5f, "Mirrored LOD projection");
    vis::views(rows, mirrored, {19, 9}, pages, [] { return 64; });
    for (std::size_t p = 0; p < pages.size(); ++p)
        for (const bool moving : {false, true}) {
            const auto& row = rows[clusters::Lists::page(p, moving)];
            require(row.vp == pages[p].matrix && row.depths.z == (p ? 96.f : 64.f), "Caster LOD projection");
        }
}

struct Scene {
    hidden::Plan plan;
    explicit Scene(unsigned objects = 65) {
        plan.begin(objects);
        for (unsigned id = 0; id < objects; ++id)
            plan.add(id, {glm::vec3(0), glm::vec3(1)}, 1000);
    }
};

void clusterWalk() {
    using namespace clusters;
    namespace selection = raysynapse::gpu::passes::selection;
    using Walk = selection::Walk<char>;
    const auto capacity = 4ull * Room::arguments();
    std::string calls;
    const auto execute = [&](unsigned turn, unsigned steps, unsigned tries, bool second, std::uint64_t bytes) {
        Walk::record(turn, steps, tries, second, bytes,
                     {'N', 'T', 'L', 'S', 'R', 'P', 'G', 'B', 'I', 'D'},
                     [&](char kernel) { calls += kernel; },
                     [&](char kernel, selection::Dispatch call) {
            const auto at = call.arguments.offset;
            require(call.indices == (kernel == 'I') && call.arguments.size == 12 &&
                        ((kernel == 'L' && at == 4ull * LATER_ARGS) || (kernel == 'R' && at == 4ull * RECORD_ARGS) ||
                         (kernel == 'G' && at == 4ull * GROUP_ARGS) || (kernel == 'I' && at == 4ull * INDEX_ARGS)),
                    "Unexpected indirect argument range");
            calls += kernel;
        });
    };
    execute(PICTURE, 0, 0, false, capacity);
    require(calls == "PGBID", "Empty turn still emits counters and draw commands");
    calls.clear();
    execute(SHADOWS, 2, 1, false, capacity);
    require(calls == "SRSRPGTSRSRPGBID", "Retry starts at the root");
    calls.clear();
    execute(PICTURE, 2, 1, true, capacity);
    require(calls == "NLRSRPGTLRSRPGBID", "Second round starts with previously held records");
    calls.clear();
    reject("Invalid cluster walk", [&] { execute(SHADOWS, 2, 0, true, capacity); });
    reject("Invalid cluster walk", [&] { execute(PICTURE, 2, RETRIES + 2, false, capacity); });
    reject("Invalid cluster walk", [&] { execute(PICTURE, raysynapse::render::clusters::MOST_STEPS + 1, 0, false, capacity); });
    reject("Cluster arguments exceed their buffer", [&] { execute(PICTURE, 1, 0, false, capacity - 1); });
    require(calls.empty(), "Failed walk reached the encoder");

    unsigned looks = 0;
    const auto rest = [&] { ++looks; return false; };
    require(!Walk::again(SHADOWS, 1, true, true, rest) && !Walk::again(PICTURE, 1, false, true, rest) &&
                Walk::again(PICTURE, 1, true, true, rest) && !Walk::again(PICTURE, 0, true, false, rest) && !looks,
            "Unneeded occlusion look altered the cadence");
    require(!Walk::again(PICTURE, 0, true, true, rest) && looks == 1, "Resting camera");
    require(Walk::again(PICTURE, 0, true, true, [] { return true; }), "Recover an occluded cluster");

    using enum Current::Rounds;
    std::vector<std::uint64_t> draws;
    const auto emit = [&](auto offset) { draws.push_back(offset); };
    selection::draw(0, 0, none, 0, emit);
    selection::draw(5, 2, first, 216, emit); // The shadow turn has more bins than the camera.
    selection::draw(1, 2, second, 176, emit);
    selection::draw(0, 2, both, 156, emit);
    require(draws == std::vector<std::uint64_t>{196, 156, 96, 136}, "Indirect draw prefix and stride");
    reject("Invalid cluster draw bin", [&] { selection::draw(2, 2, both, capacity, emit); });
    reject("Invalid cluster draw bin", [&] { selection::draw(0, 1, Current::Rounds(7), capacity, emit); });
    reject("Cluster draw exceeds its buffer", [&] { selection::draw(0, 2, both, 155, emit); });
    reject("Cluster draw exceeds its buffer", [&] { selection::draw(5, 2, first, 215, emit); });
    require(draws.size() == 4, "Partial draw before rejection");
    selection::draw(MOST_BINS - 1, MOST_BINS, second, capacity, emit);
    require(draws.back() + sizeof(visibility::Indexed) == capacity, "Final recovery bin");
}

// The object test of some views, behind the pyramid of a small picture.
struct Hiding {
    using Gpu = test::Recorded;
    static constexpr glm::uvec2 size{17, 9};
    Gpu gpu;
    vis::HiddenObjects<Gpu> objects;
    vis::DepthPyramid<Gpu> farthest;
    std::vector<Gpu::Recorder::Work> work; // Of the test alone.
    Hiding() {
        objects.add(gpu, 3, false);
        farthest.add(gpu, 3, 1, false);
    }
    rhi::Fit reserve(const Scene& scene, unsigned view = 0) { return objects.reserve(gpu, view, scene.plan.boxes.size(), scene.plan.words()); }
    void begin(Scene& scene, unsigned view = 0) {
        objects.collect(gpu, view);
        require(farthest.reserve(gpu, view, size) == rhi::Fit::yes && reserve(scene, view) == rhi::Fit::yes, "There is memory for the test");
        objects.begin(gpu, view, scene.plan, glm::mat4(2), size, true, farthest.begin(gpu, view, size, true, glm::mat4(2), false));
    }
    void record(unsigned view = 0) {
        Gpu::Recorder recorder(gpu);
        farthest.record(gpu, recorder, view, 1, {{.id = -1, .texel = rhi::Texel::exact}});
        const auto before = recorder.work.size();
        objects.record(gpu, recorder, farthest.texels(view));
        recorder.done();
        work.assign(recorder.work.begin() + std::ptrdiff_t(before), recorder.work.end());
    }
    void frame(Scene& scene, unsigned view = 0) {
        begin(scene, view);
        record(view);
        objects.close(gpu, scene.plan);
    }
    // What the graphics card finds in the frame that was recorded last.
    void finds(std::vector<unsigned> bits, std::array<unsigned, hidden::COUNTS> counts) {
        bits.insert(bits.end(), counts.begin(), counts.end());
        const auto bytes = std::as_bytes(std::span(bits));
        gpu.world->items.at(work.back().writes[0]).constants.assign(bytes.begin(), bytes.end());
    }
};

void commands() {
    for (const auto count : {1u, 65u, hidden::MOST}) {
        Scene scene(count);
        Hiding all;
        auto& plan = scene.plan;
        all.begin(scene);
        std::vector<unsigned> bits;
        plan.expect(std::array{1u}, bits);
        plan.enter(hidden::FIRST);
        require(plan.ask(0, count, 3, 9).way == (count == 1 ? hidden::Plan::Way::direct : hidden::Plan::Way::listed),
                "Predicted set");
        all.record();
        require(all.work[1].groups.x == (count + 63) / 64 && all.work[2].groups.x == (count / 32 + 64) / 64, "Test and prefixes");
        plan.enter(hidden::SECOND);
        const auto next = plan.ask(0, count, 3, 9);
        require(next.way == (count == 1 ? hidden::Plan::Way::nothing : hidden::Plan::Way::counted), "Recovery set");
        if (count == hidden::MOST) {
            plan.enter(hidden::BOTH);
            for (unsigned i = 1; i < hidden::COMMANDS; ++i)
                require(plan.ask(1, 1, 0, 3).way == hidden::Plan::Way::counted, "Command capacity");
            require(plan.ask(1, 1, 0, 3).way == hidden::Plan::Way::direct, "Full list falls back to direct");
        }
        const auto list = all.objects.drawn(all.gpu, 0).list.id;
        all.objects.close(all.gpu, plan);
        const auto held = [&](int id) {
            const auto& bytes = all.gpu.world->items.at(id).constants;
            return std::span(reinterpret_cast<const unsigned*>(bytes.data()), bytes.size() / 4);
        };
        require(std::ranges::equal(held(all.work[3].counts).first(3), std::array{count == 1 ? 0u : count == 65 ? 1u : hidden::COMMANDS, 1u, 1u}),
                "Late argument count, including zero");
        require(std::ranges::equal(held(list).first(plan.list.size()), plan.list) && plan.list.size() == (count == 1 ? 0u : 1u), "The predicted objects of a longer run");
        reject<std::logic_error>("Stale or unordered occlusion recording", [&] { all.objects.close(all.gpu, plan); });
        all.gpu.next();
    }
}

void routing() {
    Scene scene(4);
    std::vector<unsigned> bits;
    auto& plan = scene.plan;
    plan.expect(std::array{15u}, bits);
    require(!plan.looks(), "First prediction covers the scene");
    plan.expect(std::array{5u}, bits);
    require(plan.looks() && bits[0] == 5, "Retry forgot to replace a full prediction");

    using enum hidden::Plan::Way;
    std::string calls;
    auto run = [&](hidden::Plan* input, unsigned id, unsigned copies) {
        hidden::encode(input, id, 6, 12, copies, [&](hidden::Plan::Way way, unsigned base, unsigned many) {
            if (way == listed)
                require(!base && many == 2 && plan.list == std::vector<unsigned>{0, 2}, "Wrong predicted objects");
            else
                require(way == direct && base == id && many == copies, "Wrong direct draw");
            calls += way == listed ? 'L' : 'D';
        }, [&](unsigned command, std::uint64_t offset, std::uint64_t bytes) {
            const auto& item = plan.commands.at(command);
            require(item.first == id && item.copies == copies && item.firstIndex == 6 && item.indexCount == 12 &&
                        offset == 16ull * command && bytes == 4ull * copies, "Wrong compacted draw");
            calls += 'C';
        });
    };
    plan.enter(hidden::FIRST);
    run(nullptr, 1, 3);
    run(&plan, 0, 1);
    run(&plan, 1, 1);
    run(&plan, 0, 4);
    plan.enter(hidden::SECOND);
    run(&plan, 0, 1);
    run(&plan, 0, 4);
    plan.enter(hidden::BOTH);
    run(&plan, 3, 1);
    reject("Occlusion instance run outside the scene", [&] { run(&plan, 2, UINT32_MAX); });
    require(calls == "DDLCC" && plan.commands.size() == 2 && !plan.commands[0].both && plan.commands[1].both,
            "Direct, predicted, empty and compacted routes");
}

// The test of a view, from what showed before to what comes back.
void hiddenObjects() {
    using rhi::Fit;
    Hiding all;
    auto& [gpu, objects, farthest, work] = all;
    require(objects.ready() && objects.state(gpu) == rhi::Compiled::ready && !objects.bytes() && !gpu.requests && !gpu.fills, "Views without a test must cost nothing");
    objects.collect(gpu, 2);
    require(!objects.last(2)[hidden::BOXES] && !gpu.alive(), "A view without a test took memory");

    Scene scene;
    all.frame(scene);
    const auto drawn = objects.drawn(gpu, 0);
    require(work.size() == 5 && work[0].kernel == "copy" && work[1].kernel == "hidden-test" && work[2].kernel == "hidden-starts" &&
                work[3].kernel == "hidden-draws" && work[4].kernel == "copy", "The test runs in another order");
    const int bits = work[0].writes[0], starts = work[2].writes[0];
    require(work[1].writes == std::vector{bits} && std::ranges::contains(work[1].reads, farthest.texels(0).id), "The test reads another pyramid");
    require(std::ranges::contains(work[2].reads, bits) && std::ranges::contains(work[3].reads, starts) && work[4].reads == std::vector{bits}, "A step does not read the one before it");
    require(work[3].writes == std::vector{drawn.objects.id, drawn.arguments.id}, "The draws take other lists");
    const auto& kinds = gpu.world->items;
    require(kinds.at(drawn.objects.id).numbers && kinds.at(drawn.list.id).numbers && kinds.at(drawn.arguments.id).indirect, "Draws cannot read their lists");
    const auto constants = work[1].block<hidden::Constants>();
    require(constants.now == glm::mat4(2) && constants.screen == glm::vec4(17, 9, 1, 0) && constants.sizes == glm::uvec4(65, 3, 0, 0) &&
                constants.mips == pyramid::Pyramid(Hiding::size).mips, "Hidden uniform counts and reversed depth");

    // What showed comes back once the frame is over, and the next plan starts with it.
    all.finds({~0u, 1u, 0u}, {32, 32000, 65});
    for (unsigned i = 0; i < Hiding::Gpu::flights; ++i) {
        require(!objects.last(0)[hidden::BOXES], "A result came back before its frame was over");
        gpu.next();
        objects.collect(gpu, 0);
    }
    require(objects.last(0) == std::array{32u, 32000u, 65u, 0u} && !objects.last(1)[hidden::BOXES], "The counts of the frame");
    Scene known;
    all.begin(known);
    known.plan.enter(hidden::FIRST);
    require(known.plan.ask(0, 33, 0, 3).way == hidden::Plan::Way::direct && known.plan.ask(33, 32, 0, 3).way == hidden::Plan::Way::nothing, "The first round draws what showed");
    all.record();
    objects.close(gpu, known.plan);
    gpu.next();

    // A steady view makes and binds nothing. Another one has lists of its own.
    const auto spin = [&] {
        for (unsigned i = 0; i < 4 * Hiding::Gpu::flights; ++i) {
            Scene same;
            all.frame(same);
            require(work.size() == 5, "A frame went without a result");
            gpu.next();
        }
    };
    spin();
    const auto fills = gpu.fills, requests = gpu.requests;
    const auto alive = gpu.alive();
    spin();
    require(gpu.fills == fills && gpu.requests == requests && gpu.alive() == alive && !gpu.waits, "A steady view made something");
    all.frame(scene = Scene(), 1);
    require(work[0].writes[0] == bits && objects.drawn(gpu, 1).list.id != drawn.list.id, "Views share the lists of the processor");
    gpu.next();

    // More objects take longer lists, with room for a few more. Nothing waits.
    const auto small = objects.bytes();
    Scene more(200), few(220);
    all.frame(more);
    require(objects.bytes() > small && work[0].writes[0] != bits && !gpu.waits, "The lists did not grow");
    gpu.next();
    const auto grown = gpu.requests;
    all.frame(few);
    require(gpu.requests == grown, "A few more objects took other lists");
    gpu.next();
    // The pyramid gives way as well, and no test follows. Nothing holds on to what is gone.
    const auto held = [&](int id) { return gpu.world->items.at(id).held; };
    const int pyramid = farthest.texels(0).id;
    require(farthest.reserve(gpu, 0, 8u * Hiding::size) == Fit::yes && farthest.texels(0).id != pyramid, "The pyramid did not grow");
    objects.release(0);
    for (unsigned i = 0; i <= Hiding::Gpu::flights; ++i)
        gpu.next();
    require(!held(pyramid) && !held(bits), "A table keeps the old pyramid or the old lists");

    // The results are not read, so no further readback is recorded. A discarded frame returns nothing.
    Hiding behind;
    for (unsigned i = 0; i < 8; ++i) {
        Scene same;
        require(behind.reserve(same) == Fit::yes && behind.farthest.reserve(behind.gpu, 0, Hiding::size) == Fit::yes, "There is memory for the test");
        behind.objects.begin(behind.gpu, 0, same.plan, glm::mat4(1), Hiding::size, true, behind.farthest.begin(behind.gpu, 0, Hiding::size, true, glm::mat4(1), false));
        behind.record();
        behind.objects.close(behind.gpu, same.plan);
        require(behind.work.size() == (i < 6 ? 5u : 4u), "A result went over one that nobody read");
        behind.gpu.next();
    }
    Hiding lost;
    lost.frame(scene = Scene());
    lost.finds({1, 0, 0}, {64, 64000, 65});
    lost.gpu.abandon();
    for (unsigned i = 0; i < 2 * Hiding::Gpu::flights; ++i) {
        lost.objects.collect(lost.gpu, 0);
        require(!lost.objects.last(0)[hidden::BOXES], "A frame that was given up returned something");
        lost.gpu.next();
    }

    // Exhausted memory, and a browser that reports it later.
    Hiding full;
    full.gpu.world->room = 1000;
    require(full.reserve(scene) == Fit::no && full.reserve(scene) == Fit::no && full.objects.withoutResults(), "A full card gave memory");
    full.gpu.world->room = UINT64_MAX;
    require(full.reserve(scene) == Fit::no, "A refusal rests until something changed");
    full.objects.retry();
    full.gpu.world->slow = true;
    require(full.reserve(scene) == Fit::later, "The answer is on its way");
    full.gpu.next();
    require(full.reserve(scene) == Fit::yes, "The memory is there");
    full.gpu.world->slow = false;
    full.frame(scene = Scene());

    // A browser refuses the readback and the lists together. The next attempt has to ask for all of them again, because the
    // earlier answers say nothing about the memory that is free now.
    Hiding again;
    again.gpu.world->slow = true, again.gpu.world->room = 0;
    require(again.reserve(scene) == Fit::later, "The browser has not answered yet");
    const auto first = again.gpu.requests;
    again.gpu.next();
    require(again.reserve(scene) == Fit::no && again.gpu.requests == first, "A refused readback has to refuse the test");
    again.gpu.world->room = UINT64_MAX;
    again.objects.retry(rhi::Retry::pause);
    require(again.reserve(scene) == Fit::later && again.gpu.requests == 2 * first, "An earlier refusal answered the next attempt");
    again.gpu.next();
    require(again.reserve(scene) == Fit::yes, "The next attempt did not get the memory");

    // The pyramid of a view can go. Its lists stay.
    gpu.idle();
    objects.release(0);
    const auto bound = gpu.fills;
    all.frame(scene = Scene());
    require(gpu.fills > bound, "A released view kept its pyramid");
}

void refusals() {
    Hiding all;
    constexpr auto stale = "Stale or unordered occlusion recording", prefix = "Invalid occlusion argument prefix";
    Scene empty(0), scene, large(2000);
    const auto begin = [&](Scene& of) { all.objects.begin(all.gpu, 0, of.plan, glm::mat4(1), Hiding::size, true, {}); };
    reject("Invalid occlusion recording", [&] { begin(empty); });
    reject("Missing or short occlusion storage", [&] { begin(scene); });
    test::Recorded::Recorder recorder(all.gpu);
    const auto pyramid = all.gpu.buffer({64, "Depth bounds"});
    const auto record = [&] { all.objects.record(all.gpu, recorder, pyramid); };
    reject<std::logic_error>(stale, record);
    require(recorder.work.empty() && !all.gpu.fills, "A refused recording reached the encoder");

    all.begin(scene);
    reject("Missing or short occlusion storage", [&] { begin(large); });
    reject<std::logic_error>(stale, record); // The refusal took the frame with it.
    all.begin(scene);
    reject<std::logic_error>(stale, [&] { all.objects.close(all.gpu, scene.plan); });
    all.begin(scene);
    all.record();
    reject<std::logic_error>(stale, record);
    reject<std::logic_error>(prefix, [&] { all.objects.close(all.gpu, large.plan); });
    all.gpu.abandon();
    all.begin(scene);
    all.record();
    scene.plan.commands.resize(scene.plan.calls() + 1);
    reject<std::logic_error>(prefix, [&] { all.objects.close(all.gpu, scene.plan); });
    scene.plan.commands.clear();
    all.gpu.abandon();
    all.frame(scene);
    all.gpu.next();
    require(all.work.size() == 5, "A view goes on after a refused recording");
}
// Optional memory: native APIs refuse it immediately, a browser reports the refusal later.
void asked() {
    using test::Recorded;
    using rhi::Fit;
    Recorded gpu;
    rhi::Asked<Recorded> lists, depth;
    const auto both = [&](std::uint64_t bytes, std::uint64_t more = 0) {
        return rhi::fits(gpu, "Asked", {{lists, bytes, more}, {depth, 100}});
    };
    require(!lists && !lists.bytes() && !gpu.requests, "Nothing may ask before an effect does");
    require(both(400) == Fit::yes && lists.bytes() == 400 && depth.bytes() == 100 && gpu.requests == 2, "Memory at once");
    const auto first = gpu.source(lists.buffer());
    require(both(300) == Fit::yes && gpu.requests == 2 && gpu.source(lists.buffer()) == first, "Shorter lists must keep what is there");

    // A frame that uses a buffer keeps it to its end, and nothing waits.
    constexpr std::array slots{rhi::Slot{.number = 1, .access = rhi::BindingAccess::storageWrite}};
    const auto program = gpu.kernel({.file = "write", .slots = slots});
    auto tables = gpu.tables({1, slots});
    gpu.fill(tables, 0, program, std::array{first});
    Recorded::Recorder recorder(gpu);
    const auto order = [&](rhi::State from, rhi::State to) {
        recorder.order(std::array{rhi::Change<Recorded>{.buffer = &lists.buffer(), .from = from, .to = to}});
    };
    recorder.begin("Write");
    order(rhi::State::none, rhi::State::write);
    recorder.dispatch(program, tables, 0, {1, 1});
    order(rhi::State::write, rhi::State::read);
    recorder.end();
    require(both(500) == Fit::yes && gpu.retired.size() == 1 && !gpu.waits, "A longer buffer must not wait");
    for (unsigned i = 0; i < Recorded::flights; ++i) {
        require(gpu.retired.size() == 1, "Submitted work lost its buffer");
        gpu.next();
    }
    require(!gpu.retired.size(), "Memory that nothing reads stayed");

    Recorded slowly;
    rhi::Asked<Recorded> late, other;
    const auto wait = [&](std::uint64_t bytes, std::uint64_t more = 0) {
        return rhi::fits(slowly, "Asked", {{late, bytes, more}, {other, 100}});
    };
    auto& browser = *slowly.world;
    browser.slow = true;
    require(wait(400) == Fit::later && !late && slowly.requests == 2 && wait(400) == Fit::later && slowly.requests == 2,
            "One question for each buffer until the answer comes");
    slowly.next();
    require(wait(400) == Fit::yes && late.bytes() == 400 && other && slowly.requests == 2, "The answer brings both");
    // While a longer one is on its way the old one serves, and one that is too short by then is not taken.
    const auto held = slowly.source(late.buffer());
    require(wait(500) == Fit::later && late.bytes() == 400 && slowly.source(late.buffer()) == held, "The old lists must serve on");
    slowly.next();
    require(wait(600, 900) == Fit::later && late.bytes() == 400 && slowly.requests == 4, "A buffer that is too short was taken");
    slowly.next();
    require(wait(600) == Fit::yes && late.bytes() == 900 && slowly.requests == 4, "The spare room was lost");

    // If the spare part is refused, only the required part is requested. If that is refused too, requests wait for a
    // change.
    browser.room = 1000;
    require(wait(950, 1400) == Fit::later, "A longer list has to ask");
    slowly.next();
    require(wait(950, 1400) == Fit::later && slowly.requests == 6, "A refusal of spare room must ask for less");
    slowly.next();
    require(wait(950, 1400) == Fit::yes && late.bytes() == 950, "What is needed fits");
    require(wait(1200) == Fit::no && late.bytes() == 950 && slowly.requests == 6, "A little less than a refusal is not worth a question");
    late.retry();
    require(wait(1200) == Fit::later && slowly.requests == 7, "A retry has to ask");
    slowly.next();
    require(wait(1200) == Fit::no && wait(1300) == Fit::no && late.bytes() == 950 && slowly.requests == 7,
            "A refusal must keep the old lists and ask no more");

    // A game can edit its scene in every frame. Each refusal still has to be read: first the one of the spare room, so that
    // only the needed size is requested, and on a full card the one that the view reports.
    const auto edited = [&](std::uint64_t bytes, std::uint64_t more) {
        late.retry();
        const auto fit = wait(bytes, more);
        slowly.next();
        return fit;
    };
    browser.room = 1300;
    require(edited(1200, 1800) == Fit::later && edited(1200, 1800) == Fit::later && edited(1200, 1800) == Fit::yes && late.bytes() == 1200,
            "Edits kept the needed size away");
    browser.room = 1000;
    require(edited(1250, 0) == Fit::later && edited(1250, 0) == Fit::no && late.bytes() == 1200, "Edits hid that the card is full");
    // After a pause nobody waits for the unread answer to an earlier request. One without an answer stays.
    late.retry();
    const auto before = slowly.requests;
    require(wait(1250) == Fit::later && slowly.requests == before + 1, "A retry has to ask");
    late.retry(rhi::Retry::pause);
    require(wait(1250) == Fit::later && slowly.requests == before + 1, "A pause gave up a request that is on its way");
    slowly.next();
    browser.room = UINT64_MAX;
    late.retry(rhi::Retry::pause);
    require(wait(1250) == Fit::later && slowly.requests == before + 2, "A refusal from before the pause counted after it");
    slowly.next();
    require(wait(1250) == Fit::yes && late.bytes() == 1250, "The answer was lost");

    // Of buffers that belong together none grows alone.
    Recorded full;
    rhi::Asked<Recorded> small, large;
    full.world->room = 1000;
    const auto pair = [&](std::uint64_t bytes) { return rhi::fits(full, "Asked", {{small, 10}, {large, bytes}}); };
    require(pair(2000) == Fit::no && !small && !large && full.alive() == 0, "A refusal kept half of them");
    const auto asks = full.requests;
    require(pair(2000) == Fit::no && full.requests == asks, "A full card was asked in every frame");
    require(pair(900) == Fit::yes && small && large, "Much less is worth a question");
}
// Images and buffers with one answer for all of them.
void together() {
    using test::Recorded;
    using rhi::Fit;
    constexpr std::array images{rhi::ImageDesc{.size = {8, 8}, .format = rhi::Format::rgba16f, .label = "Cells", .shape = rhi::Shape::volume, .depth = 4, .stored = true},
                                rhi::ImageDesc{.size = {8, 8}, .format = rhi::Format::rg32f, .label = "More", .stored = true}};
    constexpr std::array buffers{rhi::BufferDesc{.bytes = 160, .label = "Sums"}};
    constexpr std::uint64_t all = 8 * 8 * 4 * 8 + 8 * 8 * 8 + 160;
    Recorded gpu;
    gpu.world->memory = all;
    {
        const auto made = gpu.request(images, buffers);
        require(made.state() == Fit::yes && made.images.size() == 2 && made.buffers.size() == 1 && gpu.bytes() == all, "What fits comes whole");
        require(!made.missing() && gpu.request(images, {}).state() == Fit::no && gpu.bytes() == all, "A refusal kept a part");
    }
    // Memory that waits is freed first.
    gpu.next();
    auto old = gpu.buffer({.bytes = 100, .label = "Old"});
    gpu.retire(std::move(old));
    require(gpu.request(images, buffers).state() == Fit::yes, "Memory that nothing uses stood in the way");
    gpu.world->memory = all - 1, gpu.world->slow = true;
    const auto made = gpu.request(images, buffers);
    require(made.state() == Fit::later, "A browser has to answer first");
    gpu.next();
    require(made.state() == Fit::no && made.missing() == buffers[0].label, "A browser says no in the end, and to what");
}
// What a frame reads of an earlier one before it writes there again.
void kept() {
    using test::Recorded;
    using enum rhi::State;
    Recorded gpu;
    const auto buffer = gpu.buffer({64, "Kept"});
    const auto frame = [&](std::initializer_list<rhi::Change<Recorded>> changes) {
        Recorded::Recorder recorder(gpu);
        recorder.begin("Kept");
        for (const auto& change : changes)
            recorder.order(std::array{change});
        recorder.end();
        recorder.done();
        gpu.next();
    };
    frame({{.buffer = &buffer, .from = none, .to = write}, {.buffer = &buffer, .from = write, .to = read}});
    frame({{.buffer = &buffer, .from = read, .to = read}, {.buffer = &buffer, .from = read, .to = write}, {.buffer = &buffer, .from = write, .to = read}});
    reject<std::logic_error>("A frame writes on in a buffer that it did not open", [&] { frame({{.buffer = &buffer, .from = read, .to = write}}); });
    gpu.next();
    reject<std::logic_error>("A frame opens a buffer once, before it uses it", [&] {
        frame({{.buffer = &buffer, .from = read, .to = read}, {.buffer = &buffer, .from = read, .to = read}});
    });
}
// A longer buffer takes over what a shorter one held, as soon as a frame could copy it.
void moved() {
    using test::Recorded;
    using rhi::Fit;
    Recorded gpu;
    rhi::Asked<Recorded> pool({.zeroed = true}, true);
    const auto longer = [&](std::uint64_t bytes) { return rhi::fits(gpu, "Pool", {{pool, bytes}}); };
    const std::array words{1u, 2u};
    const auto fill = [&] {
        Recorded::Recorder recorder(gpu);
        recorder.zero(pool.buffer());
        std::vector<rhi::Piece<Recorded>> pieces;
        const auto from = pool.before() ? gpu.source(pool.before()->buffer) : Recorded::Source();
        if (from.id)
            pieces.push_back({.at = 0, .from = &from, .size = pool.before()->bytes});
        pieces.push_back({.at = pool.bytes() - 8, .bytes = std::as_bytes(std::span(words))});
        recorder.load(gpu, pool.buffer(), pieces);
        recorder.done();
        return recorder.work.back();
    };
    require(longer(64) == Fit::yes && longer(128) == Fit::yes && !pool.before() && gpu.retired.size() == 1, "An empty buffer has nothing to give");
    (void)fill();
    gpu.next(), pool.settled(gpu);
    const auto first = pool.buffer().id;
    require(longer(256) == Fit::yes && pool.before() && pool.before()->buffer.id == first && pool.before()->bytes == 128, "A longer buffer lost what the old one held");
    (void)fill();
    gpu.abandon();
    // The copy never ran, so the oldest one is still the one that holds everything.
    require(longer(512) == Fit::yes && pool.before()->buffer.id == first, "A buffer that nobody filled took the place of a full one");
    const auto work = fill();
    require(work.reads == std::vector{first} && work.pieces.size() == 2 && work.pieces[0].size == 128, "The content did not move along");
    gpu.next(), pool.settled(gpu);
    require(!pool.before() && pool.bytes() == 512, "The old buffer stayed after its copy");
    for (unsigned i = 0; i < Recorded::flights; ++i)
        gpu.next();
    require(gpu.alive() == 1 && !gpu.waits, "The old buffer kept its memory, or somebody waited");
    require(longer(1024) == Fit::yes, "Memory for a longer one");
    pool.release(gpu);
    for (unsigned i = 0; i < Recorded::flights; ++i)
        gpu.next();
    require(!pool && !pool.before() && !gpu.alive(), "Memory that nothing uses came back late");
    require(longer(64) == Fit::yes && !pool.before(), "A buffer that was given back holds nothing");
}

// Ranges into a buffer, counts that a program reads beside its dispatch, and triangles for a draw.
void ranges() {
    using test::Recorded;
    using enum rhi::State;
    using Error = std::logic_error;
    constexpr rhi::Slot slots[]{{.number = 0, .access = rhi::BindingAccess::storageRead}, {.number = 1, .access = rhi::BindingAccess::storageWrite}};
    Recorded gpu;
    const auto walk = gpu.kernel({.file = "walk", .slots = slots}), plan = gpu.kernel({.file = "plan", .slots = slots});
    auto seeds = gpu.buffer({.bytes = 32, .label = "Seeds", .written = true});
    const auto items = gpu.buffer({64, "Items"}), counts = gpu.buffer({.bytes = 16, .label = "Counts", .indirect = true}),
               triangles = gpu.buffer({.bytes = 64, .label = "Triangles", .indices = true});
    auto back = gpu.buffer({.bytes = 16, .label = "Back", .returned = true});
    auto tables = gpu.tables({2, slots});
    const auto places = [&](const auto& one, const auto& two) { return std::array{gpu.source(one), gpu.source(two)}; };
    gpu.fill(tables, 0, plan, places(items, counts));
    gpu.fill(tables, 1, walk, places(counts, triangles));
    const std::array words{1u, 1u, 1u, 7u, 5u, 6u, 7u, 8u};
    const std::array first{rhi::CopyRegion{16, 0, 16}}, other{rhi::CopyRegion{0, 32, 16}}, late{rhi::CopyRegion{0, 12, 8}}, past{rhi::CopyRegion{0, 56, 16}},
        one{rhi::CopyRegion{0, 0, 4}}, two{rhi::CopyRegion{4, 8, 4}};
    const auto frame = [&](auto&& change) {
        gpu.write(seeds, 0, std::as_bytes(std::span(words)));
        Recorded::Recorder recorder(gpu);
        const auto order = [&](const Recorded::Buffer& buffer, rhi::State from, rhi::State to) {
            recorder.order(std::array{rhi::Change<Recorded>{.buffer = &buffer, .from = from, .to = to}});
        };
        const auto from = gpu.source(seeds);
        recorder.begin("Walk");
        reject<Error>("Ranges go into a buffer that does not wait for them", [&] { recorder.copy(from, items, first); });
        order(items, none, filled);
        recorder.copy(from, items, first);
        recorder.copy(from, items, other);
        reject<Error>("Two ranges meet in a buffer", [&] { recorder.copy(from, items, late); });
        reject<Error>("A range reaches past its buffer, or starts between two steps", [&] { recorder.copy(from, items, past); });
        order(items, filled, read);
        order(counts, none, write);
        recorder.dispatch(plan, tables, 0, {1});
        order(counts, write, both);
        order(triangles, none, write);
        recorder.dispatch(walk, tables, 1, gpu.source(counts), 0);
        order(triangles, write, arguments);
        order(counts, both, read);
        recorder.copy(gpu.source(counts), back, one);
        recorder.copy(gpu.source(counts), back, two);
        change(recorder, order);
        order(counts, read, arguments);
        recorder.end();
        recorder.done();
        return recorder.work;
    };
    const auto work = frame([](auto&, auto&&) {});
    require(work.back().kernel == "copy" && work[work.size() - 2].kernel == "copy", "Several ranges of one buffer come back together");
    require(gpu.held<unsigned>(items)[0] == 5 && gpu.held<unsigned>(items)[8] == 1, "The ranges went elsewhere");
    reject<Error>("Two ranges meet in a buffer", [&] {
        gpu.next(), gpu.next(), gpu.next();
        std::array<unsigned, 4> found{};
        require(gpu.take(back, std::as_writable_bytes(std::span(found))), "The ranges did not come back");
        (void)frame([&](auto& recorder, auto&&) { recorder.copy(gpu.source(counts), back, one); });
    });
    Recorded again;
    reject<Error>("Only a buffer that was made for it holds counts", [&] {
        const auto plain = again.buffer({16, "Plain"});
        Recorded::Recorder(again).order(std::array{rhi::Change<Recorded>{.buffer = &plain, .from = none, .to = arguments}});
    });
    Recorded last;
    reject<Error>("Only a buffer that was made for it holds counts", [&] {
        const auto draws = last.buffer({.bytes = 16, .label = "Draws", .indices = true});
        Recorded::Recorder(last).order(std::array{rhi::Change<Recorded>{.buffer = &draws, .from = none, .to = both}});
    });
    reject<Error>("A buffer that returns is for that alone", [&] { (void)Recorded().buffer({.bytes = 16, .label = "Back", .corners = true, .returned = true}); });
    reject<Error>("What holds triangles for a draw holds nothing else", [&] { (void)Recorded().buffer({.bytes = 16, .label = "Both", .indirect = true, .indices = true}); });
}

// The processor writes what a frame reads until the frame is submitted.
void written() {
    using test::Recorded;
    const auto refused = [](const char* what, auto&& call) {
        try {
            call();
        } catch (const std::logic_error&) {
            return;
        }
        throw std::runtime_error(what);
    };
    constexpr rhi::Slot slots[]{{.number = 0, .access = rhi::BindingAccess::storageRead}, {.number = 1, .access = rhi::BindingAccess::storageWrite}};
    Recorded gpu;
    rhi::Asked<Recorded> list({.indirect = true, .written = true});
    require(rhi::fits(gpu, "Lists", {{list, 64}}) == rhi::Fit::yes && gpu.held<unsigned>(list.buffer()).size() == 16, "A list needs its size");
    auto sum = gpu.buffer({64, "Sum"});
    const auto kernel = gpu.kernel({.file = "sum", .entry = "sum", .label = "Sum", .slots = slots});
    rhi::LiveTables<Recorded> tables;
    tables.create(gpu, 1, 1, slots, 0);
    const std::array one{1u, 1u, 1u}, two{2u, 1u, 1u};
    const auto frame = [&](bool wrote) {
        if (wrote)
            gpu.write(list.buffer(), 0, std::as_bytes(std::span(one)));
        Recorded::Recorder recorder(gpu);
        const std::array begin{rhi::Change<Recorded>{.buffer = &sum, .from = rhi::State::none, .to = rhi::State::write}},
            end{rhi::Change<Recorded>{.buffer = &sum, .from = rhi::State::write, .to = rhi::State::read}},
            wrong{rhi::Change<Recorded>{.buffer = &list.buffer(), .from = rhi::State::none, .to = rhi::State::write}};
        recorder.begin("Sum");
        recorder.order(begin);
        const auto table = tables.bind(gpu, 0, 0, kernel, {}, std::array{gpu.source(list.buffer()), gpu.source(sum)});
        recorder.dispatch(kernel, tables.tables, table, {1, 1, 1});
        recorder.order(end);
        recorder.end();
        recorder.done();
        refused("A list was ordered", [&] { recorder.order(wrong); });
        if (wrote)
            gpu.write(list.buffer(), 0, std::as_bytes(std::span(two))); // After it was recorded.
    };
    frame(true);
    gpu.next();
    require(gpu.held<unsigned>(list.buffer())[0] == 2, "The last bytes count");
    refused("Bytes past the end", [&] { gpu.write(list.buffer(), 56, std::as_bytes(std::span(one))); });
    refused("Bytes between two steps", [&] { gpu.write(list.buffer(), 2, std::as_bytes(std::span(one))); });
    refused("A buffer of the graphics card", [&] { gpu.write(sum, 0, std::as_bytes(std::span(one))); });
    frame(false);
    refused("Bytes of an earlier frame", [&] { gpu.next(); });
}

// A readback completes after its frame, without a wait.
void returned() {
    using test::Recorded;
    const auto refused = [](const char* what, auto&& call) {
        try {
            call();
        } catch (const std::logic_error&) {
            return;
        }
        throw std::runtime_error(what);
    };
    Recorded gpu;
    rhi::Asked<Recorded> back({.returned = true});
    auto guess = gpu.buffer({.bytes = 16, .label = "Guess", .written = true}), bits = gpu.buffer({16, "Bits"});
    require(rhi::fits(gpu, "Counts", {{back, 8}}) == rhi::Fit::yes && gpu.free(back.buffer()), "A new buffer is free");
    const std::array words{1u, 2u, 3u, 4u};
    std::array<unsigned, 2> found{};
    const auto room = std::as_writable_bytes(std::span(found));
    const auto frame = [&] {
        gpu.write(guess, 0, std::as_bytes(std::span(words)));
        Recorded::Recorder recorder(gpu);
        recorder.copy(gpu.source(guess), bits, 16);
        refused("A copy into a buffer that the frame has used", [&] { recorder.copy(gpu.source(guess), bits, 16); });
        refused("A copy past the end", [&] { recorder.copy(gpu.source(bits), back.buffer(), 12); });
        recorder.copy(gpu.source(bits), back.buffer(), 8);
        refused("A second copy", [&] { recorder.copy(gpu.source(bits), back.buffer(), 8); });
        recorder.done();
    };
    require(!gpu.take(back.buffer(), room), "Nothing was sent");
    frame();
    gpu.abandon();
    require(gpu.free(back.buffer()) && !gpu.take(back.buffer(), room), "A frame that was abandoned returned something");
    frame();
    for (unsigned i = 0; i < Recorded::flights; ++i) {
        require(!gpu.free(back.buffer()) && !gpu.take(back.buffer(), room), "Bytes came back before their frame was over");
        gpu.next();
    }
    require(gpu.take(back.buffer(), room) && found == std::array{1u, 2u}, "The bytes of the frame");
    require(gpu.free(back.buffer()) && !gpu.take(back.buffer(), room) && !gpu.waits, "They come back once, and nobody waits");
    found = {};
    frame();
    require(!gpu.take(back.buffer(), room, true), "Bytes of a frame that is not over");
    gpu.next();
    require(gpu.take(back.buffer(), room, true) && found == std::array{1u, 2u} && gpu.free(back.buffer()), "The bytes as soon as they are there");
    refused("Another buffer", [&] { (void)gpu.free(bits); });
}

// One pyramid for each view, from the depth image to its last level.
void pyramids() {
    using test::Recorded;
    using rhi::Fit;
    constexpr unsigned VIEWS = 3;
    constexpr glm::uvec2 size{1280, 720}, wide{1920, 1080};
    const pyramid::Pyramid shape(size);
    const glm::mat4 first(2), second(3);
    const Recorded::Lent depth{{.id = -1, .texel = rhi::Texel::exact}}, four{{.id = -2, .texel = rhi::Texel::exact, .samples = 4}};
    Recorded gpu;
    vis::DepthPyramid<Recorded> farthest;
    require(!farthest.ready() && !farthest.bytes() && !farthest.any(), "A pyramid exists before anything asked for it");
    // The shared program, its two tables, and then the program for one sample. The last refusal leaves what all kinds of depth share.
    for (const int which : {1, 2, 2, 3}) {
        gpu.refuseOther = which;
        try {
            farthest.add(gpu, VIEWS, 1, false);
            require(false, "A pyramid needs two programs and two tables");
        } catch (const std::runtime_error&) {
        }
        require(farthest.ready() == (which == 3) && farthest.state(gpu, 1) == rhi::Compiled::coming, "Half a pyramid is ready");
    }
    farthest.add(gpu, VIEWS, 1, false); // Makes only what is missing.
    farthest.add(gpu, VIEWS, 1, false);
    require(farthest.ready() && gpu.kernels == 2 && !gpu.alive() && !gpu.requests && !gpu.fills, "Views without a test must cost nothing");
    require(farthest.state(gpu, 1) == rhi::Compiled::ready && farthest.state(gpu, 4) == rhi::Compiled::coming, "Four samples have no program yet");

    const auto frame = [&](unsigned view, glm::uvec2 pixels, const glm::mat4& camera, bool cut, bool reads, bool looks, unsigned samples = 1) {
        require(farthest.reserve(gpu, view, pixels) == Fit::yes, "There is memory for the pyramid");
        const auto seen = farthest.begin(gpu, view, pixels, true, camera, cut);
        Recorded::Recorder recorder(gpu);
        if (reads)
            farthest.keep(recorder, view);
        if (looks)
            farthest.record(gpu, recorder, view, samples, samples == 4 ? four : depth);
        recorder.done();
        return std::pair{seen, recorder.work};
    };
    const auto [new_, work] = frame(1, size, first, false, false, true);
    require(new_.cut && !new_.fresh && new_.mips == shape.mips, "The first frame of a view has nothing to test against");
    require(farthest.bytes() == 4ull * shape.texels && farthest.has(1) && !farthest.has(0), "A view took the memory of another");
    require(work.size() == shape.levels && work[0].kernel == "depth-pyramid" && work[1].kernel == "depth-pyramid-reduce", "The pyramid is not complete");
    const int texels = farthest.texels(1).id;
    for (unsigned i = 0; i < work.size(); ++i) {
        const auto m = shape.mips[i];
        require(work[i].groups.x == (m.y + 7) / 8 && work[i].groups.y == (m.z + 7) / 8 && work[i].writes == std::vector{texels},
                "A level has the wrong size");
        require(std::ranges::contains(work[i].reads, i ? texels : depth.source.id), "A level does not read the one before it");
        require(!i || work[i].block<glm::uvec4>() == glm::uvec4(i - 1, 0, 0, 0), "A level reads the wrong one");
    }
    const auto constants = work[0].block<pyramid::Constants>();
    require(constants.screen == glm::vec4(1280, 720, 1, 0) && constants.mips == shape.mips, "The programs read another shape");

    // The next frame may use it, with the camera that it was made for. A steady view makes and binds nothing.
    const auto spin = [&] {
        for (unsigned i = 0; i < Recorded::flights; ++i) {
            gpu.next();
            (void)frame(1, size, first, false, true, true);
        }
    };
    spin();
    const auto fills = gpu.fills, requests = gpu.requests;
    const auto alive = gpu.alive();
    spin();
    require(gpu.fills == fills && gpu.requests == requests && gpu.alive() == alive && !gpu.waits, "A steady view made something");
    gpu.next();
    const auto [seen, rest] = frame(1, size, second, false, true, false);
    require(!seen.cut && seen.fresh && seen.before == first && rest.empty(), "The last frame is of use");
    gpu.next();
    const auto [stale, again] = frame(1, size, second, false, true, true);
    require(!stale.cut && !stale.fresh, "A frame that did not look leaves nothing to test against");
    gpu.next();
    require(!frame(1, size, second, true, false, true).first.fresh, "Nothing is of use after a cut");
    gpu.next();
    require(!farthest.begin(gpu, 1, size, false, second, false).fresh, "Depth that runs the other way is of no use");
    require(!frame(1, size, second, false, false, true).first.fresh, "Depth that runs the other way is of no use");

    // Another size starts again, and nothing waits. A smaller one keeps the memory.
    gpu.next();
    require(farthest.reserve(gpu, 1, wide) == Fit::yes && gpu.retired.size() == 1, "A longer pyramid replaces the old one");
    require(!frame(1, size, second, false, false, true).first.fresh, "A pyramid whose memory changed was read");
    gpu.next();
    const auto grown = farthest.bytes();
    require(grown == 4ull * pyramid::Pyramid(wide).texels / 8 * 12, "A window that grows has no room for its next size");
    require(frame(1, wide, second, false, false, true).first.cut && farthest.bytes() == grown && !gpu.waits, "A size that fits took more memory");

    // The window grows on a card that is nearly full. The test for hidden objects asks in the same frame, waits, and gets the
    // memory of the old pyramid.
    vis::HiddenObjects<Recorded> hiding;
    for (const int which : {1, 4, 5, 6}) {
        gpu.refuseOther = which;
        try {
            hiding.add(gpu, VIEWS, false);
            require(false, "The test for hidden objects needs three programs and three tables");
        } catch (const std::runtime_error&) {
        }
        require(!hiding.ready(), "Half of the test for hidden objects is ready");
    }
    hiding.add(gpu, VIEWS, false);
    gpu.next();
    require(hiding.reserve(gpu, 1, 64, 2) == Fit::yes, "There is memory for the lists");
    require(frame(1, wide, second, false, false, true).second.size(), "The pyramid is in use");
    gpu.next();
    constexpr glm::uvec2 larger{3840, 2160};
    const std::uint64_t most = 4ull * pyramid::Pyramid(larger).texels;
    gpu.world->memory = gpu.bytes() + std::max(most, grown / 8 * 12) + 1024;
    require(farthest.reserve(gpu, 1, larger) == Fit::yes && !gpu.waits && gpu.retired.size() == 1, "The larger pyramid has its memory");
    require(hiding.reserve(gpu, 1, 1024, 32) == Fit::yes && gpu.waits == 1, "What the frame gave up before it recorded stayed in the way");
    gpu.world->memory = UINT64_MAX;
    gpu.waits = 0;

    // Four samples have a program of their own, which another view can ask for later.
    farthest.add(gpu, VIEWS, 4, true);
    require(farthest.state(gpu, 4) == rhi::Compiled::coming && farthest.state(gpu, 1) == rhi::Compiled::ready, "One sample has to serve on");
    gpu.world->later["depth-pyramid4"] = rhi::Compiled::refused;
    require(farthest.state(gpu, 4) == rhi::Compiled::refused && !farthest.fault(gpu, 4).empty() && farthest.fault(gpu, 1).empty(), "A refusal needs a reason");
    farthest.retryPrograms(gpu);
    require(farthest.state(gpu, 4) == rhi::Compiled::coming && farthest.state(gpu, 1) == rhi::Compiled::ready, "A refused program has to go alone");
    gpu.world->later["depth-pyramid4"] = rhi::Compiled::ready;
    farthest.add(gpu, VIEWS, 4, true);
    gpu.next();
    require(frame(2, size, first, false, false, true, 4).second[0].kernel == "depth-pyramid4", "Four samples need their own program");

    // A browser can also refuse the program that they share. Another try makes that one again and keeps the rest.
    {
        Recorded browser;
        vis::DepthPyramid<Recorded> late;
        late.add(browser, VIEWS, 1, true);
        browser.world->later["depth-pyramid"] = rhi::Compiled::ready;
        browser.world->later["depth-pyramid-reduce"] = rhi::Compiled::refused;
        require(late.state(browser, 1) == rhi::Compiled::refused && !late.fault(browser, 1).empty(), "A refusal of the shared program needs a reason");
        late.retryPrograms(browser);
        require(late.state(browser, 1) == rhi::Compiled::coming && late.fault(browser, 1).empty(), "A refused shared program has to go");
        browser.world->later["depth-pyramid-reduce"] = rhi::Compiled::ready;
        late.add(browser, VIEWS, 1, true);
        require(late.state(browser, 1) == rhi::Compiled::ready && browser.kernels == 3, "A refused shared program has to come again, and alone");
    }

    // Without memory a view goes on without a pyramid, or with the one that it had.
    gpu.next();
    gpu.world->room = 1000;
    require(farthest.reserve(gpu, 0, size) == Fit::no && !farthest.has(0) && farthest.any(), "A full card gave memory");
    require(farthest.reserve(gpu, 1, wide * 4u) == Fit::no && farthest.has(1), "A refusal took the old pyramid");
    const auto short_ = farthest.begin(gpu, 1, wide * 4u, true, first, false, false);
    require(short_.cut && !short_.fresh && short_.mips == pyramid::Pyramid(wide).mips, "Without room the old shape stays");
    gpu.world->room = UINT64_MAX;
    require(farthest.reserve(gpu, 0, size) == Fit::no, "A refusal rests until something changed");
    farthest.retry();
    require(farthest.reserve(gpu, 0, size) == Fit::yes, "A retry must ask");

    // The depth image goes with the window. The pyramid stays for the next one.
    gpu.idle();
    farthest.release(1);
    require(farthest.has(1), "The memory left with the image");
    gpu.next();
    const auto before = gpu.fills;
    (void)frame(1, wide, first, false, false, true);
    require(gpu.fills > before, "A released view kept its image");
}
} // namespace

int main() try {
    levels();
    asked();
    together();
    kept();
    written();
    returned();
    moved();
    ranges();
    pyramids();
    memory();
    viewMemory();
    fullCard();
    lateImages();
    rounds();
    clusterWalk();
    commands();
    routing();
    hiddenObjects();
    refusals();
    std::cout << "Depth, recovery rounds, page views, cluster descent, retries, hidden objects and stale recordings passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
