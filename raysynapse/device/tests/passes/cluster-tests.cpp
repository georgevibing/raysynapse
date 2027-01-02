// SPDX-License-Identifier: MIT
// Quality::virtualGeometry without a graphics card: the pool of the clusters, and all that picks from it in a frame.
#include "recorded.hpp"
#include "../../passes/clusters.hpp"
#include <glm/ext/matrix_clip_space.hpp>
#include <cstring>
#include <iostream>
#include <map>

namespace {
using namespace raysynapse::gpu;
using test::Recorded;
using Pool = passes::selection::ClusterPool<Recorded>;
using rhi::Fit;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void same(const std::string& steps, const std::string& wanted, const char* message) {
    if (steps != wanted)
        throw std::runtime_error(std::string(message) + ": " + steps + ", not " + wanted);
}

// A mesh with so many words in each of its pages, enough for a list. Only render::clusters::check() looks closer.
std::shared_ptr<const raysynapse::render::clusters::Data> mesh(unsigned words, unsigned pages = 1) {
    static unsigned value = 0;
    auto made = std::make_shared<raysynapse::render::clusters::Data>();
    made->head.roots = made->head.depth = 1;
    made->head.pages = pages;
    made->records.resize(3);
    for (unsigned p = 0; p < pages; ++p) {
        for (unsigned i = 0; i < words; ++i)
            made->words.push_back(++value);
        made->pages.push_back(unsigned(made->words.size()));
    }
    return made;
}

// What the buffers hold after the frames that were sent.
class Memory {
  public:
    void run(const std::vector<Recorded::Recorder::Work>& work, const Recorded& gpu) {
        for (const auto& one : work) {
            for (const auto id : one.writes)
                held[id].resize(std::size_t(gpu.world->items.at(id).bytes));
            if (one.kernel == "zero")
                std::ranges::fill(held[one.writes[0]], std::byte());
            for (const auto& piece : one.pieces) {
                const auto from = piece.from ? std::span<const std::byte>(held.at(piece.from)).first(std::size_t(piece.size)) : std::span(piece.bytes);
                std::ranges::copy(std::vector(from.begin(), from.end()), held[one.writes[0]].begin() + std::ptrdiff_t(piece.at));
            }
        }
    }
    [[nodiscard]] std::vector<std::byte> at(int id, std::uint64_t first, std::uint64_t count) const {
        const auto from = held.at(id).begin() + std::ptrdiff_t(first);
        return {from, from + std::ptrdiff_t(count)};
    }

  private:
    std::map<int, std::vector<std::byte>> held;
};

// A scene whose meshes come and go, on a card that a test can fill.
struct Residency {
    Recorded gpu;
    Pool pool;
    clusters::Store store;
    raysynapse::render::clusters::Set set;
    Memory memory;
    std::vector<Recorded::Recorder::Work> work;
    explicit Residency(std::uint64_t most = 64ull << 20) : store(most, 16) {}

