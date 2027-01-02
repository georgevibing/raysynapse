#include "swing.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

// Each link is a rod with a point mass at its end. A step moves the masses by inertia, gravity and the pull toward the
// pose, then satisfies the lengths of the rods and resolves contacts with the capsules. Afterwards each joint is turned so
// that its rod points at the mass.
namespace raysynapse::animation {
namespace {
constexpr float EARTH = 9.81f;
// Multiple of EARTH, above every force that a step can take. Above it the stiffness and the gravity of a joint are reduced
// by one factor, so that their sums stay in the range of 32-bit numbers.
constexpr float STRONGEST = 1e5f;
constexpr float STEP = 1.f / 120;
constexpr int MOST_STEPS = 12;  // 0.1 s. Of a longer frame only that much is simulated.
constexpr float SETTLE = 1;     // Seconds simulated at once after a start, rest() or Frame::jumped.

bool finite(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
glm::vec3 unitOr(const glm::vec3& v, const glm::vec3& otherwise) {
    const float length = glm::length(v);
    return length > 1e-8f && std::isfinite(length) ? v / length : otherwise;
}
// The rotation of a matrix, for joints with a uniform scale.
glm::quat turnOf(const glm::mat4& m) {
    const glm::vec3 x = unitOr(glm::vec3(m[0]), {1, 0, 0});
    const glm::vec3 y = unitOr(glm::vec3(m[1]) - x * glm::dot(x, glm::vec3(m[1])), {0, 1, 0});
    return glm::normalize(glm::quat_cast(glm::mat3(x, y, glm::cross(x, y))));
}
glm::quat between(const glm::vec3& from, const glm::vec3& to) {
    const float along = glm::dot(from, to);
    if (along > .9999999f)
        return {1, 0, 0, 0};
    if (along < -.9999999f) {
        const glm::vec3 side = std::abs(from.x) < .8f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
        return glm::angleAxis(glm::pi<float>(), glm::normalize(glm::cross(from, side)));
    }
    const glm::vec3 axis = glm::cross(from, to);
    return glm::normalize(glm::quat(1 + along, axis.x, axis.y, axis.z));
}
glm::vec3 closest(const glm::vec3& a, const glm::vec3& b, const glm::vec3& p) {
    const glm::vec3 along = b - a;
    const float size = glm::dot(along, along);
    return size > 1e-12f ? a + along * glm::clamp(glm::dot(p - a, along) / size, 0.f, 1.f) : a;
}
float scaleOf(const glm::mat4& m) {
    return std::cbrt(std::abs(glm::determinant(glm::mat3(m))));
}
std::vector<glm::mat4> restWorlds(const Rig& rig) {
    std::vector<glm::mat4> out(rig.bones.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        const auto& t = rig.bones[i].rest;
        glm::mat4 local = glm::mat4_cast(glm::normalize(t.rotation));
        for (int c = 0; c < 3; ++c)
            local[c] *= t.scale[c];
        local[3] = glm::vec4(t.translation, 1);
        out[i] = rig.bones[i].parent < 0 ? local : out[std::size_t(rig.bones[i].parent)] * local;
    }
    return out;
}
[[noreturn]] void refuse(const std::string& why) {
    throw std::invalid_argument("Swing: " + why);
}
// SwingPart and SwingJoint have the same ranges.
void checkRanges(const auto& joint, const std::string& name) {
    const auto within = [&](const char* what, float value, float most, const char* range) {
        if (value >= 0 && value <= most)
            return;
        char given[32];
        std::snprintf(given, sizeof given, "%.4g", double(value));
        refuse("\"" + name + "\" has a " + what + " of " + given + ". It must be " + range);
    };
    constexpr float any = std::numeric_limits<float>::max();
    within("stiffness", joint.stiffness, any, "0 or more and finite");
    within("drag", joint.drag, 1, "from 0 to 1");
    within("radius", joint.radius, any, "0 or more and finite");
    within("limit", joint.limit, std::numeric_limits<float>::infinity(), "0 or more");
    if (!std::isfinite(joint.gravity))
        refuse("\"" + name + "\" has a gravity that is not finite");
}
std::string jointsOf(const Rig& rig) {
    std::string names;
    for (std::size_t i = 0; i < rig.bones.size() && i < 60; ++i)
        names += (i ? ", " : "") + rig.bones[i].name;
    return names + (rig.bones.size() > 60 ? " and more" : "");
}
int jointOf(const Rig& rig, const std::string& name) {
    const int bone = rig.bone(name);
    if (bone < 0)
        refuse("there is no joint \"" + name + "\". There are " + jointsOf(rig));
    return bone;
}
// The joints below each joint that belong to these parts, themselves included.
std::vector<bool> loose(const Rig& rig, std::span<const SwingPart> parts) {
    std::vector<bool> out(rig.bones.size());
    for (const auto& part : parts)
        out[std::size_t(jointOf(rig, part.joint))] = true;
    for (std::size_t i = 0; i < out.size(); ++i)
        if (rig.bones[i].parent >= 0 && out[std::size_t(rig.bones[i].parent)])
            out[i] = true;
    return out;
}
// The end of the last joint of a part: through the middle of what it moves. Without a mesh it continues the joint before.
glm::vec3 tipOf(const Rig& rig, const std::vector<glm::mat4>& world, std::uint32_t bone) {
    glm::vec3 sum(0);
    float weight = 0;
    for (std::size_t i = 0; i < rig.influences.size(); ++i)
        for (std::size_t k = 0; k < 8; ++k) {
            const float w = rig.influences[i].weights[k];
            if (!(w > 0) || rig.bindings[rig.influences[i].bindings[k]].bone != bone)
                continue;
            sum += w * glm::vec3(rig.bindings[rig.influences[i].bindings[k]].inverseBind * glm::vec4(rig.vertices[i].position, 1));
            weight += w;
        }
    const float scale = std::max(scaleOf(world[bone]), 1e-9f);
    if (weight > 0 && glm::length(sum / weight) * scale > .002f)
        return 1.5f * sum / weight;
    const int above = rig.bones[bone].parent;
    const glm::vec3 from(world[bone][3]), before = above < 0 ? glm::vec3(0) : glm::vec3(world[std::size_t(above)][3]);
    const float length = std::max(glm::distance(from, before), .01f);
    return glm::vec3(glm::inverse(world[bone]) * glm::vec4(from + length * unitOr(from - before, {0, -1, 0}), 1));
}
} // namespace

std::vector<std::uint32_t> bodyTriangles(const Rig& rig, std::span<const std::uint32_t> triangles, std::span<const SwingPart> parts) {
    const auto swings = loose(rig, parts);
    std::vector<bool> moved(rig.vertices.size());
    for (std::size_t i = 0; i < moved.size() && i < rig.influences.size(); ++i) {
        float share = 0;
        for (std::size_t k = 0; k < 8; ++k)
            if (rig.influences[i].weights[k] > 0 && swings[rig.bindings[rig.influences[i].bindings[k]].bone])
                share += rig.influences[i].weights[k];
        moved[i] = share > .25f;
    }
    std::vector<std::uint32_t> out;
    out.reserve(triangles.size());
    for (std::size_t i = 0; i + 2 < triangles.size(); i += 3) {
        const auto corners = triangles.subspan(i, 3);
        if (std::ranges::all_of(corners, [&](auto v) { return v < moved.size() && !moved[v]; }))
            out.insert(out.end(), corners.begin(), corners.end());
    }
    return out;
}

SwingSetup makeSwing(const Rig& rig, std::span<const SwingPart> parts, std::span<const Limb> body) {
    SwingSetup out;
    const auto swings = loose(rig, parts);
    for (const auto& limb : body)
        if (limb.bone < swings.size() && !swings[limb.bone])
            out.bodies.push_back({limb.bone, limb.a, limb.b, limb.radius});
    std::vector<std::uint32_t> all(out.bodies.size());
    for (std::uint32_t i = 0; i < all.size(); ++i)
        all[i] = i;
    std::vector<bool> taken(rig.bones.size());
    const auto world = restWorlds(rig);
    for (const auto& part : parts) {
        checkRanges(part, part.joint);
        std::vector<std::uint32_t> starts{std::uint32_t(jointOf(rig, part.joint))};
        while (!starts.empty()) {
            SwingChain chain;
            std::uint32_t at = starts.back();
            starts.pop_back();
            chain.name = rig.bones[at].name;
            if (part.collides)
                chain.bodies = all;
            for (;;) {
                if (taken[at])
                    refuse("\"" + rig.bones[at].name + "\" belongs to two parts. Name only the joint where a part starts");
                taken[at] = true;
                chain.joints.push_back({at, part.stiffness, part.drag, part.gravity, part.radius, part.limit});
                std::uint32_t next = 0;
                for (std::uint32_t i = at + 1; i < rig.bones.size(); ++i)
                    if (rig.bones[i].parent == int(at)) {
                        if (next)
                            starts.push_back(i);
                        else
                            next = i;
                    }
                if (!next)
                    break;
                at = next;
            }
            chain.tip = tipOf(rig, world, at);
            out.chains.push_back(std::move(chain));
        }
    }
    return out;
}

Swing::Swing(const Rig& rig, const SwingSetup& setup) {
    const auto world = restWorlds(rig);
    parents_.reserve(rig.bones.size());
    for (const auto& bone : rig.bones)
        parents_.push_back(bone.parent);
    for (const auto& body : setup.bodies) {
        if (body.bone >= rig.bones.size() || !finite(body.a) || !finite(body.b) || !(body.radius >= 0) || !std::isfinite(body.radius))
            refuse("a body needs a joint of the rig, finite ends and a radius that is 0 or more and finite");
        bodies_.push_back({.shape = body});
    }
    for (const auto& source : setup.chains) {
        Chain chain;
        const auto count = source.joints.size();
        const bool tipped = source.tip != glm::vec3(0);
        if (count + tipped < 2 || !count)
            refuse("\"" + source.name + "\" needs two joints, or one with a tip");
        if (!finite(source.tip))
            refuse("\"" + source.name + "\" has a tip that is not finite");
        for (const auto body : source.bodies)
            if (body >= setup.bodies.size())
                refuse("\"" + source.name + "\" names a body that does not exist");
        for (std::size_t i = 0; i < count; ++i) {
            const auto& joint = source.joints[i];
            if (joint.bone >= rig.bones.size())
                refuse("\"" + source.name + "\" names a joint that does not exist");
            checkRanges(joint, rig.bones[joint.bone].name);
            if (!finite(joint.down))
                refuse("\"" + rig.bones[joint.bone].name + "\" has a direction of gravity that is not finite");
            if (!i)
                continue;
            int above = int(joint.bone);
            const int before = int(source.joints[i - 1].bone);
            while (above > before)
                above = parents_[std::size_t(above)];
            if (above != before || joint.bone == source.joints[i - 1].bone)
                refuse("\"" + rig.bones[joint.bone].name + "\" is not a descendant of \"" + rig.bones[std::size_t(before)].name + "\". List the joints of a chain from its root to its tip");
        }
        chain.base = parents_[source.joints[0].bone];
        chain.tip = source.tip;
        chain.anchored = source.anchored;
        chain.bodies = source.bodies;
        const auto links = tipped ? count : count - 1;
        if (!tipped)
            chain.last = int(source.joints.back().bone);
        const glm::quat base = chain.base < 0 ? glm::quat(1, 0, 0, 0) : turnOf(world[std::size_t(chain.base)]);
        std::vector<glm::vec3> ways;
        for (std::size_t i = 0; i < links; ++i) {
            const auto& joint = source.joints[i];
            Link link;
            link.bone = joint.bone;
            const double strength = std::max(double(joint.stiffness), std::abs(double(joint.gravity)) * glm::length(glm::dvec3(joint.down)));
            const double reduced = strength > STRONGEST ? STRONGEST / strength : 1;
            link.stiffness = float(joint.stiffness * reduced) * EARTH;
            // As a rate in 1/s, so that it does not depend on the frame rate.
            link.drag = joint.drag < 1 ? -std::log(1 - std::min(joint.drag, .9999f)) * 60 : 1e4f;
            link.radius = joint.radius;
            link.limit = joint.limit;
            link.pull = float(joint.gravity * reduced) * EARTH * joint.down;
            link.firstReach = std::uint32_t(reach_.size());
            // A part can start inside a capsule, as hair does in that of the head. The depth in the modelled shape is allowed.
            const auto& at = world[joint.bone];
            const glm::vec3 end = i + 1 < count ? glm::vec3(world[source.joints[i + 1].bone][3]) : glm::vec3(at * glm::vec4(source.tip, 1));
            ways.push_back(unitOr(end - glm::vec3(at[3]), {0, -1, 0}));
            for (const auto id : chain.bodies) {
                const auto& body = setup.bodies[id];
                const auto& m = world[body.bone];
                const float gap = glm::distance(end, closest(glm::vec3(m * glm::vec4(body.a, 1)), glm::vec3(m * glm::vec4(body.b, 1)), end));
                reach_.push_back(source.shaped ? std::min(joint.radius, gap - body.radius) : joint.radius);
            }
            chain.links.push_back(link);
        }
        // The support that keeps the modelled shape under gravity. The sum of all forces on the ends from one link on has to
        // point along that link, or it would turn. Hanging hair needs none, an ear that stands up needs all of it.
        glm::vec3 load(0), held(0);
        for (std::size_t i = links; source.shaped && i-- > 0;) {
            auto& link = chain.links[i];
            const glm::vec3 own = link.stiffness * ways[i] + link.pull;
            load += own;
            const glm::vec3 along = ways[i] * std::max(glm::dot(load, ways[i]), .25f * link.stiffness * float(links - i) + .01f);
            link.support = glm::conjugate(base) * (along - held - own);
            held = load = along;
        }
        float tension = 0;
        for (std::size_t i = links; i-- > 0;) {
            auto& link = chain.links[i];
            link.load = tension += link.stiffness + glm::length(link.pull) + glm::length(link.support);
        }
        chains_.push_back(std::move(chain));
    }
    // A chain that hangs from another one comes after it.
    std::ranges::stable_sort(chains_, {}, [](const Chain& c) { return c.links[0].bone; });
    for (auto& chain : chains_)
        for (const auto& other : chains_)
            for (int above = other.base; above >= 0; above = parents_[std::size_t(above)])
                chain.feeds |= &other != &chain && std::ranges::any_of(chain.links, [&](const Link& l) { return int(l.bone) == above; });
}

void Swing::wind(const glm::vec3& metresPerSecond) {
    if (!finite(metresPerSecond))
        refuse("wind needs finite numbers");
    wind_ = metresPerSecond;
}
void Swing::air(float perSecond) {
    if (!(perSecond >= 0) || !std::isfinite(perSecond))
        refuse("air needs a drag that is 0 or more and finite");
    air_ = perSecond;
}

void Swing::move(Chain& chain, const glm::mat4& base, float placed, float seconds, bool still) {
    const float scale = scaleOf(base);
    if (!(scale > 1e-9f))
        return;
    // The frame of the base without its scale. It may be mirrored, which is fine for directions.
    const auto unscaled = [&](const glm::mat4& m) {
        const float inverse = 1 / std::max(scaleOf(m), 1e-9f);
        return glm::mat4(glm::vec4(glm::vec3(m[0]) * inverse, 0), glm::vec4(glm::vec3(m[1]) * inverse, 0), glm::vec4(glm::vec3(m[2]) * inverse, 0), m[3]);
    };
    const glm::mat4 now = unscaled(base);
    if (still)
        chain.before = now;
    // After a reset the parts settle before they are shown.
    const float time = still ? SETTLE : std::min(seconds, STEP * MOST_STEPS);
    const int steps = still ? int(SETTLE / STEP) : std::clamp(int(std::ceil(time / STEP - .01f)), 1, MOST_STEPS);
    const float h = time / float(steps);
    const glm::mat4 before = chain.before;
    const auto count = chain.links.size();
    glm::mat4 last = before;
    if (still) {
        glm::quat turn(1, 0, 0, 0);
        glm::vec3 from = glm::vec3(now[3]) + glm::mat3(now) * chain.links[0].offset * scale;
        for (auto& link : chain.links) {
            turn = turn * link.turn;
            link.end = from += glm::mat3(now) * (turn * link.axis) * link.length * scale;
            link.speed = glm::vec3(0);
        }
    }
    const auto baseAt = [&](float f) {
        glm::mat4 frame = now;
        for (int c = 0; c < 3; ++c)
            frame[c] = glm::vec4(unitOr(glm::mix(glm::vec3(before[c]), glm::vec3(now[c]), f), glm::vec3(now[c])), 0);
        frame[3] = glm::mix(before[3], now[3], f);
        return frame;
    };
    // Only the last part of a long frame is simulated, and nothing of a frame of 0 seconds. Before it the links move rigidly
    // with the base, so that the simulated part has the speed of the whole frame.
    const float begin = still ? 0 : seconds > 0 ? 1 - time / seconds : 1;
    if (begin > 0 && now != before) {
        last = begin < 1 ? baseAt(begin) : now;
        const glm::mat3 turn = glm::mat3(last) * glm::transpose(glm::mat3(before));
        for (auto& link : chain.links) {
            link.end = glm::vec3(last[3]) + turn * (link.end - glm::vec3(before[3]));
            link.speed = turn * link.speed;
        }
    }
    // A step is stable while the tension of a link moves its end by no more than the length of the link. Stiffness, gravity
    // and support are reduced together where they are stronger. Links far shorter than the others do not count, or one of
    // them would weaken the whole strand. They keep the direction of their pose, because a step cannot hold them steady.
    float whole = 0;
    for (const auto& link : chain.links)
        whole += link.length;
    const auto rigid = [&](const Link& link) { return link.length <= .1f * whole / float(count); };
    const auto wayOf = [&](const Link& link, const glm::vec3& along) { return rigid(link) ? link.way : unitOr(along, link.way); };
    float share = 1;
    for (const auto& link : chain.links)
        if (!rigid(link))
            share = std::min(share, link.length * scale / (link.load * h * h));
    // Turn each joint so that its link points at its end.
    const auto follow = [&](const glm::mat4& frame, auto&& each) {
        const glm::mat3 back = glm::transpose(glm::mat3(frame));
        glm::quat turn(1, 0, 0, 0);
        glm::vec3 from = glm::vec3(frame[3]) + glm::mat3(frame) * chain.links[0].offset * scale;
        for (auto& link : chain.links) {
            turn = turn * link.turn;
            const glm::vec3 own = turn * link.axis;
            each(link, own);
            turn = between(own, unitOr(back * (link.end - from), own)) * turn;
            link.own = turn;
            from = link.end;
        }
    };
    for (int step = 1; step <= steps && h > 0; ++step) {
        const float f = step < steps ? begin + (1 - begin) * (float(step) / float(steps)) : 1;
        const glm::mat4 frame = step < steps ? baseAt(f) : now;
        const glm::mat3 axes(frame);
        const glm::mat3 lastBack = glm::transpose(glm::mat3(last));
        const glm::vec3 root = glm::vec3(frame[3]) + axes * chain.links[0].offset * scale;
        follow(last, [&](Link& link, const glm::vec3& own) {
            link.way = axes * own;
            // Velocity of the end if it moved rigidly with the body.
            const glm::vec3 along = chain.anchored ? (axes * (lastBack * (link.end - glm::vec3(last[3]))) + glm::vec3(frame[3]) - link.end) / h : glm::vec3(0);
            glm::vec3 speed = along + (link.speed - along) * std::exp(-link.drag * h);
            if (chain.anchored)
                speed += (wind_ - speed) * (1 - std::exp(-air_ * h));
            else
                speed += wind_ * air_ * h;
            speed += share * (link.stiffness * link.way + link.pull + axes * link.support) * h;
            link.next = link.end + speed * h;
        });
        // Solves the lengths of all links together. The system is tridiagonal, so one pass down and one up solve it. Moving
        // one link after the other instead would add energy.
        for (int round = 0; round < 2; ++round) {
            float above = 0, pull = 0;
            glm::vec3 from = root, way(0);
            for (std::size_t i = 0; i < count; ++i) {
                auto& link = chain.links[i];
                const glm::vec3 stretched = link.next - from, along = wayOf(link, stretched);
                const float side = i ? -glm::dot(way, along) : 0;
                const float pivot = (i ? 2.f : 1.f) - side * above;
                above = i + 1 < count ? -1 / pivot : 0; // Times the cosine to the next link, once it is known.
                pull = ((rigid(link) ? glm::dot(stretched, along) : glm::length(stretched)) - link.length * scale - side * pull) / pivot;
                link.along = along, link.above = above, link.tension = pull;
                if (i + 1 < count)
                    above *= glm::dot(along, wayOf(chain.links[i + 1], chain.links[i + 1].next - link.next)), link.above = above;
                from = link.next, way = along;
            }
            for (std::size_t i = count; i-- > 0;)
                if (i + 1 < count)
                    chain.links[i].tension -= chain.links[i].above * chain.links[i + 1].tension;
            for (std::size_t i = 0; i < count; ++i) {
                auto& link = chain.links[i];
                link.next -= link.along * link.tension;
                if (i + 1 < count)
                    link.next += chain.links[i + 1].along * chain.links[i + 1].tension;
            }
        }
        glm::vec3 from = root;
        for (auto& link : chain.links) {
            const float length = link.length * scale;
            glm::vec3 end = from + wayOf(link, link.next - from) * length;
            for (int round = 0; round < 3 && !rigid(link); ++round) {
                bool touched = false;
                for (std::size_t k = 0; k < chain.bodies.size(); ++k) {
                    const auto& body = bodies_[chain.bodies[k]];
                    const float reach = body.radius + reach_[link.firstReach + k] * placed;
                    const glm::vec3 centre = closest(glm::mix(body.a[0], body.a[1], f), glm::mix(body.b[0], body.b[1], f), end);
                    const glm::vec3 out = end - centre;
                    if (reach <= 0 || glm::dot(out, out) >= reach * reach)
                        continue;
                    end = from + unitOr(centre + unitOr(out, link.way) * reach - from, link.way) * length;
                    touched = true;
                }
                if (!touched)
                    break;
            }
            if (link.limit < glm::pi<float>() && length > 0) {
                const glm::vec3 way = (end - from) / length;
                if (std::acos(glm::clamp(glm::dot(way, link.way), -1.f, 1.f)) > link.limit)
                    end = from + (link.way * std::cos(link.limit) + unitOr(way - link.way * glm::dot(way, link.way), glm::vec3(0)) * std::sin(link.limit)) * length;
            }
            link.speed = (end - link.end) / h;
            link.end = from = end;
        }
        last = frame;
    }
    follow(now, [](Link&, const glm::vec3&) {});
    chain.before = now;
}

void Swing::apply(Player& player, const Frame& frame) {
    const auto locals = player.locals();
    if (chains_.empty() || locals.size() != parents_.size() || !std::isfinite(frame.seconds) || frame.seconds < 0)
        return;
    const bool still = std::exchange(fresh_, false) || frame.jumped;
    const float placed = scaleOf(frame.at);
    for (auto& body : bodies_) {
        const glm::mat4 at = frame.at * player.joints()[body.shape.bone];
        body.a[0] = body.a[1], body.b[0] = body.b[1];
        body.a[1] = glm::vec3(at * glm::vec4(body.shape.a, 1)), body.b[1] = glm::vec3(at * glm::vec4(body.shape.b, 1));
        body.radius = body.shape.radius * placed;
        if (still)
            body.a[0] = body.a[1], body.b[0] = body.b[1];
    }
    const auto write = [&](std::size_t first, std::size_t end) {
        (void)player.amend([&](std::span<Transform> out, std::span<float>) {
            for (std::size_t i = first; i < end; ++i) {
                const auto& chain = chains_[i];
                glm::quat above(1, 0, 0, 0); // Of the link before, as it was turned.
                for (const auto& link : chain.links) {
                    // link.turn is the way from the link before, over joints between them, to this one as the pose has it.
                    const auto rotation = glm::normalize(out[link.bone].rotation);
                    const auto parent = above * link.turn * glm::conjugate(rotation);
                    out[link.bone].rotation = glm::normalize(glm::conjugate(parent) * link.own);
                    above = link.own;
                }
            }
        });
    };
    std::size_t waiting = 0;
    for (std::size_t i = 0; i < chains_.size(); ++i) {
        auto& chain = chains_[i];
        const auto joints = player.joints();
        const glm::mat4 root = chain.base < 0 ? glm::mat4(1) : joints[std::size_t(chain.base)];
        const float scale = std::max(scaleOf(root), 1e-9f);
        glm::quat before = turnOf(root);
        glm::vec3 end(root[3]);
        for (std::size_t k = 0; k < chain.links.size(); ++k) {
            auto& link = chain.links[k];
            const auto& at = joints[link.bone];
            const glm::quat own = turnOf(at);
            const glm::vec3 from(at[3]);
            const int next = k + 1 < chain.links.size() ? int(chain.links[k + 1].bone) : chain.last;
            const glm::vec3 to = next >= 0 ? glm::vec3(joints[std::size_t(next)][3]) : glm::vec3(at * glm::vec4(chain.tip, 1));
            link.turn = glm::normalize(glm::conjugate(before) * own);
            // From the end of the link before. It is nothing where the joint sits there, as nearly always.
            link.offset = glm::conjugate(before) * (from - end) / scale;
            const float length = glm::distance(from, to);
            link.axis = glm::conjugate(own) * unitOr(to - from, own * glm::vec3(0, 1, 0));
            link.length = length / scale;
            before = own, end = to;
        }
        move(chain, frame.at * root, placed, frame.seconds, still);
        if (chain.feeds)
            write(waiting, i + 1), waiting = i + 1;
    }
    write(waiting, chains_.size());
}
} // namespace raysynapse::animation
