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
#ifdef CHECK_editor
    const engine::editor::Document document({.project = "test", .scene = "empty"});
    if (document.changed())
        return 5;
#endif
    std::cout << "RaySynapse SDK check passed\n";
}
