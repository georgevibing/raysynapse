#pragma once
// Ragdolls: animated characters with hit reactions, falls and a transition back to the animation.
//
//     const auto parts = raysynapse::physics::partsOf(*stage.rig(model), stage.limbs(model)); // Once per model.
//     raysynapse::physics::Ragdoll doll(world, *stage.rig(model), parts, stage.where(object), {.owner = hero.body()});
//     doll.animation().play(walk);         // Replaces stage.player(object).
//
//     world.update(seconds);               // Once per frame, in this order.
//     doll.place(where);                   // Position of the character.
//     doll.update(seconds);
//     doll.show(stage, object);
//     stage.update(seconds);
//
//     doll.limp();                         // Falls.
//     doll.hit(hit.body, way * 40.f, hit.at); // Or reacts to a hit without falling.
//     if (doll.rested()) { doll.animation().play(getUp, false); hero.place(doll.rise().at); }
//
// During playback the limbs are kinematic bodies, so queries find them and they push dynamic bodies.
// CMake: RaySynapse::physics and RaySynapse::animation.

#include "../animation/limbs.hpp"
#include "notes.hpp"
#include "physics.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace raysynapse::physics {
// One limb: a capsule around a bone, and the range of its joint to the parent limb.
struct RagdollPart {
    int bone = 0;
    int parent = -1;        // Index in the list. Parents come before their children; the first entry has none.
    std::string name{};     // Name of the bone.
    glm::vec3 a{0}, b{0};   // End points of the capsule axis in bone space, in units of the rig.
    float radius = 0;
    float share = 1;        // Fraction of the total mass.
    glm::quat middle{1, 0, 0, 0}; // Rotation of the bone relative to the parent bone at the centre of the range.
    glm::vec3 axis{0, -1, 0}, side{0}; // Direction along the limb and direction of the largest swing, in bone space at the centre of the range.
    float swing = .6f, aside = .6f, twist = .3f; // Half angles around the centre, radians.
};

namespace doll_detail {
enum class Bends { other, spine, neck, shoulder, elbow, hand, hip, knee, foot };
// Classifies a joint by common bone names.
inline Bends bendsOf(std::string_view bone) {
    std::string name;
    for (const char c : bone)
        if (std::isalnum(static_cast<unsigned char>(c)))
            name += char(std::tolower(static_cast<unsigned char>(c)));
    const auto has = [&](std::initializer_list<std::string_view> words) { return std::ranges::any_of(words, [&](std::string_view w) { return name.contains(w); }); };
    if (has({"forearm", "lowerarm", "elbow"})) return Bends::elbow;
    if (has({"calf", "shin", "knee", "lowerleg"})) return Bends::knee;
    if (has({"thigh", "upleg", "upperleg"})) return Bends::hip;
    if (has({"foot", "ankle", "toe"})) return Bends::foot;
    if (has({"hand", "wrist"})) return Bends::hand;
    if (has({"neck", "head"})) return Bends::neck;
    if (has({"spine", "chest", "torso", "abdomen", "waist"})) return Bends::spine;
    if (has({"arm", "shoulder", "clavicle"})) return Bends::shoulder;
    if (has({"leg"})) return Bends::knee; // Matches LeftUpLeg and LeftLeg.
    return Bends::other;
}
// Half angles, radians: smallest and largest for the swing, smallest for aside and twist.
struct Range {
    float swing, most, aside, twist;
};
inline Range rangeOf(Bends joint) {
    switch (joint) {
    case Bends::spine: return {.35f, .6f, .3f, .3f};
    case Bends::neck: return {.5f, .8f, .4f, .6f};
    case Bends::shoulder: return {1.2f, 1.5f, 1.1f, .7f};
    case Bends::elbow: return {1.1f, 1.25f, .08f, .5f};
    case Bends::hand: return {.7f, 1, .4f, .4f};
    case Bends::hip: return {.9f, 1.2f, .45f, .4f};
    case Bends::knee: return {1.1f, 1.25f, .06f, .1f};
    case Bends::foot: return {.5f, .8f, .25f, .2f};
    default: return {.5f, 1.2f, .4f, .3f};
    }
}
inline Pose poseOf(const glm::mat4& at) {
    const glm::vec3 x = glm::normalize(glm::vec3(at[0])), y = glm::normalize(glm::vec3(at[1]) - x * glm::dot(x, glm::vec3(at[1])));
    return {glm::vec3(at[3]), glm::normalize(glm::quat_cast(glm::mat3(x, y, glm::cross(x, y))))};
}
inline float scaleOf(const glm::mat4& at) { return std::sqrt(glm::dot(glm::vec3(at[0]), glm::vec3(at[0]))); }
inline glm::quat shortest(glm::quat q) { return q.w < 0 ? -q : q; }
// Decomposes a rotation into a twist around `axis` followed by a swing. The swing is a rotation vector, the twist an
// angle, both in radians.
struct Turn {
    glm::vec3 swing;
    float twist;
};
inline Turn split(glm::quat q, glm::vec3 axis) {
    q = shortest(q);
    const float along = glm::dot(glm::vec3(q.x, q.y, q.z), axis);
    const float size = std::sqrt(q.w * q.w + along * along);
    const auto twist = size > 1e-6f ? glm::quat(q.w / size, axis * (along / size)) : glm::quat(1, 0, 0, 0);
    const auto swing = shortest(q * glm::conjugate(twist));
    const glm::vec3 way(swing.x, swing.y, swing.z);
    const float sine = glm::length(way);
    return {sine > 1e-6f ? way * (2 * std::atan2(sine, swing.w) / sine) : glm::vec3(0), 2 * std::atan2(along, q.w)};
}
inline glm::quat turnBy(glm::vec3 angles) {
    const float size = glm::length(angles);
    return size > 1e-6f ? glm::angleAxis(size, angles / size) : glm::quat(1, 0, 0, 0);
}
inline float apartness(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d) { // Distance between two segments.
    const auto u = b - a, v = d - c, w = a - c;
    const float uu = glm::dot(u, u), uv = glm::dot(u, v), vv = glm::dot(v, v), uw = glm::dot(u, w), vw = glm::dot(v, w), size = uu * vv - uv * uv;
    float s = size > 1e-9f ? glm::clamp((uv * vw - vv * uw) / size, 0.f, 1.f) : 0;
    const float t = vv > 1e-9f ? glm::clamp((uv * s + vw) / vv, 0.f, 1.f) : 0;
    s = uu > 1e-9f ? glm::clamp((uv * t - uw) / uu, 0.f, 1.f) : 0;
    return glm::length(w + u * s - v * t);
}
} // namespace doll_detail

