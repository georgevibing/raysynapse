// SPDX-License-Identifier: MIT
#pragma once

#include "pages.hpp"
#include "scene-view.hpp"
#include "visibility.hpp"

// Draws shadow casters into the layers of the shadow pages, and other depth-only passes that use the same programs.
namespace raysynapse::gpu::passes::scene {

// A view of the layers. Each recording thread has its own.
template<class View>
concept DrawsPages = SceneView<View> && requires(View& view, const pages::Batch& some, unsigned turn) {
    // Copies between the layers and those that hold the static casters. No place is open.
    view.copy(some);
    // Selects the clusters of the next pages. Called only if the view has clusters.
    view.pick(turn);
};

// An API that tracks the state of each layer finishes one before it begins the next, and is notified here. The others clear
// and draw all layers, copy them together and then add the moving casters.
template<class View>
concept EndsLayers = requires(View& view, unsigned layer) { view.finish(layer); };

// A backend with rhi::Look::solidPage returns a test of whether an object has holes, or null for a run that has to test for
// them in its shader.
template<class View>
concept KnowsHoles = requires(View& view, const material::Program& shader, Draws run) {
    { (*view.holes(shader, run))(0u) } -> std::same_as<bool>;
};

// Draws the depth of casters, for a shadow layer and for the rain occlusion map. `triangles`: index ranges by draw index,
// if they differ from those of the view.
template<SceneView View>
void casters(View& view, typename View::Recorder& to, const Shaders& shaders, Draws ids, std::span<const render::Draw> triangles) {
    auto list = view.draws();
    list.plan = nullptr; // Casters are not culled.
    if (!triangles.empty())
        list.draws = triangles;
    if (list.order) // The result of a depth-only layer does not depend on draw order.
        ids = list.order->group(ids, list.draws, shaders.scene);
    shaders.runs(ids, [&](Draws run, const material::Program& shader) {
        if constexpr (KnowsHoles<View>)
            if (const auto* const holes = view.holes(shader, run))
                return detail::splitCoverage(run, *holes, rhi::Look::solidPage, rhi::Look::page, [&](Draws part, rhi::Look look) {
                    draw(view, to, look, shader, part, list);
                });
        draw(view, to, rhi::Look::page, shader, run, list);
    });
}

// Marks objects for their outlines. Occluded parts are marked too, and glass marks its whole shape.
template<SceneView View>
void shapes(View& view, typename View::Recorder& to, const Shaders& shaders, Draws ids) {
    auto list = view.draws();
    list.plan = nullptr, list.gathered = nullptr; // Without occlusion culling and without the clusters of the camera.
    Shaders{shaders.scene, shaders.apart, {}}.runs(ids, [&](Draws run, const material::Program& shader) {
        draw(view, to, rhi::Look::marks, shader, run, list);
    });
}

// Draws the changed layers. `picked`: the clusters of this frame, or null. `rounds` can then be null too, as on a separate
// thread. The constants of all layers must already be written.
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

} // namespace raysynapse::gpu::passes::scene
