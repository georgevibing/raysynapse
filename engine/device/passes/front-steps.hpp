// SPDX-License-Identifier: MIT
#pragma once

#include "scene-view.hpp"
#include "transparency.hpp"
#include <optional>

// The steps that draw what stands in front of the solid scene: surfaces that look at the scene behind them, smoke, what
// blends, and the thin parts over the picture.
namespace engine::gpu::passes::scene {

// What the materials of the next draws read of the scene behind them, beside what their place reads.
struct Behind {
    bool light = false;    // The copy of its light.
    bool distance = false; // How far away it is, for a shader that asks.
    bool glass = false;    // They refract the copy. While reflections are drawn they find its motion where others find those.
    bool operator==(const Behind&) const = default;
};

// How blended surfaces draw in this view.
struct Blending {
    bool counted = false;  // Quality::layerInspection: each one adds to the number of its pixel and nothing else draws.
    bool emitters = false; // Those of filterEmissiveSphere have a program of their own, see Look::emitter.
    bool halves = false;   // Quality::separateCoverage: the other half of the samples follows.
};

// Blended surfaces in their order, into a place that is open. `how` says which programs besides Look::blended this view has.
template<HasPrograms View>
void blended(View& view, typename View::Recorder& to, const Shaders& shaders, Draws ids, std::span<const render::Instance> instances,
             const Blending& how, FrameStats::Pass* counts) {
    const auto emit = [&](Draws part, bool lamp) {
        shaders.runs(part, [&](Draws run, const material::Program& shader) {
            // The light of a lamp is what its shader gives, so its lobes add nothing. Without that program it blends like the rest.
            if (!lamp || !draw(view, to, rhi::Look::emitter, {shader.host, shader.host, false}, run, counts))
                draw(view, to, how.counted ? rhi::Look::layers : rhi::Look::blended, shader, run, counts);
        });
    };
    if (how.emitters && !how.counted)
        detail::splitEmitters(ids, instances, emit);
    else
        emit(ids, false);
    if (how.halves)
        draw(view, to, rhi::Look::coverage, {-1, -1, false}, ids, counts);
}

struct Front {
    const mixed::Camera& camera;
    const Shaders& shaders;
    transparency::Projection sight;   // Also the scene and where its objects are.
    const render::Perspective& eye;
    Draws blended;                    // Farthest first, see distance().
    const detail::VolumeFrame* smoke; // Null without any that shows.
    std::span<const std::uint8_t> seeing;
    mixed::Copies copies;             // Of the scene, for what looks behind itself.
    const transparency::Lists& held;  // The solid surfaces that wait for them.
    rhi::Place place;                 // Of blended surfaces: with an upscaler they draw into its masks too.
    bool keepsDepth;                  // A later step reads it.
    Blending how{};
    FrameStats::Totals* counts = nullptr;

