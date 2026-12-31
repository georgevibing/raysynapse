#pragma once
#include "error-scale.hpp"
#include "lights.hpp"
#include "profile.hpp"
#include "visibility.hpp"
#include <array>
#include <bit>
#include <cstring>
#include <numbers>
#include <string>

namespace engine::render::shadows {
// Depth32Float array including the page filter guard. Honour the portable
// array count and leave room for the table and constant buffer ring.
constexpr uint32_t MAX_BYTES = 262144, GUARD = 4;
constexpr uint32_t capacity(uint32_t size) {
    return size == 128 ? 256 : size == 256 ? 224 : size == 512 ? 56 : size == 1024 ? 14 : 0;
}
// Camera-fitted sun cascades. Fade the shadow out over this last share of sunDistance.
// Depth tolerance of fitted cascades in their own root texels, on top of Options::bias.
constexpr uint32_t MAX_FITTED = 4;
// One full density pool. Each 512 by 512 depth layer costs one MiB.
constexpr uint32_t TILE_COUNT = 192, TILE_SIDE = 512;
constexpr uint32_t SUN_POOL_MIB = TILE_COUNT * TILE_SIDE * TILE_SIDE * 4 / (1u << 20);
constexpr float FADE = .1f, TEXEL_BIAS = .5f;
// A point is shaded by the first cascade that holds it. Past this share of the half width it
// blends with the next one. Matches pageVisibility in shadow-pages.slang.
constexpr float OWN = .85f;
// Options::sunReach takes this many maps. The last fades out past WIDE_FADE of its half width, as in the shader. Each
// follows the camera in steps of a sixteenth of its width and stays while the camera is within three quarters of a
// step. So WIDE times the reach is enough half width for the shadow to be whole out to the reach.
constexpr uint32_t WIDE_MAPS = 2;
constexpr float WIDE_FADE = .9f, WIDE = 1.25f;

// One array, one live table, a staging table per frame and one 256-byte
// draw constant per layer per frame. Excludes SDK allocator alignment.
constexpr uint64_t residentBytes(uint32_t count, uint32_t size, uint32_t inFlight = 3) {
    return uint64_t(count) * size * size * 4 + uint64_t(MAX_BYTES) * (1ull + inFlight) +
           256ull * count * inFlight;
}
static_assert(residentBytes(capacity(128), 128) < (64ull << 20) &&
              residentBytes(capacity(256), 256) < (64ull << 20) &&
              residentBytes(capacity(512), 512) < (64ull << 20) &&
              residentBytes(capacity(1024), 1024) < (64ull << 20));

struct Options {
    std::vector<uint32_t> lights;            // Indices into the current local light set.
    bool directional = false, point = false; // Existing directional and legacy point light.
    uint32_t divisions = 2, cascades = 2;
    bool cache = true, allPages = false;
    // Least receiver offset in metres. It is never less than a millionth of the camera's distance from the origin.
    float bias = .0005f;
    float pointRadius = .01f; // Legacy point emitter radius for soft shadows only.
    // Finest to coarsest. Zero inherits divisions. This leaves local
    // projections independent of the directional screen-space footprint.
    std::array<uint32_t, 5> directionalDivisions{};
    // Optional, parallel to lights. Zero inherits divisions. A local
    // override applies to the spotlight projection or all six cube faces.
    std::vector<uint32_t> localDivisions{};
    // Experimental pressure relief. Receiver bounds must enclose shading
    // positions, including any extrapolation beyond triangle edges.
    bool refineDirectional = false;
    // Sun shadows out to this view depth in metres, in `cascades` (1 to 4) maps fitted to
    // each view's frustum every frame. The shadow fades out over the last tenth. Zero keeps
    // the original cascades nested around Effects::center. See docs/sun-shadows.md.
    float sunDistance = 0;
    // Where fitted cascades split: 0 uniform, 1 logarithmic, between them a blend.
    float sunSplit = .75f;
    // Two more maps beyond the cascades, for shadows out to this many metres around the camera. The first reaches as
    // many times farther than sunDistance as the second reaches farther than the first. Each takes one more page and
    // holds only what stands still: no dynamic draw and none with State::moves. Turning the camera never draws them
    // again, moving it by an eighth of their reach does. Zero is none.
    float sunReach = 0;
    // Experimental. Move each view's fitted sun pages in groups of whole texels to reuse
    // more depths in motion. Only 512 and 1024 pages. The cascade blend moves in larger steps.
    bool groupSunTexels = false;
    // Trim contiguous runs of invisible static triangles from busy fitted pages.
    bool trimSunCasters = false;
    bool operator==(const Options&) const = default;

