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

namespace raysynapse::gpu::passes::selection {

inline constexpr std::array<rhi::Slot, 9> walkSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::storageRead},             // Scene instances.
    {.number = 2, .access = rhi::BindingAccess::storageRead, .place = 1}, // ClusterPool::tree. ClusterPool::pages follows.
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

// Cluster selection programs, in the order of `programs`. The programs that draw clusters are in programs::clusterFiles.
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

// The view of the current frame.
struct ClusterFrame {
    unsigned view;
    const clusters::Lists& lists; // Valid until the frame is submitted.
    const glm::mat4& vp;
    glm::uvec2 pixels;
    unsigned samples;
    bool reversed;
    const pyramid::Seen& seen; // From DepthPyramid::begin().
    std::uint64_t plain = 0;   // Lists::plain(), for paced second rounds.
    bool looks = true;         // The view has a pyramid of this size.
};

// Quality::virtualGeometry: selects the clusters that a frame draws, in turns: batches of shadow pages, then the picture.
// The GPU traverses the cluster trees of all objects and writes the triangles and one indirect command per draw bin.
// Traversal and list sizes: ../clusters.hpp. Programs: shaders/clusters.slang.
template<rhi::EffectDevice Gpu>
class ClusterPass {
  public:
    struct Ways {
        std::uint64_t bytes = UINT64_MAX; // Largest buffer that a program can bind.
        bool answers = true; // The API reports a failed allocation at once. The smallest sufficient lists are then requested instead.
        bool paced = true;   // clusters::Second decides when the picture has a second round. Otherwise it has one whenever occlusion is possible.
    };
    // Call first, with the properties of this API. Views can request memory afterwards.
    void open(const Ways& of, unsigned views) {
        if (!eyes.empty())
            return;
        ways = of;
        growth.most = unsigned(std::min<std::uint64_t>(growth.most, of.bytes / 12));
        constants = std::make_unique<clusters::Constants>();
        eyes.resize(views);
    }
    // With `later` WebGPU compiles the programs in the background.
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
    [[nodiscard]] bool ready() const { return writes.ready(); } // The last member that add() creates.
    [[nodiscard]] rhi::Compiled state(const Gpu& gpu) const {
        auto all = rhi::Compiled::ready;
        for (const auto& program : programs)
            all = std::max(all, gpu.state(program));
        return all;
    }

