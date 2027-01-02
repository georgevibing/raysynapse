#include "gameplay.hpp"
#include "lod.hpp"
#include "weather.hpp"

#include <array>
#include <iostream>
#include <limits>
#include <numbers>
#include <set>
#include <stdexcept>

namespace {
using namespace raysynapse::render;

void check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

void rejects(auto operation, const char* message) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(message);
}

// Flat open sheet with unit cells, facing +Z.
Geometry plate(unsigned n) {
    std::vector<glm::vec3> p;
    std::vector<glm::vec2> uv;
    std::vector<std::uint32_t> index;
    for (unsigned y = 0; y <= n; ++y)
        for (unsigned x = 0; x <= n; ++x) {
            p.emplace_back(float(x), float(y), 0.f);
            uv.emplace_back(float(x) / float(n), float(y) / float(n));
        }
    for (unsigned y = 0; y < n; ++y)
        for (unsigned x = 0; x < n; ++x) {
            const auto a = y * (n + 1) + x, b = a + 1, c = a + n + 1, d = c + 1;
            index.insert(index.end(), {a, b, d, a, d, c});
        }
    return triangles(p, index, uv);
}

// Closed ball with a UV seam, one pole vertex per segment and two equal
// sections that meet at the equator. Rings must be even.
Geometry ball(unsigned rings, unsigned segments) {
    constexpr float pi = std::numbers::pi_v<float>;
    std::vector<glm::vec3> p;
    std::vector<glm::vec2> uv;
    std::vector<std::uint32_t> index;
    for (unsigned r = 1; r < rings; ++r)
        for (unsigned s = 0; s <= segments; ++s) {
            const float theta = pi * float(r) / float(rings);
            const float phi = 2 * pi * float(s % segments) / float(segments);
            p.emplace_back(std::sin(theta) * std::cos(phi), std::cos(theta),
                           -std::sin(theta) * std::sin(phi));
            uv.emplace_back(float(s) / float(segments), float(r) / float(rings));
        }
    const auto top = static_cast<std::uint32_t>(p.size()), bottom = top + segments;
    for (unsigned pole = 0; pole < 2; ++pole)
        for (unsigned s = 0; s < segments; ++s) {
            p.emplace_back(0.f, pole ? -1.f : 1.f, 0.f);
            uv.emplace_back((float(s) + .5f) / float(segments), float(pole));
        }
    const auto at = [&](unsigned r, unsigned s) { return (r - 1) * (segments + 1) + s; };
    for (unsigned s = 0; s < segments; ++s)
        index.insert(index.end(), {top + s, at(1, s), at(1, s + 1)});
    for (unsigned r = 1; r + 1 < rings; ++r)
        for (unsigned s = 0; s < segments; ++s)
            index.insert(index.end(), {at(r, s), at(r + 1, s), at(r + 1, s + 1), at(r, s), at(r + 1, s + 1),
                                       at(r, s + 1)});
    for (unsigned s = 0; s < segments; ++s)
        index.insert(index.end(), {at(rings - 1, s), bottom + s, at(rings - 1, s + 1)});
    return triangles(p, index, uv);
}

LodChain ballChain() {
    auto source = ball(24, 48);
    const auto half = static_cast<std::uint32_t>(source.indices.size() / 2);
    return generateLods(std::move(source), std::array{half, half},
                        {.levels = 4, .ratio = .5f, .minTriangles = 32, .maxError = .05f});
}

std::span<const std::uint32_t> indicesOf(const LodChain& chain, std::size_t level) {
    const auto& l = chain.levels[level];
    return std::span(chain.geometry.indices).subspan(l.firstIndex, l.indexCount);
}

