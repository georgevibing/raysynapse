// CPU contract for debug lines and transparent ordering. No device required.
#include "../device/debug.hpp"
#include "debug.hpp"
#include "paths.hpp"
#include "primitives.hpp"
#include "renderer.hpp"
#include "transparency.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace raysynapse::render;
using raysynapse::gpu::Hud;

const glm::vec4 white(1);
const float nan = std::numeric_limits<float>::quiet_NaN();

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class E> void rejects(auto action, const char* message) {
    try {
        action();
    } catch (const E&) {
        return;
    }
    throw std::runtime_error(std::string("Accepted ") + message);
}

Perspective lookAt(glm::vec3 eye, glm::vec3 target, float orthoHeight = 0) {
    return {.eye = eye,
            .forward = glm::normalize(target - eye),
            .fovY = std::numbers::pi_v<float> / 2,
            .aspect = 1,
            .nearClip = .1f,
            .farClip = 100,
            .orthoHeight = orthoHeight};
}

// ---- Debug lines ----

constexpr int side = 400;
const glm::vec4 viewport(100, 50, 200, 200);

struct Raster {
    std::vector<int> pixels = std::vector<int>(side * side);
    unsigned rects = 0;
    void operator()(glm::vec4 r, glm::vec4) {
        ++rects;
        require(r.x >= viewport.x && r.y >= viewport.y && r.x + r.z <= viewport.x + viewport.z &&
                    r.y + r.w <= viewport.y + viewport.w && r.z > 0 && r.w > 0,
                "Rectangle left the viewport");
        require(r == glm::round(r), "Rectangle is not on whole pixels");
        for (int y = int(r.y); y < int(r.y + r.w); ++y)
            for (int x = int(r.x); x < int(r.x + r.z); ++x)
                require(++pixels[std::size_t(y * side + x)] == 1, "Line covered a pixel twice");
    }
    [[nodiscard]] bool touches(glm::dvec2 p) const {
        for (int y = int(p.y) - 1; y <= int(p.y) + 1; ++y)
            for (int x = int(p.x) - 1; x <= int(p.x) + 1; ++x)
                if (x >= 0 && y >= 0 && x < side && y < side && pixels[std::size_t(y * side + x)])
                    return true;
        return false;
    }
};

// Sampled world points must land on the line, using the public projection.
void follows(const Perspective& camera, glm::vec3 a, glm::vec3 b, const DebugOptions& options = {}) {
    DebugLines lines;
    lines.line(a, b, white);
    Raster raster;
    const auto stats = lines.draw(camera, viewport, raster, options);
    require(stats.lines == 1 && stats.drawn == 1 && stats.quads == raster.rects, "Line was not drawn");
    unsigned seen = 0;
    for (int i = 0; i <= 200; ++i) {
        const auto p = camera.project(glm::mix(a, b, float(i) / 200));
        if (!p || !p->inside)
            continue;
        ++seen;
        require(raster.touches({viewport.x + p->uv.x * viewport.z, viewport.y + p->uv.y * viewport.w}),
                "Line does not follow the camera projection");
    }
    require(seen > 10, "Projection sample count");
}

void debugProjection() {
    const auto camera = lookAt({0, 0, 0}, {0, 0, -1});
    follows(camera, {-1, 0, -2}, {1, 0, -2});
    follows(camera, {-1, -1.2f, -2}, {1.1f, 1, -3});
    follows(camera, {.2f, -1.5f, -2}, {.1f, 1.3f, -2});
    follows(camera, {3, 3, -2}, {-3, -2, -2});     // both ends outside the image
    follows(camera, {.1f, -.5f, 2}, {0, -.4f, -50}); // passes the camera
    follows(lookAt({3, 2, 4}, {0, 0, 0}), {-1, 0, 1}, {1, 1, -1});
    follows(lookAt({3, 2, 4}, {0, 0, 0}, 5), {-1, 0, 1}, {1, 1, -1});

    DebugLines hidden;
    hidden.line({0, 0, 1}, {0, 1, 2}, white);       // behind
    hidden.line({0, 0, -200}, {1, 0, -300}, white); // past the far plane
    hidden.line({9, 0, -2}, {9, 1, -2}, white);     // beside the image
    const auto stats = hidden.draw(camera, viewport, Raster{});
    require(stats == DebugStats{.lines = 3, .culled = 3}, "Hidden lines must be culled");

    DebugLines thick;
    thick.line({-1, 0, -2}, {1, 0, -2}, white, 5);
    Raster raster;
    thick.draw(camera, viewport, raster);
    require(raster.rects == 1 && std::ranges::count(raster.pixels, 1) >= 500 &&
                std::ranges::count(raster.pixels, 1) <= 510,
            "Horizontal line width");
}

