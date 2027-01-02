#pragma once
// Per-frame cloud work of Quality::openSky for a view, planned as a list of passes that every backend executes: see
// sky-graph.hpp. Low clouds use open-sky-cloud-*.slang and high clouds open-sky-high-*.slang. GPU-free. See
// docs/open-sky.md.

#include "fog.hpp"
#include "open-sky-bolt.hpp"
#include "open-sky-cloud-light.hpp"
#include "open-sky-clouds.hpp"
#include "open-sky-high.hpp"
#include "open-sky-optics.hpp"
#include "open-sky-rain.hpp"
#include "sky-graph.hpp"
#include "../render/sky-blend.hpp"
#include <bit>
#include <cmath>

namespace raysynapse::gpu::detail {
// Mirrors CloudLamp in the shaders: light source, maps and sizes of one frame.
struct CloudLamp {
    glm::vec4 toLight{0};              // Unit vector toward the sun or the moon. w: angular radius of its disc.
    glm::vec4 power{0};                // Its illuminance above the atmosphere. w: 1 while the weather changes, then falling to 0.
    std::array<glm::vec4, 3> place{};  // Light volume, one entry per level.
    glm::vec4 block{0};                // Block of the light volume this pass updates. For view rays, z: frames between updates of a ray group.
    glm::vec4 shadow{0};               // Cloud shadow map: offset from wind-advected to map coordinates in kilometres, its width, height of its plane.
    glm::vec4 part{0};                 // First row updated this frame, texels across, map centre in wind-advected coordinates.
    glm::vec4 march{0};                // Maximum step count, step scale, range in kilometres, steps toward the light.
    glm::vec4 trace{0};                // Traced resolution, sample position within the pixel.
    glm::vec4 rebuilt{0};              // Reconstructed resolution, view pixels per reconstructed pixel, rays kept in the history.
    glm::vec4 depth{0};                // Converts the depth buffer value to axial metres.
    std::array<glm::vec4, 6> flash{}; // Active lightning, as FlashPlaces::places in open-sky-bolt.hpp.
    glm::vec4 exposed{1};              // Exposure of this frame relative to the last frames of the view, starting with itself.
};
static_assert(sizeof(CloudLamp) == 304);

// Mirrors HighWork in open-sky-high-picture.slang.
struct HighWork {
    glm::vec4 rows{0};  // First row to update, texels across, row of the result, 1 without low clouds.
    glm::vec4 place{0}; // Cloud shadow map: offset from scene to map coordinates in kilometres, its width, height of its plane.
    glm::vec4 eye{0};   // Map centre in the scene in kilometres. w: exposure of the result relative to the view.
};
static_assert(sizeof(HighWork) == 48);

// Mirrors CloudOver in open-sky-over.slang and open-sky-picture.slang.
struct CloudOver {
    glm::vec4 depth{0}; // As CloudLamp::depth.
    glm::vec4 whole{0}; // xy: exposure of this view relative to the two sky panoramas. z: weight of the second.
    glm::vec4 moved{0}; // Cloud displacement since the last frame in kilometres, x and z. z: as spot.z, for the second image.
    glm::vec4 flash{0}; // Exposed luminance of the current lightning.
    glm::vec4 used{0};  // Texels used by this view: of the high clouds, of the light shafts.
    glm::vec4 rays{0};  // Resolution of the stored rays, and view pixels per ray.
    // xy: offset from a view position to the texel with the ray distances of this frame. z: extinction of the
    // precipitation around the eye per kilometre. w: crossfade weight of the second image.
    glm::vec4 spot{0};
};
static_assert(sizeof(CloudOver) == 112);

// Header of the cloud shadow map without the fields written by the pass. See CLOUD_HEADER in fog.slang.
struct CloudHead {
    glm::vec2 middle{0};            // Centre in scene metres.
    float plane = 0, perMetre = 0;  // Height of its plane, 1 / width.
    glm::vec2 way{0};               // Horizontal offset toward the light in x and z per metre of height.
    std::uint32_t across = 0;
    float sea = 0;                  // Sea level in scene metres.
    glm::vec2 add{0}, unused{0};    // Metres.
    glm::vec2 levels{0};            // Kilometres above sea level.
    std::uint32_t low = 0, end = 0; // low: 1 with low clouds.
    FlashHead flash;                // Current lightning.
};
static_assert(sizeof(CloudHead) == 112);

// Mirrors CloudTurn in open-sky-cloud-head.slang.
struct CloudTurn {
    glm::vec4 share{0}; // x: weight of the second shadow map. y: texels per map.
};

inline constexpr unsigned cloudHeader = 16;      // Elements of 8 bytes before the texels of the shadow map, CLOUD_HEADER in fog.slang.
inline constexpr unsigned cloudShadowSide = 512; // Side length in texels.
inline constexpr std::uint64_t cloudShadowBytes = 8ull * (cloudHeader + cloudShadowSide * cloudShadowSide);

// Converts a depth value drawn with `vp` to axial metres, for standard and reversed depth.
inline glm::vec4 cloudDepth(const glm::mat4& vp, glm::vec3 eye, glm::vec3 forward) {
    const auto at = [&](double metres) { return glm::dmat4(vp) * glm::dvec4(glm::dvec3(eye) + metres * glm::dvec3(forward), 1); };
    const auto one = at(1), two = at(2);
    return glm::vec4(two.z - one.z, 2 * one.z - two.z, two.w - one.w, 2 * one.w - two.w);
}

// Images and buffers. Entries below CLOUD_GIVEN are owned by other passes.
enum CloudItem : std::uint32_t {
    CLOUD_THROUGH, CLOUD_AGAIN, CLOUD_VIEW, CLOUD_HAZE, CLOUD_DEPTH, CLOUD_GIVEN,
    CLOUD_NOTHING = CLOUD_GIVEN, // One zero texel, bound in place of an absent image.
    CLOUD_NOISE, CLOUD_NOISE_WORK, CLOUD_STORMS, CLOUD_STORMS_MORE, CLOUD_HIGH, CLOUD_MAP, CLOUD_SKYLIGHT, CLOUD_SHADOW,
    CLOUD_NEAR, CLOUD_FAR = CLOUD_NEAR + 2, CLOUD_DEPTHS = CLOUD_FAR + 2, // Two of each, see CloudWork::Maps.
    // Shadow and light of the current and the next weather while CLOUD_SHADOW crossfades between them.
    CLOUD_SHADOWS = CLOUD_DEPTHS + 2, CLOUD_SKYLIGHTS = CLOUD_SHADOWS + 2,
    CLOUD_WHOLE = CLOUD_SKYLIGHTS + 2, CLOUD_BEFORE = CLOUD_WHOLE + 3, CLOUD_STRIP,
    HIGH_SEED, HIGH_HAIR, HIGH_STRANDS, HIGH_FIBRES, HIGH_CELLS, HIGH_WIDE, HIGH_OPTICS, HIGH_AIR, HIGH_SKY,
    CLOUD_COVER, CLOUD_SHAFTS, CLOUD_AROUND,
    CLOUD_VIEWS
};
// Persistent items of each view: the rays of this and the last frame, the latest trace, and the cloud positions in
// it. During a weather crossfade a view has two such images, so the last three items exist twice. One additional ray
// item is enough, because each image releases its old one when the new one is written.
enum CloudOwn : std::uint32_t { CLOUD_RAYS, CLOUD_TRACE = 3, CLOUD_PLACES, CLOUD_SPOTS, CLOUD_NEXT = 3, CLOUD_OWN = CLOUD_TRACE + 2 * CLOUD_NEXT };
enum CloudPass : std::uint32_t {
    CLOUD_MAKE_NOISE, CLOUD_NOISE_LEVEL, CLOUD_MAKE_NEAR, CLOUD_MAKE_STORM, CLOUD_MAKE_FAR, CLOUD_MAKE_HIGH, CLOUD_MAKE_DEPTHS, CLOUD_MAKE_SHADOW,
    CLOUD_MAKE_SKYLIGHT, CLOUD_SHADOW_HEAD, CLOUD_SHADOW_TURN, CLOUD_MAKE_WHOLE, CLOUD_MAKE_COVER, CLOUD_COVER_MANY, CLOUD_MARCH, CLOUD_MAKE_SHAFTS, CLOUD_MAKE_AROUND, CLOUD_REBUILD,
    HIGH_MAKE_SEED, HIGH_MAKE_HAIR, HIGH_MAKE_STRANDS, HIGH_MAKE_FIBRES, HIGH_MAKE_CELLS, HIGH_MAKE_WIDE, HIGH_MAKE_LEVEL, HIGH_MAKE_AIR,
    HIGH_PICTURE, HIGH_WHOLE, HIGH_SHADOW,
    CLOUD_PASSES
};
namespace clouds {
using enum SkyBind;
using enum SkyShape;
using enum SkyFormat;
constexpr SkyBinding out(SkyShape shape, SkyFormat format, std::uint8_t at = 30, std::uint8_t slot = 0) { return {at, writes, slot, shape, format}; }
// Registers as declared in open-sky-cloud-shape.slang, open-sky-cloud-light.slang and open-sky-high.slang.
inline constexpr SkyBinding SKY{0, constants, 0}, CLOUD{1, constants, 1}, SMOOTH{2, smooth, 0}, WRAP{3, wrap, 1}, NOISE{4, reads, 0, volume},
    BOXES{5, reads, 1, layers}, COLUMNS{6, reads, 2, layers}, KINDS{7, reads, 3, layers}, MAP{8, reads, 4}, TILES{9, constants, 2}, LAMP{10, constants, 2},
    DEPTHS{11, reads, 6, volume}, THROUGH{12, reads, 7}, AGAIN{13, reads, 8}, SKYLIGHT{14, reads, 9, numbers, half4, 16},
    SHADE{16, reads, 11, numbers, half4, 8}, SHADE_OUT{30, writes, 0, numbers, half4, 8},
    BOWS{17, reads, 12}, RAIN{18, constants, 3}, BODIES{22, reads, 5, layers};
inline constexpr std::array noise{TILES, SHADE_OUT};
inline constexpr std::array noiseLevel{WRAP, NOISE, TILES, SHADE_OUT};
inline constexpr std::array boxes{CLOUD, SMOOTH, WRAP, NOISE, MAP, TILES, out(layers, byte4)};
inline constexpr std::array columns{CLOUD, SMOOTH, WRAP, NOISE, MAP, TILES, out(layers, half4)};
inline constexpr std::array kinds{CLOUD, SMOOTH, WRAP, NOISE, MAP, TILES, out(layers, half4)};
inline constexpr std::array depths{SKY, CLOUD, SMOOTH, WRAP, NOISE, BOXES, COLUMNS, KINDS, LAMP, out(volume, byte4), BODIES};
inline constexpr std::array shadow{SKY, CLOUD, SMOOTH, WRAP, NOISE, BOXES, COLUMNS, KINDS, LAMP, SHADE_OUT, BODIES};
inline constexpr std::array skylight{SKY, CLOUD, SMOOTH, LAMP, THROUGH, AGAIN, SHADE, SkyBinding{30, writes, 0, numbers, half4, 16}};
inline constexpr std::array head{CLOUD, SKYLIGHT, SHADE_OUT};
inline constexpr std::array turn{CLOUD, SkyBinding{14, reads, 9, numbers, half4, 8}, SHADE, SHADE_OUT};
inline constexpr std::array whole{SKY, CLOUD, SMOOTH, WRAP, NOISE, BOXES, COLUMNS, KINDS, LAMP, DEPTHS, THROUGH, AGAIN, SKYLIGHT, SHADE,
                                  BOWS, RAIN, SkyBinding{19, reads, 13}, out(flat, half4), BODIES, SkyBinding{23, reads, 16}};
inline constexpr std::array cover{SKY, LAMP, SkyBinding{12, exact, 7}, out(flat, single)};
inline constexpr std::array coverMany{SKY, LAMP, SkyBinding{12, many, 7}, out(flat, single)};
inline constexpr std::array march{SKY, CLOUD, SMOOTH, WRAP, NOISE, BOXES, COLUMNS, KINDS, LAMP, DEPTHS, THROUGH, AGAIN, SKYLIGHT,
                                  SkyBinding{15, exact, 10}, SHADE, BOWS, RAIN, SkyBinding{20, bits, 14}, SkyBinding{21, reads, 15},
                                  out(flat, half4), out(flat, half4, 31, 1), BODIES};
inline constexpr std::array shafts{SKY, CLOUD, SMOOTH, LAMP, THROUGH, AGAIN, SKYLIGHT, SHADE, out(flat, half4)};
inline constexpr std::array around{SKY, CLOUD, LAMP, SkyBinding{11, reads, 6}, SkyBinding{12, reads, 7}, out(flat, half4), out(flat, bits4, 31, 1)};
inline constexpr std::array rebuild{SKY, CLOUD, LAMP, SkyBinding{11, reads, 6}, SkyBinding{12, reads, 7}, SkyBinding{13, bits, 8},
                                    SkyBinding{14, bits, 9}, SkyBinding{15, reads, 10}, out(flat, bits2)};
// Bindings of the high cloud map generation, followed by those of the passes that draw them.
inline constexpr SkyBinding TURN{2, wrap, 1}, MADE{8, writes, 0, flat, byte4}, FIRST{3, reads, 0}, SECOND{4, reads, 1};
inline constexpr std::array alone{CLOUD, TURN, MADE};
inline constexpr std::array fromOne{CLOUD, TURN, FIRST, MADE};
inline constexpr std::array fromTwo{CLOUD, TURN, FIRST, SECOND, MADE};
inline constexpr std::array level{CLOUD, FIRST, MADE};
inline constexpr std::array highAir{SKY, SkyBinding{1, smooth, 0}, FIRST, SECOND, SkyBinding{5, constants, 1}, out(flat, half4)};
inline constexpr SkyBinding AROUND{4, wrap, 1}, AIR{5, reads, 0}, FIBRES{6, reads, 1}, CELLS{7, reads, 2}, WIDE{8, reads, 3}, OPTICS{9, reads, 4};
inline constexpr std::array highPicture{SKY, CLOUD, SMOOTH, AROUND, AIR, FIBRES, CELLS, WIDE, OPTICS, out(flat, half4)};
inline constexpr std::array highWhole{SKY, CLOUD, SMOOTH, AROUND, AIR, FIBRES, CELLS, WIDE, OPTICS, LAMP, out(flat, half4)};
inline constexpr std::array highShadow{SKY, CLOUD, AROUND, FIBRES, CELLS, WIDE, LAMP, SHADE_OUT};
inline constexpr std::array<SkyProgram, CLOUD_PASSES> programs{{
    {"open-sky-cloud-noise", "csCloudNoise", noise},
    {"open-sky-cloud-noise-level", "csCloudNoiseLevel", noiseLevel},
    {"open-sky-cloud-near", "csCloudNear", boxes},
    {"open-sky-cloud-storm", "csCloudStorm", boxes},
    {"open-sky-cloud-far", "csCloudFar", columns},
    {"open-sky-cloud-high", "csCloudHigh", kinds},
    {"open-sky-cloud-depths", "csCloudDepths", depths},
    {"open-sky-cloud-shadow", "csCloudShadow", shadow},
    {"open-sky-cloud-skylight", "csCloudSky", skylight},
    {"open-sky-cloud-head", "csCloudHead", head},
    {"open-sky-cloud-turn", "csCloudTurn", turn},
    {"open-sky-cloud-whole", "csCloudWhole", whole},
    {"open-sky-cloud-cover", "csCloudCover", cover},
    {"open-sky-cloud-cover-many", "csCloudCover", coverMany},
    {"open-sky-cloud-march", "csCloudMarch", march},
    {"open-sky-cloud-shafts", "csCloudShafts", shafts},
    {"open-sky-cloud-around", "csCloudAround", around},
    {"open-sky-cloud-rebuild", "csCloudRebuild", rebuild},
    {"open-sky-high-seed", "csHighSeed", alone},
    {"open-sky-high-hair", "csHighStrands", fromOne},
    {"open-sky-high-strands", "csHighStrands", fromTwo},
    {"open-sky-high-fibres", "csHighFibres", fromTwo},
    {"open-sky-high-cells", "csHighCells", alone},
    {"open-sky-high-wide", "csHighWide", alone},
    {"open-sky-high-level", "csHighMips", level},
    {"open-sky-high-air", "csHighAir", highAir},
    {"open-sky-high-picture", "csHigh", highPicture},
    {"open-sky-high-whole", "csHighWhole", highWhole},
    {"open-sky-high-shadow", "csHighShadow", highShadow},
}};
} // namespace clouds

inline CloudTier cloudTier(render::SkyTier tier) {
    if (tier == render::SkyTier::high)
        return {2, 1, {200, .8f, 150, 4}, 8, 2};
    if (tier == render::SkyTier::low)
        return {8, 2, {64, 2, 60, 2}, 16, 1};
    return {4, 1, {160, 1.3f, 90, 3}, 16, 1, 2, 2};
}
// Density of clouds fading in. The exponential ramp makes the opacity grow linearly. `share`: 0 to 1.
inline float cloudGrown(float share, float steps) { return share >= 1 ? 1.f : std::exp2(steps * (share - 1)); }

// Cloud work shared by every backend. One per Pipeline.
class CloudWork {
  public:
    struct Inputs {
        glm::uvec2 size{0};
        float gain = 1;
        glm::vec4 depth{0}; // Converts the scene depth to axial metres.
        float held = 0;     // Fraction of the rain drawn by the view's air under an overcast sky, see rainInAir().
        bool many = false;  // The depth buffer has four samples.
        bool cut = false;
        bool drives = false; // This view updates the shared sky lighting.
        bool ready = false;  // The cloud programs are compiled.
    };
    // Changes to `items` apply to the next list: create new items, release items without a size, then execute the list.
    std::vector<SkyItem> items;
    SkyList list;
    CloudOver over;
    std::array<std::uint32_t, 2> whole{CLOUD_WHOLE, CLOUD_WHOLE}; // The two sky panoramas to crossfade.
    bool on = false;      // Clouds are drawn this frame.
    bool coming = false;  // Requested clouds are still being generated.
    bool grows = false;   // Generated clouds have not reached full density.
    bool own = false;     // The view has its own cloud images. Otherwise it samples the sky panorama.
    bool marched = false; // The view's images include low clouds, which also cover surfaces.
    // Images of the low clouds. The second holds the next weather, or equals the first. `flashes`: index of the set
    // with the active storm.
    std::array<std::uint32_t, 2> picture{CLOUD_NOTHING, CLOUD_NOTHING}, distances{CLOUD_NOTHING, CLOUD_NOTHING};
    unsigned flashes = 0;
    std::uint32_t high = CLOUD_NOTHING, shafts = CLOUD_NOTHING;       // Inputs of the sky pass: high clouds, light shafts.
    HighFrame highConstants{}; // High cloud constants of the current view, with the fade applied.
    bool mayFlash = false;                                            // A storm can flash at any time.
    FlashLight lightning;                                             // Its light at the camera and in the surroundings.
    std::vector<BoltPiece> bolts;                                     // Lightning bolts in view. Empty without an active flash.

