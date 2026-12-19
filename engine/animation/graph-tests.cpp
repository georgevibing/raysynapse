// Contracts of the animation graph. The rigs below are synthetic fixtures owned by this test.
// Pass --bench to time 1,000 locomotion characters.
#include "graph.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <new>
#include <random>
#include <stdexcept>
#include <string>

// Count heap allocations so the per-update contract can be checked.
namespace {
std::atomic<long long> allocations{0};
}
void* operator new(std::size_t size) {
    ++allocations;
    if (void* p = std::malloc(size ? size : 1))
        return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) {
    return operator new(size);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {
using namespace engine::animation;
namespace g = engine::animation::graph;

void check(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
glm::vec4 turn(float radians, glm::vec3 axis) {
    auto q = glm::angleAxis(radians, glm::normalize(axis));
    return {q.x, q.y, q.z, q.w};
}
Track keys(Channel channel, uint32_t target, float duration, int count, const std::function<glm::vec4(float)>& curve) {
    Track track{channel, target, Interpolation::linear, {}, {}};
    for (int i = 0; i <= count; ++i) {
        float t = duration * static_cast<float>(i) / static_cast<float>(count);
        track.times.push_back(t);
        track.values.push_back(curve(t));
    }
    return track;
}

enum Joint { root, hips, spine, chest, neck, head, thigh, shin, foot, arm };

// A small walker. Joints stack up the Y axis, the leg hangs from the hips.
Rig walker() {
    Rig rig;
    rig.bones = {{"root"},      {"hips", root},  {"spine", hips}, {"chest", spine}, {"neck", chest},
                 {"head", neck}, {"thigh", hips}, {"shin", thigh}, {"foot", shin},   {"arm", chest}};
    rig.bones[hips].rest.translation = {0, 1, 0};
    rig.bones[spine].rest.translation = rig.bones[chest].rest.translation = rig.bones[neck].rest.translation = {0, .2f, 0};
    rig.bones[head].rest.translation = {0, .1f, 0};
    rig.bones[thigh].rest.translation = {.1f, 0, 0};
    rig.bones[shin].rest.translation = rig.bones[foot].rest.translation = {0, -.45f, 0};
    rig.bones[arm].rest.translation = {.2f, 0, 0};
    rig.bindings = {{root}};
    rig.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}}};
    rig.influences = {{{0}, {1}}};
    rig.morphs = {{"blink", 0, {{0, {0, .1f, 0}}}}};
    constexpr float pi = glm::pi<float>();
    const auto swing = [&](uint32_t joint, float duration, float amount, glm::vec3 axis) {
        return keys(Channel::rotation, joint, duration, 16,
                    [=](float t) { return turn(amount * std::sin(2 * pi * t / duration), axis); });
    };
    // A walk cycle: travels 1.2 m forward with sway, bob and a small heading wobble.
    rig.clips.push_back({"walk", .8f, {}});
    rig.clips.back().tracks = {
        keys(Channel::translation, root, .8f, 32,
             [](float t) { return glm::vec4(.05f * std::sin(2 * pi * t / .8f), .02f * std::sin(4 * pi * t / .8f), 1.5f * t, 0); }),
        keys(Channel::rotation, root, .8f, 32, [](float t) { return turn(.09f * std::sin(2 * pi * t / .8f), {0, 1, 0}); }),
        swing(thigh, .8f, .5f, {1, 0, 0}), swing(shin, .8f, .3f, {1, 0, 0}), swing(spine, .8f, .05f, {0, 0, 1}),
        swing(arm, .8f, .4f, {1, 0, 0}),
        keys(Channel::weight, 0, .8f, 4, [](float t) { return glm::vec4(t / .8f, 0, 0, 0); }),
    };
    rig.clips.push_back({"jog", 1.2f, {}});
    rig.clips.back().tracks = {
        keys(Channel::translation, root, 1.2f, 8, [](float t) { return glm::vec4(0, 0, 2.f * t, 0); }),
        swing(thigh, 1.2f, .8f, {1, 0, 0}), swing(shin, 1.2f, .6f, {1, 0, 0}), swing(spine, 1.2f, .1f, {0, 0, 1}),
        swing(arm, 1.2f, .7f, {1, 0, 0}),
    };
    rig.clips.push_back({"idle", 2.f, {}});
    rig.clips.back().tracks = {
        keys(Channel::translation, hips, 2.f, 8, [](float t) { return glm::vec4(0, 1 + .01f * std::sin(pi * t), 0, 0); }),
        swing(head, 2.f, .2f, {0, 1, 0}), swing(arm, 2.f, .1f, {0, 0, 1}),
    };
    // Turns a quarter left while stepping along an arc.
    rig.clips.push_back({"turn", 1.f, {}});
    rig.clips.back().tracks = {
        keys(Channel::rotation, root, 1.f, 10, [](float t) { return turn(.5f * pi * t, {0, 1, 0}); }),
        keys(Channel::translation, root, 1.f, 10, [](float t) { return glm::vec4(.3f * (1 - std::cos(t)), 0, .3f * std::sin(t), 0); }),
        swing(thigh, 1.f, .2f, {1, 0, 0}),
    };
    rig.clips.push_back({"wave", 1.f, {}});
    rig.clips.back().tracks = {swing(arm, 1.f, 1.2f, {0, 0, 1}), swing(chest, 1.f, .2f, {0, 1, 0}),
                               swing(thigh, 1.f, .9f, {1, 0, 0})};
    rig.clips.push_back({"nod", 1.f, {}});
    rig.clips.back().tracks = {swing(neck, 1.f, .3f, {1, 0, 0})};
    rig.clips.push_back({"steps", .6f, {}});
    rig.clips.back().tracks = {swing(thigh, .6f, .4f, {1, 0, 0})};
    rig.clips.push_back({"back", .6f, {}});
    rig.clips.back().tracks = {swing(shin, .6f, .4f, {1, 0, 0})};
    std::string error;
    check(rig.validate(error), "walker rig: " + error);
    return rig;
}