void checkPlate() {
    constexpr unsigned n = 40;
    const auto source = plate(n);
    const auto chain =
        generateLods(source, {}, {.levels = 4, .ratio = .5f, .minTriangles = 8, .maxError = .01f});
    check(chain.levels.size() >= 3, "A flat sheet did not simplify");
    for (std::size_t l = 0; l < chain.levels.size(); ++l) {
        double area = 0;
        const auto index = indicesOf(chain, l);
        for (std::size_t i = 0; i < index.size(); i += 3) {
            const auto a = chain.geometry.vertices[index[i]].position;
            const auto b = chain.geometry.vertices[index[i + 1]].position;
            const auto c = chain.geometry.vertices[index[i + 2]].position;
            const auto twice = glm::cross(b - a, c - a).z;
            check(twice > 0, "A flat face flipped or collapsed");
            area += twice * .5;
        }
        check(std::abs(area - double(n) * n) < 1e-3 * n * n, "The sheet outline changed");
        check(chain.levels[l].error < 1e-4f, "A flat sheet reported a deviation");
    }

    const auto fixed = generateLods(source, {}, {.levels = 3, .minTriangles = 8, .lockBorders = true});
    check(fixed.levels.size() > 1, "Locked borders blocked interior simplification");
    std::set<std::uint32_t> rim;
    for (auto v : indicesOf(fixed, fixed.levels.size() - 1)) {
        const auto p = fixed.geometry.vertices[v].position;
        if (p.x == 0 || p.y == 0 || p.x == float(n) || p.y == float(n))
            rim.insert(v);
    }
    check(rim.size() == 4 * n, "A locked border vertex moved");
}

// A slanted sheet with a square window and a square corner section. Float
// rounding makes its straight lines slightly uneven. Every outline, window and
// section corner must survive, and window vertices stay unused.
void checkOutlines() {
    constexpr unsigned n = 40;
    auto source = plate(n);
    const glm::mat3 turn(glm::rotate(glm::mat4(1), .7f, glm::normalize(glm::vec3(1, 2, 3))));
    for (auto& v : source.vertices) {
        v.position = turn * v.position;
        v.normal = turn * v.normal;
        v.tangent = glm::vec4(turn * glm::vec3(v.tangent), v.tangent.w);
    }
    std::array<std::vector<std::uint32_t>, 2> parts;
    for (unsigned y = 0; y < n; ++y)
        for (unsigned x = 0; x < n; ++x) {
            if (x >= 16 && x < 24 && y >= 16 && y < 24)
                continue;
            const auto cell = source.indices.begin() + 6 * (y * n + x);
            auto& part = parts[x < 12 && y < 12 ? 0 : 1];
            part.insert(part.end(), cell, cell + 6);
        }
    const std::array counts{static_cast<std::uint32_t>(parts[0].size()),
                            static_cast<std::uint32_t>(parts[1].size())};
    source.indices = parts[0];
    source.indices.insert(source.indices.end(), parts[1].begin(), parts[1].end());
    const std::array expected{12. * 12, 40. * 40 - 8 * 8 - 12 * 12};

    const auto chain =
        generateLods(source, counts, {.levels = 3, .ratio = .5f, .minTriangles = 8, .maxError = .01f});
    check(chain.levels.size() == 3 && chain.stop == LodStop::levels, "A slanted sheet did not simplify");
    const auto normal = glm::dvec3(turn[2]);
    for (std::size_t l = 0; l < chain.levels.size(); ++l) {
        const auto index = indicesOf(chain, l);
        std::size_t i = 0;
        for (std::size_t s = 0; s < 2; ++s) {
            double area = 0;
            for (const auto end = i + chain.sections[2 * l + s]; i < end; i += 3) {
                const auto a = glm::dvec3(chain.geometry.vertices[index[i]].position);
                const auto b = glm::dvec3(chain.geometry.vertices[index[i + 1]].position);
                const auto c = glm::dvec3(chain.geometry.vertices[index[i + 2]].position);
                const auto twice = glm::dot(glm::cross(b - a, c - a), normal);
                check(twice > 1e-4, "A slanted face flipped or became a needle");
                area += twice * .5;
            }
            check(std::abs(area - expected[s]) < 1e-3 * expected[s], "A window or section corner was cut");
        }
        check(chain.levels[l].error < 1e-4f, "A slanted sheet reported a deviation");
    }
}

