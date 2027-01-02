// SPDX-License-Identifier: MIT
#pragma once

#include "clusters.hpp"
#include "scene-view.hpp"
#include "sky.hpp"
#include <span>

// The steps of frame-order.hpp that light the air and the surfaces before the scene draws. Each one connects an effect to
// the inputs that it reads from the view.
namespace raysynapse::gpu::passes::scene {

// Uploads the lights of this view. Call before anything reads them. `room`: offset of the view's section in the light
// buffer. `pages`: the table of the shadow pages, on an API that stores it there.
template<RunsEffects View, class Buffer, class Packet>
void lights(View& view, Buffer& buffer, const Packet& packet, std::uint64_t room, float skyScale, const rhi::Piece<typename View::Gpu>& pages = {}) {
    const auto sky = view.lent(Image::sky);
    const bool clouds = given(view.lent(Image::clouds)) && given(view.lent(Image::clearSky));
    auto recorder = view.recorder();
    buffer.record(view.gpu(), recorder, packet, room, {.sky = given(sky) ? &sky.source : nullptr, .skyScale = skyScale, .clouds = clouds, .pages = pages});
}

// Advances fire and smoke, and the lamps that follow a flame. Call after the lights are uploaded and before they are read.
template<RunsEffects View, class Smoke, class Frame, class Plan, class Pending>
void smoke(View& view, Smoke& volumes, const Frame& frame, Plan* plan, Pending& pending) {
    if (frame.jobs.empty())
        return;
    typename Smoke::StepLoans loans{.lamps = view.lent(Image::light, true)};
    if (const auto sky = view.lent(Image::sky); given(sky))
        loans.around = view.gpu().part(sky.source, sky::shares::everywhere, 12);
    auto recorder = view.recorder();
    volumes.step(view.gpu(), recorder, view.slot(), frame, *plan, loans, pending);
}
// Lights the smoke for this view. Call after its shadows.
template<RunsEffects View, class Smoke, class Frame>
void smokeLight(View& view, Smoke& volumes, const Frame& frame) {
    if (!frame.any())
        return;
    typename Smoke::LightLoans loans{.frame = view.frame(), .lights = view.lent(Image::light), .normals = view.lent(Image::sunNormals),
                                     .pageTable = view.lent(Image::pageTable).source, .pageDepth = view.lent(Image::pages)};
    if (const auto clouds = view.lent(Image::clouds); given(clouds))
        loans.clouds = clouds.source;
    auto recorder = view.recorder();
    volumes.shine(view.gpu(), recorder, view.slot(), frame, loans);
}

// Indirect light between surfaces. `rays`: the three buffers for hardware rays, or empty. Returns the number of scratch
// bytes used after the grid.
template<RunsEffects View, class Light, class Work>
std::uint64_t bounce(View& view, Light& light, const Work& work, std::span<const typename View::Gpu::Source> rays = {}) {
    const typename Light::Loans loans{.frame = view.frame(), .light = view.lent(Image::light, true), .clouds = cloudMap(view).source, .scene = rays};
    auto recorder = view.recorder();
    return light.record(view.gpu(), recorder, loans, work);
}

// The fog of this view and its lighting. Call after the sun map, which it samples, and before the scene, which reads its
// volume. `sky`: lit by an open sky, whose light only the GPU knows.
template<RunsEffects View, class Fog, class Wanted, class Pending>
void fog(View& view, Fog& volume, const Wanted& wanted, bool sky, Pending& pending) {
    typename Fog::Loans loans{.frame = view.frame(), .lights = view.lent(Image::light), .normals = view.lent(Image::sunNormals),
                              .pageTable = view.lent(Image::pageTable).source, .pageDepth = view.lent(Image::pages), .volume = view.lent(Image::air, true)};
    if (const auto samples = view.lent(Image::fogSamples, true); given(samples))
        loans.samples = samples;
    if (sky)
        loans.sky = view.lent(Image::sky), loans.skyAt = sky::shares::fog;
    const auto work = volume.prepare(view.gpu(), view.slot(), wanted, loans, pending);
    auto recorder = view.recorder();
    volume.record(recorder, work, loans);
}

// Selects the clusters that this view draws.
template<RunsEffects View, class Picks>
void clusters(View& view, Picks& picks) {
    auto recorder = view.recorder();
    picks.pick(view.gpu(), recorder, gpu::clusters::PICTURE);
}

} // namespace raysynapse::gpu::passes::scene