    // Call once per frame of a view, before it decides what draws from clusters. Returns whether it can use them. `detail`
    // is the number of triangles of all candidate objects at full detail, and `seeds` the number of queue entries they
    // need. The first buffers are allocated together or not at all. Later a longer buffer replaces a shorter one, and if
    // that fails the clusters get coarser. After a refusal nothing is requested again until MemoryWait allows it or retry()
    // is called. A view whose new depth pyramid does not fit keeps using an older one and has one round only.
    //
    // With `early`, for a frame that draws no clusters yet, memory is requested in steps: the pool, the index list in the
    // next frame, and the rest once a frame draws. See begun().
    [[nodiscard]] rhi::Fit reserve(Gpu& gpu, visibility::DepthPyramid<Gpu>& farthest, unsigned view, const clusters::Store& store, glm::uvec2 pixels,
                                   std::uint64_t detail, std::size_t seeds, bool early = false) {
        if (wait.again(isShort()))
            retry(farthest, rhi::Retry::pause);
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
            (void)wait.again(true); // The waiting time begins with this view.
        return fit;
    }
    // Call when more memory may be available or less is needed.
    void retry(visibility::DepthPyramid<Gpu>& farthest, rhi::Retry why = rhi::Retry::change) {
        farthest.retry(why), pool.retry(why), wait.retry();
        for (auto* each : all())
            each->retry(why);
        for (auto& eye : eyes) {
            for (auto& back : eye.results)
                back.counts.retry(why);
            eye.flat = false;
        }
        denied = Short::none;
        cramped = unread = false;
    }
    // Whether an allocation that a view could use has failed, and which one.
    [[nodiscard]] bool isShort() const {
        return denied != Short::none || cramped || unread || pool.isShort() || std::ranges::any_of(eyes, [](const Eye& eye) { return eye.flat; });
    }
    [[nodiscard]] Short missing(unsigned view) const {
        return denied != Short::none ? denied : cramped || pool.isShort() ? Short::lists : eyes.at(view).flat ? Short::depth : unread ? Short::readback : Short::none;
    }
    // For Store::fits. Before the first lists exist the store may grow freely, because reserve() then requests its size.
    [[nodiscard]] rhi::Fit stock(Gpu& gpu, std::uint64_t treeBytes, std::uint64_t poolBytes) {
        return whole ? pool.reserve(gpu, treeBytes, poolBytes) : rhi::Fit::yes;
    }
    // Whether the index list exists, so that a frame can allocate the rest and draw.
    [[nodiscard]] bool begun() const { return bool(indices); }
    [[nodiscard]] const clusters::Room& room() const { return size; }
    // Call after reserve() succeeded. Returns how many objects fit in the first queue of a turn that wants `seeds` of them,
    // at `share` entries each. Requests longer lists if that is too few. The remaining objects draw their ordinary triangles.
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
    // Whether draws that did not fit in an earlier frame fit now. Cached shadow pages have to be drawn again then.
    [[nodiscard]] bool widened() { return std::exchange(wider, false); }
    // Bytes of all buffers except the cluster pages.
    [[nodiscard]] std::uint64_t bytes() const {
        auto sum = pool.tree.bytes();
        for (const auto* each : {&counters, &args, &items, &drawn, &indices, &waiting})
            sum += each->bytes();
        return sum;
    }

