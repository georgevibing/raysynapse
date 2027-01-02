#pragma once

// Camera-aware 3D lines for inspecting a scene. CPU only and independent of a
// device. draw() turns each line into axis-aligned pixel rectangles and hands
// them to a caller-owned sink. See docs/draw-tools.md.

#include "camera.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace raysynapse::render {
struct DebugLine {
    glm::vec3 from, to;  // world space
    glm::vec4 color;     // straight alpha in display units, [0, 1]
    float width = 1;     // pixels, rounded to a whole number when drawn
};

struct DebugOptions {
    // A line that does not fit in the remaining budget is dropped whole.
    std::uint32_t maxQuads = 16384;
    // A diagonal needs one rectangle per pixel along its shorter axis. Past
    // this count it keeps its path and uses taller steps.
    std::uint32_t quadsPerLine = 1024;
};

// drawn + culled + dropped == lines.
struct DebugStats {
    std::uint32_t lines = 0, drawn = 0;
    std::uint32_t culled = 0;  // outside the clip planes or the viewport
    std::uint32_t dropped = 0; // over maxQuads
    std::uint32_t coarse = 0;  // drawn with taller steps because of quadsPerLine
    std::uint32_t quads = 0;
    bool operator==(const DebugStats&) const = default;
};

// Lines keep call order. A rejected call adds nothing. clear() keeps the
// allocation so a host can rebuild the list every frame.
class DebugLines {
  public:
    static constexpr std::size_t capacity = 65536;
    static constexpr float maxWidth = 64, maxCoordinate = 1e12f, maxViewport = 1e6f;

    DebugLines& line(glm::vec3 from, glm::vec3 to, glm::vec4 color, float width = 1) {
        push(from, to, color, width);
        return *this;
    }

    // Three lines through a point, each `size` long.
    DebugLines& cross(glm::vec3 center, float size, glm::vec4 color, float width = 1) {
        positive(size);
        return group([&] {
            for (int i = 0; i < 3; ++i) {
                glm::vec3 arm(0);
                arm[i] = size * .5f;
                push(center - arm, center + arm, color, width);
            }
        });
    }

    // Local X, Y and Z in red, green and blue. Includes the scale of `world`.
    DebugLines& axes(const glm::mat4& world, float size = 1, float width = 1) {
        positive(size);
        return group([&] {
            const glm::vec3 origin(world[3]);
            for (int i = 0; i < 3; ++i) {
                glm::vec4 color(0, 0, 0, 1);
                color[i] = 1;
                push(origin, origin + glm::vec3(world[i]) * size, color, width);
            }
        });
    }

    // The twelve edges of a local box, such as Draw::minimum and Draw::maximum.
    DebugLines& box(glm::vec3 minimum, glm::vec3 maximum, const glm::mat4& world, glm::vec4 color,
                    float width = 1) {
        if (!glm::all(glm::lessThanEqual(minimum, maximum)))
            throw std::invalid_argument("Debug box needs minimum <= maximum");
        std::array<glm::vec3, 8> p;
        for (unsigned i = 0; i < 8; ++i)
            p[i] = glm::vec3(world * glm::vec4(i & 1 ? maximum.x : minimum.x, i & 2 ? maximum.y : minimum.y,
                                               i & 4 ? maximum.z : minimum.z, 1));
        return hexahedron(p, color, width);
    }

    DebugLines& circle(glm::vec3 center, glm::vec3 normal, float radius, glm::vec4 color,
                       unsigned segments = 32, float width = 1) {
        positive(radius);
        const glm::dvec3 axis(normal);
        const auto length = glm::length(axis);
        if (!(length > 0) || !std::isfinite(length) || segments < 3 || segments > 1024)
            throw std::invalid_argument("Debug circle needs a nonzero finite normal and 3 to 1024 segments");
        const auto n = axis / length;
        const auto u = glm::normalize(
            glm::cross(n, std::abs(n.x) < .8 ? glm::dvec3(1, 0, 0) : glm::dvec3(0, 1, 0)));
        const auto v = glm::cross(n, u);
        return group([&] {
            const auto at = [&](unsigned i) {
                const auto angle = 2 * std::numbers::pi * (i % segments) / segments;
                return glm::vec3(glm::dvec3(center) +
                                 (u * std::cos(angle) + v * std::sin(angle)) * double(radius));
            };
            for (unsigned i = 0; i < segments; ++i)
                push(at(i), at(i + 1), color, width);
        });
    }

