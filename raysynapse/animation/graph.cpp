#include "graph.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <utility>

namespace raysynapse::animation {
namespace {
using Description = graph::Description;

std::string percent(double fraction) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f %%", fraction * 100);
    return text;
}
[[noreturn]] void reject(const std::string& message) {
    throw std::invalid_argument(message);
}
std::string quote(std::string_view text) {
    return "\"" + std::string(text) + "\"";
}
// "a", "b" and "c", or "none". Long lists end with the count left out.
template <class Items, class Name> std::string listing(const Items& items, Name name) {
    constexpr std::size_t shown = 40;
    std::string out;
    std::size_t count = 0;
    for (const auto& item : items) {
        if (count == shown) {
            out += " and " + std::to_string(std::size(items) - shown) + " more";
            break;
        }
        out += (count ? ", " : "") + quote(name(item));
        ++count;
    }
    return count ? out : "none";
}
template <glm::length_t N> bool finite(const glm::vec<N, float>& v) {
    for (glm::length_t i = 0; i < N; ++i)
        if (!std::isfinite(v[i]))
            return false;
    return true;
}
glm::quat asQuat(glm::vec4 v) {
    return {v.w, v.x, v.y, v.z};
}
float wrapPi(float angle) {
    return std::remainder(angle, glm::two_pi<float>());
}
// Rotation about +Y of the twist part of q. Swing about a horizontal axis does not change it,
// and left-multiplying by a turn about +Y adds exactly that turn.
float twistYaw(glm::quat q) {
    if (q.w < 0)
        q = -q;
    return 2 * std::atan2(q.y, q.w);
}
glm::vec3 turnY(float angle, glm::vec3 v) {
    float c = std::cos(angle), s = std::sin(angle);
    return {c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
}
RootMotion compose(RootMotion a, RootMotion b) {
    return {a.translation + turnY(a.yaw, b.translation), a.yaw + b.yaw};
}
RootMotion invert(RootMotion m) {
    return {-turnY(-m.yaw, m.translation), -m.yaw};
}
float ease(graph::Ease shape, float f) {
    f = glm::clamp(f, 0.f, 1.f);
    switch (shape) {
    case graph::Ease::linear:
        return f;
    case graph::Ease::smooth:
        return f * f * (3 - 2 * f);
    case graph::Ease::in:
        return f * f;
    case graph::Ease::out:
        return 1 - (1 - f) * (1 - f);
    }
    return f;
}
glm::quat nlerp(glm::quat a, glm::quat b, float f) {
    if (glm::dot(a, b) < 0)
        b = -b;
    return glm::normalize(a * (1 - f) + b * f);
}
glm::vec3 unitOr(glm::vec3 v, glm::vec3 fallback) {
    float square = glm::dot(v, v);
    return square > 1e-18f ? v * glm::inversesqrt(square) : fallback;
}
glm::vec3 perpendicular(glm::vec3 unit) {
    glm::vec3 axis = std::abs(unit.x) < 0.75f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
    return glm::normalize(glm::cross(unit, axis));
}
glm::mat4 matrix(const Transform& t) {
    glm::mat4 local = glm::mat4_cast(t.rotation);
    local[0] *= t.scale.x;
    local[1] *= t.scale.y;
    local[2] *= t.scale.z;
    local[3] = glm::vec4(t.translation, 1);
    return local;
}
bool descends(const Rig& rig, int ancestor, int joint) {
    if (ancestor < 0 || joint <= ancestor)
        return false;
    while (joint > ancestor)
        joint = rig.bones[static_cast<std::size_t>(joint)].parent;
    return joint == ancestor;
}

// Bowyer-Watson Delaunay triangulation in double precision. Cocircular grids, the usual
// layout of a strafe space, resolve to one of the valid diagonals.
std::vector<std::array<int, 3>> triangulate(const std::vector<glm::dvec2>& points) {
    struct Triangle {
        int a, b, c;
        glm::dvec2 center;
        double radius;
    };
    const auto circle = [](glm::dvec2 a, glm::dvec2 b, glm::dvec2 c, Triangle& t) {
        double d = 2 * (a.x * (b.y - c.y) + b.x * (c.y - a.y) + c.x * (a.y - b.y));
        if (std::abs(d) < 1e-300) {
            t.center = {0, 0};
            t.radius = std::numeric_limits<double>::infinity();
            return;
        }
        double a2 = glm::dot(a, a), b2 = glm::dot(b, b), c2 = glm::dot(c, c);
        t.center = {(a2 * (b.y - c.y) + b2 * (c.y - a.y) + c2 * (a.y - b.y)) / d,
                    (a2 * (c.x - b.x) + b2 * (a.x - c.x) + c2 * (b.x - a.x)) / d};
        t.radius = glm::dot(a - t.center, a - t.center);
    };
    auto all = points;
    const auto n = static_cast<int>(points.size());
    all.push_back({-1e5, -1e5});
    all.push_back({1e5, -1e5});
    all.push_back({0, 1e5});
    std::vector<Triangle> triangles;
    Triangle first{n, n + 1, n + 2, {}, 0};
    circle(all[n], all[n + 1], all[n + 2], first);
    triangles.push_back(first);
    for (int i = 0; i < n; ++i) {
        auto p = all[i];
        std::vector<std::array<int, 2>> edges;
        std::vector<Triangle> kept;
        for (const auto& t : triangles) {
            double distance = glm::dot(p - t.center, p - t.center);
            if (distance < t.radius * (1 - 1e-12)) {
                edges.push_back({t.a, t.b});
                edges.push_back({t.b, t.c});
                edges.push_back({t.c, t.a});
            } else {
                kept.push_back(t);
            }
        }
        triangles = std::move(kept);
        for (std::size_t e = 0; e < edges.size(); ++e) {
            bool shared = false;
            for (std::size_t f = 0; f < edges.size(); ++f)
                if (e != f && edges[e][0] == edges[f][1] && edges[e][1] == edges[f][0])
                    shared = true;
            if (shared)
                continue;
            Triangle t{edges[e][0], edges[e][1], i, {}, 0};
            circle(all[t.a], all[t.b], all[t.c], t);
            triangles.push_back(t);
        }
    }
    std::vector<std::array<int, 3>> out;
    for (const auto& t : triangles) {
        if (t.a >= n || t.b >= n || t.c >= n)
            continue;
        auto u = all[t.b] - all[t.a], v = all[t.c] - all[t.a];
        double area = u.x * v.y - u.y * v.x;
        if (std::abs(area) < 1e-12)
            continue;
        out.push_back(area > 0 ? std::array{t.a, t.b, t.c} : std::array{t.a, t.c, t.b});
    }
    return out;
}
double hullArea(std::vector<glm::dvec2> p) {
    std::sort(p.begin(), p.end(), [](auto a, auto b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    std::vector<glm::dvec2> hull(2 * p.size());
    const auto cross = [](glm::dvec2 o, glm::dvec2 a, glm::dvec2 b) {
        return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
    };
    std::size_t k = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        while (k >= 2 && cross(hull[k - 2], hull[k - 1], p[i]) <= 0)
            --k;
        hull[k++] = p[i];
    }
    for (std::size_t i = p.size() - 1, t = k + 1; i-- > 0;) {
        while (k >= t && cross(hull[k - 2], hull[k - 1], p[i]) <= 0)
            --k;
        hull[k++] = p[i];
    }
    double area = 0;
    for (std::size_t i = 0; i + 1 < k; ++i)
        area += hull[i].x * hull[i + 1].y - hull[i + 1].x * hull[i].y;
    return area / 2;
}
} // namespace

// ---------------------------------------------------------------------------------------
// Building a graph

Graph::Graph(const Rig& rig, const Description& description) : rig_(&rig) {
    std::string error;
    if (!rig.validate(error))
        reject("Graph needs a valid rig: " + error);

    const auto clipOf = [&](std::string_view name, const std::string& where) {
        int found = -1;
        for (std::size_t i = 0; i < rig.clips.size(); ++i)
            if (rig.clips[i].name == name) {
                if (found >= 0)
                    reject(where + " names the clip " + quote(name) +
                           ", which appears more than once in the rig. Give clips unique names");
                found = static_cast<int>(i);
            }
        if (found < 0)
            reject(where + " names the clip " + quote(name) + ", which the rig does not have. Its clips are " +
                   listing(rig.clips, [](const Clip& c) { return std::string_view(c.name); }));
        return found;
    };
    const auto jointOf = [&](std::string_view name, const std::string& where) {
        int found = rig.bone(name);
        if (found < 0)
            reject(where + " names the joint " + quote(name) + ", which the rig does not have. Its joints are " +
                   listing(rig.bones, [](const Bone& b) { return std::string_view(b.name); }));
        return found;
    };

    // Parameters.
    for (const auto& p : description.parameters) {
        if (p.name.empty())
            reject("Graph parameter names must not be empty");
        for (const auto& q : params_)
            if (q.name == p.name)
                reject("Graph parameter " + quote(p.name) + " is declared twice");
        if (p.kind != graph::Kind::number && p.kind != graph::Kind::flag && p.kind != graph::Kind::trigger)
            reject("Graph parameter " + quote(p.name) + " has an unknown kind");
        if (!std::isfinite(p.initial) || (p.kind != graph::Kind::number && p.initial != 0 && p.initial != 1))
            reject("Graph parameter " + quote(p.name) + " has the initial value " + std::to_string(p.initial) +
                   ". Use a finite number, or 0 or 1 for a flag or trigger");
        if (p.kind == graph::Kind::trigger && !(p.lasts > 0))
            reject("Graph trigger " + quote(p.name) + " lasts " + std::to_string(p.lasts) +
                   " seconds. Use more than zero, or infinity to wait until a transition fires");
        params_.push_back({p.name, p.kind, p.initial, p.lasts});
    }
    const auto paramOf = [&](std::string_view name, const std::string& where, bool numberOnly) {
        for (std::size_t i = 0; i < params_.size(); ++i)
            if (params_[i].name == name) {
                if (numberOnly && params_[i].kind != graph::Kind::number)
                    reject(where + " needs a number parameter, but " + quote(name) + " is a flag or trigger");
                return static_cast<int>(i);
            }
        reject(where + " names the parameter " + quote(name) + ", which the graph does not declare. Its parameters are " +
               listing(params_, [](const Param& p) { return std::string_view(p.name); }));
    };

    // Layers, states and transitions.
    if (description.layers.empty())
        reject("Graph needs at least one layer with at least one state");
    for (std::size_t l = 0; l < description.layers.size(); ++l) {
        const auto& in = description.layers[l];
        const std::string where = "Graph layer " + quote(in.name);
        if (in.name.empty())
            reject("Graph layer " + std::to_string(l) + " needs a name");
        for (const auto& other : layers_)
            if (other.name == in.name)
                reject(where + " is declared twice");
        if (in.states.empty())
            reject(where + " needs at least one state");
        Layer layer;
        layer.name = in.name;
        layer.blend = in.blend;
        if (in.blend != graph::Blend::override && in.blend != graph::Blend::additive)
            reject(where + " has an unknown blend");
        if (!std::isfinite(in.weight) || in.weight < 0 || in.weight > 1)
            reject(where + " has the weight " + std::to_string(in.weight) + ". Use a value in [0, 1]");
        layer.weight = in.weight;
        layer.weightScale = in.weightScale.empty() ? -1 : paramOf(in.weightScale, where + " weightScale", true);
        if (l == 0 && (in.blend != graph::Blend::override || in.weight != 1 || layer.weightScale >= 0 ||
                       !in.mask.empty()))
            reject(where + " is the base layer. It overrides the whole skeleton at weight 1. Move the mask, "
                           "additive blend or weight to a later layer");
        if (!in.mask.empty()) {
            layer.mask.assign(rig.bones.size(), 0.f);
            for (const auto& entry : in.mask) {
                int joint = jointOf(entry.joint, where + " mask");
                if (!std::isfinite(entry.weight) || entry.weight < 0 || entry.weight > 1)
                    reject(where + " mask weight for " + quote(entry.joint) + " must be in [0, 1]");
                for (std::size_t j = static_cast<std::size_t>(joint); j < rig.bones.size(); ++j)
                    if (static_cast<int>(j) == joint ||
                        (entry.descendants && descends(rig, joint, static_cast<int>(j))))
                        layer.mask[j] = entry.weight;
            }
        }
        for (const auto& s : in.states) {
            const std::string at = where + " state " + quote(s.name);
            if (s.name.empty())
                reject(where + " has a state without a name");
            for (const auto& other : layer.states)
                if (other.name == s.name)
                    reject(at + " is declared twice");
            State state;
            state.name = s.name;
            state.loop = s.loop;
            if (!std::isfinite(s.speed))
                reject(at + " has a nonfinite speed");
            state.speed = s.speed;
            state.speedScale = s.speedScale.empty() ? -1 : paramOf(s.speedScale, at + " speedScale", true);
            if (s.clip.empty() == s.samples.empty())
                reject(at + " needs either a clip or blend-space samples, not " +
                       (s.clip.empty() ? "neither" : "both"));
            if (!s.clip.empty()) {
                state.clip = clipOf(s.clip, at);
                if (!s.x.empty() || !s.y.empty())
                    reject(at + " plays one clip, so it takes no blend parameters x or y");
            } else {
                if (s.x.empty())
                    reject(at + " is a blend space. Name its parameter in x");
                state.x = paramOf(s.x, at + " x", true);
                state.dimensions = s.y.empty() ? 1 : 2;
                if (state.dimensions == 2)
                    state.y = paramOf(s.y, at + " y", true);
                for (const auto& sample : s.samples) {
                    int clip = clipOf(sample.clip, at + " sample");
                    if (!finite(sample.at))
                        reject(at + " sample " + quote(sample.clip) + " has a nonfinite position");
                    glm::vec2 point = state.dimensions == 1 ? glm::vec2(sample.at.x, 0) : sample.at;
                    for (const auto& other : state.samples)
                        if (other.at == point)
                            reject(at + " places the samples " + quote(rig.clips[other.clip].name) + " and " +
                                   quote(sample.clip) + " at the same position");
                    state.samples.push_back({clip, point, rig.clips[static_cast<std::size_t>(clip)].duration});
                }
                mostSamples_ = std::max(mostSamples_, state.samples.size());
                if (state.dimensions == 1) {
                    for (std::size_t i = 0; i < state.samples.size(); ++i)
                        state.sorted.push_back(static_cast<int>(i));
                    std::sort(state.sorted.begin(), state.sorted.end(), [&](int a, int b) {
                        return state.samples[static_cast<std::size_t>(a)].at.x <
                               state.samples[static_cast<std::size_t>(b)].at.x;
                    });
                } else {
                    if (state.samples.size() < 3)
                        reject(at + " is a 2D blend space and needs at least three samples");
                    std::vector<glm::dvec2> points;
                    glm::dvec2 low(std::numeric_limits<double>::max()), high(-std::numeric_limits<double>::max());
                    for (const auto& sample : state.samples) {
                        low = glm::min(low, glm::dvec2(sample.at));
                        high = glm::max(high, glm::dvec2(sample.at));
                    }
                    auto extent = glm::max(high - low, glm::dvec2(1e-30));
                    for (const auto& sample : state.samples)
                        points.push_back((glm::dvec2(sample.at) - low) / extent);
                    double hull = hullArea(points);
                    if (!(hull > 1e-9))
                        reject(at + " is a 2D blend space whose samples lie on one line. Move one off the line or "
                                    "use a 1D space");
                    state.triangles = triangulate(points);
                    double covered = 0;
                    for (const auto& t : state.triangles) {
                        auto u = points[t[1]] - points[t[0]], v = points[t[2]] - points[t[0]];
                        covered += (u.x * v.y - u.y * v.x) / 2;
                    }
                    if (state.triangles.empty() || std::abs(covered - hull) > 1e-9 * std::max(1.0, hull))
                        reject(at + " could not be triangulated. Spread its samples apart");
                }
            }
            layer.states.push_back(std::move(state));
        }
        const auto stateOf = [&](std::string_view name, const std::string& context) {
            for (std::size_t i = 0; i < layer.states.size(); ++i)
                if (layer.states[i].name == name)
                    return static_cast<int>(i);
            reject(context + " names the state " + quote(name) + ", which " + where + " does not have. Its states are " +
                   listing(layer.states, [](const State& s) { return std::string_view(s.name); }));
        };
        for (std::size_t t = 0; t < in.transitions.size(); ++t) {
            const auto& tr = in.transitions[t];
            const std::string at = where + " transition " + std::to_string(t) + " (" +
                                   (tr.from.empty() ? std::string("any") : tr.from) + " to " + tr.to + ")";
            Transition out;
            out.from = tr.from.empty() ? -1 : stateOf(tr.from, at);
            out.to = stateOf(tr.to, at);
            if (!std::isfinite(tr.seconds) || tr.seconds < 0)
                reject(at + " has the duration " + std::to_string(tr.seconds) + " seconds. Use zero or more");
            if (!std::isfinite(tr.exitTime) || tr.exitTime > 1)
                reject(at + " has the exit time " + std::to_string(tr.exitTime) +
                       ". Use a normalized time in [0, 1], or a negative value for none");
            if (tr.when.empty() && tr.exitTime < 0)
                reject(at + " has neither conditions nor an exit time, so it would fire at once");
            if (tr.ease != graph::Ease::linear && tr.ease != graph::Ease::smooth && tr.ease != graph::Ease::in &&
                tr.ease != graph::Ease::out)
                reject(at + " has an unknown ease");
            for (const auto& c : tr.when) {
                int p = paramOf(c.parameter, at, false);
                auto kind = params_[static_cast<std::size_t>(p)].kind;
                bool numeric = c.is == graph::Is::greater || c.is == graph::Is::less || c.is == graph::Is::atLeast ||
                               c.is == graph::Is::atMost;
                bool known = numeric || c.is == graph::Is::set || c.is == graph::Is::clear;
                if (!known)
                    reject(at + " tests " + quote(c.parameter) + " with an unknown comparison");
                if (numeric != (kind == graph::Kind::number) || (kind == graph::Kind::trigger && c.is != graph::Is::set))
                    reject(at + " compares " + quote(c.parameter) +
                           " the wrong way. Numbers use greater, less, atLeast or atMost, flags set or clear, "
                           "triggers set");
                if (!std::isfinite(c.value))
                    reject(at + " compares " + quote(c.parameter) + " with a nonfinite value");
                out.when.push_back({p, c.is, c.value});
            }
            out.seconds = tr.seconds;
            out.exitTime = tr.exitTime < 0 ? -1.f : tr.exitTime;
            out.ease = tr.ease;
            out.priority = tr.priority;
            out.syncPhase = tr.syncPhase;
            layer.transitions.push_back(std::move(out));
        }
        std::stable_sort(layer.transitions.begin(), layer.transitions.end(),
                         [](const Transition& a, const Transition& b) { return a.priority > b.priority; });
        layers_.push_back(std::move(layer));
    }

    // Markers.
    marks_.resize(rig.clips.size());
    for (const auto& marker : description.markers) {
        const std::string where = "Graph marker " + quote(marker.name);
        if (marker.name.empty())
            reject("Graph markers need a name");
        int clip = clipOf(marker.clip, where);
        double duration = rig.clips[static_cast<std::size_t>(clip)].duration;
        if (!std::isfinite(marker.time) || marker.time < 0 || marker.time > duration)
            reject(where + " is at " + std::to_string(marker.time) + " seconds, outside " + quote(marker.clip) +
                   ", which lasts " + std::to_string(duration) + " seconds");
        marks_[static_cast<std::size_t>(clip)].push_back({marker.time, marker.name});
    }
    for (auto& list : marks_)
        std::stable_sort(list.begin(), list.end(), [](const Mark& a, const Mark& b) { return a.time < b.time; });
    // Each state fires its markers from its normalized phase. In a blend space a marker name
    // must sit at the same fractions of every sample clip that has it, so it fires once.
    const auto fraction = [&](int clip, double seconds) {
        double d = rig.clips[static_cast<std::size_t>(clip)].duration;
        return d > 0 ? seconds / d : 0.0;
    };
    for (auto& layer : layers_)
        for (auto& state : layer.states) {
            if (state.samples.empty()) {
                for (const auto& mark : marks_[static_cast<std::size_t>(state.clip)])
                    state.marks.push_back({fraction(state.clip, mark.time), mark.name, {{0, mark.time}}});
            } else {
                const std::string at = "Graph layer " + quote(layer.name) + " state " + quote(state.name);
                for (std::size_t i = 0; i < state.samples.size(); ++i) {
                    const int clip = state.samples[i].clip;
                    for (const auto& mark : marks_[static_cast<std::size_t>(clip)]) {
                        // Skip names an earlier sample introduced; they were matched there.
                        bool seen = false;
                        for (const auto& m : state.marks)
                            seen = seen || m.name == mark.name;
                        if (seen)
                            continue;
                        std::vector<const Mark*> first;
                        for (const auto& m : marks_[static_cast<std::size_t>(clip)])
                            if (m.name == mark.name)
                                first.push_back(&m);
                        std::vector<StateMark> added;
                        for (const auto* m : first)
                            added.push_back({fraction(clip, m->time), m->name, {{static_cast<int>(i), m->time}}});
                        for (std::size_t o = i + 1; o < state.samples.size(); ++o) {
                            const int other = state.samples[o].clip;
                            std::vector<const Mark*> list;
                            for (const auto& m : marks_[static_cast<std::size_t>(other)])
                                if (m.name == mark.name)
                                    list.push_back(&m);
                            if (list.empty())
                                continue;
                            if (list.size() != first.size())
                                reject(at + " has the marker " + quote(mark.name) + " " + std::to_string(first.size()) +
                                       " times in " + quote(rig.clips[static_cast<std::size_t>(clip)].name) + " but " +
                                       std::to_string(list.size()) + " times in " +
                                       quote(rig.clips[static_cast<std::size_t>(other)].name) +
                                       ". In a blend space, give every clip with a marker the same ones at the same fractions");
                            for (std::size_t k = 0; k < list.size(); ++k) {
                                double f = fraction(other, list[k]->time);
                                if (std::abs(f - added[k].phase) > 1e-3)
                                    reject(at + " has the marker " + quote(mark.name) + " at " + percent(added[k].phase) +
                                           " of " + quote(rig.clips[static_cast<std::size_t>(clip)].name) + " but at " +
                                           percent(f) + " of " + quote(rig.clips[static_cast<std::size_t>(other)].name) +
                                           ". In a blend space, put markers with one name at the same fractions of every clip");
                                added[k].carriers.push_back({static_cast<int>(o), list[k]->time});
                            }
                        }
                        for (auto& m : added)
                            state.marks.push_back(std::move(m));
                    }
                }
            }
            std::stable_sort(state.marks.begin(), state.marks.end(),
                             [](const StateMark& a, const StateMark& b) { return a.phase < b.phase; });
            mostMarks_ = std::max(mostMarks_, state.marks.size());
        }

    // Root motion.
    if (!description.rootMotion.empty()) {
        root_.joint = jointOf(description.rootMotion, "Graph rootMotion");
        glm::mat4 parent(1);
        for (int j = rig.bones[static_cast<std::size_t>(root_.joint)].parent; j >= 0;
             j = rig.bones[static_cast<std::size_t>(j)].parent) {
            auto rest = rig.bones[static_cast<std::size_t>(j)].rest;
            rest.rotation = glm::normalize(rest.rotation);
            parent = matrix(rest) * parent;
        }
        glm::mat3 basis(parent);
        float determinant = glm::determinant(basis);
        if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12f)
            reject("Graph rootMotion joint " + quote(description.rootMotion) + " has a collapsed parent transform");
        root_.parent = parent;
        root_.inverseParent = glm::inverse(parent);
        root_.parentRotation =
            glm::normalize(glm::quat_cast(glm::mat3(glm::normalize(basis[0]), glm::normalize(basis[1]),
                                                    glm::normalize(basis[2]))));
        rootClips_.resize(rig.clips.size());
        for (std::size_t c = 0; c < rig.clips.size(); ++c) {
            auto& info = rootClips_[c];
            for (const auto& track : rig.clips[c].tracks) {
                if (track.target != static_cast<uint32_t>(root_.joint))
                    continue;
                if (track.channel == Channel::translation)
                    info.translation = &track;
                else if (track.channel == Channel::rotation)
                    info.rotation = &track;
            }
            if (info.rotation) {
                bool cubic = info.rotation->interpolation == Interpolation::cubic;
                for (std::size_t k = 0; k < info.rotation->times.size(); ++k) {
                    auto q = glm::normalize(asQuat(info.rotation->values[cubic ? 3 * k + 1 : k]));
                    float raw = twistYaw(root_.parentRotation * q);
                    info.keyRaw.push_back(raw);
                    info.keyYaw.push_back(k ? info.keyYaw.back() + wrapPi(raw - info.keyRaw[k - 1]) : raw);
                }
            }
            info.start = rootPosition(static_cast<int>(c), 0);
            info.startYaw = rootYaw(static_cast<int>(c), 0);
        }
    }

    // IK.
    for (const auto& limb : description.limbs) {
        const std::string where = "Graph limb " + quote(limb.name);
        if (limb.name.empty())
            reject("Graph limbs need a name");
        for (const auto& other : limbs_)
            if (other.name == limb.name)
                reject(where + " is declared twice");
        Limb out{limb.name, jointOf(limb.upper, where), jointOf(limb.middle, where), jointOf(limb.end, where)};
        if (!descends(rig, out.upper, out.middle) || !descends(rig, out.middle, out.end))
            reject(where + " needs " + quote(limb.upper) + ", " + quote(limb.middle) + " and " + quote(limb.end) +
                   " to form one chain, each an ancestor of the next");
        limbs_.push_back(std::move(out));
    }
    for (const auto& look : description.looks) {
        const std::string where = "Graph look " + quote(look.name);
        if (look.name.empty())
            reject("Graph looks need a name");
        for (const auto& other : looks_)
            if (other.name == look.name)
                reject(where + " is declared twice");
        if (look.chain.empty())
            reject(where + " needs at least one joint in its chain");
        Look out;
        out.name = look.name;
        for (std::size_t i = 0; i < look.chain.size(); ++i) {
            out.chain.push_back(jointOf(look.chain[i], where));
            if (i && !descends(rig, out.chain[i - 1], out.chain[i]))
                reject(where + " needs each joint to descend from the one before it, but " + quote(look.chain[i]) +
                       " does not descend from " + quote(look.chain[i - 1]));
        }
        if (!finite(look.forward) || glm::length(look.forward) < 1e-6f)
            reject(where + " needs a finite, nonzero forward axis");
        out.forward = glm::normalize(look.forward);
        if (look.limits.size() != 1 && look.limits.size() != look.chain.size())
            reject(where + " needs one limit, or one per joint (" + std::to_string(look.chain.size()) + ")");
        for (float limit : look.limits)
            if (!std::isfinite(limit) || limit < 0 || limit > glm::pi<float>())
                reject(where + " has the limit " + std::to_string(limit) + ". Use radians in [0, pi]");
        out.limits.assign(look.chain.size(), look.limits.front());
        if (look.limits.size() == look.chain.size())
            out.limits = look.limits;
        looks_.push_back(std::move(out));
    }
}

int Graph::parameter(std::string_view name) const {
    for (std::size_t i = 0; i < params_.size(); ++i)
        if (params_[i].name == name)
            return static_cast<int>(i);
    reject("The graph has no parameter " + quote(name) + ". Its parameters are " +
           listing(params_, [](const Param& p) { return std::string_view(p.name); }));
}
int Graph::layer(std::string_view name) const {
    for (std::size_t i = 0; i < layers_.size(); ++i)
        if (layers_[i].name == name)
            return static_cast<int>(i);
    reject("The graph has no layer " + quote(name) + ". Its layers are " +
           listing(layers_, [](const Layer& l) { return std::string_view(l.name); }));
}
int Graph::state(int layerIndex, std::string_view name) const {
    if (layerIndex < 0 || static_cast<std::size_t>(layerIndex) >= layers_.size())
        reject("The graph has no layer " + std::to_string(layerIndex));
    const auto& states = layers_[static_cast<std::size_t>(layerIndex)].states;
    for (std::size_t i = 0; i < states.size(); ++i)
        if (states[i].name == name)
            return static_cast<int>(i);
    reject("Graph layer " + quote(layers_[static_cast<std::size_t>(layerIndex)].name) + " has no state " + quote(name) +
           ". Its states are " + listing(states, [](const State& s) { return std::string_view(s.name); }));
}
int Graph::limb(std::string_view name) const {
    for (std::size_t i = 0; i < limbs_.size(); ++i)
        if (limbs_[i].name == name)
            return static_cast<int>(i);
    reject("The graph has no limb " + quote(name) + ". Its limbs are " +
           listing(limbs_, [](const Limb& l) { return std::string_view(l.name); }));
}
int Graph::look(std::string_view name) const {
    for (std::size_t i = 0; i < looks_.size(); ++i)
        if (looks_[i].name == name)
            return static_cast<int>(i);
    reject("The graph has no look " + quote(name) + ". Its looks are " +
           listing(looks_, [](const Look& l) { return std::string_view(l.name); }));
}
std::string_view Graph::stateName(int layerIndex, int stateIndex) const {
    if (layerIndex < 0 || static_cast<std::size_t>(layerIndex) >= layers_.size())
        return {};
    const auto& states = layers_[static_cast<std::size_t>(layerIndex)].states;
    if (stateIndex < 0 || static_cast<std::size_t>(stateIndex) >= states.size())
        return {};
    return states[static_cast<std::size_t>(stateIndex)].name;
}

void Graph::weights(int layerIndex, int stateIndex, glm::vec2 at, std::span<float> out) const {
    if (stateName(layerIndex, stateIndex).empty())
        reject("The graph has no state " + std::to_string(stateIndex) + " in layer " + std::to_string(layerIndex));
    const auto& s = layers_[static_cast<std::size_t>(layerIndex)].states[static_cast<std::size_t>(stateIndex)];
    if (out.size() != std::max<std::size_t>(1, s.samples.size()))
        reject("Graph::weights needs one output per sample of state " + quote(s.name));
    if (!finite(at))
        reject("Graph::weights needs a finite position");
    blendWeights(s, at, out);
}

void Graph::blendWeights(const State& s, glm::vec2 at, std::span<float> out) const {
    std::fill(out.begin(), out.end(), 0.f);
    if (s.samples.empty()) {
        out[0] = 1;
        return;
    }
    if (s.dimensions == 1) {
        const auto& order = s.sorted;
        auto x = [&](std::size_t i) { return s.samples[static_cast<std::size_t>(order[i])].at.x; };
        if (at.x <= x(0)) {
            out[static_cast<std::size_t>(order.front())] = 1;
            return;
        }
        if (at.x >= x(order.size() - 1)) {
            out[static_cast<std::size_t>(order.back())] = 1;
            return;
        }
        std::size_t i = 0;
        while (i + 2 < order.size() && at.x >= x(i + 1))
            ++i;
        float t = (at.x - x(i)) / (x(i + 1) - x(i));
        out[static_cast<std::size_t>(order[i])] = 1 - t;
        out[static_cast<std::size_t>(order[i + 1])] += t;
        return;
    }
    // Barycentric weights inside a triangle.
    const auto barycentric = [&](const std::array<int, 3>& t, glm::dvec2 p, glm::dvec3& w) {
        glm::dvec2 a = s.samples[static_cast<std::size_t>(t[0])].at, b = s.samples[static_cast<std::size_t>(t[1])].at,
                   c = s.samples[static_cast<std::size_t>(t[2])].at;
        auto v0 = b - a, v1 = c - a, v2 = p - a;
        double d00 = glm::dot(v0, v0), d01 = glm::dot(v0, v1), d11 = glm::dot(v1, v1);
        double d20 = glm::dot(v2, v0), d21 = glm::dot(v2, v1);
        double denominator = d00 * d11 - d01 * d01;
        double v = (d11 * d20 - d01 * d21) / denominator, u = (d00 * d21 - d01 * d20) / denominator;
        w = {1 - v - u, v, u};
    };
    // Some compilers fuse the products above, which leaves a rounding error at a sample.
    for (std::size_t i = 0; i < s.samples.size(); ++i)
        if (s.samples[i].at == at) {
            out[i] = 1;
            return;
        }
    glm::dvec2 p(at);
    constexpr double inside = -1e-9;
    for (const auto& t : s.triangles) {
        glm::dvec3 w;
        barycentric(t, p, w);
        if (w.x >= inside && w.y >= inside && w.z >= inside) {
            w = glm::max(w, glm::dvec3(0));
            double sum = w.x + w.y + w.z;
            for (int k = 0; k < 3; ++k)
                out[static_cast<std::size_t>(t[static_cast<std::size_t>(k)])] = static_cast<float>(w[k] / sum);
            return;
        }
    }
    // Outside the hull: the nearest point on any triangle edge lies on the hull.
    double best = std::numeric_limits<double>::max();
    int first = 0, second = 0;
    double along = 0;
    for (const auto& t : s.triangles)
        for (int k = 0; k < 3; ++k) {
            int i = t[static_cast<std::size_t>(k)], j = t[static_cast<std::size_t>((k + 1) % 3)];
            glm::dvec2 a = s.samples[static_cast<std::size_t>(i)].at, b = s.samples[static_cast<std::size_t>(j)].at;
            auto edge = b - a;
            double f = glm::clamp(glm::dot(p - a, edge) / glm::dot(edge, edge), 0.0, 1.0);
            double distance = glm::length(p - (a + edge * f));
            if (distance < best) {
                best = distance;
                first = i;
                second = j;
                along = f;
            }
        }
    out[static_cast<std::size_t>(first)] = static_cast<float>(1 - along);
    out[static_cast<std::size_t>(second)] = static_cast<float>(along);
}

glm::vec3 Graph::rootPosition(int clip, float seconds) const {
    const auto& info = rootClips_[static_cast<std::size_t>(clip)];
    glm::vec3 local = info.translation ? glm::vec3(sampleTrack(*info.translation, seconds))
                                       : rig_->bones[static_cast<std::size_t>(root_.joint)].rest.translation;
    return glm::vec3(root_.parent * glm::vec4(local, 1));
}
float Graph::rootYaw(int clip, float seconds) const {
    const auto& info = rootClips_[static_cast<std::size_t>(clip)];
    if (!info.rotation)
        return twistYaw(root_.parentRotation *
                        glm::normalize(rig_->bones[static_cast<std::size_t>(root_.joint)].rest.rotation));
    auto q = glm::normalize(asQuat(sampleTrack(*info.rotation, seconds)));
    float raw = twistYaw(root_.parentRotation * q);
    const auto& times = info.rotation->times;
    auto next = std::upper_bound(times.begin(), times.end(), seconds);
    std::size_t k = next == times.begin() ? 0 : static_cast<std::size_t>(next - times.begin() - 1);
    return info.keyYaw[k] + wrapPi(raw - info.keyRaw[k]);
}

// ---------------------------------------------------------------------------------------
// Playing a graph

Animator::Animator(const Graph& graph) : graph_(&graph) {
    values_.clear();
    for (const auto& p : graph.params_)
        values_.push_back(p.initial);
    reaches_.assign(graph.limbs_.size(), {});
    aims_.assign(graph.looks_.size(), {});
    allocate();
    runs_.assign(graph.layers_.size(), {});
    for (std::size_t l = 0; l < runs_.size(); ++l) {
        auto& run = runs_[l];
        run.current = {0, entry(graph.layers_[l].states[0], values_), true};
        run.snapshot = run.out = scratch_;
        run.currentWeights.resize(graph.mostSamples_), run.sourceWeights.resize(graph.mostSamples_);
    }
    (void)update(0);
}

// A one-shot that plays backward starts at its end.
double Animator::entry(const Graph::State& s, std::span<const float> values) const {
    float r = s.speed * (s.speedScale >= 0 ? values[static_cast<std::size_t>(s.speedScale)] : 1.f);
    return r < 0 && !s.loop ? 1.0 : 0.0;
}

void Animator::allocate() {
    const auto& rig = graph_->rig();
    Pose rest;
    rest.local.resize(rig.bones.size());
    for (std::size_t i = 0; i < rig.bones.size(); ++i) {
        rest.local[i] = rig.bones[i].rest;
        rest.local[i].rotation = glm::normalize(rest.local[i].rotation);
    }
    for (const auto& m : rig.morphs)
        rest.weights.push_back(m.rest);
    scratch_ = other_ = final_ = rest;
    world_.assign(rig.bones.size(), glm::mat4(1));
    original_.assign(rig.bones.size(), {});
    reserveEvents();
}

// Each layer advances at most two states an update, and each fires at most eventLoops + 1
// passes over its markers, so this capacity is never exceeded.
void Animator::reserveEvents() {
    events_.clear();
    events_.reserve(8 + 2 * (static_cast<std::size_t>(eventLoops) + 1) * graph_->mostMarks_ * graph_->layers_.size());
    waited_.assign(graph_->params_.size(), 0);
    consumed_.assign(graph_->params_.size(), 0);
}

void Animator::bind(const Graph& next, float blendSeconds) {
    if (&next.rig() != &graph_->rig())
        reject("Animator::bind needs a graph built for the same rig");
    if (!std::isfinite(blendSeconds) || blendSeconds < 0)
        reject("Animator::bind needs a blend time of zero or more seconds");
    if (&next == graph_)
        return;
    const Graph& prior = *graph_;
    std::vector<float> values;
    std::vector<double> waited;
    for (const auto& p : next.params_) {
        float value = p.initial;
        double wait = 0;
        for (std::size_t i = 0; i < prior.params_.size(); ++i)
            if (prior.params_[i].name == p.name && prior.params_[i].kind == p.kind) {
                value = values_[i];
                wait = waited_[i];
            }
        values.push_back(value);
        waited.push_back(wait);
    }
    std::vector<Reach> reaches(next.limbs_.size());
    for (std::size_t i = 0; i < next.limbs_.size(); ++i)
        for (std::size_t j = 0; j < prior.limbs_.size(); ++j)
            if (prior.limbs_[j].name == next.limbs_[i].name)
                reaches[i] = reaches_[j];
    std::vector<Aim> aims(next.looks_.size());
    for (std::size_t i = 0; i < next.looks_.size(); ++i)
        for (std::size_t j = 0; j < prior.looks_.size(); ++j)
            if (prior.looks_[j].name == next.looks_[i].name)
                aims[i] = aims_[j];
    std::vector<Run> runs(next.layers_.size());
    for (std::size_t l = 0; l < next.layers_.size(); ++l) {
        auto& run = runs[l];
        run.current = {0, entry(next.layers_[l].states[0], values), true};
        run.snapshot = run.out = scratch_;
        run.currentWeights.resize(next.mostSamples_), run.sourceWeights.resize(next.mostSamples_);
        for (std::size_t k = 0; k < prior.layers_.size(); ++k) {
            if (prior.layers_[k].name != next.layers_[l].name)
                continue;
            const auto& old = runs_[k];
            const auto& name = prior.layers_[k].states[static_cast<std::size_t>(old.current.state)].name;
            for (std::size_t s = 0; s < next.layers_[l].states.size(); ++s)
                if (next.layers_[l].states[s].name == name)
                    run.current = {static_cast<int>(s), old.current.phase, false};
            run.snapshot = old.out;
            // Keep the root travel the old graph showed, as the frozen snapshot does.
            run.velocity = run.frozenVelocity = old.velocity;
            run.blending = run.frozen = blendSeconds > 0;
            run.seconds = blendSeconds;
            run.ease = graph::Ease::smooth;
            run.priority = std::numeric_limits<int>::max();
        }
    }
    graph_ = &next;
    values_ = std::move(values);
    reaches_ = std::move(reaches);
    aims_ = std::move(aims);
    runs_ = std::move(runs);
    reserveEvents();
    waited_ = std::move(waited);
    (void)update(0);
}

void Animator::set(int parameter, float value) {
    if (parameter < 0 || static_cast<std::size_t>(parameter) >= values_.size())
        reject("The graph has no parameter " + std::to_string(parameter));
    const auto& p = graph_->params_[static_cast<std::size_t>(parameter)];
    if (p.kind == graph::Kind::trigger)
        reject("Graph parameter " + quote(p.name) + " is a trigger. Use trigger() to set it");
    if (!std::isfinite(value) || (p.kind == graph::Kind::flag && value != 0 && value != 1))
        reject("Graph parameter " + quote(p.name) + " cannot take the value " + std::to_string(value));
    values_[static_cast<std::size_t>(parameter)] = value;
}
void Animator::trigger(int parameter) {
    if (parameter < 0 || static_cast<std::size_t>(parameter) >= values_.size())
        reject("The graph has no parameter " + std::to_string(parameter));
    const auto& p = graph_->params_[static_cast<std::size_t>(parameter)];
    if (p.kind != graph::Kind::trigger)
        reject("Graph parameter " + quote(p.name) + " is not a trigger. Use set() for it");
    values_[static_cast<std::size_t>(parameter)] = 1;
    waited_[static_cast<std::size_t>(parameter)] = 0;
}
void Animator::reset(int parameter) {
    if (parameter < 0 || static_cast<std::size_t>(parameter) >= values_.size())
        reject("The graph has no parameter " + std::to_string(parameter));
    const auto& p = graph_->params_[static_cast<std::size_t>(parameter)];
    if (p.kind != graph::Kind::trigger)
        reject("Graph parameter " + quote(p.name) + " is not a trigger. Use set() for it");
    values_[static_cast<std::size_t>(parameter)] = 0;
    waited_[static_cast<std::size_t>(parameter)] = 0;
}
float Animator::get(int parameter) const {
    if (parameter < 0 || static_cast<std::size_t>(parameter) >= values_.size())
        reject("The graph has no parameter " + std::to_string(parameter));
    return values_[static_cast<std::size_t>(parameter)];
}
void Animator::reach(int limb, glm::vec3 target, glm::vec3 pole, float weight) {
    if (limb < 0 || static_cast<std::size_t>(limb) >= reaches_.size())
        reject("The graph has no limb " + std::to_string(limb));
    if (!finite(target) || !finite(pole) || !std::isfinite(weight) || weight < 0 || weight > 1)
        reject("Graph limb " + quote(graph_->limbs_[static_cast<std::size_t>(limb)].name) +
               " needs a finite target and pole and a weight in [0, 1]");
    reaches_[static_cast<std::size_t>(limb)] = {target, pole, weight};
}
void Animator::look(int look, glm::vec3 target, float weight) {
    if (look < 0 || static_cast<std::size_t>(look) >= aims_.size())
        reject("The graph has no look " + std::to_string(look));
    if (!finite(target) || !std::isfinite(weight) || weight < 0 || weight > 1)
        reject("Graph look " + quote(graph_->looks_[static_cast<std::size_t>(look)].name) +
               " needs a finite target and a weight in [0, 1]");
    aims_[static_cast<std::size_t>(look)] = {target, weight};
}
int Animator::state(int layer) const {
    return layer >= 0 && static_cast<std::size_t>(layer) < runs_.size() ? runs_[static_cast<std::size_t>(layer)].current.state
                                                                        : -1;
}
double Animator::phase(int layer) const {
    return layer >= 0 && static_cast<std::size_t>(layer) < runs_.size() ? runs_[static_cast<std::size_t>(layer)].current.phase
                                                                        : 0;
}
bool Animator::transitioning(int layer) const {
    return layer >= 0 && static_cast<std::size_t>(layer) < runs_.size() && runs_[static_cast<std::size_t>(layer)].blending;
}

float Animator::rate(const Graph::State& s) const {
    return s.speed * (s.speedScale >= 0 ? values_[static_cast<std::size_t>(s.speedScale)] : 1.f);
}
float Animator::duration(const Graph::State& s, std::span<const float> w) const {
    if (s.samples.empty())
        return graph_->rig().clips[static_cast<std::size_t>(s.clip)].duration;
    float sum = 0;
    for (std::size_t i = 0; i < s.samples.size(); ++i)
        sum += w[i] * s.samples[i].duration;
    return sum;
}

void Animator::sampleClip(int clip, double seconds, Pose& out) const {
    const auto& rig = graph_->rig();
    for (std::size_t i = 0; i < out.local.size(); ++i) {
        out.local[i] = rig.bones[i].rest;
        out.local[i].rotation = glm::normalize(out.local[i].rotation);
    }
    for (std::size_t i = 0; i < out.weights.size(); ++i)
        out.weights[i] = rig.morphs[i].rest;
    float t = static_cast<float>(seconds);
    for (const auto& track : rig.clips[static_cast<std::size_t>(clip)].tracks) {
        auto value = sampleTrack(track, t);
        switch (track.channel) {
        case Channel::translation:
            out.local[track.target].translation = glm::vec3(value);
            break;
        case Channel::rotation: {
            auto q = asQuat(value);
            float norm = glm::dot(q, q);
            if (std::isfinite(norm) && norm > 1e-12f)
                out.local[track.target].rotation = glm::normalize(q);
            break;
        }
        case Channel::scale:
            out.local[track.target].scale = glm::vec3(value);
            break;
        case Channel::weight:
            out.weights[track.target] = value.x;
            break;
        }
    }
    // Play in place: keep the root's planar position and heading at the clip's start.
    const auto& root = graph_->root_;
    if (root.joint < 0)
        return;
    const auto& info = graph_->rootClips_[static_cast<std::size_t>(clip)];
    if (!info.translation && !info.rotation)
        return;
    auto& joint = out.local[static_cast<std::size_t>(root.joint)];
    glm::vec3 actor = glm::vec3(root.parent * glm::vec4(joint.translation, 1));
    actor.x = info.start.x;
    actor.z = info.start.z;
    joint.translation = glm::vec3(root.inverseParent * glm::vec4(actor, 1));
    if (info.rotation) {
        float turn = info.startYaw - graph_->rootYaw(clip, t);
        auto heading = glm::angleAxis(turn, glm::vec3(0, 1, 0));
        joint.rotation = glm::normalize(glm::conjugate(root.parentRotation) * heading * root.parentRotation * joint.rotation);
    }
}

void Animator::sampleState(const Graph::State& s, std::span<const float> w, double phase, Pose& out) {
    const auto& rig = graph_->rig();
    const auto clipTime = [&](int clip, bool loop) {
        double d = rig.clips[static_cast<std::size_t>(clip)].duration;
        return (loop ? phase - std::floor(phase) : glm::clamp(phase, 0.0, 1.0)) * d;
    };
    if (s.samples.empty()) {
        sampleClip(s.clip, clipTime(s.clip, s.loop), out);
        return;
    }
    int contributors = 0, only = 0;
    for (std::size_t i = 0; i < s.samples.size(); ++i)
        if (w[i] > 0) {
            ++contributors;
            only = static_cast<int>(i);
        }
    if (contributors <= 1) {
        const auto& sample = s.samples[static_cast<std::size_t>(only)];
        sampleClip(sample.clip, clipTime(sample.clip, s.loop), out);
        return;
    }
    bool first = true;
    for (std::size_t i = 0; i < s.samples.size(); ++i) {
        float f = w[i];
        if (!(f > 0))
            continue;
        sampleClip(s.samples[i].clip, clipTime(s.samples[i].clip, s.loop), first ? out : scratch_);
        if (first) {
            for (auto& t : out.local) {
                t.translation *= f;
                t.rotation = t.rotation * f;
                t.scale *= f;
            }
            for (auto& m : out.weights)
                m *= f;
            first = false;
            continue;
        }
        for (std::size_t j = 0; j < out.local.size(); ++j) {
            auto& a = out.local[j];
            const auto& b = scratch_.local[j];
            a.translation += b.translation * f;
            a.rotation = a.rotation + (glm::dot(a.rotation, b.rotation) < 0 ? -f : f) * b.rotation;
            a.scale += b.scale * f;
        }
        for (std::size_t j = 0; j < out.weights.size(); ++j)
            out.weights[j] += scratch_.weights[j] * f;
    }
    for (auto& t : out.local)
        t.rotation = glm::normalize(t.rotation);
}

RootMotion Animator::clipMotion(int clip, double from, double to, bool loop) const {
    const auto& g = *graph_;
    if (g.root_.joint < 0)
        return {};
    const auto& info = g.rootClips_[static_cast<std::size_t>(clip)];
    double d = g.rig().clips[static_cast<std::size_t>(clip)].duration;
    if ((!info.translation && !info.rotation) || !(d > 0) || from == to)
        return {};
    // Within one pass through the clip, a <= b, in the actor's frame at a.
    const auto segment = [&](double a, double b) {
        float ta = static_cast<float>(a), tb = static_cast<float>(b);
        float yawA = g.rootYaw(clip, ta);
        auto travel = g.rootPosition(clip, tb) - g.rootPosition(clip, ta);
        travel.y = 0;
        return RootMotion{turnY(-(yawA - info.startYaw), travel), g.rootYaw(clip, tb) - yawA};
    };
    if (!loop) {
        double a = glm::clamp(from, 0.0, d), b = glm::clamp(to, 0.0, d);
        return a <= b ? segment(a, b) : invert(segment(b, a));
    }
    if (to < from)
        return invert(clipMotion(clip, to, from, loop));
    double k0 = std::floor(from / d), k1 = std::floor(to / d);
    double r0 = from - k0 * d, r1 = to - k1 * d;
    if (k0 == k1)
        return segment(r0, r1);
    RootMotion m = segment(r0, d);
    const RootMotion whole = segment(0, d);
    // Very long steps keep at most this many whole cycles.
    double cycles = std::min(k1 - k0 - 1, 4096.0);
    for (double k = 0; k < cycles; ++k)
        m = compose(m, whole);
    return compose(m, segment(0, r1));
}

void Animator::advance(int layer, Playing& playing, std::span<const float> w, double dt, float weight,
                       RootMotion* motion, double& before, double& after) {
    const auto& s = graph_->layers_[static_cast<std::size_t>(layer)].states[static_cast<std::size_t>(playing.state)];
    const auto& rig = graph_->rig();
    double d = duration(s, w);
    double r = rate(s);
    before = playing.phase;
    after = before + (d > 0 ? dt * r / d : 0.0);
    if (!s.loop)
        after = glm::clamp(after, 0.0, 1.0);
    if (after == before) {
        if (motion)
            *motion = {};
        return;
    }
    // Markers fire from the normalized phase. In a blend space each fires once, weighted by
    // the samples that carry it; the heaviest of them names the clip and time.
    bool forward = after > before;
    if (!s.marks.empty() && (forward || reverse_)) {
        const double span = after - before;
        const auto emit = [&](double when, const Graph::StateMark& mark) {
            float carried = 0, best = -1;
            int clip = s.clip;
            double seconds = mark.carriers.front().second;
            for (const auto& [sample, time] : mark.carriers) {
                float f = s.samples.empty() ? 1.f : w[static_cast<std::size_t>(sample)];
                if (!(f > 0))
                    continue;
                carried += f;
                if (f > best) {
                    best = f;
                    clip = s.samples.empty() ? s.clip : s.samples[static_cast<std::size_t>(sample)].clip;
                    seconds = time;
                }
            }
            if (!(carried > 0))
                return;
            if (events_.size() == events_.capacity()) {
                ++dropped_;
                return;
            }
            float at = static_cast<float>(glm::clamp((when - before) / span, 0.0, 1.0));
            events_.push_back({mark.name, layer, playing.state, clip, weight * std::min(carried, 1.f), seconds, at});
        };
        const auto hit = [&](double when) {
            return forward ? (when > before || (playing.fresh && when == before)) && when <= after
                           : (when < before || (playing.fresh && when == before)) && when >= after;
        };
        const auto& marks = s.marks;
        if (!s.loop) {
            for (std::size_t i = 0; i < marks.size(); ++i) {
                const auto& mark = forward ? marks[i] : marks[marks.size() - 1 - i];
                if (hit(mark.phase))
                    emit(mark.phase, mark);
            }
        } else {
            double k0 = std::floor(std::min(before, after)), k1 = std::floor(std::max(before, after));
            double cycles = std::min(k1 - k0, eventLoops);
            for (double c = 0; c <= cycles; ++c) {
                double k = forward ? k0 + c : k1 - c;
                for (std::size_t i = 0; i < marks.size(); ++i) {
                    const auto& mark = forward ? marks[i] : marks[marks.size() - 1 - i];
                    if (hit(k + mark.phase))
                        emit(k + mark.phase, mark);
                }
            }
            // The remaining passes are only counted. All but the last of them are complete.
            if (const double rest = std::min(k1 - k0 - cycles, 1e15); rest > 0)
                for (const auto& mark : marks)
                    if (s.samples.empty() || std::any_of(mark.carriers.begin(), mark.carriers.end(), [&](const auto& carrier) {
                            return w[static_cast<std::size_t>(carrier.first)] > 0;
                        }))
                        dropped_ += static_cast<std::uint64_t>(rest - 1) + (hit((forward ? k1 : k0) + mark.phase) ? 1 : 0);
        }
    }
    if (motion) {
        *motion = {};
        if (s.samples.empty()) {
            double clipLength = rig.clips[static_cast<std::size_t>(s.clip)].duration;
            *motion = clipMotion(s.clip, before * clipLength, after * clipLength, s.loop);
        } else {
            for (std::size_t i = 0; i < s.samples.size(); ++i) {
                if (!(w[i] > 0))
                    continue;
                double clipLength = s.samples[i].duration;
                auto m = clipMotion(s.samples[i].clip, before * clipLength, after * clipLength, s.loop);
                motion->translation += m.translation * w[i];
                motion->yaw += m.yaw * w[i];
            }
        }
    }
    playing.fresh = false;
    playing.phase = s.loop ? after - std::floor(after) : after;
}

bool Animator::passes(const Graph::Transition& t, double before, double after, bool loop, bool backward) const {
    for (const auto& c : t.when) {
        float v = values_[static_cast<std::size_t>(c.parameter)];
        bool ok = false;
        switch (c.is) {
        case graph::Is::greater:
            ok = v > c.value;
            break;
        case graph::Is::less:
            ok = v < c.value;
            break;
        case graph::Is::atLeast:
            ok = v >= c.value;
            break;
        case graph::Is::atMost:
            ok = v <= c.value;
            break;
        case graph::Is::set:
            ok = v != 0;
            break;
        case graph::Is::clear:
            ok = v == 0;
            break;
        }
        if (!ok)
            return false;
    }
    if (t.exitTime < 0)
        return true;
    // Exit time counts in the direction of play, so a backward state reaches 0.9 near its start.
    double exit = t.exitTime;
    if (!loop)
        return (backward ? 1 - after : after) >= exit;
    if (backward) {
        before = -before;
        after = -after;
    }
    // Reached this cycle, or crossed between the previous and this update.
    bool crossed = after > before && std::floor(after - exit) > std::floor(before - exit);
    return crossed || (after >= before && after - std::floor(after) >= exit);
}

void Animator::blendInto(const Pose& from, Pose& to, float f) {
    if (f >= 1)
        return;
    if (f <= 0) {
        to.local = from.local;
        to.weights = from.weights;
        return;
    }
    for (std::size_t i = 0; i < to.local.size(); ++i) {
        const auto& a = from.local[i];
        auto& b = to.local[i];
        b.translation = glm::mix(a.translation, b.translation, f);
        b.rotation = nlerp(a.rotation, b.rotation, f);
        b.scale = glm::mix(a.scale, b.scale, f);
    }
    for (std::size_t i = 0; i < to.weights.size(); ++i)
        to.weights[i] = glm::mix(from.weights[i], to.weights[i], f);
}

void Animator::stateWeights(const Graph::State& s, std::span<float> w) const {
    glm::vec2 at(s.x >= 0 ? values_[static_cast<std::size_t>(s.x)] : 0.f,
                 s.y >= 0 ? values_[static_cast<std::size_t>(s.y)] : 0.f);
    graph_->blendWeights(s, at, w.first(std::max<std::size_t>(1, s.samples.size())));
}

float Animator::layerWeight(std::size_t l) const {
    const auto& layer = graph_->layers_[l];
    float weight = layer.weight;
    if (layer.weightScale >= 0)
        weight *= glm::clamp(values_[static_cast<std::size_t>(layer.weightScale)], 0.f, 1.f);
    return weight;
}

void Animator::layerPose(std::size_t l, Run& run) {
    const auto& layer = graph_->layers_[l];
    const auto& current = layer.states[static_cast<std::size_t>(run.current.state)];
    sampleState(current, run.currentWeights, run.current.phase, run.out);
    if (!run.blending)
        return;
    float f = ease(run.ease, run.seconds > 0 ? static_cast<float>(run.elapsed / run.seconds) : 1.f);
    if (run.frozen) {
        blendInto(run.snapshot, run.out, f);
        return;
    }
    const auto& source = layer.states[static_cast<std::size_t>(run.source.state)];
    sampleState(source, run.sourceWeights, run.source.phase, other_);
    blendInto(other_, run.out, f);
}

bool Animator::update(double dt) {
    if (!std::isfinite(dt) || dt < 0)
        return false;
    events_.clear();
    dropped_ = 0;
    motion_ = {};
    solved_ = false;
    for (std::size_t l = 0; l < runs_.size(); ++l) {
        auto& run = runs_[l];
        const auto& layer = graph_->layers_[l];
        const int index = static_cast<int>(l);
        const auto& current = layer.states[static_cast<std::size_t>(run.current.state)];
        stateWeights(current, run.currentWeights);

        bool finishing = false;
        if (run.blending) {
            run.elapsed += dt;
            // Durations are authored as float. Compare at that precision so 0.2 + 0.2 ends 0.4.
            finishing = static_cast<float>(run.elapsed) >= static_cast<float>(run.seconds);
        }
        float f = run.blending && !finishing ? ease(run.ease, static_cast<float>(run.elapsed / run.seconds)) : 1.f;
        RootMotion currentMotion, sourceMotion;
        double before = 0, after = 0, sourceBefore = 0, sourceAfter = 0;
        advance(index, run.current, run.currentWeights, dt, f, l == 0 ? &currentMotion : nullptr, before, after);
        if (run.blending && !run.frozen) {
            const auto& source = layer.states[static_cast<std::size_t>(run.source.state)];
            stateWeights(source, run.sourceWeights);
            advance(index, run.source, run.sourceWeights, dt, 1 - f, l == 0 ? &sourceMotion : nullptr, sourceBefore,
                    sourceAfter);
        } else if (run.blending && l == 0) {
            // A frozen snapshot keeps moving at the root velocity it showed when it froze.
            const float seconds = static_cast<float>(dt);
            sourceMotion = {run.frozenVelocity.translation * seconds, run.frozenVelocity.yaw * seconds};
        }
        if (l == 0) {
            motion_ = {glm::mix(sourceMotion.translation, currentMotion.translation, f),
                       glm::mix(sourceMotion.yaw, currentMotion.yaw, f)};
            if (dt > 0)
                run.velocity = {motion_.translation / static_cast<float>(dt), motion_.yaw / static_cast<float>(dt)};
        }
        if (finishing)
            run.blending = run.frozen = false;

        // One transition per layer per update, highest priority first.
        for (const auto& t : layer.transitions) {
            if (run.blending && t.priority <= run.priority)
                break;
            bool fromHere = t.from == run.current.state || (t.from < 0 && t.to != run.current.state);
            if (!fromHere || !passes(t, before, after, current.loop, rate(current) < 0))
                continue;
            const double fromPhase = run.current.phase;
            // Triggers clear once every layer has had this update to test them.
            for (const auto& c : t.when)
                if (graph_->params_[static_cast<std::size_t>(c.parameter)].kind == graph::Kind::trigger)
                    consumed_[static_cast<std::size_t>(c.parameter)] = 1;
            if (run.blending) {
                // Interrupted: continue from exactly what this update would have shown.
                layerPose(l, run);
                run.snapshot.local = run.out.local;
                run.snapshot.weights = run.out.weights;
                run.frozen = true;
                run.frozenVelocity = run.velocity;
            } else {
                run.source = run.current;
                std::copy(run.currentWeights.begin(), run.currentWeights.end(), run.sourceWeights.begin());
                run.frozen = false;
            }
            const auto& next = layer.states[static_cast<std::size_t>(t.to)];
            double start = rate(next) < 0 && !next.loop ? 1.0 : 0.0;
            if (t.syncPhase)
                start = fromPhase - std::floor(fromPhase);
            run.current = {t.to, start, true};
            run.blending = t.seconds > 0;
            if (!run.blending)
                run.frozen = false;
            run.elapsed = 0;
            run.seconds = t.seconds;
            run.ease = t.ease;
            run.priority = t.priority;
            stateWeights(next, run.currentWeights);
            break;
        }
        // A layer that is not shown keeps its clock and events but skips sampling.
        if (l == 0 || layerWeight(l) > 0)
            layerPose(l, run);
    }
    for (std::size_t i = 0; i < values_.size(); ++i) {
        const auto& p = graph_->params_[i];
        if (p.kind != graph::Kind::trigger)
            continue;
        if (std::exchange(consumed_[i], 0) || (values_[i] != 0 && (waited_[i] += dt) >= p.lasts))
            values_[i] = 0;
        if (values_[i] == 0)
            waited_[i] = 0;
    }

    // Combine layers.
    final_.local = runs_[0].out.local;
    final_.weights = runs_[0].out.weights;
    const auto& rig = graph_->rig();
    for (std::size_t l = 1; l < runs_.size(); ++l) {
        const auto& layer = graph_->layers_[l];
        const auto& pose = runs_[l].out;
        const float weight = layerWeight(l);
        if (!(weight > 0))
            continue;
        bool additive = layer.blend == graph::Blend::additive;
        for (std::size_t j = 0; j < final_.local.size(); ++j) {
            float m = layer.mask.empty() ? weight : weight * layer.mask[j];
            if (!(m > 0))
                continue;
            auto& a = final_.local[j];
            const auto& b = pose.local[j];
            if (additive) {
                const auto& rest = rig.bones[j].rest;
                a.translation += m * (b.translation - rest.translation);
                a.scale += m * (b.scale - rest.scale);
                auto delta = glm::conjugate(glm::normalize(rest.rotation)) * b.rotation;
                a.rotation = glm::normalize(a.rotation * glm::slerp(glm::quat(1, 0, 0, 0), delta, m));
            } else if (m >= 1) {
                a = b;
            } else {
                a.translation = glm::mix(a.translation, b.translation, m);
                a.rotation = nlerp(a.rotation, b.rotation, m);
                a.scale = glm::mix(a.scale, b.scale, m);
            }
        }
        if (layer.mask.empty())
            for (std::size_t i = 0; i < final_.weights.size(); ++i)
                final_.weights[i] = additive ? final_.weights[i] + weight * (pose.weights[i] - rig.morphs[i].rest)
                                             : glm::mix(final_.weights[i], pose.weights[i], weight);
    }
    // Insertion sort keeps equal times in emission order and, unlike stable_sort, never allocates.
    for (std::size_t i = 1; i < events_.size(); ++i)
        for (std::size_t j = i; j > 0 && events_[j].at < events_[j - 1].at; --j)
            std::swap(events_[j], events_[j - 1]);
    return true;
}

// ---------------------------------------------------------------------------------------
// IK after the graph

void Animator::computeWorld(std::size_t from) {
    const auto& rig = graph_->rig();
    for (std::size_t i = from; i < world_.size(); ++i) {
        int parent = rig.bones[i].parent;
        auto local = matrix(final_.local[i]);
        world_[i] = parent < 0 ? local : world_[static_cast<std::size_t>(parent)] * local;
    }
}

bool Animator::alignJoint(int joint, glm::vec3 from, glm::vec3 to, float maxRadians) {
    // Solve the swing in parent space, preserving the twist already in the pose.
    auto index = static_cast<std::size_t>(joint);
    int parent = graph_->rig().bones[index].parent;
    if (parent >= 0) {
        auto basis = glm::mat3(world_[static_cast<std::size_t>(parent)]);
        float determinant = glm::determinant(basis);
        if (!std::isfinite(determinant) || determinant == 0)
            return false;
        auto inverse = glm::inverse(basis);
        from = inverse * from;
        to = inverse * to;
    }
    float a = glm::length(from), b = glm::length(to);
    if (!std::isfinite(a + b) || a < 1e-8f || b < 1e-8f)
        return false;
    from /= a;
    to /= b;
    auto axis = glm::cross(from, to);
    float angle = std::atan2(glm::length(axis), glm::dot(from, to));
    auto rotation = glm::angleAxis(glm::min(angle, maxRadians), unitOr(axis, perpendicular(from)));
    auto& q = final_.local[index].rotation;
    q = glm::normalize(rotation * q);
    computeWorld(index);
    return true;
}

void Animator::solveLimb(const Graph::Limb& limb, const Reach& goal) {
    auto point = [&](int bone) { return glm::vec3(world_[static_cast<std::size_t>(bone)][3]); };
    glm::vec3 a = point(limb.upper), b = point(limb.middle), c = point(limb.end);
    float first = glm::length(b - a), second = glm::length(c - b);
    if (!(first > 1e-6f && second > 1e-6f))
        return;
    // Law of cosines in the plane through the shoulder, the target and the pole. A pole on
    // the reach line falls back to the animated bend plane, then to any perpendicular.
    auto direction = unitOr(goal.target - a, unitOr(c - a, (b - a) / first));
    float distance =
        glm::clamp(glm::length(goal.target - a), glm::max(std::abs(first - second), 1e-6f), first + second);
    float along = (first * first - second * second + distance * distance) / (2 * distance);
    float offset = std::sqrt(glm::max(0.0f, first * first - along * along));
    auto project = [&](glm::vec3 v) { return v - glm::dot(v, direction) * direction; };
    auto bend = unitOr(project(goal.pole - a), unitOr(project(b - a), perpendicular(direction)));
    auto middle = a + along * direction + offset * bend;
    auto end = a + distance * direction;
    auto& q1 = final_.local[static_cast<std::size_t>(limb.upper)].rotation;
    auto& q2 = final_.local[static_cast<std::size_t>(limb.middle)].rotation;
    auto oldUpper = q1, oldMiddle = q2;
    if (!alignJoint(limb.upper, b - a, middle - a, glm::pi<float>()))
        return;
    if (!alignJoint(limb.middle, point(limb.end) - point(limb.middle), end - point(limb.middle), glm::pi<float>())) {
        q1 = oldUpper;
        computeWorld(static_cast<std::size_t>(limb.upper));
        return;
    }
    if (goal.weight < 1) {
        q1 = glm::normalize(glm::slerp(oldUpper, q1, goal.weight));
        q2 = glm::normalize(glm::slerp(oldMiddle, q2, goal.weight));
        computeWorld(static_cast<std::size_t>(limb.upper));
    }
}

void Animator::solveLook(const Graph::Look& look, const Aim& goal) {
    const auto n = look.chain.size();
    for (std::size_t i = 0; i < n; ++i)
        original_[i] = final_.local[static_cast<std::size_t>(look.chain[i])];
    const int tip = look.chain.back();
    for (std::size_t i = 0; i < n; ++i) {
        const int joint = look.chain[i];
        const auto& tipWorld = world_[static_cast<std::size_t>(tip)];
        auto forward = glm::mat3(tipWorld) * look.forward;
        auto toward = goal.target - glm::vec3(tipWorld[3]);
        float a = glm::length(forward), b = glm::length(toward);
        if (!(a > 1e-8f && b > 1e-8f) || !std::isfinite(a + b))
            break;
        float angle = std::acos(glm::clamp(glm::dot(forward / a, toward / b), -1.f, 1.f));
        // Each joint takes an equal share of what is left. The last takes the remainder.
        if (!alignJoint(joint, forward, toward, angle / static_cast<float>(n - i)))
            break;
        auto& q = final_.local[static_cast<std::size_t>(joint)].rotation;
        auto change = q * glm::conjugate(original_[i].rotation);
        if (change.w < 0)
            change = -change;
        float turned = 2 * std::acos(glm::clamp(change.w, -1.f, 1.f));
        if (turned > look.limits[i]) {
            auto axis = unitOr(glm::vec3(change.x, change.y, change.z), glm::vec3(0, 1, 0));
            q = glm::normalize(glm::angleAxis(look.limits[i], axis) * original_[i].rotation);
            computeWorld(static_cast<std::size_t>(joint));
        }
    }
    if (goal.weight < 1) {
        for (std::size_t i = 0; i < n; ++i) {
            auto& q = final_.local[static_cast<std::size_t>(look.chain[i])].rotation;
            q = glm::normalize(glm::slerp(original_[i].rotation, q, goal.weight));
        }
        computeWorld(static_cast<std::size_t>(look.chain.front()));
    }
}

void Animator::solve() {
    if (solved_)
        return;
    solved_ = true;
    bool any = false;
    for (const auto& r : reaches_)
        any = any || r.weight > 0;
    for (const auto& a : aims_)
        any = any || a.weight > 0;
    if (!any)
        return;
    computeWorld();
    for (std::size_t i = 0; i < reaches_.size(); ++i)
        if (reaches_[i].weight > 0)
            solveLimb(graph_->limbs_[i], reaches_[i]);
    for (std::size_t i = 0; i < aims_.size(); ++i)
        if (aims_[i].weight > 0)
            solveLook(graph_->looks_[i], aims_[i]);
}

bool Animator::apply(Player& player) const {
    return player.boundTo(graph_->rig()) && player.drive(final_.local, final_.weights);
}

} // namespace raysynapse::animation
