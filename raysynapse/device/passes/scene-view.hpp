// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "../rhi/scene.hpp"
#include "material.hpp"
#include "mixed.hpp"
#include "scene-draws.hpp"
#include <concepts>

// What the scene steps need from a backend. Each backend has one type of this shape: the scene as one view of a frame draws
// it. It owns the images, constants, tables and programs, and a step decides what is drawn where, in which order and with
// which look. It is valid for one recording on one command list. A step can draw parts of its list through different views,
// so a backend can record on several threads.
namespace raysynapse::gpu::passes::scene {
using Draws = std::span<const unsigned>;

template<class View>
concept OpensPlaces = rhi::DrawRecorder<typename View::Recorder> && requires(View& view, const rhi::Opening& opening) {
    // Only one place is open at a time, so this ends the pass at another one. All bindings of the place are set afterwards,
    // except for materials. Opening the same place with its content kept continues the pass under a new name. A step also
    // does that after something else has drawn in the pass.
    { view.open(opening) } -> std::same_as<typename View::Recorder&>;
    // Call before an effect that does not draw in the pass, and after the last draw. No effect without an open place.
    view.close();
};

template<class View>
concept HasPrograms = requires(View& view, rhi::Look look, const material::Program& shader, Draws run, typename View::Programs& programs,
                               unsigned number, bool gathered, rhi::Surface<typename View::Recorder>& surface) {
    // The programs of a run of draws, queried once per list. Null if the shader has none for this look, or none yet: the
    // query starts the compilation in WebGPU, so call it only for what will be drawn. If a run mixes shaders, see
    // Shaders::apart, the answer depends on the look only. The view selects the version for this frame. For Look::record
    // and recordBehind it can be a program that also computes the light, if the shader has none that ends before it.
    { view.programs(look, shader, run) } -> std::same_as<typename View::Programs*>;
    // Fills an empty surface for material `number` at each change of material. Must not search or allocate.
    view.surface(programs, number, gathered, surface);
};

template<class View>
concept SceneView = OpensPlaces<View> && HasPrograms<View> && requires(View& view) {
    // The triangles of this view, its object test and its collected triangles. They change between the steps.
    { view.draws() } -> std::same_as<SceneDraws>;
};

// A backend that can place the images of two places side by side, so that one pass fills both.
template<class View>
concept JoinsPlaces = SceneView<View> && requires(View& view, rhi::Place place) {
    // Continues the open pass at the place beside the open one. Its images were begun with the pass.
    { view.next(place) } -> std::same_as<typename View::Recorder&>;
};

// Images and buffers of the view that an effect reads. The backend knows their state at this step.
enum class Image : std::uint8_t {
    depth,   // Of the camera, like the next two.
    colour,
    motion,
    light,   // The light buffer: lamps and probes, followed by the output of light points and contact shadows.
    history, // The last image of this view, or an empty one.
    sunNormals, // Of the reflective shadow map, beside the distance.
    // These are empty if the frame has none, see given().
    pages,     // The layers of the shadow pages, and their lookup table.
    pageTable,
    air,        // The volume read by surfaces, glass and drops, with the fog and the other parts of the air.
    fogSamples, // Scratch space in it for the lighting of one frame, on an API whose fog needs no separate buffer.
    sky,     // Sky lighting for surfaces, see sky::shares.
    clouds,  // Sun transmittance of the clouds.
    clearSky // The same for a clear sky, for bounce light with cloud support.
};
template<class Lent>
[[nodiscard]] bool given(const Lent& lent) { return !(lent.source == decltype(lent.source){}); }

// A view whose effects are recorded on the same command list as its draws.
template<class View>
concept RunsEffects = rhi::EffectDevice<typename View::Gpu> && requires(View& view, Image image, bool written) {
    { view.gpu() } -> std::same_as<typename View::Gpu&>;
    // A recorder for one effect, which labels its own passes. Ends the open place.
    { view.recorder() } -> std::same_as<typename View::Gpu::Recorder>;
    // For an effect that draws in the open place, as the sky and fog backgrounds do.
    { view.scene() } -> std::same_as<typename View::Gpu::Scene>;
    // `written`: the effect writes the image. Allowed for the light, the air volume and the fog samples.
    { view.lent(image, written) } -> std::same_as<typename View::Gpu::Lent>;
    { view.frame() } -> std::same_as<const typename View::Gpu::Source&>; // The camera constants.
    { view.slot() } -> std::same_as<unsigned>;                           // Of the window or the render target.
    { view.samples() } -> std::same_as<unsigned>;
    { view.inputs() } -> std::same_as<mixed::Inputs>;                    // The current targets of the camera.
    { view.binding() } -> std::same_as<mixed::Binding>;                  // For contact shadows.
};
// Sun transmittance of the clouds, or that of a clear sky. Empty if the programs do not support clouds.
template<RunsEffects View>
[[nodiscard]] typename View::Gpu::Lent cloudMap(View& view) {
    const auto clouds = view.lent(Image::clouds);
    return given(clouds) ? clouds : view.lent(Image::clearSky);
}

// All of that except for the recorder and the scene, as a base class. The functions belong to the frame and outlive the view.
template<class Context, class Attached, class Bound, class Images>
struct Lends {
    using Gpu = Context;
    Gpu& context;
    const mixed::View& camera;
    const typename Gpu::Source& constants;
    const Attached& attached;
    const Bound& bound;
    const Images& images; // Returns the Gpu::Lent of an Image. Called each time.

    [[nodiscard]] Gpu& gpu() const { return context; }
    [[nodiscard]] typename Gpu::Lent lent(Image image, bool written = false) const { return images(image, written); }
    [[nodiscard]] const typename Gpu::Source& frame() const { return constants; }
    [[nodiscard]] unsigned slot() const { return camera.slot; }
    [[nodiscard]] unsigned samples() const { return camera.samples; }
    [[nodiscard]] mixed::Inputs inputs() const { return attached(); }
    [[nodiscard]] mixed::Binding binding() const { return bound(); }
};

// How a list is split into runs of one shader.
struct Shaders {
    const render::Scene& scene;
    bool apart;               // View::Programs are those of one shader. Otherwise they hold all shaders, and a list is not split.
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
// Draws a run with one look. Returns false if it has no program for it.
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

} // namespace raysynapse::gpu::passes::scene
