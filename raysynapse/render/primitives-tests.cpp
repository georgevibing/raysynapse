#include "primitives.hpp"
#include "mesh.hpp"
#include "thin.hpp"
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>

namespace {
using namespace raysynapse::render;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void rejects(auto action) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Primitive accepted invalid input");
}

void check(const Geometry& mesh, std::size_t triangles, bool closed = true) {
    require(mesh.indices.size() == triangles * 3, "Triangle count");
    std::vector<bool> used(mesh.vertices.size());
    using Position = std::array<float, 3>;
    std::map<std::pair<Position, Position>, unsigned> edges;
    const auto vertex = [&](std::size_t i) -> const Vertex& {
        auto id = mesh.indices[i];
        require(id < mesh.vertices.size(), "Invalid index");
        used[id] = true;
        return mesh.vertices[id];
    };
    for (const auto& v : mesh.vertices) {
        glm::vec3 t(v.tangent);
        require(std::isfinite(glm::length(v.position)) && v.color == glm::vec4(1), "Position or colour");
        require(glm::all(glm::greaterThanEqual(v.uv, glm::vec2(0))) &&
                    glm::all(glm::lessThanEqual(v.uv, glm::vec2(1))),
                "UV range");
        require(std::abs(glm::length(v.normal) - 1) < 1e-5f && std::abs(glm::length(t) - 1) < 1e-5f &&
                    std::abs(glm::dot(v.normal, t)) < 1e-5f && std::abs(v.tangent.w) == 1,
                "Tangent frame");
    }
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
        auto &a = vertex(i), &b = vertex(i + 1), &c = vertex(i + 2);
        auto n = glm::cross(b.position - a.position, c.position - a.position);
        require(glm::dot(n, a.normal + b.normal + c.normal) > 0, "Degenerate or inverted face");
        auto s = b.uv - a.uv, t = c.uv - a.uv;
        require((s.x * t.y - s.y * t.x) * a.tangent.w > 0, "Incorrect UV orientation");
        if (closed)
            for (unsigned j = 0; j < 3; ++j) {
                auto p = vertex(i + j).position, q = vertex(i + (j + 1) % 3).position;
                ++edges[{{p.x, p.y, p.z}, {q.x, q.y, q.z}}];
            }
    }
    for (bool referenced : used)
        require(referenced, "Unused vertex");
    for (auto& [edge, count] : edges)
        require(count == 1 && edges.contains({edge.second, edge.first}), "Open seam or overlapping edge");
}

void controls() {
    check(plane(1, 2, 3, 4), 24, false);
    auto cube = box();
    require(cube.vertices.size() == 24, "Box corner sharing");
    check(cube, 12);
    check(box(2, 3, 1, 3, 5, 4), 4 * (15 + 20 + 12));
    auto ball = sphere(2, 12, 8);
    check(ball, 12 * 14);
    for (const auto& v : ball.vertices)
        require(glm::length(v.position - 2.f * v.normal) < 1e-5f, "Wrong sphere radius");
    require(ball.vertices.size() == 7 * 13 + 2 * 12, "Wrong seam or poles");
    check(sphere(1, 3, 2), 6);
    check(sphere(1, 7, 3, .1f, 2, .2f, 1), 7 * 6, false);
    check(sphere(1, 7, 3, 0, 3, 0, 1), 7 * 5, false);
    check(cylinder(1, 1, 2, 11), 44);
    check(cylinder(2, 0, 1, 7, 3), 42);
    check(cylinder(1, 3, 4, 10, 3, true, .5f, 2), 60, false);
    check(cone(2, 1, 9), 18);
    check(capsule(.5f, 1, 9, 3), 9 * 12);
    check(capsule(1, 0, 4, 1), 8);
    check(torus(1, .2f, 13, 7), 2 * 13 * 7);
    check(torus(1, .2f, 13, 7, 2), 2 * 13 * 7, false);
    check(circle(2, 9), 9, false);
    check(circle(2, 5, .3f, 1), 5, false);
    check(ring(.1f, 2, 13, 3), 13 * 6, false);
    check(ring(0, 2, 13, 2, .2f, 4), 13 * 3, false);
    for (unsigned level : {0u, 1u, 4u}) {
        auto perFace = (level + 1) * (level + 1);
        check(tetrahedron(1, level), 4 * perFace);
        check(octahedron(1, level), 8 * perFace);
        check(icosahedron(1, level), 20 * perFace);
        check(dodecahedron(1, level), 36 * perFace);
    }
    const glm::vec3 xyz[] = {{2, 0, 0}, {0, 1, 0}, {0, 0, 3}};
    const std::uint32_t face[] = {0, 1, 2}, bad[] = {0, 1, 3}, reversed[] = {2, 1, 0}, flat[] = {1, 1, 2};
    check(polyhedron(xyz, face, 2, 3), 16, false);
    rejects([&] { polyhedron(xyz, bad); });
    rejects([&] { polyhedron(xyz, reversed); });
    rejects([&] { polyhedron(xyz, flat); });
    rejects([&] { polyhedron(xyz, {}); });
    rejects([] { plane(1, 1, 0); });
    rejects([] { box(-1); });
    rejects([] { sphere(std::numeric_limits<float>::quiet_NaN()); });
    rejects([] { sphere(1, 3, 1); });
    rejects([] { sphere(1, 3, 2, 0, 6, 2, 2); });
    rejects([] { sphere(1, UINT32_MAX, UINT32_MAX); });
    rejects([] { capsule(1, -1); });
    rejects([] { capsule(1, 1, 3, UINT32_MAX); });
    rejects([] { capsule(1e-6f, 1e6f); });
    rejects([] { cylinder(0, 0); });
    rejects([] { cylinder(-1, 1); });
    rejects([] { cylinder(1, 1, 1, 2); });
    rejects([] { torus(1, 2); });
    rejects([] { torus(1, .1f, 4096, 4096); });
    rejects([] { circle(1, 4, 0, 0); });
    rejects([] { ring(2, 1); });
    rejects([] { ring(1e-6f, 1e6f); });
    rejects([] { ring(1, 2, 3, 0); });
    rejects([] { icosahedron(1, UINT32_MAX); });
}

