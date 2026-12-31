// SPDX-License-Identifier: MIT
#pragma once

#include "../../render/skinning.hpp"
#include "../rhi/effects.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace engine::gpu::passes::deform {

inline constexpr std::array<rhi::Slot, 5> skinSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::storageRead},             // Rest vertices.
    {.number = 2, .access = rhi::BindingAccess::storageRead, .place = 1}, // Weights.
    {.number = 3, .access = rhi::BindingAccess::storageRead, .place = 2}, // Joints.
    {.number = 4, .access = rhi::BindingAccess::storageReadWrite},
}};

// The constants of one dispatch.
struct SkinCall {
    render::SkinProfile profile;
    std::uint32_t rest, weights; // The rows of its first vertex.
    std::uint32_t shift;         // From the joints that the weights name to those of the actor.
    std::uint32_t groups;        // The program does not read it.
};
static_assert(sizeof(SkinCall) == 32);

struct SkinOptions {
    bool direct = false;   // Poses go straight into the vertices of the scene.
    bool retained = false; // Every vertex takes its last position from the last result, not from the old joints.
    bool alone = false;    // The plain programs can do that too, and there are no others.
    bool expanded = false; // Repeated actors get rows of their own: fewer dispatches for more memory.
    std::uint64_t binding = UINT64_MAX; // What a program can see of a buffer, in bytes.
    std::uint64_t groups = UINT16_MAX;  // Of one dispatch.
};

// Poses the deformation tail of a scene, for Quality::skinning. A large fixed cast goes to the graphics card when this is
// created, and any other with its first pose. Later frames send the joints and what changed. A tail that outgrows its buffers
// gets some twice as long, and the content moves along. Program: shaders/skin.slang.
template<rhi::EffectDevice Gpu>
class Skins {
  public:
    // More vertices than this load before the first frame.
    static constexpr std::size_t MANY = (32u << 20) / (sizeof(render::Vertex) + sizeof(render::SkinInfluence));

    void create(Gpu& gpu, const render::Skinning& skinning, const render::Scene& scene, unsigned views, const SkinOptions& how) {
        skinning.associate(scene);
        if (setup || (!skinning.editable() && (skinning.rest().empty() || !skinning.joints())))
            throw std::invalid_argument("Invalid skinning allocation");
        options = how;
        fits(skinning);
        const auto stride = skinning.weightStride();
        const std::string name = stride == sizeof(render::detail::SkinFour)    ? "skin-four"
                                 : stride == sizeof(render::detail::SkinPairs) ? "skin-pairs"
                                                                               : "skin";
        const auto program = [&](const std::string& file) {
            return gpu.kernel({.file = file.c_str(), .entry = "skinVertices", .label = LABEL, .slots = skinSlots});
        };
        // The second program rounds a pose differently, so bodies that keep their shape stay with the first.
        posed = program(options.alone ? name : name + "-posed");
        if (!options.alone && !options.retained)
            plain = program(name);
        if (!skinning.editable() && skinning.vertices() > MANY) {
            const auto count = skinning.vertices();
            auto next = store(gpu, skinning, count);
            const std::array all{render::SkinRun{0, std::uint32_t(count)}};
            send(gpu, skinning, next, all, true, [&](typename Gpu::Buffer& to, std::span<const Piece> pieces, const char* label) { gpu.load(to, pieces, label); });
            held = std::move(next), capacity = count;
            submitted = Version{skinning.layout(), count};
        }
        eyes.resize(views);
        setup = &skinning;
    }
    [[nodiscard]] bool active() const { return setup; }
    [[nodiscard]] bool direct() const { return setup && options.direct; }

    // Before an edit of the scene, which fails here if the device cannot pose the tail any more. Then edited() after it.
    void follows(const render::Scene& scene) const {
        if (!setup)
            return;
        setup->associate(scene);
        fits(*setup);
    }
    void edited() {
        history.invalidate();
        forget(); // The vertices may be in another buffer.
    }
    // What rest vertices, weights and results take once the next frame has made room for them.
    [[nodiscard]] std::uint64_t reserved() const {
        if (!setup)
            return 0;
        const auto count = room(setup->vertices());
        return (restRows(*setup, count) + (options.direct ? 0 : count)) * VERTEX + weightRows(*setup, count) * setup->weightStride();
    }

