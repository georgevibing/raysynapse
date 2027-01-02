// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/scene.hpp"
#include "../camera-names.hpp"
#include "material.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Every program that draws the scene or its shadows: the set that a pipeline needs, the shader files and the fixed state. A
// backend creates one API object for each entry. All rules for names and states are here, with one exception: Vulkan
// rejects equal depths in a shadow page, see state().
namespace raysynapse::gpu {
struct Quality;
namespace passes::programs {
using rhi::Look;

// The material that a program shades. `shader` is an index into Quality::shaders, and -1 is the stock material.
enum class Lobes : std::uint8_t { none, separate, packed }; // Quality::lobes, and how their maps are bound.
struct Surface {
    int shader = -1;
    Lobes lobes = Lobes::none;
    bool operator==(const Surface&) const = default;
    // The surface of a run of draws. `maps`: how the scene binds its lobe maps.
    [[nodiscard]] static Surface of(const material::Program& run, Lobes maps = Lobes::separate) {
        return {run.host, run.lobed ? maps : Lobes::none};
    }
};
// Source of the vertices: vertex streams, or the collected clusters, which the program reads itself. `clusterLayer` also
// gives each cluster a colour, for PictureLayer::clusters.
enum class Corners : std::uint8_t { list, clusters, clusterLayer };
// Properties that change per frame. If a program lacks a property, the version without it draws.
struct Version {
    bool points = false; // The light points contain the probe lighting.
    bool bare = false;   // Without shadows from other lights than the sun, and without body shading.
    bool plain = false;  // A host shader without reflections.
    bool scaled = false; // For an upscaler: finer mip levels, and blended surfaces write its masks.
    Corners corners = Corners::list;
    bool operator==(const Version&) const = default;
};

// Fixed-function state, independent of the API.
enum class Test : std::uint8_t { nearer, same, always }; // `nearer` also passes equal depths.
enum class Blend : std::uint8_t {
    off,
    over,   // By the alpha of the surface.
    bands,  // Replaces the colour. Alpha accumulates as with `over`.
    forget, // Clears the colour and keeps the alpha, which drops the temporal history behind the surface.
    count,  // Adds one.
    most    // Maximum of each channel.
};
enum class Channels : std::uint8_t { none, red, redGreen, all };
enum class Colour : std::uint8_t { light, surface, mask }; // Half floats, 8 bits a channel, and two channels of 8 bits.
struct Target {
    Colour colour = Colour::light;
    Blend blend = Blend::off;
    Channels writes = Channels::all;
    bool operator==(const Target&) const = default;
};
struct State {
    Test test = Test::nearer;
    bool writesDepth = true;
    bool reversed = false; // The larger depth is nearer.
    bool marks = false;    // The depth has a stencil, written with the reference value of the draw.
    unsigned samples = 1, mask = ~0u;
    bool each = false; // Shades each sample separately. Some APIs derive it from the program.
    std::array<Target, 4> colours{};
    unsigned targets = 0;
    // Vertex streams beside the mesh, in this order. None with Corners::clusters. Direct3D 12 always binds the numbers.
    bool numbers = false, baked = false, widths = false;
    bool emits = false; // A blended surface: its emission does not fade with its alpha.
    bool operator==(const State&) const = default;
};
struct Program {
    Look look{};
    Surface surface{};
    Version version{};
    std::string vertex, pixel; // File names without extension. Without a pixel program only depth is written.
    State state{};
    unsigned parts = 0; // Features compiled into a camera program, see parts(). Zero for a shadow.
};

// How a backend provides Version::points: not at all, as a separate file for a sun without other shadows, or as every full
// program without the probe lookup. See parts().
enum class Points : std::uint8_t { none, file, parts };
// Differences between the backends, by name. Each concerns shader files, or a state that an API requires or benefits from.
struct Traits {
    bool shorter = false;       // Shorter programs exist as separate files: `bare`, `plain` and the records.
    bool litVertices = false;   // Quality::photometric has separate vertex programs for the camera.
    bool layerVertices = false; // Separate vertex program for Corners::clusterLayer.
    bool packs = false;         // Lobe maps can share images, with separate programs.
    bool matches = false;       // After a depth prepass a surface draws only at equal depth.
    Points points = Points::none;
    bool solidPages = false;    // Solid surfaces have a separate program for the shadow pages.
    bool positions = false;     // That program reads positions only and is a file of its own.
    bool inside = false;        // The depth prepass runs inside the camera pass, so its programs declare the
                                // colour targets of that pass without writing them.
    bool cutsOnce = false;      // With multisampling, a cut-out writes depth in its colour pass.
    bool wholeAir = false;      // One camera program for every kind of air, selected by a constant. See parts().
    bool setsDepth = false;     // Depth writes are dynamic state, so a whole program also draws after its own depth prepass.
    bool holes = false;         // A host shader that discards can have a depth prepass too.
    bool lobedEmitters = false; // Look::emitter supports lobes. Otherwise the program without lobes draws it.
    bool splitBlend = false;    // All targets of a pass share one blend state, so a blended surface draws to one target at a time.
    bool thinScaled = false;    // Look::thin for an upscaler.
};
struct Settings {
    const Quality& quality;
    Traits traits{};
    bool depth = false;    // Solid surfaces can have a depth prepass.
    bool traced = false;   // The camera program traces rays, and no view of the light is drawn.
    bool rays = false;     // Quality::rayShadows, on a device that supports it.
    bool thin = false;     // The scene has Scene::thin.
    bool clusters = false; // Quality::virtualGeometry, on a device that supports it.
    bool marks = false;    // This set of programs also draws the shapes of Quality::outlineSamples.
};

// Names of the shader files.
class Names {
    const Settings& of;
    std::string light, physical, pass;
    detail::CameraVariant camera;
    bool plain = false;
    [[nodiscard]] std::string shades(Look look, Surface surface, Version version) const; // pixel() without the extension.

