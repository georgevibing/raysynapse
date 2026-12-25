#pragma once

#include "debug-draw.hpp"
#include "profile.hpp"
#include "time-control.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::render {
// Keeps the shapes, values and notes of the last frames, to look at them again while the game stands still. The
// game itself does not go back: see docs/look-back.md.
class DebugHistory {
  public:
    // The oldest frames go when there are more than this. When the shapes need more memory, some of the older frames
    // lose theirs, so that there are fewer the longer ago it was. Values and notes stay.
    explicit DebugHistory(std::size_t frames = 1200, std::size_t bytes = std::size_t(64) << 20) : most(std::max<std::size_t>(frames, 2)), room(bytes) {}

    // ---- While the game runs ----
    // A number of this frame, for a graph over time. At most 32 names. More are left out and counted.
    void value(std::string_view name, double value) {
        auto at = std::size_t(std::ranges::find(titles, name) - titles.begin());
        if (at == titles.size()) {
            if (at == maxValues) {
                ++skipped;
                return;
            }
            titles.emplace_back(name);
        }
        next.values.resize(std::max(next.values.size(), at + 1), NAN);
        next.values[at] = float(value);
    }
    // Something that happened in this frame, such as "the guard saw the player".
    void note(std::string_view text) {
        if (next.notes.size() < maxNotes)
            next.notes.emplace_back(text.substr(0, 120));
        else
            ++skipped;
    }
    // Once a frame, after your shapes and before the panels of other tools. `seconds` is the time of the game, as
    // TimeControl::seconds. If it has moved, the frame is kept. Returns the shapes to draw: yours, or those of the
    // frame that is looked at with its values below, in a picture of this size in pixels.
    [[nodiscard]] DebugDraw& show(DebugDraw& draws, double seconds, glm::vec2 picture) {
        const Zone own("Debug history");
        if (past.empty() || seconds != past.back().seconds) {
            now();
            keep(draws, seconds);
        } else
            next = {};
        if (winding && ++held > 20)
            look(winding);
        if (!looking())
            return draws;
        restore(past[drawn(at())]);
        for (const auto& group : draws.channels())
            shown.show(shown.channel(group.name), group.shown);
        panel(shown, picture);
        return shown;
    }

    // ---- Looking back ----
    // Moves by this many frames. Below zero is earlier.
    void look(int frames) {
        if (!past.empty())
            ago = std::size_t(std::clamp<std::int64_t>(std::int64_t(ago) - frames, 0, std::int64_t(past.size()) - 1));
    }
    // The same for as long as a key is held: -1, 1, or 0 to stop.
    void wind(int way) {
        winding = std::clamp(way, -1, 1), held = 0;
        look(winding);
    }
    void now() noexcept { ago = 0, winding = 0; }
    [[nodiscard]] bool looking() const noexcept { return ago > 0; }

    [[nodiscard]] std::size_t frames() const noexcept { return past.size(); }
    [[nodiscard]] std::size_t bytes() const noexcept { return used; }
    [[nodiscard]] std::size_t leftOut() const noexcept { return skipped; } // Values and notes over a limit.
    [[nodiscard]] double seconds() const { return past.empty() ? 0 : past.back().seconds - past.front().seconds; }
    void clear() { past.clear(), known.clear(), next = {}, used = 0, now(); }