    // Three great circles.
    DebugLines& sphere(glm::vec3 center, float radius, glm::vec4 color, unsigned segments = 32,
                       float width = 1) {
        return group([&] {
            circle(center, {1, 0, 0}, radius, color, segments, width);
            circle(center, {0, 1, 0}, radius, color, segments, width);
            circle(center, {0, 0, 1}, radius, color, segments, width);
        });
    }

    // The volume seen by another camera. `distance` shortens a far plane that
    // would leave the inspecting view. Zero uses farClip.
    DebugLines& frustum(const Perspective& camera, glm::vec4 color, float distance = 0, float width = 1) {
        if (!camera.valid() || !std::isfinite(distance) || (distance != 0 && distance <= camera.nearClip))
            throw std::invalid_argument("Debug frustum needs a valid camera and a distance past its near plane");
        const auto pose = camera.view();
        const glm::dvec3 right(pose[0][0], pose[1][0], pose[2][0]), up(pose[0][1], pose[1][1], pose[2][1]),
            forward(-pose[0][2], -pose[1][2], -pose[2][2]);
        const glm::dvec2 extent(camera.halfExtent());
        const double depth[] = {camera.nearClip,
                                distance == 0 ? camera.farClip : (std::min)(distance, camera.farClip)};
        std::array<glm::vec3, 8> p;
        for (unsigned i = 0; i < 8; ++i) {
            const double d = depth[i >> 2], scale = camera.orthographic() ? 1 : d;
            p[i] = glm::vec3(glm::dvec3(camera.eye) + right * ((i & 1 ? 1 : -1) * extent.x * scale) +
                             up * ((i & 2 ? 1 : -1) * extent.y * scale) + forward * d);
        }
        return hexahedron(p, color, width);
    }

    void clear() noexcept { items.clear(); }
    [[nodiscard]] std::span<const DebugLine> lines() const noexcept { return items; }
    [[nodiscard]] std::size_t size() const noexcept { return items.size(); }
    [[nodiscard]] bool empty() const noexcept { return items.empty(); }

    // Calls sink(rect, color) with {x, y, width, height} in pixels from the top
    // left. `viewport` is where the image of `camera` sits in the same units.
    // Rectangles never leave it. Those of one line never overlap, so a
    // translucent line has even opacity. The scene does not hide lines.
    template <class Sink>
        requires std::invocable<Sink&, glm::vec4, glm::vec4>
    DebugStats draw(const Perspective& camera, glm::vec4 viewport, Sink&& sink,
                    const DebugOptions& options = {}) const {
        if (!camera.valid())
            throw std::invalid_argument("Debug lines need a valid camera");
        // Comparisons with NaN are false, so this also rejects nonfinite values.
        if (!glm::all(glm::lessThanEqual(glm::abs(viewport), glm::vec4(maxViewport))) || !(viewport.z > 0) ||
            !(viewport.w > 0))
            throw std::invalid_argument("Debug lines need a positive viewport within 1000000 pixels");
        if (!options.quadsPerLine)
            throw std::invalid_argument("Debug lines need at least one rectangle per line");
        // The same unjittered matrices as Perspective::project.
        const View view{glm::dmat4(camera.view()),
                        glm::dvec2(camera.halfExtent()),
                        glm::dvec4(viewport),
                        camera.nearClip,
                        camera.farClip,
                        camera.orthographic()};
        DebugStats stats;
        for (const auto& item : items) {
            ++stats.lines;
            emit(item, view, options, sink, stats);
        }
        return stats;
    }

  private:
    struct View {
        glm::dmat4 pose;
        glm::dvec2 extent;
        glm::dvec4 box;
        double nearClip, farClip;
        bool parallel;
    };
    std::vector<DebugLine> items;

    static void positive(float value) {
        if (!(value > 0) || !std::isfinite(value))
            throw std::invalid_argument("Debug shape needs a positive finite size");
    }

    void push(glm::vec3 from, glm::vec3 to, glm::vec4 color, float width) {
        const auto bounded = [](glm::vec3 p) {
            return glm::all(glm::lessThanEqual(glm::abs(p), glm::vec3(maxCoordinate)));
        };
        if (!bounded(from) || !bounded(to) || !glm::all(glm::greaterThanEqual(color, glm::vec4(0))) ||
            !glm::all(glm::lessThanEqual(color, glm::vec4(1))) || !(width >= 1 && width <= maxWidth))
            throw std::invalid_argument(
                "Debug lines need finite points, colours in [0, 1] and a width from 1 to 64 pixels");
        if (items.size() >= capacity)
            throw std::length_error("Debug line capacity exceeded");
        items.push_back({from, to, color, width});
    }

