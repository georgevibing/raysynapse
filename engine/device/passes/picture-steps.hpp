// SPDX-License-Identifier: MIT
#pragma once

#include "../focus.hpp"
#include "mixed.hpp"
#include "output.hpp"
#include "resolve.hpp"
#include "scene-view.hpp"
#include <type_traits>

// From the finished scene of a view to the picture that it shows, after the last step of frame-order.hpp.
namespace engine::gpu::passes::output {

// What a view decided about that before its commands.
struct Way {
    unsigned turn;    // Of the two histories, the one that this frame writes.
    rhi::Extent size; // Of the picture.
    mixed::Resolve resolve;
    resolve::Into into;
    bool hosted; // A field or the program of a game resolves the scene.
    bool linear; // The display effects run.
    bool detail; // The stock resolve keeps finer detail beside the history.
};

// Draws are going to write a picture, or programs to read it. Each call follows the opposite one.
enum class Turn : std::uint8_t { drawLinear, readLinear, drawHistory, readHistory };

// An adapter without a display program of its own.
struct None {
    [[nodiscard]] constexpr bool operator()() const { return false; }
};

// All that an adapter gives for it: the effects, where they draw, and what only one graphics API does there. It is made when
// the picture to show is known, and nothing in it outlives the call.
template<class Parts, class Kept, class Stock, class Rain, class Drops, class Lens, class Target, class Lent, class Source, class Turns, class Upscale,
         class Thin, class Told, class Bind, class Emit, class Window, class Host, class Own = None>
struct Screen {
    const Composition& steps;
    Way way;
    Parts& parts;      // The effects of a view, and those of the scene. See effect-set.hpp.
    Kept& kept;
    Stock* stock;      // The resolve for the samples of this view. Null for a field, which has its own.
    Rain* rain;        // Null in a game without weather.
    const Drops& drops;
    const Lens& lens;  // The distance in focus and the blur around it.

    Target resolved;   // For the resolve: the shown or the linear picture, and beside it the history of this frame.
    Target over;       // The same picture. It keeps what is there.
    Target mapped;     // For the display effects: all of the shown picture.
    Lent linear;       // What they read, at a time when draws can write it. Empty without them.
    Lent result;       // What the resolve leaves for the next frame, with the distance of every pixel.
    Source frame, foreground; // The constants of the camera for the resolve, and for what lies over its picture.
    Source atmosphere, prior; // The sky behind the scene, if an atmosphere has one, and the finer detail of the last frame.
    Lent next;                // That of this one.

    Turns turn;        // turn(Turn), before the first use of the other kind.
    Upscale upscale;   // upscale(exposure): the upscaler of this API makes the resolved picture.
    Thin thin;         // thin(): the scene draws its foreground into the images of the camera.
    Told told;         // told(): the constants for a resolve that is not the stock one.

    Target shown;      // The shown picture for what lies over it.
    const Overlays& overlays;
    const detail::OutlineWork& outline;
    glm::vec2 motion;  // Of the vertices of outlined shapes, as the scene moved them.
    float white;       // Of an HDR window, or zero.
    Bind bind;         // Both draw the outlined shapes, see OutlinePass::record.
    Emit emit;
    Window window;     // window(): the picture for the interface of a game. A browser first enlarges a smaller one into its canvas.
    Host host;         // host(): the pass of a game.

    Own own{};         // own(): whether a program of this API alone has shown the linear picture.
};

// Resolves or upscales the scene, lays over it what the lens and the meter see, and shows it.
template<scene::RunsEffects View, class On>
void picture(View& view, const On& on) {
    using scene::Image;
    const auto& way = on.way;
    auto& gpu = view.gpu();
    const auto slot = view.slot();
    typename View::Gpu::Source exposure{}; // That the resolve reads.
    if (way.linear) {
        auto recorder = view.recorder();
        on.parts.mapping.open(recorder, slot);
        exposure = on.parts.mapping.state(gpu, slot);
        on.turn(Turn::drawLinear);
    }
    const auto lends = [&](const typename View::Gpu::Source& constants, const typename View::Gpu::Source& before) {
        return typename std::remove_pointer_t<decltype(on.stock)>::Inputs{
            .frame = constants, .scene = view.lent(Image::colour).source, .motion = view.lent(Image::motion).source,
            .picture = before, .atmosphere = on.atmosphere, .prior = on.prior, .exposure = exposure};
    };
    on.steps.record([&] {
        if (way.resolve != mixed::Resolve::stock)
            return on.upscale(exposure);
        on.turn(Turn::drawHistory);
        const auto before = view.lent(Image::history).source;
        auto recorder = view.recorder();
        if (way.hosted)
            on.kept.hosted->record(gpu, recorder, way.turn, on.told(),
                                   {view.lent(Image::colour).source, view.lent(Image::motion).source, before}, on.kept.field.get(), on.resolved, way.size);
        else
            on.stock->record(gpu, recorder, slot, way.turn, way.into, lends(on.frame, before), way.detail ? &on.next : nullptr, on.resolved, way.size);
        on.turn(Turn::readHistory);
    }, [&] {
        on.thin();
        auto recorder = view.recorder();
        on.stock->foreground(gpu, recorder, slot, way.turn, way.into, lends(on.foreground, on.result.source), on.over, way.size);
    }, [&] {
        typename std::remove_pointer_t<decltype(on.rain)>::Loans loans{
            .frame = view.frame(), .lights = view.lent(Image::light).source, .air = view.lent(Image::air).source,
            .normals = view.lent(Image::sunNormals), .pageTable = view.lent(Image::pageTable).source, .pageDepth = view.lent(Image::pages)};
        if (const auto sky = view.lent(Image::sky); scene::given(sky))
            loans.sky = sky;
        auto recorder = view.recorder();
        on.rain->drops(gpu, recorder, slot, way.turn, on.drops, loans, on.result, on.over, way.size);
    }, [&] {
        const auto lens = detail::focusFrame(way.size.width, way.size.height, on.lens.focusDistance, on.lens.defocus, on.lens.maxBlurPixels);
        auto recorder = view.recorder();
        on.parts.focus.record(gpu, recorder, slot, way.turn, lens, on.linear, on.result, on.over);
    }, [&] {
        on.turn(Turn::readLinear);
        if (on.own())
            return;
        auto recorder = view.recorder();
        on.parts.mapping.record(gpu, recorder, slot, on.mapped);
    });
    // Over what the meter has seen. Nothing here changes the next frame.
    on.overlays.record([&] {
        auto recorder = view.recorder();
        on.parts.outlines.record(gpu, recorder, slot, on.outline, on.motion, on.result.source, on.shown, on.white, on.bind, on.emit);
    }, [&] {
        auto recorder = view.recorder();
        on.parts.debugShapes.record(gpu, recorder, slot, on.result.source, on.shown);
    }, [&] {
        const auto window = on.window();
        auto recorder = view.recorder();
        on.parts.hudPass.record(gpu, recorder, window);
    }, on.host);
}

} // namespace engine::gpu::passes::output
