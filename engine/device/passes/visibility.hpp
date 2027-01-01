// SPDX-License-Identifier: MIT
#pragma once

#include "../clusters.hpp"
#include "../hidden.hpp"
#include "../rhi/storage.hpp"
#include "../visibility.hpp"
#include "output.hpp"

namespace engine::gpu::passes::visibility {

// Each level reads the preceding level and writes a disjoint range. Native
// scopes publish those writes before the next dispatch, including the last.
struct Depth {
    struct Level {
        unsigned index, x, y;
        rhi::ByteRange output;
    };
    bool four;
    explicit Depth(unsigned samples) : four(samples == 4) {
        if (samples != 1 && samples != 4)
            throw std::invalid_argument("Unsupported depth pyramid sample count");
    }

    template<class First, class Reduce>
    void record(const pyramid::Pyramid& shape, std::uint64_t capacity, First first, Reduce reduce) const {
        if (!shape.levels || shape.levels > pyramid::MIPS)
            throw std::invalid_argument("Invalid depth pyramid level count");
        constexpr auto largest = 1u << (pyramid::MIPS - 1);
        std::uint64_t end = 0;
        for (unsigned i = 0; i < shape.levels; ++i) {
            const auto m = shape.mips[i];
            const auto p = i ? shape.mips[i - 1] : m;
            if (!m.y || !m.z || m.y > largest || m.z > largest || m.x != end ||
                (i && ((p.y == 1 && p.z == 1) || m.y != (p.y + 1) / 2 || m.z != (p.z + 1) / 2)))
                throw std::invalid_argument("Invalid depth pyramid layout");
            end += m.y * m.z;
        }
        const auto top = shape.mips[shape.levels - 1];
        if (top.y != 1 || top.z != 1 || end != shape.texels || end * 4 > capacity)
            throw std::invalid_argument("Incomplete depth pyramid storage");
        for (unsigned i = 0; i < shape.levels; ++i) {
            const auto m = shape.mips[i];
            const Level level{i, (m.y + 7) / 8, (m.z + 7) / 8, {4ull * m.x, 4ull * m.y * m.z}};
            if (i)
                reduce(level);
            else
                first(level, four);
        }
    }
};

// The camera and both shadow lists for each changed page use the same
// selection matrix. A frame without page changes has no shadow table.
template<class Changes, class Side>
void views(std::array<gpu::clusters::View, gpu::clusters::VIEWS>& rows, const glm::mat4& camera,
           glm::uvec2 pixels, const Changes& changes, Side side) {
    using gpu::clusters::Lists;
    rows[Lists::CAMERA] = {camera, glm::vec2(pixels)};
    for (std::size_t i = 0; i < changes.size(); ++i)
        for (const bool movers : {false, true})
            if (const auto view = Lists::page(i, movers); view < rows.size())
                rows[view] = {changes[i].matrix, glm::vec2(float(side()))};
}

// What finds the hidden parts of a view: the kernels that ask the depth of this frame, of which clusters and objects
// share one pyramid. Some implementations can reuse the depth attachment only when a later pass can load it.
struct Recovery {
    bool clusters, objects, reload = true;
    [[nodiscard]] bool active() const { return clusters || objects; }
};

// What the next draws take: the clusters of which list, and the objects of which round. It borrows both for the recording
// of one view and starts with every object and no clusters, for draws that have no lists of their own.
class Rounds {
    using Round = gpu::clusters::Current::Rounds;
    using Lists = gpu::clusters::Lists;
    gpu::clusters::Current& standing;
    const Lists* const picked;
    hidden::Plan& tested;
    const std::size_t draws;
    const Recovery recovery;

  public:
    // `picked` is null for a view without clusters.
    Rounds(gpu::clusters::Current& now, const Lists* lists, hidden::Plan& plan, std::size_t count, const Recovery& work)
        : standing(now), picked(lists), tested(plan), draws(count), recovery(work) { leave(); }
    Rounds(const Rounds&) = delete;
    Rounds& operator=(const Rounds&) = delete;

    void leave() {
        standing.leave();
        untested();
    }
    // Every object, also where the view tests them. Its clusters stay.
    void untested() { tested.enter(hidden::NONE); }
    // One side of a shadow page. Nothing hides a caster.
    void page(std::size_t change, bool movers) {
        if (picked)
            standing.enter(*picked, Lists::page(change, movers), draws, Round::first);
        untested();
    }
    // Clusters may stand behind something. A view without such ones has one round of them.
    void camera(Round round = Round::both) {
        if (picked)
            standing.enter(*picked, Lists::CAMERA, draws,
                           recovery.clusters ? round : round == Round::second ? Round::none : Round::first);
        tested.enter(round == Round::first ? hidden::FIRST : round == Round::second ? hidden::SECOND : hidden::BOTH);
    }