// Creates the limbs from the joint capsules of a model. The joint ranges come from the animation clips and from the
// names of the bones. The result can be edited before use. Takes a few milliseconds. Throws std::invalid_argument for a
// rig without joints.
[[nodiscard]] inline std::vector<RagdollPart> partsOf(const animation::Rig& rig, std::span<const animation::Limb> limbs) {
    using namespace doll_detail;
    animation::Player player;
    if (limbs.empty() || !player.bind(rig))
        throw std::invalid_argument("Physics: A ragdoll needs an animated model and its limbs. Take them from Stage::rig and Stage::limbs");
    std::vector<animation::Limb> sorted(limbs.begin(), limbs.end());
    std::ranges::stable_sort(sorted, {}, &animation::Limb::bone); // A rig stores parents before children.
    std::vector<int> partOfBone(rig.bones.size(), -1);
    std::vector<RagdollPart> parts;
    float volume = 0;
    for (const auto& limb : sorted) {
        if (limb.bone >= rig.bones.size() || !(limb.radius > 0))
            throw std::invalid_argument("Physics: A limb of the ragdoll does not belong to this rig");
        if (partOfBone[limb.bone] >= 0)
            continue;
        partOfBone[limb.bone] = int(parts.size());
        RagdollPart part{.bone = int(limb.bone), .name = rig.bones[limb.bone].name, .a = limb.a, .b = limb.b, .radius = limb.radius};
        for (int bone = rig.bones[limb.bone].parent; bone >= 0 && part.parent < 0; bone = rig.bones[std::size_t(bone)].parent)
            part.parent = partOfBone[std::size_t(bone)];
        const float r = limb.radius;
        part.share = std::numbers::pi_v<float> * r * r * (glm::distance(limb.a, limb.b) + 4 / 3.f * r);
        volume += part.share;
        parts.push_back(std::move(part));
    }
    // Additional roots are attached to the largest limb.
    const auto root = std::size_t(std::ranges::max_element(parts, [](const auto& a, const auto& b) { return (a.parent < 0 ? a.share : -1) < (b.parent < 0 ? b.share : -1); }) - parts.begin());
    if (root) {
        std::vector<int> order{int(root)};
        for (int i = 0; i < int(parts.size()); ++i)
            if (i != int(root))
                order.push_back(i);
        // Moves the root to the front. The order of parents and children is preserved.
        std::vector<RagdollPart> moved;
        std::vector<int> now(parts.size());
        for (std::size_t i = 0; i < order.size(); ++i)
            now[std::size_t(order[i])] = int(i);
        for (const int i : order) {
            moved.push_back(parts[std::size_t(i)]);
            if (moved.back().parent >= 0)
                moved.back().parent = now[std::size_t(moved.back().parent)];
        }
        parts = std::move(moved);
    }
    for (std::size_t i = 1; i < parts.size(); ++i)
        if (parts[i].parent < 0)
            parts[i].parent = 0;
    // Minimum of 1 % of the total mass: large mass ratios in a chain make the solver unstable.
    float sum = 0;
    for (auto& part : parts)
        sum += part.share = std::max(part.share / volume, .01f);
    for (auto& part : parts)
        part.share /= sum;

    // Samples of the rotation of each joint over all clips.
    std::vector<std::vector<glm::quat>> seen(parts.size());
    const auto look = [&] {
        const auto joints = player.joints();
        for (std::size_t i = 1; i < parts.size(); ++i) {
            const auto above = poseOf(joints[std::size_t(parts[std::size_t(parts[i].parent)].bone)]).turn;
            seen[i].push_back(glm::normalize(glm::conjugate(above) * poseOf(joints[std::size_t(parts[i].bone)]).turn));
        }
    };
    look();
    for (int clip = 0; clip < int(rig.clips.size()); ++clip) {
        const double length = double(rig.clips[std::size_t(clip)].duration);
        const int samples = std::clamp(int(length * 15), 1, 90);
        if (player.play(clip, false))
            for (int s = 0; s <= samples; ++s)
                if (player.seek(length * s / samples))
                    look();
    }
    for (std::size_t i = 1; i < parts.size(); ++i) {
        auto& part = parts[i];
        // From the joint to the far end of the capsule.
        const auto far = glm::length(part.a) > glm::length(part.b) ? part.a : part.b;
        part.axis = glm::length(far) > 1e-6f ? glm::normalize(far) : glm::vec3(0, -1, 0);
        // Centre of all rotations, starting from the rest pose.
        glm::quat middle = seen[i][0];
        glm::vec3 side(0);
        float low = 0, high = 0, across = 0, twist = 0;
        for (int round = 0; round < 4; ++round) {
            glm::vec3 widest(0);
            float lowTwist = 0, highTwist = 0;
            std::vector<glm::vec3> swings;
            for (const auto& turn : seen[i]) {
                const auto each = split(glm::normalize(glm::conjugate(middle) * turn), part.axis);
                swings.push_back(each.swing);
                lowTwist = std::min(lowTwist, each.twist), highTwist = std::max(highTwist, each.twist);
                if (glm::dot(each.swing, each.swing) > glm::dot(widest, widest))
                    widest = each.swing;
            }
            const auto hinge = glm::length(widest) > .02f ? glm::normalize(widest) : glm::normalize(glm::cross(part.axis, std::abs(part.axis.x) < .8f ? glm::vec3(1, 0, 0) : glm::vec3(0, 0, 1)));
            const auto other = glm::cross(part.axis, hinge);
            low = high = across = 0;
            float left = 0, right = 0;
            for (const auto& swing : swings) {
                const float along = glm::dot(swing, hinge), beside = glm::dot(swing, other);
                low = std::min(low, along), high = std::max(high, along);
                left = std::min(left, beside), right = std::max(right, beside);
            }
            const auto shift = hinge * ((low + high) / 2) + other * ((left + right) / 2);
            middle = glm::normalize(middle * turnBy(shift) * glm::angleAxis((lowTwist + highTwist) / 2, part.axis));
            side = glm::cross(hinge, part.axis); // Direction in which a rotation around the hinge moves the end of the limb.
            low = high = (high - low) / 2;
            across = (right - left) / 2, twist = (highTwist - lowTwist) / 2;
        }
        const auto kind = bendsOf(part.name);
        const auto range = rangeOf(kind);
        const float seenSwing = high;
        part.swing = std::clamp(seenSwing * 1.2f + .05f, range.swing, std::max(range.most, seenSwing + .05f));
        part.aside = std::min(std::max(across * 1.2f + .03f, range.aside), part.swing);
        part.twist = std::max(twist * 1.2f + .03f, range.twist);
        // The range of a knee or an elbow starts at the extended pose and continues in the direction in which the clips
        // bend it.
        if ((kind == Bends::knee || kind == Bends::elbow) && part.swing > seenSwing + .05f) {
            const auto from = split(glm::normalize(glm::conjugate(middle) * seen[i][0]), part.axis); // Rest pose.
            const auto hinge = glm::normalize(glm::cross(part.axis, side));
            const float resting = glm::dot(from.swing, hinge);
            const float more = part.swing - seenSwing - .05f;
            if (std::abs(resting) > .03f)
                middle = glm::normalize(middle * turnBy(hinge * (resting > 0 ? -more : more)));
            else // The clips do not bend this joint.
                part.aside = part.swing = .4f;
        }
        part.middle = middle;
        part.side = side;
    }
    return parts;
}