// Reference sampler: the existing Player, independent of the graph.
std::vector<Transform> clipPose(const Rig& rig, const char* clip, double seconds) {
    Player player;
    check(player.bind(rig) && player.play(rig.clip(clip), true) && player.seek(seconds), "reference sample");
    return {player.locals().begin(), player.locals().end()};
}
glm::quat nlerp(glm::quat a, glm::quat b, float f) {
    if (glm::dot(a, b) < 0)
        b = -b;
    return glm::normalize(a * (1 - f) + b * f);
}
std::vector<Transform> mix(const std::vector<Transform>& a, const std::vector<Transform>& b, float f) {
    auto out = a;
    for (std::size_t i = 0; i < a.size(); ++i) {
        out[i].translation = glm::mix(a[i].translation, b[i].translation, f);
        out[i].rotation = nlerp(a[i].rotation, b[i].rotation, f);
        out[i].scale = glm::mix(a[i].scale, b[i].scale, f);
    }
    return out;
}
float difference(std::span<const Transform> a, std::span<const Transform> b) {
    float worst = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        worst = std::max(worst, glm::length(a[i].translation - b[i].translation));
        worst = std::max(worst, std::min(glm::length(a[i].rotation - b[i].rotation),
                                         glm::length(a[i].rotation + b[i].rotation)));
        worst = std::max(worst, glm::length(a[i].scale - b[i].scale));
    }
    return worst;
}
bool same(std::span<const Transform> a, std::span<const Transform> b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size_bytes()) == 0;
}
std::vector<glm::vec3> positions(const Rig& rig, std::span<const Transform> locals) {
    Player player;
    check(player.bind(rig) && player.drive(locals), "drive reference player");
    std::vector<glm::vec3> out;
    for (const auto& m : player.joints())
        out.push_back(glm::vec3(m[3]));
    return out;
}
glm::mat4 worldOf(const Rig& rig, std::span<const Transform> locals, int joint) {
    Player player;
    check(player.bind(rig) && player.drive(locals), "drive reference player");
    return player.joints()[static_cast<std::size_t>(joint)];
}
float degrees(glm::vec3 a, glm::vec3 b) {
    return glm::degrees(std::acos(glm::clamp(glm::dot(glm::normalize(a), glm::normalize(b)), -1.f, 1.f)));
}
float turned(glm::quat from, glm::quat to) {
    auto change = to * glm::conjugate(from);
    return glm::degrees(2 * std::acos(glm::clamp(std::abs(change.w), 0.f, 1.f)));
}
const Track* rootTrack(const Clip& clip, Channel channel) {
    for (const auto& t : clip.tracks)
        if (t.target == 0 && t.channel == channel)
            return &t;
    throw std::runtime_error("missing root track");
}
glm::quat asQuatForTest(glm::vec4 v) {
    return {v.w, v.x, v.y, v.z};
}
template <class Call> std::string thrown(Call call) {
    try {
        call();
    } catch (const std::invalid_argument& e) {
        return e.what();
    }
    return {};
}

// 1. Blend weights.
void weights() {
    auto rig = walker();
    g::Description d;
    d.parameters = {{"x"}, {"y"}};
    g::State line{"line", "", {{"walk", {1, 0}}, {"idle", {-1, 0}}, {"jog", {2.5f, 0}}, {"turn", {0, 0}}}, "x"};
    g::State grid{"grid", "", {}, "x", "y"};
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            grid.samples.push_back({"walk", {float(x), float(y)}});
    g::State scatter{"scatter", "", {}, "x", "y"};
    std::mt19937 random(7);
    std::uniform_real_distribution<float> spread(-2, 2);
    for (int i = 0; i < 9; ++i)
        scatter.samples.push_back({"jog", {spread(random), spread(random)}});
    d.layers = {{"base", {line, grid, scatter}}};
    Graph graph(rig, d);

    std::vector<float> w;
    for (int s = 0; s < 3; ++s) {
        const auto& samples = d.layers[0].states[static_cast<std::size_t>(s)].samples;
        w.resize(samples.size());
        for (std::size_t i = 0; i < samples.size(); ++i) {
            graph.weights(0, s, samples[i].at * glm::vec2(1, s ? 1 : 0), w);
            for (std::size_t j = 0; j < w.size(); ++j)
                check(w[j] == (i == j ? 1.f : 0.f), "a sample is reproduced exactly at its position");
        }
        for (int trial = 0; trial < 2000; ++trial) {
            glm::vec2 at(spread(random) * 1.6f, s ? spread(random) * 1.6f : 0.f);
            graph.weights(0, s, at, w);
            double sum = 0;
            glm::vec2 centroid(0);
            for (std::size_t j = 0; j < w.size(); ++j) {
                check(w[j] >= 0, "weights are not negative");
                sum += w[j];
                centroid += w[j] * samples[j].at * glm::vec2(1, s ? 1 : 0);
            }
            check(std::abs(sum - 1) <= 1e-6, "weights sum to one, state " + std::to_string(s));
            // Inside the hull the weights interpolate the position itself.
            bool inside = s == 0 ? at.x >= -1 && at.x <= 2.5f : s == 1 && std::abs(at.x) <= 1 && std::abs(at.y) <= 1;
            if (inside)
                check(glm::length(centroid - at) < 1e-5f, "weights reproduce the position inside the hull");
        }
    }
    // Clamping outside the range or hull.
    w.resize(4);
    graph.weights(0, 0, {-7, 0}, w);
    check(w[1] == 1, "1D clamps below its range");
    graph.weights(0, 0, {9, 0}, w);
    check(w[2] == 1, "1D clamps above its range");
    std::vector<float> outside(9), edge(9);
    graph.weights(0, 1, {3, .5f}, outside);
    graph.weights(0, 1, {1, .5f}, edge);
    for (std::size_t j = 0; j < 9; ++j)
        check(std::abs(outside[j] - edge[j]) < 1e-6f, "2D clamps to the nearest hull point");
    graph.weights(0, 1, {-4, -6}, outside);
    check(outside[0] == 1, "2D clamps to a corner");
}