void checkTargets() {
    // A mild ratio asks for less than the 10% progress rule.
    const auto mild = generateLods(plate(8), {}, {.levels = 2, .ratio = .95f, .minTriangles = 8});
    check(mild.levels.size() == 2 && mild.levels[1].triangles <= 121, "A mild ratio was rejected");

    // An interior collapse removes two triangles and must not overshoot.
    const auto bounded = generateLods(plate(40), {}, {.levels = 8, .ratio = .05f, .minTriangles = 201});
    check(bounded.levels.size() > 1, "A low ratio did not simplify");
    for (const auto& level : bounded.levels)
        check(level.triangles >= 201, "A level fell below minTriangles");
}

void checkBall() {
    const auto source = ball(24, 48);
    const auto chain = ballChain(), again = ballChain();
    check(chain.levels.size() >= 3 && chain.sectionCount == 2 &&
              chain.sections.size() == 2 * chain.levels.size(),
          "A closed mesh with a seam did not simplify");
    check(chain.geometry.indices == again.geometry.indices, "LOD generation is not deterministic");
    check(std::ranges::equal(indicesOf(chain, 0), source.indices) &&
              chain.geometry.vertices.size() == source.vertices.size() &&
              std::memcmp(chain.geometry.vertices.data(), source.vertices.data(),
                          source.vertices.size() * sizeof(Vertex)) == 0,
          "The original level changed");

    const auto& vertices = chain.geometry.vertices;
    const auto uvArea = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        const auto e = vertices[b].uv - vertices[a].uv, f = vertices[c].uv - vertices[a].uv;
        return e.x * f.y - e.y * f.x;
    };
    const bool positive = uvArea(source.indices[0], source.indices[1], source.indices[2]) > 0;
    const std::set<std::uint32_t> owned[] = {
        {source.indices.begin(), source.indices.begin() + chain.sections[0]},
        {source.indices.begin() + chain.sections[0], source.indices.end()}};
    for (std::size_t l = 0; l < chain.levels.size(); ++l) {
        const auto& level = chain.levels[l];
        const auto index = indicesOf(chain, l);
        check(level.indexCount == 3 * level.triangles &&
                  chain.sections[2 * l] + chain.sections[2 * l + 1] == level.indexCount &&
                  chain.sections[2 * l] && chain.sections[2 * l + 1],
              "A material section disappeared");
        if (l)
            check(level.triangles < chain.levels[l - 1].triangles &&
                      level.error >= chain.levels[l - 1].error && level.error > 0 &&
                      level.error <= .05f * chain.radius * 1.0001f,
                  "Levels must shrink within the error limit");
        std::set<std::uint32_t> live(index.begin(), index.end());
        for (std::size_t i = 0; i < index.size(); i += 3) {
            const auto a = index[i], b = index[i + 1], c = index[i + 2];
            const auto u = glm::vec3(vertices[a].uv.x, vertices[b].uv.x, vertices[c].uv.x);
            check((uvArea(a, b, c) > 0) == positive, "A UV triangle folded");
            check(std::max({u.x, u.y, u.z}) - std::min({u.x, u.y, u.z}) < .75f,
                  "A triangle crossed the UV seam");
            const auto& allowed = owned[i < chain.sections[2 * l] ? 0 : 1];
            check(allowed.contains(a) && allowed.contains(b) && allowed.contains(c),
                  "A section borrowed a foreign vertex");
        }
        for (std::uint32_t v = 0; v < vertices.size(); ++v) {
            check(live.contains(level.remap[v]), "A remap target is not drawn");
            // The reported error must cover an independent exhaustive search.
            auto best = std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; l && i < index.size(); i += 3)
                best = std::min(best, lod_detail::distance(vertices[v].position, vertices[index[i]].position,
                                                           vertices[index[i + 1]].position,
                                                           vertices[index[i + 2]].position));
            check(!l || best <= double(level.error) + 1e-6, "The reported error misses a vertex");
        }
    }
}