struct RagdollSettings {
    float mass = 75;         // Total mass, kg.
    Id layer{}, material{};
    std::uint64_t tag = 0;   // Tag of every limb.
    Body owner{};            // Body of the Character. The limbs do not collide with it.
    float stiff = .12f;      // Joint friction while limp, as a fraction of the torque that holds the limb against gravity, at least Earth's.
    bool touchable = true;   // Keeps the limbs in the world during playback. Otherwise they exist only while limp.
};

class Ragdoll {
  public:
    enum class State : std::uint8_t {
        playing, // Follows the clips.
        limp,    // Simulated, with optional muscle forces towards the clips.
        rising,  // Blends from the simulated pose back to the clips.
    };
    // `at` is the transform of the model, as returned by Stage::where. The scale has to be uniform. The rig and the
    // world must outlive the ragdoll.
    Ragdoll(World& world, const animation::Rig& rig, std::span<const RagdollPart> parts, const glm::mat4& at, const RagdollSettings& settings = {})
        : world(&world), rig(&rig), list(parts.begin(), parts.end()), rules(settings), root(at), origin(world.origin()) {
        if (list.empty() || list[0].parent >= 0 || !mind.bind(rig))
            throw std::invalid_argument("Physics: The ragdoll needs the parts of its rig. See partsOf");
        for (std::size_t i = 1; i < list.size(); ++i)
            if (list[i].parent < 0 || std::size_t(list[i].parent) >= i || list[i].bone < 0 || std::size_t(list[i].bone) >= rig.bones.size())
                throw std::invalid_argument("Physics: The part " + list[i].name + " of the ragdoll needs a parent before it in the list and a bone of the rig");
        const glm::mat3 turn(at);
        scale = doll_detail::scaleOf(at);
        if (!(scale > 0) || std::abs(glm::length(turn[1]) - scale) > scale * .01f || std::abs(glm::length(turn[2]) - scale) > scale * .01f || glm::determinant(turn) < 0)
            throw std::invalid_argument("Physics: The transform of a ragdoll needs the same scale on all axes, above 0 and not mirrored");
        if (!(rules.mass > 0) || !(rules.stiff >= 0 && rules.stiff <= 10))
            throw std::invalid_argument("Physics: RagdollSettings::mass has to be above 0, and stiff from 0 to 10");
        partOfBone.assign(rig.bones.size(), -1);
        for (std::size_t i = 0; i < list.size(); ++i)
            partOfBone[std::size_t(list[i].bone)] = int(i);
        shown.assign(mind.locals().begin(), mind.locals().end());
        weights_.assign(mind.weights().begin(), mind.weights().end());
        measure();
        enter();
        if (!rules.touchable)
            leave();
    }
    ~Ragdoll() { leave(); }
    Ragdoll(Ragdoll&& other) noexcept { *this = std::move(other); }
    Ragdoll& operator=(Ragdoll&& other) noexcept {
        if (this == &other)
            return *this;
        leave();
        world = other.world, rig = other.rig, list = std::move(other.list), rules = other.rules, limbs = std::move(other.limbs), partOfBone = std::move(other.partOfBone);
        mind = std::move(other.mind);
        shown = std::move(other.shown), weights_ = std::move(other.weights_), from = std::move(other.from), root = other.root, origin = other.origin, scale = other.scale;
        state_ = other.state_, muscle = other.muscle, tires = other.tires, time = other.time, length = other.length, quiet = other.quiet, here = std::exchange(other.here, false);
        flinch = other.flinch, flinchFor = other.flinchFor;
        other.limbs.clear();
        return *this;
    }

