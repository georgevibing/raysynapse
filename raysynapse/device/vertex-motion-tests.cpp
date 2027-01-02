// CPU checks for host shaders that move vertices: how the previous parameters reach the vertex
// programs (vertex-motion.hpp), which shaders are detected as moving and which combinations
// are refused (transport.hpp), and the bounds padding by Material::displacement.
#include "transport.hpp"
#include "tests/temporary-folder.hpp"
#include "vertex-motion.hpp"
#include "../render/mesh.hpp"
#include "../render/primitives.hpp"
#include "../render/renderer.hpp"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace raysynapse;
using render::Material;

void require(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}

template <class Error, class Run> std::string throws(Run run, const char* message) {
    try {
        run();
    } catch (const Error& error) {
        return error.what();
    }
    throw std::runtime_error(message);
}

// The fourth row of Instance::previous as the vertex programs read it.
glm::vec4 change(const render::Instance& instance) {
    return {instance.previous[0][3], instance.previous[1][3], instance.previous[2][3], instance.previous[3][3] - 1};
}

void motion() {
    gpu::detail::VertexMotion motion;
    render::Instance instance{};
    Material moving{.name = "wave"}, stock{.name = "stock"};
    moving.shader = 1;
    render::DrawStyle style;
    motion.configure({}, 4);
    require(!motion.update(0, moving, style, false, instance) && instance.previous == glm::mat4(0),
            "no moving shader leaves the instance alone");

    motion.configure({0, 1, 2}, 4);
    require(!motion.movesClusters(0) && !motion.movesClusters(1) && motion.movesClusters(2) && !motion.movesClusters(-1) && motion.moves(1),
           "a shader without the cluster programs keeps its detail levels");
    instance.previous = glm::mat4(1);
    style.parameters = {1, 2, 3, 4};
    require(motion.update(2, moving, style, false, instance), "shader 1 moves");
    require(!motion.switched(2, 1) && motion.switched(2, 2) && motion.switched(2, 0),
            "a different vertex function or leaving the moving shader rejects the old surface");
    require(change(instance) == glm::vec4(0), "a first frame has no change");
    style.parameters = {1.5f, 2, 2, 3.75f};
    require(motion.update(2, moving, style, false, instance), "shader 1 still moves");
    require(change(instance) == glm::vec4(.5f, 0, -1, -.25f), "the change since the draw's last frame");
    require(instance.previous[3] == glm::vec4(0, 0, 0, .75f) && instance.previous[0] == glm::vec4(1, 0, 0, .5f),
            "only the fourth row carries the change");
    style.parameters = {9, 9, 9, 9};
    require(motion.update(2, moving, style, true, instance) && change(instance) == glm::vec4(0),
            "a restart or cut stores no change");
    style.parameters = {9, 9, 10, 9};
    (void)motion.update(2, moving, style, false, instance);
    require(change(instance) == glm::vec4(0, 0, 1, 0), "history resumes after a restart");

    // A draw that switches to a stock shader and back starts without history.
    stock.shader = 0;
    require(!motion.update(2, stock, style, false, instance), "shader 0 does not move");
    require(!motion.switched(2, 0) && motion.switched(2, 1), "entering a moving shader needs a new sample");
    style.parameters = {0, 0, 0, 0};
    (void)motion.update(2, moving, style, false, instance);
    require(change(instance) == glm::vec4(0), "switching back starts a new history");
    motion.grow(8);
    require(motion.update(7, moving, style, false, instance) && change(instance) == glm::vec4(0),
            "a draw added by an edit has no history");
}