void checkFallbacks() {
    // Separate triangles have nothing to merge. None may be dropped.
    std::vector<glm::vec3> loose;
    for (int i = 0; i < 100; ++i)
        for (auto p : {glm::vec3(0, 0, 0), glm::vec3(1, 0, 0), glm::vec3(0, 1, 0)})
            loose.push_back(p + glm::vec3(2.f * float(i), 0, 0));
    const auto soup = generateLods(triangles(loose), {}, {.minTriangles = 1, .maxError = .5f});
    check(soup.levels.size() == 1 && soup.stop == LodStop::noProgress && soup.geometry.indices.size() == 300,
          "Disconnected triangles must keep the original");

    const glm::vec3 corners[] = {{1, 1, 1}, {-1, -1, 1}, {-1, 1, -1}, {1, -1, -1}};
    const std::uint32_t faces[] = {0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3};
    const auto tetra = generateLods(triangles(corners, faces), {}, {.minTriangles = 1, .maxError = 1});
    check(tetra.levels.size() == 1, "A tetrahedron collapsed into coincident faces");

    const auto small = generateLods(plate(2));
    check(small.levels.size() == 1 && small.stop == LodStop::minimum, "A small mesh must keep the original");

    const auto tight = generateLods(ball(24, 48), {}, {.minTriangles = 8, .maxError = 1e-6f});
    check(tight.levels.size() == 1 && tight.stop == LodStop::errorLimit, "An exceeded error limit must stop");

    auto broken = plate(8);
    broken.vertices[3].position.x = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { (void)generateLods(broken); }, "A NaN position was accepted");
    broken = plate(8);
    broken.indices[5] = 1'000'000;
    rejects([&] { (void)generateLods(broken); }, "An out-of-range index was accepted");
    rejects([] { (void)generateLods(plate(8), std::array{3u}); }, "Incomplete sections were accepted");
    rejects([] { (void)generateLods({}); }, "An empty mesh was accepted");
    for (const auto& bad :
         {LodSettings{.levels = 0}, LodSettings{.levels = 9}, LodSettings{.ratio = 1},
          LodSettings{.minTriangles = 0}, LodSettings{.maxError = 0},
          LodSettings{.maxError = std::numeric_limits<float>::quiet_NaN()}, LodSettings{.maxFaceTurn = 4}})
        rejects([&] { (void)generateLods(plate(8), {}, bad); }, "Invalid LOD settings were accepted");
}

// A wavy sheet with a few thin needles. Their area is small, so the averaged collapse cost hides a large
// displacement of the tips. The failing places must be preserved and the rest must still reach the
// target.
void checkStrays() {
    constexpr unsigned n = 60;
    std::vector<glm::vec3> p;
    std::vector<std::uint32_t> tips;
    auto source = plate(n);
    for (const auto& v : source.vertices) {
        const auto x = unsigned(v.position.x), y = unsigned(v.position.y);
        const bool tip = x % 20 == 10 && y % 20 == 10;
        if (tip)
            tips.push_back(std::uint32_t(p.size()));
        p.emplace_back(v.position.x, v.position.y,
                       tip ? 4.f : .6f * std::sin(v.position.x * .3f) * std::cos(v.position.y * .2f));
    }
    const LodSettings settings{.levels = 3, .ratio = .4f, .minTriangles = 16, .maxError = .002f, .maxFaceTurn = 2.5f};
    const auto chain = generateLods(triangles(p, source.indices), {}, settings);
    check(chain.levels.size() == 3 && chain.levels[2].triangles <= 1152 && chain.stop == LodStop::levels,
          "A few difficult places held back the whole mesh");
    for (std::size_t l = 1; l < chain.levels.size(); ++l) {
        const auto index = indicesOf(chain, l);
        const std::set<std::uint32_t> live(index.begin(), index.end());
        check(chain.levels[l].error <= settings.maxError * chain.radius * 1.0001f, "A level passed its error limit");
        for (auto tip : tips)
            check(live.contains(tip), "A needle lost its tip");
    }
}

struct Stage {
    Scene scene;
    std::uint32_t node = 0, plain = 0;
};

