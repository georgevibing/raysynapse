#pragma once

#include "console.hpp"
#include "debug-draw.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::render {
// The console on the screen: the log and the answers above, the line that you write below, and what it could
// become. engine/input/console-keys.hpp gives it the keyboard. See docs/console.md.
class ConsolePanel {
  public:
    enum class Key : std::uint8_t { up, down, left, right, begin, end, remove, complete, back, forward };

    explicit ConsolePanel(Console& console) : console(&console) {}
    bool open = false;
    float size = 9;     // Height of a capital in pixels.
    float share = .45f; // Of the height of the picture.

    // What the player writes, in UTF-8. "\n" runs the line and "\b" takes a letter away.
    void type(std::string_view text) {
        for (std::size_t i = 0; i < text.size(); ++i) {
            const char c = text[i];
            if (c == '\n')
                enter();
            else if (c == '\b') {
                if (const auto from = before(at); from != at)
                    line.erase(from, at - from), at = from;
            } else if (static_cast<unsigned char>(c) >= 32 && line.size() < 1000)
                line.insert(line.begin() + std::ptrdiff_t(at++), c);
            chosen = 0;
        }
    }
    void press(Key key) {
        switch (key) {
        case Key::left: at = before(at); break;
        case Key::right: at = after(at); break;
        case Key::begin: at = 0; break;
        case Key::end: at = line.size(); break;
        case Key::remove: line.erase(at, after(at) - at); break;
        case Key::up: // Lines from before, newest first.
            if (recalled < past.size())
                line = past[past.size() - ++recalled], at = line.size();
            break;
        case Key::down:
            if (recalled)
                line = --recalled ? past[past.size() - recalled] : std::string(), at = line.size();
            break;
        case Key::complete:
            if (const auto words = console->suggest(line); !words.empty()) {
                const auto from = line.find_last_of(" ;") + 1; // npos + 1 is the start.
                line.replace(from, std::string::npos, words[chosen++ % words.size()]);
                at = line.size();
                return;
            }
            break;
        case Key::back: scroll += 8; break;
        case Key::forward: scroll -= std::min(scroll, std::size_t(8)); break;
        }
        chosen = 0;
    }
    // Adds words of your own.
    void print(std::string_view text, LogLevel level = LogLevel::info) {
        while (true) {
            const auto end = text.find('\n');
            if (shown.size() == 400)
                shown.pop_front();
            shown.push_back({std::string(text.substr(0, end)), level});
            if (end == std::string_view::npos)
                break;
            text.remove_prefix(end + 1);
        }
    }
    // Once a frame, also while it is closed: it then only keeps up with the log.
    void draw(DebugDraw& draws, glm::vec2 picture) {
        follow();
        if (!open || picture.x < 1 || picture.y < 1)
            return;
        const float step = size * 1.75f, high = std::max(picture.y * share, 4 * step), left = size;
        const auto columns = std::size_t(std::max(8.f, picture.x / size - 2));
        draws.screenBox({0, 0}, {picture.x, high}, {.color = {.04f, .05f, .06f, 1}, .width = 0, .fill = .88f});
        const float base = high - step - size * .5f;
        const auto from = at >= columns - 3 ? at - (columns - 3) : 0; // A long line slides.
        draws.screenText({left, base}, "> " + line.substr(from, columns - 3), {.color = {1, 1, 1, 1}}, size);
        const float mark = left + size * float(2 + letters(std::string_view(line).substr(from, at - from)));
        draws.screenLine({mark, base + step * .9f}, {mark + size * .8f, base + step * .9f}, {.color = {1, .8f, .3f, 1}, .width = 2});
        // From the newest line up.
        float y = base - step * 1.2f;
        scroll = std::min(scroll, shown.empty() ? 0 : shown.size() - 1);
        for (auto each = shown.rbegin() + std::ptrdiff_t(scroll); each != shown.rend() && y > 0; ++each) {
            const auto rows = std::max<std::size_t>(1, (each->text.size() + columns - 1) / columns);
            for (auto row = rows; row-- > 0 && y > 0; y -= step)
                draws.screenText({left, y}, std::string_view(each->text).substr(row * columns, columns), {.color = color(each->level)}, size);
        }
        if (line.empty())
            return;
        std::string next;
        for (const auto& word : console->suggest(line, 6))
            next += word + "   ";
        if (!next.empty()) {
            draws.screenBox({0, high}, {picture.x, high + step * 1.3f}, {.color = {.1f, .11f, .13f, 1}, .width = 0, .fill = .88f});
            draws.screenText({left + 2 * size, high + step * .2f}, std::string_view(next).substr(0, columns), {.color = color(LogLevel::detail)}, size);
        }
    }

  private:
    struct Line {
        std::string text;
        LogLevel level;
    };
    static glm::vec4 color(LogLevel level) {
        return level == LogLevel::error     ? glm::vec4(1, .45f, .35f, 1)
               : level == LogLevel::warning ? glm::vec4(.98f, .78f, .35f, 1)
               : level == LogLevel::info    ? glm::vec4(.9f, .91f, .93f, 1)
                                            : glm::vec4(.62f, .65f, .7f, 1);
    }
    static bool inside(char c) { return (static_cast<unsigned char>(c) & 0xC0) == 0x80; } // Of a letter of several bytes.
    static std::size_t letters(std::string_view text) { return std::size_t(std::ranges::count_if(text, [](char c) { return !inside(c); })); }
    [[nodiscard]] std::size_t before(std::size_t from) const {
        while (from > 0 && inside(line[--from])) {}
        return from;
    }
    [[nodiscard]] std::size_t after(std::size_t from) const {
        if (from < line.size())
            ++from;
        while (from < line.size() && inside(line[from]))
            ++from;
        return from;
    }
    void enter() {
        const auto words = std::exchange(line, {});
        at = recalled = scroll = 0;
        if (words.find_first_not_of(' ') == std::string::npos)
            return;
        if (past.empty() || past.back() != words) {
            if (past.size() == 50)
                past.erase(past.begin());
            past.push_back(words);
        }
        follow();
        print("> " + words, LogLevel::detail);
        bool good = true;
        const auto answer = console->run(words, &good);
        follow(); // What the command wrote comes before its answer.
        if (!answer.empty())
            print(answer, good ? LogLevel::info : LogLevel::error);
    }
    void follow() {
        const auto* const log = Log::active();
        if (!log)
            return;
        for (const auto& each : log->last(100))
            if (each.number > seen)
                seen = each.number, print(each.topic + ": " + each.text, each.level);
    }

    Console* console;
    std::string line;
    std::deque<Line> shown;
    std::vector<std::string> past;
    std::size_t at = 0, recalled = 0, chosen = 0, scroll = 0;
    std::uint64_t seen = 0;
};
} // namespace engine::render