    // Sun shadows out to `distance` metres in `count` cascades fitted to each view, with wide maps
    // out to `reach` metres unless it is zero, and nothing else. Fitted cascades are whole pages: `divisions` applies only to local
    // lights, and directionalDivisions refines a cascade if set.
    static Options sun(uint32_t count, float distance, float reach = 0) {
        Options options;
        options.directional = true;
        options.cascades = count;
        options.sunDistance = distance;
        options.sunReach = reach;
        return options;
    }
};

// View depths in metres where fitted cascades 0..count-1 end. The first starts at
// nearClip and the last ends at distance. Blend 0 is uniform, 1 logarithmic.
inline std::array<float, MAX_FITTED> sunSplits(uint32_t count, float nearClip, float distance, float blend) {
    if (!count || count > MAX_FITTED)
        throw std::invalid_argument("shadows::Options::cascades must be 1 to 4 with sunDistance");
    if (!(distance > 0) || !std::isfinite(distance))
        throw std::invalid_argument("shadows::Options::sunDistance must be positive and finite");
    if (!(nearClip > 0) || !std::isfinite(nearClip) || !(distance > nearClip))
        throw std::invalid_argument("shadows::Options::sunDistance must exceed the camera near plane");
    if (!(blend >= 0 && blend <= 1))
        throw std::invalid_argument("shadows::Options::sunSplit must be in [0, 1]");
    std::array<float, MAX_FITTED> split{};
    for (uint32_t i = 1; i <= count; ++i) {
        const double t = double(i) / count;
        const double uniform = nearClip + (double(distance) - nearClip) * t;
        const double log = nearClip * std::pow(double(distance) / nearClip, t);
        split[i - 1] = float(blend * log + (1 - blend) * uniform);
    }
    split[count - 1] = distance;
    return split;
}

// Smallest sphere around the part of the view between two view depths. It depends only
// on the depths and the lens, so it keeps its size while the camera turns or moves.
struct Slice {
    glm::vec3 center;
    float radius;
};
inline Slice sunSlice(const Perspective& camera, float from, float to) {
    if (!(from >= 0 && to > from && std::isfinite(to)))
        throw std::invalid_argument("Invalid cascade depth range");
    const auto half = camera.halfExtent();
    const float k2 = glm::dot(half, half); // Squared corner offset per unit depth or, parallel, in metres.
    float along, radius;
    if (camera.orthographic()) {
        along = .5f * (from + to);
        radius = std::sqrt(.25f * (to - from) * (to - from) + k2);
    } else {
        // Equidistant from the near and far corner rings, or the far cap centre if that is further.
        along = std::min(to, .5f * (from + to) * (1 + k2));
        radius = std::sqrt((along - from) * (along - from) + k2 * from * from);
        radius = std::max(radius, std::sqrt((to - along) * (to - along) + k2 * to * to));
    }
    return {camera.eye + camera.forward * along, radius};
}

// A light whose spot is wider than 60 degrees, or a point light, needs a cube of six pages.
inline bool needsCube(const lights::Light& light) {
    return !light.outer || light.outer > std::numbers::pi_v<float> / 3;
}
// Every selected source needs its whole root in the pool: one page per sun cascade, two for
// the wide sun maps, six for the legacy point light, six for a cube light and one for a spot. A light that is not set
// yet counts as one page; the frame checks it again. Throws naming Quality::shadowPages.
inline uint32_t requirePages(uint32_t slots, const Options& options, std::span<const lights::Light> sources) {
    const auto pages = [&](uint32_t id) { return id < sources.size() && needsCube(sources[id]) ? 6u : 1u; };
    const bool wide = options.directional && options.sunReach > 0;
    uint32_t roots = (options.directional ? options.cascades : 0u) + (wide ? WIDE_MAPS : 0u) + (options.point ? 6u : 0u);
    for (auto id : options.lights)
        roots += pages(id);
    if (roots <= slots)
        return roots; // The message below allocates, so it is built only when it is thrown.
    std::string parts;
    const auto add = [&](const std::string& part) { parts += (parts.empty() ? "" : ", ") + part; };
    if (options.directional)
        add(std::to_string(options.cascades) + (options.cascades == 1 ? " sun cascade" : " sun cascades"));
    if (wide)
        add(std::to_string(WIDE_MAPS) + " wide sun maps");
    if (options.point)
        add("6 for the point light");
    for (auto id : options.lights)
        add(std::to_string(pages(id)) + " for light " + std::to_string(id));
    throw std::invalid_argument("Quality::shadowPages (" + std::to_string(slots) + ") is smaller than the " +
                                std::to_string(roots) + " pages shadows::Options needs: " + parts);
}

struct State {
    // All enabled draws, including off-screen casters. Padding bounds movement.
    bool visible = false, castsShadow = false;
    float padding = 0;
    bool dynamic = false;
    uint64_t revision{}; // Bump when replacing geometry, alpha texels or any map a host shader cuts with.
    // DrawStyle::firstIndex and indexCount. A caster that draws other triangles redraws its shadow.
    // Ignored with `levels`.
    uint32_t firstIndex = 0, indexCount = 0;
    // DrawStyle::moves. A dynamic draw counts as moving without it. Read by a Set that keeps still depth and
    // with Options::sunReach.
    bool moves = false;
    // DrawStyle::levels, levelShift and levelError. Each page picks its own version.
    std::span<const MeshLevel> levels{};
    uint32_t levelShift = 0;
    float levelError = 0;
    // Maps draw it with other triangles than Scene has: from clusters, or moved by a shader. Then a fitted sun map
    // takes the depth of its whole box.
    bool otherTriangles = false;
};

// Why fitted cascades are drawing instead of a resident sun grid.
enum class SunFallback { none, disabled, capacity, movingSun, warming, movingCasters, precision, unsupported, memory };

struct Stats {
    uint32_t pages{}, requests{}, hits{}, updates{}, evictions{}, invalidations{}, fallbacks{}, draws{},
        bytes{};
    bool sunCascades = false; // Fitted cascades are available to the receiver.
    bool sunTiles = false;    // The receiver reads world-fixed sun tiles in this frame.
    float sunBlend = 0;       // Tile weight while returning from the fitted cascades.
    SunFallback sunFallback = SunFallback::none;
    uint32_t skipped{}; // Casters left out of redrawn sun cascades because no reader could see their shadow.
    uint32_t kept{};    // Redrawn pages that kept the depth of what stands still. See Quality::movingShadows.
};

// Who reads the fitted sun cascades of one view. A narrower answer lets a cascade that is
// redrawn often leave out casters whose shadow nobody can see. The picture stays the same.
enum class Readers {
    anywhere, // Any point, in the view or not. Draws every caster in the cascade.
    view,     // Points the camera can see out to sunDistance, on surfaces or in the air (fog).
    surfaces, // Only the visible draws of the scene that the camera can see.
};

// What a page does with the second layer that holds the depth of what stands still.
enum class Still {
    none, // Clear, then draw `draws`. The second layer is not used.
    draw, // Clear, draw `draws`, copy the page to the second layer, then draw `movers`.
    save, // The page holds only what stands still. Copy it to the second layer, then draw `movers`.
    load, // Copy the second layer to the page, then draw `movers`.
};
struct Update {
    uint32_t slot{};
    glm::mat4 matrix{1};
    std::vector<unsigned> draws; // With Still::none and Still::draw. Clear depth to zero, even when empty.
    Still still = Still::none;   // Only a Set(true) asks for more.
    std::vector<unsigned> movers{};
    // The triangles of this page's draws, by draw ID. Only the entries of `draws` and `movers` are set.
    // Empty without State::levels or range trimming. Valid until the next build or reset.
    std::span<const Draw> ranges{};
    uint64_t key{}; // Which page of which light this is. A slot that is given to another page gets another one.
    [[nodiscard]] bool clears() const { return still == Still::none || still == Still::draw; }
    [[nodiscard]] bool saves() const { return still == Still::draw || still == Still::save; }
};

inline void validate(uint32_t slots, uint32_t size, const Options& options) {
    if (options.sunDistance != 0) {
        if (!(options.sunDistance > 0) || !std::isfinite(options.sunDistance))
            throw std::invalid_argument("shadows::Options::sunDistance must be positive and finite, or zero");
        if (!options.cascades || options.cascades > MAX_FITTED)
            throw std::invalid_argument("shadows::Options::cascades must be 1 to 4 with sunDistance");
        if (!(options.sunSplit >= 0 && options.sunSplit <= 1))
            throw std::invalid_argument("shadows::Options::sunSplit must be in [0, 1]");
        if (!options.directional)
            throw std::invalid_argument("shadows::Options::sunDistance requires shadows::Options::directional");
        if (options.refineDirectional)
            throw std::invalid_argument(
                "shadows::Options::sunDistance does not support shadows::Options::refineDirectional");
    }
    if (options.sunReach != 0) {
        if (!(options.sunReach > 0) || !std::isfinite(options.sunReach))
            throw std::invalid_argument("shadows::Options::sunReach must be positive and finite, or zero");
        if (!(options.sunDistance > 0) || !(options.sunReach > options.sunDistance))
            throw std::invalid_argument("shadows::Options::sunReach (" + std::to_string(options.sunReach) +
                                        " m) needs a shorter shadows::Options::sunDistance above zero");
    }
    if (!options.cascades || options.cascades > 5)
        throw std::invalid_argument("shadows::Options::cascades must be 1 to 5");
    auto limit = capacity(size);
    // An explicit high-density reservation. Keep ordinary page counts and defaults unchanged.
    if (size == TILE_SIDE && slots == TILE_COUNT)
        limit = slots;
    if (!slots || slots > limit || !std::has_single_bit(options.divisions) ||
        options.divisions > 8 ||
        !(options.bias >= 0 && std::isfinite(options.bias)) ||
        !(options.pointRadius >= 0 && options.pointRadius <= 1.e15f) || options.lights.size() > slots)
        throw std::invalid_argument("Invalid shadow page capacity, resolution or options");
    if (!options.localDivisions.empty() && options.localDivisions.size() != options.lights.size())
        throw std::invalid_argument("Expected one subdivision per selected local shadow source");
    const auto invalid = [](uint32_t n) { return n && (!std::has_single_bit(n) || n > 8); };
    if (std::ranges::any_of(options.directionalDivisions, invalid))
        throw std::invalid_argument("Invalid directional shadow subdivision");
    if (std::ranges::any_of(options.localDivisions, invalid))
        throw std::invalid_argument("Invalid local shadow subdivision");
    std::array<bool, lights::MAX_LIGHTS> seen{};
    for (auto index : options.lights) {
        if (index >= seen.size() || seen[index])
            throw std::invalid_argument("Duplicate or invalid shadow source");
        seen[index] = true;
    }
}

namespace detail {
// A source header holds kind, face count, guard band and centroid selection. For the sun
// words 4 to 11 hold how many maps are fitted to the view beyond the cascades, plus one, the fade start and end view depths, the bias in root
// texels and the view-depth plane. They stay zero for the nested cascades and local lights.
constexpr uint32_t HEADER = 8, SOURCE = 12, FACE = 20, SUN = lights::MAX_LIGHTS, POINT = SUN + 1;
constexpr uint32_t SPOT = 1, CUBE = 2, DIRECTIONAL = 3;
// Positions keep 24 bits, so a pixel far from the origin is no longer where its map has it, and the plane that the
// filter takes from neighbouring pixels tilts. Eight to sixteen steps of rounding cover both: 3 cm at 32 km.
constexpr float ROUNDING = 0x1p-20f;
// A fitted sun map takes only the piece of a large box in its column, while no triangle is longer than this along an
// axis of its draw, in metres. Land in pieces of this size stayed clean as far as 100 km from the origin. One quad of
// 400 km got stripes under a sun at 10 degrees and less, so a draw with a longer triangle counts with its whole box.
constexpr float LONGEST = 6250;

struct Projection {
    glm::mat4 matrix;
    float width; // Width at unit clip w.
    glm::vec3 center{}; // Of a wide sun map, in metres.
};

// What the shadow of an object depends on. Compared for every object in every frame.
struct Stamp {
    glm::mat4 world;
    float alpha, cutoff;
    uint32_t material, firstIndex, indexCount;
    int albedo;
    bool doubleSided;
    bool clear; // Glass that casts no shadow, see lobes::shadowStrength.
    uint64_t revision;
    int shader;
    // A host shader can cut coverage from anything it reads. Nothing looks at these for the stock surface.
    struct Host {
        glm::vec4 parameters, base, emissive, surface, detail;
        int normal, orm;
        bool operator==(const Host&) const = default; // Nobody has checked them, and NaN equals nothing.
    } host;
    uint32_t chosenIndex, chosenCount;
    const MeshLevel* levels;
    uint32_t levelCount, levelShift;
    float levelError;
    bool operator==(const Stamp& other) const {
        return samePlace(other) && alpha == other.alpha && cutoff == other.cutoff && material == other.material &&
               albedo == other.albedo && doubleSided == other.doubleSided && clear == other.clear && shader == other.shader &&
               (shader < 0 || host == other.host) && levels == other.levels && levelCount == other.levelCount &&
               levelShift == other.levelShift && levelError == other.levelError && sameTriangles(other);
    }
    // By their bits, two numbers at a time. The schedule has refused a transform that is not finite, and 0 beside -0 only
    // draws a page once more.
    [[nodiscard]] bool samePlace(const Stamp& other) const {
        using Bits = std::array<uint64_t, sizeof(world) / sizeof(uint64_t)>;
        const auto a = std::bit_cast<Bits>(world), b = std::bit_cast<Bits>(other.world);
        uint64_t changed = 0;
        for (size_t i = 0; i < a.size(); ++i)
            changed |= a[i] ^ b[i];
        return !changed;
    }
    [[nodiscard]] bool sameTriangles(const Stamp& other) const {
        return firstIndex == other.firstIndex && indexCount == other.indexCount && chosenIndex == other.chosenIndex &&
               chosenCount == other.chosenCount && revision == other.revision;
    }
};
struct Object {
    Stamp stamp;
    Bounds bounds;
    bool receiver, caster, dynamic, moves;
    bool shown, rests; // Visible to some camera, and neither dynamic nor marked as moving.
    float stretch; // Of its world transform. Zero without levels.
    bool other;    // A map may draw triangles that Scene does not hold.
    // Along each axis of the draw the longest side of a triangle, in its own units, so that a move changes nothing.
    // Negative until a map asks.
    glm::vec3 longest{-1};
    std::vector<Bounds> pieces{}; // World bounds of static index ranges, only with trimSunCasters.
    uint64_t detailKey{}; // Cluster mesh and allowed error of the caster in the tile cache.
};
// The simplest version whose error stays below the caster's limit in texels of this page. It depends on
// the page and the caster alone, so a page that both leave as they are never has to draw again.
inline Draw version(Draw draw, const Object& object, const ErrorScale& texels) {
    const auto& stamp = object.stamp;
    if (!stamp.levelCount) {
        if (stamp.chosenCount)
            draw.firstIndex = stamp.chosenIndex, draw.indexCount = stamp.chosenCount;
        return draw;
    }
    const auto& box = object.bounds;
    const double unit = object.stretch * texels.pixels(glm::dvec3(box.center), glm::length(glm::dvec3(box.half)));
    for (uint32_t i = 0; i < stamp.levelCount; ++i) {
        const auto& level = stamp.levels[i];
        if (level.error > 0 && !(level.error * unit <= stamp.levelError))
            break;
        draw.firstIndex = level.firstIndex + stamp.levelShift;
        draw.indexCount = level.indexCount;
    }
    return draw;
}
// Leave vertex overrides, externally supplied and deformed geometry to their original path.
// A piece always consists of complete triangles and keeps its original index order.
inline bool finite(glm::vec3 v);
inline constexpr uint32_t PIECE = 1024 * 3;
inline void partition(const Scene& scene, Draw draw, Object& object) {
    auto& pieces = object.pieces;
    const auto& stamp = object.stamp;
    if (stamp.chosenCount)
        draw.firstIndex = stamp.chosenIndex, draw.indexCount = stamp.chosenCount;
    if (!pieces.empty() || draw.indexCount <= PIECE || draw.indexCount % 3 || stamp.shader >= 0 ||
        draw.firstIndex > scene.indices.size() || draw.indexCount > scene.indices.size() - draw.firstIndex ||
        draw.indexCount > UINT32_MAX - draw.firstIndex)
        return;
    const auto end = draw.firstIndex + draw.indexCount;
    pieces.reserve(1 + (draw.indexCount - 1) / PIECE);
    for (auto i = draw.firstIndex; i < end;) {
        const auto limit = i + std::min(end - i, PIECE);
        auto lo = glm::vec3(std::numeric_limits<float>::max()), hi = -lo;
        // Preserve the first reference to each vertex, in order. A hash collision only repeats
        // a bound check. Compact a short block before touching the much larger vertex stream.
        std::array<uint32_t, 256> seen{};
        seen[0] = 1; // No initial entry equals a vertex that maps to it.
        bool compact = true;
        while (i < limit) {
            uint32_t unique[128];
            auto count = limit - i;
            const auto* refs = scene.indices.data() + i;
            if (compact) {
                const auto stop = i + std::min(count, 128u);
                count = 0;
                for (; i < stop; ++i) {
                    const auto v = scene.indices[i];
                    auto& previous = seen[v % seen.size()];
                    unique[count] = v;
                    count += previous != v;
                    previous = v;
                }
                refs = unique;
                compact = count <= 96; // Little sharing: read the rest of the piece directly.
            } else
                i = limit;
            for (uint32_t k = 0; k < count; ++k) {
                const auto v = refs[k];
                if (v >= scene.vertices.size() || !finite(scene.vertices[v].position)) {
                    pieces.clear();
                    return;
                }
                lo = glm::min(lo, scene.vertices[v].position);
                hi = glm::max(hi, scene.vertices[v].position);
            }
        }
        auto box = worldBounds(lo, hi, stamp.world);
        box.half += 32 * std::numeric_limits<float>::epsilon() * (glm::abs(box.center) + box.half + 1.f);
        if (!finite(box.center) || !finite(box.half)) {
            pieces.clear();
            return;
        }
        pieces.push_back(box);
    }
}
// Infinite for triangles that the scene does not hold.
inline glm::vec3 longest(const Scene& scene, const Draw& draw) {
    constexpr glm::vec3 unknown(std::numeric_limits<float>::infinity());
    const auto count = scene.indices.size();
    if (draw.indexCount < 3 || draw.firstIndex > count || draw.indexCount > count - draw.firstIndex)
        return unknown;
    glm::vec3 sides(0);
    for (auto at = scene.indices.begin() + draw.firstIndex, end = at + draw.indexCount / 3 * 3; at != end; at += 3) {
        if (std::max({at[0], at[1], at[2]}) >= scene.vertices.size())
            return unknown;
        const auto &a = scene.vertices[at[0]].position, &b = scene.vertices[at[1]].position, &c = scene.vertices[at[2]].position;
        sides = glm::max(sides, glm::max(a, glm::max(b, c)) - glm::min(a, glm::min(b, c)));
    }
    return sides;
}
// Whether a triangle may be longer than LONGEST. It reads the triangles of a large draw once.
inline bool coarse(const Scene& scene, const Draw& draw, Object& object) {
    const auto& half = object.bounds.half;
    if (2 * std::max({half.x, half.y, half.z}) <= LONGEST)
        return false;
    if (object.other)
        return true;
    if (object.longest.x < 0) {
        const auto& stamp = object.stamp;
        auto drawn = draw;
        if (stamp.chosenCount)
            drawn.firstIndex = stamp.chosenIndex, drawn.indexCount = stamp.chosenCount;
        object.longest = longest(scene, drawn);
    }
    for (int axis = 0; axis < 3; ++axis)
        if (!(object.longest[axis] * glm::length(glm::vec3(object.stamp.world[axis])) <= LONGEST * 1.0001f)) // Rounding of a turn.
            return true;
    return false;
}
// Old and new bounds are separate. A moved or removed caster cannot be
// lost by testing only its latest position against a persistent shadow.
// An animated draw reaches every page, except a fitted sun cascade and the pages of a Set that keeps
// still depth (`padded`): there it counts as twice its size in every direction, so a pose that outgrows
// its last bounds by up to that much is still drawn, and a page it cannot reach keeps its depth.
inline bool reaches(const Frustum& page, const Bounds& bounds, bool dynamic, bool padded = false) {
    if (!dynamic)
        return page.intersects(bounds);
    if (!padded)
        return true;
    const float grow = std::max(bounds.half.x, std::max(bounds.half.y, bounds.half.z));
    return page.intersects({bounds.center, bounds.half + grow});
}
inline Bounds padded(const Bounds& bounds, bool dynamic) {
    if (!dynamic)
        return bounds;
    const auto& h = bounds.half;
    return {bounds.center, h + std::max(h.x, std::max(h.y, h.z))};
}
inline Bounds padded(const Object& object) {
    return padded(object.bounds, object.dynamic);
}

// Precomputes plane normal magnitudes once per page; bit-identical to Frustum::intersects.
struct PageFrustum {
    glm::vec4 planes[6]{};
    glm::vec3 absPlanes[6]{};

