// SPDX-License-Identifier: MIT
#pragma once

#include "depth-pyramid.hpp"
#include "visibility.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace engine::gpu::passes::visibility {

inline constexpr std::array<rhi::Slot, 4> testSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::storageRead},
    {.number = 2, .access = rhi::BindingAccess::storageRead, .place = 1}, // The depth pyramid.
    {.number = 4, .access = rhi::BindingAccess::storageReadWrite},
}};
inline constexpr std::array<rhi::Slot, 3> startSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 3, .access = rhi::BindingAccess::storageWrite, .place = 1},
    {.number = 4, .access = rhi::BindingAccess::storageRead, .place = 3},
}};
inline constexpr std::array<rhi::Slot, 5> drawSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 3, .access = rhi::BindingAccess::storageRead, .place = 2},
    {.number = 5, .access = rhi::BindingAccess::storageRead, .place = 4},
    {.number = 6, .access = rhi::BindingAccess::storageWrite, .place = 2},
    {.number = 7, .access = rhi::BindingAccess::storageWrite, .place = 3},
}};

// The programs, in the order in which they run. They need those of depth-pyramid.hpp too: programs::cullingFiles.
inline constexpr std::array<const char*, 3> hiddenPrograms{"hidden-test", "hidden-starts", "hidden-draws"};

// Quality::occlusionCulling: counts for each later draw the copies that show behind what the first round drew. Without memory
// for its lists every object draws. What it tests: ../hidden.hpp. Program: shaders/hidden.slang.
template<rhi::EffectDevice Gpu>
class HiddenObjects {
  public:
    // With `later` a browser compiles the programs in the background.
    void add(Gpu& gpu, unsigned views, bool later) {
        const auto program = [&](const char* file, const char* entry, std::span<const rhi::Slot> slots) {
            return gpu.kernel({.file = file, .entry = entry, .label = LABEL, .slots = slots, .later = later});
        };
        testing = program(hiddenPrograms[0], "hiddenTest", testSlots);
        starting = program(hiddenPrograms[1], "hiddenStarts", startSlots);
        drawing = program(hiddenPrograms[2], "hiddenDraws", drawSlots);
        tests.create(gpu, views, 1, testSlots, 0);
        sums.create(gpu, views, 1, startSlots, 0);
        writes.create(gpu, views, 1, drawSlots, 0);
        eyes.resize(views);
    }
    [[nodiscard]] bool ready() const { return !eyes.empty(); }
    [[nodiscard]] rhi::Compiled state(const Gpu& gpu) const { return std::max({gpu.state(testing), gpu.state(starting), gpu.state(drawing)}); }

    // Before a frame of a view: whether there is memory to test so many objects of a scene with so many Plan::words(). Asks for
    // half as much again, so that a few more objects need no other buffers.
    [[nodiscard]] rhi::Fit reserve(Gpu& gpu, unsigned view, std::size_t tested, unsigned words) {
        auto& eye = eyes.at(view);
        auto fit = rhi::Fit::yes;
        for (auto& back : eye.results)
            fit = std::max(fit, rhi::fits(gpu, "Readback", {{back.counts, 4 * MOST}}));
        unread = fit == rhi::Fit::no;
        if (unread)
            return fit;
        const hidden::Storage need(tested, words);
        const auto wish = [](rhi::Asked<Gpu>& at, std::uint64_t bytes, const char* label = LABEL) {
            return rhi::Wish<Gpu>{at, bytes, bytes / 8 * 12, label};
        };
        const auto held = [&] { // Each of these only grows.
            return eye.boxes.bytes() + eye.guess.bytes() + eye.commands.bytes() + bits.bytes() + starts.bytes() + objects.bytes() + args.bytes();
        };
        const auto before = held();
        fit = std::max(fit, rhi::fits(gpu, LABEL,
            {{eye.groups, need.dispatch}, wish(eye.boxes, need.boxes), wish(eye.guess, need.bits), wish(eye.commands, need.commands),
             wish(eye.list, need.objects, "Occlusion culling list"), wish(bits, need.bits), wish(starts, need.prefixes),
             wish(objects, need.objects), wish(args, need.arguments)}));
        if (held() != before) // The tables would hold on to the old ones.
            tests.unbind(), sums.unbind(), writes.unbind();
        return fit;
    }
    // After a no: whether there was none for what comes back, or else for the lists.
    [[nodiscard]] bool withoutResults() const { return unread; }
    // Something changed that may leave more memory.
    void retry() {
        for (auto* each : {&bits, &starts, &objects, &args})
            each->retry();
        for (auto& eye : eyes) {
            for (auto* each : eye.lists())
                each->retry();
            for (auto& back : eye.results)
                back.counts.retry();
        }
    }
    [[nodiscard]] std::uint64_t bytes() const {
        auto all = bits.bytes() + starts.bytes() + objects.bytes() + args.bytes() + written();
        for (const auto& eye : eyes)
            for (const auto& back : eye.results)
                all += back.counts.bytes();
        return all;
    }
    // Of these, what a native API holds again for each further frame in flight.
    [[nodiscard]] std::uint64_t written() const {
        std::uint64_t all = 0;
        for (const auto& eye : eyes)
            all += eye.boxes.bytes() + eye.guess.bytes() + eye.commands.bytes() + eye.list.bytes() + eye.groups.bytes();
        return all;
    }