// 2. Transitions, including an interruption.
void transitions() {
    auto rig = walker();
    g::Description d;
    d.parameters = {{"go", g::Kind::trigger}, {"stop", g::Kind::trigger}};
    d.layers = {{"base",
                 {{"A", "idle"}, {"B", "walk"}, {"C", "jog"}},
                 {{"A", "B", {{"go"}}, .4f}, {"", "C", {{"stop"}}, .4f, -1, g::Ease::smooth, 5}}}};
    Graph graph(rig, d);
    Animator animator(graph);
    for (int i = 0; i < 3; ++i)
        check(animator.update(.1), "advance");
    animator.trigger("go");
    check(animator.update(.1) && animator.transitioning(0), "transition starts");
    check(animator.get(graph.parameter("go")) == 0, "a trigger is consumed once");
    check(difference(animator.locals(), clipPose(rig, "idle", .4)) < 1e-5f, "0% equals the source");
    check(animator.update(.2), "advance");
    auto half = mix(clipPose(rig, "idle", .6), clipPose(rig, "walk", .2), .5f);
    check(difference(animator.locals(), half) < 1e-5f, "50% equals the analytic blend");
    check(animator.update(.2) && !animator.transitioning(0), "transition ends");
    check(difference(animator.locals(), clipPose(rig, "walk", .4)) < 1e-5f, "100% equals the destination");
    animator.trigger("go");
    check(animator.update(.1) && !animator.transitioning(0), "no transition out of B on go");
    check(animator.get(graph.parameter("go")) == 1, "an unused trigger stays set");

    // Interruption: measure joint travel per frame, the interrupted frame included. Play in
    // place so the walk's loop wrap does not count as travel.
    d.rootMotion = "root";
    Graph inPlace(rig, d);
    Animator run(inPlace);
    std::vector<glm::vec3> last = positions(rig, run.locals());
    float largest = 0, interrupted = 0;
    for (int frame = 0; frame < 120; ++frame) {
        if (frame == 10)
            run.trigger("go");
        if (frame == 22) // Halfway through A to B.
            run.trigger("stop");
        check(run.update(1.0 / 60), "advance");
        auto now = positions(rig, run.locals());
        float step = 0;
        for (std::size_t j = 0; j < now.size(); ++j)
            step = std::max(step, glm::length(now[j] - last[j]));
        if (frame == 22) {
            check(run.state(0) == inPlace.state(0, "C") && run.transitioning(0), "interrupted by priority");
            interrupted = step;
        } else {
            largest = std::max(largest, step);
        }
        last = now;
    }
    check(interrupted <= largest, "interruption moves no more than an ordinary frame (" + std::to_string(interrupted) +
                                      " > " + std::to_string(largest) + ")");
    std::cout << "Interrupted frame moved " << interrupted * 1000 << " mm, largest other frame " << largest * 1000
              << " mm\n";
}

// 3. Clips of different lengths stay in phase.
void sync() {
    auto rig = walker();
    g::Description d;
    d.parameters = {{"speed", g::Kind::number, .5f}};
    d.layers = {{"base", {{"move", "", {{"walk", {0, 0}}, {"jog", {1, 0}}}, "speed"}}}};
    Graph graph(rig, d);
    Animator animator(graph);
    const double dt = 1.0 / 60, cycle = .5 * .8 + .5 * 1.2;
    double worst = 0;
    for (int frame = 1; frame <= 3600; ++frame) {
        check(animator.update(dt), "advance");
        double expected = std::fmod(frame * dt / cycle, 1.0);
        double error = std::abs(animator.phase(0) - expected);
        worst = std::max(worst, std::min(error, 1 - error));
    }
    check(worst < 1e-4, "no phase drift over 60 s");
    double p = animator.phase(0);
    auto expected = mix(clipPose(rig, "walk", p * .8), clipPose(rig, "jog", p * 1.2), .5f);
    check(difference(animator.locals(), expected) < 1e-5f, "both clips at the same normalized phase");
    std::cout << "Phase drift after 60 s: " << worst << "\n";
}