    // ---- Input ----
    // The player of the clips. Use it instead of the player of the stage, which receives the resulting pose. An
    // Animator applies its pose to this player before update().
    [[nodiscard]] animation::Player& animation() { return mind; }
    // Transform of the character. Used during playback.
    void place(const glm::mat4& at) {
        settle();
        if (state_ != State::limp)
            root = at;
    }
    void place(const Pose& at) { place(at.matrix(glm::vec3(scale))); }

    // ---- Reactions ----
    // Releases the limbs to the simulation with their current velocity. `muscles` from 0 to 1 is the strength with
    // which the joints follow the clips. It decreases to 0 within `seconds`.
    void limp(float muscles = 0, float seconds = 2) {
        muscle = std::clamp(muscles, 0.f, 1.f);
        tires = muscle / std::max(seconds, 1e-3f);
        if (state_ == State::limp)
            return;
        enter();
        state_ = State::limp, quiet = 0, flinch = 0;
        for (auto& limb : limbs)
            limb.free = true, world->motion(limb.body, Motion::moving);
    }
    [[nodiscard]] float muscles() const { return muscle; }
    // Applies an impulse to one limb. A limp ragdoll is pushed. During playback the upper body, or the leg that was
    // hit, is simulated and blends back within `seconds`. Returns false when the body is not a limb of this ragdoll.
    bool hit(Body body, glm::vec3 impulse, glm::vec3 at, float seconds = .5f) {
        const int part = this->part(body);
        if (part < 0)
            return false;
        if (state_ == State::limp) {
            wake();
            return world->push(body, impulse, at);
        }
        // The top of the chain below the hips, or the chest when the hips were hit.
        int top = part;
        while (top > 0 && list[std::size_t(top)].parent > 0)
            top = list[std::size_t(top)].parent;
        if (top == 0)
            for (std::size_t i = 1; i < list.size(); ++i)
                if (list[i].parent == 0 && (top == 0 || limbs[i].beyond > limbs[std::size_t(top)].beyond))
                    top = int(i);
        if (top == 0)
            return true;
        for (std::size_t i = std::size_t(top); i < list.size(); ++i)
            if ((int(i) == top || (list[i].parent > 0 && limbs[std::size_t(list[i].parent)].free)) && !limbs[i].free)
                limbs[i].free = true, world->motion(limbs[i].body, Motion::moving);
        flinch = flinchFor = std::max(seconds, .1f);
        return world->push(limbs[std::size_t(part == 0 ? top : part)].body, impulse, at); // The joints pass it on to the other limbs.
    }
    // Distributes an impulse over all limbs in proportion to their mass.
    void push(glm::vec3 impulse) {
        for (const auto& limb : limbs)
            world->push(limb.body, impulse * (limb.mass / rules.mass));
    }
    // True after 0.5 s without motion.
    [[nodiscard]] bool rested() const { return state_ == State::limp && quiet > .5f; }
    // 1 when lying on the back, -1 on the front, near 0 on the side. Selects the clip for getting up.
    [[nodiscard]] float faceUp() const {
        const auto chest = limbs[std::size_t(chestPart)].pose.turn;
        return (chest * chestFace).y;
    }
    // Blends back to the clips. The clip for getting up should already be playing. Returns the pose at which the first
    // frame of that clip matches the ragdoll; move the character there.
    Pose rise(float seconds = .4f) {
        settle();
        const auto stand = doll_detail::poseOf(root);
        if (state_ != State::limp)
            return stand;
        const auto& hips = limbs[0].pose;
        const auto joints = mind.joints();
        const auto goalHips = doll_detail::poseOf(joints[std::size_t(list[0].bone)]), goalHead = doll_detail::poseOf(joints[std::size_t(list[std::size_t(headPart)].bone)]);
        glm::vec3 body = limbs[std::size_t(headPart)].pose.at - hips.at, goal = (goalHead.at - goalHips.at) * scale;
        body.y = goal.y = 0;
        if (glm::length(goal) < .3f * height * scale) // The first frame is upright, so the heading comes from the feet when lying on the back and from the head when lying on the front.
            goal = {0, 0, faceUp() > 0 ? -1.f : 1.f};
        const float heading = glm::length(body) > .05f * height * scale ? std::atan2(body.x, body.z) - std::atan2(goal.x, goal.z) : std::atan2(glm::vec3(root[2]).x, glm::vec3(root[2]).z);
        Pose out{.turn = glm::angleAxis(heading, glm::vec3(0, 1, 0))};
        const auto away = out.turn * (goalHips.at * scale);
        out.at = {hips.at.x - away.x, hips.at.y, hips.at.z - away.z};
        Filter ground{.ignore = rules.owner};
        float floor = hips.at.y - .5f * height * scale;
        for (const auto& hit : world->through(hips.at + glm::vec3(0, .1f, 0), {0, -height * scale, 0}, ground))
            if (part(hit.body) < 0) {
                floor = hit.at.y;
                break;
            }
        out.at.y = floor;
        // The current pose, relative to the new root.
        const auto before = shown;
        root = out.matrix(glm::vec3(scale));
        read(1);
        from = shown;
        state_ = State::rising, time = 0, length = std::max(seconds, 1e-3f), muscle = 0;
        drive(true);
        return out;
    }