    // Once for each frame of a view, also for one without a test: takes what an earlier one found.
    void collect(Gpu& gpu, unsigned view) {
        auto& eye = eyes.at(view);
        for (unsigned i = 0; i < eye.results.size(); ++i) { // The oldest first.
            auto& back = eye.results[(eye.turn + i) % eye.results.size()];
            const auto all = std::span(found).first(back.words + hidden::COUNTS);
            if (!back.words || !gpu.take(back.counts.buffer(), std::as_writable_bytes(all)))
                continue;
            eye.shown.assign(all.begin(), all.begin() + back.words);
            std::ranges::copy(all.subspan(back.words), eye.last.begin());
            back.words = 0;
        }
    }
    // What the last finished frame of a view left out. See hidden::Count.
    using Counts = std::array<unsigned, hidden::COUNTS>;
    [[nodiscard]] const Counts& last(unsigned view) const {
        static constexpr Counts none{};
        return view < eyes.size() ? eyes[view].last : none;
    }

    // After collect() and a yes of reserve(), and before the frame records. The plan learns what showed, and stays until close().
    void begin(Gpu& gpu, unsigned view, hidden::Plan& plan, const glm::mat4& vp, glm::uvec2 pixels, bool reversed, const pyramid::Seen& seen) {
        now = {};
        if (!plan.active() || plan.boxes.size() > hidden::MOST || plan.words() > WORDS || !plan.list.empty() || !plan.commands.empty())
            throw std::invalid_argument("Invalid occlusion recording");
        auto& eye = eyes.at(view);
        const hidden::Storage need(plan.boxes.size(), plan.words());
        if (!eye.groups || eye.boxes.bytes() < need.boxes || eye.guess.bytes() < need.bits || eye.commands.bytes() < need.commands ||
            eye.list.bytes() < need.objects || bits.bytes() < need.bits || starts.bytes() < need.prefixes ||
            objects.bytes() < need.objects || args.bytes() < need.arguments)
            throw std::invalid_argument("Missing or short occlusion storage");
        plan.expect(eye.shown, guess);
        gpu.write(eye.boxes.buffer(), 0, std::as_bytes(std::span(plan.boxes)));
        gpu.write(eye.guess.buffer(), 0, std::as_bytes(std::span(guess)));
        if (!eye.block)
            eye.block = gpu.block({sizeof(hidden::Constants), "Hidden objects"});
        now = {&plan, view, unsigned(plan.boxes.size()), plan.words()};
        constants = {vp, {glm::vec2(pixels), reversed ? 1.f : 0.f, 0}, {now.tested, now.words, 0, 0}, seen.mips};
    }
    // What the draws of a view take: Plan::list, the numbers of the copies that the graphics card counts, and its commands.
    struct Drawn {
        typename Gpu::Source list;
        const typename Gpu::Buffer &objects, &arguments;
    };
    [[nodiscard]] Drawn drawn(const Gpu& gpu, unsigned view) const {
        return {gpu.source(eyes.at(view).list.buffer()), objects.buffer(), args.buffer()};
    }