    float held = 0; // Fraction of the cloud rain drawn by the view's air.
    // True when a sky needs the cloud programs, also while its clouds fade out.
    [[nodiscard]] bool wants(const render::OpenSky& s) const { return s.clouds.any() || s.highClouds.any() || leaves(); }
    // Fraction of the low clouds and their precipitation drawn by the view rays. y: fraction drawn by the sky panorama,
    // which covers only the far plane.
    [[nodiscard]] glm::vec2 carried() const {
        const float falls = on && low.begun ? cloudGrown(low.grown, 10) * (1 - held) : 0;
        return marched ? glm::vec2(falls, 0) : glm::vec2(0, own ? 0 : falls);
    }

    explicit CloudWork(unsigned slots = 1) : items(CLOUD_VIEWS + CLOUD_OWN * slots), views(slots) {
        for (std::uint32_t i = 0; i < CLOUD_GIVEN; ++i)
            items[i].name = "Sky";
    }

    void plan(unsigned slot, const render::OpenSky& s, const SkyFrame& frame, const Inputs& in) {
        list.clear();
        bolts.clear();
        lightning = {};
        mayFlash = false;
        on = own = marched = false;
        picture = distances = {CLOUD_NOTHING, CLOUD_NOTHING}, high = shafts = CLOUD_NOTHING;
        highConstants = {};
        held = 0;
        auto& view = views.at(slot);
        // Removed clouds fade out, except at a cut.
        if (in.drives && in.cut && !s.clouds.any())
            low.restart(), low.begun = false;
        const bool wantsLow = s.clouds.any() || leaves();
        const bool wantsHigh = s.highClouds.any();
        coming = (wantsLow && !low.whole()) || (wantsHigh && !bake.ready());
        // Clouds present from the start or after a cut wait for their programs, and the frame in which they appear
        // counts as a cut. Clouds added to a sky already shown without them fade in.
        const bool wants = wantsLow || wantsHigh;
        view.arrives = wants && in.ready && view.unseen && !in.cut;
        view.unseen = wants && (view.arrives || (!in.ready && (view.unseen || in.cut)));
        if (!wants || !in.ready || view.arrives) {
            view.rays = {}, grows = wants;
            if (in.drives)
                low.grown = highGrown = 0;
            if (!coming && ++idle == 4 * unsigned(views.size()) + 120) // Keeps the resources for some time in case clouds return.
                forget();
            return;
        }
        idle = 0;
        if (s.tier != shown) { // Image sizes depend on the tier.
            shown = s.tier;
            for (std::size_t i = HIGH_SKY; i < items.size(); ++i)
                items[i].size = {};
            for (auto& each : views)
                each.rays = {};
        }
        // This item, "No storm" and "No map of clouds" are never written. They rely on zero initialization of new
        // images.
        items[CLOUD_NOTHING] = {"No picture", SkyShape::flat, SkyFormat::half4, {1, 1, 1}};
        items[CLOUD_SKYLIGHT] = {"Light around clouds", SkyShape::numbers, SkyFormat::half4, {27 * 16, 1, 1}};
        items[CLOUD_SHADOW] = {"Cloud shadow", SkyShape::numbers, SkyFormat::half4, {unsigned(cloudShadowBytes), 1, 1}};

        // The maps are anchored to the wind-advected air around the window camera. All of them are generated in one
        // frame at a cut.
        bool once = in.cut;
        const glm::dvec2 drift(s.driftX, s.driftZ);
        const bool began = low.begun;
        if (in.drives) {
            const glm::dvec2 eye(frame.eye.x, frame.eye.z);
            if (glm::distance(eye - drift, centre - moved) > 1000 || (in.cut && !(low.change == 0 && keeps(low.maps[low.at], aloft(s, -1)))))
                low.restart();
            centre = eye, moved = drift;
            if (const auto sizes = cloudSizes(s.tier), old = low.maps[low.at].schedule.sizes(); !(sizes == old)) { // The code below needs the new sizes.
                const bool wide = sizes.across != old.across || sizes.high != old.high;
                low.maps[low.at].schedule = CloudSchedule(sizes);
                leaveNext();
                if (wide || low.step < Low::STEPS) {
                    low.restart();
                    low.begun = false;
                }
                low.box = CloudSchedule::farSteps;
                if (sizes.noise != old.noise) // As at a cut: one longer frame when the quality setting changes.
                    low.step = 0, once |= began;
                low.ready = 0, low.maps[low.at].made = {};
                items[CLOUD_NEAR + low.at].size = items[CLOUD_STORMS].size = items[CLOUD_STORMS_MORE].size = {};
            }
            // Clouds added during play fade in over about one second.
            const float step = once ? 1.f : std::clamp(frame.clock.y, 1 / 90.f, 1 / 20.f);
            low.grown = wantsLow && low.begun ? std::min(1.f, low.grown + step) : 0.f;
            highGrown = wantsHigh && bake.ready() ? std::min(1.f, highGrown + step) : 0.f;
            if (wantsLow)
                weather(s, frame, once);
            place(s, frame, in, drift);
            if (!items[HIGH_OPTICS].wanted()) { // Also used by rainbows.
                items[HIGH_OPTICS] = {"Rings and bows", SkyShape::flat, SkyFormat::half4, {512, 5, 1}};
                const auto texels = skyOpticsTexels();
                list.before.push_back(list.fill(HIGH_OPTICS, items[HIGH_OPTICS], std::as_bytes(std::span(texels))));
            }
            // Light changes not yet fully applied count too, for example a time of day set one frame before its cut.
            const Seen there = now(s, frame);
            const bool other = differs(there);
            if (other) // Updated only past the threshold, so that small steps accumulate.
                seen = there;
            renew = in.cut && (other || behind > 0);
            behind = renew ? 0 : other ? follows(s.tier) : behind - (behind > 0);
            if (wantsLow)
                makeLow(s, frame, once);
            if (wantsHigh)
                makeHigh(s, frame, once);
            if (once)
                low.grown = highGrown = 1;
        }
        coming = (wantsLow && !low.whole()) || (wantsHigh && !bake.ready());
        grows = (wantsLow && !low.stands()) || (wantsHigh && highGrown < 1);
        // At most one storm flashes at a time, and only once its clouds are visible.
        flash = {};
        flashes = low.share > .5f;
        const auto& there = low.maps[flashes ? 1 - low.at : low.at].clouds.storms;
        for (std::size_t i = 0; i < s.clouds.storms.size() && wantsLow && flash.color == glm::vec4(0); ++i)
            if (there[i].radius > 0)
                flash = flashPlaces(render::skyStorm(s, i), s.time, s.air.seaLevel, flashUnit(s));
        const bool lows = wantsLow && low.begun, highs = wantsHigh && bake.ready();
        // Decreases as gaps open in the cloud cover. Based on the displayed clouds, not on the requested ones.
        held = in.held * glm::smoothstep(.6f, 1.f, glm::mix(low.maps[low.at].clouds.cover, low.maps[1 - low.at].clouds.cover, low.share));
        if (!lows && !highs)
            return;
        mayFlash = wantsLow && std::ranges::any_of(s.clouds.storms, [](const auto& one) { return one.radius > 0 && one.flashes > 0; });
        lightning = flashLight(flash, frame, s.air, fallsAround(s.clouds, s.air, glm::dvec3(frame.eye)));
        // Constants shared by all passes of the view.
        place(s, frame, in, view.drifted ? view.drift : drift);
        // Applied after the maps are generated, because they store the final cloud density.
        const float dense = cloudGrown(low.grown, 10);
        const auto grown = [&](CloudFrame f) {
            f.matter.x *= dense, f.rain.x *= dense * (1 - held), f.rain.y *= dense;
            return f;
        };
        const auto add = [&](const CloudFrame& f) { return list.add(grown(f)); };
        if (highs) highConstants = thin(s, frame);
        // Stamp, exposure history, dither and ray turns follow the same clock as cloudRay().
        // Waiting for asynchronous pipelines or drawing a small panorama advances no rays.
        auto rays = frame;
        rays.clock.z = float(view.frames % 65536);
        Shared with{list.add(rays), add(cloud), list.add(lamp), highs ? list.add(highConstants) : 0u, lows, highs};
        // Each weather is lit independently, so its rays stay valid during the crossfade.
        for (std::uint32_t set = 0; set < 2 && lows; ++set) {
            auto& look = with.sets[set] = {with.shape, 0, CLOUD_SKYLIGHT, CLOUD_SHADOW, cloud.heaps.y};
            if (set != low.at && low.change <= LIT)
                continue;
            look.rain = list.add(falling(low.maps[set].clouds, s, 1 - held));
            if (low.change > LIT) {
                const auto f = shape(set, s, view.drifted ? view.drift : drift);
                const std::uint32_t second = set != low.at;
                look = {add(f), look.rain, CLOUD_SKYLIGHTS + second, CLOUD_SHADOWS + second, f.heaps.y};
            }
        }
        view.drift = drift, view.drifted = true;
        if (highs) {
            items[HIGH_AIR] = {"Air around high clouds", SkyShape::flat, SkyFormat::half4, {highAirSize, 1}};
            list.before.push_back(SkyList::pass(HIGH_MAKE_AIR, {{with.sky}, {CLOUD_THROUGH}, {CLOUD_AGAIN}, {with.thin}, {HIGH_AIR}}, {8, 5, 2}));
        }
        constexpr unsigned side = 256; // Side length of the sky panorama, which feeds lighting, mirrors and small targets.
        if (items[CLOUD_WHOLE].size.x != side) {
            for (unsigned i = 0; i < 3; ++i)
                items[CLOUD_WHOLE + i] = {"Whole sky with clouds", SkyShape::flat, SkyFormat::half4, {side, side, 1}};
            begun = false;
        }
        if (in.drives) {
            const bool fresh = !begun || renew;
            shade(s, with, fresh || began != low.begun);
            wholeSky(frame, with, side, fresh, in.gain);
            begun = true;
            ++turn;
        }
        on = begun;
        if (!on)
            return;
        const float t = newer == older ? 1.f : float(row) / float(SHARES * PACE);
        whole = {CLOUD_WHOLE + older, CLOUD_WHOLE + newer};
        over = {in.depth, {in.gain / gains[older], in.gain / gains[newer], t, 0}, {cloud.drift.x, cloud.drift.y, 0, 0}};
        over.flash = glm::vec4(flashSeen(flash, frame, s.air), 0);

        if (in.size.x < 256)
            return;
        own = true;
        if (highs) {
            const auto half = highPictureSize(in.size, s.tier);
            grow(HIGH_SKY, "High clouds", SkyFormat::half4, half);
            list.before.push_back(SkyList::pass(HIGH_PICTURE, {{with.sky}, {with.thin}, {HIGH_AIR}, {HIGH_FIBRES}, {HIGH_CELLS}, {HIGH_WIDE}, {HIGH_OPTICS}, {HIGH_SKY}},
                                                {(half + 7u) / 8u, 1}));
            high = HIGH_SKY, over.used.x = float(half.x), over.used.y = float(half.y);
        }
        if (lows)
            march(slot, s, with, in, in.cut || began != low.begun);
        for (std::uint32_t second = 0; second < 2 && marched && (second == 0 || low.share > 0); ++second) { // Each image has its own precipitation.
            const std::uint32_t set = second == 0 ? low.at : 1 - low.at;
            const auto f = grown(low.change > LIT ? shape(set, s, drift) : cloud);
            (second == 0 ? over.spot.z : over.moved.z) = fallsHere(falling(low.maps[set].clouds, s, 1 - held), f, glm::vec3(frame.eye) / 1000.f, frame.eye.w);
        }
        for (std::size_t i = 0; i < s.clouds.storms.size() && marched && bolts.empty() && flash.color != glm::vec4(0); ++i)
            bolts = boltPieces(render::skyStorm(s, i), s.time, glm::dvec3(frame.eye), flashUnit(s));
    }
    // True while low clouds are displayed, whatever is requested now.
    [[nodiscard]] bool leaves() const { return low.begun && low.maps[low.at].clouds.any(); }
    // True when the next frame of a view counts as a cut, because the initial clouds of its sky are now available.
    [[nodiscard]] bool arrives(unsigned slot) const { return slot < views.size() && views[slot].arrives; }
    void release(unsigned slot) {
        views.at(slot) = {};
        for (unsigned i = 0; i < CLOUD_OWN; ++i)
            items[CLOUD_VIEWS + CLOUD_OWN * slot + i].size = {};
    }
    // Call when the clouds are gone, or after the programs or images were recreated.
    void forget() {
        for (auto& item : items)
            item.size = {};
        for (auto& view : views)
            view = {.unseen = view.unseen};
        low = {};
        bake = {};
        begun = false;
    }

