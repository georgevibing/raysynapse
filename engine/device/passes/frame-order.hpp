// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

// The steps of one view, from its first command to its solid surfaces, and what must come before what. Each adapter
// records them in a sequence of its own. Those may differ wherever no rule below binds them, and a rule that holds for
// one API alone says why. A new step gets its name and its rules here first, then its place in every adapter.
namespace engine::gpu::passes::frame {

enum class Step : std::uint8_t {
    sky,         // The open sky, its light and the shadow of its clouds.
    lights,      // The copy of the light list.
    smoke,       // Fire and smoke move on, and lamps follow their fires.
    bounce,      // Light probes and bounce light.
    edits,       // Edited vertices, where the list of the view copies them.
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
    ambient,     // Occlusion of this view. That of the next view follows the scene.
    rays,        // Traced shadows.
    contacts,    // Contact shadows.
    opaque       // The solid surfaces. They show what every step before has made, so none may follow.
};
inline constexpr std::array<std::string_view, 22> names{
    "sky",   "lights",     "smoke",    "bounce",     "edits",    "pose",        "trees", "pages",  "sun",     "air",  "fog",
    "smokeLight", "clusters", "visibility", "surfaces", "reflections", "depth", "points", "ambient", "rays", "contacts", "opaque"};
static_assert(names.size() == std::size_t(Step::opaque) + 1 && names.back() == "opaque");

enum Api : std::uint8_t { d3d12 = 1, webgpu = 2, vulkan = 4, every = 7 };

// Where the capture for reflections stands to the first depth of the view. After it, short programs shade only what is
// in front. But glass in the capture writes into that depth, and later steps then need a whole one drawn again. Vulkan has
// no such programs. Its capture comes first with a depth of its own, and what the first depth draws stays good.
inline constexpr Api depthLeads = Api(d3d12 | webgpu), captureLeads = vulkan;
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
    // Points, traced shadows and contact shadows have no order among themselves. Each writes its own part of one buffer.
    Rule{points, ambient, every, "Occlusion of the same view is read at its light points"},
};

// What an adapter reports while it records a view. It costs nothing unless the build checks it, and builds with tests do.
#ifdef ENGINE_CHECK_FRAME_ORDER
inline constexpr bool checking = true;
#else
inline constexpr bool checking = false;
#endif
template <Api api, bool checks = checking> class Order {
    std::uint32_t done = 0;

  public:
    constexpr void operator()(Step step) {
        if constexpr (checks) {
            if (done >> unsigned(opaque) & 1)
                throw std::logic_error("The step " + std::string(names[std::size_t(step)]) + " of a view comes after its solid surfaces, which show what the steps before have made");
            for (const auto& rule : rules)
                if (rule.before == step && rule.on & api && done >> unsigned(rule.after) & 1)
                    throw std::logic_error("The step " + std::string(names[std::size_t(step)]) + " of a view comes after " +
                                           std::string(names[std::size_t(rule.after)]) + ". " + std::string(rule.reason));
            done |= 1u << unsigned(step);
        }
    }
};

} // namespace engine::gpu::passes::frame
