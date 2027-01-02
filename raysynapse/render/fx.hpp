#pragma once

#include "billboard.hpp"
#include "camera.hpp"
#include "scene.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace raysynapse::render::fx {

// Indexed triangle geometry compatible with raysynapse::render::Scene and Draw.
// Caller supplies the target node and material slots.
struct Geometry {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    glm::vec3 minimum{0};
    glm::vec3 maximum{0};
    std::uint32_t material = 0;
    std::uint32_t node = 0;

    [[nodiscard]] bool empty() const noexcept { return indices.empty(); }

    [[nodiscard]] Draw draw(std::uint32_t firstIndex = 0) const noexcept {
        return {node, material, firstIndex, static_cast<std::uint32_t>(indices.size()), minimum, maximum};
    }
};

// Oriented projection volume for mesh decals.
// Local +X (right) maps to +U, local +Y (up) maps to +V, and local +Z (normal)
// faces outward from the receiving surface (projection travels along -normal).
struct DecalBox {
    glm::vec3 center{0};
    glm::vec3 right{1, 0, 0};
    glm::vec3 up{0, 1, 0};
    glm::vec3 normal{0, 0, 1};
    glm::vec3 halfExtent{.5f, .5f, .25f};

    [[nodiscard]] static DecalBox fromNormal(glm::vec3 boxCenter, glm::vec3 outwardNormal,
                                             glm::vec3 boxHalfExtent, glm::vec3 preferredUp = {0, 1, 0},
                                             float rollRadians = 0.f) {
        if (!std::isfinite(rollRadians))
            throw std::invalid_argument("Invalid decal roll angle");
        const auto basis = Billboard::facing(outwardNormal, preferredUp);
        const float c = std::cos(rollRadians);
        const float s = std::sin(rollRadians);
        const glm::vec3 r = basis.right * c + basis.up * s;
        const glm::vec3 u = -basis.right * s + basis.up * c;
        return {boxCenter, r, u, basis.normal, boxHalfExtent};
    }
};

struct DecalSpec {
    DecalBox box{};
    float surfaceOffset = 0.002f; // Offset along surface normal to reduce z-fighting.
    float minNormalDot = 0.2f;    // Reject triangles with dot(triNormal, box.normal) < minNormalDot.
    glm::vec2 uvMin{0, 0};
    glm::vec2 uvMax{1, 1};
    glm::vec4 tint{1, 1, 1, 1};
    float edgeFade = 0.f; // Optional depth-boundary alpha fade in [0, 0.5].
    bool multiplySourceColor = false;
    std::uint32_t material = 0;
    std::uint32_t node = 0;
};

struct DecalBudget {
    std::uint32_t maxInputTriangles = 65536;
    std::uint32_t maxOutputVertices = 16384;
    std::uint32_t maxOutputIndices = 32768;
    float maxSurfaceOffset = 0.1f;
};

struct EmitterSpec {
    glm::vec3 origin{0};
    glm::vec3 spawnExtent{0};
    glm::vec3 velocityMin{0, 1, 0};
    glm::vec3 velocityMax{0, 2, 0};
    glm::vec3 gravity{0, -9.81f, 0};
    glm::vec3 wind{0, 0, 0};
    float drag = 0.f; // Linear drag (1/s); 0 uses exact constant-acceleration kinematics.
    float emitRate = 20.f;
    std::uint32_t burstCount = 0;
    float duration = 0.f; // 0 = continuous emission; > 0 stops spawning at duration.
    float minLifetime = 0.5f;
    float maxLifetime = 1.5f;
    glm::vec2 startSize{.05f, .05f}; // Full quad width and height at birth.
    glm::vec2 endSize{.01f, .01f};   // Full quad width and height at expiry.
    float sizeVariation = 0.f;       // Uniform per-particle scale jitter in [0, 1).
    glm::vec4 startColor{1, 1, 1, 1};
    glm::vec4 endColor{1, 1, 1, 0};
    float minRotation = 0.f;
    float maxRotation = 0.f;
    float minAngularVelocity = 0.f;
    float maxAngularVelocity = 0.f;
    glm::vec2 uvMin{0, 0};
    glm::vec2 uvMax{1, 1};
    std::uint64_t seed = 1;
    std::uint32_t material = 0;
    std::uint32_t node = 0;
};

struct ParticleBudget {
    std::uint32_t maxParticles = 4096;
    std::uint32_t maxOutputVertices = 16384;
    std::uint32_t maxOutputIndices = 24576;
};

struct ParticleView {
    glm::vec3 eye{0, 0, 1};
    glm::vec3 forward{0, 0, -1};
    glm::vec3 up{0, 1, 0};
    bool spherical = true;
    bool sortBackToFront = true;

    [[nodiscard]] static ParticleView fromCamera(const Perspective& camera, bool spherical = true,
                                                 bool sortBackToFront = true) {
        return {camera.eye, camera.forward, camera.up, spherical, sortBackToFront};
    }
};

struct ParticleSample {
    std::uint64_t id = 0;
    float age = 0.f;
    float lifetime = 0.f;
    glm::vec3 position{0};
    glm::vec3 velocity{0};
    glm::vec2 size{0};
    float rotation = 0.f;
    glm::vec4 color{1};
};

