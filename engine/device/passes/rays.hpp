// SPDX-License-Identifier: MIT
#pragma once

#include "../ray-shadows.hpp"
#include "../rhi/types.hpp"
#include "../../render/lobes.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <optional>
#include <string_view>
#include <type_traits>
#include <vector>

namespace engine::gpu::passes::rays {

// Full camera transport is independent of the optional shadow queries of
// the raster camera. Never silently downgrade a required transport.
enum class Route { raster, queries, refused };
[[nodiscard]] constexpr Route select(Tracing request, bool supported) {
    if (request == Tracing::raster)
        return Route::raster;
    if (supported)
        return Route::queries;
    return request == Tracing::required ? Route::refused : Route::raster;
}

[[nodiscard]] inline bool transport(Tracing request, const char* obstacle) {
    const auto route = select(request, obstacle == nullptr);
    if (route == Route::refused)
        throw std::runtime_error(obstacle);
    return route == Route::queries;
}

inline void browser(Tracing request) {
    if (select(request, false) == Route::refused)
        throw std::invalid_argument("Inline ray queries are unavailable on WebGPU");
}

// Incremental shadows admit one oversized mesh so the queue can progress.
// Native memory limits can still refuse the entire request.
inline constexpr std::uint64_t triangleBudget = 500'000;
[[nodiscard]] constexpr bool admit(std::uint64_t used, std::uint64_t triangles) {
    return !used || (used < triangleBudget && triangles <= triangleBudget - used);
}

// The memory of the card, as far as an adapter knows it. Trees leave half of it to the game.
struct Card {
    std::optional<std::uint64_t> free; // Bytes that the driver says are free now.
    std::uint64_t all = 0;             // Where it does not tell: those of the whole card, or none when that is unknown too,
    std::uint64_t held = 0;            // and what rays have of them already.

    [[nodiscard]] constexpr bool room(std::uint64_t bytes) const {
        if (free)
            return bytes <= *free / 2;
        return !all || (held <= all / 2 && bytes <= all / 2 - held);
    }
};
// What the trees that a view misses will take, before anybody asks the card for it. They have `missing` triangles, and
// memory for `whole` of them. A finished triangle takes about 64 bytes. A new one takes 160 more, for its build and until a
// card has packed it. This shrinks faster than half of what is free as trees arrive, so a scene that fits at first fits to
// the end.
[[nodiscard]] constexpr std::uint64_t coming(std::uint64_t missing, std::uint64_t whole) {
    return 64 * whole + 160 * std::min(missing, triangleBudget);
}

// Shader and acceleration structure addresses are device addresses, not
// offsets from the allocation. Align the first byte before checking space.
[[nodiscard]] inline std::uint64_t bind(std::uint64_t address, std::uint64_t capacity,
                                        std::uint64_t bytes, std::uint64_t alignment) {
    if (!address || !std::has_single_bit(alignment))
        throw std::invalid_argument("Invalid ray buffer address or alignment");
    const auto skip = (0ull - address) & (alignment - 1);
    if (!rhi::ByteRange{skip, bytes}.fits(capacity) || skip + bytes - 1 > UINT64_MAX - address)
        throw std::invalid_argument("Ray buffer range exceeds the bound allocation");
    return address + skip;
}

// A mesh batch can warm the shadow cache without producing a queryable
// scene. Otherwise every mesh build or refit also changes the top level,
// even if no instance bytes changed. Transform-only changes start there.
enum class Reader : std::uint8_t { none, compute, fragment, anyShader };
enum class Dependency { previousUse, meshesToScene, sceneToQueries };

class Builds {
  public:
    Builds() = default;
    Builds(std::size_t count, bool changed, Reader reader) : consumer(reader) {
        if (count > UINT32_MAX || reader > Reader::anyShader || (reader == Reader::none && changed))
            throw std::invalid_argument("Invalid ray hierarchy build batch");
        meshes = std::uint32_t(count);
        scene = reader != Reader::none && (meshes || changed);
    }

    [[nodiscard]] bool rebuildsScene() const { return scene; }
    [[nodiscard]] bool pending() const { return meshes || scene; }
    [[nodiscard]] std::uint64_t size() const { return std::uint64_t(meshes) + scene; }

    // The meshes may run together on disjoint scratch. Only after the
    // join can the top level read them and reuse that same memory.
    template<class Order, class Bottom, class Top>
    void record(Order order, Bottom bottom, Top top) const {
        if (!pending())
            return;
        order(Dependency::previousUse, consumer);
        if (meshes)
            bottom(meshes);
        if (!scene)
            return;
        if (meshes)
            order(Dependency::meshesToScene, consumer);
        top();
        order(Dependency::sceneToQueries, consumer);
    }