    PageFrustum() = default;
    explicit PageFrustum(const glm::mat4& viewProjection) {
        const auto m = glm::transpose(viewProjection);
        planes[0] = m[3] + m[0];
        planes[1] = m[3] - m[0];
        planes[2] = m[3] + m[1];
        planes[3] = m[3] - m[1];
        planes[4] = m[2];
        planes[5] = m[3] - m[2];
        for (int i = 0; i < 6; ++i)
            absPlanes[i] = glm::abs(glm::vec3(planes[i]));
    }
    [[nodiscard]] bool intersects(const Bounds& box) const {
        const glm::vec4 c(box.center, 1);
        for (int i = 0; i < 6; ++i)
            if (glm::dot(planes[i], c) + glm::dot(absPlanes[i], box.half) < 0)
                return false;
        return true;
    }
};
inline bool reaches(const PageFrustum& page, const Bounds& bounds, bool dynamic, bool isPadded = false) {
    if (!dynamic)
        return page.intersects(bounds);
    if (!isPadded)
        return true;
    const float grow = std::max(bounds.half.x, std::max(bounds.half.y, bounds.half.z));
    return page.intersects({bounds.center, bounds.half + grow});
}

// Compact per-frame record (32 bytes) for active movers and fitted-sun light-space bounds.
constexpr uint8_t ACTIVE_DYNAMIC = 1u << 0;
constexpr uint8_t ACTIVE_RESTS = 1u << 1;
constexpr uint8_t ACTIVE_CASTER = 1u << 2;
constexpr uint8_t ACTIVE_RECEIVER = 1u << 3;
constexpr uint8_t ACTIVE_SHOWN = 1u << 4;
struct Active {
    Bounds bounds;
    uint32_t id;
    uint8_t flags;
};
struct SunBound {
    glm::vec3 at, half;
    uint32_t id;
    uint8_t flags;
};

// The part of the world where a shadow can be seen, as half spaces that all hold inside it.
struct Sight {
    std::array<glm::vec4, 7> planes{}; // Unit normals pointing in.
    std::array<glm::vec3, 7> absNormal{};
    std::array<float, 7> gain{};
    uint32_t count{};
    glm::vec3 toSun{};

    void begin(glm::vec3 dir) {
        count = 0;
        toSun = dir;
    }
    void add(glm::vec3 normal, glm::vec3 point) {
        normal = glm::normalize(normal);
        absNormal[count] = glm::abs(normal);
        gain[count] = -glm::dot(normal, toSun);
        planes[count++] = glm::vec4(normal, -glm::dot(normal, point));
    }
    // Slide the box away from the sun. True if it may enter the region on the way.
    [[nodiscard]] bool reached(const Bounds& box, float margin) const {
        float enter = 0, leave = std::numeric_limits<float>::infinity();
        for (uint32_t i = 0; i < count; ++i) {
            const glm::vec3 n(planes[i]);
            const float inside = glm::dot(n, box.center) + planes[i].w + glm::dot(absNormal[i], box.half) + margin;
            const float g = gain[i];
            if (inside < 0) {
                if (g <= 0)
                    return false;
                enter = std::max(enter, -inside / g);
            } else if (g < 0)
                leave = std::min(leave, inside / -g);
        }
        return enter <= leave;
    }
};
// Decides which casters a fitted cascade needs. `keep` is a little wider than `need`, so a
// page drawn with the first stays complete while the camera moves slowly.
struct Selection {
    bool active = false;
    Sight need, keep;
    std::array<glm::vec4, MAX_FITTED> right{}, up{}; // Clip x and y of each cascade.
    std::array<glm::vec3, MAX_FITTED> absRight{}, absUp{};
    std::array<float, MAX_FITTED> radius{}, margin{}; // Half width and filter reach in metres.

    [[nodiscard]] bool wants(uint32_t cascade, const Bounds& box, bool wide, float guard = 1.f) const {
        if (!active)
            return true;
        const float reach = margin[cascade] * (wide ? 2.f : guard), own = OWN - (wide ? .05f : 0.f);
        const glm::vec4 c(box.center, 1);
        // Every point this caster can shade reads a finer cascade alone.
        for (uint32_t i = 0; i < cascade; ++i) {
            const float pad = reach / radius[i];
            const float ex = std::abs(glm::dot(right[i], c)) + glm::dot(absRight[i], box.half) + pad;
            if (ex < own) {
                const float ey = std::abs(glm::dot(up[i], c)) + glm::dot(absUp[i], box.half) + pad;
                if (ey < own)
                    return false;
            }
        }
        return (wide ? keep : need).reached(box, reach);
    }
    [[nodiscard]] bool wants(uint32_t cascade, const Object& object, bool wide) const {
        return wants(cascade, padded(object), wide);
    }
};
struct Change {
    Bounds bounds;
    uint32_t id;
    bool dynamic, receiver, caster, added, moves, rests;
    bool touches(const Frustum& page, bool padded = false) const { return reaches(page, bounds, dynamic, padded); }
};
struct Demand {
    glm::mat4 matrix{0};
    uint32_t divisions{};
    std::array<uint32_t, 64> overlaps{};
};
struct Slot {
    uint64_t key{};
    glm::mat4 matrix{1};
    uint64_t used{}; // When a build last asked for this page.
    // One bit for each caster in a page drawn without the ones nobody needs. Empty: it has them all.
    std::vector<uint64_t> drawn{};
    uint32_t history{}; // Newest use in bit 0. Set where the page was redrawn.
    // Where the depth of what stands still is, for this key and matrix.
    enum class Layer {
        nowhere, // The page was drawn with everything that casts into it.
        page,    // In the page itself: nothing in it moves.
        second,
    } still = Layer::nowhere;
    bool stale = false; // Something moved in it while no view asked for the page.
    bool again = false; // See Set::redraw.
    bool tile = false;  // World-fixed sun tile, including one kept for another view.
    bool wide = false;  // A map of Options::sunReach: no caster that moves is in it.
    glm::vec3 center{}; // Of that map.
    std::vector<Draw> ranges{}; // See Update::ranges.
    std::vector<Bounds> omitted{}; // Partial static draws to reconsider if readers move.
    bool trimmed{};

    void trim(Draw& range, const Object& object, const PageFrustum& page, const Selection& selection,
              uint32_t cascade) {
        const auto& pieces = object.pieces;
        if (pieces.empty())
            return;
        const auto skip = [&](const Bounds& box) {
            if (!page.intersects(box))
                return true; // Needs a different page matrix, which already invalidates.
            if (selection.wants(cascade, box, true))
                return false;
            omitted.push_back(box);
            return true;
        };
        uint32_t begin = 0, end = uint32_t(pieces.size());
        while (begin < end && skip(pieces[begin]))
            ++begin;
        while (begin < end && skip(pieces[end - 1]))
            --end;
        if (begin == end)
            range.indexCount = 0;
        else {
            if (end < pieces.size())
                range.indexCount = end * PIECE;
            range.firstIndex += begin * PIECE;
            range.indexCount -= begin * PIECE;
        }
    }

