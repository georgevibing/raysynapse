#pragma once
#include "frame.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace raysynapse::render::lights {
// Light layers: a light reaches a draw when Light::layers and DrawStyle::layers share a bit. There are
// 16. A light may name bits above them only all at once, so that ~2u means every layer but the second.
constexpr uint32_t LAYERS = 0xffff, EVERY_LAYER = ~0u;
inline void checkLayers(uint32_t layers) {
    if (const auto above = layers & ~LAYERS; above != 0 && above != ~LAYERS)
        throw std::invalid_argument("Light layers are the lowest 16 bits");
}

// A Light uses the same world-space metres and origin as the view. Linear RGB on-axis candela.
// radius limits near-source irradiance. A zero range means no distance cut.
// outer == 0 selects a point. Spot half-angles are radians from the emission axis.
// bakedLamp is the BakedLight::lamps channel, 0 to 3, that holds this light's shadows on a
// pipeline with Quality::bakedLight, or -1 for none.
struct Light {
    glm::vec3 position{};
    float range{};
    glm::vec3 intensity{};
    float radius = .01f;
    glm::vec3 direction{0, 0, -1};
    float outer{}, inner{};
    int bakedLamp = -1;
    // The draws this light reaches: those whose DrawStyle::layers share a bit with it. Zero reaches none.
    // Fog, live smoke and baked light belong to the first layer.
    uint32_t layers = EVERY_LAYER;
    bool operator==(const Light&) const = default;
};

enum class Method { exhaustive, tiled, clustered };
constexpr uint32_t MAX_LIGHTS = 4096, MAX_BYTES = 4 * 1024 * 1024;
struct Options {
    Method method = Method::clustered;
    uint32_t tileSize = 32, maxPerTile = MAX_LIGHTS;
    // Use the reconstructed eye ray and squared chord for broad spots too.
    bool reconstructSpots = false;
    bool spotBounds = false; // Ignore only tiles outside the finite cone.
    bool farBounds = false;  // Append a second XY grid past a shared depth.
    bool operator==(const Options&) const = default;
};
struct Stats {
    // references and maxOverlap count conservative XY assignments before depth filtering.
    uint32_t lights{}, tiles{}, overflow{}, maxOverlap{}, references{}, bytes = 16;
    bool gridFallback{};
};

