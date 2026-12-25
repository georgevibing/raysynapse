#pragma once

// Shapes and words in the world for whoever makes the game: wire or solid, for one frame, for some
// seconds or until the next fixed step, in named groups that can be switched. CPU only and without a
// device. build() turns them into one list that a backend draws in one call. See docs/debug-draw.md.

#include "camera.hpp"
#include "debug.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::render {

// What happens to the part of a shape that something in the scene hides.
enum class DebugDepth : std::uint8_t {
    faded,  // It shows through, dimmed.
    tested, // It is gone.
    always  // It looks the same as in front.
};

struct DebugStyle {
    glm::vec4 color{1, .8f, .2f, 1}; // Straight alpha in display units, 0 to 1.
    float width = 2;                 // Of the lines, in pixels of the picture. 0 draws no lines.
    float fill = 0;                  // How solid the faces are, 0 to 1. 0 draws no faces.
    DebugDepth depth = DebugDepth::faded;
    float seconds = 0;    // How long it stays. 0 is one frame, or until the next fixed step.
    unsigned channel = 0; // From DebugDraw::channel(). 0 is the one that is always there.
};

// One line or one triangle, as a backend reads it. A line runs from a to b.
struct DebugRecord {
    glm::vec3 a;
    std::uint32_t color; // RGBA8, red in the low byte.
    glm::vec3 b;
    float width;
    glm::vec3 c;
    std::uint32_t flags;
    static constexpr std::uint32_t triangle = 1, depthShift = 1; // Two bits of DebugDepth.
    bool operator==(const DebugRecord&) const = default;
};
static_assert(sizeof(DebugRecord) == 48);

struct DebugLabel {
    glm::vec3 position;
    std::string text;
    float size; // Height of a capital in pixels.
    glm::vec4 color;
    DebugDepth depth;
};

// Of the last build(), and what was turned away since the last frame().
struct DebugDrawStats {
    std::uint32_t lines = 0, triangles = 0, labels = 0; // In the list.
    std::uint32_t culled = 0;                           // Outside the picture.
    std::uint32_t dropped = 0;                          // Whole shapes over a limit.
    std::uint32_t refused = 0;                          // Whole shapes with a number that cannot be drawn.
    bool operator==(const DebugDrawStats&) const = default;
};

namespace detail {
// Strokes of the letters from space to ~, drawn for this file. Two characters are one point: x from 0 to 4
// and y from 0 to 6, with a and b for the two rows below the line. A space lifts the pen.
inline constexpr std::array<std::string_view, 95> STROKES{
    "", "2021 2326", "1614 3634", "1016 3036 0242 0444", "453616050413334241301001 2620", "0046 0605 4041",
    "40051626350201102042", "2624", "36252130", "16252110", "2125 0442 0244", "0343 2125", "211a", "0343", "2021",
    "0046", "100105163645413010 0145", "052620 1030", "05163645440040", "0516364544334241301001 1333", "30360242",
    "460603334241301001", "453616050110304142331302", "064620", "13334241301001021304051636454433",
    "011030414536160504133344", "2021 2324", "211a 2324", "450341", "0242 0444", "054301", "05163645442322 2021",
    "34141232 34314145361605011030", "0004264440 0242", "00063645443303 3342413000", "4536160501103041",
    "00062644422000", "46060040 0333", "460600 0333", "45361605011030414323", "0006 4046 0343", "1030 2026 1636",
    "4641301001", "0006 460340", "060040", "0006234640", "00064046", "100105163645413010", "00063645443303",
    "100105163645413010 2240", "00063645443303 2340", "453616050413334241301001", "0646 2620", "060110304146",
    "062046", "0610233046", "0046 0640", "062346 2320", "06460040", "36161030", "0640", "16363010", "142634", "0040",
    "1625", "14344340 421201103041", "0600 0314344341301001", "4334140301103041", "4640 4334140301103041",
    "02424334140301103041", "46362520 1434", "4334140301103041 444a3b1b0a", "0600 0314344340", "2024 2526",
    "242a1b0b 2526", "0600 4402 1340", "262130", "0400 03142320 23344340", "0400 0314344340", "100103143443413010",
    "040b 0314344341301001", "444b 4334140301103041", "0400 03143443", "43341403123241301001", "26213041 1434",
    "0401103041 4440", "042044", "0410233044", "0440 0044", "0420 440b", "04440040", "36252413222130", "2620",
    "16252433222110", "03143243"};
inline constexpr std::string_view UNKNOWN_STROKE = "0006464000"; // A box, for every other character.
inline constexpr float STROKE_HEIGHT = 6, STROKE_ADVANCE = 6, STROKE_LINE = 10;

[[nodiscard]] constexpr std::string_view strokes(unsigned char c) {
    return c >= 32 && c < 127 ? STROKES[c - 32u] : UNKNOWN_STROKE;
}
// Calls line(from, to) with points in letter units around the middle of the text. Every line of it is centred.
// With `left` they run right and down from the upper left corner.
template <class F> void writeStrokes(std::string_view text, F&& line, bool left = false) {
    const auto start = [&](std::size_t from) { // Left end of the line that begins there.
        if (left)
            return 0.f;
        float letters = 0;
        for (auto i = from; i < text.size() && text[i] != '\n'; ++i)
            if ((static_cast<unsigned char>(text[i]) & 0xc0) != 0x80)
                ++letters;
        return -.5f * (letters * STROKE_ADVANCE - (STROKE_ADVANCE - 4));
    };
    const auto more = float(std::count(text.begin(), text.end(), '\n'));
    glm::vec2 pen(start(0), left ? -STROKE_HEIGHT : .5f * (more * STROKE_LINE - STROKE_HEIGHT));
    for (std::size_t letter = 0; letter < text.size(); ++letter) {
        const auto c = static_cast<unsigned char>(text[letter]);
        if (c == '\n') {
            pen = {start(letter + 1), pen.y - STROKE_LINE};
            continue;
        }
        if ((c & 0xc0) == 0x80) // The rest of a character outside ASCII, which has its one box.
            continue;
        const auto path = strokes(c);
        const auto number = [](char d) { return d >= 'a' ? float('a' - d - 1) : float(d - '0'); };
        std::optional<glm::vec2> last;
        for (std::size_t i = 0; i + 1 < path.size();) {
            if (path[i] == ' ') {
                last.reset(), ++i;
                continue;
            }
            const auto at = pen + glm::vec2(number(path[i]), number(path[i + 1]));
            if (last)
                line(*last, at);
            last = at, i += 2;
        }
        pen.x += STROKE_ADVANCE;
    }
}
} // namespace detail

