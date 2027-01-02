#include "scene-fx.hpp"
#include <raysynapse/render/bindings.hpp>
#include <raysynapse/render/renderer.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cstring>
#include <iostream>
#include <limits>

namespace {
void check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

void reject(auto call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Expected invalid scene effect input to fail");
}

void run() {
    using namespace raysynapse::render;
    const glm::vec3 center{-2.914f, .234f, 1.5885f}, volume = center + glm::vec3{0, .5f, 1.f};
    const glm::vec3 eye = center + glm::vec3{0, 0, 3.5f}, forward{0, 0, -1};
    Scene scene;
    scene.nodes.push_back({"Case", -1, glm::translate(glm::mat4{1}, center)});
    scene.materials.push_back({"Leather"});
    scene.draws.push_back({0, 0, 0, 6, {-.31f, -.2f, 0}, {.31f, .2f, 0}});
    for (glm::vec2 p : {glm::vec2{-.31f, -.2f}, {.31f, -.2f}, {.31f, .2f}, {-.31f, .2f}})
        scene.vertices.push_back({{p, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, glm::vec4{1}});
    scene.indices = {0, 1, 2, 0, 2, 3};
    scene.updateWorld();
    model_viewer::SceneEffects fx;
    fx.update(scene, eye, forward, 0);
    reject([&] { fx.prepare(scene, center + glm::vec3{0, 0, .005f}, volume); });
    check(scene.vertices.size() == 4 && scene.textures.empty() && scene.draws.size() == 1 &&
              !scene.deform.revision,
          "Off path or failed projection changed scene");
    auto varnished = scene;
    model_viewer::SceneEffects{}.prepare(varnished, center, volume, true);
    fx.prepare(scene, center, volume);
    reject([&] { fx.prepare(scene, center, volume); });
    check(scene.draws.size() == 3 && scene.deform.firstDraw == 2 && scene.materials[1].metallic > 0 &&
              scene.materials[2].blend,
          "Expected opaque plate and dynamic alpha draw");
    const auto& tag = scene.draws.at(1);
    check(glm::length(tag.maximum - tag.minimum - glm::vec3{.17f, .09f, 0}) < 1e-5f &&
              std::abs(tag.maximum.z - center.z - .0006f) < 1e-5f,
          "Plate size or surface offset changed");
    for (std::size_t k = 4; k < scene.deform.firstVertex; ++k) {
        const auto& v = scene.vertices[k];
        check(std::abs(v.uv.y - (.5f - (v.position.y - center.y) / .09f)) < 1e-5f, "Top-left image flipped");
    }
    check(scene.textures.size() == 2 && scene.textures[0].levels == 10 && scene.textures[1].levels == 6 &&
              scene.textures[0].bytes.size() == 699052 && scene.textures[1].bytes.size() == 5460,
          "Incomplete mip chain");
    check(scene.textures[1].bytes[3] == 0 && scene.textures[1].bytes[4 * (32 * 16 + 16) + 3] > 250,
          "Visible sprite corners or hollow centre");
    check(scene.materials[1].orm == -1 && varnished.materials[1].orm == 2 && varnished.textures.size() == 3 &&
              varnished.textures[0].bytes == scene.textures[0].bytes &&
              varnished.textures[1].bytes == scene.textures[1].bytes,
          "Varnish displaced or changed the original textures");
    const auto& orm = varnished.textures[2];
    check(orm.format == Format::rgba8 && orm.width == 512 && orm.height == 256 && orm.levels == 10 &&
              orm.bytes.size() == scene.textures[0].bytes.size(),
          "Expected a matching linear ORM mip chain");
    const auto g = [&](unsigned x, unsigned y) { return orm.bytes[4 * (512 * y + x) + 1]; };
    check(g(100, 128) == 153 && g(300, 60) == 153 && g(194, 60) == 204,
          "Missing gloss on stripe, 7 or half-covered edge of 0");
    check(g(58, 128) == 255 && g(58, 134) == 255 && g(218, 128) == 255,
          "Varnish leaked onto screw slot, brass or the inside of 0");
    for (std::size_t k = 0; k < orm.bytes.size(); k += 4)
        check(orm.bytes[k] == 255 && orm.bytes[k + 2] == 255 && orm.bytes[k + 3] == 255,
              "Varnish changed another channel");
    const auto bindings = bindMaterials(scene);
    check(bindings[1][0] == 0 && bindings[2][0] == 1, "Material bindings lost");
    Renderer<> renderer(scene);
    fx.update(scene, eye, forward, 0);
    const auto& frame = renderer.prepare({.camera = {eye, forward, glm::radians(55.f), 16.f / 9.f, .1f, 50.f},
                                          .width = 1280,
                                          .height = 720,
                                          .time = 0});
    check(frame.opaque.size() == 2 && frame.transparent.size() == 1, "Effects missing from rendered frame");
    const auto baseline = scene.vertices;
    const auto indices = scene.indices;
    const auto revision = scene.deform.revision;
    for (unsigned frameId = 1; frameId <= 480; ++frameId) {
        const glm::vec3 direction = frameId % 2 ? forward : -forward;
        fx.update(scene, eye, direction, float(frameId) / 60);
        float previous = std::numeric_limits<float>::max();
        for (std::size_t k = scene.deform.firstVertex; k < scene.vertices.size(); ++k) {
            const auto& v = scene.vertices[k];
            const float depth = glm::dot(v.position - eye, direction);
            check(depth <= previous + 1e-5f, "Particles rendered out of order");
            previous = depth;
            check(glm::all(glm::lessThanEqual(glm::abs(v.position - volume), glm::vec3{2, 1.3f, .75f})),
                  "Mote escaped the culling volume");
        }
    }
    const auto restored = [&] {
        return !std::memcmp(baseline.data(), scene.vertices.data(), sizeof(Vertex) * baseline.size());
    };
    check(!restored() && scene.indices == indices && scene.deform.revision == revision + 480 &&
              scene.vertices.size() == baseline.size(),
          "Dynamic geometry missing, topology changed or revision stale");
    fx.update(scene, eye, forward, 0);
    reject([&] { fx.update(scene, eye, forward, -1); });
    check(restored() && scene.deform.revision == revision + 481, "Reversal did not restore exact geometry");
}

void addTri(raysynapse::render::Scene& s, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 n = {0, 0, 1}) {
    const auto base = static_cast<std::uint32_t>(s.vertices.size());
    for (glm::vec3 p : {a, b, c})
        s.vertices.push_back({p, n, {0, 0}, {1, 0, 0, 1}, glm::vec4{1}});
    s.indices.insert(s.indices.end(), {base, base + 1, base + 2});
}

void addQuad(raysynapse::render::Scene& s, glm::vec2 lo, glm::vec2 hi, float z = 0.f, bool flip = false) {
    const glm::vec3 a{lo.x, lo.y, z}, b{hi.x, lo.y, z}, c{hi.x, hi.y, z}, d{lo.x, hi.y, z}, n{0, 0, flip ? -1.f : 1.f};
    addTri(s, a, flip ? c : b, flip ? b : c, n);
    addTri(s, a, flip ? d : c, flip ? c : d, n);
}

void addDraw(raysynapse::render::Scene& s, std::uint32_t first) {
    glm::vec3 lo{std::numeric_limits<float>::max()}, hi{std::numeric_limits<float>::lowest()};
    for (std::size_t k = first; k < s.indices.size(); ++k) {
        lo = (glm::min)(lo, s.vertices[s.indices[k]].position);
        hi = (glm::max)(hi, s.vertices[s.indices[k]].position);
    }
    s.draws.push_back({0, 0, first, static_cast<std::uint32_t>(s.indices.size() - first), lo, hi});
    s.updateWorld();
}

void testPlateValidation() {
    const glm::vec3 center{-2.914f, .234f, 1.5885f}, volume = center + glm::vec3{0, .5f, 1.f};
    const auto makeScene = [&](auto build) {
        raysynapse::render::Scene s;
        s.nodes.push_back({"Case", -1, glm::translate(glm::mat4{1}, center)});
        s.materials.push_back({"Leather"});
        build(s);
        addDraw(s, 0);
        return s;
    };
    const auto rejectSame = [&](raysynapse::render::Scene& s, model_viewer::SceneEffects& fx, const char* msg) {
        const auto nv = s.vertices.size(), ni = s.indices.size(), nd = s.draws.size();
        reject([&] { fx.prepare(s, center, volume); });
        check(s.vertices.size() == nv && s.indices.size() == ni && s.draws.size() == nd &&
                  s.nodes.size() == 1 && s.materials.size() == 1 && s.textures.empty() && !s.deform.revision,
              msg);
    };
    const auto expectBad = [&](auto build, const char* msg) {
        auto s = makeScene(build);
        model_viewer::SceneEffects fx;
        rejectSame(s, fx, msg);
    };
    // Duplicate halves sum to full area while leaving half missing; retry on the same effects after adding a valid plate.
    auto dup = makeScene([](auto& sc) {
        addQuad(sc, {-.085f, -.045f}, {0.f, .045f}, 0.f);
        addQuad(sc, {-.085f, -.045f}, {0.f, .045f}, .0005f);
    });
    model_viewer::SceneEffects dupFx;
    rejectSame(dup, dupFx, "Duplicate halves mutated scene");
    const auto retryFirst = static_cast<std::uint32_t>(dup.indices.size());
    addQuad(dup, {-.085f, -.045f}, {.085f, .045f});
    addDraw(dup, retryFirst);
    dupFx.prepare(dup, center, volume);
    check(dup.draws.size() == 4 && dup.deform.firstDraw == 3 &&
              glm::length(dup.draws[2].maximum - dup.draws[2].minimum - glm::vec3{.17f, .09f, 0}) < 1e-5f,
          "Retry after rejection failed");

    // Coplanar split seam with diagonal edge and T-junction.
    auto split = makeScene([](auto& sc) {
        const glm::vec3 p[]{{-.085f, -.045f, 0}, {-.02f, -.045f, 0}, {.02f, .045f, 0}, {-.085f, .045f, 0},
                            {.085f, -.045f, 0},  {.085f, 0.f, 0},    {.085f, .045f, 0}, {0.f, 0.f, 0}};
        const int tris[][3]{{0, 1, 2}, {0, 2, 3}, {1, 4, 5}, {1, 5, 7}, {7, 5, 6}, {7, 6, 2}};
        for (const auto& t : tris)
            addTri(sc, p[t[0]], p[t[1]], p[t[2]]);
    });
    model_viewer::SceneEffects{}.prepare(split, center, volume);
    check(split.draws.size() == 3 && split.deform.firstDraw == 2 &&
              glm::length(split.draws[1].maximum - split.draws[1].minimum - glm::vec3{.17f, .09f, 0}) < 1e-5f,
          "Coplanar split seam rejected");

    expectBad([](auto& sc) { addQuad(sc, {-.085f, -.045f}, {.084f, .045f}); }, "Missing piece mutated scene");
    expectBad([](auto& sc) { addQuad(sc, {-.085f, -.045f}, {.085f, .045f}, 0.f, true); }, "Wrong winding mutated scene");
    expectBad([](auto& sc) { // Positive overlap sliver exactly masking an equal missing gap.
        addQuad(sc, {-.085f, -.045f}, {.001f, .045f});
        addQuad(sc, {-.001f, -.045f}, {.083f, .045f});
    }, "Overlap masking gap mutated scene");
    expectBad([](auto& sc) { // Excessive fragmentation beyond the 256-triangle plate limit.
        for (unsigned x = 0; x < 129; ++x)
            addQuad(sc, {-.085f + .17f * float(x) / 129.f, -.045f}, {-.085f + .17f * float(x + 1) / 129.f, .045f});
    }, "Oversized plate mutated scene");

    expectBad([](auto& sc) { // Adjacent in UV, separated by a 2 mm step.
        addQuad(sc, {-.085f, -.045f}, {0.f, .045f});
        addQuad(sc, {0.f, -.045f}, {.085f, .045f}, .002f);
    }, "Stepped receiver mutated scene");
}
} // namespace

int main() {
    try {
        run();
        testPlateValidation();
        std::cout << "Model viewer scene effects passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
