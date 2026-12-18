#include "cull.hpp"
#include "../render/renderer.hpp"
#include <cstdio>
#include <exception>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace engine;
namespace cull = engine::gpu::cull;

void require(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}

template <class Error, class Run> void throws(Run run, const char* message) {
    try {
        run();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error(message);
}

float unit(uint32_t& seed) {
    seed = seed * 1664525u + 1013904223u;
    return float(seed >> 8) / 16777216.f;
}
float signedUnit(uint32_t& seed) {
    return 2 * unit(seed) - 1;
}

cull::Bounds box(glm::vec3 lo, glm::vec3 hi, bool keep = false) {
    return {glm::vec4(lo, keep ? 1.f : 0.f), glm::vec4(hi, 0)};
}
glm::mat4 at(glm::vec3 p) {
    return glm::translate(glm::mat4(1), p);
}
glm::mat4 lens(const render::Perspective& camera) {
    return camera.projection() * camera.view();
}

// A sampled point inside the [0,1] depth clip volume proves visibility.
bool seen(const glm::mat4& vp, const glm::mat4& world, const cull::Bounds& b, uint32_t& seed) {
    const auto inside = [&](glm::vec3 t) {
        const glm::vec3 p = glm::mix(glm::vec3(b.minimum), glm::vec3(b.maximum), t);
        const glm::vec4 c = vp * glm::vec4(glm::vec3(world * glm::vec4(p, 1)), 1);
        return c.w > 0 && std::abs(c.x) <= c.w && std::abs(c.y) <= c.w && c.z >= 0 && c.z <= c.w;
    };
    for (unsigned i = 0; i < 27; ++i)
        if (inside(glm::vec3(float(i % 3), float(i / 3 % 3), float(i / 9)) * .5f))
            return true;
    for (unsigned i = 0; i < 64; ++i)
        if (inside({unit(seed), unit(seed), unit(seed)}))
            return true;
    return false;
}

void predicate() {
    const render::Perspective eye{{0, 0, 0}, {0, 0, -1}, 1.f, 4.f / 3, .1f, 20.f};
    const auto vp = lens(eye);
    const auto cube = box(glm::vec3(-.5f), glm::vec3(.5f));
    require(cull::visible(vp, at({0, 0, -5}), cube), "Keep a box ahead");
    require(cull::visible(vp, at({0, 0, 0}), cube), "Keep a box around the eye");
    require(!cull::visible(vp, at({0, 0, 5}), cube), "Cull a box behind the eye");
    require(!cull::visible(vp, at({-20, 0, -5}), cube), "Cull a box beyond the left plane");
    require(!cull::visible(vp, at({0, 0, -30}), cube), "Cull a box beyond the far plane");
    require(cull::visible(vp, at({-3.9f, 0, -5}), cube), "Keep a box crossing the left plane");

    // Only the shear brings this box into view.
    glm::mat4 shear(1);
    shear[1][0] = 3;
    const auto sheared = at({-4.8f, 0, -5}) * shear;
    uint32_t seed = 7;
    require(!cull::visible(vp, at({-4.8f, 0, -5}), cube), "Cull the unsheared box");
    require(cull::visible(vp, sheared, cube) && seen(vp, sheared, cube, seed), "Keep a sheared box");
    require(cull::visible(vp, glm::scale(at({0, 0, -5}), glm::vec3(-1, 1, 1)), cube), "Keep a mirrored box");

    // Unsupported transforms and explicit opt-outs are never rejected.
    auto projective = at({0, 0, 5});
    projective[0][3] = .1f;
    require(cull::visible(vp, projective, cube), "Keep a projective world");
    auto broken = at({0, 0, 5});
    broken[3][0] = std::numeric_limits<float>::quiet_NaN();
    require(cull::visible(vp, broken, cube), "Keep a non-finite world");
    require(cull::visible(vp, at({0, 0, 5}), box(glm::vec3(-.5f), glm::vec3(.5f), true)),
            "Keep flagged draws");

    render::Perspective parallel = eye;
    parallel.orthoHeight = 4;
    const auto ortho = lens(parallel);
    require(cull::visible(ortho, at({0, 0, -5}), cube), "Keep a box in a parallel view");
    require(cull::visible(ortho, at({3, 0, -5}), cube), "Keep a box crossing a parallel side");
    require(!cull::visible(ortho, at({4, 0, -5}), cube), "Cull a box beside a parallel view");
    require(!cull::visible(ortho, at({0, 0, -40}), cube), "Cull a box beyond a parallel far plane");
    require(!cull::visible(ortho, at({0, 0, 5}), cube), "Cull just behind a parallel view");
    require(!cull::visible(ortho, at({0, 0, 40}), cube), "Cull far behind a parallel view");
}

// Boxes around the near plane of a [0,1] depth lens, in front of the eye.
void nearPlane() {
    const auto speck = box(glm::vec3(-.01f), glm::vec3(.01f));
    for (const float orthoHeight : {0.f, 4.f}) {
        render::Perspective camera{{0, 0, 0}, {0, 0, -1}, 1.f, 4.f / 3, .1f, 20.f};
        camera.orthoHeight = orthoHeight;
        const auto vp = lens(camera);
        std::vector<render::Instance> instances(3);
        instances[0].world = at({0, 0, -.07f}); // between the eye and the near plane
        instances[1].world = at({0, 0, -.1f});  // straddling the near plane
        instances[2].world = at({0, 0, -.2f});  // beyond the near plane
        for (unsigned i = 0; i < 8; ++i) {
            const glm::vec3 p((i & 1) ? .01f : -.01f, (i & 2) ? .01f : -.01f, (i & 4) ? .01f : -.01f);
            const glm::vec4 c = vp * instances[0].world * glm::vec4(p, 1);
            require(c.w > 0 && c.z < 0 && c.z > -c.w, "The clipped box must lie between z = -w and z = 0");
        }
        uint32_t seed = 11;
        require(!cull::visible(vp, instances[0].world, speck) && !seen(vp, instances[0].world, speck, seed),
                "Cull a box clipped by the near plane");
        require(cull::visible(vp, instances[1].world, speck) && seen(vp, instances[1].world, speck, seed),
                "Keep a box straddling the near plane");
        require(cull::visible(vp, instances[2].world, speck) && seen(vp, instances[2].world, speck, seed),
                "Keep a box beyond the near plane");

        // The argument kernel and the host fallback agree with the predicate.
        const std::vector<cull::Bounds> bounds(3, speck);
        const std::vector<cull::Command> commands{{0, 1, 0, 3}, {1, 1, 0, 3}, {2, 1, 0, 3}};
        std::vector<uint32_t> args(commands.size() * cull::WEB_STRIDE);
        cull::execute(cull::params(vp, commands.size(), cull::FIRST_INSTANCE_ID, instances.size()), instances,
                      bounds, commands, args);
        require(args[1] == 0 && args[cull::WEB_STRIDE + 1] == 1 && args[2 * cull::WEB_STRIDE + 1] == 1,
                "Near plane argument counts");
        const std::vector<unsigned> ids{0, 1, 2};
        std::vector<unsigned> kept;
        cull::filter(vp, instances, bounds, ids, kept);
        require(kept == std::vector<unsigned>{1, 2}, "Near plane host fallback");
    }
}

// Random lenses, shears, mirrors, flat and degenerate boxes. Never reject a seen box.
void sweep() {
    uint32_t seed = 12345;
    unsigned rejected = 0, trials = 0;
    while (trials < 6000) {
        const glm::vec3 forward =
            glm::normalize(glm::vec3(signedUnit(seed), .8f * signedUnit(seed), signedUnit(seed) - .01f));
        if (std::abs(forward.y) > .95f)
            continue;
        render::Perspective c{glm::vec3(signedUnit(seed), signedUnit(seed), signedUnit(seed)) * 5.f,
                              forward,
                              .3f + 2.f * unit(seed),
                              .5f + 2.f * unit(seed),
                              .05f + unit(seed),
                              0};
        c.farClip = c.nearClip + 1 + 40 * unit(seed);
        if (trials % 3 == 0)
            c.orthoHeight = .5f + 10 * unit(seed);
        glm::mat4 world(1);
        for (int col = 0; col < 3; ++col)
            for (int row = 0; row < 3; ++row)
                world[col][row] = 2 * signedUnit(seed);
        world[3] = glm::vec4(glm::vec3(signedUnit(seed), signedUnit(seed), signedUnit(seed)) * 25.f, 1);
        const glm::vec3 lo(2 * signedUnit(seed), 2 * signedUnit(seed), 2 * signedUnit(seed));
        glm::vec3 hi = lo + glm::vec3(3 * unit(seed), 3 * unit(seed), 3 * unit(seed));
        if (trials % 7 == 0)
            hi.z = lo.z;
        const auto b = box(lo, hi);
        const auto vp = lens(c);
        if (!cull::visible(vp, world, b)) {
            ++rejected;
            require(!seen(vp, world, b, seed), "False rejection in sweep");
        }
        ++trials;
    }
    require(rejected > 600, "Sweep must exercise rejection");
}

void table() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::vector<render::Draw> draws{{0, 0, 0, 3, {-1, -1, -1}, {1, 1, 1}},
                                    {0, 0, 0, 3, {1, 0, 0}, {0, 1, 1}},
                                    {0, 0, 0, 3, {nan, 0, 0}, {1, 1, 1}},
                                    {0, 0, 0, 3, {0, 0, 0}, {1, 1, 1}}};
    std::vector<cull::Bounds> t;
    require(cull::refresh(draws, 3, t) && t.size() == 4, "Build bounds");
    require(t[0].minimum.w == 0 && t[1].minimum.w == 1 && t[2].minimum.w == 1 && t[3].minimum.w == 1,
            "Keep invalid and deformed draws");
    require(std::isfinite(t[2].minimum.x), "Sanitize non-finite bounds");
    require(!cull::refresh(draws, 3, t), "Report unchanged bounds");
    draws[0].maximum.x = 2;
    require(cull::refresh(draws, 3, t) && t[0].maximum.x == 2, "Follow moving bounds");
    require(cull::refresh(draws, UINT32_MAX, t) && t[3].minimum.w == 0, "Cull without deformation");
}

