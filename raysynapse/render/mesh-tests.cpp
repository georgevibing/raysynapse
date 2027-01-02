#include "mesh.hpp"
#include "renderer.hpp"

#include <glm/ext/matrix_transform.hpp>
#include <array>
#include <chrono>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {
using namespace raysynapse::render;

void check(bool pass, const char* message) {
    if (!pass)
        throw std::runtime_error(message);
}

void reject(auto&& attempt) {
    try {
        attempt();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Expected std::invalid_argument");
}

const glm::vec3 positions[] = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
const std::uint32_t faces[] = {0, 1, 2, 0, 2, 3};
const glm::vec2 uv[] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};

void frames() {
    auto quad = triangles(positions, faces, uv);
    for (const auto& v : quad.vertices)
        check(v.normal == glm::vec3(0, 0, 1) && v.tangent == glm::vec4(1, 0, 0, 1) && v.color == glm::vec4(1),
              "UV frame");
    for (auto& v : quad.vertices)
        v.uv.x = 1 - v.uv.x;
    recomputeFrames(quad);
    check(quad.vertices[2].tangent == glm::vec4(-1, 0, 0, -1), "mirrored UV");
    quad.indices.back() = UINT32_MAX;
    reject([&] { recomputeFrames(quad); });
    check(quad.vertices[2].tangent == glm::vec4(-1, 0, 0, -1), "preserve old frame");

    const glm::vec3 tiny[] = {{0, 0, 0}, {0, 1e-14f, 0}, {1e-14f, 0, 0}};
    auto flat = triangles(tiny);
    check(flat.indices.size() == 3 && flat.indices[2] == 2 && flat.vertices[0].normal.z == -1 &&
              std::abs(glm::length(flat.vertices[1].tangent) - std::sqrt(2.f)) < 1e-6f &&
              flat.vertices[1].tangent.z == 0,
          "tiny flat triangle near south pole");
    const glm::vec3 crease[] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 2}};
    const std::uint32_t winding[] = {0, 1, 2, 0, 3, 1};
    check(glm::distance(triangles(crease, winding).vertices[0].normal, glm::normalize(glm::vec3(0, 2, 1))) <
              1e-6f,
          "area weighting");

    const std::uint32_t invalid[] = {0, 1, 4};
    const std::uint32_t degenerate[] = {0, 1, 1};
    reject([] { (void)triangles({}); });
    reject([] { (void)triangles(positions); });
    reject([&] { (void)triangles(positions, invalid); });
    reject([&] { (void)triangles(positions, degenerate); });
    reject([&] { (void)triangles(tiny, {}, uv); });
}

void build() {
    MeshBuilder b;
    check(b.finish().nodes.empty(), "empty builder");
    auto tex = b.texture({"pixel", 1, 1, 1, Format::srgb8, {200, 150, 0, 255}});
    auto solid = b.material({.name = "solid", .unlit = true}, {.albedo = tex});
    auto glass = b.material({.name = "glass", .base = {1, 1, 1, .5f}, .blend = true});
    const std::uint32_t counts[] = {3, 3};
    auto panel = b.geometry(triangles(positions, faces, uv), counts);
    auto root = b.group(glm::translate(glm::mat4(1), {0, .5f, 0}));
    std::array finishes{solid, glass};
    reject([&] { b.mesh(panel, std::span(finishes).first(1)); });
    auto child = b.mesh(panel, finishes, glm::translate(glm::mat4(1), {0, -.5f, 0}), root, "panel");
    auto copy = b.mesh(panel, solid);
    const glm::vec3 triangle[] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    b.mesh(triangles(triangle), glass);
    Scene s = b.finish();
    check(s.nodes.size() == 4 && s.draws.size() == 4 && s.vertices.size() == 7 && s.indices.size() == 9 &&
              s.indices[6] == 4 && s.draws[3].firstIndex == 6,
          "share, then rebase");
    check(s.nodes[child.index()].world == glm::mat4(1) && s.nodes[child.index()].name == "panel" &&
              s.draws[2].node == copy.index(),
          "hierarchy");
    check(s.draws[0].material == solid.index() && s.draws[1].material == glass.index() &&
              s.materials[solid.index()].albedo == 0 && s.draws[1].firstIndex == 3 &&
              s.draws[2].indexCount == 6 && s.draws[2].firstIndex == 0,
          "material groups");

    Renderer<> renderer(s);
    ViewInput view{.camera = {{0, 0, 3}, {0, 0, -1}, 1.f, 1.f, .1f, 100.f}, .width = 128, .height = 128};
    const auto& frame = renderer.prepare(view);
    check(frame.opaque.size() == 2 && frame.transparent.size() == 2, "draw queues");
    check(frame.instances[0].detail.w == 1 && frame.instances[1].detail.w == 0, "unlit and lit draws");
    s.nodes[root.index()].visible = false;
    renderer.prepare(view);
    check(frame.opaque.size() == 1 && frame.transparent.size() == 1, "parent visibility");
    s.nodes[root.index()].visible = true;
    s.nodes[root.index()].local = glm::translate(glm::mat4(1), {20, 0, 0});
    s.updateWorld();
    renderer.prepare(view);
    check(frame.opaque.size() == 1 && frame.transparent.size() == 1, "parent culling");

    auto next = b.material({});
    auto again = b.geometry(triangles(positions, faces));
    reject([&] { b.mesh(panel, next); });
    reject([&] { b.mesh(again, solid); });
    reject([&] { b.mesh(again, next, glm::mat4(1), root); });
    reject([&] { (void)b.material({}, {.albedo = tex}); });
    check(b.finish().draws.empty(), "stale handles");
}

