// SPDX-License-Identifier: MIT
#pragma once

#include "ambient-occlusion.hpp"
#include "contact-shadows.hpp"
#include "depth-pyramid.hpp"
#include "hidden-objects.hpp"
#include "light-points.hpp"
#include "scene-view.hpp"

// The steps of frame-order.hpp that read the depth of the camera: what it hides, and the light that comes before the solid
// surfaces. The view gives each effect its images, and `work` refuses one that comes before the depth is whole.
namespace engine::gpu::passes::scene {

// The depth of what should stand in front, what that hides, and the depth of the rest. `depth(before)` draws one of the two,
// and `before` says that it goes on with the first. `picks` is only asked where clusters can hide, and can be null elsewhere.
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
        if (rounds.reloads()) // Otherwise the depth has the first round alone, and the camera starts again.
            work.stored(view.inputs(), mixed::Producer::visibility);
    });
}

// The shade of small things over the depth, in the light buffer.
template<RunsEffects View>
void contactShadows(View& view, mixed::Recording& work, mixed::ContactPass<typename View::Gpu>& marches) {
    work.shade(view.binding(), [&](const mixed::Contacts& plan) {
        auto recorder = view.recorder();
        marches.record(view.gpu(), recorder, view.slot(), view.samples(), view.lent(Image::depth), view.lent(Image::light, true), plan);
    });
}

// The shade of the sun and of lamps by rays from the depth, in the same buffer, where the card traces. `trace` records them.
template<RunsEffects View, class Trace>
void shadowRays(View& view, mixed::Recording& work, Trace&& trace) {
    work.sample(view.inputs(), mixed::Reader::rays, [&] {
        auto recorder = view.recorder();
        recorder.begin("Shadow rays");
        trace();
        recorder.end();
    });
}

// The light of the probes at points on the depth, in the same buffer.
template<RunsEffects View>
void lightPoints(View& view, mixed::Recording& work, lighting::PointPass<typename View::Gpu>& points, const detail::PointFrame& frame,
                 const lighting::Points& plan) {
    work.sample(view.inputs(), mixed::Reader::points, [&] {
        auto recorder = view.recorder();
        points.record(view.gpu(), recorder, view.slot(), view.samples(), view.lent(Image::depth), view.lent(Image::light, true), frame, lighting::draws(plan));
    });
}

// Darkness in corners: before the solid surfaces for this view, or after everything for the next one. `lens` comes from
// pending(), and `trees` are those of FieldPass::Loans.
template<RunsEffects View>
void ambientOcclusion(View& view, mixed::Recording& work, occlusion::FieldPass<typename View::Gpu>& field, const detail::OcclusionFrame& lens,
                      std::span<const typename View::Gpu::Source> trees = {}) {
    const auto record = [&] {
        // Rays take what the clouds leave of the sun. Without a sky the program does not look there, and any buffer serves.
        auto clouds = view.lent(Image::clouds);
        for (const auto other : {Image::clearSky, Image::light})
            if (!given(clouds))
                clouds = view.lent(other);
        auto recorder = view.recorder();
        field.record(view.gpu(), recorder, view.slot(),
                     {.depth = view.lent(Image::depth), .motion = view.lent(Image::motion), .light = view.lent(Image::light), .clouds = clouds.source, .scene = trees}, lens);
    };
    if (field.current())
        work.sample(view.inputs(), mixed::Reader::ambient, record);
    else
        record();
}

} // namespace engine::gpu::passes::scene
