// SPDX-License-Identifier: MIT
// Tidal Relay HUD. Reads the rules and writes quads and text. Sizes follow the shorter side of
// the view, so a phone and a desktop see the same layout.
#pragma once

#include "reef.hpp"
#include "rules.hpp"

#include <raysynapse/render/scene.hpp>
#include <raysynapse/text/hud.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <filesystem>
#include <iterator>
#include <stdexcept>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tidal {

struct Popup {
    glm::vec3 at{0};
    std::string text;
    glm::vec3 tint{1};
    float age = 9;
};
inline constexpr std::size_t popupLimit = 2; // Over the tug and over the relay

class Overlay {
    using vec2 = glm::vec2;
    using vec3 = glm::vec3;
    using vec4 = glm::vec4;
    using Align = raysynapse::text::Align;

  public:
    Overlay(const std::filesystem::path& font, unsigned icons) : icons_(icons) {
        std::ifstream file(font, std::ios::binary);
        const std::vector<char> bytes{std::istreambuf_iterator<char>(file), {}};
        if (bytes.empty())
            throw std::runtime_error("Missing the game font " + font.string() + ". Rebuild the player");
        face_ = fonts_.add(std::as_bytes(std::span(bytes)));
    }

    // Shapes for the panels and marks: disc, lantern, heart and arrow in one row.
    static raysynapse::render::Texture iconSheet() {
        constexpr unsigned size = 64;
        const auto cover = [](float d) { return std::clamp(.5f - d * float(size) * .5f, 0.f, 1.f); }; // d in half cells
        const auto capsule = [](vec2 p, vec2 a, vec2 b, float r) {
            const auto ab = b - a;
            return glm::length(p - a - ab * std::clamp(glm::dot(p - a, ab) / glm::dot(ab, ab), 0.f, 1.f)) - r;
        };
        const auto box = [](vec2 p, vec2 half, float r) {
            const auto q = glm::abs(p) - half + r;
            return glm::length(glm::max(q, vec2(0))) + std::min(std::max(q.x, q.y), 0.f) - r;
        };
        raysynapse::render::Texture t{"HUD marks", size * 4, size, 1, raysynapse::render::Format::srgb8, {}};
        t.bytes.assign(std::size_t(size) * size * 16, 255);
        for (unsigned y = 0; y < size; ++y)
            for (unsigned x = 0; x < size * 4; ++x) {
                const vec2 p((float(x % size) + .5f) / size * 2 - 1, (float(y) + .5f) / size * 2 - 1);
                float d = 0;
                switch (x / size) {
                case 0: d = glm::length(p) - .97f; break;
                case 1: // Lantern: body, cap, base and ring
                    d = std::min({box(p - vec2(0, .1f), {.42f, .46f}, .22f), box(p - vec2(0, .70f), {.58f, .13f}, .08f),
                                  box(p + vec2(0, .44f), {.50f, .11f}, .08f), std::abs(glm::length(p + vec2(0, .68f)) - .17f) - .055f});
                    break;
                case 2: { // Life ring
                    d = std::abs(glm::length(p) - .62f) - .27f;
                    const float cut = std::min(std::abs(p.x - p.y), std::abs(p.x + p.y)) * .707f - .10f;
                    d = std::max(d, -cut);
                    break;
                }
                default:
                    d = std::min({capsule(p, {-.7f, 0}, {.6f, 0}, .13f), capsule(p, {.62f, 0}, {.12f, -.5f}, .13f),
                                  capsule(p, {.62f, 0}, {.12f, .5f}, .13f)});
                }
                t.bytes[(std::size_t(y) * size * 4 + x) * 4 + 3] = std::uint8_t(cover(d) * 255 + .5f);
            }
        return t;
    }

    struct View {
        float width, height, clock, banner;
        bool flying;
        const raysynapse::render::Perspective& camera;
        const std::array<Popup, popupLimit>& popups;
        float title; // 1 on the title screen, 0 in play
        float ended; // Rises to 1 after the last frame of a run
        bool touch;  // Name taps instead of keys
    };