namespace detail {

[[nodiscard]] inline bool finite(float v) noexcept {
    return std::isfinite(v);
}
[[nodiscard]] inline bool finite(glm::vec2 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y);
}
[[nodiscard]] inline bool finite(glm::vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
[[nodiscard]] inline bool finite(glm::vec4 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
}
[[nodiscard]] inline bool finite(const glm::mat4& m) noexcept {
    for (int i = 0; i < 4; ++i)
        if (!finite(m[i]))
            return false;
    return true;
}

[[nodiscard]] inline std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

// Portable uniform float in [0, 1) using the top 24 bits of a 64-bit hash.
[[nodiscard]] inline float hash01(std::uint64_t seed, std::uint64_t id, std::uint32_t channel) noexcept {
    const std::uint64_t h = splitmix64(seed ^ splitmix64(id * 0x9e3779b97f4a7c15ull + channel));
    return static_cast<float>(h >> 40) * (1.f / 16777216.f);
}

[[nodiscard]] inline float hashRange(std::uint64_t seed, std::uint64_t id, std::uint32_t channel, float lo,
                                     float hi) noexcept {
    return lo + (hi - lo) * hash01(seed, id, channel);
}

inline void expandBounds(Geometry& dst, glm::vec3 p, bool& hasBounds) noexcept {
    if (!hasBounds) {
        dst.minimum = p;
        dst.maximum = p;
        hasBounds = true;
    } else {
        dst.minimum = glm::min(dst.minimum, p);
        dst.maximum = glm::max(dst.maximum, p);
    }
}

inline void validateColor(glm::vec4 c, const char* message) {
    if (!finite(c) || glm::any(glm::lessThan(c, glm::vec4(0))) || glm::any(glm::greaterThan(c, glm::vec4(1))))
        throw std::invalid_argument(message);
}

inline void validateBatch(const Geometry& dst, std::uint32_t node, std::uint32_t material) {
    if (!dst.empty() && (node != dst.node || material != dst.material))
        throw std::invalid_argument("A batch must share one node and material");
}

// Appending may reallocate either vector and invalidate the source mid-operation.
template <class T> bool aliases(const std::vector<T>& dst, std::span<const T> src) {
    const std::less<const T*> before;
    return !dst.empty() && !src.empty() && before(src.data(), dst.data() + dst.size()) &&
           before(dst.data(), src.data() + src.size());
}

inline void validateDecal(const DecalSpec& spec, const DecalBudget& budget, glm::vec3& right, glm::vec3& up,
                          glm::vec3& normal) {
    if (!budget.maxInputTriangles || !budget.maxOutputVertices || budget.maxOutputIndices < 3 ||
        !finite(budget.maxSurfaceOffset) || budget.maxSurfaceOffset < 0.f)
        throw std::invalid_argument("Invalid decal budget");

    const auto& b = spec.box;
    if (!finite(b.center) || !finite(b.right) || !finite(b.up) || !finite(b.normal) ||
        !finite(b.halfExtent) || !(b.halfExtent.x > 0.f && b.halfExtent.y > 0.f && b.halfExtent.z > 0.f))
        throw std::invalid_argument("Invalid decal box");

    const float rr = glm::dot(b.right, b.right);
    const float uu = glm::dot(b.up, b.up);
    const float nn = glm::dot(b.normal, b.normal);
    if (std::abs(rr - 1.f) > 1e-3f || std::abs(uu - 1.f) > 1e-3f || std::abs(nn - 1.f) > 1e-3f)
        throw std::invalid_argument("Decal box basis vectors must be unit length");

    right = b.right * glm::inversesqrt(rr);
    up = b.up * glm::inversesqrt(uu);
    normal = b.normal * glm::inversesqrt(nn);
    if (std::abs(glm::dot(right, up)) > 1e-3f || std::abs(glm::dot(right, normal)) > 1e-3f ||
        std::abs(glm::dot(up, normal)) > 1e-3f || glm::dot(glm::cross(right, up), normal) < 0.99f)
        throw std::invalid_argument("Decal box basis must be orthonormal and right-handed");

    // Re-orthogonalize slightly to eliminate float drift within tolerance.
    up = glm::normalize(up - right * glm::dot(up, right));
    normal = glm::normalize(glm::cross(right, up));

    const float offsetLimit = (std::min)(budget.maxSurfaceOffset, b.halfExtent.z);
    if (!finite(spec.surfaceOffset) || spec.surfaceOffset < 0.f || spec.surfaceOffset > offsetLimit)
        throw std::invalid_argument("Decal surface offset out of bounds");
    if (!finite(spec.minNormalDot) || spec.minNormalDot < 0.f || spec.minNormalDot > 1.f)
        throw std::invalid_argument("Invalid decal normal acceptance threshold");
    if (!finite(spec.uvMin) || !finite(spec.uvMax))
        throw std::invalid_argument("Invalid decal UV range");
    validateColor(spec.tint, "Invalid decal tint");
    if (!finite(spec.edgeFade) || spec.edgeFade < 0.f || spec.edgeFade > 0.5f)
        throw std::invalid_argument("Invalid decal edge fade");
}

struct ClipVertex {
    glm::vec3 local;
    glm::vec3 world;
    glm::vec3 normal;
    glm::vec4 color;
};

// Carry barycentrics only when a caller wants to follow the receiver after clipping.
struct BoundClipVertex : ClipVertex {
    glm::vec3 weights{};
};

template <class V>
[[nodiscard]] inline V lerpClip(const V& a, const V& b, float t) noexcept {
    V v{};
    v.local = glm::mix(a.local, b.local, t);
    v.world = glm::mix(a.world, b.world, t);
    v.normal = glm::mix(a.normal, b.normal, t);
    v.color = glm::mix(a.color, b.color, t);
    if constexpr (std::is_same_v<V, BoundClipVertex>)
        v.weights = glm::mix(a.weights, b.weights, t);
    return v;
}

template <class V>
inline std::size_t clipPolygonAgainstPlane(const std::array<V, 12>& in, std::size_t inCount,
                                           std::array<V, 12>& out, int axis, float sign,
                                           float limit = 1.f) noexcept {
    // Internal fade edges share one strict boundary so neighbouring
    // bands cannot overlap. Allow roundoff on the outer box planes.
    const float eps = limit == 1.f ? 1e-6f : 0.f;
    if (inCount < 3)
        return 0;
    std::size_t outCount = 0;
    const auto dist = [axis, sign, limit](const V& v) noexcept {
        return limit - sign * v.local[axis];
    };
    V prev = in[inCount - 1];
    float prevD = dist(prev);
    bool prevIn = prevD >= -eps;

    for (std::size_t i = 0; i < inCount; ++i) {
        const V& curr = in[i];
        const float currD = dist(curr);
        const bool currIn = currD >= -eps;

        if (currIn != prevIn) {
            // Traverse a shared edge in the same direction from either triangle.
            const float inD = currIn ? currD : prevD;
            const float outD = currIn ? prevD : currD;
            const float t = std::clamp(inD / (inD - outD), 0.f, 1.f);
            if (outCount < out.size())
                out[outCount++] = currIn ? lerpClip(curr, prev, t) : lerpClip(prev, curr, t);
        }
        if (currIn && outCount < out.size())
            out[outCount++] = curr;

        prev = curr;
        prevD = currD;
        prevIn = currIn;
    }
    return outCount;
}

[[nodiscard]] inline glm::vec4 computeTangent(glm::vec3 n, glm::vec3 refRight, glm::vec3 refUp,
                                              glm::vec2 uvMin, glm::vec2 uvMax) noexcept {
    glm::vec3 dirU = uvMax.x < uvMin.x ? -refRight : refRight;
    glm::vec3 dirV = uvMax.y < uvMin.y ? -refUp : refUp;
    glm::vec3 t = dirU - n * glm::dot(n, dirU);
    float t2 = glm::dot(t, t);
    if (!(t2 > 1e-12f)) {
        t = glm::cross(dirV, n);
        t2 = glm::dot(t, t);
        if (!(t2 > 1e-12f)) {
            const glm::vec3 fallback = std::abs(n.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
            t = glm::cross(fallback, n);
            t2 = glm::dot(t, t);
        }
    }
    t *= glm::inversesqrt(t2);
    glm::vec3 b = dirV - n * glm::dot(n, dirV);
    const float w = glm::dot(glm::cross(n, t), b) < 0.f ? -1.f : 1.f;
    return glm::vec4(t, w);
}

inline void validateEmitter(const EmitterSpec& spec, const ParticleBudget& budget) {
    if (!budget.maxParticles || budget.maxOutputVertices < 4 || budget.maxOutputIndices < 6)
        throw std::invalid_argument("Invalid particle budget");
    if (!finite(spec.origin) || !finite(spec.spawnExtent) ||
        glm::any(glm::lessThan(spec.spawnExtent, glm::vec3(0))))
        throw std::invalid_argument("Invalid emitter origin or spawn extent");
    if (!finite(spec.velocityMin) || !finite(spec.velocityMax) ||
        glm::any(glm::greaterThan(spec.velocityMin, spec.velocityMax)))
        throw std::invalid_argument("Invalid emitter velocity range");
    if (!finite(spec.gravity) || !finite(spec.wind) || !finite(spec.drag) || spec.drag < 0.f)
        throw std::invalid_argument("Invalid emitter forces or drag");
    if (!finite(spec.emitRate) || spec.emitRate < 0.f || !finite(spec.duration) || spec.duration < 0.f)
        throw std::invalid_argument("Invalid emitter rate or duration");
    if (!finite(spec.minLifetime) || !finite(spec.maxLifetime) || !(spec.minLifetime > 0.f) ||
        spec.minLifetime > spec.maxLifetime)
        throw std::invalid_argument("Invalid emitter lifetime range");
    if (!finite(spec.startSize) || !finite(spec.endSize) ||
        glm::any(glm::lessThan(spec.startSize, glm::vec2(0))) ||
        glm::any(glm::lessThan(spec.endSize, glm::vec2(0))) ||
        (spec.startSize.x == 0.f && spec.endSize.x == 0.f) ||
        (spec.startSize.y == 0.f && spec.endSize.y == 0.f))
        throw std::invalid_argument("Invalid emitter particle sizes");
    if (!finite(spec.sizeVariation) || spec.sizeVariation < 0.f || spec.sizeVariation >= 1.f)
        throw std::invalid_argument("Invalid emitter size variation");
    validateColor(spec.startColor, "Invalid emitter start color");
    validateColor(spec.endColor, "Invalid emitter end color");
    if (!finite(spec.minRotation) || !finite(spec.maxRotation) || spec.minRotation > spec.maxRotation ||
        !finite(spec.minAngularVelocity) || !finite(spec.maxAngularVelocity) ||
        spec.minAngularVelocity > spec.maxAngularVelocity)
        throw std::invalid_argument("Invalid emitter rotation range");
    if (!finite(spec.uvMin) || !finite(spec.uvMax))
        throw std::invalid_argument("Invalid emitter UV range");
}

inline void validateParticleView(const ParticleView& view, glm::vec3& forwardUnit) {
    if (!finite(view.eye) || !finite(view.forward) || !finite(view.up))
        throw std::invalid_argument("Invalid particle view");
    const float f2 = glm::dot(view.forward, view.forward);
    const float u2 = glm::dot(view.up, view.up);
    if (!(f2 > 1e-12f) || !(u2 > 1e-12f) || !finite(f2) || !finite(u2))
        throw std::invalid_argument("Degenerate particle view direction");
    forwardUnit = view.forward * glm::inversesqrt(f2);
}

[[nodiscard]] inline ParticleSample sampleParticle(const EmitterSpec& spec, std::uint64_t id, float age,
                                                   float lifetime) noexcept {
    const glm::vec3 spawnOffset{
        hashRange(spec.seed, id, 1u, -spec.spawnExtent.x, spec.spawnExtent.x),
        hashRange(spec.seed, id, 2u, -spec.spawnExtent.y, spec.spawnExtent.y),
        hashRange(spec.seed, id, 3u, -spec.spawnExtent.z, spec.spawnExtent.z),
    };
    const glm::vec3 p0 = spec.origin + spawnOffset;
    const glm::vec3 v0{
        hashRange(spec.seed, id, 4u, spec.velocityMin.x, spec.velocityMax.x),
        hashRange(spec.seed, id, 5u, spec.velocityMin.y, spec.velocityMax.y),
        hashRange(spec.seed, id, 6u, spec.velocityMin.z, spec.velocityMax.z),
    };
    const glm::vec3 accel = spec.gravity + spec.wind;

    glm::vec3 pos;
    glm::vec3 vel;
    if (spec.drag == 0.f) {
        pos = p0 + v0 * age + accel * (0.5f * age * age);
        vel = v0 + accel * age;
    } else {
        const double k = static_cast<double>(spec.drag);
        const double t = static_cast<double>(age);
        // Integrate exp(-k t) once and twice, preserving the ballistic
        // limit without subtracting two enormous terminal velocities.
        const double x = k * t;
        const double delta = std::expm1(-x);
        const double s = -delta / k;
        const double q = x < 1e-4 ? t * t * (0.5 - x / 6.0 + x * x / 24.0) : (t - s) / k;
        vel = glm::vec3(glm::dvec3(v0) * (1.0 + delta) + glm::dvec3(accel) * s);
        pos = glm::vec3(glm::dvec3(p0) + glm::dvec3(v0) * s + glm::dvec3(accel) * q);
    }

    const float u = std::clamp(age / lifetime, 0.f, 1.f);
    const float scale = 1.f + hashRange(spec.seed, id, 7u, -spec.sizeVariation, spec.sizeVariation);
    const glm::vec2 size = glm::mix(spec.startSize, spec.endSize, u) * scale;
    const float rot0 = hashRange(spec.seed, id, 8u, spec.minRotation, spec.maxRotation);
    const float angVel = hashRange(spec.seed, id, 9u, spec.minAngularVelocity, spec.maxAngularVelocity);
    const float rotation = rot0 + angVel * age;
    const glm::vec4 color = glm::mix(spec.startColor, spec.endColor, u);

    return {id, age, lifetime, pos, vel, size, rotation, color};
}

template <class Binding>
inline std::uint32_t emitDecal(Geometry& dst, std::span<const Vertex> vertices,
                               std::span<const std::uint32_t> indices, const DecalSpec& spec,
                               const glm::mat4& sourceWorld, const DecalBudget& budget, Binding binding) {
    constexpr bool track = !std::is_same_v<Binding, std::nullptr_t>;
    using Corner = std::conditional_t<track, BoundClipVertex, ClipVertex>;
    glm::vec3 boxRight, boxUp, boxNormal;
    detail::validateDecal(spec, budget, boxRight, boxUp, boxNormal);

    if (indices.size() % 3 != 0)
        throw std::invalid_argument("Decal source index count must be a multiple of 3");
    const std::size_t triCount = indices.size() / 3;
    if (triCount > budget.maxInputTriangles)
        throw std::invalid_argument("Decal source exceeds input triangle budget");
    detail::validateBatch(dst, spec.node, spec.material);
    if (detail::aliases(dst.vertices, vertices) || detail::aliases(dst.indices, indices))
        throw std::invalid_argument("Decal source must be separate from the destination");
    if (!detail::finite(sourceWorld) || sourceWorld[0].w != 0 || sourceWorld[1].w != 0 ||
        sourceWorld[2].w != 0 || sourceWorld[3].w != 1)
        throw std::invalid_argument("Expected an affine decal source transform");

    const glm::mat3 linear(sourceWorld);
    const float det = glm::determinant(linear);
    if (!detail::finite(det) || std::abs(det) <= 1e-18f)
        throw std::invalid_argument("Non-invertible decal source world transform");
    const glm::mat3 normalMatrix = glm::transpose(glm::inverse(linear));
    const bool flipWinding = det < 0.f;

    const auto origVerts = dst.vertices.size();
    const auto origIndices = dst.indices.size();
    const glm::vec3 origMin = dst.minimum;
    const glm::vec3 origMax = dst.maximum;
    const std::uint32_t origMaterial = dst.material;
    const std::uint32_t origNode = dst.node;
    bool hasBounds = !dst.empty();

    const auto rollback = [&]() noexcept {
        dst.vertices.resize(origVerts);
        dst.indices.resize(origIndices);
        dst.minimum = origMin;
        dst.maximum = origMax;
        dst.material = origMaterial;
        dst.node = origNode;
    };

    const glm::vec3 invHalf = 1.f / spec.box.halfExtent;
    const std::size_t maxVerts =
        (std::min)(static_cast<std::size_t>(budget.maxOutputVertices), static_cast<std::size_t>(INT32_MAX));
    const std::size_t maxIdx =
        (std::min)(static_cast<std::size_t>(budget.maxOutputIndices), static_cast<std::size_t>(INT32_MAX));

    std::uint32_t emittedTriangles = 0;
    std::array<Corner, 12> bufA{};
    std::array<Corner, 12> bufB{}, band{};

    try {
        for (std::size_t t = 0; t < triCount; ++t) {
            std::uint32_t i0 = indices[t * 3 + 0];
            std::uint32_t i1 = indices[t * 3 + 1];
            std::uint32_t i2 = indices[t * 3 + 2];
            if (flipWinding)
                std::swap(i1, i2);
            if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size())
                throw std::invalid_argument("Decal source vertex index out of range");

            const std::array<const Vertex*, 3> src{&vertices[i0], &vertices[i1], &vertices[i2]};
            for (const Vertex* v : src)
                if (!detail::finite(v->position) || !detail::finite(v->normal) || !detail::finite(v->color))
                    throw std::invalid_argument("Non-finite decal source vertex");

            for (std::size_t k = 0; k < 3; ++k) {
                const glm::vec3 wp = glm::vec3(sourceWorld * glm::vec4(src[k]->position, 1.f));
                const glm::vec3 d = wp - spec.box.center;
                const glm::vec3 lp{glm::dot(d, boxRight) * invHalf.x, glm::dot(d, boxUp) * invHalf.y,
                                   glm::dot(d, boxNormal) * invHalf.z};
                glm::vec3 wn = normalMatrix * src[k]->normal;
                const float wn2 = glm::dot(wn, wn);
                if (!detail::finite(lp) || !detail::finite(wn2))
                    throw std::invalid_argument("Decal vertex exceeds numeric limits");
                if (spec.multiplySourceColor)
                    detail::validateColor(src[k]->color, "Invalid source tint");
                wn = wn2 > 1e-20f ? wn * glm::inversesqrt(wn2) : glm::vec3(0);
                static_cast<ClipVertex&>(bufA[k]) = {lp, wp, wn, src[k]->color};
                if constexpr (track) {
                    bufA[k].weights = glm::vec3(0);
                    bufA[k].weights[static_cast<int>(k)] = 1.f;
                }
            }

            const glm::vec3 crossN = glm::cross(bufA[1].world - bufA[0].world, bufA[2].world - bufA[0].world);
            const float area2 = glm::dot(crossN, crossN);
            if (!detail::finite(area2))
                throw std::invalid_argument("Decal face exceeds numeric limits");
            if (area2 <= 1e-20f)
                continue;
            const glm::vec3 geomNormal = crossN * glm::inversesqrt(area2);

            // Reject wrong-facing and grazing triangles beyond the threshold.
            const float facing = glm::dot(geomNormal, boxNormal);
            if (facing <= 0.f || facing < spec.minNormalDot)
                continue;

            // On a tilted receiver, +U is the change in position *at fixed V*,
            // not the orthogonal projection of the box X axis. Intersect the
            // face with each constant-coordinate plane before smoothing.
            const auto tangentU = glm::cross(boxUp, geomNormal);
            const auto tangentV = glm::cross(geomNormal, boxRight);

            // Fast AABB reject in normalized decal space [-1, 1]^3.
            const glm::vec3 triMin = glm::min(bufA[0].local, glm::min(bufA[1].local, bufA[2].local));
            const glm::vec3 triMax = glm::max(bufA[0].local, glm::max(bufA[1].local, bufA[2].local));
            if (triMax.x < -1.f - 1e-6f || triMin.x > 1.f + 1e-6f || triMax.y < -1.f - 1e-6f ||
                triMin.y > 1.f + 1e-6f || triMax.z < -1.f - 1e-6f || triMin.z > 1.f + 1e-6f)
                continue;

            std::size_t count = 3;
            count = detail::clipPolygonAgainstPlane(bufA, count, bufB, 0, -1.f); // x >= -1
            count = detail::clipPolygonAgainstPlane(bufB, count, bufA, 0, 1.f);  // x <= +1
            count = detail::clipPolygonAgainstPlane(bufA, count, bufB, 1, -1.f); // y >= -1
            count = detail::clipPolygonAgainstPlane(bufB, count, bufA, 1, 1.f);  // y <= +1
            if (count < 3)
                continue;

            // Add vertices along the inner fade edges. Clipping only at +/-1
            // could leave every vertex transparent even where the box centre
            // intersects the triangle.
            const auto emitBand = [&](float low, float high) {
                auto bandSize = detail::clipPolygonAgainstPlane(bufA, count, bufB, 2, -1.f, -low);
                bandSize = detail::clipPolygonAgainstPlane(bufB, bandSize, band, 2, 1.f, high);
                if (bandSize < 3)
                    return;
                // Deduplicate near-coincident boundary vertices.
                std::size_t uniqueCount = 0;
                for (std::size_t i = 0; i < bandSize; ++i) {
                    const auto& cand = band[i];
                    if (uniqueCount > 0) {
                        const glm::vec3 diff = cand.world - bufB[uniqueCount - 1].world;
                        if (glm::dot(diff, diff) <= 1e-12f)
                            continue;
                    }
                    bufB[uniqueCount++] = cand;
                }
                while (uniqueCount >= 2) {
                    const glm::vec3 diff = bufB[uniqueCount - 1].world - bufB[0].world;
                    if (glm::dot(diff, diff) <= 1e-12f)
                        --uniqueCount;
                    else
                        break;
                }
                if (uniqueCount < 3)
                    return;

                // Count non-degenerate fan triangles before committing vertices.
                std::uint32_t validFanTris = 0;
                for (std::size_t i = 1; i + 1 < uniqueCount; ++i) {
                    const glm::vec3 c =
                        glm::cross(bufB[i].world - bufB[0].world, bufB[i + 1].world - bufB[0].world);
                    if (glm::dot(c, c) > 1e-20f)
                        ++validFanTris;
                }
                if (!validFanTris)
                    return;

                if (dst.vertices.size() + uniqueCount > maxVerts ||
                    dst.indices.size() + static_cast<std::size_t>(validFanTris) * 3 > maxIdx)
                    throw std::invalid_argument("Decal output exceeds geometry budget");

                const auto baseVertex = static_cast<std::uint32_t>(dst.vertices.size());
                if constexpr (track)
                    binding(std::array{i0, i1, i2}, boxRight, boxUp,
                            std::span<const BoundClipVertex>(bufB.data(), uniqueCount));
                for (std::size_t i = 0; i < uniqueCount; ++i) {
                    const auto& cv = bufB[i];
                    glm::vec3 n = cv.normal;
                    const float n2 = glm::dot(n, n);
                    n = n2 > 1e-12f ? n * glm::inversesqrt(n2) : geomNormal;
                    if (glm::dot(n, geomNormal) < 0.f)
                        n = -n;

                    const glm::vec3 clampedLocal = glm::clamp(cv.local, glm::vec3(-1.f), glm::vec3(1.f));
                    const glm::vec2 uv01 =
                        0.5f * (glm::vec2(clampedLocal.x, clampedLocal.y) + glm::vec2(1.f));
                    const glm::vec2 uv = glm::mix(spec.uvMin, spec.uvMax, uv01);
                    const glm::vec4 tangent =
                        detail::computeTangent(n, tangentU, tangentV, spec.uvMin, spec.uvMax);

                    glm::vec4 color = spec.multiplySourceColor ? (cv.color * spec.tint) : spec.tint;
                    if (spec.edgeFade > 0.f) {
                        const float zAbs = std::abs(clampedLocal.z);
                        const float edgeStart = 1.f - spec.edgeFade;
                        if (zAbs > edgeStart) {
                            const float x = std::clamp((1.f - zAbs) / spec.edgeFade, 0.f, 1.f);
                            color.a *= x * x * (3.f - 2.f * x);
                        }
                    }

                    const glm::vec3 pos = cv.world + n * spec.surfaceOffset;
                    if (!detail::finite(pos) || !detail::finite(uv))
                        throw std::invalid_argument("Decal vertex exceeds numeric limits");
                    dst.vertices.push_back({pos, n, uv, tangent, color});
                    detail::expandBounds(dst, pos, hasBounds);
                }

                for (std::size_t i = 1; i + 1 < uniqueCount; ++i) {
                    const glm::vec3 c =
                        glm::cross(bufB[i].world - bufB[0].world, bufB[i + 1].world - bufB[0].world);
                    if (glm::dot(c, c) <= 1e-20f)
                        continue;
                    dst.indices.push_back(baseVertex);
                    dst.indices.push_back(baseVertex + static_cast<std::uint32_t>(i));
                    dst.indices.push_back(baseVertex + static_cast<std::uint32_t>(i + 1));
                    ++emittedTriangles;
                }
            };
            const float edge = 1.f - spec.edgeFade;
            if (edge < 1.f && triMin.z < -edge)
                emitBand(-1.f, -edge);
            if (edge == 1.f || (triMax.z >= -edge && triMin.z <= edge))
                emitBand(-edge, edge);
            if (edge < 1.f && triMax.z > edge)
                emitBand(edge, 1.f);
        }
    } catch (...) {
        rollback();
        throw;
    }

    dst.material = spec.material;
    dst.node = spec.node;
    return emittedTriangles;
}

} // namespace detail