void debugBudget() {
    const auto camera = lookAt({0, 0, 0}, {0, 0, -1});
    DebugLines lines;
    lines.line({-1, -1, -2}, {1, 1, -2}, white).line({-1, 0, -2}, {1, 0, -2}, white);
    const auto tight = lines.draw(camera, viewport, Raster{}, {.maxQuads = 10});
    require(tight.dropped == 1 && tight.drawn == 1 && tight.quads == 1, "Budget drops whole lines");
    const auto none = lines.draw(camera, viewport, Raster{}, {.maxQuads = 0});
    require(none.dropped == 2 && none.quads == 0, "Zero budget");

    DebugLines diagonal;
    diagonal.line({-1, -1, -2}, {1, 1, -2}, white);
    Raster raster;
    const auto coarse = diagonal.draw(camera, viewport, raster, {.quadsPerLine = 4});
    require(coarse.coarse == 1 && coarse.quads == 4, "Coarse line keeps its budget");
    unsigned columns = 0;
    for (int x = 0; x < side; ++x) {
        bool any = false;
        for (int y = 0; y < side; ++y)
            any = any || raster.pixels[std::size_t(y * side + x)];
        columns += any;
    }
    require(columns >= 100 && columns <= 102, "Coarse line must stay continuous along its axis");

    Hud hud;
    while (hud.size() < Hud::capacity - 1)
        hud.rect({0, 0, 1, 1}, white);
    DebugLines two;
    two.line({-1, 0, -2}, {1, 0, -2}, white).line({-1, .5f, -2}, {1, .5f, -2}, white);
    const auto full = raysynapse::gpu::drawDebug(hud, two, camera, viewport);
    require(full.drawn == 1 && full.dropped == 1 && hud.size() == Hud::capacity, "Full HUD drops lines");
    hud.clear();
    const auto room = raysynapse::gpu::drawDebug(hud, two, camera, viewport);
    require(room.drawn == 2 && hud.size() == room.quads && hud.batches() == 1 &&
                hud.quads()[0].color == white && hud.quads()[0].mode == 0,
            "HUD adapter records");
    require(raysynapse::gpu::drawDebug(hud, DebugLines{}, camera, viewport) == DebugStats{}, "Empty list");
}

