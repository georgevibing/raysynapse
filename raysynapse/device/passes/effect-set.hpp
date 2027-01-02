// SPDX-License-Identifier: MIT
#pragma once
// The effects of this renderer, one line for each. Every graphics API owns exactly these objects. Each header describes how
// its effect works and what it needs from the API. Each backend additionally owns what it links or creates in its own way:
// the open sky, weather, reflections and ray-traced shadows. The resolve of a camera (resolve.hpp) depends on the sample
// count, so each raster profile has one.
#include "air-volume.hpp"
#include "ambient-occlusion.hpp"
#include "bend.hpp"
#include "clusters.hpp"
#include "contact-shadows.hpp"
#include "debug-draw.hpp"
#include "depth-pyramid.hpp"
#include "diffuse-light.hpp"
#include "display.hpp"
#include "field-simulation.hpp"
#include "focus.hpp"
#include "fog-volume.hpp"
#include "hidden-objects.hpp"
#include "host-resolve.hpp"
#include "hud.hpp"
#include "light-buffer.hpp"
#include "light-points.hpp"
#include "outline.hpp"
#include "scatter.hpp"
#include "scene-copy.hpp"
#include "skinning.hpp"
#include "sky-picture.hpp"
#include "smoke.hpp"
#include "submission.hpp"
#include "visibility.hpp"
#include <memory>

namespace raysynapse::gpu::passes {
// Shared by all views, and kept when the raster profile changes. `Clusters` is the pass that selects clusters, with what an
// API adds to it.
template <class Context, class Clusters = passes::selection::ClusterPass<Context>> struct SceneEffects {
    passes::deform::BendPass<Context> bends;                       // Bends pipes and ropes at their collars. Quality::computeBend.
    passes::deform::Skins<Context> skins;                          // Linear blend skinning. Quality::skinning.
    passes::visibility::DepthPyramid<Context> farthest;            // Farthest-depth pyramid, for the next two.
    passes::visibility::HiddenObjects<Context> hiding;             // Occlusion culling of objects. Quality::occlusionCulling.
    passes::visibility::ViewWaits hideWaits;                       // Waiting time of each view after culling found no memory.
    Clusters picks;                                                // Cluster selection per view. Quality::virtualGeometry.
    std::unique_ptr<passes::field::Simulation<Context>> field;     // Steps the records of a host simulation. Quality::field.
    std::unique_ptr<passes::resolve::HostResolve<Context>> hosted; // Draws them, or runs a host resolve. Quality::resolve.
};

// Per view: lighting, atmosphere and image effects.
template <class Context> struct ViewEffects {
    passes::lighting::LightBuffer<Context> lightBuffer; // Lamps, lamp clusters and probes of the views of a frame.
    passes::lighting::PointPass<Context> lightPoints;   // Lighting at screen-space points, for bounce light and occlusion.
    passes::lighting::BouncePass<Context> bounce;       // Indirect light between surfaces. Quality::diffuseGrid.
    passes::mixed::ContactPass<Context> contacts;       // Contact shadows. Quality::contactShadows.
    passes::occlusion::FieldPass<Context> occlusion;    // Ambient occlusion. Quality::ambientOcclusion.
    passes::weather::AirVolume<Context> air;            // Fog and the haze of an open sky, as surfaces read them.
    passes::fog::VolumePass<Context> fog;               // Volumetric fog with light shafts. Quality::fogTile.
    passes::volume::SmokePass<Context> volumes;         // Smoke, fire and sparks. Quality::volumes.
    passes::scatter::ScatterPass<Context> scatter;      // Subsurface scattering blur. Quality::scatterBlur.
    passes::transparency::SceneCopy<Context> sceneCopy; // Copy of the solid scene for glass and water. Quality::lobes.
    passes::sky::PicturePass<Context> sky;              // The sky from an image or an atmosphere. Quality::sky.
    passes::output::DisplayPass<Context> mapping;       // Exposure, bloom and tone mapping, SDR or HDR. Quality::outputPass.
    passes::focus::FocusPass<Context> focus;            // Depth of field. Quality::focusBlur.
    passes::output::OutlinePass<Context> outlines;      // Outlines of marked objects. Quality::outlineSamples.
    passes::output::DebugPass<Context> debugShapes;     // Lines and shapes for debugging. Quality::debugDraw.
    passes::output::HudPass<Context> hudPass;           // Sprites and text over the final image.
};

// Both, for an API that keeps them for the lifetime of the pipeline.
template <class Context, class Clusters = passes::selection::ClusterPass<Context>>
struct EffectSet : SceneEffects<Context, Clusters>, ViewEffects<Context> {};

// Call when a view is removed or gets new images, and no submitted work reads the old ones. `more`: backend additions.
template <class Context, class... More> void releaseView(unsigned view, ViewEffects<Context>& set, More&... more) {
    released(view, set.lightPoints, set.contacts, set.occlusion, set.fog, set.volumes, set.scatter, set.sceneCopy, set.focus, set.outlines, more...);
}
} // namespace raysynapse::gpu::passes
