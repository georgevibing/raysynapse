// SPDX-License-Identifier: MIT
#pragma once

#include "mixed.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

// The steps of one view, from its first command to the finished scene, and what must come before what. record() walks
// them in the one order that all APIs share, and an adapter says what a step is. A new step gets its name, its rules and
// its place in the order here first, then its case in every adapter. What makes a picture of the scene, from the resolve
// to the last pass, has its order in output.hpp.
namespace engine::gpu::passes::frame {

enum class Step : std::uint8_t {
    sky,         // The open sky, its light and the shadow of its clouds.
    lights,      // The copy of the light list.
    smoke,       // Fire and smoke move on, and lamps follow their fires.
    bounce,      // Light probes and bounce light.
    edits,       // Edited vertices, where the list of the view copies them. The others copy them before the view.
    pose,        // Skinned and bent vertices.
    trees,       // Ray structures of the camera and of traced shadows.
    pages,       // Shadow pages and cascades.
    sun,         // The reflective shadow map.
    air,         // Shelter, mist and wet ground.
    fog,
    smokeLight,  // The light on the smoke.
    clusters,    // The pieces that the camera draws.
    visibility,  // A first depth, and what it hides.
    surfaces,    // The mirrored view and the surfaces that reflect.
    reflections, // The trace from those surfaces.
    depth,       // The camera depth, where nothing has left a whole one.
    points,      // Light points.
    ambient,     // Occlusion of this view.
    rays,        // Traced shadows.
    contacts,    // Contact shadows.
    opaque,      // The solid surfaces. They show what every step above has made. Every step below adds to them.
    skin,        // Skin whose light scatters.
    snapshot,    // The solid picture and its reflections, as an upscaler compares them later.
    clouds,      // Clouds that hang in front of something solid.
    front,       // Glass, blended surfaces and smoke, from far to near.
    masks,       // What an upscaler has to know about the steps since the snapshot.
    nextAmbient  // Occlusion that the next view reads.
};
inline constexpr std::array<std::string_view, 28> names{
    "sky",   "lights",     "smoke",    "bounce",     "edits",    "pose",        "trees", "pages",  "sun",     "air",  "fog",
    "smokeLight", "clusters", "visibility", "surfaces", "reflections", "depth", "points", "ambient", "rays", "contacts", "opaque",
    "skin", "snapshot", "clouds", "front", "masks", "nextAmbient"};
static_assert(names.size() == std::size_t(Step::nextAmbient) + 1 && names[std::size_t(Step::opaque)] == "opaque" && names.back() == "nextAmbient");

enum Api : std::uint8_t { d3d12 = 1, webgpu = 2, vulkan = 4, vulkanAgain = 8, every = 15 };

// Where the capture for reflections stands to the first depth of the view. After it, short programs shade only what is
// in front. But glass in the capture writes into that depth, and later steps then need a whole one drawn again. Vulkan has
// no such programs. Its capture comes first with a depth of its own, and what the first depth draws stays good. But where
// clusters look again (vulkanAgain), that depth finds the ones that an older one had hidden, and the capture needs them.
inline constexpr Api depthLeads = Api(d3d12 | webgpu | vulkanAgain), captureLeads = vulkan;
static_assert((depthLeads | captureLeads) == every && (depthLeads & captureLeads) == 0);

struct Rule {
    Step before, after;
    Api on;
    std::string_view reason;
};
using enum Step;
inline constexpr std::array rules{
    Rule{sky, lights, every, "The light list takes the light of the sky"},
    Rule{sky, smoke, every, "Smoke stands in the shadow of the clouds"},
    Rule{sky, bounce, every, "Probes take the light of the sky and the shadow of its clouds"},
    Rule{sky, air, every, "Mist and far air take the light of the sky"},
    Rule{sky, fog, every, "Fog takes the light of the sky"},
    Rule{lights, smoke, every, "A fire sets the brightness of its lamps in the list. A later copy would undo it"},
    Rule{lights, bounce, every, "Probes read the lamps, and their field lies in the same buffer"},
    Rule{smoke, bounce, every, "Probes read the lamps that follow a fire"},
    Rule{smoke, smokeLight, every, "The light falls on the smoke of this frame"},
    Rule{edits, pose, every, "Posing reads the edited vertices"},
    Rule{edits, trees, every, "Ray structures read the edited vertices"},
    Rule{edits, pages, every, "Shadows show the edited meshes"},
    // The probes of the other two trace a tree that the processor builds. It lies in the light list and holds no pose.
    Rule{pose, bounce, d3d12, "Hardware probes trace ray structures over the vertices of this pose"},
    Rule{pose, trees, every, "Ray structures hold the pose of this frame"},
    Rule{pose, pages, every, "A shadow shows the pose of this frame"},
    Rule{pose, sun, every, "Reflected sunlight leaves from the pose of this frame"},
    Rule{pose, visibility, every, "The camera shows the pose of this frame"},
    Rule{pose, surfaces, every, "Reflections show the pose of this frame"},
    Rule{pose, depth, every, "The camera shows the pose of this frame"},
    Rule{trees, rays, every, "Shadow rays trace them"},
    Rule{pages, fog, every, "Fog looks up the sun there"},
    Rule{pages, smokeLight, every, "Smoke looks up the sun there"},
    Rule{pages, surfaces, every, "The mirrored view is lit"},
    Rule{sun, fog, every, "Fog looks up the sun there when no pages are reserved"},
    Rule{sun, smokeLight, every, "Smoke looks up the sun there when no pages are reserved"},
    Rule{sun, surfaces, every, "The mirrored view is lit"},
    Rule{air, fog, every, "Both write into the volume of the view, and the weather opens it"},
    Rule{fog, surfaces, every, "The mirrored view shows the air"},
    Rule{clusters, visibility, every, "The first depth draws the picked pieces"},
    Rule{clusters, surfaces, every, "The camera's own surfaces draw the picked pieces"},
    Rule{clusters, depth, every, "The camera depth draws the picked pieces"},
    Rule{visibility, surfaces, depthLeads, "The capture starts from the first depth"},
    Rule{surfaces, visibility, captureLeads, "The capture clears the camera depth, which later steps read"},
    Rule{reflections, visibility, captureLeads, "The trace reads the depth of the capture, which the first depth replaces"},
    Rule{surfaces, reflections, every, "The trace starts at these surfaces"},
    Rule{surfaces, depth, every, "The capture can leave a part of the camera depth. The whole one follows"},
    Rule{reflections, depth, every, "The trace reads the depth of the capture, which the camera depth replaces"},
    Rule{bounce, points, every, "Light points read the probes of this frame"},
    Rule{visibility, points, every, "Light points stand on the camera depth"},
    Rule{visibility, ambient, every, "Occlusion reads the camera depth"},
    Rule{visibility, rays, every, "Shadow rays start on the camera depth"},
    Rule{visibility, contacts, every, "Contact shadows march over the camera depth"},
    Rule{depth, points, every, "Light points stand on the camera depth"},
    Rule{depth, ambient, every, "Occlusion reads the camera depth"},
    Rule{depth, rays, every, "Shadow rays start on the camera depth"},
    Rule{depth, contacts, every, "Contact shadows march over the camera depth"},
    // Points, traced shadows and contact shadows are free among themselves. Each writes its own part of one buffer.
    Rule{points, ambient, every, "Occlusion of the same view is read at its light points"},
    Rule{skin, snapshot, every, "Skin is a part of the solid picture"},
    Rule{skin, clouds, every, "Clouds hang in front of skin too"},
    Rule{skin, front, every, "Glass shows the skin behind it"},
    Rule{snapshot, clouds, every, "The masks count clouds as something in front"},
    Rule{snapshot, front, every, "The masks compare the picture with one that has nothing in front"},
    Rule{clouds, front, every, "Glass, blended surfaces and smoke come in front of all clouds"},
    Rule{front, masks, every, "The masks show what these cover"},
    Rule{front, nextAmbient, every, "Glass can write into the depth that occlusion reads"},
};

// The first rule that these steps break. Empty when they keep all.
constexpr std::string_view broken(std::span<const Step> steps, Api api) {
    for (std::size_t i = 0; i < steps.size(); ++i)
        for (const auto step : steps.subspan(i + 1)) {
            if (steps[i] >= opaque && step <= opaque)
                return "The solid surfaces show what some steps have made, and the others add to them";
            for (const auto& rule : rules)
                if (rule.on & api && rule.after == steps[i] && rule.before == step)
                    return rule.reason;
        }
    return {};
}

inline constexpr std::array shared{sky, lights, smoke, edits, pose, trees, bounce, pages, sun, air, fog, smokeLight, clusters,
                                   visibility, surfaces, reflections, depth, contacts, rays, points, ambient, opaque,
                                   skin, snapshot, clouds, front, masks, nextAmbient};
template <Api api> inline constexpr auto order = [] {
    auto steps = shared;
    if (api & captureLeads) {
        const auto first = std::ranges::find(steps, visibility);
        std::rotate(first, first + 1, first + 3); // Behind the capture and its trace.
    }
    return steps;
}();
static_assert(shared.size() == names.size() && broken(order<d3d12>, d3d12).empty() && broken(order<webgpu>, webgpu).empty() &&
              broken(order<vulkan>, vulkan).empty() && broken(order<vulkanAgain>, vulkanAgain).empty());

// What a view has. A step that is not here comes in every view, and its adapter knows whether there is work.
struct Has {
    bool sky = false, lights = false, bounce = false, pages = false, sun = false, clusters = false, reflections = false;
    bool skin = false, clouds = false;
    bool contacts = false, rays = false, points = false, ambient = false, nextAmbient = false; // As the camera has them.