    // Call once per frame of a view that draws clusters, before recording. Reads back the results of earlier frames, and
    // chooses the pages to upload and the initial state of each turn.
    void begin(Gpu& gpu, clusters::Store& store, const visibility::DepthPyramid<Gpu>& farthest, const ClusterFrame& frame) {
        const auto before = std::exchange(denied, Short::lists); // Stays set if this throws. The frame is then lost, and the views wait before the next request.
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
        if (auto& back = eye.results[eye.turn]; back.counts && gpu.free(back.counts.buffer())) // Otherwise this frame has no readback.
            now.back = &back, back.pixels = pixels, back.asks = now.asks, back.sent = false;
        std::size_t seeds = 0;
        for (const auto& part : lists.parts)
            seeds = std::max(seeds, part.wants());
        need(seeds);
        lengthen(gpu);
        if (const std::array sizes{pool.tree.bytes(), pool.pages.bytes(), waiting.bytes(), indices.bytes()}; std::exchange(bound, sizes) != sizes)
            for (auto* tables : {&walks, &plans, &writes}) // Including those of views that no longer draw.
                tables->unbind();
        if (seeds > size.queue)
            throw std::logic_error("A view has more objects with clusters than holds() said");
        visibility::views(constants->views, frame.vp, frame.pixels, lists.changes, [&] { return lists.side; });
        const auto begins = [&](unsigned turn) { return lists.plan(turn, store, size, constants->views, eye.last[turn]); };
        auto picture = begins(clusters::PICTURE);
        if (const auto had = size.triangles; picture.triangles > had) {
            wanted = std::max(wanted, std::min(picture.triangles, growth.most));
            lengthen(gpu);
            if (size.triangles != had) // The allocation succeeded immediately.
                picture = begins(clusters::PICTURE);
        }
        constants->mips = frame.seen.mips;
        constants->before = frame.seen.before;
        queues.clear();
        for (unsigned turn = 0; turn < lists.turns(); ++turn) { // The picture is turn 0 but runs last.
            const auto& part = lists.parts[turn];
            auto& from = now.turns[turn];
            from.plan = turn == clusters::PICTURE ? picture : begins(turn);
            from.steps = part.steps, from.views = part.views;
            // The first round reserves space for the second. Only lists that hold everything go without one. Without a
            // depth pyramid of this size there is no occlusion test, and nothing is hidden.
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
        if (QUEUES + queues.size() > waiting.bytes()) // holds() keeps every turn within its share.
            throw std::logic_error("The first queues of a frame are longer than their buffer");
        now.farthest = gpu.source(farthest.texels(frame.view));
        denied = before;
    }
    // Replaces begin() for a frame that draws no clusters but uploads pages for later ones.
    void feed(Gpu& gpu, clusters::Store& store, unsigned view) {
        now = {};
        collect(gpu, store, view);
        pool.turn(gpu, store);
    }
    // Call at the start of recording: uploads the pages and the initial state of each turn. `instances` are those of the
    // scene.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, const clusters::Store& store, const typename Gpu::Source& instances) {
        const auto before = std::exchange(denied, Short::lists); // As in begin(), because this allocates upload memory.
        pool.record(gpu, recorder, store, now.lists);
        if (now.lists) {
            now.instances = instances;
            if (waiting.bytes() != cleared) // Not the buffer of the last submitted frame.
                recorder.zero(waiting.buffer());
            pieces.clear();
            for (unsigned turn = 0; turn < now.lists->turns(); ++turn) {
                const auto shared = std::as_bytes(std::span(constants.get(), 1)).first(offsetof(clusters::Constants, views) + now.turns[turn].views * sizeof(clusters::View));
                pieces.push_back({.at = turn * STRIDE, .bytes = heads[turn]});
                pieces.push_back({.at = turn * STRIDE + HEAD, .bytes = shared.subspan(HEAD)}); // The array of views is the last member, so only the used ones are uploaded.
            }
            pieces.push_back({.at = QUEUES, .bytes = std::as_bytes(std::span(queues))});
            recorder.load(gpu, waiting.buffer(), pieces);
            if (now.asks) { // No view has requested a page yet.
                const auto none = [](std::uint64_t, std::span<std::byte> to) { std::ranges::fill(to, std::byte()); };
                recorder.load(gpu, counters.buffer(), std::array{rhi::Piece<Gpu>{.size = ASKS + now.asks, .pack = rhi::Pack::rows(4, none)}});
            }
        }
        denied = before;
    }
    // Selects what a turn draws. Call after recording the draws of the previous turn. The picture is the last turn.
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
        // The queue of a turn without objects is empty and is not read, but a copy needs at least one entry.
        recorder.copy(start, items.buffer(), std::array{rhi::CopyRegion{from.seeds, 0, std::max<std::uint64_t>(from.seedBytes, clusters::ITEM_BYTES)}});
        recorder.copy(start, counters.buffer(), std::array{rhi::CopyRegion{from.counters, 0, from.counterBytes}});
        recorder.order(std::array{change(counters, filled, write), change(items, filled, write), change(drawn, rests, write), change(indices, gave, write),
                                  change(args, gave, write)});
        walk(gpu, recorder, turn, false);
    }
    // Whether the picture has a second round. When nothing can be hidden, the first round selects everything and no depth
    // test is needed in between.
    [[nodiscard]] bool again() const { return now.turns[clusters::PICTURE].second; }
    // Call between the depth pass of the first round and the colour pass, with the depth pyramid of that pass. Selects what
    // was hidden in the last frame but is visible in this one.
    void pickAgain(Gpu& gpu, typename Gpu::Recorder& recorder) {
        if (!now.opened || !again())
            throw std::logic_error("A second round of clusters without a first one");
        using enum rhi::State;
        recorder.begin("Pick clusters again");
        recorder.order(std::array{change(counters, read, write), change(items, read, write), change(drawn, read, write), change(indices, arguments, write),
                                  change(args, arguments, write)});
        walk(gpu, recorder, clusters::PICTURE, true);
    }
    // Call after the frame was submitted. Until then the uploads of record() stay pending.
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
    // Forgets the bindings of a view that is removed or gets another depth pyramid. Its counters stay.
    void release(unsigned view) {
        for (auto* tables : {&walks, &plans, &writes})
            tables->release(view);
    }

    // The counters of the last completed frame of a view, and of all frames that its last begin() read back.
    [[nodiscard]] const clusters::Counts& last(unsigned view) const {
        static constexpr clusters::Counts none{};
        return view < eyes.size() ? eyes[view].last : none;
    }
    [[nodiscard]] std::span<const clusters::Counts> finished(unsigned view) const {
        return view < eyes.size() ? eyes[view].told : std::span<const clusters::Counts>();
    }

    ClusterPool<Gpu> pool;
    // Output for the draws of a turn: the selected clusters, their indices, and one command per bin. See selection::draw.
    rhi::Asked<Gpu> drawn{rhi::BufferDesc{.corners = true}}, indices{rhi::BufferDesc{.indices = true}}, args{rhi::BufferDesc{.indirect = true}};

  private:
    using Steps = Walk<typename Gpu::Kernel>;
    // Layout of `waiting`: constants of each turn, then the initial queues and counters of all turns.
    static constexpr std::uint64_t STRIDE = (sizeof(clusters::Constants) + 255) / 256 * 256, QUEUES = clusters::TURNS * STRIDE;
    static constexpr std::size_t HEAD = offsetof(clusters::Constants, mips); // Bytes of the constants that differ between turns.
    static constexpr std::uint64_t ASKS = 4ull * clusters::Room::counters(); // Byte offset of the page requests in the counters.
    struct Back { // The counters of all turns, then the page requests of the views.
        rhi::Asked<Gpu> counts{rhi::BufferDesc{.returned = true}};
        bool sent = false; // Submitted and not read back yet.
        std::array<bool, clusters::TURNS> ran{};
        bool looked = false; // Had a second round for what the old depth hid.
        unsigned cuts = 0;   // Number of camera cuts of the view so far.
        std::uint64_t pixels = 0, asks = 0;
    };
    struct Eye {
        std::array<Back, 6> results; // WebGPU can return results some frames after the GPU is done.
        unsigned turn = 0;           // Index of the oldest entry.
        clusters::Counts last{};
        std::vector<clusters::Counts> told;
        clusters::Second second;
        bool flat = false; // Allocating its depth pyramid failed.
    };
    struct Turn {
        std::uint64_t seeds = 0, seedBytes = 0, counters = 0, counterBytes = 0; // Offsets and sizes in `waiting`.
        unsigned steps = 0, views = 0;
        clusters::Plan plan;
        bool second = false;
    };
    struct Now {
        const clusters::Lists* lists = nullptr; // Set from begin() until the frame is submitted.
        unsigned view = 0;
        bool fresh = false; // The depth of the last frame is available.
        std::uint64_t asks = 0;
        Back* back = nullptr;               // Receives the counters.
        bool opened = false, told = false;  // `opened`: a turn has used the lists. `told`: the last turn has copied its counters.
        typename Gpu::Source instances{}, farthest{};
        std::array<Turn, clusters::TURNS> turns{};
    };
    static rhi::Change<Gpu> change(const rhi::Asked<Gpu>& of, rhi::State from, rhi::State to) { return {.buffer = &of.buffer(), .from = from, .to = to}; }
    [[nodiscard]] auto all() { return std::array{&counters, &args, &items, &drawn, &indices, &waiting}; }

    // Objects per turn that `waiting` has room for, and its size in bytes for that many.
    [[nodiscard]] static unsigned seedRoomFor(std::size_t seeds) { return unsigned(std::bit_ceil(std::max<std::size_t>(seeds + seeds / 4, 4096))); }
    [[nodiscard]] static std::uint64_t waitingBytes(unsigned seeds) { return QUEUES + clusters::TURNS * (seeds * std::uint64_t(sizeof(glm::uvec4)) + ASKS); }

    [[nodiscard]] rhi::Fit lists(Gpu& gpu, unsigned view, const clusters::Store& store, glm::uvec2 pixels, std::uint64_t detail, std::size_t seeds, rhi::Fit depth,
                                 bool early) {
        if (denied != Short::none)
            return rhi::Fit::no;
        if (whole) {
            // A store with `fits` set requests its own memory.
            if (const auto fit = store.fits ? rhi::Fit::yes : pool.reserve(gpu, store.treeBytes(), store.poolBytes()); fit != rhi::Fit::yes)
                return fit;
            unread |= results(gpu, view, store) == rhi::Fit::no; // The first views have their readback buffers. A later one can draw without them.
            lengthen(gpu);
            return rhi::Fit::yes;
        }
        // The first view sets the size. A view that needs more asks once, for the most that its resolution can use, so that
        // a moving view does not repeat the request.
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
            // The counters have room for every page that the pool can ever hold. Otherwise a full pool could not receive
            // the requests for nearby pages.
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
    // Releases the first buffers before they are used. A pool that already has pages is kept.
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
    // Requests room for this many objects per turn in the next lists.
    void need(std::size_t seeds) {
        wanted = std::max(wanted, growth.before(size.triangles, seeds, 0, {}));
        if (const auto count = seedRoomFor(seeds); count > seedRoom)
            seedsWanted = std::max(seedsWanted, count);
    }
    // Requests the longer lists that earlier frames needed. Only one size is pending at a time, so that an asynchronous
    // answer is not overtaken by new requests while the scene grows.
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

    // Reads back the results of earlier frames of a view.
    void collect(Gpu& gpu, clusters::Store& store, unsigned view) {
        auto& eye = eyes.at(view);
        eye.told.clear();
        for (unsigned i = 0; i < eye.results.size(); ++i) { // Oldest first.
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
        // What the previous dispatch wrote, so that all barriers go into one call.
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
        // This barrier comes last. See HiddenObjects::record.
        recorder.order(std::array{change(args, write, arguments), change(indices, write, arguments)});
        recorder.end();
    }
    // Copies the counters of a turn for readback.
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
    enum { NEXT, RETRY, LATER, STEP, RECORDS, PLAN, GROUPS, BINS, INDICES, DRAWS }; // In the order of Walk::Kernels.
    std::array<typename Gpu::Kernel, 10> programs;
    rhi::LiveTables<Gpu> walks, plans, writes;
    // The counters of a turn, followed by the page requests of its views. `items` holds the queues.
    rhi::Asked<Gpu> counters, items, waiting{rhi::BufferDesc{.zeroed = true, .constants = true}};
    std::array<std::uint64_t, 4> bound{}; // Sizes of the buffers that all views bind. A change means that a buffer was replaced.
    std::uint64_t cleared = 0; // Size of the last `waiting` buffer that a submitted frame cleared.
    std::vector<Eye> eyes;
    Now now;

    clusters::Growth growth;
    clusters::Room size{0};
    // `wanted`, `asking`: triangles that recent readbacks need, and those of the pending request. `seedRoom`,
    // `seedsWanted`, `seedsAsking`: objects per turn that `waiting` holds, should hold, and has a pending request for.
    unsigned wanted = 0, asking = 0, seedRoom = 0, seedsWanted = 0, seedsAsking = 0;
    std::size_t crowd = 0;
    bool whole = false;               // All of the first buffers exist.
    bool left = false, wider = false;  // See widened().
    bool cramped = false, unread = false;
    Short denied = Short::none; // If set, nothing draws from clusters.
    visibility::MemoryWait wait;

    // Reused to avoid allocations.
    std::unique_ptr<clusters::Constants> constants;
    std::array<std::array<std::byte, HEAD>, clusters::TURNS> heads;
    std::vector<unsigned> tally, asked;
    std::vector<std::byte> queues, found;
    std::vector<rhi::Piece<Gpu>> pieces;
};

} // namespace raysynapse::gpu::passes::selection