void sections() {
    MeshBuilder builder;
    auto shell = builder.material({.name = "shell", .base = {.04f, .28f, .35f, 1}, .roughness = .3f});
    auto ends = builder.material({.name = "ends", .roughness = .25f, .metallic = 1});
    const std::uint32_t counts[] = {192, 96, 96};
    auto shape = builder.geometry(cylinder(.5f, .5f, .75f, 32), counts);
    std::array finishes{shell, ends, ends};
    builder.mesh(shape, finishes);
    auto scene = builder.finish();
    require(scene.draws.size() == 3 && scene.draws[0].material == shell.index() &&
                scene.draws[1].material == ends.index() && scene.draws[2].material == ends.index(),
            "Cylinder materials");
    require(scene.draws[1].minimum.y == .375f && scene.draws[1].maximum.y == .375f &&
                scene.draws[2].minimum.y == -.375f && scene.draws[2].maximum.y == -.375f,
            "Cylinder cap ranges");
}

void widths() {
    MeshBuilder builder;
    const auto solid = builder.material({});
    const auto lamp = builder.material({.emissive = glm::vec3(3)});
    const auto glass = builder.material({.blend = true});
    builder.mesh(box(.1f, 3.f, .1f), solid);
    builder.mesh(plane(.03f, .05f), lamp);
    builder.mesh(plane(1, 1), solid);
    builder.mesh(plane(1, .05f), glass);
    builder.mesh(cylinder(.015f, .015f, .26f, 12, 1, true), solid);
    builder.mesh(plane(1, .05f), solid);
    auto scene = builder.finish();
    scene.deform.firstDraw = 5;
    validateThinFeatures(scene);
    require(scene.thin.empty() && !hasThinFeatures(scene, scene.draws[0]), "No implicit thin stream");
    const auto count = deriveThinFeatures(scene);
    validateThinFeatures(scene);
    require(count > 0 && deriveThinFeatures(scene) == count, "Do not replace supplied widths");
    for (unsigned i = 0; i < scene.draws.size(); ++i)
        require(hasThinFeatures(scene, scene.draws[i]) == (i == 0 || i == 1 || i == 4),
                "Only rigid rods and emitter cards");
    const auto feature = [&](unsigned i) -> ThinFeature& {
        return scene.thin[scene.indices[scene.draws[i].firstIndex]];
    };
    require(std::abs(feature(4).across.w - .03f) < 1e-6f && feature(4).secondary == glm::vec4(0),
            "The radial width is the full diameter");
    auto& p = feature(1);
    require(std::abs(p.across.w - .03f) < 1e-6f && std::abs(p.secondary.w - .05f) < 1e-6f,
            "Two perpendicular widths on a rectangle");
    const auto good = p;
    for (auto bad : {glm::vec4(0), glm::vec4(1), glm::vec4(1, 0, 0, -1), glm::vec4(1, 0, 0, 0),
                     glm::vec4(1, 0, 0, std::numeric_limits<float>::infinity()), good.secondary}) {
        p.across = bad;
        rejects([&] { validateThinFeatures(scene); });
    }
    p = good;
    p.secondary = {};
    rejects([&] { validateThinFeatures(scene); });
    p = {};
    rejects([&] { validateThinFeatures(scene); });
    p = good;
    scene.thin.pop_back();
    rejects([&] { validateThinFeatures(scene); });
}

void cost() {
    using Clock = std::chrono::steady_clock;
    std::array<double, 21> times{};
    std::size_t bytes = 0;
    for (auto& sample : times) {
        auto start = Clock::now();
        auto mesh = sphere(1, 256, 128);
        sample = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        require(mesh.vertices.size() == 33151 && mesh.indices.size() == 195072, "Dense sphere layout");
        bytes = mesh.vertices.size() * sizeof(Vertex) + mesh.indices.size() * sizeof(std::uint32_t);
    }
    auto cold = times.front();
    std::sort(times.begin() + 1, times.end());
    std::cout << "256 x 128 sphere, CPU generation, " << bytes << " bytes. First " << cold
              << " ms, 20 repeats, median " << (times[10] + times[11]) / 2 << " ms, p95 " << times[19]
              << " ms, max " << times.back() << " ms\n";
}
} // namespace

int main() try {
    widths();
    controls();
    sections();
    cost();
    std::cout << "Primitive topology, seams and surface frames passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
