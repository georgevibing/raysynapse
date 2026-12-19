// SPDX-License-Identifier: MIT
// Night Shift scene assembly. Loads the existing Night Line hall, appends the
// game props after it and projects the route emblem onto its floor tiles.
#pragma once

#include "air.hpp"
#include "cutaway.hpp"
#include "props.hpp"
#include "concourse.hpp"
#include "contacts.hpp"
#include "express.hpp"
#include "skyline.hpp"
#include "surfaces.hpp"

#include <engine/assets/pack.hpp>
#include <engine/render/append.hpp>
#include <engine/render/fx.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace shift {
namespace render = engine::render;

// Placement in the pack's frame. Metres, Y up, the ticket counter faces +Z
// and its brass top lies at 1.108 m between z 0 and 0.87.
namespace layout {
inline constexpr float counterTop = 1.108f, counterDepth = .87f, counterHalfWidth = 2.14f;
inline constexpr float eyeHeight = 1.62f, reach = 2.2f, bodyRadius = .25f;
inline constexpr glm::vec3 start{0, eyeHeight, 2.3f};
inline constexpr glm::vec3 key{-.15f, counterTop + .0075f, .7f}, lever{.45f, counterTop, .66f},
    robot{-.72f, counterTop, .66f}, monitor{1.28f, counterTop, .6f}, camera{-3.48f, 3.2f, 4.26f},
    cameraTarget{-.1f, .85f, 1.f}, emblem{0, 0, 1.45f};
inline constexpr float keyYaw = .5f, leverYaw = -.25f, robotYaw = .4f, monitorYaw = -.5f, emblemRadius = .6f;

// Walkable floor in front of the counter and the wider free flight volume.
inline constexpr glm::vec2 walkMin{-5.6f, 1.1f}, walkMax{5.6f, 5.f};
inline constexpr glm::vec3 flyMin{-6.8f, .15f, -.35f}, flyMax{6.8f, 5.05f, 5.6f};

struct Rect {
    glm::vec2 minimum, maximum;
};
// Benches and luggage in floor coordinates (x, z).
inline constexpr std::array furniture{
    Rect{{-5.26f, .58f}, {-3.05f, 1.24f}}, Rect{{3.05f, .58f}, {5.26f, 1.24f}},
    Rect{{-3.29f, 1.27f}, {-2.54f, 1.6f}}, Rect{{-3.f, 1.77f}, {-2.34f, 2.02f}}};
} // namespace layout

inline constexpr std::size_t parcelSlots = 8, sparkSlots = 24;

// Node, material and texture indices in the assembled scene.
struct Props {
    std::uint32_t key{}, lever{}, leverArm{}, signalArm{}, signalLamp{}, monitor{}, camera{}, lantern{},
        train{}, emblem{}, dust{};
    contacts::Set contact{};
    std::array<std::uint32_t, props::clerk::count> uniform{};
    std::array<std::uint32_t, props::robot::count> robot{};
    std::array<std::uint32_t, parcelSlots> parcels{};
    std::array<std::uint32_t, sparkSlots> sparks{};
    std::uint32_t feedMaterial{}, font{};
};

struct Station {
    render::Scene scene;
    Props props;
    Cutaway cutaway;
    air::Dust dust;                          // Not ready when attaching failed. The reason is in notes.
    std::optional<std::uint32_t> secondHand; // The clock hand baked into the hall pack.
    glm::mat4 secondHandRest{1};
    bool emblemProjected = false;
    std::vector<std::string> notes; // Non-fatal fallbacks taken while loading.
};

// Throws with the pack path and a rebuild hint. The caller shows the message.
[[nodiscard]] inline render::Scene loadHall(const std::filesystem::path& pack) {
    try {
        return engine::assets::loadScene(pack);
    } catch (const std::exception& error) {
        throw std::runtime_error("Cannot load the Night Line pack at " + pack.string() + ". " + error.what() +
                                 ". Build it with examples/night-line/build.mjs");
    }
}

// Clip the emblem against every floor tile mesh in the hall. Without matching
// tiles, lay a flat quad just above the floor instead.
inline bool projectEmblem(render::Scene& scene, std::uint32_t node, std::uint32_t material,
                          std::vector<std::string>& notes) {
    namespace fx = render::fx;
    fx::DecalSpec spec;
    spec.box = fx::DecalBox::fromNormal(layout::emblem, {0, 1, 0},
                                        {layout::emblemRadius, layout::emblemRadius, .08f}, {0, 0, -1});
    spec.surfaceOffset = .003f;
    spec.minNormalDot = .7f;
    spec.uvMin = {0, 1}; // Texture rows run downward.
    spec.uvMax = {1, 0};
    spec.material = material;
    spec.node = node;

    fx::Geometry out;
    out.material = material;
    out.node = node;
    for (const auto& draw : scene.draws) {
        const auto& name = scene.materials[draw.material].name;
        if (!name.starts_with("Terrazzo") && name != "Green marble")
            continue;
        const std::span<const std::uint32_t> indices(scene.indices.data() + draw.firstIndex, draw.indexCount);
        try {
            fx::appendDecal(out, scene.vertices, indices, spec, scene.nodes[draw.node].world);
        } catch (const std::exception& error) {
            notes.push_back("Emblem skipped floor mesh " + name + ". " + error.what());
        }
    }
    const bool projected = !out.empty();
    if (!projected) {
        auto quad = render::plane(2 * layout::emblemRadius, 2 * layout::emblemRadius);
        props::transform(quad, props::at({layout::emblem.x, .004f, layout::emblem.z}) *
                                   props::turnX(-props::pi / 2));
        out.minimum = out.maximum = quad.vertices.front().position;
        for (const auto& v : quad.vertices) {
            out.minimum = glm::min(out.minimum, v.position);
            out.maximum = glm::max(out.maximum, v.position);
        }
        out.vertices = std::move(quad.vertices);
        out.indices = std::move(quad.indices);
        notes.push_back("No floor tiles matched. The route emblem uses a flat quad");
    }
    if (!fx::appendToScene(scene, out))
        throw std::runtime_error("The route emblem has no geometry");
    return projected;
}

