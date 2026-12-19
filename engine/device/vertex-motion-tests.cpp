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

    motion.configure({0, 1}, 4);
    instance.previous = glm::mat4(1);
    style.parameters = {1, 2, 3, 4};
    require(motion.update(2, moving, style, false, instance), "shader 1 moves");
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

// A thin plate just outside the right edge of the view and of the sun's box. Displacement
// that covers the gap keeps it as a draw and as a caster. Picking is unaffected elsewhere.
void padding() {
    auto scene = [](float displacement) {
        render::MeshBuilder b;
        auto m = b.material({.name = "plate", .displacement = displacement});
        auto box = b.geometry(render::box(1, 1, .02f));
        (void)b.mesh(box, m, glm::translate(glm::mat4(1), {7.6f, 0, 0}));
        return b.finish();
    };
    // 90 degree view from z = 7: half width 7 at z = 0. The plate starts at x = 7.1.
    const render::ViewInput view{.camera = {{0, 0, 7}, {0, 0, -1}, 1.5707964f, 1.f, .1f, 100.f},
                                 .width = 64,
                                 .height = 64};
    const render::ShadowView sun{glm::orthoRH_ZO(-7.f, 7.f, -7.f, 7.f, .1f, 50.f) *
                                 glm::lookAtRH(glm::vec3(0, 0, 20), glm::vec3(0), glm::vec3(0, 1, 0))};
    for (const float displacement : {0.f, .02f, .2f}) {
        auto s = scene(displacement);
        render::Renderer<1, Recorded> renderer(s);
        renderer.output().padding.assign(1, -1);
        renderer.output().moves.assign(1, 2);
        const auto& frame = renderer.prepare(view, {sun});
        const bool covered = displacement > .1f;
        require(frame.padding[0] == displacement, "DrawStyle::padding starts at Material::displacement");
        require((frame.opaque.size() == 1) == covered, covered ? "displacement keeps the draw" : "an uncovered draw is culled");
        require((frame.shadows[0].size() == 1) == covered,
                covered ? "displacement keeps the caster" : "an uncovered caster is culled");
        require(frame.moves[0] == 0, "no motion state without a moving shader");
    }
    // Inputs are checked by name, when building and when a material is edited later.
    for (const float bad : {-.1f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        const auto built = throws<std::invalid_argument>(
            [&] { (void)scene(bad); }, "MeshBuilder rejects a bad displacement");
        require(built.find("Material::displacement") != std::string::npos && built.find("plate") != std::string::npos,
                "the build error names the setting and the material");
        auto s = scene(0);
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
}
} // namespace

int main() {
    try {
        motion();
        detection();
        padding();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "vertex motion tests failed: %s\n", error.what());
        return 1;
    }
    std::puts("vertex motion tests passed");
    return 0;
}