void planning() {
    const std::vector<render::Draw> draws{{0, 0, 0, 3, {}, {}},
                                          {0, 0, 0, 3, {}, {}},
                                          {0, 0, 0, 3, {}, {}},
                                          {0, 1, 3, 6, {}, {}},
                                          {0, 0, 0, 3, {}, {}}};
    const std::vector<unsigned> ids{0, 1, 2, 3, 4};
    cull::Plan plan;
    require(plan.build(draws, ids, true, 5), "Plan instance runs");
    const auto& c = plan.commands;
    require(c.size() == 3 && c[0].id == 0 && c[0].count == 3 && c[1].id == 3 && c[1].count == 1 &&
                c[1].firstIndex == 3 && c[1].indexCount == 6 && c[2].id == 4,
            "Merge only adjacent identical draws");
    require(plan.runs.size() == 3 && plan.runs[0].material == 0 && plan.runs[1].material == 1 &&
                plan.runs[2].material == 0 && plan.runs[1].first == 1 && plan.runs[2].count == 1,
            "Bind each material run once");
    require(plan.build(draws, ids, false, 5) && c.size() == 5 && plan.runs.size() == 3 &&
                plan.runs[0].count == 3,
            "One command per draw without runs");
    const std::vector<unsigned> holes{0, 2};
    require(plan.build(draws, holes, true, 5) && c.size() == 2 && c[0].count == 1 && plan.runs.size() == 1,
            "Never span a culling hole");
    require(plan.build(draws, {}, false, 5) && c.empty() && plan.runs.empty(), "Empty pass");
    require(!plan.build(draws, std::vector<unsigned>(6, 0), false, 5), "Overflow requests the host path");
    throws<std::out_of_range>([&] { plan.build(draws, std::vector<unsigned>{9}, false, 5); },
                              "Reject a bad ID");
}