  private:
    Reader consumer = Reader::none;
    std::uint32_t meshes = 0;
    bool scene = false;
};

// Scratch for independent bottom-level builds cannot overlap. The top-level
// build may start at zero only after a build-to-build visibility barrier.
class Scratch {
  public:
    explicit Scratch(std::uint64_t alignment) : mask(alignment - 1) {
        if (!std::has_single_bit(alignment))
            throw std::invalid_argument("Invalid ray scratch alignment");
    }
    [[nodiscard]] std::optional<std::uint64_t> place(std::uint64_t bytes, bool top = false) {
        if (sealed)
            throw std::logic_error("Cannot append ray builds after the top level");
        if (!top && end > UINT64_MAX - mask)
            return {};
        const auto offset = top ? 0 : (end + mask) & ~mask;
        if (bytes > UINT64_MAX - offset)
            return {};
        end = std::max(end, offset + bytes);
        sealed = top;
        return offset;
    }
    [[nodiscard]] std::uint64_t peak() const { return end; }

  private:
    std::uint64_t mask, end = 0;
    bool sealed = false;
};

// Both native instance layouts take three rows of the affine transform.
// Preserve a pending change across retries, even when writing identical
// bytes the second time. Masked Vulkan instances use an identity transform.
inline bool transform(float (&target)[3][4], const glm::mat4& world, bool dirty = false) {
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 4; ++column) {
            const auto value = world[column][row];
            dirty |= target[row][column] != value;
            target[row][column] = value;
        }
    return dirty;
}

// A transform that flattens a draw has no inverse. A ray cannot enter the space of its triangles.
[[nodiscard]] inline bool traceable(float determinant) { return std::isfinite(determinant) && determinant != 0; }

// Who throws the ray shadow of a visible caster. Light goes through a draw that nobody holds. The shadow maps keep
// one that has another shape on screen than in Scene::indices, or that no ray can enter.
enum class Holder : std::uint8_t { none, maps, rays };
struct Caster {
    Holder holder = Holder::none;
    bool cut = false;      // Every hit needs the alpha test of its material.
    bool mirrored = false; // Its transform turns the order of the corners around.
};
struct CasterFacts {
    bool lobes = false;    // The view draws Quality::lobes.
    bool solid = false;    // The host program of the draw neither cuts holes nor moves vertices.
    bool streamed = false; // The finest clusters of its mesh come in during play.
};
[[nodiscard]] inline Caster caster(const render::Material& material, const render::Instance& instance, CasterFacts facts) {
    const bool host = material.shader >= 0;
    // As lobeShadowCut in mesh.slang.
    if (!host && facts.lobes && render::lobes::shadowStrength(material.lobes.transmission, instance.surface.y) == 0)
        return {};
    const bool cut = material.cutoff > 0 && instance.surface.w > 0;
    if (!host && cut && instance.surface.w > instance.base.a) // No texel can pass the test.
        return {};
    // Only the shader itself knows where it moves a corner or cuts a hole.
    if ((host && (instance.surface.w > 0 || !facts.solid)) || facts.streamed)
        return {.holder = Holder::maps};
    const float determinant = glm::determinant(glm::mat3(instance.world));
    if (!traceable(determinant))
        return {.holder = Holder::maps};
    return {.holder = Holder::rays, .cut = cut, .mirrored = determinant < 0};
}

// Compare fully populated native instance records, including masks and
// acceleration addresses. A refit can change bounds at an unchanged address.
template<class Record>
[[nodiscard]] bool rebuild(bool invalid, const std::vector<Record>& current, const std::vector<Record>& previous) {
    static_assert(std::is_trivially_copyable_v<Record>);
    return invalid || current.size() != previous.size() ||
           (!current.empty() && std::memcmp(current.data(), previous.data(), current.size() * sizeof(Record)) != 0);
}

inline constexpr std::string_view noDevice = "This graphics card cannot trace rays";
inline constexpr std::string_view noBrowser = "A browser cannot trace rays yet";
inline constexpr std::string_view noPages = "Rays need shadow pages. Set Quality::sunCascades or Quality::shadowPages";
inline constexpr std::string_view noProgram = "Rays need the centre filter. Turn off Quality::directionalRefinement";
inline constexpr std::string_view noLight = "This view has no shadow that rays could draw";
inline constexpr const char* noMemory = "The graphics card has too little free memory for rays";
inline constexpr std::string_view noBinding = "The picture is too large for the buffers that rays may bind";
inline constexpr std::string_view noCaster = "No object in this scene casts a shadow that rays can draw";
inline constexpr std::string_view building = "The trees of the scene are being built";

