// SPDX-License-Identifier: MIT
#include "brazier.hpp"
#include "fire.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>

namespace {
using namespace coal;
using namespace coal::smithy;

void check(bool ok, const char* message) {
    if (!ok) {
        std::cerr << "Brazier check failed. " << message << '\n';
        std::exit(1);
    }
}

void inspect(const Mesh& mesh) {
    static_assert(sizeof(Vertex) == 48);
    check(!mesh.indices.empty() && mesh.indices.size() % 3 == 0, "Invalid index count");
    std::array<std::size_t, Mortar + 1> materials{};
    for (const Vertex& v : mesh.vertices) {
        float m = v.appearance.w;
        check(m >= 0 && m <= float(Mortar) && std::floor(m) == m, "Unknown material");
        ++materials[static_cast<std::size_t>(m)];
        check(glm::length(v.position) < 7.f && glm::length(v.uv) < 7.f &&
                  glm::length(vec3(v.appearance)) < 2.f,
              "Non-finite or out-of-range attribute");
        check(std::abs(glm::length(v.normal) - 1.f) < .0001f, "Invalid normal");
        if (m == float(Water))
            check(v.position.y == -.008f, "Non-level water");
        if (m == float(Ember))
            check(v.appearance.x > 0 && v.appearance.x <= 1, "Invalid ember mask");
    }
    for (auto count : materials)
        check(count > 0, "Missing material");
    for (auto i : mesh.indices)
        check(i < mesh.vertices.size(), "Invalid vertex index");
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
        auto& a = mesh.vertices[mesh.indices[i]];
        auto& b = mesh.vertices[mesh.indices[i + 1]];
        auto& c = mesh.vertices[mesh.indices[i + 2]];
        check(a.appearance.w == b.appearance.w && a.appearance.w == c.appearance.w,
              "Mixed material IDs on a triangle");
        check((a.appearance.w == float(Water)) == (i + 6 >= mesh.indices.size()),
              "The optional water pass replaces exactly the last two triangles");
        auto n = glm::cross(b.position - a.position, c.position - a.position);
        check(glm::length(n) > 1.e-10f, "Degenerate triangle");
        check(glm::dot(n, a.normal) >= 0 && glm::dot(n, b.normal) >= 0 &&
                  glm::dot(n, c.normal) >= 0,
              "Shading normal faces into the surface");
    }
}

struct Heights {
    float bottom = 10, top = -10;
};

float cross2(vec2 a, vec2 b) {
    return a.x * b.y - a.y * b.x;
}
vec2 xz(vec3 p) {
    return {p.x, p.z};
}

// Query the shipped triangles. The obstacle cylinders deliberately omit the
// split facets and bark and would not detect a floating billet.
Heights sample(const Mesh& m, std::size_t begin, std::size_t end, vec2 q, int material = -1) {
    Heights out;
    for (std::size_t i = begin; i < end; i += 3) {
        auto& v = m.vertices[m.indices[i]];
        if (material >= 0 && v.appearance.w != material)
            continue;
        vec3 a = v.position, b = m.vertices[m.indices[i + 1]].position,
             c = m.vertices[m.indices[i + 2]].position;
        if (q.x < std::min({a.x, b.x, c.x}) || q.x > std::max({a.x, b.x, c.x}) ||
            q.y < std::min({a.z, b.z, c.z}) || q.y > std::max({a.z, b.z, c.z}))
            continue;
        vec2 ab = xz(b - a), ac = xz(c - a);
        float det = cross2(ab, ac);
        if (std::abs(det) < 1.e-12f)
            continue;
        float u = cross2(q - xz(a), ac) / det;
        float w = cross2(ab, q - xz(a)) / det;
        if (u < -.00001f || w < -.00001f || u + w > 1.00001f)
            continue;
        float h = a.y + (b.y - a.y) * u + (c.y - a.y) * w;
        out.top = std::max(out.top, h);
        out.bottom = std::min(out.bottom, h);
    }
    return out;
}

void coalSeats(const Mesh& m, std::size_t begin, std::size_t end, std::size_t grate) {
    // Each fragment finishes with a coplanar fan. Probe that fragment's own
    // footprint so a neighbouring chunk cannot conceal an unsupported seat.
    int single = 0, paired = 0;
    for (std::size_t i = begin; i < end;) {
        auto center = m.vertices[m.indices[i + 2]].position;
        if (center.y != .260f || m.vertices[m.indices[i]].position.y != .260f ||
            m.vertices[m.indices[i + 1]].position.y != .260f) {
            i += 3;
            continue;
        }
        auto first = i;
        while (i < end && m.vertices[m.indices[i + 2]].position == center)
            i += 3;
        int contacts = 0;
        for (int bar = -8; bar <= 8; ++bar) {
            vec2 q(.029f * bar, center.z);
            if (std::abs(q.x - center.x) > .015f)
                continue;
            float seat = sample(m, first, i, q).bottom;
            float rod = sample(m, 0, grate, q, Iron).top;
            check(std::abs(seat - rod) < .00001f, "Unsupported coal");
            ++contacts;
        }
        check(contacts == 1 || contacts == 2, "Coal outside grate");
        contacts == 1 ? ++single : ++paired;
    }
    check(single > 0 && paired > 0, "Missing single or spanning fragments");
    std::cout << single << " fragments on one rod, " << paired << " spanning two rods\n";
}

