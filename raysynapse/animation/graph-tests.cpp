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
#include <type_traits>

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
using namespace raysynapse::animation;
namespace g = raysynapse::animation::graph;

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
    // Straight travel at 3 m/s.
    rig.clips.push_back({"dash", .6f, {}});
    rig.clips.back().tracks = {keys(Channel::translation, root, .6f, 6, [](float t) { return glm::vec4(0, 0, 3.f * t, 0); }),
                               swing(thigh, .6f, .9f, {1, 0, 0})};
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
// Blend spaces of any size. The animator sizes its weights from the largest one, also after a bind.
void largeSpaces() {
    auto rig = walker();
    g::Description d;
    d.parameters = {{"x"}, {"y"}};
    g::State line{"line", "", {}, "x"}, field{"field", "", {}, "x", "y"};
    for (int i = 0; i < 100; ++i)
        line.samples.push_back({i % 2 ? "walk" : "idle", {float(i), 0}});
    std::mt19937 random(11);
    std::uniform_real_distribution<float> spread(0, 100);
    for (int i = 0; i < 100; ++i)
        field.samples.push_back({"jog", {spread(random), spread(random)}});
    d.layers = {{"base", {line, field}, {{"line", "field", {}, .2f, .5f}, {"field", "line", {}, .2f, .5f}}}};
    Graph graph(rig, d);
    std::vector<float> w(100);
    graph.weights(0, 0, {70.5f, 0}, w);
    check(std::abs(w[70] - .5f) < 1e-5f && std::abs(w[71] - .5f) < 1e-5f, "the samples on both sides of a position share it");
    g::Description small;
    small.parameters = d.parameters;
    small.layers = {{"base", {{"line", "walk"}}}};
    Graph clip(rig, small);
    Animator animator(graph), bound(clip);
    bound.bind(graph, .1f);
    const auto before = allocations.load();
    for (int frame = 0; frame < 600; ++frame)
        for (auto* one : {&animator, &bound}) {
            one->set(0, 50 + 60 * std::sin(frame * .02f));
            one->set(1, 50 + 60 * std::cos(frame * .03f));
            check(one->update(1.0 / 60), "advance");
        }
    const auto made = allocations.load() - before;
    check(made == 0, "a large blend space allocates nothing per update");
    for (const auto& joint : bound.locals())
        check(std::isfinite(joint.rotation.w) && std::isfinite(joint.translation.y), "the pose stays finite");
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
    check(animator.update(.1), "advance");
    // Smoothstep at a quarter is 0.15625, which tells the ease from a linear blend.
    auto quarter = mix(clipPose(rig, "idle", .5), clipPose(rig, "walk", .1), .15625f);
    check(difference(animator.locals(), quarter) < 1e-5f, "25% follows the smooth ease");
    check(difference(animator.locals(), mix(clipPose(rig, "idle", .5), clipPose(rig, "walk", .1), .25f)) > 1e-3f,
          "25% is not the linear blend");
    check(animator.update(.1), "advance");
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
    std::vector<float> steps;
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
        steps.push_back(step);
        if (frame == 22) {
            check(run.state(0) == inPlace.state(0, "C") && run.transitioning(0), "interrupted by priority");
            interrupted = step;
        } else {
            largest = std::max(largest, step);
        }
        last = now;
    }
    const float near = std::max({steps[20], steps[21], steps[23], steps[24]});
    check(interrupted <= 1.25f * near, "the interrupted frame moves like its neighbours (" + std::to_string(interrupted) +
                                           " against " + std::to_string(near) + ")");
    check(interrupted <= largest, "interruption moves no more than an ordinary frame (" + std::to_string(interrupted) +
                                      " > " + std::to_string(largest) + ")");
    std::cout << "Interrupted frame moved " << interrupted * 1000 << " mm, largest other frame " << largest * 1000
              << " mm\n";
}

