#pragma once
// What the clouds of Quality::openSky do in each frame of a view, as a list of passes that both devices run: see
// sky-graph.hpp. Low clouds are open-sky-cloud-*.slang and high ones open-sky-high-*.slang. GPU-free. See docs/open-sky.md.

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

namespace engine::gpu::detail {
// Mirrors CloudLamp in the shaders: light, maps and sizes of one frame.
struct CloudLamp {
    glm::vec4 toLight{0};              // Unit, toward the sun or the moon. w: radius of its disc.
    glm::vec4 power{0};                // Its illuminance above the air. w: how fast the weather changes, 0 to 1.
    std::array<glm::vec4, 3> place{};  // Light volume, one level each.
    glm::vec4 block{0};                // The block of it that this pass renews. For the rays of a view, z: frames from turn to turn of a group.
    glm::vec4 shadow{0};               // Map of cloud shadow: kilometres to add to the air frame, its width, height of its plane.
    glm::vec4 part{0};                 // First row that this frame renews, texels across, middle of the maps in the air frame.
    glm::vec4 march{0};                // Longest step count, factor on a step, range in kilometres, live steps to the light.
    glm::vec4 trace{0};                // Traced pixels across and down, place of the sample in its pixel.
    glm::vec4 rebuilt{0};              // Rebuilt pixels across and down, pixels of the view that one is wide, rays that history holds.
    glm::vec4 depth{0};                // Turns the depth buffer into metres along the axis.
    std::array<glm::vec4, 6> flash{}; // Lightning now, as FlashPlaces::places in open-sky-bolt.hpp.
    glm::vec4 exposed{1};              // Exposure of this frame over that of the last ones of the view, from itself on.
};
static_assert(sizeof(CloudLamp) == 304);

// Mirrors HighWork in open-sky-high-picture.slang.
struct HighWork {
    glm::vec4 rows{0};  // First row in work, texels across, row of the result, 1 without low clouds.
    glm::vec4 place{0}; // Map of cloud shadow: kilometres to add to the scene, its width, height of its plane.
    glm::vec4 eye{0};   // Its middle in the scene, kilometres. w: exposure of the result over that of the view.
};
static_assert(sizeof(HighWork) == 48);

// Mirrors CloudOver in open-sky-over.slang and open-sky-picture.slang.
struct CloudOver {
    glm::vec4 depth{0}; // As CloudLamp::depth.
    glm::vec4 whole{0}; // xy: exposure of this view over that of the two pictures of the whole sky. z: share of the second.
    glm::vec4 moved{0}; // Kilometres that the clouds have moved since the last frame, x and z. z: as spot.z, for the second picture.
    glm::vec4 flash{0}; // Light of lightning now, exposed.
    glm::vec4 used{0};  // Texels that belong to this view: of the high clouds, of the shafts of light.
    glm::vec4 rays{0};  // Places that keep a ray, across and down, and how many pixels one spans.
    // xy: from a point of the view to where the rays of this frame hold their distances. z: extinction per kilometre of what falls around the
    // eye. w: how far the picture has gone over to the second one.
    glm::vec4 spot{0};
};
static_assert(sizeof(CloudOver) == 112);

// The head of the map of cloud shadow but for what the pass adds. See CLOUD_HEADER in fog.slang.
struct CloudHead {
    glm::vec2 middle{0};            // Metres of the scene.
    float plane = 0, perMetre = 0;  // Height of its plane there, 1/width.
    glm::vec2 way{0};               // Metres toward x and z for each metre of height.
    std::uint32_t across = 0;
    float sea = 0;                  // Metres of the scene.
    glm::vec2 add{0}, unused{0};    // Metres.
    glm::vec2 levels{0};            // Kilometres above the sea.
    std::uint32_t low = 0, end = 0; // Whether there are low clouds.
    FlashHead flash;                // Lightning at this moment.
};
static_assert(sizeof(CloudHead) == 112);

// Mirrors CloudTurn in open-sky-cloud-head.slang.
struct CloudTurn {
    glm::vec4 share{0}; // Of the second map of shadow. y: texels in one.
};

inline constexpr unsigned cloudHeader = 16;      // Elements of 8 bytes before the texels of the shadow map, CLOUD_HEADER in fog.slang.
inline constexpr unsigned cloudShadowSide = 512; // Texels along a side.
inline constexpr std::uint64_t cloudShadowBytes = 8ull * (cloudHeader + cloudShadowSide * cloudShadowSide);

// Turns the depth that `vp` draws into metres along the axis, for either direction of depth.
inline glm::vec4 cloudDepth(const glm::mat4& vp, glm::vec3 eye, glm::vec3 forward) {
    const auto at = [&](double metres) { return glm::dmat4(vp) * glm::dvec4(glm::dvec3(eye) + metres * glm::dvec3(forward), 1); };
    const auto one = at(1), two = at(2);
    return glm::vec4(two.z - one.z, 2 * one.z - two.z, two.w - one.w, 2 * one.w - two.w);
}

// Images and buffers. The first ones belong to others.
enum CloudItem : std::uint32_t {
    CLOUD_THROUGH, CLOUD_AGAIN, CLOUD_VIEW, CLOUD_HAZE, CLOUD_DEPTH, CLOUD_GIVEN,
    CLOUD_NOTHING = CLOUD_GIVEN, // One texel of zeros, for a picture that is not there.
    CLOUD_NOISE, CLOUD_NOISE_WORK, CLOUD_STORMS, CLOUD_STORMS_MORE, CLOUD_HIGH, CLOUD_MAP, CLOUD_SKYLIGHT, CLOUD_SHADOW,
    CLOUD_NEAR, CLOUD_FAR = CLOUD_NEAR + 2, CLOUD_DEPTHS = CLOUD_FAR + 2, // Two of each, see CloudWork::Maps.
    // Shadow and light of the weather that goes and of the next, while CLOUD_SHADOW goes from one to the other.
    CLOUD_SHADOWS = CLOUD_DEPTHS + 2, CLOUD_SKYLIGHTS = CLOUD_SHADOWS + 2,
    CLOUD_WHOLE = CLOUD_SKYLIGHTS + 2, CLOUD_BEFORE = CLOUD_WHOLE + 3, CLOUD_STRIP,
    HIGH_SEED, HIGH_HAIR, HIGH_STRANDS, HIGH_FIBRES, HIGH_CELLS, HIGH_WIDE, HIGH_OPTICS, HIGH_AIR, HIGH_SKY,
    CLOUD_COVER, CLOUD_SHAFTS, CLOUD_AROUND,
    CLOUD_VIEWS
};
// What each view keeps from frame to frame: its rays, now and in the last frame, then what was traced last and where the
// clouds in it are. While the weather goes over to the next there are two such pictures. So the last three are there twice,
// and one more item for rays is enough: a picture frees one when it is new.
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
// Numbers and registers as open-sky-cloud-shape.slang, open-sky-cloud-light.slang and open-sky-high.slang have them.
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
// The maps of the high clouds, then what draws them.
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
// Clouds that appear in play gain their density in such steps that their opacity grows evenly. `share`: 0 to 1.
inline float cloudGrown(float share, float steps) { return share >= 1 ? 1.f : std::exp2(steps * (share - 1)); }

// The same on both devices. One for a pipeline.
class CloudWork {
  public:
    struct Inputs {
        glm::uvec2 size{0};
        float gain = 1;
        glm::vec4 depth{0}; // Turns the depth of the scene into metres along the axis.
        float held = 0;     // Share of the rain that the air of the view shows below a closed sky, see rainInAir().
        bool many = false;  // It has four samples.
        bool cut = false;
        bool drives = false; // The light of the sky belongs to this view.
        bool ready = false;  // The programs are there.
    };
    // Changes to `items` count from the next list on: make what is new and drop what lost its size, then run it.
    std::vector<SkyItem> items;
    SkyList list;
    CloudOver over;
    std::array<std::uint32_t, 2> whole{CLOUD_WHOLE, CLOUD_WHOLE}; // The two pictures of the whole sky to show.
    bool on = false;      // There are clouds in this frame.
    bool coming = false;  // Some are wanted that still have to be made.
    bool grows = false;   // Those that are made do not stand in full yet.
    bool own = false;     // The view has pictures of its own. Otherwise it shows the whole sky.
    bool marched = false; // One of them has the low clouds, which lie over surfaces too.
    // Of those. The second one is the next weather, or the same. `flashes`: the one with the storm that does.
    std::array<std::uint32_t, 2> picture{CLOUD_NOTHING, CLOUD_NOTHING}, distances{CLOUD_NOTHING, CLOUD_NOTHING};
    unsigned flashes = 0;
    std::uint32_t high = CLOUD_NOTHING, shafts = CLOUD_NOTHING;       // What the sky itself reads: high clouds, shafts of light.
    HighFrame highConstants{}; // The faded constants of the current view's high picture.
    bool mayFlash = false;                                            // A storm may flash at any moment.
    FlashLight lightning;                                             // What it brings to the camera and all around.
    std::vector<BoltPiece> bolts;                                     // Lightning over the clouds of the view. Empty most of the time.