    // Of an object along the view, as DrawQueue sorts what blends.
    [[nodiscard]] float distance(unsigned id) const {
        const auto& draw = sight.scene.draws.at(id);
        return glm::dot(render::worldBounds(draw.minimum, draw.maximum, sight.instances[id].world).center - eye.eye, eye.forward);
    }
};

// From back to front. The order is that of transparency::Sequence::layers. The adapter does this between the passes:
//   reads(behind)          what the draws after the next opening find behind them
//   copied()               the images of the copy, as a transparency::Binding
//   copy(version, distance)
//   gas(first, last)       smoke, over the picture
//   moved()                surfaces drew over the depth that the smoke has read
// The place of the last surfaces stays open, so that an adapter can add to it. It closes it.
template<SceneView View, class Reads, class Copied, class Copy, class Gas, class Moved>
void front(View& view, const Front& of, Reads&& reads, Copied&& copied, Copy&& copy, Gas&& gas, Moved&& moved) {
    transparency::Sequence order(of.copies, of.held);
    // Smoke and the second copy read it. So does what blends in another place than glass, because it opens a pass of its own.
    const bool depth = of.keepsDepth || of.smoke || order.twice || (of.copies.first && of.place != rhi::Place::camera);
    const auto open = [&](const char* label, rhi::Place place) -> typename View::Recorder& {
        return view.open({.label = label, .place = place, .colour = {true, true}, .depth = {true, depth}});
    };
    const auto solid = [&](Draws ids, bool glass) {
        reads(Behind{.light = true, .distance = of.copies.distance, .glass = glass});
        auto& to = open("Transmission", rhi::Place::camera);
        of.shaders.runs(ids, [&](Draws run, const material::Program& shader) {
            draw(view, to, rhi::Look::whole, shader, run, of.counts ? &of.counts->opaque : nullptr);
        });
    };
    order.layers(
        of.camera, of.sight, of.blended, of.smoke, of.seeing, of.shaders.lobes,
        [&](unsigned id) { return of.distance(id); }, copied,
        [&](transparency::Version version, bool distance) { view.close(), copy(version, distance); },
        [&](Draws ids, transparency::Version) { solid(ids, false); }, [&](Draws ids, transparency::Version) { solid(ids, true); },
        [&](Draws ids) {
            if (!ids.empty())
                blended(view, open("Transparent", of.place), of.shaders, ids, of.sight.instances, of.how,
                        of.counts ? &of.counts->transparent : nullptr);
        },
        [&](std::size_t first, std::size_t last) { view.close(), gas(first, last); }, moved,
        [&] {
            if (of.copies.first && !of.blended.empty())
                reads(Behind{.light = true, .distance = of.copies.blendedDistance});
        });
}

// The picture that the next resolve writes. While glass reflects, it keeps until then how the copied surfaces move. Without
// reflections there is none.
template<class Gpu>
struct Travel {
    std::optional<typename Gpu::Lent> image{};
    typename Gpu::Target target{}; // The same.
    rhi::Extent size{};
};
// The solid scene for what looks at it from in front. `area` is the part of its images that the camera draws.
template<RunsEffects View, class Copies>
void copy(View& view, Copies& copies, const typename Copies::Picture& picture, rhi::Extent area, const Travel<typename View::Gpu>& travel, bool distance) {
    const transparency::Pyramid chain(picture.size, area, picture.levels, travel.size);
    auto recorder = view.recorder();
    copies.record(view.gpu(), recorder, view.slot(), view.samples(), picture, chain,
                  {.frame = view.frame(), .colour = view.lent(Image::colour), .motion = view.lent(Image::motion), .depth = view.lent(Image::depth),
                   .travel = travel.image, .beside = travel.target}, distance);
}
// The smoke of the jobs [first, last) over what has drawn so far. `air`: this frame has some in front of it.
template<RunsEffects View, class Smoke>
void gas(View& view, Smoke& volumes, bool air, const typename View::Gpu::Target& picture, std::size_t first, std::size_t last) {
    typename Smoke::Scene over{.frame = view.frame(), .colour = view.lent(Image::colour), .depth = view.lent(Image::depth), .target = picture};
    if (air)
        over.air = view.lent(Image::air).source;
    auto recorder = view.recorder();
    volumes.draw(view.gpu(), recorder, view.slot(), first, last, over);
}

// The thin parts of a scene, a detail::ThinDraws: with Look::thin the strips that cover a part of a pixel, and with another
// look the rest of their surfaces. `strips(on)` binds the triangles of both and the widths, and then those of the scene again.
template<HasPrograms View, class Parts, class Strips>
void thin(View& view, typename View::Recorder& to, rhi::Look look, const Parts& parts, SceneDraws list, Strips&& strips) {
    const bool marked = look == rhi::Look::thin;
    const auto& triangles = marked ? parts.foreground : parts.background;
    const auto& ids = marked ? parts.features : parts.remainders;
    if (ids.empty())
        return;
    if (!triangles.empty())
        list.draws = triangles;
    strips(true);
    draw(view, to, look, {-1, -1, false}, ids, list);
    strips(false);
}

// The strips over the finished picture and in its size, against a depth of their own.
template<SceneView View, class Parts, class Strips>
void foreground(View& view, const Parts& parts, FrameStats::Pass* counts, Strips&& strips) {
    auto& to = view.open({.label = "Thin foreground", .place = rhi::Place::foreground, .depth = {.after = false}});
    auto list = view.draws();
    list.counts = counts;
    thin(view, to, rhi::Look::thin, parts, list, strips);
    view.close();
}

} // namespace engine::gpu::passes::scene
