#pragma once

#include "scene.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iterator>
#include <limits>
#include <mutex>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace raysynapse::render {
class Skinning;
struct SkinRun;
namespace detail {
inline void writeSkinWeights(std::byte*, const Skinning&, std::size_t, std::size_t);
inline void writeStoredSkinWeights(std::byte*, const Skinning&, std::size_t, std::size_t);
inline void writeStoredSkinRest(std::byte*, const Skinning&, std::size_t, std::size_t);
template <class F> void visitSkinBlocks(const Skinning&, SkinRun, F&&);
}
// Up to eight joint influences per vertex. Zero weights need no valid joint.
// Positive weights must reference a joint of the same actor and sum to 1
// within 1e-3. They are renormalized exactly like the CPU skinning path.
struct SkinWeights {
    std::array<std::uint32_t, 8> joints{};
    std::array<float, 8> weights{};
};

// One caller-owned skinned mesh. The setup retains no span from the actor.
struct SkinActor {
    std::span<const Vertex> rest;           // bind-space vertices
    std::span<const SkinWeights> weights;   // one per rest vertex
    std::uint32_t joints = 0;               // palette matrices, one per binding
    std::uint32_t firstVertex = UINT32_MAX; // destination in Scene::vertices
    // Optional caller tag compared by adapters, e.g. the rig's address. Never
    // dereferenced. Null leaves the actor untagged.
    const void* identity = nullptr;
};

// GPU vertex influence: two uint4 joint words, then two float4 weights.
// Joints are global palette indices. Inactive slots carry weight 0.
struct SkinInfluence {
    std::uint32_t joints[8];
    float weights[8];
};
static_assert(sizeof(SkinInfluence) == 64);

namespace detail {
// A uint4 followed by a float4, matching the FOUR_WEIGHTS kernel. Only
// inactive slots may be dropped. Never sort or merge duplicate joints.
struct SkinFour {
    std::uint32_t joints[4]{};
    float weights[4]{};
};
static_assert(sizeof(SkinFour) == 32);
// Two palette indices per word, even slot in the low half. The eight weights
// retain their original slots and float precision in the PAIRED_JOINTS kernel.
struct SkinPairs {
    std::uint32_t joints[4]{};
    float weights[8]{};
};
static_assert(sizeof(SkinPairs) == 48 && offsetof(SkinPairs, weights) == 16);
} // namespace detail

// Per-dispatch constants shared by DXIL, WGSL and the CPU reference.
// The palette buffer holds `joints` current rows, then `joints` prior rows.
struct SkinProfile {
    std::uint32_t count{}, joints{};
    std::uint32_t motion{}; // 1 packs motion. A device adds 2 to read its last output.
    std::uint32_t first{};  // First vertex of this dispatch, from the start of the tail.
};
static_assert(sizeof(SkinProfile) == 16);

// Neighbouring vertices to pose, from the start of the tail.
struct SkinRun {
    std::uint32_t first{}, count{};
    bool operator==(const SkinRun&) const = default;
};

// Vertices of the tail that a frame reads: all, or sorted and disjoint runs.
struct SkinNeed {
    bool all = true;
    std::vector<SkinRun> runs;
    // Sorts the runs and merges those with at most `gap` vertices between them, because a separate run costs
    // more than a few unused vertices.
    static void join(std::vector<SkinRun>& runs, std::uint32_t gap = 0) {
        std::erase_if(runs, [](const SkinRun& run) { return !run.count; });
        std::ranges::sort(runs, {}, &SkinRun::first);
        std::size_t last = 0;
        for (std::size_t i = 1; i < runs.size(); ++i) {
            const auto end = runs[last].first + runs[last].count;
            if (runs[i].first <= end + gap)
                runs[last].count = std::max(end, runs[i].first + runs[i].count) - runs[last].first;
            else
                runs[++last] = runs[i];
        }
        if (!runs.empty())
            runs.resize(last + 1);
    }
    // Splits `runs` by `other`: appends the common part to `in` and the rest to `out`. Both inputs must be
    // sorted and merged.
    static void split(std::span<const SkinRun> runs, std::span<const SkinRun> other, std::vector<SkinRun>* in,
                      std::vector<SkinRun>* out) {
        std::size_t k = 0;
        for (const auto& run : runs) {
            auto at = run.first;
            const auto end = run.first + run.count;
            while (k < other.size() && other[k].first + other[k].count <= at)
                ++k;
            for (auto i = k; at < end; ++i) {
                const auto from = i < other.size() ? std::clamp(other[i].first, at, end) : end;
                if (out && from > at)
                    out->push_back({at, from - at});
                if (from == end)
                    break;
                at = std::min(other[i].first + other[i].count, end);
                if (in)
                    in->push_back({from, at - from});
            }
        }
    }
};

// Rest/influence payload for the deformation tail of one scene, plus mutable
// per-actor palettes. Pipelines borrow this object through Quality::skinning
// and read the palettes during each draw. Mutate palettes only between draws,
// on the render thread.
//
// Built from a list of actors the setup is fixed: the actors fill the tail and
// nothing may move. Built from a scene alone it starts empty and takes actors
// with add() and remove() while a pipeline draws, see docs/skinning.md.
class Skinning {
  public:
    static constexpr std::size_t MAX_VERTICES = 65535u * 128u; // one dispatch dimension
    static constexpr std::size_t MAX_JOINTS = 1u << 16;        // across all actors
    static constexpr std::size_t JOINT_FLOATS = 12;            // three float4 per joint
    struct Box {
        glm::vec3 minimum{0}, maximum{0};
    };

    enum class Rest { copy, scene, fixedScene };
    enum class Output { separate, scene };
    enum class Weights { full, compact, shared };

