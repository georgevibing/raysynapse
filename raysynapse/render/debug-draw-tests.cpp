// CPU contract for world-space debug shapes and text. No device required.
#include "debug-draw.hpp"
#include "light-shapes.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::render;

const float nan = std::numeric_limits<float>::quiet_NaN();

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
Perspective camera(float ortho = 0) {
    return {.eye = {0, 0, 10}, .forward = {0, 0, -1}, .fovY = std::numbers::pi_v<float> / 2, .aspect = 1, .nearClip = .1f,
            .farClip = 100, .orthoHeight = ortho};
}
DebugDrawStats list(const DebugDraw& d, std::vector<DebugRecord>& out, float height = 400) {
    return d.build(camera(), height, out);
}

void letters() {
    for (int c = 32; c < 127; ++c) {
        const auto path = detail::strokes(static_cast<unsigned char>(c));
        std::size_t points = 0;
        for (std::size_t i = 0; i < path.size();) {
            if (path[i] == ' ') {
                require(points >= 2, "a stroke has two points");
                points = 0, ++i;
                continue;
            }
            require(i + 1 < path.size(), "a point has two numbers");
            require(path[i] >= '0' && path[i] <= '4', "x is inside a letter");
            const char y = path[i + 1];
            require((y >= '0' && y <= '6') || y == 'a' || y == 'b', "y is inside a letter");
            ++points, i += 2;
        }
        require(c == ' ' ? path.empty() : points >= 2, "every letter has a stroke");
        for (int other = 32; other < c; ++other)
            require(path != detail::strokes(static_cast<unsigned char>(other)), "no two letters look the same");
    }
    unsigned boxes = 0;
    detail::writeStrokes("\xc3\xa9", [&](glm::vec2, glm::vec2) { ++boxes; }); // One letter of two bytes.
    require(boxes == 4, "a character outside ASCII is one box");
    // An H extends from 0 to 4 and from 0 to 6, so its strokes give the bounds of the text.
    std::array<glm::vec2, 2> low{glm::vec2(1e9f), glm::vec2(1e9f)}, high{glm::vec2(-1e9f), glm::vec2(-1e9f)};
    detail::writeStrokes("HHHH\nHH", [&](glm::vec2 from, glm::vec2 to) {
        const auto row = std::size_t(from.y < -1);
        low[row] = glm::min(low[row], glm::min(from, to)), high[row] = glm::max(high[row], glm::max(from, to));
    });
    require(low[0].x == -11 && high[0].x == 11 && low[1].x == -5 && high[1].x == 5, "every line is centred");
    require(low[1].y == -high[0].y, "so is the whole text");
}

void time() {
    DebugDraw d;
    std::vector<DebugRecord> out;
    d.frame(.016f);
    d.line({0, 0, 0}, {1, 0, 0});
    d.line({0, 1, 0}, {1, 1, 0}, {.seconds = .05f});
    require(list(d, out).lines == 2, "both show in their frame");
    d.frame(.016f);
    require(list(d, out).lines == 1, "one frame is over");
    d.frame(.016f), d.frame(.016f);
    require(list(d, out).lines == 1, "it stays for its time");
    d.frame(.016f);
    require(list(d, out).lines == 0, "its time is over");

    // A step draws one line. It must be there once in each frame, however many steps a frame has.
    for (const int steps : {1, 0, 0, 3, 0, 2}) {
        d.frame(.016f);
        for (int i = 0; i < steps; ++i) {
            const auto inside = d.step();
            d.line({0, 0, 0}, {0, 1, 0});
        }
        d.line({0, 0, 0}, {0, 0, 1}); // From the frame again.
        require(list(d, out).lines == 2, "a fixed step neither blinks nor doubles");
    }
    d.frame(nan);
    require(d.size() == 1, "a bad length of a frame is no time");

    d.freeze(true);
    d.line({2, 0, 0}, {3, 0, 0});
    d.frame(1);
    require(d.size() == 1 && d.frozen(), "frozen shapes stay and new ones wait");
    d.freeze(false);
    d.enable(false);
    d.line({2, 0, 0}, {3, 0, 0}).text({0, 0, 0}, "no");
    require(d.empty(), "off means nothing");
}