void detection() {
    const auto dir = gpu::test::temporaryFolder("raysynapse-vertex-motion-tests");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto stage = [&](const std::string& program) { std::ofstream(dir / (program + gpu::detail::programEnding)) << ""; };
    stage("material-wave-scene-vs");
    gpu::Quality quality;
    quality.shaders = {"toon", "wave"};
    require(gpu::detail::movingShaders(dir, quality, true) == std::vector<uint8_t>{0, 1}, "wave moves, toon does not");
    // Clusters have camera programs of their own, and others with baked light.
    for (const char* const program : {"material-wave-cluster-page-vs", "material-wave-cluster-scene-vs", "material-wave-cluster-layer-vs"}) {
        require(gpu::detail::movingShaders(dir, quality, true) == std::vector<uint8_t>{0, 1}, "clusters need every program");
        stage(program);
    }
    require(gpu::detail::movingShaders(dir, quality, true) == std::vector<uint8_t>{0, 2}, "wave moves clusters");
    quality.bakedLight = true;
    for (const char* const program : {"baked-material-wave-cluster-scene-vs", "baked-material-wave-cluster-layer-vs"}) {
        require(gpu::detail::movingShaders(dir, quality, true) == std::vector<uint8_t>{0, 1}, "baked clusters need every program");
        stage(program);
        require(gpu::detail::movingShaders(dir, quality, false) == std::vector<uint8_t>{0, 2}, "without a program for the colours there is none to miss");
    }
    require(gpu::detail::movingShaders(dir, quality, true) == std::vector<uint8_t>{0, 2}, "wave moves clusters with baked light");
    quality.bakedLight = false;
    require(gpu::detail::movingShaders(dir, quality, true) == std::vector<uint8_t>{0, 2}, "wave moves clusters");
    quality.shaders = {"toon"};
    require(gpu::detail::movingShaders(dir, quality, true).empty(), "no moving shader means no motion state");
    quality.computeBend = true;
    require(gpu::detail::movingShaders(dir, quality, true).empty(), "the bend works with surface-only shaders");
    quality.shaders = {"toon", "wave"};
    const auto message = throws<std::invalid_argument>([&] { (void)gpu::detail::movingShaders(dir, quality, true); },
                                                       "computeBend with a moving shader is refused");
    require(message.find("Quality::computeBend") != std::string::npos && message.find("wave") != std::string::npos,
            "the refusal names both settings");
    std::filesystem::remove_all(dir);
}

// The build writes a marker file for a shader that calls behind(), and its surfaces draw after the opaque
// scene.
void looking() {
    const auto dir = gpu::test::temporaryFolder("raysynapse-looking-behind-tests");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "material-water-behind.txt") << "";
    gpu::Quality quality;
    require(gpu::detail::seeingShaders(dir, quality).empty(), "no shaders look behind nothing");
    quality.shaders = {"toon"};
    require(gpu::detail::seeingShaders(dir, quality).empty(), "a shader without the mark costs nothing");
    quality.shaders = {"toon", "water"};
    const auto seeing = gpu::detail::seeingShaders(dir, quality);
    require(seeing == std::vector<uint8_t>{0, 1}, "water looks behind, toon does not");
    require(!gpu::detail::seesBehind(seeing, -1) && !gpu::detail::seesBehind(seeing, 0) &&
                gpu::detail::seesBehind(seeing, 1) && !gpu::detail::seesBehind(seeing, 2),
            "a stock surface and an unknown shader look behind nothing");
    render::Scene scene;
    scene.materials.resize(3);
    scene.materials[1].shader = 0;
    scene.materials[2].shader = 1;
    scene.draws.resize(3);
    for (unsigned i = 0; i < 3; ++i)
        scene.draws[i].material = i;
    const std::vector<unsigned> all{0, 1, 2}, others{0, 1};
    require(gpu::detail::anySeeing(all, scene, seeing), "a view with water needs the copy");
    require(!gpu::detail::anySeeing(others, scene, seeing), "a view without water needs none");
    require(!gpu::detail::anySeeing({}, scene, seeing), "an empty view needs none");
    require(!gpu::detail::anySeeing(all, scene, {}), "a game without such a shader needs none");
    std::filesystem::remove_all(dir);
}