    // A fixed setup. Rest::scene borrows Scene::vertices from firstVertex to the end.
    // Keep that scene alive and its tail and deformation revision unchanged. The tail
    // must initially match the actors byte for byte. A vector reallocation is fine.
    // The first valid reshape takes a private copy. Invalid setups throw std::invalid_argument.
    // Rest::fixedScene borrows the same tail permanently and refuses reshape.
    // Direct3D 12 can then reuse rest vertices at the shared weight offsets
    // when every repeated span also has byte-identical rest vertices.
    // Output::scene asks the device to pose directly into its scene vertex buffer.
    // Keep SceneEdit::vertices outside the tail even on devices that use a separate
    // result buffer. Use reshape() for new shapes. CPU rest ownership is independent.
    // Weights::shared keeps the original eight slots and 64-byte shader layout.
    // It shares repeated weight spans with matching joint counts on the CPU
    // and Direct3D 12. WebGPU expands those rows during upload. Palettes,
    // rest shapes and bounds stay independent. Weights::compact also shares
    // these spans and asks for four full-precision slots on the GPU. A vertex
    // with more than four active weights keeps eight and packs two 16-bit joint
    // indices per word. Every index fits because palette rows start at zero.
    Skinning(const Scene& scene, std::span<const SkinActor> actors, Rest source = Rest::copy,
             Output destination = Output::separate, Weights weights = Weights::full)
        : owner(&scene), borrowed(source != Rest::copy), immutable(source == Rest::fixedScene),
          tailRevision(scene.deform.revision), target(destination),
          packedJoints(weights == Weights::compact), compact(packedJoints) {
        if (source != Rest::copy && source != Rest::scene && source != Rest::fixedScene)
            throw std::invalid_argument("Invalid skinning rest source");
        if (target != Output::separate && target != Output::scene)
            throw std::invalid_argument("Invalid skinning output");
        if (weights != Weights::full && weights != Weights::compact && weights != Weights::shared)
            throw std::invalid_argument("Invalid skinning weights");
        const auto first = scene.deform.firstVertex;
        if (actors.empty() || first == UINT32_MAX || scene.deform.firstDraw >= scene.draws.size() ||
            first >= scene.vertices.size())
            throw std::invalid_argument("Skinning requires a declared scene deformation tail");
        if (scene.vertices.size() - first > MAX_VERTICES)
            throw std::invalid_argument("Skinning tail exceeds the dispatch limit");
        firstVertex_ = first;
        firstDraw_ = scene.deform.firstDraw;
        draws_ = scene.draws.size();
        std::size_t vertex = first;
        for (const auto& a : actors) {
            if (a.firstVertex != vertex || a.rest.empty() || a.weights.size() != a.rest.size() ||
                a.rest.size() > scene.vertices.size() - vertex)
                throw std::invalid_argument("Skinned actors must fill the deformation tail contiguously");
            if (borrowed && std::memcmp(scene.vertices.data() + vertex, a.rest.data(), a.rest.size_bytes()) != 0)
                throw std::invalid_argument("Borrowed skinning rest vertices must match the scene tail");
            vertex += a.rest.size();
        }
        if (vertex != scene.vertices.size())
            throw std::invalid_argument("Skinned actors must end at the last scene vertex");
        if (!borrowed)
            rest_.resize(vertex - first);
        std::size_t stored = vertex - first;
        if (weights != Weights::full && actors.size() > 1) {
            // Compare live spans only during construction. There is no cache of
            // caller addresses for a later load to hit after an allocator reuse.
            std::unordered_map<const SkinWeights*, std::pair<std::size_t, std::uint32_t>> seen;
            std::uint32_t rows = 0, base = 0;
            bool matchingRest = immutable;
            blocks.reserve(actors.size());
            for (const auto& a : actors) {
                if (!a.joints || a.joints > MAX_JOINTS - base)
                    throw std::invalid_argument("Invalid skinning joint count");
                const auto [it, fresh] = seen.try_emplace(a.weights.data(), blocks.size(), base);
                const auto [id, originalBase] = it->second;
                const auto& original = actors[id];
                const auto start = a.firstVertex - first;
                if (!fresh && a.weights.size() == original.weights.size() && a.joints == original.joints) {
                    if (matchingRest && a.rest.data() != original.rest.data() &&
                        std::memcmp(a.rest.data(), original.rest.data(), a.rest.size_bytes()) != 0)
                        matchingRest = false;
                    blocks.push_back({start, blocks[id].stored, base - originalBase, rows});
                } else {
                    const auto from = rows;
                    rows += static_cast<std::uint32_t>(a.weights.size());
                    blocks.push_back({start, from, 0, rows});
                }
                base += a.joints;
            }
            if (rows == stored)
                std::vector<WeightBlock>().swap(blocks);
            else
                sharedRest = matchingRest;
            stored = rows;
        }
        influences_.resize(stored);
        cast.reserve(actors.size());
        for (const auto& a : actors)
            (void)place(a);
        log.clear(); // A device uploads a fixed setup whole.
    }
    // An empty setup that takes actors later. The scene needs no deformation tail yet.
    explicit Skinning(const Scene& scene) : owner(&scene), editable_(true) {}
    // Every setup borrows its scene, even when it owns a copy of the rest vertices.
    Skinning(const Scene&&) = delete;
    Skinning(const Scene&&, std::span<const SkinActor>, Rest = Rest::copy, Output = Output::separate,
             Weights = Weights::full) = delete;
    // Pipelines keep the address. Hold it in place, e.g. std::optional::emplace.
    Skinning(const Skinning&) = delete;
    Skinning& operator=(const Skinning&) = delete;