void malformed() {
    MeshBuilder b, other;
    auto foreign = other.material({});
    auto material = b.material({});
    auto data = triangles(positions, faces);
    const std::uint32_t partial[] = {3};
    const std::uint32_t split[] = {2, 4};
    const std::uint32_t excess[] = {3, 6};
    for (auto counts : {std::span<const std::uint32_t>(partial), std::span<const std::uint32_t>(split),
                        std::span<const std::uint32_t>(excess)})
        reject([&] { (void)b.geometry(data, counts); });
    reject([&] { b.mesh(data, foreign); });
    reject([&] { b.mesh(data, material, glm::mat4(0)); });
    auto transform = glm::mat4(1);
    transform[0].w = .5f;
    reject([&] { b.mesh(data, material, transform); });
    data.indices[0] = 4;
    reject([&] { b.mesh(data, material); });
    data.indices[0] = 0;
    data.vertices[1].normal = {0, 0, 0};
    reject([&] { b.mesh(data, material); });
    data.vertices[1].normal = {0, 0, 1};
    data.vertices[1].position.x = std::numeric_limits<float>::quiet_NaN();
    reject([&] { b.mesh(data, material); });
    reject([&] { (void)b.material({.name = "bad", .metallic = 2}); });
    reject([&] { (void)b.material({.name = "bad", .normal = 0}); });
    reject([&] { b.reserve(65537, 1); });
    reject([&] { (void)b.texture({"bad", 16384, 16384, 32, Format::rgba8, {}}); });
    reject([&] { (void)b.texture({"bad", 1, 1, 1, Format::bc7, {}}); });
    reject([&] { (void)b.texture({"bad", 1, 1, 1, Format::rgba8, {0, 0}}); });
    auto normal = b.texture({"flat", 1, 1, 1, Format::rgba8, {128, 128, 255, 255}});
    reject([&] { (void)b.material({}, {.albedo = normal}); });
    auto valid = b.material({}, {.normal = normal, .orm = normal});
    check(valid.index() == 1, "invalid material retained");
    auto scene = b.finish();
    check(scene.vertices.empty() && scene.indices.empty() && scene.nodes.empty() &&
              scene.textures.size() == 1,
          "atomic assembly");
}

// A texture of more than 512 MiB. Only its size, format and mip levels say how many bytes it needs.
void largeTexture() {
    Texture image{"large", 16384, 8208, 1, Format::rgba8, {}};
    image.bytes.resize(std::size_t(16384) * 8208 * 4);
    MeshBuilder b;
    check(b.texture(std::move(image)).index() == 0, "large texture");
}

