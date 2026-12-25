#pragma once

#include "debug-draw.hpp"
#include "profile.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace engine::render {
// The profiler on the screen: what limits the frame, the last frames as bars, the passes of the graphics
// card, the zones of the game and the counters. Draw it last in each frame. Numbers change twice a second.
class ProfilePanel {
  public:
    glm::vec2 corner{12, 12}; // Upper left, in pixels of the picture.
    float size = 9;           // Height of a capital in pixels.
    unsigned passes = 10;     // The longest of the graphics card, and the rest as one line. 0 hides them.
    unsigned zones = 14;      // Lines of the game. 0 hides them.
    float smallest = .05f;    // Milliseconds. Zones and passes below it are left out.

    void draw(DebugDraw& draws, const Profiler& profiler) {
        const Zone own("Profiler panel");
        const auto now = std::chrono::steady_clock::now();
        if (now - written > std::chrono::milliseconds(500) || lines.empty()) {
            written = now;
            write(profiler);
        }
        const auto step = size * 1.75f, wide = size * float(COLUMNS), graph = size * 4.5f;
        const auto high = step * float(lines.size()) + graph + 3 * size;
        const auto left = corner.x + size, top = corner.y + size;
        draws.screenBox(corner, corner + glm::vec2(wide + 2 * size, high), {.color = {.04f, .05f, .06f, 1}, .width = 0, .fill = .82f});
        // Bars from the oldest to the newest frame. The line is the target.
        const auto target = float(profiler.settings().target);
        const auto bars = std::size_t(wide / 3);
        const auto base = top + 2 * step + graph;
        const auto level = [&](double ms) { return base - graph * std::min(1.f, float(ms) / (2 * target)); };
        for (std::size_t i = 0; i < bars; ++i)
            if (const auto frame = profiler.latest(i)) {
                const auto right = left + wide - 3 * float(i);
                const auto color = frame->ms > 1.5 * target ? BAD : frame->ms > 1.1 * target ? SLOW : GOOD;
                draws.screenBox({right - 2, level(frame->ms)}, {right, base}, {.color = color, .width = 0, .fill = .9f});
            }
        draws.screenLine({left, level(target)}, {left + wide, level(target)}, {.color = {1, 1, 1, .5f}, .width = 1});
        for (std::size_t i = 0; i < lines.size(); ++i)
            draws.screenText({left, top + step * float(i) + (i < 2 ? 0 : graph + size)}, lines[i].text, {.color = lines[i].color}, size);
    }

  private:
    static constexpr int COLUMNS = 52, NAME = 34;
    static constexpr glm::vec4 PLAIN{.92f, .93f, .95f, 1}, QUIET{.62f, .65f, .7f, 1}, GOOD{.45f, .75f, .55f, 1},
        SLOW{.95f, .75f, .3f, 1}, BAD{1, .4f, .3f, 1};
    struct Line {
        std::string text;
        glm::vec4 color;
    };

    template <class... T> void add(glm::vec4 color, const char* format, T... values) {
        char text[160];
        std::snprintf(text, sizeof(text), format, values...);
        lines.push_back({text, color});
    }
    void row(glm::vec4 color, std::string_view name, unsigned depth, double ms, double worst) {
        const auto inset = int(std::min(depth, 8u) * 2);
        const auto shown = std::string(name.substr(0, std::size_t(NAME - inset)));
        add(color, "%*s%-*s%8.2f%8.2f", inset, "", NAME - inset, shown.c_str(), ms, worst);
    }
    void write(const Profiler& profiler) {
        lines.clear();
        const auto recent = profiler.summary(60), all = profiler.summary();
        if (!recent.frames) {
            add(PLAIN, "%s", profiler.running() ? "Waiting for the first frames" : "The profiler is stopped");
            add(QUIET, "%s", "");
            return;
        }
        char card[32] = "not measured";
        if (recent.gpu)
            std::snprintf(card, sizeof(card), "%.1f", *recent.gpu);
        const bool slow = recent.average > 1.1 * profiler.settings().target;
        add(slow ? SLOW : PLAIN, "%.1f ms, %.0f a second   cpu %.1f   gpu %s", recent.average, 1000 / recent.average, recent.cpu, card);
        add(QUIET, "limit: %s   99%% under %.1f   worst %.1f", describe(recent.limit), all.p99, all.worst);
        if (passes) {
            auto found = profiler.rows(ProfileTrack::graphics);
            std::ranges::stable_sort(found, std::ranges::greater{}, &ProfileRow::ms);
            if (!found.empty())
                title("Graphics card");
            unsigned count = 0;
            double rest = 0;
            for (const auto& pass : found)
                if (pass.ms >= smallest && count < passes)
                    row(PLAIN, pass.name, 0, pass.ms, pass.worst), ++count;
                else
                    rest += pass.ms;
            if (rest >= smallest)
                add(QUIET, "%-*s%8.2f", NAME, "All others", rest);
        }
        if (zones) {
            title("Game");
            unsigned count = 0;
            for (const auto& zone : profiler.rows())
                if (std::max(zone.ms, zone.worst * .2) >= double(smallest) && count++ < zones)
                    row(zone.kind == ZoneKind::wait ? QUIET : PLAIN, zone.name, zone.depth, zone.ms, zone.worst);
        }
        std::string counted;
        for (const auto& count : profiler.counters()) {
            char text[64];
            const auto value = count.value;
            std::snprintf(text, sizeof(text), value >= 1e6 ? "%s%.*s %.2fM" : value >= 1e4 ? "%s%.*s %.1fk" : "%s%.*s %.0f",
                          counted.empty() ? "" : "   ", int(std::min<std::size_t>(count.name.size(), 24)), count.name.data(),
                          value >= 1e6 ? value / 1e6 : value >= 1e4 ? value / 1e3 : value);
            if (counted.size() + std::string_view(text).size() > std::size_t(COLUMNS)) {
                add(QUIET, "%s", counted.c_str());
                counted.clear();
                counted = std::string_view(text).substr(3);
            } else
                counted += text;
        }
        if (!counted.empty())
            add(QUIET, "%s", counted.c_str());
        if (const auto hitches = profiler.hitches(); !hitches.empty()) {
            const auto why = hitches.back().why();
            for (std::size_t at = 0; at < why.size() && at < 3 * std::size_t(COLUMNS); at += std::size_t(COLUMNS))
                add(SLOW, "%.*s", COLUMNS, why.c_str() + at);
        }
    }
    void title(const char* name) { add(QUIET, "%-*s%8s%8s", NAME, name, "ms", "worst"); }

    std::vector<Line> lines;
    std::chrono::steady_clock::time_point written{};
};
} // namespace engine::render