    float held = 0; // Share of their rain that the air of the view shows.
    // Whether a sky needs the programs of the clouds, also for those that are on their way out of it.
    [[nodiscard]] bool wants(const render::OpenSky& s) const { return s.clouds.any() || s.highClouds.any() || leaves(); }
    // How much of the low clouds, and of what falls out of them, the rays of the view show. y: the picture of the whole sky, which
    // lies on the far plane alone.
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
        // Clouds that leave the sky take their time, but for a cut. Behind that nobody has seen them.
        if (in.drives && in.cut && !s.clouds.any())
            low.restart(), low.begun = false;
        const bool wantsLow = s.clouds.any() || leaves();
        const bool wantsHigh = s.highClouds.any();
        coming = (wantsLow && !low.whole()) || (wantsHigh && !bake.ready());
        // Clouds that a sky has from its start, or behind a cut, wait for the programs that draw them. The frame in which they
        // come is a cut then, not a change of weather. A sky that was seen without clouds gets them as weather.
        const bool wants = wantsLow || wantsHigh;
        view.arrives = wants && in.ready && view.unseen && !in.cut;
        view.unseen = wants && (view.arrives || (!in.ready && (view.unseen || in.cut)));
        if (!wants || !in.ready || view.arrives) {
            view.rays = {}, grows = wants;
            if (in.drives)
                low.grown = highGrown = 0;
            if (!coming && ++idle == 4 * unsigned(views.size()) + 120) // Clouds may come back soon.
                forget();
            return;
        }
        idle = 0;
        if (s.tier != shown) { // Pictures have other sizes, or there are none.
            shown = s.tier;
            for (std::size_t i = HIGH_SKY; i < items.size(); ++i)
                items[i].size = {};
            for (auto& each : views)
                each.rays = {};
        }
        // This one, "No storm" and "No map of clouds" are never written. They rely on a new image being zero.
        items[CLOUD_NOTHING] = {"No picture", SkyShape::flat, SkyFormat::half4, {1, 1, 1}};
        items[CLOUD_SKYLIGHT] = {"Light around clouds", SkyShape::numbers, SkyFormat::half4, {27 * 16, 1, 1}};
        items[CLOUD_SHADOW] = {"Cloud shadow", SkyShape::numbers, SkyFormat::half4, {unsigned(cloudShadowBytes), 1, 1}};

