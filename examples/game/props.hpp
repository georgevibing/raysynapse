// SPDX-License-Identifier: MIT
// Night Shift props: where the models of author/props.py join and move, and
// the printed label, the route emblem and the sparks, which are made here.
// Metres, Y up, with each prop facing +Z in its own frame.
#pragma once

#include "crew.hpp"
#include "font.hpp"
#include "parcel-label.hpp"

#include <raysynapse/animation/animation.hpp>
#include <raysynapse/render/fx.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>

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
namespace render = raysynapse::render;
namespace anim = raysynapse::animation;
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

    Model& with(render::Geometry g, const MaterialId& material, Builder& b) {
        parts.emplace_back(b.geometry(std::move(g)), material);
        return *this;
    }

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
    MaterialId label, leaving, spark, decal;
};

[[nodiscard]] inline Finishes finishes(Builder& b, const Builder::TextureId& emblemMap, bool varnish = false) {
    auto spark = finish("Night Shift spark", {.02f, .01f, .002f}, .4f);
    spark.unlit = true;
    auto decal = finish("Night Shift route emblem", {1, .9f, .7f}, .5f);
    decal.unlit = true;
    decal.blend = true;
    render::Texture surface{};
    Builder::Maps labelMaps{.albedo = b.texture(parcelLabel(varnish ? &surface : nullptr))};
    if (varnish)
        labelMaps.orm = b.texture(std::move(surface));
    return {
        .label = b.material(finish("Night Shift parcel label", {1, 1, 1}, .79f), labelMaps),
        .leaving = b.material(finish("Night Shift lifted label", {1, 1, 1}, .79f), labelMaps),
        .spark = b.material(std::move(spark)),
        .decal = b.material(std::move(decal), {.albedo = emblemMap}),
    };
}

// The key's origin is the centre of its bow. The shaft runs along +X and the
// key lies flat in XZ. The leather tag hangs from a link on the far side.
inline constexpr float keySize = 1.7f; // Baked into the model. The hand holds it smaller, so it never hides the view.
inline constexpr float keyCentre = .045f * keySize; // Along +X, for turning the key in front of the eye.
inline constexpr glm::vec3 fobPivot{-.0285f * keySize, 0, 0};

// The route lever stands on the counter. Its local origin is on the counter
// surface below the middle of the casting. The arm swings about local Z, in the
// plane that faces the player, and the key goes into the hub it turns on.
namespace lever {
inline constexpr float lampRadius = .0088f;
inline constexpr glm::vec3 pivot{0, .096f, 0}, pilot{.052f, .038f, .0475f};
inline constexpr float rest = .593f, thrown = -.593f, handle = .33f; // Radians. Positive leans left.
inline constexpr float keyDepth = .104f + .127f * (keySize - 1); // From the bow to the back of the lock along local Z.
inline constexpr float catchLift = .0065f; // Travel of the spring catch along the arm.
} // namespace lever

inline constexpr float parcelHalfHeight = .11f;

// The printed label. Clip it once against the flat top of the wrapper. All
// slots instance both surfaces under the same moving root.
[[nodiscard]] inline render::Geometry parcelTicket() {
    const auto top = render::box(.32f, 2 * parcelHalfHeight, .24f);
    render::fx::DecalSpec spec;
    spec.box = render::fx::DecalBox::fromNormal({.084f, parcelHalfHeight, .064f}, {0, 1, 0},
                                                {.064f, .064f / 1.5f, .001f}, {0, 0, -1}, -.035f);
    spec.minNormalDot = .99f;
    spec.surfaceOffset = .0004f;
    spec.uvMin = {0, 1}; // Printed top faces -Z. Texture rows increase towards +Z.
    spec.uvMax = {1, 0};
    render::fx::Geometry ticket;
    if (!render::fx::appendDecal(ticket, top.vertices, top.indices, spec))
        throw std::logic_error("Night Shift parcel label missed its wrapper");
    return {std::move(ticket.vertices), std::move(ticket.indices)};
}

[[nodiscard]] inline Shape spark(const Finishes& f) {
    Shape s;
    s.add(f.spark, render::octahedron(.0065f));
    return s;
}

// The clerk's joints. author/clerk.py models the uniform over the same pivots.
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

// Tally, a small counter robot in a station coat. Rigid parts follow bones.
// He carries a lantern in his right hand and points with his left.
namespace robot {
enum Bone : std::uint32_t {
    root,
    body,
    head,
    cap,
    armL,
    armR,
    foreL,
    foreR,
    handL,
    handR,
    point, // Index finger of the left hand.
    count
};
inline constexpr std::array<const char*, count> names{"root",   "body",   "head",   "cap",    "arm.L", "arm.R",
                                                      "fore.L", "fore.R", "hand.L", "hand.R", "point"};
inline constexpr std::array<int, count> parents{-1, root, body, head, body, body, armL, armR, foreL, foreR, handL};
// Joint offsets from the parent, in the same order. author/props.py repeats them.
inline const std::array<glm::vec3, count> rest{
    glm::vec3(0, 0, 0),       glm::vec3(0, .05f, 0),     glm::vec3(0, .122f, 0),   glm::vec3(0, .078f, -.004f),
    glm::vec3(.05f, .1f, 0),  glm::vec3(-.05f, .1f, 0),  glm::vec3(0, -.04f, 0),   glm::vec3(0, -.04f, 0),
    glm::vec3(0, -.038f, 0),  glm::vec3(0, -.038f, 0),   glm::vec3(0, -.0165f, .0056f)};
inline constexpr float scale = 1.35f;
inline constexpr float reach = .04f + .038f; // Shoulder to wrist.
// Resting angles about Z in degrees. The right arm holds the lantern up and out.
inline constexpr float lanternArm = -46, lanternFore = -98, looseArm = 13, looseFore = 7, curled = -96;
} // namespace robot

