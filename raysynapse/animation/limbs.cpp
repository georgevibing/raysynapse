#include "limbs.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace raysynapse::animation {
namespace {
struct Fit {
    glm::vec3 a{}, b{};
    float radius = 0;
    float miss = 0; // Squared distances from the points to the surface, added up.
};
// Lay the axis along the longest direction of the points. The radius is the middle distance from it.
Fit wrap(std::span<const glm::vec3> one, std::span<const glm::vec3> two = {}) {
    const float count = float(one.size() + two.size());
    const auto each = [&](const auto& run) {
        for (const auto& p : one)
            run(p);
        for (const auto& p : two)
            run(p);
    };
    glm::vec3 center(0);
    each([&](const glm::vec3& p) { center += p / count; });
    glm::mat3 spread(0);
    each([&](const glm::vec3& p) { spread += glm::outerProduct(p - center, p - center); });
    glm::vec3 axis(0, 1, 0);
    float widest = -1;
    for (int i = 0; i < 3; ++i)
        if (spread[i][i] > widest)
            widest = spread[i][i], axis = glm::vec3(0), axis[i] = 1;
    for (int i = 0; i < 24; ++i) {
        const auto next = spread * axis;
        const float length = glm::length(next);
        if (!(length > 1.e-12f))
            break;
        axis = next / length;
    }
    std::vector<float> distances;
    distances.reserve(std::size_t(count));
    float low = std::numeric_limits<float>::max(), high = -low;
    each([&](const glm::vec3& p) {
        const float along = glm::dot(p - center, axis);
        low = std::min(low, along), high = std::max(high, along);
        distances.push_back(glm::distance(p - center, along * axis));
    });
    const auto middle = distances.begin() + std::ptrdiff_t(distances.size() / 2);
    std::nth_element(distances.begin(), middle, distances.end());
    Fit out;
    out.radius = std::max(*middle, .001f);
    // The round ends lie inside the mesh. A short thick shape becomes a ball.
    const float start = low + out.radius, end = high - out.radius, half = .5f * (low + high);
    out.a = center + axis * (start < end ? start : half);
    out.b = center + axis * (start < end ? end : half);
    each([&](const glm::vec3& p) {
        const float along = glm::dot(p - center, axis);
        const auto nearest = center + axis * (start < end ? glm::clamp(along, start, end) : half);
        const float gap = glm::distance(p, nearest) - out.radius;
        out.miss += gap * gap;
    });
    return out;
}
} // namespace