// Project a mesh decal onto source triangles and append the clipped triangles
// into dst. Returns the number of emitted triangles. On validation or budget
// failure, dst is left unchanged and std::invalid_argument is thrown.
inline std::uint32_t appendDecal(Geometry& dst, std::span<const Vertex> vertices,
                                 std::span<const std::uint32_t> indices, const DecalSpec& spec,
                                 const glm::mat4& sourceWorld = glm::mat4(1),
                                 const DecalBudget& budget = {}) {
    return detail::emitDecal(dst, vertices, indices, spec, sourceWorld, budget, nullptr);
}

[[nodiscard]] inline Geometry projectDecal(std::span<const Vertex> vertices,
                                           std::span<const std::uint32_t> indices, const DecalSpec& spec,
                                           const glm::mat4& sourceWorld = glm::mat4(1),
                                           const DecalBudget& budget = {}) {
    Geometry out{};
    out.material = spec.material;
    out.node = spec.node;
    (void)appendDecal(out, vertices, indices, spec, sourceWorld, budget);
    return out;
}

[[nodiscard]] inline Geometry projectDecal(const Scene& scene, std::uint32_t drawIndex, const DecalSpec& spec,
                                           const DecalBudget& budget = {}) {
    if (drawIndex >= scene.draws.size())
        throw std::invalid_argument("Decal source draw index out of range");
    const Draw& d = scene.draws[drawIndex];
    if (d.node >= scene.nodes.size() || d.firstIndex > scene.indices.size() ||
        d.indexCount > scene.indices.size() - d.firstIndex)
        throw std::invalid_argument("Invalid decal source scene draw");
    const std::span<const std::uint32_t> slice(scene.indices.data() + d.firstIndex, d.indexCount);
    return projectDecal(scene.vertices, slice, spec, scene.nodes[d.node].world, budget);
}

