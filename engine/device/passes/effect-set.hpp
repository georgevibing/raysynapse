// SPDX-License-Identifier: MIT
#pragma once
// The effects of this renderer, one line for each. Every graphics API holds these objects and no other copy of them. How an
// effect works, and what it asks of the API, stands in its own header. Beside them an adapter holds what it links or creates in
// its own way: the open sky, weather, reflections and the shadows of hardware rays. The resolve of a camera (resolve.hpp)
// belongs to a number of samples, so each raster profile holds one.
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

namespace engine::gpu::passes {
// They prepare the scene for every view, and stay when another raster profile draws. `Clusters` is the pass that picks
// clusters, with what an API adds to it.
template <class Context, class Clusters = passes::selection::ClusterPass<Context>> struct SceneEffects {
    passes::deform::BendPass<Context> bends;                       // Bends pipes and ropes about their collars. Quality::computeBend.
    passes::deform::Skins<Context> skins;                          // Moves skinned vertices with their joints. Quality::skinning.
    passes::visibility::DepthPyramid<Context> farthest;            // The farthest depth of an area, which the next two test against.
    passes::visibility::HiddenObjects<Context> hiding;             // Leaves out objects behind others. Quality::occlusionCulling.
    passes::visibility::ViewWaits hideWaits;                       // How long culling of a view rests after it found no memory.
    Clusters picks;                                                // Picks the clusters that a view draws. Quality::virtualGeometry.
    std::unique_ptr<passes::field::Simulation<Context>> field;     // Steps the records of a game's own simulation. Quality::field.
    std::unique_ptr<passes::resolve::HostResolve<Context>> hosted; // Draws them, or runs the resolve of a game. Quality::resolve.
};

// They light, fill and finish the picture of a view.
template <class Context> struct ViewEffects {
    passes::lighting::LightBuffer<Context> lightBuffer; // Lamps, clusters of lamps and probes of the views of a frame.
    passes::lighting::PointPass<Context> lightPoints;   // Light at points of the picture, for bounce light and occlusion.
    passes::lighting::BouncePass<Context> bounce;       // Light that surfaces pass on to each other. Quality::diffuseGrid.
    passes::mixed::ContactPass<Context> contacts;       // Fine shadows where things touch. Quality::contactShadows.
    passes::occlusion::FieldPass<Context> occlusion;    // Soft darkness in corners. Quality::ambientOcclusion.
    passes::weather::AirVolume<Context> air;            // Fog and the haze of an open sky, as surfaces read them.
    passes::fog::VolumePass<Context> fog;               // Fog with light shafts. Quality::fogTile.
    passes::volume::SmokePass<Context> volumes;         // Smoke, fire and sparks. Quality::volumes.
    passes::scatter::ScatterPass<Context> scatter;      // Light that spreads below skin. Quality::scatterBlur.
    passes::transparency::SceneCopy<Context> sceneCopy; // The solid scene, as glass and water see it. Quality::lobes.
    passes::sky::PicturePass<Context> sky;              // The sky from a picture or an atmosphere. Quality::sky.
    passes::output::DisplayPass<Context> mapping;       // Exposure, bloom and tone mapping, SDR or HDR. Quality::outputPass.
    passes::focus::FocusPass<Context> focus;            // Blur in front of and behind the focus. Quality::focusBlur.
    passes::output::OutlinePass<Context> outlines;      // Lines around marked objects. Quality::outlineSamples.
    passes::output::DebugPass<Context> debugShapes;     // Lines and shapes for debugging. Quality::debugDraw.
    passes::output::HudPass<Context> hudPass;           // Sprites and text over the finished picture.
};

// Both, for an API that keeps them for as long as the pipeline lives.
template <class Context, class Clusters = passes::selection::ClusterPass<Context>>
struct EffectSet : SceneEffects<Context, Clusters>, ViewEffects<Context> {};

// A view goes away or gets other images, and no work that reads the old ones is left. `more` is what an adapter adds.
template <class Context, class... More> void releaseView(unsigned view, ViewEffects<Context>& set, More&... more) {
    released(view, set.lightPoints, set.contacts, set.occlusion, set.fog, set.volumes, set.scatter, set.sceneCopy, set.focus, set.outlines, more...);
}
} // namespace engine::gpu::passes