    [[nodiscard]] bool holds(uint32_t id) const {
        return drawn.empty() || (id / 64 < drawn.size() && (drawn[id / 64] >> (id % 64) & 1));
    }
};
// Bit of a key: the page belongs to the render targets and not to the window. Below it are the view of
// a fitted cascade in 15 bits, then the source, the face and the detail page.
inline constexpr uint64_t OFFSCREEN = 1ull << 63;
struct SunTiles;
struct Page {
    uint64_t key;
    uint32_t address;
    glm::mat4 matrix;
    uint32_t priority, old;
    glm::vec3 center{};
    bool tile = false;
};
} // namespace detail

class Set {
    friend struct detail::SunTiles;
    struct SunHistory {
        glm::vec3 direction{};
        glm::vec3 eye{}, forward{};
        unsigned viewId{}, rest{}, blend{}, start{}, calm{};
        bool seen = false;
    };
    SunHistory sunHistory[2]{}; // Window and last offscreen view.
    SunFallback decline = SunFallback::capacity;
    std::vector<uint32_t> table;
    std::vector<Update> changes;
    std::vector<detail::Slot> slots;
    std::vector<detail::Object> objects;
    std::vector<detail::Page> pending;
    std::vector<detail::Change> edits;
    std::vector<detail::Demand> demand;
    // The window and the render targets each compare with what they saw last themselves. This is the
    // side that is not drawing now, so that neither pays for casters or lights that the other changes.
    std::vector<detail::Object> otherObjects;
    std::vector<detail::Demand> otherDemand;
    std::vector<detail::Active> activeMovers;
    // Bits for partial pages. A mover that stopped casting still has to leave a saved layer.
    std::vector<uint64_t> moverBits, casterBits;
    std::vector<detail::SunBound> sunBounds;
    std::vector<detail::Change> casterEdits;
    size_t dynamicReceiverCount{};
    size_t staticReceiverCount{};
    size_t receiverEditCount{};
    size_t staticReceiverEditCount{};
    size_t sunCandidateCount{};
    bool offscreen = false;
    detail::Selection selection{};
    unsigned nextFace{};
    uint64_t clock{};
    Stats info{};
    uint32_t size{};
    const Scene* owner{};
    bool apart = false;
    bool trimSunCasters = false;
    bool detailed = false; // Some caster has State::levels.
    uint32_t wideFace = UINT32_MAX; // The first of the sun's faces that Options::sunReach asks for.

    void gather(const Scene& scene, std::span<const Instance> instances, std::span<const State> states,
                const FrameView& view);
    void source(uint32_t id, uint32_t kind, std::span<const detail::Projection> faces, bool all, float radius,
                const Options& options, uint32_t localDivisions = 0, uint64_t view = 0);
    void refineSun(uint32_t cascades, std::span<const State> states, std::span<const Instance> instances);
    void select(const Perspective& camera, glm::vec3 toSun, float distance, Readers readers,
                std::span<const detail::Projection> faces);
    void prepare(uint32_t count, uint32_t pageSize, const Options& options, const Scene& scene,
                 std::span<const Instance> instances, std::span<const State> states,
                 std::span<const lights::Light> sources, glm::vec3 toSun, glm::vec3 point,
                 glm::vec3 focus, float extent, const FrameView& view, const Perspective* camera,
                 uint32_t viewId, Readers readers, bool drawSun);
    void guards(uint32_t endOfSources);
    void schedule(bool cache, bool all, bool keep);
    void header(uint32_t divisions, float bias, size_t sources);

  public:
    // `keepStill` asks for a second layer for each page, and for the steps of Still. A page in which only
    // moving draws changed then keeps the depth of the others. It never draws more than without. The bounds
    // of a dynamic draw have to follow its pose, as for fitted sun cascades.
    explicit Set(bool keepStill = false) : apart(keepStill) {}
    [[nodiscard]] std::span<const uint32_t> words() const { return table; }
    [[nodiscard]] std::span<const Update> updates() const { return changes; }
    [[nodiscard]] const Stats& stats() const { return info; }
    void reset() {
        sunHistory[0] = sunHistory[1] = {};
        slots.clear();
        objects.clear();
        demand.clear();
        otherObjects.clear();
        otherDemand.clear();
        activeMovers.clear();
        casterBits.clear();
        moverBits.clear();
        sunBounds.clear();
        casterEdits.clear();
        dynamicReceiverCount = staticReceiverCount = receiverEditCount = staticReceiverEditCount = sunCandidateCount = 0;
        edits.clear();
        changes.clear();
        table.clear();
        pending.clear();
        info = {};
        owner = nullptr;
    }

    // Whether a view has a page in this slot, or had one that is still there.
    [[nodiscard]] bool holds(uint32_t slot) const { return slot < slots.size() && slots[slot].key; }
    // Draw this page again when a view next asks for it, though nothing in it changed.
    void redraw(uint32_t slot) {
        if (slot < slots.size())
            slots[slot].again = true;
    }

    // Consume every update on one ordered queue. Call reset() after a failed
    // submission, device loss, texture replacement or external atlas write.
    // With Options::sunDistance the camera is required. It is the unjittered lens of view.
    // Each `viewId` keeps its own fitted cascades in the pool, so views that take turns
    // reuse their pages while their cameras and casters hold still. View 0 is the window. The
    // others are render targets: they share pages among themselves and take none that the window
    // still shows, unless the pool is too small for both.
    // `readers` says who looks the sun up in this view's fitted cascades before the next build.
    // The default is always safe. See Readers.
    void build(uint32_t count, uint32_t pageSize, const Options& options, const Scene& scene,
               std::span<const Instance> instances, std::span<const State> states,
               std::span<const lights::Light> sources, glm::vec3 toSun, glm::vec3 point, glm::vec3 focus,
               float extent, const FrameView& view, const Perspective* camera = nullptr, uint32_t viewId = 0,
               Readers readers = Readers::anywhere);
    // In place of build() for a view that shows no shadow: a table without any source and nothing to draw. It
    // does not look at the casters. What changed meanwhile is found by the next build(), which compares with
    // the last one, and pages that are still right are not drawn again.
    void rest(uint32_t count, uint32_t pageSize, std::span<const lights::Light> sources);
};
namespace detail {
inline bool finite(glm::vec3 v) {
    return std::isfinite(glm::dot(v, v));
}

inline bool finite(const glm::mat4& m) {
    for (int col = 0; col < 4; ++col)
        if (!std::isfinite(glm::dot(m[col], m[col])))
            return false;
    return true;
}

// Every continuous field of axes across directions has a singular point (hairy ball), so
// the axes turn by 90 degrees within 2.6 degrees of straight up and a sun crossing there
// redraws every page once (docs/sun-shadows.md, Limits).
inline glm::vec3 right(glm::vec3 forward) {
    const auto up = std::abs(forward.y) < .999f ? glm::vec3(0, 1, 0) : glm::vec3(0, 0, 1);
    return glm::normalize(glm::cross(forward, up));
}

inline Projection local(glm::vec3 center, glm::vec3 axis, float tangent) {
    // Infinite far, reversed depth. Clip w is distance along the face axis,
    // with an exclusion of one micrometre at the source.
    const auto side = right(axis);
    const auto row = [&](glm::vec3 v) { return glm::vec4(v, -glm::dot(v, center)); };
    const auto x = row(side / tangent), y = row(glm::cross(side, axis) / tangent);
    return {glm::transpose(glm::mat4(x, y, glm::vec4(0, 0, 0, 1.e-6f), row(axis))), 2 * tangent};
}

inline std::array<Projection, 6> cube(glm::vec3 center) {
    return {local(center, {1, 0, 0}, 1),  local(center, {-1, 0, 0}, 1), local(center, {0, 1, 0}, 1),
            local(center, {0, -1, 0}, 1), local(center, {0, 0, 1}, 1),  local(center, {0, 0, -1}, 1)};
}

inline Projection sun(glm::vec3 center, glm::vec3 toSun, float radius, float depth, uint32_t interior) {
    const auto x = right(-toSun);
    const auto y = glm::cross(x, -toSun);
    const float step = 2 * radius / float(interior);
    const auto snapped = [&](glm::vec3 axis) {
        const float middle = std::round(glm::dot(axis, center) / step) * step;
        return glm::vec4(axis, -middle) / radius;
    };
    const auto z = toSun / (2 * depth);
    const auto vz = glm::vec4(z, .5f - glm::dot(z, center));
    return {glm::transpose(glm::mat4(snapped(x), snapped(y), vz, glm::vec4(0, 0, 0, 1))), 2 * radius};
}

// A fitted cascade at an origin already snapped in the light basis. The depth
// and the exact column used to find its casters have to agree.
inline Projection fitted(glm::vec3 place, glm::vec3 toSun, float radius, float above, float below) {
    const auto x = right(-toSun);
    const auto y = glm::cross(x, -toSun);
    const auto row = [&](glm::vec3 axis, float offset) { return glm::vec4(axis, -offset) / radius; };
    const float range = below + above, bottom = place.z - below;
    const auto z = glm::vec4(toSun, -bottom) / range;
    return {glm::transpose(glm::mat4(row(x, place.x), row(y, place.y), z, glm::vec4(0, 0, 0, 1))), 2 * radius};
}

inline glm::mat4 crop(const glm::mat4& projection, uint32_t size, uint32_t n, uint32_t x, uint32_t y) {
    // Expand the projection at every page edge, including the cube perimeter.
    const float scale = float(size - 2 * GUARD) / size;
    auto m = glm::mat4(1);
    m[0][0] = m[1][1] = scale * n;
    m[3][0] = scale * (float(n - 1) - float(2 * x));
    m[3][1] = scale * (float(2 * y) - float(n - 1));
    return m * projection;
}

// Separable X/Y/Z frustum planes for an n x n cropped face (n <= 8).
// Each plane matches Frustum(crop(proj, size, n, x, y)) bit-for-bit.
struct CellGrid {
    glm::vec4 zPlanes[2]{};
    glm::vec3 zAbs[2]{};
    glm::vec4 xPlanes[8][2]{};
    glm::vec3 xAbs[8][2]{};
    glm::vec4 yPlanes[8][2]{};
    glm::vec3 yAbs[8][2]{};
    uint32_t n{};

    CellGrid(const glm::mat4& proj, uint32_t size, uint32_t divisions) : n(divisions) {
        const PageFrustum base(crop(proj, size, divisions, 0, 0));
        zPlanes[0] = base.planes[4];
        zAbs[0] = base.absPlanes[4];
        zPlanes[1] = base.planes[5];
        zAbs[1] = base.absPlanes[5];
        xPlanes[0][0] = base.planes[0];
        xAbs[0][0] = base.absPlanes[0];
        xPlanes[0][1] = base.planes[1];
        xAbs[0][1] = base.absPlanes[1];
        yPlanes[0][0] = base.planes[2];
        yAbs[0][0] = base.absPlanes[2];
        yPlanes[0][1] = base.planes[3];
        yAbs[0][1] = base.absPlanes[3];
        for (uint32_t x = 1; x < divisions; ++x) {
            const PageFrustum fx(crop(proj, size, divisions, x, 0));
            xPlanes[x][0] = fx.planes[0];
            xAbs[x][0] = fx.absPlanes[0];
            xPlanes[x][1] = fx.planes[1];
            xAbs[x][1] = fx.absPlanes[1];
        }
        for (uint32_t y = 1; y < divisions; ++y) {
            const PageFrustum fy(crop(proj, size, divisions, 0, y));
            yPlanes[y][0] = fy.planes[2];
            yAbs[y][0] = fy.absPlanes[2];
            yPlanes[y][1] = fy.planes[3];
            yAbs[y][1] = fy.absPlanes[3];
        }
    }

