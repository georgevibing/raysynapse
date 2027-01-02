#pragma once
// The starter's text layout, including the feedback from ./dev.
#include "world.hpp"
#include <raysynapse/text/hud.hpp>
#include <array>
#include <cstdio>
#include <string>

namespace host {
// Keys 5 and 6: HDR output where the display has it, and automatic exposure. See
// docs/hdr-display.md and docs/exposure.md in the RaySynapse repository.
struct OutputSwitch {
    bool hdr = true, automatic = true;
    float seconds = 0, note = 0; // note: remaining seconds of the status message.
    const raysynapse::gpu::Pipeline* configured = nullptr; // The renderer with the current request.

    void update(const Input& input, float elapsed) {
        if (input.pressed(Key::digit5))
            hdr = !hdr, configured = nullptr, note = 3;
        if (input.pressed(Key::digit6))
            automatic = !automatic, note = 3;
        seconds = elapsed;
        note = std::max(0.f, note - elapsed);
    }
    raysynapse::gpu::Exposure exposure(bool allowed, float compensation) const {
        const bool metering = automatic && allowed;
        return {.mode = metering ? raysynapse::gpu::ExposureMode::automatic : raysynapse::gpu::ExposureMode::manual,
                .compensation = compensation,
                .seconds = seconds};
    }
    // Repeats the request on a renderer that was recreated after a shader save.
    void apply(raysynapse::gpu::Pipeline& pipeline) {
        if (configured != &pipeline)
            pipeline.setOutput({.hdr = hdr ? raysynapse::gpu::Hdr::available : raysynapse::gpu::Hdr::off});
        configured = &pipeline;
    }
    // Status message, shown briefly after key 5 or 6.
    std::string status(const raysynapse::gpu::Pipeline& pipeline, bool allowed) const {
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

// Starter HUD overlay with greeting (y=22, cycles 6 languages every 2 s), game.json lines
// (y=84..114), status (y=142..166), animation errors (y=errorY=500) and ./dev reload problem (y=problemY=560).
// Safe virtual-720p band for game HUD text up to 32 px: y=195..460. Call text()/rect()/sprite() before draw()/append().
class Overlay {
  public:
    // Add fonts for more scripts and text::shaper() here. See docs/text.md in the RaySynapse repository.
    raysynapse::text::Fonts fonts;
    raysynapse::text::Fonts::Id font;

  private:
    struct ExtraText {
        std::u8string words;
        glm::vec2 at{};
        float size = 22.f;
        glm::vec4 colour{1};
    };
    struct ExtraRect {
        glm::vec4 box{};
        glm::vec4 colour{1};
        raysynapse::gpu::HudStyle style{};
    };
    struct ExtraSprite {
        unsigned texture = 0;
        glm::vec4 box{};
        glm::vec4 uv{0, 0, 1, 1};
        glm::vec4 colour{1};
        raysynapse::gpu::HudStyle style{};
    };
    raysynapse::gpu::Hud hud;
    std::vector<ExtraText> extraText;
    std::vector<ExtraRect> extraRects;
    std::vector<ExtraSprite> extraSprites;
    const raysynapse::input::Actions* actions = nullptr;

    // "{copy} copy" becomes "Space copy", or "A copy" with a gamepad. Names resolve to the actions of the game first,
    // then to host::Key. Two spaces separate the hints; a hint for an unknown action is omitted.
    std::u8string named(std::u8string_view words) const {
        std::u8string out;
        while (!words.empty()) {
            const auto end = std::min(words.find(u8"  "), words.size()), next = std::min(words.find_first_not_of(u8' ', end), words.size());
            const auto hint = words.substr(0, end), gap = words.substr(end, next - end);
            words.remove_prefix(next);
            const auto open = hint.find(u8'{'), close = hint.find(u8'}', open);
            if (close == hint.npos) {
                (out += hint) += gap;
                continue;
            }
            const std::string name(hint.begin() + std::ptrdiff_t(open) + 1, hint.begin() + std::ptrdiff_t(close));
            for (const auto* from : {actions, keys})
                if (const auto id = from ? from->action(name) : std::nullopt) {
                    const auto text = from->prompt(*id).text;
                    out += hint.substr(0, open);
                    out.append(text.begin(), text.end());
                    (out += hint.substr(close + 1)) += gap;
                    break;
                }
        }
        return out;
    }

  public:
    static constexpr float safeTop = 195.f, safeBottom = 460.f, safeMaxSize = 32.f; // Virtual 720p band for text up to 32 px.
    static constexpr float errorY = safeBottom + safeMaxSize + 8.f;                 // Animation error line (500).
    static constexpr float problemY = errorY + 60.f;                                // ./dev reload problem line (560).

    explicit Overlay(const std::filesystem::path& content)
        : font(fonts.add(readFile(content / "fonts/NotoSans.ttf"))) {
        fonts.fallback(font, fonts.add(readFile(content / "fonts/NotoSansCJK-sample.ttf")));
    }
    // The actions whose names game.json text can use in braces.
    void prompts(const raysynapse::input::Actions& of) { actions = &of; }
    // Queue one UTF-8 line in virtual 720p coordinates (safe band y=195..460 for text up to 32 px) for the next draw/append.
    void text(std::string_view words, glm::vec2 at, float size = 22.f, glm::vec4 colour = glm::vec4(1)) {
        extraText.push_back({std::u8string(words.begin(), words.end()), at, size, colour});
    }
    // Queue a screen-pixel filled rectangle {x, y, w, h} drawn behind text on the next draw/append.
    // The style turns, sweeps, rounds or adds light. See docs/display.md in the renderer.
    void rect(glm::vec4 box, glm::vec4 colour, raysynapse::gpu::HudStyle style = {}) { extraRects.push_back({box, colour, style}); }
    // Queue a screen-pixel sprite {x, y, w, h} from scene.textures[texture] on the next draw/append.
    void sprite(unsigned texture, glm::vec4 box, glm::vec4 uv = {0, 0, 1, 1}, glm::vec4 colour = glm::vec4(1),
                raysynapse::gpu::HudStyle style = {}) {
        extraSprites.push_back({texture, box, uv, colour, style});
    }
    // Append the starter overlay and queued extras onto an existing Hud (e.g. after Hud::target for multi-view).
    void append(raysynapse::gpu::Hud& target, unsigned width, unsigned height, float time, std::span<const Words> lines,
                bool motionFilter, const raysynapse::stage::UpdateReport& animation,
                std::string_view problem, std::string_view output = {}) {
        using namespace raysynapse;
        using glm::vec2, glm::vec4;
        (void)fonts.beginFrame();
        for (const auto& r : extraRects)
            target.rect(r.box, r.colour, r.style);
        for (const auto& s : extraSprites)
            target.sprite(s.texture, s.box, s.uv, s.colour, s.style);
        auto& report = detail::observedHud();
        if (report.active) {
            report.hostOverlay = true;
            report.problemChannel = true;
        }
        // Keep each key beside its action and leave room for the longest greeting.
        const bool narrow = width < height;
        const float unit = std::min({float(height) / 720, float(width) / 400, 10.f});
        const auto write = [&](std::u8string_view words, vec2 at, float size, vec4 colour = vec4(1)) {
            const text::Style style{.size = size * unit, .width = float(width) - 2 * at.x * unit};
            if (style.size < 4 || style.width <= 0)
                return; // Too small to be legible.
            if (report.active)
                report.lines.emplace_back(reinterpret_cast<const char*>(words.data()), words.size());
            text::draw(target, fonts, font, words, (at + vec2(0, 2)) * unit, style, {0, 0, 0, .5f});
            text::draw(target, fonts, font, words, at * unit, style, colour);
        };
        constexpr std::array<std::u8string_view, 6> greetings{u8"Hello!",     u8"Γειά σου!", u8"Привет!",
                                                              u8"こんにちは", u8"你好",      u8"안녕하세요"};
        write(greetings[std::size_t(time / 2) % greetings.size()], {32, 22}, 44);
        for (const auto& line : lines) // The "text" lines of game.json.
            if (line.shown(narrow))
                write(named(line.words), line.at, line.size);
        if (motionFilter)
            write(preset == Preset::low ? u8"4  History guard (bloom off)" : u8"4  Coverage bloom + history guard",
                  {32, 142}, 18);
        if (!output.empty()) // Result of key 5 or 6.
            write(std::u8string(output.begin(), output.end()), {32, 166}, 18);
        for (const auto& extra : extraText)
            write(extra.words, extra.at, extra.size, extra.colour);
        if (!animation) {
            const auto reason = animation.message();
            write(std::u8string(reason.begin(), reason.end()), {34, errorY}, 18, {1, .82f, .3f, 1});
        }
        if (!problem.empty()) // ./dev could not apply the last save. The previous state keeps running.
            write(std::u8string(problem.begin(), problem.end()), {34, problemY}, 18, {1, .82f, .3f, 1});
        extraText.clear();
        extraRects.clear();
        extraSprites.clear();
    }
    // Clear the owned Hud, build the full starter overlay plus queued extras, and return it for Pipeline::setHud.
    const raysynapse::gpu::Hud& draw(unsigned width, unsigned height, float time, std::span<const Words> lines,
                                 bool motionFilter, const raysynapse::stage::UpdateReport& animation,
                                 std::string_view problem, std::string_view output = {}) {
        hud.clear();
        append(hud, width, height, time, lines, motionFilter, animation, problem, output);
        return hud;
    }
};
} // namespace host
