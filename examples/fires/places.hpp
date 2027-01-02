// SPDX-License-Identifier: MIT
#pragma once
// What burns and what stands around it. Everything here is content of this example: the renderer gets the shapes
// that let gas in, stop it or push it, and draws the rest.
#include "../last-coal/brazier.hpp"

#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <map>
#include <vector>

namespace places {
using namespace raysynapse;
using glm::vec2, glm::vec3, glm::vec4, glm::mat4;

// A place gives its fires for a moment and the lamps that take their light.
struct Fires {
    std::vector<gpu::Volume> volumes;
    std::vector<render::lights::Light> lamps;
    // Each volume only refers to its lists. They have to exist while Pipeline::setVolumes runs, so they live here.
    std::vector<std::vector<gpu::VolumeSource>> sources;
    std::vector<std::vector<gpu::VolumeSolid>> solids;
    std::vector<std::vector<gpu::VolumeMover>> movers;
    std::vector<std::vector<unsigned>> own;

    void clear() { volumes.clear(), lamps.clear(), sources.clear(), solids.clear(), movers.clear(), own.clear(); }
    gpu::Volume& add(vec3 lower, vec3 upper, std::vector<gpu::VolumeSource> from, std::vector<gpu::VolumeSolid> around = {},
                     std::vector<gpu::VolumeMover> moving = {}) {
        sources.push_back(std::move(from));
        solids.push_back(std::move(around));
        movers.push_back(std::move(moving));
        own.emplace_back();
        gpu::Volume v;
        v.id = volumes.size() + 1;
        v.lower = lower;
        v.upper = upper;
        volumes.push_back(v);
        return volumes.back();
    }
    // A lamp in the flame. The renderer sets its brightness. `steady` is what it has without live fire.
    void lamp(vec3 at, float range, vec3 steady) {
        own.back().push_back(unsigned(lamps.size()));
        lamps.push_back({.position = at, .range = range, .intensity = steady, .radius = .06f});
    }
    // Any other lamp. It lights the smoke too.
    void other(const render::lights::Light& light) { lamps.push_back(light); }
    // Adding elements can reallocate the lists. Set the views once the lists are complete.
    std::span<const gpu::Volume> finish() {
        for (std::size_t i = 0; i < volumes.size(); ++i) {
            volumes[i].sources = sources[i];
            volumes[i].solids = solids[i];
            volumes[i].movers = movers[i];
            volumes[i].lamps = own[i];
        }
        return volumes;
    }
};

inline constexpr vec3 firelight{1, .40f, .10f};

// Gas vents in burning bark: cracks along the grain, each open for a different length.
struct Bark {
    static constexpr unsigned width = 96, height = 48;
    std::vector<std::uint8_t> texels;
    Bark() : texels(width * height) {
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x) {
                const float u = 6.2831853f * float(x) / width, v = 6.2831853f * float(y) / height;
                const float crack = std::sin(5 * v + 1.3f * std::sin(2 * u) + .6f * std::sin(3 * u + v));
                const float open = std::sin(2 * u + 2.4f * std::sin(3 * v)) + .6f * std::sin(5 * u - 2 * v);
                const float vent = glm::smoothstep(.25f, .95f, crack) * glm::smoothstep(-.4f, .9f, open);
                texels[y * width + x] = std::uint8_t(255 * glm::clamp(.10f + .95f * vent, 0.f, 1.f));
            }
    }
    [[nodiscard]] gpu::VolumePattern pattern() const { return {texels, width, height, .42f}; }
};

