// SPDX-License-Identifier: MIT
#pragma once

#include "../sky-work.hpp"
#include "falling.hpp"
#include "page-steps.hpp"
#include "scene-view.hpp"
#include "sky.hpp"
#include "view-plan.hpp"
#include "visibility.hpp"
#include "weather.hpp"
#include <concepts>
#include <functional>

// The steps of frame-order.hpp that bring the world to this frame before the camera looks at it.
namespace engine::gpu::passes::scene {

// The open sky with its clouds, and the light and the shade that the rest of the frame takes from it.
template<RunsEffects View, class Sky>
void sky(View& view, Sky& sky) {
    auto recorder = view.recorder();
    sky.record(view.gpu(), recorder);
}
// The clear air of this view behind the froxels of its fog, in the volume that both share.
template<RunsEffects View, class Sky>
void farAir(View& view, Sky& sky, const detail::AirTable& table) {
    auto recorder = view.recorder();
    sky.farAir(view.gpu(), recorder, view.lent(Image::air, true), table);
}

// What follows joints takes the pose of this frame, before anything draws it or traces rays to it. A scene has either skins or a
// bend. `posed` and `bent` say whether this view has a new pose for them, because views of one frame share it, see deform::View.
// `tail` lends the vertices from the first skinned one on, and `all` those of the scene. They are asked only for a pose, because a
// scene without skins has no such tail. What they lend waits for the readers of earlier frames before the pose and lets every
// reader see it afterwards. False when the last pose stays.
template<RunsEffects View, class Skins, class Bends, std::invocable Tail, std::invocable All>
bool pose(View& view, Skins& skins, bool posed, Tail&& tail, Bends& bends, bool bent, All&& all) {
    if (!posed && !bent)
        return false;
    auto recorder = view.recorder();
    if (posed)
        skins.record(view.gpu(), recorder, tail());
    else
        bends.record(view.gpu(), recorder, all());
    return true;
}

// What is in the air of a view and on its ground: the shade of its clouds, what keeps rain away, mist and puddles. The volume of
// the air has begun for this view. Rain and snow come later, over the finished light, but `falling` knows where they reach.
// `strike` is the bolt of this moment, and `motion` that of detail::PageFrame. What keeps rain away draws as a shadow page:
// `above` gets the open marks with the constants of that page, and hands a view of the pages and a recorder to its last argument.
template<RunsEffects View, class Volume, class Falling, class Above>
void air(View& view, const Shaders& shaders, Volume& volume, Falling* falling, const view::Air& now, visibility::Rounds& rounds,
         const detail::FlashHead& strike, glm::vec3 eye, glm::vec2 motion, Above&& above) {
    auto& gpu = view.gpu();
    const auto& work = now.camera.work;
    auto recorder = view.recorder();
    if (const auto clouds = view.lent(Image::clouds); given(clouds))
        volume.clouds(now.table, clouds.source);
    typename weather::Falling<typename View::Gpu>::Mapped roof;
    if (const auto* const shelter = work.shelter) {
        rounds.leave(); // As for a page of shadows, nothing hides what is above.
        const auto draws = [&](const auto& marks, const auto& page) {
            above(marks, page, [&](auto& pages, auto& to) { casters(pages, to, shaders, shelter->draws, shelter->ranges); });
        };
        roof = falling->roof(gpu, recorder, view.slot(), *shelter, strike, eye, motion, std::cref(draws));
    }
    if (now.camera.sharing()) {
        const auto sky = view.lent(Image::sky);
        const auto around = given(sky) ? gpu.part(sky.source, sky::shares::everywhere, 12) : typename View::Gpu::Source{};
        falling->share(gpu, volume, view.slot(), now.table, work, given(sky) ? &around : nullptr, roof);
    }
    volume.record(gpu, recorder);
}

} // namespace engine::gpu::passes::scene