void groups() {
    DebugDraw d;
    std::vector<DebugRecord> out;
    const auto ai = d.channel("ai"), sound = d.channel("sound", false);
    require(ai == 1 && sound == 2 && d.channel("ai") == ai && d.channels().size() == 3, "a name is one group");
    d.frame(0);
    d.line({0, 0, 0}, {1, 0, 0}, {.channel = ai}).line({0, 0, 0}, {1, 0, 0}, {.channel = sound}).line({0, 0, 0}, {1, 0, 0});
    require(list(d, out).lines == 2, "a hidden group takes nothing");
    require(d.show(ai, false) && list(d, out).lines == 1, "a group can go at once");
    require(!d.show(40, true) && !d.shown(40), "an unknown group is refused");
    d.line({0, 0, 0}, {1, 0, 0}, {.channel = 40});
    require(list(d, out).refused == 1, "a shape in an unknown group is counted");
    // Every name has a group of its own, also beyond 256.
    d.frame(0);
    const auto first = unsigned(d.channels().size());
    for (unsigned i = 0; i < 300; ++i) {
        const auto one = d.channel("more " + std::to_string(i));
        require(one == first + i, "a new name is a new group");
        d.line({0, 0, 0}, {1, 0, 0}, {.channel = one});
    }
    DebugDraw copy;
    copy.add(d);
    require(copy.channel("more 299") > 255 && copy.show(copy.channel("more 299"), false), "many groups of another object keep their names");
    require(list(d, out).lines == 300 && list(copy, out).lines == 299, "each of many groups is switched alone");

    DebugDraw worker, all;
    (void)all.channel("first");
    const auto paths = worker.channel("paths");
    worker.line({0, 0, 0}, {1, 0, 0}, {.channel = paths}).text({0, 0, 0}, "x", {.channel = paths});
    all.add(worker);
    require(all.size() == 1 && all.labelCount() == 1 && all.channel("paths") == 2, "groups of another thread keep their name");
    require(all.show(2, false) && list(all, out).lines == 0 && out.empty(), "and are switched here");
}