    // Between the two rounds, with the pyramid of what the first one drew.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, const typename Gpu::Buffer& farthest) {
        if (!now.plan || std::exchange(now.recorded, true))
            throw std::logic_error("Stale or unordered occlusion recording");
        using enum rhi::State;
        auto& eye = eyes[now.view];
        const auto change = [](const rhi::Asked<Gpu>& of, rhi::State from, rhi::State to) {
            return rhi::Change<Gpu>{.buffer = &of.buffer(), .from = from, .to = to};
        };
        const auto block = gpu.write(*eye.block, std::as_bytes(std::span(&constants, 1)), false);
        const auto known = gpu.source(bits.buffer()), before = gpu.source(starts.buffer());
        recorder.begin("Look for hidden objects");
        recorder.copy(gpu.source(eye.guess.buffer()), bits.buffer(), 4 * guess.size());
        recorder.order(std::array{change(bits, read, write)});
        const std::array tested{block, gpu.source(eye.boxes.buffer()), gpu.source(farthest), known};
        recorder.dispatch(testing, tests.tables, tests.bind(gpu, now.view, 0, testing, {}, tested), rhi::Groups{(now.tested + 63) / 64});
        recorder.order(std::array{change(bits, write, read), change(starts, none, write)});
        const std::array counted{block, before, known};
        recorder.dispatch(starting, sums.tables, sums.bind(gpu, now.view, 0, starting, {}, counted), rhi::Groups{(now.words + 63) / 64});
        recorder.order(std::array{change(starts, write, read), change(objects, none, write), change(args, none, write)});
        const std::array drawn{block, before, gpu.source(eye.commands.buffer()), gpu.source(objects.buffer()), gpu.source(args.buffer())};
        recorder.dispatch(drawing, writes.tables, writes.bind(gpu, now.view, 0, drawing, {}, drawn), gpu.source(eye.groups.buffer()), 0);
        // When a page is behind and all of these are on their way, the frame goes without.
        if (auto& back = eye.results[eye.turn]; gpu.free(back.counts.buffer())) {
            const auto size = 4ull * (now.words + hidden::COUNTS);
            recorder.copy(gpu.part(known, 4ull * hidden::SHOWS * now.words, size), back.counts.buffer(), size);
            back.words = now.words;
            eye.turn = (eye.turn + 1) % unsigned(eye.results.size());
        }
        // Last. With a copy between these and the draws, a GeForce RTX 4090 (driver 616.92) drew the lists of the frame before
        // on Direct3D 12. kit-check --culling shows it at a cut.
        recorder.order(std::array{change(objects, write, read), change(args, write, arguments)});
        recorder.end();
    }
    // After the last draw of the frame, before it is sent. The graphics card reads the commands of the plan only then.
    void close(Gpu& gpu, const hidden::Plan& plan) {
        const auto was = std::exchange(now, {});
        if (!was.recorded)
            throw std::logic_error("Stale or unordered occlusion recording");
        if (&plan != was.plan || plan.boxes.size() != was.tested || plan.words() != was.words || plan.commands.size() > plan.calls() ||
            plan.list.size() > plan.places())
            throw std::logic_error("Invalid occlusion argument prefix");
        auto& eye = eyes[was.view];
        const std::array groups{unsigned(plan.commands.size()), 1u, 1u};
        static_assert(sizeof(groups) == hidden::Storage::dispatch);
        gpu.write(eye.groups.buffer(), 0, std::as_bytes(std::span(groups)));
        gpu.write(eye.commands.buffer(), 0, std::as_bytes(std::span(plan.commands)));
        gpu.write(eye.list.buffer(), 0, std::as_bytes(std::span(plan.list)));
    }
    // Let go of the pyramid that a view bound. Submitted work must not read it.
    void release(unsigned view) { tests.release(view); }

  private:
    static constexpr const char* LABEL = "Occlusion culling";
    static constexpr unsigned WORDS = hidden::MOST / 32 + 1, MOST = WORDS + hidden::COUNTS;
    struct Back { // The bits of what showed, then the counts. A frame fills as much as it has objects.
        rhi::Asked<Gpu> counts{rhi::BufferDesc{.returned = true}};
        unsigned words = 0; // Of the frame that comes back, or none.
    };
    struct Eye {
        rhi::Asked<Gpu> boxes{rhi::BufferDesc{.written = true}}, guess{rhi::BufferDesc{.written = true}}, commands{rhi::BufferDesc{.written = true}};
        rhi::Asked<Gpu> list{rhi::BufferDesc{.numbers = true, .written = true}}, groups{rhi::BufferDesc{.indirect = true, .written = true}};
        std::optional<typename Gpu::Block> block;
        std::array<Back, 6> results; // A browser may read some frames later than the graphics card is done.
        unsigned turn = 0;           // The one that this view used longest ago.
        std::vector<unsigned> shown; // A bit for each object that showed in the last frame that came back.
        Counts last{};
        [[nodiscard]] auto lists() { return std::array{&boxes, &guess, &commands, &list, &groups}; }
    };
    struct Now {
        const hidden::Plan* plan = nullptr; // Between begin() and close().
        unsigned view = 0, tested = 0, words = 0;
        bool recorded = false;
    };
    typename Gpu::Kernel testing, starting, drawing;
    rhi::LiveTables<Gpu> tests, sums, writes;
    rhi::Asked<Gpu> bits, starts, objects{rhi::BufferDesc{.numbers = true}}, args{rhi::BufferDesc{.indirect = true}};
    std::vector<Eye> eyes;
    std::vector<unsigned> guess; // Plan::expect.
    std::array<unsigned, MOST> found;
    hidden::Constants constants;
    Now now;
    bool unread = false;
};