    // ---- Once per frame, after World::update ----
    void update(float seconds) {
        settle();
        mind.advance(double(seconds));
        weights_.assign(mind.weights().begin(), mind.weights().end());
        for (auto& limb : limbs)
            if (here)
                limb.pose = world->where(limb.body);
        switch (state_) {
        case State::playing: {
            shown.assign(mind.locals().begin(), mind.locals().end());
            if (flinch > 0) {
                flinch -= seconds;
                const float back = std::min(.25f, flinchFor * .5f);
                hold(std::clamp(1.5f - flinch / flinchFor, .4f, 1.f), 6);
                if (flinch > 0)
                    read(glm::smoothstep(0.f, 1.f, flinch / back));
                else
                    for (auto& limb : limbs)
                        limb.free = false;
            }
            drive(false);
            break;
        }
        case State::limp: {
            float fastest = 0;
            for (const auto& limb : limbs)
                fastest = std::max(fastest, glm::length(world->velocity(limb.body)));
            quiet = fastest < .15f ? quiet + seconds : 0;
            muscle = std::max(0.f, muscle - tires * seconds);
            hold(muscle, 3);
            // The object follows the hips, which keeps its bounds near the visible model.
            const auto rest = doll_detail::poseOf(mind.joints()[std::size_t(list[0].bone)]);
            const auto turn = doll_detail::poseOf(root).turn;
            const auto at = limbs[0].pose.at - turn * (rest.at * scale);
            root[3] = glm::vec4(at, 1);
            shown.assign(mind.locals().begin(), mind.locals().end());
            read(1);
            break;
        }
        case State::rising: {
            time += seconds;
            const float part = glm::smoothstep(0.f, 1.f, time / length);
            const auto locals = mind.locals();
            for (std::size_t i = 0; i < shown.size(); ++i) {
                shown[i].translation = glm::mix(from[i].translation, locals[i].translation, part);
                shown[i].rotation = glm::slerp(from[i].rotation, glm::dot(from[i].rotation, locals[i].rotation) < 0 ? -locals[i].rotation : locals[i].rotation, part);
                shown[i].scale = locals[i].scale;
            }
            if (time >= length) {
                state_ = State::playing;
                if (!rules.touchable)
                    leave();
            }
            drive(false);
            break;
        }
        }
    }
    // Result: a transform for each bone, for Player::drive, and the transform of the model.
    [[nodiscard]] std::span<const animation::Transform> locals() const { return shown; }
    [[nodiscard]] std::span<const float> weights() const { return weights_; }
    [[nodiscard]] const glm::mat4& where() const { return root; }
    // Applies both to an object of a stage.
    template <class Stage, class Object> bool show(Stage& stage, Object object) const {
        auto* player = stage.player(object);
        return player && player->drive(shown, weights_) && stage.move(object, root);
    }