    const raysynapse::gpu::Hud& draw(const Rules& r, const View& v) {
        hud_.clear();
        fonts_.beginFrame();
        w = v.width;
        h = v.height;
        s = std::max(.62f, std::min(h / 720, w / 640)) * (v.touch ? 1.25f : 1.f); // A phone is small in the hand.
        pad = std::round(std::min(22 * s, w * .035f));
        const vec3 cream(1, .97f, .90f), gold(1, .80f, .36f), coral(1, .47f, .38f), mint(.55f, .97f, .90f);

        if (v.flying) {
            const std::string_view text = w > 560 * s ? "Free flight   WASD move   Q E height   ` returns" : "Free flight   ` returns";
            const float wide = measure(text, 15).x;
            panel(pad, h - pad - 32 * s, wide + 28 * s, 32 * s, .5f);
            write(text, pad + 14 * s, h - pad - 26 * s, 15, cream);
            popups(v, 0);
            return hud_;
        }
        const float top = pad + 62 * s;
        if (r.phase != Phase::title) {
            const float shown = 1 - v.title;
            warnings(r, v, coral);
            // Left: score and hull
            const auto score = std::to_string(r.score);
            const float left = std::max(118 * s, measure(score, 30).x + 32 * s);
            panel(pad, pad, left, 62 * s, .42f * shown);
            write(score, pad + 15 * s, pad + 3 * s, 30, cream, shown);
            for (int i = 0; i < hullFull; ++i)
                icon(2, pad + (15 + 21 * float(i)) * s, pad + 38 * s, 16 * s, i < r.hull ? coral : cream, i < r.hull ? shown : .28f * shown);
            // Middle: tide and the lights it still needs
            const int quota = r.quota();
            const float step = std::min(19 * s, (w - 2 * pad - left * 2 - 40 * s) / float(quota)), row = step * float(quota);
            const bool room = step > 9 * s;
            const auto tide = "Tide " + std::to_string(r.tide + 1) + " of " + std::to_string(tides);
            const float middle = std::max(row, measure(tide, 16).x) + 32 * s;
            const float down = room ? 0 : 70 * s; // A narrow phone gives the row its own line.
            const float each = room ? step : std::min(19 * s, (w - 2 * pad - 32 * s) / float(quota));
            const float span = room ? middle : std::max(each * float(quota), measure(tide, 16).x) + 32 * s;
            panel((w - span) * .5f, pad + down, span, 62 * s, .42f * shown);
            write(tide, w * .5f, pad + down + 7 * s, 16, cream, .9f * shown, Align::center);
            for (int i = 0; i < quota; ++i) {
                const bool home = i < r.delivered, aboard = !home && i < r.delivered + r.towed;
                const float pulse = aboard ? 1 + .10f * std::sin(v.clock * 6 - float(i)) : 1;
                const float size = std::min(20 * s, each * 1.15f) * pulse;
                icon(1, (w - each * float(quota)) * .5f + each * (float(i) + .5f) - size * .5f, pad + down + 44 * s - size * .5f, size,
                     home ? gold : aboard ? mint : cream, (home || aboard ? 1.f : .30f) * shown);
            }
            // Right: time and spring
            const int seconds = int(std::ceil(r.left));
            const bool urgent = seconds <= 10 && r.phase == Phase::play;
            const float beat = urgent ? .5f + .5f * std::sin(v.clock * 9) : 0;
            panel(w - pad - left, pad, left, 62 * s, .42f * shown);
            write(std::to_string(seconds) + " s", w - pad - 15 * s, pad + 3 * s, 30, glm::mix(cream, coral, urgent ? .4f + .6f * beat : 0.f), shown,
                  Align::right);
            const float bar = left - 30 * s, x = w - pad - 15 * s - bar, y = pad + 43 * s;
            const bool ready = r.charge >= dashCost;
            pill(x, y, bar, 8 * s, vec4(cream, .24f * shown));
            const float filled = std::max(8 * s, bar * std::clamp(r.charge, 0.f, 1.f));
            pill(x, y, filled, 8 * s, vec4(ready ? mint : gold, shown));
            hud_.rect({x + bar * dashCost - s * .75f, y, 1.5f * s, 8 * s}, {.03f, .16f, .2f, .75f * shown});
            const auto flow = r.flow();
            if (glm::length(flow) > .12f) {
                const float wide = measure("Drift", 15).x + 58 * s;
                panel(pad, h - pad - 32 * s, wide, 32 * s, .42f);
                write("Drift", pad + 14 * s, h - pad - 26 * s, 15, cream, .95f);
                const bool across = std::abs(flow.x) > std::abs(flow.y);
                const int turn = across ? (flow.x > 0 ? 0 : 2) : (flow.y > 0 ? 1 : 3);
                arrow(turn, pad + wide - 32 * s, h - pad - 25 * s, 18 * s, mint);
            }
        }
        popups(v, top);
        if (r.phase == Phase::title) {
            title(v, cream, gold, mint);
        } else if (r.paused) {
            card("Paused", 34, cream, v.touch ? std::vector<std::string>{"Tap to resume"} : std::vector<std::string>{"P resumes", "R starts again"}, 1);
        } else if (r.phase == Phase::clear) {
            card("Tide " + std::to_string(r.tide + 1) + " cleared", 30, gold, {"Hull patched. The next tide is rising."}, 1);
        } else if (r.phase == Phase::won || r.phase == Phase::lost) {
            const bool won = r.phase == Phase::won;
            card(won ? "All lights home" : r.hull == 0 ? "Tug overboard" : "The tide went out", 40, won ? gold : coral,
                 {"Score " + std::to_string(r.score) + "   Best " + std::to_string(r.best),
                  std::to_string(r.rescued) + (r.rescued == 1 ? " light rescued" : " lights rescued"), v.touch ? "Tap to sail again" : "Enter sails again"},
                 v.ended);
        } else if (v.banner > 0) {
            const float alpha = std::clamp(v.banner * 2.5f, 0.f, 1.f) * std::clamp((2.4f - v.banner) * 5, 0.f, 1.f);
            const auto text = "Bring " + std::to_string(r.quota()) + " lights to the relay";
            const float wide = measure(text, 19).x + 36 * s, y = top + (w < 640 * s ? 82 : 12) * s;
            panel((w - wide) * .5f, y, wide, 38 * s, .5f * alpha);
            write(text, w * .5f, y + 6 * s, 19, gold, alpha, Align::center);
        }
        return hud_;
    }