namespace detail {
constexpr uint32_t HEADER = 8, LIGHT = 16, SLICES = 256, MAX_DIMENSION = 16384;

// Three mantissa bits plus the exponent give eight bins per octave. Identical
// integer addressing on CPU, WGSL and DXIL. End bins extend to zero/infinity.
inline uint32_t slice(float depth) {
    constexpr uint32_t first = (127 - 10) * 8;
    const auto index = std::bit_cast<uint32_t>(std::max(0.f, depth)) >> 20;
    return std::clamp(index, first, first + SLICES - 1) - first;
}

inline void validate(const Light& light) {
    if (!std::isfinite(glm::dot(light.position, light.position)) ||
        !glm::all(glm::greaterThanEqual(light.intensity, glm::vec3(0))) ||
        !glm::all(glm::lessThanEqual(light.intensity, glm::vec3(1.e12f))) ||
        !(light.range >= 0 && light.range <= 1.e15f && (light.range == 0 || light.range >= 1.e-4f)) ||
        !(light.radius >= 1.e-4f && light.radius <= 1.e15f) ||
        !std::isfinite(glm::dot(light.direction, light.direction)))
        throw std::invalid_argument("Invalid light, radius, range or intensity");
    if (light.bakedLamp < -1 || light.bakedLamp > 3)
        throw std::invalid_argument("Light::bakedLamp must be a channel from 0 to 3, or -1 for none");
    checkLayers(light.layers);
    if (light.inner == 0 && light.outer == 0)
        return;
    if (!(glm::dot(light.direction, light.direction) > 1.e-12f && light.inner >= 0 &&
          light.inner < light.outer && light.outer <= std::numbers::pi_v<float> / 2 &&
          std::cos(light.inner) > std::cos(light.outer)))
        throw std::invalid_argument("Invalid spotlight axis or unresolved cone angle");
}

inline void pack(uint32_t* dest, const Light& l, bool reconstruct = false) {
    const auto range2 = l.range * l.range;
    const auto spot = l.outer > 0;
    const auto cosOuter = spot ? std::cos(l.outer) : -1.f;
    const auto scale = spot ? 1.f / (std::cos(l.inner) - cosOuter) : 0.f;
    const auto axis = spot ? glm::normalize(l.direction) : glm::vec3(0);
    // In a narrow cone, subtracting two float cosines near one can
    // erase the entire falloff. Encode the squared chord in spare words.
    // Keep the original cosine fields for the other spots and older readers.
    float limit = 0, inverse = 0;
    if (spot && (reconstruct || l.outer <= .125f)) {
        const auto chord2 = [](double angle) {
            const double half = 2 * std::sin(.5 * angle);
            return half * half;
        };
        const double edge = chord2(l.outer);
        limit = float(edge);
        inverse = float(1 / (edge - chord2(l.inner)));
    }
    const std::array<glm::vec4, 4> light{glm::vec4(l.position, range2),
                                         glm::vec4(l.intensity, l.radius * l.radius),
                                         glm::vec4(axis, cosOuter), glm::vec4(scale, limit, inverse, 0)};
    const auto words = std::bit_cast<std::array<uint32_t, LIGHT>>(light);
    std::copy(words.begin(), words.end(), dest);
    // The upper 16 bits hold the inverted layer mask, so the default (all layers) is stored as zero.
    dest[LIGHT - 1] = uint32_t(l.bakedLamp + 1) | (~l.layers & LAYERS) << 16;
}

struct Span {
    uint32_t begin, end;
};

// A spot occupies a spherical sector about the light apex. Its furthest
// offset along a plane normal is either the radius in that direction or
// a point on the sloping cone boundary. Keep the apex as a third case.
// Widen angular support to cover the packed float axis, normalization,
// angle encoding and both shader ramps. Keep the range and raster guards.
struct Sector {
    glm::dvec3 axis{};
    double cosine = -1, sine = 0;
    explicit Sector(const Light& light, bool enabled) {
        if (enabled && light.outer > 0) {
            axis = glm::normalize(glm::dvec3(light.direction));
            cosine = std::cos(double(light.outer)) - 128 * std::numeric_limits<float>::epsilon();
            sine = std::sqrt(1 - cosine * cosine);
        }
    }
    double support(double along, double norm, double floor = 0) const {
        if (along >= cosine * norm)
            return norm;
        const double across = std::sqrt(std::max(0., norm * norm - along * along));
        const double limit = cosine * along + sine * across;
        return limit >= 0 ? limit : floor * limit;
    }
};

// For edge e, clip.x - e * clip.w is linear in world space. A sphere's
// support on this plane is its radius times the length of the spatial row.
// Test homogeneous half-spaces directly, even when the eye is inside the
// sphere. Positive-w fragments imply monotone left and right exclusions.
struct Axis {
    struct Plane {
        double slope, norm;
    };
    Plane* planes;
    uint32_t count;
    double pixel;
    Axis(glm::dvec3 row, glm::dvec3 w, unsigned size, unsigned tile, Plane* storage)
        : planes(storage), count((size + tile - 1) / tile), pixel(2. / size) {
        for (uint32_t i = 0; i <= count; ++i) {
            const double slope = std::min(size, i * tile) * pixel - 1;
            planes[i] = {slope, glm::length(row - slope * w)};
        }
    }