// One LOD ball and one ordinary plate that no chain controls.
Stage stage(const LodChain& chain) {
    MeshBuilder b;
    const auto red = b.material({.name = "red"}), blue = b.material({.name = "blue"});
    const auto shape = b.geometry(chain.geometry, chain.sections);
    Stage out;
    out.node = b.mesh(shape, lodMaterials(chain, std::array{red, blue})).index();
    out.plain = b.mesh(plate(1), red, glm::translate(glm::mat4(1), glm::vec3(0, 0, -2))).index();
    out.scene = b.finish();
    return out;
}

Perspective from(float distance) {
    return {{0, 0, distance}, {0, 0, -1}, 1.f, 4.f / 3, .1f, 5000.f};
}

void checkSelection(const LodChain& chain) {
    const auto host = stage(chain);
    LodSet lods(host.scene);
    const auto group = lods.add(host.node, chain);
    const auto last = static_cast<std::uint32_t>(chain.levels.size()) - 1;
    const LodSelection rule{.pixelError = 1, .hysteresis = .25f};

    // Cross every boundary in both directions with one persistent view.
    LodView view(rule);
    std::vector<float> distances;
    for (float d = 1.2f; d < 2000; d *= 1.03f)
        distances.push_back(d);
    std::vector<std::uint32_t> away, back(distances.size());
    for (auto d : distances) {
        view.update(lods, from(d), 800, 600);
        check(view.pixels(group) <= rule.pixelError, "The selected level exceeds the pixel budget");
        check(away.empty() || view.level(group) >= away.back(), "Moving away refined a level");
        away.push_back(view.level(group));
    }
    for (auto i = distances.size(); i-- > 0;) {
        view.update(lods, from(distances[i]), 800, 600);
        check(view.pixels(group) <= rule.pixelError, "The returning level exceeds the pixel budget");
        back[i] = view.level(group);
        check(back[i] >= away[i] && (i + 1 == distances.size() || back[i] <= back[i + 1]),
              "Approaching must refine no earlier than the band allows");
    }
    check(away.front() == 0 && back.front() == 0 && away.back() == last && back.back() == last,
          "The sweep missed the finest or coarsest level");
    check(away != back, "Hysteresis has no effect");

    // A camera that shakes around a switch must not flicker.
    const auto at =
        static_cast<std::size_t>(std::ranges::find_if(away, [](auto l) { return l > 0; }) - away.begin());
    LodView shaking(rule);
    for (std::size_t i = 0; i <= at; ++i)
        shaking.update(lods, from(distances[i]), 800, 600);
    shaking.update(lods, from(distances[at] * 1.01f), 800, 600);
    for (int i = 0; i < 20; ++i) {
        shaking.update(lods, from(distances[at] * (i % 2 ? 1.01f : .99f)), 800, 600);
        check(shaking.stats().switches == 0, "A small camera shake flickered between levels");
    }

    // The bounding sphere crosses the eye plane. Even a loose budget stays fine.
    LodView loose(LodSelection{.pixelError = 10000});
    loose.update(lods, from(.5f), 800, 600);
    check(loose.level(group) == 0, "An enclosing camera must select the finest level");
    loose.update(lods, from(-500), 800, 600);
    check(loose.level(group) == last, "A distant object behind the camera must stay coarse");

    // The off path and forced levels.
    LodView off(LodSelection{.maxLevel = 0});
    off.update(lods, from(1000), 800, 600);
    check(off.level(group) == 0 && off.stats().triangles == chain.levels[0].triangles,
          "Disabling LOD must select the original");

    // Parallel projection has no distance falloff, only scale.
    const auto parallel = [&](float distance, float half) {
        LodView v(rule);
        const auto c = from(distance);
        v.update(lods, glm::orthoRH_ZO(-half * 4 / 3, half * 4 / 3, -half, half, .1f, 5000.f) * c.view(),
                 {800, 600});
        return v.level(group);
    };
    check(parallel(10, 1.5f) == parallel(1000, 1.5f), "Orthographic selection depends on distance");
    check(parallel(10, 1.5f) < parallel(10, 2000) && parallel(10, 2000) == last,
          "Orthographic selection ignores scale");

    rejects([] { LodView bad(LodSelection{.pixelError = 0}); }, "A zero pixel budget was accepted");
    rejects([] { LodView bad(LodSelection{.hysteresis = 1}); }, "Full hysteresis was accepted");
    rejects([&] { view.update(lods, from(5), 0, 600); }, "An empty viewport was accepted");
    rejects(
        [&] {
            view.update(lods, glm::mat4(std::numeric_limits<float>::quiet_NaN()), {800, 600});
        },
        "A NaN projection was accepted");
}