    // Whether a pass can go on with the depth of the first round.
    [[nodiscard]] bool reloads() const { return recovery.reload; }

    // `predict` draws the depth of what should stand in front, and `pick` and `test` find in it what does. `finish` gets
    // whether the depth of the rest still has to draw. After that the camera draws both rounds, also without a recovery.
    template<class Predict, class Pyramid, class Pick, class Test, class Finish>
    void recover(Predict predict, Pyramid pyramid, Pick pick, Test test, Finish finish) {
        if (recovery.active()) {
            camera(Round::first);
            predict();
            pyramid();
            if (recovery.clusters)
                pick();
            if (recovery.objects)
                test();
            camera(Round::second);
            finish(recovery.reload && (recovery.clusters || (recovery.objects && tested.looks())));
        }
        camera();
    }
};

// What a view found no memory for: the lists, what brings the counts back, or its depth pyramid.
enum class Short : std::uint8_t { none, lists, readback, depth };

// Memory that a view can do without: clusters, the lists of the object test, the buffers of traced shadows. After a
// refusal the views go on without it and rest before one of them asks again. A full card then costs no view a failed
// allocation or a wait for the queue.
class MemoryWait {
    unsigned left = 0;

  public:
    static constexpr unsigned pause = 300;
    static constexpr const char* noMemory = "The graphics card has too little free memory for occlusion culling";
    void refuse() noexcept { left = pause; }
    // Without the lists of the object test every object draws.
    void refuse(hidden::Plan& plan) {
        plan.refuse(noMemory);
        refuse();
    }
    // A scene edit can free memory or need less of it.
    void retry() noexcept { left = 0; }
    // Whether the next view goes without.
    [[nodiscard]] bool rests() const noexcept { return left > 1; }
    // Once for each view, before it asks. Null when it may.
    [[nodiscard]] const char* next(const char* reason = noMemory) noexcept {
        return left && --left ? reason : nullptr;
    }
    // Instead of next() for an API that answers later and remembers a no. Once for each view, with whether it knows of
    // one. True when it has to forget the refusal and ask again.
    [[nodiscard]] bool again(bool refused) noexcept {
        if (refused && left)
            return !next();
        left = refused ? pause : 0;
        return false;
    }
    // For an API that throws `Refused` for memory. Any other error leaves the frame.
    template<class Refused, class Allocate>
    [[nodiscard]] bool reserve(Allocate&& allocate) {
        try {
            allocate();
            return true;
        } catch (const Refused&) {
            refuse();
            return false;
        }
    }
};

// The same for each view, the window and then the render targets. One of them can need more than the others, so a refusal
// costs only the view that got it.
class ViewWaits {
    std::array<MemoryWait, output::viewSlots> views;

  public:
    [[nodiscard]] MemoryWait& of(unsigned view) { return views.at(view); }
    // A scene edit changes what every view needs.
    void retry() noexcept {
        for (auto& view : views)
            view.retry();
    }
    // The view went away. The next one in its place has not asked yet.
    void release(unsigned view) { of(view).retry(); }
};

// Another set of images for a view that must not lose the one it has, on an API that answers about memory later. The view
// goes on with the old set until the new one is sure to be there, and after a refusal. `Wanted` says what a set is for.
template<class Wanted>
class LateImages {
    Wanted asked{};
    MemoryWait wait;
    bool failed = false;

  public:
    enum class Answer { none, later, yes, no }; // About the set that was asked for. None without one.
    enum class Step { stay, ask, take, drop };

    // Once for each view, before it draws. `ask` makes a set for `wanted`, and `drop` gives the asked one back.
    // One request at a time. A size that changes in every frame is then a step behind, but it gets there.
    [[nodiscard]] Step next(const Wanted& held, const Wanted& wanted, Answer answer) {
        if (answer == Answer::later)
            return Step::stay;
        if (answer == Answer::yes)
            return wanted == held ? Step::drop : Step::take;
        if (answer == Answer::no) {
            failed = true;
            wait.refuse();
            return Step::drop;
        }
        if (wanted == held) {
            failed = false;
            return Step::stay;
        }
        if (failed && asked == wanted && wait.next())
            return Step::stay;
        asked = wanted;
        return Step::ask;
    }
    void retry() noexcept { wait.retry(); } // As MemoryWait.
    [[nodiscard]] bool refused() const noexcept { return failed; }
    void done() noexcept { failed = false; }
};

} // namespace engine::gpu::passes::visibility
