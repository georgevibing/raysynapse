// SPDX-License-Identifier: MIT
#pragma once

#include <raysynapse/device/cull.hpp>
#include <raysynapse/device/device.hpp>
#include <raysynapse/render/renderer.hpp>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

// A caller-owned field around a fixed eye. One view faces spinning blocks, a
// sheared block and two glass panes. The other faces an empty wedge with only the
// floor. Draw the same time with direct CPU culling and with GPU culling, then compare.
class CullProbe {
  public:
    // direct is a CPU-culled packet. gpu uses indirect draws. host is the device fallback.
    enum class Route { direct, gpu, host };
    static const char* describe(Route route) {
        return route == Route::gpu ? "gpu" : route == Route::host ? "host" : "direct";
    }
    struct Report {
        size_t submitted; // opaque IDs in the packet
        size_t expected;  // instances that should be drawn, computed on the CPU and never read back
        Route route;
    };

    // indirectDevice states whether the backend can run the GPU path on this device.
    CullProbe(const raysynapse::gpu::Config& config, bool instanceRuns, bool indirectDevice)
        : scene(build(instanceRuns)), renderer(scene), device(scene, config), width(config.width),
          height(config.height), indirect(config.gpuCulling && indirectDevice) {
        if (config.gpuCulling && device.cullingReason().empty() != indirect)
            throw std::runtime_error("The device took another path. " + device.cullingReason());
        for (const auto& node : scene.nodes)
            anchors.push_back(glm::vec3(node.local[3]));
    }

    // A game can turn the option on before it has any content. It then makes the device again with the first of it.
    static void startEmpty(const raysynapse::gpu::Config& config) {
        raysynapse::render::Scene nothing;
        raysynapse::render::Renderer<> renderer(nothing);
        raysynapse::gpu::Device device(nothing, config);
        if (device.cullingReason().empty())
            throw std::runtime_error("A device without draws gives no reason for the host path");
        const raysynapse::render::ViewInput input{
            .camera = {{0, 1.2f, 0}, {0, 0, -1}, .9f, float(config.width) / float(config.height), .1f, 40.f},
            .width = config.width,
            .height = config.height,
            .gpuDriven = true};
        device.render(renderer.prepare(input));
        device.render(renderer.prepare(input));
    }

    raysynapse::gpu::Device& view() { return device; }

    Report draw(bool hidden, bool gpuDriven, float time) {
        animate(time);
        const auto forward = glm::normalize(glm::vec3(0, -.08f, hidden ? 1.f : -1.f));
        const raysynapse::render::ViewInput input{
            .camera = {{0, 1.2f, 0}, forward, .9f, float(width) / float(height), .1f, 40.f},
            .width = width,
            .height = height,
            .time = time,
            .gpuDriven = gpuDriven};
        const auto& packet = renderer.prepare(input);
        Report report{packet.opaque.size(), packet.opaque.size(), Route::direct};
        if (packet.gpuDriven)
            report = reference(packet);
        raysynapse::gpu::Lighting light;
        light.direction = {.4f, .8f, .5f};
        light.ambient = glm::vec3(.22f);
        device.render(packet, light);
        return report;
    }

  private:
    static constexpr unsigned FLOOR = 0, CLAY = 1, SLATE = 2, LEAF = 3, GLASS = 4;

    raysynapse::render::Scene scene;
    raysynapse::render::Renderer<> renderer;
    raysynapse::gpu::Device device;
    unsigned width, height;
    bool indirect;
    unsigned blocks = 0;
    std::vector<glm::vec3> anchors;
    std::vector<unsigned> survivors;
    std::vector<raysynapse::gpu::cull::Bounds> bounds;
    std::vector<uint32_t> args;
    raysynapse::gpu::cull::Plan plan;

    // Repeat the device's route decision with the same capability and planner, then
    // run the matching CPU code. The device never reads its culling results back.
    Report reference(const raysynapse::render::FramePacket<>& packet) {
        namespace cull = raysynapse::gpu::cull;
        cull::refresh(scene.draws, UINT32_MAX, bounds);
        if (!indirect || !plan.build(scene.draws, packet.opaque, scene.instanceRuns, scene.draws.size())) {
            cull::filter(packet.view.viewProjection, packet.instances, bounds, packet.opaque, survivors);
            return {packet.opaque.size(), survivors.size(), Route::host};
        }
        args.assign(plan.commands.size() * cull::WEB_STRIDE, 0);
        cull::execute(cull::params(packet.view.viewProjection, plan.commands.size(), cull::FIRST_INSTANCE_ID,
                                   packet.instances.size()),
                      packet.instances, bounds, plan.commands, args);
        size_t expected = 0;
        for (size_t i = 0; i < plan.commands.size(); ++i)
            expected += args[i * cull::WEB_STRIDE + 1];
        return {packet.opaque.size(), expected, Route::gpu};
    }