    constexpr bool operator()(Step step) const {
        switch (step) {
        case Step::sky: return sky;
        case Step::lights: return lights;
        case Step::bounce: return bounce;
        case Step::pages: return pages;
        case Step::sun: return sun;
        case Step::clusters: return clusters;
        case Step::surfaces:
        case Step::reflections: return reflections;
        case Step::contacts: return contacts;
        case Step::rays: return rays;
        case Step::points: return points;
        case Step::ambient: return ambient;
        case Step::skin: return skin;
        case Step::clouds: return clouds;
        case Step::nextAmbient: return nextAmbient;
        default: return true;
        }
    }
};
// Records a view. `act` gets each step in turn and returns false when the view ends there, as record() then does.
template <Api api, class Act> constexpr bool record(const Has& has, Act&& act, std::span<const Step> steps = order<api>) {
    return std::ranges::all_of(steps, [&](Step step) { return !has(step) || act(step); });
}
template <Api api, class Act> bool record(Has has, const mixed::Camera& camera, Act&& act) {
    has.contacts = camera.contacts.count != 0;
    has.rays = camera.view.traced;
    has.points = camera.view.points;
    has.ambient = camera.ambient == mixed::Occlusion::current;
    has.nextAmbient = camera.ambient == mixed::Occlusion::next;
    return record<api>(has, act);
}

} // namespace engine::gpu::passes::frame