// 4. Markers fire exactly once, in order.
void events() {
    auto rig = walker();
    g::Description d;
    d.parameters = {{"rate", g::Kind::number, 1}};
    d.layers = {{"base", {{"loop", "steps", {}, "", "", true, 1, "rate"}}}};
    d.markers = {{"steps", .41, "right"}, {"steps", 0, "contact"}, {"steps", .13, "left"}};
    Graph graph(rig, d);
    const std::vector<std::string> order{"contact", "left", "right"};
    for (double dt : {1.0 / 240, 1.0 / 30, .75}) {
        Animator animator(graph);
        const double total = 100 * .6 + .07;
        const auto steps = static_cast<long>(std::ceil(total / dt));
        std::vector<std::string> fired;
        for (long i = 0; i < steps; ++i) {
            check(animator.update(dt), "advance");
            for (const auto& e : animator.events())
                fired.emplace_back(e.name);
        }
        const double end = static_cast<double>(steps) * dt;
        std::size_t expected = 0;
        for (double time : {0.0, .13, .41})
            expected += static_cast<std::size_t>(std::floor((end - time) / .6)) + 1;
        check(fired.size() == expected, "marker count at dt " + std::to_string(dt) + ": " +
                                            std::to_string(fired.size()) + " of " + std::to_string(expected));
        for (std::size_t i = 0; i < fired.size(); ++i)
            check(fired[i] == order[i % 3], "markers in order at dt " + std::to_string(dt));
    }
    // Backward: silent unless asked, then in reverse order.
    for (bool reverse : {false, true}) {
        Animator animator(graph);
        animator.reverseEvents(reverse);
        animator.set("rate", -1.f);
        std::vector<std::string> fired;
        for (int i = 0; i < 366; ++i) {
            check(animator.update(1.0 / 60), "advance");
            for (const auto& e : animator.events())
                fired.emplace_back(e.name);
        }
        if (!reverse) {
            check(fired.empty(), "no markers backward unless asked");
            continue;
        }
        // 6.1 s backward from 0 passes ten loops. Starting exactly on contact fires it first.
        check(fired.size() == 31, "backward marker count " + std::to_string(fired.size()));
        for (std::size_t i = 0; i < fired.size(); ++i)
            check(fired[i] == order[(3 - i % 3) % 3], "markers in reverse order");
    }
    // During a transition both sides fire, each exactly once per crossing.
    g::Description t;
    t.parameters = {{"go", g::Kind::trigger}};
    t.layers = {{"base", {{"A", "steps"}, {"B", "back"}}, {{"A", "B", {{"go"}}, .5f}}}};
    t.markers = {{"steps", .3, "a"}, {"back", .2, "b"}};
    Graph crossing(rig, t);
    Animator animator(crossing);
    check(animator.update(.2), "advance");
    animator.trigger("go");
    check(animator.update(.05), "start transition");
    int a = 0, b = 0;
    for (int i = 0; i < 20; ++i) {
        check(animator.update(.025), "advance");
        for (const auto& e : animator.events()) {
            a += e.name == "a";
            b += e.name == "b";
            check(e.weight > 0 && e.weight <= 1, "event weight");
        }
    }
    check(a == 1 && b == 1, "both sides fire during the transition: a " + std::to_string(a) + ", b " + std::to_string(b));
}

// 5. Root motion.
void rootMotion() {
    auto rig = walker();
    for (const char* clip : {"walk", "turn"}) {
        g::Description d;
        d.layers = {{"base", {{"move", clip}}}};
        d.rootMotion = "root";
        Graph graph(rig, d);
        const auto& source = rig.clips[static_cast<std::size_t>(rig.clip(clip))];
        const double length = source.duration;
        auto start = clipPose(rig, clip, 0)[root], end = clipPose(rig, clip, length - 1e-9)[root];
        // Authored travel in the frame of the starting heading, and the change of heading.
        float startYaw = 2 * std::atan2(start.rotation.y, start.rotation.w);
        auto authored = end.translation - start.translation;
        authored.y = 0;
        float c = std::cos(-startYaw), s = std::sin(-startYaw);
        authored = {c * authored.x + s * authored.z, 0, -s * authored.x + c * authored.z};
        auto endRotation = glm::normalize(asQuatForTest(sampleTrack(*rootTrack(source, Channel::rotation), static_cast<float>(length))));
        float authoredYaw = 2 * std::atan2(endRotation.y, endRotation.w) - startYaw;
        for (double hz : {30.0, 60.0, 144.0}) {
            Animator animator(graph);
            glm::dvec3 position(0);
            double yaw = 0, time = 0;
            while (time < length - 1e-12) {
                double dt = std::min(1 / hz, length - time);
                check(animator.update(dt), "advance");
                time += dt;
                auto m = animator.rootMotion();
                double cy = std::cos(yaw), sy = std::sin(yaw);
                position += glm::dvec3(cy * m.translation.x + sy * m.translation.z, 0, -sy * m.translation.x + cy * m.translation.z);
                yaw += m.yaw;
                // The pose plays in place: the root keeps its starting planar position and heading.
                const auto& r = animator.locals()[root];
                check(std::abs(r.translation.x - start.translation.x) < 1e-6f &&
                          std::abs(r.translation.z - start.translation.z) < 1e-6f,
                      "root stays at its start");
                check(std::abs(2 * std::atan2(r.rotation.w < 0 ? -r.rotation.y : r.rotation.y, std::abs(r.rotation.w)) -
                               startYaw) < 1e-5f,
                      "root keeps its heading");
            }
            double error = glm::length(position - glm::dvec3(authored));
            double angle = std::abs(glm::degrees(yaw - authoredYaw));
            check(error < 1e-4 && angle < .01, std::string(clip) + " root motion at " + std::to_string(hz) +
                                                   " Hz is off by " + std::to_string(error * 1000) + " mm and " +
                                                   std::to_string(angle) + " degrees");
            std::cout << clip << " root motion at " << hz << " Hz: " << error * 1000 << " mm, " << angle << " degrees\n";
        }
    }
}

