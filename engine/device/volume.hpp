#pragma once
// Live fire and smoke in the frame of the Pipeline: the caller's data, the plan of a frame that both backends
// follow, and the constants of volume-step.slang, volume.slang and volume-light.slang. Needs GLM alone.
// Reserve Quality::volumes, stage engine_stage_volumes and call Pipeline::setVolumes each frame. See docs/volumes.md.

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::gpu {
inline constexpr unsigned maxVolumes = 16, maxVolumeSources = 8, maxVolumeSolids = 16, maxVolumeMovers = 16,
                          maxVolumeLamps = 4, maxVolumeSparks = 1024;

// Gas let into a volume along a line with round ends. A burner, a gap between coals, the mouth of a pipe.
// Metres and metres a second in the world. Move it, turn it down to zero and light it again at any time.
struct VolumeSource {
    glm::vec3 a{0}, b{0};             // Ends of the line. Equal ends make a ball.
    float radius = .1f;
    glm::vec3 velocity{0, .7f, 0};
    float strength = 1;               // How much comes, 0 to 4. Zero shuts it.
    float fuel = 1, heat = 1, soot = 0; // What comes, 0 to 1 each. Smoke alone: no fuel, little heat, much soot.
    float breakup = 1;                // 1 splits the flow into jets, as over coals. 0 keeps it even, as from a pipe.
    bool operator==(const VolumeSource&) const = default;
};

enum class VolumeShape : std::uint8_t {
    capsule,  // From a to b with round ends.
    cylinder, // From a to b with flat ends.
    box,      // Centre a, half sizes b, edges rounded by radius, turned by `turn`.
};
// Something that stands in the gas and stops it. The gas does not see anything thinner than a cell.
struct VolumeSolid {
    VolumeShape shape = VolumeShape::capsule;
    glm::vec3 a{0}, b{0};
    float radius = .05f;
    glm::quat turn{1, 0, 0, 0};
    float burn = 0; // How strongly its skin burns, 0 to 4. VolumePattern says where.
    bool operator==(const VolumeSolid&) const = default;
};
// Something that moves through the gas and pushes it along: a limb, a wheel, a falling beam.
struct VolumeMover {
    glm::vec3 a{0}, b{0};
    float radius = .1f;
    glm::vec3 velocity{0}; // Metres a second.
};
// Where the skin of burning solids lets gas out: a picture of one byte a texel, 0 shut and 255 open. It repeats
// every `length` metres along a solid and wraps once around it. Copied when it changes.
struct VolumePattern {
    std::span<const std::uint8_t> texels{};
    unsigned width = 0, height = 0;
    float length = .5f;
};
// Colours of the light, linear. The default is burning soot as a camera shows it: red where it cools, orange, and
// yellow where it is hot.
struct FlameLook {
    glm::vec3 edge{1, .02f, .0005f}, body{1, .10f, .003f}, core{1.3f, .66f, .05f};
    float brightness = 1;                // Radiance of the flame. At 1 a flame a hand thick reaches about 3.
    glm::vec3 base{.10f, .33f, 1};       // The clean flame at the foot, before there is soot.
    float baseStrength = .2f;
    float haze = 1;                      // How far hot air bends the light behind it. 1 is what real air does.
    bool operator==(const FlameLook&) const = default;
};
struct SmokeLook {
    glm::vec3 albedo{.54f};  // Share of the light it scatters. Dark for burning rubber, near 1 for steam.
    float density = 1;       // How much light a metre of it takes.
    float forward = .55f;    // How much of the light goes on ahead, -0.9 to 0.9.
    // How strongly its own flame lights it, times the light of the flame as drawn. Volume::lampScale does the
    // same for the ground. A real fire is far brighter than any screen shows it.
    float firelight = 6;
    bool operator==(const SmokeLook&) const = default;
};

// Glowing sparks and flakes of ash that fly up where fuel comes in, carried by the gas. They go dark, bounce off
// solids and leave the box.
struct VolumeSparks {
    unsigned count = 0;   // In the air at most, up to 1024. Zero for none.
    float size = .0012f;  // Usual radius in metres.
    float life = 1.6f;    // Usual time in the air in seconds.
    float ash = .25f;     // Share that is ash: larger, slower and dark.
    float brightness = 1;
    bool operator==(const VolumeSparks&) const = default;
};

struct Volume {
    // Keeps the gas of a volume while the list around it changes. Zero goes by the place in the list.
    std::uint64_t id = 0;
    // The box the gas lives in, in the world. A moving box keeps its gas in place.
    glm::vec3 lower{-.4f, 0, -.4f}, upper{.4f, 1.6f, .4f};
    // Cells to fill the box with, at most Quality::volumeCells. Zero takes that many. They are cubes, so a
    // smaller box has finer ones.
    unsigned cells = 0;
    // Size of the fire against one in a box 0.8 m wide. Larger fires move more slowly for their size, as real
    // ones do. Zero goes by the box. Set it where the box is wide only to leave room for the smoke.
    float scale = 0;
    std::span<const VolumeSource> sources{};
    std::span<const VolumeSolid> solids{};
    std::span<const VolumeMover> movers{};
    VolumePattern pattern{};
    glm::vec3 wind{0};    // Metres a second. Change it each frame for gusts.
    float rise = 1;       // How strongly heat lifts the gas.
    float cooling = 1;    // How fast heat goes. Higher makes shorter flames.
    float turbulence = 1; // How much the gas is stirred.
    float roll = 1;       // How much the smoke curls over as it climbs.
    float fade = 1;       // How fast smoke thins out.
    bool sharp = true;    // Keeps thin flames sharp. False costs less and is softer.
    // Lamps in the list of Pipeline::setLights that take the brightness of the flame next to them, at most four.
    // They keep their colour. Where no volume draws they also keep the intensity you gave them.
    std::span<const unsigned> lamps{};
    float lampScale = 1;
    FlameLook flame{};
    SmokeLook smoke{};
    VolumeSparks sparks{};
    unsigned seed = 0;
    float rate = 60;     // Steps a second, 15 to 120.
    bool steady = false; // Keep every step while far away or out of sight. False slows it down there.
    bool reset = false;  // Start again with clean air.
};

enum class VolumeTechnique {
    off,     // Nothing draws. VolumeState::reason says why.
    reduced, // The same gas in fewer cells, with fewer steps along a ray.
    full,
};
struct VolumeState {
    VolumeTechnique technique = VolumeTechnique::off;
    std::string_view reason = "Set Quality::volumes above zero"; // Empty with the full technique.
    unsigned volumes = 0;    // In the last view, whether they were in sight or not.
    unsigned drawn = 0;      // In sight.
    unsigned waiting = 0;    // Not lit yet. A browser takes some frames to say whether it has memory for them.
    unsigned hazeWaiting = 0; // Drawn, but without their heat haze yet. A browser says later whether it has memory for that, too.
    unsigned slowed = 0;     // Far away or out of sight, with fewer steps a second.
    unsigned steps = 0;      // Taken for the last frame, all volumes together.
    glm::uvec3 cells{0};     // Of the largest one.
    unsigned layerScale = 1; // Scene pixels across a pixel of the layer the last view drew them in.
    std::uint64_t bytes = 0; // Graphics memory.
};

namespace detail {
inline void need(bool good, const char* what) {
    if (!good)
        throw std::invalid_argument(what);
}
inline bool finite(glm::vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
inline bool within(float v, float low, float high) { return v >= low && v <= high; } // False for NaN.

inline constexpr unsigned volumeAxis = 256; // Cells a side may have.
inline void validateVolumeGrid(unsigned count, unsigned cells) {
    need(count <= maxVolumes, "Quality::volumes takes at most 16 volumes");
    need(!count || (cells >= 4096 && cells <= 1u << 24), "Quality::volumeCells must be 4096 to 16777216");
}
inline void validateVolume(const Volume& v, std::size_t lights) {
    need(finite(v.lower) && finite(v.upper) && glm::all(glm::greaterThan(v.upper - v.lower, glm::vec3(.01f))) &&
             glm::all(glm::lessThan(glm::abs(v.lower), glm::vec3(1e6f))),
         "Volume::upper must lie at least a centimetre above Volume::lower on each axis");
    need(v.cells == 0 || (v.cells >= 512 && v.cells <= 1u << 24), "Volume::cells must be 0, or 512 to 16777216");
    need(v.scale == 0 || within(v.scale, .05f, 1000), "Volume::scale must be 0, or 0.05 to 1000");
    need(v.sources.size() <= maxVolumeSources, "A volume takes at most 8 sources");
    need(v.solids.size() <= maxVolumeSolids, "A volume takes at most 16 solids");
    need(v.movers.size() <= 4096, "A volume looks at no more than 4096 movers");
    need(v.lamps.size() <= maxVolumeLamps, "Volume::lamps takes at most 4 lamps");
    for (const auto& s : v.sources) {
        need(finite(s.a) && finite(s.b) && finite(s.velocity) && within(s.radius, 1e-4f, 1e4f),
             "VolumeSource needs finite places and a radius above zero");
        need(within(s.strength, 0, 4) && within(s.fuel, 0, 1) && within(s.heat, 0, 1.3f) && within(s.soot, 0, 1) && within(s.breakup, 0, 1),
             "VolumeSource takes strength 0 to 4, fuel, soot and breakup 0 to 1 and heat 0 to 1.3");
    }
    for (const auto& s : v.solids) {
        need(finite(s.a) && finite(s.b) && within(s.radius, 0, 1e4f) && within(s.burn, 0, 4),
             "VolumeSolid needs finite places, a radius of at least zero and burn 0 to 4");
        need(s.shape == VolumeShape::box ? glm::all(glm::greaterThan(s.b, glm::vec3(0))) : s.radius > 0,
             "VolumeSolid needs a radius above zero, or for a box half sizes above zero in b");
        need(within(glm::length(s.turn), .99f, 1.01f), "VolumeSolid::turn must be a unit quaternion");
    }
    for (const auto& m : v.movers)
        need(finite(m.a) && finite(m.b) && finite(m.velocity) && within(m.radius, 1e-4f, 1e4f),
             "VolumeMover needs finite places and a radius above zero");
    if (!v.pattern.texels.empty())
        need(v.pattern.width >= 1 && v.pattern.height >= 1 && v.pattern.width <= 512 && v.pattern.height <= 512 &&
                 v.pattern.texels.size() == std::size_t(v.pattern.width) * v.pattern.height && within(v.pattern.length, 1e-3f, 1e4f),
             "VolumePattern needs width times height bytes, at most 512 by 512, and a length above zero");
    need(finite(v.wind) && within(v.rise, 0, 10) && within(v.cooling, 0, 10) && within(v.turbulence, 0, 10) &&
             within(v.roll, 0, 4) && within(v.fade, 0, 20),
         "Volume takes a finite wind, rise, cooling and turbulence 0 to 10, roll 0 to 4 and fade 0 to 20");
    need(within(v.rate, 15, 120), "Volume::rate must be 15 to 120 steps a second");
    for (const auto id : v.lamps)
        need(id < lights, "Volume::lamps names a lamp that Pipeline::setLights does not have. Set the lights first");
    const auto colour = [](glm::vec3 c) { return finite(c) && glm::all(glm::greaterThanEqual(c, glm::vec3(0))); };
    const auto& f = v.flame;
    need(colour(f.edge) && colour(f.body) && colour(f.core) && colour(f.base) && within(f.brightness, 0, 1e7f) &&
             within(f.baseStrength, 0, 100) && within(f.haze, 0, 50) && within(v.lampScale, 0, 1e6f),
         "FlameLook needs colours, brightness and strengths of at least zero, and haze up to 50");
    need(colour(v.smoke.albedo) && glm::all(glm::lessThanEqual(v.smoke.albedo, glm::vec3(1))) && within(v.smoke.density, 0, 100) &&
             within(v.smoke.forward, -.9f, .9f) && within(v.smoke.firelight, 0, 1e6f),
         "SmokeLook needs an albedo of 0 to 1, density 0 to 100, forward -0.9 to 0.9 and firelight of at least zero");
    const auto& s = v.sparks;
    need(s.count <= maxVolumeSparks && within(s.size, 1e-6f, 100) && within(s.life, .05f, 60) && within(s.ash, 0, 1) &&
             within(s.brightness, 0, 1e6f),
         "VolumeSparks takes at most 1024, a size above zero, a life of 0.05 to 60 seconds and a share of ash of 0 to 1");
}

// volume-step.slang, StepFrame.
struct VolumeStep {
    glm::vec4 grid, shift, wind, control, gas, anchor;
    glm::uvec4 counts;
    glm::vec4 pattern, sparks;
    std::array<glm::vec4, 4 * maxVolumeSources> source;
    std::array<glm::vec4, 3 * maxVolumeMovers> mover;
    std::array<glm::vec4, 4 * maxVolumeSolids> solid;
};
static_assert(sizeof(VolumeStep) == 16 * (9 + 32 + 48 + 64));
// volume.slang, VolumeFrame.
struct VolumeView {
    glm::vec4 grid, origin, anchor, time, eye, forward, right, up, depth, screen, options, ambient;
    glm::uvec4 lamps, own;
    glm::vec4 follow;
    std::array<glm::vec4, maxVolumeLamps> beside;
    glm::vec4 sparks;
    glm::vec4 edge, body, core, foot, smoke;
};
static_assert(sizeof(VolumeView) == 16 * 25);

// The cells of a box: cubes, as small as the number allows, in fours along each axis for the groups of the
// shaders and the half-size light.
struct VolumeCells {
    glm::uvec3 count{0};
    float spacing = 0; // Metres.
    float scale = 1;   // Metres of a unit of the solver's own space.
};
inline VolumeCells volumeCells(const Volume& v, unsigned limit) {
    const auto size = v.upper - v.lower;
    const auto most = std::uint64_t(v.cells ? std::min(v.cells, limit) : limit);
    VolumeCells out;
    out.scale = (v.scale > 0 ? v.scale * .8f : std::min(size.x, size.z)) / .8f;
    out.spacing = std::max(std::cbrt(size.x * size.y * size.z / float(most)),
                           std::max(size.x, std::max(size.y, size.z)) / float(volumeAxis));
    for (int tries = 0; tries < 400; ++tries, out.spacing *= 1.01f) {
        for (int i = 0; i < 3; ++i)
            out.count[i] = std::max(8u, 4 * unsigned(std::ceil(size[i] / out.spacing / 4 - 1e-3f)));
        if (std::uint64_t(out.count.x) * out.count.y * out.count.z <= most && glm::all(glm::lessThanEqual(out.count, glm::uvec3(volumeAxis))))
            break;
    }
    return out;
}
// For a device or a level without room: an eighth of the cells, so half on each axis, and no more than 65536.
inline unsigned reducedCells(unsigned cells) { return std::clamp(cells / 8, 4096u, 65536u); }
inline constexpr std::uint64_t volumeSparkBytes = maxVolumeSparks * 48; // Spark in volume-step.slang.
// Textures and buffers of one volume: two of the gas, the velocity and the pressure, the solids, the light at half
// the cells on each axis, and the sparks.
inline std::uint64_t volumeBytes(glm::uvec3 n) {
    const std::uint64_t cells = std::uint64_t(n.x) * n.y * n.z;
    return cells * (2 * 8 + 2 * 8 + 2 * 8 + 8) + cells / 8 * 16 + volumeSparkBytes + 4096;
}

struct VolumeRect {
    glm::ivec2 low{0}, high{0}; // Pixels, high not included.
    [[nodiscard]] bool empty() const { return high.x <= low.x || high.y <= low.y; }
    // The pixels of a layer that is `across` times smaller.
    [[nodiscard]] VolumeRect over(int across) const { return {low / across, (high + across - 1) / across}; }
};
// Join rectangles that overlap, so no pixel is drawn twice.
inline void joinRects(std::vector<VolumeRect>& rects) {
    std::erase_if(rects, [](const VolumeRect& r) { return r.empty(); });
    for (std::size_t i = 0; i < rects.size();) {
        bool joined = false;
        for (std::size_t k = i + 1; k < rects.size(); ++k)
            if (glm::all(glm::lessThan(rects[i].low, rects[k].high)) && glm::all(glm::lessThan(rects[k].low, rects[i].high))) {
                rects[i] = {glm::min(rects[i].low, rects[k].low), glm::max(rects[i].high, rects[k].high)};
                rects.erase(rects.begin() + std::ptrdiff_t(k));
                joined = true;
                break;
            }
        i = joined ? 0 : i + 1;
    }
}
// What a backend does for one volume in one view.
struct VolumeJob {
    unsigned slot = 0;
    glm::uvec3 cells{0};
    bool renew = false;      // The textures are missing or have another size.
    bool voxels = false;     // The solids changed.
    std::span<const VolumeStep> steps{};
    VolumeView view{};
    bool visible = false;
    VolumeRect rect{};       // Scene pixels that its box covers.
    float distance = 0;      // To its middle along the view, as blended surfaces are sorted.
    [[nodiscard]] bool bends() const { return visible && view.up.w > 0; }
};
struct VolumeFrame {
    std::vector<VolumeJob> jobs; // Farthest first.
    unsigned layerScale = 1;
    bool follows = false; // A lamp takes the light of a flame.
    [[nodiscard]] bool any() const { return std::ranges::any_of(jobs, &VolumeJob::visible); }
    // Of the layer that a view with volumes drew them in. Without any, or without the memory, nothing did.
    [[nodiscard]] std::optional<unsigned> drawnScale() const { return jobs.empty() ? std::nullopt : std::optional(layerScale); }
    // The join samples the scene only through heat haze. Include every group on either side of glass.
    [[nodiscard]] bool needsSceneCopy() const { return std::ranges::any_of(jobs, &VolumeJob::bends); }
};
// Blended surfaces and the jobs from `first` on, back to front. Volumes with no surface between them come together.
// `distance` gives the one of a surface, `surfaces` takes a run of `ids` and `volumes` the first and the last job.
template <class Distance, class Surfaces, class Volumes>
void interleave(std::span<const unsigned> ids, const VolumeFrame& frame, std::size_t first, Distance&& distance,
                Surfaces&& surfaces, Volumes&& volumes, std::uint32_t selected = UINT32_MAX) {
    const auto& jobs = frame.jobs;
    static_assert(maxVolumes <= 32);
    if (jobs.size() > maxVolumes)
        throw std::invalid_argument("Too many smoke layers");
    const auto included = [&](std::size_t j) { return (selected & (1u << j)) && jobs[j].visible; };
    std::size_t at = 0;
    for (std::size_t j = first; j < jobs.size();) {
        if (!included(j)) {
            ++j;
            continue;
        }
        std::size_t next = at, end = j + 1;
        while (next < ids.size() && distance(ids[next]) > jobs[j].distance)
            ++next;
        if (next > at)
            surfaces(ids.subspan(at, next - at));
        at = next;
        // Invisible jobs are harmless gaps. A visible job assigned to
        // the other side of the copy must never be drawn in this range.
        while (end < jobs.size() && (!jobs[end].visible ||
               (included(end) && (at == ids.size() || jobs[end].distance >= distance(ids[at])))))
            ++end;
        volumes(j, end);
        j = end;
    }
    if (at < ids.size())
        surfaces(ids.subspan(at));
}

// The volumes of a pipeline between frames. Holds no graphics objects.
class VolumePlan {
  public:
    void reserve(unsigned count, unsigned cells, bool reduced) {
        most = count;
        limit = reduced ? reducedCells(cells) : cells;
        technique = !count ? VolumeTechnique::off : reduced ? VolumeTechnique::reduced : VolumeTechnique::full;
        reason = !count    ? "Set Quality::volumes above zero"
                 : reduced ? "Quality::volumeTechnique asks for the reduced version"
                           : "";
        slots.resize(count);
    }
    [[nodiscard]] unsigned capacity() const { return most; }
    // A device without room makes everything again in fewer cells. Without room for those it draws none.
    void shrink(std::string_view why) {
        technique = technique == VolumeTechnique::full ? VolumeTechnique::reduced : VolumeTechnique::off;
        reason = why;
        limit = reducedCells(limit);
        if (technique == VolumeTechnique::off)
            order.clear();
        lost();
    }
    [[nodiscard]] VolumeState state(unsigned layerScale, std::uint64_t bytes) const {
        VolumeState out{.technique = technique, .reason = reason, .volumes = unsigned(order.size()), .drawn = seen, .slowed = slow,
                        .steps = taken, .layerScale = layerScale, .bytes = bytes};
        for (const auto slot : order) {
            if (late >> slot & 1)
                ++out.waiting, out.steps -= unsigned(slots[slot].steps.size());
            out.hazeWaiting += (cool & ~late) >> slot & 1;
            if (const auto n = slots[slot].count; std::uint64_t(n.x) * n.y * n.z > std::uint64_t(out.cells.x) * out.cells.y * out.cells.z)
                out.cells = n;
        }
        return out;
    }
    [[nodiscard]] bool reduced() const { return technique != VolumeTechnique::full; }
    [[nodiscard]] bool empty() const { return order.empty(); }
    [[nodiscard]] const std::vector<std::uint8_t>& pattern(unsigned slot) const { return slots[slot].texels; }
    [[nodiscard]] glm::uvec2 patternSize(unsigned slot) const { return slots[slot].patternSize; }
    [[nodiscard]] std::uint64_t patternVersion(unsigned slot) const { return slots[slot].patternVersion; }

    // Goes up with every list in which the gas moves on or looks different.
    [[nodiscard]] std::uint64_t version() const { return changes; }
    // Whether a view that drew `last` shows the same again. A step or haze that still waits changes the picture later.
    [[nodiscard]] bool rests(std::uint64_t last) const {
        return last == changes && !cool && std::ranges::all_of(order, [&](unsigned slot) { return slots[slot].steps.empty(); });
    }

    void set(std::span<const Volume> list, double seconds, std::size_t lights) {
        need(list.size() <= most, "Pipeline::setVolumes got more volumes than Quality::volumes reserves");
        need(seconds >= 0 && seconds <= 1e6, "Pipeline::setVolumes needs seconds of at least zero");
        for (std::size_t i = 0; i < list.size(); ++i) {
            validateVolume(list[i], lights);
            for (std::size_t k = 0; list[i].id && k < i; ++k)
                need(list[k].id != list[i].id, "Give every Volume::id once");
        }
        for (auto& s : slots)
            s.used = false;
        const auto before = std::exchange(order, {});
        // Volumes that were here before keep their slot. Then new ones take what is free.
        std::vector<unsigned> chosen(list.size(), most);
        for (std::size_t i = 0; i < list.size(); ++i)
            for (unsigned k = 0; k < most; ++k)
                if (!slots[k].used && slots[k].key == key(list[i], i)) {
                    slots[k].used = true;
                    chosen[i] = k;
                    break;
                }
        for (std::size_t i = 0; i < list.size(); ++i)
            for (unsigned k = 0; chosen[i] == most && k < most; ++k)
                if (!slots[k].used) {
                    slots[k].used = true;
                    slots[k].key = key(list[i], i);
                    slots[k].fresh = true;
                    chosen[i] = k;
                }
        taken = slow = seen = late = cool = 0;
        if (technique == VolumeTechnique::off) // The device had no room.
            return;
        bool moves = seconds > 0 && !list.empty();
        for (std::size_t i = 0; i < list.size(); ++i) {
            auto& s = slots[chosen[i]];
            order.push_back(chosen[i]);
            const auto shown = look(s);
            advance(s, list[i], seconds);
            moves |= !s.steps.empty() || look(s) != shown;
        }
        changes += moves || order != before;
        for (auto& s : slots)
            if (!s.used)
                s.key = 0, s.steps.clear();
    }

    struct Scene {
        glm::mat4 vp{1};       // With the subpixel shift and the depth direction that draws.
        glm::vec3 eye{0};
        glm::vec3 ambient{0};  // Light from everywhere.
        glm::uvec2 size{0};    // Scene pixels.
        float gain = 1;        // Pre-exposure.
        float phase = .5f;     // Where in a step a ray looks, 0 to 1.
        unsigned samples = 1;
        bool orthographic = false, fog = false, haze = true, shown = true;
        unsigned layerScale = 1;
        float stepScale = 1;
    };
    // Lamp is render::lights::Light. Its intensity and place choose what lights the smoke.
    template <class Lamp>
    void frame(VolumeFrame& out, const Scene& scene, std::span<const Lamp> lamps) {
        out.jobs.clear();
        out.layerScale = scene.layerScale;
        out.follows = false;
        seen = late = cool = 0;
        const Rays rays(scene);
        for (const auto slot : order) {
            auto& s = slots[slot];
            VolumeJob job;
            job.slot = slot;
            job.cells = s.count;
            job.renew = s.renew;
            job.voxels = s.voxels;
            job.steps = s.steps;
            const auto low = glm::vec3(s.steps.empty() ? s.lattice : s.next) * s.spacing, high = low + glm::vec3(s.count) * s.spacing;
            job.rect = scene.shown ? rays.cover(low, high, scene.size) : VolumeRect{};
            job.visible = !job.rect.empty();
            const float width = float(std::max(job.rect.high.x - job.rect.low.x, job.rect.high.y - job.rect.low.y));
            s.pixels = std::max(s.pixels, job.visible ? width : 0.f);
            fill(job.view, s, scene, rays, lamps, low);
            job.distance = float(glm::dot(glm::dvec3(.5f * (low + high)) - rays.eye, rays.forward));
            out.follows |= job.view.follow.x > 0;
            seen += job.visible;
            out.jobs.push_back(job);
        }
        std::ranges::stable_sort(out.jobs, [&](const auto& a, const auto& b) { return a.distance > b.distance; });
    }
    // Slots, one bit each, whose cells a browser may still refuse. They take no part in this frame, and their steps stay to do.
    void wait(VolumeFrame& out, std::uint32_t which) {
        late = which;
        std::erase_if(out.jobs, [&](const VolumeJob& job) {
            const bool waits = late >> job.slot & 1;
            seen -= waits && job.visible;
            return waits;
        });
        out.follows = std::ranges::any_of(out.jobs, [](const VolumeJob& job) { return job.view.follow.x > 0; });
    }
    // A browser may still refuse the image that heat bends. What is hot draws without its haze in this frame.
    void waitForHaze(VolumeFrame& out) {
        for (auto& job : out.jobs)
            cool |= unsigned(job.bends()) << job.slot, job.view.up.w = 0;
    }
    // The passes of a frame reached the graphics card, for the slots that took part. `earlier`: those among them whose solids
    // still have their earlier pattern.
    void recorded(std::uint32_t done = ~0u, std::uint32_t earlier = 0) noexcept {
        for (unsigned i = 0; i < slots.size(); ++i) {
            auto& s = slots[i];
            if (!(done >> i & 1) || s.steps.empty())
                continue;
            s.renew = false;
            s.voxels = earlier >> i & 1;
            s.lattice = s.next;
            s.steps.clear();
        }
    }
    // The device discarded its cells. A view can retry the same list before
    // the next setVolumes, including at the reduced allocation limit.
    void lost() {
        ++changes;
        taken = slow = seen = late = cool = 0;
        for (auto index : order) {
            auto& s = slots[index];
            auto v = s.recipe;
            v.sources = std::span(s.sources).first(s.sourceCount);
            v.movers = std::span(s.movers).first(s.moverCount);
            v.solids = s.solids;
            v.pattern.texels = s.texels;
            v.lamps = std::span(s.lamps).first(s.lampCount);
            s.fresh = s.renew = s.voxels = true;
            advance(s, v, 0, true);
        }
    }

  private:
    struct Slot {
        std::uint64_t key = 0, patternVersion = 0;
        bool used = false, fresh = true, renew = true, voxels = true;
        glm::uvec3 count{0};
        float spacing = 0, scale = 1;
        glm::ivec3 lattice{0}, next{0}, first{0}; // The lower corner in cells: of the gas, after `steps`, when it was new.
        double time = 0, owed = 0;       // Seconds of the gas in its own scale, steps not taken yet.
        float step = 0;                  // Time step of the last step, in its own scale.
        float foot = 0;                  // Height of the lowest fire above the box.
        float pixels = -1;               // Largest side on screen since the last call. Below 0: not drawn yet.
        std::vector<VolumeStep> steps;
        // Keep only the selected inputs, never the caller's borrowed spans.
        Volume recipe;
        std::array<VolumeSource, maxVolumeSources> sources;
        std::array<VolumeMover, maxVolumeMovers> movers;
        unsigned sourceCount = 0, moverCount = 0;
        std::vector<VolumeSolid> solids;
        float patternLength = 0;
        std::vector<std::uint8_t> texels;
        glm::uvec2 patternSize{0};
        std::array<unsigned, maxVolumeLamps> lamps{};
        unsigned lampCount = 0;
    };
    static std::uint64_t key(const Volume& v, std::size_t place) { return v.id ? v.id : ~std::uint64_t(place); }
    // What fill() shows of a volume beside its gas, without a step.
    struct Look {
        float scale, step, foot, lampScale;
        FlameLook flame;
        SmokeLook smoke;
        VolumeSparks sparks;
        std::array<unsigned, maxVolumeLamps> lamps;
        unsigned lampCount;
        bool operator==(const Look&) const = default;
    };
    static Look look(const Slot& s) {
        const auto& v = s.recipe;
        return {s.scale, s.step, s.foot, v.lampScale, v.flame, v.smoke, v.sparks, s.lamps, s.lampCount};
    }

    void advance(Slot& s, const Volume& v, double seconds, bool restoring = false) {
        if (!s.steps.empty()) { // The last call was never drawn. Its steps are still to do.
            s.fresh = s.fresh || s.steps.front().control.w > 0;
            s.owed += double(s.steps.size());
            s.time -= double(s.steps.size()) * s.step;
        }
        const auto cells = volumeCells(v, limit);
        const bool again = s.fresh || v.reset || cells.count != s.count || std::abs(cells.spacing - s.spacing) > 1e-4f * cells.spacing;
        const glm::ivec3 lattice(glm::round(v.lower / cells.spacing));
        glm::ivec3 shift = lattice - s.lattice;
        const bool jumped = !again && glm::any(glm::greaterThanEqual(glm::abs(shift), glm::ivec3(cells.count)));
        const bool start = again || jumped;
        s.renew = s.renew || cells.count != s.count;
        if (start) {
            s.first = lattice;
            s.time = 0;
            s.owed = 1; // Something to look at in the first frame.
            shift = glm::ivec3(0);
        }
        const bool changed = s.solids.size() != v.solids.size() || !std::ranges::equal(s.solids, v.solids);
        s.voxels = s.voxels || start || changed || lattice != s.lattice || cells.scale != s.scale || s.patternLength != v.pattern.length;
        if (changed)
            s.solids.assign(v.solids.begin(), v.solids.end());
        s.patternLength = v.pattern.length;
        const glm::uvec2 patternSize(v.pattern.texels.empty() ? 0 : v.pattern.width, v.pattern.texels.empty() ? 0 : v.pattern.height);
        if (patternSize != s.patternSize || !std::ranges::equal(s.texels, v.pattern.texels)) {
            s.texels.assign(v.pattern.texels.begin(), v.pattern.texels.end());
            s.patternSize = patternSize;
            ++s.patternVersion;
            s.voxels = true;
        }
        s.fresh = false;
        s.count = cells.count;
        s.spacing = cells.spacing;
        s.scale = cells.scale;
        s.lampCount = unsigned(v.lamps.size());
        if (!restoring) {
            std::ranges::copy(v.lamps, s.lamps.begin());
            s.recipe = v;
            s.recipe.sources = {};
            s.recipe.solids = {};
            s.recipe.movers = {};
            s.recipe.pattern.texels = {};
            s.recipe.lamps = {};
            s.sourceCount = unsigned(v.sources.size());
            std::ranges::copy(v.sources, s.sources.begin());
        }

        // A fire that is small on screen or out of sight takes fewer steps.
        float share = 1;
        if (!v.steady && s.pixels >= 0)
            share = s.pixels >= 140 ? 1.f : s.pixels >= 40 ? .5f : .25f;
        slow += share < 1;
        s.pixels = -1;
        const double rate = double(v.rate) * share;
        const float root = std::sqrt(s.scale);
        const float dt = std::min(1.f / 20, float(1 / rate) / root);
        s.owed = std::min(s.owed + seconds * rate, 4.);
        const int steps = int(std::floor(s.owed + 1e-3));
        s.owed = std::max(0., s.owed - steps);
        s.steps.clear();

        const auto origin = glm::vec3(lattice) * s.spacing;
        const float h = s.spacing / s.scale;
        const auto place = [&](glm::vec3 p) { return (p - origin) / s.scale; };
        s.foot = 1e9f;
        for (const auto& e : v.sources)
            if (e.strength > 0 && e.fuel > 0)
                s.foot = std::min(s.foot, place(glm::min(e.a, e.b)).y);
        for (const auto& e : v.solids)
            if (e.burn > 0)
                s.foot = std::min(s.foot, place(e.shape == VolumeShape::box ? e.a : glm::min(e.a, e.b)).y);
        if (s.foot > 1e8f)
            s.foot = 0;
        VolumeStep base{};
        base.grid = glm::vec4(glm::vec3(s.count), h);
        base.wind = glm::vec4(v.wind / root, 0);
        base.control = {phase(v.seed), v.sharp ? 1.f : 0.f, v.roll, 0};
        base.gas = {v.rise, v.cooling, v.turbulence, v.fade};
        base.anchor = glm::vec4(glm::vec3(lattice - s.first) * h, .35f); // A third of the last pressure is a good start.
        base.pattern = {std::max(1e-4f, v.pattern.length / s.scale), s.texels.empty() ? 0.f : 1.f, start ? 1.f : 0.f, 0};
        base.sparks = {float(v.sparks.count), v.sparks.size / s.scale, v.sparks.life / root, v.sparks.ash};
        unsigned movers = 0;
        const auto top = origin + glm::vec3(s.count) * s.spacing;
        for (const auto& m : v.movers) {
            if (movers == maxVolumeMovers)
                break;
            const auto room = glm::vec3(m.radius + 2 * s.spacing) + glm::abs(m.velocity) * float(1 / rate);
            if (glm::any(glm::lessThan(glm::max(m.a, m.b) + room, origin)) || glm::any(glm::greaterThan(glm::min(m.a, m.b) - room, top)))
                continue;
            if (!restoring)
                s.movers[movers] = m;
            base.mover[3 * movers] = {place(m.a), m.radius / s.scale};
            base.mover[3 * movers + 1] = {place(m.b), 0};
            base.mover[3 * movers++ + 2] = {m.velocity / root, 0};
        }
        if (!restoring)
            s.moverCount = movers;
        base.counts = {unsigned(v.sources.size()), unsigned(v.solids.size()), movers, unsigned(steps)};
        for (std::size_t i = 0; i < v.sources.size(); ++i) {
            const auto& e = v.sources[i];
            base.source[4 * i] = {place(e.a), e.radius / s.scale};
            base.source[4 * i + 1] = {place(e.b), e.fuel};
            base.source[4 * i + 2] = {e.velocity / root, e.heat};
            base.source[4 * i + 3] = {e.soot, e.strength, e.breakup, 1.7f * float(i)};
        }
        for (std::size_t i = 0; i < v.solids.size(); ++i) {
            const auto& e = v.solids[i];
            const bool box = e.shape == VolumeShape::box;
            base.solid[4 * i] = {place(e.a), e.radius / s.scale};
            base.solid[4 * i + 1] = {box ? e.b / s.scale : place(e.b), float(e.shape)};
            base.solid[4 * i + 2] = {e.turn.x, e.turn.y, e.turn.z, e.turn.w};
            base.solid[4 * i + 3] = {e.burn, 0, 0, 0};
        }
        // While paused, a box or a solid that moves takes its new place with the next step.
        for (int i = 0; i < steps; ++i) {
            auto step = base;
            s.time += dt;
            step.shift = glm::vec4(i ? glm::vec3(0) : glm::vec3(shift), dt);
            step.wind.w = float(s.time);
            step.control.w = start && !i ? 1.f : 0.f;
            s.steps.push_back(step);
        }
        s.step = dt;
        s.next = lattice;
        taken += unsigned(steps);
    }
    static float phase(unsigned seed) {
        std::uint32_t h = seed + 0x9e3779b9u;
        h = (h ^ (h >> 16)) * 0x7feb352du;
        h = (h ^ (h >> 15)) * 0x846ca68bu;
        return float(h >> 8) * (6.283185307f / 16777216.f);
    }

    // The rays of the picture, from the matrix that draws it.
    struct Rays {
        glm::dvec3 middle, right, up, forward; // Through the middle of the picture. A metre of axial depth long.
        glm::dvec3 eye;
        glm::vec4 depth;
        glm::mat4 vp;
        explicit Rays(const Scene& scene) : eye(scene.eye), vp(scene.vp) {
            const auto back = glm::inverse(glm::dmat4(scene.vp));
            const auto at = [&](double x, double y, double z) {
                const auto p = back * glm::dvec4(x, y, z, 1);
                return glm::dvec3(p) / p.w;
            };
            // Depth may run either way, so take the direction that leads away from the eye.
            const auto a = at(0, 0, .25), b = at(0, 0, .75);
            if (scene.orthographic) {
                forward = glm::normalize(glm::dot(a - eye, a - eye) < glm::dot(b - eye, b - eye) ? b - a : a - b);
                const auto onto = [&](glm::dvec3 p) { return p - forward * glm::dot(p - eye, forward); };
                const auto centre = onto(a);
                right = onto(at(1, 0, .25)) - centre;
                up = onto(at(0, 1, .25)) - centre;
                middle = centre - eye;
            } else {
                // The axis is square to the picture: every point of one depth lies on one plane.
                const auto x = at(1, 0, .5) - at(-1, 0, .5), y = at(0, 1, .5) - at(0, -1, .5);
                forward = glm::normalize(glm::cross(x, y));
                const auto c = at(0, 0, .5) - eye;
                if (glm::dot(forward, c) < 0)
                    forward = -forward;
                const double d = glm::dot(c, forward);
                middle = c / d;
                right = (at(1, 0, .5) - at(0, 0, .5)) / d;
                up = (at(0, 1, .5) - at(0, 0, .5)) / d;
            }
            const auto one = glm::dmat4(scene.vp) * glm::dvec4(eye + forward, 1), two = glm::dmat4(scene.vp) * glm::dvec4(eye + 2. * forward, 1);
            depth = glm::vec4(two.z - one.z, 2 * one.z - two.z, two.w - one.w, 2 * one.w - two.w);
        }
        // Pixels that a box covers, a little wide.
        [[nodiscard]] VolumeRect cover(glm::vec3 low, glm::vec3 high, glm::uvec2 size) const {
            glm::vec2 a(1e9f), b(-1e9f);
            unsigned behind = 0;
            for (int k = 0; k < 8; ++k) {
                const glm::vec3 p(k & 1 ? high.x : low.x, k & 2 ? high.y : low.y, k & 4 ? high.z : low.z);
                const auto c = vp * glm::vec4(p, 1);
                if (glm::dot(glm::dvec3(p) - eye, forward) <= .01) {
                    ++behind;
                    continue;
                }
                const glm::vec2 uv(.5f + .5f * c.x / c.w, .5f - .5f * c.y / c.w);
                a = glm::min(a, uv);
                b = glm::max(b, uv);
            }
            if (behind == 8)
                return {};
            if (behind) // The box reaches behind the eye, so it may cover everything.
                return inFront(low, high) ? VolumeRect{{0, 0}, glm::ivec2(size)} : VolumeRect{};
            const auto s = glm::vec2(size);
            const auto from = glm::clamp(a * s - 1.f, glm::vec2(0), s), to = glm::clamp(b * s + 2.f, glm::vec2(0), s);
            return {glm::ivec2(from), glm::ivec2(to)};
        }
        // Whether a box that reaches behind the eye still touches the picture: not all of it outside one side.
        [[nodiscard]] bool inFront(glm::vec3 low, glm::vec3 high) const {
            for (int side = 0; side < 4; ++side) {
                bool all = true;
                for (int k = 0; k < 8 && all; ++k) {
                    const glm::vec3 p(k & 1 ? high.x : low.x, k & 2 ? high.y : low.y, k & 4 ? high.z : low.z);
                    const auto c = vp * glm::vec4(p, 1);
                    all = (side & 1 ? c.w - c[side / 2] : c.w + c[side / 2]) < 0;
                }
                if (all)
                    return false;
            }
            return true;
        }
    };

    template <class Lamp>
    void fill(VolumeView& v, const Slot& s, const Scene& scene, const Rays& rays, std::span<const Lamp> lamps, glm::vec3 low) {
        const auto& look = s.recipe;
        const float h = s.spacing / s.scale;
        const float ahead = float(std::clamp(s.owed, 0., 1.)) * s.step;
        v.grid = glm::vec4(glm::vec3(s.count), h);
        v.origin = glm::vec4(low, s.scale);
        v.anchor = glm::vec4(glm::vec3((s.steps.empty() ? s.lattice : s.next) - s.first) * h, s.foot);
        v.time = {float(s.time) + ahead, ahead, scene.gain, scene.phase};
        // Rays start at the eye. In an orthographic view they start beside it.
        const auto eye = glm::vec3((rays.eye + (scene.orthographic ? rays.middle : glm::dvec3(0)) - glm::dvec3(low)) / double(s.scale));
        const double across = scene.orthographic ? 1 / double(s.scale) : 1.;
        v.eye = glm::vec4(eye, scene.orthographic ? 1.f : 0.f);
        v.forward = glm::vec4(scene.orthographic ? rays.forward : rays.middle, scene.stepScale);
        v.right = glm::vec4(rays.right * across, float(scene.layerScale));
        // Air bends light by 0.00022 of the change of heat along the way. In pixels, for the height of the picture.
        const float focal = scene.orthographic ? 0.f : .5f * float(scene.size.y) / float(glm::length(rays.up));
        v.up = glm::vec4(rays.up * across, scene.haze ? .00022f * look.flame.haze * focal : 0.f);
        v.depth = rays.depth;
        const auto layer = (scene.size + scene.layerScale - 1u) / scene.layerScale;
        v.screen = {float(scene.size.x), float(scene.size.y), float(layer.x), float(layer.y)};
        v.options = {scene.fog ? 1.f : 0.f, float(scene.samples), 0, 0};
        v.edge = glm::vec4(look.flame.edge, look.flame.brightness);
        v.body = glm::vec4(look.flame.body, look.flame.baseStrength);
        v.core = glm::vec4(look.flame.core, 10.5f * look.smoke.density);
        v.foot = glm::vec4(look.flame.base, 0);
        v.smoke = glm::vec4(look.smoke.albedo, look.smoke.forward);
        v.follow = {float(s.lampCount), look.lampScale, look.smoke.firelight, 0};
        v.sparks = {float(look.sparks.count), look.sparks.brightness, .012f / std::sqrt(s.scale), 0}; // About a shutter of 1/80 s.
        const auto end = std::span(s.lamps).first(s.lampCount);
        for (unsigned i = 0; i < s.lampCount; ++i) {
            v.own[int(i)] = s.lamps[i];
            v.beside[i] = glm::vec4(s.lamps[i] < lamps.size() ? (lamps[s.lamps[i]].position - low) / s.scale : glm::vec3(0), 0);
        }
        // The strongest lamps at the middle of the box light the smoke. Its own flame does already.
        const auto half = .5f * glm::vec3(s.count) * s.spacing;
        const auto middle = low + half;
        std::array<std::pair<float, unsigned>, 4> best{};
        unsigned found = 0;
        for (unsigned i = 0; i < lamps.size(); ++i) {
            if (std::ranges::find(end, i) != end.end())
                continue;
            const auto gap = glm::max(glm::abs(lamps[i].position - middle) - half, glm::vec3(0));
            const float away = glm::dot(gap, gap);
            if (lamps[i].range > 0 && away >= lamps[i].range * lamps[i].range)
                continue;
            const auto d = lamps[i].position - middle;
            const float light = glm::dot(lamps[i].intensity, glm::vec3(.2126f, .7152f, .0722f)) / std::max(.25f * glm::dot(half, half), glm::dot(d, d));
            if (light <= 0 || (found == best.size() && light <= best.back().first))
                continue;
            if (found < best.size())
                ++found;
            unsigned at = found - 1;
            for (; at > 0 && best[at - 1].first < light; --at)
                best[at] = best[at - 1];
            best[at] = {light, i};
        }
        for (unsigned i = 0; i < found; ++i)
            v.lamps[int(i)] = best[i].second;
        v.ambient = glm::vec4(scene.ambient, float(found));
    }

    VolumeTechnique technique = VolumeTechnique::off;
    std::string_view reason = "Set Quality::volumes above zero";
    unsigned most = 0, taken = 0, slow = 0, seen = 0;
    std::uint64_t changes = 0; // See version().
    std::uint32_t late = 0, cool = 0; // See wait() and waitForHaze().
    unsigned limit = 0; // Cells of a volume.
    std::vector<Slot> slots;
    std::vector<unsigned> order; // Slots in the order of the caller's list.
};
} // namespace detail
} // namespace engine::gpu