    static void face(raysynapse::render::Scene& scene, glm::vec3 n, glm::vec3 t, float half, float offset) {
        const auto b = glm::cross(n, t);
        const auto first = uint32_t(scene.vertices.size());
        for (const auto corner : {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)})
            scene.vertices.push_back({n * offset + (t * corner.x + b * corner.y) * half, n,
                                      corner * .5f + .5f, glm::vec4(t, 1), glm::vec4(1)});
        for (const uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
            scene.indices.push_back(first + i);
    }

    static raysynapse::render::Scene build(bool instanceRuns) {
        raysynapse::render::Scene scene;
        scene.instanceRuns = instanceRuns;
        scene.materials.resize(5);
        const auto paint = [&](unsigned id, const char* name, glm::vec4 base, float roughness) {
            auto& m = scene.materials[id];
            m.name = name;
            m.base = base;
            m.roughness = roughness;
        };
        paint(FLOOR, "floor", {.45f, .45f, .42f, 1}, .9f);
        paint(CLAY, "clay", {.8f, .4f, .25f, 1}, .7f);
        paint(SLATE, "slate", {.3f, .4f, .55f, 1}, .4f);
        paint(LEAF, "leaf", {.35f, .6f, .3f, 1}, .8f);
        paint(GLASS, "glass", {.6f, .8f, .9f, .4f}, .2f);
        scene.materials[LEAF].doubleSided = scene.materials[GLASS].doubleSided = true;
        scene.materials[GLASS].blend = true;

        const uint32_t cube = uint32_t(scene.indices.size());
        for (const int axis : {0, 1, 2})
            for (const float sign : {-1.f, 1.f}) {
                glm::vec3 n(0), t(0);
                n[axis] = sign;
                t[(axis + 1) % 3] = 1;
                face(scene, n, t, .5f, .5f);
            }
        const uint32_t cubeCount = uint32_t(scene.indices.size()) - cube;
        const uint32_t pane = uint32_t(scene.indices.size());
        face(scene, {0, 0, 1}, {1, 0, 0}, .7f, 0);
        const uint32_t floor = uint32_t(scene.indices.size());
        face(scene, {0, 1, 0}, {1, 0, 0}, 16, 0);

        const auto add = [&](glm::vec3 p, unsigned material, uint32_t first, uint32_t count,
                             glm::vec3 extent) {
            const auto node = uint32_t(scene.nodes.size());
            scene.nodes.push_back({"", -1, glm::translate(glm::mat4(1), p)});
            scene.draws.push_back({node, material, first, count, -extent, extent});
        };
        // Four rings over 240 degrees. The 120 degree wedge around +Z stays empty.
        unsigned index = 0;
        for (unsigned ring = 0; ring < 4; ++ring) {
            const float radius = 6 + 2.2f * float(ring), arc = 4 * std::numbers::pi_v<float> / 3;
            const auto count = unsigned(arc * radius / 1.6f);
            for (unsigned i = 0; i < count; ++i, ++index) {
                const float a = (float(i) / float(count - 1) - .5f) * arc;
                add({radius * std::sin(a), .3f * std::sin(float(index)), -radius * std::cos(a)},
                    CLAY + (index / 4) % 3, cube, cubeCount, glm::vec3(.5f));
            }
        }
        add({-1.6f, .5f, -3.2f}, SLATE, cube, cubeCount, glm::vec3(.5f)); // sheared
        add({1.2f, .8f, -3.5f}, GLASS, pane, 6, {.7f, .7f, 0});
        add({1.6f, .8f, -3.9f}, GLASS, pane, 6, {.7f, .7f, 0});
        add({0, -1, 0}, FLOOR, floor, 6, {16, 0, 16});
        scene.updateWorld();
        return scene;
    }

    void animate(float time) {
        if (!blocks)
            blocks = unsigned(scene.nodes.size()) - 4;
        for (unsigned i = 0; i < blocks; ++i)
            scene.nodes[i].local = glm::rotate(glm::translate(glm::mat4(1), anchors[i]),
                                               .7f * time + float(i), glm::vec3(0, 1, 0));
        glm::mat4 shear(1);
        shear[1][0] = 1.2f + .4f * std::sin(time); // x moves with height
        scene.nodes[blocks].local = glm::translate(glm::mat4(1), anchors[blocks]) * shear;
        scene.updateWorld();
    }
};