// Shaders staged with LOBES keep the lobes of their materials, through separate programs.
void keeping() {
    const auto dir = gpu::test::temporaryFolder("raysynapse-kept-lobes-tests");
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
#ifdef __EMSCRIPTEN__
    std::ofstream(dir / "material-frost-lobes-scene-ps.wgsl") << "";
#else
    std::ofstream(dir / "material-frost-lobes-scene-ps.dxil") << "";
#endif
    gpu::Quality quality{.photometric = true};
    quality.shaders = {"toon", "frost"};
    require(gpu::detail::lobedShaders(dir, quality).empty(), "without Quality::lobes no shader has any");
    quality.lobes = true;
    const auto hosts = gpu::detail::lobedShaders(dir, quality);
    require(hosts == std::vector<uint8_t>{0, 1}, "frost keeps lobes, toon does not");
    quality.shaders = {"toon"};
    require(gpu::detail::lobedShaders(dir, quality).empty(), "a game whose shaders keep none pays nothing");

    render::Scene scene;
    scene.materials.resize(7);
    for (unsigned i = 1; i < 7; ++i)
        scene.materials[i].shader = std::array{-1, -1, 0, 0, 1, 1, 1}[i]; // Stock, toon, frost.
    for (const unsigned i : {1u, 3u, 5u})
        scene.materials[i].lobes.transmission = 1;
    scene.materials[6].lobes.sheenColour = {.1f, .2f, .3f};
    scene.materials[6].lobes.scatter = 1;
    scene.materials[6].lobes.scatterDistance = {.01f, .02f, .03f};
    scene.draws.resize(9);
    std::vector<unsigned> ids;
    for (unsigned i = 0; i < 9; ++i) {
        scene.draws[i].material = std::array{0u, 1u, 2u, 3u, 4u, 5u, 6u, 6u, 5u}[i];
        ids.push_back(i);
    }
    // Two shaders, so the stock lobe program is 2 and that of frost 4.
    const gpu::detail::LobeRoute route{2, hosts};
    const std::array programs{-1, 2, 0, 0, 1, 4, 4};
    for (unsigned i = 0; i < 7; ++i)
        require(route.program(scene.materials[i]) == programs[i], "each material draws with its program");
    require(route.host(-1) == -1 && route.host(0) == 0 && route.host(2) == -1 && route.host(3) == 0 && route.host(4) == 1,
            "a program knows its host shader");
    require(!route.lobed(-1) && !route.lobed(1) && route.lobed(2) && route.lobed(4), "a program knows whether it has lobes");
    const gpu::detail::LobeRoute off;
    for (const auto& m : scene.materials)
        require(off.program(m) == m.shader && !off.lobed(m.shader), "without lobes every shader draws alone");
    std::vector<std::pair<int, size_t>> runs;
    gpu::detail::splitShaders(ids, scene, true, route, [&](auto part, int program) { runs.push_back({program, part.size()}); });
    require(runs == std::vector<std::pair<int, size_t>>{{-1, 1}, {2, 1}, {0, 2}, {1, 1}, {4, 4}}, "a pass splits where the program changes");
    using gpu::detail::anyTransmissive, gpu::detail::anyScattering;
    require(anyTransmissive(std::span(ids).subspan(1, 1), scene, route) && anyTransmissive(std::span(ids).subspan(5, 1), scene, route) &&
                !anyTransmissive(std::span(ids).subspan(3, 1), scene, route), "glass that draws needs the copy, glass that toon hides does not");
    require(!anyTransmissive(std::span(ids).subspan(5, 1), scene), "without a route a host shader shows no glass");
    require(anyScattering(std::span(ids).subspan(6, 1), scene, route) && !anyScattering(std::span(ids).subspan(6, 1), scene),
            "a host shader gets the softer edge but no blur");

    // The lobes are appended to the existing words, once for each material, and each draw stores its
    // index.
    std::vector<uint32_t> words{1, 2, 3, 4, 5};
    std::vector<render::Instance> instances(9);
    for (auto& instance : instances)
        instance.inverseTranspose = glm::mat3x4(7);
    const auto keeps = [&](const Material& m) { return m.shader >= 0 && route.keeps(m.shader) && m.lobes.active(); };
    const auto begin = gpu::detail::appendLobes(words, scene, instances, keeps);
    require(begin == 5 && words.size() == 5 + 2 * 7, "seven words for each of the two materials");
    const auto place = [&](unsigned id) { return instances[id].inverseTranspose[0][3]; };
    require(place(5) == 5 && place(8) == 5 && place(6) == 12 && place(7) == 12, "draws of one material share them");
    const auto packed = render::lobes::pack(scene.materials[6].lobes);
    require(std::equal(packed.words.begin(), packed.words.end(), words.begin() + 12), "as the stock surface has them");
    for (const unsigned id : {0u, 1u, 2u, 3u, 4u})
        require(place(id) == glm::mat3x4(7)[0][3], "every other draw stays as it is");
    require(words[0] == 1 && words[4] == 5, "the words before them stay");
    require(gpu::detail::appendLobes(words, scene, instances, [](const Material&) { return false; }) == 0, "a view without any appends none");
    words.resize(render::lights::MAX_BYTES / 4 - 3);
    (void)throws<std::length_error>([&] { (void)gpu::detail::appendLobes(words, scene, instances, keeps); }, "too many words are refused");
    std::filesystem::remove_all(dir);
}

// Records the classify inputs the way gpu::Pipeline does.
struct Recorded : render::FramePacket<1> {
    gpu::detail::VertexMotion motion;
    std::vector<float> padding;
    std::vector<uint8_t> moves;
    void classify(unsigned id, bool, const Material& material, const render::DrawStyle& style, bool restart) {
        padding[id] = style.padding;
        moves[id] = motion.update(id, material, style, restart, instances[id]);
    }
};