// Deterministically evaluate all live particles at the given timestamp (seconds >= 0).
// Results are independent of frame rate and ordered by ascending particle ID.
[[nodiscard]] inline std::vector<ParticleSample> evaluateParticles(const EmitterSpec& spec, float time,
                                                                   const ParticleBudget& budget = {}) {
    detail::validateEmitter(spec, budget);
    if (!detail::finite(time) || time < 0.f)
        throw std::invalid_argument("Invalid particle evaluation time");

    std::vector<ParticleSample> live;
    const auto pushIfAlive = [&](std::uint64_t id, double spawnTime) {
        const float lifetime = detail::hashRange(spec.seed, id, 0u, spec.minLifetime, spec.maxLifetime);
        const double ageD = static_cast<double>(time) - spawnTime;
        if (ageD < 0.0 || ageD >= static_cast<double>(lifetime))
            return;
        if (live.size() >= budget.maxParticles)
            throw std::invalid_argument("Active particles exceed budget");
        auto particle = detail::sampleParticle(spec, id, static_cast<float>(ageD), lifetime);
        if (!detail::finite(particle.position) || !detail::finite(particle.velocity) ||
            !detail::finite(particle.size) || !detail::finite(particle.rotation))
            throw std::invalid_argument("Particle state exceeds numeric limits");
        live.push_back(particle);
    };

    if (spec.burstCount > budget.maxParticles)
        throw std::invalid_argument("Emitter burst exceeds particle budget");
    for (std::uint32_t i = 0; i < spec.burstCount; ++i)
        pushIfAlive(static_cast<std::uint64_t>(i), 0.0);

    if (spec.emitRate > 0.f) {
        const double rate = static_cast<double>(spec.emitRate);
        const double tNow = static_cast<double>(time);
        const double spawnEnd =
            spec.duration > 0.f ? (std::min)(tNow, static_cast<double>(spec.duration)) : tNow;
        const double spawnStart = (std::max)(0.0, tNow - static_cast<double>(spec.maxLifetime));
        if (spawnStart <= spawnEnd) {
            const double firstD = std::floor(spawnStart * rate);
            const double lastD = std::floor(spawnEnd * rate);
            const double window = lastD - firstD + 1.0;
            const double maxWindow = static_cast<double>(budget.maxParticles) * 8.0 + 1024.0;
            if (!std::isfinite(window) || window > maxWindow)
                throw std::invalid_argument("Particle emission window exceeds budget");
            // Double precision must distinguish adjacent spawn IDs. Test
            // the absolute index as well as window width before narrowing.
            if (lastD >= 0x1p53)
                throw std::invalid_argument("Particle emission time exceeds ID precision");
            const auto kFirst = static_cast<std::uint64_t>(firstD);
            const auto kLast = static_cast<std::uint64_t>(lastD);
            for (std::uint64_t k = kFirst; k <= kLast; ++k) {
                const double spawnTime = static_cast<double>(k) / rate;
                if (spec.duration > 0.f && spawnTime >= static_cast<double>(spec.duration))
                    break;
                if (spawnTime > tNow)
                    break;
                pushIfAlive(static_cast<std::uint64_t>(spec.burstCount) + k, spawnTime);
            }
        }
    }

    return live;
}

