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

// Every program that draws the scene or its shadows: which ones a pipeline has, the shader files they are made of and
// their fixed state. An adapter turns one entry into an object of its API. The rules for names and states are here, but for
// one: Vulkan leaves equal depths out of a shadow page, see state().
namespace engine::gpu {
struct Quality;
namespace passes::programs {
using rhi::Look;

// The material that a program shades. `shader` counts in Quality::shaders, and -1 is the stock one.
enum class Lobes : std::uint8_t { none, separate, packed }; // Quality::lobes, and how their maps are bound.
struct Surface {
    int shader = -1;
    Lobes lobes = Lobes::none;
    bool operator==(const Surface&) const = default;
    // The surface of a run that a step draws. `maps`: how the scene keeps its lobe maps.
    [[nodiscard]] static Surface of(const material::Program& run, Lobes maps = Lobes::separate) {
        return {run.host, run.lobed ? maps : Lobes::none};
    }
};
// Who finds the corners of a triangle: the vertex streams, or the program itself in the collected clusters. The last one
// also gives each cluster a colour, for PictureLayer::clusters.
enum class Corners : std::uint8_t { list, clusters, clusterLayer };
// What a frame decides beside the look. Without a program for a version, the one without that property draws.
struct Version {
    bool points = false; // The light points hold the light of the probes.
    bool bare = false;   // Only the sun casts a shadow, and no body shades.
    bool plain = false;  // Without reflections, of a host shader.
    bool scaled = false; // For an upscaler: finer mip levels, and blended surfaces write its masks.
    Corners corners = Corners::list;
    bool operator==(const Version&) const = default;
};

// Fixed state, in words that every API has.
enum class Test : std::uint8_t { nearer, same, always }; // `nearer` lets the same depth through.
enum class Blend : std::uint8_t {
    off,
    over,   // By the alpha of the surface.
    bands,  // Replaces the colour. The alpha adds up as with `over`.
    forget, // Clears the colour and keeps the alpha: what lies behind has no history then.
    count,  // Adds one.
    most    // The larger number of each channel stays.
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
    bool marks = false;    // The depth has a stencil, which takes the reference of the draw.
    unsigned samples = 1, mask = ~0u;
    bool each = false; // Shades every sample by itself. An API can also find that in the program.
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
    std::string vertex, pixel; // Names of files without their ending. Without a pixel program only the depth is written.
    State state{};
    unsigned parts = 0; // What a camera program holds, see parts(). Zero for a shadow.
};

// How an adapter has Version::points: not at all, as a file of its own for a sun without other shadows, or as every whole
// program without the search for probes. See parts().
enum class Points : std::uint8_t { none, file, parts };
// What differs between the adapters, by name. Each of these is about files or a state that an API forces or gains from.
struct Traits {
    bool shorter = false;       // Has shorter programs as files of their own: `bare`, `plain` and the records.
    bool litVertices = false;   // The camera has other vertex programs with Quality::photometric.
    bool layerVertices = false; // A vertex program of its own for Corners::clusterLayer.
    bool packs = false;         // Lobe maps can share images, with programs of their own.
    bool matches = false;       // After its own depth a surface draws only where the depth is the same.
    Points points = Points::none;
    bool solidPages = false;    // Solid surfaces have a program of their own for the shadow pages.
    bool positions = false;     // And it reads nothing but positions, in a file of its own.
    bool inside = false;        // The depth goes first inside the pass of the camera, so its programs name the colours of
                                // that pass and write none of them.
    bool cutsOnce = false;      // With samples, a cut-out writes its depth together with its light.
    bool wholeAir = false;      // One camera program for every kind of air, and a number says which. See parts().
    bool setsDepth = false;     // Commands say whether depth is written. So a whole program also draws behind its own depth.
    bool holes = false;         // The depth of a host shader that discards can go first too, with its holes.
    bool lobedEmitters = false; // Look::emitter for lobes too. Elsewhere the program of the shader without them draws it.
    bool splitBlend = false;    // All targets of a pass blend alike, so a blended surface draws one of them at a time.
    bool thinScaled = false;    // Look::thin for an upscaler.
};
struct Settings {
    const Quality& quality;
    Traits traits{};
    bool depth = false;    // The depth of solid surfaces can be drawn first.
    bool traced = false;   // The camera program follows rays and nothing is drawn from the light.
    bool rays = false;     // Quality::rayShadows, on a card that can.
    bool thin = false;     // The scene has Scene::thin.
    bool clusters = false; // Quality::virtualGeometry, where it can run.
    bool marks = false;    // This set of programs also draws the shapes of Quality::outlineSamples.
};

// The names of the shader files.
class Names {
    const Settings& of;
    std::string light, physical, pass;
    detail::CameraVariant camera;
    bool plain = false;
    [[nodiscard]] std::string shades(Look look, Surface surface, Version version) const; // pixel() without the ending.