    // Checks a frame before anything records, and forgets the pose of one that was given up. Nothing to pose while the setup
    // holds no vertices.
    [[nodiscard]] render::SkinProfile profile(bool packedMotion, unsigned firstPackedDraw) {
        now = {};
        return setup && setup->vertices() ? setup->profile(packedMotion, firstPackedDraw) : render::SkinProfile{};
    }
    struct Work {
        render::SkinProfile job;
        const render::SkinNeed& need; // What the frame reads of the tail. The other vertices keep an old pose.
        bool reset, target;           // See View.
        std::uint64_t room;           // Bytes from the tail to the end of the vertex buffer.
    };
    struct Directly { // GCC takes no lambda with an `auto` parameter as the default below.
        void operator()(auto&& work) const { work(); }
    };
    // For the view that owns the pose, before record(). `tail` is the vertex buffer from the tail on. False when the last pose
    // still stands. An adapter can watch `make`, which runs what makes longer buffers and binds them.
    template<class Make = Directly>
    [[nodiscard]] bool prepare(Gpu& gpu, unsigned view, const Work& work, const typename Gpu::Lent& tail, Make make = {}) {
        now = {}, pending.reset();
        leave(gpu); // The frame that would have copied it was given up.
        if (!setup || work.job.count * VERTEX > work.room)
            throw std::invalid_argument("Invalid skinning frame");
        const auto count = setup->vertices();
        const bool last = holds && count <= capacity;
        plan = history.plan(*setup, work.job, work.reset && !(options.retained && work.target), options.retained && last, &work.need, last);
        if (!plan.dispatch)
            return false;
        split(work.job);
        find();
        auto& eye = eyes.at(view);
        const auto rows = 2 * plan.current.size_bytes();
        const auto ready = [&] {
            write(gpu, eye);
            bind(gpu, eye, tail);
        };
        if (count <= capacity && rows <= eye.rows && calls.size() <= eye.calls)
            ready();
        else
            make([&] {
                grow(gpu, eye, count, rows);
                ready();
            });
        pending = Version{setup->layout(), count};
        now.view = view, now.ready = true;
        return true;
    }
    // Whether a frame has a pose to record or to submit.
    [[nodiscard]] bool posing() const { return now.ready; }