// Shapes keep call order inside a group of faces and a group of lines. A shape is added whole or not
// at all. Nothing here throws for a bad number: the shape is left out and counted, because a tool that
// looks for mistakes must not stop the game that has one. One object belongs to one thread. Give each
// thread its own and add() them.
class DebugDraw {
  public:
    static constexpr std::size_t capacity = 65536, maxLabels = 1024, maxText = 256, maxChannels = 32;
    // The screen has its own room and as many texts again, so that a full world hides no panel.
    static constexpr std::size_t screenCapacity = 16384;
    static constexpr float maxCoordinate = 1e12f, maxWidth = 64;
    static constexpr unsigned SEGMENTS = 32;

    struct Channel {
        std::string name;
        bool shown = true;
    };

    // ---- Time ----
    // Once at the start of each frame, with its length. What was drawn for one frame goes.
    void frame(float seconds) {
        if (!still) {
            now += std::isfinite(seconds) && seconds > 0 ? double(seconds) : 0;
            streams[FRAME].clear();
            streams[TIMED].expire(now);
        }
        streams[SCREEN].clear();
        into = FRAME;
        turned.dropped = turned.refused = 0;
    }
    // Around each fixed step. What the last step drew goes, and what is drawn while the result lives
    // stays until the next step. So nothing blinks when a frame has no step and nothing doubles when it has two.
    class Step {
      public:
        explicit Step(DebugDraw& to) : owner(&to) {}
        Step(Step&& other) noexcept : owner(std::exchange(other.owner, nullptr)) {}
        Step& operator=(Step&&) = delete;
        ~Step() {
            if (owner)
                owner->into = FRAME;
        }

      private:
        DebugDraw* owner;
    };
    [[nodiscard]] Step step() {
        if (!still)
            streams[STEP].clear();
        into = STEP;
        return Step(*this);
    }
    // Keeps the shapes as they are and takes no new ones, to fly around them.
    void freeze(bool value) { still = value; }
    [[nodiscard]] bool frozen() const noexcept { return still; }
    // Off, every call returns at once.
    void enable(bool value) {
        on = value;
        if (!on)
            clear();
    }
    [[nodiscard]] bool enabled() const noexcept { return on; }
    void clear() {
        for (auto& stream : streams)
            stream.clear();
    }

    // ---- Groups ----
    // The number of the group with this name. It is made the first time. Past the limit it is group 0.
    unsigned channel(std::string_view name, bool shown = true) {
        for (std::size_t i = 0; i < groups.size(); ++i)
            if (groups[i].name == name)
                return unsigned(i);
        if (groups.size() >= maxChannels)
            return 0;
        groups.push_back({std::string(name), shown});
        return unsigned(groups.size() - 1);
    }
    bool show(unsigned channel, bool shown) {
        if (channel >= groups.size())
            return false;
        groups[channel].shown = shown;
        return true;
    }
    [[nodiscard]] bool shown(unsigned channel) const { return channel < groups.size() && groups[channel].shown; }
    [[nodiscard]] std::span<const Channel> channels() const noexcept { return groups; }