void picks() {
    MeshBuilder b;
    auto quad = b.geometry(triangles(positions, faces, uv));
    auto mat = b.material({});
    auto both = b.material({.name = "both", .doubleSided = true});
    b.mesh(quad, mat);
    auto parent = b.group(glm::translate(glm::mat4(1), {0, 0, 1}));
    b.mesh(quad, both, glm::scale(glm::mat4(1), {2, .5f, 1}), parent);
    auto scene = b.finish();
    Perspective camera{{0, 0, 3}, {0, 0, -1}, 1.f, 1.f, .25f, 10.f};
    auto ray = *camera.ray(.5f, .5f);
    check(!raycast(Scene{}, ray), "empty pick");
    auto hit = raycast(scene, ray);
    check(hit && hit->draw == 1 && hit->triangle == 0 &&
              glm::distance(hit->position, glm::vec3(0, 0, 1)) < 1e-6f && hit->distance == 1.75f &&
              hit->uv == glm::vec2(.5f) && hit->normal.z == 1 && hit->barycentric == glm::vec3(.5f, 0, .5f),
          "front pick on shared edge");
    check(!raycast(scene, {ray.origin, ray.direction, 1}), "near miss");
    check(!raycast(scene, {{4, 0, 1}, {0, 0, -1}, 3}), "parallel outside slab");
    auto back = raycast(scene, {{0, 0, -1}, {0, 0, 1}, 2});
    check(back && back->draw == 1 && back->normal.z == -1, "backface and distance limit");
    auto corner = raycast(scene, {{2, .5f, 3}, {0, 0, -1}, 3});
    check(corner && corner->uv == glm::vec2(1), "pick exact corner");
    scene.nodes[parent.index()].visible = false;
    auto behind = raycast(scene, ray);
    check(behind && behind->draw == 0, "hidden parent");
    scene.nodes[0].local = glm::rotate(glm::mat4(1), glm::radians(90.f), {0, 1, 0});
    scene.updateWorld();
    auto side = raycast(scene, {{3, 0, 0}, {-1, 0, 0}, 4});
    check(side && side->normal.x > .999f && std::abs(side->distance - 3) < 1e-6f, "side pick");
    reject([&] { (void)raycast(scene, {{0, 0, 3}, {0, 0, 0}, 3}); });
    scene.nodes[0].parent = 5;
    reject([&] { (void)raycast(scene, ray); });
}
// Every triangle of the first draw without a shortcut, as the ray test worked before it skipped triangles beside the ray.
std::optional<MeshHit> everyTriangle(const Scene& scene, const Ray& ray) {
    using V = glm::dvec3;
    const auto f = mesh_detail::rayFrame(ray);
    const auto& d = scene.draws[0];
    const auto& world = scene.nodes[d.node].world;
    const glm::dmat3 axes(world), basis(f.project(axes[0]), f.project(axes[1]), f.project(axes[2]));
    const auto offset = f.project(V(world[3]) - f.origin);
    const auto edge = [](V u, V v) { return u.x * v.y - u.y * v.x; };
    std::optional<MeshHit> hit;
    double limit = ray.distance;
    for (std::uint32_t j = 0; j < d.indexCount; j += 3) {
        const auto corner = [&](std::uint32_t i) { return basis * V(scene.vertices[scene.indices[d.firstIndex + j + i]].position) + offset; };
        const auto u = corner(0), v = corner(1), w = corner(2);
        const V weights(edge(v, w), edge(w, u), edge(u, v));
        const double area = weights.x + weights.y + weights.z;
        if ((glm::any(glm::lessThan(weights, V(0))) && glm::any(glm::greaterThan(weights, V(0)))) || area == 0)
            continue;
        const auto distance = glm::dot(weights / area, V(u.z, v.z, w.z));
        if (!(distance >= 0 && distance <= limit) || (hit && distance == limit))
            continue;
        hit = MeshHit{0, j / 3, static_cast<float>(distance), glm::vec3(f.origin + distance * f.direction)};
        limit = distance;
    }
    return hit;
}

