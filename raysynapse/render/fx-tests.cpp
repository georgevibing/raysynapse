#include "fx.hpp"
#include "decal-binding.hpp"
#include "renderer.hpp"

#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::render;
using namespace raysynapse::render::fx;

void check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

template <typename F> void reject(F attempt, const char* message) {
    try {
        attempt();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(message);
}

float totalArea(const Geometry& g) {
    float area = 0.f;
    for (std::size_t i = 0; i < g.indices.size(); i += 3) {
        const glm::vec3 p0 = g.vertices[g.indices[i + 0]].position;
        const glm::vec3 p1 = g.vertices[g.indices[i + 1]].position;
        const glm::vec3 p2 = g.vertices[g.indices[i + 2]].position;
        area += 0.5f * glm::length(glm::cross(p1 - p0, p2 - p0));
    }
    return area;
}

void verifyGeometryAttributes(const Geometry& g, const char* context) {
    check(g.indices.size() % 3 == 0, context);
    if (g.empty())
        return;
    glm::vec3 minB(std::numeric_limits<float>::max());
    glm::vec3 maxB(std::numeric_limits<float>::lowest());
    for (const Vertex& v : g.vertices) {
        check(std::isfinite(v.position.x) && std::isfinite(v.position.y) && std::isfinite(v.position.z),
              context);
        check(std::abs(glm::length(v.normal) - 1.f) < 1e-4f, context);
        const glm::vec3 t(v.tangent);
        check(std::abs(glm::length(t) - 1.f) < 1e-4f, context);
        check(std::abs(glm::dot(v.normal, t)) < 1e-4f, context);
        check(v.tangent.w == 1.f || v.tangent.w == -1.f, context);
        minB = glm::min(minB, v.position);
        maxB = glm::max(maxB, v.position);
    }
    check(glm::length(g.minimum - minB) < 1e-5f && glm::length(g.maximum - maxB) < 1e-5f, context);
    for (std::size_t i = 0; i < g.indices.size(); i += 3) {
        const auto i0 = g.indices[i + 0];
        const auto i1 = g.indices[i + 1];
        const auto i2 = g.indices[i + 2];
        check(i0 < g.vertices.size() && i1 < g.vertices.size() && i2 < g.vertices.size(), context);
        const glm::vec3 p0 = g.vertices[i0].position;
        const glm::vec3 p1 = g.vertices[i1].position;
        const glm::vec3 p2 = g.vertices[i2].position;
        const glm::vec3 crossN = glm::cross(p1 - p0, p2 - p0);
        check(glm::dot(crossN, crossN) > 1e-18f, context);
        check(glm::dot(crossN, g.vertices[i0].normal) > 0.f, context);
        check(glm::dot(crossN, g.vertices[i1].normal) > 0.f, context);
        check(glm::dot(crossN, g.vertices[i2].normal) > 0.f, context);
    }
}

void makePanel(std::vector<Vertex>& verts, std::vector<std::uint32_t>& idx, float halfW, float halfH,
               float z = 0.f) {
    verts = {
        {{-halfW, -halfH, z}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}},
        {{halfW, -halfH, z}, {0, 0, 1}, {1, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}},
        {{halfW, halfH, z}, {0, 0, 1}, {1, 1}, {1, 0, 0, 1}, {1, 1, 1, 1}},
        {{-halfW, halfH, z}, {0, 0, 1}, {0, 1}, {1, 0, 0, 1}, {1, 1, 1, 1}},
    };
    idx = {0, 1, 2, 0, 2, 3};
}

void testDecalClippingAndBoundaries() {
    std::vector<Vertex> panelVerts;
    std::vector<std::uint32_t> panelIdx;
    makePanel(panelVerts, panelIdx, 2.f, 2.f, 0.f);

    // Clip a 4x4 panel to a 1.0 x 0.5 oriented box centered at (0.25, -0.25, 0).
    DecalSpec spec{};
    spec.box = DecalBox::fromNormal({0.25f, -0.25f, 0.f}, {0, 0, 1}, {0.5f, 0.25f, 0.1f});
    spec.surfaceOffset = 0.005f;
    spec.tint = {0.9f, 0.8f, 0.7f, 0.85f};
    spec.material = 3;
    spec.node = 2;

    const Geometry decal = projectDecal(panelVerts, panelIdx, spec);
    verifyGeometryAttributes(decal, "Clipped panel decal attributes");
    check(decal.material == 3 && decal.node == 2, "Preserve caller material and node slots");
    check(std::abs(totalArea(decal) - 0.5f) < 1e-4f, "Exact clipped rectangle area");
    check(std::abs(decal.minimum.x - (-0.25f)) < 1e-4f && std::abs(decal.maximum.x - 0.75f) < 1e-4f,
          "Clipped X bounds");
    check(std::abs(decal.minimum.y - (-0.5f)) < 1e-4f && std::abs(decal.maximum.y - 0.f) < 1e-4f,
          "Clipped Y bounds");
    check(std::abs(decal.minimum.z - 0.005f) < 1e-5f && std::abs(decal.maximum.z - 0.005f) < 1e-5f,
          "Bounded normal offset applied");

    glm::vec2 uvMin(10.f), uvMax(-10.f);
    for (const Vertex& v : decal.vertices) {
        uvMin = glm::min(uvMin, v.uv);
        uvMax = glm::max(uvMax, v.uv);
        check(glm::length(v.color - spec.tint) < 1e-6f, "Decal vertex tint");
        const float expectedU = (v.position.x - (0.25f - 0.5f)) / 1.0f;
        const float expectedV = (v.position.y - (-0.25f - 0.25f)) / 0.5f;
        check(std::abs(v.uv.x - expectedU) < 1e-4f && std::abs(v.uv.y - expectedV) < 1e-4f,
              "Projected UVs match box coordinates");
    }
    check(glm::length(uvMin - glm::vec2(0, 0)) < 1e-4f && glm::length(uvMax - glm::vec2(1, 1)) < 1e-4f,
          "Full UV span across clipped box");

    // Partial diagonal triangle clipping: (0,0,0), (1,0,0), (0,1,0) clipped to [0.25, 1.25]^2
    // leaves a right triangle with vertices (0.25,0.25), (0.75,0.25), (0.25,0.75) -> area = 0.125.
    const std::vector<Vertex> triVerts{
        {{0, 0, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}},
        {{1, 0, 0}, {0, 0, 1}, {1, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}},
        {{0, 1, 0}, {0, 0, 1}, {0, 1}, {1, 0, 0, 1}, {1, 1, 1, 1}},
    };
    const std::vector<std::uint32_t> triIdx{0, 1, 2};
    DecalSpec diagSpec{};
    diagSpec.box = DecalBox::fromNormal({0.75f, 0.75f, 0.f}, {0, 0, 1}, {0.5f, 0.5f, 0.1f});
    diagSpec.surfaceOffset = 0.f;
    const Geometry diagClip = projectDecal(triVerts, triIdx, diagSpec);
    verifyGeometryAttributes(diagClip, "Diagonal triangle clip");
    check(std::abs(totalArea(diagClip) - 0.125f) < 1e-4f, "Exact diagonal clipped area");

    // Exact boundary planes: triangle at z = +halfExtent.z and z = -halfExtent.z should survive;
    // triangle strictly outside z = +halfExtent.z + 0.01 should be culled.
    DecalSpec boundarySpec{};
    boundarySpec.box = DecalBox::fromNormal({0, 0, 0}, {0, 0, 1}, {0.5f, 0.5f, 0.1f});
    boundarySpec.surfaceOffset = 0.f;
    boundarySpec.edgeFade = 0.25f;

    std::vector<Vertex> frontPlaneVerts, backPlaneVerts, outsideVerts;
    std::vector<std::uint32_t> quadIdx;
    makePanel(frontPlaneVerts, quadIdx, 1.f, 1.f, 0.1f);
    makePanel(backPlaneVerts, quadIdx, 1.f, 1.f, -0.1f);
    makePanel(outsideVerts, quadIdx, 1.f, 1.f, 0.11f);

    const Geometry onFront = projectDecal(frontPlaneVerts, quadIdx, boundarySpec);
    const Geometry onBack = projectDecal(backPlaneVerts, quadIdx, boundarySpec);
    const Geometry outside = projectDecal(outsideVerts, quadIdx, boundarySpec);
    check(!onFront.empty() && std::abs(totalArea(onFront) - 1.f) < 1e-4f, "Keep front Z boundary");
    check(!onBack.empty() && std::abs(totalArea(onBack) - 1.f) < 1e-4f, "Keep back Z boundary");
    check(onFront.vertices[0].color.a < 1e-4f && onBack.vertices[0].color.a < 1e-4f,
          "Edge fade attenuates alpha at Z boundary");
    check(outside.empty(), "Cull geometry outside projection box");
}