    // ---- Save and load ----
    // The bodies and joints are part of the save of the world; this is the remaining state. Load it after World::load
    // into a ragdoll of the same model. Returns false for damaged data or when the world does not contain the bodies. A
    // fade between two clips is completed at once.
    [[nodiscard]] std::vector<std::byte> save() const {
        detail::Notes out;
        const_cast<Ragdoll*>(this)->settle();
        const_cast<Ragdoll*>(this)->notes(out);
        return out.sealed();
    }
    bool load(std::span<const std::byte> bytes) {
        detail::Notes in(bytes);
        if (!in.good())
            return false;
        Ragdoll next; // Everything is read and checked before any change.
        next.world = world, next.rig = rig, next.limbs.resize(limbs.size()), next.shown = shown;
        next.notes(in);
        next.here = false; // The destructor of `next` must not remove the bodies.
        if (!in.good() || !in.done() || next.shown.size() != shown.size())
            return false;
        const auto clip = next.clipNow;
        if (clip.held ? next.pose_.size() != rig->bones.size() : clip.id >= int(rig->clips.size()))
            return false;
        if (clip.here)
            for (const auto& limb : next.limbs)
                if (!world->alive(limb.body) || (limb.joint && !world->alive(limb.joint)))
                    return false;
        if (here && !clip.here)
            leave();
        limbs.swap(next.limbs);
        for (std::size_t i = 0; i < limbs.size(); ++i) // Constant for the lifetime of the ragdoll.
            limbs[i].mass = next.limbs[i].mass, limbs[i].beyond = next.limbs[i].beyond, limbs[i].moment = next.limbs[i].moment;
        shown.swap(next.shown), from.swap(next.from), weights_.swap(next.weights_);
        root = next.root, origin = world->origin(), state_ = next.state_, here = clip.here;
        muscle = next.muscle, tires = next.tires, time = next.time, length = next.length, quiet = next.quiet, flinch = next.flinch, flinchFor = next.flinchFor;
        if (clip.held)
            mind.drive(next.pose_, weights_);
        else if (clip.id >= 0 && mind.play(clip.id, clip.loop))
            mind.seek(clip.time);
        next.limbs.clear();
        return true;
    }

    [[nodiscard]] State state() const { return state_; }
    [[nodiscard]] std::span<const RagdollPart> parts() const { return list; }
    [[nodiscard]] Body body(std::size_t part) const { return limbs.at(part).body; }
    [[nodiscard]] Pose pose(std::size_t part) const { return limbs.at(part).pose; } // Pose of the bone in world space.
    // Index of the limb with this body, or -1.
    [[nodiscard]] int part(Body body) const {
        const auto found = std::ranges::find(limbs, body, &Limb_::body);
        return body && found != limbs.end() ? int(found - limbs.begin()) : -1;
    }

  private:
    struct Limb_ {
        Body body{};
        Joint joint{};
        Pose pose{};
        float mass = 0;
        float beyond = 0; // Mass of this limb and all limbs below it.
        float moment = 0; // That mass times the distance of its centre from the joint, kg m. Times gravity it is the torque that holds it.
        bool free = false; // Simulated.
    };
    World* world = nullptr;
    const animation::Rig* rig = nullptr;
    std::vector<RagdollPart> list;
    RagdollSettings rules{};
    std::vector<Limb_> limbs;
    std::vector<int> partOfBone;
    animation::Player mind;
    std::vector<animation::Transform> shown, from;
    std::vector<float> weights_;
    std::vector<glm::mat4> all; // Bones in model space.
    glm::mat4 root{1};
    glm::vec3 origin{0}; // World::origin() at the time `root` was set.
    float scale = 1, height = 1;
    int headPart = 0, chestPart = 0;
    glm::vec3 chestFace{0, 0, 1};
    State state_ = State::playing;
    float muscle = 0, tires = 0, time = 0, length = 0, quiet = 0, flinch = 0, flinchFor = 1;
    bool here = false; // The bodies exist in the world.
    struct Clip { // Serialized state of a clip.
        int id = -1;
        bool loop = false, held = false, here = false;
        double time = 0;
    } clipNow;
    std::vector<animation::Transform> pose_;

