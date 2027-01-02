// SPDX-License-Identifier: MIT
#include <raysynapse/render/camera.hpp>
#ifdef CHECK_assets
#include <raysynapse/assets/pack.hpp>
#endif
#ifdef CHECK_animation
#include <raysynapse/animation/animation.hpp>
#endif
#ifdef CHECK_stage
#include <raysynapse/stage/stage.hpp>
#endif
#ifdef CHECK_materials
#include <raysynapse/materials/library.hpp>
#endif
#ifdef CHECK_text
#include <raysynapse/text/fonts.hpp>
#endif
#ifdef CHECK_sound
#include <raysynapse/sound/sound.hpp>
#endif
#ifdef CHECK_shaping
#include <raysynapse/text/shaping.hpp>
#endif
#ifdef CHECK_input
#include <raysynapse/input/input.hpp>
#endif
#ifdef CHECK_save
#include <raysynapse/save/save.hpp>
#endif
#ifdef CHECK_navigation
#include <raysynapse/navigation/navigation.hpp>
#endif
#ifdef CHECK_physics
#include <raysynapse/physics/physics.hpp>
#endif
#ifdef CHECK_editor
#include <raysynapse/editor/document.hpp>
#endif
#include <iostream>

int main() {
    const raysynapse::render::Perspective camera{{0, 0, 3}, {0, 0, -1}, glm::radians(60.f), 1, .1f, 100};
    const auto center = camera.project({0, 0, 0});
    if (!center || !center->inside || center->uv != glm::vec2(.5f))
        return 1;
#ifdef CHECK_assets
    try {
        (void)raysynapse::assets::loadScene(std::span<const std::byte>{});
        return 2;
    } catch (const std::runtime_error&) {
        // The pack reader must reject truncated input.
    }
#endif
#ifdef CHECK_animation
    if (raysynapse::animation::Rig{}.clip("missing") != -1)
        return 3;
#endif
#ifdef CHECK_stage
    if (!raysynapse::stage::Stage{}.objects().empty())
        return 4;
#endif
#ifdef CHECK_materials
    raysynapse::materials::validate(raysynapse::materials::Surface{});
#endif
#ifdef CHECK_text
    raysynapse::text::Fonts fonts;
#endif
#ifdef CHECK_sound
    if (raysynapse::sound::decibels(0) != 1)
        return 6;
#endif
#ifdef CHECK_shaping
    fonts.shape(raysynapse::text::shaper());
#endif
#ifdef CHECK_input
    if (raysynapse::input::Devices{}.list().size() != 3) // A keyboard, a mouse and touch are always there.
        return 7;
#endif
#ifdef CHECK_save
    raysynapse::save::Settings settings({.game = "check-sdk", .memory = true});
    settings.set("volume", .5f);
    if (settings.get("volume", 1.f) != .5f)
        return 8;
#endif
#ifdef CHECK_navigation
    if (raysynapse::navigation::Map{}.path({0, 0, 0}, {1, 0, 0})) // Nothing to walk on.
        return 9;
#endif
#ifdef CHECK_physics
    raysynapse::physics::World world;
    const auto ball = world.add(raysynapse::physics::ball(.5f), {.at = {0, 5, 0}});
    for (int i = 0; i < 30; ++i)
        world.update(1.f / 60);
    if (world.where(ball).at.y >= 5)
        return 10;
#endif
#ifdef CHECK_editor
    const raysynapse::editor::Document document({.project = "test", .scene = "empty"});
    if (document.changed())
        return 5;
#endif
    std::cout << "RaySynapse SDK check passed\n";
}