// 6. Two-bone IK.
void limb() {
    auto rig = walker();
    g::Description d;
    d.layers = {{"base", {{"stand", "idle"}}}};
    d.limbs = {{"leg", "thigh", "shin", "foot"}};
    Graph graph(rig, d);
    const int leg = graph.limb("leg");
    Animator animator(graph);
    check(animator.update(.3), "advance");
    const std::vector<Transform> before(animator.locals().begin(), animator.locals().end());
    const auto hip = positions(rig, before)[thigh];

    for (float side : {1.f, -1.f}) {
        Animator a(graph);
        check(a.update(.3), "advance");
        glm::vec3 target = hip + glm::vec3(0, -.62f, .3f);
        a.reach(leg, target, hip + glm::vec3(0, -.4f, side), 1);
        a.solve();
        auto p = positions(rig, a.locals());
        check(glm::length(p[foot] - target) < 1e-4f, "reachable target reached within 0.1 mm");
        check((p[shin].z - hip.z) * side > 0.01f, "the pole decides the bend side");
    }
    {
        Animator a(graph);
        check(a.update(.3), "advance");
        glm::vec3 target = hip + glm::vec3(.3f, -2, .8f);
        a.reach(leg, target, hip + glm::vec3(0, 0, 1), 1);
        a.solve();
        auto p = positions(rig, a.locals());
        for (const auto& v : p)
            check(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z), "no NaN");
        check(degrees(p[shin] - p[thigh], p[foot] - p[shin]) < .05f, "unreachable leaves a straight limb");
        check(degrees(p[foot] - p[thigh], target - p[thigh]) < .05f, "pointing at the target");
    }
    {
        Animator a(graph);
        check(a.update(.3), "advance");
        a.reach(leg, hip + glm::vec3(0, -.5f, .4f), hip + glm::vec3(0, 0, 1), 0);
        a.solve();
        check(same(a.locals(), before), "weight 0 leaves the pose untouched bit for bit");
    }
}

// 7. Look-at over a chain.
void lookAt() {
    auto rig = walker();
    g::Description d;
    d.layers = {{"base", {{"stand", "nod"}}}};
    d.looks = {{"gaze", {"spine", "chest", "neck", "head"}, {0, 0, 1}, {glm::radians(30.f)}},
               {"tight", {"spine", "chest", "neck", "head"}, {0, 0, 1}, {glm::radians(20.f)}}};
    Graph graph(rig, d);
    for (int which : {0, 1}) {
        Animator a(graph);
        check(a.update(0), "pose");
        const std::vector<Transform> before(a.locals().begin(), a.locals().end());
        auto headAt = glm::vec3(worldOf(rig, before, head)[3]);
        float yaw = glm::radians(which ? 170.f : 60.f);
        glm::vec3 target = headAt + 2.f * glm::vec3(std::sin(yaw), 0, std::cos(yaw));
        a.look(graph.look(which ? "tight" : "gaze"), target, 1);
        a.solve();
        auto tip = worldOf(rig, a.locals(), head);
        float miss = degrees(glm::mat3(tip) * glm::vec3(0, 0, 1), target - glm::vec3(tip[3]));
        for (int j : {spine, chest, neck, head}) {
            float share = turned(before[static_cast<std::size_t>(j)].rotation, a.locals()[static_cast<std::size_t>(j)].rotation);
            check(std::abs(share - (which ? 20.f : 15.f)) < .1f,
                  "each joint takes its share: " + std::to_string(share) + " degrees");
        }
        if (which)
            check(std::abs(miss - 90) < .1f, "clamped outside the limits");
        else
            check(miss < .1f, "reaches the target inside the limits, off by " + std::to_string(miss));
    }
}

// 8. Layers.
void layers() {
    auto rig = walker();
    g::Description base;
    base.layers = {{"base", {{"walk", "walk"}}}};
    g::Description layered = base;
    layered.layers.push_back({"upper", {{"wave", "wave"}}, {}, g::Blend::override, 1, "", {{"chest"}}});
    layered.layers.push_back({"nod", {{"nod", "nod"}}, {}, g::Blend::additive, .5f, "", {{"neck", 1, false}}});
    Graph plain(rig, base), mixed(rig, layered);
    Animator a(plain), b(mixed);
    for (int i = 0; i < 50; ++i) {
        check(a.update(1.0 / 60) && b.update(1.0 / 60), "advance");
        for (int j : {root, hips, spine, thigh, shin, foot})
            check(std::memcmp(&a.locals()[static_cast<std::size_t>(j)], &b.locals()[static_cast<std::size_t>(j)],
                              sizeof(Transform)) == 0,
                  "unmasked joints are bit-identical to the base layer");
    }
    check(difference(a.locals().subspan(arm, 1), b.locals().subspan(arm, 1)) > .01f, "the masked arm waves");
    double t = 50.0 / 60;
    auto wave = clipPose(rig, "wave", t);
    check(difference(b.locals().subspan(chest, 1), std::span(wave).subspan(chest, 1)) < 1e-6f, "override replaces");
    auto nod = clipPose(rig, "nod", t)[neck].rotation;
    auto expected = glm::normalize(a.locals()[neck].rotation * glm::slerp(glm::quat(1, 0, 0, 0), nod, .5f));
    check(glm::length(b.locals()[neck].rotation - expected) < 1e-6f, "additive applies half the nod");
    check(a.weights()[0] == b.weights()[0], "masked layers leave morphs alone");
}