        // The maps rest in the moving air around the window. All of them are made at once where nobody sees the picture
        // stand still, behind a cut.
        bool once = in.cut;
        const glm::dvec2 drift(s.driftX, s.driftZ);
        const bool began = low.begun;
        if (in.drives) {
            const glm::dvec2 eye(frame.eye.x, frame.eye.z);
            if (glm::distance(eye - drift, centre - moved) > 1000 || (in.cut && !(low.change == 0 && keeps(low.maps[low.at], aloft(s, -1)))))
                low.restart();
            centre = eye, moved = drift;
            if (const auto sizes = cloudSizes(s.tier), old = low.maps[low.at].schedule.sizes(); !(sizes == old)) { // The frame below needs them.
                const bool wide = sizes.across != old.across || sizes.high != old.high;
                low.maps[low.at].schedule = CloudSchedule(sizes);
                leaveNext();
                if (wide || low.step < Low::STEPS) {
                    low.restart();
                    low.begun = false;
                }
                low.box = CloudSchedule::farSteps;
                if (sizes.noise != old.noise) // As a cut: one longer frame where a player chooses another quality.
                    low.step = 0, once |= began;
                low.ready = 0, low.maps[low.at].made = {};
                items[CLOUD_NEAR + low.at].size = items[CLOUD_STORMS].size = items[CLOUD_STORMS_MORE].size = {};
            }
            // Clouds that come in play grow over about a second.
            const float step = once ? 1.f : std::clamp(frame.clock.y, 1 / 90.f, 1 / 20.f);
            low.grown = wantsLow && low.begun ? std::min(1.f, low.grown + step) : 0.f;
            highGrown = wantsHigh && bake.ready() ? std::min(1.f, highGrown + step) : 0.f;
            if (wantsLow)
                weather(s, frame, once);
            place(s, frame, in, drift);
            if (!items[HIGH_OPTICS].wanted()) { // Rain has a bow too.
                items[HIGH_OPTICS] = {"Rings and bows", SkyShape::flat, SkyFormat::half4, {512, 5, 1}};
                const auto texels = skyOpticsTexels();
                list.before.push_back(list.fill(HIGH_OPTICS, items[HIGH_OPTICS], std::as_bytes(std::span(texels))));
            }
            // Light that a turn has not reached yet counts too: a game may set another hour a frame before its cut.
            const Seen there = now(s, frame);
            const bool other = differs(there);
            if (other) // Otherwise small steps would never add up.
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
        // One storm flashes at a time, and none before it is seen.
        flash = {};
        flashes = low.share > .5f;
        const auto& there = low.maps[flashes ? 1 - low.at : low.at].clouds.storms;
        for (std::size_t i = 0; i < s.clouds.storms.size() && wantsLow && flash.color == glm::vec4(0); ++i)
            if (there[i].radius > 0)
                flash = flashPlaces(render::skyStorm(s, i), s.time, s.air.seaLevel, flashUnit(s));
        const bool lows = wantsLow && low.begun, highs = wantsHigh && bake.ready();
        // Less and less while gaps open. It counts what is seen, not where the clouds of the game are already.
        held = in.held * glm::smoothstep(.6f, 1.f, glm::mix(low.maps[low.at].clouds.cover, low.maps[1 - low.at].clouds.cover, low.share));
        if (!lows && !highs)
            return;
        mayFlash = wantsLow && std::ranges::any_of(s.clouds.storms, [](const auto& one) { return one.radius > 0 && one.flashes > 0; });
        lightning = flashLight(flash, frame, s.air, fallsAround(s.clouds, s.air, glm::dvec3(frame.eye)));
        // Constants that all passes of the view share.
        place(s, frame, in, view.drifted ? view.drift : drift);
        // Not before the maps are made: they hold how dense the clouds are in the end.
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
        // Each weather is lit as if it was alone, so rays through it stay right while the picture goes over.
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
        constexpr unsigned side = 256; // Of the picture of the whole sky, for the light, mirrors and small targets.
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
        for (std::uint32_t second = 0; second < 2 && marched && (second == 0 || low.share > 0); ++second) { // Each picture has rain of its own.
            const std::uint32_t set = second == 0 ? low.at : 1 - low.at;
            const auto f = grown(low.change > LIT ? shape(set, s, drift) : cloud);
            (second == 0 ? over.spot.z : over.moved.z) = fallsHere(falling(low.maps[set].clouds, s, 1 - held), f, glm::vec3(frame.eye) / 1000.f, frame.eye.w);
        }
        for (std::size_t i = 0; i < s.clouds.storms.size() && marched && bolts.empty() && flash.color != glm::vec4(0); ++i)
            bolts = boltPieces(render::skyStorm(s, i), s.time, glm::dvec3(frame.eye), flashUnit(s));
    }
    // Low clouds are in the picture, whatever the game asks for now.
    [[nodiscard]] bool leaves() const { return low.begun && low.maps[low.at].clouds.any(); }
    // Whether the next frame of a view is a cut, because the clouds that its sky has had from the start are there now.
    [[nodiscard]] bool arrives(unsigned slot) const { return slot < views.size() && views[slot].arrives; }
    void release(unsigned slot) {
        views.at(slot) = {};
        for (unsigned i = 0; i < CLOUD_OWN; ++i)
            items[CLOUD_VIEWS + CLOUD_OWN * slot + i].size = {};
    }
    // The clouds are gone, or the programs or the images are new.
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
        // For each set of maps: frames that its picture holds, and the item with its rays.
        std::array<unsigned, 2> rays{};
        std::array<std::uint32_t, 2> held{};
        glm::vec4 gains{1}; // Exposure of the last ones.
        glm::dvec2 drift{0};
        bool drifted = false;
        bool unseen = true;   // Nobody has seen how its sky is meant to be.
        bool arrives = false; // What draws its clouds is there now, so its next frame is a cut.
    };
    // All maps of one weather, and the light in them. Tiles of two weathers never stand side by side in a picture. So the clouds
    // of new maps hold still until all of them are made. Later they follow the game, but only so far that nobody sees where
    // a new tile lies beside an old one. A greater change makes a second set while the first one is still drawn, and then the
    // picture goes over from one to the other. The next change begins after that, so weather that never rests moves from set to
    // set. Skies from blend() say where they go. Then a set is for the moment when the picture has gone over to it, and the
    // clouds move for as long as the game takes, or for some seconds at a time.
    struct Maps {
        CloudSchedule schedule{CloudSizes{.boxes = -1}};
        render::SkyClouds clouds, oldest, later; // Those of new tiles, and what no tile is older than. Storms rest in the moving air.
        render::detail::CloudNumbers numbers;
        glm::vec2 levels{0}; // Of the light volume, see CloudFrame::maps.
        glm::vec3 rise{0};   // The heights that the boxes hold, see CloudFrame::nearRise, but the lowest is above the base of the heaps.
        unsigned frames = 0; // Since `later`.
        // Its storms have volumes of their own, all in one item, and none of them changes while it is seen: tiles made so far, the
        // place of each, and the ages of the oldest tiles.
        std::array<int, 4> made{}, slots{};
        std::array<float, 4> oldAges{}, ages{};
    };
    // How far the maps of the low clouds are: the noise, the wide maps, the light in them, and then the boxes around the
    // camera, which the picture does not wait for.
    struct Low {
        static constexpr int SLABS = 8, WIDE = CloudSchedule::farSteps, LIGHT = 6, STEPS = SLABS + 1 + WIDE + LIGHT;
        std::array<Maps, 2> maps;
        std::uint32_t at = 0; // The set that is drawn.
        int change = 0;       // Steps of making the other one, 0 without a change.
        int part = 0;         // Of FINER in that step.
        int shaded = 0;       // Shares of its shadow.
        float share = 0;      // How far the picture has gone over to it.
        float rate = 0;       // By how much in the last frame.
        // The change of the game in the last frame, how much of it passes in a second, where that began and how long ago, seconds
        // since it last moved, and seconds that a set has waited to learn all this.
        render::SkyChange last;
        float pace = 0, start = 0, runs = 0, since = 0, asked = 0;
        // Seconds until the change is at `end`. Many begin gently and end so: the share then grows as a power of the time.
        [[nodiscard]] float lasts(float t, float end) const {
            const float gone = std::max((t - start) / (end - start), 1e-6f), power = std::clamp(pace * runs / (t - start), 1.f, 3.f);
            return std::max(0.f, runs * std::pow(std::pow(10.f, .5f * (power - 1)) / gone, 1 / power) - runs);
        }
        // How the picture goes over: it is at `first` when the share of that change is `began`, and at `end` when it is `goal`.
        // Not told: the game does not say where it goes.
        struct Way {
            render::SkyChange change;
            float began = 0, goal = 1, first = 0, end = 1, made = 1; // `made`: the share when the second set was begun.
            bool told = false, open = false;
        } way;
        bool left = false; // The last set was given up on the way.
        float moves = 0;   // 1 while the weather changes, then 0 once all rays are new.
        unsigned calm = 0; // Frames without a change.
        int step = 0;    // Of STEPS.
        int box = 0;     // Of CloudSchedule::startSteps.
        float ready = 0; // How much the boxes count.
        float grown = 0; // How far the clouds have appeared.
        bool begun = false;
        [[nodiscard]] bool whole() const { return begun && box >= CloudSchedule::startSteps; }
        [[nodiscard]] bool stands() const { return grown >= 1 && ready >= 1; }
        void restart() { step = std::min(step, SLABS + 1), box = WIDE, ready = 0, change = 0, share = rate = 0; }
        bool tidy = false;                   // The weather stays: storms may move together in their memory.
        std::uint32_t bodies = CLOUD_STORMS; // The item with the volumes of storms. The other one takes over when their number changes.
    };
    // Frames until nothing shows another light any more: all blocks of the light volume have had their turn, then the
    // picture of the whole sky that was in work, the next one, and the fade between both.
    static unsigned follows(render::SkyTier tier) {
        const unsigned turns = CloudDepths::blocks / cloudTier(tier).blocks;
        return (tier == render::SkyTier::low ? PACE * turns : turns) + 3 * SHARES * PACE;
    }
    // Blocks of constants of a view, and what there is to draw.
    struct Shared {
        std::uint32_t sky, shape, light, thin;
        bool lows, highs;
        struct Set {
            std::uint32_t shape, rain, skylight, shadow;
            float plane; // CloudLamp::shadow.w for that shadow.
        };
        std::array<Set, 2> sets{}; // `shape` is what both make together.
    };
    static constexpr unsigned SHARES = 16;  // Parts of the map of cloud shadow and of the picture of the whole sky.
    static constexpr unsigned PACE = 2;     // Frames for each part of that picture.
    static constexpr double WRAP = 48;      // Kilometres after which the map of cloud shadow repeats.
    static constexpr float FADE = 1 / 120.f; // Of the boxes in each frame. Places whose rays are of other frames would show it as a raster if it was quick.
    // Seconds in which a picture goes over to other maps: at least, and for one part of a long change. A game that stops on the
    // way has the picture stay between both maps for a while, and then maps of its own.
    static constexpr float TURN = 4, PART = 5, PATIENCE = 15;
    // Steps of a change: room for the maps, their tiles, the light in them with the map of shadow, and then rays through them
    // that nobody sees yet, so that their picture begins without grain.
    static constexpr int ROOM = 3, TILES = ROOM + CloudSchedule::startSteps, LIT = TILES + int(SHARES), DRAWN = LIT + 16;
    // Tiles and light come in so many parts of a step, one in a sixtieth of a second, so that a frame hardly gets longer.
    static constexpr int FINER = 3;
    static int parts(float seconds) { return std::clamp(int(std::lround(60 * seconds)), 1, FINER); }
    // Frames until the picture can begin to go over.
    [[nodiscard]] int ahead(float seconds) const {
        const int at = std::max(1, low.change), many = parts(seconds), fine = std::max(0, (LIT + 1 - std::max(at, ROOM + 1)) * FINER - low.part);
        return std::max(0, ROOM + 1 - at) + (fine + many - 1) / many + std::max(0, DRAWN - std::max(at, LIT + 1));
    }
    static constexpr unsigned ROUND = 2304;  // Frames that CloudSchedule::lasts allows a tile at most.