void debugShapes() {
    DebugLines lines;
    const auto camera = lookAt({1, 2, 3}, {0, 0, 0});
    lines.box({-1, -1, -1}, {1, 2, 3}, glm::mat4(1), white).axes(glm::mat4(1)).cross({0, 0, 0}, 1, white);
    require(lines.size() == 18, "Box, axes and cross counts");
    lines.clear();
    lines.sphere({1, 2, 3}, 2, white, 16);
    require(lines.size() == 48, "Sphere line count");
    for (const auto& l : lines.lines())
        require(std::abs(glm::length(l.from - glm::vec3(1, 2, 3)) - 2) < 1e-5f, "Sphere radius");
    for (const float ortho : {0.f, 4.f}) {
        auto lens = camera;
        lens.orthoHeight = ortho;
        lines.clear();
        lines.frustum(lens, white, 10);
        require(lines.size() == 12, "Frustum line count");
        for (const auto& l : lines.lines())
            for (const auto p : {l.from, l.to}) {
                const auto at = lens.project(p);
                require(at && std::abs(std::abs(at->uv.x - .5f) - .5f) < 1e-3f &&
                            std::abs(std::abs(at->uv.y - .5f) - .5f) < 1e-3f &&
                            (std::abs(at->depth - .1f) < 1e-3f || std::abs(at->depth - 10) < 1e-3f),
                        "Frustum corners");
            }
    }

    lines.clear();
    using Invalid = std::invalid_argument;
    rejects<Invalid>([&] { lines.line({nan, 0, 0}, {}, white); }, "a nonfinite point");
    rejects<Invalid>([&] { lines.line({}, {1, 0, 0}, glm::vec4(2)); }, "a bright colour");
    rejects<Invalid>([&] { lines.line({}, {1, 0, 0}, white, 0); }, "zero width");
    rejects<Invalid>([&] { lines.box({1, 0, 0}, {0, 1, 1}, glm::mat4(1), white); }, "an inverted box");
    rejects<Invalid>([&] { lines.box({0, 0, 0}, {1, 1, 1}, glm::mat4(nan), white); }, "a bad transform");
    rejects<Invalid>([&] { lines.circle({}, {0, 0, 0}, 1, white); }, "a zero normal");
    rejects<Invalid>([&] { lines.sphere({}, 1, white, 2); }, "two segments");
    rejects<Invalid>([&] { lines.cross({}, -1, white); }, "a negative size");
    rejects<Invalid>([&] { lines.frustum(camera, white, .05f); }, "a short frustum");
    rejects<Invalid>([&] { lines.frustum(Perspective{}, white); }, "an invalid frustum camera");
    require(lines.empty(), "Rejected shapes must add nothing");
    rejects<Invalid>([&] { lines.draw(Perspective{}, viewport, Raster{}); }, "an invalid camera");
    rejects<Invalid>([&] { lines.draw(camera, {0, 0, 0, 5}, Raster{}); }, "an empty viewport");
    rejects<Invalid>([&] { lines.draw(camera, {0, nan, 5, 5}, Raster{}); }, "a nonfinite viewport");
    rejects<Invalid>([&] { lines.draw(camera, viewport, Raster{}, {.quadsPerLine = 0}); }, "no line budget");
    while (lines.size() < DebugLines::capacity - 1)
        lines.line({}, {1, 0, 0}, white);
    rejects<std::length_error>([&] { lines.cross({}, 1, white); }, "lines past capacity");
    require(lines.size() == DebugLines::capacity - 1, "A partial shape must roll back");
}

// ---- Transparent meshes ----

// A U-shaped block, so one view ray can cross four or more walls.
Geometry channel() {
    const glm::vec2 outline[] = {{0, 0}, {3, 0}, {3, 3}, {2, 3}, {2, 1}, {1, 1}, {1, 3}, {0, 3}};
    auto g = extrude(outline, 1);
    for (auto& v : g.vertices)
        v.position -= glm::vec3(1.5f, 1.5f, .5f);
    return g;
}

double area(const Geometry& g) {
    double sum = 0;
    for (std::size_t i = 0; i < g.indices.size(); i += 3) {
        const glm::dvec3 a(g.vertices[g.indices[i]].position), b(g.vertices[g.indices[i + 1]].position),
            c(g.vertices[g.indices[i + 2]].position);
        sum += glm::length(glm::cross(b - a, c - a)) * .5;
    }
    return sum;
}

void closed(const Geometry& g) {
    using Point = std::array<float, 3>;
    std::map<std::pair<Point, Point>, int> edges;
    for (std::size_t i = 0; i < g.indices.size(); i += 3)
        for (std::size_t j = 0; j < 3; ++j) {
            const auto p = g.vertices[g.indices[i + j]].position,
                       q = g.vertices[g.indices[i + (j + 1) % 3]].position;
            ++edges[{{p.x, p.y, p.z}, {q.x, q.y, q.z}}];
        }
    for (const auto& [edge, count] : edges)
        require(count == 1 && edges.contains({edge.second, edge.first}), "Subdivision opened a seam");
}