    [[nodiscard]] Fit follow() {
        store.follow(set);
        return pool.reserve(gpu, store.treeBytes(), store.poolBytes());
    }
    void frame(bool lost = false, const clusters::Lists* lists = nullptr) {
        pool.turn(gpu, store);
        Recorded::Recorder recorder(gpu);
        pool.record(gpu, recorder, store, lists);
        recorder.done();
        work = std::move(recorder.work);
        if (lost)
            return gpu.abandon();
        memory.run(work, gpu);
        gpu.next();
        pool.submitted(gpu, store);
    }
    // Every page of every mesh lies where the table of the tree says.
    [[nodiscard]] bool whole() const {
        for (unsigned m = 0, page = 0; m < set.meshes.size(); ++m) {
            if (!set.meshes[m])
                continue;
            const auto& data = *set.meshes[m];
            raysynapse::render::clusters::Mesh head;
            std::memcpy(&head, memory.at(pool.tree.buffer().id, 16ull * (store.meshBase() + 3 * m), sizeof(head)).data(), sizeof(head));
            for (unsigned p = 0; p < data.head.pages; ++p, ++page) {
                unsigned at = 0;
                std::memcpy(&at, memory.at(pool.tree.buffer().id, 16ull * store.pageBase() + 4ull * (head.page + p), 4).data(), 4);
                const auto words = std::as_bytes(data.page(p));
                if (at == clusters::NONE || !std::ranges::equal(words, memory.at(pool.pages.buffer().id, 4ull * at, words.size())))
                    return false;
            }
        }
        return true;
    }
};

void residency() {
    Residency all;
    auto& [gpu, pool, store, set, memory, work] = all;
    require(!pool.tree && !pool.pages && !pool.isShort() && !gpu.alive(), "A scene without clusters takes memory");
    set.meshes = {mesh(200000), mesh(1000, 3)};
    require(all.follow() == Fit::yes, "The first buffers");
    all.frame();
    require(work.size() == 4 && work[0].kernel == "zero" && work[1].kernel == "zero" && work[2].kernel == "load" && work[3].kernel == "load" && all.whole(),
            "The first frame does not bring everything");
    require(std::ranges::is_sorted(work[3].pieces, {}, [](const auto& piece) { return piece.at; }), "Pages in another order cost more");
    const auto requests = gpu.requests;
    require(all.follow() == Fit::yes, "A steady scene");
    all.frame();
    require(work.empty() && gpu.requests == requests && !gpu.waits, "A steady scene costs nothing");

    // The objects of a frame lie at the start of the tree. The pages rest where they are.
    clusters::Lists lists;
    lists.entries.resize(3);
    lists.entries[2].place.x = 7;
    lists.bodies.rows.assign(4, glm::vec4(5));
    all.frame(false, &lists);
    require(work.size() == 1 && work[0].pieces.size() == 2 && work[0].pieces[0].size == 96 && work[0].pieces[1].at == 96 && work[0].pieces[1].size == 64 && all.whole(),
            "The objects of a frame lie somewhere else");

    // Growth in play. The first frame with the longer pool is lost, and so is what it copied.
    const auto pages = pool.pages.buffer().id;
    set.meshes.push_back(mesh(300000, 2));
    require(all.follow() == Fit::yes && pool.pages.before() && pool.pages.buffer().id != pages, "A longer pool");
    all.frame(true);
    set.meshes.push_back(mesh(900000));
    require(all.follow() == Fit::yes && pool.pages.before()->buffer.id == pages, "The pages of the last frame that was sent went away");
    all.frame();
    require(std::ranges::contains(work.back().reads, pages) && all.whole() && !pool.pages.before(), "A longer pool lost pages");
    for (unsigned i = 0; i < Recorded::flights; ++i)
        all.frame();
    require(gpu.alive() == 2 && !gpu.waits && all.whole(), "Growth waits, or keeps old buffers");

    // Pages that come and go in one place, with a frame that is lost in between.
    set.meshes[1] = mesh(900, 3);
    require(all.follow() == Fit::yes, "A new mesh");
    all.frame(true);
    set.meshes[1] = mesh(800, 4);
    require(all.follow() == Fit::yes, "Another one");
    all.frame();
    require(all.whole(), "A lost frame took pages with it");

    // Without memory nothing changes, and there is no second request.
    gpu.world->room = pool.pages.bytes();
    const auto bytes = pool.pages.bytes();
    set.meshes.push_back(mesh(2000000));
    require(all.follow() == Fit::no && pool.isShort() && pool.pages.bytes() == bytes, "A full card");
    const auto asked = gpu.requests;
    require(all.follow() == Fit::no && gpu.requests == asked, "A full card is asked in every frame");
    gpu.world->room = UINT64_MAX;
    pool.retry();
    require(!pool.isShort() && all.follow() == Fit::yes, "Memory that came back");
    all.frame();
    require(all.whole(), "Pages got lost on a full card");

    pool.release(gpu);
    for (unsigned i = 0; i < Recorded::flights; ++i)
        gpu.next();
    require(!gpu.alive() && !pool.tree && !pool.pages, "Buffers that nobody needs stay");
}

// Pages that arrive when a view requests them, so that the pool grows within a frame. Then memory is exhausted.
void streaming() {
    Residency all(4 << 20);
    auto& [gpu, pool, store, set, memory, work] = all;
    // One simple page and a hundred finer ones, with more words than the pool may ever hold.
    constexpr unsigned WORDS = 20000, PAGES = 101;
    auto made = std::make_shared<raysynapse::render::clusters::Data>();
    made->head.roots = made->head.depth = 1;
    made->head.pages = PAGES;
    for (unsigned p = 0; p < PAGES; ++p) {
        std::vector<raysynapse::render::clusters::Cluster> heads(PAGES);
        for (unsigned k = 0; k < PAGES; ++k)
            heads[k].finer = !p && k ? k : clusters::NONE;
        made->records.push_back({.count = PAGES | raysynapse::render::clusters::GROUP, .to = p});
        const auto from = made->words.size();
        made->words.resize(from + WORDS, p);
        std::memcpy(made->words.data() + from, heads.data(), heads.size() * sizeof(heads[0]));
        made->pages.push_back(unsigned(made->words.size()));
    }
    set.meshes = {made};
    require(all.follow() == Fit::yes && store.streams(), "The first buffers");
    all.frame();
    require(work.back().pieces.size() == 1 && work.back().pieces[0].size == 4 * WORDS, "Only the simplest page comes unasked");
    const auto look = [&](unsigned pages) {
        std::vector<unsigned> wants(store.pageCount());
        std::fill_n(wants.begin(), pages, 1000u);
        store.asked(wants);
        all.frame();
    };
    const auto bytes = pool.pages.bytes();
    gpu.world->room = bytes;
    look(20);
    const auto had = store.used();
    require(had > 4 * WORDS && had <= bytes && pool.pages.bytes() == bytes && pool.isShort(), "What still fits comes in on a full card");
    const auto requests = gpu.requests;
    look(20);
    require(store.used() == had && gpu.requests == requests, "A full card is asked again");
    gpu.world->room = UINT64_MAX;
    pool.retry();
    pool.turn(gpu, store, false);
    require(pool.pages.bytes() == bytes, "A frame that may not ask got a longer pool");
    const auto old = pool.pages.buffer().id;
    look(20);
    require(pool.pages.bytes() > bytes && store.used() == 4 * WORDS * 20 && work.back().pieces[0].from == old, "The pool did not grow in a turn");
    std::vector<std::byte> page(4 * WORDS);
    std::memcpy(page.data(), made->page(0).data(), page.size());
    require(memory.at(pool.pages.buffer().id, 0, page.size()) == page, "The simplest page got lost when the pool grew");

    // A page outside of its buffer would cost the device, so the frame does not begin.
    store.copies.push_back({.pool = true, .to = pool.pages.bytes(), .own = {1, 2}, .mesh = 3});
    store.copies.back().bytes = std::as_bytes(std::span(store.copies.back().own));
    try {
        all.frame();
    } catch (const std::logic_error& error) {
        require(std::string_view(error.what()) == "The clusters of mesh 3 lie outside their buffer", "Another mistake");
        return;
    }
    require(false, "A page outside of its buffer went through");
}

using Picks = passes::selection::ClusterPass<Recorded>;
using passes::selection::Short;

// Views that draw some objects from clusters, with a few shadow pages.
struct Picking {
    using Work = Recorded::Recorder::Work;
    static constexpr glm::uvec2 size{640, 360};
    static constexpr std::uint64_t STRIDE = 49664; // From the constants of one turn to those of the next.
    static constexpr unsigned OBJECTS = 24;
    Recorded gpu;
    Picks picks;
    passes::visibility::DepthPyramid<Recorded> farthest;
    clusters::Store store{4 << 20, 64};
    raysynapse::render::Scene scene;
    std::vector<raysynapse::render::Instance> instances{OBJECTS};
    std::vector<clusters::Choice> choices{OBJECTS};
    clusters::Lists lists;
    glm::mat4 vp = glm::perspectiveRH_ZO(1.f, 16.f / 9.f, .1f, 100.f);
    std::vector<Work> work;
    const Recorded::Source objects{.id = -7};
    const Recorded::Lent depth{{.id = -1, .texel = rhi::Texel::exact}};
    bool looks = false, cut = false;
    bool blind = false; // No depth of this size, so that every turn has one round.

