#include "camera.hpp"
#include "draw-queue.hpp"
#include "encode.hpp"
#include "scene.hpp"
#include "visibility.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace engine::render;

void check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}

void checkLens() {
    // Roll the camera, aim across the X axis and use two very different viewports.
    Perspective lens{{-2, 5, 1}, {1, 0, 0}, 1.1f, 1, .2f, 25.f, {0, 0, 1}};
    for (float aspect : {.6f, 2.4f}) {
        lens.aspect = aspect;
        const auto vp = lens.projection() * lens.view();
        for (auto uv : {glm::vec2{0, 0}, glm::vec2{.5f, .5f}, glm::vec2{.8f, .3f}, glm::vec2{1, 1}}) {
            const auto ray = lens.ray(uv.x, uv.y);
            check(ray && std::abs(glm::length(ray->direction) - 1) < 1e-5f, "Unit pick direction");
            for (float depth : {0.f, 1.f}) {
                const auto point = ray->origin + ray->direction * (depth * ray->distance);
                const auto clip = vp * glm::vec4(point, 1);
                const glm::vec3 expected{2 * uv.x - 1, 1 - 2 * uv.y, depth};
                check(glm::distance(glm::vec3(clip) / clip.w, expected) < 1e-5f, "Reproject ray endpoints");
            }
        }
    }
    check(!lens.ray(1.1f, 0) && !lens.ray(0, std::numeric_limits<float>::quiet_NaN()), "Invalid cursor");
    lens.up = lens.forward;
    check(!lens.ray(.5f, .5f), "Reject degenerate view");
    check(glm::distance(haltonJitter(2), glm::vec2(-.25f, 1.f / 6)) < 1e-6f, "Pixel jitter");
}

void checkScene() {
    Scene scene;
    scene.nodes = {{"parent"}, {"child", 0}, {"leaf", 1}, {"other"}};
    scene.nodes[0].local = glm::translate(glm::mat4(1), glm::vec3(0, 0, -3));
    scene.nodes[1].local = glm::scale(glm::mat4(1), glm::vec3(-2, .5f, 1));
    scene.nodes[2].local = glm::translate(glm::mat4(1), glm::vec3(1, 0, 0));
    scene.updateWorld();
    auto bounds = worldBounds(glm::vec3(-1), glm::vec3(1), scene.nodes[2].world);
    check(bounds.center == glm::vec3(-2, 0, -3) && bounds.half == glm::vec3(2, .5f, 1),
          "Transform local bounds through a reflected parent");
    scene.nodes[0].visible = false;
    std::vector<bool> visible;
    scene.updateVisibility(visible);
    check(visible == std::vector<bool>{false, false, false, true}, "Visibility follows ancestors");
    const Perspective camera{{0, 0, 0}, {0, 0, -1}, 1.f, 1.f, .2f, 10.f};
    const Frustum frustum(camera.projection() * camera.view());
    check(frustum.intersects(bounds), "Keep a box crossing the left plane");
    bounds.center.x = -9;
    check(!frustum.intersects(bounds), "Cull a box outside the left plane");
    check(!frustum.intersects({{0, 0, -.15f}, glm::vec3(.01f)}) &&
              !frustum.intersects({{0, 0, -11}, glm::vec3(.1f)}),
          "Cull before near and beyond far");
    auto& mat = scene.materials.emplace_back();
    mat.normalScale = .4f;
    check(mat.surfaceFactors().z == 0, "Skip absent normal map");
    mat.normal = 0;
    check(mat.surfaceFactors().z == .4f, "Read current material factors");
}