void testDecalOnBendingReceiver() {
    // Two adjacent triangles sharing a diagonal in space, but only the first is printed.
    const auto point = [](float x, float y) {
        return Vertex{{x, y, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}};
    };
    std::array vertices{point(0, 0), point(.1f, 0), point(0, .1f),
                        point(.1f, .1f), point(0, .1f), point(.1f, 0)};
    const std::array<std::uint32_t, 6> indices{0, 1, 2, 3, 4, 5};
    const auto paper = std::span(indices).first(3);
    DecalSpec spec{};
    spec.box = DecalBox::fromNormal({.075f, .075f, 0}, {0, 0, 1}, {.05f, .05f, .002f});
    spec.surfaceOffset = 0;
    const auto ink = projectDecal(vertices, paper, spec);
    check(ink.indices.size() == 3 && std::abs(totalArea(ink) - .00125f) < 1e-8f,
          "Expected one clipped corner of the printed triangle");

    const auto rest = vertices;
    vertices[2].position.z = .02f;
    const auto n = glm::normalize(glm::vec3{0, -.2f, 1});
    for (unsigned i = 0; i < 3; ++i)
        vertices[i].normal = n;
    // The rest triangle has barycentric coordinates (1-x/L-y/L, x/L, y/L).
    const auto moved = [&](glm::vec3 p) {
        const float u = p.x / .1f, v = p.y / .1f;
        return (1.f - u - v) * vertices[0].position + u * vertices[1].position + v * vertices[2].position;
    };
    float gap = 0;
    for (const auto& v : ink.vertices)
        gap = std::max(gap, glm::distance(moved(v.position), v.position));
    check(std::abs(gap - .015f) < 1e-7f, "Expected 15 mm peak separation from the static print");
    check(projectDecal(vertices, paper, spec).empty(), "Rest projector still reached the bent paper");
    const auto spill = projectDecal(vertices, indices, spec);
    check(!spill.empty() && spill.minimum.z == 0 && spill.maximum.z == 0,
          "Reprojecting every draw should reach only the unrelated neighbour");
    std::cout << "Decal baseline: static gap " << gap * 1000.f << " mm, fixed projector hits only neighbour\n";

    // Print once at rest. The rolled paper carries its original ink, including the mirrored V axis.
    spec.uvMin.y = 1;
    spec.uvMax.y = 0;
    spec.surfaceOffset = .0003f;
    spec.node = 2;
    spec.material = 7;
    spec.tint = {.4f, .2f, .8f, .7f};
    const auto reference = projectDecal(rest, paper, spec);
    DecalBinding printed;
    auto selection = indices;
    printed.bind(rest, std::span(selection).first(3), spec);
    selection = {3, 4, 5, 0, 1, 2}; // The binding must own its selection.
    const auto verify = [&](glm::vec3 normal, glm::vec3 alongU) {
        const auto& g = printed.geometry();
        verifyGeometryAttributes(g, "Bound decal frame, winding or bounds");
        check(g.indices == reference.indices && g.vertices.size() == reference.vertices.size() &&
                  g.node == spec.node && g.material == spec.material,
              "Changing receiver pose changed the printed batch");
        for (std::size_t i = 0; i < g.vertices.size(); ++i) {
            const auto& v = g.vertices[i];
            const auto& ref = reference.vertices[i];
            const auto expected = moved(ref.position) + normal * spec.surfaceOffset;
            check(glm::distance(v.position, expected) < 1e-6f, "Print slipped off the selected triangle");
            check(v.uv == ref.uv && v.color == ref.color, "Print coordinates or colour changed");
            check(glm::distance(v.normal, normal) < 1e-5f &&
                      glm::distance(glm::vec3(v.tangent), alongU) < 1e-5f && v.tangent.w == -1,
                  "Mirrored tangent frame did not follow the bend");
        }
    };
    printed.update(vertices);
    verify(n, {1, 0, 0});
    // Turn the deformed paper a quarter turn and move the neighbour independently.
    for (unsigned i = 0; i < 3; ++i) {
        const auto p = vertices[i].position;
        vertices[i].position = {-p.y, p.x, p.z};
        vertices[i].normal = {-n.y, n.x, n.z};
        vertices[i + 3].position.z += .5f;
    }
    printed.update(vertices);
    verify(vertices[0].normal, {0, 1, 0});
    auto collapsed = vertices;
    collapsed[2].position = collapsed[0].position;
    printed.update(collapsed);
    check(totalArea(printed.geometry()) == 0 && printed.geometry().minimum == printed.geometry().maximum,
          "Collapsed receiver left the lifted ink visible");
    printed.update(vertices);
    verify(vertices[0].normal, {0, 1, 0});
    collapsed[2].position.z = std::numeric_limits<float>::quiet_NaN();
    reject([&] { printed.update(collapsed); }, "Non-finite receiver accepted");
    reject([&] { printed.update(std::span(vertices).first(5)); }, "Changed receiver vertex count accepted");
    selection[2] = 6;
    reject([&] { printed.bind(rest, selection, spec); }, "Invalid replacement index accepted");
    verify(vertices[0].normal, {0, 1, 0});
    vertices = rest;
    printed.update(vertices);
    printed.update(vertices);
    verify({0, 0, 1}, {1, 0, 0});

    spec.box.center.z = 1;
    printed.bind(rest, paper, spec);
    printed.update(vertices);
    check(printed.geometry().empty(), "Empty projection retained earlier ink");
}

