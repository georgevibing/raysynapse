#pragma once

#include "animation.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace raysynapse::animation {

struct ClipBounds {
    glm::vec3 minimum;
    glm::vec3 maximum;
};

namespace clip_bounds_detail {
using Vec = glm::dvec3;

struct Range {
    Vec lo, hi;
    void include(Vec p) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    Vec magnitude() const { return glm::max(glm::abs(lo), glm::abs(hi)); }
};

inline Range product(Range a, Range b) {
    Range out{a.lo * b.lo, a.lo * b.lo};
    out.include(a.lo * b.hi);
    out.include(a.hi * b.lo);
    out.include(a.hi * b.hi);
    return out;
}

inline Range trackRange(const Track& track) {
    const bool cubic = track.interpolation == Interpolation::cubic;
    const auto key = [&](size_t i) { return Vec(track.values[cubic ? 3 * i + 1 : i]); };
    Range result{key(0), key(0)};
    for (size_t i = 1; i < track.times.size(); ++i) {
        result.include(key(i));
        if (cubic) {
            // The component Hermite curve lies inside its four Bezier controls.
            const double third = (track.times[i] - track.times[i - 1]) / 3.0;
            result.include(key(i - 1) + Vec(track.values[3 * i - 1]) * third);
            result.include(key(i) - Vec(track.values[3 * i]) * third);
        }
    }
    return result;
}

struct Joint {
    Range translation, scale;
    bool rotates = false;
    Range points{};
    double minW = 0, maxW = 0;
    double radius = -1;
    double arithmeticScale = 0;
    size_t depth = 0;

    void include(Range box, double w0, double w1, double r) {
        if (radius < 0) {
            points = box;
            minW = w0;
            maxW = w1;
        } else {
            points.include(box.lo);
            points.include(box.hi);
            minW = std::min(minW, w0);
            maxW = std::max(maxW, w1);
        }
        radius = std::max(radius, r);
    }
};

inline void addBinding(Joint& joint, const glm::mat4& inverseBind, Range p) {
    const glm::dmat4 m(inverseBind);
    const auto center = m * glm::dvec4((p.lo + p.hi) * .5, 1.);
    const auto h = (p.hi - p.lo) * .5;
    const auto extent = glm::abs(m[0]) * h.x + glm::abs(m[1]) * h.y + glm::abs(m[2]) * h.z;
    const auto v = p.magnitude();
    const auto magnitude = glm::abs(m[0]) * v.x + glm::abs(m[1]) * v.y +
                           glm::abs(m[2]) * v.z + glm::abs(m[3]);
    // Runtime multiplies the palette first. Track uncancelled terms separately
    // because multiplying the inverse bind first can hide a large translation.
    joint.arithmeticScale = std::max(joint.arithmeticScale, glm::length(Vec(magnitude)));
    const Range q{Vec(center - extent), Vec(center + extent)};
    // Keep w until after the last joint. A near-affine inverse bind may not give exactly 1.
    joint.include(q, center.w - extent.w, center.w + extent.w, glm::length(q.magnitude()));
}
} // namespace clip_bounds_detail

