// SPDX-License-Identifier: MIT
// Night Shift's heads-up display. Words come from the engine's text module and the
// few signs from icons.hpp. Included by game.hpp.
#pragma once

#include "game.hpp"

#include <raysynapse/text/hud.hpp>

namespace shift {
inline void Game::loadFont() {
#ifdef SHIFT_FONT
    static constexpr unsigned char file[] = {
#include "night-shift-font.inc"
    };
    face = fonts.add(std::as_bytes(std::span(file)));
#endif
}

// A scale of 1 gives capitals about 7 pixels high. Spacing is in ems.
namespace type {
inline constexpr float em = 10.4f;
[[nodiscard]] inline raysynapse::text::Style style(float scale, float spacing) {
    const float size = std::clamp(em * scale, 4.f, 200.f);
    return {.size = size, .spacing = spacing * size};
}
} // namespace type

inline float Game::textWidth(std::string_view text, float scale, float spacing) {
    if (text.empty())
        return 0;
    const auto style = type::style(scale, spacing);
    return fonts.measure(face, text, style).x - style.spacing;
}

inline void Game::label(std::string_view text, float x, float y, float scale, glm::vec4 color, float spacing) {
    if (text.empty())
        return;
    const auto style = type::style(scale, spacing);
    // A soft edge in the dark keeps thin strokes readable over lamps.
    const float drop = std::max(1.f, std::round(.07f * style.size));
    raysynapse::text::draw(hud, fonts, face, text, {x, y + drop}, style, {.006f, .012f, .016f, .72f * color.a});
    raysynapse::text::draw(hud, fonts, face, text, {x, y}, style, color);
}

inline void Game::centred(std::string_view text, float x, float y, float scale, glm::vec4 color, float spacing) {
    label(text, x - .5f * textWidth(text, scale, spacing), y, scale, color, spacing);
}

inline void Game::icon(unsigned index, float x, float y, float size, glm::vec4 color) {
    constexpr float n = float(icons::count);
    hud.sprite(station.props.signs, {x - .5f * size, y - .5f * size, size, size}, {float(index) / n, 0, 1 / n, 1}, color);
}

inline void Game::overlay(const render::Perspective& lens, float width, float height) {
    using namespace std::string_view_literals;
    // Height sets the unit. Narrow views lower it so every line fits.
    const float s = std::clamp(std::min(height / 360, width / 420), .75f, 6.f);
    const float pad = 13 * s, row = 11 * s;
    const float cx = .5f * width, cy = .5f * height;
    const glm::vec4 gold{.96f, .74f, .36f, 1}, ivory{.96f, .93f, .86f, 1}, dim{.86f, .84f, .79f, .82f};
    const auto fade = [](glm::vec4 c, float a) { return glm::vec4(glm::vec3(c), c.a * a); };
    const auto fit = [&](std::string_view text, float scale, float spacing = 0, float inset = 0) {
        const float most = width - 2 * (pad + inset), wide = textWidth(text, scale, spacing);
        return wide > most ? std::max(.4f, scale * most / wide) : scale;
    };
    // Instead of a box, darken the picture softly behind the words.
    const auto veil = [&](float x, float y, float w, float h, float alpha) {
        constexpr float n = float(icons::count);
        hud.sprite(station.props.signs, {x, y, w, h}, {(float(icons::veil) + .02f) / n, .02f, .96f / n, .96f},
                   {.004f, .010f, .014f, alpha});
    };
    const auto panel = [&](float x, float y, float w, float h) {
        hud.rect({x, y, w, h}, {.008f, .024f, .028f, .84f});
        hud.rect({x, y, w, std::max(1.f, .5f * s)}, fade(gold, .6f));
    };
    // One key as an outlined cap. Returns the width used.
    const auto keycap = [&](std::string_view name, float x, float y, float scale, glm::vec4 color) {
        const float tall = 14 * scale, wide = std::max(tall, textWidth(name, .86f * scale) + 7 * scale);
        const float line = std::max(1.f, std::round(.55f * scale));
        const float left = std::round(x), top = std::round(y - 3.6f * scale), w = std::round(wide), h = std::round(tall);
        hud.rect({left, top, w, h}, {.006f, .016f, .020f, .58f * color.a});
        hud.rect({left, top, w, line}, color);
        hud.rect({left, top + h - line, w, line}, color);
        hud.rect({left, top + line, line, h - 2 * line}, color);
        hud.rect({left + w - line, top + line, line, h - 2 * line}, color);
        centred(name, left + .5f * w, top + .5f * h - 4.1f * scale, .86f * scale, color);
        return w;
    };
    struct Hint {
        std::string_view key, does;
    };
    // Keys and what they do on one line. Measures without drawing when alpha is negative.
    const auto keys = [&](std::span<const Hint> list, float x, float y, float scale, float alpha) {
        const float start = x;
        for (const auto& item : list) {
            if (x > start)
                x += 11 * scale;
            const float cap = std::round(std::max(14 * scale, textWidth(item.key, .86f * scale) + 7 * scale));
            if (alpha >= 0) {
                (void)keycap(item.key, x, y, scale, fade(gold, .9f * alpha));
                label(item.does, x + cap + 5 * scale, y, scale, fade(ivory, .9f * alpha));
            }
            x += cap + 5 * scale + textWidth(item.does, scale);
        }
        return x - start;
    };

    // The inspection key replaces the hints, even during frozen flight.
    // Swatches are display values. Label each count so the key also works in grayscale.
    if (layersEnabled() && height >= 180 && width >= 80) {
        constexpr std::array names{"0"sv, "1"sv, "2"sv, "3"sv, "4"sv, "8"sv, "16"sv, "32"sv, "64+"sv};
        constexpr std::array colors{0x000000, 0x2a3252, 0x365090, 0x26689e, 0x0e82a0,
                                    0x2eac9c, 0xf0b24e, 0xffda8c, 0xfffaf2};
        const float k = std::min(s, (width - 2 * pad) / 276);
        const float y = height - pad - 15 * s;
        if (k >= .75f) {
            panel(pad, y, 276 * k, 15 * k);
            label("LAYERS", pad + 6 * k, y + 4 * k, .8f * k, ivory, .1f);
            for (std::size_t i = 0; i < names.size(); ++i) {
                const float x = pad + (58 + 23 * float(i)) * k;
                const auto rgb = colors[i];
                hud.rect({x - k, y + 3 * k, 9 * k, 9 * k}, {.45f, .46f, .48f, 1});
                hud.rect({x, y + 4 * k, 7 * k, 7 * k},
                         {float(rgb >> 16) / 255, float((rgb >> 8) & 255) / 255, float(rgb & 255) / 255, 1});
                label(names[i], x + 10 * k, y + 4 * k, .8f * k, ivory);
            }
        } else
            label("I  LAYERS", pad, y + 4 * s, .8f, ivory);
    }

    // The inspection card replaces the objective. Keep the centre clear in flight.
    float headerBottom = pad + 34 * s;
    if (showCounts || status_.frozen) {
        const unsigned n = showCounts ? (counts[2].views ? 3u : 2u) : 0u;
        const bool bytes = n && charges[0];
        const float rows = 1 + float(n) + (n ? (bytes ? 2.f : 1.f) : 0.f);
        const float k = std::min({s, (width - 2 * pad) / (n ? 190.f : 96.f), (height - 2 * pad) / (12 * rows + 10)});
        if (k < .45f) {
            label(status_.frozen ? "P  RESUME"sv : "COUNTS"sv, 3, 2, .6f, gold);
            return;
        }
        const float w = (n ? 190 : 96) * k, x = pad + 7 * k, right = pad + w - 7 * k;
        headerBottom = pad + (12 * rows + 7) * k;
        panel(pad, pad, w, headerBottom - pad);
        const auto line = [&](float index) { return pad + (6 + 12 * index) * k; };
        const auto ending = [&](std::string_view text, float at, float y, glm::vec4 color) {
            label(text, at - textWidth(text, k), y, k, color);
        };
        label(status_.frozen ? "FROZEN" : "CAMERAS", x, line(0), .85f * k, gold, .14f);
        ending(status_.frozen ? "P  Resume" : "G  Hide", right, line(0), dim);
        constexpr std::array names{"Main"sv, "Monitor"sv, "Split"sv};
        std::array<char, 80> text{};
        const auto format = [&]<class... Args>(std::format_string<Args...> f, Args&&... args) {
            const auto end = std::format_to_n(text.begin(), text.size(), f, std::forward<Args>(args)...).out;
            return std::string_view(text.data(), std::size_t(end - text.begin()));
        };
        for (unsigned i = 0; i < n; ++i) {
            const auto& t = counts[i];
            const float y = line(float(i + 1));
            label(names[i], x, y, k, ivory);
            if (t.views) {
                ending(format("{} draws", t.opaque.calls + t.transparent.calls), x + 100 * k, y, ivory);
                ending(format("{} px", t.pixels), right, y, ivory);
            } else
                ending("unavailable", right, y, dim);
        }
        if (n) {
            const auto mode = !pipelineView ? "K  Spare views unavailable"sv : !keepRequested ? "K  Spare views off"sv
                              : splitReady() ? "K  Spare views ready"sv : "K  Active views only"sv;
            label(mode, x, line(float(n + 1)), k, dim);
            if (bytes) {
                constexpr double mib = 1024. * 1024.;
#ifdef __EMSCRIPTEN__
                constexpr auto unit = "payload"sv;
#else
                constexpr auto unit = "allocated"sv;
#endif
                label(format("{:.1f} active  {:.1f} idle  {:.1f} MiB {}", targetBytes(0) / mib, targetBytes(1) / mib,
                             targetBytes(2) / mib, unit), x, line(float(n + 2)), .92f * k, ivory);
            }
        }
        if (status_.frozen || height < 180)
            return;
    }

    // The task, top left. It is bright when it changes and then steps back a little. Its dark ground stays, so it reads over brass and lamps.
    if (cardStep != status_.step || time < cardTime) {
        cardStep = status_.step;
        cardTime = time;
    }
    if (!showCounts && !status_.fly && !won()) {
        const float age = time - cardTime;
        const float shown = glm::smoothstep(0.f, .35f, age);
        const float strength = shown * glm::mix(1.f, .85f, glm::smoothstep(6.f, 8.f, age));
        const auto goal = status_.step == Step::findKey      ? "Take the brass key from the counter"sv
                          : status_.step == Step::throwLever ? "Unlock the route lever"sv
                                                             : "Setting the route"sv;
        const float big = fit(goal, 1.28f * s), wide = std::max(textWidth(goal, big), 90 * s);
        veil(-.35f * wide, -30 * s, 1.75f * wide + pad, 100 * s, .84f * shown);
        label("NIGHT SHIFT", pad, pad, .74f * s, fade(gold, strength), .2f);
        const float stop = pad + textWidth("NIGHT SHIFT", .74f * s, .2f) + 11 * s;
        for (int i = 0; i < 2; ++i) {
            const bool lit = i == 0 ? status_.step != Step::findKey : false;
            const bool now = i == (status_.step == Step::findKey ? 0 : 1);
            icon(lit ? icons::disc : icons::ring, stop + 8 * s * float(i), pad + 3.7f * s, 6 * s,
                 fade(gold, strength * (lit || now ? 1.f : .5f)));
        }
        label(goal, pad, pad + row + 2 * s, big, fade(ivory, strength));
    }

    // One quiet line for what is on, top right.
    std::array<char, 64> modes{};
    auto end = modes.begin();
    if (status_.parcels)
        end = std::format_to_n(end, modes.end() - end, "Parcels {} / {}", status_.parcels, parcelSlots).out;
    if (end != modes.begin() && !status_.fly) {
        const std::string_view line(modes.data(), std::size_t(end - modes.begin()));
        const float w = textWidth(line, s);
        veil(width - pad - 1.5f * w, -20 * s, 1.9f * w + pad, 70 * s, .5f);
        label(line, width - pad - w, pad, s, dim);
    }

    // The aim point grows a ring over something usable.
    const bool idle = status_.target == Target::lever && (status_.step == Step::routing || status_.step == Step::clear);
    const bool hot = status_.target != Target::none && !idle;
    if (!status_.inspecting && !status_.fly) {
        icon(icons::disc, cx, cy, 3.6f * s, {.02f, .03f, .03f, .55f});
        icon(icons::disc, cx, cy, 2.3f * s, hot ? gold : fade(ivory, .85f));
        if (hot)
            icon(icons::ring, cx, cy, 15 * s, fade(gold, .9f));
    }

    // The prompt sits below the subject.
    std::array<Hint, 2> prompt{};
    std::size_t prompts = 0;
    if (status_.inspecting) {
        prompt[prompts++] = {"MOUSE", "Turn the key"};
        prompt[prompts++] = {"E", "Put it away"};
    } else if (status_.target == Target::key)
        prompt[prompts++] = {"E", "Take the key"};
    else if (status_.target == Target::lever && status_.step == Step::throwLever)
        prompt[prompts++] = {"E", "Unlock and pull"};
    else if (status_.target == Target::lever && status_.step == Step::findKey)
        prompt[prompts++] = {"E", "Try the lever"};
    else if (status_.target == Target::robot)
        prompt[prompts++] = {"E", "Greet Tally"};
    else if (status_.target == Target::monitor)
        prompt[prompts++] = {"E", "Watch the hall"};
    else if (status_.holding && !hot)
        prompt[prompts++] = {"E", "Look at the key"};
    if (status_.parcelAimed && prompts < prompt.size())
        prompt[prompts++] = {"X", "Remove parcel"};
    const float promptY = .865f * height, toastY = promptY - 23 * s;
    if (prompts && !status_.fly) {
        const auto list = std::span<const Hint>(prompt).first(prompts);
        float k = 1.06f * s, w = keys(list, 0, 0, k, -1);
        if (w > width - 2 * pad) {
            k *= (width - 2 * pad) / w;
            w = keys(list, 0, 0, k, -1);
        }
        veil(cx - .85f * w, promptY - 18 * s, 1.7f * w, 44 * s, .62f);
        (void)keys(list, cx - .5f * w, promptY, k, 1);
    }

    // Point toward the objective, on screen or from the edge.
    const auto wanted = status_.step == Step::findKey ? Target::key : Target::lever;
    if (!status_.inspecting && !status_.fly && (status_.step == Step::findKey || status_.step == Step::throwLever) &&
        status_.target != wanted) {
        const auto point = status_.step == Step::findKey ? layout::key + glm::vec3(0, .014f, .004f) : objective();
        const auto p = lens.project(point);
        if (p && p->inside) {
            // A small flash on the object itself. It repeats every 2.1 seconds and rotates slightly.
            const float beat = std::fmod(time, 2.1f), wake = glm::smoothstep(0.f, .28f, beat) * (1 - glm::smoothstep(.34f, 1.15f, beat));
            const float size = (15 + 17 * wake) * s, x = p->uv.x * width, y = p->uv.y * height;
            icon(icons::glint, x, y, size, {1.f, .90f, .66f, .30f + .70f * wake});
        } else {
            const auto to = point - lens.eye;
            const auto r = glm::normalize(glm::cross(lens.forward, lens.up)), u = glm::cross(r, lens.forward);
            glm::vec2 d{glm::dot(to, r), -glm::dot(to, u)};
            if (glm::dot(to, lens.forward) < 0 && std::abs(d.x) < .2f)
                d.x = d.x < 0 ? -1.f : 1.f;
            d = glm::normalize(glm::length(d) > 1e-4f ? d : glm::vec2(1, 0));
            const auto cell = std::abs(d.x) > std::abs(d.y) ? (d.x > 0 ? icons::right : icons::left)
                                                            : (d.y > 0 ? icons::down : icons::up);
            const float reach = .36f * std::min(width, height);
            icon(cell, cx + reach * d.x, cy + reach * d.y, 15 * s, gold);
        }
    }

    if (won() && !status_.fly && !showCounts && routing < finish + 4.f) {
        const float a = std::clamp((routing - finish) / .5f, 0.f, 1.f) *
                        (1 - glm::smoothstep(finish + 3.4f, finish + 4.f, routing));
        const auto title = "LINE CLEAR"sv, news = "The 23:07 to North End leaves from platform 7"sv;
        const float big = fit(title, 2.7f * s, .16f), small = fit(news, 1.1f * s);
        const float top = .10f * height, w = std::max(textWidth(title, big, .16f), textWidth(news, small));
        veil(cx - .95f * w, top - 26 * s, 1.9f * w, 100 * s, .66f * a);
        centred(title, cx, top, big, fade(gold, a), .16f);
        const float rule = .32f * w;
        hud.rect({cx - rule, top + 9.4f * big, 2 * rule, std::max(1.f, .5f * s)}, fade(gold, .7f * a));
        centred(news, cx, top + 9.4f * big + 8 * s, small, fade(ivory, a));
        constexpr std::array again{Hint{"R", "Start another shift"}};
        const float k = .9f * s;
        (void)keys(again, cx - .5f * keys(again, 0, 0, k, -1), top + 9.4f * big + 25 * s, k, a);
    }

    if (!status_.message.empty()) {
        const float a = std::clamp(toastLeft / .4f, 0.f, 1.f), k = quiet ? .66f * s : .8f * s;
        const float scale = fit(status_.message, k, .13f), w = textWidth(status_.message, scale, .13f);
        const float x = quiet ? width - pad - .5f * w : cx, y = quiet ? pad + (status_.parcels ? 15 * s : 0) : toastY;
        veil(x - .8f * w, y - 14 * s, 1.6f * w, 36 * s, .6f * a);
        centred(status_.message, x, y, scale, fade(quiet ? dim : ivory, a), .13f);
    }

    // In flight only the way back is worth a line.
    if (status_.fly) {
        constexpr std::array back{Hint{"C", "Return"}};
        const float k = .86f * s, w = keys(back, 0, 0, k, -1);
        veil(width - pad - 1.6f * w, height - pad - 30 * s, 2.2f * w, 60 * s, .5f);
        (void)keys(back, width - pad - w, height - pad - 9 * s, k, .85f);
        return;
    }
    if (layersEnabled())
        return;
    if (showKeys) { // The full list on request, clear of the counter in the middle.
        constexpr std::array all{Hint{"WASD", "Move"}, Hint{"MOUSE", "Look"}, Hint{"E", "Use"}, Hint{"Z", "Zoom"},
                                 Hint{"F", "Flashlight"}, Hint{"N", "Drop a parcel"}, Hint{"X", "Remove a parcel"},
                                 Hint{"V", "Counter camera"}, Hint{"C", "Visit the clerk"}, Hint{"`", "Free flight"},
                                 Hint{"T", "Dust"}, Hint{"P", "Freeze"}, Hint{"R", "Restart"}, Hint{"H", "Close"}};
        const float k = std::min(.95f * s, (height - 2 * pad) / (17 * float(all.size()) + 14));
        const float w = std::min(132 * k, width - 2 * pad), tall = (17 * float(all.size()) + 8) * k;
        const float x = width - pad - w, y = std::max(pad, .5f * (height - tall));
        panel(x, y, w, tall);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const float line = y + (9 + 17 * float(i)) * k;
            (void)keycap(all[i].key, x + 8 * k, line, .9f * k, fade(gold, .9f));
            label(all[i].does, x + 50 * k, line, k, ivory);
        }
        return;
    }
    // The essentials for the first moments of a shift.
    const float early = std::clamp((9 - time) / 1.5f, 0.f, 1.f);
    if (early > 0) {
        constexpr std::array first{Hint{"WASD", "Move"}, Hint{"MOUSE", "Look"}, Hint{"H", "All keys"}};
        float k = .86f * s, w = keys(first, 0, 0, k, -1);
        if (w > width - 2 * pad) {
            k *= (width - 2 * pad) / w;
            w = keys(first, 0, 0, k, -1);
        }
        veil(-.3f * w, height - 44 * s, 1.75f * w, 74 * s, .55f * early);
        (void)keys(first, pad, height - pad - 9 * s, k, .9f * early);
    }
}
} // namespace shift
