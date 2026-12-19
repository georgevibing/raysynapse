// SPDX-License-Identifier: MIT
// Night Shift props. Every mesh, material, texture and clip here is authored
// for this example in metres, Y up, with each prop facing +Z in its own frame.
#pragma once

#include "font.hpp"
#include "parcel-label.hpp"

#include <engine/animation/animation.hpp>
#include <engine/render/fx.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace shift::props {
namespace render = engine::render;
namespace anim = engine::animation;
using Builder = render::MeshBuilder;
using MaterialId = Builder::MaterialId;
using NodeId = Builder::NodeId;
inline constexpr float pi = std::numbers::pi_v<float>;

[[nodiscard]] inline glm::mat4 at(glm::vec3 p) {
    return glm::translate(glm::mat4(1), p);
}
[[nodiscard]] inline glm::mat4 turnX(float radians) {
    return glm::rotate(glm::mat4(1), radians, glm::vec3(1, 0, 0));
}
[[nodiscard]] inline glm::mat4 turnY(float radians) {
    return glm::rotate(glm::mat4(1), radians, glm::vec3(0, 1, 0));
}
[[nodiscard]] inline glm::mat4 turnZ(float radians) {
    return glm::rotate(glm::mat4(1), radians, glm::vec3(0, 0, 1));
}
[[nodiscard]] inline glm::mat4 scaled(glm::vec3 s) {
    return glm::scale(glm::mat4(1), s);
}

// Bake a placement into local triangles. Normals use the inverse transpose and
// tangents are re-orthogonalised so MeshBuilder accepts non-uniform scales.
inline void transform(render::Geometry& g, const glm::mat4& m) {
    const glm::mat3 linear(m);
    const glm::mat3 normals = glm::transpose(glm::inverse(linear));
    for (auto& v : g.vertices) {
        v.position = glm::vec3(m * glm::vec4(v.position, 1));
        const auto n = glm::normalize(normals * v.normal);
        auto t = linear * glm::vec3(v.tangent);
        t = glm::normalize(t - n * glm::dot(n, t));
        v.normal = n;
        v.tangent = glm::vec4(t, v.tangent.w);
    }
}

inline void append(render::Geometry& dst, const render::Geometry& src) {
    const auto base = static_cast<std::uint32_t>(dst.vertices.size());
    dst.vertices.insert(dst.vertices.end(), src.vertices.begin(), src.vertices.end());
    for (auto i : src.indices)
        dst.indices.push_back(base + i);
}

// Geometry registered once. Every placement shares its index ranges, which is
// what a gameplay pool requires of its slots.
struct Model {
    std::vector<std::pair<Builder::GeometryId, MaterialId>> parts;

    // A root group whose transform the gameplay layer owns, one draw per material.
    NodeId place(Builder& b, const std::string& name) const {
        auto root = b.group(glm::mat4(1), {}, name);
        for (const auto& [geometry, material] : parts)
            b.mesh(geometry, material, glm::mat4(1), root, name);
        return root;
    }
};

// Collects one object, merging parts that share a material.
class Shape {
    struct Part {
        MaterialId material;
        render::Geometry geometry;
    };
    std::vector<Part> parts;

  public:
    Shape& add(const MaterialId& material, render::Geometry g, const glm::mat4& placement = glm::mat4(1)) {
        transform(g, placement);
        for (auto& p : parts)
            if (p.material.index() == material.index()) {
                append(p.geometry, g);
                return *this;
            }
        parts.push_back({material, std::move(g)});
        return *this;
    }

    [[nodiscard]] Model bake(Builder& b) {
        Model model;
        for (auto& p : parts)
            model.parts.emplace_back(b.geometry(std::move(p.geometry)), p.material);
        parts.clear();
        return model;
    }
};

[[nodiscard]] inline render::Material finish(std::string name, glm::vec3 rgb, float roughness,
                                             float metallic = 0, glm::vec3 emissive = glm::vec3(0)) {
    render::Material m;
    m.name = std::move(name);
    m.base = glm::vec4(rgb, 1);
    m.roughness = roughness;
    m.metallic = metallic;
    m.emissive = emissive;
    return m;
}

