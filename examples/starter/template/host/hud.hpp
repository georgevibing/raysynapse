#pragma once
// The starter's text layout, including the feedback from ./dev.
#include "world.hpp"
#include <engine/text/hud.hpp>
#include <array>

namespace host {
class Overlay {
    engine::text::Fonts fonts;
    engine::text::Fonts::Id font;
    engine::gpu::Hud hud;

  public:
    explicit Overlay(const std::filesystem::path& content)
        : font(fonts.add(readFile(content / "fonts/NotoSans.ttf"))) {
        fonts.fallback(font, fonts.add(readFile(content / "fonts/NotoSansCJK-sample.ttf")));
    }
    const engine::gpu::Hud& draw(unsigned width, unsigned height, float time, std::span<const Words> lines,
                                 bool motionFilter, const engine::stage::UpdateReport& animation,
                                 std::string_view problem) {
        using namespace engine;
        using glm::vec2, glm::vec4;
        (void)fonts.beginFrame();
        hud.clear();
        // Keep each key beside its action and leave room for the longest greeting.
        const bool narrow = width < height;
        const float unit = std::min({float(height) / 720, float(width) / 400, 10.f});
        const auto write = [&](std::u8string_view words, vec2 at, float size, vec4 colour = vec4(1)) {
            const text::Style style{.size = size * unit, .width = float(width) - 2 * at.x * unit};
            if (style.size < 4 || style.width <= 0)
                return; // Too small to read.
            text::draw(hud, fonts, font, words, (at + vec2(0, 2)) * unit, style, {0, 0, 0, .5f});
            text::draw(hud, fonts, font, words, at * unit, style, colour);
        };
        constexpr std::array<std::u8string_view, 6> greetings{u8"Hello!",     u8"Γειά σου!", u8"Привет!",
                                                              u8"こんにちは", u8"你好",      u8"안녕하세요"};
        write(greetings[std::size_t(time / 2) % greetings.size()], {32, 22}, 44);
        for (const auto& line : lines) // The "text" lines of game.json.
            if (line.shown(narrow))
                write(line.words, line.at, line.size);
        if (motionFilter)
            write(preset == Preset::low ? u8"4  History guard (bloom off)" : u8"4  Coverage bloom + history guard",
                  {32, 142}, 18);
        if (!animation) {
            const auto reason = animation.message();
            write(std::u8string(reason.begin(), reason.end()), {34, 500}, 18, {1, .82f, .3f, 1});
        }
        if (!problem.empty()) // ./dev could not use the last save. The game runs on with what it had.
            write(std::u8string(problem.begin(), problem.end()), {34, 560}, 18, {1, .82f, .3f, 1});
        return hud;
    }
};
} // namespace host