// Runs only when Perspective offers an orthographic height.
template <class Camera> void checkOrthoCamera(const LodChain& chain) {
    if constexpr (requires(Camera c) { c.orthoHeight = 6.f; }) {
        const auto host = stage(chain);
        LodSet lods(host.scene);
        const auto group = lods.add(host.node, chain);
        const auto level = [&](float distance, float height) {
            Camera c = from(distance);
            c.orthoHeight = height;
            LodView v;
            v.update(lods, c, 800, 600);
            return v.level(group);
        };
        check(level(10, 3) == level(1000, 3) && level(10, 3) < level(10, 4000),
              "Perspective::orthoHeight must select by scale alone");
    }
}

struct Moving : ScenePolicy {
    glm::mat4 pose{1};
    unsigned begins = 0;
    void begin(const FrameView&, const Frustum&) { ++begins; }
    const glm::mat4& world(const Scene&, unsigned) const { return pose; }
    void configure(unsigned, const Material&, DrawStyle& style) const { style.detail.x = 7; }
};

void checkViews(const LodChain& chain) {
    const auto host = stage(chain);
    LodSet lods(host.scene);
    const auto group = lods.add(host.node, chain);
    const auto input = [](float distance) {
        return ViewInput{.camera = from(distance), .width = 800, .height = 600};
    };
    const auto drawn = [&](const std::vector<unsigned>& ids, const LodView& view) {
        unsigned parts = 0;
        for (auto id : ids)
            if (lods.group(id) == group) {
                check(lods.level(id) == view.level(group), "An unselected level was submitted");
                ++parts;
            }
        return parts;
    };
    const ShadowView sun{glm::orthoRH_ZO(-5.f, 5.f, -5.f, 5.f, .1f, 20.f) *
                         glm::lookAtRH(glm::vec3(0, 8, .1f), glm::vec3(0), glm::vec3(0, 1, 0))};
    Renderer<1> nearRenderer(host.scene), farRenderer(host.scene);
    LodView nearView, farView;
    std::uint32_t settled = 0;
    for (int frame = 0; frame < 3; ++frame) {
        const auto& close = nearRenderer.prepare(input(3.5f), {sun}, LodPolicy(lods, nearView));
        check(drawn(close.opaque, nearView) == 2 && drawn(close.shadows[0], nearView) == 2 &&
                  close.opaque.size() == 3,
              "The near view must draw one level with both materials and the plain mesh");
        const auto& distant = farRenderer.prepare(input(400), {sun}, LodPolicy(lods, farView));
        check(drawn(distant.opaque, farView) == 2 && distant.opaque.size() == 3,
              "The far view lost a section");
        check(farView.level(group) > nearView.level(group), "Independent views must select independently");
        check(frame == 0 || nearView.level(group) == settled, "Another view changed this selection");
        settled = nearView.level(group);
        for (const auto& instance : close.instances)
            check(instance.world[3].w == 1, "A hidden level lost its instance data");
    }
    check(farView.stats().triangles == chain.levels[farView.level(group)].triangles,
          "Triangle counts disagree");

    // An inner policy moves the object away. Selection follows its transform.
    Moving inner;
    inner.pose = glm::translate(glm::mat4(1), glm::vec3(0, 0, -400));
    LodView movedView;
    Renderer<> renderer(host.scene);
    LodPolicy policy(lods, movedView, inner);
    const auto& moved = renderer.prepare(input(3.5f), {}, policy);
    check(inner.begins == 1 && moved.instances[0].detail.x == 7 && moved.instances[0].world == inner.pose,
          "The wrapped policy was not applied");
    check(movedView.level(group) == farView.level(group), "Selection ignored the wrapped transform");
}