void testDecalReversalAndNormals() {
    std::vector<Vertex> panelVerts;
    std::vector<std::uint32_t> frontIdx;
    makePanel(panelVerts, frontIdx, 1.f, 1.f, 0.f);
    // Reversed winding faces -Z.
    const std::vector<std::uint32_t> backIdx{0, 2, 1, 0, 3, 2};

    DecalSpec spec{};
    spec.box = DecalBox::fromNormal({0, 0, 0}, {0, 0, 1}, {0.5f, 0.5f, 0.2f});
    spec.minNormalDot = 0.25f;

    check(!projectDecal(panelVerts, frontIdx, spec).empty(), "Accept front-facing triangles");
    check(projectDecal(panelVerts, backIdx, spec).empty(), "Reject reversed/back-facing triangles");

    // Reversing the decal normal flips which side is accepted.
    DecalSpec flipped = spec;
    flipped.box = DecalBox::fromNormal({0, 0, 0}, {0, 0, -1}, {0.5f, 0.5f, 0.2f});
    check(projectDecal(panelVerts, frontIdx, flipped).empty(), "Reversed decal rejects +Z face");
    const Geometry backHit = projectDecal(panelVerts, backIdx, flipped);
    check(!backHit.empty(), "Reversed decal accepts -Z face");
    verifyGeometryAttributes(backHit, "Reversed decal attributes");
    for (const Vertex& v : backHit.vertices)
        check(glm::dot(v.normal, glm::vec3(0, 0, -1)) > 0.999f, "Reversed decal normal points along -Z");

    // Reflected source world transform (det < 0) should preserve outward winding.
    const glm::mat4 reflectX = glm::scale(glm::mat4(1), glm::vec3(-1.f, 1.f, 1.f));
    const Geometry reflected = projectDecal(panelVerts, frontIdx, spec, reflectX);
    check(!reflected.empty() && std::abs(totalArea(reflected) - 1.f) < 1e-4f,
          "Reflected source transform keeps outward face");
    verifyGeometryAttributes(reflected, "Reflected decal attributes");

    // Tilted receiver + rolled decal box: check orthonormal tangent frame and bitangent alignment.
    const glm::mat4 tilt = glm::rotate(glm::mat4(1), glm::radians(30.f), glm::vec3(1, 0, 0));
    DecalSpec rolled{};
    rolled.box =
        DecalBox::fromNormal({0, 0, 0}, {0, 0, 1}, {0.4f, 0.4f, 0.5f}, {0, 1, 0}, glm::radians(35.f));
    rolled.minNormalDot = 0.5f; // cos(30 deg) ~= 0.866 > 0.5
    const Geometry tilted = projectDecal(panelVerts, frontIdx, rolled, tilt);
    check(!tilted.empty(), "Tilted receiver within normal threshold accepted");
    verifyGeometryAttributes(tilted, "Tilted rolled decal attributes");
    const glm::vec3 expectedNormal = glm::normalize(glm::vec3(tilt * glm::vec4(0, 0, 1, 0)));
    for (const Vertex& v : tilted.vertices) {
        check(glm::dot(v.normal, expectedNormal) > 0.999f, "Transformed normal matches tilted surface");
        const glm::vec3 bitangent = v.tangent.w * glm::cross(v.normal, glm::vec3(v.tangent));
        const glm::vec3 projectedUp =
            glm::normalize(rolled.box.up - v.normal * glm::dot(v.normal, rolled.box.up));
        check(glm::dot(bitangent, projectedUp) > 0.99f, "Tangent handedness aligns with +V");
    }

    // Grazing rejection: tilt by 80 deg -> cos(80 deg) ~= 0.1736 < 0.25 -> rejected.
    const glm::mat4 grazing = glm::rotate(glm::mat4(1), glm::radians(80.f), glm::vec3(1, 0, 0));
    check(projectDecal(panelVerts, frontIdx, spec, grazing).empty(),
          "Reject grazing surface below minNormalDot");
}

void testSlopedReceiver() {
    // z = (x+y)/2 cuts the 1 x 1 x .5 box on all six faces. In XY this
    // removes two 1/2 by 1/2 corners. Surface area includes the slope.
    std::vector<Vertex> panel;
    std::vector<std::uint32_t> indices;
    makePanel(panel, indices, 2.f, 2.f);
    for (auto& vertex : panel) {
        vertex.position.z = .5f * (vertex.position.x + vertex.position.y);
        vertex.normal = glm::normalize(glm::vec3(-.5f, -.5f, 1.f));
    }
    const double area = .75 * std::sqrt(1.5);
    for (const float fade : {0.f, .25f}) {
        DecalSpec spec{};
        spec.surfaceOffset = 0;
        spec.edgeFade = fade;
        spec.uvMin.y = 1;
        spec.uvMax.y = 0;
        const auto g = projectDecal(panel, indices, spec);
        verifyGeometryAttributes(g, "Sloped decal clip");
        check(std::abs(totalArea(g) - area) <= 1e-4, "Six-plane clipped area");
        check(glm::length(g.minimum + spec.box.halfExtent) < 1e-5f &&
                  glm::length(g.maximum - spec.box.halfExtent) < 1e-5f,
              "All six box faces touched");
        float maxAlpha = 0;
        for (const auto& v : g.vertices) {
            check(std::abs(v.uv.x - (.5f + v.position.x)) <= 1e-4f &&
                      std::abs(v.uv.y - (.5f - v.position.y)) <= 1e-4f,
                  "Projected mirrored UV");
            const auto dpdu = glm::normalize(glm::vec3(1, 0, .5f));
            check(glm::length(glm::vec3(v.tangent) - dpdu) < 1e-5f && v.tangent.w == -1,
                  "Projected tangent follows increasing U at fixed V");
            maxAlpha = (std::max)(maxAlpha, v.color.a);
            if (fade > 0 && std::abs(v.position.z) > .24999f)
                check(v.color.a < 1e-4f, "Depth edge transparent");
        }
        check(maxAlpha > .9999f, "Depth fade retains full opacity on the interior strip");
    }
}

