#include "mesh.hpp"
#include "paths.hpp"
#include "renderer.hpp"
#include "trail.hpp"

#include <iostream>
#include <limits>
#include <source_location>

namespace {
namespace r = raysynapse::render;

void expect(bool pass, std::source_location where = std::source_location::current()) {
    if (!pass)
        throw std::runtime_error(std::string("path test failed at line ") + std::to_string(where.line()));
}
void rejects(auto f, std::source_location where = std::source_location::current()) {
    try {
        (void)f();
    } catch (const std::invalid_argument&) {
        return;
    }
    expect(false, where);
}

void inspect(const r::Geometry& g, std::size_t triangles) {
    expect(g.indices.size() == triangles * 3);
    for (const auto& v : g.vertices) {
        const glm::vec3 t(v.tangent);
        expect(!glm::any(glm::isnan(v.position)) && !glm::any(glm::isinf(v.position)));
        expect(glm::all(glm::greaterThanEqual(v.uv, glm::vec2(0))) &&
               glm::all(glm::lessThanEqual(v.uv, glm::vec2(1))));
        expect(v.color == glm::vec4(1));
        expect(std::abs(glm::dot(v.normal, t)) < 1e-4f && std::abs(v.tangent.w) == 1);
        expect(std::abs(glm::length(v.normal) - 1) < 1e-4f && std::abs(glm::length(t) - 1) < 1e-4f);
    }
    for (std::size_t i = 0; i < g.indices.size(); i += 3) {
        const auto& a = g.vertices.at(g.indices[i]);
        const auto& b = g.vertices.at(g.indices[i + 1]);
        const auto& c = g.vertices.at(g.indices[i + 2]);
        auto n = glm::cross(b.position - a.position, c.position - a.position);
        expect(glm::dot(n, a.normal + b.normal + c.normal) > 0);
        const auto u = b.uv - a.uv, v = c.uv - a.uv;
        expect((u.x * v.y - u.y * v.x) * a.tangent.w > 0);
    }
}

void profiles() {
    const glm::vec2 profile[] = {{0, 0}, {.4f, 0}, {.55f, .5f}, {.4f, 1}, {0, 1}};
    auto vessel = r::lathe(profile, 32);
    inspect(vessel, 32 * 6);
    for (std::size_t j = 0; j < 3; ++j) {
        const auto& first = vessel.vertices[32 + j * 33];
        const auto& last = vessel.vertices[32 + j * 33 + 32];
        expect(first.normal == last.normal && first.position == last.position);
        expect(first.uv.x == 0 && last.uv.x == 1);
    }
    auto half = r::lathe(profile, 8, 0, std::numbers::pi_v<float>);
    inspect(half, 8 * 6);
    expect(half.vertices[8].position.x > 0 && half.vertices[16].position.x < 0);
    std::uint32_t samples = 0;
    auto surface = [&](float u, float v) {
        ++samples;
        return glm::vec3{u, v, u * v};
    };
    rejects([&] { return r::parametric(surface, 0, 1); });
    rejects([&] { return r::parametric(surface, UINT32_MAX, UINT32_MAX); });
    rejects([&] { return r::parametric(surface, 1024, 1024); });
    expect(samples == 0);
    auto patch = r::parametric(surface, 5, 3);
    inspect(patch, 30);
    expect(samples == 24);
    for (const auto& v : patch.vertices)
        expect(glm::distance(v.normal, glm::normalize(glm::vec3(-v.uv.y, -v.uv.x, 1))) < 1e-5f);
}

void strokes() {
    const glm::vec3 path[] = {{0, 0, 0}, {0, 1, 0}, {0, 3, 0}, {1, 4, 0}};
    auto pipe = r::tube(path, .125f);
    inspect(pipe, 3 * 8 * 2);
    expect(std::abs(pipe.vertices[9].uv.y - 1.f / (3 + std::sqrt(2.f))) < 1e-6f);
    expect(pipe.vertices[0].normal == pipe.vertices[9].normal);
    inspect(r::line(path, .01f), 3 * 6 * 2);
    inspect(r::lineSegments(path, .01f), 2 * 8);
    inspect(r::points(path, .05f), 4 * 8);
    auto knot = r::torusKnot();
    inspect(knot, 128 * 12 * 2);
    expect(knot.vertices.size() == 129 * 13);
    for (std::size_t k = 0; k < 13; ++k) {
        const auto& a = knot.vertices[k];
        const auto& b = knot.vertices[k + 128 * 13];
        expect(a.position == b.position && a.normal == b.normal && a.tangent == b.tangent);
        expect(a.uv.y == 0 && b.uv.y == 1);
        expect(glm::dot(a.normal, knot.vertices[k + 127 * 13].normal) > .9f);
    }
    inspect(r::torusKnot(.7f, .06f, 192, 9, 3, 5), 192 * 9 * 2);
}

void polygons() {
    glm::vec2 corners[] = {{0, 0}, {3, 0}, {3, 1}, {1, 1}, {1, 2}, {0, 2}};
    for (int pass = 0; pass < 2; ++pass) {
        inspect(r::shape(corners), 4);
        const auto block = r::extrude(corners, .25f);
        inspect(block, 20);
        double volume = 0;
        for (std::size_t i = 0; i < block.indices.size(); i += 3) {
            auto at = [&](std::size_t k) {
                return glm::dvec3(block.vertices.at(block.indices.at(k)).position);
            };
            volume += glm::dot(at(i), glm::cross(at(i + 1), at(i + 2))) / 6;
        }
        expect(std::abs(volume - 1) < 1e-6);
        inspect(r::edges(block, .01f), 18 * 8);
        inspect(r::wireframe(block, .01f), 30 * 8);
        inspect(r::edges(block, .01f, 2), 0);
        std::reverse(std::begin(corners), std::end(corners));
    }
    const glm::vec2 triangle[] = {{0, 0}, {1, 0}, {0, 1}};
    inspect(r::edges(r::shape(triangle), .02f, 2), 3 * 8);
}

void holes() {
    const glm::vec2 outer[] = {{0, 0}, {6, 0}, {6, 4}, {0, 4}};
    const glm::vec2 left[] = {{1, 1}, {1, 3}, {2, 3}, {2, 1}};
    const glm::vec2 right[] = {{4, 1}, {5, 1}, {5, 3}, {4, 3}};
    const r::Contour cutouts[] = {left, right};
    auto panel = r::shape(outer, cutouts);
    inspect(panel, 14);
    double area = 0;
    for (std::size_t k = 0; k < panel.indices.size(); k += 3) {
        const auto a = panel.vertices.at(panel.indices[k]).position;
        const auto b = panel.vertices.at(panel.indices[k + 1]).position;
        const auto c = panel.vertices.at(panel.indices[k + 2]).position;
        area += glm::cross(b - a, c - a).z * .5;
        for (glm::vec3 p : {glm::vec3(1.5f, 2, 0), glm::vec3(4.5f, 2, 0)})
            expect(glm::cross(b - a, p - a).z < 0 || glm::cross(c - b, p - b).z < 0 ||
                   glm::cross(a - c, p - c).z < 0);
    }
    expect(area == 20);
    const auto solid = r::extrude(outer, .5f, cutouts);
    inspect(solid, 52);
    inspect(r::edges(solid, .02f), 36 * 8);
    // All boundaries, including the inner walls, have two adjacent faces.
    inspect(r::edges(solid, .02f, 2), 0);
    const glm::vec2 inset[] = {{1.25f, 1.25f}, {1.75f, 1.25f}, {1.5f, 2}};
    const glm::vec2 touching[] = {{0, 1}, {.2f, 1}, {.2f, 2}};
    const r::Contour nested[] = {left, inset}, shared[] = {touching};
    rejects([&] { return r::shape(outer, nested); });
    rejects([&] { return r::shape(outer, shared); });
    rejects([&] { return r::shape(inset, cutouts); });
}

r::Scene windowScene() {
    const glm::vec2 outside[] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    const glm::vec2 opening[] = {{-.7f, -.7f}, {.7f, -.7f}, {.7f, .4f}, {0, .8f}, {-.7f, .4f}};
    const r::Contour holes[] = {opening};
    auto frame = r::extrude(outside, .12f, holes);
    auto trim = r::edges(frame, .025f);

    r::MeshBuilder build;
    auto blue = build.material({.name = "Enamel", .base = {.04f, .15f, .5f, 1}, .roughness = .28f});
    auto gold =
        build.material({.name = "Brass", .base = {.85f, .55f, .2f, 1}, .roughness = .35f, .metallic = 1});
    build.mesh(std::move(frame), blue);
    build.mesh(std::move(trim), gold);
    return build.finish();
}

void integration() {
    const auto scene = windowScene();
    r::Renderer<> renderer(scene);
    r::ViewInput view{
        .camera = {{0, 0, 3}, {0, 0, -1}, glm::radians(60.f), 16.f / 9, .1f, 100.f},
        .width = 1280,
        .height = 720,
    };
    expect(renderer.prepare(view).opaque.size() == 2);
    expect(scene.draws[0].indexCount == 36 * 3 && scene.draws[1].indexCount == 27 * 8 * 3);
    const auto cube = r::box();
    inspect(r::edges(cube, .01f), 12 * 8);
    inspect(r::wireframe(cube, .01f), 18 * 8);
    r::Geometry flat;
    for (auto i : cube.indices)
        flat.vertices.push_back(cube.vertices.at(i));
    inspect(r::edges(flat, .01f), 12 * 8);
    inspect(r::wireframe(flat, .01f), 18 * 8);
}

void sweeps() {
    const glm::vec2 profile[] = {{-.12f, -.1f}, {.12f, -.1f}, {.12f, .1f}, {-.12f, .1f}};
    const glm::vec2 bore[] = {{-.06f, -.05f}, {.06f, -.05f}, {.06f, .05f}, {-.06f, .05f}};
    const r::Contour cut[] = {bore};
    const glm::vec3 route[] = {{0, 0, 0}, {0, 0, 1}, {.2f, 0, 2}, {.8f, .3f, 3}};
    const glm::vec3 loop[] = {{1, 0, 0}, {0, 1, .1f}, {-1, 0, .2f}, {0, -1, .3f}};
    const auto pipe = r::sweep(profile, route, cut);
    inspect(pipe, 64);
    inspect(r::edges(pipe, .003f, 3), 0);
    const auto closed = r::sweep(profile, loop, {}, true);
    inspect(closed, 32);
    inspect(r::edges(closed, .003f, 3), 0);
    inspect(r::line(loop, .01f, true), 48);
    expect(closed.vertices[0].position == closed.vertices[8].position);
    expect(closed.vertices[0].normal == closed.vertices[8].normal);
    rejects([&] { return r::sweep(profile, {}); });
    rejects([&] { return r::sweep(profile, std::span(route).first(2), {}, true); });
}

void invalid() {
    expect(r::lineSegments({}, 1).vertices.empty() && r::points({}, 1).vertices.empty());
    expect(r::edges({}, .1f).indices.empty());
    constexpr auto nan = std::numeric_limits<float>::quiet_NaN();
    const glm::vec2 bow[] = {{1, 1}, {-1, -1}, {1, -1}, {-1, 1}};
    const glm::vec2 flat[] = {{0, 0}, {1, 0}, {2, 0}};
    const glm::vec3 turn[] = {{0, 0, 0}, {1, 0, 0}, {0, 0, 0}};
    const glm::vec3 bad[] = {{0, 0, 0}, {nan, 0, 0}};
    rejects([&] { return r::shape(bow); });
    rejects([&] { return r::shape(flat); });
    rejects([&] { return r::extrude(flat, 0); });
    rejects([&] { return r::lathe(bow); });
    rejects([&] { return r::lathe(flat, UINT32_MAX); });
    rejects([&] { return r::lathe(flat, 8, 0, nan); });
    rejects([&] { return r::tube(turn, .01f); });
    rejects([&] { return r::tube(turn, .01f, UINT32_MAX); });
    rejects([&] { return r::line(bad, 1); });
    rejects([&] { return r::lineSegments(turn, 1); });
    rejects([&] { return r::points(bad, .1f); });
    rejects([&] { return r::torusKnot(1, .1f, 20, 5, 2, 4); });
    rejects([&] { return r::torusKnot(1, .1f, UINT32_MAX); });
    rejects([&] { return r::parametric([](float, float) { return glm::vec3(0); }, 1, 1); });
    rejects([&] { return r::edges({}, 1, nan); });
    auto corrupt = r::points(turn, 1);
    corrupt.indices[2] = UINT32_MAX;
    rejects([&] { return r::wireframe(corrupt, 1); });
    corrupt.indices.pop_back();
    rejects([&] { return r::edges(corrupt, 1); });
}
} // namespace

int main() try {
    profiles();
    strokes();
    polygons();
    holes();
    integration();
    sweeps();
    invalid();
    std::cout << "Surface, sweep, polygon and edge checks passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