    // Place one more actor in the tail of the scene. Only for a setup built from the scene
    // alone. Append or reuse the actor's vertices in Scene::vertices first, declare the tail
    // in Scene::deform and send the change with Pipeline::edit before the next draw. The
    // actor may sit anywhere in the tail that no other actor uses. It starts in its rest
    // pose and without motion. Returns its number, which stays valid until remove().
    // Throws std::invalid_argument and changes nothing when the actor cannot be used.
    [[nodiscard]] std::size_t add(const SkinActor& actor) {
        if (!editable_)
            throw std::logic_error("Build the skinning setup from the scene alone to add actors later");
        follow();
        const auto end = owner->vertices.size();
        if (actor.rest.empty() || actor.weights.size() != actor.rest.size() || actor.firstVertex < firstVertex_ ||
            actor.firstVertex > end || actor.rest.size() > end - actor.firstVertex || rest_.empty())
            throw std::invalid_argument("A skinned actor must lie inside the deformation tail");
        const auto first = actor.firstVertex - firstVertex_;
        for (const auto& other : cast)
            if (other.alive && first < other.first + other.count && other.first < first + actor.rest.size())
                throw std::invalid_argument("Skinned actors must not share vertices");
        return place(actor);
    }
    // Its vertices and palette rows are free for another actor. False for a number that
    // names no actor.
    bool remove(std::size_t actor) {
        if (!editable_)
            throw std::logic_error("Build the skinning setup from the scene alone to remove actors");
        if (actor >= cast.size() || !cast[actor].alive)
            return false;
        cast[actor].alive = false;
        freeJoints.push_back({cast[actor].base, cast[actor].joints});
        freeActors.push_back(static_cast<std::uint32_t>(actor));
        ++layout_;
        return true;
    }
    // Replace the rest vertices of one actor, for example with shape keys applied. Its
    // influences, palette and number stay. Its next frame takes the motion from the vertices
    // that the last one posed, so the change of shape counts. See SkinHistory::plan.
    // Throws std::invalid_argument and changes nothing for another count or a value that
    // is not finite. False for no actor. Rest::fixedScene throws std::logic_error for a live actor.
    bool reshape(std::size_t actor, std::span<const Vertex> rest) {
        const SkinRun all{0, static_cast<std::uint32_t>(rest.size())};
        return reshape(actor, rest, std::span(&all, rest.empty() ? 0 : 1));
    }
    // The same if only some vertices differ from the previous shape, for example those of a face. `runs` is
    // relative to the first vertex of the actor, sorted and disjoint. Only these vertices are read and
    // uploaded, but `rest` must have the full size. Repeated calls should use the same runs, because a change
    // of the runs reads the whole actor.
    bool reshape(std::size_t actor, std::span<const Vertex> rest, std::span<const SkinRun> runs) {
        if (!alive(actor))
            return false;
        if (immutable)
            throw std::logic_error("Rest::fixedScene cannot reshape actors. Choose Rest::scene to change shapes");
        auto& a = cast[actor];
        if (rest.size() != a.count)
            throw std::invalid_argument("A reshaped actor keeps its vertex count");
        std::uint32_t end = 0;
        for (const auto& run : runs) {
            if (run.first < end || run.first > a.count || run.count > a.count - run.first)
                throw std::invalid_argument("The runs of a reshaped actor must be in order and inside it");
            end = run.first + run.count;
            for (const auto& v : rest.subspan(run.first, run.count))
                if (!finite(v.position) || !finite(v.normal) || !finite(v.uv) || !finite(v.tangent) || !finite(v.color))
                    throw std::invalid_argument("Non-finite skinning rest vertex");
        }
        if (borrowed) {
            const auto source = this->rest();
            rest_.assign(source.begin(), source.end());
            borrowed = false;
        }
        const auto grow = [&](std::span<Box> to, std::uint32_t base, std::uint32_t from, std::uint32_t until) {
            for (auto i = a.first + from; i < a.first + until; ++i) {
                const auto& f = influences_[blocks.empty() ? i : blocks[actor].stored + i - a.first];
                const auto shift = blocks.empty() ? 0u : blocks[actor].shift;
                for (std::size_t j = 0; j < 8; ++j)
                    if (f.weights[j] > 0) {
                        auto& box = to[f.joints[j] + shift - base];
                        box.minimum = glm::min(box.minimum, rest_[i].position);
                        box.maximum = glm::max(box.maximum, rest_[i].position);
                    }
            }
        };
        if (a.others.empty() || !std::ranges::equal(a.part, runs)) { // Bounds of the vertices outside the runs.
            a.part.assign(runs.begin(), runs.end());
            a.others.assign(a.joints, {glm::vec3(std::numeric_limits<float>::max()), glm::vec3(-std::numeric_limits<float>::max())});
            std::uint32_t from = 0;
            for (const auto& run : runs) {
                grow(a.others, a.base, from, run.first);
                from = run.first + run.count;
            }
            grow(a.others, a.base, from, a.count);
        }
        std::ranges::copy(a.others, boxes.begin() + a.base);
        a.reshaped = ++layout_;
        for (const auto& run : runs) {
            std::ranges::copy(rest.subspan(run.first, run.count), rest_.begin() + a.first + run.first);
            grow(std::span(boxes).subspan(a.base, a.joints), a.base, run.first, run.first + run.count);
            record(a.first + run.first, run.count);
        }
        return true;
    }
    // Discards the previous pose of an actor, for example after a teleport. Its next frame has no motion
    // vectors. Returns false for an unknown actor.
    bool restart(std::size_t actor) {
        if (!alive(actor))
            return false;
        cast[actor].born = ++layout_;
        return true;
    }
    // Enables or disables the skinning of an actor. Disable it while no draw uses the actor, for example for
    // a hidden copy or an unused level of detail. Its vertices then keep the last pose. Actors start enabled.
    // Enable it before its draws are visible again: the next frame has no motion vectors, as after restart().
    // Returns false for an unknown actor.
    bool show(std::size_t actor, bool shown = true) {
        if (!alive(actor))
            return false;
        auto& a = cast[actor];
        if (a.shown == shown)
            return true;
        a.shown = shown;
        ++layout_;
        if (shown)
            a.born = layout_;
        return true;
    }
    // Call after the tail was moved or resized in the scene. Actors keep their offset within the tail, so
    // moving the whole tail to make room for static meshes needs no other call. Called by add(). Throws if
    // live actors no longer fit.
    void follow() {
        if (!editable_)
            throw std::logic_error("A fixed skinning setup cannot follow a changed tail");
        const auto first = owner->deform.firstVertex;
        std::size_t used = 0;
        for (const auto& a : cast)
            if (a.alive)
                used = std::max<std::size_t>(used, std::size_t(a.first) + a.count);
        if (first == UINT32_MAX || first > owner->vertices.size()) {
            if (used)
                throw std::invalid_argument("Skinned actors need the scene deformation tail");
            return;
        }
        const auto size = owner->vertices.size() - first;
        if (size < used || size > MAX_VERTICES)
            throw std::invalid_argument(size < used ? "The deformation tail no longer holds its skinned actors"
                                                    : "Skinning tail exceeds the dispatch limit");
        if (first == firstVertex_ && size == rest_.size() && owner->deform.firstDraw == firstDraw_)
            return;
        firstVertex_ = first;
        firstDraw_ = owner->deform.firstDraw;
        rest_.resize(size);
        influences_.resize(size);
        ++layout_;
    }

    // The device must be created for the same scene and tail layout. A setup that takes
    // actors later only has to match the tail it last followed.
    void associate(const Scene& scene) const {
        if (editable_) {
            const auto first = scene.deform.firstVertex;
            const std::size_t tail = first == UINT32_MAX || first > scene.vertices.size() ? 0 : scene.vertices.size() - first;
            if (&scene != owner || tail != rest_.size() || (tail && first != firstVertex_))
                throw std::invalid_argument("Call Skinning::follow after the deformation tail changed");
            return;
        }
        if (&scene != owner || scene.deform.firstVertex != firstVertex_ ||
            scene.deform.firstDraw != firstDraw_ || scene.draws.size() != draws_ ||
            scene.vertices.size() != std::size_t(firstVertex_) + vertices())
            throw std::invalid_argument("Skinning setup belongs to a different scene or tail");
        if (borrowed && scene.deform.revision != tailRevision)
            throw std::invalid_argument("Borrowed skinning rest vertices changed revision");
    }

