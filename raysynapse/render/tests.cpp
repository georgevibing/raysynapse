#include "camera.hpp"
#include "draw-queue.hpp"
#include "emitter.hpp"
#include "encode.hpp"
#include "scene.hpp"
#include "visibility.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace raysynapse::render;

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

void checkEmitterProjection() {
    Scene scene;
    Renderer<> renderer(scene);
    ViewInput view{.camera = {{0, 0, 0}, {0, 0, -1}, glm::radians(90.f), 2, .125f, 20},
                   .width = 1024, .height = 512};
    const auto frame = renderer.prepare(view).view;
    const DrawStyle source{{.1f, .2f, .3f, .5f}, {8, 3, 0}};
    auto active = [&](const FrameView& f, glm::vec3 center, float radius, glm::vec2 pixel, float radiusPx) {
        auto style = source;
        check(filterEmissiveSphere(style, f, center, radius), "Small emissive sphere was skipped");
        check(style.blend && !style.castsShadow && !style.indirect && style.detail.w == 2,
              "Emitter draw routing");
        check(style.base.a == source.base.a && style.emissive == source.emissive, "Straight-alpha emission");
        check(glm::distance(glm::vec2(style.detail), pixel) < .001f, "Emitter pixel centre");
        check(std::abs(style.detail.z - radiusPx * std::sqrt(std::numbers::pi_v<float>)) < .001f,
              "Projected disk and filtered square must have equal area");
    };
    // Both lenses see 64 pixels per unit at depth 4. Roll the parallel lens
    // and change the depth to catch assumptions about the world axes or W.
    constexpr float unit = 1.f / 64;
    active(frame, {0, 0, -4}, unit, {512, 256}, 1);
    active(frame, {0, 0, -8}, unit, {512, 256}, .5f);
    view.sampling = Sampling::temporal;
    for (unsigned sample = 0; sample < view.period; ++sample)
        active(renderer.prepare(view).view, {1, .5f, -4}, unit, {576, 224}, 1);
    view.sampling = Sampling::single;
    view.camera.orthoHeight = 8;
    view.camera.up = {1, 0, 0};
    const auto parallel = renderer.prepare(view).view;
    active(parallel, {2, -1, -8}, 1.5f * unit, {576, 128}, 1.5f);

    auto reject = [&](const FrameView& f, glm::vec3 center, float radius, DrawStyle style) {
        style.detail = {.1f, .2f, .6f, 1};
        const auto old = style;
        check(!filterEmissiveSphere(style, f, center, radius), "Ineligible emissive sphere accepted");
        check(style.base == old.base && style.emissive == old.emissive && style.detail == old.detail &&
                  style.visible == old.visible && style.castsShadow == old.castsShadow &&
                  style.indirect == old.indirect && style.padding == old.padding &&
                  style.castsShadowMap == old.castsShadowMap && style.blend == old.blend &&
                  style.cutoffScale == old.cutoffScale,
              "Emitter fallback changed the original draw");
    };
    const glm::vec3 center{0, 0, -4};
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (float r : {0.f, -unit, nan, std::numeric_limits<float>::infinity(), 1.51f * unit})
        reject(frame, center, r, source);
    reject(parallel, center, 1.51f * unit, source);
    reject(frame, {nan, 0, -4}, unit, source);
    reject(frame, {0, 0, 1}, unit, source);
    reject(parallel, {0, 0, 1}, unit, source);
    reject(frame, {0, 0, -.05f}, .0001f, source);
    reject(frame, {0, 0, -24}, unit, source);
    reject(frame, {12, 0, -4}, unit, source);
    reject({}, center, unit, source);
    reject(frame, center, unit, DrawStyle{source.base, glm::vec3(0)});
    auto hidden = source;
    hidden.visible = false;
    reject(frame, center, unit, hidden);
    hidden.visible = true;
    hidden.base.a = 0;
    reject(frame, center, unit, hidden);
}