    // Views share what lives for one frame. It grows to the largest one.
    void grow(std::uint32_t id, const char* name, SkyFormat format, glm::uvec2 size) {
        items[id] = {name, SkyShape::flat, format, {glm::max(size, glm::uvec2(items[id].size)), 1}};
    }
    // Clouds with their storms in the moving air, `way` -1, or back in the scene, 1.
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
    // Whether nobody can see where tiles of both lie side by side. What no map holds does not count.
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
        f.nearRise = {f.heaps.y + maps.rise.x, maps.rise.y, maps.rise.z, f.nearRise.w}; // They move up and down with the base.
        f.maps = {set, maps.levels, f.maps.w};
        f.reach.x = std::min(f.reach.x, maps.levels.x), f.reach.y = std::max(f.reach.y, maps.levels.y);
        f.slots = glm::vec4(maps.slots[0], maps.slots[1], maps.slots[2], maps.slots[3]);
        return f;
    }
    static std::array<float, 4> agesOf(const render::SkyClouds& c) { return {c.storms[0].age, c.storms[1].age, c.storms[2].age, c.storms[3].age}; }
    // Whether maps can follow the clouds of the game, with a few tiles in each frame. The volumes of storms are all new sooner.
    static bool keeps(const Maps& maps, const render::SkyClouds& now) {
        for (std::size_t i = 0; i < maps.oldAges.size(); ++i)
            if (now.storms[i].radius > 0 && std::abs(now.storms[i].age - maps.oldAges[i]) > .02f)
                return false;
        return alike(now, maps.oldest);
    }
    // Gives empty maps the clouds of this moment. `before`: the maps that are seen until these are whole. A storm that stays as it
    // is keeps its volume.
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
    // The clouds of whole maps follow those of the game, which are nearly the same.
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
    // The second set, without its memory.
    void leaveNext() {
        const std::uint32_t other = 1 - low.at;
        low.change = 0, low.share = low.rate = 0;
        items[CLOUD_NEAR + other].size = items[CLOUD_FAR + other].size = items[CLOUD_DEPTHS + other].size = {};
        for (std::uint32_t i = CLOUD_SHADOWS; i < CLOUD_WHOLE; ++i)
            items[i].size = {};
    }
    // One frame on the way from one set to the other. The picture is where the game is, forth and back, but never faster than
    // a player can follow.
    void goOver(const render::OpenSky& s, const render::SkyClouds& now, bool known, float seconds) {
        const auto &maps = low.maps[low.at], &after = low.maps[1 - low.at];
        auto& way = low.way;
        float t = s.change.share;
        const bool there = !known && s.clouds == way.change.to, back = !known && s.clouds == way.change.from;
        t = there ? 1 : back ? 0 : t;
        if (!way.open)
            way.open = true, way.began = (way.goal - t) * (way.goal - way.began) > 0 ? t : way.goal; // The game may be past it.
        if (!way.told || !(there || back || (known && alike(way.change.to, s.change.to)))) {
            // The game goes somewhere else now, or never said where. One of both sets may be of that weather.
            const bool goes = low.pace != 0;
            const auto end = goes ? aloft(low.pace > 0 ? s.change.to : s.change.from, s, -1) : now;
            const bool from = keeps(maps, end), to = keeps(after, end);
            const bool nearer = goes && !from && !to && low.share < .5f && !low.left;
            way = {.change = s.change, .began = t, .goal = low.pace > 0 ? 1.f : 0.f, .first = low.share, .end = (from && !to) || nearer ? 0.f : 1.f, .made = low.pace > 0 ? 1.f : 0.f, .told = goes && (from || to), .open = true};
        }
        if (way.told && low.pace == 0 && way.made != way.goal) // It stands still: the picture comes as far as the game is.
            way.began = t, way.first = std::clamp((t - way.made) / (way.goal - way.made), 0.f, 1.f);
        float aim = way.end;
        if (way.told && low.since > PATIENCE) // To the nearer end, where the other maps are free again.
            way.began = t, way.first = low.share, way.end = way.end > 0 && low.share >= .5f ? 1.f : 0.f, aim = way.end;
        else if (way.told && way.goal != way.began)
            aim = std::clamp(glm::mix(way.first, way.end, (t - way.began) / (way.goal - way.began)), 0.f, 1.f);
        low.rate = std::clamp(aim - low.share, -seconds / TURN, seconds / TURN);
        low.share += low.rate;
        const bool begins = way.told && way.end > 0 && t == way.began;
        if ((low.share >= 1 || (low.share <= 0 && aim <= 0 && !begins)) && (row == 0 || row == SHARES * PACE)) { // A picture of the whole sky that is begun needs both sets.
            low.left = low.share <= 0;
            low.at = low.left ? low.at : 1 - low.at, low.change = 0, low.share = low.rate = 0, low.calm = 0;
        }
    }
    // Since the last frame. The clock of a sky may stand still.
    static float secondsOf(const SkyFrame& frame) { return frame.clock.y > 0 ? std::min(frame.clock.y, .1f) : 1 / 60.f; }
    // Which weather the maps are of in this frame, and how far the picture has gone over to another one.
    void weather(const render::OpenSky& s, const SkyFrame& frame, bool once) {
        auto& maps = low.maps[low.at];
        const auto now = aloft(s, -1);
        if (low.step <= Low::SLABS + 1) // Nothing is made yet.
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
            const float took = low.pace == 0 ? seconds : low.since; // It may have stood still for long.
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
        if (low.change > 0) { // This is how fast the picture will go over, for what is made ahead of it.
            low.rate = seconds / std::max(TURN, low.way.told && low.pace != 0 ? low.lasts(t, low.way.goal) : 0.f);
            return;
        }
        const bool fits = [&] {
            const auto rise = riseOf(cloudFrame(s, {centre.x, 0, centre.y}, maps.schedule.sizes(), {s.driftX, s.driftZ}, 1, nullptr, &maps.numbers));
            return rise.y == maps.rise.y && std::abs(rise.x - maps.rise.x) <= .1f; // There is more room than that.
        }();
        if (fits && keeps(maps, now)) {
            follow(maps, now), low.asked = 0;
            if (++low.calm == (s.tier == render::SkyTier::low ? 600u : 3600u)) // It may change again soon.
                leaveNext(), low.tidy = true;
            return;
        }
        if (known && (low.pace == 0 || low.runs < .25f) && (low.asked += seconds) < .5f) // How fast does it go?
            return;
        // The rest of a change in as many parts as it needs.
        auto then = s;
        Low::Way way{.change = s.change, .began = t, .goal = t, .made = t, .told = low.pace != 0};
        if (way.told) {
            const float end = low.pace > 0 ? 1.f : 0.f, wait = float(ahead(seconds) + int(SHARES * PACE) / 2) * seconds;
            const float parts = std::max(1.f, std::round(low.lasts(t, end) / (wait + PART)));
            way.goal = parts > 1 ? glm::mix(t, end, 1 / parts) : end;
            then.clouds = way.goal >= 1 ? s.change.to : way.goal <= 0 ? s.change.from : render::detail::blendClouds(s.change.from, s.change.to, way.goal);
            if (keeps(maps, aloft(then, -1))) // The game gets there by itself.
                return;
        }
        low.way = way, low.asked = 0;
        after.schedule = CloudSchedule(maps.schedule.sizes(), maps.schedule.turn());
        hold(after, then, &maps);
        low.change = items[CLOUD_SHADOWS].wanted() ? ROOM + 1 : 1, low.part = low.shaded = 0;
    }
    // Where the clouds stand now. The maps lie around the window for every view.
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
    // High clouds as far as they have appeared.
    HighFrame thin(const render::OpenSky& s, const SkyFrame& frame) const {
        auto f = highFrame(s, frame);
        const float dense = cloudGrown(highGrown, 7);
        f.ice.z *= dense, f.iceLook.w *= dense, f.middle.z *= dense, f.middleLook.w *= dense;
        for (int i = 1; i < 8; i += 2)
            f.lines[std::size_t(i)].z *= dense, f.lines[std::size_t(i)].w *= dense;
        return f;
    }
    // Rain and snow below them, as they are seen from afar.
    static RainFrame falling(const render::SkyClouds& c, const render::OpenSky& s, float share) {
        RainFall r;
        r.windAloft = c.wind, r.wind = .6f * c.wind; // The ground holds it back.
        r.base = std::max(100.f, c.height - s.air.seaLevel);
        float rate = c.cover > 0 ? share * c.rain : 0;
        for (const auto& storm : c.storms)
            rate = storm.radius > 0 ? std::max(rate, storm.rain) : rate;
        r.snow = c.snow, r.speed = glm::mix(rainSpeed(rate), 1.2f, c.snow);
        r.any = rate > 0;
        return rainFrame(r, s.time, {s.driftX, s.driftZ});
    }
    // What of that falls around the eye, as rainTrace() finds it: extinction per kilometre. The rays read the rain of a cloud
    // from a map with texels of half a kilometre and more, so this mixes the same four places.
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
    // What the light in clouds and the pictures of the whole sky are made for.
    struct Seen {
        glm::vec3 sun{0}, moon{0};
        glm::dvec3 eye{0};
        double time = 0;
        render::OpenSky rest; // Without what moves by itself.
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
    // Blocks of the light volume of a set.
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
    // The next parts of the second set of maps. The memory comes in parts too, so no frame waits for all of it.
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
        if (low.change > TILES) { // Air that has come in since.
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
            if (low.change == TILES && !stormy) // The light waits for a storm.
                break;
            low.change += low.change <= DRAWN, low.part = 0;
            if (!(low.change > ROOM + 1 && low.change <= LIT))
                break;
        }
    }
    // The volumes of the storms of a set in so many frames. True when all are whole.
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
    // They take memory only while there is a storm, and only for as many as there are.
    void roomForStorms(const CloudSizes& sizes) {
        const std::uint32_t old = low.bodies, other = old == CLOUD_STORMS ? CLOUD_STORMS_MORE : CLOUD_STORMS;
        items[other].size = {}; // Its copy ran in the last frame.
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
        // Storms come with the boxes, and the light waits for them. Those of another quality come at once.
        const bool stormy = once || (low.step > Low::SLABS + Low::WIDE && makeStorms(at, maps, made ? 1 : 12));
        std::vector<glm::vec4> blocks; // Of the light volume.
        // Behind a cut to another light all of it is new, before the picture of the stormy sky is made with it. So is one that
        // was half made.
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
        // The boxes, and then a few tiles of every map in each frame.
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
            // A block of the light volume in each frame keeps up with a usual day. More are due when the light turns fast,
            // and all of them in a few frames when it jumps. Behind a cut to another light it is new already, and so are new maps.
            const auto light = glm::vec3(lamp.toLight);
            if (litFrom == glm::vec3(0) || !blocks.empty())
                litFrom = light, due = 0;
            due = std::min(float(CloudDepths::blocks), due + glm::degrees(glm::distance(light, litFrom)) * CloudDepths::blocks / CloudDepths::behind);
            litFrom = light;
            // On the low tier the light volume and the picture of the stormy sky take turns.
            if (blocks.empty() && (s.tier != render::SkyTier::low || row % PACE != 0 || once)) {
                const unsigned many = std::clamp(unsigned(std::ceil(due)), cloudTier(s.tier).blocks, once ? CloudDepths::blocks : CloudDepths::most);
                blocks = CloudDepths::due(lit, many);
                lit = (lit + many) % CloudDepths::blocks, due = std::max(0.f, due - float(many));
            }
        }
        auto full = block;
        full.place.w = sizes.boxes > 0 ? low.ready : 0; // Behind a cut the light comes from the boxes at once.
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
    // What the clouds leave of the sun around the window, and the light between them.
    void shade(const render::OpenSky& s, const Shared& with, bool fresh) {
        constexpr unsigned rows = cloudShadowSide / SHARES;
        const glm::uvec3 groups{cloudShadowSide / 8, (fresh ? cloudShadowSide : rows) / 8, 1};
        const auto l = lamp;
        const glm::vec2 add = glm::vec2(cloud.place) + glm::vec2(l.shadow); // Kilometres from the scene to the map.
        // The rows of a set of maps in one of the buffers.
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
        const int made = low.change - 1 - TILES; // Shares of the shadow of the next maps, with that of this frame.
        if (!with.lows || fresh || (made <= int(SHARES) && low.shaded >= made)) {
            make(low.at, with.shape, CLOUD_SHADOW, l.shadow.w, fresh ? 0 : turn % SHARES * rows);
        } else if (made <= int(SHARES)) { // A frame begins at most one of the steps.
            const auto after = shape(1 - low.at, s, {s.driftX, s.driftZ});
            make(1 - low.at, list.add(after), CLOUD_SHADOWS + 1, after.heaps.y, unsigned(low.shaded++) * rows);
        } else { // In turns, so both follow the sun while the picture goes over.
            const auto& look = with.sets[turn % 2];
            make(turn % 2, look.shape, look.shadow, look.plane, turn / 2 % SHARES * rows);
        }
        if (with.lows && made >= int(SHARES)) {
            const auto mix = [&](float share, std::uint32_t from, std::uint32_t to) {
                const CloudTurn t{{share, cloudShadowSide * cloudShadowSide, 0, 0}};
                list.before.push_back(SkyList::pass(CLOUD_SHADOW_TURN, {{list.add(t)}, {from}, {CLOUD_SHADOWS + 1}, {to}}, {64, cloudShadowSide * cloudShadowSide / 4096, 1}));
            };
            if (made == int(SHARES)) // Keeps the shadow of before.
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
    // The next rows of the picture of the whole sky, or all of them. A few rays take as long as the longest one of them, so
    // only every second frame has rows, with long steps. What lies farther than their range fills two of its texels above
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
        if (fresh || row == 0) // One picture shows one moment: that in which it will be seen, after its making and the fade from the last one.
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
                l.march = {64, 2, 45, 3}; // With two looks toward the light, land below broken clouds would get 4% less of it.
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
    // The low clouds of a view. While the weather goes over to the next, each has a picture of its own with half as many rays.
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
        // Rays that last hold exposed light. What automatic exposure did since the last frame counts for them too.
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
            // The item that holds no picture gets the new one. A picture that is new itself reads another one, but does not use it.
            const bool known = view.rays[set] > 0;
            const std::uint32_t before = base + view.held[known ? set : at];
            std::uint32_t free = 0;
            while (free == view.held[at] || (view.rays[1 - at] > 0 && free == view.held[1 - at]))
                ++free;
            l.rebuilt = {kept, tier.rebuilt, known ? tier.kept : 0.f};
            // Rays that take turns leave clouds behind that appear or fade within a second. They would show other weather as squares.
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
    FlashPlaces flash; // Lightning at this moment.
    glm::dvec2 centre{0}, moved{0}; // Metres: the camera of the window, and how far the air had moved then.
    Seen seen;
    render::SkyTier shown = render::SkyTier::off;
    std::array<float, 3> gains{1, 1, 1}; // Exposure of the three pictures of the whole sky.
    unsigned older = 0, newer = 0, next = 1, turn = 0, idle = 0;
    unsigned row = 0; // Frames in the turn of the picture of the whole sky.
    unsigned lit = 0; // The next block of the light volume.
    float due = 0;    // Blocks of it that the light has turned away from.
    glm::vec3 litFrom{0};
    unsigned behind = 0; // Frames until all of the light has followed the last change.
    bool renew = false;  // This frame makes it new at once.
    float pictured = 0;  // How far the picture of the whole sky in work has gone over to other maps.
    bool begun = false;  // Shadow and whole sky are there.
};

} // namespace engine::gpu::detail