// Gold route emblem projected onto the floor when the line clears. Four by
// four supersamples per texel. The centre numeral reuses the HUD face.
[[nodiscard]] inline render::Texture emblem(unsigned size = 128) {
    render::Texture t{"Night Shift route emblem", size, size, 1, render::Format::srgb8, {}};
    t.bytes.assign(std::size_t{size} * size * 4, 0);
    const auto& seven = font::glyph('7');
    const auto band = [](float r, float lo, float hi) { return r >= lo && r <= hi; };
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x) {
            float cover = 0, fill = 0;
            for (unsigned sy = 0; sy < 4; ++sy)
                for (unsigned sx = 0; sx < 4; ++sx) {
                    const float u = (float(x) + (float(sx) + .5f) / 4) / float(size) * 2 - 1;
                    const float v = (float(y) + (float(sy) + .5f) / 4) / float(size) * 2 - 1;
                    const float r = std::sqrt(u * u + v * v);
                    bool on = band(r, .90f, .97f) || band(r, .60f, .645f);
                    if (r > .68f && r < .86f) {
                        const float a = std::atan2(v, u);
                        const float sector = std::round(a / (pi / 6)) * (pi / 6);
                        on = on || std::abs(r * std::sin(a - sector)) < .035f;
                    }
                    // The numeral fills a 5:7 box of 0.62 x 0.86 units.
                    const float gx = (u + .31f) / .62f * 5, gy = (v + .43f) / .86f * 7;
                    if (gx >= 0 && gy >= 0 && gx < 5 && gy < 7)
                        on = on || font::lit(seven, unsigned(gx), unsigned(gy));
                    cover += on ? 1.f : 0.f;
                    fill += r < .6f ? 1.f : 0.f;
                }
            const float alpha = std::clamp(cover / 16 + .16f * fill / 16, 0.f, 1.f);
            auto* px = &t.bytes[(std::size_t{y} * size + x) * 4];
            px[0] = 255;
            px[1] = 206;
            px[2] = 110;
            px[3] = static_cast<std::uint8_t>(std::lround(alpha * 255));
        }
    return t;
}

struct Finishes {
    MaterialId brass, keyBrass, steel, lacquer, ivory, red, navy, peacock, neon, lamp, glow, bakelite, screen,
        kraft, twine, label, coat, trouser, spark, decal, lens;
};

[[nodiscard]] inline Finishes finishes(Builder& b, const Builder::TextureId& emblemMap, bool varnish = false) {
    auto glass = finish("Night Shift lamp glass", {.62f, .6f, .55f}, .18f, 0, {.12f, .1f, .08f});
    auto screen = finish("Night Shift security feed", {1, 1, 1}, .3f);
    screen.unlit = true;
    auto spark = finish("Night Shift spark", {1, .74f, .3f}, .4f, 0, {7.f, 4.f, 1.f});
    spark.unlit = true;
    auto decal = finish("Night Shift route emblem", {1, .9f, .7f}, .5f);
    decal.unlit = true;
    decal.blend = true;
    render::Texture surface{};
    Builder::Maps labelMaps{.albedo = b.texture(parcelLabel(varnish ? &surface : nullptr))};
    const auto paperMap = b.texture(parcelPaper());
    const auto bindingMap = b.texture(parcelBinding());
    if (varnish)
        labelMaps.orm = b.texture(std::move(surface));
    return {
        .brass = b.material(finish("Night Shift brass", {.72f, .39f, .115f}, .3f, .8f)),
        .keyBrass =
            b.material(finish("Night Shift key brass", {.86f, .56f, .2f}, .24f, .8f, {.9f, .5f, .12f})),
        .steel = b.material(finish("Night Shift blued steel", {.03f, .043f, .05f}, .3f, .62f)),
        .lacquer = b.material(finish("Night Shift black lacquer", {.013f, .018f, .022f}, .28f, .2f)),
        .ivory = b.material(finish("Night Shift ivory", {.71f, .59f, .395f}, .33f)),
        .red = b.material(finish("Night Shift signal red", {.42f, .035f, .02f}, .27f)),
        .navy = b.material(finish("Night Shift cap navy", {.012f, .02f, .055f}, .45f)),
        .peacock = b.material(finish("Night Shift peacock enamel", {.018f, .16f, .149f}, .2f, .2f)),
        .neon = b.material(finish("Night Shift visor", {.046f, .53f, .42f}, .2f, 0, {.06f, 2.4f, 2.f})),
        .lamp = b.material(std::move(glass)),
        .glow = b.material(finish("Night Shift amber glow", {.87f, .62f, .3f}, .32f, 0, {3.2f, 1.4f, .4f})),
        .bakelite = b.material(finish("Night Shift bakelite", {.09f, .045f, .02f}, .42f)),
        .screen = b.material(std::move(screen)),
        .kraft = b.material(finish("Night Shift parcel paper", {1, 1, 1}, .82f), {.albedo = paperMap}),
        .twine = b.material(finish("Night Shift twine", {1, 1, 1}, .87f), {.albedo = bindingMap}),
        .label = b.material(finish("Night Shift parcel label", {1, 1, 1}, .79f), labelMaps),
        .coat = b.material(finish("Night Shift wool coat", {.05f, .1f, .17f}, .9f)),
        .trouser = b.material(finish("Night Shift tweed", {.17f, .14f, .115f}, .85f)),
        .spark = b.material(std::move(spark)),
        .decal = b.material(std::move(decal), {.albedo = emblemMap}),
        .lens = b.material(finish("Night Shift lens", {.007f, .021f, .033f}, .1f, .4f)),
    };
}