    // The frame that is looked at, in words.
    [[nodiscard]] std::string text() const {
        if (past.empty())
            return "Nothing is kept yet";
        const auto& frame = past[at()];
        char line[96];
        std::snprintf(line, sizeof(line), "%.2f s ago, frame %zu of %zu", past.back().seconds - frame.seconds, at() + 1, past.size());
        std::string out = ago ? line : "Now, frame " + std::to_string(past.size()) + " of " + std::to_string(past.size());
        if (const auto older = frame.seconds - past[drawn(at())].from; older > 0)
            std::snprintf(line, sizeof(line), "\nIts shapes are from %.2f s before", older), out += line;
        for (std::size_t i = 0; i < frame.values.size(); ++i)
            if (!std::isnan(frame.values[i]))
                std::snprintf(line, sizeof(line), " %.4g", double(frame.values[i])), out += "\n" + titles[i] + line;
        for (const auto& note : frame.notes)
            out += "\n" + note;
        return out;
    }
    // All frames, one a line, for a spreadsheet: the time, each value and the notes.
    [[nodiscard]] std::string csv() const {
        const auto quoted = [](std::string_view text) {
            std::string out = "\"";
            for (const char c : text)
                out += c == '"' ? "\"\"" : std::string(1, c);
            return out + '"';
        };
        std::string out = "seconds";
        for (const auto& title : titles)
            out += "," + quoted(title);
        out += ",notes\n";
        char number[32];
        for (const auto& frame : past) {
            std::snprintf(number, sizeof(number), "%.4f", frame.seconds);
            out += number;
            for (std::size_t i = 0; i < titles.size(); ++i) {
                out += ',';
                if (i < frame.values.size() && !std::isnan(frame.values[i]))
                    std::snprintf(number, sizeof(number), "%.6g", double(frame.values[i])), out += number;
            }
            std::string notes;
            for (const auto& note : frame.notes)
                notes += (notes.empty() ? "" : "; ") + note;
            out += "," + (notes.empty() ? notes : quoted(notes)) + "\n";
        }
        return out;
    }

  private:
    static constexpr std::size_t maxValues = 32, maxNotes = 16;
    // Most shapes are the same as in the frame before. So they are kept in small pieces that frames share. A piece
    // ends where the shape itself says so, not after a fixed count: one more shape at the start moves no other piece.
    // Inside a piece, what the next shape has in common with the one before is not written again.
    struct Item {
        DebugRecord record;
        std::uint32_t channel;
    };
    static_assert(sizeof(Item) == 52, "Read as whole numbers, so it has no gaps");
    using Words = std::vector<std::uint32_t>;
    enum Shape : std::uint32_t { LINE, NEXT_LINE, FACE }; // Two points, one that goes on from the last, or three.
    struct Label {
        DebugLabel label;
        unsigned channel;
        bool screen;
    };
    using Piece = std::shared_ptr<const Words>;
    struct Frame {
        double seconds = 0;
        bool drawn = true; // Still has shapes,
        double from = 0;   // which are of this time.
        std::vector<Piece> shapes, screen;
        std::vector<Label> labels;
        std::vector<float> values; // In the order of the titles. Not a number where there was none.
        std::vector<std::string> notes;

        // Without the pieces.
        [[nodiscard]] std::size_t bytes() const {
            std::size_t out = sizeof(Frame) + (shapes.size() + screen.size()) * sizeof(Piece) + values.size() * sizeof(float);
            for (const auto& each : labels)
                out += sizeof(each) + each.label.text.size();
            for (const auto& note : notes)
                out += sizeof(note) + note.size();
            return out;
        }
    };
    using Known = std::unordered_map<std::uint64_t, Piece>;