  private:
    raysynapse::text::Fonts fonts_;
    raysynapse::text::Fonts::Id face_ = 0;
    raysynapse::gpu::Hud hud_;
    unsigned icons_;
    float w = 1, h = 1, s = 1, pad = 0;
    static constexpr vec3 ink{.015f, .13f, .17f};

    [[nodiscard]] vec2 measure(std::string_view text, float size) {
        return fonts_.measure(face_, text, {.size = std::max(4.f, std::round(size * s))});
    }
    void write(std::string_view text, float x, float y, float size, vec3 tint, float alpha = 1, Align align = Align::left) {
        if (alpha <= .01f)
            return;
        const raysynapse::text::Style style{.size = std::max(4.f, std::round(size * s)), .align = align};
        const float drop = std::max(1.f, std::round(style.size * .05f));
        raysynapse::text::draw(hud_, fonts_, face_, text, {x, y + drop}, style, vec4(ink, .55f * alpha));
        raysynapse::text::draw(hud_, fonts_, face_, text, {x, y}, style, vec4(tint, alpha));
    }
    void icon(int cell, float x, float y, float size, vec3 tint, float alpha) {
        if (alpha > .01f)
            hud_.sprite(icons_, {x, y, size, size}, {float(cell) * .25f, 0, .25f, 1}, vec4(tint, alpha));
    }
    // Quarter turns clockwise from right. UVs can mirror but not rotate, so up and down use strokes.
    void arrow(int turn, float x, float y, float size, vec3 tint) {
        if (turn % 2 == 0)
            hud_.sprite(icons_, {x, y, size, size}, turn ? vec4(1, 0, -.25f, 1) : vec4(.75f, 0, .25f, 1), vec4(tint, 1));
        else
            for (int i = 0; i < 7; ++i) { // A stacked head and a stem
                const float t = float(i) / 7, wide = size * (.16f + .8f * (turn == 1 ? 1 - t : t));
                hud_.rect({x + (size - wide) * .5f, y + size * (turn == 1 ? .45f + .5f * t : .05f + .5f * t), wide, size * .5f / 7 + .5f}, vec4(tint, 1));
                if (!i)
                    hud_.rect({x + size * .42f, y + size * (turn == 1 ? .05f : .5f), size * .16f, size * .45f}, vec4(tint, 1));
            }
    }
    void corner(float x, float y, float r, float u, float v, vec4 c) {
        hud_.sprite(icons_, {x, y, r, r}, {u * .125f, v * .5f, .125f, .5f}, c);
    }
    void rounded(float x, float y, float width, float height, float r, vec4 c) {
        if (c.a <= .004f)
            return;
        x = std::round(x), y = std::round(y), width = std::round(width), height = std::round(height);
        r = std::floor(std::min({r, width * .5f, height * .5f}));
        corner(x, y, r, 0, 0, c);
        corner(x + width - r, y, r, 1, 0, c);
        corner(x, y + height - r, r, 0, 1, c);
        corner(x + width - r, y + height - r, r, 1, 1, c);
        hud_.rect({x + r, y, width - 2 * r, r}, c);
        hud_.rect({x, y + r, width, height - 2 * r}, c);
        hud_.rect({x + r, y + height - r, width - 2 * r, r}, c);
    }
    void panel(float x, float y, float width, float height, float alpha) { rounded(x, y, width, height, 14 * s, vec4(ink, alpha)); }
    void pill(float x, float y, float width, float height, vec4 c) { rounded(x, y, width, height, height * .5f, c); }