void subdivision() {
    for (const auto& source : {box(), channel(), box(4, .3f, 1)})
        for (const float edge : {.9f, .37f}) {
            const auto g = subdivide(source, edge);
            for (std::size_t i = 0; i < g.indices.size(); i += 3)
                for (std::size_t j = 0; j < 3; ++j)
                    require(glm::distance(g.vertices[g.indices[i + j]].position,
                                          g.vertices[g.indices[i + (j + 1) % 3]].position) <= edge * 1.00001f,
                            "Edge exceeds the limit");
            require(std::abs(area(g) - area(source)) < 1e-4, "Subdivision changed the surface area");
            closed(g);
            MeshBuilder b;
            (void)b.geometry(g); // checks every position and tangent frame
        }
    const auto same = subdivide(box(), 10);
    require(same.vertices.size() == 24 && same.indices == box().indices, "Short edges stay as authored");

    const glm::vec3 p[] = {{0, 0, 0}, {2, 0, 0}, {0, 1, 0}};
    const glm::vec2 uv[] = {{0, 0}, {1, 0}, {0, 1}};
    const glm::vec4 colors[] = {{0, 0, 0, 1}, {1, 0, 0, 0}, {0, 1, 0, 1}};
    const auto g = subdivide(triangles(p, {}, uv, colors), 1.2f);
    require(g.vertices.size() > 3, "Long edges must split");
    for (const auto& v : g.vertices)
        require(std::abs(v.uv.x - v.position.x / 2) < 1e-6f && std::abs(v.uv.y - v.position.y) < 1e-6f &&
                    std::abs(v.color.x - v.uv.x) < 1e-6f,
                "Attributes must interpolate");

    rejects<std::length_error>([] { (void)subdivide(box(), .001f, 1000); }, "an unbounded split");
    rejects<std::invalid_argument>([] { (void)subdivide(box(), -1); }, "a negative edge");
    rejects<std::invalid_argument>([] { (void)subdivide(box(), nan); }, "a nonfinite edge");
    rejects<std::invalid_argument>([] { (void)subdivide({}, 1); }, "an empty mesh");
}

// One placement as a single draw.
Scene glass(const Geometry& g, bool doubleSided = true) {
    MeshBuilder b;
    const auto finish = b.material(
        {.name = "glass", .base = {.6f, .8f, 1, .3f}, .blend = true, .doubleSided = doubleSided});
    b.mesh(g, finish);
    return b.finish();
}