// Origin at the bow centre. The shaft runs along +X and the key lies flat in XZ.
[[nodiscard]] inline Shape key(const Finishes& f) {
    Shape s;
    s.add(f.keyBrass, render::torus(.026f, .0065f, 32, 10), turnX(-pi / 2));
    s.add(f.glow, render::sphere(.011f, 20, 10));
    s.add(f.keyBrass, render::cylinder(.009f, .009f, .014f, 16), at({.036f, 0, 0}) * turnZ(pi / 2));
    s.add(f.keyBrass, render::box(.085f, .009f, .009f), at({.083f, 0, 0}));
    s.add(f.keyBrass, render::box(.012f, .007f, .022f), at({.105f, 0, -.014f}));
    s.add(f.keyBrass, render::box(.01f, .007f, .016f), at({.088f, 0, -.011f}));
    return s;
}
inline constexpr float keyCentre = .045f; // Along +X, for turning the key in front of the eye.

// The route lever frame stands on the counter. Its local origin is on the
// counter surface below the plinth centre. These pivots are in that frame.
namespace lever {
inline constexpr float lampRadius = .011f;
inline constexpr glm::vec3 pivot{0, .078f, 0}, keyhole{0, .035f, .128f}, signalPivot{.075f, .55f, -.073f};
inline constexpr float rest = -.5f, thrown = .52f, handle = .33f, signalClear = .7f;
} // namespace lever

[[nodiscard]] inline Shape leverFrame(const Finishes& f) {
    Shape s;
    s.add(f.steel, render::box(.2f, .07f, .24f), at({0, .035f, 0}));
    s.add(f.brass, render::box(.18f, .008f, .22f), at({0, .074f, 0}));
    for (float x : {-.022f, .022f})
        s.add(f.brass, render::torus(.13f, .005f, 24, 6, 1.4f, pi / 2 - .7f),
              at({x, lever::pivot.y, 0}) * turnY(pi / 2));
    s.add(f.brass, render::cylinder(.02f, .02f, .06f, 20), at(lever::pivot) * turnZ(pi / 2));
    s.add(f.brass, render::cylinder(.03f, .03f, .008f, 28), at({0, lever::keyhole.y, .124f}) * turnX(pi / 2));
    s.add(f.lacquer, render::box(.026f, .006f, .004f), at({0, lever::keyhole.y, .129f}));
    // Signal post and finial behind the lever.
    s.add(f.steel, render::cylinder(.008f, .008f, .5f, 12), at({lever::signalPivot.x, .074f + .25f, -.085f}));
    s.add(f.brass, render::sphere(.013f, 16, 8), at({lever::signalPivot.x, .585f, -.085f}));
    return s;
}

// Local origin at the pivot. The handle points along +Y at zero angle.
[[nodiscard]] inline Shape leverArm(const Finishes& f) {
    Shape s;
    s.add(f.steel, render::cylinder(.009f, .009f, .3f, 14), at({0, .15f, 0}));
    s.add(f.red, render::cylinder(.0115f, .0115f, .05f, 14), at({0, .075f, 0}));
    s.add(f.brass, render::cylinder(.015f, .013f, .07f, 18), at({0, .31f, 0}));
    s.add(f.brass, render::box(.012f, .05f, .018f), at({0, .25f, -.019f}));
    return s;
}

// Local origin at the semaphore pivot. The blade extends along +X.
[[nodiscard]] inline Shape signalArm(const Finishes& f) {
    Shape s;
    s.add(f.red, render::box(.17f, .03f, .006f), at({.095f, 0, 0}));
    s.add(f.ivory, render::box(.022f, .031f, .007f), at({.13f, 0, 0}));
    s.add(f.brass, render::torus(.014f, .003f, 20, 6), at({-.02f, -.035f, .004f}));
    s.add(f.brass, render::box(.006f, .04f, .004f), at({-.008f, -.018f, .002f}));
    return s;
}

[[nodiscard]] inline Shape signalLamp(const Finishes& f) {
    Shape s;
    s.add(f.lamp, render::sphere(lever::lampRadius, 16, 8));
    return s;
}

[[nodiscard]] inline Shape monitor(const Finishes& f) {
    Shape s;
    s.add(f.bakelite, render::box(.5f, .38f, .24f), at({0, .2f, 0}));
    s.add(f.lacquer, render::box(.4f, .31f, .012f), at({-.04f, .21f, .122f}));
    s.add(f.screen, render::plane(.36f, .27f), at({-.04f, .21f, .1295f}));
    for (float y : {.29f, .2f})
        s.add(f.brass, render::cylinder(.018f, .018f, .02f, 18), at({.2f, y, .128f}) * turnX(pi / 2));
    s.add(f.glow, render::sphere(.009f, 12, 6), at({.2f, .12f, .124f}));
    for (float x : {-.19f, .19f})
        s.add(f.lacquer, render::box(.06f, .01f, .2f), at({x, .005f, 0}));
    return s;
}