    // Actor numbers in use lie below this. With add() and remove() some may be free.
    [[nodiscard]] std::size_t actors() const { return cast.size(); }
    [[nodiscard]] bool alive(std::size_t actor) const { return actor < cast.size() && cast[actor].alive; }
    [[nodiscard]] bool shown(std::size_t actor) const { return alive(actor) && cast[actor].shown; }
    [[nodiscard]] bool editable() const { return editable_; }
    // The requested destination. Pipeline::directSkinning() reports the active path.
    [[nodiscard]] Output output() const noexcept { return target; }
    // True for four GPU slots. With eight, weightStride() distinguishes packed
    // (48 bytes) and ordinary (64 bytes) joint indices.
    [[nodiscard]] bool compactWeights() const noexcept { return compact; }
    [[nodiscard]] std::size_t weightStride() const noexcept {
        if (compact)
            return sizeof(detail::SkinFour);
        return packedJoints ? sizeof(detail::SkinPairs) : sizeof(SkinInfluence);
    }
    [[nodiscard]] std::uint32_t firstVertex() const { return firstVertex_; }
    [[nodiscard]] std::size_t vertices() const {
        return blocks.empty() ? influences_.size() : std::size_t(cast.back().first) + cast.back().count;
    }
    [[nodiscard]] std::size_t joints() const { return palettes.size(); }
    [[nodiscard]] std::size_t joints(std::size_t actor) const { return cast.at(actor).alive ? cast[actor].joints : 0; }
    [[nodiscard]] std::size_t vertices(std::size_t actor) const { return cast.at(actor).alive ? cast[actor].count : 0; }
    // First vertex of the actor in Scene::vertices.
    [[nodiscard]] std::uint32_t firstVertex(std::size_t actor) const { return firstVertex_ + cast.at(actor).first; }
    // First palette row of the actor among joints().
    [[nodiscard]] std::size_t firstJoint(std::size_t actor) const { return cast.at(actor).base; }
    [[nodiscard]] bool borrowsRest() const { return borrowed; }
    // True for Rest::fixedScene, even when every actor needs its own rest vertices.
    [[nodiscard]] bool fixedRest() const noexcept { return immutable; }
    // Rows required on Direct3D 12. WebGPU uses the complete rest() span.
    [[nodiscard]] std::size_t restRows() const noexcept { return sharedRest ? weightRows() : vertices(); }
    // Reacquire after reshape(), follow(), add() or a reallocation of the borrowed scene vertices.
    [[nodiscard]] std::span<const Vertex> rest() const {
        if (!borrowed)
            return rest_;
        associate(*owner);
        return std::span(owner->vertices).subspan(firstVertex_);
    }
    [[nodiscard]] bool sharedWeights() const noexcept { return !blocks.empty(); }
    // Normalized rows retained for upload and recovery, excluding a flat inspection copy.
    [[nodiscard]] std::size_t weightRows() const noexcept { return influences_.size(); }
    [[nodiscard]] SkinInfluence influence(std::size_t i) const {
        if (blocks.empty())
            return influences_.at(i);
        if (i >= vertices())
            throw std::out_of_range("Skinning vertex outside tail");
        const auto& b = *std::prev(std::ranges::upper_bound(blocks, i, {}, &WeightBlock::first));
        return rebased(influences_[b.stored + i - b.first], b.shift);
    }
    // A flat view of shared rows costs one expanded CPU copy on first request.
    // Use influence(i) for individual rows. GPU upload never asks for this copy.
    [[nodiscard]] std::span<const SkinInfluence> influences() const {
        if (blocks.empty())
            return influences_;
        std::call_once(expand, [&] {
            flat.resize(vertices());
            auto* next = flat.data();
            visitBlocks(0, vertices(), [&](SkinRun piece, std::uint32_t stored, std::uint32_t shift) {
                for (const auto& row : std::span(influences_).subspan(stored, piece.count))
                    *next++ = rebased(row, shift);
            });
        });
        return flat;
    }
    [[nodiscard]] std::span<const glm::mat4> palette(std::size_t actor) const {
        return std::span(palettes).subspan(cast.at(actor).base, joints(actor));
    }
    [[nodiscard]] const void* identity(std::size_t actor) const { return cast.at(actor).identity; }
    // Advances when an actor arrives or leaves and when the tail changes size.
    [[nodiscard]] std::uint64_t layout() const { return layout_; }
    // The layout() value at which the actor was placed.
    [[nodiscard]] std::uint64_t born(std::size_t actor) const { return cast.at(actor).born; }
    // Calls emit(first, count), in vertices from the start of the tail, for every range of
    // rest() and influences() written after layout value `since`. False when that is too
    // long ago to know. Then resend the full rest stream and any editable weights.
    template <class Emit> [[nodiscard]] bool changes(std::uint64_t since, Emit&& emit) const {
        if (since < logFloor)
            return false;
        for (const auto& change : log)
            if (change.layout > since)
                emit(change.first, change.count);
        return true;
    }
    // The vertices to skin, in order: the whole tail, or those of the enabled actors if one is disabled.
    // Adjacent ranges are merged. Replaces the contents of `out`.
    void runs(std::vector<SkinRun>& out) const {
        out.clear();
        if (std::ranges::none_of(cast, [](const Actor& a) { return a.alive && !a.shown; })) {
            if (vertices())
                out.push_back({0, static_cast<std::uint32_t>(vertices())});
            return;
        }
        for (const auto& a : cast)
            if (a.alive && a.shown)
                out.push_back({a.first, a.count});
        SkinNeed::join(out);
    }
    // Adds the enabled actors that reshape() has changed. Their motion is based on the last output, so they
    // are skinned completely.
    void reshaped(std::vector<SkinRun>& out) const {
        for (const auto& a : cast)
            if (a.alive && a.shown && a.reshaped)
                out.push_back({a.first, a.count});
    }
    // Adds the enabled actors that were present before and changed their shape after layout value `since`.
    // The previous palette alone does not give their previous positions.
    void reshaped(std::vector<SkinRun>& out, std::uint64_t since) const {
        for (const auto& a : cast)
            if (a.alive && a.shown && a.reshaped > since && a.born <= since)
                out.push_back({a.first, a.count});
    }
    // Advances only when a palette's bytes change. Devices skip unchanged poses.
    [[nodiscard]] std::uint64_t revision() const { return revision_; }