void shapes() {
    DebugDraw d;
    std::vector<DebugRecord> out;
    const DebugStyle wire{}, solid{.fill = .5f}, faces{.width = 0, .fill = 1};
    const std::array corners{glm::vec3(0), glm::vec3(1, 0, 0), glm::vec3(1, 1, 0), glm::vec3(0, 1, 0)};
    const std::array<std::uint32_t, 6> indices{0, 1, 2, 0, 2, 3};
    const auto count = [&](auto draw, const DebugStyle& style, const char* message) {
        d.frame(0);
        draw(style);
        const auto stats = list(d, out);
        if (stats.refused || stats.dropped || stats.culled)
            throw std::runtime_error(std::string(message) + ": " + std::to_string(stats.refused) + " refused, " +
                                     std::to_string(stats.dropped) + " dropped, " + std::to_string(stats.culled) + " culled");
        return glm::uvec2(stats.lines, stats.triangles);
    };
    const auto is = [&](auto draw, unsigned lines, unsigned triangles, const char* message) {
        require(count(draw, wire, message) == glm::uvec2(lines, 0), message);
        require(count(draw, solid, message) == glm::uvec2(lines, triangles), message);
        require(count(draw, faces, message) == glm::uvec2(0, triangles), message);
    };
    is([&](auto& s) { d.box({-1, -1, -1}, {1, 1, 1}, glm::mat4(1), s); }, 12, 12, "box");
    is([&](auto& s) { d.triangle({0, 0, 0}, {1, 0, 0}, {0, 1, 0}, s); }, 3, 1, "triangle");
    is([&](auto& s) { d.polygon(corners, s); }, 4, 2, "polygon");
    is([&](auto& s) { d.circle({0, 0, 0}, {0, 0, 1}, 1, s); }, 32, 32, "circle");
    is([&](auto& s) { d.arc({0, 0, 0}, {0, 0, 1}, {1, 0, 0}, std::numbers::pi_v<float> / 2, 1, s); }, 10, 8, "arc");
    is([&](auto& s) { d.plane({0, 0, 0}, {0, 0, 2}, 1, s); }, 5, 2, "plane");
    is([&](auto& s) { d.cylinder({0, -1, 0}, {0, 1, 0}, 1, s); }, 68, 128, "cylinder");
    is([&](auto& s) { d.cone({0, 1, 0}, {0, -1, 0}, 1, s); }, 36, 64, "cone");
    is([&](auto& s) { d.mesh(corners, indices, glm::mat4(1), s); }, 6, 2, "mesh");
    is([&](auto& s) { d.frustum({.eye = {0, 0, 2}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 1, .nearClip = .5f, .farClip = 3}, 0, s); }, 12, 12, "frustum");
    is([&](auto& s) { d.sphere({0, 0, 0}, 1, s); }, 96, 224, "sphere");
    is([&](auto& s) { d.capsule({0, -1, 0}, {0, 1, 0}, 1, s); }, 132, 256, "capsule");
    require(count([&](auto& s) { d.arrow({0, 0, 0}, {1, 0, 0}, s); }, wire, "marks").x == 5, "arrow");
    require(count([&](auto& s) { d.lines(corners, true, s); }, wire, "marks").x == 4, "closed lines");
    require(count([&](auto& s) { d.grid({0, 0, 0}, {0, 0, 1}, 1, 2, s); }, wire, "marks").x == 10, "grid");
    require(count([&](auto& s) { d.axes(glm::mat4(1), 1, s); }, wire, "marks").x == 3, "axes");
    require(count([&](auto& s) { d.ray({0, 0, 0}, {2, 0, 0}, {}, glm::vec3(0), s); }, wire, "marks").x == 1, "a ray that met nothing");
    require(count([&](auto& s) { d.ray({0, 0, 0}, {2, 0, 0}, glm::vec3(1, 0, 0), {0, 1, 0}, s); }, wire, "marks").x == 6, "a ray and its hit");

    // Every corner of a solid ball lies on it, and its faces close: each edge is there once in each direction.
    d.frame(0);
    d.sphere({1, 2, 3}, 2, faces);
    (void)list(d, out);
    double volume = 0;
    for (const auto& r : out) {
        for (const auto p : {r.a, r.b, r.c})
            require(std::abs(glm::distance(p, glm::vec3(1, 2, 3)) - 2) < 1e-4f, "a ball is round");
        volume += glm::dot(glm::dvec3(r.a) - glm::dvec3(1, 2, 3), glm::cross(glm::dvec3(r.b) - glm::dvec3(1, 2, 3), glm::dvec3(r.c) - glm::dvec3(1, 2, 3))) / 6;
    }
    require(std::abs(std::abs(volume) / (4. / 3 * std::numbers::pi * 8) - 1) < .1, "a ball is closed and turned one way");

    // Lines of the physics module keep their colour and width.
    DebugLines old;
    old.line({0, 0, 0}, {1, 0, 0}, {1, 0, 0, 1}, 3);
    d.frame(0);
    d.add(old, {.depth = DebugDepth::always});
    (void)list(d, out);
    require(out.size() == 1 && out[0].color == 0xff0000ffu && out[0].width == 3 &&
                out[0].flags >> DebugRecord::depthShift == unsigned(DebugDepth::always), "older lines keep their colour and width");
}