// 9. Determinism.
void determinism() {
    auto rig = walker();
    g::Description d;
    d.parameters = {{"speed"}, {"turn", g::Kind::flag}, {"jump", g::Kind::trigger}};
    d.layers = {{"base",
                 {{"move", "", {{"idle", {0, 0}}, {"walk", {1, 0}}, {"jog", {2, 0}}}, "speed"}, {"turn", "turn"}, {"hop", "steps", {}, "", "", false}},
                 {{"move", "turn", {{"turn", g::Is::set}}, .25f},
                  {"turn", "move", {{"turn", g::Is::clear}}, .25f},
                  {"", "hop", {{"jump"}}, .1f, -1, g::Ease::out, 3},
                  {"hop", "move", {}, .2f, .9f}}},
                {"upper", {{"wave", "wave"}}, {}, g::Blend::override, .7f, "", {{"chest"}}}};
    d.markers = {{"walk", .1, "step"}, {"jog", .3, "step"}};
    d.rootMotion = "root";
    d.limbs = {{"leg", "thigh", "shin", "foot"}};
    d.looks = {{"gaze", {"neck", "head"}}};
    Graph graph(rig, d);
    Animator a(graph), b(graph);
    for (int frame = 0; frame < 900; ++frame) {
        for (auto* x : {&a, &b}) {
            x->set("speed", 1.f + std::sin(frame * .02f));
            x->set("turn", frame % 200 > 150);
            if (frame % 97 == 0)
                x->trigger("jump");
            x->reach(0, {.1f, .2f, .2f * std::sin(frame * .1f)}, {0, 0, 1}, .8f);
            x->look(0, {std::cos(frame * .05f), 1.6f, 2}, 1);
            check(x->update(frame % 3 ? 1.0 / 60 : 1.0 / 30), "advance");
            x->solve();
        }
        check(same(a.locals(), b.locals()), "bit-identical poses on repeat");
        const auto ra = a.rootMotion(), rb = b.rootMotion();
        check(std::memcmp(&ra, &rb, sizeof(RootMotion)) == 0, "identical root motion");
        check(a.events().size() == b.events().size(), "identical events");
    }
}

// 10. Rejections name what is wrong and what exists. A bad reload keeps the last good graph.
void rejections() {
    auto rig = walker();
    const auto good = [] {
        g::Description d;
        d.parameters = {{"speed"}, {"go", g::Kind::trigger}};
        d.layers = {{"base", {{"idle", "idle"}, {"walk", "walk"}}, {{"idle", "walk", {{"speed", g::Is::greater, .1f}}}}}};
        return d;
    };
    struct Case {
        const char* label;
        std::function<void(g::Description&)> edit;
        std::vector<std::string> mentions;
    };
    const std::vector<Case> cases = {
        {"clip", [](auto& d) { d.layers[0].states[0].clip = "Idel"; }, {"\"Idel\"", "\"idle\"", "\"walk\""}},
        {"sample", [](auto& d) { d.layers[0].states[1] = {"walk", "", {{"wlak", {0, 0}}}, "speed"}; }, {"\"wlak\""}},
        {"blend parameter", [](auto& d) { d.layers[0].states[1] = {"walk", "", {{"walk", {0, 0}}}, "sped"}; }, {"\"sped\"", "\"speed\""}},
        {"condition", [](auto& d) { d.layers[0].transitions[0].when[0].parameter = "spede"; }, {"\"spede\"", "\"speed\""}},
        {"state", [](auto& d) { d.layers[0].transitions[0].to = "run"; }, {"\"run\"", "\"walk\""}},
        {"mask", [](auto& d) { d.layers.push_back({"upper", {{"wave", "wave"}}, {}, g::Blend::override, 1, "", {{"spine2"}}}); }, {"\"spine2\"", "\"chest\""}},
        {"limb", [](auto& d) { d.limbs = {{"leg", "thigh", "knee", "foot"}}; }, {"\"knee\"", "\"shin\""}},
        {"limb chain", [](auto& d) { d.limbs = {{"leg", "thigh", "head", "foot"}}; }, {"\"head\""}},
        {"look", [](auto& d) { d.looks = {{"gaze", {"neck", "skull"}}}; }, {"\"skull\"", "\"head\""}},
        {"root", [](auto& d) { d.rootMotion = "pelvis"; }, {"\"pelvis\"", "\"root\""}},
        {"marker clip", [](auto& d) { d.markers = {{"wallk", .1, "step"}}; }, {"\"wallk\"", "\"walk\""}},
        {"marker time", [](auto& d) { d.markers = {{"walk", 3, "step"}}; }, {"\"step\"", "\"walk\""}},
        {"duplicate", [](auto& d) { d.layers[0].states[1].name = "idle"; }, {"\"idle\""}},
        {"comparison", [](auto& d) { d.layers[0].transitions[0].when[0] = {"go", g::Is::greater, 1}; }, {"\"go\""}},
        {"duration", [](auto& d) { d.layers[0].transitions[0].seconds = -1; }, {"idle to walk"}},
        {"exit", [](auto& d) { d.layers[0].transitions[0].exitTime = 1.5f; }, {"idle to walk"}},
        {"collinear", [](auto& d) { d.layers[0].states[1] = {"walk", "", {{"walk", {0, 0}}, {"jog", {1, 1}}, {"idle", {2, 2}}}, "speed", "speed"}; }, {"\"walk\"", "line"}},
    };
    for (const auto& c : cases) {
        auto d = good();
        c.edit(d);
        auto message = thrown([&] { Graph(rig, d); });
        check(!message.empty(), std::string("rejects a bad ") + c.label);
        for (const auto& word : c.mentions)
            check(message.find(word) != std::string::npos,
                  std::string("the ") + c.label + " message names " + word + ": " + message);
    }
    Graph graph(rig, good());
    Animator animator(graph), control(graph);
    check(thrown([&] { animator.set("sped", 1.f); }).find("\"speed\"") != std::string::npos, "unknown parameter");
    check(!thrown([&] { animator.set("go", 1.f); }).empty(), "a trigger is not set as a number");
    check(!thrown([&] { animator.trigger("speed"); }).empty(), "a number is not triggered");
    check(!thrown([&] { animator.set("speed", NAN); }).empty(), "nonfinite value");
    check(!thrown([&] { (void)graph.limb("arm"); }).empty(), "unknown limb");
    check(!animator.update(-1) && !animator.update(INFINITY), "invalid time");

    // A reload whose description is wrong leaves the last good graph playing.
    animator.set("speed", 1.f);
    control.set("speed", 1.f);
    for (int i = 0; i < 30; ++i)
        check(animator.update(1.0 / 60) && control.update(1.0 / 60), "advance");
    auto broken = good();
    broken.layers[0].states[1].clip = "Walk";
    check(!thrown([&] { Graph next(rig, broken); animator.bind(next); }).empty(), "broken reload throws");
    for (int i = 0; i < 30; ++i) {
        check(animator.update(1.0 / 60) && control.update(1.0 / 60), "advance");
        check(same(animator.locals(), control.locals()), "the last good graph keeps playing");
    }
    // A good reload keeps parameters and states by name and blends from the last pose.
    auto edited = good();
    edited.layers[0].states.push_back({"jog", "jog"});
    Graph next(rig, edited);
    const std::vector<Transform> shown(animator.locals().begin(), animator.locals().end());
    animator.bind(next);
    check(animator.get(next.parameter("speed")) == 1 && animator.state(0) == next.state(0, "walk"), "reload keeps values");
    check(difference(animator.locals(), shown) < 1e-6f, "reload starts from the last pose");
    check(animator.update(1.0 / 60) && difference(animator.locals(), shown) < .05f, "reload blends");
    Rig other = walker();
    check(!thrown([&] { Graph foreign(other, good()); animator.bind(foreign); }).empty(), "a graph of another rig is refused");
}

