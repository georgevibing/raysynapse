// SPDX-License-Identifier: MIT
#pragma once

#include "ambient-occlusion.hpp"
#include "contact-shadows.hpp"
#include "depth-pyramid.hpp"
#include "hidden-objects.hpp"
#include "light-points.hpp"
#include "scene-view.hpp"

// The steps of frame-order.hpp that read the camera depth: occlusion culling, and the lighting passes before the solid
// surfaces. The view provides the images of each effect, and `work` rejects one that runs before the depth is complete.
namespace raysynapse::gpu::passes::scene {

// Draws the depth of predicted occluders, tests the rest against it, and draws the depth of what is visible.
// `depth(before)` draws one of the two, and `before` selects the second. `picks` is used only for clusters with occlusion,
// and can be null.
template<RunsEffects View, class Clusters, class Depth>
void visibleParts(View& view, mixed::Recording& work, visibility::Rounds& rounds, visibility::DepthPyramid<typename View::Gpu>& farthest,
                  Clusters* picks, visibility::HiddenObjects<typename View::Gpu>& hiding, Depth&& depth) {
    rounds.recover([&] { depth(false); }, [&] {
        auto recorder = view.recorder();
        farthest.record(view.gpu(), recorder, view.slot(), view.samples(), view.lent(Image::depth));
    }, [&] {
        auto recorder = view.recorder();
        picks->pickAgain(view.gpu(), recorder);
    }, [&] {
        auto recorder = view.recorder();
        hiding.record(view.gpu(), recorder, farthest.texels(view.slot()));
    }, [&](bool missing) {
        if (missing)
            depth(true);
        if (rounds.reloads()) // Otherwise the depth has the first round only, and the camera pass starts again.
            work.stored(view.inputs(), mixed::Producer::visibility);
    });
}

// Contact shadows from the camera depth, into the light buffer.
template<RunsEffects View>
void contactShadows(View& view, mixed::Recording& work, mixed::ContactPass<typename View::Gpu>& marches) {
    work.shade(view.binding(), [&](const mixed::Contacts& plan) {
        auto recorder = view.recorder();
        marches.record(view.gpu(), recorder, view.slot(), view.samples(), view.lent(Image::depth), view.lent(Image::light, true), plan);
    });
}

// Ray-traced shadows of the sun and lamps from the camera depth, into the same buffer, if the device supports them. `trace`
// records them.
template<RunsEffects View, class Trace>
void shadowRays(View& view, mixed::Recording& work, Trace&& trace) {
    work.sample(view.inputs(), mixed::Reader::rays, [&] {
        auto recorder = view.recorder();
        recorder.begin("Shadow rays");
        trace();
        recorder.end();
    });
}

// Probe lighting at light points on the camera depth, into the same buffer.
template<RunsEffects View>
void lightPoints(View& view, mixed::Recording& work, lighting::PointPass<typename View::Gpu>& points, const detail::PointFrame& frame,
                 const lighting::Points& plan) {
    work.sample(view.inputs(), mixed::Reader::points, [&] {
        auto recorder = view.recorder();
        points.record(view.gpu(), recorder, view.slot(), view.samples(), view.lent(Image::depth), view.lent(Image::light, true), frame, lighting::draws(plan));
    });
}

// Ambient occlusion: before the solid surfaces for this view, or after all draws for the next one. `lens` comes from
// pending(), and `trees` are those of FieldPass::Loans.
template<RunsEffects View>
void ambientOcclusion(View& view, mixed::Recording& work, occlusion::FieldPass<typename View::Gpu>& field, const detail::OcclusionFrame& lens,
                      std::span<const typename View::Gpu::Source> trees = {}) {
    const auto record = [&] {
        auto clouds = cloudMap(view);
        if (!given(clouds)) // The program does not read it, so any buffer can be bound.
            clouds = view.lent(Image::light);
        auto recorder = view.recorder();
        field.record(view.gpu(), recorder, view.slot(),
                     {.depth = view.lent(Image::depth), .motion = view.lent(Image::motion), .light = view.lent(Image::light), .clouds = clouds.source, .scene = trees}, lens);
    };
    if (field.current())
        work.sample(view.inputs(), mixed::Reader::ambient, record);
    else
        record();
}

} // namespace raysynapse::gpu::passes::scene