// Independent double-precision oracle: enumerates pairwise intersections of the
// 9 half-plane boundaries (3 triangle edges + 6 box planes) in barycentric space.
Geometry verifyDecalOracle(std::span<const Vertex> verts, std::span<const std::uint32_t> idx,
                           const DecalSpec& spec, const char* ctx,
                           const glm::mat4& sourceWorld = glm::mat4(1), glm::dvec3* minLocalOut = nullptr,
                           glm::dvec3* maxLocalOut = nullptr) {
    struct Face {
        glm::dvec3 p0, e1, e2, normal;
        double remaining;
    };
    const glm::dvec3 center(spec.box.center), half(spec.box.halfExtent),
        r = glm::normalize(glm::dvec3(spec.box.right));
    const glm::dvec3 u = glm::normalize(glm::dvec3(spec.box.up) - r * glm::dot(glm::dvec3(spec.box.up), r));
    const glm::dvec3 bn = glm::normalize(glm::cross(r, u));
    const auto toLocal = [&](const glm::dvec3& p) {
        const glm::dvec3 d = p - center;
        return glm::dvec3(glm::dot(d, r) / half.x, glm::dot(d, u) / half.y, glm::dot(d, bn) / half.z);
    };
    const glm::dmat4 world(sourceWorld);
    const bool flip = glm::determinant(glm::dmat3(world)) < 0.0;
    const auto wp = [&](std::uint32_t k) {
        return glm::dvec3(world * glm::dvec4(glm::dvec3(verts[k].position), 1.0));
    };
    double oracleArea = 0.0;
    std::vector<Face> faces;
    for (std::size_t t = 0; t + 2 < idx.size(); t += 3) {
        std::uint32_t i0 = idx[t], i1 = idx[t + 1], i2 = idx[t + 2];
        if (flip)
            std::swap(i1, i2);
        const glm::dvec3 p0 = wp(i0), p1 = wp(i1), p2 = wp(i2), e1 = p1 - p0, e2 = p2 - p0,
                         cn = glm::cross(e1, e2);
        const double cnLen = glm::length(cn);
        if (cnLen <= 1e-10)
            continue;
        const glm::dvec3 gn = cn / cnLen;
        if (const double f = glm::dot(gn, bn); f <= 0.0 || f < static_cast<double>(spec.minNormalDot))
            continue;
        const glm::dvec3 l0 = toLocal(p0), d1 = toLocal(p1) - l0, d2 = toLocal(p2) - l0;
        const std::array<glm::dvec3, 9> hp{{{1, 0, 0},
                                            {0, 1, 0},
                                            {-1, -1, 1},
                                            {d1.x, d2.x, l0.x + 1},
                                            {-d1.x, -d2.x, 1 - l0.x},
                                            {d1.y, d2.y, l0.y + 1},
                                            {-d1.y, -d2.y, 1 - l0.y},
                                            {d1.z, d2.z, l0.z + 1},
                                            {-d1.z, -d2.z, 1 - l0.z}}};
        std::vector<glm::dvec2> pts;
        for (std::size_t i = 0; i < hp.size(); ++i)
            for (std::size_t j = i + 1; j < hp.size(); ++j) {
                const double det = hp[i].x * hp[j].y - hp[i].y * hp[j].x;
                if (std::abs(det) <= 1e-12)
                    continue;
                const glm::dvec2 uv{(hp[i].y * hp[j].z - hp[i].z * hp[j].y) / det,
                                    (hp[i].z * hp[j].x - hp[i].x * hp[j].z) / det};
                if (std::ranges::all_of(hp,
                                        [&](const glm::dvec3& h) {
                                            return h.x * uv.x + h.y * uv.y + h.z >=
                                                   -1e-9 * (1.0 + std::abs(h.x) + std::abs(h.y));
                                        }) &&
                    std::ranges::none_of(pts,
                                         [&](const glm::dvec2& q) { return glm::length(q - uv) <= 1e-8; }))
                    pts.push_back(uv);
            }
        if (pts.size() < 3)
            continue;
        glm::dvec2 c(0.0);
        for (const auto& p : pts)
            c += p;
        c /= static_cast<double>(pts.size());
        std::ranges::sort(pts, [&](const glm::dvec2& a, const glm::dvec2& b) {
            return std::atan2(a.y - c.y, a.x - c.x) < std::atan2(b.y - c.y, b.x - c.x);
        });
        double uvArea = 0.0;
        for (std::size_t i = 0; i < pts.size(); ++i)
            uvArea += pts[i].x * pts[(i + 1) % pts.size()].y - pts[(i + 1) % pts.size()].x * pts[i].y;
        if (const double triArea = 0.5 * std::abs(uvArea) * cnLen; triArea > 1e-12) {
            oracleArea += triArea;
            faces.push_back({p0, e1, e2, gn, triArea});
        }
    }

    const Geometry g = projectDecal(verts, idx, spec, sourceWorld);
    verifyGeometryAttributes(g, ctx);
    const auto basePos = [&](const Vertex& v) {
        return glm::dvec3(v.position) - glm::dvec3(v.normal) * static_cast<double>(spec.surfaceOffset);
    };
    const auto onFace = [](const glm::dvec3& p, const Face& f) {
        const glm::dvec3 rel = p - f.p0;
        const double d11 = glm::dot(f.e1, f.e1), d12 = glm::dot(f.e1, f.e2), d22 = glm::dot(f.e2, f.e2);
        const double r1 = glm::dot(rel, f.e1), r2 = glm::dot(rel, f.e2), den = d11 * d22 - d12 * d12;
        const double bu = (d22 * r1 - d12 * r2) / den, bv = (d11 * r2 - d12 * r1) / den;
        return bu >= -1e-4 && bv >= -1e-4 && bu + bv <= 1.0 + 1e-4 &&
               glm::length(p - (f.p0 + bu * f.e1 + bv * f.e2)) <= 1e-4;
    };
    glm::dvec3 minL(10.0), maxL(-10.0);
    for (const Vertex& v : g.vertices) {
        check(std::isfinite(v.uv.x) && std::isfinite(v.uv.y) && std::isfinite(v.color.r) &&
                  std::isfinite(v.color.g) && std::isfinite(v.color.b) && std::isfinite(v.color.a),
              ctx);
        const glm::dvec3 loc = toLocal(basePos(v));
        check(std::abs(loc.x) <= 1.0 + 1e-4 && std::abs(loc.y) <= 1.0 + 1e-4 && std::abs(loc.z) <= 1.0 + 1e-4,
              ctx);
        minL = glm::min(minL, loc);
        maxL = glm::max(maxL, loc);
        const glm::dvec2 c = glm::clamp(glm::dvec2(loc.x, loc.y), glm::dvec2(-1.0), glm::dvec2(1.0));
        const glm::dvec2 expUv = glm::mix(glm::dvec2(spec.uvMin), glm::dvec2(spec.uvMax), 0.5 * (c + 1.0));
        check(std::abs(static_cast<double>(v.uv.x) - expUv.x) <= 1e-4 &&
                  std::abs(static_cast<double>(v.uv.y) - expUv.y) <= 1e-4,
              ctx);
    }
    double actualArea = 0.0;
    for (std::size_t i = 0; i < g.indices.size(); i += 3) {
        const glm::dvec3 p0 = basePos(g.vertices[g.indices[i]]), p1 = basePos(g.vertices[g.indices[i + 1]]),
                         p2 = basePos(g.vertices[g.indices[i + 2]]), cn = glm::cross(p1 - p0, p2 - p0);
        check(glm::length(p1 - p0) > 1e-6 && glm::length(p2 - p1) > 1e-6 && glm::length(p0 - p2) > 1e-6 &&
                  glm::dot(cn, cn) > 1e-18,
              ctx);
        const auto receiver = std::ranges::find_if(faces, [&](const Face& f) {
            return onFace(p0, f) && onFace(p1, f) && onFace(p2, f) && glm::dot(cn, f.normal) > 0.0;
        });
        check(receiver != faces.end(), ctx);
        const double area = 0.5 * glm::length(cn);
        receiver->remaining -= area;
        actualArea += area;
    }
    // A duplicated triangle can compensate for an equally large hole in a neighbouring panel.
    for (const Face& face : faces)
        check(std::abs(face.remaining) <= 1e-4, ctx);
    check(std::abs(actualArea - oracleArea) <= 1e-4 && (oracleArea > 0.0 || g.empty()), ctx);
    if (minLocalOut)
        *minLocalOut = minL;
    if (maxLocalOut)
        *maxLocalOut = maxL;
    return g;
}

