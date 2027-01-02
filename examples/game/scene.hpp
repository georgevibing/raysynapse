// SPDX-License-Identifier: MIT
// Night Shift scene assembly. Loads the existing Night Line hall, appends the
// game props after it and projects the route emblem onto its floor tiles.
#pragma once

#include "icons.hpp"
#include "air.hpp"
#include "cutaway.hpp"
#include "props.hpp"
#include "concourse.hpp"
#include "contacts.hpp"
#include "express.hpp"
#include "skyline.hpp"
#include "surfaces.hpp"

#include <raysynapse/animation/import.hpp>
#include <raysynapse/assets/pack.hpp>
#include <raysynapse/render/append.hpp>
#include <raysynapse/render/fx.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace shift {
namespace render = raysynapse::render;

// Placement in the pack's frame. Metres, Y up, the ticket counter faces +Z
// and its brass top lies at 1.108 m between z 0 and 0.87.
namespace layout {
inline constexpr float counterTop = 1.108f, counterDepth = .87f, counterHalfWidth = 2.14f;
inline constexpr float eyeHeight = 1.62f, reach = 2.2f, bodyRadius = .25f;
inline constexpr float hallDepth = 7.75f; // From the counter to the great window.
inline constexpr glm::vec3 start{0, eyeHeight, 2.3f};
inline constexpr glm::vec3 key{.155f, counterTop + .0101f, .752f}, lever{.36f, counterTop, .60f},
    robot{.70f, counterTop, .60f}, monitor{1.09f, counterTop, .47f}, signal{-.27f, counterTop, .55f},
    ticket{.60f, counterTop, .765f}, camera{-3.48f, 3.2f, 4.26f}, cameraTarget{-.1f, .85f, 1.f},
    emblem{0, 0, 1.45f};
inline constexpr float keyYaw = 3.02f, leverYaw = -.10f, robotYaw = -.12f, monitorYaw = -.34f, signalYaw = .35f,
                       ticketYaw = .16f, emblemRadius = .6f;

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
    std::uint32_t key{}, fob{}, lever{}, leverArm{}, leverCatch{}, signalLamp{}, signal{}, signalLens{},
        ticket{}, monitor{}, camera{}, lantern{}, lanternGlass{}, eyes{}, smile{}, leaving{}, train{}, emblem{}, dust{};
    std::array<std::uint32_t, 2> eye{}, upperLid{}, lowerLid{}; // Left, then right.
    std::uint32_t winder{};
    contacts::Set contact{};
    std::array<std::uint32_t, props::clerk::count> uniform{};
    std::array<std::uint32_t, props::robot::count> robot{};
    std::array<std::uint32_t, parcelSlots> parcels{};
    std::array<std::uint32_t, sparkSlots> sparks{};
    std::uint32_t feedMaterial{}, signs{};
};

struct Station {
    render::Scene scene;
    Props props;
    Cutaway cutaway;
    raysynapse::animation::SkinnedMesh<raysynapse::animation::Rig> clerk; // Uniform, gloves and boots.
    air::Dust dust;                          // Not ready when attaching failed. The reason is in notes.
    std::optional<std::uint32_t> secondHand; // The clock hand baked into the hall pack.
    glm::mat4 secondHandRest{1};
    bool emblemProjected = false;
    std::vector<std::string> notes; // Non-fatal fallbacks taken while loading.
};