    // Fill receives scratch storage with joints(actor) matrices and returns
    // success. Finite results replace the live palette atomically. On failure
    // the previous palette stays resident and the call returns false. A
    // byte-identical pose succeeds without advancing revision(). Signed zeros
    // count as different bytes.
    template <class Fill> [[nodiscard]] bool writePalette(std::size_t actor, Fill&& fill) {
        if (!alive(actor))
            return false;
        const auto out = std::span(scratch).first(joints(actor));
        if (!fill(out))
            return false;
        for (const auto& m : out)
            if (!finite(m))
                return false;
        const auto live = std::span(palettes).subspan(cast[actor].base, out.size());
        if (sameBytes(out, live))
            return true;
        std::ranges::copy(out, live.begin());
        ++revision_;
        return true;
    }
    [[nodiscard]] bool setPalette(std::size_t actor, std::span<const glm::mat4> matrices) {
        return writePalette(actor, [&](std::span<glm::mat4> out) {
            if (matrices.size() != out.size())
                return false;
            std::ranges::copy(matrices, out.begin());
            return true;
        });
    }

    // Explicit GPU layout, independent of GLM storage: per joint
    // (column0.xyz, t.x), (column1.xyz, t.y), (column2.xyz, t.z).
    // The bottom row is ignored, like the CPU path's xyz truncation.
    void pack(std::span<float> rows) const {
        if (rows.size() != palettes.size() * JOINT_FLOATS)
            throw std::invalid_argument("Mismatched skinning palette rows");
        float* out = rows.data();
        for (const auto& m : palettes)
            for (int c = 0; c < 3; ++c, out += 4) {
                out[0] = m[c][0];
                out[1] = m[c][1];
                out[2] = m[c][2];
                out[3] = m[3][c];
            }
    }

    // Conservative actor-local bounds of the current pose. Each skinned point
    // is a convex combination of its joints' transformed rest points.
    [[nodiscard]] Box bounds(std::size_t actor) const {
        const auto pose = palette(actor);
        Box result{glm::vec3(std::numeric_limits<float>::max()),
                   glm::vec3(-std::numeric_limits<float>::max())};
        // Rounding scales with the largest absolute affine term, not the
        // output, since a translation may cancel a large rotated term.
        float magnitude = 0;
        for (std::size_t j = 0; j < pose.size(); ++j) {
            const auto& box = boxes[cast[actor].base + j];
            if (box.minimum.x > box.maximum.x)
                continue;
            const auto& m = pose[j];
            const glm::mat3 basis(m);
            const auto center = basis * ((box.minimum + box.maximum) * .5f) + glm::vec3(m[3]);
            const auto half = (box.maximum - box.minimum) * .5f;
            const auto extent =
                glm::abs(basis[0]) * half.x + glm::abs(basis[1]) * half.y + glm::abs(basis[2]) * half.z;
            result.minimum = glm::min(result.minimum, center - extent);
            result.maximum = glm::max(result.maximum, center + extent);
            const auto reach = glm::max(glm::abs(box.minimum), glm::abs(box.maximum));
            const auto terms = glm::abs(basis[0]) * reach.x + glm::abs(basis[1]) * reach.y +
                               glm::abs(basis[2]) * reach.z + glm::abs(glm::vec3(m[3]));
            magnitude = std::max({magnitude, glm::length(terms), glm::length(glm::abs(center) + extent)});
        }
        // Allow for weight rounding and fused GPU arithmetic.
        const glm::vec3 pad(magnitude * 1e-5f + 1e-6f);
        result.minimum -= pad;
        result.maximum += pad;
        return result;
    }

    // Validate a frame. Packed motion owns COLOR in every tail vertex, so it
    // cannot start at a later draw. Without packed motion RGBA is preserved.
    [[nodiscard]] SkinProfile profile(bool packedMotion, unsigned firstPackedDraw = UINT32_MAX) const {
        if (packedMotion && firstPackedDraw != UINT32_MAX)
            throw std::invalid_argument("GPU skinning packs motion for the whole deformation tail");
        if (borrowed)
            associate(*owner);
        return {static_cast<std::uint32_t>(vertices()), static_cast<std::uint32_t>(palettes.size()),
                packedMotion ? 1u : 0u, 0u};
    }

    // CPU mirror of skin.slang over explicit rows (`current` then optional
    // `prior`, each joints() * JOINT_FLOATS). A reference for tests and
    // diagnostics, not a GPU result. Output RGBA is preserved unless motion.
    void reference(std::span<const float> current, std::span<const float> prior, bool motion,
                   std::span<Vertex> output) const {
        const auto rows = palettes.size() * JOINT_FLOATS;
        const auto source = rest();
        if (current.size() != rows || (motion && prior.size() != rows) || output.size() != source.size())
            throw std::invalid_argument("Mismatched skinning reference streams");
        if (borrowed && std::less{}(output.data(), source.data() + source.size()) &&
            std::less{}(source.data(), output.data() + output.size()))
            throw std::invalid_argument("Skinning reference output overlaps the borrowed scene tail");
        for (std::size_t i = 0; i < source.size(); ++i) {
            const auto& src = source[i];
            const auto f = influence(i);
            auto& dst = output[i];
            const auto m = blend(current, f);
            const glm::vec3 c0(m[0]), c1(m[1]), c2(m[2]), t(m[0].w, m[1].w, m[2].w);
            const auto& p = src.position;
            dst.position = c0 * p.x + c1 * p.y + c2 * p.z + t;
            const auto k0 = glm::cross(c1, c2), k1 = glm::cross(c2, c0), k2 = glm::cross(c0, c1);
            const float sign = glm::dot(c0, k0) < 0 ? -1.f : 1.f;
            const auto& n = src.normal;
            dst.normal = unitOr((k0 * n.x + k1 * n.y + k2 * n.z) * sign, n);
            const glm::vec3 t0(src.tangent);
            auto tangent = c0 * t0.x + c1 * t0.y + c2 * t0.z;
            tangent -= glm::dot(dst.normal, tangent) * dst.normal;
            dst.tangent = glm::vec4(unitOr(tangent, t0), src.tangent.w * sign);
            dst.uv = src.uv;
            if (motion) {
                const auto q = blend(prior, f);
                const auto last = glm::vec3(q[0]) * p.x + glm::vec3(q[1]) * p.y + glm::vec3(q[2]) * p.z +
                                  glm::vec3(q[0].w, q[1].w, q[2].w);
                dst.color = glm::vec4(last, packColor(glm::vec3(src.color)));
            } else {
                dst.color = src.color;
            }
        }
    }

    [[nodiscard]] static float packColor(glm::vec3 color) {
        const auto rgb = glm::uvec3(glm::clamp(color, 0.f, 1.f) * 255.f + .5f);
        return float(rgb.x | (rgb.y << 8) | (rgb.z << 16));
    }

