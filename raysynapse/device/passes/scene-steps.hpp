// SPDX-License-Identifier: MIT
#pragma once

#include "scene-view.hpp"
#include <algorithm>
#include <initializer_list>
#include <optional>
#include <vector>

// The steps of frame-order.hpp that draw the scene.
namespace raysynapse::gpu::passes::scene {

// The reflective shadow map: the surfaces that the sun sees, with their reflected light. Cleared even without casters.
template<SceneView View>
void sun(View& view, const Shaders& shaders, Draws casters) {
    auto& to = view.open({.label = "Reflective shadow map", .place = rhi::Place::sun, .depth = {.after = false}});
    shaders.runs(casters, [&](Draws run, const material::Program& shader) { draw(view, to, rhi::Look::sun, shader, run); });
    view.close();
}

// Which surfaces have a depth prepass, with depth-only programs. Shading then runs for visible surfaces only.
enum class Ahead : std::uint8_t {
    none,
    cuts,  // Only surfaces with an alpha test.
    all,
    plane, // All, with the alpha test programs. The plane of a mirror clips solid surfaces too.
};

// The solid surfaces of a view, and what determines their programs. A backend sets the first six.
template<class Holes, class Live>
struct Solids {
    const material::Surfaces& surfaces;
    const Live live;    // Returns the current material::Binding of the view.
    const Holes& holes; // Whether a draw has an alpha test.
    bool inspect;       // Finish::layers counts surfaces, including hidden ones.
    bool joint;         // Effects::jointFiltering: a stock material is filtered together with its light.
    bool sampled;       // Quality::sampleCutouts: a stock cut-out writes depth in its colour pass, per sample.
    Ahead ahead = Ahead::none; // Before the camera pass. See cameraDepth().
    bool there = false;        // The camera depth already contains it.
};
template<class Holes, class Live>
Solids(const material::Surfaces&, Live, const Holes&, bool, bool, bool) -> Solids<Holes, Live>;

// The look for the depth prepass of a run, for its solid draws or for those with an alpha test. None if the shading program
// has to write the depth. `everyone`: other passes read this depth too.
template<class Holes, class Live>
[[nodiscard]] std::optional<rhi::Look> lookAhead(const Solids<Holes, Live>& of, const material::Program& shader, bool cut, Ahead ahead, bool everyone) {
    if (ahead == Ahead::none || (ahead == Ahead::cuts && !cut))
        return {};
    if (cut ? of.sampled && shader.host < 0 : of.joint && shader.shader < 0 && (ahead == Ahead::plane || !everyone))
        return {}; // Its shading pass writes the depth, and surfaces with joint filtering have no lobes.
    return cut || ahead == Ahead::plane ? rhi::Look::cutDepth : rhi::Look::depth;
}
// Lobes do not affect depth.
[[nodiscard]] constexpr material::Program withoutLobes(const material::Program& shader) { return {shader.host, shader.host, false}; }

// Draws the solid part of a run with one look and the rest with another. Keeps the order if both looks are the same.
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

// The depth prepass of a list, with depth-only programs. A draw without one is left to the shading pass. Unless `everyone`
// is set, so is a draw of a host shader that has no program for shading after a prepass yet, as while WebGPU compiles it.
// Otherwise such draws are included, because skin leaves their run later and the rest can then shade after the prepass.
// With `marks` nothing is drawn. It receives a 1 for each draw with such a program, and for glass, which never writes
// depth.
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
        // All programs are queried before the first decision, so that WebGPU compiles them in parallel.
        const bool shades = everyone || shader.host < 0 || ((first || second) && view.programs(rhi::Look::behind, shader, run));
        const auto ready = [&](std::optional<rhi::Look> look) { return look && view.programs(*look, plain, run) && shades ? look : std::nullopt; };
        const auto solid = ready(first), cut = ready(second);
        if (!marks) {
            // Grouped only within this run, because the shading pass asks for the programs of the same draws. Without
            // instance runs the draws stay sorted front to back, which reduces overdraw.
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

// The looks that shade a solid surface without and with a depth prepass.
struct Shading {
    rhi::Look whole = rhi::Look::whole, behind = rhi::Look::behind;
};
// The shading pass of a run. `ahead` describes its depth prepass, if there was one. A backend answers for a whole run, so
// this must not split it further than depth() did: a part could have a program although the run had none, and would then
// shade against a depth that was never drawn.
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
        // Queried once, because a backend may visit the whole run. With joint filtering only the alpha test matters.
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

// The first camera depth, for all passes that read it. `before`: the images already hold a part of it.
template<SceneView View, class Holes, class Live>
void firstDepth(View& view, const Solids<Holes, Live>& of, std::initializer_list<Draws> lists, bool before, Ahead ahead = Ahead::all, bool everyone = true) {
    auto& to = view.open({.label = "Depth", .place = rhi::Place::depth, .colour = {.after = false}, .depth = {.before = before}});
    for (const auto ids : lists)
        if (!ids.empty())
            depth(view, to, of, ids, ahead, everyone);
    view.close();
}

// When a depth prepass is worth its cost if nothing else reads it. A backend sets the values measured on its API.
struct Early {
    Ahead least = Ahead::none; // Lower bound, independent of the view.
    float triangles = 0;       // Below this number of triangles per pixel all surfaces have a prepass.
    bool inside = false;       // Inside the camera pass, so that a tiled GPU need not store and load the depth.
};
// Draws the camera depth if a pass still needs it, and the depth prepass.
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

// Surfaces that a later step draws, see transparency::Lists.
struct Later {
    transparency::Lists& lists;
    bool copy, blur;
};
// Opens the camera pass. solid() fills it, and the background is drawn in it afterwards.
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

// Skin with subsurface scattering. Draws its light into separate images, and `scatter` blurs it over the scene.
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

} // namespace raysynapse::gpu::passes::scene
