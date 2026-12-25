// SPDX-License-Identifier: MIT
#include <engine/render/camera.hpp>
#ifdef CHECK_assets
#include <engine/assets/pack.hpp>
#endif
#ifdef CHECK_animation
#include <engine/animation/animation.hpp>
#endif
#ifdef CHECK_stage
#include <engine/stage/stage.hpp>
#endif
#ifdef CHECK_materials
#include <engine/materials/library.hpp>
#endif
#ifdef CHECK_text
#include <engine/text/fonts.hpp>
#endif
#ifdef CHECK_sound
#include <engine/sound/sound.hpp>
#endif
#ifdef CHECK_shaping
#include <engine/text/shaping.hpp>
#endif
#ifdef CHECK_input
#include <engine/input/input.hpp>
#endif
#ifdef CHECK_save
#include <engine/save/save.hpp>
#endif
#ifdef CHECK_navigation
#include <engine/navigation/navigation.hpp>
#endif
#ifdef CHECK_physics
#include <engine/physics/physics.hpp>
#endif
#ifdef CHECK_editor
#include <engine/editor/document.hpp>
#endif
#include <iostream>

int main() {
    const engine::render::Perspective camera{{0, 0, 3}, {0, 0, -1}, glm::radians(60.f), 1, .1f, 100};
    const auto center = camera.project({0, 0, 0});
    if (!center || !center->inside || center->uv != glm::vec2(.5f))
        return 1;
#ifdef CHECK_assets
    try {
        (void)engine::assets::loadScene(std::span<const std::byte>{});
        return 2;
    } catch (const std::runtime_error&) {
        // The pack reader must reject truncated input.
    }
#endif
#ifdef CHECK_animation
    if (engine::animation::Rig{}.clip("missing") != -1)
        return 3;
#endif
#ifdef CHECK_stage
    if (!engine::stage::Stage{}.objects().empty())
        return 4;
#endif
#ifdef CHECK_materials
    engine::materials::validate(engine::materials::Surface{});
#endif
#ifdef CHECK_text
    engine::text::Fonts fonts;
#endif
#ifdef CHECK_sound
    if (engine::sound::decibels(0) != 1)
        return 6;
#endif
#ifdef CHECK_shaping
    fonts.shape(engine::text::shaper());
#endif
#ifdef CHECK_input
    if (engine::input::Devices{}.list().size() != 3) // A keyboard, a mouse and touch are always there.
        return 7;
#endif
#ifdef CHECK_save
    engine::save::Settings settings({.game = "check-sdk", .memory = true});
    settings.set("volume", .5f);
    if (settings.get("volume", 1.f) != .5f)
        return 8;
#endif
#ifdef CHECK_navigation
    if (engine::navigation::Map{}.path({0, 0, 0}, {1, 0, 0})) // Nothing to walk on.
        return 9;
#endif
#ifdef CHECK_physics
    engine::physics::World world;
    const auto ball = world.add(engine::physics::ball(.5f), {.at = {0, 5, 0}});
    for (int i = 0; i < 30; ++i)
        world.update(1.f / 60);
    if (world.where(ball).at.y >= 5)
        return 10;
#endif
#ifdef CHECK_editor
    const engine::editor::Document document({.project = "test", .scene = "empty"});
    if (document.changed())
        return 5;
#endif
    std::cout << "RaySynapse SDK check passed\n";
}