void mistakes() {
    DebugDraw d;
    std::vector<DebugRecord> out;
    d.frame(0);
    d.line({0, 0, 0}, {1, 0, 0});
    d.line({nan, 0, 0}, {1, 0, 0}).sphere({0, 0, 0}, -1).box({1, 1, 1}, {0, 0, 0}).circle({0, 0, 0}, {0, 0, 0}, 1);
    d.cylinder({0, 0, 0}, {0, 0, 0}, 1).line({0, 0, 0}, {1, 0, 0}, {.color = {2, 0, 0, 1}}).line({0, 0, 0}, {1, 0, 0}, {.seconds = nan});
    d.text({0, nan, 0}, "x").text({0, 0, 0}, "x", {}, 1000).mesh(std::array{glm::vec3(0)}, std::array<std::uint32_t, 3>{0, 0, 7});
    d.line({nan, 0, 0}, {1, 0, 0}, {.width = 0}); // Without a line to draw too.
    auto stats = list(d, out);
    require(stats.lines == 1 && stats.refused == 11, "a mistake leaves its shape out and is counted");
    require(d.build(Perspective{}, 400, out).lines == 0 && out.empty(), "a camera that cannot be draws nothing");
    require(d.build(camera(), 0, out).lines == 0, "a picture without height draws nothing");

    d.frame(0);
    for (std::size_t i = 0; i + 7 < DebugDraw::capacity; ++i)
        d.line({0, 0, 0}, {1, 0, 0});
    d.box({0, 0, 0}, {1, 1, 1}); // Needs 12, and 7 are left.
    require(d.size() == DebugDraw::capacity - 7, "a shape without room leaves nothing behind");
    require(list(d, out).dropped == 1, "and is counted");
    d.screenBox({0, 0}, {9, 9}, {.fill = 1}).screenText({0, 0}, "A panel");
    stats = list(d, out);
    require(stats.dropped == 1 && stats.triangles == 2 && stats.labels == 1, "a full world leaves room for the screen");
    for (std::size_t i = 0; i < DebugDraw::screenCapacity; ++i)
        d.screenLine({0, 0}, {1, 1});
    require(list(d, out).dropped > 1 && out.size() <= DebugDraw::capacity + DebugDraw::screenCapacity, "the screen has its own limit");
    d.frame(0);
    require(list(d, out).dropped == 0, "the counts are of one frame");
    for (std::size_t i = 0; i < DebugDraw::maxLabels + 5; ++i)
        d.text({0, 0, 0}, "");
    require(d.labelCount() == DebugDraw::maxLabels && list(d, out).dropped == 5, "words have a limit");

    d.clear(), d.frame(0);
    const lights::Light lamps[]{{.position = {0, 1, 0}, .range = 3, .intensity = {4, 2, 0}}, {.position = {0, 3, 0}, .range = 5, .intensity = glm::vec3(1), .direction = {0, -1, 0}, .outer = .6f, .inner = .3f}, {.range = 1}};
    drawLights(d, lamps);
    stats = list(d, out);
    require(stats.refused == 0 && out.front().color == 0xff0080ffu && stats.lines > 100, "lamps in their own colour, also one that is off");
}

void sight() {
    DebugDraw d;
    std::vector<DebugRecord> out;
    d.frame(0);
    d.line({0, 0, 20}, {1, 0, 20}).line({100, 0, 0}, {101, 0, 0}).line({0, 0, -200}, {1, 0, -200}); // Behind, beside, too far.
    d.line({-100, 0, 0}, {100, 0, 0}).line({0, 0, 20}, {0, 0, 0});                                   // Across the picture, past the eye.
    const auto stats = list(d, out);
    require(stats.culled == 3 && stats.lines == 2, "only what is out of sight is left out");

    // Faces come before lines, and a letter keeps its size in pixels at each distance.
    d.frame(0);
    d.line({0, 0, 0}, {1, 0, 0}).box({0, 0, 0}, {1, 1, 1}, glm::mat4(1), {.width = 0, .fill = 1});
    (void)list(d, out);
    require(out.size() == 13 && out.back().flags == 0, "faces lie under lines");
    for (const float z : {5.f, 0.f, -40.f}) {
        d.frame(0);
        d.text({0, 0, z}, "I", {}, 30);
        require(list(d, out).labels == 1 && out.size() == 3, "a letter has its strokes");
        float low = 1e9f, high = -1e9f;
        for (const auto& r : out)
            for (const auto p : {r.a, r.b})
                low = std::min(low, p.y), high = std::max(high, p.y);
        require(std::abs((high - low) / (2 * (10 - z)) * 400 - 30) < .01f, "a letter keeps its size in pixels");
        require(std::abs(high + low) < 1e-3f, "words stand in the middle of their place");
    }
    d.frame(0);
    d.text({0, 0, 30}, "behind");
    require(list(d, out).labels == 0 && out.empty(), "words behind the camera are left out");
}

