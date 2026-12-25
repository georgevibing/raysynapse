#pragma once

#include "scene.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::render {
// Up to eight joint influences per vertex. Zero weights need no valid joint.
// Positive weights must reference a joint of the same actor and sum to 1
// within 1e-3. They are renormalized exactly like the CPU skinning path.
struct SkinWeights {
    std::array<std::uint32_t, 8> joints{};
    std::array<float, 8> weights{};
};

// One caller-owned skinned mesh. The setup copies every span.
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

// What a frame reads of the tail: everything, or these vertices. Sorted runs that do not touch.
struct SkinNeed {
    bool all = true;
    std::vector<SkinRun> runs;
    // Put the runs in order and join those with at most `gap` vertices between them. One run costs
    // more than a few vertices that nobody reads.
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
    // Add what `runs` has inside `other` to `in`, and the rest to `out`. Both lists are joined ones.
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

    // A fixed setup. Throws std::invalid_argument for an invalid or non-tail setup.
    Skinning(const Scene& scene, std::span<const SkinActor> actors) : owner(&scene) {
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
            vertex += a.rest.size();
        }
        if (vertex != scene.vertices.size())
            throw std::invalid_argument("Skinned actors must end at the last scene vertex");
        rest_.resize(vertex - first);
        influences_.resize(vertex - first);
        for (const auto& a : actors)
            (void)place(a);
        log.clear(); // A device uploads a fixed setup whole.
    }
    // An empty setup that takes actors later. The scene needs no deformation tail yet.
    explicit Skinning(const Scene& scene) : owner(&scene), editable_(true) {}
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
    // influences, palette and number stay. Palette-only motion uses the new shape
    // in the earlier pose. A retained posed vertex buffer also tracks the shape change.
    // Throws std::invalid_argument and changes nothing for another count or a value that
    // is not finite. False for no actor.
    bool reshape(std::size_t actor, std::span<const Vertex> rest) {
        if (!alive(actor))
            return false;
        const auto& a = cast[actor];
        if (rest.size() != a.count)
            throw std::invalid_argument("A reshaped actor keeps its vertex count");
        for (const auto& v : rest)
            if (!finite(v.position) || !finite(v.normal) || !finite(v.uv) || !finite(v.tangent) || !finite(v.color))
                throw std::invalid_argument("Non-finite skinning rest vertex");
        const Box none{glm::vec3(std::numeric_limits<float>::max()), glm::vec3(-std::numeric_limits<float>::max())};
        std::fill_n(boxes.begin() + a.base, a.joints, none);
        for (std::size_t i = 0; i < rest.size(); ++i) {
            rest_[a.first + i] = rest[i];
            const auto& f = influences_[a.first + i];
            for (std::size_t j = 0; j < 8; ++j)
                if (f.weights[j] > 0) {
                    auto& box = boxes[f.joints[j]];
                    box.minimum = glm::min(box.minimum, rest[i].position);
                    box.maximum = glm::max(box.maximum, rest[i].position);
                }
        }
        cast[actor].reshaped = true;
        ++layout_;
        record(a.first, a.count);
        return true;
    }
    // Forget the actor's earlier pose, for example after it jumped to another place or was
    // hidden for a while. Its next frame is drawn without motion. False for no actor.
    bool restart(std::size_t actor) {
        if (!alive(actor))
            return false;
        cast[actor].born = ++layout_;
        return true;
    }
    // Stop or continue posing an actor. Pass false while no draw shows it, for example for a
    // hidden copy or a level of detail that is not in use. The device then skips its vertices,
    // which keep the last pose they had. Every actor starts shown. Pass true before its draws
    // appear again: the next frame poses it without motion, as after restart(). False for no
    // actor.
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
    // After the tail moved or grew in the scene. Actors keep their place relative to the
    // start of the tail, so moving the whole tail up to make room for static meshes needs
    // nothing else. add() calls it. Throws when live actors no longer fit.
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
            scene.vertices.size() != std::size_t(firstVertex_) + rest_.size())
            throw std::invalid_argument("Skinning setup belongs to a different scene or tail");
    }

    // Actor numbers in use lie below this. With add() and remove() some may be free.
    [[nodiscard]] std::size_t actors() const { return cast.size(); }
    [[nodiscard]] bool alive(std::size_t actor) const { return actor < cast.size() && cast[actor].alive; }
    [[nodiscard]] bool shown(std::size_t actor) const { return alive(actor) && cast[actor].shown; }
    [[nodiscard]] bool editable() const { return editable_; }
    [[nodiscard]] std::uint32_t firstVertex() const { return firstVertex_; }
    [[nodiscard]] std::size_t vertices() const { return rest_.size(); }
    [[nodiscard]] std::size_t joints() const { return palettes.size(); }
    [[nodiscard]] std::size_t joints(std::size_t actor) const { return cast.at(actor).alive ? cast[actor].joints : 0; }
    [[nodiscard]] std::size_t vertices(std::size_t actor) const { return cast.at(actor).alive ? cast[actor].count : 0; }
    // First vertex of the actor in Scene::vertices.
    [[nodiscard]] std::uint32_t firstVertex(std::size_t actor) const { return firstVertex_ + cast.at(actor).first; }
    // First palette row of the actor among joints().
    [[nodiscard]] std::size_t firstJoint(std::size_t actor) const { return cast.at(actor).base; }
    [[nodiscard]] std::span<const Vertex> rest() const { return rest_; }
    [[nodiscard]] std::span<const SkinInfluence> influences() const { return influences_; }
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
    // long ago to know. Then send both streams whole.
    template <class Emit> [[nodiscard]] bool changes(std::uint64_t since, Emit&& emit) const {
        if (since < logFloor)
            return false;
        for (const auto& change : log)
            if (change.layout > since)
                emit(change.first, change.count);
        return true;
    }
    // The vertices to pose, in order: the whole tail, or what the shown actors own as soon as
    // one is hidden. Neighbours are joined. Replaces the contents of `out`.
    void runs(std::vector<SkinRun>& out) const {
        out.clear();
        if (std::ranges::none_of(cast, [](const Actor& a) { return a.alive && !a.shown; })) {
            if (!rest_.empty())
                out.push_back({0, static_cast<std::uint32_t>(rest_.size())});
            return;
        }
        for (const auto& a : cast)
            if (a.alive && a.shown)
                out.push_back({a.first, a.count});
        SkinNeed::join(out);
    }
    // Adds the shown actors that reshape() has changed. Their motion comes from their last positions, so
    // they are posed whole.
    void reshaped(std::vector<SkinRun>& out) const {
        for (const auto& a : cast)
            if (a.alive && a.shown && a.reshaped)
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
        return {static_cast<std::uint32_t>(rest_.size()), static_cast<std::uint32_t>(palettes.size()),
                packedMotion ? 1u : 0u, 0u};
    }

    // CPU mirror of skin.slang over explicit rows (`current` then optional
    // `prior`, each joints() * JOINT_FLOATS). A reference for tests and
    // diagnostics, not a GPU result. Output RGBA is preserved unless motion.
    void reference(std::span<const float> current, std::span<const float> prior, bool motion,
                   std::span<Vertex> output) const {
        const auto rows = palettes.size() * JOINT_FLOATS;
        if (current.size() != rows || (motion && prior.size() != rows) || output.size() != rest_.size())
            throw std::invalid_argument("Mismatched skinning reference streams");
        for (std::size_t i = 0; i < rest_.size(); ++i) {
            const auto& src = rest_[i];
            const auto& f = influences_[i];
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
    std::vector<Box> boxes;
    struct Actor {
        std::uint32_t base{}, joints{}; // Palette rows.
        std::uint32_t first{}, count{}; // Vertices from the start of the tail.
        const void* identity{};
        std::uint64_t born{};
        bool alive{}, shown{true}, reshaped{};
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

    void record(std::uint32_t first, std::uint32_t count) {
        if (log.size() == LOG) {
            logFloor = log.front().layout;
            log.erase(log.begin());
        }
        log.push_back({layout_, first, count});
    }
    // Validate everything, then write. The actor's vertices lie inside rest_.
    std::size_t place(const SkinActor& a) {
        if (!a.joints || a.joints > MAX_JOINTS)
            throw std::invalid_argument("Invalid skinning joint count");
        std::vector<SkinInfluence> packed(a.rest.size());
        for (std::size_t i = 0; i < a.rest.size(); ++i) {
            const auto& v = a.rest[i];
            if (!finite(v.position) || !finite(v.normal) || !finite(v.uv) || !finite(v.tangent) || !finite(v.color))
                throw std::invalid_argument("Non-finite skinning rest vertex");
            const auto& w = a.weights[i];
            float sum = 0;
            for (std::size_t j = 0; j < 8; ++j) {
                if (w.weights[j] == 0)
                    continue;
                if (!(w.weights[j] > 0) || !std::isfinite(w.weights[j]) || w.joints[j] >= a.joints)
                    throw std::invalid_argument("Invalid skinning influence");
                sum += w.weights[j];
            }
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
        const auto first = a.firstVertex - firstVertex_;
        const Box none{glm::vec3(std::numeric_limits<float>::max()), glm::vec3(-std::numeric_limits<float>::max())};
        std::fill_n(boxes.begin() + base, a.joints, none);
        std::fill_n(palettes.begin() + base, a.joints, glm::mat4(1));
        for (std::size_t i = 0; i < a.rest.size(); ++i) {
            auto& f = packed[i];
            for (std::size_t j = 0; j < 8; ++j) {
                f.joints[j] += base;
                if (f.weights[j] > 0) {
                    auto& box = boxes[f.joints[j]];
                    box.minimum = glm::min(box.minimum, a.rest[i].position);
                    box.maximum = glm::max(box.maximum, a.rest[i].position);
                }
            }
            rest_[first + i] = a.rest[i];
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

// Per-device GPU skinning state, owned by one pipeline. plan() packs a frame
// against the last successful submission and committed() adopts it after the
// device submits. Without a commit, e.g. after a failed submission, the next
// plan repeats the dispatch against the same prior pose.
class SkinHistory {
  public:
    struct Plan {
        bool dispatch = false;          // record a dispatch and a vertex copy for each run
        std::span<const float> current; // joints() * JOINT_FLOATS rows
        std::span<const float> prior;   // same size for palette motion, else empty
        bool readPosed = false;         // every run uses its last submitted position in place of prior rows
        std::span<const SkinRun> runs;  // what to pose, never empty with dispatch
        std::size_t kept = 0;           // so many runs at the front use their last submitted position
    };

    // Throws std::invalid_argument when `job` does not describe `setup`.
    // Rows stay valid until the next plan(). With `need` only the vertices that it names are
    // posed. The others keep an old pose, so nothing may read them.
    [[nodiscard]] Plan plan(const Skinning& setup, const SkinProfile& job, bool reset, bool retained = false,
                            const SkinNeed* need = nullptr) {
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
        bool readPosed = retained && primed && !reset && pending == Pending::none;
        pending = Pending::none;
        if (!job.count || !size)
            return {};
        setup.runs(runs);
        if (runs.empty()) // Everybody is hidden. Whoever is shown again starts without motion.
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
        if (runs.empty()) // Nobody looks. The pose still counts as the last one of the next frame.
            return {};
        if (!job.motion)
            return {true, next, {}, false, runs};
        const auto earlier = primed && !reset ? std::span<const float>(last) : std::span<const float>(next);
        if (!readPosed)
            return {true, next, earlier, false, runs};
        // What the last frame posed is still in the output. The rest takes its last place from the rows.
        runs.clear();
        SkinNeed::split(wanted, held, &runs, nullptr);
        const auto kept = runs.size();
        SkinNeed::split(wanted, held, nullptr, &runs);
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
    std::vector<SkinRun> held; // What the output has of the last committed pose.
    std::uint64_t revision{}, pendingRevision{}, layout{}, pendingLayout{};
    Pending pending = Pending::none;
    bool primed{}, settled{}, more{}; // `more` adds vertices to a pose that stays.
};
} // namespace engine::render
