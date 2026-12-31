// SPDX-License-Identifier: MIT
#pragma once

#include "../sky-work.hpp"
#include "scene-view.hpp"

// The steps of frame-order.hpp that bring the world to this frame before the camera looks at it.
namespace engine::gpu::passes::scene {

// The open sky with its clouds, and the light and the shade that the rest of the frame takes from it.
template<RunsEffects View, class Sky>
void sky(View& view, Sky& sky) {
    auto recorder = view.recorder();
    sky.encode(view.gpu(), recorder);
}
// The clear air of this view behind the froxels of its fog, in the volume that both share.
template<RunsEffects View, class Sky>
void farAir(View& view, Sky& sky, const detail::AirTable& table) {
    auto recorder = view.recorder();
    sky.farAir(view.gpu(), recorder, view.lent(Image::air, true), table);
}

// What follows joints takes the pose of this frame, before anything draws it or traces rays to it. A scene has either skins or a
// bend, and only the first view of a frame poses. `tail` are the vertices from the first skinned one on, and `all` those of the
// scene. An adapter lends them so that earlier frames have done with them, and everything can read them afterwards. False when
// the last pose stays.
template<RunsEffects View, class Skins, class Bends>
bool pose(View& view, Skins& skins, bool posed, const typename View::Gpu::Lent& tail, Bends& bends, bool bent, const typename View::Gpu::Lent& all) {
    if (!posed && !bent)
        return false;
    auto recorder = view.recorder();
    if (posed)
        skins.record(view.gpu(), recorder, tail);
    else
        bends.record(view.gpu(), recorder, all);
    return true;
}

} // namespace engine::gpu::passes::scene
