// SPDX-License-Identifier: MIT
#pragma once

#include "clusters.hpp"
#include "scene-view.hpp"
#include "sky.hpp"
#include <span>

// The steps of frame-order.hpp that light the air and the surfaces before the scene draws. Each of them is an effect and what
// it reads of the view.
namespace engine::gpu::passes::scene {

// The lights of this view, before anything reads them. `room` is where the space of a view begins in the light buffer. `pages`
// is the table of the shadow pages, on an API that keeps it there.
template<RunsEffects View, class Buffer, class Packet>
void lights(View& view, Buffer& buffer, const Packet& packet, std::uint64_t room, float skyScale, const rhi::Piece<typename View::Gpu>& pages = {}) {
    const auto sky = view.lent(Image::sky);
    const bool clouds = given(view.lent(Image::clouds)) && given(view.lent(Image::clearSky));
    auto recorder = view.recorder();
    buffer.record(view.gpu(), recorder, packet, room, {.sky = given(sky) ? &sky.source : nullptr, .skyScale = skyScale, .clouds = clouds, .pages = pages});
}

// What fire and smoke read, and the lamps that follow their flames.
template<class Loans, RunsEffects View>
[[nodiscard]] Loans smokeLoans(View& view) {
    Loans loans{.frame = view.frame(), .lights = view.lent(Image::light), .normals = view.lent(Image::sunNormals), .lamps = view.lent(Image::light, true),
                .pageTable = view.lent(Image::pageTable).source, .pageDepth = view.lent(Image::pages)};
    if (const auto clouds = view.lent(Image::clouds); given(clouds))
        loans.clouds = clouds.source;
    if (const auto sky = view.lent(Image::sky); given(sky))
        loans.around = view.gpu().part(sky.source, sky::shares::everywhere, 12);
    return loans;
}
// They move on, after the lights are there and before anything reads them.
template<RunsEffects View, class Smoke, class Frame, class Plan, class Pending>
void smoke(View& view, Smoke& volumes, const Frame& frame, Plan* plan, Pending& pending) {
    if (frame.jobs.empty())
        return;
    const auto loans = smokeLoans<typename Smoke::Loans>(view);
    auto recorder = view.recorder();
    volumes.step(view.gpu(), recorder, view.slot(), frame, *plan, loans, pending);
}
// The light of this view on them, after its shadows.
template<RunsEffects View, class Smoke, class Frame>
void smokeLight(View& view, Smoke& volumes, const Frame& frame) {
    if (!frame.any())
        return;
    const auto loans = smokeLoans<typename Smoke::Loans>(view);
    auto recorder = view.recorder();
    volumes.shine(view.gpu(), recorder, view.slot(), frame, loans);
}

// The light that surfaces pass on to each other. `rays` are the three buffers of hardware rays, or nothing. Returns the bytes
// behind the grid that this solve used for a while.
template<RunsEffects View, class Light, class Work>
std::uint64_t bounce(View& view, Light& light, const Work& work, std::span<const typename View::Gpu::Source> rays = {}) {
    const auto clouds = view.lent(Image::clouds);
    const typename Light::Loans loans{.frame = view.frame(), .light = view.lent(Image::light, true),
                                      .clouds = given(clouds) ? clouds.source : view.lent(Image::clearSky).source, .scene = rays};
    auto recorder = view.recorder();
    return light.record(view.gpu(), recorder, loans, work);
}

// The fog of this view and the light in it. After the sun map, which it samples, and before the scene that reads its volume.
// `sky`: an open sky lights it, which only the graphics card knows.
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

// Which clusters this view draws.
template<RunsEffects View, class Picks>
void clusters(View& view, Picks& picks) {
    auto recorder = view.recorder();
    picks.pick(view.gpu(), recorder, gpu::clusters::PICTURE);
}

} // namespace engine::gpu::passes::scene