    void card(const std::string& head, float size, vec3 tint, const std::vector<std::string>& lines, float shown) {
        if (shown <= .01f)
            return;
        float wide = measure(head, size).x;
        for (const auto& line : lines)
            wide = std::max(wide, measure(line, 17).x);
        const float tall = (size * 1.25f + 26 * float(lines.size()) + 34) * s, grow = 1 - .06f * (1 - shown);
        wide = std::min(w - 2 * pad, wide + 72 * s) * grow;
        // Every card has one place, below the lighthouse.
        float y = h * .775f - tall * .5f + 14 * s * (1 - shown);
        rounded((w - wide) * .5f, y, wide, tall, 20 * s, vec4(ink, .66f * shown));
        y += 13 * s;
        write(head, w * .5f, y, size, tint, shown, Align::center);
        y += (size * 1.25f + 6) * s;
        for (const auto& line : lines) {
            write(line, w * .5f, y, 17, {1, .97f, .90f}, .95f * shown, Align::center);
            y += 26 * s;
        }
    }
    void title(const View& v, vec3 cream, vec3 gold, vec3 mint) {
        const float a = std::clamp(v.title * 1.4f, 0.f, 1.f);
        const float fit = std::min(1.f, (w - 2 * pad) / measure("Tidal Relay", 78).x);
        const bool narrow = w < 900 * s;
        const float x = narrow ? w * .5f : w * .075f;
        const auto align = narrow ? Align::center : Align::left;
        float y = narrow ? h * .62f : h * .30f;
        // A soft shade under the words. The scene stays visible round it.
        const float wide = narrow ? w - 2 * pad : measure("Tidal Relay", 78).x + 76 * s;
        rounded(narrow ? pad : x - 38 * s, y - 22 * s, wide, 270 * s, 26 * s, vec4(ink, .50f * a));
        write("Tidal Relay", x, y, 78 * fit, cream, a, align);
        write("Tow lost lights home", x, y + 92 * s, 25, gold, a, align);
        write(v.touch ? "Hold a finger where you want to go" : "WASD or hold the pointer to steer", x, y + 140 * s, 18, cream, .95f * a, align);
        write(v.touch ? "Tap with a second finger to dash" : "Space springs through shock waves", x, y + 166 * s, 18, cream, .95f * a, align);
        const float beat = .72f + .28f * std::sin(v.clock * 3.2f);
        write(v.touch ? "Tap to set sail" : "Press Enter to set sail", x, y + 206 * s, 21, mint, a * beat, align);
    }
    void warnings(const Rules& r, const View& v, vec3 tint) {
        for (const auto& m : r.mantas) { // Warn before a flock crosses the edge.
            if (!m.alive || !m.leader || m.age > 2.5f)
                continue;
            const auto spot = v.camera.project({m.at.x, .2f, m.at.y});
            if (!spot || spot->inside)
                continue;
            const auto uv = glm::clamp(spot->uv, vec2(.03f, .16f), vec2(.97f, .93f));
            const float size = (30 + 5 * std::sin(v.clock * 11)) * s;
            icon(0, uv.x * w - size * .5f, uv.y * h - size * .5f, size, tint, .92f);
            write("!", uv.x * w, uv.y * h - 15 * s, 24, {1, 1, 1}, 1, Align::center);
        }
    }
    void popups(const View& v, float top) {
        std::optional<vec4> taken; // left, right, top, bottom of the first line
        const float line = 27 * s;
        for (const auto& p : v.popups) {
            if (p.age >= 1.14f)
                continue;
            const auto spot = v.camera.project(p.at + vec3(0, .9f + p.age * .5f, 0));
            if (!spot || !spot->inside)
                continue;
            const float grow = 1 + .35f * std::exp(-p.age * 11), wide = measure(p.text, 21).x;
            const float x = std::clamp(spot->uv.x * w, pad + wide * .5f, std::max(pad + wide * .5f, w - pad - wide * .5f));
            float y = std::clamp(spot->uv.y * h - line, top, std::max(top, h - pad - line));
            if (taken && x - wide * .5f < taken->y && x + wide * .5f > taken->x && y < taken->w && y + line > taken->z)
                y = taken->w + line < h - pad ? taken->w + 2 * s : taken->z - line - 2 * s;
            taken = {x - wide * .5f, x + wide * .5f, y, y + line};
            const float alpha = std::clamp((1.14f - p.age) * 4, 0.f, 1.f), size = 21 * grow;
            // A soft dark edge keeps the words readable on foam, sand and coral.
            for (const float reach : {2.6f, 1.5f})
                for (int k = 0; k < 8; ++k) {
                    const float a = float(k) * .785398f;
                    write(p.text, x + std::cos(a) * reach * s, y + std::sin(a) * reach * s, size, {.01f, .09f, .11f},
                          alpha * alpha * alpha * (reach > 2 ? .16f : .34f), Align::center);
                }
            write(p.text, x, y, size, p.tint, alpha, Align::center);
        }
    }
};
} // namespace tidal