void kernel() {
    const render::Perspective eye{{0, 0, 0}, {0, 0, -1}, 1.f, 4.f / 3, .1f, 20.f};
    const auto vp = lens(eye);
    std::vector<render::Instance> instances(4);
    instances[0].world = at({0, 0, -5});
    instances[1].world = at({0, 0, 5});
    instances[2].world = at({0, 0, 5});
    instances[3].world = at({0, 0, -5});
    const std::vector<cull::Bounds> bounds(4, box(glm::vec3(-.5f), glm::vec3(.5f)));
    const std::vector<cull::Command> commands{{0, 1, 0, 3}, {1, 2, 3, 3}, {2, 2, 6, 3}, {3, 5, 9, 3}};
    std::vector<uint32_t> args(commands.size() * cull::ROOT_STRIDE, 99);
    cull::execute(cull::params(vp, commands.size(), cull::ROOT_ID, instances.size()), instances, bounds,
                  commands, args);
    const std::vector<uint32_t> root{0, 3, 1, 0, 0, 0, 1, 3, 0, 3, 0, 0, 2, 3, 2, 6, 0, 0, 3, 3, 5, 9, 0, 0};
    require(args == root, "Root layout keeps culled slots with zero instances");
    args.assign(commands.size() * cull::WEB_STRIDE, 99);
    cull::execute(cull::params(vp, commands.size(), cull::FIRST_INSTANCE_ID, instances.size()), instances,
                  bounds, commands, args);
    const std::vector<uint32_t> web{3, 1, 0, 0, 0, 3, 0, 3, 0, 1, 3, 2, 6, 0, 2, 3, 5, 9, 0, 3};
    require(args == web, "WebGPU layout passes the draw ID as firstInstance");
    throws<std::invalid_argument>([&] { (void)cull::params(vp, 1, 3, 4); }, "Reject a mixed layout");
    throws<std::invalid_argument>(
        [&] { (void)cull::params(vp, size_t(cull::MAX_COMMANDS) + 1, cull::ROOT_ID, 4); },
        "Reject too many commands");
    throws<std::invalid_argument>(
        [&] {
            cull::execute(cull::params(vp, 4, cull::ROOT_ID, 4), instances, bounds, commands,
                          std::span(args).first(4));
        },
        "Reject a short argument buffer");
    require(cull::groups(0) == 0 && cull::groups(1) == 1 && cull::groups(64) == 1 && cull::groups(65) == 2,
            "Dispatch size");
    std::vector<unsigned> kept;
    const std::vector<unsigned> ids{3, 1, 0, 2};
    cull::filter(vp, instances, bounds, ids, kept);
    require(kept == std::vector<unsigned>{3, 0}, "Host fallback keeps order");
}