// A view that hides what stands behind something, by the depth of its last frame.
struct LookView {
    unsigned view;
    glm::uvec2 pixels;
    bool reversed, cut;
    bool picking; // It draws from clusters, which look at that depth too.
    const glm::mat4& vp;
    hidden::Plan& plan;
};
struct Look {
    pyramid::Seen seen;
    bool culling = false; // It tests objects.
    bool looks = false;   // It has a depth pyramid of its size. Without one nothing is hidden.
};

// Once for each frame of a view, before it records and before ClusterPass::begin(). `depth` asks for the memory of the pyramid.
// `tests` hears whether that came, asks for the memory of the object test, and after a no has told the plan that every object draws.
template<rhi::EffectDevice Gpu, class Depth, class Tests>
[[nodiscard]] Look look(Gpu& gpu, DepthPyramid<Gpu>& farthest, HiddenObjects<Gpu>& hiding, const LookView& at, Depth&& depth, Tests&& tests) {
    if (hiding.ready())
        hiding.collect(gpu, at.view);
    Look now{.culling = at.plan.active()};
    now.looks = (at.picking || now.culling) && depth() == rhi::Fit::yes;
    now.culling = now.culling && tests(now.looks);
    if (at.picking || now.culling)
        now.seen = farthest.begin(gpu, at.view, at.pixels, at.reversed, at.vp, at.cut, now.looks);
    if (now.culling)
        hiding.begin(gpu, at.view, at.plan, at.vp, at.pixels, at.reversed, now.seen);
    return now;
}
// The same on an API that knows at once whether it has the memory. After a no the view rests before it asks again.
template<rhi::EffectDevice Gpu, class Depth>
[[nodiscard]] Look lookAtOnce(Gpu& gpu, DepthPyramid<Gpu>& farthest, HiddenObjects<Gpu>& hiding, ViewWaits& waits, const LookView& at, Depth&& depth) {
    return look(gpu, farthest, hiding, at, depth, [&](bool looks) {
        const bool fits = looks && hiding.reserve(gpu, at.view, at.plan.boxes.size(), at.plan.words()) == rhi::Fit::yes;
        if (!fits)
            waits.of(at.view).refuse(at.plan);
        return fits;
    });
}

} // namespace engine::gpu::passes::visibility