void testDecalOracleCases() {
    struct Mesh {
        std::vector<Vertex> v;
        std::vector<std::uint32_t> i;
        void quad(glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d) {
            const auto base = static_cast<std::uint32_t>(v.size());
            const glm::vec3 n = glm::normalize(glm::cross(b - a, c - a));
            for (const glm::vec3 p : {a, b, c, d})
                v.push_back({p, n, {0, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}});
            i.insert(i.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        }
        void tri(glm::vec3 a, glm::vec3 b, glm::vec3 c) {
            const auto base = static_cast<std::uint32_t>(v.size());
            for (const glm::vec3 p : {a, b, c})
                v.push_back({p, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}});
            i.insert(i.end(), {base, base + 1, base + 2});
        }
        void tilted(float x0, float x1, float deg) {
            const float c = std::cos(glm::radians(deg)), s = std::sin(glm::radians(deg));
            quad({x0, -2 * c, -2 * s}, {x1, -2 * c, -2 * s}, {x1, 2 * c, 2 * s}, {x0, 2 * c, 2 * s});
        }
    };

    // 1. Six box planes, mirrored/rotated projectors, winding, malformed/outside faces, and transforms.
    Mesh six;
    six.quad({-2, -2, -2}, {2, -2, 0}, {2, 2, 2}, {-2, 2, 0}); // z = 0.5*(x+y)
    six.quad({-2, -2, -2}, {-2, 2, 0}, {2, 2, 2}, {2, -2, 0}); // Reversed winding (rejected)
    six.quad({-2, -2, 3}, {2, -2, 3}, {2, 2, 3}, {-2, 2, 3});  // Outside +Z (unrelated)
    six.tri({0, 0, 0}, {0.5f, 0, 0}, {1, 0, 0});               // Collinear zero-area face (skipped)
    DecalSpec spec{{}, 0.f, 0.2f, {1.f, 0.f}, {0.f, 1.f}};
    glm::dvec3 minL, maxL;
    verifyDecalOracle(six.v, six.i, spec, "Oracle six box planes", glm::mat4(1), &minL, &maxL);
    check(glm::length(minL + glm::dvec3(1.0)) < 1e-4 && glm::length(maxL - glm::dvec3(1.0)) < 1e-4,
          "Oracle six-plane clip touches all six box faces");
    spec.box = DecalBox::fromNormal({0.05f, -0.05f, 0.f}, {0.2f, -0.15f, 1.f}, {0.45f, 0.35f, 0.2f},
                                    {0.2f, 1.f, 0.f}, 0.65f);
    spec.uvMin = {0.9f, 0.8f};
    spec.uvMax = {0.1f, 0.2f};
    verifyDecalOracle(six.v, six.i, spec, "Oracle rotated mirrored projector");
    verifyDecalOracle(six.v, six.i, spec, "Oracle negative-det reflected source",
                      glm::scale(glm::mat4(1), glm::vec3(-1.f, 1.f, 1.f)));
    verifyDecalOracle(six.v, six.i, spec, "Oracle triple-reflected source",
                      glm::scale(glm::mat4(1), glm::vec3(-1.f, -1.f, -1.f)));

    // 2. Grazing slopes straddling minNormalDot = 0.25 (75 deg accepted, 76 deg rejected).
    Mesh graze, grazeRej;
    graze.tilted(-1.f, 0.f, 75.f);
    graze.tilted(0.f, 1.f, 76.f);
    grazeRej.tilted(0.f, 1.f, 76.f);
    DecalSpec gSpec{DecalBox::fromNormal({0, 0, 0}, {0, 0, 1}, {0.6f, 0.4f, 0.3f}), 0.f, 0.25f};
    check(!verifyDecalOracle(graze.v, graze.i, gSpec, "Oracle grazing accept/reject").empty(),
          "Oracle 75 deg grazing slope survives");
    verifyDecalOracle(grazeRej.v, grazeRej.i, gSpec, "Oracle 76 deg grazing slope rejected");

    // 3. Shared panel edges (coplanar + folded dihedral) and explicit surfaceOffset check.
    Mesh seam, fold;
    seam.quad({-2, -2, 0}, {0, -2, 0}, {0, 2, 0}, {-2, 2, 0});
    seam.quad({0, -2, 0}, {2, -2, 0}, {2, 2, 0}, {0, 2, 0});
    fold.quad({-2, -2, 0}, {0, -2, 0}, {0, 2, 0}, {-2, 2, 0});
    fold.quad({0, -2, 0}, {2, -2, -1}, {2, 2, -1}, {0, 2, 0});
    fold.quad({-2, -2, 0}, {-2, 2, 0}, {0, 2, 0}, {0, -2, 0}); // Back-facing seam twin
    DecalSpec sSpec{DecalBox::fromNormal({0, 0, 0}, {0.1f, 0.f, 1.f}, {0.5f, 0.4f, 0.35f}, {0, 1, 0}, 0.4f),
                    0.f};
    verifyDecalOracle(seam.v, seam.i, sSpec, "Oracle coplanar shared panel edge");
    verifyDecalOracle(fold.v, fold.i, sSpec, "Oracle folded shared panel edge");
    sSpec.surfaceOffset = 0.004f;
    for (const Vertex& v :
         verifyDecalOracle(seam.v, seam.i, sSpec, "Oracle explicit surface offset").vertices)
        check(std::abs(v.position.z - 0.004f) <= 1e-5f, "Explicit surface offset displaces along normal");

    // 4. Deterministic seeded sweep over folded panels (values collected before indexing).
    std::uint64_t rng = 0x9e3779b97f4a7c15ull;
    const auto lerp = [](float t, float lo, float hi) { return lo + (hi - lo) * t; };
    for (int k = 0; k < 12; ++k) {
        std::array<float, 9> r{};
        for (float& x : r) {
            rng = rng * 6364136223846793005ull + 1442695040888963407ull;
            x = static_cast<float>(rng >> 40) * (1.f / 16777216.f);
        }
        DecalSpec s{DecalBox::fromNormal(
                        {lerp(r[0], -0.2f, 0.2f), lerp(r[1], -0.2f, 0.2f), lerp(r[2], -0.05f, 0.05f)},
                        {lerp(r[3], -0.25f, 0.25f), lerp(r[4], -0.25f, 0.25f), 1.f},
                        {lerp(r[5], 0.3f, 0.6f), lerp(r[6], 0.3f, 0.6f), lerp(r[7], 0.2f, 0.4f)}, {0, 1, 0},
                        lerp(r[8], -3.14159f, 3.14159f)),
                    0.f, 0.25f};
        if (k & 1) {
            s.uvMin = {1.f, 0.f};
            s.uvMax = {0.f, 1.f};
        }
        const glm::mat4 xf =
            (k % 3 == 0) ? glm::scale(glm::mat4(1), glm::vec3(-1.f, 1.f, 1.f)) : glm::mat4(1);
        const auto message = "Decal area or UV mismatch at folded panel sample " + std::to_string(k);
        verifyDecalOracle(fold.v, fold.i, s, message.c_str(), xf);
    }
}