// Tracks which materials keep their lobes, as the packet of gpu::Pipeline does.
struct Glassy : Recorded {
    bool keeps = true;
    [[nodiscard]] bool keepsLobes(const Material& m) const { return keeps && m.shader >= 0 && m.lobes.active(); }
};

// Clear glass casts no shadow. The shadow program of a host shader cannot know, so the renderer leaves it out.
void clearing() {
    render::MeshBuilder b;
    const auto cube = b.geometry(render::box(1, 1, 1));
    const auto put = [&](float transmission, float metallic, int shader) {
        Material m{.name = "glass", .metallic = metallic, .shader = shader};
        m.lobes.transmission = transmission;
        (void)b.mesh(cube, b.material(m));
    };
    put(1, 0, 0);
    put(.4f, 0, 0);
    put(1, 1, 0);
    put(1, 0, -1); // The stock shadow programs handle this themselves.
    auto scene = b.finish();
    const render::ViewInput view{.camera = {{0, 0, 10}, {0, 0, -1}, 1, 1, .1f, 50}, .width = 64, .height = 64};
    const render::ShadowView sun{glm::orthoRH_ZO(-7.f, 7.f, -7.f, 7.f, .1f, 50.f) *
                                 glm::lookAtRH(glm::vec3(0, 0, 20), glm::vec3(0), glm::vec3(0, 1, 0))};
    render::Renderer<1, Glassy> renderer(scene);
    renderer.output().padding.assign(4, 0);
    renderer.output().moves.assign(4, 0);
    require(std::ranges::equal(renderer.prepare(view, {sun}).shadows[0], std::array{1u, 2u, 3u}), "clear glass of a host shader casts no shadow");
    renderer.output().keeps = false;
    require(renderer.prepare(view, {sun}).shadows[0].size() == 4, "without its lobes it is a solid surface");
}