    // Low 8 bits: matching columns x; next 8 bits: matching rows y; 0 if none.
    [[nodiscard]] uint32_t masks(const Bounds& box) const {
        const glm::vec4 c(box.center, 1);
        if (glm::dot(zPlanes[0], c) + glm::dot(zAbs[0], box.half) < 0 ||
            glm::dot(zPlanes[1], c) + glm::dot(zAbs[1], box.half) < 0)
            return 0;
        uint32_t xm = 0;
        for (uint32_t x = 0; x < n; ++x)
            if (!(glm::dot(xPlanes[x][0], c) + glm::dot(xAbs[x][0], box.half) < 0 ||
                  glm::dot(xPlanes[x][1], c) + glm::dot(xAbs[x][1], box.half) < 0))
                xm |= 1u << x;
        if (!xm)
            return 0;
        uint32_t ym = 0;
        for (uint32_t y = 0; y < n; ++y)
            if (!(glm::dot(yPlanes[y][0], c) + glm::dot(yAbs[y][0], box.half) < 0 ||
                  glm::dot(yPlanes[y][1], c) + glm::dot(yAbs[y][1], box.half) < 0))
                ym |= 1u << y;
        if (!ym)
            return 0;
        return xm | (ym << 8);
    }
};
} // namespace detail

inline void Set::gather(const Scene& scene, std::span<const Instance> instances,
                        std::span<const State> states, const FrameView& view) {
    const render::Zone scope("Gather casters");
    const auto count = scene.draws.size();
    if (count > UINT32_MAX || instances.size() < count || states.size() != count ||
        !detail::finite(view.viewProjection))
        throw std::invalid_argument("Invalid shadow draw count or view");
    // A grown scene keeps its cached pages. New casters invalidate only what they touch.
    if (owner != &scene || objects.size() > count) {
        slots.clear();
        objects.clear();
        demand.clear();
        otherObjects.clear();
        otherDemand.clear();
        activeMovers.clear();
        casterBits.clear();
        moverBits.clear();
        sunBounds.clear();
        casterEdits.clear();
        owner = &scene;
    }
    const detail::PageFrustum camera(view.viewProjection);
    const bool fresh = objects.empty();
    edits.clear();
    activeMovers.clear();
    dynamicReceiverCount = staticReceiverCount = receiverEditCount = staticReceiverEditCount = sunCandidateCount = 0;
    detailed = false;
    objects.resize(count);
    moverBits.assign(count / 64 + 1, 0);
    casterBits.assign(count / 64 + 1, 0);
    const auto edit = [&](const Bounds& box, size_t id, bool dynamic, bool receiver, bool caster, bool added, bool moves,
                          bool rests) {
        auto& made = edits.emplace_back();
        auto& [center, half] = made.bounds;
        center.x = box.center.x, center.y = box.center.y, center.z = box.center.z;
        half.x = box.half.x, half.y = box.half.y, half.z = box.half.z;
        made.id = uint32_t(id), made.dynamic = dynamic, made.receiver = receiver, made.caster = caster;
        made.added = added, made.moves = moves, made.rests = rests;
        receiverEditCount += receiver;
        staticReceiverEditCount += receiver && !dynamic;
    };
    for (size_t i = 0; i < count; ++i) {
        const auto& d = scene.draws[i];
        const auto& inst = instances[i];
        const auto& state = states[i];
        if (d.material >= scene.materials.size() || !(state.padding >= 0 && std::isfinite(state.padding)) ||
            !(state.levelError >= 0) ||
            !std::isfinite(inst.base.a) || !std::isfinite(inst.surface.w) || !detail::finite(inst.world) ||
            (scene.materials[d.material].shader >= 0 && !detail::finite(inst.inverseTranspose[3])) ||
            !glm::all(glm::lessThanEqual(d.minimum, d.maximum)))
            throw std::invalid_argument("Invalid shadow geometry or material");
        const bool levelled = !state.levels.empty();
        const auto& m = scene.materials[d.material];
        const auto found = worldBounds(d.minimum, d.maximum, inst.world);
        // Number by number, here and in the edits below. A box that is copied as a whole is read in larger pieces than it was
        // just written, and the processor waits for that at every object.
        Bounds box{{found.center.x, found.center.y, found.center.z}, found.half + state.padding};
        if (!detail::finite(box.center) || !detail::finite(box.half))
            throw std::invalid_argument("Non-finite shadow bounds");
        box.half += 32 * std::numeric_limits<float>::epsilon() * (glm::abs(box.center) + box.half + 1.f);
        const bool dynamic = state.dynamic || i >= scene.deform.firstDraw;
        auto& object = objects[i];
        const bool caster = state.visible && state.castsShadow;
        const bool other = levelled || dynamic || state.padding > 0 || state.otherTriangles;
        // A non-casting receiver needs its box. Only coarse() can need its triangle
        // data, and that uses the whole box for a draw with other triangles.
        const bool stamped = caster || !other;
        const bool hadStamp = !fresh && (object.caster || !object.other);
        bool same = false;
        if (stamped) {
            const detail::Stamp stamp{inst.world,   inst.base.a, inst.surface.w, d.material,    d.firstIndex,
                                      d.indexCount, m.albedo,    m.doubleSided,
                                      lobes::shadowStrength(m.lobes.transmission, inst.surface.y) == 0, state.revision,
                                      m.shader,
                                      // The fourth number of `emissive` holds light layers and cutaways, which no shadow reads.
                                      m.shader < 0 ? detail::Stamp::Host{}
                                                   : detail::Stamp::Host{inst.inverseTranspose[3], inst.base, {glm::vec3(inst.emissive), 0},
                                                                         inst.surface, inst.detail, m.normal, m.orm},
                                      levelled ? 0 : state.firstIndex, levelled ? 0 : state.indexCount,
                                      levelled ? state.levels.data() : nullptr,
                                      levelled ? uint32_t(state.levels.size()) : 0, levelled ? state.levelShift : 0,
                                      levelled ? state.levelError : 0};
            same = hadStamp && state.revision == object.stamp.revision && stamp == object.stamp;
            if (!same) {
                const bool triangles = hadStamp && stamp.sameTriangles(object.stamp);
                // A new alpha or cutoff still redraws the page. Only the positions,
                // transform and shader eligibility affect the world bounds of the pieces.
                if (!object.pieces.empty() && (!triangles || stamp.world != object.stamp.world || stamp.shader != object.stamp.shader))
                    object.pieces.clear();
                if (!triangles)
                    object.longest = glm::vec3(-1);
                if (levelled && (!hadStamp || !object.stamp.levelCount || object.stamp.world != inst.world))
                    object.stretch = float(ErrorScale::stretch(inst.world));
                else if (!levelled)
                    object.stretch = 0;
                object.stamp = stamp;
            }
        }
        if (levelled && !same)
            for (const auto& level : state.levels) {
                const uint32_t first = level.firstIndex + state.levelShift; // Wraps for a negative shift.
                if (!(level.error >= 0) || !level.indexCount || level.indexCount % 3 ||
                    first > scene.indices.size() || level.indexCount > scene.indices.size() - first)
                    throw std::invalid_argument("DrawStyle::levels lie outside the scene");
            }
        detailed |= levelled;
        const bool rests = !state.moves && !dynamic, moves = apart && !rests;
        const bool receiver = state.visible && (dynamic || camera.intersects(box));
        if (!fresh) {
            const bool resized = box.center != object.bounds.center || box.half != object.bounds.half ||
                                 dynamic != object.dynamic;
            const bool updateReceiver = resized || object.receiver != receiver;
            const bool updateCaster = resized || dynamic || object.caster != caster || !same || object.moves != moves ||
                                      (trimSunCasters && (object.rests != rests || object.other != other)) ||
                                      (wideFace != UINT32_MAX && object.rests != rests);
            // A new revision with identical coverage needs one invalidation. Retain the
            // added record for tiled shadows and both sides of any receiver change.
            const bool repeated = caster && !updateReceiver && object.moves == moves && object.rests == rests;
            if ((updateReceiver && object.receiver) || (updateCaster && object.caster && !repeated))
                edit(object.bounds, i, object.dynamic, updateReceiver && object.receiver, updateCaster && object.caster, false,
                     object.moves, object.rests);
            if ((updateReceiver && receiver) || (updateCaster && caster))
                edit(box, i, dynamic, updateReceiver && receiver, updateCaster && caster, true, moves, rests);
        }
        object.bounds = box;
        object.receiver = receiver;
        object.caster = caster;
        object.dynamic = dynamic;
        object.moves = moves;
        object.shown = state.visible;
        object.other = other;
        object.rests = rests;
        if (trimSunCasters && rests && caster && !object.other)
            detail::partition(scene, d, object);
        if (receiver)
            ++(dynamic ? dynamicReceiverCount : staticReceiverCount);
        sunCandidateCount += size_t(caster || receiver || (wideFace != UINT32_MAX && state.visible && rests));
        const uint64_t bit = uint64_t(1) << (i % 64);
        if (caster)
            casterBits[i / 64] |= bit;
        if (moves)
            moverBits[i / 64] |= bit;
        if (moves && caster) {
            const auto flags = uint8_t((dynamic ? detail::ACTIVE_DYNAMIC : 0u) | (rests ? detail::ACTIVE_RESTS : 0u));
            activeMovers.push_back({box, uint32_t(i), flags});
        }
    }
}

inline void Set::source(uint32_t id, uint32_t kind, std::span<const detail::Projection> faces, bool all,
                        float radius, const Options& options, uint32_t localDivisions, uint64_t view) {
    using namespace detail;
    const auto entry = id == SUN ? 4u : id == POINT ? 5u : HEADER + id;
    const uint32_t base = uint32_t(table.size());
    const uint32_t stride = table[7];
    table[entry] = base;
    table.resize(base + SOURCE + faces.size() * stride, 0);
    table[base] = kind;
    table[base + 1] = uint32_t(faces.size());
    // Fitted cascades are whole pages unless directionalDivisions refines them.
    const bool fittedSun = kind == DIRECTIONAL && options.sunDistance > 0;
    for (uint32_t i = 0; i < faces.size(); ++i) {
        const auto face = base + SOURCE + i * stride;
        const auto& proj = faces[i];
        const bool wide = fittedSun && i >= wideFace;
        const auto overrideN = wide ? 1u : kind == DIRECTIONAL ? options.directionalDivisions[i] : localDivisions;
        const auto divisions = overrideN ? overrideN : fittedSun ? 1u : options.divisions;
        table[face + 19] = divisions;
        if (!finite(proj.matrix) || !(proj.width > 0 && std::isfinite(proj.width)))
            throw std::invalid_argument("Invalid shadow projection");
        std::memcpy(table.data() + face, &proj.matrix, 64);
        table[face + 17] = std::bit_cast<uint32_t>(proj.width);
        table[face + 18] = std::bit_cast<uint32_t>(radius);
        const auto key = (offscreen ? OFFSCREEN : 0) | (view << 48) | (uint64_t(id + 1) << 32) | (uint64_t(i) << 24);
        pending.push_back({key, face + 16, crop(proj.matrix, size, 1, 0, 0), UINT32_MAX, UINT32_MAX, proj.center});
        auto& current = demand[nextFace++];
        if (divisions == 1) {
            // Invalidate the previous fine overlap counts even if the
            // projection stays unchanged while this face is root-only.
            current.divisions = 1;
            continue;
        }
        const bool update =
            current.divisions == divisions && current.matrix == proj.matrix && edits.size() < objects.size();
        current.matrix = proj.matrix;
        current.divisions = divisions;
        const uint32_t cells = divisions * divisions;
        if (all) {
            std::fill_n(current.overlaps.begin(), cells, 0u);
        } else if (update) {
            if (receiverEditCount) {
                uint32_t dynamicDelta = 0;
                if (staticReceiverEditCount) {
                    const CellGrid grid(proj.matrix, size, divisions);
                    for (const auto& edit : edits) {
                        if (!edit.receiver)
                            continue;
                        if (edit.dynamic) {
                            dynamicDelta += edit.added ? 1u : ~0u;
                            continue;
                        }
                        const uint32_t m = grid.masks(edit.bounds);
                        if (!m)
                            continue;
                        const uint32_t delta = edit.added ? 1u : ~0u;
                        for (uint32_t ym = m >> 8; ym; ym &= ym - 1) {
                            const uint32_t row = uint32_t(std::countr_zero(ym)) * divisions;
                            for (uint32_t xm = m & 0xffu; xm; xm &= xm - 1)
                                current.overlaps[row + uint32_t(std::countr_zero(xm))] += delta;
                        }
                    }
                } else {
                    for (const auto& edit : edits)
                        if (edit.receiver)
                            dynamicDelta += edit.added ? 1u : ~0u;
                }
                if (dynamicDelta)
                    for (uint32_t cell = 0; cell < cells; ++cell)
                        current.overlaps[cell] += dynamicDelta;
            }
        } else {
            std::fill_n(current.overlaps.begin(), cells, uint32_t(dynamicReceiverCount));
            if (staticReceiverCount) {
                const CellGrid grid(proj.matrix, size, divisions);
                for (const auto& object : objects) {
                    if (!object.receiver || object.dynamic)
                        continue;
                    const uint32_t m = grid.masks(object.bounds);
                    if (!m)
                        continue;
                    for (uint32_t ym = m >> 8; ym; ym &= ym - 1) {
                        const uint32_t row = uint32_t(std::countr_zero(ym)) * divisions;
                        for (uint32_t xm = m & 0xffu; xm; xm &= xm - 1)
                            ++current.overlaps[row + uint32_t(std::countr_zero(xm))];
                    }
                }
            }
        }
        // Allocate smaller directional footprints first when pressure is high.
        const auto rank = kind == DIRECTIONAL ? (uint32_t(faces.size()) - i) << 24 : 0u;
        for (uint32_t y = 0; y < divisions; ++y)
            for (uint32_t x = 0; x < divisions; ++x) {
                const auto cell = y * divisions + x;
                const auto priority = current.overlaps[cell];
                if (!priority && !all)
                    continue;
                const auto address = face + FACE + cell;
                pending.push_back({key | (divisions << 16) | cell, address, crop(proj.matrix, size, divisions, x, y),
                                   rank + std::min(priority, 0x00ffffffu), UINT32_MAX});
            }
    }
}

// The directional projection is affine. Project the original box into
// light space once, without reboxing the rotated instance in world space.
// This never affects caster selection or the persistent overlap counts.
inline void Set::refineSun(uint32_t cascades, std::span<const State> states, std::span<const Instance> instances) {
    for (uint32_t i = 0; i < cascades && pending.size() > slots.size(); ++i) {
        const auto& face = demand[i];
        const uint32_t n = face.divisions;
        if (n == 1)
            continue;
        const auto& projection = face.matrix;
        // Stop once all coarse requests have a supporting receiver.
        uint64_t unconfirmed = 0;
        for (uint32_t j = 0; j < n * n; ++j)
            if (face.overlaps[j])
                unconfirmed |= 1ull << j;
        for (size_t j = 0; j < objects.size() && unconfirmed; ++j) {
            const auto& obj = objects[j];
            if (!obj.receiver)
                continue;
            const auto& world = instances[j].world;
            if (obj.dynamic || world[0].w != 0 || world[1].w != 0 || world[2].w != 0 || world[3].w != 1)
                return;
            const auto& d = owner->draws[j];
            const auto box = worldBounds(d.minimum, d.maximum, projection * world);
            // Bound cancellation before either transform, including translations.
            const auto magnitude = glm::max(glm::abs(d.minimum), glm::abs(d.maximum));
            auto reach = glm::abs(glm::vec3(world[3]));
            for (int k = 0; k < 3; ++k)
                reach += glm::abs(glm::vec3(world[k])) * magnitude[k];
            constexpr float eps = 32 * std::numeric_limits<float>::epsilon();
            const auto extra = states[j].padding + eps * (reach + 1.f);
            auto radius = glm::vec2(box.half) + eps * (glm::abs(glm::vec2(projection[3])) + 1.f);
            for (int k = 0; k < 3; ++k)
                radius += glm::abs(glm::vec2(projection[k])) * extra[k];
            const auto center = (glm::vec2(box.center) * glm::vec2(.5f, -.5f) + .5f) * float(n);
            const auto half = radius * (.5f * n) + float(GUARD) / float(size - 2 * GUARD);
            if (!std::isfinite(glm::dot(half, half) + glm::dot(center, center)))
                return;
            const auto lo = glm::uvec2(glm::clamp(center - half, 0.f, float(n - 1)));
            const auto hi = glm::uvec2(glm::clamp(center + half, 0.f, float(n - 1)));
            const auto row = (2ull << hi.x) - (1ull << lo.x);
            for (auto y = lo.y; y <= hi.y; ++y)
                unconfirmed &= ~(row << (y * n));
        }
        if (unconfirmed) {
            const auto start = table[4] + detail::SOURCE + i * table[7] + detail::FACE;
            std::erase_if(pending, [&](const detail::Page& p) {
                const auto cell = p.address - start;
                return cell < n * n && (unconfirmed & (1ull << cell));
            });
        }
    }
}

// Everything a visible shadow can fall on, and the finer cascades that take over from a coarser
// one. Two margins: the filter reads up to GUARD texels away, doubled here, and the camera's
// jitter moves a sample by less than a pixel.
inline void Set::select(const Perspective& camera, glm::vec3 toSun, float distance, Readers readers,
                        std::span<const detail::Projection> faces) {
    using namespace detail;
    selection = {};
    if (readers == Readers::anywhere)
        return;
    selection.active = true;
    for (uint32_t i = 0; i < faces.size(); ++i) {
        const auto rows = glm::transpose(faces[i].matrix);
        selection.right[i] = rows[0];
        selection.up[i] = rows[1];
        selection.absRight[i] = glm::abs(glm::vec3(rows[0]));
        selection.absUp[i] = glm::abs(glm::vec3(rows[1]));
        selection.radius[i] = .5f * faces[i].width;
        selection.margin[i] = 2 * GUARD * faces[i].width / float(size - 2 * GUARD);
    }
    float floor = std::numeric_limits<float>::infinity();
    if (readers == Readers::surfaces)
        for (const auto& object : objects)
            if (object.receiver) {
                const auto box = padded(object);
                floor = std::min(floor, box.center.y - box.half.y);
            }
    const auto side = glm::normalize(glm::cross(camera.forward, camera.up)), up = glm::cross(side, camera.forward);
    const auto half = camera.halfExtent();
    for (const bool wide : {false, true}) {
        auto& sight = wide ? selection.keep : selection.need;
        sight.begin(toSun);
        const auto grown = half * (wide ? 1.2f : 1.02f);
        for (const float sign : {-1.f, 1.f}) {
            if (camera.orthographic()) {
                sight.add(side * -sign, camera.eye + side * (sign * grown.x));
                sight.add(up * -sign, camera.eye + up * (sign * grown.y));
            } else {
                sight.add(camera.forward * grown.x - side * sign, camera.eye);
                sight.add(camera.forward * grown.y - up * sign, camera.eye);
            }
        }
        sight.add(camera.forward, camera.eye);
        sight.add(-camera.forward, camera.eye + camera.forward * (distance * (wide ? 1.05f : 1.01f)));
        // Nothing below the lowest visible surface shows a shadow.
        if (std::isfinite(floor))
            sight.add({0, 1, 0}, {0, floor - (wide ? .02f * distance : 0.f), 0});
    }
}

inline void Set::schedule(bool cache, bool all, bool keep) {
    const render::Zone scope("Schedule pages");
    info.requests = uint32_t(pending.size());
    if (all && pending.size() > slots.size())
        throw std::invalid_argument("Full shadow reference exceeds page capacity");
    for (auto& page : pending)
        if (!page.tile) // The tile grid already resolved its slots.
            for (uint32_t slot = 0; slot < slots.size(); ++slot)
                if (page.key == slots[slot].key && !slots[slot].tile) {
                    page.old = slot;
                    break;
                }
    if (pending.size() > slots.size()) {
        // Prefer visible receiver overlap, then a resident page. Keep all roots.
        const auto better = [](const detail::Page& a, const detail::Page& b) {
            if (a.priority != b.priority)
                return a.priority > b.priority;
            if ((a.old == UINT32_MAX) != (b.old == UINT32_MAX))
                return a.old != UINT32_MAX;
            return a.key < b.key;
        };
        std::nth_element(pending.begin(), pending.begin() + slots.size(), pending.end(), better);
        pending.resize(slots.size());
        info.fallbacks = info.requests - uint32_t(slots.size());
    }
    info.pages = uint32_t(pending.size());
    casterEdits.clear();
    for (const auto& edit : edits)
        if (edit.caster)
            casterEdits.push_back(edit);
    std::array<bool, 256> retained{};
    for (const auto& page : pending)
        if (page.old != UINT32_MAX)
            retained[page.old] = true;
    // Without `keep` every page this view does not ask for is freed. With it, pages of other
    // views stay until a caster changes inside them or their slot is needed. What the window holds
    // is not for a render target to free, nor the other way round: `edits` says nothing about it.
    bool shared = keep;
    for (size_t slot = 0; slot < slots.size(); ++slot)
        if (!retained[slot] && slots[slot].key) {
            if (bool(slots[slot].key & detail::OFFSCREEN) != offscreen) {
                shared = true;
                continue;
            }
            if (keep) {
                bool lost = false;
                if (!casterEdits.empty()) {
                    const detail::PageFrustum volume(slots[slot].matrix);
                    for (const auto& edit : casterEdits)
                        if ((edit.rests || !slots[slot].wide) && slots[slot].holds(edit.id) &&
                            detail::reaches(volume, edit.bounds, edit.dynamic, true)) {
                            if (edit.moves)
                                slots[slot].stale = true;
                            else {
                                lost = true;
                                break;
                            }
                        }
                }
                if (!lost)
                    continue;
            }
            slots[slot].key = 0;
            ++info.evictions;
        }
    uint32_t cursor = 0;
    for (const auto& page : pending) {
        uint32_t index = page.old;
        if (index == UINT32_MAX) {
            if (shared) {
                // An empty slot first, then the one another view used longest ago.
                for (uint32_t slot = 0; slot < slots.size(); ++slot)
                    if (!retained[slot] && (index == UINT32_MAX || !slots[slot].key ||
                                            (slots[index].key && slots[slot].used < slots[index].used)))
                        index = slot;
                retained[index] = true;
                if (slots[index].key) {
                    slots[index].key = 0;
                    ++info.evictions;
                }
            } else {
                while (retained[cursor])
                    ++cursor;
                index = cursor++;
            }
        }
        slots[index].used = ++clock;
        auto& slot = slots[index];
        table[page.address] = index + 1;
        const bool fitted = !page.tile && (page.key & ~detail::OFFSCREEN) >> 48 != 0; // A sun cascade that follows the camera.
        const bool padded = fitted || apart;
        const auto cascade = uint32_t(page.key >> 24) & 0xff;
        const bool wide = fitted && cascade >= wideFace;
        const bool resident = slot.key == page.key, same = cache && resident && slot.matrix == page.matrix;
        // Whether what stands still in the page changed, and whether something that moves did.
        bool changed = !same || slot.again, moved = same && slot.stale;
        bool volumeReady = false;
        detail::PageFrustum volume;
        const auto getVolume = [&]() -> const detail::PageFrustum& {
            if (!volumeReady) {
                volume = detail::PageFrustum(page.matrix);
                volumeReady = true;
            }
            return volume;
        };
        if (same && !changed && !casterEdits.empty())
            for (const auto& edit : casterEdits) {
                if (!(edit.moves ? moved : changed) && (edit.rests || !wide) && slot.holds(edit.id) &&
                    detail::reaches(getVolume(), edit.bounds, edit.dynamic, padded))
                    (edit.moves ? moved : changed) = true;
                if (changed)
                    break;
            }
        const bool current = !changed && !moved;
        // A caster that was left out may be needed now that the camera or the caster has moved.
        if (!changed && !slot.drawn.empty())
            for (size_t w = 0; w < casterBits.size() && !changed; ++w) {
                const auto held = w < slot.drawn.size() ? slot.drawn[w] : 0;
                auto missing = casterBits[w] & ~held;
                if (moved)
                    missing &= ~moverBits[w]; // The movers already have to draw.
                for (; missing && !changed; missing &= missing - 1) {
                    const auto& object = objects[w * 64 + std::countr_zero(missing)];
                    if ((object.rests || !wide) && detail::reaches(getVolume(), object.bounds, object.dynamic, padded) &&
                        selection.wants(cascade, object, false))
                        (object.moves ? moved : changed) = true;
                }
            }
        // The fit can stay identical while a camera, floor or finer cascade changes.
        if (!changed && slot.trimmed) {
            changed = !trimSunCasters || !selection.active || all;
            // A sqrt(2)-guard expansion on all axes reaches sqrt(6) guards along a diagonal.
            // margin already includes two guards. Allow 2.5 when rechecking omitted pieces.
            for (const auto& box : slot.omitted)
                if (changed || selection.wants(cascade, box, false, 1.25f)) {
                    changed = true;
                    break;
                }
        }
        if (!changed && !moved) {
            slot.history <<= 1;
            ++info.hits;
            continue;
        }
        if (slot.key)
            ++info.invalidations;
        ++info.updates;
        // Leave casters out only of a page that keeps being redrawn. A page drawn now and then
        // gets all of them, so that a slow camera can go on using it.
        const bool partial = fitted && !wide && !all && selection.active && resident && !current && (slot.history & 15);
        slot.history = current ? 0 : resident ? slot.history << 1 | 1 : 1;
        slot.key = page.key;
        slot.tile = page.tile;
        slot.matrix = page.matrix;
        slot.wide = wide;
        slot.center = page.center;
        slot.stale = slot.again = false;
        auto& update = changes.emplace_back(Update{.slot = index, .matrix = page.matrix, .key = page.key});
        // Only movers changed: draw them again over the depth of the rest, once that is apart.
        using Layer = detail::Slot::Layer;
        const bool split = apart && !changed;
        const bool still = !split || slot.still == Layer::nowhere;
        if (still)
            slot.drawn.assign(partial ? objects.size() / 64 + 1 : 0, 0);
        else if (partial && slot.drawn.empty())
            slot.drawn.assign(objects.size() / 64 + 1, ~uint64_t(0)); // All that stands still is there.
        else if (!slot.drawn.empty())
            slot.drawn.resize(objects.size() / 64 + 1, 0);
        bool movers = false;
        if (still) {
            slot.trimmed = trimSunCasters && partial;
            slot.omitted.clear();
        }
        const bool ranged = detailed || (still && slot.trimmed);
        if (ranged)
            slot.ranges.resize(objects.size());
        const ErrorScale texels = detailed ? ErrorScale(page.matrix, glm::vec2(float(size))) : ErrorScale{};
        const auto& vol = getVolume();
        const bool hasDrawn = !slot.drawn.empty();
        if (!still) {
            if (hasDrawn)
                for (size_t w = 0; w < moverBits.size(); ++w)
                    slot.drawn[w] &= ~moverBits[w];
            for (const auto& entry : activeMovers) {
                const unsigned id = entry.id;
                if (wide && !(entry.flags & detail::ACTIVE_RESTS))
                    continue;
                const bool dyn = (entry.flags & detail::ACTIVE_DYNAMIC) != 0;
                if (!detail::reaches(vol, entry.bounds, dyn, padded))
                    continue;
                if (hasDrawn) {
                    if (!selection.wants(cascade, detail::padded(entry.bounds, dyn), true)) {
                        ++info.skipped;
                        continue;
                    }
                    slot.drawn[id / 64] |= uint64_t(1) << (id % 64);
                }
                movers = true;
                if (detailed)
                    slot.ranges[id] = detail::version(owner->draws[id], objects[id], texels);
                update.movers.push_back(id);
            }
        } else {
            for (unsigned id = 0; id < objects.size(); ++id) {
                const auto& object = objects[id];
                if (!object.caster || (wide && !object.rests) ||
                    !detail::reaches(vol, object.bounds, object.dynamic, padded))
                    continue;
                if (hasDrawn) {
                    if (!selection.wants(cascade, object, true)) {
                        ++info.skipped;
                        continue;
                    }
                    slot.drawn[id / 64] |= uint64_t(1) << (id % 64);
                }
                movers |= object.moves;
                if (ranged) {
                    auto& range = slot.ranges[id];
                    range = detail::version(owner->draws[id], object, texels);
                    if (slot.trimmed && object.rests && !object.other) {
                        slot.trim(range, object, vol, selection, cascade);
                        if (!range.indexCount && !object.pieces.empty()) {
                            ++info.skipped;
                            continue;
                        }
                    }
                }
                (split && object.moves ? update.movers : update.draws).push_back(id);
            }
        }
        if (!split)
            slot.still = movers ? Layer::nowhere : Layer::page;
        else if (still)
            update.still = movers ? Still::draw : Still::none, slot.still = movers ? Layer::second : Layer::page;
        else {
            update.still = slot.still == Layer::page ? Still::save : Still::load;
            slot.still = Layer::second;
            ++info.kept;
        }
        if (ranged)
            update.ranges = slot.ranges;
        info.draws += uint32_t(update.draws.size() + update.movers.size());
    }
    info.bytes = uint32_t(table.size() * 4);
}

inline void Set::header(uint32_t divisions, float bias, size_t sources) {
    table.assign(detail::HEADER + sources, 0);
    table[0] = size;
    table[1] = divisions;
    table[2] = std::bit_cast<uint32_t>(bias);
    table[3] = size - 2 * GUARD;
    table[6] = uint32_t(sources);
    table[7] = detail::FACE + (divisions == 1 ? 0 : divisions * divisions);
}

inline void Set::rest(uint32_t count, uint32_t pageSize, std::span<const lights::Light> sources) {
    const Options none;
    validate(count, pageSize, none);
    lights::validate(sources);
    if (size != pageSize || count != slots.size())
        reset();
    size = pageSize;
    slots.resize(count);
    info = {};
    pending.clear();
    changes.clear();
    header(none.divisions, none.bias, sources.size());
}

inline void Set::build(uint32_t count, uint32_t pageSize, const Options& options, const Scene& scene,
                       std::span<const Instance> instances, std::span<const State> states,
                       std::span<const lights::Light> sources, glm::vec3 toSun, glm::vec3 point,
                       glm::vec3 focus, float extent, const FrameView& view, const Perspective* camera,
                       uint32_t viewId, Readers readers) try {
    prepare(count, pageSize, options, scene, instances, states, sources, toSun, point, focus,
            extent, view, camera, viewId, readers, true);
    schedule(options.cache, options.allPages, options.directional && options.sunDistance > 0);
    guards(uint32_t(table.size()));
} catch (...) {
    reset();
    throw;
}

// Gather once. A warming sun may add tiles to the same list before scheduling it.
inline void Set::prepare(uint32_t count, uint32_t pageSize, const Options& options, const Scene& scene,
                         std::span<const Instance> instances, std::span<const State> states,
                         std::span<const lights::Light> sources, glm::vec3 toSun, glm::vec3 point,
                         glm::vec3 focus, float extent, const FrameView& view, const Perspective* camera,
                         uint32_t viewId, Readers readers, bool drawSun) {
    const render::Zone scope("Fit shadow maps");
    using namespace detail;
    validate(count, pageSize, options);
    lights::validate(sources);
    const auto cubeRequired = needsCube;
    for (auto id : options.lights)
        if (id >= sources.size())
            throw std::invalid_argument("Shadow index exceeds light count");
    const uint32_t roots = requirePages(count, options, sources);
    if (size != pageSize || count != slots.size())
        reset();
    size = pageSize;
    const bool fittedSun = options.directional && options.sunDistance > 0;
    // Fitted cascades are whole pages: options.divisions refines only the local lights.
    uint32_t divisions = fittedSun && options.lights.empty() && !options.point ? 1u : options.divisions;
    if (options.directional)
        for (uint32_t i = 0; i < options.cascades; ++i)
            divisions = std::max(divisions, options.directionalDivisions[i]);
    for (const auto n : options.localDivisions)
        divisions = std::max(divisions, n);
    if (offscreen != (viewId != 0)) {
        offscreen = !offscreen;
        objects.swap(otherObjects);
        demand.swap(otherDemand);
    }
    // An orthographic view has one cascade, and the wide maps come after it.
    wideFace = !fittedSun || !(options.sunReach > 0) ? UINT32_MAX : camera && camera->orthographic() ? 1u : options.cascades;
    trimSunCasters = fittedSun && options.trimSunCasters && readers != Readers::anywhere;
    gather(scene, instances, states, view);
    slots.resize(count);
    if (!options.cache || divisions == 1)
        demand.clear();
    demand.resize(roots);
    nextFace = 0;
    info = {};
    info.sunCascades = fittedSun && drawSun;
    pending.clear();
    changes.clear();
    selection = {};
    const auto viewer = camera ? camera->eye : glm::vec3(view.eyeTime);
    header(divisions, std::max(options.bias, glm::length(viewer) * detail::ROUNDING), sources.size());
    if (drawSun && options.directional) {
        if (!finite(toSun) || !(glm::length(toSun) > 1.e-6f) || !finite(focus) ||
            !(extent >= .001f && std::isfinite(extent)))
            throw std::invalid_argument("Invalid directional shadow region");
        toSun = glm::normalize(toSun);
        std::array<Projection, std::max(5u, MAX_FITTED + WIDE_MAPS)> projections{};
        uint32_t faces = options.cascades;
        if (options.sunDistance > 0) {
            if (!camera || !camera->valid())
                throw std::invalid_argument("Camera-fitted sun cascades need the view's valid camera");
            if (!(options.sunDistance > camera->nearClip) || !(std::min(options.sunDistance, camera->farClip) > camera->nearClip))
                throw std::invalid_argument("shadows::Options::sunDistance (" + std::to_string(options.sunDistance) +
                                            " m) and the camera far plane must exceed the camera near plane (" +
                                            std::to_string(camera->nearClip) + " m)");
            // A parallel view is as wide at every depth, so one cascade covers it.
            if (camera->orthographic())
                faces = 1;
            const auto ends = sunSplits(faces, camera->nearClip, std::min(options.sunDistance, camera->farClip),
                                        options.sunSplit);
            const auto x = right(-toSun), y = glm::cross(x, -toSun);
            const auto ax = glm::abs(x), ay = glm::abs(y), az = glm::abs(toSun);
            sunBounds.clear();
            sunBounds.reserve(sunCandidateCount);
            for (size_t id = 0; id < objects.size(); ++id) {
                const auto& obj = objects[id];
                if (!obj.caster && !obj.receiver && !(wideFace != UINT32_MAX && obj.shown && obj.rests))
                    continue;
                const glm::vec3 at(glm::dot(x, obj.bounds.center), glm::dot(y, obj.bounds.center),
                                   glm::dot(toSun, obj.bounds.center));
                const auto& h = obj.bounds.half;
                const glm::vec3 half(glm::dot(ax, h), glm::dot(ay, h), glm::dot(az, h));
                const auto flags = uint8_t((obj.rests ? ACTIVE_RESTS : 0u) | (obj.caster ? ACTIVE_CASTER : 0u) |
                                           (obj.receiver ? ACTIVE_RECEIVER : 0u) | (obj.shown ? ACTIVE_SHOWN : 0u));
                sunBounds.push_back({at, half, uint32_t(id), flags});
            }
            const auto fit = [&](glm::vec3 center, float radius, bool wide) {
                const float step = 2 * radius / float(table[3]);
                glm::vec3 middle(glm::dot(x, center), glm::dot(y, center), glm::dot(toSun, center));
                const auto texel = glm::round(middle / step);
                auto place = texel * step;
                if (options.groupSunTexels && !wide && pageSize >= 512) {
                    // The slice already has a 2% margin. The maximum shift per axis,
                    // 9/504 or 17/1016 of the radius, fits within 1 - 1/1.02. Keep
                    // the texel size and the guard. Fit depth around the shifted column.
                    const float stride = pageSize == 512 ? 9.f : 17.f;
                    place = glm::round(texel / stride) * stride * step;
                    middle = place;
                }
                const float column = radius + float(GUARD + 1) * step;
                const auto foot = x * place.x + y * place.y + toSun * place.z, spread = column * (ax + ay);
                // Every caster in the column toward the sun, including those outside the view,
                // and every receiver in the column away from it, so no receiver inside the
                // square leaves the cascade by depth.
                float top = radius, low = radius;
                for (const auto& s : sunBounds) {
                    // A wide map asks for what rests, seen or not, so that turning or a body changes nothing.
                    const bool caster = (s.flags & ACTIVE_CASTER) && ((s.flags & ACTIVE_RESTS) || !wide);
                    const bool receiver =
                        wide ? ((s.flags & (ACTIVE_SHOWN | ACTIVE_RESTS)) == (ACTIVE_SHOWN | ACTIVE_RESTS))
                             : ((s.flags & ACTIVE_RECEIVER) != 0);
                    if (!caster && !receiver)
                        continue;
                    if (std::abs(s.at.x - middle.x) > s.half.x + radius + step ||
                        std::abs(s.at.y - middle.y) > s.half.y + radius + step)
                        continue;
                    float over = s.at.z + s.half.z - middle.z, under = middle.z - (s.at.z - s.half.z);
                    if (!(caster && over > top) && !(receiver && under > low))
                        continue;
                    if ((std::abs(s.at.x - middle.x) + s.half.x > column ||
                         std::abs(s.at.y - middle.y) + s.half.y > column) &&
                        !coarse(scene, scene.draws[s.id], objects[s.id])) {
                        const auto& obj = objects[s.id];
                        // Land goes on for kilometres outside the column. Each pair of faces of a box ends every
                        // line along the sun, so the nearest end over the column holds for what is in it.
                        const auto from = obj.bounds.center - foot, reach = obj.bounds.half + spread;
                        for (int axis = 0; axis < 3; ++axis)
                            if (az[axis] > 1.e-6f) {
                                const float along = toSun[axis] < 0 ? -from[axis] : from[axis];
                                over = std::min(over, (reach[axis] + along) / az[axis]);
                                under = std::min(under, (reach[axis] - along) / az[axis]);
                            }
                    }
                    if (caster)
                        top = std::max(top, over);
                    if (receiver)
                        low = std::max(low, under);
                }
                // A quarter of the span spare on each side keeps every bound clear of the
                // depth blend band. Powers of two, so a moving caster rarely rescales depth.
                const float spare = .25f * (top + low + 2 * step);
                const auto quantize = [&](float reach) {
                    return radius * std::exp2(std::ceil(std::log2((reach + step + spare) / radius)));
                };
                const float above = quantize(top), below = quantize(low);
                if (!std::isfinite(above) || !std::isfinite(below))
                    throw std::invalid_argument("Non-finite sun caster bounds");
                return fitted(place, toSun, radius, above, below);
            };
            float from = camera->nearClip;
            for (uint32_t i = 0; i < faces; ++i) {
                const auto slice = sunSlice(*camera, from, ends[i]);
                projections[i] = fit(slice.center, slice.radius * 1.02f, false);
                from = ends[i];
            }
            select(*camera, toSun, options.sunDistance, readers, {projections.data(), faces});
            for (uint32_t map = 0; options.sunReach > 0 && map < WIDE_MAPS; ++map) {
                const auto key = (offscreen ? OFFSCREEN : 0) | ((uint64_t(viewId & 0x3fff) + 1) << 48) |
                                 (uint64_t(SUN + 1) << 32) | (uint64_t(faces) << 24);
                const auto last = std::ranges::find_if(slots, [&](const Slot& slot) { return slot.key == key && slot.wide; });
                const float reach = map ? options.sunReach : std::sqrt(options.sunDistance * options.sunReach), radius = reach * WIDE;
                // Whole texels, so that a caster keeps its edge from one place of the map to the next.
                const float step = 2 * radius / float(table[3]) * float(std::max(1u, table[3] / 16));
                glm::vec3 center(0);
                for (const auto& axis : {x, y, toSun}) {
                    const float eye = glm::dot(axis, camera->eye) / step;
                    const float old = last == slots.end() ? eye : std::round(glm::dot(axis, last->center) / step);
                    center += axis * ((last != slots.end() && std::abs(eye - old) <= .75f ? old : std::round(eye)) * step);
                }
                projections[faces] = fit(center, radius, true);
                projections[faces++].center = center;
            }
        } else {
            float radius = extent;
            for (const auto& obj : objects)
                if (obj.caster || obj.receiver)
                    radius = std::max(radius, glm::length(glm::abs(obj.bounds.center - focus) + obj.bounds.half));
            // A covering root also sees off-screen casters. Grow by a power of
            // two so small bound changes do not continually rescale the map.
            if (radius > extent)
                radius = extent * std::exp2(std::ceil(std::log2(radius / extent)));
            for (uint32_t i = 0; i < options.cascades; ++i) {
                const auto half = std::ldexp(radius, -int(options.cascades - 1 - i));
                projections[i] = sun(focus, toSun, half * 1.02f, radius * 1.02f, table[3]);
            }
        }
        source(SUN, DIRECTIONAL, {projections.data(), faces}, options.allPages, -1.f, options, 0,
               options.sunDistance > 0 ? uint64_t(viewId & 0x3fff) + 1 : 0);
        // Keep the receiver interpolation identical for fine controls,
        // under pressure and when the requested pages all fit.
        const auto sunWords = table[4];
        table[sunWords + 3] = options.refineDirectional ? 1u : 0u;
        if (options.sunDistance > 0) {
            const glm::vec4 plane(camera->forward, -glm::dot(camera->forward, camera->eye));
            table[sunWords + 4] = options.sunReach > 0 ? 1 + WIDE_MAPS : 1;
            table[sunWords + 5] = std::bit_cast<uint32_t>(options.sunDistance * (1 - FADE));
            table[sunWords + 6] = std::bit_cast<uint32_t>(options.sunDistance);
            table[sunWords + 7] = std::bit_cast<uint32_t>(TEXEL_BIAS);
            std::memcpy(table.data() + sunWords + 8, &plane, sizeof plane);
        }
    }
    if (!drawSun)
        nextFace = options.cascades + (options.sunReach > 0 ? WIDE_MAPS : 0u);
    if (options.point) {
        if (!finite(point))
            throw std::invalid_argument("Invalid point shadow source");
        source(POINT, CUBE, cube(point), options.allPages, options.pointRadius, options);
    }
    for (size_t i = 0; i < options.lights.size(); ++i) {
        const auto id = options.lights[i];
        const auto n = options.localDivisions.empty() ? 0u : options.localDivisions[i];
        const auto& light = sources[id];
        if (cubeRequired(light))
            source(id, CUBE, cube(light.position), options.allPages, light.radius, options, n);
        else {
            const auto proj = local(light.position, glm::normalize(light.direction), std::tan(light.outer));
            source(id, SPOT, {&proj, 1}, options.allPages, light.radius, options, n);
        }
    }
    if (table.size() > MAX_BYTES / 4)
        throw std::length_error("Shadow table budget exhausted");
    if (options.allPages)
        demand.clear();
    else if (options.refineDirectional && options.directional && pending.size() > count)
        refineSun(options.cascades, states, instances);
}
inline void Set::guards(uint32_t endOfSources) {
    using namespace detail;
    // A fully demoted cube has the same face transition as a root-only
    // request. Any resident detail requires the narrower, guard-safe band.
    for (uint32_t base = HEADER + table[6]; base < endOfSources;) {
        table[base + 2] = 1;
        const auto end = base + SOURCE + table[base + 1] * table[7];
        for (auto face = base + SOURCE; face < end; face += table[7])
            for (auto cell = face + FACE; cell < face + table[7]; ++cell)
                if (table[cell])
                    table[base + 2] = std::max(table[base + 2], table[face + 19]);
        base = end;
    }
}
} // namespace engine::render::shadows
