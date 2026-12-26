// CPU checks for host shaders that move vertices: how the previous parameters reach the vertex
// programs (vertex-motion.hpp), which shaders are detected as moving and which combinations
// are refused (transport.hpp), and the bounds padding by Material::displacement.
#include "transport.hpp"
#include "vertex-motion.hpp"
#include "../render/mesh.hpp"
#include "../render/primitives.hpp"
#include "../render/renderer.hpp"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace engine;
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
    const auto dir = std::filesystem::temp_directory_path() / "engine-vertex-motion-tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
#ifdef __EMSCRIPTEN__
    std::ofstream(dir / "material-wave-scene-vs.wgsl") << "";
#else
    std::ofstream(dir / "material-wave-scene-vs.dxil") << "";
#endif
    gpu::Quality quality;
    quality.shaders = {"toon", "wave"};
    require(gpu::detail::movingShaders(dir, quality) == std::vector<uint8_t>{0, 1}, "wave moves, toon does not");
    quality.shaders = {"toon"};
    require(gpu::detail::movingShaders(dir, quality).empty(), "no moving shader means no motion state");
    quality.computeBend = true;
    require(gpu::detail::movingShaders(dir, quality).empty(), "the bend works with surface-only shaders");
    quality.shaders = {"toon", "wave"};
    const auto message = throws<std::invalid_argument>([&] { (void)gpu::detail::movingShaders(dir, quality); },
                                                       "computeBend with a moving shader is refused");
    require(message.find("Quality::computeBend") != std::string::npos && message.find("wave") != std::string::npos,
            "the refusal names both settings");
    std::filesystem::remove_all(dir);
}

// A build that finds behind() in a shader leaves a mark beside its programs, and those surfaces draw late.
void looking() {
    const auto dir = std::filesystem::temp_directory_path() / "engine-looking-behind-tests";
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
        padding();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "vertex motion tests failed: %s\n", error.what());
        return 1;
    }
    std::puts("vertex motion tests passed");
    return 0;
}
