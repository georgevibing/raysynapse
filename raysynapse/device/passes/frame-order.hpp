// SPDX-License-Identifier: MIT
#pragma once

#include "mixed.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

// The steps of one view, from the sky to the finished scene, and their dependencies. Scene edits are uploaded before the
// first step. Vulkan also records fields there, and the other two APIs after the last step. record() runs the steps in an
// order that all APIs share, with one difference, see captureLeads. frame-steps.hpp implements the steps. A new step needs
// its name, its rules and its place in the order here, then its case there. The passes after the scene, from the resolve
// on, are ordered in output.hpp.
namespace raysynapse::gpu::passes::frame {

enum class Step : std::uint8_t {
    sky,         // The open sky, its light and its cloud shadow.
    lights,      // Upload of the light list.
    smoke,       // Simulation of fire and smoke, and the lamps that follow a flame.
    bounce,      // Light probes and bounce light.
    pose,        // Skinned and bent vertices.
    trees,       // Acceleration structures of the camera and of ray-traced shadows.
    pages,       // Shadow pages and cascades.
    sun,         // The reflective shadow map.
    air,         // Rain occlusion, mist and wet ground.
    fog,
    smokeLight,  // Lighting of the smoke.
    clusters,    // Cluster selection for the camera.
    visibility,  // First depth pass and occlusion culling.
    surfaces,    // The mirrored view, and the surface attributes for reflections.
    reflections, // Reflection tracing from those surfaces.
    depth,       // Camera depth, if no earlier step has drawn all of it.
    points,      // Light points.
    ambient,     // Ambient occlusion of this view.
    rays,        // Ray-traced shadows.
    contacts,    // Contact shadows.
    opaque,      // Solid surfaces. They use the results of every step above, and every step below adds to them.
    skin,        // Skin with subsurface scattering.
    snapshot,    // Copy of the solid scene and its reflections, for the masks of an upscaler.
    clouds,      // Clouds in front of solid surfaces.
    front,       // Glass, blended surfaces and smoke, back to front.
    masks,       // Upscaler masks for the steps since the snapshot.
    nextAmbient  // Ambient occlusion for the next view.
};
inline constexpr std::array<std::string_view, 27> names{
    "sky", "lights", "smoke", "bounce", "pose", "trees", "pages", "sun", "air", "fog", "smokeLight", "clusters", "visibility",
    "surfaces", "reflections", "depth", "points", "ambient", "rays", "contacts", "opaque", "skin", "snapshot", "clouds",
    "front", "masks", "nextAmbient"};
static_assert(names.size() == std::size_t(Step::nextAmbient) + 1 && names[std::size_t(Step::opaque)] == "opaque" && names.back() == "nextAmbient");

enum Api : std::uint8_t { d3d12 = 1, webgpu = 2, vulkan = 4, vulkanAgain = 8, every = 15 };

// Order of the reflection capture and the first depth of the view. After the first depth, short programs shade only the
// visible surfaces, but glass in the capture writes into that depth, and later steps then need a complete one. Vulkan has
// no such programs: its capture comes first with its own depth, and the first depth stays valid. With a second cluster
// round (vulkanAgain) the first depth finds clusters that the older one had hidden, and the capture needs them.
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
    // On the other two APIs probes trace a tree that the CPU builds. It is part of the light list and has no poses.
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
    // Points, traced shadows and contact shadows are independent. Each writes its own part of one buffer.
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

// The first rule that these steps violate. Empty if they satisfy all rules.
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

inline constexpr std::array shared{sky, lights, smoke, pose, trees, bounce, pages, sun, air, fog, smokeLight, clusters,
                                   visibility, surfaces, reflections, depth, contacts, rays, points, ambient, opaque,
                                   skin, snapshot, clouds, front, masks, nextAmbient};
template <Api api> inline constexpr auto order = [] {
    auto steps = shared;
    if (api & captureLeads) {
        const auto first = std::ranges::find(steps, visibility);
        std::rotate(first, first + 1, first + 3); // After the capture and its trace.
    }
    return steps;
}();
static_assert(shared.size() == names.size() && broken(order<d3d12>, d3d12).empty() && broken(order<webgpu>, webgpu).empty() &&
              broken(order<vulkan>, vulkan).empty() && broken(order<vulkanAgain>, vulkanAgain).empty());

// The optional steps of a view. All other steps run in every view, and their case in frame-steps.hpp or the before() of the
// backend decides whether there is work.
struct Has {
    bool sky = false, lights = false, bounce = false, pages = false, sun = false, clusters = false, reflections = false;
    bool skin = false, clouds = false;
    bool contacts = false, rays = false, points = false, ambient = false, nextAmbient = false; // As in the camera.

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
// Records a view. Calls `act` for each step in order. If it returns false the view ends, and record() returns false.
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

} // namespace raysynapse::gpu::passes::frame
