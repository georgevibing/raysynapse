// SPDX-License-Identifier: MIT
#pragma once

#include "cluster-pool.hpp"
#include "cluster-walk.hpp"
#include "depth-pyramid.hpp"
#include "visibility.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::gpu::passes::selection {

inline constexpr std::array<rhi::Slot, 9> walkSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::storageRead},             // The instances of the scene.
    {.number = 2, .access = rhi::BindingAccess::storageRead, .place = 1}, // ClusterPool::tree, then its pages.
    {.number = 3, .access = rhi::BindingAccess::storageRead, .place = 2},
    {.number = 4, .access = rhi::BindingAccess::storageRead, .place = 3}, // The depth pyramid.
    {.number = 5, .access = rhi::BindingAccess::storageReadWrite},
    {.number = 6, .access = rhi::BindingAccess::storageReadWrite, .place = 1},
    {.number = 7, .access = rhi::BindingAccess::storageWrite, .place = 2},
    {.number = 12, .access = rhi::BindingAccess::storageRead, .place = 7},
}};
inline constexpr std::array<rhi::Slot, 3> planSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 5, .access = rhi::BindingAccess::storageReadWrite},
    {.number = 8, .access = rhi::BindingAccess::storageWrite, .place = 3},
}};
inline constexpr std::array<rhi::Slot, 8> indexSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::storageRead},
    {.number = 2, .access = rhi::BindingAccess::storageRead, .place = 1},
    {.number = 3, .access = rhi::BindingAccess::storageRead, .place = 2},
    {.number = 5, .access = rhi::BindingAccess::storageReadWrite},
    {.number = 7, .access = rhi::BindingAccess::storageRead, .place = 5},
    {.number = 9, .access = rhi::BindingAccess::storageWrite, .place = 4},
    {.number = 12, .access = rhi::BindingAccess::storageRead, .place = 7},
}};

// The programs that pick clusters, in the order in which add() makes them. What draws the clusters: programs::clusterFiles.
struct ClusterProgram {
    const char *file, *entry;
    std::span<const rhi::Slot> slots;
};
inline constexpr std::array<ClusterProgram, 10> clusterPrograms{{
    {"cluster-again", "clusterAgain", planSlots},     {"cluster-retry", "clusterRetry", planSlots},
    {"cluster-later", "clusterLater", walkSlots},     {"cluster-step", "clusterStep", planSlots},
    {"cluster-records", "clusterRecords", walkSlots}, {"cluster-plan", "clusterPlan", planSlots},
    {"cluster-groups", "clusterGroups", walkSlots},   {"cluster-bins", "clusterBins", planSlots},
    {"cluster-indices", "clusterIndices", indexSlots}, {"cluster-draws", "clusterDraws", planSlots},
}};

using visibility::Short;

// A view in one frame.
struct ClusterFrame {
    unsigned view;
    const clusters::Lists& lists; // They stay until the frame is sent.
    const glm::mat4& vp;
    glm::uvec2 pixels;
    unsigned samples;
    bool reversed;
    const pyramid::Seen& seen; // From DepthPyramid::begin().
    std::uint64_t plain = 0;   // Lists::plain(), where rounds are paced.
    bool looks = true;         // The view has a pyramid of this size.
};

// Quality::virtualGeometry: picks the clusters that a frame draws, for a few shadow pages at a time and then for the picture. The
// graphics card walks the trees of all objects and leaves the triangles, and a command for each bin of draws. What it walks and
// how long the lists are: ../clusters.hpp. Programs: shaders/clusters.slang.
template<rhi::EffectDevice Gpu>
class ClusterPass {
  public:
    struct Ways {
        std::uint64_t bytes = UINT64_MAX; // Of a buffer that a program can see.
        bool answers = true; // The API says at once whether there is memory. After a no it is asked for the shortest lists that do.
        bool paced = true;   // clusters::Second says when the picture has a second round. Otherwise it has one whenever that may help.
    };
    // Before anything else: how this API differs from the others. Then a view can ask for memory.
    void open(const Ways& of, unsigned views) {
        if (!eyes.empty())
            return;
        ways = of;
        growth.most = unsigned(std::min<std::uint64_t>(growth.most, of.bytes / 12));
        constants = std::make_unique<clusters::Constants>();
        eyes.resize(views);
    }
    // With `later` a browser compiles the programs in the background.
    void add(Gpu& gpu, bool later) {
        static_assert(clusterPrograms.size() == std::tuple_size_v<decltype(programs)>);
        for (std::size_t i = 0; i < programs.size(); ++i) {
            const auto& [file, entry, slots] = clusterPrograms[i];
            programs[i] = gpu.kernel({.file = file, .entry = entry, .label = CLUSTERS, .slots = slots, .later = later});
        }
        const auto views = unsigned(eyes.size());
        walks.create(gpu, views, clusters::TURNS, walkSlots, 0);
        plans.create(gpu, views, clusters::TURNS, planSlots, 0);
        writes.create(gpu, views, clusters::TURNS, indexSlots, 0);
    }
    [[nodiscard]] bool ready() const { return writes.ready(); } // The last that add() makes.
    [[nodiscard]] rhi::Compiled state(const Gpu& gpu) const {
        auto all = rhi::Compiled::ready;
        for (const auto& program : programs)
            all = std::max(all, gpu.state(program));
        return all;
    }