void checkQueue() {
    const Perspective camera{{0, 0, 0}, {0, 0, -1}, glm::radians(90.f), 1.f, .2f, 10.f};
    const Frustum view(camera.projection() * camera.view());
    auto light = camera;
    light.eye.x = 12;
    std::vector<unsigned> opaque, transparent, casters, inactive{42};
    const std::array targets{ShadowTarget{Frustum(light.projection() * light.view()), casters},
                             ShadowTarget{view, inactive, false}};
    std::array<float, 8> depths{};
    const Draw draw{0, 0, 0, 3, glm::vec3(-.05f), glm::vec3(.05f)};
    auto at = [](float x, float depth) { return glm::translate(glm::mat4(1), glm::vec3(x, 0, -depth)); };
    DrawQueue queue(camera, view, depths, opaque, transparent, targets);
    queue.submit(0, draw, at(0, 5), DrawMode::opaque, true);
    queue.submit(1, draw, at(0, 1), DrawMode::opaque);
    queue.submit(2, draw, at(0, 3), DrawMode::transparent);
    queue.submit(4, draw, at(0, 4), DrawMode::transparent);
    queue.submit(3, draw, at(0, 4), DrawMode::transparent);
    queue.submit(5, draw, at(12, 2), DrawMode::opaque, true);
    queue.submit(6, draw, at(2.2f, 2), DrawMode::opaque);
    queue.submit(7, draw, at(2.2f, 2), DrawMode::opaque, false, .1f);
    queue.finish();
    check(opaque == std::vector<unsigned>{1, 7, 0}, "Opaque near to far, with optional bounds padding");
    check(transparent == std::vector<unsigned>{4, 3, 2}, "Stable transparent far to near");
    check(casters == std::vector<unsigned>{5} && inactive.empty(), "Offscreen caster, inactive target");

    DrawQueue mixed(camera, view, depths, opaque, transparent, targets);
    mixed.submit(0, draw, at(0, 5), DrawMode::opaque);
    mixed.submit(5, draw, at(12, 2), DrawMode::indirect, true);
    mixed.submit(1, draw, at(0, 1), DrawMode::opaque);
    mixed.finish();
    check(opaque == std::vector<unsigned>{0, 5, 1} && transparent.empty() &&
              casters == std::vector<unsigned>{5},
          "Reuse buffers and preserve mixed indirect order");
    DrawQueue unlit(camera, view, depths, opaque, transparent);
    unlit.submit(6, draw, at(12, 2), DrawMode::indirect, true);
    unlit.finish();
    check(opaque == std::vector<unsigned>{6}, "Indirect draws skip main view culling without shadows");
}
void checkEncoding() {
    const std::array draws{Draw{0, 7, 0, 3, {}, {}}, Draw{1, 4, 3, 9, {}, {}}, Draw{2, 7, 12, 6, {}, {}}};
    using Event = std::array<unsigned, 4>;
    std::vector<Event> events;
    auto bind = [&](unsigned id, unsigned material) { events.push_back({0, id, material, 0}); };
    auto emit = [&](unsigned id, unsigned first, unsigned count) { events.push_back({1, id, first, count}); };
    encodeIndexed(draws, {}, bind, emit);
    check(events.empty(), "Empty pass does not bind or draw");
    encodeIndexed(draws, std::array{2u, 0u, 1u, 2u}, bind, emit);
    check(events == std::vector<Event>{{0, 2, 7, 0},
                                       {1, 2, 12, 6},
                                       {1, 0, 0, 3},
                                       {0, 1, 4, 0},
                                       {1, 1, 3, 9},
                                       {0, 2, 7, 0},
                                       {1, 2, 12, 6}},
          "Bind adjacent materials once and retain original instance IDs and index ranges");
    events.clear();
    encodeIndexed(draws, std::array{0u}, bind, emit);
    check(events == std::vector<Event>{{0, 0, 7, 0}, {1, 0, 0, 3}}, "Restart bindings for each pass");
    events.clear();
    try {
        encodeIndexed(draws, std::array{3u}, bind, emit);
    } catch (const std::out_of_range&) {
        check(events.empty(), "Invalid IDs must not bind or submit");
        return;
    }
    throw std::runtime_error("Out-of-range draw ID accepted");
}
} // namespace

int main() {
    try {
        checkLens();
        checkScene();
        checkQueue();
        checkEncoding();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