// The camera body looks along local +Z.
[[nodiscard]] inline Shape securityCamera(const Finishes& f) {
    Shape s;
    s.add(f.ivory, render::box(.1f, .09f, .24f));
    s.add(f.lacquer, render::cylinder(.034f, .034f, .04f, 20), at({0, 0, .13f}) * turnX(pi / 2));
    s.add(f.lens, render::cylinder(.026f, .026f, .006f, 20), at({0, 0, .152f}) * turnX(pi / 2));
    s.add(f.brass, render::box(.12f, .012f, .26f), at({0, .051f, .01f}));
    s.add(f.spark, render::sphere(.007f, 10, 5), at({.035f, .035f, .115f}));
    s.add(f.steel, render::cylinder(.012f, .012f, .26f, 10), at({0, .14f, -.05f}));
    return s;
}

inline constexpr float parcelHalfHeight = .11f;

// Run U along the binding on both top and end faces. The narrow edges
// sample only the dark selvedge. Rotate this whole loop for the second tie.
[[nodiscard]] inline render::Geometry parcelTie(float span, float height) {
    auto strap = render::box(span, height, .016f);
    for (auto& v : strap.vertices) {
        if (std::abs(v.normal.x) > .5f) {
            std::swap(v.uv.x, v.uv.y);
            v.tangent = {0, -1, 0, v.tangent.w * -1};
        }
        if (std::abs(v.normal.z) > .5f)
            v.uv.y = .5f / 16;
    }
    return strap;
}

[[nodiscard]] inline Shape parcel(const Finishes& f) {
    // Clip once against the wrapper in parcel space. All slots instance both
    // surfaces under the same moving root. Keep clear of the two twine bands.
    auto kraft = render::box(.32f, 2 * parcelHalfHeight, .24f);
    for (auto& v : kraft.vertices)
        v.uv.x = .5f * (v.uv.x + float(std::abs(v.normal.z) > .5f));
    render::fx::DecalSpec spec;
    spec.box = render::fx::DecalBox::fromNormal({.084f, parcelHalfHeight, .064f}, {0, 1, 0},
                                                {.064f, .064f / 1.5f, .001f}, {0, 0, -1}, -.035f);
    spec.minNormalDot = .99f;
    spec.surfaceOffset = .0004f;
    spec.uvMin = {0, 1}; // Printed top faces -Z. Texture rows increase towards +Z.
    spec.uvMax = {1, 0};
    render::fx::Geometry ticket;
    if (!render::fx::appendDecal(ticket, kraft.vertices, kraft.indices, spec))
        throw std::logic_error("Night Shift parcel label missed its wrapper");
    Shape s;
    s.add(f.kraft, std::move(kraft));
    s.add(f.twine, parcelTie(.326f, .225f));
    s.add(f.twine, parcelTie(.246f, .226f), turnY(pi / 2));
    s.add(f.label, {std::move(ticket.vertices), std::move(ticket.indices)});
    return s;
}

[[nodiscard]] inline Shape spark(const Finishes& f) {
    Shape s;
    s.add(f.spark, render::octahedron(.011f));
    return s;
}

// Clockwork uniform. Model in the common bind pose. Each brass joint
// overlaps the adjoining shells so the hinges can bend without stretching.
namespace clerk {
enum Part : std::uint32_t {
    pelvis,
    chest,
    head,
    upperL,
    foreL,
    gloveL,
    thighL,
    shinL,
    bootL,
    upperR,
    foreR,
    gloveR,
    thighR,
    shinR,
    bootR,
    count
};
inline constexpr std::array<const char*, count> names{
    "Pelvis", "Chest", "Head",      "Arm.L",   "Forearm.L", "Glove.L", "Thigh.L", "Shin.L",
    "Boot.L", "Arm.R", "Forearm.R", "Glove.R", "Thigh.R",   "Shin.R",  "Boot.R"};
} // namespace clerk