  private:
    const Scene* owner;
    std::uint32_t firstVertex_{}, firstDraw_{};
    std::size_t draws_{};
    std::vector<Vertex> rest_;
    std::vector<SkinInfluence> influences_;
    struct WeightBlock {
        // storedEnd is the cumulative number of unique rows through this actor.
        // It stays put across repeats even when their stored offsets go backwards.
        std::uint32_t first, stored, shift, storedEnd;
    };
    std::vector<WeightBlock> blocks;
    mutable std::once_flag expand;
    mutable std::vector<SkinInfluence> flat;
    static SkinInfluence rebased(SkinInfluence row, std::uint32_t shift) {
        for (auto& j : row.joints)
            j += shift;
        return row;
    }
    friend void detail::writeSkinWeights(std::byte*, const Skinning&, std::size_t, std::size_t);
    friend void detail::writeStoredSkinWeights(std::byte*, const Skinning&, std::size_t, std::size_t);
    friend void detail::writeStoredSkinRest(std::byte*, const Skinning&, std::size_t, std::size_t);
    template <class F> friend void detail::visitSkinBlocks(const Skinning&, SkinRun, F&&);
    void writeRows(std::byte* to, std::size_t first, std::size_t count, std::uint32_t shift) const;
    template <class F> void visitBlocks(std::size_t first, std::size_t count, F&& visit) const {
        if (first > vertices() || count > vertices() - first)
            throw std::out_of_range("Skinning weights outside tail");
        if (!count)
            return;
        // The entire tail fits MAX_VERTICES, including every stored offset.
        auto at = static_cast<std::uint32_t>(first);
        const auto end = static_cast<std::uint32_t>(first + count);
        if (blocks.empty()) {
            visit(SkinRun{at, end - at}, at, 0u);
            return;
        }
        auto b = std::prev(std::ranges::upper_bound(blocks, at, {}, &WeightBlock::first));
        while (at < end) {
            const auto next = std::next(b);
            const auto until = next == blocks.end() ? end : std::min(end, next->first);
            visit(SkinRun{at, until - at}, b->stored + (at - b->first), b->shift);
            at = until;
            b = next;
        }
    }
    std::vector<Box> boxes;
    struct Actor {
        std::uint32_t base{}, joints{}; // Palette rows.
        std::uint32_t first{}, count{}; // Vertices from the start of the tail.
        const void* identity{};
        std::uint64_t born{};
        bool alive{}, shown{true};
        std::uint64_t reshaped{}; // layout() value of the last reshape(). Zero for none.
        std::vector<SkinRun> part{}; // Runs of the last reshape(),
        std::vector<Box> others{};   // and the bounds of all other vertices by joint.
    };
    struct Rows {
        std::uint32_t base, count;
    };
    struct Change {
        std::uint64_t layout;
        std::uint32_t first, count;
    };
    static constexpr std::size_t LOG = 256;
    std::vector<Actor> cast;
    std::vector<Rows> freeJoints;
    std::vector<std::uint32_t> freeActors;
    std::vector<Change> log; // Rest and influence ranges written, oldest first.
    std::uint64_t logFloor{}; // Changes at or below this layout are no longer listed.
    std::vector<glm::mat4> palettes, scratch;
    std::uint64_t revision_{}, layout_{};
    bool editable_{};
    bool borrowed{}, immutable{}, sharedRest{};
    std::uint64_t tailRevision{};
    Output target = Output::separate;
    bool packedJoints{}, compact{};

    void record(std::uint32_t first, std::uint32_t count) {
        if (log.size() == LOG) {
            logFloor = log.front().layout;
            log.erase(log.begin());
        }
        log.push_back({layout_, first, count});
    }
    // Validate everything, then write. The actor's vertices lie inside the tail.
    std::size_t place(const SkinActor& a) {
        if (!a.joints || a.joints > MAX_JOINTS)
            throw std::invalid_argument("Invalid skinning joint count");
        const auto first = a.firstVertex - firstVertex_;
        // A rejected edit must preserve the previous contents. A fixed list is
        // still under construction, so fill its zeroed storage directly.
        std::vector<SkinInfluence> staged;
        if (editable_)
            staged.resize(a.rest.size());
        const auto stored = blocks.empty() ? first : blocks[cast.size()].stored;
        const auto shift = blocks.empty() ? 0u : blocks[cast.size()].shift;
        auto packed = editable_ ? std::span(staged) : std::span(influences_).subspan(stored, a.rest.size());
        for (std::size_t i = 0; i < a.rest.size(); ++i) {
            const auto& v = a.rest[i];
            if (!finite(v.position) || !finite(v.normal) || !finite(v.uv) || !finite(v.tangent) || !finite(v.color))
                throw std::invalid_argument("Non-finite skinning rest vertex");
            if (shift)
                continue; // Same span and joint count as a validated actor.
            const auto& w = a.weights[i];
            float sum = 0;
            unsigned active = 0;
            for (std::size_t j = 0; j < 8; ++j) {
                if (w.weights[j] == 0)
                    continue;
                if (!(w.weights[j] > 0) || !std::isfinite(w.weights[j]) || w.joints[j] >= a.joints)
                    throw std::invalid_argument("Invalid skinning influence");
                sum += w.weights[j];
                ++active;
            }
            if (active > 4)
                compact = false;
            if (!(std::abs(sum - 1) <= 0.001f))
                throw std::invalid_argument("Skinning weights must be normalized");
            for (std::size_t j = 0; j < 8; ++j)
                if (w.weights[j] > 0) {
                    packed[i].joints[j] = w.joints[j];
                    packed[i].weights[j] = w.weights[j] / sum;
                }
        }
        // Palette rows never move, because influences name them. Reuse freed rows first.
        std::uint32_t base = static_cast<std::uint32_t>(palettes.size());
        auto spare = std::ranges::find_if(freeJoints, [&](const Rows& rows) { return rows.count >= a.joints; });
        if (spare == freeJoints.end() && a.joints > MAX_JOINTS - palettes.size())
            throw std::invalid_argument("Invalid skinning joint count");
        cast.reserve(cast.size() + (freeActors.empty() ? 1 : 0));
        if (spare != freeJoints.end()) {
            base = spare->base;
            spare->base += a.joints;
            spare->count -= a.joints;
            if (!spare->count)
                freeJoints.erase(spare);
        } else {
            palettes.resize(palettes.size() + a.joints, glm::mat4(1));
            boxes.resize(palettes.size());
        }
        const Box none{glm::vec3(std::numeric_limits<float>::max()), glm::vec3(-std::numeric_limits<float>::max())};
        std::fill_n(boxes.begin() + base, a.joints, none);
        std::fill_n(palettes.begin() + base, a.joints, glm::mat4(1));
        for (std::size_t i = 0; i < a.rest.size(); ++i) {
            auto& f = packed[i];
            for (std::size_t j = 0; j < 8; ++j) {
                if (!shift)
                    f.joints[j] += base;
                if (f.weights[j] > 0) {
                    auto& box = boxes[f.joints[j] + shift];
                    box.minimum = glm::min(box.minimum, a.rest[i].position);
                    box.maximum = glm::max(box.maximum, a.rest[i].position);
                }
            }
            if (!borrowed)
                rest_[first + i] = a.rest[i];
            if (editable_)
                influences_[first + i] = f;
        }
        if (scratch.size() < a.joints)
            scratch.resize(a.joints);
        ++layout_;
        ++revision_; // The rest pose is a new pose.
        record(static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(a.rest.size()));
        const Actor actor{base, a.joints, static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(a.rest.size()),
                          a.identity, layout_, true};
        if (!freeActors.empty()) {
            const auto id = freeActors.back();
            freeActors.pop_back();
            cast[id] = actor;
            return id;
        }
        cast.push_back(actor);
        return cast.size() - 1;
    }