  private:
    struct View {
        unsigned frames = 0;
        // Per map set: number of accumulated frames, and the item with its rays.
        std::array<unsigned, 2> rays{};
        std::array<std::uint32_t, 2> held{};
        glm::vec4 gains{1}; // Exposure of the last frames.
        glm::dvec2 drift{0};
        bool drifted = false;
        bool unseen = true;   // The requested sky has not been displayed yet.
        bool arrives = false; // The cloud programs became available, so the next frame counts as a cut.
    };
    // All maps of one weather state and their lighting. Tiles of different weather never appear side by side, so the
    // clouds of new maps stay fixed until all of them are generated. Afterwards they follow the requested clouds within
    // the tolerance of alike(), so that new and old tiles match. A larger change generates a second set while the first
    // is still drawn, followed by a crossfade. The next change starts after that, so continuously changing weather
    // alternates between both sets. Skies from blend() provide their target: a set is then generated for the state at
    // the end of its crossfade, which lasts as long as the change, or several seconds at a time.
    struct Maps {
        CloudSchedule schedule{CloudSizes{.boxes = -1}};
        render::SkyClouds clouds, oldest, later; // Clouds of new tiles, then the oldest state that an existing tile can have, and its successor. Storms are in wind-advected coordinates.
        render::detail::CloudNumbers numbers;
        glm::vec2 levels{0}; // Vertical range of the light volume, see CloudFrame::maps.
        glm::vec3 rise{0};   // Height ranges of the boxes, see CloudFrame::nearRise. The lowest is relative to the cumulus base.
        unsigned frames = 0; // Frames since `later`.
        // Each storm has its own volume, all in one item, which does not change while visible. made: tiles generated,
        // slots: layer range of each storm, oldAges and ages: bounds for the age of its tiles.
        std::array<int, 4> made{}, slots{};
        std::array<float, 4> oldAges{}, ages{};
    };
    // Generation progress of the low cloud maps: noise, wide maps, their lighting, then the boxes around the camera.
    // Drawing starts before the boxes are complete.
    struct Low {
        static constexpr int SLABS = 8, WIDE = CloudSchedule::farSteps, LIGHT = 6, STEPS = SLABS + 1 + WIDE + LIGHT;
        std::array<Maps, 2> maps;
        std::uint32_t at = 0; // Index of the displayed set.
        int change = 0;       // Generation step of the other set, 0 without a change.
        int part = 0;         // Substep of FINER within that step.
        int shaded = 0;       // Shadow map parts already generated.
        float share = 0;      // Crossfade weight of the other set.
        float rate = 0;       // Its change in the last frame.
        // Last observed SkyChange, its rate per second, the share at which it started, seconds since then, seconds since
        // it last moved, and seconds spent measuring its rate.
        render::SkyChange last;
        float pace = 0, start = 0, runs = 0, since = 0, asked = 0;
        // Estimated seconds until the change reaches `end`. Changes that ease in and out are modelled as a power of
        // time.
        [[nodiscard]] float lasts(float t, float end) const {
            const float gone = std::max((t - start) / (end - start), 1e-6f), power = std::clamp(pace * runs / (t - start), 1.f, 3.f);
            return std::max(0.f, runs * std::pow(std::pow(10.f, .5f * (power - 1)) / gone, 1 / power) - runs);
        }
        // Mapping from the share of the SkyChange to the crossfade: `first` at share `began`, `end` at share `goal`.
        // told: the target of the change is known.
        struct Way {
            render::SkyChange change;
            float began = 0, goal = 1, first = 0, end = 1, made = 1; // `made`: share at which the second set was started.
            bool told = false, open = false;
        } way;
        bool left = false; // The last crossfade was reversed.
        float moves = 0;   // 1 while the weather changes, then decreases to 0 as all rays are renewed.
        unsigned calm = 0; // Frames without a change.
        int step = 0;    // Progress in STEPS.
        int box = 0;     // Progress in CloudSchedule::startSteps.
        float ready = 0; // Weight of the boxes.
        float grown = 0; // Fade-in of the clouds.
        bool begun = false;
        [[nodiscard]] bool whole() const { return begun && box >= CloudSchedule::startSteps; }
        [[nodiscard]] bool stands() const { return grown >= 1 && ready >= 1; }
        void restart() { step = std::min(step, SLABS + 1), box = WIDE, ready = 0, change = 0, share = rate = 0; }
        bool tidy = false;                   // The weather is stable, so storm volumes can be compacted.
        std::uint32_t bodies = CLOUD_STORMS; // Item with the storm volumes. Alternates with the other one when the number of storms changes.
    };
    // Frames until a light change has fully propagated: all blocks of the light volume, the sky panorama in progress,
    // the next one, and the crossfade between both.
    static unsigned follows(render::SkyTier tier) {
        const unsigned turns = CloudDepths::blocks / cloudTier(tier).blocks;
        return (tier == render::SkyTier::low ? PACE * turns : turns) + 3 * SHARES * PACE;
    }
    // Constant blocks of a view, and the cloud layers to draw.
    struct Shared {
        std::uint32_t sky, shape, light, thin;
        bool lows, highs;
        struct Set {
            std::uint32_t shape, rain, skylight, shadow;
            float plane; // CloudLamp::shadow.w for that shadow.
        };
        std::array<Set, 2> sets{}; // `shape` above is the blend of both.
    };
    static constexpr unsigned SHARES = 16;  // Parts of the cloud shadow map and of the sky panorama.
    static constexpr unsigned PACE = 2;     // Frames per part of the panorama.
    static constexpr double WRAP = 48;      // Period of the cloud shadow map in kilometres.
    static constexpr float FADE = 1 / 120.f; // Fade-in of the boxes per frame. A faster fade shows the interleaved ray pattern.
    // Crossfade durations in seconds: the minimum, and one part of a long change. When a change stops midway, the
    // blend is held for PATIENCE seconds before the crossfade completes toward the nearer set.
    static constexpr float TURN = 4, PART = 5, PATIENCE = 15;
    // Steps of a change: memory allocation, tiles, their lighting with the shadow map, then hidden rays that converge
    // before the crossfade starts.
    static constexpr int ROOM = 3, TILES = ROOM + CloudSchedule::startSteps, LIT = TILES + int(SHARES), DRAWN = LIT + 16;
    // Substeps of a tile or light step, one per 1/60 s, to limit the added frame time.
    static constexpr int FINER = 3;
    static int parts(float seconds) { return std::clamp(int(std::lround(60 * seconds)), 1, FINER); }
    // Frames until the crossfade can start.
    [[nodiscard]] int ahead(float seconds) const {
        const int at = std::max(1, low.change), many = parts(seconds), fine = std::max(0, (LIT + 1 - std::max(at, ROOM + 1)) * FINER - low.part);
        return std::max(0, ROOM + 1 - at) + (fine + many - 1) / many + std::max(0, DRAWN - std::max(at, LIT + 1));
    }
    static constexpr unsigned ROUND = 2304;  // Upper bound of CloudSchedule::lasts, in frames.

