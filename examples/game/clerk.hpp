// SPDX-License-Identifier: MIT
// A baked performance in a movable frame. The camera can leave the clerk on
// the floor. Every view consumes the same pose, including the little monitor.
#pragma once

#include "clerk-clips.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace shift::props::clerk {
struct Pose {
    glm::vec3 hip;
    std::array<glm::quat, count> rotations;
};

// The header stores metres in tenths of a millimetre and normalized WXYZ
// components as signed 16-bit integers. All parts have a rigid bind pose.
inline Pose decode(const Key& key) {
    Pose pose;
    pose.hip = .0001f * glm::vec3(key[0], key[1], key[2]);
    for (unsigned i = 0; i < count; ++i) {
        const auto* q = key.data() + 3 + 4 * i;
        pose.rotations[i] = glm::normalize(glm::quat(float(q[0]), float(q[1]), float(q[2]), float(q[3])));
    }
    return pose;
}

inline Pose mixPose(Pose a, const Pose& b, float t) {
    a.hip = glm::mix(a.hip, b.hip, t);
    for (unsigned i = 0; i < count; ++i)
        a.rotations[i] = glm::slerp(a.rotations[i], b.rotations[i], t);
    return a;
}

template <std::size_t N> inline Pose sample(const std::array<Key, N>& keys, float t) {
    const auto frame = std::clamp(t, 0.f, 1.f) * float(N - 1);
    const auto base = std::min(std::size_t(frame), N - 2);
    return mixPose(decode(keys[base]), decode(keys[base + 1]), frame - float(base));
}

using Matrices = std::array<glm::mat4, count>;

struct Motion {
    glm::vec3 anchor{0};
    float facing = 0, step = 0, weight = 0, greet = 4, notice = 0, glance = 0, tilt = 0;
    bool seen = false;

    // Travel, not elapsed time, sets step length. Sliding along a wall and
    // pushing into a bench have different answers even with identical input.
    void advance(glm::vec3 feet, float angle, float dt, glm::vec3 eye, glm::vec3 look, bool flying,
                 bool cue) {
        const auto delta = feet - anchor;
        anchor = feet;
        const float distance = glm::length(delta);
        const auto target = feet + glm::vec3(0, 1.31f, 0);
        const auto toward = eye - target;
        const float range = glm::length(toward);
        const auto gaze = flying && range > .48f && range < 7.f && glm::dot(look, -toward) > .91f * range;
        if (!gaze) {
            notice = 0;
            seen = false;
        } else
            notice += dt;
        greet += dt;
        // A second cue during a gesture must not snap the glove back down.
        if (gaze && greet < 2.9f)
            seen = true;
        if ((cue && greet >= 2.9f) || (!seen && notice > .22f && greet > 3.25f)) {
            seen = gaze;
            greet = 0;
        }
        if (dt <= 0)
            return;
        const float speed = distance / dt;
        float heading = angle, travel = distance;
        if (speed > .04f) {
            heading = std::atan2(delta.x, delta.z);
            if (std::cos(heading - angle) < -.35f) {
                heading += pi;
                travel = -travel;
            }
        }
        const float swivel = std::remainder(heading - facing, 2 * pi);
        facing = std::remainder(facing + std::clamp(swivel, -10.f * dt, 10.f * dt), 2 * pi);
        step += travel / 1.13f;
        step -= std::floor(step);
        weight += (glm::smoothstep(.03f, 1.0f, speed) - weight) * (1 - std::exp(-21 * dt));

        const float focus = gaze ? std::atan2(toward.x, toward.z) : angle;
        const float yaw = std::clamp(std::remainder(focus - facing, 2 * pi), -.98f, .98f);
        const float pitch = flying && gaze
                                ? -std::atan2(toward.y - .11f, glm::length(glm::vec2(toward.x, toward.z)))
                                : (flying ? 0.f : -std::asin(std::clamp(look.y, -1.f, 1.f)));
        const float ease = 1 - std::exp(-9 * dt);
        glance += (yaw - glance) * ease;
        tilt += (std::clamp(pitch, -.42f, .45f) - tilt) * ease;
    }

    [[nodiscard]] Matrices matrices(float time) const {
        auto body = sample(idle, std::fmod(time, 4.f) * .25f);
        if (weight > .0001f)
            body = mixPose(body, sample(walk, step), weight);
        const float saluting =
            glm::smoothstep(0.f, .31f, greet) * (1 - glm::smoothstep(2.42f, 2.9f, greet)) * (1 - weight);
        if (saluting > 0)
            body = mixPose(body, sample(salute, greet / 2.9f), saluting);

        // Follow the observer, with less head movement while the hand is at the brim.
        body.rotations[chest] = glm::angleAxis(glance * .26f, glm::vec3(0, 1, 0)) * body.rotations[chest];
        const float freedom = 1 - saluting;
        body.rotations[head] =
            glm::quat(glm::vec3(tilt * freedom, .74f * glance * freedom, 0)) * body.rotations[head];

        Matrices skin;
        auto base = at(anchor) * turnY(facing) * at(body.hip - pivots[pelvis]);
        for (unsigned i = 0; i < count; ++i) {
            const auto& parent = parents[i] < 0 ? base : skin[std::size_t(parents[i])];
            skin[i] = parent * at(pivots[i]) * glm::mat4_cast(body.rotations[i]) * at(-pivots[i]);
        }

        // Blending bent chains can move the sole between samples. Seat the
        // lower shoe on the tiles and keep both rigid shells at their pivots.
        auto ground = [](const glm::mat4& m) {
            // Elliptical boot sole, eccentric along +Z in the bind pose.
            const float edge = std::hypot(m[0].y * .05f, m[2].y * .10f);
            return m[3].y + m[2].y * .035f - edge;
        };
        const float floor = std::min(ground(skin[bootL]) + pivots[bootL].x * skin[bootL][0].y,
                                     ground(skin[bootR]) + pivots[bootR].x * skin[bootR][0].y);
        for (auto& m : skin)
            m[3].y -= floor;
        return skin;
    }
};
} // namespace shift::props::clerk