[[nodiscard]] inline std::array<Shape, clerk::count> uniform(const Finishes& f) {
    using namespace clerk;
    std::array<Shape, count> parts;
    auto part = pelvis;
    constexpr float flat = .76f; // Depth of the coat relative to its width.
    const auto ball = [&](const MaterialId& m, glm::vec3 p, glm::vec3 radii, unsigned segments,
                          unsigned rings, float roll = 0) {
        parts[part].add(m, render::sphere(1, segments, rings), at(p) * turnZ(roll) * scaled(radii));
    };
    // A tapered limb between two joints. No limb here runs parallel to Z.
    const auto limb = [&](const MaterialId& m, glm::vec3 from, glm::vec3 to, float start, float end,
                          unsigned segments = 12) {
        const auto y = glm::normalize(to - from), x = glm::normalize(glm::cross(y, glm::vec3(0, 0, 1)));
        const glm::mat4 pose{glm::vec4(x, 0), glm::vec4(y, 0), glm::vec4(glm::cross(x, y), 0),
                             glm::vec4(.5f * (from + to), 1)};
        parts[part].add(m, render::cylinder(end, start, glm::length(to - from), segments), pose);
    };
    // A level ring around a limb or the coat. tilt leans it with a bent arm.
    const auto hoop = [&](const MaterialId& m, glm::vec3 p, float radius, float tube, unsigned segments,
                          float depth = 1, float tilt = 0) {
        parts[part].add(m, render::torus(radius, tube, segments, 5),
                        at(p) * scaled({1, 1, depth}) * turnX(pi / 2 + tilt));
    };

    for (float side : {-1.f, 1.f}) {
        // Boots stand on y = 0. A brass knee shows between shin and breeches.
        const float leg = .088f * side;
        part = side < 0 ? bootR : bootL;
        parts[part].add(f.lacquer, render::cylinder(.05f, .05f, .02f, 16),
                        at({leg, .01f, .035f}) * scaled({1, 1, 2}));
        ball(f.bakelite, {leg, .05f, .04f}, {.048f, .042f, .093f}, 14, 7);
        hoop(f.brass, {leg, .068f, .002f}, .048f, .003f, 16, 1.18f);
        part = side < 0 ? shinR : shinL;
        ball(f.bakelite, {leg, .083f, 0}, glm::vec3(.047f), 14, 8);
        parts[part].add(f.bakelite, render::cylinder(.057f, .046f, .2f, 12), at({leg, .15f, -.01f}));
        hoop(f.bakelite, {leg, .25f, -.01f}, .055f, .007f, 14);
        limb(f.trouser, {leg, .22f, -.008f}, {leg, .445f, -.002f}, .05f, .054f);
        ball(f.brass, {leg, .472f, 0}, glm::vec3(.052f), 12, 6);
        part = side < 0 ? thighR : thighL;
        // The two halves of the lower tunic ride the thigh pivots, so a
        // raised knee never cuts through a rigid skirt.
        limb(f.trouser, {leg, .485f, 0}, {leg, .62f, 0}, .056f, .062f);
        limb(f.coat, {leg, .58f, 0}, {leg, .797f, 0}, .078f, .08f, 18);
        ball(f.coat, {leg, .787f, 0}, glm::vec3(.078f), 16, 8);
        hoop(f.brass, {leg, .585f, 0}, .078f, .0045f, 18);
        hoop(f.brass, {leg, .52f, 0}, .056f, .004f, 14);

        // Padded shoulder, sleeve, brass elbow and cuff.
        part = side < 0 ? upperR : upperL;
        const glm::vec3 shoulder{.19f * side, 1.18f, 0}, wrist{.19f * side, .8f, 0};
        ball(f.coat, {.19f * side, 1.18f, 0}, glm::vec3(.062f), 12, 6);
        ball(f.brass, {.182f * side, 1.238f, 0}, {.044f, .015f, .05f}, 10, 5, -.2f * side);
        limb(f.coat, shoulder, {.19f * side, .965f, 0}, .054f, .046f);
        ball(f.brass, {.19f * side, .96f, 0}, glm::vec3(.042f), 12, 6);
        part = side < 0 ? foreR : foreL;
        limb(f.coat, {.19f * side, .96f, 0}, wrist, .046f, .043f);
        for (float y : {.815f, .835f})
            hoop(f.brass, {.19f * side, y, 0}, .044f, .0045f, 16);
        part = side < 0 ? gloveR : gloveL;
        ball(f.ivory, wrist, glm::vec3(.037f), 12, 7);

        // Ivory glove with a gauntlet, three fingers and a thumb in front.
        limb(f.ivory, wrist, {.19f * side, .755f, .005f}, .039f, .033f, 10);
        ball(f.ivory, {.19f * side, .742f, .009f}, {.03f, .05f, .036f}, 12, 6);
        for (float z : {-.012f, .009f, .03f})
            parts[part].add(f.ivory, render::capsule(.0115f, .034f, 7, 1), at({.19f * side, .69f, z}));
        parts[part].add(f.ivory, render::capsule(.011f, .03f, 7, 1),
                        at({.184f * side, .735f, .048f}) * turnX(-.5f));
    }

    part = pelvis;
    ball(f.coat, {0, .789f, 0}, {.161f, .087f, .106f}, 24, 10);
    part = chest;
    parts[part].add(f.coat, render::cylinder(.168f, .135f, .36f, 24),
                    at({0, 1.02f, 0}) * scaled({1, 1, flat}));
    ball(f.coat, {0, 1.2f, 0}, {.168f, .07f, .168f * flat}, 24, 8);
    parts[part].add(f.bakelite, render::cylinder(.149f, .149f, .047f, 24),
                    at({0, .845f, 0}) * scaled({1, 1, flat}));
    parts[part].add(f.brass, render::box(.05f, .04f, .01f), at({0, .845f, .114f}));
    for (float x : {-.045f, .045f}) {
        ball(f.brass, {x, .845f, -.104f}, glm::vec3(.012f), 6, 4);
        for (float y : {.92f, 1.f, 1.08f, 1.16f}) {
            const float radius = .135f + .033f * (y - .84f) / .36f;
            ball(f.brass, {x, y, flat * std::sqrt(radius * radius - x * x)}, glm::vec3(.011f), 6, 4);
        }
    }

    // Gold piping along the tunic and a chain from the lower brass button.
    for (float side : {-1.f, 1.f}) {
        limb(f.navy, {side * .066f, .87f, .092f}, {side * .066f, 1.19f, .116f}, .006f, .006f, 8);
        limb(f.brass, {side * .066f, .87f, .098f}, {side * .066f, 1.19f, .122f}, .0017f, .0017f, 6);
    }
    for (int i = 0; i <= 16; ++i) {
        const float u = float(i) / 16;
        const float x = .045f + u * .085f, y = 1.f + .055f * u - .057f * (4 * u * (1 - u));
        const float r = .135f + .033f * (y - .84f) / .36f;
        const float z = flat * std::sqrt(r * r - x * x);
        ball(f.brass, {x, y, z + .004f}, glm::vec3(.0048f), 7, 4);
    }

    // The winding key on the back identifies the clerk from behind and above.
    parts[part].add(f.brass, render::cylinder(.036f, .036f, .014f, 16),
                    at({0, 1.06f, -.119f}) * turnX(pi / 2));
    parts[part].add(f.brass, render::cylinder(.011f, .011f, .085f, 8),
                    at({0, 1.06f, -.153f}) * turnX(pi / 2));
    ball(f.brass, {0, 1.06f, -.195f}, glm::vec3(.018f), 10, 5);
    for (float x : {-.045f, .045f})
        parts[part].add(f.brass, render::torus(.038f, .01f, 16, 6), at({x, 1.06f, -.195f}));

    // Brass neck in a red scarf, then an ivory head with lit eyes.
    parts[part].add(f.brass, render::cylinder(.04f, .04f, .12f, 12), at({0, 1.305f, 0}));
    parts[part].add(f.red, render::torus(.06f, .027f, 18, 7), at({0, 1.28f, 0}) * turnX(pi / 2));
    // Split tails of the scarf. A short embroidered gold bar ties the colours together.
    for (float side : {-1.f, 1.f}) {
        const auto tail = at({side * .042f, 1.215f, -.099f}) * turnZ(.2f * side) * turnX(.43f);
        parts[part].add(f.red, render::box(.055f, .142f, .018f), tail);
        parts[part].add(f.brass, render::box(.054f, .006f, .020f), tail * at({0, -.055f, 0}));
    }
    // A winged brass pin and ruby cabochon immediately below the scarf.
    for (float side : {-1.f, 1.f})
        for (int i = 0; i < 3; ++i)
            parts[part].add(f.brass, render::box(.043f - float(i) * .008f, .004f, .007f),
                            at({side * .024f, 1.204f - .008f * float(i), .124f}) * turnZ(.18f * side));
    ball(f.red, {0, 1.2f, .128f}, glm::vec3(.012f), 12, 7);
    part = head;
    ball(f.ivory, {0, 1.45f, 0}, {.1165f, .1064f, .112f}, 20, 10);
    for (float side : {-1.f, 1.f}) {
        const float eye = .04f * side;
        parts[part].add(f.lacquer, render::cylinder(.024f, .024f, .012f, 12),
                        at({eye, 1.462f, .103f}) * turnX(pi / 2));
        parts[part].add(f.brass, render::torus(.024f, .0045f, 14, 5), at({eye, 1.462f, .108f}));
        ball(f.neon, {eye, 1.462f, .106f}, glm::vec3(.015f), 10, 5);
        ball(f.bakelite, {.029f * side, 1.416f, .104f}, {.034f, .012f, .013f}, 10, 5, -.3f * side);
        parts[part].add(f.brass, render::cylinder(.026f, .026f, .022f, 12),
                        at({.115f * side, 1.45f, 0}) * turnZ(pi / 2));
    }
    ball(f.brass, {0, 1.44f, .113f}, glm::vec3(.013f), 8, 4);

    // Peaked station cap. Brass piping outlines the crown from above.
    parts[part].add(f.lacquer, render::cylinder(.1f, .1f, .01f, 20), at({0, 1.508f, .068f}) * turnX(.22f));
    parts[part].add(f.red, render::cylinder(.112f, .109f, .046f, 24), at({0, 1.53f, 0}));
    parts[part].add(f.brass, render::cylinder(.02f, .02f, .01f, 12), at({0, 1.532f, .112f}) * turnX(pi / 2));
    hoop(f.brass, {0, 1.553f, 0}, .112f, .005f, 24);
    parts[part].add(f.navy, render::cylinder(.128f, .112f, .046f, 24), at({0, 1.576f, 0}));
    parts[part].add(f.navy, render::cylinder(.1f, .128f, .02f, 24), at({0, 1.608f, 0}));
    hoop(f.brass, {0, 1.598f, 0}, .127f, .0045f, 24);
    ball(f.brass, {0, 1.619f, 0}, {.014f, .012f, .014f}, 8, 4);

    return parts;
}