    // Transient images shared by all views, sized for the largest one.
    void grow(std::uint32_t id, const char* name, SkyFormat format, glm::uvec2 size) {
        items[id] = {name, SkyShape::flat, format, {glm::max(size, glm::uvec2(items[id].size)), 1}};
    }
    // Converts storm positions to wind-advected coordinates with `way` -1, or back to scene coordinates with 1.
    static render::SkyClouds aloft(const render::OpenSky& s, double way) { return aloft(s.clouds, s, way); }
    static render::SkyClouds aloft(render::SkyClouds c, const render::OpenSky& s, double way) {
        for (auto& storm : c.storms)
            storm.x += way * s.driftX, storm.z += way * s.driftZ;
        return c;
    }
    static constexpr std::array shares{&render::SkyClouds::cover, &render::SkyClouds::heaps, &render::SkyClouds::size, &render::SkyClouds::groups,
                                       &render::SkyClouds::streets, &render::SkyClouds::rolls, &render::SkyClouds::ragged, &render::SkyClouds::shear};
    static constexpr std::array metres{&render::SkyClouds::height, &render::SkyClouds::thickness};
    static glm::vec2 windOf(const render::SkyClouds& c) { return glm::length(c.wind) > .1f ? glm::normalize(c.wind) : glm::vec2(1, 0); }
    // True when tiles of both can be adjacent without a visible seam. Properties not stored in a map are ignored.
    static bool alike(const render::SkyClouds& a, const render::SkyClouds& b) {
        for (const auto share : shares)
            if (std::abs(a.*share - b.*share) > .01f)
                return false;
        for (const auto length : metres)
            if (std::abs(a.*length - b.*length) > (length == &render::SkyClouds::height ? 20.f : 40.f))
                return false;
        if (a.seed != b.seed || (a.cover > 0) != (b.cover > 0) || (a.rain > 0) != (b.rain > 0) || std::abs(a.rain - b.rain) > .1f * std::max(a.rain, b.rain) + .1f ||
            glm::distance(windOf(a), windOf(b)) * std::max(a.streets * .5f, a.shear * a.thickness * .001f) > .02f)
            return false;
        const auto stormy = [](const render::SkyClouds& c) { return std::ranges::any_of(c.storms, [](const auto& storm) { return storm.radius > 0; }); };
        if (stormy(a) && (std::abs(a.ceiling - b.ceiling) > 40 || glm::distance(windOf(a), windOf(b)) > .05f))
            return false;
        for (std::size_t i = 0; i < a.storms.size(); ++i) {
            const auto &x = a.storms[i], &y = b.storms[i];
            if ((x.radius > 0) != (y.radius > 0))
                return false;
            if (x.radius > 0 && (std::hypot(x.x - y.x, x.z - y.z) > 500 || std::abs(x.radius - y.radius) > .02f * x.radius ||
                                 std::abs(x.anvil - y.anvil) > 1000 || std::abs(x.rain - y.rain) > .1f * std::max(x.rain, y.rain) || (x.rain > 0) != (y.rain > 0)))
                return false;
        }
        return true;
    }
    static glm::vec3 riseOf(const CloudFrame& f) { return {f.nearRise.x - f.heaps.y, f.nearRise.y, f.nearRise.z}; }
    // Constants for one set of maps.
    [[nodiscard]] CloudFrame shape(std::uint32_t set, const render::OpenSky& s, glm::dvec2 lastDrift) const {
        const auto& maps = low.maps[set];
        auto now = s;
        now.clouds = aloft(maps.clouds, s, 1);
        auto f = cloudFrame(now, {centre.x, 0, centre.y}, maps.schedule.sizes(), lastDrift, low.ready, nullptr, &maps.numbers);
        f.nearRise = {f.heaps.y + maps.rise.x, maps.rise.y, maps.rise.z, f.nearRise.w}; // Move with the cloud base.
        f.maps = {set, maps.levels, f.maps.w};
        f.reach.x = std::min(f.reach.x, maps.levels.x), f.reach.y = std::max(f.reach.y, maps.levels.y);
        f.slots = glm::vec4(maps.slots[0], maps.slots[1], maps.slots[2], maps.slots[3]);
        return f;
    }
    static std::array<float, 4> agesOf(const render::SkyClouds& c) { return {c.storms[0].age, c.storms[1].age, c.storms[2].age, c.storms[3].age}; }
    // True when the maps can follow the requested clouds with a few tiles per frame. Storm volumes are renewed sooner.
    static bool keeps(const Maps& maps, const render::SkyClouds& now) {
        for (std::size_t i = 0; i < maps.oldAges.size(); ++i)
            if (now.storms[i].radius > 0 && std::abs(now.storms[i].age - maps.oldAges[i]) > .02f)
                return false;
        return alike(now, maps.oldest);
    }
    // Initializes empty maps with the current clouds. `before`: the maps displayed until these are complete. Unchanged
    // storms keep their volume.
    void hold(Maps& maps, const render::OpenSky& s, const Maps* before = nullptr) {
        maps.clouds = maps.oldest = maps.later = aloft(s, -1);
        maps.numbers = render::detail::cloudNumbers(maps.clouds);
        const auto f = cloudFrame(s, {centre.x, 0, centre.y}, maps.schedule.sizes(), {s.driftX, s.driftZ}, 1, nullptr, &maps.numbers);
        maps.rise = riseOf(f), maps.levels = glm::vec2(f.reach);
        maps.frames = 0;
        maps.made = {}, maps.oldAges = maps.ages = agesOf(maps.clouds);
        unsigned taken = 0;
        const int all = maps.schedule.stormTiles();
        for (std::size_t i = 0; before && i < maps.slots.size(); ++i) {
            const auto &a = before->clouds.storms[i], &b = maps.clouds.storms[i];
            if (a.radius <= 0)
                continue;
            taken |= 1u << before->slots[i];
            const float turned = glm::distance(windOf(before->clouds), windOf(maps.clouds)), lean = std::abs(before->clouds.shear - maps.clouds.shear);
            if (before->made[i] >= all && std::hypot(a.x - b.x, a.z - b.z) < 500 && std::abs(a.radius - b.radius) < .01f * a.radius && std::abs(a.age - b.age) < .01f &&
                std::abs(a.anvil - b.anvil) < 500 && std::max(turned, lean) < .01f && std::abs(before->clouds.height - maps.clouds.height) < 20 &&
                std::abs(before->clouds.ceiling - maps.clouds.ceiling) < 40)
                maps.made[i] = all, maps.slots[i] = before->slots[i], maps.oldAges[i] = before->oldAges[i];
        }
        for (std::size_t i = 0; i < maps.slots.size(); ++i)
            if (maps.clouds.storms[i].radius > 0 && maps.made[i] == 0) {
                maps.slots[i] = std::countr_one(taken);
                taken |= 1u << maps.slots[i];
            }
    }
    // Moves the clouds of complete maps gradually toward the requested clouds, which differ only slightly.
    static void follow(Maps& maps, const render::SkyClouds& now) {
        if (++maps.frames >= ROUND)
            maps.oldest = maps.later, maps.later = maps.clouds, maps.frames = 0;
        if (maps.frames % CloudSchedule::stormRound == 0)
            maps.oldAges = maps.ages, maps.ages = agesOf(now);
        auto c = now;
        const auto step = [](float& to, float from) { to = std::abs(to - from) <= 1e-4f * std::max(1.f, std::abs(to)) ? to : glm::mix(from, to, .05f); };
        for (const auto& fields : {std::span<float render::SkyClouds::* const>(shares), std::span<float render::SkyClouds::* const>(metres)})
            for (const auto field : fields)
                step(c.*field, maps.clouds.*field);
        step(c.density, maps.clouds.density), step(c.rain, maps.clouds.rain), step(c.ceiling, maps.clouds.ceiling);
        step(c.wind.x, maps.clouds.wind.x), step(c.wind.y, maps.clouds.wind.y);
        const float up = (c.height - maps.clouds.height) / 1000;
        maps.levels += up;
        auto was = maps.clouds;
        maps.clouds = c;
        was.storms = c.storms;
        if (!(was == c))
            maps.numbers = render::detail::cloudNumbers(c);
    }
    // Releases the second set.
    void leaveNext() {
        const std::uint32_t other = 1 - low.at;
        low.change = 0, low.share = low.rate = 0;
        items[CLOUD_NEAR + other].size = items[CLOUD_FAR + other].size = items[CLOUD_DEPTHS + other].size = {};
        for (std::uint32_t i = CLOUD_SHADOWS; i < CLOUD_WHOLE; ++i)
            items[i].size = {};
    }
    // Advances the crossfade by one frame. It follows the share of the requested change in both directions, limited to
    // one full crossfade per TURN seconds.
    void goOver(const render::OpenSky& s, const render::SkyClouds& now, bool known, float seconds) {
        const auto &maps = low.maps[low.at], &after = low.maps[1 - low.at];
        auto& way = low.way;
        float t = s.change.share;
        const bool there = !known && s.clouds == way.change.to, back = !known && s.clouds == way.change.from;
        t = there ? 1 : back ? 0 : t;
        if (!way.open)
            way.open = true, way.began = (way.goal - t) * (way.goal - way.began) > 0 ? t : way.goal; // The change may already be past the goal.
        if (!way.told || !(there || back || (known && alike(way.change.to, s.change.to)))) {
            // The change has a new target or an unknown one. One of the sets may already match it.
            const bool goes = low.pace != 0;
            const auto end = goes ? aloft(low.pace > 0 ? s.change.to : s.change.from, s, -1) : now;
            const bool from = keeps(maps, end), to = keeps(after, end);
            const bool nearer = goes && !from && !to && low.share < .5f && !low.left;
            way = {.change = s.change, .began = t, .goal = low.pace > 0 ? 1.f : 0.f, .first = low.share, .end = (from && !to) || nearer ? 0.f : 1.f, .made = low.pace > 0 ? 1.f : 0.f, .told = goes && (from || to), .open = true};
        }
        if (way.told && low.pace == 0 && way.made != way.goal) // The change stopped: crossfade up to its current share.
            way.began = t, way.first = std::clamp((t - way.made) / (way.goal - way.made), 0.f, 1.f);
        float aim = way.end;
        if (way.told && low.since > PATIENCE) // Completes toward the nearer end, which releases the other set.
            way.began = t, way.first = low.share, way.end = way.end > 0 && low.share >= .5f ? 1.f : 0.f, aim = way.end;
        else if (way.told && way.goal != way.began)
            aim = std::clamp(glm::mix(way.first, way.end, (t - way.began) / (way.goal - way.began)), 0.f, 1.f);
        low.rate = std::clamp(aim - low.share, -seconds / TURN, seconds / TURN);
        low.share += low.rate;
        const bool begins = way.told && way.end > 0 && t == way.began;
        if ((low.share >= 1 || (low.share <= 0 && aim <= 0 && !begins)) && (row == 0 || row == SHARES * PACE)) { // A sky panorama in progress needs both sets.
            low.left = low.share <= 0;
            low.at = low.left ? low.at : 1 - low.at, low.change = 0, low.share = low.rate = 0, low.calm = 0;
        }
    }
    // Time step in seconds. Falls back to 1/60 when the sky clock is paused.
    static float secondsOf(const SkyFrame& frame) { return frame.clock.y > 0 ? std::min(frame.clock.y, .1f) : 1 / 60.f; }
    // Updates which weather state the maps hold, and the crossfade to another one.
    void weather(const render::OpenSky& s, const SkyFrame& frame, bool once) {
        auto& maps = low.maps[low.at];
        const auto now = aloft(s, -1);
        if (low.step <= Low::SLABS + 1) // No cloud map was generated yet.
            hold(maps, s);
        else if (once)
            maps.clouds = now, maps.numbers = render::detail::cloudNumbers(now);
        if (!low.begun || low.box < CloudSchedule::startSteps || once)
            return;
        const std::uint32_t other = 1 - low.at;
        auto& after = low.maps[other];
        const float seconds = secondsOf(frame), t = s.change.share;
        const bool known = t < 1 && render::detail::blendClouds(s.change.from, s.change.to, t) == s.clouds;
        low.since += seconds, low.runs += seconds;
        if (const float by = t - low.last.share; !known || low.last.share >= 1 || !(low.last.to == s.change.to)) {
            low.pace = low.since = 0;
        } else if (by != 0) {
            const float took = low.pace == 0 ? seconds : low.since; // The share may have been constant for a while.
            if (low.pace * by <= 0)
                low.start = low.last.share, low.runs = took;
            low.pace = by / took, low.since = 0;
        } else if (low.since > .5f) {
            low.pace = 0;
        }
        low.last = known ? s.change : render::SkyChange{};
        low.moves = low.change > LIT || (known && low.pace != 0) ? 1.f : std::max(0.f, low.moves - 1 / 64.f);
        if (low.change > DRAWN) {
            goOver(s, now, known, seconds);
            return;
        }
        if (low.change > 0) { // Expected crossfade rate, used for work prepared in advance.
            low.rate = seconds / std::max(TURN, low.way.told && low.pace != 0 ? low.lasts(t, low.way.goal) : 0.f);
            return;
        }
        const bool fits = [&] {
            const auto rise = riseOf(cloudFrame(s, {centre.x, 0, centre.y}, maps.schedule.sizes(), {s.driftX, s.driftZ}, 1, nullptr, &maps.numbers));
            return rise.y == maps.rise.y && std::abs(rise.x - maps.rise.x) <= .1f; // The boxes have a larger margin.
        }();
        if (fits && keeps(maps, now)) {
            follow(maps, now), low.asked = 0;
            if (++low.calm == (s.tier == render::SkyTier::low ? 600u : 3600u)) // Keeps the second set for some time in case the weather changes again.
                leaveNext(), low.tidy = true;
            return;
        }
        if (known && (low.pace == 0 || low.runs < .25f) && (low.asked += seconds) < .5f) // Wait until the rate is known.
            return;
        // Splits the remaining change into parts.
        auto then = s;
        Low::Way way{.change = s.change, .began = t, .goal = t, .made = t, .told = low.pace != 0};
        if (way.told) {
            const float end = low.pace > 0 ? 1.f : 0.f, wait = float(ahead(seconds) + int(SHARES * PACE) / 2) * seconds;
            const float parts = std::max(1.f, std::round(low.lasts(t, end) / (wait + PART)));
            way.goal = parts > 1 ? glm::mix(t, end, 1 / parts) : end;
            then.clouds = way.goal >= 1 ? s.change.to : way.goal <= 0 ? s.change.from : render::detail::blendClouds(s.change.from, s.change.to, way.goal);
            if (keeps(maps, aloft(then, -1))) // The current maps can follow up to this state.
                return;
        }
        low.way = way, low.asked = 0;
        after.schedule = CloudSchedule(maps.schedule.sizes(), maps.schedule.turn());
        hold(after, then, &maps);
        low.change = items[CLOUD_SHADOWS].wanted() ? ROOM + 1 : 1, low.part = low.shaded = 0;
    }
    // Updates the cloud and light constants for this frame. The maps are centred on the window camera for all views.
    void place(const render::OpenSky& s, const SkyFrame& frame, const Inputs& in, glm::dvec2 lastDrift) {
        cloud = shape(low.at, s, lastDrift);
        if (low.share > 0)
            cloud = cloudBetween(cloud, shape(1 - low.at, s, lastDrift), low.share);
        const bool sunny = frame.sun.y > -.06f;
        const glm::dvec2 origin = glm::dvec2(glm::ivec2(cloud.unit)) * render::detail::cloudUnit;
        lamp = {};
        lamp.toLight = sunny ? frame.sun : frame.moon;
        lamp.power = {glm::vec3(sunny ? frame.sunLight : frame.moonLight), low.stands() ? low.moves : 1.f};
        lamp.place = CloudDepths::place(origin);
        lamp.shadow = {glm::vec2(origin - WRAP * glm::floor(origin / WRAP)), WRAP, cloud.heaps.y};
        lamp.part = {0, cloudShadowSide, cloud.eye.x, cloud.eye.y};
        lamp.depth = in.depth;
        lamp.flash = flash.places;
    }
    // High cloud constants with the fade-in applied.
    HighFrame thin(const render::OpenSky& s, const SkyFrame& frame) const {
        auto f = highFrame(s, frame);
        const float dense = cloudGrown(highGrown, 7);
        f.ice.z *= dense, f.iceLook.w *= dense, f.middle.z *= dense, f.middleLook.w *= dense;
        for (int i = 1; i < 8; i += 2)
            f.lines[std::size_t(i)].z *= dense, f.lines[std::size_t(i)].w *= dense;
        return f;
    }
    // Rain and snow below the clouds, as drawn in the distance.
    static RainFrame falling(const render::SkyClouds& c, const render::OpenSky& s, float share) {
        RainFall r;
        r.windAloft = c.wind, r.wind = .6f * c.wind; // Reduced near the ground by surface friction.
        r.base = std::max(100.f, c.height - s.air.seaLevel);
        float rate = c.cover > 0 ? share * c.rain : 0;
        for (const auto& storm : c.storms)
            rate = storm.radius > 0 ? std::max(rate, storm.rain) : rate;
        r.snow = c.snow, r.speed = glm::mix(rainSpeed(rate), 1.2f, c.snow);
        r.any = rate > 0;
        return rainFrame(r, s.time, {s.driftX, s.driftZ});
    }
    // Extinction of the precipitation around the eye per kilometre, consistent with rainTrace(). The rays read rain
    // from a map with texels of at least half a kilometre, so the same four texels are interpolated here.
    static float fallsHere(const RainFrame& rain, const CloudFrame& cloud, glm::vec3 eye, float height) {
        if (rain.streaks.w <= 0)
            return 0;
        const render::detail::CloudReader read{cloud};
        const glm::vec2 air = glm::vec2(eye.x, eye.z) + glm::vec2(cloud.place);
        const float fallen = read.at(air).base / 1000 - height, texel = cloud.highPlace.z / cloud.highPlace.w;
        const glm::vec2 from = (air - glm::vec2(rain.lean) * (fallen * std::abs(fallen)) + glm::vec2(cloud.highPlace)) / texel - .5f, cell = glm::floor(from);
        float rate = 0;
        for (int i = 0; i < 4; ++i) {
            const glm::vec2 at(float(i & 1), float(i >> 1)), share = glm::mix(1.f - (from - cell), from - cell, at);
            rate += share.x * share.y * read.at((cell + at + .5f) * texel - glm::vec2(cloud.highPlace)).rain;
        }
        return rainNear(rain, rate, fallen);
    }
    // State for which the cloud lighting and the sky panoramas were computed.
    struct Seen {
        glm::vec3 sun{0}, moon{0};
        glm::dvec3 eye{0};
        double time = 0;
        render::OpenSky rest; // Without the fields that advance with time.
    };
    static Seen now(const render::OpenSky& s, const SkyFrame& frame) {
        Seen all{glm::vec3(frame.sun), glm::vec3(frame.moon), glm::dvec3(frame.eye) - glm::dvec3(s.driftX, 0, s.driftZ), s.time, s};
        auto& r = all.rest;
        r.sun = r.moon = r.pole = {}, r.starTurn = 0, r.time = r.driftX = r.driftZ = 0;
        return all;
    }
    bool differs(const Seen& there) const {
        return glm::dot(there.sun, seen.sun) < .99999f || glm::dot(there.moon, seen.moon) < .99999f || std::abs(there.time - seen.time) > 60 ||
               glm::distance(there.eye, seen.eye) > 100 || !(there.rest == seen.rest);
    }
    void run(std::uint32_t shape, const CloudTask& task, std::uint32_t set) {
        const auto block = list.add(task.tiles);
        const auto level = unsigned(task.level);
        const auto map = [&](std::uint32_t pass, std::uint32_t to) {
            list.before.push_back(SkyList::pass(pass, {{shape}, {CLOUD_NOISE}, {CLOUD_MAP}, {block}, {to, 0}}, task.groups));
        };
        switch (task.pass) {
        case CloudStep::noise: {
            const auto n = unsigned(low.maps[set].schedule.sizes().noise);
            list.before.push_back(SkyList::pass(CLOUD_MAKE_NOISE, {{block}, {CLOUD_NOISE_WORK}}, task.groups));
            list.before.push_back(SkyList::place(CLOUD_NOISE_WORK, {CLOUD_NOISE, 0}, {n, n, n / Low::SLABS}, {0, 0, unsigned(task.tiles.size.z)}));
            break;
        }
        case CloudStep::noiseLevel:
            list.before.push_back(SkyList::pass(CLOUD_NOISE_LEVEL, {{CLOUD_NOISE, level - 1}, {block}, {CLOUD_NOISE_WORK}}, task.groups));
            list.before.push_back(SkyList::place(CLOUD_NOISE_WORK, {CLOUD_NOISE, level}, glm::uvec3(unsigned(task.tiles.size.w))));
            break;
        case CloudStep::boxes: map(CLOUD_MAKE_NEAR, CLOUD_NEAR + set); break;
        case CloudStep::storms: map(CLOUD_MAKE_STORM, low.bodies); break;
        case CloudStep::columns: map(CLOUD_MAKE_FAR, CLOUD_FAR + set); break;
        case CloudStep::high: map(CLOUD_MAKE_HIGH, CLOUD_HIGH); break;
        }
    }
    void run(std::uint32_t shape, std::uint32_t set) {
        for (const auto& task : tasks)
            run(shape, task, set);
    }
    // Updates blocks of the light volume of a set.
    void light(const SkyFrame& frame, const CloudFrame& f, std::uint32_t set, std::span<const glm::vec4> blocks) {
        if (blocks.empty())
            return;
        const auto sky = list.add(frame), full = list.add(f);
        for (const auto& block : blocks) {
            auto l = lamp;
            l.block = block;
            list.before.push_back(SkyList::pass(CLOUD_MAKE_DEPTHS, {{sky}, {full}, {CLOUD_NOISE}, {CLOUD_NEAR + set}, {CLOUD_FAR + set}, {CLOUD_HIGH}, {list.add(l)}, {CLOUD_DEPTHS + set}, {low.bodies}},
                                                {CloudDepths::side / 2, CloudDepths::side, 1}));
        }
    }
    [[nodiscard]] static SkyItem farItem(const CloudSizes& z) { return {"Columns of clouds", SkyShape::layers, SkyFormat::half4, {unsigned(z.across), unsigned(z.across), 2}}; }
    [[nodiscard]] static SkyItem nearItem(const CloudSizes& z) {
        const unsigned depth = unsigned(std::max(1, z.layers())), columns = depth > 1 ? unsigned(z.columns) : 1;
        return {"Clouds near the camera", SkyShape::layers, SkyFormat::byte4, {columns, columns, depth}};
    }
    [[nodiscard]] static SkyItem lightItem() {
        return {"Light in clouds", SkyShape::volume, SkyFormat::byte4, {CloudDepths::wide, CloudDepths::wide, CloudDepths::high * CloudDepths::levels}};
    }
    // Advances the generation of the second map set. Allocation is also spread over several frames.
    void makeNext(const render::OpenSky& s, const SkyFrame& frame) {
        const std::uint32_t other = 1 - low.at;
        auto& after = low.maps[other];
        const auto& sizes = after.schedule.sizes();
        const std::array<std::pair<std::uint32_t, SkyItem>, 7> room{{
            {CLOUD_FAR + other, farItem(sizes)}, {CLOUD_NEAR + other, nearItem(sizes)}, {CLOUD_DEPTHS + other, lightItem()},
            {CLOUD_SHADOWS, items[CLOUD_SHADOW]}, {CLOUD_SHADOWS + 1, items[CLOUD_SHADOW]},
            {CLOUD_SKYLIGHTS, items[CLOUD_SKYLIGHT]}, {CLOUD_SKYLIGHTS + 1, items[CLOUD_SKYLIGHT]}}};
        if (low.change <= ROOM) {
            for (std::size_t i = std::size_t(low.change - 1); i < room.size(); i += i < 2 ? room.size() : 1)
                items[room[i].first] = room[i].second;
        }
        const auto f = shape(other, s, {s.driftX, s.driftZ});
        const auto block = list.add(f);
        const bool stormy = low.change <= ROOM || makeStorms(other, block, 12 * FINER / parts(secondsOf(frame)));
        if (low.change > TILES) { // Tiles that entered the area since.
            after.schedule.frame(f, tasks, {}, true, false);
            run(block, other);
        }
        for (int left = parts(secondsOf(frame)); left > 0; --left) {
            const bool tiles = low.change > ROOM && low.change <= TILES, lights = low.change > TILES && low.change <= LIT;
            if (tiles && low.part < FINER) {
                after.schedule.start(f, low.change - ROOM - 1, tasks, low.part, FINER);
                run(block, other);
            } else if (lights) {
                const auto upTo = [&](int part) { return CloudDepths::blocks * unsigned((low.change - TILES - 1) * FINER + part) / (SHARES * FINER); };
                light(frame, f, other, CloudDepths::due(upTo(low.part), upTo(low.part + 1) - upTo(low.part)));
            }
            if ((tiles || lights) && ++low.part < FINER)
                continue;
            if (low.change == TILES && !stormy) // The lighting needs complete storm volumes.
                break;
            low.change += low.change <= DRAWN, low.part = 0;
            if (!(low.change > ROOM + 1 && low.change <= LIT))
                break;
        }
    }
    // Generates the storm volumes of a set over the given number of frames. Returns true when all are complete.
    bool makeStorms(std::uint32_t set, std::uint32_t shape, int frames) {
        auto& maps = low.maps[set];
        const int tiles = maps.schedule.stormTiles(), some = (tiles + frames - 1) / frames;
        bool all = true;
        for (std::size_t i = 0; i < maps.made.size(); ++i) {
            if (maps.clouds.storms[i].radius <= 0)
                continue;
            if (maps.made[i] < tiles) {
                maps.schedule.storm(int(i), maps.made[i], some, tasks);
                run(shape, set);
                maps.made[i] += some;
            }
            all &= maps.made[i] >= tiles;
        }
        return all;
    }
    // Allocates storm volumes only for existing storms.
    void roomForStorms(const CloudSizes& sizes) {
        const std::uint32_t old = low.bodies, other = old == CLOUD_STORMS ? CLOUD_STORMS_MORE : CLOUD_STORMS;
        items[other].size = {}; // The copy from it ran in the last frame.
        int slots = 0;
        for (std::uint32_t set = 0; set < 2; ++set)
            for (std::size_t i = 0; i < 4 && (set == low.at || low.change > 0); ++i)
                if (low.maps[set].clouds.storms[i].radius > 0)
                    slots = std::max(slots, low.maps[set].slots[i] + 1);
        const auto wanted = unsigned(sizes.stormLayers(slots));
        const auto columns = unsigned(sizes.stormColumns());
        const bool holds = items[old].size.x == columns;
        if (wanted == 0)
            items[old] = {"No storm", SkyShape::layers, SkyFormat::byte4, {1, 1, 1}};
        else if (!holds)
            items[old] = {"Storms", SkyShape::layers, SkyFormat::byte4, {columns, columns, wanted}};
        else if (items[old].size.z < wanted) {
            low.bodies = other;
            items[other] = {"Storms", SkyShape::layers, SkyFormat::byte4, {columns, columns, wanted}};
            list.before.push_back(SkyList::copy(old, other, items[old].size, {0, 0, 0}));
        } else if (low.tidy) {
            auto& maps = low.maps[low.at];
            const auto each = unsigned(sizes.stormLayers(1)), many = unsigned(std::ranges::count_if(maps.clouds.storms, [](const auto& storm) { return storm.radius > 0; }));
            if (each * many < items[old].size.z) {
                low.bodies = other;
                items[other] = {"Storms", SkyShape::layers, SkyFormat::byte4, {columns, columns, each * many}};
                unsigned to = 0;
                for (std::size_t i = 0; i < 4; ++i)
                    if (maps.clouds.storms[i].radius > 0) {
                        list.before.push_back(SkyList::copy(old, other, {columns, columns, each}, {0, 0, each * to}, each * unsigned(maps.slots[i])));
                        maps.slots[i] = int(to++);
                    }
            }
        }
        low.tidy = false;
        if (!holds)
            low.maps[0].made = low.maps[1].made = {};
    }
    void makeLow(const render::OpenSky& s, const SkyFrame& frame, bool once) {
        const std::uint32_t at = low.at;
        auto& schedule = low.maps[at].schedule;
        const auto& sizes = schedule.sizes();
        const auto n = unsigned(sizes.noise), kinds = unsigned(sizes.high);
        items[CLOUD_NOISE] = {"Cloud noise", SkyShape::volume, SkyFormat::byte2, {n, n, n}, unsigned(sizes.noiseLevels())};
        items[CLOUD_NOISE_WORK] = {"Cloud noise in work", SkyShape::numbers, SkyFormat::half4, {low.step <= Low::SLABS ? 256 * n * n / 4 : 0, 1, 1}};
        items[CLOUD_FAR + at] = farItem(sizes), items[CLOUD_NEAR + at] = nearItem(sizes), items[CLOUD_DEPTHS + at] = lightItem();
        items[CLOUD_HIGH] = {"Kinds of clouds", SkyShape::layers, SkyFormat::half4, {kinds, kinds, 2}};
        items[CLOUD_MAP] = {"No map of clouds", SkyShape::flat, SkyFormat::byte4, {1, 1, 1}};
        roomForStorms(sizes);
        const bool made = low.step >= Low::STEPS;
        cloud.place.w = sizes.boxes > 0 ? low.ready : 0;
        const auto block = low.change > 0 ? shape(at, s, {s.driftX, s.driftZ}) : cloud;
        const auto maps = list.add(block);
        // Storms are generated with the boxes, and the lighting waits for them. After a quality change they are
        // generated at once.
        const bool stormy = once || (low.step > Low::SLABS + Low::WIDE && makeStorms(at, maps, made ? 1 : 12));
        std::vector<glm::vec4> blocks; // Blocks of the light volume to update.
        // At a cut with different lighting the whole light volume is recomputed before the panorama. The same applies
        // to an unfinished one.
        if (once && (low.step < Low::STEPS || renew))
            low.step = std::min(low.step, Low::STEPS - Low::LIGHT);
        while (low.step < Low::STEPS && (stormy || low.step <= Low::SLABS + Low::WIDE)) {
            const int step = low.step++, wide = step - Low::SLABS - 1, lights = wide - Low::WIDE;
            if (step <= Low::SLABS) {
                schedule.noise(tasks);
                if (step < Low::SLABS) {
                    run(maps, tasks[std::size_t(step)], at);
                } else {
                    tasks.erase(tasks.begin(), tasks.begin() + Low::SLABS);
                    run(maps, at);
                }
            } else if (lights < 0) {
                schedule.start(cloud, wide, tasks);
                run(maps, at);
            } else {
                const auto all = CloudDepths::everything();
                const auto part = [&](int k) { return all.begin() + long(all.size()) * k / Low::LIGHT; };
                blocks.insert(blocks.end(), part(lights), part(lights + 1));
            }
            if (!once)
                break;
        }
        if (once)
            makeStorms(at, maps, 1);
        low.begun = low.step >= Low::STEPS;
        // Generate the boxes, then update a few tiles of every map per frame.
        if (low.step > Low::SLABS + Low::WIDE) {
            if (low.box >= CloudSchedule::startSteps)
                low.ready = std::min(1.f, low.ready + FADE);
            while (low.box < CloudSchedule::startSteps) {
                schedule.start(cloud, low.box++, tasks);
                run(maps, at);
                if (!once && !tasks.empty()) // Tiers with fewer boxes have empty steps.
                    break;
            }
            if (once)
                low.ready = 1;
        }
        if (made) {
            const auto way = glm::vec2(frame.forward.x, frame.forward.z);
            schedule.frame(block, tasks, frame.forward.w > 0 ? glm::vec2(0) : way, low.change > 0);
            run(maps, at);
        }
        if (low.change > 0)
            makeNext(s, frame);
        if (made && (low.change <= TILES + 1 || low.change > LIT)) {
            // One block of the light volume per frame follows a normal day cycle. More blocks are updated when the
            // light moves faster, all of them within a few frames after a jump. At a cut and for new maps the volume is
            // already up to date.
            const auto light = glm::vec3(lamp.toLight);
            if (litFrom == glm::vec3(0) || !blocks.empty())
                litFrom = light, due = 0;
            due = std::min(float(CloudDepths::blocks), due + glm::degrees(glm::distance(light, litFrom)) * CloudDepths::blocks / CloudDepths::behind);
            litFrom = light;
            // On the low tier the light volume and the sky panorama are updated in alternate frames.
            if (blocks.empty() && (s.tier != render::SkyTier::low || row % PACE != 0 || once)) {
                const unsigned many = std::clamp(unsigned(std::ceil(due)), cloudTier(s.tier).blocks, once ? CloudDepths::blocks : CloudDepths::most);
                blocks = CloudDepths::due(lit, many);
                lit = (lit + many) % CloudDepths::blocks, due = std::max(0.f, due - float(many));
            }
        }
        auto full = block;
        full.place.w = sizes.boxes > 0 ? low.ready : 0; // At a cut the lighting uses the boxes immediately.
        light(frame, full, at, blocks);
        if (low.change > LIT)
            light(frame, shape(1 - at, s, {s.driftX, s.driftZ}), 1 - at, blocks);
    }
    void makeHigh(const render::OpenSky& s, const SkyFrame& frame, bool once) {
        const auto steps = bake.due(s, once);
        for (std::uint32_t i = 0; i < highMaps; ++i) {
            const auto map = HighMap(i);
            const auto [size, levels] = highSize(map, s.tier);
            const bool there = highLasts(map) || !steps.empty();
            items[HIGH_SEED + i] = {"Map of high clouds", SkyShape::flat, SkyFormat::byte4, there ? glm::uvec3(size, size, 1) : glm::uvec3(0), levels};
        }
        if (steps.empty())
            return;
        const auto f = highFrame(s, frame);
        for (const auto& step : steps) {
            const std::uint32_t to = HIGH_SEED + std::uint32_t(step.map);
            const glm::uvec3 groups{step.groups(), step.groups(), 1};
            const auto block = list.add(highStep(f, step, s.highClouds.seed));
            if (step.level) {
                list.before.push_back(SkyList::pass(HIGH_MAKE_LEVEL, {{block}, {to, step.level - 1}, {to, step.level}}, groups));
                continue;
            }
            switch (step.map) {
            case HighMap::seed: list.before.push_back(SkyList::pass(HIGH_MAKE_SEED, {{block}, {to, 0}}, groups)); break;
            case HighMap::hair: list.before.push_back(SkyList::pass(HIGH_MAKE_HAIR, {{block}, {HIGH_SEED}, {to, 0}}, groups)); break;
            case HighMap::strands: list.before.push_back(SkyList::pass(HIGH_MAKE_STRANDS, {{block}, {HIGH_SEED}, {HIGH_HAIR}, {to, 0}}, groups)); break;
            case HighMap::fibres: list.before.push_back(SkyList::pass(HIGH_MAKE_FIBRES, {{block}, {HIGH_SEED}, {HIGH_STRANDS}, {to, 0}}, groups)); break;
            case HighMap::cells: list.before.push_back(SkyList::pass(HIGH_MAKE_CELLS, {{block}, {to, 0}}, groups)); break;
            case HighMap::wide: list.before.push_back(SkyList::pass(HIGH_MAKE_WIDE, {{block}, {to, 0}}, groups)); break;
            }
        }
    }
    // Updates the cloud shadow map around the window camera and the light between the clouds.
    void shade(const render::OpenSky& s, const Shared& with, bool fresh) {
        constexpr unsigned rows = cloudShadowSide / SHARES;
        const glm::uvec3 groups{cloudShadowSide / 8, (fresh ? cloudShadowSide : rows) / 8, 1};
        const auto l = lamp;
        const glm::vec2 add = glm::vec2(cloud.place) + glm::vec2(l.shadow); // Offset from the scene to the map in kilometres.
        // Writes rows of the shadow map of a set into one of the buffers.
        const auto make = [&](std::uint32_t set, std::uint32_t shape, std::uint32_t to, float plane, unsigned first) {
            auto now = lamp;
            now.part.x = float(first), now.shadow.w = plane;
            if (with.lows)
                list.before.push_back(SkyList::pass(CLOUD_MAKE_SHADOW, {{with.sky}, {shape}, {CLOUD_NOISE}, {CLOUD_NEAR + set}, {CLOUD_FAR + set}, {CLOUD_HIGH}, {list.add(now)}, {to}, {low.bodies}}, groups));
            if (with.highs) {
                const HighWork work{{float(first), cloudShadowSide, 0, with.lows ? 0 : 1}, {add, l.shadow.z, plane}, {glm::vec2(centre / 1000.), 0, 1}};
                list.before.push_back(SkyList::pass(HIGH_SHADOW, {{with.sky}, {with.thin}, {HIGH_FIBRES}, {HIGH_CELLS}, {HIGH_WIDE}, {list.add(work)}, {to}}, groups));
            }
        };
        const int made = low.change - 1 - TILES; // Shadow parts of the next maps due by this frame.
        if (!with.lows || fresh || (made <= int(SHARES) && low.shaded >= made)) {
            make(low.at, with.shape, CLOUD_SHADOW, l.shadow.w, fresh ? 0 : turn % SHARES * rows);
        } else if (made <= int(SHARES)) { // At most one part per frame.
            const auto after = shape(1 - low.at, s, {s.driftX, s.driftZ});
            make(1 - low.at, list.add(after), CLOUD_SHADOWS + 1, after.heaps.y, unsigned(low.shaded++) * rows);
        } else { // Alternating, so that both follow the sun during the crossfade.
            const auto& look = with.sets[turn % 2];
            make(turn % 2, look.shape, look.shadow, look.plane, turn / 2 % SHARES * rows);
        }
        if (with.lows && made >= int(SHARES)) {
            const auto mix = [&](float share, std::uint32_t from, std::uint32_t to) {
                const CloudTurn t{{share, cloudShadowSide * cloudShadowSide, 0, 0}};
                list.before.push_back(SkyList::pass(CLOUD_SHADOW_TURN, {{list.add(t)}, {from}, {CLOUD_SHADOWS + 1}, {to}}, {64, cloudShadowSide * cloudShadowSide / 4096, 1}));
            };
            if (made == int(SHARES)) // Copies the current shadow.
                mix(0, CLOUD_SHADOW, CLOUD_SHADOWS);
            else
                mix(low.share, CLOUD_SHADOWS, CLOUD_SHADOW);
        }
        const auto around = [&](const Shared::Set& set) {
            auto now = lamp;
            now.shadow.w = set.plane;
            list.before.push_back(SkyList::pass(CLOUD_MAKE_SKYLIGHT, {{with.sky}, {set.shape}, {list.add(now)}, {CLOUD_THROUGH}, {CLOUD_AGAIN}, {set.shadow}, {set.skylight}}, {1, 1, 1}));
        };
        if (with.lows)
            around({with.shape, 0, CLOUD_SKYLIGHT, CLOUD_SHADOW, l.shadow.w});
        for (std::uint32_t set = 0; set < 2 && low.change > LIT; ++set)
            around(with.sets[set]);
        CloudHead h;
        h.middle = glm::vec2(centre);
        h.plane = 1000 * l.shadow.w + s.air.seaLevel, h.perMetre = .001f / l.shadow.z;
        h.way = glm::vec2(l.toLight.x, l.toLight.z) / std::max(.03f, l.toLight.y);
        h.across = cloudShadowSide, h.sea = s.air.seaLevel;
        h.add = 1000.f * add;
        const auto& c = s.highClouds;
        h.levels = with.lows ? glm::vec2(cloud.reach) : glm::vec2(c.ripplesHeight - c.ripplesThickness, c.cirrusHeight) / 1000.f;
        h.low = with.lows;
        h.flash = flashHead(lightning);
        list.before.push_back(SkyList::pass(CLOUD_SHADOW_HEAD, {{list.add(h)}, {CLOUD_SKYLIGHT}, {CLOUD_SHADOW}}, {1, 1, 1}));
    }
    // Updates the next rows of the sky panorama, or all of them. The cost of a dispatch is set by its longest ray, so
    // rows are traced only every second frame, with long steps. Clouds beyond the ray range cover only two texels above
    // the horizon.
    void wholeSky(SkyFrame frame, const Shared& with, unsigned side, bool fresh, float gain) {
        if (fresh) {
            older = newer = 0, next = 1;
            row = 0;
            gains.fill(gain);
        } else if (row == SHARES * PACE) {
            older = newer, newer = next, next = 3 - older - newer;
            row = 0;
        }
        const unsigned to = fresh ? newer : next, rows = side / SHARES;
        if (!fresh && row == 0)
            gains[next] = gain;
        if (!fresh && row % PACE != 0) {
            ++row;
            return;
        }
        if (fresh || row == 0) // All parts of a panorama use the crossfade weight predicted for the time it is displayed.
            pictured = std::clamp(low.share + (fresh ? 0 : low.rate * float(int(2 * SHARES * PACE) - ahead(secondsOf(frame)))), 0.f, 1.f);
        if (low.change <= LIT)
            pictured = 0;
        const bool blends = with.lows && pictured > 0 && pictured < 1;
        items[CLOUD_BEFORE] = {"Sky before a change", SkyShape::flat, SkyFormat::half4, {low.change > LIT ? side : 0, side, 1}};
        frame.clock.w = gains[to];
        const auto sky = list.add(frame);
        const bool both = with.lows && with.highs;
        if (both)
            items[CLOUD_STRIP] = {"High clouds in work", SkyShape::flat, SkyFormat::half4, {side, rows, 1}};
        const glm::uvec3 groups{side / 8, rows / 8, 1};
        const std::uint32_t result = CLOUD_WHOLE + to, strip = both ? CLOUD_STRIP : CLOUD_NOTHING;
        for (unsigned i = fresh ? 0 : row / PACE, end = fresh ? SHARES : i + 1; i < end; ++i) {
            if (with.highs) {
                const HighWork work{{i * rows, side, both ? 0 : i * rows, both ? 0 : 1}, {}, {0, 0, 0, gains[to] / gain}};
                list.before.push_back(SkyList::pass(HIGH_WHOLE, {{sky}, {with.thin}, {HIGH_AIR}, {HIGH_FIBRES}, {HIGH_CELLS}, {HIGH_WIDE}, {HIGH_OPTICS}, {list.add(work)},
                                                                 {both ? strip : result}}, groups));
            }
            if (with.lows) {
                auto l = lamp;
                l.part.x = float(i * rows);
                l.march = {64, 2, 45, 3}; // Two light steps would underestimate the ground irradiance below broken clouds by 4 %.
                const auto make = [&](std::uint32_t set, float before, std::uint32_t out) {
                    const auto& look = with.sets[set];
                    l.trace = {side, side, before, 0}, l.shadow.w = look.plane;
                    list.before.push_back(SkyList::pass(CLOUD_MAKE_WHOLE, {{sky}, {look.shape}, {CLOUD_NOISE}, {CLOUD_NEAR + set}, {CLOUD_FAR + set}, {CLOUD_HIGH}, {list.add(l)}, {CLOUD_DEPTHS + set},
                                                                           {CLOUD_THROUGH}, {CLOUD_AGAIN}, {look.skylight}, {look.shadow}, {HIGH_OPTICS}, {look.rain}, {strip}, {out}, {low.bodies},
                                                                           {before > 0 ? CLOUD_BEFORE : CLOUD_NOTHING}}, groups));
                };
                if (blends)
                    make(low.at, 0, CLOUD_BEFORE);
                make(pictured > 0 ? 1 - low.at : low.at, blends ? 1 - pictured : 0.f, result);
            }
        }
        if (!fresh)
            ++row;
    }
    // Traces the low clouds of a view. During a weather crossfade each set has its own image with half the ray rate.
    void march(unsigned slot, const render::OpenSky& s, const Shared& with, const Inputs& in, bool fresh) {
        auto& view = views[slot];
        const auto tier = cloudTier(s.tier);
        const auto part = [&](unsigned by) { return (in.size + by - 1u) / by; };
        const glm::uvec2 traces = part(tier.ratio), kept = tier.places(in.size), wide = (traces + 1u) / 2u;
        const std::uint32_t base = CLOUD_VIEWS + CLOUD_OWN * slot, at = low.at;
        const bool both = low.change > LIT;
        if (!both)
            view.rays[1 - at] = 0;
        for (std::uint32_t i = 0; i < CLOUD_OWN; ++i) {
            const bool needed = both || (i < CLOUD_TRACE ? i < 2 || i == view.held[at] : (i - CLOUD_TRACE) / CLOUD_NEXT == at);
            const SkyItem wants = i < CLOUD_TRACE ? SkyItem{"Clouds of a view", SkyShape::flat, SkyFormat::bits2, {needed ? kept : glm::uvec2(0), 1}}
                                                  : SkyItem{"Rays through clouds", SkyShape::flat, SkyFormat::half4, {needed ? traces : glm::uvec2(0), 1}};
            fresh |= needed && items[base + i].wanted() && !items[base + i].same(wants);
            items[base + i] = wants;
        }
        grow(CLOUD_COVER, "Farthest surface", SkyFormat::single, traces);
        grow(CLOUD_SHAFTS, "Shafts of light", SkyFormat::half4, wide);
        grow(CLOUD_AROUND, "Neighbours of rays", SkyFormat::bits4, traces);
        if (fresh)
            view.rays = {};
        auto l = lamp;
        l.trace = {traces, cloudRay(tier, view.frames)};
        l.march = tier.march;
        // The ray history stores exposed radiance, so it is rescaled by the exposure changes since.
        view.gains = view.rays[at] > 0 ? glm::vec4(in.gain, view.gains.x, view.gains.y, view.gains.z) : glm::vec4(in.gain);
        l.exposed = in.gain / view.gains;
        const auto light = list.add(l);
        const glm::uvec3 traced{(traces + 7u) / 8u, 1};
        list.before.push_back(SkyList::pass(CLOUD_MAKE_SHAFTS, {{with.sky}, {with.shape}, {light}, {CLOUD_THROUGH}, {CLOUD_AGAIN}, {CLOUD_SKYLIGHT}, {CLOUD_SHADOW}, {CLOUD_SHAFTS}},
                                            {(wide + 7u) / 8u, 1}));
        shafts = CLOUD_SHAFTS, over.used.z = float(wide.x), over.used.w = float(wide.y);
        list.after.push_back(SkyList::pass(in.many ? CLOUD_COVER_MANY : CLOUD_MAKE_COVER, {{with.sky}, {light}, {CLOUD_DEPTH}, {CLOUD_COVER}}, traced));
        for (std::uint32_t i = 0; i < (both ? 2u : 1u); ++i) {
            const std::uint32_t set = i == 0 ? at : 1 - at, trace = base + CLOUD_NEXT * set + CLOUD_TRACE, places = trace + 1, spots = trace + 2;
            // The free item receives the new image. A new image binds the history of the other set without using it.
            const bool known = view.rays[set] > 0;
            const std::uint32_t before = base + view.held[known ? set : at];
            std::uint32_t free = 0;
            while (free == view.held[at] || (view.rays[1 - at] > 0 && free == view.held[1 - at]))
                ++free;
            l.rebuilt = {kept, tier.rebuilt, known ? tier.kept : 0.f};
            // Interleaved ray groups would show clouds that fade in or out within a second as a block pattern.
            const float turns = float((both ? 2 : 1) * tier.turns);
            l.block.z = set != at && low.change <= DRAWN ? -turns : known && low.stands() ? turns : 1.f;
            const auto& look = with.sets[set];
            l.shadow.w = look.plane;
            const auto rays = list.add(l);
            list.after.push_back(SkyList::pass(CLOUD_MARCH, {{with.sky}, {look.shape}, {CLOUD_NOISE}, {CLOUD_NEAR + set}, {CLOUD_FAR + set}, {CLOUD_HIGH}, {rays}, {CLOUD_DEPTHS + set}, {CLOUD_THROUGH},
                                                             {CLOUD_AGAIN}, {look.skylight}, {CLOUD_COVER}, {look.shadow}, {HIGH_OPTICS}, {look.rain}, {before}, {spots}, {trace}, {places}, {low.bodies}}, traced));
            list.after.push_back(SkyList::pass(CLOUD_MAKE_AROUND, {{with.sky}, {look.shape}, {rays}, {trace}, {places}, {spots}, {CLOUD_AROUND}}, traced));
            list.after.push_back(SkyList::pass(CLOUD_REBUILD, {{with.sky}, {look.shape}, {rays}, {trace}, {places}, {before}, {CLOUD_AROUND}, {spots}, {base + free}},
                                               {(kept + 7u) / 8u, 1}));
            view.held[set] = free, ++view.rays[set];
            for (std::uint32_t k = i; k < 2; ++k)
                picture[k] = base + free, distances[k] = spots;
        }
        over.rays = {kept, glm::vec2(in.size) / glm::vec2(kept)};
        over.spot = {(.5f - glm::vec2(l.trace.z, l.trace.w)) / glm::vec2(traces), 0, low.share};
        marched = true;
        ++view.frames;
    }

    std::vector<View> views;
    Low low;
    HighBake bake;
    float highGrown = 0;
    std::vector<CloudTask> tasks;
    CloudFrame cloud;
    CloudLamp lamp;
    FlashPlaces flash; // Current lightning.
    glm::dvec2 centre{0}, moved{0}; // Window camera position and wind displacement at that time, in metres.
    Seen seen;
    render::SkyTier shown = render::SkyTier::off;
    std::array<float, 3> gains{1, 1, 1}; // Exposure of the three sky panoramas.
    unsigned older = 0, newer = 0, next = 1, turn = 0, idle = 0;
    unsigned row = 0; // Frame within the update cycle of the sky panorama.
    unsigned lit = 0; // Next block of the light volume.
    float due = 0;    // Blocks that are outdated because the light moved.
    glm::vec3 litFrom{0};
    unsigned behind = 0; // Frames until the last light change has fully propagated.
    bool renew = false;  // Recompute all lighting this frame.
    float pictured = 0;  // Crossfade weight used by the panorama in progress.
    bool begun = false;  // Shadow map and panorama are valid.
};

} // namespace raysynapse::gpu::detail