void splitting() {
    const auto source = channel();
    const auto count = std::uint32_t(source.indices.size() / 3);
    auto scene = glass(source);
    const auto before = scene;
    const auto split = splitDraw(scene, 0);
    require(split.original == 0 && split.firstAdded == 1 && split.addedCount == count - 1 &&
                split.triangles == count && split.addedVertices == 0 && scene.draws.size() == count,
            "One draw per triangle");
    require(scene.indices == before.indices, "An unchanged order must reuse its indices");
    for (const auto& d : scene.draws) {
        require(d.node == 0 && d.material == 0 && d.indexCount == 3, "Split draw fields");
        auto low = scene.vertices[scene.indices[d.firstIndex]].position, high = low;
        for (unsigned i = 1; i < 3; ++i) {
            low = glm::min(low, scene.vertices[scene.indices[d.firstIndex + i]].position);
            high = glm::max(high, scene.vertices[scene.indices[d.firstIndex + i]].position);
        }
        require(d.minimum == low && d.maximum == high, "Split draw bounds");
    }

    auto grouped = glass(source);
    const auto groups = splitDraw(grouped, 0, {.maxEdge = .6f, .trianglesPerDraw = 5});
    require(groups.addedVertices > 0 && grouped.draws.size() == (groups.triangles + 4) / 5, "Group count");
    Geometry joined{grouped.vertices, {}};
    for (const auto& d : grouped.draws) {
        const auto from = grouped.indices.begin() + d.firstIndex;
        joined.indices.insert(joined.indices.end(), from, from + d.indexCount);
    }
    require(std::abs(area(joined) - area(source)) < 1e-4, "Groups must cover the mesh once");
    closed(joined);

    const auto unchanged = [&](SplitOptions options, const char* message) {
        auto copy = before;
        rejects<std::length_error>([&] { splitDraw(copy, 0, options); }, message);
        require(copy.draws.size() == 1 && copy.vertices.size() == before.vertices.size() &&
                    copy.indices == before.indices,
                "A rejected split must not change the scene");
    };
    unchanged({.maxTriangles = 4}, "too many triangles");
    unchanged({.maxDraws = 4}, "too many draws");
    unchanged({.maxEdge = .01f}, "too fine an edge");
    auto copy = before;
    rejects<std::invalid_argument>([&] { splitDraw(copy, 7); }, "a missing draw");
    rejects<std::invalid_argument>([&] { splitDraw(copy, 0, {.trianglesPerDraw = 0}); }, "empty groups");
    copy.deform.firstDraw = 0;
    rejects<std::invalid_argument>([&] { splitDraw(copy, 0); }, "a deformed scene");
    const glm::vec3 point[] = {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}};
    Geometry flat;
    for (const auto p : point)
        flat.vertices.push_back({p, {0, 0, 1}, {}, {1, 0, 0, 1}, white});
    rejects<std::invalid_argument>([&] { (void)splitSections(flat); }, "a mesh without area");
    require(flat.indices.empty(), "Rejected sections must not change the geometry");

    auto shared = source;
    const auto sections = splitSections(shared, {.maxEdge = 1});
    MeshBuilder b;
    const auto finish = b.material({.name = "glass", .blend = true, .doubleSided = true});
    const auto shape = b.geometry(shared, sections);
    const std::vector finishes(sections.size(), finish);
    b.mesh(shape, finishes);
    b.mesh(shape, finishes, glm::translate(glm::mat4(1), glm::vec3(4, 0, 0)));
    const auto two = b.finish();
    require(two.draws.size() == 2 * sections.size() && two.vertices.size() == shared.vertices.size(),
            "Placements share one split mesh");
}

// ---- Ordering ----

ViewInput viewOf(const Perspective& camera) {
    return {.camera = camera, .width = 512, .height = 512};
}

// Independent reference. Cast rays at the drawn triangles and require hits to
// appear in the list from far to near. Returns the number of compared pairs.
unsigned ordered(const Scene& scene, const FramePacket<>& packet, const Perspective& camera) {
    unsigned compared = 0;
    constexpr int grid = 41;
    for (int y = 0; y < grid; ++y)
        for (int x = 0; x < grid; ++x) {
            const auto ray = camera.ray((float(x) + .37f) / grid, (float(y) + .41f) / grid);
            require(ray.has_value(), "Reference ray");
            const glm::dvec3 origin(ray->origin), direction(ray->direction);
            double previous = std::numeric_limits<double>::infinity();
            for (const auto id : packet.transparent) {
                const auto& d = scene.draws[id];
                std::array<glm::dvec3, 3> p;
                for (unsigned i = 0; i < 3; ++i)
                    p[i] = glm::dvec3(packet.instances[id].world *
                                      glm::vec4(scene.vertices[scene.indices[d.firstIndex + i]].position, 1));
                const auto e = p[1] - p[0], f = p[2] - p[0], s = origin - p[0];
                const auto h = glm::cross(direction, f), q = glm::cross(s, e);
                const auto det = glm::dot(e, h);
                if (std::abs(det) < 1e-9)
                    continue;
                const auto u = glm::dot(s, h) / det, v = glm::dot(direction, q) / det,
                           t = glm::dot(f, q) / det;
                if (u < 0 || v < 0 || u + v > 1 || t < 0 || t > ray->distance)
                    continue;
                compared += std::isfinite(previous);
                require(t <= previous + 1e-4, "A farther triangle is drawn over a nearer one");
                previous = t;
            }
        }
    return compared;
}