template <class P>
concept TracksHistory = requires(P& policy, const Scene& scene) { policy.history(scene, 0u); };

struct MutableHistory : ScenePolicy {
    std::uint64_t history(const Scene&, unsigned) { return 7; }
};

// LOD over weather over gameplay. A respawn restarts only its own draws.
void checkHistory(const LodChain& chain) {
    using Weather = weather::Policy<game::Policy>;
    static_assert(!TracksHistory<LodPolicy<>> && !TracksHistory<LodPolicy<Moving&>> &&
                  !TracksHistory<LodPolicy<weather::Policy<>>>);
    static_assert(TracksHistory<LodPolicy<Weather>> && TracksHistory<LodPolicy<const Weather&>>);
    static_assert(!TracksHistory<LodPolicy<const MutableHistory&>>);

    auto host = stage(chain);
    LodSet lods(host.scene);
    const auto group = lods.add(host.node, chain);
    LodView view;
    MutableHistory counter;
    check(LodPolicy<MutableHistory&>(lods, view, counter).history(host.scene, 0) == 7,
          "Borrowed policy history");

    // One slot, so a respawn always reuses it.
    game::World world(host.scene);
    const auto pool = world.pool(std::array{host.node});
    const auto at = [](float x) { return glm::translate(glm::mat4(1), glm::vec3(x, 0, 0)); };
    const auto first = world.spawn(pool, at(-1));
    world.update();
    weather::Fog fog;
    fog.density = .01f;
    LodPolicy<Weather> policy(lods, view, Weather(host.scene, world.policy(1), &fog, nullptr));
    Renderer<> renderer(host.scene);
    const ViewInput input{.camera = from(6), .width = 800, .height = 600};
    const auto expect = [&](const glm::mat4& previous, const glm::mat4& current, const char* message) {
        const auto& frame = renderer.prepare(input, {}, policy);
        check(!frame.view.reset, "An actor change reset the whole view");
        for (unsigned id = 0; id < host.scene.draws.size(); ++id)
            if (lods.group(id) == group)
                check(frame.instances[id].previous == previous && frame.instances[id].world == current,
                      message);
    };
    (void)renderer.prepare(input, {}, policy);

    world.destroy(first);
    const auto second = world.spawn(pool, at(1));
    world.update();
    expect(at(1), at(1), "Stacked policies lost the respawn history reset");
    world.move(second, at(1.1f));
    world.update();
    expect(at(1), at(1.1f), "Stacked policies did not resume motion history");
}

void checkRegistration(const LodChain& chain) {
    auto host = stage(chain);
    LodSet lods(host.scene);
    rejects([&] { lods.add(99, chain); }, "An unknown node was accepted");
    rejects([&] { lods.add(host.plain, chain); }, "A node without levels was accepted");
    lods.add(host.node, chain);
    rejects([&] { lods.add(host.node, chain); }, "A node was registered twice");
    LodView view;
    host.scene.draws.push_back(host.scene.draws.back());
    rejects([&] { view.update(lods, from(5), 800, 600); }, "A stale LOD set was accepted");

    MeshBuilder b;
    const auto red = b.material({.name = "red"});
    rejects([&] { (void)lodMaterials(chain, red); }, "A missing section material was accepted");
    const auto merged = b.mesh(b.geometry(chain.geometry, chain.sections), red).index();
    const auto scene = b.finish();
    LodSet wrong(scene);
    rejects([&] { wrong.add(merged, chain); }, "All levels in one draw were accepted");
}
} // namespace

int main() try {
    checkPlate();
    checkOutlines();
    checkTargets();
    checkBall();
    checkFallbacks();
    checkStrays();
    const auto chain = ballChain();
    checkSelection(chain);
    checkOrthoCamera<Perspective>(chain);
    checkViews(chain);
    checkHistory(chain);
    checkRegistration(chain);
    std::cout << "LOD levels";
    for (const auto& l : chain.levels)
        std::cout << ' ' << l.triangles << '@' << l.error;
    std::cout << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