    static bool sameBytes(std::span<const glm::mat4> a, std::span<const glm::mat4> b) {
        if constexpr (sizeof(glm::mat4) == 16 * sizeof(float)) {
            return std::memcmp(a.data(), b.data(), a.size_bytes()) == 0;
        } else {
            for (std::size_t i = 0; i < a.size(); ++i)
                for (glm::length_t c = 0; c < 4; ++c)
                    for (glm::length_t r = 0; r < 4; ++r)
                        if (std::bit_cast<std::uint32_t>(a[i][c][r]) !=
                            std::bit_cast<std::uint32_t>(b[i][c][r]))
                            return false;
            return true;
        }
    }

    template <glm::length_t N> static bool finite(const glm::vec<N, float>& v) {
        for (glm::length_t i = 0; i < N; ++i)
            if (!std::isfinite(v[i]))
                return false;
        return true;
    }
    static bool finite(const glm::mat4& m) {
        return finite(m[0]) && finite(m[1]) && finite(m[2]) && finite(m[3]);
    }
    static glm::vec3 unitOr(glm::vec3 v, glm::vec3 fallback) {
        const float square = glm::dot(v, v);
        return square > 1e-18f ? v * (1.f / std::sqrt(square)) : fallback;
    }
    // Accumulate in slot order from zero, matching the CPU and the kernel.
    static std::array<glm::vec4, 3> blend(std::span<const float> rows, const SkinInfluence& f) {
        std::array<glm::vec4, 3> m{};
        for (std::size_t j = 0; j < 8; ++j) {
            const float w = f.weights[j];
            if (w == 0)
                continue;
            const float* r = rows.data() + std::size_t(f.joints[j]) * JOINT_FLOATS;
            for (int c = 0; c < 3; ++c)
                m[c] += glm::vec4(r[4 * c], r[4 * c + 1], r[4 * c + 2], r[4 * c + 3]) * w;
        }
        return m;
    }
};

namespace detail {
// A fixed setup can change shapes but not its vertex or joint counts, so only an editable one benefits from
// spare capacity. The requested count is kept for the caller's device limit check.
constexpr std::size_t skinCapacity(std::size_t count, std::size_t held, bool editable,
                                   std::size_t minimum, std::size_t limit) {
    if (count <= held)
        return held;
    if (!editable || count >= limit)
        return count;
    return std::min(limit, std::max(minimum, std::bit_ceil(count)));
}

// Each piece keeps its vertex offset in the tail. Its first stored weight row
// may differ. Add shift in joints to the palette base for both poses. Without
// sharing, even a run that crosses actors needs just one dispatch.
template <class F> void visitSkinBlocks(const Skinning& setup, SkinRun run, F&& visit) {
    setup.visitBlocks(run.first, run.count, visit);
}

// One row per stored influence, in weightRows() coordinates. No expanded copy.
inline void writeStoredSkinWeights(std::byte* to, const Skinning& setup, std::size_t first, std::size_t count) {
    if (first > setup.weightRows() || count > setup.weightRows() - first)
        throw std::out_of_range("Skinning weights outside stored rows");
    if (count)
        setup.writeRows(to, first, count, 0);
}

// Gather only first owners, in restRows() coordinates. Resolve the borrowed tail
// again on each upload because the scene may have reallocated its vertices.
inline void writeStoredSkinRest(std::byte* to, const Skinning& setup, std::size_t first, std::size_t count) {
    const auto rows = setup.restRows();
    if (first > rows || count > rows - first)
        throw std::out_of_range("Skinning rest outside stored rows");
    if (!count)
        return;
    const auto rest = setup.rest();
    if (!setup.sharedRest) {
        std::memcpy(to, rest.data() + first, count * sizeof(Vertex));
        return;
    }
    auto b = std::ranges::upper_bound(setup.blocks, first, {}, &Skinning::WeightBlock::storedEnd);
    while (count) {
        if (!b->shift) {
            const auto n = std::min(count, b->storedEnd - first);
            std::memcpy(to, rest.data() + b->first + (first - b->stored), n * sizeof(Vertex));
            to += n * sizeof(Vertex);
            first += n;
            count -= n;
        }
        ++b;
    }
}

// One row per vertex, including ranges that start inside a repeated actor.
inline void writeSkinWeights(std::byte* to, const Skinning& setup, std::size_t first, std::size_t count) {
    setup.visitBlocks(first, count, [&](SkinRun piece, std::uint32_t stored, std::uint32_t shift) {
        setup.writeRows(to + (piece.first - first) * setup.weightStride(), stored, piece.count, shift);
    });
}
} // namespace detail

