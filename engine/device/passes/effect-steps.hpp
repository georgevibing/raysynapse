// SPDX-License-Identifier: MIT
#pragma once

#include "scene-view.hpp"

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

} // namespace engine::gpu::passes::scene