void concave() {
    for (const float edge : {0.f, .8f}) {
        auto scene = glass(channel());
        splitDraw(scene, 0, {.maxEdge = edge});
        Renderer<> renderer(scene);
        TriangleOrder order(scene);
        unsigned compared = 0;
        for (int i = 0; i < 24; ++i) {
            const auto angle = float(i) * .27f;
            const auto camera = lookAt({5 * std::cos(angle), float(i % 5) - 2, 5 * std::sin(angle)},
                                       {0, 0, 0}, i % 3 == 2 ? 6.f : 0.f);
            const auto& packet = renderer.prepare(viewOf(camera));
            require(packet.transparent.size() == scene.draws.size() && packet.opaque.empty(),
                    "Every split draw is visible and blended");
            // Without TriangleOrder, Renderer already sorts the pieces by centre.
            float last = std::numeric_limits<float>::infinity();
            for (const auto id : packet.transparent) {
                const auto& d = scene.draws[id];
                const auto depth = glm::dot((d.minimum + d.maximum) * .5f - camera.eye, camera.forward);
                require(depth <= last + 1e-4f, "Renderer sorts split draws");
                last = depth;
            }
            auto expected = packet.transparent;
            const auto stats = order.apply(renderer.output(), camera);
            require(stats.result == TriangleOrderResult::exact && stats.triangles == scene.draws.size() &&
                        stats.intersections == 0 && stats.cycles == 0 && stats.others == 0,
                    "A simple concave mesh has an exact order");
            compared += ordered(scene, packet, camera);
            const auto first = packet.transparent;
            renderer.prepare(viewOf(camera));
            order.apply(renderer.output(), camera);
            require(first == packet.transparent, "Order must be repeatable");
            auto actual = first;
            std::ranges::sort(actual);
            std::ranges::sort(expected);
            require(actual == expected, "Order must keep every draw");
        }
        require(compared > 1000, "Views must contain overlapping walls");
    }
}

Scene separate(std::span<const std::array<glm::vec3, 3>> faces, bool doubleSided = true) {
    MeshBuilder b;
    const auto finish = b.material({.name = "pane", .blend = true, .doubleSided = doubleSided});
    for (const auto& f : faces)
        b.mesh(triangles(f), finish);
    return b.finish();
}

void difficult() {
    using Faces = std::vector<std::array<glm::vec3, 3>>;
    const auto camera = lookAt({0, 0, 0}, {0, 0, -1});
    // The small pane hangs in front of the far tip of a receding one. Centres
    // give the wrong order and the overlap gives the right one.
    const Faces receding{{{{-4, -1, -2}, {4, -1, -2}, {0, 3, -10}}},
                         {{{-.1f, 2.2f, -8}, {.1f, 2.2f, -8}, {0, 2.35f, -8}}}};
    for (const bool doubleSided : {false, true}) {
        const auto scene = separate(receding, doubleSided);
        Renderer<> renderer(scene);
        renderer.prepare(viewOf(camera));
        auto& packet = renderer.output();
        require(packet.transparent == std::vector<unsigned>{1, 0}, "Centre sorting fixture");
        TriangleOrder order(scene);
        const auto stats = order.apply(packet, camera);
        require(stats.result == TriangleOrderResult::exact && stats.constraints == 1 &&
                    packet.transparent == std::vector<unsigned>{0, 1},
                "Overlap must decide the order");

        renderer.prepare(viewOf(camera));
        const auto limited = TriangleOrder(scene, {.maxTriangles = 1}).apply(packet, camera);
        require(limited.result == TriangleOrderResult::skipped && limited.triangles == 2 &&
                    packet.transparent == std::vector<unsigned>{1, 0},
                "Over the limit the renderer order stays");
    }
    // A single-sided pane facing away draws nothing and needs no order.
    auto turned = receding;
    std::swap(turned[0][1], turned[0][2]);
    {
        const auto scene = separate(turned, false);
        Renderer<> renderer(scene);
        renderer.prepare(viewOf(camera));
        TriangleOrder order(scene);
        require(order.apply(renderer.output(), camera).constraints == 0, "Culled faces need no order");
    }

    const Faces crossing{{{{-1, -1, -5}, {1, -1, -5}, {0, 1, -5}}}, {{{-1, -1, -4}, {1, -1, -4}, {0, 1, -6}}}};
    {
        const auto scene = separate(crossing);
        Renderer<> renderer(scene);
        renderer.prepare(viewOf(camera));
        TriangleOrder order(scene);
        const auto stats = order.apply(renderer.output(), camera);
        require(stats.result == TriangleOrderResult::approximate && stats.intersections == 1,
                "Intersections must be reported");
    }

    // Three bars, each behind the next at one end.
    Faces bars;
    for (int i = 0; i < 3; ++i) {
        const auto turn = glm::rotate(glm::mat4(1), float(i) * 2 * std::numbers::pi_v<float> / 3,
                                      glm::vec3(0, 0, 1));
        std::array<glm::vec3, 3> bar{{{-2, -.75f, -4.5f}, {2, -.6f, -5.5f}, {-2, -.45f, -4.5f}}};
        for (auto& p : bar)
            p = glm::vec3(turn * glm::vec4(p, 1));
        bars.push_back(bar);
    }
    const auto scene = separate(bars);
    Renderer<> renderer(scene);
    renderer.prepare(viewOf(camera));
    auto& packet = renderer.output();
    TriangleOrder order(scene);
    const auto stats = order.apply(packet, camera);
    require(stats.result == TriangleOrderResult::approximate && stats.cycles == 1 && stats.intersections == 0 &&
                stats.constraints == 3 && packet.transparent.size() == 3,
            "Cycles must be reported");
    renderer.prepare(viewOf(camera));
    const auto kept = packet.transparent;
    const auto limited = TriangleOrder(scene, {.maxPairs = 1}).apply(packet, camera);
    require(limited.result == TriangleOrderResult::skipped && packet.transparent == kept, "Pair limit");
}