    // Once for each frame of a view, before it chooses what draws from clusters: whether it can. The objects that it may draw from
    // them have `detail` triangles together and take `seeds` places in a queue. The first buffers are of use only together, and a
    // no to one of them gives the others back. Later a longer one takes the place of the old one, and without memory for that the
    // clusters get coarser. After a no nobody asks again before the views have rested, see MemoryWait, or before retry(). A view
    // can do without a depth pyramid of a new size as long as it has an older one: then it has one round.
    //
    // `early` is for a frame that draws none yet, so that the first memory comes a part at a time: the pool, then in the next frame
    // the longest list, and the rest when a frame draws. See begun().
    [[nodiscard]] rhi::Fit reserve(Gpu& gpu, visibility::DepthPyramid<Gpu>& farthest, unsigned view, const clusters::Store& store, glm::uvec2 pixels,
                                   std::uint64_t detail, std::size_t seeds, bool early = false) {
        if (wait.again(isShort()))
            retry(farthest);
        const bool knew = isShort();
        early &= !store.askBytes();
        const auto depth = early ? rhi::Fit::yes : farthest.reserve(gpu, view, pixels);
        eyes.at(view).flat = depth == rhi::Fit::no;
        auto fit = early || farthest.has(view) ? rhi::Fit::yes : depth;
        if (fit == rhi::Fit::no && !farthest.any())
            giveBack(gpu);
        else
            fit = std::max(fit, lists(gpu, view, store, pixels, detail, seeds, fit, early));
        if (isShort() && !knew)
            (void)wait.again(true); // The rest begins with this view.
        return fit;
    }
    // Something changed that may leave more memory, or need less.
    void retry(visibility::DepthPyramid<Gpu>& farthest) {
        farthest.retry(), pool.retry(), wait.retry();
        for (auto* each : all())
            each->retry();
        for (auto& eye : eyes) {
            for (auto& back : eye.results)
                back.counts.retry();
            eye.flat = false;
        }
        denied = Short::none;
        cramped = unread = false;
    }
    // Whether there was no memory for something that a view could use, and for what.
    [[nodiscard]] bool isShort() const {
        return denied != Short::none || cramped || unread || pool.isShort() || std::ranges::any_of(eyes, [](const Eye& eye) { return eye.flat; });
    }
    [[nodiscard]] Short missing(unsigned view) const {
        return denied != Short::none ? denied : cramped || pool.isShort() ? Short::lists : eyes.at(view).flat ? Short::depth : unread ? Short::readback : Short::none;
    }
    // For Store::fits. Before the first lists are there the store may grow as it likes, because they ask for its size.
    [[nodiscard]] rhi::Fit stock(Gpu& gpu, std::uint64_t treeBytes, std::uint64_t poolBytes) {
        return whole ? pool.reserve(gpu, treeBytes, poolBytes) : rhi::Fit::yes;
    }
    // Whether the longest list is there, so that a frame can make the rest and draw.
    [[nodiscard]] bool begun() const { return bool(indices); }
    [[nodiscard]] const clusters::Room& room() const { return size; }
    // After a yes of reserve(): how many objects a first queue can take, of the `seeds` that a turn may want, each with a `share` of
    // places. Asks for longer lists where that is too few. The other objects draw their triangles.
    [[nodiscard]] unsigned holds(Gpu& gpu, std::size_t seeds, unsigned share) {
        const auto most = [&] { return unsigned(std::min(std::uint64_t(size.queue), std::uint64_t(share) * seedRoom)); };
        const auto places = std::min(share * seeds, std::size_t(clusters::Room(growth.most).queue));
        if (whole && places > most()) {
            need(std::min(seeds, places));
            crowd = std::max(crowd, places);
            lengthen(gpu);
            left |= places > most();
        }
        return most();
    }
    // Whether draws that had no room in an older frame have it now, also in shadow pages that stay.
    [[nodiscard]] bool widened() { return std::exchange(wider, false); }
    // Without the clusters themselves.
    [[nodiscard]] std::uint64_t bytes() const {
        auto sum = pool.tree.bytes();
        for (const auto* each : {&counters, &args, &items, &drawn, &indices, &waiting})
            sum += each->bytes();
        return sum;
    }