    // ---- Lines and marks ----
    DebugDraw& line(glm::vec3 from, glm::vec3 to, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) { pen.line(from, to); });
    }
    DebugDraw& lines(std::span<const glm::vec3> points, bool closed = false, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            for (std::size_t i = 1; i < points.size(); ++i)
                pen.line(points[i - 1], points[i]);
            if (closed && points.size() > 2)
                pen.line(points.back(), points.front());
        });
    }
    DebugDraw& arrow(glm::vec3 from, glm::vec3 to, const DebugStyle& style = {}, float head = .2f) {
        return shape(style, [&](Pen& pen) {
            const auto way = to - from;
            const auto length = glm::length(way);
            pen.line(from, to);
            if (!(length > 0) || !std::isfinite(length))
                return;
            const auto [u, v] = across(way / length);
            const auto size = (std::min)(head, length * .5f);
            const auto back = to - way / length * size;
            for (const auto side : {u, -u, v, -v})
                pen.line(to, back + side * (size * .4f));
        });
    }
    // A way through the world and where it met something: the rest of it is dim and a mark stands at the hit.
    DebugDraw& ray(glm::vec3 from, glm::vec3 way, std::optional<glm::vec3> hit = {}, glm::vec3 normal = glm::vec3(0),
                   const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            if (!hit) {
                pen.line(from, from + way);
                return;
            }
            pen.line(from, *hit);
            const auto size = (std::max)(.05f, glm::length(way) * .01f);
            for (int i = 0; i < 3; ++i) {
                glm::vec3 arm(0);
                arm[i] = size;
                pen.line(*hit - arm, *hit + arm);
            }
            if (normal != glm::vec3(0))
                pen.line(*hit, *hit + normal * (size * 5));
            pen.color.a *= .3f;
            pen.line(*hit, from + way);
        });
    }
    DebugDraw& cross(glm::vec3 center, float size = .2f, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            for (int i = 0; i < 3; ++i) {
                glm::vec3 arm(0);
                arm[i] = size * .5f;
                pen.line(center - arm, center + arm);
            }
        });
    }
    // X, Y and Z of a place in red, green and blue.
    DebugDraw& axes(const glm::mat4& world, float size = 1, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            const glm::vec3 origin(world[3]);
            const auto alpha = pen.color.a;
            const std::array colors{glm::vec4(1, .25f, .2f, alpha), glm::vec4(.35f, .9f, .25f, alpha), glm::vec4(.3f, .5f, 1, alpha)};
            for (int i = 0; i < 3; ++i) {
                pen.color = colors[std::size_t(i)];
                pen.line(origin, origin + glm::vec3(world[i]) * size);
            }
        });
    }
    // Lines on a plane, `count` cells to each side of the centre.
    DebugDraw& grid(glm::vec3 center, glm::vec3 normal = {0, 1, 0}, float cell = 1, unsigned count = 10,
                    const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            const auto length = glm::length(normal);
            if (!(length > 0) || count > 512)
                return pen.refuse();
            const auto [u, v] = across(normal / length);
            const auto half = float(count) * cell;
            for (unsigned i = 0; i <= 2 * count; ++i) {
                const auto at = (float(i) - float(count)) * cell;
                pen.line(center + u * at - v * half, center + u * at + v * half);
                pen.line(center + v * at - u * half, center + v * at + u * half);
            }
        });
    }

    // ---- Shapes, with faces where DebugStyle::fill is above zero ----
    DebugDraw& triangle(glm::vec3 a, glm::vec3 b, glm::vec3 c, const DebugStyle& style = {}) {
        const std::array points{a, b, c};
        return polygon(points, style);
    }
    // Flat, with the corners in order and no dents.
    DebugDraw& polygon(std::span<const glm::vec3> corners, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            if (corners.size() < 3)
                return pen.refuse();
            for (std::size_t i = 2; i < corners.size(); ++i)
                pen.face(corners[0], corners[i - 1], corners[i]);
            for (std::size_t i = 0; i < corners.size(); ++i)
                pen.line(corners[i], corners[(i + 1) % corners.size()]);
        });
    }
    DebugDraw& box(glm::vec3 minimum, glm::vec3 maximum, const glm::mat4& world = glm::mat4(1), const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            if (!glm::all(glm::lessThanEqual(minimum, maximum)))
                return pen.refuse();
            std::array<glm::vec3, 8> p;
            for (unsigned i = 0; i < 8; ++i)
                p[i] = glm::vec3(world * glm::vec4(i & 1 ? maximum.x : minimum.x, i & 2 ? maximum.y : minimum.y,
                                                   i & 4 ? maximum.z : minimum.z, 1));
            pen.hexahedron(p);
        });
    }
    DebugDraw& frustum(const Perspective& camera, float distance = 0, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            if (!camera.valid() || !std::isfinite(distance) || distance < 0)
                return pen.refuse();
            const auto pose = camera.view();
            const glm::vec3 right(pose[0][0], pose[1][0], pose[2][0]), up(pose[0][1], pose[1][1], pose[2][1]),
                forward(-pose[0][2], -pose[1][2], -pose[2][2]);
            const glm::vec2 extent(camera.halfExtent());
            const std::array depth{float(camera.nearClip), distance > 0 ? (std::min)(distance, float(camera.farClip)) : float(camera.farClip)};
            std::array<glm::vec3, 8> p;
            for (unsigned i = 0; i < 8; ++i) {
                const float d = depth[i >> 2], scale = camera.orthographic() ? 1 : d;
                p[i] = glm::vec3(camera.eye) + right * ((i & 1 ? 1.f : -1.f) * extent.x * scale) +
                       up * ((i & 2 ? 1.f : -1.f) * extent.y * scale) + forward * d;
            }
            pen.hexahedron(p);
        });
    }
    // Part of a circle around `normal`, from the direction `from` on, in radians.
    DebugDraw& arc(glm::vec3 center, glm::vec3 normal, glm::vec3 from, float angle, float radius, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            const auto n = unit(normal);
            const auto u = n ? unit(from - *n * glm::dot(from, *n)) : std::nullopt;
            if (!u || !(radius > 0) || !std::isfinite(angle))
                return pen.refuse();
            const auto v = glm::cross(*n, *u);
            const auto count = (std::max)(1u, unsigned(std::ceil((std::min)(std::abs(angle) / TURN, 1.f) * float(SEGMENTS))));
            glm::vec3 last = center + *u * radius;
            pen.line(center, last);
            for (unsigned i = 1; i <= count; ++i) {
                const auto t = angle * float(i) / float(count);
                const auto at = center + (*u * std::cos(t) + v * std::sin(t)) * radius;
                pen.face(center, last, at), pen.line(last, at);
                last = at;
            }
            pen.line(last, center);
        });
    }
    DebugDraw& circle(glm::vec3 center, glm::vec3 normal, float radius, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            const auto n = unit(normal);
            if (!n || !(radius > 0))
                return pen.refuse();
            const auto [u, v] = across(*n);
            for (unsigned i = 0; i < SEGMENTS; ++i) {
                const auto a = center + around(u, v, i) * radius, b = center + around(u, v, i + 1) * radius;
                pen.face(center, a, b), pen.line(a, b);
            }
        });
    }
    // A square on a plane, with the way it faces.
    DebugDraw& plane(glm::vec3 center, glm::vec3 normal, float size = 1, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            const auto n = unit(normal);
            if (!n || !(size > 0))
                return pen.refuse();
            const auto [u, v] = across(*n);
            const auto h = size * .5f;
            const std::array p{center - u * h - v * h, center + u * h - v * h, center + u * h + v * h, center - u * h + v * h};
            pen.face(p[0], p[1], p[2]), pen.face(p[0], p[2], p[3]);
            for (std::size_t i = 0; i < 4; ++i)
                pen.line(p[i], p[(i + 1) % 4]);
            pen.line(center, center + *n * h);
        });
    }
    DebugDraw& sphere(glm::vec3 center, float radius, const DebugStyle& style = {}) { return capsule(center, center, radius, style); }
    // Round at both ends, whose centres are a and b.
    DebugDraw& capsule(glm::vec3 a, glm::vec3 b, float radius, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            if (!(radius > 0) || !std::isfinite(radius))
                return pen.refuse();
            const auto way = unit(b - a);
            const auto axis = way.value_or(glm::vec3(0, 1, 0));
            const auto [u, v] = across(axis);
            pen.ring(a, u, v, radius);
            if (way)
                pen.ring(b, u, v, radius);
            for (const auto side : {u, v}) {
                for (unsigned i = 0; i < SEGMENTS; ++i) { // Up one side, over the top and down the other.
                    const auto one = around(side, axis, i), two = around(side, axis, i + 1);
                    pen.line((i < SEGMENTS / 2 ? b : a) + one * radius, (i < SEGMENTS / 2 ? b : a) + two * radius);
                }
                if (way)
                    pen.line(a + side * radius, b + side * radius), pen.line(a - side * radius, b - side * radius);
            }
            if (!pen.solid())
                return;
            constexpr unsigned ROWS = 8; // Half of them on each end.
            const auto point = [&](unsigned row, unsigned i) {
                const auto t = std::numbers::pi_v<float> * (float(row) / float(ROWS) - .5f);
                return (row * 2 >= ROWS ? b : a) + (around(u, v, i * 2) * std::cos(t) + axis * std::sin(t)) * radius;
            };
            for (unsigned row = 0; row < ROWS; ++row)
                for (unsigned i = 0; i < SEGMENTS / 2; ++i) {
                    if (row)
                        pen.face(point(row, i), point(row, i + 1), point(row + 1, i));
                    if (row + 1 < ROWS)
                        pen.face(point(row, i + 1), point(row + 1, i + 1), point(row + 1, i));
                }
            if (way)
                for (unsigned i = 0; i < SEGMENTS / 2; ++i) {
                    const auto one = around(u, v, i * 2) * radius, two = around(u, v, i * 2 + 2) * radius;
                    pen.face(a + one, a + two, b + one), pen.face(a + two, b + two, b + one);
                }
        });
    }
    // From the centre of one end to the centre of the other. With `top` it narrows or widens, and 0 is a cone.
    DebugDraw& cylinder(glm::vec3 a, glm::vec3 b, float radius, const DebugStyle& style = {}, std::optional<float> top = {}) {
        return shape(style, [&](Pen& pen) {
            const auto axis = unit(b - a);
            const float end = top.value_or(radius);
            if (!axis || !(radius >= 0) || !(end >= 0) || !(radius + end > 0) || !std::isfinite(radius + end))
                return pen.refuse();
            const auto [u, v] = across(*axis);
            for (unsigned i = 0; i < SEGMENTS; ++i) {
                const auto one = around(u, v, i), two = around(u, v, i + 1);
                if (radius > 0)
                    pen.line(a + one * radius, a + two * radius), pen.face(a, a + two * radius, a + one * radius);
                if (end > 0)
                    pen.line(b + one * end, b + two * end), pen.face(b, b + one * end, b + two * end);
                if (radius > 0)
                    pen.face(a + one * radius, a + two * radius, b + one * end);
                if (end > 0)
                    pen.face(a + two * radius, b + two * end, b + one * end);
            }
            for (const auto side : {u, -u, v, -v})
                pen.line(a + side * radius, b + side * end);
        });
    }
    DebugDraw& cone(glm::vec3 tip, glm::vec3 base, float radius, const DebugStyle& style = {}) {
        return cylinder(base, tip, radius, style, 0.f);
    }
    // Every edge and face of a mesh. An edge that two faces share is drawn once for each.
    DebugDraw& mesh(std::span<const glm::vec3> points, std::span<const std::uint32_t> indices,
                    const glm::mat4& world = glm::mat4(1), const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            if (indices.size() % 3 || std::ranges::any_of(indices, [&](auto i) { return i >= points.size(); }))
                return pen.refuse();
            for (std::size_t i = 0; i < indices.size() && !pen.full; i += 3) {
                std::array<glm::vec3, 3> p;
                for (std::size_t j = 0; j < 3; ++j)
                    p[j] = glm::vec3(world * glm::vec4(points[indices[i + j]], 1));
                pen.face(p[0], p[1], p[2]);
                for (std::size_t j = 0; j < 3; ++j)
                    pen.line(p[j], p[(j + 1) % 3]);
            }
        });
    }
    // Lines that something else collected, such as physics::World::draw(). They keep their colour and width.
    DebugDraw& add(const DebugLines& source, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            for (const auto& item : source.lines()) {
                pen.color = item.color, pen.width = item.width;
                pen.line(item.from, item.to);
            }
        });
    }
    // Words that face the camera, with their middle at the position. ASCII. Every other character is a box.
    DebugDraw& text(glm::vec3 position, std::string_view words, const DebugStyle& style = {}, float size = 12) {
        return write(position, words, style, size, false);
    }

    // ---- On the screen, in pixels from the upper left corner of the picture, for one frame ----
    // Over everything else, and also while the shapes in the world are frozen. A box covers what lies
    // below it with its fill. The corner of a text is that of its first letter.
    DebugDraw& screenLine(glm::vec2 from, glm::vec2 to, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) { pen.line({from, 0}, {to, 0}); }, true);
    }
    DebugDraw& screenBox(glm::vec2 low, glm::vec2 high, const DebugStyle& style = {}) {
        return shape(style, [&](Pen& pen) {
            const glm::vec3 a(low, 0), b(high.x, low.y, 0), c(high, 0), d(low.x, high.y, 0);
            pen.face(a, b, c), pen.face(a, c, d);
            pen.line(a, b), pen.line(b, c), pen.line(c, d), pen.line(d, a);
        }, true);
    }
    DebugDraw& screenText(glm::vec2 corner, std::string_view words, const DebugStyle& style = {}, float size = 12) {
        return write({corner, 0}, words, style, size, true);
    }

    // Everything another one holds now, such as that of a second thread, for one frame. Groups go by their name.
    DebugDraw& add(const DebugDraw& other) {
        if (!on || still || &other == this)
            return *this;
        std::array<unsigned, maxChannels> same{};
        for (std::size_t i = 0; i < other.groups.size(); ++i)
            same[i] = channel(other.groups[i].name, other.groups[i].shown);
        for (std::size_t kind = 0; kind < streams.size(); ++kind) {
            const auto& from = other.streams[kind];
            const bool screen = kind == SCREEN;
            auto& stream = streams[screen ? SCREEN : into];
            for (const auto& item : from.items) {
                if (!room(screen)) {
                    ++turned.dropped;
                    break;
                }
                stream.items.push_back({item.record, item.until, same[item.channel]});
            }
            for (const auto& item : from.labels)
                if (labelsIn(screen) < maxLabels)
                    stream.labels.push_back({item.label, item.until, same[item.channel]});
                else
                    ++turned.dropped;
        }
        return *this;
    }

    // For a part of the program with a memory of its own, such as a second WebAssembly module: what the shown
    // groups hold for the world, as plain lists. put() of another one draws them, with the group and the time of
    // its style.
    void take(std::vector<DebugRecord>& records, std::vector<DebugLabel>& labels) const {
        records.clear(), labels.clear();
        for (const auto kind : {FRAME, STEP, TIMED}) {
            for (const auto& item : streams[kind].items)
                if (shown(item.channel))
                    records.push_back(item.record);
            for (const auto& item : streams[kind].labels)
                if (shown(item.channel))
                    labels.push_back(item.label);
        }
    }
    DebugDraw& put(std::span<const DebugRecord> records, std::span<const DebugLabel> labels, const DebugStyle& style = {}) {
        if (!takes(style, false))
            return *this;
        if (!valid(style) || style.channel >= groups.size()) {
            ++turned.refused;
            return *this;
        }
        auto& stream = streams[style.seconds > 0 ? TIMED : into];
        const auto until = now + double(style.seconds);
        auto left = room(false);
        for (const auto& record : records) {
            if (!fine(record.a) || !fine(record.b) || !fine(record.c) || !(record.width >= 0 && record.width <= maxWidth) ||
                record.flags >> DebugRecord::depthShift > std::uint32_t(DebugDepth::always))
                ++turned.refused;
            else if (!left)
                ++turned.dropped;
            else
                stream.items.push_back({record, until, style.channel}), --left;
        }
        for (const auto& label : labels)
            write(label.position, label.text, {.color = label.color, .depth = label.depth, .seconds = style.seconds, .channel = style.channel}, label.size, false);
        return *this;
    }

    [[nodiscard]] std::size_t size() const noexcept {
        return streams[0].items.size() + streams[1].items.size() + streams[2].items.size() + streams[3].items.size();
    }
    [[nodiscard]] std::size_t labelCount() const noexcept {
        return streams[0].labels.size() + streams[1].labels.size() + streams[2].labels.size() + streams[3].labels.size();
    }
    [[nodiscard]] bool empty() const noexcept { return size() == 0 && labelCount() == 0; }

    // The list for one camera and a picture of `height` pixels: faces, then lines, then words. Shapes that
    // are out of sight are left out. `out` keeps its allocation. At most `capacity` records for the world
    // and `screenCapacity` for the screen.
    DebugDrawStats build(const Perspective& camera, float height, std::vector<DebugRecord>& out) const {
        out.clear();
        DebugDrawStats stats = turned;
        if (!camera.valid() || !(height > 0) || !std::isfinite(height))
            return stats;
        const Sight sight(camera);
        auto limit = capacity;
        const auto put = [&](const DebugRecord& record) {
            const bool face = record.flags & DebugRecord::triangle;
            if (!sight.sees(record.a, record.b, face ? record.c : record.a)) {
                ++stats.culled;
            } else if (out.size() >= limit) {
                ++stats.dropped;
            } else {
                out.push_back(record);
                ++(face ? stats.triangles : stats.lines);
            }
        };
        const auto shapes = [&](const Stream& stream, bool faces, auto&& place) {
            for (const auto& item : stream.items)
                if (bool(item.record.flags & DebugRecord::triangle) == faces && shown(item.channel))
                    put(place(item.record));
        };
        for (const bool faces : {true, false})
            for (const auto kind : {FRAME, STEP, TIMED})
                shapes(streams[kind], faces, [](const DebugRecord& record) { return record; });
        const auto letters = [&](const DebugLabel& label, bool left, auto&& place) {
            const auto width = (std::max)(1.5f, label.size * .14f);
            const auto unit = label.size / detail::STROKE_HEIGHT;
            ++stats.labels;
            detail::writeStrokes(label.text, [&](glm::vec2 from, glm::vec2 to) {
                put({place(from * unit), pack(label.color), place(to * unit), width, glm::vec3(0),
                     std::uint32_t(label.depth) << DebugRecord::depthShift});
            }, left);
        };
        for (const auto kind : {FRAME, STEP, TIMED})
            for (const auto& item : streams[kind].labels) {
                if (!shown(item.channel))
                    continue;
                const auto distance = sight.distance(item.label.position);
                if (!(distance > sight.nearClip && distance < sight.farClip)) {
                    ++stats.culled;
                    continue;
                }
                const auto pixel = 2 * sight.extent.y * (sight.parallel ? 1 : distance) / height;
                letters(item.label, false, [&](glm::vec2 p) { return item.label.position + (sight.right * p.x + sight.up * p.y) * pixel; });
            }
        limit = out.size() + screenCapacity;
        // The screen is a plane before the camera, far enough away for exact pixels at a large coordinate.
        const auto away = (std::min)((std::max)({2 * sight.nearClip, 1.f, glm::length(sight.eye) * .01f}), .5f * (sight.nearClip + sight.farClip));
        const auto pixel = 2 * sight.extent.y * (sight.parallel ? 1 : away) / height;
        const auto corner = sight.eye + sight.forward * away + (sight.up - sight.right * (sight.extent.x / sight.extent.y)) * (pixel * height * .5f);
        const auto onScreen = [&](glm::vec3 p) { return corner + (sight.right * p.x - sight.up * p.y) * pixel; };
        const auto over = std::uint32_t(DebugDepth::always) << DebugRecord::depthShift;
        for (const bool faces : {true, false})
            shapes(streams[SCREEN], faces, [&](DebugRecord record) {
                record.a = onScreen(record.a), record.b = onScreen(record.b), record.c = onScreen(record.c);
                record.flags = (record.flags & DebugRecord::triangle) | over;
                return record;
            });
        for (auto item : streams[SCREEN].labels) {
            item.label.depth = DebugDepth::always;
            if (shown(item.channel))
                letters(item.label, true, [&](glm::vec2 p) { return onScreen(item.label.position + glm::vec3(p.x, -p.y, 0)); });
        }
        return stats;
    }

  private:
    friend class DebugHistory; // Keeps the lists of past frames.
    static constexpr float TURN = 2 * std::numbers::pi_v<float>;
    enum Kind : std::size_t { FRAME, STEP, TIMED, SCREEN }; // The last one is in pixels.
    struct Item {
        DebugRecord record;
        double until;
        unsigned channel;
    };
    struct Written {
        DebugLabel label;
        double until;
        unsigned channel;
    };
    struct Stream {
        std::vector<Item> items;
        std::vector<Written> labels;
        void clear() { items.clear(), labels.clear(); }
        void expire(double time) {
            std::erase_if(items, [&](const Item& i) { return i.until <= time; });
            std::erase_if(labels, [&](const Written& i) { return i.until <= time; });
        }
    };
    struct Pen {
        std::vector<Item>& items;
        std::size_t room;
        double until;
        unsigned channel;
        std::uint32_t depth;
        glm::vec4 color;
        float width, fill;
        bool bad = false, full = false;

        [[nodiscard]] bool solid() const { return fill > 0; }
        void refuse() { bad = true; }
        void push(const DebugRecord& record) {
            if (!fine(record.a) || !fine(record.b) || !fine(record.c))
                bad = true;
            else if (!room)
                full = true;
            else if (!bad)
                items.push_back({record, until, channel}), --room;
        }
        void line(glm::vec3 from, glm::vec3 to) {
            if (width > 0)
                push({from, pack(color), to, width, glm::vec3(0), depth << DebugRecord::depthShift});
            else if (!fine(from) || !fine(to))
                bad = true;
        }
        void face(glm::vec3 a, glm::vec3 b, glm::vec3 c) {
            if (fill > 0)
                push({a, pack({glm::vec3(color), color.a * fill}), b, 0, c, depth << DebugRecord::depthShift | DebugRecord::triangle});
        }
        void ring(glm::vec3 center, glm::vec3 u, glm::vec3 v, float radius) {
            for (unsigned i = 0; i < SEGMENTS; ++i)
                line(center + around(u, v, i) * radius, center + around(u, v, i + 1) * radius);
        }
        // Corner bits 0, 1 and 2 pick the far side along each axis.
        void hexahedron(const std::array<glm::vec3, 8>& p) {
            constexpr std::array<std::array<std::uint8_t, 4>, 6> sides{{{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}}};
            for (const auto& s : sides)
                face(p[s[0]], p[s[1]], p[s[2]]), face(p[s[0]], p[s[2]], p[s[3]]);
            for (unsigned i = 0; i < 8; ++i)
                for (const unsigned bit : {1u, 2u, 4u})
                    if (!(i & bit))
                        line(p[i], p[i | bit]);
        }
    };
    // The room a camera sees, for leaving out what is outside.
    struct Sight {
        glm::vec3 eye, right, up, forward;
        glm::vec2 extent;
        float nearClip, farClip;
        bool parallel;
        explicit Sight(const Perspective& camera)
            : eye(camera.eye), extent(camera.halfExtent()), nearClip(float(camera.nearClip)), farClip(float(camera.farClip)),
              parallel(camera.orthographic()) {
            const auto pose = camera.view();
            right = {pose[0][0], pose[1][0], pose[2][0]}, up = {pose[0][1], pose[1][1], pose[2][1]};
            forward = {-pose[0][2], -pose[1][2], -pose[2][2]};
        }
        [[nodiscard]] float distance(glm::vec3 p) const { return glm::dot(p - eye, forward); }
        [[nodiscard]] bool sees(glm::vec3 a, glm::vec3 b, glm::vec3 c) const {
            unsigned out = ~0u; // One bit for each side that all three points are beyond.
            for (const auto p : {a, b, c}) {
                const auto to = p - eye;
                const auto z = glm::dot(to, forward), x = glm::dot(to, right), y = glm::dot(to, up);
                // A little wider than the picture, for the width of a line.
                const auto reach = extent * ((parallel ? 1 : (std::max)(z, 0.f)) * 1.05f);
                out &= unsigned(z < nearClip) | unsigned(z > farClip) << 1 | unsigned(x < -reach.x) << 2 | unsigned(x > reach.x) << 3 |
                       unsigned(y < -reach.y) << 4 | unsigned(y > reach.y) << 5;
            }
            return !out;
        }
    };

    [[nodiscard]] static bool fine(glm::vec3 p) { return glm::all(glm::lessThanEqual(glm::abs(p), glm::vec3(maxCoordinate))); }
    [[nodiscard]] static bool valid(const DebugStyle& s) {
        return glm::all(glm::greaterThanEqual(s.color, glm::vec4(0))) && glm::all(glm::lessThanEqual(s.color, glm::vec4(1))) &&
               s.width >= 0 && s.width <= maxWidth && s.fill >= 0 && s.fill <= 1 && s.seconds >= 0 && std::isfinite(s.seconds);
    }
    [[nodiscard]] static std::uint32_t pack(glm::vec4 c) {
        const auto byte = [](float v) { return std::uint32_t(v * 255.f + .5f); };
        return byte(c.r) | byte(c.g) << 8 | byte(c.b) << 16 | byte(c.a) << 24;
    }
    [[nodiscard]] static std::optional<glm::vec3> unit(glm::vec3 v) {
        const auto length = glm::length(v);
        return length > 0 && std::isfinite(length) ? std::optional(v / length) : std::nullopt;
    }
    [[nodiscard]] static std::pair<glm::vec3, glm::vec3> across(glm::vec3 axis) {
        const auto u = glm::normalize(glm::cross(axis, std::abs(axis.y) < .9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
        return {u, glm::cross(axis, u)};
    }
    [[nodiscard]] static glm::vec3 around(glm::vec3 u, glm::vec3 v, unsigned i) {
        const auto angle = TURN * float(i % SEGMENTS) / float(SEGMENTS);
        return u * std::cos(angle) + v * std::sin(angle);
    }
    // For more lines and faces.
    [[nodiscard]] std::size_t room(bool screen) const {
        const auto there = streams[SCREEN].items.size(), taken = screen ? there : size() - there, most = screen ? screenCapacity : capacity;
        return most - (std::min)(most, taken);
    }
    [[nodiscard]] std::size_t labelsIn(bool screen) const {
        const auto there = streams[SCREEN].labels.size();
        return screen ? there : labelCount() - there;
    }
    [[nodiscard]] bool takes(const DebugStyle& style, bool screen) const {
        return on && (!still || screen) && (style.channel >= groups.size() || shown(style.channel));
    }

    DebugDraw& write(glm::vec3 position, std::string_view words, const DebugStyle& style, float size, bool screen) {
        if (!takes(style, screen))
            return *this;
        if (!fine(position) || !(size >= 4 && size <= 256) || !valid(style) || style.channel >= groups.size()) {
            ++turned.refused;
            return *this;
        }
        auto& stream = streams[screen ? SCREEN : style.seconds > 0 ? TIMED : into];
        if (labelsIn(screen) >= maxLabels) {
            ++turned.dropped;
            return *this;
        }
        stream.labels.push_back({{position, std::string(words.substr(0, maxText)), size, style.color, style.depth},
                                 now + double(style.seconds), style.channel});
        return *this;
    }
    template <class F> DebugDraw& shape(const DebugStyle& style, F&& draw, bool screen = false) {
        if (!takes(style, screen))
            return *this;
        if (!valid(style) || style.channel >= groups.size()) {
            ++turned.refused;
            return *this;
        }
        auto& items = streams[screen ? SCREEN : style.seconds > 0 ? TIMED : into].items;
        const auto before = items.size();
        Pen pen{items, room(screen), now + double(style.seconds), style.channel,
                std::uint32_t(style.depth), style.color, style.width, style.fill};
        draw(pen);
        if (pen.bad || pen.full) {
            items.erase(items.begin() + std::ptrdiff_t(before), items.end());
            ++(pen.bad ? turned.refused : turned.dropped);
        }
        return *this;
    }

    std::array<Stream, 4> streams;
    std::vector<Channel> groups{{"other", true}};
    DebugDrawStats turned;
    double now = 0;
    Kind into = FRAME;
    bool on = true, still = false;
};
} // namespace engine::render
