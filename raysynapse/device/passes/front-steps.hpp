// SPDX-License-Identifier: MIT
#pragma once

#include "scene-view.hpp"
#include "transparency.hpp"
#include <optional>

// The steps that draw over the solid scene: surfaces that read the scene behind them, smoke, blended surfaces and the thin
// parts over the final image.
namespace raysynapse::gpu::passes::scene {

// What the materials of the next draws read of the scene behind them, in addition to the inputs of their place.
struct Behind {
    bool light = false;    // The copy of its colour.
    bool distance = false; // Its depth, for a host shader that reads it.
    bool glass = false;    // They refract the copy. With reflections, its motion is bound in place of the reflections.
    bool operator==(const Behind&) const = default;
};

// How blended surfaces are drawn in this view.
struct Blending {
    bool counted = false;  // Quality::layerInspection: each surface increments the count of its pixel, and nothing else is drawn.
    bool emitters = false; // Those of filterEmissiveSphere have a separate program, see Look::emitter.
    bool halves = false;   // Quality::separateCoverage: the other half of the samples follows.
};

// Draws blended surfaces in order, into an open place. `how` says which programs besides Look::blended this view has.
template<HasPrograms View>
void blended(View& view, typename View::Recorder& to, const Shaders& shaders, Draws ids, std::span<const render::Instance> instances,
             const Blending& how, FrameStats::Pass* counts) {
    const auto emit = [&](Draws part, bool lamp) {
        shaders.runs(part, [&](Draws run, const material::Program& shader) {
            // An emitter has no lobes, since its shader gives its light. Without that program it is blended like the rest.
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
    transparency::Projection sight;   // Also holds the scene and the object transforms.
    const render::Perspective& eye;
    Draws blended;                    // Farthest first, see distance().
    const detail::VolumeFrame* smoke; // Null if none is visible.
    std::span<const std::uint8_t> seeing;
    mixed::Copies copies;             // Of the scene, for surfaces that read what is behind them.
    const transparency::Lists& held;  // Solid surfaces that are drawn after those copies.
    rhi::Place place;                 // Of blended surfaces. With an upscaler they write its masks too.
    bool keepsDepth;                  // A later step reads it.
    Blending how{};
    FrameStats::Totals* counts = nullptr;

    // Distance of an object along the view direction, as DrawQueue sorts blended surfaces.
    [[nodiscard]] float distance(unsigned id) const {
        const auto& draw = sight.scene.draws.at(id);
        return glm::dot(render::worldBounds(draw.minimum, draw.maximum, sight.instances[id].world).center - eye.eye, eye.forward);
    }
};

// Draws back to front, in the order of transparency::Sequence::layers. Between the passes it calls the backend:
//   reads(behind)          sets what the draws after the next opening find behind them
//   copied()               the images of the copy, as a transparency::Binding
//   copy(version, distance)
//   gas(first, last)       composites smoke
//   moved()                surfaces have written the depth that the smoke has read
// The place of the last surfaces stays open, so that the backend can add to it and close it.
template<SceneView View, class Reads, class Copied, class Copy, class Gas, class Moved>
void front(View& view, const Front& of, Reads&& reads, Copied&& copied, Copy&& copy, Gas&& gas, Moved&& moved) {
    transparency::Sequence order(of.copies, of.held);
    // Smoke and the second copy read it. Blended surfaces in another place than glass load it in a pass of their own.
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

// The image that the next resolve writes. With reflections it holds the motion of the copied surfaces until then. Empty
// without reflections.
template<class Gpu>
struct Travel {
    std::optional<typename Gpu::Lent> image{};
    typename Gpu::Target target{}; // The same image.
    rhi::Extent size{};
};
// Copies the solid scene for surfaces that read it. `area`: the part of its images that the camera draws.
template<RunsEffects View, class Copies>
void copy(View& view, Copies& copies, const typename Copies::Picture& picture, rhi::Extent area, const Travel<typename View::Gpu>& travel, bool distance) {
    const transparency::Pyramid chain(picture.size, area, picture.levels, travel.size);
    auto recorder = view.recorder();
    copies.record(view.gpu(), recorder, view.slot(), view.samples(), picture, chain,
                  {.frame = view.frame(), .colour = view.lent(Image::colour), .motion = view.lent(Image::motion), .depth = view.lent(Image::depth),
                   .travel = travel.image, .beside = travel.target}, distance);
}
// Composites the smoke of the jobs [first, last) over what is drawn so far. `air`: whether this frame has air in front.
template<RunsEffects View, class Smoke>
void gas(View& view, Smoke& volumes, bool air, const typename View::Gpu::Target& picture, std::size_t first, std::size_t last) {
    typename Smoke::Scene over{.frame = view.frame(), .colour = view.lent(Image::colour), .depth = view.lent(Image::depth), .target = picture};
    if (air)
        over.air = view.lent(Image::air).source;
    auto recorder = view.recorder();
    volumes.draw(view.gpu(), recorder, view.slot(), first, last, over);
}

// The thin parts of a scene, a detail::ThinDraws. Look::thin draws the strips with partial pixel coverage, and any other
// look the rest of their surfaces. `strips(on)` binds the triangles and widths of the strips, or those of the scene again.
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

// The strips over the final image at display resolution, with a separate depth.
template<SceneView View, class Parts, class Strips>
void foreground(View& view, const Parts& parts, FrameStats::Pass* counts, Strips&& strips) {
    auto& to = view.open({.label = "Thin foreground", .place = rhi::Place::foreground, .depth = {.after = false}});
    auto list = view.draws();
    list.counts = counts;
    thin(view, to, rhi::Look::thin, parts, list, strips);
    view.close();
}

} // namespace raysynapse::gpu::passes::scene