// Tally, a small counter robot in a railway cap. Rigid parts follow bones.
namespace robot {
enum Bone : std::uint32_t { root, body, head, antenna, armL, armR, handL, handR, count };
inline constexpr std::array<const char*, count> names{"root",  "body",  "head",   "antenna",
                                                      "arm.L", "arm.R", "hand.L", "hand.R"};
inline constexpr std::array<int, count> parents{-1, 0, 1, 2, 1, 1, 4, 5};
// Joint offsets from the parent, in the same order.
inline const std::array<glm::vec3, count> rest{glm::vec3(0, 0, 0),         glm::vec3(0, .045f, 0),
                                               glm::vec3(0, .135f, 0),     glm::vec3(0, .108f, 0),
                                               glm::vec3(.068f, .105f, 0), glm::vec3(-.068f, .105f, 0),
                                               glm::vec3(0, -.085f, 0),    glm::vec3(0, -.085f, 0)};
inline constexpr float scale = 1.35f;
} // namespace robot

[[nodiscard]] inline std::array<Shape, robot::count> robotParts(const Finishes& f) {
    using namespace robot;
    std::array<Shape, count> p;
    p[root].add(f.steel, render::cylinder(.058f, .064f, .04f, 28), at({0, .02f, 0}));
    p[root].add(f.brass, render::torus(.058f, .005f, 32, 8), at({0, .04f, 0}) * turnX(-pi / 2));
    for (float x : {-.05f, .05f})
        p[root].add(f.lacquer, render::cylinder(.022f, .022f, .016f, 18), at({x, .022f, 0}) * turnZ(pi / 2));
    p[body].add(f.ivory, render::cylinder(.05f, .06f, .13f, 28), at({0, .065f, 0}));
    p[body].add(f.brass, render::torus(.057f, .006f, 32, 8), at({0, .03f, 0}) * turnX(-pi / 2));
    p[body].add(f.lacquer, render::box(.05f, .008f, .012f), at({0, .09f, .052f}));
    p[body].add(f.peacock, render::sphere(.008f, 12, 6), at({0, .062f, .056f}));
    p[body].add(f.peacock, render::sphere(.008f, 12, 6), at({0, .04f, .058f}));
    p[body].add(f.brass, render::cylinder(.02f, .02f, .02f, 16), at({0, .135f, 0}));
    p[head].add(f.ivory, render::sphere(.056f, 28, 14), at({0, .05f, 0}) * scaled({1.08f, .9f, 1}));
    p[head].add(f.lacquer, render::box(.086f, .026f, .012f), at({0, .052f, .047f}));
    for (float x : {-.02f, .02f})
        p[head].add(f.neon, render::sphere(.0105f, 14, 7), at({x, .052f, .052f}));
    p[head].add(f.navy, render::cylinder(.05f, .054f, .03f, 28), at({0, .093f, 0}));
    p[head].add(f.lacquer, render::box(.07f, .006f, .036f), at({0, .08f, .05f}));
    p[head].add(f.brass, render::sphere(.0075f, 10, 5), at({0, .095f, .053f}));
    p[antenna].add(f.brass, render::cylinder(.003f, .003f, .04f, 8), at({0, .02f, 0}));
    p[antenna].add(f.glow, render::sphere(.01f, 14, 7), at({0, .045f, 0}));
    for (auto b : {armL, armR}) {
        p[b].add(f.brass, render::sphere(.02f, 14, 7));
        p[b].add(f.ivory, render::capsule(.016f, .05f, 14, 4), at({0, -.045f, 0}));
    }
    for (auto b : {handL, handR})
        p[b].add(f.brass, render::sphere(.02f, 14, 7), at({0, -.005f, 0}));
    return p;
}