// Build view-aligned particle quads at timestamp `time` and append them into dst.
// Returns the number of emitted quads. On validation or budget failure, dst is
// left unchanged and std::invalid_argument is thrown.
inline std::uint32_t appendParticles(Geometry& dst, const EmitterSpec& spec, float time,
                                     const ParticleView& view, const ParticleBudget& budget = {}) {
    glm::vec3 forwardUnit;
    detail::validateParticleView(view, forwardUnit);
    detail::validateBatch(dst, spec.node, spec.material);
    const auto live = evaluateParticles(spec, time, budget);

    // live is in ascending ID order. Sort small keys and break ties by
    // index, avoiding a second allocation for the full particle stream.
    struct DepthKey {
        std::size_t index;
        float depth;
    };
    std::vector<DepthKey> order;
    if (view.sortBackToFront && live.size() > 1) {
        order.reserve(live.size());
        for (std::size_t i = 0; i < live.size(); ++i) {
            const float depth = glm::dot(live[i].position - view.eye, forwardUnit);
            if (!detail::finite(depth))
                throw std::invalid_argument("Particle depth exceeds numeric limits");
            order.push_back({i, depth});
        }
        std::ranges::sort(order, [](const DepthKey& a, const DepthKey& b) {
            return a.depth != b.depth ? a.depth > b.depth : a.index < b.index;
        });
    }

    const auto origVerts = dst.vertices.size();
    const auto origIndices = dst.indices.size();
    const glm::vec3 origMin = dst.minimum;
    const glm::vec3 origMax = dst.maximum;
    const std::uint32_t origMaterial = dst.material;
    const std::uint32_t origNode = dst.node;
    bool hasBounds = !dst.empty();

    const std::size_t maxVerts =
        (std::min)(static_cast<std::size_t>(budget.maxOutputVertices), static_cast<std::size_t>(INT32_MAX));
    const std::size_t maxIdx =
        (std::min)(static_cast<std::size_t>(budget.maxOutputIndices), static_cast<std::size_t>(INT32_MAX));

    std::uint32_t emittedQuads = 0;
    for (const auto& p : live)
        if (p.size.x > 1e-6f && p.size.y > 1e-6f)
            ++emittedQuads;

    if (dst.vertices.size() > maxVerts || emittedQuads > (maxVerts - dst.vertices.size()) / 4 ||
        dst.indices.size() > maxIdx || emittedQuads > (maxIdx - dst.indices.size()) / 6)
        throw std::invalid_argument("Particle quads exceed geometry budget");

    try {
        dst.vertices.reserve(dst.vertices.size() + static_cast<std::size_t>(emittedQuads) * 4);
        dst.indices.reserve(dst.indices.size() + static_cast<std::size_t>(emittedQuads) * 6);

        const Billboard parallelBasis = Billboard::facing(-forwardUnit, view.up);
        for (std::size_t slot = 0; slot < live.size(); ++slot) {
            const auto& p = live[order.empty() ? slot : order[slot].index];
            if (!(p.size.x > 1e-6f && p.size.y > 1e-6f))
                continue;
            Billboard basis = parallelBasis;
            if (view.spherical) {
                const glm::vec3 toEye = view.eye - p.position;
                if (glm::dot(toEye, toEye) > 1e-12f)
                    basis = Billboard::facing(toEye, view.up);
            }

            const float c = std::cos(p.rotation);
            const float s = std::sin(p.rotation);
            const glm::vec3 r = basis.right * c + basis.up * s;
            const glm::vec3 u = -basis.right * s + basis.up * c;
            const glm::vec3 n = basis.normal;
            const glm::vec4 tangent = detail::computeTangent(n, r, u, spec.uvMin, spec.uvMax);

            const glm::vec3 hx = r * (0.5f * p.size.x);
            const glm::vec3 hy = u * (0.5f * p.size.y);
            const std::array<glm::vec3, 4> corners{
                p.position - hx - hy,
                p.position + hx - hy,
                p.position + hx + hy,
                p.position - hx + hy,
            };
            const std::array<glm::vec2, 4> uvs{spec.uvMin, glm::vec2(spec.uvMax.x, spec.uvMin.y), spec.uvMax,
                                               glm::vec2(spec.uvMin.x, spec.uvMax.y)};

            const auto baseVertex = static_cast<std::uint32_t>(dst.vertices.size());
            for (std::size_t i = 0; i < 4; ++i) {
                if (!detail::finite(corners[i]))
                    throw std::invalid_argument("Particle corner exceeds numeric limits");
                dst.vertices.push_back({corners[i], n, uvs[i], tangent, p.color});
                detail::expandBounds(dst, corners[i], hasBounds);
            }
            dst.indices.push_back(baseVertex + 0);
            dst.indices.push_back(baseVertex + 1);
            dst.indices.push_back(baseVertex + 2);
            dst.indices.push_back(baseVertex + 0);
            dst.indices.push_back(baseVertex + 2);
            dst.indices.push_back(baseVertex + 3);
        }
    } catch (...) {
        dst.vertices.resize(origVerts);
        dst.indices.resize(origIndices);
        dst.minimum = origMin;
        dst.maximum = origMax;
        dst.material = origMaterial;
        dst.node = origNode;
        throw;
    }

    dst.material = spec.material;
    dst.node = spec.node;
    return emittedQuads;
}