    [[nodiscard]] std::size_t at() const { return past.size() - 1 - ago; }
    [[nodiscard]] static std::size_t weigh(const Piece& piece) { return sizeof(*piece) + 32 + piece->size() * sizeof(std::uint32_t); }
    void keep(const DebugDraw& draws, double seconds) {
        next.seconds = next.from = seconds;
        std::array<unsigned, DebugDraw::maxChannels> same{};
        for (std::size_t i = 0; i < draws.groups.size(); ++i)
            same[i] = shown.channel(draws.groups[i].name);
        Known fresh;
        for (std::size_t kind = 0; kind < draws.streams.size(); ++kind) {
            const bool screen = kind == DebugDraw::SCREEN;
            auto& pieces = screen ? next.screen : next.shapes;
            std::uint64_t sum = START;
            piece.clear();
            for (const auto& each : draws.streams[kind].items) {
                piece.push_back({each.record, same[each.channel]});
                const auto own = mix(piece.back());
                sum = (sum ^ own) * PRIME;
                if (own % 64 == 0 || piece.size() == 256)
                    pieces.push_back(share(fresh, sum)), sum = START;
            }
            if (!piece.empty())
                pieces.push_back(share(fresh, sum));
            for (const auto& each : draws.streams[kind].labels)
                next.labels.push_back({each.label, same[each.channel], screen});
        }
        known = std::move(fresh);
        used += next.bytes();
        past.push_back(std::exchange(next, {}));
        while (past.size() > most || (used > room && past.size() > 1)) {
            // The one whose loss leaves the smallest gap for its age.
            std::size_t least = 0;
            if (past.size() <= most) {
                double best = INFINITY;
                std::size_t before = 0, here = 0; // Drawn ones. The first and the last always stay.
                for (std::size_t i = 1; i < past.size(); ++i) {
                    if (!past[i].drawn)
                        continue;
                    if (here > before)
                        if (const auto gap = double(i - before) / double(past.size() - here); gap < best)
                            best = gap, least = here;
                    before = here, here = i;
                }
            }
            if (least)
                forget(past[least]);
            else {
                // The next one becomes the first, so it gets the shapes that are shown for it.
                if (past.size() > 1 && past[0].drawn && !past[1].drawn) {
                    used -= past[0].bytes() + past[1].bytes();
                    std::swap(past[0].shapes, past[1].shapes), std::swap(past[0].screen, past[1].screen), std::swap(past[0].labels, past[1].labels), std::swap(past[0].drawn, past[1].drawn), std::swap(past[0].from, past[1].from);
                    used += past[0].bytes() + past[1].bytes();
                }
                forget(past.front());
                used -= past.front().bytes();
                past.pop_front();
            }
        }
    }
    void forget(Frame& frame) {
        used -= frame.bytes();
        for (auto* const pieces : {&frame.shapes, &frame.screen})
            for (auto& each : *pieces) {
                if (each.use_count() == 1)
                    used -= weigh(each);
                each.reset();
            }
        frame.shapes = {}, frame.screen = {}, frame.labels = {}, frame.drawn = false;
        used += frame.bytes();
    }
    // The frame whose shapes stand for this one: its own, or the last before it.
    [[nodiscard]] std::size_t drawn(std::size_t index) const {
        while (index && !past[index].drawn)
            --index;
        return index;
    }
    static constexpr std::uint64_t START = 0xcbf29ce484222325, PRIME = 0x9e3779b97f4a7c15;
    [[nodiscard]] static std::uint64_t mix(const Item& item) {
        std::array<std::uint32_t, sizeof(Item) / 4> words;
        std::memcpy(words.data(), &item, sizeof(item));
        std::uint64_t out = START;
        for (const auto word : words)
            out = (out ^ word) * PRIME, out ^= out >> 29;
        return out;
    }
    // Runs of shapes of one kind: how many there are, their look, and then their points.
    void pack() {
        packed.clear();
        std::size_t run = 0;
        Shape before = LINE;
        for (std::size_t i = 0; i < piece.size(); ++i) {
            const auto& r = piece[i].record;
            const auto* const last = i ? &piece[i - 1] : nullptr;
            const auto shape = r.flags & DebugRecord::triangle || r.c != glm::vec3(0) ? FACE : last && before != FACE && last->record.b == r.a ? NEXT_LINE : LINE;
            if (!last || shape != before || r.color != last->record.color || r.width != last->record.width || r.flags != last->record.flags || piece[i].channel != last->channel) {
                run = packed.size();
                packed.insert(packed.end(), {shape | r.flags << 2 | piece[i].channel << 8, r.color, std::bit_cast<std::uint32_t>(r.width)});
            }
            packed[run] += 1u << 16;
            const auto point = [&](glm::vec3 p) { packed.insert(packed.end(), {std::bit_cast<std::uint32_t>(p.x), std::bit_cast<std::uint32_t>(p.y), std::bit_cast<std::uint32_t>(p.z)}); };
            if (shape != NEXT_LINE)
                point(r.a);
            point(r.b);
            if (shape == FACE)
                point(r.c);
            before = shape;
        }
    }
    template <class F> static void unpack(const Words& words, F&& each) {
        glm::vec3 last(0);
        for (std::size_t i = 0; i < words.size();) {
            const auto head = words[i], count = head >> 16;
            const auto shape = Shape(head & 3);
            DebugRecord r{.a = {}, .color = words[i + 1], .b = {}, .width = std::bit_cast<float>(words[i + 2]), .c = glm::vec3(0), .flags = head >> 2 & 63};
            i += 3;
            const auto point = [&] {
                const glm::vec3 p(std::bit_cast<float>(words[i]), std::bit_cast<float>(words[i + 1]), std::bit_cast<float>(words[i + 2]));
                i += 3;
                return p;
            };
            for (std::uint32_t n = 0; n < count; ++n) {
                r.a = shape == NEXT_LINE ? last : point();
                r.b = last = point();
                if (shape == FACE)
                    r.c = point();
                each(r, head >> 8 & 255);
            }
        }
    }
    // The piece that was just filled, or the same one from the frame before.
    [[nodiscard]] Piece share(Known& fresh, std::uint64_t sum) {
        pack();
        const auto equal = [&](const Piece& other) { return *other == packed; };
        Piece found;
        for (const auto* const in : std::initializer_list<const Known*>{&fresh, &known})
            if (const auto entry = in->find(sum); entry != in->end() && equal(entry->second)) {
                found = entry->second;
                break;
            }
        if (!found) {
            found = std::make_shared<const Words>(packed.begin(), packed.end());
            used += weigh(found);
        }
        fresh.insert_or_assign(sum, found);
        piece.clear();
        return found;
    }
    void restore(const Frame& frame) {
        shown.clear();
        for (const bool screen : {false, true})
            for (const auto& each : screen ? frame.screen : frame.shapes)
                unpack(*each, [&](const DebugRecord& record, unsigned channel) {
                    shown.streams[screen ? DebugDraw::SCREEN : DebugDraw::FRAME].items.push_back({record, 0, channel});
                });
        for (const auto& each : frame.labels)
            shown.streams[each.screen ? DebugDraw::SCREEN : DebugDraw::FRAME].labels.push_back({each.label, 0, each.channel});
    }
    // A bar for the time with a mark for each note, and below it the values with their graphs.
    void panel(DebugDraw& draws, glm::vec2 picture) const {
        constexpr float size = 9, line = 16, edge = 10, names = 24 * size;
        const auto& frame = past[at()];
        std::vector<std::size_t> rows;
        for (std::size_t i = 0; i < titles.size(); ++i)
            if (std::ranges::any_of(past, [&](const Frame& f) { return i < f.values.size() && !std::isnan(f.values[i]); }))
                rows.push_back(i);
        const auto high = line * float(2 + rows.size() + frame.notes.size()) + 2 * edge;
        const glm::vec2 low(edge, picture.y - high - edge), end(picture.x - edge, picture.y - edge);
        draws.screenBox(low, end, {.color = {.04f, .05f, .06f, 1}, .width = 0, .fill = .82f});
        const auto left = low.x + edge, right = end.x - edge;
        const auto start = left + names; // Under each other: the bar and all graphs.
        const auto place = [&](std::size_t index) { return start + (right - start) * float(index) / float(past.size() - 1); };
        char text[96];
        std::snprintf(text, sizeof(text), "%.2f s ago   frame %zu of %zu", past.back().seconds - frame.seconds, at() + 1, past.size());
        std::string title = text;
        if (const auto older = frame.seconds - past[drawn(at())].from; older > 0)
            std::snprintf(text, sizeof(text), "   shapes from %.2f s before", older), title += text;
        draws.screenText({left, low.y + edge}, title, {.color = {.95f, .8f, .3f, 1}}, size);
        auto y = low.y + edge + line;
        draws.screenLine({start, y + 5}, {right, y + 5}, {.color = {.5f, .53f, .58f, 1}, .width = 2});
        for (std::size_t i = 0; i < past.size(); ++i)
            if (!past[i].notes.empty())
                draws.screenLine({place(i), y}, {place(i), y + 10}, {.color = {.45f, .75f, 1, 1}, .width = 2});
        draws.screenLine({place(at()), y - 2}, {place(at()), y + 12}, {.color = {.95f, .8f, .3f, 1}, .width = 4});
        for (const auto& note : frame.notes)
            draws.screenText({left, y += line}, note, {.color = {.45f, .75f, 1, 1}}, size);
        for (const auto i : rows) {
            y += line;
            const bool there = i < frame.values.size() && !std::isnan(frame.values[i]);
            std::snprintf(text, sizeof(text), there ? "%-14.14s %.4g" : "%-14.14s none", titles[i].c_str(), there ? double(frame.values[i]) : 0.);
            draws.screenText({left, y}, text, {}, size);
            graph(draws, i, start, right, y);
        }
    }
    void graph(DebugDraw& draws, std::size_t value, float from, float to, float y) const {
        float low = INFINITY, high = -INFINITY;
        for (const auto& frame : past)
            if (value < frame.values.size() && !std::isnan(frame.values[value]))
                low = std::min(low, frame.values[value]), high = std::max(high, frame.values[value]);
        if (!(to > from) || !std::isfinite(low) || !std::isfinite(high))
            return;
        // No more points than pixels in steps of two.
        const auto step = std::max<std::size_t>(1, std::size_t(float(past.size()) / ((to - from) / 2)));
        const auto place = [&](std::size_t i) {
            const auto part = high > low ? (past[i].values[value] - low) / (high - low) : .5f;
            return glm::vec2(from + (to - from) * float(i) / float(past.size() - 1), y + 11 - 11 * part);
        };
        const auto has = [&](std::size_t i) { return value < past[i].values.size() && !std::isnan(past[i].values[value]); };
        for (std::size_t i = step; i < past.size(); i += step)
            if (has(i) && has(i - step))
                draws.screenLine(place(i - step), place(i), {.color = {.55f, .8f, .6f, 1}, .width = 1});
        const auto mark = from + (to - from) * float(at()) / float(past.size() - 1);
        draws.screenLine({mark, y}, {mark, y + 11}, {.color = {.95f, .8f, .3f, 1}, .width = 2});
    }