// Append the props, then rebase every stored index into the combined scene.
// Topology is final on return, so create the world, renderers and device after.
[[nodiscard]] inline Station assemble(render::Scene hall, bool varnish = false) {
    Station station;
    if (hall.nodes.empty())
        station.notes.push_back("Empty hall. The booking counter is missing");
    for (std::size_t i = 0; i < hall.nodes.size(); ++i)
        if (hall.nodes[i].name == "Seconds") {
            station.secondHand = static_cast<std::uint32_t>(i);
            station.secondHandRest = hall.nodes[i].local;
        }

    props::Builder b;
    const auto fontMap = b.texture(font::atlas());
    const auto emblemMap = b.texture(props::emblem());
    const auto finishes = props::finishes(b, emblemMap, varnish);
    auto& p = station.props;
    const auto place = [&](props::Shape shape, const std::string& name) {
        return shape.bake(b).place(b, name).index();
    };
    p.key = place(props::key(finishes), "Night Shift key");
    p.lever = place(props::leverFrame(finishes), "Night Shift route lever");
    p.leverArm = place(props::leverArm(finishes), "Night Shift lever arm");
    p.signalArm = place(props::signalArm(finishes), "Night Shift signal arm");
    p.signalLamp = place(props::signalLamp(finishes), "Night Shift signal lamp");
    p.monitor = place(props::monitor(finishes), "Night Shift monitor");
    p.camera = place(props::securityCamera(finishes), "Night Shift camera");
    p.lantern = place(props::lantern(finishes), "Tally lantern");
    auto uniform = props::uniform(finishes);
    for (std::size_t i = 0; i < uniform.size(); ++i)
        p.uniform[i] = place(std::move(uniform[i]), std::string("Clerk ") + props::clerk::names[i]);
    concourse::build(b);
    skyline::build(b);
    p.train = express::build(b);
    p.contact = contacts::build(b);
    auto parts = props::robotParts(finishes);
    for (std::size_t i = 0; i < parts.size(); ++i)
        p.robot[i] = place(std::move(parts[i]), std::string("Tally ") + props::robot::names[i]);
    const auto parcel = props::parcel(finishes).bake(b), spark = props::spark(finishes).bake(b);
    for (auto& node : p.parcels)
        node = parcel.place(b, "Night Shift parcel").index();
    for (auto& node : p.sparks)
        node = spark.place(b, "Night Shift spark").index();
    p.emblem = b.group(glm::mat4(1), {}, "Night Shift route emblem").index();
    const auto moteMap = b.texture(air::moteTexture());
    const auto moteFinish = b.material(air::moteMaterial(), {.albedo = moteMap});
    p.dust = b.group(glm::mat4(1), {}, "Night Shift dust").index();

    const auto range = render::appendStatic(hall, b.finish());
    surfaces::apply(hall, range);
    station.cutaway.prepare(hall, range.firstDraw);
    const auto rebase = [&](std::uint32_t& node) { node += range.firstNode; };
    for (auto* node : {&p.key, &p.lever, &p.leverArm, &p.signalArm, &p.signalLamp, &p.monitor, &p.camera,
                       &p.lantern, &p.train, &p.contact.left, &p.contact.right, &p.contact.body,
                       &p.contact.scenery, &p.emblem, &p.dust})
        rebase(*node);
    std::ranges::for_each(p.uniform, rebase);
    std::ranges::for_each(p.robot, rebase);
    std::ranges::for_each(p.parcels, rebase);
    std::ranges::for_each(p.sparks, rebase);
    p.feedMaterial = finishes.screen.index() + range.firstMaterial;
    p.font = fontMap.index() + range.firstTexture;
    station.emblemProjected =
        projectEmblem(hall, p.emblem, finishes.decal.index() + range.firstMaterial, station.notes);
    // Last, because static geometry cannot follow a deformation range.
    try {
        station.dust.attach(hall, p.dust, moteFinish.index() + range.firstMaterial);
    } catch (const std::exception& error) {
        station.notes.push_back(std::string("Dust is unavailable. ") + error.what());
    }
    station.scene = std::move(hall);
    return station;
}
} // namespace shift
