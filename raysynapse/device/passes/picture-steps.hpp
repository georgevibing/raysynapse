// SPDX-License-Identifier: MIT
#pragma once

#include "../focus.hpp"
#include "mixed.hpp"
#include "output.hpp"
#include "resolve.hpp"
#include "scene-view.hpp"
#include <type_traits>

// From the finished scene of a view to its displayed image, after the last step of frame-order.hpp.
namespace raysynapse::gpu::passes::output {

// Decisions of a view for these steps, made before its first command.
struct Way {
    unsigned turn;    // Index of the history that this frame writes.
    rhi::Extent size; // Of the image.
    mixed::Resolve resolve;
    resolve::Into into;
    bool hosted; // A field or a host program resolves the scene.
    bool linear; // The display effects are active.
    bool detail; // The stock resolve keeps a finer history too.
};

// Transition of an image to a render target or to a shader resource. The calls for each image alternate.
enum class Turn : std::uint8_t { drawLinear, readLinear, drawHistory, readHistory };

// For a backend without a display program of its own.
struct None {
    [[nodiscard]] constexpr bool operator()() const { return false; }
};

// Everything that a backend provides for these steps: the effects, their targets and the API-specific parts. Created once
// the displayed image is known, and used only during the call.
template<class Parts, class Kept, class Stock, class Rain, class Drops, class Lens, class Target, class Lent, class Source, class Turns, class Upscale,
         class Thin, class Told, class Bind, class Emit, class Window, class Host, class Own = None>
struct Screen {
    const Composition& steps;
    Way way;
    Parts& parts;      // Effects of the view, and those of the scene. See effect-set.hpp.
    Kept& kept;
    Stock* stock;      // Resolve for the sample count of this view. Null for a field, which has its own.
    Rain* rain;        // Null without weather.
    const Drops& drops;
    const Lens& lens;  // Focus distance and blur.

    Target resolved;   // For the resolve: the displayed or the linear image, and the history of this frame.
    Target over;       // The same image with its content kept.
    Target mapped;     // For the display effects: the whole displayed image.
    Lent linear;       // Their input, in the state for drawing. Empty without them.
    Lent result;       // Result of the resolve for the next frame, with depth in alpha.
    Source frame, foreground; // Camera constants for the resolve, and for what is drawn over its result.
    Source atmosphere, prior; // `atmosphere`: the sky behind the scene, if there is one. `prior`: the finer history of the last frame.
    Lent next;                // The finer history of this frame.

    Turns turn;        // turn(Turn), before the first use of the other kind.
    Upscale upscale;   // upscale(exposure): the upscaler of this API produces the resolved image.
    Thin thin;         // thin(): draws the foreground of the scene into the camera images.
    Told told;         // told(): the constants for a resolve that is not the stock one.

    Target shown;      // The displayed image, for overlays.
    const Overlays& overlays;
    const detail::OutlineWork& outline;
    glm::vec2 motion;  // As in detail::PageFrame, for the vertices of outlined shapes.
    float white;       // Diffuse white of an HDR window, or zero.
    Bind bind;         // Both draw the outlined shapes, see OutlinePass::record.
    Emit emit;
    Window window;     // window(): the target for the host's interface. WebGPU first scales a smaller image to its canvas.
    Host host;         // host(): the host's own pass.

    Own own{};         // own(): whether an API-specific program has shown the linear image.
};

// Resolves or upscales the scene, draws what depth of field and exposure metering include, and shows the result.
template<scene::RunsEffects View, class On>
void picture(View& view, const On& on) {
    using scene::Image;
    const auto& way = on.way;
    auto& gpu = view.gpu();
    const auto slot = view.slot();
    typename View::Gpu::Source exposure{}; // Read by the resolve.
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
    // Overlays after exposure metering. Nothing here affects the next frame.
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

} // namespace raysynapse::gpu::passes::output