    // Orders neither the draws nor the copies around the pose in `tail`. That is for its owner.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, const typename Gpu::Lent& tail) {
        if (!now.ready || std::exchange(now.recorded, true))
            throw std::logic_error("Stale or unordered skinning recording");
        load(gpu, recorder);
        leave(gpu);
        if (!options.direct && !holds)
            recorder.zero(held.result);
        using enum rhi::State;
        const auto change = [&](rhi::State from, rhi::State to) { return rhi::Change<Gpu>{.buffer = &held.result, .from = from, .to = to}; };
        const typename Gpu::Lent* const loan[] = {&tail};
        recorder.begin(LABEL);
        if (options.direct)
            recorder.borrow(loan);
        else // Some vertices keep an old pose, and others read it.
            recorder.order(std::array{change(read, read), change(read, write)});
        const auto& eye = eyes[now.view];
        for (std::size_t i = 0; i < calls.size(); ++i)
            recorder.dispatch(plain && !(calls[i].profile.motion & 2) ? *plain : posed, eye.tables[i / TABLES].tables, bound[i], rhi::Groups{calls[i].groups});
        if (!options.direct) {
            regions.clear();
            for (const auto& run : plan.runs)
                regions.push_back({run.first * VERTEX, run.first * VERTEX, run.count * VERTEX});
            recorder.order(std::array{change(write, read)});
            recorder.borrow(loan);
            recorder.copy(gpu.source(held.result), tail, regions);
        }
        recorder.give(loan);
        recorder.end();
    }
    // After the frame of the view that owns the pose was sent, also without a new one.
    void committed() {
        history.committed();
        if (now.recorded)
            submitted = std::exchange(pending, std::nullopt), holds = true;
        now = {};
    }

  private:
    using Piece = rhi::Piece<Gpu>;
    static constexpr const char *LABEL = "Skinning", *REST = "Skin rest vertices", *WEIGHTS = "Skin influences";
    static constexpr std::uint64_t VERTEX = sizeof(render::Vertex);
    static constexpr std::size_t STEP = 256;  // Between the constants of two dispatches.
    static constexpr unsigned TABLES = 64;    // That are made together.
    struct Store {
        typename Gpu::Buffer rest, weights, result; // The last one is empty with `direct`.
    };
    // Each view has its own frames in flight.
    struct Eye {
        typename Gpu::Buffer joints;
        std::uint64_t rows = 0; // Its bytes.
        std::optional<typename Gpu::Block> constants;
        std::size_t calls = 0; // The dispatches that these are enough for.
        std::vector<rhi::LiveTables<Gpu>> tables;
    };
    struct Version {
        std::uint64_t layout;
        std::size_t count;
    };
    struct Now {
        unsigned view = 0;
        std::size_t kept = 0; // Rows that move into a longer buffer.
        bool weights = false; // Change as well.
        bool ready = false, recorded = false;
    };

    void fits(const render::Skinning& of) const {
        if (of.vertices() * VERTEX > options.binding || 2 * of.joints() * render::Skinning::JOINT_FLOATS * sizeof(float) > options.binding ||
            of.vertices() > options.groups * 128)
            throw std::length_error("GPU skinning has outgrown what this device binds: " + std::to_string(of.vertices()) + " vertices and " +
                                    std::to_string(of.joints()) + " joints");
    }
    [[nodiscard]] std::size_t room(std::size_t count) const {
        return render::detail::skinCapacity(count, capacity, setup->editable(), 1024,
                                            std::size_t(std::min<std::uint64_t>(options.binding / VERTEX, render::Skinning::MAX_VERTICES)));
    }
    // Repeated actors of a fixed cast can read the rows of the first one.
    [[nodiscard]] std::uint64_t restRows(const render::Skinning& of, std::size_t count) const {
        return of.editable() || options.expanded ? count : of.restRows();
    }
    [[nodiscard]] std::uint64_t weightRows(const render::Skinning& of, std::size_t count) const {
        return of.editable() || options.expanded ? count : of.weightRows();
    }
    [[nodiscard]] Store store(Gpu& gpu, const render::Skinning& of, std::size_t count) const {
        Store next;
        next.rest = gpu.buffer({restRows(of, count) * VERTEX, REST});
        next.weights = gpu.buffer({weightRows(of, count) * of.weightStride(), WEIGHTS});
        if (!options.direct)
            next.result = gpu.buffer({.bytes = count * VERTEX, .label = "Skin result", .zeroed = true});
        return next;
    }

    // One dispatch for each run, or for each actor in it that reads the rows of another one.
    void split(const render::SkinProfile& job) {
        calls.clear();
        const bool shared = !options.expanded && setup->sharedWeights(), sharedRest = !options.expanded && setup->restRows() < job.count;
        for (std::size_t i = 0; i < plan.runs.size(); ++i) {
            const auto part = [&](render::SkinRun run, std::uint32_t row, std::uint32_t shift) {
                const auto motion = job.motion | (i < plan.kept ? 2u : 0u);
                calls.push_back({{run.count, job.joints, motion, run.first}, sharedRest ? row : run.first, row, shift, (run.count + 127) / 128});
            };
            if (shared)
                render::detail::visitSkinBlocks(*setup, plan.runs[i], part);
            else
                part(plan.runs[i], plan.runs[i].first, 0);
        }
    }
    // The vertices whose rows changed after those that the buffers hold. A frame that was abandoned changed none of them.
    void find() {
        const auto count = std::uint32_t(setup->vertices());
        changed.clear();
        whole = false;
        now.weights = setup->editable() || !submitted;
        if (submitted && submitted->layout == setup->layout() && submitted->count == count)
            return;
        const auto add = [&](std::uint32_t first, std::uint32_t n) {
            if (first < count)
                changed.push_back({first, std::min(n, count - first)});
        };
        whole = !submitted || !setup->changes(submitted->layout, add);
        if (whole)
            changed.assign(1, {0, count});
        else if (submitted->count < count) // No actor may own these yet.
            add(std::uint32_t(submitted->count), count);
        render::SkinNeed::join(changed); // Later edits go over earlier ones.
    }
    void grow(Gpu& gpu, Eye& eye, std::size_t count, std::uint64_t rows) {
        if (count > capacity) {
            const auto more = room(count);
            auto next = store(gpu, *setup, more);
            now.kept = whole || !submitted ? 0 : std::min(submitted->count, count);
            forget(); // No table may keep the memory of the old ones.
            if (std::exchange(capacity, more))
                leaving = std::move(held);
            held = std::move(next), holds = false;
            submitted.reset(); // If this frame is abandoned, all rows go there once more.
        }
        if (rows > eye.rows) {
            const auto more = render::detail::skinCapacity(std::size_t(rows), std::size_t(eye.rows), setup->editable(), 0,
                                                           std::size_t(std::min<std::uint64_t>(options.binding, SIZE_MAX)));
            auto next = gpu.buffer({.bytes = more, .label = "Skin palette", .written = true});
            if (std::exchange(eye.rows, more))
                gpu.retire(std::move(eye.joints)), forget(eye);
            eye.joints = std::move(next);
        }
        if (calls.size() > eye.calls) {
            // As many as the first tables take. A body has another number of runs in most frames in which its detail changes.
            const auto more = std::bit_ceil(std::max<std::size_t>(calls.size(), TABLES));
            while (eye.tables.size() * TABLES < more) {
                rhi::LiveTables<Gpu> next;
                next.create(gpu, 1, TABLES, skinSlots, 0);
                eye.tables.push_back(std::move(next));
            }
            auto next = gpu.block({more * STEP, LABEL});
            if (eye.constants)
                gpu.retire(std::move(*eye.constants)), forget(eye);
            eye.constants = std::move(next), eye.calls = more;
        }
    }
    void leave(Gpu& gpu) {
        if (!leaving)
            return;
        gpu.retire(std::move(leaving->rest));
        gpu.retire(std::move(leaving->weights));
        if (!options.direct)
            gpu.retire(std::move(leaving->result));
        leaving.reset();
    }
    void write(Gpu& gpu, Eye& eye) {
        gpu.write(eye.joints, 0, std::as_bytes(plan.current));
        if (!plan.prior.empty()) // Otherwise the program does not read them.
            gpu.write(eye.joints, plan.current.size_bytes(), std::as_bytes(plan.prior));
        constants.resize(calls.size() * STEP);
        for (std::size_t i = 0; i < calls.size(); ++i)
            std::memcpy(&constants[i * STEP], &calls[i], sizeof(SkinCall));
    }
    void bind(Gpu& gpu, Eye& eye, const typename Gpu::Lent& tail) {
        const auto count = setup->vertices();
        const auto block = gpu.write(*eye.constants, constants, false);
        std::array sources{block, gpu.part(gpu.source(held.rest), 0, restRows(*setup, count) * VERTEX),
                           gpu.part(gpu.source(held.weights), 0, weightRows(*setup, count) * setup->weightStride()), gpu.source(eye.joints),
                           options.direct ? tail.source : gpu.source(held.result)};
        bound.clear();
        for (std::size_t i = 0; i < calls.size(); ++i) {
            sources[0] = gpu.part(block, i * STEP, sizeof(SkinCall));
            bound.push_back(eye.tables[i / TABLES].bind(gpu, 0, unsigned(i % TABLES), posed, {}, sources));
        }
    }
    // The tables bind their buffers again. Until then they hold on to nothing.
    void forget() { std::ranges::for_each(eyes, [](Eye& eye) { forget(eye); }); }
    static void forget(Eye& eye) {
        for (auto& tables : eye.tables)
            tables.unbind();
    }

    void load(Gpu& gpu, typename Gpu::Recorder& recorder) {
        if (!changed.empty() || now.kept)
            send(gpu, *setup, held, changed, now.weights, [&](typename Gpu::Buffer& to, std::span<const Piece> pieces, const char*) { recorder.load(gpu, to, pieces); });
    }
    // Gives `put` what goes into each of the two buffers: the rows that move along, then those of the runs.
    void send(Gpu& gpu, const render::Skinning& of, Store& to, std::span<const render::SkinRun> runs, bool influences, auto&& put) {
        const auto stream = [&](typename Gpu::Buffer Store::* one, const char* label, std::uint64_t stride, std::uint64_t rows, std::span<const std::byte> bytes,
                                const auto& write) {
            // Only a fixed cast shares rows, and then all of them go there at once.
            const render::SkinRun all{0, std::uint32_t(rows)};
            pieces.clear();
            std::optional<typename Gpu::Source> before;
            if (now.kept)
                pieces.push_back({.from = &before.emplace(gpu.source((*leaving).*one)), .size = now.kept * stride});
            for (const auto& run : rows < of.vertices() ? std::span(&all, 1) : runs) {
                const auto at = run.first * stride, size = run.count * stride;
                pieces.push_back(bytes.empty() ? Piece{.at = at, .size = size, .pack = rhi::Pack::rows(stride, write)}
                                               : Piece{.at = at, .bytes = bytes.subspan(std::size_t(at), std::size_t(size))});
            }
            put(to.*one, std::span<const Piece>(pieces), label);
        };
        const auto count = of.vertices();
        const auto rows = restRows(of, count);
        stream(&Store::rest, REST, VERTEX, rows, rows == count ? std::as_bytes(of.rest()) : std::span<const std::byte>(),
               [&](std::uint64_t at, std::span<std::byte> room) { render::detail::writeStoredSkinRest(room.data(), of, std::size_t(at / VERTEX), std::size_t(room.size() / VERTEX)); });
        if (!influences)
            return;
        const auto stride = of.weightStride();
        const bool flat = stride == sizeof(render::SkinInfluence) && !of.sharedWeights();
        stream(&Store::weights, WEIGHTS, stride, weightRows(of, count), flat ? std::as_bytes(of.influences()) : std::span<const std::byte>(),
               [&](std::uint64_t at, std::span<std::byte> room) {
                   const auto pack = options.expanded ? render::detail::writeSkinWeights : render::detail::writeStoredSkinWeights;
                   pack(room.data(), of, std::size_t(at / stride), room.size() / stride);
               });
    }

    const render::Skinning* setup = nullptr;
    SkinOptions options;
    render::SkinHistory history;
    render::SkinHistory::Plan plan; // Up to the next one.
    typename Gpu::Kernel posed;     // It can read the last position from the last result.
    std::optional<typename Gpu::Kernel> plain;
    Store held;
    std::optional<Store> leaving; // Up to the copy into longer ones.
    std::size_t capacity = 0; // Vertices that the buffers have room for.
    bool holds = false;       // The result is that of the last frame with a new pose.
    std::optional<Version> submitted, pending; // What the buffers have, and with this frame.
    std::vector<Eye> eyes;
    Now now;
    bool whole = false; // Nobody knows what changed.
    std::vector<render::SkinRun> changed;
    std::vector<Piece> pieces;
    std::vector<SkinCall> calls;
    std::vector<unsigned> bound; // Their tables.
    std::vector<std::byte> constants;
    std::vector<rhi::CopyRegion> regions;
};

} // namespace engine::gpu::passes::deform
