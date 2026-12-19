#pragma once
// The starter's text layout, including the feedback from ./dev.
#include "world.hpp"
#include <engine/text/hud.hpp>
#include <array>
#include <cstdio>
#include <string>

namespace host {
// Keys 5 and 6: HDR output where the display has it, and automatic exposure. See
// docs/hdr-display.md and docs/exposure.md in the RaySynapse repository.
struct OutputSwitch {
    bool hdr = true, automatic = true;
    float seconds = 0, note = 0; // note: seconds left to show what changed.
    const engine::gpu::Pipeline* configured = nullptr; // The renderer with the current request.

    void update(const Input& input, float elapsed) {
        if (input.pressed(Key::digit5))
            hdr = !hdr, configured = nullptr, note = 3;
        if (input.pressed(Key::digit6))
            automatic = !automatic, note = 3;
        seconds = elapsed;
        note = std::max(0.f, note - elapsed);
    }
    engine::gpu::Exposure exposure(bool allowed, float compensation) const {
        const bool metering = automatic && allowed;
        return {.mode = metering ? engine::gpu::ExposureMode::automatic : engine::gpu::ExposureMode::manual,
                .compensation = compensation,
                .seconds = seconds};
    }
    // A new renderer after a preset change or a shader save needs the request again.
    void apply(engine::gpu::Pipeline& pipeline) {
        if (configured != &pipeline)
            pipeline.setOutput({.hdr = hdr ? engine::gpu::Hdr::available : engine::gpu::Hdr::off});
        configured = &pipeline;
    }
    // Shown for a moment after 5 or 6.
    std::string status(const engine::gpu::Pipeline& pipeline, bool allowed) const {
        if (note <= 0)
            return {};
        const auto state = pipeline.output();
        std::string line = state.hdr ? "5  HDR " + std::to_string(int(state.peak)) + " nits peak"
                                     : "5  SDR" + (state.reason.empty() ? std::string() : ". " + state.reason);
        if (!automatic || !allowed)
            return line + "    6  Manual exposure";
        const auto reading = pipeline.exposure();
        char ev[48];
        std::snprintf(ev, sizeof(ev), "    6  Auto exposure EV %.1f", reading ? reading->ev100 : 0.f);
        return line + ev;
    }
};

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
                                 std::string_view problem, std::string_view output = {}) {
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
        if (!output.empty()) // What 5 and 6 changed.
            write(std::u8string(output.begin(), output.end()), {32, 166}, 18);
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
