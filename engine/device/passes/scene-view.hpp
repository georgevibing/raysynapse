// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "../rhi/scene.hpp"
#include "material.hpp"
#include "mixed.hpp"
#include "scene-draws.hpp"
#include <concepts>

// What the steps that draw the scene ask of an adapter. Each adapter has one type of this shape: the scene as one view of
// a frame draws it. It knows the images, the constants, the tables and the programs. A step knows what draws where, in
// which order and with what look. It lasts for one recording on one list of commands. A step can draw a part of what it
// has into one view and the rest into another, so an adapter decides how many threads record.
namespace engine::gpu::passes::scene {
using Draws = std::span<const unsigned>;

template<class View>
concept OpensPlaces = rhi::DrawRecorder<typename View::Recorder> && requires(View& view, const rhi::Opening& opening) {
    // One place is open at a time, so this ends the pass at another one. Whatever the programs of the place read is then
    // bound, but for the materials. An opening of the same place that keeps what is there goes on in the pass, with a name
    // of its own. A step asks for that too where something else has drawn in the pass since.
    { view.open(opening) } -> std::same_as<typename View::Recorder&>;
    // Before an effect that does not draw in the pass, and after the last draw. Without an open place it does nothing.
    view.close();
};

template<class View>
concept HasPrograms = requires(View& view, rhi::Look look, const material::Program& shader, Draws run, typename View::Programs& programs,
                               unsigned number, bool gathered, rhi::Surface<typename View::Recorder>& surface) {
    // Those of a run of draws, once for each list. Null where the shader has none for this look, or none yet: a browser
    // still compiles it, and to ask is what starts the compiler. So ask only for what is going to draw. Where a run mixes
    // shaders, see Shaders::apart, the answer is for the look alone. The version for this frame is up to the view. For
    // Look::record and recordBehind that can be one that goes on to the light, where the shader has none that ends before it.
    { view.programs(look, shader, run) } -> std::same_as<typename View::Programs*>;
    // Fills an empty surface for material `number`, at each change of the material. It must not search or allocate.
    view.surface(programs, number, gathered, surface);
};

template<class View>
concept SceneView = OpensPlaces<View> && HasPrograms<View> && requires(View& view) {
    // The triangles of this view, its object test and its collected ones. They change between the steps.
    { view.draws() } -> std::same_as<SceneDraws>;
};

// An adapter that can lay the images of two places side by side, so that one pass fills both.
template<class View>
concept JoinsPlaces = SceneView<View> && requires(View& view, rhi::Place place) {
    // Goes on in the open pass at a place beside the open one. Its images started with the pass.
    { view.next(place) } -> std::same_as<typename View::Recorder&>;
};

// What the view has and an effect reads. An adapter knows in which state it rests at this step.
enum class Image : std::uint8_t {
    depth,   // Of the camera, like the next two.
    colour,
    motion,
    light,   // The light buffer: lamps, probes, and what light points and contact shadows write behind them.
    history, // The last picture of this view, or one without light.
    sunNormals, // Of the map that the sun draws, beside the distance to it.
    // These are empty in a frame or a game that has none, see given().
    pages,     // The layers of the shadow pages, and the table that finds a page in them.
    pageTable,
    air,        // The volume that surfaces, glass and drops read, with the fog and the other parts of the air.
    fogSamples, // A place in it for the light of one frame, on an API whose fog does not need a buffer of its own for that.
    sky,     // What an open sky gives to surfaces, see sky::shares.
    clouds,  // What they leave of the sun.
    clearSky // The same without clouds, for bounce light that knows them.
};
template<class Lent>
[[nodiscard]] bool given(const Lent& lent) { return !(lent.source == decltype(lent.source){}); }

// A view whose effects run on the same commands as its draws.
template<class View>
concept RunsEffects = rhi::EffectDevice<typename View::Gpu> && requires(View& view, Image image, bool written) {
    { view.gpu() } -> std::same_as<typename View::Gpu&>;
    // One for each effect, which names its pass itself. An effect has passes of its own, so this ends the open place.
    { view.recorder() } -> std::same_as<typename View::Gpu::Recorder>;
    // For an effect that draws in the open place, as the sky and the fog do behind everything.
    { view.scene() } -> std::same_as<typename View::Gpu::Scene>;
    // `written`: the effect stores into the image, as it can into the light, the volume of the air and the samples of the fog.
    { view.lent(image, written) } -> std::same_as<typename View::Gpu::Lent>;
    { view.frame() } -> std::same_as<const typename View::Gpu::Source&>; // The constants of the camera.
    { view.slot() } -> std::same_as<unsigned>;                           // Of the window or the target.
    { view.samples() } -> std::same_as<unsigned>;
    { view.inputs() } -> std::same_as<mixed::Inputs>;                    // What the camera draws into now.
    { view.binding() } -> std::same_as<mixed::Binding>;                  // For contact shadows.
};
// The map of what clouds leave of the sun, or the one of a clear sky. Empty in a game whose programs know no clouds.
template<RunsEffects View>
[[nodiscard]] typename View::Gpu::Lent cloudMap(View& view) {
    const auto clouds = view.lent(Image::clouds);
    return given(clouds) ? clouds : view.lent(Image::clearSky);
}

// All of that but the recorder and the scene, for an adapter to inherit. The functions are those of the frame and outlive the view.
template<class Context, class Attached, class Bound, class Images>
struct Lends {
    using Gpu = Context;
    Gpu& context;
    const mixed::View& camera;
    const typename Gpu::Source& constants;
    const Attached& attached;
    const Bound& bound;
    const Images& images; // Gives the Gpu::Lent of an Image, asked for each time.