void testParticlesExpiryKinematicsAndReproducibility() {
    // 1. Exact analytical kinematics and burst expiry.
    EmitterSpec burst{};
    burst.origin = {1.f, 2.f, 3.f};
    burst.spawnExtent = {0.f, 0.f, 0.f};
    burst.velocityMin = {2.f, 4.f, -1.f};
    burst.velocityMax = {2.f, 4.f, -1.f};
    burst.gravity = {0.f, -10.f, 0.f};
    burst.wind = {1.f, 0.f, 0.5f};
    burst.emitRate = 0.f;
    burst.burstCount = 1;
    burst.minLifetime = 2.f;
    burst.maxLifetime = 2.f;
    burst.startSize = {0.4f, 0.2f};
    burst.endSize = {0.1f, 0.05f};
    burst.startColor = {1.f, 0.5f, 0.25f, 1.f};
    burst.endColor = {0.2f, 0.1f, 0.05f, 0.f};
    burst.seed = 42;

    const auto s0 = evaluateParticles(burst, 0.f);
    check(s0.size() == 1 && glm::length(s0[0].position - burst.origin) < 1e-6f, "Burst spawns at t=0");

    const float t = 1.0f;
    const auto s1 = evaluateParticles(burst, t);
    check(s1.size() == 1, "Burst alive before lifetime");
    const glm::vec3 accel = burst.gravity + burst.wind;
    const glm::vec3 expectedPos = burst.origin + burst.velocityMin * t + 0.5f * accel * t * t;
    const glm::vec3 expectedVel = burst.velocityMin + accel * t;
    check(glm::length(s1[0].position - expectedPos) < 1e-5f, "Exact ballistic position");
    check(glm::length(s1[0].velocity - expectedVel) < 1e-5f, "Exact ballistic velocity");
    check(glm::length(s1[0].size - glm::vec2(0.25f, 0.125f)) < 1e-5f, "Mid-life size interpolation");
    check(glm::length(s1[0].color - glm::vec4(0.6f, 0.3f, 0.15f, 0.5f)) < 1e-5f, "Mid-life color/alpha");

    // Drag analytical check: velocity approaches terminal velocity a / drag.
    EmitterSpec dragged = burst;
    dragged.drag = 2.f;
    dragged.minLifetime = 10.f;
    dragged.maxLifetime = 10.f;
    const auto sd = evaluateParticles(dragged, 8.f);
    check(sd.size() == 1 && glm::length(sd[0].velocity - accel / dragged.drag) < 1e-4f,
          "Drag converges to analytical terminal velocity");

    dragged.drag = 1e-25f;
    const auto tinyDrag = evaluateParticles(dragged, t);
    check(tinyDrag.size() == 1 && glm::length(tinyDrag[0].position - expectedPos) < 1e-5f &&
              glm::length(tinyDrag[0].velocity - expectedVel) < 1e-5f,
          "Tiny drag preserves ballistic limit");

    // Exact expiry boundary.
    check(evaluateParticles(burst, 1.999f).size() == 1, "Alive just before expiry");
    check(evaluateParticles(burst, 2.0f).empty(), "Expired at exact lifetime");
    check(evaluateParticles(burst, 3.5f).empty(), "Expired after lifetime");

    // 2. Finite duration stream emitter expiry.
    EmitterSpec stream{};
    stream.emitRate = 20.f;
    stream.duration = 1.0f;
    stream.minLifetime = 0.4f;
    stream.maxLifetime = 0.6f;
    stream.seed = 9001;
    check(!evaluateParticles(stream, 0.5f).empty(), "Stream active during duration");
    check(!evaluateParticles(stream, 1.2f).empty(), "Stream tail alive before duration + maxLifetime");
    check(evaluateParticles(stream, 1.61f).empty(),
          "All stream particles expired after duration + maxLifetime");

    // 3. Reproducibility, time reversal scrubbing, and frame-rate independence.
    EmitterSpec sparks = stream;
    sparks.duration = 0.f;
    sparks.spawnExtent = {0.2f, 0.1f, 0.2f};
    sparks.velocityMin = {-0.5f, 0.5f, -0.5f};
    sparks.velocityMax = {0.5f, 1.5f, 0.5f};
    sparks.minRotation = -1.f;
    sparks.maxRotation = 1.f;
    sparks.minAngularVelocity = -2.f;
    sparks.maxAngularVelocity = 2.f;
    sparks.material = 5;
    sparks.node = 1;

    const ParticleView view{{0, 1, 5}, {0, 0, -1}, {0, 1, 0}, true, true};
    const Geometry gDirect = buildParticles(sparks, 1.0f, view);
    // Query a common absolute timestamp on each timeline and scrub back.
    for (const int hz : {30, 60, 120}) {
        for (int tick = 0; tick <= hz; ++tick) {
            const auto step = buildParticles(sparks, float(tick) / float(hz), view);
            if (tick == hz)
                check(gDirect.vertices.size() == step.vertices.size() && gDirect.indices == step.indices &&
                          std::memcmp(gDirect.vertices.data(), step.vertices.data(),
                                      gDirect.vertices.size() * sizeof(Vertex)) == 0,
                      "Frame-rate independent evaluation");
        }
    }
    (void)buildParticles(sparks, 2.75f, view);
    const Geometry gScrub = buildParticles(sparks, 1.0f, view);

    check(!gDirect.empty(), "Sparks generated quads");
    verifyGeometryAttributes(gDirect, "Spark quad attributes");
    check(gDirect.material == 5 && gDirect.node == 1, "Particle caller material and node slots");
    check(gDirect.vertices.size() == gScrub.vertices.size() && gDirect.indices == gScrub.indices,
          "Time reversal scrub preserves counts and indices");
    check(std::memcmp(gDirect.vertices.data(), gScrub.vertices.data(),
                      gDirect.vertices.size() * sizeof(Vertex)) == 0,
          "Bit-exact reproducibility across repeated and reversed queries");

    EmitterSpec diffSeed = sparks;
    diffSeed.seed = 9002;
    const Geometry gDiff = buildParticles(diffSeed, 1.0f, view);
    check(gDiff.vertices.size() != gDirect.vertices.size() ||
              std::memcmp(gDiff.vertices.data(), gDirect.vertices.data(),
                          gDirect.vertices.size() * sizeof(Vertex)) != 0,
          "Different seeds produce different particle layouts");

    // 4. Deterministic back-to-front sorting and pole-safe view alignment.
    EmitterSpec sortedSpec{};
    sortedSpec.origin = {0, 0, 0};
    sortedSpec.spawnExtent = {0, 0, 3.f};
    sortedSpec.velocityMin = {0, 0, 0};
    sortedSpec.velocityMax = {0, 0, 0};
    sortedSpec.gravity = {0, 0, 0};
    sortedSpec.emitRate = 0.f;
    sortedSpec.burstCount = 32;
    sortedSpec.minLifetime = 1.f;
    sortedSpec.maxLifetime = 1.f;
    sortedSpec.seed = 77;

    const ParticleView camView{{0, 0, 6}, {0, 0, -1}, {0, 1, 0}, false, true};
    const Geometry sortedGeom = buildParticles(sortedSpec, 0.2f, camView);
    verifyGeometryAttributes(sortedGeom, "Sorted parallel particles");
    float prevDepth = std::numeric_limits<float>::infinity();
    for (std::size_t q = 0; q < sortedGeom.vertices.size(); q += 4) {
        const glm::vec3 center =
            0.25f * (sortedGeom.vertices[q + 0].position + sortedGeom.vertices[q + 1].position +
                     sortedGeom.vertices[q + 2].position + sortedGeom.vertices[q + 3].position);
        const float depth = glm::dot(center - camView.eye, camView.forward);
        check(depth <= prevDepth + 1e-5f, "Back-to-front descending depth order");
        prevDepth = depth;
    }

    // Pole-aligned view (looking straight down -Y with up = +Y).
    const ParticleView poleView{{0, 5, 0}, {0, -1, 0}, {0, 1, 0}, true, true};
    const Geometry poleGeom = buildParticles(sparks, 0.5f, poleView);
    verifyGeometryAttributes(poleGeom, "Pole-aligned spherical particles");
}