    explicit Picking(const Picks::Ways& ways = {}, bool slow = false) {
        gpu.world->slow = slow;
        picks.open(ways, 3);
        picks.add(gpu, false);
        farthest.add(gpu, 3, 1, false);
        scene.materials.resize(2);
        scene.clusters.meshes = {mesh(100), mesh(100)};
        for (unsigned id = 0; id < OBJECTS; ++id) {
            scene.draws.push_back({.node = id, .material = id % 2});
            choices[id] = {id % 2, 1, 1};
        }
        store.follow(scene.clusters);
    }
    [[nodiscard]] Fit reserve(unsigned view = 0, std::size_t seeds = OBJECTS, bool early = false) {
        return picks.reserve(gpu, farthest, view, store, size, 1000, seeds, early);
    }
    // The picture and this many shadow pages, each in a turn of its own as long as there is one. Some objects cast nothing.
    void collect(unsigned pages, unsigned shown = OBJECTS, unsigned places = UINT_MAX) {
        lists.begin(OBJECTS, 2);
        lists.changes.assign(pages, {});
        lists.side = 128;
        const auto add = [&](unsigned count) {
            std::vector<unsigned> ids(count);
            for (unsigned id = 0; id < count; ++id)
                ids[id] = id % OBJECTS; // The same ones again, for a crowd.
            lists.add(store, std::min(places, picks.room().queue), scene, instances, choices, ids, [](unsigned) { return 0; });
        };
        add(shown);
        for (unsigned page = 0; page < pages; ++page) {
            lists.page(page, 1000, 1000);
            add(page + 1), add(0);
        }
    }
    void begin(unsigned view = 0) {
        looks = !blind && farthest.reserve(gpu, view, size) == Fit::yes;
        const auto seen = farthest.begin(gpu, view, size, true, vp, cut, looks);
        picks.begin(gpu, store, farthest, {view, lists, vp, size, 1, true, seen, 0, looks});
    }
    void record(unsigned view = 0) {
        Recorded::Recorder recorder(gpu);
        farthest.keep(recorder, view);
        // The programs do not look there before a frame has left its depth.
        gpu.world->items.at(farthest.texels(view).id).write(true);
        picks.record(gpu, recorder, store, objects);
        for (unsigned turn = 1; turn < lists.turns(); ++turn)
            picks.pick(gpu, recorder, turn);
        picks.pick(gpu, recorder, clusters::PICTURE);
        if (looks)
            farthest.record(gpu, recorder, view, 1, depth);
        if (picks.again())
            picks.pickAgain(gpu, recorder);
        recorder.done();
        work = std::move(recorder.work);
    }
    void send() {
        gpu.next();
        picks.submitted(gpu, store);
    }
    void frame(unsigned pages = 0, unsigned view = 0) {
        require(reserve(view) == Fit::yes, "There is memory for the lists");
        collect(pages);
        begin(view);
        record(view);
        send();
    }
    // The programs in their order, by one letter each. What brings the start of a turn is a c, and what keeps its counters an r.
    [[nodiscard]] std::string steps() const {
        static const std::map<std::string, char> letters{{"cluster-again", 'N'}, {"cluster-retry", 'T'}, {"cluster-later", 'L'}, {"cluster-step", 'S'},
            {"cluster-records", 'R'}, {"cluster-plan", 'P'}, {"cluster-groups", 'G'}, {"cluster-bins", 'B'}, {"cluster-indices", 'I'}, {"cluster-draws", 'D'},
            {"zero", 'z'}, {"load", 'l'}};
        std::string out;
        for (const auto& one : work)
            if (one.kernel == "copy")
                out += gpu.world->items.at(one.writes[0]).back == Recorded::Item::no ? 'c' : 'r';
            else if (const auto found = letters.find(one.kernel); found != letters.end())
                out += found->second;
        return out;
    }
    // What the graphics card finds in the frame that was recorded last.
    void finds(const clusters::Counts& counts) { gpu.world->items.at(back()).constants = bytes(counts); }
    [[nodiscard]] int back() const {
        const auto copy = std::ranges::find_if(work.rbegin(), work.rend(), [&](const Work& one) { return one.kernel == "copy" && !one.regions.empty(); });
        return copy->writes[0];
    }
    static std::vector<std::byte> bytes(const clusters::Counts& counts) {
        const auto all = std::as_bytes(std::span(counts));
        return {all.begin(), all.end()};
    }
};

// One frame with more turns than one: what each turn reads, in which order, and what comes back.
void turns() {
    Picking all;
    auto& [gpu, picks, farthest, store, scene, instances, choices, lists, vp, work, objects, depth, looks, cut, blind] = all;
    require(picks.ready() && gpu.kernels == 12 && !gpu.alive() && !gpu.requests && !gpu.fills && !picks.bytes() && !picks.isShort(), "Views without clusters must cost nothing");
    blind = true;
    all.frame(3);
    require(lists.turns() == 4, "Each page has a turn");
    // The tree, the pool and what the turns begin with are cleared once and then filled. Then three pages and the picture.
    const std::string turn = "ccSRPGBIDr", first = "zzllzl";
    same(all.steps(), first + turn + turn + turn + turn, "The steps of the first frame");

    all.frame(3);
    same(all.steps(), "ll" + turn + turn + turn + turn, "The steps of a frame"); // The objects, then what the turns begin with.
    const auto start = work[1].writes[0];
    unsigned at = 0;
    for (const unsigned t : {1u, 2u, 3u, 0u}) {
        const auto& part = lists.parts[t];
        const auto next = [&](std::string_view kernel) -> const Picking::Work& {
            while (work.at(at).kernel != kernel)
                ++at;
            return work[at++];
        };
        const auto held = std::span(gpu.world->items.at(start).constants);
        const auto brings = [&](const Picking::Work& copy, std::span<const std::byte> bytes) {
            const auto& region = copy.regions.at(0);
            return copy.regions.size() == 1 && !region.destination && region.bytes == bytes.size() && copy.reads[0] == start &&
                   std::ranges::equal(held.subspan(std::size_t(region.source), bytes.size()), bytes);
        };
        std::vector<unsigned> counters;
        lists.start(counters, t, 1, true); // As after a cut, because the view has no depth.
        require(brings(next("copy"), std::as_bytes(std::span(part.seeds))) && brings(next("copy"), std::as_bytes(std::span(counters))), "A turn begins with another queue");
        const auto& step = next("cluster-step");
        clusters::Constants seen{};
        std::memcpy(&seen, step.constants.data(), step.constants.size());
        require(step.constants.size() == sizeof(seen) && seen.sizes == glm::uvec4(part.bins.size(), picks.room().triangles, picks.room().drawn, 1) &&
                    seen.screen == (t ? glm::vec4(128, 128, 1, -1) : glm::vec4(640, 360, 1, seen.screen.w)) && seen.views[0].vp == vp, "A turn reads the constants of another");
        const auto& report = next("copy");
        require(report.regions.size() == 1 && report.regions[0].destination == 100 * t && report.regions[0].bytes == 100, "The counters of a turn go somewhere else");
    }
    // Then nothing is made or bound any more.
    for (unsigned i = 0; i < 2 * Recorded::flights; ++i)
        all.frame(3);
    const auto fills = gpu.fills, requests = gpu.requests;
    const auto alive = gpu.alive();
    for (unsigned i = 0; i < 2 * Recorded::flights; ++i)
        all.frame(3);
    require(gpu.fills == fills && gpu.requests == requests && gpu.alive() == alive && !gpu.waits, "A steady view made something");

    // Readback returns with a later frame of the view. Rounds that did not run report zero.
    clusters::Counts counts{};
    for (unsigned t = 0; t < counts.size(); ++t)
        counts[t][clusters::TRIANGLES] = 100 + t;
    all.collect(1);
    all.begin(), all.record(), all.finds(counts), all.send();
    unsigned later = 0;
    while (picks.last(0)[0][clusters::TRIANGLES] != 100 && ++later < 6)
        all.frame();
    require(later < 6 && picks.finished(0).size() == 1 && picks.last(0)[1][clusters::TRIANGLES] == 101 && !picks.last(0)[2][clusters::TRIANGLES],
            "The counters of a frame did not come back");
    require(picks.finished(1).empty() && !picks.last(2)[0][clusters::TRIANGLES], "A view reads the counters of another");

    // A frame without shadow pages has one turn. One that draws nothing from clusters can still bring pages.
    all.frame();
    same(all.steps(), "ll" + turn, "A frame with the picture alone");
    picks.feed(gpu, store, 0);
    Recorded::Recorder recorder(gpu);
    picks.record(gpu, recorder, store, objects);
    recorder.done();
    require(recorder.work.empty(), "A frame without clusters costs nothing");
    all.send();
    try {
        picks.pick(gpu, recorder, 0);
    } catch (const std::logic_error&) {
        return;
    }
    require(false, "A turn without a frame went through");
}

// What the last frame hid looks again, behind the depth of this one.
void rounds() {
    Picking all;
    auto& [gpu, picks, farthest, store, scene, instances, choices, lists, vp, work, objects, depth, looks, cut, blind] = all;
    const auto hides = [&] {
        all.collect(1);
        require(lists.parts[clusters::PICTURE].hides, "Something in the picture may be hidden");
        all.begin(), all.record(), all.send();
        return all.steps();
    };
    require(all.reserve() == Fit::yes, "There is memory for the lists");
    const std::string shadow = "ccSRPGBIDr", again = "NLRPGBIDr";
    same(hides(), "zzllzl" + shadow + "ccSRPGBID" + again, "The first frame of a view leaves its depth and looks");
    same(hides(), "ll" + shadow + "ccSRPGBID" + again, "The picture reports after its second round alone");
    const auto screen = [&] {
        const auto step = std::ranges::find(work.rbegin(), work.rend(), "cluster-step", &Picking::Work::kernel);
        clusters::Constants seen{};
        std::memcpy(&seen, step->constants.data(), step->constants.size());
        return seen.screen.w;
    };
    require(screen() == 1, "The first round does not use the depth of the last frame");
    cut = true;
    (void)hides();
    require(screen() == 0, "A cut uses the depth of the last frame");
    cut = false;

    // Paced: a steady view with nothing behind something else rests between two looks.
    unsigned looked = 0;
    for (unsigned i = 0; i < 48; ++i) {
        require(all.reserve() == Fit::yes, "There is memory for the lists");
        const auto steps = hides();
        all.finds({});
        looked += steps.contains('N');
    }
    require(looked < 24, "A view that hides nothing looks in every frame");
    Picking always({.paced = false});
    for (unsigned i = 0; i < 24; ++i) {
        always.frame();
        require(always.picks.again() || i < 0 || always.steps().contains('N'), "A view that is not paced left a look out");
    }
}

// Lists that grow during rendering, frames that are never submitted, and views that are removed.
void growth() {
    Picking all;
    auto& [gpu, picks, farthest, store, scene, instances, choices, lists, vp, work, objects, depth, looks, cut, blind] = all;
    all.frame(2);
    const auto triangles = picks.room().triangles;
    require(triangles == clusters::Room::LEAST, "The lists begin short");
    clusters::Counts full{};
    full[clusters::PICTURE][clusters::FULL] = 1;
    full[clusters::PICTURE][clusters::COARSER] = std::bit_cast<unsigned>(1.f);
    unsigned frames = 0;
    for (; picks.room().triangles == triangles && frames < 20; ++frames) {
        require(all.reserve() == Fit::yes, "There is memory for the lists");
        all.collect(2);
        all.begin(), all.record(), all.finds(full), all.send();
    }
    require(frames > 4 && frames < 20 && picks.room().triangles > 2 * triangles && !gpu.waits, "The lists did not grow, or waited for the card");
    require(picks.indices.bytes() == 12ull * picks.room().triangles && picks.drawn.bytes() == 48ull * picks.room().drawn, "A list has another length");

    // A frame that is lost took nothing with it: the next one clears and brings all of it again.
    for (unsigned i = 0; i < Recorded::flights; ++i)
        all.frame(2);
    Picking other;
    require(other.reserve() == Fit::yes, "There is memory for the lists");
    other.collect(2);
    other.begin(), other.record();
    const auto steps = other.steps();
    other.gpu.abandon();
    other.frame(2);
    require(other.steps() == steps && steps.starts_with("zz"), "A lost frame took something with it");
    other.collect(2);
    other.begin(), other.record();
    other.gpu.abandon();
    for (unsigned i = 0; i < 12; ++i)
        other.frame(2);
    require(other.picks.finished(0).size() == 1, "The counters of later frames did not come back after a lost one");

    // More objects than a turn has room for: the next frames have it, and pages that stay draw again.
    require(!picks.widened(), "Nobody was left out");
    const auto queue = picks.room().queue;
    require(picks.holds(gpu, 100, 4) == std::min(queue, 4 * 4096u), "Few objects fit");
    require(picks.holds(gpu, 200000, 4) > 4 * 4096u && !picks.widened(), "More come at once where the memory does");
    require(!gpu.waits, "Longer lists waited for the card");

    // Another view, which then goes away.
    all.frame(1, 2);
    for (unsigned i = 0; i < Recorded::flights; ++i)
        all.frame(1);
    const auto fills = gpu.fills;
    const auto alive = gpu.alive();
    picks.release(2);
    for (unsigned i = 0; i < Recorded::flights; ++i)
        all.frame(1);
    require(gpu.fills == fills, "A view that goes away costs the others something");
    all.frame(1, 2);
    require(gpu.fills > fills && gpu.alive() == alive, "A view that comes back binds what it let go of, or takes new memory");
}

bool refused(auto&& run) {
    try {
        run();
    } catch (const std::logic_error&) {
        return true;
    }
    return false;
}

// Two views share the lists, and the card still works on the first one when the second one records.
void together() {
    Picking all;
    auto& [gpu, picks, farthest, store, scene, instances, choices, lists, vp, work, objects, depth, looks, cut, blind] = all;
    for (unsigned i = 0; i < 2 * Recorded::flights; ++i)
        all.frame(2), all.frame(1, 1);
    const auto prepare = [&](Picking& one, unsigned pages, unsigned view) {
        require(one.reserve(view) == Fit::yes, "There is memory for the lists");
        one.collect(pages), one.begin(view), one.record(view);
    };
    // The second one orders all that either of them writes, before it goes on there.
    const auto touched = [&] {
        std::map<int, bool> out; // Whether it was written.
        for (const auto& one : work) {
            for (const auto id : one.reads)
                out[id];
            for (const auto id : one.writes)
                out[id] = true;
        }
        return out;
    };
    const auto fills = gpu.fills;
    prepare(all, 2, 0);
    clusters::Counts left{}, right{};
    left[clusters::PICTURE][clusters::TRIANGLES] = 100, right[clusters::PICTURE][clusters::TRIANGLES] = 200;
    all.finds(left), all.send();
    const auto before = touched();
    prepare(all, 1, 1);
    unsigned shared = 0;
    for (const auto& [id, wrote] : touched()) {
        const auto same = before.find(id);
        if (id < 0 || same == before.end() || !(wrote || same->second))
            continue;
        ++shared;
        require(gpu.world->items.at(id).opened == gpu.world->frame, "The second view goes on in a list without an order");
    }
    require(shared == 7 && gpu.fills == fills, "The views share the objects, the counters, the queues, what they begin with and three lists for the draws");
    all.finds(right), all.send();
    require(!gpu.waits, "A view waited for the other one");
    for (unsigned i = 0; i < Recorded::flights; ++i)
        prepare(all, 1, i % 2), all.finds(i % 2 ? right : left), all.send();
    prepare(all, 1, 0), all.send(), prepare(all, 1, 1), all.send();
    require(picks.last(0)[clusters::PICTURE][clusters::TRIANGLES] == 100 && picks.last(1)[clusters::PICTURE][clusters::TRIANGLES] == 200,
            "A view reads the counters of the other one");

    // The control: a write without an order, and both views in one list.
    const rhi::Slot slot{.access = rhi::BindingAccess::storageWrite};
    const auto program = gpu.kernel({.file = "control", .entry = "control", .label = "Control", .slots = {&slot, 1}});
    auto tables = gpu.tables({.tables = 1, .slots = {&slot, 1}});
    gpu.fill(tables, 0, program, std::array{gpu.source(picks.drawn.buffer())});
    const auto writes = [&](bool ordered) {
        Recorded::Recorder recorder(gpu);
        recorder.begin("Control");
        if (ordered)
            recorder.order(std::array{rhi::Change<Recorded>{.buffer = &picks.drawn.buffer(), .from = rhi::State::none, .to = rhi::State::write}});
        recorder.dispatch(program, tables, 0, rhi::Groups{1, 1});
    };
    require(refused([&] { writes(false); }) && !refused([&] { writes(true); }), "Nothing notices a write that does not wait for the first view");
    gpu.abandon();
    Picking one;
    one.frame(1), one.frame(1, 1);
    prepare(one, 1, 0);
    require(refused([&] { prepare(one, 1, 1); }), "Nothing notices two views in one list");

    // Longer lists for the second view. The old ones stay until the card is done with the first, however soon that is.
    for (const bool done : {false, true}) {
        Picking grows;
        auto& card = grows.gpu;
        grows.frame(1), grows.frame(1, 1), grows.frame(1);
        const auto old = grows.picks.indices.buffer().id;
        if (done)
            card.idle();
        require(grows.picks.holds(card, 200000, 4) > 4 * 4096u && grows.picks.indices.buffer().id != old, "Longer lists come at once where the memory does");
        grows.frame(1, 1);
        require(card.world->items.at(old).held == !done, done ? "The old lists stay without a reason" : "The old lists are gone while the card reads them");
        for (unsigned i = 0; i < Recorded::flights; ++i)
            grows.frame(1, i % 2);
        require(!card.world->items.at(old).held && card.waits == int(done), "The old lists stay for ever, or somebody waited");
    }
}

// With too little memory, views continue without clusters, wait, and request again.
void refusals() {
    Picking all;
    auto& [gpu, picks, farthest, store, scene, instances, choices, lists, vp, work, objects, depth, looks, cut, blind] = all;
    gpu.world->room = 4 << 20;
    require(all.reserve() == Fit::no && picks.isShort() && picks.missing(0) == Short::lists, "A full card");
    for (unsigned i = 0; i < Recorded::flights; ++i)
        gpu.next();
    require(picks.bytes() == 0 && !picks.begun(), "What is of use only together stays without the rest");
    auto requests = gpu.requests;
    unsigned views = 0;
    while (gpu.requests == requests && ++views < 1000)
        require(all.reserve() == Fit::no, "A full card"), gpu.next();
    require(views == passes::visibility::MemoryWait::pause, "A full card is asked too often, or never again");
    gpu.world->room = UINT64_MAX;
    require(all.reserve() == Fit::no, "Views rest after a no");
    picks.retry(farthest);
    all.frame(1);
    require(!picks.isShort() && picks.missing(0) == Short::none, "Memory that came back");

    // Lists that cannot grow stay as they are, with less detail.
    const auto bytes = picks.bytes();
    gpu.world->room = picks.indices.bytes();
    requests = gpu.requests;
    const auto most = picks.holds(gpu, 100000, 4);
    require(picks.bytes() == bytes && most == std::min(picks.room().queue, 4 * 4096u) && picks.isShort() && picks.missing(0) == Short::lists, "A full card, in play");
    all.frame(1);
    const auto asked = gpu.requests;
    all.frame(1);
    require(asked > requests && gpu.requests == asked, "A full card is asked in every frame");
    gpu.world->room = UINT64_MAX;
    picks.retry(farthest);
    require(picks.holds(gpu, 100000, 4) > most && picks.widened() && !picks.widened(), "Objects that were left out draw from clusters again");
    all.frame(1);

    // No memory for the depth of a larger picture: a view that has one goes on in one round.
    gpu.world->room = 1000;
    const glm::uvec2 wide{3840, 2160};
    require(picks.reserve(gpu, farthest, 0, store, wide, 1000, 10) == Fit::yes && picks.missing(0) == Short::depth, "An older depth is enough to go on");
    require(picks.reserve(gpu, farthest, 1, store, wide, 1000, 10) == Fit::no && picks.missing(1) == Short::depth, "Another view has none");
}

// A card that stays full, while the objects in view and the turns change from frame to frame. A browser may need a few frames for
// each answer. Views ask for a list of each length once, and not again before they have rested.
void crowds() {
    constexpr unsigned pause = passes::visibility::MemoryWait::pause;
    for (const long late : {0l, 1l, 2l, 5l}) {
        Picking all({.bytes = 128 << 20, .answers = !late}, late != 0);
        auto& [gpu, picks, farthest, store, scene, instances, choices, lists, vp, work, objects, depth, looks, cut, blind] = all;
        gpu.world->late = late;
        blind = true;
        while (all.reserve() != Fit::yes)
            gpu.next();
        all.frame(1);
        gpu.world->room = 1000; // Of a request.
        std::vector<unsigned> asks; // The views that requested memory.
        for (unsigned view = 0; view < 2 * pause; ++view) {
            const auto before = gpu.requests;
            require(all.reserve() == Fit::yes, "Views go on with the lists that they have");
            // The camera sees more than the lists hold. It takes as many as fit, which alone would want a longer list, but a shorter one.
            const auto seen = 9000 + 700 * (view % 7);
            all.collect(view % 3, seen, picks.holds(gpu, seen, 4));
            const auto wants = lists.parts[clusters::PICTURE].wants();
            require(wants > 4000 && wants <= 4096, "The view takes as many objects as its lists hold");
            all.begin(), all.record(), all.send();
            asks.insert(asks.end(), std::size_t(gpu.requests - before), view);
        }
        require(picks.isShort() && picks.missing(0) == Short::lists, "A full card, in play");
        // Three lists for the picture, and two lengths of what the turns begin with. Then the same once more after the rest.
        require(asks.size() == 10 && asks[4] <= unsigned(late) && asks[5] >= pause && asks[5] <= pause + unsigned(late) + 1 && asks[9] <= asks[5] + unsigned(late),
                "A card that stays full is asked again and again");
    }
}

// A frame that finds no memory for what it uploads is lost. The next ones rest and then draw all that it should have.
void unsent() {
    for (const bool answers : {true, false})
        for (const int which : {1, 2})
            for (const bool first : {true, false}) {
                Picking all({.answers = answers});
                auto& [gpu, picks, farthest, store, scene, instances, choices, lists, vp, work, objects, depth, looks, cut, blind] = all;
                blind = true;
                if (!first)
                    all.frame(2);
                require(all.reserve() == Fit::yes, "There is memory for the lists");
                all.collect(2);
                all.begin();
                gpu.unstaged = which; // The objects, or what the turns begin with.
                bool lost = false;
                try {
                    all.record();
                } catch (const std::runtime_error&) {
                    lost = true;
                }
                gpu.abandon();
                require(lost && picks.isShort(), "A frame without its uploads went through");
                unsigned views = 0;
                while (all.reserve() != Fit::yes && ++views < 1000) { // Levels are drawn, and new pages can arrive.
                    picks.feed(gpu, store, 0);
                    Recorded::Recorder recorder(gpu);
                    picks.record(gpu, recorder, store, objects);
                    recorder.done(), gpu.next(), picks.submitted(gpu, store);
                }
                require(views == passes::visibility::MemoryWait::pause && !picks.isShort(), "The views did not rest after a lost frame, or never draw again");
                all.frame(2);
                const std::string turn = "ccSRPGBIDr";
                same(all.steps(), (first ? "lzl" : "ll") + turn + turn + turn, "The frame after a lost one");
                all.frame(2);
                same(all.steps(), "ll" + turn + turn + turn, "The frame after that");
            }
    // Whatever else loses a frame says nothing about memory, so the next one draws.
    Picking all;
    all.frame(1);
    require(all.reserve() == Fit::yes, "There is memory for the lists");
    all.collect(1);
    all.begin();
    all.gpu.abandon();
    all.frame(1);
    require(!all.picks.isShort() && all.picks.finished(0).empty(), "A frame that was never sent has no counters");
}

// A browser answers some frames later, and draws detail levels until then.
void answers() {
    Picking all({.bytes = 128 << 20, .answers = false}, true);
    auto& [gpu, picks, farthest, store, scene, instances, choices, lists, vp, work, objects, depth, looks, cut, blind] = all;
    require(all.reserve() == Fit::later && !picks.isShort() && !picks.begun(), "Nobody knows yet");
    gpu.next();
    all.frame(2);
    const auto requests = gpu.requests;
    const auto triangles = picks.room().triangles;
    require(picks.holds(gpu, 200000, 4) == std::min(picks.room().queue, 4 * 4096u) && gpu.requests > requests, "Longer lists are on their way");
    const auto asked = gpu.requests;
    require(picks.holds(gpu, 200000, 4) == std::min(picks.room().queue, 4 * 4096u) && gpu.requests == asked, "One question at a time");
    gpu.next();
    require(all.reserve() == Fit::yes && picks.room().triangles > triangles && picks.widened(), "The longer lists did not come");
    all.frame(2);
    // Every view has its own counters, and draws without them until they are there.
    require(all.reserve(1) == Fit::later, "The depth of another view is on its way");
    gpu.next();
    all.frame(1, 1);

    // A view that grows before the first answer asks once more and not in every frame.
    Picking grows({.bytes = 128 << 20, .answers = false}, true);
    grows.gpu.world->room = 4 << 20;
    require(grows.reserve() == Fit::later, "Nobody knows yet");
    grows.gpu.next();
    require(grows.reserve() == Fit::no && grows.picks.missing(0) == Short::lists, "The answer is no");
    const auto before = grows.gpu.requests;
    for (unsigned i = 0; i < 100; ++i)
        grows.gpu.next(), require(grows.reserve() == Fit::no, "The answer stays");
    require(grows.gpu.requests == before, "A view asks again before it has rested");
    require(grows.gpu.alive() == 1 && !grows.picks.bytes(), "Only the depth stays, for other tests");
}

// The first memory of a scene that loads, a part in each frame.
void early() {
    Picking all;
    auto& [gpu, picks, farthest, store, scene, instances, choices, lists, vp, work, objects, depth, looks, cut, blind] = all;
    require(all.reserve(0, 10, true) == Fit::yes && picks.pool.tree && !picks.begun() && gpu.alive() == 2, "The pool comes first");
    require(all.reserve(0, 10, true) == Fit::yes && picks.begun() && gpu.alive() == 3, "Then the longest list");
    const auto bytes = picks.bytes();
    all.frame(1);
    require(picks.bytes() > bytes, "Then the rest");
}

} // namespace

int main() try {
    residency();
    streaming();
    turns();
    rounds();
    growth();
    together();
    refusals();
    crowds();
    unsent();
    answers();
    early();
    std::cout << "Cluster pages, turns, rounds, growth, two views, lost frames and full cards passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