// Player integration: drive, advance holds, play returns to clips.
void player() {
    auto rig = walker();
    g::Description d;
    d.layers = {{"base", {{"walk", "walk"}}}};
    Graph graph(rig, d);
    Animator animator(graph);
    check(animator.update(.3), "advance");
    Player p;
    auto vertices = rig.vertices;
    check(p.bind(rig) && animator.apply(p) && p.driven(), "drive a player");
    check(difference(p.locals(), animator.locals()) < 1e-6f, "player shows the graph pose");
    check(p.advance(.5) && difference(p.locals(), animator.locals()) < 1e-6f, "advance keeps a driven pose");
    check(p.skin(vertices) && std::isfinite(vertices[0].position.x), "skins a driven pose");
    check(!p.advance(-1), "advance still checks time");
    check(p.play(rig.clip("idle"), true, .2f) && !p.driven(), "play returns to clips");
    check(difference(p.locals(), animator.locals()) < 1e-6f, "and fades from the driven pose");
    Rig other = walker();
    Player q;
    check(q.bind(other) && !animator.apply(q), "a player of another rig is refused");
    std::vector<Transform> few(3);
    check(!p.drive(few), "wrong joint count is refused");
}

void allocationFree() {
    auto rig = walker();
    g::Description d;
    d.parameters = {{"speed"}, {"turn", g::Kind::flag}};
    d.layers = {{"base",
                 {{"move", "", {{"idle", {0, 0}}, {"walk", {1, 0}}, {"jog", {2, 0}}}, "speed"}, {"turn", "turn"}},
                 {{"move", "turn", {{"turn", g::Is::set}}, .25f}, {"turn", "move", {{"turn", g::Is::clear}}, .25f}}},
                {"upper", {{"wave", "wave"}}, {}, g::Blend::additive, .5f, "", {{"chest"}}}};
    d.markers = {{"walk", .1, "step"}, {"jog", .3, "step"}, {"idle", .5, "blink"}};
    d.rootMotion = "root";
    d.limbs = {{"leg", "thigh", "shin", "foot"}};
    d.looks = {{"gaze", {"neck", "head"}}};
    Graph graph(rig, d);
    Animator animator(graph);
    Player shown;
    check(shown.bind(rig), "bind");
    const int speed = graph.parameter("speed"), turnFlag = graph.parameter("turn");
    const auto before = allocations.load();
    for (int frame = 0; frame < 2000; ++frame) {
        animator.set(speed, 1.f + std::sin(frame * .01f));
        animator.set(turnFlag, frame % 300 > 200);
        animator.reach(0, {.1f, .3f, .2f}, {0, 0, 1}, 1);
        animator.look(0, {1, 1.6f, 2}, 1);
        check(animator.update(frame % 7 ? 1.0 / 60 : .5), "advance");
        animator.solve();
        check(animator.apply(shown), "apply");
    }
    const auto made = allocations.load() - before;
    check(made == 0, "no heap allocation per update: " + std::to_string(made));
}