    template <class F> DebugLines& group(F&& add) {
        const auto before = items.size();
        try {
            add();
        } catch (...) {
            items.erase(items.begin() + static_cast<std::ptrdiff_t>(before), items.end());
            throw;
        }
        return *this;
    }

    // Corner bits 0, 1 and 2 select the far side along each axis.
    DebugLines& hexahedron(const std::array<glm::vec3, 8>& p, glm::vec4 color, float width) {
        return group([&] {
            for (unsigned i = 0; i < 8; ++i)
                for (unsigned bit : {1u, 2u, 4u})
                    if (!(i & bit))
                        push(p[i], p[i | bit], color, width);
        });
    }

    // Narrow [t0, t1] to where a + t * (b - a) lies in [lo, hi].
    static bool clip(double a, double b, double lo, double hi, double& t0, double& t1) {
        const auto d = b - a;
        if (d == 0)
            return a >= lo && a <= hi;
        auto enter = (lo - a) / d, leave = (hi - a) / d;
        if (enter > leave)
            std::swap(enter, leave);
        t0 = (std::max)(t0, enter);
        t1 = (std::min)(t1, leave);
        return t0 <= t1;
    }

    template <class Sink>
    static void emit(const DebugLine& item, const View& view, const DebugOptions& options, Sink& sink,
                     DebugStats& stats) {
        const glm::dvec3 a(view.pose * glm::dvec4(item.from, 1)), b(view.pose * glm::dvec4(item.to, 1));
        double t0 = 0, t1 = 1;
        if (!clip(-a.z, -b.z, view.nearClip, view.farClip, t0, t1)) {
            ++stats.culled;
            return;
        }
        const auto project = [&](double t) {
            const auto p = a + (b - a) * t;
            // Rounding can place a clipped point just in front of the plane.
            const auto scale = view.parallel ? 1 : (std::max)(-p.z, view.nearClip);
            return glm::dvec2(view.box.x + view.box.z * (.5 + .5 * p.x / (scale * view.extent.x)),
                              view.box.y + view.box.w * (.5 - .5 * p.y / (scale * view.extent.y)));
        };
        const auto p = project(t0), q = project(t1);
        const auto thickness = std::round(double(item.width));
        t0 = 0;
        t1 = 1;
        // Keep a margin so a thick line whose centre is just outside still shows.
        if (!clip(p.x, q.x, view.box.x - thickness, view.box.x + view.box.z + thickness, t0, t1) ||
            !clip(p.y, q.y, view.box.y - thickness, view.box.y + view.box.w + thickness, t0, t1)) {
            ++stats.culled;
            return;
        }
        auto from = p + (q - p) * t0, to = p + (q - p) * t1;
        const bool steep = std::abs(to.y - from.y) > std::abs(to.x - from.x);
        if (steep) {
            std::swap(from.x, from.y);
            std::swap(to.x, to.y);
        }
        if (from.x > to.x)
            std::swap(from, to);
        // Whole-pixel runs along the longer axis share their boundaries, so a
        // line has no gaps and covers no pixel twice.
        const auto first = std::floor(from.x);
        const auto length = (std::max)(1., std::ceil(to.x) - first);
        const auto rise = to.y - from.y;
        auto steps = std::clamp(std::ceil(std::abs(rise)), 1., length);
        const bool coarse = steps > options.quadsPerLine;
        if (coarse)
            steps = options.quadsPerLine;
        const auto count = static_cast<std::uint32_t>(steps);
        if (count > options.maxQuads - (std::min)(options.maxQuads, stats.quads)) {
            ++stats.dropped;
            return;
        }
        const auto slope = to.x > from.x ? rise / (to.x - from.x) : 0.;
        const auto before = stats.quads;
        auto start = first;
        for (std::uint32_t i = 1; i <= count; ++i) {
            const auto end = first + std::round(length * i / steps);
            const auto middle = std::clamp((start + end) * .5, from.x, to.x);
            const auto side = std::round(from.y + slope * (middle - from.x) - thickness * .5);
            glm::dvec2 low(start, side), high(end, side + thickness);
            start = end;
            if (steep) {
                std::swap(low.x, low.y);
                std::swap(high.x, high.y);
            }
            low = glm::max(low, glm::dvec2(view.box));
            high = glm::min(high, glm::dvec2(view.box) + glm::dvec2(view.box.z, view.box.w));
            if (!(high.x > low.x) || !(high.y > low.y))
                continue;
            sink(glm::vec4(glm::vec2(low), glm::vec2(high - low)), item.color);
            ++stats.quads;
        }
        if (stats.quads == before) {
            ++stats.culled;
            return;
        }
        ++stats.drawn;
        stats.coarse += coarse;
    }
};
} // namespace raysynapse::render