  public:
    explicit Names(const Settings& settings);
    // Programs for the air of the open sky, with or without weather.
    [[nodiscard]] static const char* air(const Quality& quality);
    [[nodiscard]] static constexpr bool blends(Look look) { return look == Look::blended || look == Look::emitter || look == Look::coverage; }
    // Whether a program reads ray-traced shadows, by its name.
    [[nodiscard]] bool readsRays(std::string_view name) const { return camera.rays && name.starts_with(std::string(camera.air) + "rays-"); }
    // Unused reflections and the second probe atlas still affect the compiled code of a host shader. A pipeline that can do
    // without them gets a program without them, in addition or instead.
    [[nodiscard]] bool plainBeside() const;
    [[nodiscard]] const std::string& host(Surface surface) const;
    [[nodiscard]] std::string stem(Surface surface) const; // Prefix of the program names of a host shader.
    // `moves`: the host shader has its own vertex programs.
    [[nodiscard]] std::string vertex(Look look, Surface surface, Corners corners, bool moves) const;
    [[nodiscard]] std::string pixel(Look look, Surface surface, Version version) const; // Empty for a look without one.
};
[[nodiscard]] State state(const Settings& of, Look look, Surface surface, Version version);
// The features of detail::CameraPart in a camera program, for a backend that compiles out what a frame does not need.
[[nodiscard]] unsigned parts(const Quality& quality, Version version);

// The complete list, in the order in which WebGPU should request the programs. `staged(name)` tells whether the build
// produced a program, or a note about a host shader, whose name includes its extension. The rules are in
// ../scene-programs.cpp, because a pass does not include the pipeline.
[[nodiscard]] std::vector<Program> list(const Settings& of, const std::function<bool(const std::string& name)>& staged);

// Files that Quality::virtualGeometry needs for surfaces without a host shader: cluster selection, the occlusion depth and
// the vertex programs that draw clusters. If one of them is missing, nothing draws from clusters.
[[nodiscard]] std::vector<std::string> clusterFiles(const Settings& of);
// The error text when one of these files is missing, with the call that stages it. Otherwise null.
[[nodiscard]] const char* missingClusterFile(const Settings& of, const std::function<bool(const std::string& name)>& staged);
// Files that Quality::occlusionCulling needs: the object test and the occlusion depth.
[[nodiscard]] std::vector<std::string> cullingFiles();
[[nodiscard]] const char* missingCullingFile(const std::function<bool(const std::string& name)>& staged);

// The programs that a backend made from the list, indexed by what they draw. One entry holds all forms of a look of a
// surface: both cull modes, the clusters and the upscaler version, as `Made` defines. A lookup does not allocate.
template <class Made>
class Table {
    static constexpr std::size_t versions = 8, looks = rhi::looks.size();
    std::vector<Made> made;
    std::vector<std::uint32_t> places; // Index in `made` plus one. Zero for none.
    // The three properties that have entries of their own, as bits.
    static unsigned bits(Version v) { return unsigned(v.points) | unsigned(v.bare) << 1 | unsigned(v.plain) << 2; }
    static std::size_t key(Look look, const Surface& s, unsigned version) {
        return ((std::size_t(s.shader + 1) * 3 + std::size_t(s.lobes)) * looks + std::size_t(look)) * versions + version;
    }

  public:
    explicit Table(std::size_t shaders = 0) : places((1 + shaders) * 3 * looks * versions) {}
    Table(const Table&) = delete; // Moving keeps the addresses of the entries.
    Table& operator=(const Table&) = delete;
    Table(Table&&) = default;
    Table& operator=(Table&&) = default;
    // The entry for a program, created on first use. Later calls can move it.
    Made& at(const Program& entry) {
        auto& place = places.at(key(entry.look, entry.surface, bits(entry.version)));
        if (!place) {
            made.emplace_back();
            place = std::uint32_t(made.size());
        }
        return made[place - 1u];
    }
    // Null if the pipeline has no such program or surface.
    [[nodiscard]] const Made* find(Look look, Surface s = {}, Version v = {}) const {
        return stored(key(look, s, bits(v)));
    }
    [[nodiscard]] Made* find(Look look, Surface s = {}, Version v = {}) { return const_cast<Made*>(std::as_const(*this).find(look, s, v)); }
    // The most specific program that can draw the surface: with all requested properties, or as many of them as available.
    // Tries every subset of `v`, because a surface can have a program for one property and none for another. No surface has
    // one with `plain` and another with the other two, so the order between those does not matter.
    [[nodiscard]] const Made* pick(Look look, const Surface& s, Version v) const {
        const auto asked = bits(v);
        for (auto some = asked; some; some = (some - 1) & asked)
            if (const auto* one = stored(key(look, s, some)))
                return one;
        return stored(key(look, s, 0));
    }

  private:
    [[nodiscard]] const Made* stored(std::size_t at) const { return at < places.size() && places[at] ? &made[places[at] - 1u] : nullptr; }
};
} // namespace passes::programs
} // namespace raysynapse::gpu