    Ragdoll() = default;
    void notes(detail::Notes& n) {
        if (n.writing()) {
            clipNow = {mind.clip(), mind.looping(), mind.driven(), here, mind.time()};
            pose_.assign(mind.locals().begin(), mind.locals().end());
            if (!clipNow.held)
                pose_.clear();
        }
        auto count = std::uint32_t(limbs.size());
        n(count);
        if (count != limbs.size())
            return n.refuse();
        for (auto& limb : limbs) {
            n(limb.body.slot), n(limb.body.version), n(limb.joint.slot), n(limb.joint.version), n(limb.pose.at), n(limb.pose.turn), n(limb.free);
            if (!n.writing())
                limb.body = world->mine(limb.body), limb.joint = world->mine(limb.joint);
        }
        n(root), n(state_), n(muscle), n(tires), n(time), n(length), n(quiet), n(flinch), n(flinchFor);
        n(clipNow.id), n(clipNow.loop), n(clipNow.held), n(clipNow.here), n(clipNow.time);
        n.list(shown), n.list(from), n.list(weights_), n.list(pose_);
    }

    // Constant measures, in units of the rig in its rest pose.
    void measure() {
        const auto joints = mind.joints();
        limbs.assign(list.size(), {});
        float low = 1e9f, high = -1e9f;
        std::vector<glm::vec3> centre(list.size());
        for (std::size_t i = 0; i < list.size(); ++i) {
            const auto& bone = joints[std::size_t(list[i].bone)];
            const glm::vec3 a(bone * glm::vec4(list[i].a, 1)), b(bone * glm::vec4(list[i].b, 1));
            centre[i] = .5f * (a + b);
            low = std::min({low, a.y - list[i].radius, b.y - list[i].radius});
            if (std::max(a.y, b.y) + list[i].radius > high)
                high = std::max(a.y, b.y) + list[i].radius, headPart = int(i);
            limbs[i].mass = list[i].share * rules.mass;
        }
        height = std::max(high - low, 1e-3f);
        for (std::size_t i = 0; i < list.size(); ++i) {
            glm::vec3 sum(0);
            const glm::vec3 pivot(joints[std::size_t(list[i].bone)][3]);
            for (std::size_t k = i; k < list.size(); ++k) {
                int up = int(k);
                while (up > int(i))
                    up = list[std::size_t(up)].parent;
                if (up == int(i))
                    limbs[i].beyond += limbs[k].mass, sum += limbs[k].mass * centre[k];
            }
            limbs[i].moment = limbs[i].beyond * std::max(.05f, glm::distance(sum / limbs[i].beyond, pivot) * scale);
        }
        // The chest is the limb above the hips with the largest mass below it in the hierarchy.
        for (std::size_t i = 1; i < list.size(); ++i)
            if (list[i].parent == 0 && centre[i].y > centre[0].y && (chestPart == 0 || limbs[i].beyond > limbs[std::size_t(chestPart)].beyond))
                chestPart = int(i);
        chestFace = glm::conjugate(doll_detail::poseOf(joints[std::size_t(list[std::size_t(chestPart)].bone)]).turn) * glm::vec3(0, 0, 1);
    }
    void enter() {
        if (here)
            return;
        const auto joints = mind.joints();
        for (std::size_t i = 0; i < list.size(); ++i) {
            const auto& part = list[i];
            const auto at = doll_detail::poseOf(root * joints[std::size_t(part.bone)]);
            const float size = scale * doll_detail::scaleOf(joints[std::size_t(part.bone)]);
            const auto along = part.b - part.a;
            const float length_ = glm::length(along), r = part.radius * size;
            Pose inside{.at = .5f * (part.a + part.b) * size};
            if (length_ > 1e-6f) {
                const auto way = along / length_;
                const float up = way.y;
                inside.turn = up < -.9999f ? glm::quat(0, 1, 0, 0) : glm::normalize(glm::quat(1 + up, glm::cross(glm::vec3(0, 1, 0), way)));
            }
            const auto shape = length_ * size > .02f * r ? capsule(length_ * size + 2 * r, r) : ball(r);
            limbs[i].body = world->add(shape.moved(inside), {.at = at.at, .turn = at.turn, .layer = rules.layer, .material = rules.material, .mass = limbs[i].mass, .inertia = 4, .drag = .05f, .spinDrag = .3f, .tag = rules.tag});
            limbs[i].pose = at;
            if (i == 0)
                continue;
            const auto& above = limbs[std::size_t(part.parent)];
            const auto middle = above.pose.turn * part.middle * glm::conjugate(at.turn); // Rotation from the current orientation to the centre of the range, in world space.
            physics::Limb joint{.at = at.at, .axis = at.turn * part.axis, .swing = std::min(part.swing, 3.1f), .twist = std::min(part.twist, 3.1f), .friction = rules.stiff * limbs[i].moment * pull(),
                                .side = at.turn * part.side, .aside = std::min(part.aside, 3.1f), .middle = glm::normalize(middle)};
            limbs[i].joint = world->join(above.body, limbs[i].body, joint, {.rounds = 20});
        }
        // Limbs that overlap in the rest pose do not collide with each other.
        const auto ends = [&](std::size_t i) {
            const auto& bone = joints[std::size_t(list[i].bone)];
            return std::pair{glm::vec3(bone * glm::vec4(list[i].a, 1)), glm::vec3(bone * glm::vec4(list[i].b, 1))};
        };
        for (std::size_t i = 0; i < list.size(); ++i)
            for (std::size_t k = i + 1; k < list.size(); ++k) {
                const auto [a, b] = ends(i);
                const auto [c, d] = ends(k);
                if (list[k].parent != int(i) && doll_detail::apartness(a, b, c, d) < list[i].radius + list[k].radius)
                    world->ignore(limbs[i].body, limbs[k].body);
            }
        if (rules.owner)
            for (const auto& limb : limbs)
                world->ignore(limb.body, rules.owner);
        for (auto& limb : limbs)
            limb.free = false, world->motion(limb.body, Motion::driven);
        here = true;
    }
    void leave() {
        if (!here || !world)
            return;
        std::vector<Body> bodies;
        for (auto& limb : limbs)
            bodies.push_back(std::exchange(limb.body, Body{}));
        world->remove(bodies);
        here = false;
    }
    void settle() { // Applies a World::shift to the stored poses.
        const auto by = world->origin() - origin;
        if (by == glm::vec3(0))
            return;
        origin += by;
        root[3] += glm::vec4(by, 0);
        for (auto& limb : limbs)
            limb.pose.at += by;
    }
    void wake() {
        quiet = 0;
        world->wake(limbs[0].body);
    }
    // m/s2. With less gravity than on Earth neither the muscles nor the friction of the joints get weaker.
    [[nodiscard]] float pull() const { return std::max(9.81f, glm::length(world->gravity())); }
    // Drives the joints of simulated limbs towards the pose of the clips.
    void hold(float strength, float speed) {
        const auto joints = mind.joints();
        for (std::size_t i = 1; i < list.size(); ++i) {
            if (!limbs[i].free)
                continue;
            const auto above = doll_detail::poseOf(joints[std::size_t(list[std::size_t(list[i].parent)].bone)]).turn;
            const auto turn = glm::normalize(glm::conjugate(above) * doll_detail::poseOf(joints[std::size_t(list[i].bone)]).turn);
            if (strength > 0 || limbs[i].moment > 0)
                world->aim(limbs[i].joint, turn, strength * strength * 6 * limbs[i].moment * pull(), {speed, 1});
        }
    }
    // Moves the kinematic limbs to the displayed pose.
    void drive(bool now) {
        if (!here)
            return;
        pose();
        for (std::size_t i = 0; i < list.size(); ++i) {
            const auto at = doll_detail::poseOf(root * all[std::size_t(list[i].bone)]);
            if (limbs[i].free && state_ == State::playing)
                continue;
            if (world->motion(limbs[i].body) != Motion::driven)
                world->motion(limbs[i].body, Motion::driven);
            limbs[i].free = false;
            if (now)
                continue;
            world->drive(limbs[i].body, at);
        }
    }
    void pose() { // shown -> all
        all.resize(shown.size());
        for (std::size_t i = 0; i < shown.size(); ++i) {
            const auto& t = shown[i];
            const auto local = glm::scale(glm::translate(glm::mat4(1), t.translation) * glm::mat4_cast(t.rotation), t.scale);
            const int parent = rig->bones[i].parent;
            all[i] = parent < 0 ? local : all[std::size_t(parent)] * local;
        }
    }
    // Blends the displayed pose towards the bodies of the simulated limbs by `part`.
    void read(float part) {
        const auto inside = glm::inverse(root);
        const auto turned = glm::conjugate(doll_detail::poseOf(root).turn);
        all.resize(shown.size());
        for (std::size_t i = 0; i < shown.size(); ++i) {
            auto& t = shown[i];
            const int parent = rig->bones[i].parent;
            const auto above = parent < 0 ? glm::mat4(1) : all[std::size_t(parent)];
            if (const int p = partOfBone[i]; p >= 0 && limbs[std::size_t(p)].free) {
                const auto& pose = limbs[std::size_t(p)].pose;
                const auto turn = glm::normalize(glm::conjugate(doll_detail::poseOf(above).turn) * (turned * pose.turn));
                t.rotation = glm::normalize(glm::slerp(t.rotation, glm::dot(t.rotation, turn) < 0 ? -turn : turn, part));
                if (p == 0) // Only the hips translate. The length of a bone is constant.
                    t.translation = glm::mix(t.translation, glm::vec3(glm::inverse(above) * inside * glm::vec4(pose.at, 1)), part);
            }
            all[i] = above * glm::scale(glm::translate(glm::mat4(1), t.translation) * glm::mat4_cast(t.rotation), t.scale);
        }
    }
};
} // namespace raysynapse::physics