void screen() {
    for (const float parallel : {0.f, 12.f}) {
        // Far from the origin, where a place near the camera is no longer exact.
        const Perspective camera{.eye = parallel > 0 ? glm::vec3(300, 20, -200) : glm::vec3(90000, 20, -70000), .forward = glm::normalize(glm::vec3(.3f, -.2f, -1)), .fovY = .9f,
                                 .aspect = 1280.f / 720, .nearClip = .1f, .farClip = 5000, .orthoHeight = parallel};
        DebugDraw d;
        std::vector<DebugRecord> out;
        d.frame(0);
        d.freeze(true);
        d.line(camera.eye + camera.forward * 5.f, camera.eye + camera.forward * 6.f);
        d.screenBox({10, 20}, {110, 60}, {.width = 0, .fill = 1}).screenLine({0, 0}, {1280, 720}).screenText({10, 20}, "H", {}, 60);
        const auto stats = d.build(camera, 720, out);
        require(stats.triangles == 2 && stats.lines == 1 + 3 && stats.labels == 1, "only the screen draws while the world is frozen");
        const auto pixel = [&](glm::vec3 world) {
            const auto clip = camera.projection() * camera.view() * glm::vec4(world, 1);
            return glm::vec2(clip.x / clip.w * .5f + .5f, .5f - clip.y / clip.w * .5f) * glm::vec2(1280, 720);
        };
        const auto at = [&](glm::vec3 world, glm::vec2 wanted) { return glm::length(pixel(world) - wanted) < .3f; };
        require(at(out[0].a, {10, 20}) && at(out[0].b, {110, 20}) && at(out[0].c, {110, 60}), "a box lies on its pixels");
        require(at(out[2].a, {0, 0}) && at(out[2].b, {1280, 720}), "from corner to corner");
        bool top = false, bottom = false;
        for (std::size_t i = 3; i < out.size(); ++i)
            top |= at(out[i].a, {10, 20}) || at(out[i].b, {10, 20}), bottom |= at(out[i].a, {10, 80}) || at(out[i].b, {10, 80});
        require(top && bottom, "a text begins at its corner and is as high as it says");
        d.frame(0);
        require(d.empty(), "for one frame");
    }
}
// Transfers the content of one DebugDraw to another as plain arrays, as between two WebAssembly modules.
void handOver() {
    DebugDraw from, to;
    std::vector<DebugRecord> records, out, own;
    std::vector<DebugLabel> labels;
    from.frame(0), to.frame(0);
    const auto hidden = from.channel("hidden");
    from.show(hidden, false);
    from.line({0, 0, 0}, {1, 0, 0}).box({0, 0, 0}, {1, 1, 1}, glm::mat4(1), {.width = 0, .fill = .5f}).text({0, 1, 0}, "Boss").line({0, 0, 0}, {0, 1, 0}, {.channel = hidden});
    from.take(records, labels);
    require(records.size() == 13 && labels.size() == 1, "what is shown is taken, and nothing of a hidden group");
    const auto group = to.channel("other");
    to.put(records, labels, {.channel = group});
    const auto drawn = list(to, out), wanted = list(from, own);
    require(drawn.labels == wanted.labels && out.size() == own.size(), "it draws the same there");
    to.show(group, false);
    require(list(to, out).labels == 0 && out.empty(), "in the group of its new place");
    to.show(group, true), to.frame(0);
    require(to.empty(), "for one frame");
    records[0].a.x = nan;
    to.put(records, labels, {.seconds = 1});
    require(list(to, out).refused == 1 && to.size() == 12, "a broken line is left out");
    to.frame(.5f);
    require(to.size() == 12, "it stays as long as its style says");
    to.frame(.6f);
    require(to.empty(), "and then goes");
}
} // namespace

int main() {
    try {
        letters(), time(), groups(), shapes(), mistakes(), sight(), screen(), handOver();
        std::cout << "Debug draw checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << "Failed: " << e.what() << '\n';
        return 1;
    }
}