    std::deque<Frame> past;
    Frame next;
    std::vector<Item> piece; // The one that is being filled.
    Words packed;            // The same in fewer bytes.
    Known known;             // Those of the newest frame.
    DebugDraw shown;         // Has the groups of all frames, and the shapes of the one that is looked at.
    std::vector<std::string> titles;
    std::size_t most, room, used = 0, skipped = 0, ago = 0;
    int winding = 0, held = 0;
};

// Adds `back`, `forward` and `now`. Going back pauses the game. All of them must outlive the console.
inline void addCommands(Console& console, DebugHistory& history, TimeControl& time) {
    using Words = Console::Words;
    const auto move = [&history, &time](int way) {
        return [&history, &time, way](Words words) {
            int frames = 1;
            if (!words.empty())
                if (const auto [end, bad] = std::from_chars(words[0].data(), words[0].data() + words[0].size(), frames); bad != std::errc{} || frames < 1)
                    return "This needs a number of frames, not " + std::string(words[0]);
            time.pause();
            history.look(way * std::min(frames, 1000000));
            return history.text();
        };
    };
    console.command("back", "Shows the shapes and values of an earlier frame. back 60 goes 60 frames", move(-1));
    console.command("forward", "Shows those of a later frame. forward 60 goes 60 frames", move(1));
    console.command("now", "Ends looking back, and the game goes on", [&history, &time](Words) {
        history.now(), time.pause(false);
        return std::string("The game goes on");
    });
}
} // namespace engine::render
