#include "crowd.hpp"
#include "map.hpp"
#include "walkers.hpp"

#include <raysynapse/render/debug.hpp>

namespace raysynapse::navigation {
using namespace detail;
namespace {
struct Pen {
    render::DebugLines& lines;
    glm::vec3 eye;
    float reach;
    const Space* space = nullptr; // Of what it gets, if that is on a platform.
    void line(glm::vec3 a, glm::vec3 b, glm::vec4 colour, float width = 1) {
        if (space)
            a = World::outOf(*space, a), b = World::outOf(*space, b);
        const auto away = [&](glm::vec3 p) { return length(p - eye); };
        if (std::min(away(a), away(b)) < reach && lines.lines().size() < render::DebugLines::capacity)
            lines.line(a, b, colour, width);
    }
    void in(const World& w, std::uint32_t index) { space = index ? &w.spaces[index] : nullptr; }
    void ring(glm::vec3 at, float radius, glm::vec4 colour) {
        constexpr float round[8][2]{{1, 0}, {.7071f, .7071f}, {0, 1}, {-.7071f, .7071f}, {-1, 0}, {-.7071f, -.7071f}, {0, -1}, {.7071f, -.7071f}};
        for (int i = 0; i < 8; ++i)
            line(at + glm::vec3(round[i][0], 0, round[i][1]) * radius, at + glm::vec3(round[(i + 1) % 8][0], 0, round[(i + 1) % 8][1]) * radius, colour);
    }
    void prism(const Mark& mark, glm::vec4 colour) {
        if (mark.outline.empty()) {
            ring({mark.centre.x, mark.low, mark.centre.y}, mark.radius, colour), ring({mark.centre.x, mark.high, mark.centre.y}, mark.radius, colour);
            return;
        }
        for (std::size_t i = 0; i < mark.outline.size(); ++i) {
            const auto a = mark.outline[i], b = mark.outline[(i + 1) % mark.outline.size()];
            line({a.x, mark.low, a.y}, {b.x, mark.low, b.y}, colour), line({a.x, mark.high, a.y}, {b.x, mark.high, b.y}, colour), line({a.x, mark.low, a.y}, {a.x, mark.high, a.y}, colour);
        }
    }
};
constexpr glm::vec3 above(0, .03f, 0); // So that the ground does not hide it.
glm::vec4 colourOf(std::uint8_t kind) { // Ordinary ground is blue, and each other kind has its own.
    constexpr float some[6][3]{{.1f, .6f, 1}, {1, .6f, .1f}, {.7f, .3f, 1}, {.3f, 1, .4f}, {1, .3f, .6f}, {.9f, .9f, .2f}};
    const auto& c = some[kind % 6];
    return {c[0], c[1], c[2], 1};
}
} // namespace

void Map::draw(render::DebugLines& lines, const Picture& picture) const {
    const auto& w = *world;
    Pen pen{lines, picture.eye, picture.distance, nullptr};
    const float size = float(w.tileSize());
    if (picture.ground)
        for (std::uint32_t index = 0; index < w.slots.size(); ++index) {
            const auto& slot = w.slots[index];
            const glm::vec2 low(float(slot.originX), float(slot.originZ)), eye = flat(w.seenFrom(slot.space, {picture.eye, 0})), away = glm::max(glm::max(low - eye, eye - low - size), glm::vec2(0));
            if (!slot.tile || slot.body != picture.body || length(away) > picture.distance)
                continue;
            pen.in(w, slot.space);
            for (std::uint32_t i = 0; i < slot.polys.size(); ++i) {
                const auto polygon = index << 12 | i;
                const auto all = w.sides(polygon);
                const auto& p = slot.polys[i];
                auto colour = p.door && !w.locks[p.door].open ? glm::vec4(1, .1f, .1f, 1) : colourOf(p.kind % crouch);
                if (p.kind >= crouch) // Darker where one has to crouch.
                    colour = {colour.r * .4f, colour.g * .4f, colour.b * .4f, 1};
                for (std::size_t k = 0; k < all.size(); ++k) {
                    const auto &a = all[k], &b = all[(k + 1) % all.size()];
                    if (a.to != nobody && a.to < polygon)
                        continue; // The other side has drawn it.
                    const bool wall = a.to == nobody;
                    colour.a = wall ? 1 : .25f;
                    pen.line(glm::vec3(a.at.x, a.y, a.at.y) + above, glm::vec3(b.at.x, w.height(polygon, b.at), b.at.y) + above, colour, wall ? 2.f : 1.f);
                }
            }
        }
    if (picture.obstacles) {
        for (const auto& [number, mark] : w.marks)
            pen.in(w, mark.space), pen.prism(mark.mark, mark.batch > w.reached ? glm::vec4(1, .2f, .1f, 1) : mark.what == 'd' ? w.locks[number].open ? glm::vec4(.2f, 1, .3f, 1) : glm::vec4(1, .1f, .1f, 1) : mark.what == 'z' ? colourOf(std::uint8_t(mark.mark.area - 1)) : glm::vec4(.6f, .6f, .6f, 1));
        for (const auto& batch : w.batches) // Tiles that are being built.
            for (const auto& job : batch.jobs) {
                if (bodyOf(job->z) != picture.body)
                    continue;
                pen.in(w, spaceOf(job->x));
                const auto y = pen.space ? 0 : picture.eye.y - 1;
                const glm::vec3 a(float(inside(job->x)) * size, y, float(inside(job->z)) * size);
                pen.line(a, a + glm::vec3(size, 0, 0), {1, .2f, .1f, .5f}), pen.line(a, a + glm::vec3(0, 0, size), {1, .2f, .1f, .5f});
                pen.line(a + glm::vec3(size, 0, size), a + glm::vec3(size, 0, 0), {1, .2f, .1f, .5f}), pen.line(a + glm::vec3(size, 0, size), a + glm::vec3(0, 0, size), {1, .2f, .1f, .5f});
            }
    }
    if (picture.links && picture.body < w.recipes.size() && w.recipes[picture.body].farthest) // Jumps: the stretch, and the curve from its middle.
        for (const auto& slot : w.slots) {
            if (!slot.tile || slot.body != picture.body)
                continue;
            pen.in(w, slot.space);
            for (const auto number : slot.made) {
                const auto& leap = w.leaps[number];
                const glm::vec4 colour(.2f, 1, 1, 1);
                const auto a = (leap.start[0] + leap.start[1]) * .5f, b = (leap.end[0] + leap.end[1]) * .5f;
                pen.line(leap.start[0] + above, leap.start[1] + above, colour, 3), pen.line(leap.end[0] + above, leap.end[1] + above, {.2f, 1, 1, .4f});
                for (int i = 0; i < 8; ++i)
                    pen.line(thrown(a, b, leap.top, float(i) / 8) + above, thrown(a, b, leap.top, float(i + 1) / 8) + above, colour);
            }
        }
    if (picture.links)
        for (const auto& [number, link] : w.links) {
            const auto& on = link.of(picture.body);
            const bool there = on.from != nobody;
            const auto end = [&](glm::vec3 at, Platform platform) { return w.seenFrom(0, {at, w.indexOf(platform.number)}); };
            const auto a = end(there ? on.start : link.set.from, link.set.fromOn), b = end(there ? on.end : link.set.to, link.set.toOn);
            pen.in(w, 0);
            const glm::vec4 colour = !there ? glm::vec4(1, 0, 0, 1) : link.open && w.together(link, picture.body) ? glm::vec4(1, 1, .2f, 1) : glm::vec4(.5f, .5f, .5f, 1);
            const float high = .15f * length(b - a) + .1f;
            glm::vec3 last = a;
            for (int i = 1; i <= 8; ++i) {
                const float t = float(i) / 8;
                const auto here = a + (b - a) * t + glm::vec3(0, high * 4 * t * (1 - t), 0);
                pen.line(last, here, colour, 2), last = here;
            }
            pen.ring(a + above, .15f, colour);
            if (link.set.both)
                pen.ring(b + above, .15f, colour);
        }
}
void Crowd::draw(render::DebugLines& lines, glm::vec3 eye, float distance) const {
    const auto& m = walkers->world();
    Pen pen{lines, eye, distance, nullptr};
    for (const auto& w : walkers->all) {
        pen.in(m, w.space);
        const glm::vec4 colour = w.doing == Doing::stopped ? glm::vec4(1, .2f, .2f, 1) : w.held > 1 ? glm::vec4(1, .7f, .1f, 1) : w.doing == Doing::going ? glm::vec4(.2f, 1, .4f, 1) : glm::vec4(.8f, .8f, .8f, 1);
        pen.ring(w.at + above, w.set.radius, colour), pen.ring(w.at + glm::vec3(0, (w.crouched ? m.body(w.set.who.body).crouched : m.body(w.set.who.body).height), 0), w.set.radius, colour);
        pen.line(w.at + above, w.at + above + lift(w.velocity) * .5f, {1, 1, 1, 1}, 2);
        auto last = w.at;
        if (w.next)
            for (std::size_t i = w.next; i < w.path.corners.size(); ++i)
                if (const auto next = walkers->seenBy(w, walkers->cornerOf(w.path, i)); true)
                    pen.line(last + above * 2.f, next + above * 2.f, {colour.r, colour.g, colour.b, .5f}), last = next;
    }
}
} // namespace raysynapse::navigation