// A thin plate whose world bounds start 0.1 m outside the right edge of the view and of the
// sun's box, under a uniform scale of 0.1, 1 and 10 and a non-uniform one. A mesh-space reach
// that becomes 0.2 m in the world keeps it as a draw and as a caster. 0.02 m does not.
void padding() {
    const auto scene = [](glm::vec3 scale, float displacement) {
        render::MeshBuilder b;
        auto m = b.material({.name = "plate", .displacement = displacement});
        auto box = b.geometry(render::box(1 / scale.x, 1 / scale.y, .02f / scale.z));
        (void)b.mesh(box, m, glm::scale(glm::translate(glm::mat4(1), {7.6f, 0, 0}), scale));
        return b.finish();
    };
    // 90 degree view from z = 7: half width 7 at z = 0. The plate starts at x = 7.1.
    const render::ViewInput view{.camera = {{0, 0, 7}, {0, 0, -1}, 1.5707964f, 1.f, .1f, 100.f},
                                 .width = 64,
                                 .height = 64};
    const render::ShadowView sun{glm::orthoRH_ZO(-7.f, 7.f, -7.f, 7.f, .1f, 50.f) *
                                 glm::lookAtRH(glm::vec3(0, 0, 20), glm::vec3(0), glm::vec3(0, 1, 0))};
    for (const glm::vec3 scale : {glm::vec3(1), glm::vec3(.1f), glm::vec3(10), glm::vec3(.5f, 2, 1)}) {
        const float stretch = std::max({scale.x, scale.y, scale.z});
        for (const float world : {0.f, .02f, .2f}) {
            auto s = scene(scale, world / stretch);
            render::Renderer<1, Recorded> renderer(s);
            renderer.output().padding.assign(1, -1);
            renderer.output().moves.assign(1, 2);
            const auto& frame = renderer.prepare(view, {sun});
            const bool covered = world > .1f;
            require(std::abs(frame.padding[0] - world) <= 1e-5f * (1 + world),
                    "DrawStyle::padding starts at Material::displacement times the largest scale");
            require((frame.opaque.size() == 1) == covered,
                    covered ? "displacement keeps the draw" : "an uncovered draw is culled");
            require((frame.shadows[0].size() == 1) == covered,
                    covered ? "displacement keeps the caster" : "an uncovered caster is culled");
            require(frame.moves[0] == 0, "no motion state without a moving shader");
        }
    }
    // Any mesh-space move of at most d stays inside the padded world box, also under rotation,
    // non-uniform scale and shear.
    std::uint32_t seed = 7;
    const auto next = [&] {
        seed = seed * 1664525u + 1013904223u;
        return float(seed >> 8) / 16777216.f * 2 - 1;
    };
    const glm::vec3 lo(-.5f, -1, -.25f), hi(.5f, 1, .25f);
    for (int t = 0; t < 201; ++t) {
        glm::mat4 world(1);
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 3; ++r)
                world[c][r] = next() * (t % 3 == 0 ? 10.f : t % 3 == 1 ? .1f : 1.f);
        world[3] = glm::vec4(next() * 5, next() * 5, next() * 5, 1);
        if (t == 200) // A shear that carries all three mesh axes mostly onto world x.
            world = glm::mat4(glm::vec4(1, .01f, 0, 0), glm::vec4(1, 0, .01f, 0), glm::vec4(1, 0, 0, 0), world[3]);
        if (std::abs(glm::determinant(glm::mat3(world))) < 1e-6f)
            continue;
        const Material m{.name = "random", .displacement = .3f};
        auto box = render::worldBounds(lo, hi, world);
        box.half += render::displacementPadding(m, world);
        // The largest world move along axis i is d times the length of row i of the matrix, in the
        // direction of that row. Move every corner by exactly that.
        for (int i = 0; i < 3; ++i) {
            const glm::vec3 row(world[0][i], world[1][i], world[2][i]);
            require(render::displacementPadding(m, world) >= m.displacement * glm::length(row) * .9999f,
                    "the padding covers the largest move along each world axis");
            for (int corner = 0; corner < 8; ++corner) {
                const glm::vec3 p(corner & 1 ? hi.x : lo.x, corner & 2 ? hi.y : lo.y, corner & 4 ? hi.z : lo.z);
                const auto moved = glm::vec3(world * glm::vec4(p + glm::normalize(row) * m.displacement, 1));
                require(glm::all(glm::lessThanEqual(glm::abs(moved - box.center), box.half * 1.0001f + 1e-5f)),
                        "the extremal declared move leaves the padded world bounds");
            }
        }
        for (int k = 0; k < 50; ++k) {
            const glm::vec3 p(lo.x + (next() + 1) * .5f * (hi.x - lo.x), lo.y + (next() + 1) * .5f * (hi.y - lo.y),
                              lo.z + (next() + 1) * .5f * (hi.z - lo.z));
            const auto move = glm::normalize(glm::vec3(next(), next(), next())) * m.displacement;
            const auto moved = glm::vec3(world * glm::vec4(p + move, 1));
            require(glm::all(glm::lessThanEqual(glm::abs(moved - box.center), box.half * 1.0001f + 1e-5f)),
                    "a declared move leaves the padded world bounds");
        }
    }
    // Inputs are checked by name, when building and when a material is edited later.
    for (const float bad : {-.1f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                            Material::maxDisplacement * 2}) {
        const auto built = throws<std::invalid_argument>(
            [&] { (void)scene(glm::vec3(1), bad); }, "MeshBuilder rejects a bad displacement");
        require(built.find("Material::displacement") != std::string::npos && built.find("plate") != std::string::npos,
                "the build error names the setting and the material");
        auto s = scene(glm::vec3(1), 0);
        render::Renderer<1, Recorded> renderer(s);
        renderer.output().padding.assign(1, -1);
        renderer.output().moves.assign(1, 0);
        (void)renderer.prepare(view, {sun});
        s.materials[0].displacement = bad;
        const auto edited = throws<std::invalid_argument>([&] { (void)renderer.prepare(view, {sun}); },
                                                          "prepare rejects an edited displacement");
        require(edited.find("Material::displacement") != std::string::npos, "the frame error names the setting");
        s.materials[0].displacement = 0;
        require(renderer.prepare(view, {sun}).opaque.empty(), "a corrected material prepares again");
    }
    // A finite reach under a huge scale is named too.
    auto huge = scene(glm::vec3(1), Material::maxDisplacement);
    huge.nodes[0].local = glm::scale(glm::mat4(1), glm::vec3(1e36f));
    huge.updateWorld();
    render::Renderer<1, Recorded> renderer(huge);
    renderer.output().padding.assign(1, -1);
    renderer.output().moves.assign(1, 0);
    const auto overflow = throws<std::invalid_argument>([&] { (void)renderer.prepare(view, {sun}); },
                                                        "an overflowing world reach is rejected");
    require(overflow.find("plate") != std::string::npos, "the overflow names the material");
}
} // namespace

int main() {
    try {
        motion();
        detection();
        looking();
    keeping();
    clearing();
        padding();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "vertex motion tests failed: %s\n", error.what());
        return 1;
    }
    std::puts("vertex motion tests passed");
    return 0;
}