// The bowl, the grate, the coals and the logs of The Last Coal as an ordinary mesh with vertex colours.
inline render::Scene hearth() {
    const auto mesh = coal::brazier();
    render::MeshBuilder b;
    const auto finish = [](int kind) {
        using namespace coal::smithy;
        render::Material m{.name = "Hearth " + std::to_string(kind), .roughness = .9f};
        if (kind == Iron)
            m.roughness = .55f, m.metallic = .6f;
        else if (kind == Brass)
            m.roughness = .35f, m.metallic = 1;
        else if (kind == Water)
            m.roughness = .08f;
        else if (kind == Stone)
            m.roughness = .7f;
        return m;
    };
    std::map<int, render::Geometry> parts;
    std::map<int, std::map<std::uint32_t, std::uint32_t>> seen;
    const auto kindOf = [&](std::uint32_t corner) {
        const int kind = int(mesh.vertices[corner].appearance.w + .5f);
        if (kind != coal::smithy::Ember)
            return kind;
        // Coals glow in three steps.
        const float heat = mesh.vertices[corner].appearance.x;
        return 100 + (heat > .5f ? 2 : heat > .28f ? 1 : 0);
    };
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
        const int kind = kindOf(mesh.indices[i]);
        if (kind == coal::smithy::Water)
            continue;
        for (std::size_t j = i; j < i + 3; ++j) {
            const auto [at, fresh] = seen[kind].try_emplace(mesh.indices[j], std::uint32_t(parts[kind].vertices.size()));
            if (fresh) {
                const auto& v = mesh.vertices[mesh.indices[j]];
                render::Vertex out{};
                out.position = v.position;
                out.normal = glm::normalize(v.normal);
                out.uv = v.uv;
                out.tangent = vec4(glm::normalize(glm::cross(out.normal, std::abs(out.normal.y) < .9f ? vec3(0, 1, 0) : vec3(1, 0, 0))), 1);
                out.color = kind >= 100 ? vec4(.05f, .035f, .03f, 1) : vec4(glm::min(vec3(v.appearance), vec3(1)), 1);
                parts[kind].vertices.push_back(out);
            }
            parts[kind].indices.push_back(at->second);
        }
    }
    for (auto& [kind, part] : parts) {
        auto m = kind >= 100 ? render::Material{.name = "Coal " + std::to_string(kind - 100), .roughness = 1} : finish(kind);
        if (kind >= 100)
            m.emissive = vec3(1, .13f, .012f) * std::array{.12f, .7f, 2.4f}[std::size_t(kind - 100)];
        (void)b.mesh(b.geometry(std::move(part)), b.material(m), mat4(1));
    }
    return b.finish();
}
// A log fire in the bowl. The logs stop the gas and feed the flame through their bark.
inline void logs(Fires& out, const Bark& bark, float burn, vec3 wind) {
    std::vector<gpu::VolumeSolid> wood;
    vec3 middle(0);
    for (const auto& log : coal::logs) {
        wood.push_back({.shape = gpu::VolumeShape::cylinder, .a = log.a, .b = log.b, .radius = log.radius, .burn = .62f * burn});
        middle += (log.a + log.b) / 6.f;
    }
    // The gap between the logs, where most of the gas comes out.
    auto& v = out.add({-.4f, .20f, -.4f}, {.4f, 1.80f, .4f},
                      {{.a = {-.13f, .318f, -.05f}, .b = {.13f, .318f, -.03f}, .radius = .055f, .strength = .47f * burn},
                       {.a = {-.13f, .318f, .035f}, .b = {.13f, .318f, .035f}, .radius = .055f, .strength = .47f * burn}},
                      std::move(wood));
    v.pattern = bark.pattern();
    v.wind = wind;
    v.seed = 42;
    v.flame.brightness = .5f; // Matches the night exposure.
    v.lampScale = 7;
    v.sparks = {.count = 110, .size = .0007f};
    out.lamp({-.07f, .50f, .05f}, 6, .9f * firelight);
    out.lamp({.07f, .72f, -.04f}, 6, .6f * firelight);
}

// An oil drum with embers near its rim.
inline constexpr float drumRadius = .29f, drumHeight = .88f;
inline render::Scene drum() {
    render::MeshBuilder b;
    const auto rust = b.material({.name = "Drum", .base = {.10f, .055f, .035f, 1}, .roughness = .75f, .metallic = .3f, .doubleSided = true});
    const auto coals = b.material({.name = "Embers", .base = {.03f, .02f, .02f, 1}, .emissive = vec3(1, .16f, .02f) * 1.6f});
    for (const float y : {.03f, .31f, .59f, drumHeight})
        (void)b.mesh(b.geometry(render::torus(drumRadius, .012f)), rust, glm::rotate(glm::translate(mat4(1), vec3(0, y, 0)), glm::half_pi<float>(), vec3(1, 0, 0)));
    // Open at the top: a wall of flat staves that both sides show.
    render::Geometry wall;
    constexpr unsigned around = 40;
    for (unsigned i = 0; i <= around; ++i)
        for (unsigned k = 0; k < 2; ++k) {
            const float a = 6.2831853f * float(i) / around;
            render::Vertex v{};
            v.normal = {std::cos(a), 0, std::sin(a)};
            v.position = v.normal * drumRadius + vec3(0, k ? drumHeight : 0, 0);
            v.uv = {float(i) / around, float(k)};
            v.tangent = {-v.normal.z, 0, v.normal.x, 1};
            v.color = vec4(1);
            wall.vertices.push_back(v);
        }
    for (std::uint32_t i = 0; i < around; ++i)
        for (const std::uint32_t c : {0u, 1u, 2u, 2u, 1u, 3u})
            wall.indices.push_back(2 * i + c);
    (void)b.mesh(b.geometry(std::move(wall)), rust, mat4(1));
    (void)b.mesh(b.geometry(render::cylinder(drumRadius - .01f, drumRadius - .01f, .02f)), coals, glm::translate(mat4(1), vec3(0, .74f, 0)));
    return b.finish();
}
inline constexpr std::array<vec3, 5> drums{{{0, 0, 0}, {-2.6f, 0, -1.6f}, {2.4f, 0, -2.2f}, {-1.2f, 0, -5.2f}, {4.6f, 0, -6.5f}}};
inline void yard(Fires& out, float burn, vec3 wind, std::span<const gpu::VolumeMover> movers) {
    for (std::size_t i = 0; i < drums.size(); ++i) {
        const vec3 at = drums[i];
        auto& v = out.add(at + vec3(-.62f, .56f, -.62f), at + vec3(.62f, 3.04f, .62f),
                          {{.a = at + vec3(-.08f, .80f, 0), .b = at + vec3(.08f, .80f, .02f), .radius = .26f,
                            .velocity = {0, 1.1f, 0}, .strength = .27f * burn, .soot = .1f}},
                          {{.shape = gpu::VolumeShape::cylinder, .a = at, .b = at + vec3(0, .74f, 0), .radius = drumRadius}},
                          {movers.begin(), movers.end()});
        v.wind = wind;
        v.seed = unsigned(i);
        v.scale = .75f; // The size of the fire. The box is wider, to leave room for the smoke.
        v.rise = 1.2f;
        v.cooling = .7f;
        v.flame.brightness = .2f;
        v.sparks = {.count = 90, .size = .0016f};
        v.lampScale = 17;
        out.lamp(at + vec3(0, 1.25f, 0), 9, 3.f * firelight);
    }
}