// 3. Clips of different lengths stay in phase.
void phaseSync() {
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
    // A layer at weight zero changes nothing but keeps its clock and markers.
    g::Description hidden = base;
    hidden.parameters = {{"show"}};
    hidden.layers.push_back({"upper", {{"wave", "wave"}}, {}, g::Blend::override, 1, "show"});
    hidden.markers = {{"wave", .5, "peak"}};
    Graph off(rig, hidden);
    Animator c(off), plainAgain(plain);
    int peaks = 0;
    for (int i = 0; i < 80; ++i) {
        check(c.update(1.0 / 60) && plainAgain.update(1.0 / 60), "advance");
        check(same(c.locals(), plainAgain.locals()), "a hidden layer leaves the pose bit for bit");
        for (const auto& e : c.events())
            peaks += e.name == "peak";
    }
    check(peaks == 1, "a hidden layer still fires its markers: " + std::to_string(peaks));
    c.set("show", 1.f);
    check(c.update(1.0 / 60), "show");
    const auto waving = clipPose(rig, "wave", 81.0 / 60);
    check(difference(c.locals().subspan(arm, 1), std::span(waving).subspan(arm, 1)) < 1e-5f,
          "showing it again samples the current time");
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
    d.markers = {{"walk", .1, "step"}, {"jog", .15, "step"}};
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
        {"trigger time", [](auto& d) { d.parameters[1].lasts = 0; }, {"\"go\"", "lasts"}},
        {"space markers", [](auto& d) {
             d.layers[0].states[1] = {"walk", "", {{"walk", {0, 0}}, {"jog", {1, 0}}}, "speed"};
             d.markers = {{"walk", .1, "step"}, {"jog", .9, "step"}};
         }, {"\"walk\"", "\"jog\"", "\"step\"", "12.5 %", "75.0 %"}},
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
    check(thrown([&] { animator.set("go", 1.f); }).find("\"go\"") != std::string::npos, "a trigger is not set as a number");
    check(thrown([&] { animator.trigger("speed"); }).find("\"speed\"") != std::string::npos, "a number is not triggered");
    check(thrown([&] { animator.set("speed", NAN); }).find("\"speed\"") != std::string::npos, "nonfinite value");
    check(thrown([&] { (void)graph.limb("arm"); }).find("\"arm\"") != std::string::npos, "unknown limb");
    check(thrown([&] { animator.reach(3, {}, {}, 1); }).find("limb 3") != std::string::npos, "unknown limb index");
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


// Triggers wait a bounded time, can be cleared, and every layer sees them in one update.
void triggers() {
    auto rig = walker();
    static_assert(!std::is_copy_constructible_v<Graph> && !std::is_move_constructible_v<Graph>,
                  "animators borrow a graph at a fixed address");
    // A double tap during a jump must not fire a second jump when the first one ends.
    g::Description d;
    d.parameters = {{"jump", g::Kind::trigger}, {"speed"}, {"held", g::Kind::trigger, 0, INFINITY}};
    d.layers = {{"base",
                 {{"move", "idle"}, {"jump", "steps", {}, "", "", false}},
                 {{"", "jump", {{"jump"}}, .1f}, {"jump", "move", {}, .1f, .9f}, {"move", "jump", {{"held"}}, .1f}}}};
    Graph graph(rig, d);
    Animator a(graph);
    const int jump = graph.state(0, "jump");
    a.trigger("jump");
    check(a.update(1.0 / 60) && a.state(0) == jump, "the jump starts");
    check(a.update(.2), "advance");
    a.trigger("jump"); // Pressed again in the air, where no transition takes it.
    int jumps = 0, last = a.state(0);
    for (int i = 0; i < 120; ++i) {
        check(a.update(1.0 / 60), "advance");
        jumps += a.state(0) != last && a.state(0) == jump;
        last = a.state(0);
    }
    check(jumps == 0, "a stale trigger clears after its time instead of firing later: " + std::to_string(jumps));
    // lasts: 0.25 s by default, counted in update time. The update that sets it always tests it.
    Animator b(graph);
    check(b.update(.5), "land");
    b.set("speed", 1.5); // A double literal compiles and converts to float.
    check(b.get(graph.parameter("speed")) == 1.5f, "a double value is stored as float");
    check(thrown([&] { b.set(graph.parameter("jump"), 1); }).find("\"jump\"") != std::string::npos,
          "an integer for a trigger is refused by name");
    // Wait in a state with no way out on "jump": the jump state itself, where any-state excludes it.
    b.trigger("jump");
    check(b.update(1.0 / 60) && b.state(0) == jump, "jump");
    b.trigger("jump");
    check(b.update(.2) && b.get(graph.parameter("jump")) == 1, "still waiting after 0.2 s");
    check(b.update(.1) && b.get(graph.parameter("jump")) == 0, "cleared after 0.25 s");
    b.trigger("jump");
    b.reset("jump");
    check(b.get(graph.parameter("jump")) == 0, "reset clears a trigger");
    check(thrown([&] { b.reset("speed"); }).find("\"speed\"") != std::string::npos, "reset refuses a number by name");
    b.trigger("held");
    for (int i = 0; i < 100; ++i)
        check(b.update(.1), "advance");
    check(b.state(0) == graph.state(0, "move") || b.state(0) == jump, "playing");
    // held waits forever, so it fires as soon as the character is back in move.
    check(b.get(graph.parameter("held")) == 0, "an endless trigger fired once it could");

    // Two layers that test one trigger both fire on it, whichever comes first.
    for (bool upperFirst : {false, true}) {
        g::Description two;
        two.parameters = {{"wave", g::Kind::trigger}};
        g::Layer base{"base", {{"walk", "walk"}, {"stop", "idle"}}, {{"walk", "stop", {{"wave"}}, .2f}}};
        g::Layer upper{"upper", {{"rest", "idle"}, {"wave", "wave"}}, {{"rest", "wave", {{"wave"}}, .2f}},
                       g::Blend::override, 1, "", {{"chest"}}};
        if (upperFirst)
            two.layers = {base, upper}; // The base layer must come first; swap the trigger order instead.
        else
            two.layers = {base, upper};
        Graph both(rig, two);
        Animator c(both);
        check(c.update(.1), "advance");
        c.trigger("wave");
        check(c.update(1.0 / 60), "advance");
        check(c.state(0) == both.state(0, "stop") && c.state(1) == both.state(1, "wave"),
              "every layer that tests a trigger sees it in the same update");
        check(c.get(both.parameter("wave")) == 0, "and it is consumed once");
    }
}

// A backward one-shot starts at its end and counts exit time in its own direction.
void backward() {
    auto rig = walker();
    g::Description d;
    d.parameters = {{"go", g::Kind::trigger}};
    d.layers = {{"base",
                 {{"rev", "steps", {}, "", "", false, -1}, {"idle", "idle"}, {"again", "back", {}, "", "", false, -1}},
                 {{"idle", "again", {{"go"}}, 0.f}, {"again", "idle", {}, 0.f, .9f}}}};
    Graph graph(rig, d);
    Animator a(graph);
    check(a.phase(0) == 1, "a backward one-shot entry state starts at its end");
    check(a.update(.3), "advance");
    check(std::abs(a.phase(0) - .5) < 1e-6, "and plays toward its start: " + std::to_string(a.phase(0)));
    g::Description e = d;
    e.layers[0].states = {{"idle", "idle"}, {"rev", "steps", {}, "", "", false, -1}, {"again", "back", {}, "", "", false, -1}};
    Graph second(rig, e);
    Animator b(second);
    b.trigger("go");
    check(b.update(1.0 / 60) && b.state(0) == second.state(0, "again") && b.phase(0) == 1, "enters at the end");
    int frames = 1;
    while (b.state(0) == second.state(0, "again") && frames < 100) {
        check(b.update(1.0 / 60), "advance");
        ++frames;
    }
    // Exit 0.9 of a 0.6 s clip is 0.54 s of backward play.
    check(frames >= 32 && frames <= 34, "exit time counts in the playback direction: left after " +
                                            std::to_string(frames) + " frames");
}

// Root motion of a blend space, a long step and across an interruption and a reload.
void rootBlend() {
    auto rig = walker();
    {
        // jog (1.2 s, 2.4 m a loop) and dash (0.6 s, 1.8 m a loop) at 50/50 travel 2.1 m a 0.9 s cycle.
        g::Description d;
        d.parameters = {{"pace", g::Kind::number, .5f}};
        d.layers = {{"base", {{"move", "", {{"jog", {0, 0}}, {"dash", {1, 0}}}, "pace"}}}};
        d.rootMotion = "root";
        Graph graph(rig, d);
        Animator a(graph);
        double travel = 0;
        for (int i = 0; i < 54; ++i) {
            check(a.update(1.0 / 60), "advance");
            travel += a.rootMotion().translation.z;
            check(std::abs(a.rootMotion().translation.x) < 1e-6f, "straight");
        }
        check(std::abs(travel - 2.1) < 1e-4, "a 1D space blends root motion with its weights: " + std::to_string(travel));
    }
    {
        // One 1.25 s step over the 1 s turn equals many small ones.
        g::Description d;
        d.layers = {{"base", {{"turn", "turn"}}}};
        d.rootMotion = "root";
        Graph graph(rig, d);
        const auto integrate = [&](double dt, int steps) {
            Animator a(graph);
            glm::dvec3 position(0);
            double yaw = 0;
            for (int i = 0; i < steps; ++i) {
                check(a.update(dt), "advance");
                auto m = a.rootMotion();
                double c = std::cos(yaw), s = std::sin(yaw);
                position += glm::dvec3(c * m.translation.x + s * m.translation.z, 0, -s * m.translation.x + c * m.translation.z);
                yaw += m.yaw;
            }
            return std::pair{position, yaw};
        };
        auto [coarse, coarseYaw] = integrate(1.25, 4);
        auto [fine, fineYaw] = integrate(1.0 / 240, 1200);
        check(glm::length(coarse - fine) < 1e-4 && std::abs(glm::degrees(coarseYaw - fineYaw)) < .01,
              "a step over several loops composes them: " + std::to_string(glm::length(coarse - fine) * 1000) + " mm");
    }
    // Root velocity stays continuous when a blend is interrupted and when the graph is reloaded.
    g::Description d;
    d.parameters = {{"go", g::Kind::trigger}, {"stop", g::Kind::trigger}};
    d.layers = {{"base",
                 {{"A", "jog"}, {"B", "dash"}, {"C", "jog"}},
                 {{"A", "B", {{"go"}}, .4f}, {"", "C", {{"stop"}}, .4f, -1, g::Ease::smooth, 5}}}};
    d.rootMotion = "root";
    Graph graph(rig, d);
    Animator a(graph);
    const double dt = 1.0 / 60;
    float speed = 2, worst = 0, slowest = 10;
    for (int frame = 0; frame < 90; ++frame) {
        if (frame == 10)
            a.trigger("go");
        if (frame == 22)
            a.trigger("stop");
        check(a.update(dt), "advance");
        float now = a.rootMotion().translation.z / static_cast<float>(dt);
        worst = std::max(worst, std::abs(now - speed));
        slowest = std::min(slowest, now);
        speed = now;
    }
    check(worst < .1f && slowest > 1.99f, "root velocity has no jump at an interruption: " + std::to_string(worst) +
                                              " m/s in a frame, slowest " + std::to_string(slowest) + " m/s");
    g::Description edited = d;
    edited.layers[0].states.push_back({"D", "dash"});
    Graph next(rig, edited);
    a.bind(next, .3f);
    worst = 0;
    for (int frame = 0; frame < 30; ++frame) {
        check(a.update(dt), "advance");
        float now = a.rootMotion().translation.z / static_cast<float>(dt);
        worst = std::max(worst, std::abs(now - speed));
        speed = now;
    }
    check(worst < .1f, "root velocity has no jump across a reload: " + std::to_string(worst));
}

// A look-at over an offset chain reaching up and down.
void lookPitch() {
    auto rig = walker();
    rig.bones[head].rest.translation = {0, .1f, .12f};
    g::Description d;
    d.layers = {{"base", {{"stand", "idle"}}}};
    d.looks = {{"gaze", {"spine", "chest", "neck", "head"}, {0, 0, 1}, {glm::radians(30.f)}}};
    Graph graph(rig, d);
    for (float pitch : {-40.f, 30.f, 60.f})
        for (float distance : {2.f, .5f}) {
            Animator a(graph);
            check(a.update(.3), "pose");
            auto start = worldOf(rig, a.locals(), head);
            glm::vec3 from(start[3]);
            float p = glm::radians(pitch), yaw = glm::radians(25.f);
            glm::vec3 target = from + distance * glm::vec3(std::cos(p) * std::sin(yaw), std::sin(p), std::cos(p) * std::cos(yaw));
            a.look(0, target, 1);
            a.solve();
            auto tip = worldOf(rig, a.locals(), head);
            float miss = degrees(glm::mat3(tip) * glm::vec3(0, 0, 1), target - glm::vec3(tip[3]));
            check(miss < .1f, "an offset chain reaches a pitched target within 0.1 degrees: " + std::to_string(miss));
        }
}

// Markers in a blend space fire once from the shared phase while the leading sample changes.
void spaceEvents() {
    auto rig = walker();
    g::Description d;
    d.parameters = {{"speed"}};
    d.layers = {{"base", {{"move", "", {{"walk", {0, 0}}, {"jog", {1, 0}}}, "speed"}}}};
    // Same fraction of each clip: 0.125 of 0.8 s and of 1.2 s. "breath" is only in jog.
    d.markers = {{"walk", .1, "step"}, {"jog", .15, "step"}, {"jog", .6, "breath"}};
    Graph graph(rig, d);
    Animator a(graph);
    int steps = 0, breaths = 0;
    double phase = 0;
    for (int frame = 0; frame < 3000; ++frame) {
        // Sweep across 0.5 every frame so the heaviest sample keeps changing.
        a.set("speed", frame % 2 ? .45f : .55f);
        check(a.update(1.0 / 60), "advance");
        for (const auto& e : a.events()) {
            if (e.name == "step") {
                ++steps;
                check(e.weight > .99f, "both samples carry the step");
            } else if (e.name == "breath") {
                ++breaths;
                check(e.weight > .4f && e.weight < .6f && e.clip == rig.clip("jog"), "only jog carries the breath");
            }
        }
        phase += (1.0 / 60) / (.5 * .8 + .5 * 1.2);
    }
    const int expected = static_cast<int>(std::floor(phase - .125)) + 1;
    check(steps == expected, "a blend-space marker fires once a cycle: " + std::to_string(steps) + " of " +
                                 std::to_string(expected));
    check(breaths == static_cast<int>(std::floor(phase - .5)) + 1, "a marker of one sample fires once a cycle");
    // A huge step fires a bounded number of markers and does not allocate.
    g::Description loop;
    loop.layers = {{"base", {{"loop", "steps"}}}};
    loop.markers = {{"steps", .1, "a"}, {"steps", .2, "b"}, {"steps", .3, "c"}};
    Graph many(rig, loop);
    Animator b(many);
    const auto made = allocations.load();
    const bool stepped = b.update(60);
    const auto after = allocations.load();
    check(stepped, "a minute in one update");
    check(after == made, "a huge step does not allocate");
    check(b.events().size() == 15, "it fires five loops of markers: " + std::to_string(b.events().size()));
    check(b.droppedEvents() == 285, "and counts the other 95: " + std::to_string(b.droppedEvents()));
    for (std::size_t i = 1; i < b.events().size(); ++i)
        check(b.events()[i - 1].at <= b.events()[i].at, "in order");
    check(b.update(1.0 / 60) && b.droppedEvents() == 0, "the count is of one update");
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
    // Player edits on a driven pose expire at the next advance, as they do for clips.
    const auto turned10 = glm::angleAxis(glm::radians(10.f), glm::vec3(0, 1, 0));
    for (int i = 0; i < 10; ++i)
        check(p.advance(1.0 / 60) && p.rotate(neck, turned10), "advance, then rotate");
    check(std::abs(turned(animator.locals()[neck].rotation, p.locals()[neck].rotation) - 10) < .01f,
          "rotations do not pile up on a driven pose");
    check(p.advance(1.0 / 60) && difference(p.locals(), animator.locals()) < 1e-6f, "advance restores the driven pose");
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
    d.markers = {{"walk", .1, "step"}, {"jog", .15, "step"}, {"idle", .5, "blink"}};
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
        largeSpaces();
        transitions();
        phaseSync();
        events();
        rootMotion();
        limb();
        lookAt();
        layers();
        determinism();
        rejections();
        triggers();
        backward();
        rootBlend();
        lookPitch();
        spaceEvents();
        player();
        allocationFree();
        std::cout << "Animation graph weights, transitions, sync, events, root motion, IK, layers, determinism, "
                     "rejections, triggers, backward play, blended root motion, pitched look-at, blend-space "
                     "markers and allocation passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    return 0;
}