void checkEmitterCoverage() {
    // Integrate the unit tent directly at its peak and at the edge of its support.
    check(std::abs(emitterCoverage(0, .375f) - .33984375f) < 1e-6f &&
              std::abs(emitterCoverage(1, .375f) - .017578125f) < 1e-6f &&
              emitterCoverage(2, .375f) == 0,
          "Integrated emitter footprint");
    check(emitterCoverage(0, 0) == 0 && emitterCoverage(0, -1) == 0 &&
              emitterCoverage(std::numeric_limits<float>::quiet_NaN(), 1) == 0,
          "Invalid emitter footprint");
    // Match the source positions of the area probe. This tests the linear
    // emitter before bloom extraction, with integer coordinates at pixel centres.
    auto measure = [](float cx, float cy, float side, float opacity) {
        double energy = 0, momentX = 0, momentY = 0;
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 21; ++x) {
                const double a = emitterCoverage(float(x) - cx, side) * emitterCoverage(float(y) - cy, side);
                check(a >= 0 && a <= 1, "Invalid emitter coverage");
                const double radiance = 8 * opacity * a;
                energy += radiance;
                momentX += x * radiance;
                momentY += y * radiance;
            }
        const double reference = 8.0 * opacity * side * side;
        check(std::abs(energy - reference) <= .03 * reference, "Emitter energy drift exceeds 3 percent");
        check(std::hypot(momentX / energy - cx, momentY / energy - cy) <= .5, "Emitter centroid drift");
    };
    for (int i = 0; i < 32; ++i) {
        for (float side : {.375f, 1.f, 2.f})
            for (float opacity : {1.f, .5f})
                measure(6 + i / 32.f, 8, side, opacity);
        for (float side : {std::sqrt(.13f), .817f, 2.45f})
            measure(6 + (i + .37f) / 32, 8 + (31.7f - i) / 32, side, .65f);
    }
    for (int x = 0; x < 8; ++x)
        for (int y = 0; y < 8; ++y)
            measure(6 + x / 8.f, 8 + y / 8.f, .375f, 1);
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
    std::array<Bounds, 8> boxes{};
    std::vector<unsigned> candidates;
    candidates.reserve(boxes.size());
    bool shortBounds = false;
    try {
        queue.retain(std::span(boxes).first(7), candidates, false);
    } catch (const std::invalid_argument&) {
        shortBounds = true;
    }
    check(shortBounds, "Reject a missing secondary bound before submitting");
    const auto* base = candidates.data();
    queue.retain(boxes, candidates, false);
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
    check(candidates == std::vector<unsigned>{1, 7, 0, 4, 3, 2, 5, 6} && candidates.data() == base,
          "Secondary culling reuses sorted IDs and keeps offscreen candidates without growing");
    check(boxes[5].center == glm::vec3(12, 0, -2) && boxes[7].half == glm::vec3(.05f + .1f),
          "Reuse the padded world bounds for both cameras");

    DrawQueue mixed(camera, view, depths, opaque, transparent, targets);
    mixed.retain(boxes, candidates, true);
    mixed.submit(0, draw, at(0, 5), DrawMode::opaque);
    mixed.submit(5, draw, at(12, 2), DrawMode::indirect, true);
    mixed.submit(1, draw, at(0, 1), DrawMode::opaque);
    mixed.finish();
    check(opaque == std::vector<unsigned>{0, 5, 1} && transparent.empty() &&
              casters == std::vector<unsigned>{5},
          "Reuse buffers and preserve mixed indirect order");
    check(candidates == opaque, "Secondary view keeps authored order for instance runs");
    DrawQueue unlit(camera, view, depths, opaque, transparent);
    unlit.retain(boxes, candidates, false);
    unlit.submit(6, draw, at(12, 2), DrawMode::indirect, true);
    unlit.finish();
    check(opaque == std::vector<unsigned>{6}, "Indirect draws skip main view culling without shadows");
    check(candidates == opaque && boxes[6].center == glm::vec3(12, 0, -2),
          "Indirect candidates get world bounds once without an active shadow");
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
        checkEmitterProjection();
        checkEmitterCoverage();
        checkScene();
        checkQueue();
        checkEncoding();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