// A car that turns on the spot and burns its rear tyres.
inline render::Scene car() {
    render::MeshBuilder b;
    const auto paint = b.material({.name = "Paint", .base = {.05f, .11f, .16f, 1}, .roughness = .3f, .metallic = .2f});
    const auto dark = b.material({.name = "Glass", .base = {.012f, .014f, .016f, 1}, .roughness = .15f});
    (void)b.mesh(b.geometry(render::box(1.7f, .46f, 4.1f)), paint, glm::translate(mat4(1), vec3(0, .56f, 0)));
    (void)b.mesh(b.geometry(render::box(1.42f, .42f, 1.9f)), dark, glm::translate(mat4(1), vec3(0, 1.f, -.2f)));
    return b.finish();
}
inline render::Scene wheel() {
    render::MeshBuilder b;
    const auto rubber = b.material({.name = "Rubber", .base = {.02f, .02f, .02f, 1}, .roughness = .95f});
    const auto steel = b.material({.name = "Rim", .base = {.5f, .5f, .5f, 1}, .roughness = .4f, .metallic = 1});
    const auto side = glm::rotate(mat4(1), glm::half_pi<float>(), vec3(0, 0, 1));
    (void)b.mesh(b.geometry(render::cylinder(.33f, .33f, .22f)), rubber, side);
    (void)b.mesh(b.geometry(render::box(.24f, .4f, .07f)), steel, mat4(1));
    (void)b.mesh(b.geometry(render::box(.24f, .07f, .4f)), steel, mat4(1));
    return b.finish();
}
struct Drive {
    vec3 at;
    float heading;
    mat4 pose;
    vec3 velocity;
    [[nodiscard]] vec3 world(vec3 p) const { return vec3(pose * vec4(p, 1)); }
};
inline Drive drive(float time) { // Round a circle with the tail out.
    constexpr float radius = 5, speed = .9f;
    const float a = speed * time;
    Drive d;
    d.at = {radius * std::cos(a), 0, radius * std::sin(a)};
    d.heading = -a - .55f;
    d.pose = glm::rotate(glm::translate(mat4(1), d.at), d.heading, vec3(0, 1, 0));
    d.velocity = vec3(-std::sin(a), 0, std::cos(a)) * (radius * speed);
    return d;
}
inline void tyres(Fires& out, float time, float burn, vec3 wind) {
    const auto d = drive(time);
    std::vector<gpu::VolumeSource> rubber;
    std::vector<gpu::VolumeMover> body{{d.world({-.5f, .55f, -1.6f}), d.world({-.5f, .55f, 1.6f}), .42f, d.velocity},
                                       {d.world({.5f, .55f, -1.6f}), d.world({.5f, .55f, 1.6f}), .42f, d.velocity}};
    const vec3 back = vec3(d.pose * vec4(0, 0, -1, 0));
    for (const float x : {-.78f, .78f}) {
        rubber.push_back({.a = d.world({x, .12f, -1.55f}), .b = d.world({x, .16f, -1.9f}), .radius = .30f,
                          .velocity = back * 3.f + vec3(0, 3, 0), .strength = 4 * burn, .fuel = 0, .heat = 1, .soot = 1});
        out.other({.position = d.world({x * .8f, .62f, -2.12f}), .range = 7, .intensity = {4.f, .10f, .05f}, .radius = .08f});
    }
    out.other({.position = {-2.5f, 4.6f, -3}, .range = 16, .intensity = vec3(16, 14, 11), .radius = .12f}); // Over the yard.
    // The box moves with the car. Smoke outside of it is lost, so it extends far back.
    const vec3 middle = d.at - glm::normalize(d.velocity) * 2.6f;
    auto& v = out.add(middle + vec3(-5, -.05f, -5), middle + vec3(5, 4.4f, 5), std::move(rubber), {}, std::move(body));
    v.scale = 4;
    v.wind = wind;
    v.rise = 1.5f;
    v.roll = 2;
    v.turbulence = 3;
    v.fade = .05f;
    v.smoke = {.albedo = vec3(.82f), .density = 1.2f, .forward = .5f};
    v.flame.haze = 0;
}
} // namespace places