    Span span(double center, double depth, double radius, double extent, double error, const Sector& shape,
              double projected, double axialDepth, double floor) const {
        // Include raster sample/interpolation near the tile boundary and
        // roundoff from projection and camera-relative position arithmetic.
        const auto guard = error + pixel * (std::abs(depth) + extent);
        auto boundary = [&](bool right) {
            uint32_t lo = 0, hi = count;
            while (lo < hi) {
                const auto mid = (lo + hi) / 2;
                const Plane& p = planes[mid + unsigned(right)];
                const double axis = projected - p.slope * axialDepth;
                const double limit = shape.support(right ? -axis : axis, p.norm, floor) * radius + guard;
                if (center - p.slope * depth > (right ? limit : -limit))
                    lo = mid + 1;
                else
                    hi = mid;
            }
            return lo;
        };
        return {boundary(true), boundary(false)};
    }
};

// Encode an interval by toggling its bit on entering and leaving it. A
// prefix XOR reconstructs all 32 lights in a word in parallel. Intersect
// the two axis masks to fill rectangles without scanning one per light.
inline void toggle(uint32_t* axis, Span interval, uint32_t bit) {
    axis[interval.begin] ^= bit;
    axis[interval.end] ^= bit;
}

// The header packs the first active word, exclusive upper bound and
// population in 8, 8 and 16 bits respectively. Source IDs remain ordered.
inline void append(uint32_t* bucket, uint32_t word, uint32_t bits) {
    if (!bits)
        return;
    const auto header = *bucket;
    const auto first = header ? header & 255 : word;
    const auto count = (header >> 16) + std::popcount(bits);
    *bucket = (count << 16) | ((word + 1) << 8) | first;
    bucket[1 + word] = bits;
}

struct Scratch {
    std::vector<Axis::Plane> planes;
    std::vector<uint32_t> edges;
};

// Perspective clip W is already axial distance. In a parallel projection
// W is one everywhere and the Z row is forward / (far - near). Translate
// the normalized axis to the eye plane, as in the photometric shader.
inline glm::dvec4 depthPlane(const FrameView& view) {
    const auto rows = glm::transpose(glm::dmat4(view.viewProjection));
    if (rows[3] != glm::dvec4(0, 0, 0, 1))
        return rows[3];
    const auto axis = glm::dvec3(rows[2]);
    const auto length = glm::length(axis);
    const auto eye = glm::dvec3(view.eyeTime);
    if (!(length > 0) || !std::isfinite(glm::dot(eye, eye)))
        throw std::invalid_argument("Invalid orthographic light depth axis or eye");
    const auto forward = axis / length;
    return {forward, -glm::dot(forward, eye)};
}

inline void assign(const FrameView& view, std::span<const Light> lights, uint32_t tile, uint32_t* grid,
                   uint32_t stride, uint32_t slices, Scratch& scratch, bool spotBounds,
                   const glm::dvec4& depthPlane, double split = 0) {
    const glm::dmat4 rows = glm::transpose(glm::dmat4(view.viewProjection));
    const auto x = rows[0], y = -rows[1], w = rows[3];
    const Axis horizontal(x, w, uint32_t(view.screen.x), tile, scratch.planes.data());
    const Axis vertical(y, w, uint32_t(view.screen.y), tile, scratch.planes.data() + horizontal.count + 1);
    const auto depthAxis = glm::dvec3(depthPlane);
    const double depthNorm = glm::length(depthAxis);
    const bool parallel = w != depthPlane;
    const auto scale = glm::max(glm::abs(x), glm::abs(y)) + glm::abs(w);
    // Include cancellation in (point - eye) even when the two dot products
    // are near zero and an off-axis eye is far from the world origin.
    const auto depthScale = parallel ? glm::dvec4(1, 1, 1, glm::length(glm::dvec3(view.eyeTime)) * 2) : scale;
    auto* depthMasks = grid + horizontal.count * vertical.count * stride;
    auto* xEdges = scratch.edges.data();
    auto* yEdges = xEdges + horizontal.count + 1;
    auto* zEdges = yEdges + vertical.count + 1;
    for (uint32_t word = 0; word + 1 < stride; ++word) {
        std::ranges::fill(scratch.edges, 0u);
        const auto end = std::min(uint32_t(lights.size()), (word + 1) * 32);
        for (uint32_t i = word * 32; i < end; ++i) {
            const auto& light = lights[i];
            Span u{0, horizontal.count}, v{0, vertical.count}, z{0, slices};
            if (light.range > 0) {
                const glm::dvec4 p(light.position, 1.);
                const double radius = light.range;
                const double depth = glm::dot(depthPlane, p);
                const double extent = depthNorm * radius;
                const auto magnitudes = glm::abs(p) + glm::dvec4(radius, radius, radius, 0.);
                const auto error = 32 * std::numeric_limits<float>::epsilon() * glm::dot(scale, magnitudes);
                const auto depthError = parallel ? 32 * std::numeric_limits<float>::epsilon() *
                                                       glm::dot(depthScale, magnitudes)
                                                 : error;
                const Sector shape(light, spotBounds);
                const auto axialDepth = glm::dot(depthAxis, shape.axis);
                const auto hi = depth + radius * shape.support(axialDepth, depthNorm) + depthError;
                if (hi < split || hi <= 0)
                    continue;
                // Beyond split every receiver lies at least this fraction of
                // the radius from the apex. Negative support shrinks to that
                // inner radius. No division by the projected depth of the tip.
                const auto floor = split > 0 && extent > 0
                                       ? std::clamp((split - depth - depthError) / extent, 0., 1.)
                                       : 0.;
                // Screen edges always use homogeneous W, including W=1.
                const double clipW = parallel ? 1. : depth;
                const double wExtent = parallel ? 0. : extent;
                const double wSlope = parallel ? 0. : axialDepth;
                u = horizontal.span(glm::dot(x, p), clipW, radius, wExtent, error, shape,
                                    glm::dot(glm::dvec3(x), shape.axis), wSlope, floor);
                v = vertical.span(glm::dot(y, p), clipW, radius, wExtent, error, shape,
                                  glm::dot(glm::dvec3(y), shape.axis), wSlope, floor);
                if (u.begin >= u.end || v.begin >= v.end)
                    continue;
                if (slices) {
                    const auto lo = depth - radius * shape.support(-axialDepth, depthNorm) - depthError;
                    z = {slice(float(lo)), 1 + slice(float(hi))};
                }
            }
            const auto bit = 1u << (i % 32);
            toggle(xEdges, u, bit);
            toggle(yEdges, v, bit);
            if (slices)
                toggle(zEdges, z, bit);
        }
        uint32_t mask = 0;
        for (uint32_t k = 0; k < slices; ++k) {
            mask ^= zEdges[k];
            append(depthMasks + k * stride, word, mask);
        }
        for (uint32_t k = 1; k < horizontal.count; ++k)
            xEdges[k] ^= xEdges[k - 1];
        mask = 0;
        for (uint32_t j = 0; j < vertical.count; ++j) {
            mask ^= yEdges[j];
            if (!mask)
                continue;
            auto* row = grid + j * horizontal.count * stride;
            for (uint32_t k = 0; k < horizontal.count; ++k)
                append(row + k * stride, word, mask & xEdges[k]);
        }
    }
}
} // namespace detail

