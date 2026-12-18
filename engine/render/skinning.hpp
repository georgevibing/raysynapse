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
    std::uint32_t count{}, joints{}, motion{}, reserved{};
};
static_assert(sizeof(SkinProfile) == 16);

// Immutable rest/influence payload for the whole contiguous deformation tail
// of one scene, plus mutable per-actor palettes. Pipelines borrow this object
// through Quality::skinning and read the palettes during each draw. Mutate
// palettes only between draws, on the render thread.
class Skinning {
  public:
    static constexpr std::size_t MAX_VERTICES = 65535u * 128u; // one dispatch dimension
    static constexpr std::size_t MAX_JOINTS = 1u << 16;        // across all actors
    static constexpr std::size_t JOINT_FLOATS = 12;            // three float4 per joint
    struct Box {
        glm::vec3 minimum{0}, maximum{0};
    };

    // Throws std::invalid_argument for an invalid or non-tail setup.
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
        std::size_t vertex = first, joint = 0, widest = 0;
        for (const auto& a : actors) {
            if (a.firstVertex != vertex || a.rest.empty() || a.weights.size() != a.rest.size() ||
                a.rest.size() > scene.vertices.size() - vertex)
                throw std::invalid_argument("Skinned actors must fill the deformation tail contiguously");
            if (!a.joints || a.joints > MAX_JOINTS - joint)
                throw std::invalid_argument("Invalid skinning joint count");
            vertex += a.rest.size();
            joint += a.joints;
            widest = std::max<std::size_t>(widest, a.joints);
        }
        if (vertex != scene.vertices.size())
            throw std::invalid_argument("Skinned actors must end at the last scene vertex");
        rest_.reserve(vertex - first);
        influences_.reserve(vertex - first);
        boxes.assign(joint, Box{glm::vec3(std::numeric_limits<float>::max()),
                                glm::vec3(-std::numeric_limits<float>::max())});
        bases.reserve(actors.size() + 1);
        vertexBases.reserve(actors.size() + 1);
        identities.reserve(actors.size());
        std::uint32_t base = 0;
        for (const auto& a : actors) {
            identities.push_back(a.identity);
            bases.push_back(base);
            vertexBases.push_back(static_cast<std::uint32_t>(rest_.size()));
            for (std::size_t i = 0; i < a.rest.size(); ++i) {
                const auto& v = a.rest[i];
                if (!finite(v.position) || !finite(v.normal) || !finite(v.uv) || !finite(v.tangent) ||
                    !finite(v.color))
                    throw std::invalid_argument("Non-finite skinning rest vertex");
                const auto& w = a.weights[i];
                SkinInfluence packed{};
                float sum = 0;
                for (std::size_t j = 0; j < 8; ++j) {
                    packed.joints[j] = base;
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
                        packed.joints[j] = base + w.joints[j];
                        packed.weights[j] = w.weights[j] / sum;
                        auto& box = boxes[packed.joints[j]];
                        box.minimum = glm::min(box.minimum, v.position);
                        box.maximum = glm::max(box.maximum, v.position);
                    }
                rest_.push_back(v);
                influences_.push_back(packed);
            }
            base += a.joints;
        }
        bases.push_back(base);
        vertexBases.push_back(static_cast<std::uint32_t>(rest_.size()));
        palettes.assign(joint, glm::mat4(1));
        scratch.resize(widest);
    }
    // Pipelines keep the address. Hold it in place, e.g. std::optional::emplace.
    Skinning(const Skinning&) = delete;
    Skinning& operator=(const Skinning&) = delete;

    // The device must be created for the same scene and unchanged tail layout.
    void associate(const Scene& scene) const {
        if (&scene != owner || scene.deform.firstVertex != firstVertex_ ||
            scene.deform.firstDraw != firstDraw_ || scene.draws.size() != draws_ ||
            scene.vertices.size() != std::size_t(firstVertex_) + rest_.size())
            throw std::invalid_argument("Skinning setup belongs to a different scene or tail");
    }

    [[nodiscard]] std::size_t actors() const { return bases.size() - 1; }
    [[nodiscard]] std::uint32_t firstVertex() const { return firstVertex_; }
    [[nodiscard]] std::size_t vertices() const { return rest_.size(); }
    [[nodiscard]] std::size_t joints() const { return palettes.size(); }
    [[nodiscard]] std::size_t joints(std::size_t actor) const {
        return bases.at(actor + 1) - bases.at(actor);
    }
    [[nodiscard]] std::size_t vertices(std::size_t actor) const {
        return vertexBases.at(actor + 1) - vertexBases.at(actor);
    }
    [[nodiscard]] std::span<const Vertex> rest() const { return rest_; }
    [[nodiscard]] std::span<const SkinInfluence> influences() const { return influences_; }
    [[nodiscard]] std::span<const glm::mat4> palette(std::size_t actor) const {
        return std::span(palettes).subspan(bases.at(actor), joints(actor));
    }
    [[nodiscard]] const void* identity(std::size_t actor) const { return identities.at(actor); }
    // Advances only when a palette's bytes change. Devices skip unchanged poses.
    [[nodiscard]] std::uint64_t revision() const { return revision_; }

    // Fill receives scratch storage with joints(actor) matrices and returns
    // success. Finite results replace the live palette atomically. On failure
    // the previous palette stays resident and the call returns false. A
    // byte-identical pose succeeds without advancing revision(). Signed zeros
    // count as different bytes.
    template <class Fill> [[nodiscard]] bool writePalette(std::size_t actor, Fill&& fill) {
        if (actor >= actors())
            return false;
        const auto out = std::span(scratch).first(joints(actor));
        if (!fill(out))
            return false;
        for (const auto& m : out)
            if (!finite(m))
                return false;
        const auto live = std::span(palettes).subspan(bases[actor], out.size());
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
            const auto& box = boxes[bases[actor] + j];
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
    std::vector<std::uint32_t> bases, vertexBases;
    std::vector<const void*> identities;
    std::vector<glm::mat4> palettes, scratch;
    std::uint64_t revision_{};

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
        bool dispatch = false;          // record the dispatch and vertex copy
        std::span<const float> current; // joints() * JOINT_FLOATS rows
        std::span<const float> prior;   // same size with motion, else empty
    };

    // Throws std::invalid_argument when `job` does not describe `setup`.
    // Rows stay valid until the next plan().
    [[nodiscard]] Plan plan(const Skinning& setup, const SkinProfile& job, bool reset) {
        if (job.count != setup.vertices() || job.joints != setup.joints() || job.motion > 1)
            throw std::invalid_argument("Invalid skinning frame");
        const auto size = setup.joints() * Skinning::JOINT_FLOATS;
        if (owner != &setup || last.size() != size) {
            *this = {};
            owner = &setup;
            last.assign(size, 0.f);
            next.assign(size, 0.f);
        }
        pending = Pending::none;
        // The vertex stream still holds the last committed RGBA result.
        if (settled && !job.motion && setup.revision() == revision)
            return {};
        setup.pack(next);
        settled = false; // an uncommitted dispatch may still have executed
        pending = job.motion ? Pending::motion : Pending::still;
        pendingRevision = setup.revision();
        if (!job.motion)
            return {true, next, {}};
        return {true, next, primed && !reset ? std::span<const float>(last) : std::span<const float>(next)};
    }

    // Call after the frame that used the last plan() was submitted.
    void committed() {
        if (pending == Pending::none)
            return;
        std::swap(last, next);
        revision = pendingRevision;
        primed = true;
        settled = pending == Pending::still;
        pending = Pending::none;
    }

  private:
    enum class Pending : std::uint8_t { none, still, motion };
    const Skinning* owner{};
    std::vector<float> last, next; // committed pose, planned pose
    std::uint64_t revision{}, pendingRevision{};
    Pending pending = Pending::none;
    bool primed{}, settled{};
};
} // namespace engine::render
