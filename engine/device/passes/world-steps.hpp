// SPDX-License-Identifier: MIT
#pragma once

#include "scene-view.hpp"

// The steps of frame-order.hpp that bring the world to this frame before the camera looks at it.
namespace engine::gpu::passes::scene {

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
