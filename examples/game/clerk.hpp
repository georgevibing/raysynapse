// SPDX-License-Identifier: MIT
// A baked performance in a movable frame. The camera can leave the clerk on
// the floor. Every view consumes the same pose, including the little monitor.
#pragma once

#include "clerk-clips.hpp"

#include <raysynapse/animation/animation.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace shift::props::clerk {
struct Pose {
    glm::vec3 hip;
    std::array<glm::quat, count> rotations;
    glm::vec3 shrug{0}; // The right shoulder rises with its arm. Metres in the chest's frame.
};

// The header stores metres in tenths of a millimetre and normalized WXYZ
// components as signed 16-bit integers. All parts have a rigid bind pose.
inline Pose decode(const Key& key) {
    Pose pose{};
    pose.hip = .0001f * glm::vec3(key[0], key[1], key[2]);
    for (unsigned i = 0; i < count; ++i) {
        const auto* q = key.data() + 3 + 4 * i;
        pose.rotations[i] = glm::normalize(glm::quat(float(q[0]), float(q[1]), float(q[2]), float(q[3])));
    }
    return pose;
}

inline Pose mixPose(Pose a, const Pose& b, float t) {
    a.hip = glm::mix(a.hip, b.hip, t);
    a.shrug = glm::mix(a.shrug, b.shrug, t);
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

// One moment of the performance: the root on the tiles, every joint relative to
// its parent, and the same joints in the world for the rigid parts.
struct Frame {
    glm::mat4 root{1};
    Pose pose;
    Matrices parts;
    float salute = 0; // 0 to 1. Straightens the fingers.
    float greet = 4;  // Seconds since the salute began, for the folds of the coat.
    float cloth = 0;  // 0 while the clerk walks, 1 while he stands.
};

// Eyeballs behind the brass bezels, in the head's bind pose. See author/clerk.py.
inline constexpr glm::vec3 eyeCentre{.03634f, 1.46268f, .07494f};
inline constexpr float eyeOut = .207f, eyeUp = .044f;  // Direction of the socket at rest.
inline constexpr float lidOpen = 1.02f, lidLow = .92f; // Radians from closed to open.

// The skin has the joints of the clips, helpers halfway through each bend and
// the fingers. Joint names come from author/clerk.py. The coat also has shapes, one for each
// moment of the salute that author/coat.py simulated. The name of a shape is its time in seconds.
class Skin {
    enum class Kind : std::uint8_t { still, part, half, swing, finger, thumb };
    struct Joint {
        Kind kind = Kind::still;
        std::uint32_t part = 0;
        float side = 1, loose = 0, straight = 0, spread = 0;
    };
    std::vector<Joint> joints;
    std::vector<raysynapse::animation::Transform> locals;
    std::vector<float> moments, weights;

  public:
    Skin() = default;
    explicit Skin(const raysynapse::animation::Rig& rig) {
        const auto index = [](std::string_view name) {
            const auto it = std::ranges::find(names, name, [](const char* n) { return std::string_view(n); });
            return it == names.end() ? count : std::uint32_t(it - names.begin());
        };
        for (const auto& bone : rig.bones) {
            const std::string_view name = bone.name;
            Joint joint;
            joint.side = name.ends_with(".R") ? -1.f : 1.f;
            const std::string side(name.substr(name.size() - 2));
            joint.part = index(name);
            if (joint.part < count)
                joint.kind = Kind::part;
            else if (name.contains('.')) { // The mesh itself has a node as well, which stays put.
                joint.kind = Kind::half;
                if (name.starts_with("Deltoid") || name.starts_with("Shoulder")) {
                    joint.kind = Kind::swing;
                    joint.part = index("Arm" + side);
                    joint.straight = name[0] == 'D' ? .5f : 1.f;
                } else if (name.starts_with("Elbow"))
                    joint.part = index("Forearm" + side);
                else if (name.starts_with("Knee"))
                    joint.part = index("Shin" + side);
                else if (name.starts_with("Thumb"))
                    joint = {Kind::thumb, 0, joint.side, name[5] == '1' ? .16f : .30f, name[5] == '1' ? .50f : .06f};
                else {
                    constexpr std::array fingers{std::string_view("Index"), std::string_view("Middle"),
                                                 std::string_view("Ring"), std::string_view("Little")};
                    const auto k = std::ranges::find_if(fingers, [&](auto f) { return name.starts_with(f); });
                    if (k == fingers.end())
                        throw std::runtime_error("The clerk's rig has an unknown joint " + std::string(name));
                    const float order = float(k - fingers.begin());
                    const bool base = name.substr(k->size()).starts_with("1");
                    joint = {Kind::finger, 0, joint.side, base ? .10f + .13f * order : .26f + .11f * order, base ? .02f + .02f * order : .04f,
                             base ? .078f * (order - 1.4f) : 0.f};
                }
            }
            joints.push_back(joint);
        }
        locals.resize(joints.size());
        for (const auto& shape : rig.morphs)
            moments.push_back(std::stof(shape.name));
        if (!std::ranges::is_sorted(moments))
            throw std::runtime_error("The shapes of the clerk's coat are out of order");
        weights.resize(moments.size());
    }

    // The folds at this moment: a blend of the two nearest shapes. The settled coat of the mesh
    // comes before the first shape and after the last.
    [[nodiscard]] std::span<const float> folds(const Frame& f) {
        constexpr float start = .10f, end = 2.90f;
        std::ranges::fill(weights, 0.f);
        if (moments.empty() || f.greet <= start || f.greet >= end)
            return weights;
        const auto next = std::size_t(std::ranges::upper_bound(moments, f.greet) - moments.begin());
        const float a = next ? moments[next - 1] : start, b = next < moments.size() ? moments[next] : end;
        const float t = (f.greet - a) / (b - a);
        if (next)
            weights[next - 1] = f.cloth * (1 - t);
        if (next < moments.size())
            weights[next] = f.cloth * t;
        return weights;
    }

    [[nodiscard]] std::span<const raysynapse::animation::Transform> pose(const raysynapse::animation::Rig& rig, const Frame& f) {
        constexpr glm::quat still{1, 0, 0, 0};
        for (std::size_t i = 0; i < joints.size(); ++i) {
            const auto& j = joints[i];
            auto& local = locals[i] = rig.bones[i].rest;
            const float bend = j.side * glm::mix(j.loose, j.straight, j.side < 0 ? f.salute : 0.f);
            switch (j.kind) {
            case Kind::still:
                break;
            case Kind::part:
                local.rotation = f.pose.rotations[j.part];
                if (j.part == gloveL) // The back of the hanging hand turns a little to the front.
                    local.rotation = local.rotation * glm::angleAxis(-.50f, glm::vec3(0, 1, 0));
                if (j.part == pelvis)
                    local.translation = f.pose.hip;
                else if (j.part == upperR)
                    local.translation += f.pose.shrug;
                break;
            case Kind::half:
                local.rotation = glm::slerp(still, f.pose.rotations[j.part], .5f);
                break;
            case Kind::swing: { // Raises the arm without its twist about its own length.
                const auto& q = f.pose.rotations[j.part];
                const auto length = std::hypot(q.w, q.y);
                const auto twist = length > 1e-4f ? glm::quat(q.w / length, 0, q.y / length, 0) : still;
                local.rotation = glm::slerp(still, q * glm::inverse(twist), j.straight);
                if (j.part == upperR)
                    local.translation += f.pose.shrug;
                break;
            }
            case Kind::finger: // Towards the palm, which faces the body.
                // A relaxed hand also spreads them a little.
                local.rotation = glm::angleAxis(j.spread * (1 - (j.side < 0 ? f.salute : 0.f)), glm::vec3(1, 0, 0)) *
                                 glm::angleAxis(-bend, glm::vec3(0, 0, 1));
                break;
            case Kind::thumb: { // Along the index finger in the salute.
                const auto open = glm::angleAxis(-j.side * j.loose, glm::normalize(glm::vec3(0, .8f, .6f)));
                const auto shut = glm::angleAxis(j.straight, glm::vec3(1, 0, 0));
                local.rotation = glm::slerp(open, shut, j.side < 0 ? f.salute : 0.f);
                break;
            }
            }
        }
        return locals;
    }
};

struct Motion {
    glm::vec3 anchor{0};
    float facing = 0, step = 0, weight = 0, greet = 4, notice = 0, glance = 0, tilt = 0;
    bool seen = false;
    glm::vec3 observer{0}; // Where the visitor's eyes are.
    float interest = 0;    // Eased from 0 on foot to 1 while someone looks from outside.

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
        observer = eye;
        interest += ((flying ? 1.f : 0.f) - interest) * (1 - std::exp(-7 * std::max(dt, 0.f)));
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

    // 0 open to 1 shut. A quick double blink every few seconds, and one before the salute.
    [[nodiscard]] float blink(float time) const {
        const auto shut = [](float t) { return glm::smoothstep(0.f, .055f, t) * (1 - glm::smoothstep(.085f, .20f, t)); };
        const float cycle = std::fmod(time + 2.f, 4.3f);
        return std::max({shut(cycle), shut(cycle - .27f), shut(greet - .10f)});
    }
    // Yaw and pitch of an eyeball in the head's frame, within the reach of its bezel.
    [[nodiscard]] glm::vec2 pupil(const glm::mat4& headWorld, float side) const {
        const auto to = glm::vec3(glm::inverse(headWorld) * glm::vec4(observer, 1)) - eyeCentre * glm::vec3(side, 1, 1);
        const float yaw = std::atan2(to.x, to.z) - side * eyeOut;
        const float pitch = std::atan2(to.y, std::hypot(to.x, to.z)) - eyeUp;
        return interest * glm::clamp(glm::vec2(yaw, pitch), glm::vec2(-.26f, -.16f), glm::vec2(.26f, .16f));
    }

    [[nodiscard]] Matrices matrices(float time) const { return frame(time).parts; }

    // Solve the right arm so that the fingertips meet the corner of the visor wherever the
    // head is. Points are in the head's bind pose, directions in its frame.
    static void touchVisor(Pose& body, const Matrices& skin, float weight) {
        constexpr glm::vec3 contact{-.1215f, 1.5105f, .047f};
        constexpr float hand = .141f, upper = .22f, lower = .16f; // Metres from joint to joint.
        const auto normal = glm::normalize(glm::vec3(-.10f, .20f, 1.f)); // Back of the hand.
        const auto along = glm::normalize(glm::vec3(.70f, .69f, -.07f) - normal * glm::dot(glm::vec3(.70f, .69f, -.07f), normal));
        const glm::mat3 space(skin[head]);
        const auto wrist = glm::vec3(skin[head] * glm::vec4(contact - hand * along, 1));
        body.shrug = weight * glm::vec3(.012f, .026f, 0);
        const auto shoulder = glm::vec3(skin[chest] * glm::vec4(pivots[upperR] + body.shrug, 1));
        const auto delta = wrist - shoulder;
        const float reach = std::clamp(glm::length(delta), upper - lower + .001f, upper + lower - .001f);
        const auto to = glm::normalize(delta);
        const float half = (reach * reach + upper * upper - lower * lower) / (2 * reach);
        auto pole = glm::mat3(skin[chest]) * glm::vec3(-.86f, -.50f, .12f);
        pole = glm::normalize(pole - to * glm::dot(pole, to));
        const auto elbow = shoulder + to * half + pole * std::sqrt(std::max(0.f, upper * upper - half * half));
        // A limb hangs along -Y. out is where its +Z side should face.
        const auto limb = [](glm::vec3 way, glm::vec3 out) {
            const auto y = -glm::normalize(way), z = glm::normalize(out - y * glm::dot(out, y));
            return glm::quat_cast(glm::mat3(glm::cross(y, z), y, z));
        };
        const auto arm = elbow - shoulder, fore = glm::normalize(shoulder + to * reach - elbow);
        // The elbow closes towards its front, and the wrist shares the twist of the hand.
        const auto handAlong = space * along, thumb = space * glm::cross(normal, along);
        const auto a = limb(arm, fore), h = limb(handAlong, thumb);
        const auto hinge = limb(fore, -glm::normalize(arm)), follow = limb(fore, thumb);
        const auto f = glm::slerp(hinge, follow, .75f);
        const auto torso = glm::quat_cast(glm::mat3(skin[chest]));
        const auto set = [&](unsigned part, const glm::quat& value) {
            body.rotations[part] = glm::slerp(body.rotations[part], glm::normalize(value), weight);
        };
        set(upperR, glm::inverse(torso) * a);
        set(foreR, glm::inverse(a) * f);
        set(gloveR, glm::inverse(f) * h);
    }

    [[nodiscard]] Frame frame(float time) const {
        auto body = sample(idle, std::fmod(time, 4.f) * .25f);
        if (weight > .0001f)
            body = mixPose(body, sample(walk, step), weight);
        const float saluting =
            glm::smoothstep(0.f, .31f, greet) * (1 - glm::smoothstep(2.42f, 2.9f, greet)) * (1 - weight);
        if (saluting > 0)
            body = mixPose(body, sample(salute, greet / 2.9f), saluting);
        // A dip, then a quick rise to the visor that settles before the hold.
        const float raised = glm::smoothstep(.10f, .52f, greet) * (1 - glm::smoothstep(1.95f, 2.45f, greet)) * (1 - weight);

        // Follow the observer, with less head movement while the hand is at the brim.
        body.rotations[chest] = glm::angleAxis(glance * .26f, glm::vec3(0, 1, 0)) * body.rotations[chest];
        const float freedom = 1 - saluting;
        body.rotations[head] =
            glm::quat(glm::vec3(tilt * freedom, .74f * glance * freedom, 0)) * body.rotations[head];

        Frame result;
        auto& skin = result.parts;
        result.root = at(anchor) * turnY(facing);
        const auto base = result.root * at(body.hip - pivots[pelvis]);
        const auto chain = [&](unsigned first, unsigned last) {
            for (unsigned i = first; i < last; ++i) {
                const auto& parent = parents[i] < 0 ? base : skin[std::size_t(parents[i])];
                skin[i] = parent * at(pivots[i] + (i == upperR ? body.shrug : glm::vec3(0))) * glm::mat4_cast(body.rotations[i]) * at(-pivots[i]);
            }
        };
        chain(0, count);
        if (raised > 0) {
            touchVisor(body, skin, raised);
            chain(upperR, gloveR + 1);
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
        result.root[3].y -= floor;
        result.pose = body;
        result.salute = raised;
        result.greet = greet;
        result.cloth = 1 - weight;
        return result;
    }
};
} // namespace shift::props::clerk