// Stored and expanded uploads have the same packing. Only expanded uploads
// fold a repeated actor's palette shift into its indices.
inline void Skinning::writeRows(std::byte* to, std::size_t first, std::size_t count, std::uint32_t shift) const {
    const auto source = std::span(influences_).subspan(first, count);
    if (!packedJoints) {
        if (!shift) {
            std::memcpy(to, source.data(), source.size_bytes());
            return;
        }
        for (const auto& f : source) {
            const auto row = rebased(f, shift);
            std::memcpy(to, &row, sizeof(row));
            to += sizeof(row);
        }
        return;
    }
    for (const auto& f : source) {
        if (!compactWeights()) {
            static_assert(Skinning::MAX_JOINTS <= 65536);
            detail::SkinPairs row;
            for (unsigned j = 0; j < 4; ++j)
                row.joints[j] = (f.joints[2 * j] + shift) | ((f.joints[2 * j + 1] + shift) << 16);
            std::memcpy(row.weights, f.weights, sizeof(row.weights));
            std::memcpy(to, &row, sizeof(row));
            to += sizeof(row);
            continue;
        }
        detail::SkinFour out;
        unsigned slot = 0;
        for (unsigned j = 0; j < 8; ++j)
            if (f.weights[j] > 0) {
                out.joints[slot] = f.joints[j] + shift;
                out.weights[slot++] = f.weights[j];
            }
        std::memcpy(to, &out, sizeof(out));
        to += sizeof(out);
    }
}

// Per-device GPU skinning state, owned by one pipeline. plan() packs a frame
// against the last successful submission and committed() adopts it after the
// device submits. Without a commit, e.g. after a failed submission, the next
// plan repeats the dispatch against the same prior pose.
class SkinHistory {
  public:
    struct Plan {
        bool dispatch = false;          // dispatch each run, then copy if the output is separate
        std::span<const float> current; // joints() * JOINT_FLOATS rows
        std::span<const float> prior;   // same size for palette motion, else empty
        bool readPosed = false;         // every run uses its last submitted position in place of prior rows
        std::span<const SkinRun> runs;  // what to pose, never empty with dispatch
        std::size_t kept = 0;           // number of leading runs that use their last submitted position
    };

    // Throws std::invalid_argument when `job` does not describe `setup`.
    // Rows stay valid until the next plan(). With `need` only the listed vertices are skinned, and the others
    // must not be read. Previous positions are computed from the previous palette, which does not account for
    // a new shape. `shapes` takes them from the last output for actors with a new shape, and `retained` for
    // all. Both require an output that still holds the last frame.
    [[nodiscard]] Plan plan(const Skinning& setup, const SkinProfile& job, bool reset, bool retained = false,
                            const SkinNeed* need = nullptr, bool shapes = false) {
        if (job.count != setup.vertices() || job.joints != setup.joints() || job.motion > 1)
            throw std::invalid_argument("Invalid skinning frame");
        const auto size = setup.joints() * Skinning::JOINT_FLOATS;
        if (owner != &setup || (!setup.editable() && last.size() != size)) {
            *this = {};
            owner = &setup;
        }
        // Palette rows keep their place when actors arrive, so earlier poses stay usable.
        if (last.size() != size) {
            last.resize(size, 0.f);
            next.resize(size, 0.f);
        }
        // Only use a dispatch's output when every actor still owns the same
        // vertices. On growth, restart or retry use committed palette history.
        const bool there = primed && !reset && pending == Pending::none;
        bool readPosed = retained && there;
        pending = Pending::none;
        if (!job.count || !size)
            return {};
        setup.runs(runs);
        if (runs.empty()) // All actors are disabled. An actor that is enabled again starts without motion.
            return {};
        if (need && !need->all) {
            wanted = need->runs;
            setup.reshaped(wanted);
            SkinNeed::join(wanted);
            shown.swap(runs);
            runs.clear();
            SkinNeed::split(wanted, shown, &runs, nullptr);
        }
        // The vertex stream still holds the last committed RGBA result, or a part of it.
        more = settled && !job.motion && setup.revision() == revision && setup.layout() == layout;
        if (more) {
            wanted.clear();
            SkinNeed::split(runs, held, nullptr, &wanted);
            runs.swap(wanted);
            if (runs.empty())
                return {};
        }
        setup.pack(next);
        // An actor placed since the last submitted frame has no earlier pose.
        for (std::size_t actor = 0; actor < setup.actors(); ++actor)
            if (setup.alive(actor) && setup.born(actor) > layout) {
                readPosed = false;
                const auto first = setup.firstJoint(actor) * Skinning::JOINT_FLOATS;
                const auto count = setup.joints(actor) * Skinning::JOINT_FLOATS;
                std::copy_n(next.begin() + first, count, last.begin() + first);
            }
        settled = false; // an uncommitted dispatch may still have executed
        pending = job.motion ? Pending::motion : Pending::still;
        pendingRevision = setup.revision();
        pendingLayout = setup.layout();
        wanted = runs;
        if (runs.empty()) // No vertices are read. The pose still becomes the previous pose of the next frame.
            return {};
        if (!job.motion)
            return {true, next, {}, false, runs};
        const auto earlier = primed && !reset ? std::span<const float>(last) : std::span<const float>(next);
        // Vertices of the last frame are still in the output. The others compute their previous position from
        // the palette.
        posed.clear();
        if (readPosed) {
            posed = held;
        } else if (shapes && there) {
            shown.clear();
            setup.reshaped(shown, layout);
            SkinNeed::join(shown);
            SkinNeed::split(shown, held, &posed, nullptr);
        }
        if (posed.empty())
            return {true, next, earlier, false, runs};
        runs.clear();
        SkinNeed::split(wanted, posed, &runs, nullptr);
        const auto kept = runs.size();
        SkinNeed::split(wanted, posed, nullptr, &runs);
        const bool every = kept == runs.size();
        return {true, next, every ? std::span<const float>() : earlier, every, runs, kept};
    }

    // The vertex stream was replaced or its tail moved, for example by a scene edit. The
    // next plan() dispatches again. Earlier poses stay, so motion continues.
    void invalidate() { settled = false; }

    // Call after the frame that used the last plan() was submitted.
    void committed() {
        if (pending == Pending::none)
            return;
        std::swap(last, next);
        if (more) {
            held.insert(held.end(), wanted.begin(), wanted.end());
            SkinNeed::join(held);
        } else {
            held.swap(wanted);
        }
        revision = pendingRevision;
        layout = pendingLayout;
        primed = true;
        settled = pending == Pending::still;
        pending = Pending::none;
    }

  private:
    enum class Pending : std::uint8_t { none, still, motion };
    const Skinning* owner{};
    std::vector<float> last, next; // committed pose, planned pose
    std::vector<SkinRun> runs, shown, wanted;
    std::vector<SkinRun> held;  // Vertices in the output with the last committed pose.
    std::vector<SkinRun> posed; // The part of `held` that this frame reads.
    std::uint64_t revision{}, pendingRevision{}, layout{}, pendingLayout{};
    Pending pending = Pending::none;
    bool primed{}, settled{}, more{}; // `more` adds vertices to an unchanged pose.
};
} // namespace raysynapse::render
