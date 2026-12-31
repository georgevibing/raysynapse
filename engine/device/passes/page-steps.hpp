// SPDX-License-Identifier: MIT
#pragma once

#include "pages.hpp"
#include "scene-view.hpp"
#include "visibility.hpp"

// The steps that draw what casts a shadow into the layers of the shadow pages, and the marks that are drawn alike.
namespace engine::gpu::passes::scene {

// A view of the layers. A thread that records them by itself has a view of its own.
template<class View>
concept DrawsPages = SceneView<View> && requires(View& view, const pages::Batch& some, unsigned turn) {
    // Between the layers and the ones that hold what stands still. No place is open.
    view.copy(some);
    // Collects the clusters of the next pages. Asked only where a view has some.
    view.pick(turn);
};

// An API that follows each layer by itself ends one before it begins the next, and hears of it here. The others clear and
// draw all layers, copy them together and then add what moves.
template<class View>
concept EndsLayers = requires(View& view, unsigned layer) { view.finish(layer); };

// The largest depth of a layer stays, whatever the order of its casters. So an adapter can sort a list.
template<class View>
concept SortsCasters = requires(View& view, Draws ids, std::span<const render::Draw> draws) {
    { view.sorted(ids, draws) } -> std::same_as<Draws>;
};

// An adapter with rhi::Look::solidPage gives a test of an object for holes, or null for a run that has to look for them
// in the program.
template<class View>
concept KnowsHoles = requires(View& view, const material::Program& shader, Draws run) {
    { (*view.holes(shader, run))(0u) } -> std::same_as<bool>;
};

// The depth of what casts, for a layer and for the map of what keeps rain away. `triangles` are those that the casters have
// there, by the number of a draw. Without any they are those of the view.
template<SceneView View>
void casters(View& view, typename View::Recorder& to, const Shaders& shaders, Draws ids, std::span<const render::Draw> triangles) {
    auto list = view.draws();
    list.plan = nullptr; // Nothing hides a caster.
    if (!triangles.empty())
        list.draws = triangles;
    if constexpr (SortsCasters<View>)
        ids = view.sorted(ids, list.draws);
    shaders.runs(ids, [&](Draws run, const material::Program& shader) {
        if constexpr (KnowsHoles<View>)
            if (const auto* const holes = view.holes(shader, run))
                return detail::splitCoverage(run, *holes, rhi::Look::solidPage, rhi::Look::page, [&](Draws part, rhi::Look look) {
                    draw(view, to, look, shader, part, list);
                });
        draw(view, to, rhi::Look::page, shader, run, list);
    });
}

// The marks of objects for their outlines. They show through what hides the object, and glass marks a whole shape too.
template<SceneView View>
void shapes(View& view, typename View::Recorder& to, const Shaders& shaders, Draws ids) {
    auto list = view.draws();
    list.plan = nullptr, list.gathered = nullptr; // Neither the object test nor the clusters that the camera sees.
    Shaders{shaders.scene, shaders.apart, {}}.runs(ids, [&](Draws run, const material::Program& shader) {
        draw(view, to, rhi::Look::marks, shader, run, list);
    });
}

// The layers that changed. `picked` are the clusters of this frame, or null. Without them `rounds` may be null too, as on a
// thread of its own. The adapter has written the constants of all layers.
template<DrawsPages View>
void shadowPages(View& view, const Shaders& shaders, const pages::Batch& changed, const clusters::Lists* picked, visibility::Rounds* rounds) {
    const auto draw = [&](std::size_t change, const render::shadows::Update& page, Draws ids, bool clear) {
        if (rounds)
            rounds->page(change, !clear);
        auto& to = view.open({.label = "Shadow page", .place = rhi::Place::layer, .layer = page.slot, .change = unsigned(change), .depth = {.before = !clear}});
        casters(view, to, shaders, ids, page.ranges);
        view.close();
    };
    const auto finish = [&](const pages::Batch& some) {
        some.record(draw, [&](const pages::Batch& copied) { view.copy(copied); });
    };
    changed.turns(picked, [&](unsigned turn) { view.pick(turn); }, [&](const pages::Batch& some) {
        if constexpr (EndsLayers<View>)
            some.layers([&](std::size_t, const render::shadows::Update& page, const pages::Batch& one) {
                finish(one);
                view.finish(page.slot);
            });
        else
            finish(some);
    });
    if (rounds)
        rounds->leave();
}

} // namespace engine::gpu::passes::scene