    // Once for each frame of a view that draws from clusters, before it records: takes what an earlier one found, chooses the pages
    // that come and how each turn begins.
    void begin(Gpu& gpu, clusters::Store& store, const visibility::DepthPyramid<Gpu>& farthest, const ClusterFrame& frame) {
        const auto before = std::exchange(denied, Short::lists); // Unless this returns. A frame without memory for it is lost, and the views rest.
        const auto& lists = frame.lists;
        auto& eye = eyes.at(frame.view);
        collect(gpu, store, frame.view);
        if (frame.seen.cut)
            eye.second.forget();
        const auto pixels = std::uint64_t(frame.pixels.x) * frame.pixels.y;
        eye.second.sees(frame.plain, pixels);
        pool.turn(gpu, store);
        now = {.lists = &lists, .view = frame.view, .fresh = frame.seen.fresh, .asks = store.askBytes()};
        if (now.asks)
            store.looks();
        if (auto& back = eye.results[eye.turn]; back.counts && gpu.free(back.counts.buffer())) // Otherwise the frame goes without.
            now.back = &back, back.pixels = pixels, back.asks = now.asks, back.sent = false;
        std::size_t seeds = 0;
        for (const auto& part : lists.parts)
            seeds = std::max(seeds, part.wants());
        need(seeds);
        lengthen(gpu);
        if (const std::array sizes{pool.tree.bytes(), pool.pages.bytes(), waiting.bytes(), indices.bytes()}; std::exchange(bound, sizes) != sizes)
            for (auto* tables : {&walks, &plans, &writes}) // Also those of views that draw no more.
                tables->unbind();
        if (seeds > size.queue)
            throw std::logic_error("A view has more objects with clusters than holds() said");
        visibility::views(constants->views, frame.vp, frame.pixels, lists.changes, [&] { return lists.side; });
        const auto begins = [&](unsigned turn) { return lists.plan(turn, store, size, constants->views, eye.last[turn]); };
        auto picture = begins(clusters::PICTURE);
        if (const auto had = size.triangles; picture.triangles > had) {
            wanted = std::max(wanted, std::min(picture.triangles, growth.most));
            lengthen(gpu);
            if (size.triangles != had) // They came at once.
                picture = begins(clusters::PICTURE);
        }
        constants->mips = frame.seen.mips;
        constants->before = frame.seen.before;
        queues.clear();
        for (unsigned turn = 0; turn < lists.turns(); ++turn) { // The picture is the first here and the last to run.
            const auto& part = lists.parts[turn];
            auto& from = now.turns[turn];
            from.plan = turn == clusters::PICTURE ? picture : begins(turn);
            from.steps = part.steps, from.views = part.views;
            // The first round leaves room for what the second may add, so only lists that hold everything go without it.
            // Without a depth of this size nothing can look at all, and nothing is hidden either.
            from.second = Steps::again(turn, from.plan.tries, frame.looks, part.hides, [&] { return !ways.paced || eye.second.looks(store.streams()); });
            lists.start(tally, turn, from.plan.error, frame.seen.cut);
            const auto words = std::as_bytes(std::span(part.seeds)), numbers = std::as_bytes(std::span(tally));
            from.seeds = QUEUES + queues.size(), from.seedBytes = words.size();
            queues.insert(queues.end(), words.begin(), words.end());
            from.counters = QUEUES + queues.size(), from.counterBytes = numbers.size();
            queues.insert(queues.end(), numbers.begin(), numbers.end());
            lists.describe(*constants, turn, store, size, {glm::vec2(frame.pixels), frame.reversed ? 1.f : 0.f, now.fresh && again() ? 1.f : 0.f}, frame.samples,
                           from.plan.sure);
            std::memcpy(heads[turn].data(), constants.get(), HEAD);
        }
        if (QUEUES + queues.size() > waiting.bytes()) // holds() keeps every turn below its share.
            throw std::logic_error("The first queues of a frame are longer than their buffer");
        now.farthest = gpu.source(farthest.texels(frame.view));
        denied = before;
    }
    // Instead, for a frame that draws nothing from clusters but brings pages in for later ones.
    void feed(Gpu& gpu, clusters::Store& store, unsigned view) {
        now = {};
        collect(gpu, store, view);
        pool.turn(gpu, store);
    }
    // As soon as the frame records: the pages that come, and what each turn begins with. `instances` are those of the scene.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, const clusters::Store& store, const typename Gpu::Source& instances) {
        const auto before = std::exchange(denied, Short::lists); // As in begin(). It needs memory for what it uploads.
        pool.record(gpu, recorder, store, now.lists);
        if (now.lists) {
            now.instances = instances;
            if (waiting.bytes() != cleared) // Another one than in the last frame that was sent.
                recorder.zero(waiting.buffer());
            pieces.clear();
            for (unsigned turn = 0; turn < now.lists->turns(); ++turn) {
                const auto shared = std::as_bytes(std::span(constants.get(), 1)).first(offsetof(clusters::Constants, views) + now.turns[turn].views * sizeof(clusters::View));
                pieces.push_back({.at = turn * STRIDE, .bytes = heads[turn]});
                pieces.push_back({.at = turn * STRIDE + HEAD, .bytes = shared.subspan(HEAD)}); // Only the views in use. They stand last.
            }
            pieces.push_back({.at = QUEUES, .bytes = std::as_bytes(std::span(queues))});
            recorder.load(gpu, waiting.buffer(), pieces);
            if (now.asks) { // Nobody has looked for a page yet.
                const auto none = [](std::uint64_t, std::span<std::byte> to) { std::ranges::fill(to, std::byte()); };
                recorder.load(gpu, counters.buffer(), std::array{rhi::Piece<Gpu>{.size = ASKS + now.asks, .pack = rhi::Pack::rows(4, none)}});
            }
        }
        denied = before;
    }
    // Picks what a turn draws. The draws of the turn before must be recorded already. The picture is the last one.
    void pick(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned turn) {
        if (!now.lists || turn >= now.lists->turns())
            throw std::logic_error("A turn of clusters without a frame");
        using enum rhi::State;
        const auto& from = now.turns[turn];
        const bool first = !std::exchange(now.opened, true);
        const auto rests = first ? none : read, gave = first ? none : arguments;
        recorder.begin(turn == clusters::PICTURE ? "Pick clusters" : "Pick clusters for shadows");
        recorder.order(std::array{change(counters, now.asks ? read : rests, filled), change(items, rests, filled)});
        const auto start = gpu.source(waiting.buffer());
        // A turn without objects has no content for its queue, and no program looks there.
        recorder.copy(start, items.buffer(), std::array{rhi::CopyRegion{from.seeds, 0, std::max<std::uint64_t>(from.seedBytes, clusters::ITEM_BYTES)}});
        recorder.copy(start, counters.buffer(), std::array{rhi::CopyRegion{from.counters, 0, from.counterBytes}});
        recorder.order(std::array{change(counters, filled, write), change(items, filled, write), change(drawn, rests, write), change(indices, gave, write),
                                  change(args, gave, write)});
        walk(gpu, recorder, turn, false);
    }
    // Whether the picture has a second round. Without anything that may be hidden the first one picks all of it, and nothing looks at
    // the depth in between.
    [[nodiscard]] bool again() const { return now.turns[clusters::PICTURE].second; }
    // Between the depth of what the first round picked and the colour, with the pyramid of that depth: picks what the last frame hid
    // and this one does not.
    void pickAgain(Gpu& gpu, typename Gpu::Recorder& recorder) {
        if (!now.opened || !again())
            throw std::logic_error("A second round of clusters without a first one");
        using enum rhi::State;
        recorder.begin("Pick clusters again");
        recorder.order(std::array{change(counters, read, write), change(items, read, write), change(drawn, read, write), change(indices, arguments, write),
                                  change(args, arguments, write)});
        walk(gpu, recorder, clusters::PICTURE, true);
    }
    // The graphics card got the frame. Until then what record() brought waits for one that gets there.
    void submitted(Gpu& gpu, clusters::Store& store) {
        pool.submitted(gpu, store);
        if (now.lists)
            cleared = waiting.bytes();
        if (now.told) {
            auto& eye = eyes[now.view];
            eye.turn = (eye.turn + 1) % unsigned(eye.results.size());
            now.back->sent = true;
        }
        now = {};
    }
    // Lets go of what a view bound: it goes away, or gets another depth pyramid. Its counters stay for the next one.
    void release(unsigned view) {
        for (auto* tables : {&walks, &plans, &writes})
            tables->release(view);
    }

    // The counters of the last frame of a view that finished, and of all that its last begin() found.
    [[nodiscard]] const clusters::Counts& last(unsigned view) const {
        static constexpr clusters::Counts none{};
        return view < eyes.size() ? eyes[view].last : none;
    }
    [[nodiscard]] std::span<const clusters::Counts> finished(unsigned view) const {
        return view < eyes.size() ? eyes[view].told : std::span<const clusters::Counts>();
    }

    ClusterPool<Gpu> pool;
    // For the draws of a turn: what it picked, its triangles, and a command for each bin. See selection::draw.
    rhi::Asked<Gpu> drawn{rhi::BufferDesc{.corners = true}}, indices{rhi::BufferDesc{.indices = true}}, args{rhi::BufferDesc{.indirect = true}};

  private:
    using Steps = Walk<typename Gpu::Kernel>;
    // In `waiting`: constants for each turn, then the first queues and counters of all of them.
    static constexpr std::uint64_t STRIDE = (sizeof(clusters::Constants) + 255) / 256 * 256, QUEUES = clusters::TURNS * STRIDE;
    static constexpr std::size_t HEAD = offsetof(clusters::Constants, mips); // What differs between the turns.
    static constexpr std::uint64_t ASKS = 4ull * clusters::Room::counters(); // Where they start in the counters.
    struct Back { // The counters of all turns, then how much the views want each page.
        rhi::Asked<Gpu> counts{rhi::BufferDesc{.returned = true}};
        bool sent = false; // Below is the frame that comes back.
        std::array<bool, clusters::TURNS> ran{};
        bool looked = false; // Again, for what an older depth hid.
        unsigned cuts = 0;   // Of the view so far.
        std::uint64_t pixels = 0, asks = 0;
    };
    struct Eye {
        std::array<Back, 6> results; // A browser may read some frames later than the graphics card is done.
        unsigned turn = 0;           // The one that this view used longest ago.
        clusters::Counts last{};
        std::vector<clusters::Counts> told;
        clusters::Second second;
        bool flat = false; // There was no memory for its depth pyramid.
    };
    struct Turn {
        std::uint64_t seeds = 0, seedBytes = 0, counters = 0, counterBytes = 0; // In `waiting`.
        unsigned steps = 0, views = 0;
        clusters::Plan plan;
        bool second = false;
    };
    struct Now {
        const clusters::Lists* lists = nullptr; // From begin() until the frame is sent.
        unsigned view = 0;
        bool fresh = false; // It has the depth of the last frame.
        std::uint64_t asks = 0;
        Back* back = nullptr;               // Where its counters go.
        bool opened = false, told = false;  // A turn used the lists, and the last one left its counters there.
        typename Gpu::Source instances{}, farthest{};
        std::array<Turn, clusters::TURNS> turns{};
    };
    static rhi::Change<Gpu> change(const rhi::Asked<Gpu>& of, rhi::State from, rhi::State to) { return {.buffer = &of.buffer(), .from = from, .to = to}; }
    [[nodiscard]] auto all() { return std::array{&counters, &args, &items, &drawn, &indices, &waiting}; }

    // Objects that `waiting` has room for in each turn, and its bytes for so many.
    [[nodiscard]] static unsigned seedRoomFor(std::size_t seeds) { return unsigned(std::bit_ceil(std::max<std::size_t>(seeds + seeds / 4, 4096))); }
    [[nodiscard]] static std::uint64_t waitingBytes(unsigned seeds) { return QUEUES + clusters::TURNS * (seeds * std::uint64_t(sizeof(glm::uvec4)) + ASKS); }

    [[nodiscard]] rhi::Fit lists(Gpu& gpu, unsigned view, const clusters::Store& store, glm::uvec2 pixels, std::uint64_t detail, std::size_t seeds, rhi::Fit depth,
                                 bool early) {
        if (denied != Short::none)
            return rhi::Fit::no;
        if (whole) {
            // A store that asks by itself never needs more than there is.
            if (const auto fit = store.fits ? rhi::Fit::yes : pool.reserve(gpu, store.treeBytes(), store.poolBytes()); fit != rhi::Fit::yes)
                return fit;
            unread |= results(gpu, view, store) == rhi::Fit::no; // The first views have theirs. A later one draws without it.
            lengthen(gpu);
            return rhi::Fit::yes;
        }
        // Whoever asks first says how long. A view that needs more asks once more, for as much as its size can take, so that one
        // that moves does not ask for ever.
        if (const auto first = growth.before(0, seeds, detail, pixels); first > wanted)
            wanted = wanted && !ways.answers ? growth.before(0, seeds, clusters::Room::MOST, pixels) : first;
        seedsWanted = std::max(seedsWanted, seedRoomFor(seeds));
        const auto shorter = growth.least(seeds);
        const auto either = [&](auto&& ask) {
            const auto fit = ask(wanted);
            return fit != rhi::Fit::no || !ways.answers || shorter >= wanted ? fit : ask(wanted = shorter);
        };
        const bool pooled = bool(pool.tree);
        auto fit = pool.reserve(gpu, store.treeBytes(), store.poolBytes());
        if (early) {
            if (pooled && fit == rhi::Fit::yes)
                fit = either([&](unsigned triangles) { return rhi::fits(gpu, CLUSTERS, {{indices, 12ull * triangles}}); });
            if (fit == rhi::Fit::no)
                deny(gpu, Short::lists);
            return fit;
        }
        const auto read = results(gpu, view, store);
        fit = std::max({fit, read, either([&](unsigned triangles) {
            const clusters::Room of(triangles);
            // The counters have room for every page that the pool may ever hold. Without that a full pool could not ask for the
            // pages that a view needs, and near models would stay coarse.
            return rhi::fits(gpu, CLUSTERS, {{counters, ASKS + store.mostAskBytes()}, {args, 4ull * clusters::Room::arguments()},
                {items, std::uint64_t(clusters::ITEM_BYTES) * of.items()}, {drawn, std::uint64_t(clusters::DRAWN_BYTES) * of.drawn},
                {indices, 12ull * of.triangles}, {waiting, waitingBytes(seedsWanted)}});
        })});
        if (fit == rhi::Fit::no)
            deny(gpu, read == rhi::Fit::no ? Short::readback : Short::lists);
        if (std::max(fit, depth) != rhi::Fit::yes)
            return std::max(fit, depth);
        size = clusters::Room(std::exchange(wanted, 0));
        seedRoom = std::exchange(seedsWanted, 0);
        whole = true;
        return rhi::Fit::yes;
    }
    [[nodiscard]] rhi::Fit results(Gpu& gpu, unsigned view, const clusters::Store& store) {
        auto fit = rhi::Fit::yes;
        for (auto& back : eyes[view].results)
            fit = std::max(fit, rhi::fits(gpu, "Readback", {{back.counts, sizeof(clusters::Counts) + store.mostAskBytes()}}));
        return fit;
    }
    void deny(Gpu& gpu, Short why) {
        denied = why;
        giveBack(gpu);
    }
    // The first buffers, before anything draws from them. A pool that has pages already stays.
    void giveBack(Gpu& gpu) {
        if (whole)
            return;
        wanted = seedsWanted = 0;
        if (!pool.used())
            pool.release(gpu);
        for (auto* each : all())
            each->release(gpu);
        for (auto& eye : eyes)
            for (auto& back : eye.results)
                back.counts.release(gpu);
    }
    // The next lists should have room for so many objects in a turn.
    void need(std::size_t seeds) {
        wanted = std::max(wanted, growth.before(size.triangles, seeds, 0, {}));
        if (const auto count = seedRoomFor(seeds); count > seedRoom)
            seedsWanted = std::max(seedsWanted, count);
    }
    // Brings in longer lists for what frames asked for. One size at a time, so that a browser that answers later is not asked again
    // for each step of a scene that grows. And a longer list that it has refused does not take back the question for a shorter one.
    void lengthen(Gpu& gpu) {
        const auto places = std::exchange(crowd, 0);
        const auto longer = [&](unsigned triangles) {
            const clusters::Room of(triangles);
            const auto fit = rhi::fits(gpu, CLUSTERS, {{items, std::uint64_t(clusters::ITEM_BYTES) * of.items()}, {drawn, std::uint64_t(clusters::DRAWN_BYTES) * of.drawn},
                                                       {indices, 12ull * of.triangles}});
            if (fit == rhi::Fit::yes)
                size = of, wider |= std::exchange(left, false);
            return fit;
        };
        if (!asking && wanted > size.triangles)
            asking = wanted;
        wanted = 0;
        if (asking) {
            auto fit = longer(asking);
            if (const auto least = growth.least(places); fit == rhi::Fit::no && ways.answers && least > size.triangles && least < asking)
                (void)longer(least);
            cramped |= fit == rhi::Fit::no;
            if (fit != rhi::Fit::later)
                asking = 0;
        }
        if (!seedsAsking && seedsWanted > seedRoom)
            seedsAsking = seedsWanted;
        seedsWanted = 0;
        if (seedsAsking) {
            const auto fit = rhi::fits(gpu, CLUSTERS, {{waiting, waitingBytes(seedsAsking)}});
            if (fit == rhi::Fit::yes)
                seedRoom = seedsAsking, wider |= std::exchange(left, false);
            cramped |= fit == rhi::Fit::no;
            if (fit != rhi::Fit::later)
                seedsAsking = 0;
        }
    }

    // What earlier frames of a view found.
    void collect(Gpu& gpu, clusters::Store& store, unsigned view) {
        auto& eye = eyes.at(view);
        eye.told.clear();
        for (unsigned i = 0; i < eye.results.size(); ++i) { // The oldest first.
            auto& back = eye.results[(eye.turn + i) % eye.results.size()];
            if (!back.sent)
                continue;
            auto& counts = eye.last;
            found.resize(std::size_t(sizeof(counts) + back.asks));
            if (!gpu.take(back.counts.buffer(), found))
                continue;
            back.sent = false;
            std::memcpy(&counts, found.data(), sizeof(counts));
            if (back.asks) {
                asked.resize(std::size_t(back.asks / 4));
                std::memcpy(asked.data(), found.data() + sizeof(counts), std::size_t(back.asks));
                store.asked(asked, view);
            }
            for (unsigned turn = 0; turn < clusters::TURNS; ++turn) {
                if (!back.ran[turn])
                    counts[turn] = {};
                wanted = std::max(wanted, growth.saw(counts[turn], size, turn));
            }
            eye.told.push_back(counts);
            if (back.looked)
                eye.second.saw(counts[clusters::PICTURE], back.pixels, back.cuts);
            else
                eye.second.drew(counts[clusters::PICTURE], back.pixels, back.cuts);
        }
    }

    void walk(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned turn, bool second) {
        using enum rhi::State;
        const auto& from = now.turns[turn];
        const auto part = gpu.part(gpu.source(waiting.buffer()), turn * STRIDE, sizeof(clusters::Constants));
        const auto tree = gpu.source(pool.tree.buffer()), pages = gpu.source(pool.pages.buffer()), numbers = gpu.source(counters.buffer()),
                   shown = gpu.source(drawn.buffer()), calls = gpu.source(args.buffer());
        const auto walking = walks.bind(gpu, now.view, turn, programs[RECORDS], {},
                                        std::array{part, now.instances, tree, pages, now.farthest, numbers, gpu.source(items.buffer()), shown, calls});
        const auto planning = plans.bind(gpu, now.view, turn, programs[STEP], {}, std::array{part, numbers, calls});
        const auto writing = writes.bind(gpu, now.view, turn, programs[INDICES], {},
                                         std::array{part, now.instances, tree, pages, numbers, shown, gpu.source(indices.buffer()), calls});
        // What the dispatch before wrote, so that one call orders all of it before the next one.
        bool counted = false, listed = false, planned = false, called = false;
        const auto ready = [&](rhi::State next, bool lists) {
            std::array<rhi::Change<Gpu>, 4> changes;
            std::size_t count = 0;
            if (std::exchange(counted, true))
                changes[count++] = change(counters, write, write);
            if (std::exchange(listed, false))
                changes[count++] = change(items, write, write), changes[count++] = change(drawn, write, lists ? write : read);
            else if (!lists)
                changes[count++] = change(drawn, write, read);
            if (called ? next == write : planned || next == both)
                changes[count++] = change(args, called ? both : write, next);
            planned = next == write, called = next == both;
            if (count)
                recorder.order(std::span(changes).first(count));
        };
        const auto& p = programs;
        Steps::record(turn, from.steps, from.plan.tries, second, args.bytes(), {p[NEXT], p[RETRY], p[LATER], p[STEP], p[RECORDS], p[PLAN], p[GROUPS], p[BINS], p[INDICES], p[DRAWS]},
            [&](const auto& program) {
                ready(write, true);
                recorder.dispatch(program, plans.tables, planning, rhi::Groups{1, 1});
            },
            [&](const auto& program, const Dispatch& call) {
                ready(both, !call.indices);
                if (call.indices)
                    recorder.dispatch(program, writes.tables, writing, calls, call.arguments.offset);
                else
                    recorder.dispatch(program, walks.tables, walking, calls, call.arguments.offset), listed = true;
            });
        recorder.order(std::array{change(counters, write, read), change(items, write, read)});
        if (second || !from.second)
            report(gpu, recorder, turn);
        // Last. See HiddenObjects::record.
        recorder.order(std::array{change(args, write, arguments), change(indices, write, arguments)});
        recorder.end();
    }
    // Keeps the counters of a turn for the processor.
    void report(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned turn) {
        if (!now.back)
            return;
        auto& back = *now.back;
        const bool picture = turn == clusters::PICTURE;
        const std::array regions{rhi::CopyRegion{0, 4ull * clusters::BINS * turn, 4ull * clusters::BINS}, rhi::CopyRegion{ASKS, sizeof(clusters::Counts), now.asks}};
        recorder.copy(gpu.source(counters.buffer()), back.counts.buffer(), std::span(regions).first(picture && now.asks ? 2 : 1));
        if (!picture)
            return;
        back.looked = now.fresh && again(), back.cuts = eyes[now.view].second.cuts();
        for (unsigned t = 0; t < clusters::TURNS; ++t)
            back.ran[t] = t == clusters::PICTURE || now.turns[t].seedBytes;
        now.told = true;
    }

    Ways ways;
    enum { NEXT, RETRY, LATER, STEP, RECORDS, PLAN, GROUPS, BINS, INDICES, DRAWS }; // As Walk::Kernels.
    std::array<typename Gpu::Kernel, 10> programs;
    rhi::LiveTables<Gpu> walks, plans, writes;
    // The counters start with those of a turn and end with how much its views want each page. `items` holds the queues.
    rhi::Asked<Gpu> counters, items, waiting{rhi::BufferDesc{.zeroed = true, .constants = true}};
    std::array<std::uint64_t, 4> bound{}; // The lengths of what all views bind. A longer buffer is another one.
    std::uint64_t cleared = 0; // The length of the last that a frame has cleared and used.
    std::vector<Eye> eyes;
    Now now;

    clusters::Growth growth;
    clusters::Room size{0};
    // Triangles that the last readings want, and those that memory was asked for. Objects that a turn has room for in `waiting`,
    // those that it should have, and those that memory was asked for. Places in a queue that a turn did not find.
    unsigned wanted = 0, asking = 0, seedRoom = 0, seedsWanted = 0, seedsAsking = 0;
    std::size_t crowd = 0;
    bool whole = false;               // All of the first buffers are there.
    bool left = false, wider = false;  // See widened().
    bool cramped = false, unread = false;
    Short denied = Short::none; // Nothing draws from clusters.
    visibility::MemoryWait wait;

    // Kept for their memory.
    std::unique_ptr<clusters::Constants> constants;
    std::array<std::array<std::byte, HEAD>, clusters::TURNS> heads;
    std::vector<unsigned> tally, asked;
    std::vector<std::byte> queues, found;
    std::vector<rhi::Piece<Gpu>> pieces;
};

} // namespace engine::gpu::passes::selection