inline void validate(std::span<const Light> lights, Options options = {}) {
    const auto method = options.method;
    const auto tile = options.tileSize;
    if (lights.size() > MAX_LIGHTS)
        throw std::invalid_argument("The light set has " + std::to_string(lights.size()) + " lights. The limit is " +
                                    std::to_string(MAX_LIGHTS));
    if (method != Method::exhaustive && method != Method::tiled && method != Method::clustered)
        throw std::invalid_argument("lights::Options::method is not a known method");
    if (!std::has_single_bit(tile) || tile < 16 || tile > 256)
        throw std::invalid_argument("lights::Options::tileSize must be a power of two from 16 to 256, not " +
                                    std::to_string(tile));
    if (!options.maxPerTile || options.maxPerTile > MAX_LIGHTS)
        throw std::invalid_argument("lights::Options::maxPerTile must be from 1 to " + std::to_string(MAX_LIGHTS) +
                                    ", not " + std::to_string(options.maxPerTile));
    for (const auto& light : lights)
        detail::validate(light);
}

// Upload words() into a read-only StructuredBuffer<uint> for this view.
// Bitwise intersection of screen and depth masks also covers transparency.
// Rebuild on every camera, jitter, viewport or light change. No borrowed data.
class Set {
    std::vector<uint32_t> packed = std::vector<uint32_t>(4);
    Stats info{};
    detail::Scratch scratch;

