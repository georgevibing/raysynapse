// SPDX-License-Identifier: MIT
#pragma once

#include "../clusters.hpp"
#include "../hidden.hpp"
#include "../rhi/storage.hpp"
#include "../visibility.hpp"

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
    template<class Refused, class Allocate>
    [[nodiscard]] bool reserve(hidden::Plan& plan, Allocate&& allocate) {
        const bool fits = reserve<Refused>(std::forward<Allocate>(allocate));
        if (!fits)
            plan.refuse(noMemory);
        return fits;
    }
};

// Generated command count is known only after the material runs are recorded.
// The same buffers and disjoint upload slices must survive through close().
struct Binding {
    std::uint64_t object{}, bytes{}, offset{};
    bool operator==(const Binding&) const = default;
};
struct Bindings {
    Binding bits, prefixes, objects, arguments, frame, boxes, dispatch, commands, listed;
    Binding prediction{}; // Optional upload slice when the host cannot write bits directly.
    bool operator==(const Bindings&) const = default;
};

struct Writer {
    rhi::Session session;
    rhi::Buffer arguments{};
    std::uint64_t object{}, version{};
};

class Occlusion {
  public:
    using Storage = Bindings;
    Occlusion() = default;
    Occlusion(const Occlusion&) = delete;
    Occlusion& operator=(const Occlusion&) = delete;

    // Plan::expect fills prediction bits. The plan and the native resources
    // are borrowed until close. Queue lifetime remains with the flight owner.
    [[nodiscard]] hidden::Constants prepare(Writer& backing, Bindings buffers, hidden::Plan& plan,
                                            std::span<const unsigned> shown, std::vector<unsigned>& guess,
                                            const glm::mat4& vp, glm::vec4 screen,
                                            const std::array<glm::uvec4, pyramid::MIPS>& mips) {
        if (phase != Phase::empty || !plan.active() || plan.boxes.size() > hidden::MOST ||
            plan.words() > hidden::MOST / 32 + 1 || !plan.list.empty() || !plan.commands.empty())
            throw std::invalid_argument("Invalid occlusion recording");
        tested = unsigned(plan.boxes.size());
        words = plan.words();
        static_assert(hidden::Storage::stride == sizeof(gpu::visibility::Indexed));
        const hidden::Storage need(tested, words);
        struct Slice {
            Binding at;
            std::uint64_t bytes;
        };
        const Slice used[] = {
            {buffers.bits, need.bits}, {buffers.prefixes, need.prefixes}, {buffers.objects, need.objects},
            {buffers.arguments, need.arguments}, {buffers.frame, sizeof(hidden::Constants)}, {buffers.boxes, need.boxes},
            {buffers.dispatch, need.dispatch}, {buffers.commands, need.commands}, {buffers.listed, need.objects},
            {buffers.prediction, buffers.prediction == Binding{} ? 0 : need.bits}};
        for (unsigned i = 0; i < std::size(used); ++i) {
            const auto& [at, bytes] = used[i];
            if (!bytes)
                continue;
            if (!at.object || at.offset % 4 || !rhi::ByteRange{at.offset, bytes}.fits(at.bytes))
                throw std::invalid_argument("Missing or short occlusion storage");
            for (unsigned j = 0; j < i; ++j) {
                const auto& [other, size] = used[j];
                if (at.object == other.object &&
                    (at.bytes != other.bytes || (at.offset < other.offset + size && other.offset < at.offset + bytes)))
                    throw std::invalid_argument("Aliased occlusion storage");
            }
        }
        if (!backing.session.accepts(backing.session.domain()))
            throw std::logic_error("Inactive occlusion device");
        if (backing.version == UINT64_MAX)
            throw std::overflow_error("Occlusion versions exhausted");
        plan.expect(shown, guess);
        if (backing.object != buffers.arguments.object) {
            const auto domain = backing.session.domain();
            backing.arguments = {{domain, 1, backing.session.issue(domain)}};
            backing.object = buffers.arguments.object;
        }
        owner = &backing;
        arguments = backing.arguments;
        version = ++backing.version;
        input = &plan;
        bound = buffers;
        phase = Phase::prepared;
        return {vp, screen, {tested, words, 0, 0}, mips};
    }

    template<class Test, class Starts, class Build>
    void record(Bindings buffers, Test test, Starts starts, Build build) {
        check(buffers, Phase::prepared);
        phase = Phase::encoding;
        test((tested + 63) / 64);
        starts((words + 63) / 64);
        build();
        phase = Phase::written;
    }

    [[nodiscard]] std::array<unsigned, 3> close(Bindings buffers, const hidden::Plan& plan) {
        check(buffers, Phase::written);
        if (&plan != input || plan.boxes.size() != tested || plan.words() != words ||
            plan.commands.size() > plan.calls() || plan.list.size() > plan.places())
            throw std::logic_error("Invalid occlusion argument prefix");
        phase = Phase::closed;
        return {unsigned(plan.commands.size()), 1, 1};
    }

  private:
    enum class Phase { empty, prepared, encoding, written, closed };
    void check(Bindings buffers, Phase required) const {
        if (phase != required || !owner->session.accepts(arguments.id.domain) ||
            owner->version != version || owner->arguments != arguments || bound != buffers)
            throw std::logic_error("Stale or unordered occlusion recording");
    }
    Writer* owner{};
    const hidden::Plan* input{};
    rhi::Buffer arguments{};
    Bindings bound{};
    std::uint64_t version{};
    unsigned tested{}, words{};
    Phase phase{};
};

} // namespace engine::gpu::passes::visibility