// Throws with the pack path and a rebuild hint. The caller shows the message.
[[nodiscard]] inline render::Scene loadHall(const std::filesystem::path& pack, std::size_t deferTextureBytes = 0) {
    try {
        // The hall stays on disk for the life of the game, including a device restart.
        return raysynapse::assets::loadScene(pack, {.deferTextureBytes = deferTextureBytes});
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

// Append the models and effects, then rebase every stored index into the combined scene.
// Topology is final on return, so create the world, renderers and device after.
[[nodiscard]] inline Station assemble(render::Scene hall, const Crew& crew, bool varnish = false) {
    Station station;
    if (hall.nodes.empty())
        station.notes.push_back("Empty hall. The booking counter is missing");
    for (std::size_t i = 0; i < hall.nodes.size(); ++i)
        if (hall.nodes[i].name == "Seconds") {
            station.secondHand = static_cast<std::uint32_t>(i);
            station.secondHandRest = hall.nodes[i].local;
        }

    props::Builder b;
    const auto signs = b.texture(icons::atlas());
    const auto emblemMap = b.texture(props::emblem());
    const auto finishes = props::finishes(b, emblemMap, varnish);
    props::Models models(b, crew.models);
    auto& p = station.props;
    const auto place = [&](std::string_view model, const std::string& name) {
        return props::Model{models.parts(model)}.place(b, name).index();
    };
    p.key = place("Key", "Night Shift key");
    p.fob = place("Fob", "Night Shift key fob");
    p.lever = place("Lever frame", "Night Shift route lever");
    p.leverArm = place("Lever arm", "Night Shift lever arm");
    p.leverCatch = place("Lever latch", "Night Shift lever catch");
    p.signalLamp = place("Pilot", "Night Shift signal lamp");
    p.signal = place("Signal", "Night Shift signal");
    p.signalLens = place("Signal lens", "Night Shift signal lens");
    p.ticket = place("Ticket", "Night Shift ticket");
    p.monitor = place("Monitor", "Night Shift monitor");
    p.camera = place("Camera", "Night Shift camera");
    p.lantern = place("Lantern", "Tally lantern");
    p.lanternGlass = place("Lantern glass", "Tally lantern glass");
    p.eyes = place("Tally eyes", "Tally eyes");
    p.smile = place("Tally smile", "Tally smile");
    // The clerk's head and buttoned tunic are rigid. A skin covers the joints.
    for (std::size_t i = 0; i < p.uniform.size(); ++i) {
        const auto name = std::string("Clerk ") + props::clerk::names[i];
        const bool solid = i == props::clerk::chest || i == props::clerk::head;
        p.uniform[i] = solid ? place(name, name) : b.group(glm::mat4(1), {}, name).index();
    }
    p.winder = place("Clerk Winder", "Clerk Winder");
    for (std::size_t i = 0; i < 2; ++i) {
        const std::string side = i ? ".R" : ".L";
        p.eye[i] = place("Clerk Eye" + side, "Clerk Eye" + side);
        p.upperLid[i] = place("Clerk LidTop" + side, "Clerk LidTop" + side);
        p.lowerLid[i] = place("Clerk LidLow" + side, "Clerk LidLow" + side);
    }
    concourse::build(b);
    skyline::build(b);
    p.train = express::build(b);
    p.contact = contacts::build(b);
    for (std::size_t i = 0; i < p.robot.size(); ++i) {
        const auto name = std::string("Tally ") + props::robot::names[i];
        p.robot[i] = place(name, name);
    }
    const auto spark = props::spark(finishes).bake(b);
    auto parcel = props::Model{models.parts("Parcel")}, leaving = parcel;
    parcel.with(props::parcelTicket(), finishes.label, b);
    p.leaving = leaving.with(props::parcelTicket(), finishes.leaving, b).place(b, "Night Shift lifted parcel").index();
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
    for (auto* node : {&p.key, &p.fob, &p.lever, &p.leverArm, &p.leverCatch, &p.signalLamp, &p.signal, &p.signalLens,
                       &p.ticket, &p.monitor, &p.camera, &p.lantern, &p.lanternGlass, &p.eyes, &p.smile, &p.leaving, &p.winder,
                       &p.train, &p.contact.left, &p.contact.right, &p.contact.body, &p.contact.scenery, &p.emblem,
                       &p.dust})
        rebase(*node);
    for (auto* pair : {&p.eye, &p.upperLid, &p.lowerLid})
        std::ranges::for_each(*pair, rebase);
    std::ranges::for_each(p.uniform, rebase);
    std::ranges::for_each(p.robot, rebase);
    std::ranges::for_each(p.parcels, rebase);
    std::ranges::for_each(p.sparks, rebase);
    p.feedMaterial = models.material("Night Shift security feed").index() + range.firstMaterial;
    p.signs = signs.index() + range.firstTexture;
    station.emblemProjected =
        projectEmblem(hall, p.emblem, finishes.decal.index() + range.firstMaterial, station.notes);
    // Last, because static geometry cannot follow a deformation range.
    try {
        station.dust.attach(hall, p.dust, moteFinish.index() + range.firstMaterial);
    } catch (const std::exception& error) {
        station.notes.push_back(std::string("Dust is unavailable. ") + error.what());
    }
    // The rig names its finishes. Draw them with the maps the other models use.
    const auto rigMaterials = hall.materials.size();
    station.clerk = raysynapse::animation::appendActor(hall, crew.clerk);
    for (std::uint32_t i = 0; i < station.clerk.drawCount; ++i) {
        auto& draw = hall.draws[station.clerk.firstDraw + i];
        const auto& name = hall.materials[draw.material].name;
        for (std::size_t k = range.firstMaterial; k < rigMaterials; ++k)
            if (hall.materials[k].name == name) {
                draw.material = static_cast<std::uint32_t>(k);
                break;
            }
    }
    station.scene = std::move(hall);
    return station;
}
} // namespace shift