// Actor-local envelope for Player clip playback, including fades and morphs. Compute once
// at load. Procedural edits (IK, layers, external poses) require their own bounds.
[[nodiscard]] inline std::optional<ClipBounds> clipBounds(const Rig& rig) {
    using namespace clip_bounds_detail;
    std::string error;
    if (!rig.validate(error)) return std::nullopt;
    std::vector<Joint> joints(rig.bones.size());
    for (size_t i = 0; i < joints.size(); ++i) {
        const auto& rest = rig.bones[i].rest;
        joints[i].translation = {rest.translation, rest.translation};
        joints[i].scale = {rest.scale, rest.scale};
    }
    std::vector<Range> morphs;
    for (const auto& morph : rig.morphs)
        morphs.push_back({Vec(morph.rest), Vec(morph.rest)});
    for (const auto& clip : rig.clips) {
        for (const auto& track : clip.tracks) {
            if (track.channel == Channel::rotation) {
                joints[track.target].rotates = true;
                continue;
            }
            auto& dst = track.channel == Channel::weight ? morphs[track.target]
                      : track.channel == Channel::translation ? joints[track.target].translation
                      : joints[track.target].scale;
            const auto v = trackRange(track);
            dst.include(v.lo);
            dst.include(v.hi);
        }
    }
    std::vector<Range> positions;
    if (!morphs.empty()) {
        positions.reserve(rig.vertices.size());
        for (const auto& v : rig.vertices)
            positions.push_back({Vec(v.position), Vec(v.position)});
    }
    for (size_t i = 0; i < morphs.size(); ++i) {
        for (const auto& delta : rig.morphs[i].deltas) {
            const Vec a = Vec(delta.position) * morphs[i].lo.x;
            const Vec b = Vec(delta.position) * morphs[i].hi.x;
            // Accumulate in skinning order. Include both float roundings even
            // on a target that contracts multiply-add into one instruction.
            auto& box = positions[delta.vertex];
            const Vec eps(std::numeric_limits<float>::epsilon());
            const Vec rounding = (box.magnitude() + 2. * glm::max(glm::abs(a), glm::abs(b))) * eps;
            box.lo += glm::min(a, b) - rounding;
            box.hi += glm::max(a, b) + rounding;
        }
    }
    // Skinning is a convex combination. Enclose each positive influence before blending.
    for (size_t i = 0; i < rig.vertices.size(); ++i) {
        const Vec p(rig.vertices[i].position);
        const Range box = positions.empty() ? Range{p, p} : positions[i];
        const auto& inf = rig.influences[i];
        for (size_t j = 0; j < inf.weights.size(); ++j) {
            if (inf.weights[j] == 0) continue;
            const auto& binding = rig.bindings[inf.bindings[j]];
            addBinding(joints[binding.bone], binding.inverseBind, box);
        }
    }

    Joint root;
    for (size_t i = joints.size(); i-- > 0;) {
        const auto& joint = joints[i];
        if (joint.radius < 0) continue;
        const auto& bone = rig.bones[i];
        Range box = product(joint.points, joint.scale);
        const auto scale = joint.scale.magnitude();
        // Track the norm independently so a chain of rotations cannot repeatedly
        // inflate a sphere by enclosing its enclosing box in another sphere.
        double radius = std::min(glm::length(box.magnitude()),
                                 joint.radius * std::max({scale.x, scale.y, scale.z}));
        if (joint.rotates) {
            box = {Vec(-radius), Vec(radius)};
        } else {
            const glm::dmat3 rotation(glm::mat3_cast(glm::normalize(bone.rest.rotation)));
            const auto center = rotation * ((box.lo + box.hi) * .5);
            const auto h = (box.hi - box.lo) * .5;
            const auto extent = glm::abs(rotation[0]) * h.x + glm::abs(rotation[1]) * h.y +
                                glm::abs(rotation[2]) * h.z;
            box = {center - extent, center + extent};
        }
        const Range shift = product(joint.translation, {Vec(joint.minW), Vec(joint.maxW)});
        box.lo += shift.lo;
        box.hi += shift.hi;
        radius += glm::length(shift.magnitude());
        if (!std::isfinite(radius) || !std::isfinite(glm::length(box.magnitude())))
            return std::nullopt;
        auto& parent = bone.parent < 0 ? root : joints[static_cast<size_t>(bone.parent)];
        const double magnitude = joint.arithmeticScale * std::max({scale.x, scale.y, scale.z}) +
                                 glm::length(shift.magnitude());
        if (!std::isfinite(magnitude)) return std::nullopt;
        parent.arithmeticScale = std::max(parent.arithmeticScale, magnitude);
        parent.depth = std::max(parent.depth, joint.depth + 1);
        parent.include(box, joint.minW, joint.maxW, radius);
    }
    if (root.radius < 0) return std::nullopt;
    // Roundoff cushion for float transforms. This is not a bound for unbounded
    // condition numbers. Verify highly scaled assets against their live pose.
    const double operations = 16. * (1. + static_cast<double>(root.depth));
    const Vec margin(std::max(root.arithmeticScale, 1.) * operations * std::numeric_limits<float>::epsilon());
    if (glm::any(glm::greaterThan(root.points.magnitude() + margin, Vec(std::numeric_limits<float>::max()))))
        return std::nullopt;
    return ClipBounds{glm::vec3(root.points.lo - margin), glm::vec3(root.points.hi + margin)};
}

} // namespace raysynapse::animation