// Small signal lantern carried in Tally's right hand. Origin at the grip.
[[nodiscard]] inline Shape lantern(const Finishes& f) {
    Shape s;
    s.add(f.brass, render::torus(.012f, .0025f, 16, 6, pi, 0), at({0, -.016f, 0}));
    s.add(f.brass, render::cylinder(.012f, .016f, .008f, 16), at({0, -.022f, 0}));
    s.add(f.lamp, render::cylinder(.014f, .014f, .03f, 16), at({0, -.041f, 0}));
    s.add(f.brass, render::cylinder(.017f, .017f, .007f, 16), at({0, -.059f, 0}));
    return s;
}
inline const glm::mat4 lanternGrip = at({0, -.018f, .012f});

[[nodiscard]] inline glm::vec4 quat(float degrees, glm::vec3 axis) {
    const auto q = glm::angleAxis(glm::radians(degrees), glm::normalize(axis));
    return {q.x, q.y, q.z, q.w};
}

[[nodiscard]] inline anim::Track rotation(std::uint32_t bone, std::vector<float> times,
                                          std::vector<float> degrees, glm::vec3 axis) {
    anim::Track t{
        .channel = anim::Channel::rotation, .target = bone, .times = std::move(times), .values = {}};
    for (float d : degrees)
        t.values.push_back(quat(d, axis));
    return t;
}