std::vector<Limb> fitLimbs(const Rig& rig, std::span<const std::uint32_t> triangles, unsigned most) {
    Player rest;
    if (most < 1 || most > render::shade::MAX_PARTS)
        throw std::invalid_argument("fitLimbs was asked for " + std::to_string(most) + " capsules. It can fit 1 to " + std::to_string(render::shade::MAX_PARTS));
    if (rig.vertices.empty() || rig.influences.size() != rig.vertices.size() || !rest.bindPose(rig))
        throw std::invalid_argument("Fitting capsules needs a valid rig with skinned vertices");
    if (triangles.empty() || triangles.size() % 3 ||
        std::ranges::any_of(triangles, [&](std::uint32_t v) { return v >= rig.vertices.size(); }))
        throw std::invalid_argument("Fitting capsules needs the triangles of the rig, three indices each");
    const auto joints = rest.joints();
    glm::vec3 low(std::numeric_limits<float>::max()), high(-low);
    std::vector<std::pair<std::uint32_t, glm::vec3>> moved;
    moved.reserve(rig.vertices.size());
    for (std::size_t i = 0; i < rig.vertices.size(); ++i) {
        const auto& influence = rig.influences[i];
        const auto strongest = std::ranges::max_element(influence.weights) - influence.weights.begin();
        const auto& binding = rig.bindings[influence.bindings[std::size_t(strongest)]];
        const glm::vec3 p(joints[binding.bone] * (binding.inverseBind * glm::vec4(rig.vertices[i].position, 1)));
        low = glm::min(low, p), high = glm::max(high, p);
        moved.push_back({binding.bone, p});
    }
    // Points spread evenly over the surface, so that the result does not depend on how finely each part is modelled. Each
    // follows the nearest corner.
    const float cell = std::max(glm::distance(low, high) / 100, 1.e-5f);
    std::vector<std::vector<glm::vec3>> points(rig.bones.size());
    std::set<std::tuple<std::uint32_t, int, int, int>> seen;
    for (std::size_t i = 0; i < triangles.size(); i += 3) {
        const auto &a = moved[triangles[i]], &b = moved[triangles[i + 1]], &c = moved[triangles[i + 2]];
        const float longest = std::max({glm::distance(a.second, b.second), glm::distance(b.second, c.second), glm::distance(c.second, a.second)});
        const int steps = std::clamp(int(std::ceil(longest / cell)), 1, 100);
        for (int u = 0; u < steps; ++u)
            for (int v = 0; v < steps - u; ++v) {
                const float x = (float(u) + 1 / 3.f) / float(steps), y = (float(v) + 1 / 3.f) / float(steps), z = 1 - x - y;
                const auto p = x * a.second + y * b.second + z * c.second;
                const auto bone = (x >= y && x >= z ? a : y >= z ? b : c).first;
                const glm::ivec3 at((p - low) / cell);
                if (seen.insert({bone, at.x, at.y, at.z}).second)
                    points[bone].push_back(p);
            }
    }
    // Give what a joint without children moves to the joint above it where one capsule still fits,
    // so that twist and correction joints count as the limb they belong to.
    {
        std::vector<int> children(rig.bones.size());
        for (const auto& bone : rig.bones)
            if (bone.parent >= 0)
                ++children[std::size_t(bone.parent)];
        const float slack = .01f * glm::distance(low, high);
        for (std::size_t i = rig.bones.size(); i-- > 0;) {
            const int parent = rig.bones[i].parent;
            if (children[i] || parent < 0 || points[i].empty())
                continue;
            auto &from = points[i], &to = points[std::size_t(parent)];
            const float loss = to.empty() ? 0 : wrap(from, to).miss - wrap(from).miss - wrap(to).miss;
            if (loss > slack * slack * float(from.size()))
                continue;
            to.insert(to.end(), from.begin(), from.end());
            from.clear();
        }
    }
    // Groups of joints, linked like the skeleton. A link joins two groups that may become one.
    struct Group {
        std::vector<glm::vec3> points;
        Fit fit;
        glm::vec3 center{};
        std::uint32_t bone = 0; // The joint that moves most of the points.
        std::size_t most = 0;
        std::set<std::size_t> links;
    };
    std::vector<Group> groups(rig.bones.size());
    std::size_t left = 0, total = 0;
    const auto settle = [](Group& g) {
        g.center = glm::vec3(0);
        for (const auto& p : g.points)
            g.center += p / float(g.points.size());
        g.fit = wrap(g.points);
    };
    for (std::size_t i = 0; i < groups.size(); ++i) {
        auto& g = groups[i];
        g.points = std::move(points[i]);
        g.bone = std::uint32_t(i), g.most = g.points.size();
        total += g.points.size();
        if (!g.points.empty())
            settle(g), ++left;
        if (const int parent = rig.bones[i].parent; parent >= 0)
            g.links.insert(std::size_t(parent)), groups[std::size_t(parent)].links.insert(i);
    }
    const auto unlink = [&](std::size_t at) {
        const auto links = std::exchange(groups[at].links, {});
        for (const auto other : links)
            groups[other].links.erase(at);
        return links;
    };
    const auto link = [&](std::size_t a, std::size_t b) { groups[a].links.insert(b), groups[b].links.insert(a); };
    // Take out joints that move nothing and link what they held together, nearest first.
    const auto bridge = [&](std::set<std::size_t> open) {
        if (open.empty())
            return;
        std::vector<std::size_t> done{*open.begin()};
        open.erase(open.begin());
        while (!open.empty()) {
            float best = std::numeric_limits<float>::max();
            std::size_t from = done[0], to = *open.begin();
            for (const auto a : done)
                for (const auto b : open)
                    if (const float gap = glm::distance(groups[a].center, groups[b].center); gap < best)
                        best = gap, from = a, to = b;
            link(from, to);
            done.push_back(to), open.erase(to);
        }
    };
    for (std::size_t i = 0; i < groups.size(); ++i)
        if (groups[i].points.empty()) {
            // An empty neighbour goes first in its own turn, so give it this joint's links.
            const auto links = unlink(i);
            const auto next = std::ranges::find_if(links, [&](std::size_t l) { return groups[l].points.empty(); });
            if (next == links.end())
                bridge(links);
            else
                for (const auto other : links)
                    if (other != *next)
                        link(other, *next);
        }
    // Trees that share no joint still end up in one list.
    std::vector<std::size_t> parts;
    {
        std::vector<bool> seenGroup(groups.size());
        for (std::size_t i = 0; i < groups.size(); ++i) {
            if (groups[i].points.empty() || seenGroup[i])
                continue;
            parts.push_back(i);
            for (std::vector<std::size_t> open{i}; !open.empty();) {
                const auto at = open.back();
                open.pop_back();
                if (seenGroup[at])
                    continue;
                seenGroup[at] = true;
                open.insert(open.end(), groups[at].links.begin(), groups[at].links.end());
            }
        }
    }
    for (std::size_t i = 1; i < parts.size(); ++i)
        link(parts[0], parts[i]);
    const auto join = [&](std::size_t to, std::size_t from) {
        auto &a = groups[to], &b = groups[from];
        a.points.insert(a.points.end(), b.points.begin(), b.points.end());
        if (b.most > a.most)
            a.most = b.most, a.bone = b.bone;
        b.points.clear();
        for (const auto other : unlink(from))
            if (other != to)
                link(to, other);
        settle(a);
        --left;
    };
    // Small groups first, such as the joints of a face: each into the group beside it.
    while (left > most) {
        std::size_t least = groups.size();
        for (std::size_t i = 0; i < groups.size(); ++i)
            if (!groups[i].points.empty() && groups[i].points.size() * 200 < total &&
                (least == groups.size() || groups[i].points.size() < groups[least].points.size()))
                least = i;
        if (least == groups.size())
            break;
        const auto& links = groups[least].links;
        join(*std::ranges::min_element(links, {}, [&](std::size_t l) { return glm::distance(groups[l].center, groups[least].center); }), least);
    }
    // A straight knee looks like one limb until it bends. Count what the smaller side would miss
    // when it turns by half a radian about the end that meets the larger one.
    const auto bend = [](const Group& a, const Group& b) {
        const auto &small = a.points.size() < b.points.size() ? a : b, &large = &small == &a ? b : a;
        const bool first = glm::distance(small.fit.a, large.center) < glm::distance(small.fit.b, large.center);
        const auto hinge = first ? small.fit.a : small.fit.b, along = (first ? small.fit.b : small.fit.a) - hinge;
        const float length = glm::length(along);
        float sum = 0;
        for (const auto& p : small.points)
            if (const float out = length > 0 ? glm::dot(p - hinge, along / length) : 0.f; out > 0)
                sum += .23f * out * out;
        return sum;
    };
    // Then the pair whose shared capsule follows the mesh best.
    std::map<std::pair<std::size_t, std::size_t>, float> loss;
    while (left > most) {
        float best = std::numeric_limits<float>::max();
        std::pair<std::size_t, std::size_t> pair{};
        for (std::size_t i = 0; i < groups.size(); ++i)
            for (const auto other : groups[i].links) {
                if (other < i)
                    continue;
                auto [entry, fresh] = loss.try_emplace({i, other});
                if (fresh)
                    // Relative to the radius, since the same error is more visible on a thin limb.
                    entry->second = (wrap(groups[i].points, groups[other].points).miss - groups[i].fit.miss - groups[other].fit.miss +
                                     bend(groups[i], groups[other])) /
                                    std::min(groups[i].fit.radius, groups[other].fit.radius);
                if (entry->second < best || !pair.second)
                    best = entry->second, pair = entry->first;
            }
        join(pair.first, pair.second);
        std::erase_if(loss, [&](const auto& entry) {
            const auto [a, b] = entry.first;
            return a == pair.first || b == pair.first || a == pair.second || b == pair.second;
        });
    }
    std::vector<Limb> out;
    for (const auto& g : groups) {
        if (g.points.empty())
            continue;
        const auto local = glm::inverse(joints[g.bone]);
        out.push_back({g.bone, glm::vec3(local * glm::vec4(g.fit.a, 1)), glm::vec3(local * glm::vec4(g.fit.b, 1)), g.fit.radius});
    }
    return out;
}

bool appendCapsules(std::span<const Limb> limbs, const Player& player, const glm::mat4& model, std::uint32_t body,
                    std::vector<render::shade::Capsule>& out) {
    if (!player.bound())
        return false;
    const auto joints = player.joints();
    if (std::ranges::any_of(limbs, [&](const Limb& l) { return l.bone >= joints.size(); }))
        return false;
    const float scale = std::cbrt(std::abs(glm::determinant(glm::mat3(model))));
    for (const auto& l : limbs) {
        const auto at = model * joints[l.bone];
        out.push_back({glm::vec3(at * glm::vec4(l.a, 1)), std::max(l.radius * scale, .001f), glm::vec3(at * glm::vec4(l.b, 1)), body});
    }
    return true;
}
} // namespace raysynapse::animation