    [[nodiscard]] Gpu& gpu() const { return context; }
    [[nodiscard]] typename Gpu::Lent lent(Image image, bool written = false) const { return images(image, written); }
    [[nodiscard]] const typename Gpu::Source& frame() const { return constants; }
    [[nodiscard]] unsigned slot() const { return camera.slot; }
    [[nodiscard]] unsigned samples() const { return camera.samples; }
    [[nodiscard]] mixed::Inputs inputs() const { return attached(); }
    [[nodiscard]] mixed::Binding binding() const { return bound(); }
};

// How a list falls into runs of one shader.
struct Shaders {
    const render::Scene& scene;
    bool apart;               // View::Programs are those of one shader. Others hold all of them, and a list stays whole.
    detail::LobeRoute lobes;  // Which materials keep their lobes in this step.

    template<class Emit>
    void runs(Draws ids, Emit&& emit) const {
        detail::splitShaders(ids, scene, apart, lobes, [&](Draws run, int shader) {
            emit(run, material::Program{shader, lobes.host(shader), lobes.lobed(shader)});
        });
    }
};

template<HasPrograms View>
void draw(View& view, typename View::Recorder& to, typename View::Programs& programs, Draws run, const SceneDraws& list) {
    record(to, list, run, [&](unsigned number, bool gathered, auto& surface) { view.surface(programs, number, gathered, surface); });
}
// Draws a run with one look. False where nothing drew because it has no program for that.
template<HasPrograms View>
bool draw(View& view, typename View::Recorder& to, rhi::Look look, const material::Program& shader, Draws run, const SceneDraws& list) {
    auto* const programs = view.programs(look, shader, run);
    if (!programs)
        return false;
    draw(view, to, *programs, run, list);
    return true;
}
template<SceneView View>
bool draw(View& view, typename View::Recorder& to, rhi::Look look, const material::Program& shader, Draws run, FrameStats::Pass* counts = nullptr) {
    auto list = view.draws();
    list.counts = counts;
    return draw(view, to, look, shader, run, list);
}

} // namespace engine::gpu::passes::scene