[[nodiscard]] inline anim::Track translation(std::uint32_t bone, std::vector<float> times,
                                             std::vector<float> heights) {
    anim::Track t{
        .channel = anim::Channel::translation, .target = bone, .times = std::move(times), .values = {}};
    for (float h : heights)
        t.values.push_back(glm::vec4(robot::rest[bone].x, robot::rest[bone].y + h, robot::rest[bone].z, 0));
    return t;
}

// One marker vertex per joint satisfies the rig contract. The parts are
// rigid, so the game reads joint matrices and never skins these vertices.
[[nodiscard]] inline anim::Rig robotRig() {
    using namespace robot;
    anim::Rig rig;
    std::array<glm::vec3, count> world{};
    for (std::uint32_t i = 0; i < count; ++i) {
        anim::Bone bone{names[i], parents[i], {}};
        bone.rest.translation = rest[i];
        rig.bones.push_back(bone);
        rig.bindings.push_back({i, glm::mat4(1)});
        world[i] = rest[i] + (parents[i] < 0 ? glm::vec3(0) : world[std::size_t(parents[i])]);
        rig.vertices.push_back({world[i], {0, 1, 0}, {}, {1, 0, 0, 1}, glm::vec4(1)});
        rig.influences.push_back({{i}, {1.f}});
    }
    const glm::vec3 X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};
    rig.clips.push_back(
        {"idle",
         2.4f,
         {translation(body, {0, 1.2f, 2.4f}, {0, .006f, 0}), rotation(body, {0, 1.2f, 2.4f}, {-2, 2, -2}, Z),
          rotation(antenna, {0, .6f, 1.2f, 1.8f, 2.4f}, {0, 10, 0, -10, 0}, Z),
          rotation(armL, {0, 1.2f, 2.4f}, {4, -4, 4}, X), rotation(armR, {0, 1.2f, 2.4f}, {-4, 4, -4}, X)}});
    rig.clips.push_back(
        {"wave",
         1.8f,
         {rotation(armR, {0, .3f, .55f, .8f, 1.05f, 1.3f, 1.8f}, {0, -150, -122, -160, -122, -150, 0}, Z),
          rotation(head, {0, .3f, 1.3f, 1.8f}, {0, 8, 8, 0}, Z),
          rotation(body, {0, .4f, 1.4f, 1.8f}, {0, -10, -10, 0}, Y)}});
    rig.clips.push_back({"shake",
                         1.f,
                         {rotation(head, {0, .15f, .35f, .55f, .75f, 1.f}, {0, 28, -28, 24, -18, 0}, Y),
                          rotation(armL, {0, .3f, .8f, 1.f}, {0, 25, 25, 0}, Z),
                          rotation(armR, {0, .3f, .8f, 1.f}, {0, -25, -25, 0}, Z)}});
    rig.clips.push_back({"cheer",
                         1.f,
                         {rotation(armL, {0, .5f, 1.f}, {150, 125, 150}, Z),
                          rotation(armR, {0, .5f, 1.f}, {-150, -125, -150}, Z),
                          translation(body, {0, .25f, .5f, .75f, 1.f}, {0, .03f, 0, .03f, 0}),
                          rotation(head, {0, .5f, 1.f}, {-8, 0, -8}, X),
                          rotation(antenna, {0, .33f, .66f, 1.f}, {0, 120, 240, 360}, Y)}});
    return rig;
}
} // namespace shift::props