  public:
    explicit Names(const Settings& settings);
    // The programs that know the air of the open sky, or that and weather.
    [[nodiscard]] static const char* air(const Quality& quality);
    [[nodiscard]] static constexpr bool blends(Look look) { return look == Look::blended || look == Look::emitter || look == Look::coverage; }
    // Whether a program reads ray-traced shadows, by its name.
    [[nodiscard]] bool readsRays(std::string_view name) const { return camera.rays && name.starts_with(std::string(camera.air) + "rays-"); }
    // Unused reflections and the second atlas of the probes still change what a compiler makes of a host shader. A game
    // that can go without them has a program without them, beside the other or in its place.
    [[nodiscard]] bool plainBeside() const;
    [[nodiscard]] const std::string& host(Surface surface) const;
    [[nodiscard]] std::string stem(Surface surface) const; // What the programs of a host shader begin with.
    // `moves`: the host shader has vertex programs of its own.
    [[nodiscard]] std::string vertex(Look look, Surface surface, Corners corners, bool moves) const;
    [[nodiscard]] std::string pixel(Look look, Surface surface, Version version) const; // Empty for a look without one.
};
[[nodiscard]] State state(const Settings& of, Look look, Surface surface, Version version);
// What a camera program holds of detail::CameraPart. An adapter that leaves out what a frame does not need takes it from here.
[[nodiscard]] unsigned parts(const Quality& quality, Version version);

// The whole list, in the order in which a browser shall ask for the programs. `staged(name)` tells whether the build made a
// program, or a note about a host shader, which has its ending in the name. The rules are in ../scene-programs.cpp, because
// a pass does not include the pipeline.
[[nodiscard]] std::vector<Program> list(const Settings& of, const std::function<bool(const std::string& name)>& staged);

// Every file that Quality::virtualGeometry needs for surfaces without a shader of the game: what picks the clusters, the depth
// that hides them, and the vertex programs that draw them. Without one of them nothing draws from clusters.
[[nodiscard]] std::vector<std::string> clusterFiles(const Settings& of);
// The reason for a game when one of these files is missing, with the call that stages it. Otherwise null.
[[nodiscard]] const char* missingClusterFile(const Settings& of, const std::function<bool(const std::string& name)>& staged);
// The same for Quality::occlusionCulling: what tests the objects, and the depth that hides them.
[[nodiscard]] std::vector<std::string> cullingFiles();
[[nodiscard]] const char* missingCullingFile(const std::function<bool(const std::string& name)>& staged);

// What an adapter makes of the list, found by what it draws. One place holds a look of a surface in all its forms: both
// sides, the clusters, and the version for an upscaler. `Made` says how. Looking one up reads one number and allocates nothing.
template <class Made>
class Table {
    static constexpr std::size_t versions = 8, looks = rhi::looks.size();
    std::vector<Made> made;
    std::vector<std::uint16_t> places; // One more than the index in `made`, and zero for none.
    // The three properties that have a place of their own, as bits.
    static unsigned bits(Version v) { return unsigned(v.points) | unsigned(v.bare) << 1 | unsigned(v.plain) << 2; }
    static std::size_t key(Look look, const Surface& s, unsigned version) {
        return ((std::size_t(s.shader + 1) * 3 + std::size_t(s.lobes)) * looks + std::size_t(look)) * versions + version;
    }

  public:
    explicit Table(std::size_t shaders = 0) : places((1 + shaders) * 3 * looks * versions) {}
    Table(const Table&) = delete; // Moving it keeps the address of what is made.
    Table& operator=(const Table&) = delete;
    Table(Table&&) = default;
    Table& operator=(Table&&) = default;
    // The place of an entry, made empty for the first one of it. It may move until the whole list is in.
    Made& at(const Program& entry) {
        auto& place = places.at(key(entry.look, entry.surface, bits(entry.version)));
        if (!place) {
            made.emplace_back();
            place = std::uint16_t(made.size());
        }
        return made[place - 1u];
    }
    // Null without such a program, also for a surface that the pipeline does not have.
    [[nodiscard]] const Made* find(Look look, Surface s = {}, Version v = {}) const {
        return stored(key(look, s, bits(v)));
    }
    [[nodiscard]] Made* find(Look look, Surface s = {}, Version v = {}) { return const_cast<Made*>(std::as_const(*this).find(look, s, v)); }
    // The shortest program that can draw it: the one with all that is asked for, or else with as much of that as there is.
    // A surface can have a program for one property and none for another, so this tries every part of `v`. None has one with
    // `plain` and another with the other two, so the order between those does not matter.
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
} // namespace engine::gpu