void testValidationAndBudgets() {
    std::vector<Vertex> verts;
    std::vector<std::uint32_t> idx;
    makePanel(verts, idx, 1.f, 1.f, 0.f);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    DecalSpec bad{};
    bad.box.center.x = nan;
    reject([&] { (void)projectDecal(verts, idx, bad); }, "Reject NaN decal center");

    bad = {};
    bad.box.halfExtent.z = 0.f;
    reject([&] { (void)projectDecal(verts, idx, bad); }, "Reject zero decal half extent");

    bad = {};
    bad.box.normal = {0, 0, -1}; // Left-handed with right=(1,0,0), up=(0,1,0)
    reject([&] { (void)projectDecal(verts, idx, bad); }, "Reject left-handed decal basis");

    bad = {};
    bad.surfaceOffset = 0.2f; // Exceeds default maxSurfaceOffset (0.1)
    reject([&] { (void)projectDecal(verts, idx, bad); }, "Reject excessive decal surface offset");

    // Rollback safety when appendDecal exceeds budget.
    Geometry existing = projectDecal(verts, idx, DecalSpec{});
    const auto savedVerts = existing.vertices.size();
    const auto savedIdx = existing.indices.size();
    DecalBudget tinyBudget{};
    tinyBudget.maxOutputVertices = static_cast<std::uint32_t>(savedVerts);
    reject([&] { (void)appendDecal(existing, verts, idx, DecalSpec{}, glm::mat4(1), tinyBudget); },
           "Reject decal exceeding output vertex budget");
    check(existing.vertices.size() == savedVerts && existing.indices.size() == savedIdx,
          "appendDecal leaves destination unchanged on budget failure");

    auto moved = glm::mat4(1);
    moved[1].w = .1f;
    reject([&] { (void)projectDecal(verts, idx, DecalSpec{}, moved); }, "Reject projective transform");
    reject([&] { (void)appendDecal(existing, existing.vertices, existing.indices, DecalSpec{}); },
           "Reject source aliasing the destination");
    reject([&] { (void)appendDecal(existing, verts, idx, {.material = 1}); }, "Reject mixed decals");
    reject([&] { (void)appendParticles(existing, {.node = 1}, 0, {}); }, "Reject mixed nodes");
    check(existing.material == 0 && existing.node == 0, "Batch failure preserves material and node");
    auto badIndices = idx;
    badIndices.back() = UINT32_MAX;
    reject([&] { (void)appendDecal(existing, verts, badIndices, DecalSpec{}); }, "Bad second triangle");
    check(existing.vertices.size() == savedVerts && existing.indices.size() == savedIdx,
          "Late invalid index rolls back previously appended triangle");

    // Particle validation and budget.
    EmitterSpec badEmit{};
    badEmit.gravity.y = inf;
    reject([&] { (void)evaluateParticles(badEmit, 0.5f); }, "Reject infinite gravity");

    badEmit = {};
    badEmit.minLifetime = 2.f;
    badEmit.maxLifetime = 1.f;
    reject([&] { (void)evaluateParticles(badEmit, 0.5f); }, "Reject inverted lifetime range");

    const float huge = (std::numeric_limits<float>::max)();
    reject([&] { (void)evaluateParticles(EmitterSpec{}, huge); }, "Reject oversized emission ID");
    badEmit = {};
    badEmit.gravity.x = badEmit.wind.x = huge;
    reject([&] { (void)evaluateParticles(badEmit, 0.1f); }, "Reject overflow from finite forces");
    badEmit = {};
    badEmit.startColor.b = 1.1f;
    reject([&] { (void)evaluateParticles(badEmit, 0.1f); }, "Reject invalid vertex tint");
    EmitterSpec validEmit{};
    validEmit.burstCount = 20;
    validEmit.emitRate = 0.f;
    reject([&] { (void)evaluateParticles(validEmit, -0.1f); }, "Reject negative time");
    reject([&] { (void)evaluateParticles(validEmit, 0.1f, {.maxParticles = 10}); },
           "Reject burst exceeding particle budget");

    ParticleBudget smallQuadBudget{};
    smallQuadBudget.maxParticles = 64;
    smallQuadBudget.maxOutputVertices = 16; // Only room for 4 quads
    reject([&] { (void)buildParticles(validEmit, 0.1f, ParticleView{}, smallQuadBudget); },
           "Reject particles exceeding vertex budget");
}

