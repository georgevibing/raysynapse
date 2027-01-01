// SPDX-License-Identifier: MIT
#pragma once

#include "scene-view.hpp"
#include <algorithm>
#include <initializer_list>
#include <optional>
#include <vector>

// The steps of frame-order.hpp that draw the scene.
namespace engine::gpu::passes::scene {

// The reflective shadow map: what the sun sees, with the light that leaves from there. It is cleared without a caster too.
template<SceneView View>
void sun(View& view, const Shaders& shaders, Draws casters) {
    auto& to = view.open({.label = "Reflective shadow map", .place = rhi::Place::sun, .depth = {.after = false}});
    shaders.runs(casters, [&](Draws run, const material::Program& shader) { draw(view, to, rhi::Look::sun, shader, run); });
    view.close();
}

// Whose depth goes ahead of the light, by programs that write nothing else. The light then runs only where a surface is in
// front.
enum class Ahead : std::uint8_t {
    none,
    cuts,  // Only surfaces that test their coverage.
    all,
    plane, // All, by the programs that cut. The plane of a mirror cuts solid surfaces too.
};

// The solid surfaces of a view, and what of it decides about their programs. An adapter fills in the first six.
template<class Holes, class Live>
struct Solids {
    const material::Surfaces& surfaces;
    const Live live;    // Returns the material::Binding that the view holds now.
    const Holes& holes; // Whether a draw tests its coverage.
    bool inspect;       // Finish::layers counts surfaces, also behind others.
    bool joint;         // Effects::jointFiltering: a stock surface is filtered together with its light.
    bool sampled;       // Quality::sampleCutouts: a stock cut-out writes its depth with its light, for each sample.
    Ahead ahead = Ahead::none; // In front of the light of the camera. See cameraDepth().
    bool there = false;        // The depth of the camera holds that already.
};
template<class Holes, class Live>
Solids(const material::Surfaces&, Live, const Holes&, bool, bool, bool) -> Solids<Holes, Live>;

// The look that draws the depth of a run ahead, for its solid draws or for those that test their coverage. None where the
// program that shades them has to write it. `everyone`: more than the light of these surfaces reads the depth.
template<class Holes, class Live>
[[nodiscard]] std::optional<rhi::Look> lookAhead(const Solids<Holes, Live>& of, const material::Program& shader, bool cut, Ahead ahead, bool everyone) {
    if (ahead == Ahead::none || (ahead == Ahead::cuts && !cut))
        return {};
    if (cut ? of.sampled && shader.host < 0 : of.joint && shader.shader < 0 && (ahead == Ahead::plane || !everyone))
        return {}; // Its own light writes it, and what filters a surface together has no lobes.
    return cut || ahead == Ahead::plane ? rhi::Look::cutDepth : rhi::Look::depth;
}
// Lobes change nothing in a depth.
[[nodiscard]] constexpr material::Program withoutLobes(const material::Program& shader) { return {shader.host, shader.host, false}; }

// Draws the solid part of a run with one look and the rest with another. In its order, and in one list where both are the same.
template<SceneView View, class Holes>
void draw(View& view, typename View::Recorder& to, std::optional<rhi::Look> solid, std::optional<rhi::Look> cut, const Holes& holes,
          const material::Program& shader, Draws run, FrameStats::Pass* counts = nullptr) {
    const auto emit = [&](Draws part, std::optional<rhi::Look> look) {
        if (look)
            draw(view, to, *look, shader, part, counts);
    };
    if (solid == cut)
        emit(run, solid);
    else
        detail::splitCoverage(run, holes, solid, cut, emit);
}

// The depth of a list, by the programs that write nothing else. A draw without one stays for the light. Unless `everyone`
// reads this depth, that is also a draw of a host shader that could not shade behind it, as while a browser compiles. The
// others get it all the same: skin leaves their run later, and the rest may then shade behind it. With `marks` nothing
// draws, and they get a 1 for each draw that has such a program, and for glass, whose depth nobody writes.
template<SceneView View, class Holes, class Live>
void depth(View& view, typename View::Recorder& to, const Solids<Holes, Live>& of, Draws ids, Ahead ahead, bool everyone,
           std::vector<std::uint8_t>* marks = nullptr) {
    of.surfaces.parts(of.live(), ids, [&](Draws run, const material::Program& shader, bool glass) {
        const auto mark = [&](Draws some) {
            for (const auto id : some)
                marks->at(id) = 1;
        };
        if (glass)
            return marks ? mark(run) : void();
        const auto plain = withoutLobes(shader);
        const auto first = lookAhead(of, shader, false, ahead, everyone), second = lookAhead(of, shader, true, ahead, everyone);
        // All that count are asked before one does, so that a browser compiles them side by side.
        const bool shades = everyone || shader.host < 0 || ((first || second) && view.programs(rhi::Look::behind, shader, run));
        const auto ready = [&](std::optional<rhi::Look> look) { return look && view.programs(*look, plain, run) && shades ? look : std::nullopt; };
        const auto solid = ready(first), cut = ready(second);
        if (!marks) {
            // Only inside this run. What shades it later asks for the programs of the same draws. Without runs the nearest
            // come first, which spares the graphics card hidden surfaces.
            const auto list = view.draws();
            const auto grouped = list.order && list.runs ? list.order->group(run, list.draws, of.surfaces.content()) : run;
            return draw(view, to, solid, cut, of.holes, plain, grouped);
        }
        detail::splitCoverage(run, of.holes, solid, cut, [&](Draws part, std::optional<rhi::Look> look) {
            if (look)
                mark(part);
        });
    });
}

// What ends a solid surface, and what does so behind its own depth.
struct Shading {
    rhi::Look whole = rhi::Look::whole, behind = rhi::Look::behind;
};
// The light of a run. `ahead` is what its depth was drawn with, if that has already happened. An adapter answers for a whole
// run, so this must not split one further than depth() did: a part could have a program although the run had none, and
// then shade behind a depth that never drew.
template<SceneView View, class Holes, class Live>
void shade(View& view, typename View::Recorder& to, const Solids<Holes, Live>& of, const material::Program& shader, Draws run, Ahead ahead,
           FrameStats::Pass* counts = nullptr, const Shading& with = {}) {
    using rhi::Look;
    const bool stock = shader.shader < 0;
    if (of.inspect)
        return draw(view, to, Look::layers, stock && of.sampled ? Look::cutLayers : Look::layers, of.holes, shader, run, counts);
    of.surfaces.split(run, shader, [&](Draws part, bool glass) {
        const auto first = lookAhead(of, shader, false, glass ? Ahead::none : ahead, true), second = lookAhead(of, shader, true, glass ? Ahead::none : ahead, true);
        const auto written = [&](std::optional<Look> look) { return look && view.programs(*look, withoutLobes(shader), part); };
        const bool solidThere = written(first), cutThere = first == second ? solidThere : written(second), joint = stock && of.joint;
        // Asked for once, because an adapter may go through the whole run for its answer. A joint surface needs it for holes only.
        const bool asks = joint ? second && std::ranges::any_of(part, [&](unsigned id) { return of.holes(id); }) : first || second;
        auto* const behind = asks ? view.programs(with.behind, shader, part) : nullptr;
        if (behind && solidThere && cutThere && !joint) {
            auto list = view.draws();
            list.counts = counts;
            return draw(view, to, *behind, part, list);
        }
        draw(view, to, joint ? Look::joint : behind && solidThere ? with.behind : with.whole,
             behind && cutThere ? with.behind : stock && of.sampled ? Look::cutSamples : with.whole, of.holes, shader, part, counts);
    });
}

// The first depth of the camera, for everyone who reads it. `before`: the images hold a part of it.
template<SceneView View, class Holes, class Live>
void firstDepth(View& view, const Solids<Holes, Live>& of, std::initializer_list<Draws> lists, bool before, Ahead ahead = Ahead::all, bool everyone = true) {
    auto& to = view.open({.label = "Depth", .place = rhi::Place::depth, .colour = {.after = false}, .depth = {.before = before}});
    for (const auto ids : lists)
        if (!ids.empty())
            depth(view, to, of, ids, ahead, everyone);
    view.close();
}

// What a card gains from depth ahead of the light of the camera, where nothing else reads it. An adapter says what was
// measured on its API.
struct Early {
    Ahead least = Ahead::none; // Whatever the view shows.
    float triangles = 0;       // With fewer in a pixel, all surfaces go ahead.
    bool inside = false;       // In the pass of the camera, so a card that draws in tiles need not store and load it.
};
// The depth of the camera, where a reader of it is still missing one, and what goes ahead of its light.
template<SceneView View, class Holes, class Live>
void cameraDepth(View& view, mixed::Recording& work, Solids<Holes, Live>& of, std::initializer_list<Draws> lists, const Early& early, glm::uvec2 size) {
    if (work.needsDepth()) {
        firstDepth(view, of, lists, work.hasDepth());
        work.stored(of.live().images, mixed::Producer::fill);
    }
    of.there = work.hasDepth();
    of.ahead = of.there ? Ahead::all : of.inspect ? Ahead::none : early.least;
    if (of.there || of.inspect)
        return;
    if (early.triangles > 0 && early.least != Ahead::all && detail::depthPays(*lists.begin(), view.draws().draws, size.x, size.y, early.triangles))
        of.ahead = Ahead::all;
    if (of.ahead != Ahead::none && !early.inside) {
        firstDepth(view, of, lists, false, of.ahead, false);
        of.there = true;
    }
}

// Which surfaces wait for a later step, see transparency::Lists.
struct Later {
    transparency::Lists& lists;
    bool copy, blur;
};
// Opens the pass of the camera. solid() fills it, and then what stands behind the surfaces draws there.
template<SceneView View, class Holes, class Live>
[[nodiscard]] typename View::Recorder& camera(View& view, const char* label, bool keepsDepth, const Solids<Holes, Live>& of, Draws ids) {
    auto& to = view.open({.label = label, .place = rhi::Place::camera, .depth = {of.there, keepsDepth}});
    if (!of.there && of.ahead != Ahead::none)
        depth(view, to, of, ids, of.ahead, false);
    return to;
}
template<SceneView View, class Holes, class Live>
void solid(View& view, typename View::Recorder& to, const Solids<Holes, Live>& of, Draws ids, const Later& later, FrameStats::Pass* counts) {
    of.surfaces.opaque(of.live(), ids, later.lists, later.copy, later.blur,
                       [&](Draws run, const material::Program& shader) { shade(view, to, of, shader, run, of.ahead, counts); });
}

// Skin whose light scatters. It draws that light into images of its own, and `scatter` spreads it over the picture.
template<SceneView View, class Scatter>
    requires RunsEffects<View>
void skin(View& view, const Shaders& shaders, Draws ids, FrameStats::Pass* counts, Scatter& scatter, std::span<const glm::vec3> profiles,
          const glm::mat4& viewProjection, glm::uvec2 area, const typename View::Gpu::Target& picture) {
    constexpr rhi::Keep stays{.before = true};
    auto& to = view.open({.label = "Scattering surfaces", .place = rhi::Place::skin, .colour = stays, .depth = stays});
    shaders.runs(ids, [&](Draws run, const material::Program& shader) { draw(view, to, rhi::Look::skin, shader, run, counts); });
    auto recorder = view.recorder();
    scatter.record(view.gpu(), recorder, view.slot(), profiles, viewProjection, area, view.lent(Image::motion), picture);
}

} // namespace engine::gpu::passes::scene