[[nodiscard]] inline Geometry buildParticles(const EmitterSpec& spec, float time, const ParticleView& view,
                                             const ParticleBudget& budget = {}) {
    Geometry out{};
    out.material = spec.material;
    out.node = spec.node;
    (void)appendParticles(out, spec, time, view, budget);
    return out;
}

// Append validated effect geometry into a Scene as a new Draw.
// Returns the new draw index, or std::nullopt when geometry is empty.
inline std::optional<std::uint32_t> appendToScene(Scene& scene, const Geometry& geometry) {
    if (geometry.node >= scene.nodes.size() || geometry.material >= scene.materials.size())
        throw std::invalid_argument("Effect geometry references out-of-range node or material");
    if (geometry.indices.size() % 3 != 0)
        throw std::invalid_argument("Effect geometry index count must be a multiple of 3");
    if (geometry.empty())
        return std::nullopt;
    if (scene.deform.firstDraw != UINT32_MAX || scene.deform.firstVertex != UINT32_MAX ||
        scene.deform.revision != 0)
        throw std::invalid_argument("Append static effects before attaching deformation ranges");
    if (!detail::finite(geometry.minimum) || !detail::finite(geometry.maximum) ||
        !glm::all(glm::lessThanEqual(geometry.minimum, geometry.maximum)))
        throw std::invalid_argument("Invalid effect geometry bounds");

    const auto limit = static_cast<std::size_t>(INT32_MAX);
    if (geometry.vertices.size() > limit || scene.vertices.size() > limit - geometry.vertices.size() ||
        geometry.indices.size() > limit || scene.indices.size() > limit - geometry.indices.size() ||
        scene.draws.size() >= limit)
        throw std::invalid_argument("Effect geometry would exceed scene limits");

    for (std::uint32_t idx : geometry.indices)
        if (idx >= geometry.vertices.size())
            throw std::invalid_argument("Effect geometry vertex index out of range");

    for (const auto& vertex : geometry.vertices) {
        const auto tangent = glm::vec3(vertex.tangent);
        if (!detail::finite(vertex.position) || !detail::finite(vertex.uv) ||
            glm::any(glm::lessThan(vertex.position, geometry.minimum)) ||
            glm::any(glm::greaterThan(vertex.position, geometry.maximum)) ||
            !(std::abs(glm::dot(vertex.normal, vertex.normal) - 1) < .001f &&
              std::abs(glm::dot(tangent, tangent) - 1) < .001f &&
              std::abs(glm::dot(vertex.normal, tangent)) < .001f && std::abs(vertex.tangent.w) == 1))
            throw std::invalid_argument("Invalid effect vertex or bounds");
        detail::validateColor(vertex.color, "Invalid effect vertex tint");
    }

    const auto firstVertex = static_cast<std::uint32_t>(scene.vertices.size());
    const auto firstIndex = static_cast<std::uint32_t>(scene.indices.size());
    const auto drawIndex = static_cast<std::uint32_t>(scene.draws.size());

    scene.draws.reserve(scene.draws.size() + 1);
    scene.vertices.reserve(scene.vertices.size() + geometry.vertices.size());
    scene.indices.reserve(scene.indices.size() + geometry.indices.size());
    for (const Vertex& v : geometry.vertices)
        scene.vertices.push_back(v);
    for (std::uint32_t idx : geometry.indices)
        scene.indices.push_back(idx + firstVertex);
    scene.draws.push_back(geometry.draw(firstIndex));
    return drawIndex;
}

} // namespace raysynapse::render::fx