// Renderer packets with and without gpuDriven. The GPU set covers the CPU set
// for translated boxes and every box with a visible sample.
void packets() {
    render::Scene scene;
    scene.vertices.resize(3);
    scene.vertices[0].position = {-.5f, -.5f, 0};
    scene.vertices[1].position = {.5f, -.5f, 0};
    scene.vertices[2].position = {0, .5f, 0};
    scene.indices = {0, 1, 2};
    scene.materials.resize(1);
    constexpr unsigned count = 24;
    for (unsigned i = 0; i < count; ++i) {
        const float a = 2 * std::numbers::pi_v<float> * float(i) / count;
        scene.nodes.push_back({"", -1, at({8 * std::sin(a), 0, -8 * std::cos(a)})});
        scene.draws.push_back({i, 0, 0, 3, {-.5f, -.5f, 0}, {.5f, .5f, 0}});
    }
    scene.updateWorld();
    for (const float turn : {0.f, 2.f}) {
        render::ViewInput input{
            .camera =
                render::Perspective{{0, 0, 0}, {std::sin(turn), 0, -std::cos(turn)}, 1.f, 4.f / 3, .1f, 20.f},
            .width = 320,
            .height = 240};
        render::Renderer<> direct(scene), driven(scene);
        const auto& cpu = direct.prepare(input);
        input.gpuDriven = true;
        const auto& gpu = driven.prepare(input);
        require(gpu.gpuDriven && gpu.opaque.size() == count, "Indirect packets carry every eligible ID");
        std::vector<cull::Bounds> bounds;
        cull::refresh(scene.draws, UINT32_MAX, bounds);
        cull::Plan plan;
        require(plan.build(scene.draws, gpu.opaque, scene.instanceRuns, count), "Plan the packet");
        std::vector<uint32_t> args(plan.commands.size() * cull::WEB_STRIDE);
        cull::execute(cull::params(gpu.view.viewProjection, plan.commands.size(), cull::FIRST_INSTANCE_ID,
                                   gpu.instances.size()),
                      gpu.instances, bounds, plan.commands, args);
        std::vector<bool> kept(count);
        unsigned culled = 0;
        for (size_t i = 0; i < plan.commands.size(); ++i) {
            kept[plan.commands[i].id] = args[i * cull::WEB_STRIDE + 1] != 0;
            culled += kept[plan.commands[i].id] ? 0 : 1;
        }
        for (const auto id : cpu.opaque)
            require(kept[id], "GPU culling dropped a draw the CPU baseline kept");
        uint32_t seed = 99;
        for (unsigned id = 0; id < count; ++id)
            require(kept[id] || !seen(gpu.view.viewProjection, gpu.instances[id].world, bounds[id], seed),
                    "GPU culling dropped a visible draw");
        require(culled > count / 2, "Cull draws outside the view");
        // Deformed tails stay resident whatever the camera does.
        cull::refresh(scene.draws, count - 4, bounds);
        cull::execute(cull::params(gpu.view.viewProjection, plan.commands.size(), cull::FIRST_INSTANCE_ID,
                                   gpu.instances.size()),
                      gpu.instances, bounds, plan.commands, args);
        for (size_t i = 0; i < plan.commands.size(); ++i)
            if (plan.commands[i].id >= count - 4)
                require(args[i * cull::WEB_STRIDE + 1] != 0, "Keep deformed draws");
    }
}
} // namespace

int main() {
    try {
        predicate();
        nearPlane();
        sweep();
        table();
        planning();
        kernel();
        packets();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "cull tests failed. %s\n", e.what());
        return 1;
    }
    std::puts("cull tests passed");
    return 0;
}