// The bail of the lantern lies between his fingers. It hangs from there.
inline constexpr glm::vec3 lanternGrip{0, -.0235f, 0};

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
    const glm::vec3 X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};
    anim::Rig rig;
    std::array<glm::vec3, count> world{};
    const auto pose = [&](std::uint32_t bone, float degrees, glm::vec3 axis) {
        rig.bones[bone].rest.rotation = glm::angleAxis(glm::radians(degrees), axis);
    };
    for (std::uint32_t i = 0; i < count; ++i) {
        anim::Bone bone{names[i], parents[i], {}};
        bone.rest.translation = rest[i];
        rig.bones.push_back(bone);
        rig.bindings.push_back({i, glm::mat4(1)});
        world[i] = rest[i] + (parents[i] < 0 ? glm::vec3(0) : world[std::size_t(parents[i])]);
        rig.vertices.push_back({world[i], {0, 1, 0}, {}, {1, 0, 0, 1}, glm::vec4(1)});
        rig.influences.push_back({{i}, {1.f}});
    }
    pose(armR, lanternArm, Z);
    pose(foreR, lanternFore, Z);
    pose(armL, looseArm, Z);
    pose(foreL, looseFore, Z);
    pose(point, curled, X);

    // Weight shifts slowly from boot to boot while the lantern sways behind it.
    rig.clips.push_back({"idle",
                         4.8f,
                         {translation(body, {0, 1.2f, 2.4f, 3.6f, 4.8f}, {0, .0016f, 0, .0016f, 0}),
                          rotation(body, {0, 1.2f, 2.4f, 3.6f, 4.8f}, {0, -1.6f, 0, 1.6f, 0}, Z),
                          rotation(armR, {0, 1.4f, 2.6f, 3.8f, 4.8f}, {-46, -48.5f, -46, -43.5f, -46}, Z),
                          rotation(foreR, {0, 1.6f, 2.8f, 4.f, 4.8f}, {-98, -95, -98, -100, -98}, Z),
                          rotation(armL, {0, 1.3f, 2.5f, 3.7f, 4.8f}, {13, 15.5f, 13, 11, 13}, Z)}});
    // A dip before the arm goes up, three beats from the elbow and a soft landing.
    rig.clips.push_back(
        {"wave",
         2.1f,
         {translation(body, {0, .14f, .34f, .6f, 1.6f, 1.85f, 2.1f}, {0, -.0045f, .002f, 0, 0, -.002f, 0}),
          rotation(armL, {0, .14f, .42f, .56f, 1.5f, 1.86f, 2.1f}, {13, 6, 122, 116, 118, 9, 13}, Z),
          rotation(foreL, {0, .14f, .42f, .62f, .82f, 1.02f, 1.22f, 1.42f, 1.8f, 2.1f},
                   {7, 4, 34, 66, 22, 64, 24, 52, 12, 7}, Z),
          rotation(point, {0, .3f, 1.5f, 1.9f}, {-96, -8, -8, -96}, X),
          rotation(head, {0, .2f, .5f, 1.4f, 2.1f}, {0, 3, -9, -9, 0}, Z)}});
    // Head and lantern say no together, a beat apart.
    rig.clips.push_back({"shake",
                         1.25f,
                         {rotation(head, {0, .1f, .28f, .48f, .68f, .88f, 1.25f}, {0, 5, -27, 25, -20, 10, 0}, Y),
                          rotation(body, {0, .16f, .36f, .56f, .76f, 1.25f}, {0, 0, 5, -5, 3, 0}, Y),
                          rotation(armR, {0, .2f, .42f, .62f, .82f, 1.25f}, {-46, -40, -60, -36, -52, -46}, Z),
                          rotation(armL, {0, .3f, .9f, 1.25f}, {13, 34, 34, 13}, Z),
                          rotation(foreL, {0, .3f, .9f, 1.25f}, {7, 48, 48, 7}, Z)}});
    // Two hops. He holds the cap on with one hand and swings the green lantern.
    rig.clips.push_back(
        {"cheer",
         1.2f,
         {translation(body, {0, .12f, .3f, .5f, .6f, .72f, .9f, 1.1f, 1.2f},
                      {-.004f, -.004f, .024f, 0, -.004f, -.004f, .024f, 0, -.004f}),
          translation(root, {0, .12f, .3f, .5f, .6f, .72f, .9f, 1.1f, 1.2f},
                      {0, 0, .016f, 0, 0, 0, .016f, 0, 0}),
          translation(cap, {0, .2f, .38f, .55f, .6f, .8f, .98f, 1.15f, 1.2f},
                      {0, 0, .010f, 0, 0, 0, .010f, 0, 0}),
          rotation(armL, {0, .3f, .6f, .9f, 1.2f}, {128, 146, 128, 146, 128}, Z),
          rotation(foreL, {0, .3f, .6f, .9f, 1.2f}, {38, 20, 38, 20, 38}, Z),
          rotation(point, {0}, {-20}, X),
          rotation(armR, {0, .3f, .6f, .9f, 1.2f}, {-104, -122, -104, -122, -104}, Z),
          rotation(foreR, {0, .3f, .6f, .9f, 1.2f}, {-44, -30, -44, -30, -44}, Z),
          rotation(head, {0, .3f, .6f, .9f, 1.2f}, {-5, 7, -5, 7, -5}, Z)}});
    return rig;
}
} // namespace shift::props