void fuelSurfaces(const Mesh& m, std::size_t start, std::size_t end) {
    bool powder = false, charred = false, live = false, recess = false;
    for (auto i = start; i < end; ++i) {
        auto& v = m.vertices[m.indices[i]];
        if (v.position.y < .26f)
            continue;
        int material = static_cast<int>(v.appearance.w);
        powder |= material == Ash;
        charred |= material == Char;
        live |= material == Ember && v.appearance.x > .43f;
        recess |= material == Ember && v.appearance.x < .04f;
    }
    check(powder && charred && live && recess, "Missing ash, char or heat gradient");
}

void supports(const Mesh& m) {
    // Rebuild section offsets with the same seed. The normal splits in the
    // final bake never move a point or change triangle ordering.
    Shop shop;
    shop.vessel();
    auto grate = shop.mesh.indices.size();
    shop.hardware();
    auto ironwork = shop.mesh.indices.size();
    shop.charcoal();
    std::array<std::size_t, 4> range{};
    for (int i = 0; i < 3; ++i) {
        range[i] = shop.mesh.indices.size();
        shop.billet(i);
    }
    range[3] = shop.mesh.indices.size();
    coalSeats(m, ironwork, range[0], grate);
    fuelSurfaces(m, ironwork, range[0]);
    for (int i = 0; i < 3; ++i)
        fuelSurfaces(m, range[i], range[i + 1]);
    for (vec2 foot : {vec2(.3f, 0), vec2(-.3f, 0), vec2(0, .3f), vec2(0, -.3f)}) {
        for (vec2 offset : {vec2(0), vec2(.018f, 0), vec2(0, -.018f)}) {
            auto pad = sample(m, grate, ironwork, foot + offset, Iron);
            auto stone = sample(m, range[3], m.indices.size(), foot + offset, Stone);
            check(std::abs(pad.bottom) < .00001f && std::abs(stone.top) < .00001f,
                  "Foot does not touch the stone");
        }
    }
    for (int i = 0; i < 2; ++i) {
        int supports = 0;
        for (int rod = -5; rod <= 5; ++rod) {
            float x = rod * .029f;
            auto log = logs[i];
            float t = (x - log.a.x) / (log.b.x - log.a.x);
            float z = glm::mix(log.a.z, log.b.z, t);
            auto bar = sample(m, 0, grate, {x, z}, Iron);
            check(std::abs(bar.top - .260f) < .00001f, "Grate seat height changed");
            float bottom = 10;
            for (int j = -7; j <= 7; ++j) {
                auto p = sample(m, range[i], range[i + 1], {x, z + j * .002f});
                bottom = std::min(bottom, p.bottom);
            }
            check(bottom >= bar.top - .0001f, "Log penetrates the grate");
            if (bottom <= bar.top + .0001f)
                ++supports;
        }
        check(supports >= 4, "Too few grate supports");
        vec2 p = i == 0 ? vec2(.055f, .089f) : vec2(-.072f, -.093f);
        float crossing =
            sample(m, range[2], range[3], p).bottom - sample(m, range[i], range[i + 1], p).top;
        check(std::abs(crossing) < .0003f, "Open gap or overlap between logs");
        // A single witness missed a protruding shoulder at the rear crossing.
        for (int x = -16; x <= 16; ++x) {
            for (int z = -16; z <= 16; ++z) {
                vec2 q = p + .003f * vec2(x, z);
                auto upper = sample(m, range[2], range[3], q);
                auto lower = sample(m, range[i], range[i + 1], q);
                check(upper.bottom >= lower.top - .0001f, "Intersecting billet shoulders");
            }
        }
        std::cout << "Log " << i << " touches " << supports << " sampled bars. Crossing gap "
                  << crossing * 1000 << " mm\n";
        // Keep a continuous central passage between the bottom two billets.
        for (int j = -5; j <= 5; ++j) {
            auto passage = sample(m, range[i], range[i + 1], {j * .025f, 0});
            check(passage.bottom > passage.top, "Blocked central opening");
        }
    }
}
} // namespace

int main() {
    using coal::fire::lightLayout;
    static_assert(lightLayout(64, 128, 64).groups == 518);
    static_assert(lightLayout(64, 128, 64).records == 65542);
    static_assert(lightLayout(5, 7, 9).records == 66);
    static_assert(lightLayout(5, 7, 9).groups == 7);
    for (unsigned extent : {2u, 2048u, 0xffffffffu}) {
        try {
            (void) lightLayout(extent,extent,extent);
            check(false, "Unsafe light layout");
        } catch (const std::invalid_argument&) {
        }
    }
    auto m = coal::brazier();
    inspect(m);
    supports(m);
    auto repeat = coal::brazier();
    check(m.indices == repeat.indices && m.vertices.size() == repeat.vertices.size(),
          "Topology changed on rebuild");
    for (std::size_t i = 0; i < m.vertices.size(); ++i) {
        const auto& a = m.vertices[i];
        const auto& b = repeat.vertices[i];
        check(a.position == b.position && a.normal == b.normal && a.appearance == b.appearance &&
                  a.uv == b.uv,
              "Non-repeatable mesh");
    }
    std::cout << m.vertices.size() << " vertices, " << m.indices.size() / 3 << " triangles\n";
}