  public:
    [[nodiscard]] std::span<const uint32_t> words() const { return packed; }
    [[nodiscard]] const Stats& stats() const { return info; }

    void build(const FrameView& view, std::span<const Light> lights, Options options = {}) {
        using namespace detail;
        const auto method = options.method;
        const auto tile = options.tileSize;
        lights::validate(lights, options);
        if (lights.empty()) {
            packed.assign(4, 0);
            info = {};
            return;
        }
        auto dimension = [](float size) {
            if (!(size >= 1 && size <= MAX_DIMENSION && std::floor(size) == size))
                throw std::invalid_argument("Invalid light viewport");
            return uint32_t(size);
        };
        const uint32_t width = dimension(view.screen.x), height = dimension(view.screen.y);
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                if (!std::isfinite(view.viewProjection[c][r]))
                    throw std::invalid_argument("Non-finite light projection");
        const auto count = uint32_t(lights.size());
        const auto nx = (width + tile - 1) / tile, ny = (height + tile - 1) / tile;
        const auto base = HEADER + count * LIGHT;
        const auto stride = 1 + (count + 31) / 32;
        const auto slices = method == Method::clustered ? SLICES : 0;
        const auto size = base + (nx * ny + slices) * stride;
        const bool fallback = method != Method::exhaustive && size > MAX_BYTES / 4;
        const bool useGrid = method != Method::exhaustive && !fallback;
        if (useGrid) {
            scratch.planes.resize(nx + ny + 2);
            scratch.edges.resize(nx + ny + slices + 3);
        }
        const auto axis = depthPlane(view);
        float split = 0;
        const auto extra = nx * ny * stride;
        if (useGrid && options.spotBounds && options.farBounds && size + extra <= MAX_BYTES / 4) {
            const auto norm = glm::length(glm::dvec3(axis));
            for (const auto& light : lights) {
                if (light.outer <= 0 || !light.range)
                    continue;
                const auto depth = glm::dot(axis, glm::dvec4(light.position, 1));
                const auto extent = light.range * norm;
                if (std::abs(depth) < extent * .25 && extent < std::numeric_limits<float>::max())
                    split = std::max(split, float(.25 * extent));
            }
        }
        packed.assign(useGrid ? size + (split > 0 ? extra : 0) : base, 0);
        info = {.lights = count, .bytes = uint32_t(packed.size() * 4), .gridFallback = fallback};
        packed[0] = count;
        for (uint32_t i = 0; i < count; ++i)
            pack(packed.data() + HEADER + i * LIGHT, lights[i], options.reconstructSpots);
        if (!useGrid)
            return;

        info.tiles = nx * ny;
        packed[1] = stride;
        packed[2] = nx;
        packed[3] = ny;
        packed[4] = std::countr_zero(tile);
        packed[5] = slices ? base + info.tiles * stride : 0;
        packed[6] = base;
        auto* grid = packed.data() + base;
        assign(view, lights, tile, grid, stride, slices, scratch, options.spotBounds, axis);
        if (split > 0) {
            packed[7] = std::bit_cast<uint32_t>(split);
            assign(view, lights, tile, packed.data() + size, stride, 0, scratch, true, axis, split);
        }
        for (uint32_t i = 0; i < info.tiles; ++i) {
            auto& header = grid[i * stride];
            const uint32_t overlap = header >> 16;
            info.references += overlap;
            info.maxOverlap = std::max(info.maxOverlap, overlap);
            if (overlap > options.maxPerTile) {
                ++info.overflow;
                header = UINT32_MAX;
            }
        }
    }
};

namespace detail {
// Whether some receivers of a view cannot take their lights from the tile and depth slice they are in:
// the list has no tiles, a tile holds too many lights or there is a second grid for far receivers.
inline bool general(const Set& lights) {
    const auto words = lights.words();
    return words[0] != 0 && (words[1] == 0 || words[7] != 0 || lights.stats().overflow != 0);
}
} // namespace detail
} // namespace raysynapse::render::lights