void picksAmongMany() {
    std::uint32_t seed = 7;
    const auto next = [&] { return float((seed = seed * 1664525u + 1013904223u) >> 8) / float(1u << 24) * 2 - 1; };
    const auto point = [&] { const float x = next(), y = next(); return glm::vec3(x, y, next()); };
    std::vector<glm::vec3> corners;
    std::vector<std::uint32_t> indices;
    for (std::uint32_t i = 0; i < 3000; ++i) {
        // Small and large triangles, and some with corners in whole numbers.
        const auto at = 4.f * point();
        std::array<glm::vec3, 3> made;
        for (auto& corner : made) {
            corner = at + (i % 50 && i % 7 ? .3f : 4.f) * point();
            if (i % 7 == 0)
                corner = glm::round(corner);
        }
        if (glm::length(glm::cross(made[1] - made[0], made[2] - made[0])) < 1e-4f)
            continue;
        for (const auto& corner : made)
            corners.push_back(corner), indices.push_back(std::uint32_t(indices.size()));
    }
    MeshBuilder builder;
    const std::vector<glm::vec2> flat(corners.size());
    builder.mesh(builder.geometry(triangles(corners, indices, flat)), builder.material({.name = "both", .doubleSided = true}));
    auto scene = builder.finish();
    unsigned hits = 0, misses = 0;
    for (const auto& world : {glm::mat4(1), glm::scale(glm::rotate(glm::translate(glm::mat4(1), {1, -2, 3}), .7f, glm::normalize(glm::vec3(1, 2, 3))), glm::vec3(1, 2, .5f))}) {
        scene.nodes[0].local = scene.nodes[0].world = world;
        for (int i = 0; i < 600; ++i) {
            // Rays along an axis through whole numbers run through corners and edges.
            const bool straight = i % 3 == 0;
            const auto from = glm::vec3(world * glm::vec4(straight ? glm::round(4.f * point()) : 5.f * point(), 1));
            const auto way = straight ? glm::vec3(i % 9 == 0, i % 9 == 3, i % 9 == 6) : glm::normalize(point());
            const Ray ray{from, way, 1.f + 4 * std::abs(next())};
            const auto found = raycast(scene, ray), expected = everyTriangle(scene, ray);
            check(found.has_value() == expected.has_value(), "A ray among many triangles found or lost a hit");
            if (found)
                check(found->triangle == expected->triangle && found->distance == expected->distance && found->position == expected->position,
                      "A ray among many triangles hit another one");
            ++(found ? hits : misses);
        }
    }
    check(hits > 200 && misses > 50, "The rays among many triangles must hit and miss");
}

// A ray in the plane of a turned flat wall, up through the gap in it. Rounding alone would decide whether the two meet.
void missesBesideFlatWalls() {
    const std::vector<glm::vec3> wall{{2.1f, -1, 0}, {3.3f, -1, 0}, {3.7f, 1, 0}, {2.3f, 1, 0}, {-3.1f, -1, 0}, {-2.9f, -1, 0}, {-2.7f, 1, 0}, {-3.3f, 1, 0}};
    const std::vector<std::uint32_t> sides{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    MeshBuilder builder;
    builder.mesh(builder.geometry(triangles(wall, sides, std::vector<glm::vec2>(8))), builder.material({.name = "both", .doubleSided = true}));
    auto scene = builder.finish();
    for (int i = 1; i < 300; ++i) {
        const auto world = glm::rotate(glm::mat4(1), .01f * float(i), glm::normalize(glm::vec3(1, 2, 3)));
        scene.nodes[0].local = scene.nodes[0].world = world;
        check(!raycast(scene, {{}, glm::vec3(world[1]), 20}), "A ray hit a wall beside it");
    }
}

void repeat(bool shared, bool report) {
    constexpr unsigned count = 4096;
    auto data = triangles(positions, faces, uv);
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    MeshBuilder b;
    auto mat = b.material({});
    auto quad = b.geometry(data);
    b.reserve(count, count);
    for (unsigned i = 0; i < count; ++i) {
        auto local = glm::translate(glm::mat4(1), {float(i % 64), float(i / 64), 0});
        if (shared || !i)
            b.mesh(quad, mat, local);
        else
            b.mesh(data, mat, local);
    }
    auto scene = b.finish();
    const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    const auto copies = shared ? 1u : count;
    check(scene.vertices.size() == 4 * copies && scene.indices.size() == 6 * copies &&
              scene.draws.size() == count && scene.nodes.size() == count &&
              scene.draws.back().firstIndex == 6 * (copies - 1),
          "large scene");
    if (report)
        std::cout << count << " CPU placements " << (shared ? "shared" : "copied") << ": " << elapsed
                  << " ms, "
                  << scene.vertices.size() * sizeof(Vertex) + scene.indices.size() * sizeof(std::uint32_t)
                  << " geometry bytes\n";
}
} // namespace

int main() {
    frames();
    build();
    malformed();
    largeTexture();
    picks();
    picksAmongMany();
    missesBesideFlatWalls();
    repeat(true, false);
    repeat(false, false);
    for (unsigned i = 0; i < 4; ++i) {
        repeat(i % 2 == 0, true);
        repeat(i % 2 != 0, true);
    }
}
