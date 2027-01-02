#pragma once

#include <glm/vec3.hpp>
#include <cmath>
#include <compare>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace raysynapse::world {
struct Cell {
    std::int64_t x{}, y{}, z{};
    auto operator<=>(const Cell&) const = default;
};
struct Position {
    Cell cell{};
    glm::dvec3 local{};
    bool operator==(const Position&) const = default;
};

// Axis-aligned, half-open cells in the host's world units. Move an existing Position
// with translate(). Converting it to one absolute double first can discard its offset.
class Grid {
    double width;
    bool binary;

    static std::int64_t checkedAdd(std::int64_t cell, std::int64_t shift) {
        using Limits = std::numeric_limits<std::int64_t>;
        if ((shift > 0 && cell > Limits::max() - shift) || (shift < 0 && cell < Limits::min() - shift))
            throw std::overflow_error("World cell overflow");
        return cell + shift;
    }

    void advance(std::int64_t& cell, double& local, double step) const {
        if (!std::isfinite(step))
            throw std::invalid_argument("Non-finite world offset");
        std::int64_t shift = 0;
        // Reduce the step separately. A very large exact translation must preserve
        // small detail in the existing local coordinate.
        if (std::abs(step) >= width) {
            double whole;
            if (binary) {
                whole = std::trunc(step / width);
                if (whole < -0x1p63 || whole >= 0x1p63)
                    throw std::overflow_error("World displacement exceeds 64-bit cells");
                step -= whole * width;
            } else {
                // Leave guard bits for the division, even at a rounded boundary.
                const double remainder = std::fmod(step, width);
                whole = std::round((step - remainder) / width);
                if (std::abs(whole) >= 0x1p50)
                    throw std::overflow_error("Split long moves into smaller world displacements");
                step = remainder;
            }
            shift = static_cast<std::int64_t>(whole);
        }
        local += step;
        if (local < 0) {
            shift = checkedAdd(shift, -1);
            local += width;
            // A small negative step can round back up to exactly width.
            if (local == width)
                local = std::nextafter(width, 0.);
        } else if (local >= width) {
            shift = checkedAdd(shift, 1);
            local -= width;
        }
        cell = checkedAdd(cell, shift);
    }

    [[nodiscard]] double separation(std::int64_t a, double p, std::int64_t b, double q) const {
        if (a == b)
            return p - q;
        // Difference before conversion, including neighbours beyond 2^53.
        // Unsigned subtraction also covers INT64_MAX to INT64_MIN.
        const bool positive = a > b;
        const auto cells =
            positive ? std::uint64_t(a) - std::uint64_t(b) : std::uint64_t(b) - std::uint64_t(a);
        if (cells == 1)
            return positive ? (width - q) + p : -((width - p) + q);
        const double metres = static_cast<double>(cells) * width;
        return (positive ? metres : -metres) + (p - q);
    }

  public:
    explicit Grid(double cellSize = 64.) : width(cellSize) {
        // Keep even the largest possible cell separation representable in binary32.
        if (!(width >= std::numeric_limits<float>::min() &&
              width <= std::numeric_limits<float>::max() * 0x1p-65))
            throw std::invalid_argument("Invalid world cell size");
        int exponent;
        binary = std::frexp(width, &exponent) == .5;
    }
    [[nodiscard]] double cellSize() const { return width; }
    [[nodiscard]] bool valid(const Position& position) const {
        const auto& p = position.local;
        return p.x >= 0 && p.x < width && p.y >= 0 && p.y < width && p.z >= 0 && p.z < width;
    }
    [[nodiscard]] Position translate(Position point, glm::dvec3 step) const {
        if (!valid(point))
            throw std::invalid_argument("Unnormalized world position");
        advance(point.cell.x, point.local.x, step.x);
        advance(point.cell.y, point.local.y, step.y);
        advance(point.cell.z, point.local.z, step.z);
        return point;
    }
    [[nodiscard]] Position normalize(Position point) const {
        return translate({point.cell, {}}, point.local);
    }
    [[nodiscard]] Position split(glm::dvec3 absolute) const { return translate({}, absolute); }
    [[nodiscard]] glm::dvec3 delta(const Position& point, const Position& origin) const {
        if (!valid(point) || !valid(origin))
            throw std::invalid_argument("Unnormalized world position");
        return {separation(point.cell.x, point.local.x, origin.cell.x, origin.local.x),
                separation(point.cell.y, point.local.y, origin.cell.y, origin.local.y),
                separation(point.cell.z, point.local.z, origin.cell.z, origin.local.z)};
    }
    [[nodiscard]] glm::vec3 relative(const Position& point, const Position& origin) const {
        return glm::vec3(delta(point, origin));
    }
};

// Split view uniforms for a bounded, georeferenced asset. The site origin is
// fixed for the lifetime of those buffers. The projection origin follows the
// eye. Local procedural coordinates and resident pages survive a rebase.
class LocalFrame {
    Grid coordinates;
    Position site, camera, reference;

  public:
    explicit LocalFrame(Grid grid = Grid{}, Cell anchor = {})
        : coordinates(grid), site{anchor, {}}, camera(site), reference(site) {}
    [[nodiscard]] const Grid& grid() const { return coordinates; }
    [[nodiscard]] const Position& anchor() const { return site; }
    [[nodiscard]] const Position& eye() const { return camera; }
    [[nodiscard]] const Position& origin() const { return reference; }
    [[nodiscard]] Position world(glm::dvec3 local) const { return coordinates.translate(site, local); }
    [[nodiscard]] glm::vec3 local(const Position& position) const {
        return coordinates.relative(position, site);
    }

    void recenter(Position next) {
        if (!coordinates.valid(next))
            throw std::invalid_argument("Invalid frame eye");
        // Nearest cell corner, so stepping slightly left of zero retains
        // small negative offsets instead of cancelling one whole cell.
        auto nearest = [&](std::int64_t index, double offset) {
            return index < std::numeric_limits<std::int64_t>::max() && offset >= .5 * coordinates.cellSize()
                       ? index + 1
                       : index;
        };
        reference.cell = {nearest(next.cell.x, next.local.x), nearest(next.cell.y, next.local.y),
                          nearest(next.cell.z, next.local.z)};
        camera = next;
    }
    // Raster position = ((localRoot - high()) - low()) + meshOffset.
    // Subtract before adding fine geometry. Use localRoot for stable noise.
    [[nodiscard]] glm::vec3 high() const { return local(reference); }
    [[nodiscard]] glm::vec3 low() const { return coordinates.relative(camera, reference); }
};
} // namespace raysynapse::world