void boundaries() {
    const auto camera = lookAt({0, 0, 5}, {0, 0, 0});
    // Large draws keep their place between reordered triangles.
    auto scene = glass(channel());
    splitDraw(scene, 0, {.trianglesPerDraw = 4});
    Renderer<> renderer(scene);
    renderer.prepare(viewOf(camera));
    auto& packet = renderer.output();
    const auto before = packet.transparent;
    TriangleOrder order(scene);
    const auto grouped = order.apply(packet, camera);
    require(grouped.triangles == 0 && grouped.others == before.size() && packet.transparent == before,
            "Grouped draws stay in renderer order");

    std::vector<unsigned> none;
    require(order.order(none, packet.instances, camera).result == TriangleOrderResult::exact, "Empty list");
    std::vector<unsigned> missing{UINT32_MAX};
    rejects<std::invalid_argument>([&] { order.order(missing, packet.instances, camera); }, "a bad draw ID");
    rejects<std::invalid_argument>([&] { order.apply(packet, Perspective{}); }, "an invalid order camera");
    rejects<std::invalid_argument>([&] { TriangleOrder(scene, {.maxPairs = 0}); }, "a zero pair limit");

    auto split = glass(channel());
    splitDraw(split, 0);
    Renderer<> other(split);
    other.prepare(viewOf(camera));
    const auto kept = other.output().transparent;
    other.output().instances[kept.back()].world[3].x = nan;
    TriangleOrder checked(split);
    rejects<std::invalid_argument>([&] { checked.apply(other.output(), camera); }, "a nonfinite transform");
    require(other.output().transparent == kept, "A rejected packet stays unchanged");

    // A camera inside the mesh clips triangles at the near plane.
    const auto inside = lookAt({-1, 0, 0}, {1, .2f, .1f});
    other.reset();
    const auto& frame = other.prepare(viewOf(inside));
    const auto stats = checked.apply(other.output(), inside);
    require(stats.result == TriangleOrderResult::exact, "Near plane clipping");
    require(ordered(split, frame, inside) > 100, "Inside view must overlap");
}
} // namespace

int main() try {
    debugProjection();
    debugBudget();
    debugShapes();
    subdivision();
    splitting();
    concave();
    difficult();
    boundaries();
    std::cout << "Debug lines and transparent ordering passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