// A heavier synthetic character for timing: 48 joints, every joint keyed on every clip.
Rig crowdRig() {
    Rig rig;
    rig.bones.push_back({"root"});
    rig.bones.push_back({"hips", 0});
    rig.bones[1].rest.translation = {0, 1, 0};
    int spineTop = 1;
    for (int i = 0; i < 4; ++i) {
        rig.bones.push_back({"spine" + std::to_string(i), spineTop});
        rig.bones.back().rest.translation = {0, .15f, 0};
        spineTop = static_cast<int>(rig.bones.size()) - 1;
    }
    rig.bones.push_back({"neck", spineTop});
    rig.bones.back().rest.translation = {0, .1f, 0};
    rig.bones.push_back({"head", static_cast<int>(rig.bones.size()) - 1});
    rig.bones.back().rest.translation = {0, .1f, 0};
    for (int side : {-1, 1})
        for (int limb = 0; limb < 2; ++limb) {
            int parent = limb ? spineTop : 1;
            for (int j = 0; j < 4; ++j) {
                std::string name = std::string(limb ? "arm" : "leg") + (side < 0 ? "L" : "R") + std::to_string(j);
                rig.bones.push_back({name, parent});
                rig.bones.back().rest.translation = j ? glm::vec3(0, -.3f, 0) : glm::vec3(.15f * side, 0, 0);
                parent = static_cast<int>(rig.bones.size()) - 1;
            }
            for (int finger = 0; limb && finger < 4; ++finger) {
                rig.bones.push_back({"finger" + std::to_string(side) + std::to_string(finger), parent});
                rig.bones.back().rest.translation = {0, -.05f, .01f * finger};
            }
        }
    while (rig.bones.size() < 48) {
        rig.bones.push_back({"extra" + std::to_string(rig.bones.size()), 1});
    }
    rig.bindings = {{0}};
    rig.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}}};
    rig.influences = {{{0}, {1}}};
    constexpr float pi = glm::pi<float>();
    float lengths[] = {2.f, .8f, 1.2f, 1.f};
    const char* names[] = {"idle", "walk", "jog", "turn"};
    for (int c = 0; c < 4; ++c) {
        Clip clip{names[c], lengths[c], {}};
        float length = lengths[c];
        clip.tracks.push_back(keys(Channel::translation, 0, length, 30,
                                   [=](float t) { return glm::vec4(0, 0, c == 0 ? 0 : 1.5f * t, 0); }));
        for (uint32_t j = 1; j < rig.bones.size(); ++j)
            clip.tracks.push_back(keys(Channel::rotation, j, length, 30, [=](float t) {
                return turn(.3f * std::sin(2 * pi * t / length + j), {1, .2f * c, 0});
            }));
        rig.clips.push_back(std::move(clip));
    }
    std::string error;
    check(rig.validate(error), "crowd rig: " + error);
    return rig;
}

void bench() {
    auto rig = crowdRig();
    g::Description d;
    d.parameters = {{"speed"}, {"turning"}};
    d.layers = {{"base",
                 {{"idle", "idle"},
                  {"move", "", {{"walk", {1, 0}}, {"jog", {2, 0}}}, "speed"},
                  {"turn", "turn"}},
                 {{"idle", "move", {{"speed", g::Is::greater, .1f}}, .25f},
                  {"move", "idle", {{"speed", g::Is::atMost, .1f}}, .25f},
                  {"idle", "turn", {{"turning", g::Is::greater, .5f}}, .2f},
                  {"turn", "idle", {{"turning", g::Is::atMost, .5f}}, .2f}}}};
    d.rootMotion = "root";
    d.limbs = {{"leg", "legL1", "legL2", "legL3"}};
    Graph graph(rig, d);
    std::vector<Animator> crowd;
    crowd.reserve(1000);
    for (int i = 0; i < 1000; ++i)
        crowd.emplace_back(graph);
    const int speed = graph.parameter("speed"), turning = graph.parameter("turning");
    using Clock = std::chrono::steady_clock;
    double total = 0;
    const int frames = 300;
    for (int frame = 0; frame < frames + 30; ++frame) {
        auto begin = Clock::now();
        for (std::size_t i = 0; i < crowd.size(); ++i) {
            float phase = static_cast<float>(frame) * .01f + static_cast<float>(i);
            crowd[i].set(speed, 1.f + std::sin(phase));
            crowd[i].set(turning, std::cos(phase * .7f) > .6f ? 1.f : 0.f);
            crowd[i].reach(0, {.15f, .2f, .2f * std::sin(phase)}, {0, 0, 1}, 1);
            (void)crowd[i].update(1.0 / 60);
            crowd[i].solve();
        }
        if (frame >= 30)
            total += std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
    }
    std::cout << "1000 characters, " << rig.bones.size() << " joints, three states with a 1D space and one IK: "
              << total / frames << " ms per frame on one thread (" << total / frames << " us per character)\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc > 1 && std::string(argv[1]) == "--bench") {
            bench();
            return 0;
        }
        weights();
        transitions();
        sync();
        events();
        rootMotion();
        limb();
        lookAt();
        layers();
        determinism();
        rejections();
        player();
        allocationFree();
        std::cout << "Animation graph weights, transitions, sync, events, root motion, IK, layers, determinism, "
                     "rejections and allocation passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    return 0;
}