// What a view needs before rays draw its shadows. An adapter that stops early leaves the rest as it is.
struct Needs {
    bool device = true;  // The card, its driver and this build have ray queries.
    bool pages = true;   // The pipeline has shadow pages.
    bool program = true; // Its camera programs read what the rays wrote.
    bool light = true;   // detail::raysShown found a light.
    bool memory = true;  // Nothing was refused, or the pause after that is over.
    bool binding = true; // layout() found room.
    bool caster = true;  // An object is there for rays to hit.
    bool built = true;   // So are the trees of all of them.
    std::string_view limit{}; // What a device lacks for the only casters, in its own words. Vulkan has such limits.
};

// Why rays do not draw. The first that applies counts, in the same order on every API: what no frame changes, then what
// the view asks for, then what passes with time.
[[nodiscard]] constexpr std::string_view obstacle(const Needs& view) {
    return !view.device    ? noDevice
           : !view.pages   ? noPages
           : !view.program ? noProgram
           : !view.light   ? noLight
           : !view.memory  ? std::string_view(noMemory)
           : !view.binding ? noBinding
           : !view.caster  ? (view.limit.empty() ? noCaster : view.limit)
           : !view.built   ? building
                           : std::string_view{};
}

// Scene construction can proceed while shadow maps are still active.
// Report a query only when at least one selected light survives filtering.
[[nodiscard]] inline RayShadowState shadows(bool requested, std::string_view obstacle, bool sun, unsigned lamps) {
    if (!requested)
        return {};
    if (!obstacle.empty())
        return {.reason = obstacle};
    if (!sun && !lamps)
        return {.reason = noLight};
    return {.drawn = true, .lamps = lamps};
}

// Both techniques write the same camera words. Wait for actual light
// selection, since a candidate lamp may turn out to miss this view.
[[nodiscard]] inline bool contact(bool requested, const RayShadowState& selected) {
    return requested && !selected.drawn;
}

// Copy camera depth to scratch, run primary and edge queries, then filter
// the shadow words for the raster camera. Only queries need alpha cutouts.
enum class Kernel { depth, first, edge, smooth };
inline constexpr std::array order{Kernel::depth, Kernel::first, Kernel::edge, Kernel::smooth};

[[nodiscard]] constexpr const char* program(Kernel kernel, unsigned samples, bool cuts = false) {
    switch (kernel) {
    case Kernel::depth: return samples == 4 ? "ray-depth4" : "ray-depth";
    case Kernel::first: return cuts ? "ray-first-cut" : "ray-first";
    case Kernel::edge: return cuts ? "ray-edge-cut" : "ray-edge";
    case Kernel::smooth: return "ray-smooth";
    }
    throw std::invalid_argument("Unknown ray shadow program");
}

struct Step {
    Kernel kernel;
    bool cutouts;
    [[nodiscard]] bool final() const { return kernel == order.back(); }
};

struct Shadows {
    rhi::ByteRange coverage;
    std::uint64_t scratch;
    rhi::Extent groups;
    unsigned samples;

    void check(unsigned depthSamples, std::uint64_t workBytes, std::uint64_t lightBytes) const {
        if (depthSamples != samples || !scratch || scratch > workBytes || !coverage.fits(lightBytes))
            throw std::invalid_argument("Ray shadow depth, scratch or light storage does not match the view");
    }

    template<class Emit>
    void record(bool cuts, Emit&& emit) const {
        for (auto k : order)
            emit(Step{k, cuts && (k == Kernel::first || k == Kernel::edge)}, groups);
    }
};

// One packed coverage word and one intermediate edge word per pixel. Two
// samples and depth consume three more words in a separate scratch buffer.
[[nodiscard]] inline std::optional<Shadows> layout(unsigned width, unsigned height, unsigned samples,
                                                    std::uint64_t firstByte, std::uint64_t limit) {
    if ((samples != 1 && samples != 4) || !width || !height || width > 8u * 65535 || height > 8u * 65535 || firstByte % 4)
        return {};
    const auto pixels = std::uint64_t(width) * height;
    const rhi::ByteRange coverage{firstByte, 8 * pixels};
    const auto scratch = 12 * pixels;
    if (!coverage.fits(limit) || scratch > limit || pixels > UINT32_MAX / 3 ||
        (firstByte + coverage.size) / 4 > UINT32_MAX)
        return {};
    return Shadows{coverage, scratch, {(width + 7) / 8, (height + 7) / 8}, samples};
}

} // namespace engine::gpu::passes::rays