void testTutorialLabelAndSparksInScene() {
    Scene scene;
    scene.nodes = {{"panel"}, {"effects"}};
    scene.materials = {{"panel-metal"}, {"panel-label"}, {"spark-additive"}};
    scene.materials[1].blend = true;
    scene.materials[2].blend = true;

    makePanel(scene.vertices, scene.indices, 1.5f, 1.f, 0.f);
    scene.draws.push_back({.node = 0,
                           .material = 0,
                           .firstIndex = 0,
                           .indexCount = 6,
                           .minimum = {-1.5f, -1.f, 0.f},
                           .maximum = {1.5f, 1.f, 0.f}});
    scene.updateWorld();

    // 1. Project a warning label decal onto the panel (draw 0).
    DecalSpec label{};
    label.box = DecalBox::fromNormal({0.f, 0.1f, 0.f}, {0, 0, 1}, {0.4f, 0.2f, 0.05f});
    label.surfaceOffset = 0.002f;
    label.tint = {1.f, 0.95f, 0.85f, 0.95f};
    label.material = 1;
    label.node = 1;
    const Geometry labelMesh = projectDecal(scene, 0, label);
    const auto labelDraw = appendToScene(scene, labelMesh);
    check(labelDraw.has_value() && *labelDraw == 1, "Label decal appended to scene");

    // 2. Build drifting sparks in front of the panel at t = 1.25s.
    const Perspective camera{{0, 0, 3.5f}, {0, 0, -1}, glm::radians(55.f), 16.f / 9.f, 0.1f, 50.f};
    EmitterSpec sparks{};
    sparks.origin = {0.f, -0.3f, 0.15f};
    sparks.spawnExtent = {0.35f, 0.05f, 0.05f};
    sparks.velocityMin = {-0.25f, 0.35f, -0.05f};
    sparks.velocityMax = {0.25f, 0.9f, 0.15f};
    sparks.gravity = {0.f, -0.4f, 0.f};
    sparks.wind = {0.35f, 0.05f, 0.f};
    sparks.emitRate = 24.f;
    sparks.minLifetime = 0.6f;
    sparks.maxLifetime = 1.4f;
    sparks.startSize = {0.04f, 0.04f};
    sparks.endSize = {0.01f, 0.01f};
    sparks.startColor = {1.f, 0.75f, 0.25f, 1.f};
    sparks.endColor = {1.f, 0.2f, 0.05f, 0.f};
    sparks.seed = 2026;
    sparks.material = 2;
    sparks.node = 1;

    const Geometry sparkMesh = buildParticles(sparks, 1.25f, ParticleView::fromCamera(camera));
    const auto sparkDraw = appendToScene(scene, sparkMesh);
    check(sparkDraw.has_value() && *sparkDraw == 2, "Sparks appended to scene");

    // Verify attachment rejection before constructing the renderer.
    auto invalid = sparkMesh;
    invalid.vertices.front().position.z = invalid.maximum.z + .1f;
    reject([&] { (void)appendToScene(scene, invalid); }, "Reject vertex outside supplied bounds");
    scene.deform.firstDraw = *sparkDraw;
    reject([&] { (void)appendToScene(scene, labelMesh); }, "Refuse to append beyond deformation tail");
    scene.deform = {};
    check(scene.draws.size() == 3, "Rejected attachments did not mutate the draw list");

    // Prepare a real engine render frame to confirm compatibility.
    Renderer<> renderer(scene);
    const auto& frame = renderer.prepare({.camera = camera, .width = 1280, .height = 720, .time = 1.25f});
    check(frame.opaque.size() == 1 && frame.transparent.size() == 2,
          "Renderer classifies panel as opaque and decal + sparks as transparent");
}

void testBurstCapacity() {
    EmitterSpec burst{};
    burst.emitRate = 0;
    burst.spawnExtent = {1, 1, 1};
    const ParticleBudget budget{65536, 65536 * 4, 65536 * 6};
    for (const auto count : {0u, 1u, 1024u, 65536u}) {
        burst.burstCount = count;
        const auto mesh = buildParticles(burst, 0.f, ParticleView{}, budget);
        check(mesh.vertices.size() == count * 4 && mesh.indices.size() == count * 6,
              "Capacity stress preserves every active quad");
        verifyGeometryAttributes(mesh, "Capacity stress has valid attributes");
        check(evaluateParticles(burst, burst.maxLifetime, budget).empty(), "Burst fully expires");
    }
}

void testTimedCpuWorkload() {
    // Subdivided 24x24 panel (1152 triangles) + 512 active drifting sparks.
    constexpr int grid = 24;
    std::vector<Vertex> verts;
    std::vector<std::uint32_t> idx;
    verts.reserve((grid + 1) * (grid + 1));
    idx.reserve(grid * grid * 6);
    for (int y = 0; y <= grid; ++y) {
        for (int x = 0; x <= grid; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(grid);
            const float v = static_cast<float>(y) / static_cast<float>(grid);
            verts.push_back(
                {{u * 4.f - 2.f, v * 4.f - 2.f, 0.f}, {0, 0, 1}, {u, v}, {1, 0, 0, 1}, {1, 1, 1, 1}});
        }
    }
    for (int y = 0; y < grid; ++y) {
        for (int x = 0; x < grid; ++x) {
            const auto row0 = static_cast<std::uint32_t>(y * (grid + 1) + x);
            const auto row1 = static_cast<std::uint32_t>((y + 1) * (grid + 1) + x);
            idx.insert(idx.end(), {row0, row0 + 1, row1 + 1, row0, row1 + 1, row1});
        }
    }

    DecalSpec decalSpec{};
    decalSpec.box = DecalBox::fromNormal({0.1f, -0.1f, 0.f}, {0, 0, 1}, {0.75f, 0.5f, 0.1f}, {0, 1, 0}, 0.3f);

    EmitterSpec sparkSpec{};
    sparkSpec.emitRate = 512.f;
    sparkSpec.minLifetime = 1.f;
    sparkSpec.maxLifetime = 1.f;
    sparkSpec.spawnExtent = {1.f, 0.2f, 1.f};
    sparkSpec.wind = {0.4f, 0.f, 0.f};
    sparkSpec.seed = 1337;

    const ParticleView view{{0, 1.5f, 5.f}, {0, 0, -1}, {0, 1, 0}, true, true};

    const auto t0 = std::chrono::steady_clock::now();
    const Geometry decal = projectDecal(verts, idx, decalSpec);
    const auto t1 = std::chrono::steady_clock::now();
    const Geometry sparks = buildParticles(sparkSpec, 2.5f, view);
    const auto t2 = std::chrono::steady_clock::now();

    check(!decal.empty() && sparks.indices.size() == 512 * 6, "Timed workload produced expected geometry");
    const auto decalUs = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();
    const auto sparksUs = std::chrono::duration_cast<std::chrono::microseconds>(t2 - t1).count();
    std::cout << "fx cpu check: decal=" << decal.indices.size() / 3 << " tris (" << decalUs
              << " us), particles=" << sparks.indices.size() / 6 << " quads (" << sparksUs << " us)\n";
}
} // namespace

int main() {
    try {
        testDecalClippingAndBoundaries();
        testDecalOnBendingReceiver();
        testDecalReversalAndNormals();
        testSlopedReceiver();
        testDecalOracleCases();
        testBurstCapacity();
        testParticlesExpiryKinematicsAndReproducibility();
        testValidationAndBudgets();
        testTutorialLabelAndSparksInScene();
        testTimedCpuWorkload();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
