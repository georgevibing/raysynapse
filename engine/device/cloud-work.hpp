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
#include "../render/open-sky.hpp"
#include <cmath>

namespace engine::gpu::detail {
// Mirrors CloudLamp in the shaders: light, maps and sizes of one frame.
struct CloudLamp {
    glm::vec4 toLight{0};              // Unit, toward the sun or the moon. w: radius of its disc.
    glm::vec4 power{0};                // Its illuminance above the air.
    std::array<glm::vec4, 3> place{};  // Light volume, one level each.
    glm::vec4 block{0};                // The block of it that this pass renews.
    glm::vec4 shadow{0};               // Map of cloud shadow: kilometres to add to the air frame, its width, height of its plane.
    glm::vec4 part{0};                 // First row that this frame renews, texels across, middle of the maps in the air frame.
    glm::vec4 march{0};                // Longest step count, factor on a step, range in kilometres, live steps to the light.
    glm::vec4 trace{0};                // Traced pixels across and down, place of the sample in its pixel.
    glm::vec4 rebuilt{0};              // Rebuilt pixels across and down, pixels of the view that one is wide, rays that history holds.
    glm::vec4 depth{0};                // Turns the depth buffer into metres along the axis.
    std::array<glm::vec4, 6> flash{}; // Lightning now, as FlashPlaces::places in open-sky-bolt.hpp.
};
static_assert(sizeof(CloudLamp) == 288);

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
    glm::vec4 whole{0}; // How much of the two pictures of the whole sky, exposed as this view.
    glm::vec4 moved{0}; // Kilometres that the clouds have moved since the last frame, x and z.
    glm::vec4 flash{0}; // Light of lightning now, exposed.
    glm::vec4 used{0};  // Texels that belong to this view: of the high clouds, of the shafts of light.
    glm::vec4 rays{0};  // Places that keep a ray, across and down, and how many pixels one spans.
    glm::vec4 spot{0};  // From a point of the view to where the rays of this frame hold their distances.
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
};
static_assert(sizeof(CloudHead) == 64);

inline constexpr unsigned cloudHeader = 10;      // Elements of 8 bytes before the texels of the shadow map, CLOUD_HEADER in fog.slang.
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
    CLOUD_THROUGH, CLOUD_AGAIN, CLOUD_VIEW, CLOUD_HAZE, CLOUD_GALAXY, CLOUD_DEPTH, CLOUD_GIVEN,
    CLOUD_NOTHING = CLOUD_GIVEN, // One texel of zeros, for a picture that is not there.
    CLOUD_NOISE, CLOUD_NOISE_WORK, CLOUD_NEAR, CLOUD_FAR, CLOUD_HIGH, CLOUD_MAP, CLOUD_DEPTHS, CLOUD_SKYLIGHT, CLOUD_SHADOW,
    CLOUD_WHOLE, CLOUD_STRIP = CLOUD_WHOLE + 3,
    HIGH_SEED, HIGH_HAIR, HIGH_STRANDS, HIGH_FIBRES, HIGH_CELLS, HIGH_WIDE, HIGH_OPTICS, HIGH_AIR, HIGH_SKY,
    CLOUD_COVER, CLOUD_SHAFTS, CLOUD_AROUND,
    CLOUD_VIEWS
};
// What each view keeps from frame to frame: its rays, now and in the last frame, then what was traced last and where the
// clouds in it are.
enum CloudOwn : std::uint32_t { CLOUD_RAYS, CLOUD_TRACE = 2, CLOUD_PLACES, CLOUD_SPOTS, CLOUD_OWN };
enum CloudPass : std::uint32_t {
    CLOUD_MAKE_NOISE, CLOUD_NOISE_LEVEL, CLOUD_MAKE_NEAR, CLOUD_MAKE_FAR, CLOUD_MAKE_HIGH, CLOUD_MAKE_DEPTHS, CLOUD_MAKE_SHADOW,
    CLOUD_MAKE_SKYLIGHT, CLOUD_SHADOW_HEAD, CLOUD_MAKE_WHOLE, CLOUD_MAKE_COVER, CLOUD_COVER_MANY, CLOUD_MARCH, CLOUD_MAKE_SHAFTS, CLOUD_MAKE_AROUND, CLOUD_REBUILD,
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
    BOXES{5, reads, 1, layers}, COLUMNS{6, reads, 2, layers}, KINDS{7, reads, 3}, MAP{8, reads, 4}, TILES{9, constants, 2}, LAMP{10, constants, 2},
    DEPTHS{11, reads, 6, volume}, THROUGH{12, reads, 7}, AGAIN{13, reads, 8}, SKYLIGHT{14, reads, 9, numbers, half4, 16},
    SHADE{16, reads, 11, numbers, half4, 8}, SHADE_OUT{30, writes, 0, numbers, half4, 8},
    BOWS{17, reads, 12}, RAIN{18, constants, 3};
inline constexpr std::array noise{TILES, SHADE_OUT};
inline constexpr std::array noiseLevel{WRAP, NOISE, TILES, SHADE_OUT};
inline constexpr std::array boxes{CLOUD, SMOOTH, WRAP, NOISE, MAP, TILES, out(layers, byte4)};
inline constexpr std::array columns{CLOUD, SMOOTH, WRAP, NOISE, MAP, TILES, out(layers, half4)};
inline constexpr std::array kinds{CLOUD, SMOOTH, WRAP, NOISE, MAP, TILES, out(flat, half4)};
inline constexpr std::array depths{SKY, CLOUD, SMOOTH, WRAP, NOISE, BOXES, COLUMNS, KINDS, LAMP, out(volume, half4)};
inline constexpr std::array shadow{SKY, CLOUD, SMOOTH, WRAP, NOISE, BOXES, COLUMNS, KINDS, LAMP, SHADE_OUT};
inline constexpr std::array skylight{SKY, CLOUD, SMOOTH, LAMP, THROUGH, AGAIN, SHADE, SkyBinding{30, writes, 0, numbers, half4, 16}};
inline constexpr std::array head{CLOUD, SKYLIGHT, SHADE_OUT};
inline constexpr std::array whole{SKY, CLOUD, SMOOTH, WRAP, NOISE, BOXES, COLUMNS, KINDS, LAMP, DEPTHS, THROUGH, AGAIN, SKYLIGHT, SHADE,
                                  BOWS, RAIN, SkyBinding{19, reads, 13}, out(flat, half4)};
inline constexpr std::array cover{SKY, LAMP, SkyBinding{12, exact, 7}, out(flat, single)};
inline constexpr std::array coverMany{SKY, LAMP, SkyBinding{12, many, 7}, out(flat, single)};
inline constexpr std::array march{SKY, CLOUD, SMOOTH, WRAP, NOISE, BOXES, COLUMNS, KINDS, LAMP, DEPTHS, THROUGH, AGAIN, SKYLIGHT,
                                  SkyBinding{15, exact, 10}, SHADE, BOWS, RAIN, out(flat, half4), out(flat, half4, 31, 1)};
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
    {"open-sky-cloud-far", "csCloudFar", columns},
    {"open-sky-cloud-high", "csCloudHigh", kinds},
    {"open-sky-cloud-depths", "csCloudDepths", depths},
    {"open-sky-cloud-shadow", "csCloudShadow", shadow},
    {"open-sky-cloud-skylight", "csCloudSky", skylight},
    {"open-sky-cloud-head", "csCloudHead", head},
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
    if (tier == render::SkyTier::low) // Only for a camera above the clouds: see `own`.
        return {8, 4, {160, 1.6f, 90, 3}, 8, 1};
    return {4, 1, {160, 1.3f, 90, 3}, 16, 1, 2};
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
    float inWhole = 0;    // Exposure of this view over that of whole[1], for the light of the sky. 0 without clouds.
    bool on = false;      // There are clouds in this frame.
    bool coming = false;  // Some are wanted that still have to be made.
    bool own = false;     // The view has pictures of its own. Otherwise it shows the whole sky.
    bool marched = false; // One of them has the low clouds, which lie over surfaces too.
    std::uint32_t picture = CLOUD_NOTHING, distances = CLOUD_NOTHING; // Of those.
    std::uint32_t high = CLOUD_NOTHING, shafts = CLOUD_NOTHING;       // What the sky itself reads: high clouds, shafts of light.
    std::vector<BoltPiece> bolts;                                     // Lightning over the clouds of the view. Empty most of the time.

    // How much of the low clouds, and of what falls out of them, the rays of the view show.
    [[nodiscard]] float carried() const { return marched ? cloudGrown(low.grown, 10) : 0; }

    explicit CloudWork(unsigned slots = 1) : items(CLOUD_VIEWS + CLOUD_OWN * slots), views(slots) {
        for (std::uint32_t i = 0; i < CLOUD_GIVEN; ++i)
            items[i].name = "Sky";
    }

    void plan(unsigned slot, const render::OpenSky& s, const SkyFrame& frame, const Inputs& in) {
        list.clear();
        bolts.clear();
        on = own = marched = false;
        inWhole = 0;
        picture = distances = high = shafts = CLOUD_NOTHING;
        auto& view = views.at(slot);
        const bool wantsLow = s.clouds.any(), wantsHigh = s.highClouds.any();
        coming = (wantsLow && !low.whole()) || (wantsHigh && !bake.ready());
        if ((!wantsLow && !wantsHigh) || !in.ready) {
            first = false;
            view.rays = 0;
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
                each.rays = 0;
        }
        items[CLOUD_NOTHING] = {"No picture", SkyShape::flat, SkyFormat::half4, {1, 1, 1}};
        items[CLOUD_SKYLIGHT] = {"Light around clouds", SkyShape::numbers, SkyFormat::half4, {27 * 16, 1, 1}};
        items[CLOUD_SHADOW] = {"Cloud shadow", SkyShape::numbers, SkyFormat::half4, {unsigned(cloudShadowBytes), 1, 1}};

        // The maps rest in the moving air around the window. All of them are made at once where nobody sees the picture
        // stand still: in the very first frame and behind a cut.
        const bool once = in.cut || first;
        first = false;
        const glm::dvec2 drift(s.driftX, s.driftZ);
        const bool began = low.begun;
        if (in.drives) {
            const glm::dvec2 eye(frame.eye.x, frame.eye.z);
            // A game may set other clouds a frame before its cut, when most of a map still holds the old ones.
            const bool others = !(s.clouds == before);
            if (glm::distance(eye - drift, centre - moved) > 1000 || (in.cut && (others || held > 0)))
                low.restart(), held = 0;
            else
                held = others ? HELD : held - (held > 0);
            centre = eye, moved = drift, before = s.clouds;
            if (const auto sizes = cloudSizes(s.tier), old = low.schedule.sizes(); !(sizes == old)) { // The frame below needs them.
                const bool wide = sizes.across != old.across || sizes.high != old.high;
                low.schedule = CloudSchedule(sizes);
                if (wide || low.step < Low::STEPS) {
                    low.restart();
                    low.begun = false;
                }
                low.ready = 0;
                items[CLOUD_NEAR].size = {};
            }
            // Clouds that come in play grow over about a second.
            const float step = once ? 1.f : std::clamp(frame.clock.y, 1 / 90.f, 1 / 20.f);
            low.grown = wantsLow && low.begun ? std::min(1.f, low.grown + step) : 0.f;
            highGrown = wantsHigh && bake.ready() ? std::min(1.f, highGrown + step) : 0.f;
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
            behind = renew ? 0 : other ? std::max(CloudDepths::blocks / cloudTier(s.tier).blocks, 2 * SHARES) : behind - (behind > 0);
            if (wantsLow)
                makeLow(s, frame, once);
            if (wantsHigh)
                makeHigh(s, frame, once);
            if (once)
                low.grown = highGrown = 1;
        }
        coming = (wantsLow && !low.whole()) || (wantsHigh && !bake.ready());
        // One storm flashes at a time.
        flash = {};
        for (std::size_t i = 0; i < s.clouds.storms.size() && wantsLow && flash.color == glm::vec4(0); ++i)
            flash = flashPlaces(render::skyStorm(s, i), s.time, s.air.seaLevel);
        const bool lows = wantsLow && low.begun, highs = wantsHigh && bake.ready();
        if (!lows && !highs)
            return;
        // Constants that all passes of the view share.
        place(s, frame, in, view.drifted ? view.drift : drift);
        view.drift = drift, view.drifted = true;
        // Not before the maps are made: they hold how dense the clouds are in the end.
        const float dense = cloudGrown(low.grown, 10);
        cloud.matter.x *= dense, cloud.rain.x *= dense, cloud.rain.y *= dense;
        const Shared with{list.add(frame), list.add(cloud), list.add(lamp), highs ? list.add(thin(s, frame)) : 0u, lows ? list.add(falling(s)) : 0u, lows, highs};
        if (highs) {
            items[HIGH_AIR] = {"Air around high clouds", SkyShape::flat, SkyFormat::half4, {highAirSize, 1}};
            list.before.push_back(SkyList::pass(HIGH_MAKE_AIR, {{with.sky}, {CLOUD_THROUGH}, {CLOUD_AGAIN}, {with.thin}, {HIGH_AIR}}, {8, 5, 2}));
        }
        const unsigned side = s.tier == render::SkyTier::low ? 768 : 256;
        if (items[CLOUD_WHOLE].size.x != side) {
            for (unsigned i = 0; i < 3; ++i)
                items[CLOUD_WHOLE + i] = {"Whole sky with clouds", SkyShape::flat, SkyFormat::half4, {side, side, 1}};
            begun = false;
        }
        if (in.drives) {
            const bool fresh = !begun || renew;
            shade(s, with, fresh || began != low.begun);
            wholeSky(s, frame, with, side, fresh, in.gain);
            begun = true;
            ++turn;
        }
        on = begun;
        if (!on)
            return;
        const auto share = [&](unsigned i, float t) { return t * in.gain / gains[i]; };
        const float t = newer == older ? 1.f : float(row) / SHARES;
        whole = {CLOUD_WHOLE + older, CLOUD_WHOLE + newer};
        over = {in.depth, {share(older, 1 - t), share(newer, t), t, 0}, {cloud.drift.x, cloud.drift.y, 0, 0}};
        over.flash = glm::vec4(flashSeen(flash, frame, s.air), 0);
        inWhole = in.gain / gains[newer];

        // The low tier shows the whole sky from below. From above the clouds hide the ground, which that picture cannot.
        view.above = frame.eye.w > cloud.reach.x - (view.above ? .1f : .05f);
        if ((s.tier == render::SkyTier::low && !(lows && view.above)) || in.size.x < 256)
            return;
        own = true;
        if (highs) {
            const auto half = highPictureSize(in.size);
            grow(HIGH_SKY, "High clouds", SkyFormat::half4, half);
            list.before.push_back(SkyList::pass(HIGH_PICTURE, {{with.sky}, {with.thin}, {HIGH_AIR}, {HIGH_FIBRES}, {HIGH_CELLS}, {HIGH_WIDE}, {HIGH_OPTICS}, {HIGH_SKY}},
                                                {(half + 7u) / 8u, 1}));
            high = HIGH_SKY, over.used.x = float(half.x), over.used.y = float(half.y);
        }
        if (lows)
            march(slot, s, with, in, in.cut || began != low.begun);
        for (std::size_t i = 0; i < s.clouds.storms.size() && marched && bolts.empty() && flash.color != glm::vec4(0); ++i)
            bolts = boltPieces(render::skyStorm(s, i), s.time, glm::dvec3(frame.eye));
    }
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
            view = {};
        low = {};
        bake = {};
        begun = false;
    }

  private:
    struct View {
        unsigned frames = 0;
        unsigned rays = 0; // Frames that its picture holds.
        glm::dvec2 drift{0};
        bool drifted = false;
        bool above = false; // Its camera is higher than the base of the low clouds.
    };
    // How far the maps of the low clouds are: the noise, the wide maps, the light in them, and then the boxes around the
    // camera, which the picture does not wait for.
    struct Low {
        static constexpr int SLABS = 8, WIDE = CloudSchedule::farSteps, LIGHT = 6, STEPS = SLABS + 1 + WIDE + LIGHT;
        CloudSchedule schedule{CloudSizes{.boxes = -1}};
        int step = 0;    // Of STEPS.
        int box = 0;     // Of CloudSchedule::startSteps.
        float ready = 0; // How much the boxes count.
        float grown = 0; // How far the clouds have appeared.
        glm::vec2 rise{0}; // The heights that the boxes hold: see CloudFrame::nearRise.
        bool begun = false;
        [[nodiscard]] bool whole() const { return begun && box >= CloudSchedule::startSteps; }
        void restart() { step = std::min(step, SLABS + 1), box = WIDE, ready = 0; }
    };
    // Blocks of constants of a view, and what there is to draw.
    struct Shared {
        std::uint32_t sky, shape, light, thin, rain;
        bool lows, highs;
    };
    static constexpr unsigned SHARES = 16;  // Frames that a turn of the maps takes.
    static constexpr double WRAP = 48;      // Kilometres after which the map of cloud shadow repeats.
    static constexpr float FADE = 1 / 30.f; // Of the boxes in each frame.
    static constexpr unsigned HELD = 2304;  // Frames that CloudSchedule::lasts allows a tile at most.

    // Views share what lives for one frame. It grows to the largest one.
    void grow(std::uint32_t id, const char* name, SkyFormat format, glm::uvec2 size) {
        items[id] = {name, SkyShape::flat, format, {glm::max(size, glm::uvec2(items[id].size)), 1}};
    }
    // Where the clouds stand now. The maps lie around the window for every view.
    void place(const render::OpenSky& s, const SkyFrame& frame, const Inputs& in, glm::dvec2 lastDrift) {
        cloud = cloudFrame(s, {centre.x, 0, centre.y}, low.schedule.sizes(), lastDrift, low.ready);
        if (low.ready > 0) // Clouds of another height wait until the boxes have faded out.
            cloud.nearRise.y = low.rise.x, cloud.nearRise.z = low.rise.y;
        const bool sunny = frame.sun.y > -.06f;
        const glm::dvec2 origin = glm::dvec2(glm::ivec2(cloud.unit)) * render::detail::cloudUnit;
        lamp = {};
        lamp.toLight = sunny ? frame.sun : frame.moon;
        lamp.power = {glm::vec3(sunny ? frame.sunLight : frame.moonLight), 0};
        lamp.place = CloudDepths::place(origin);
        lamp.shadow = {glm::vec2(origin - WRAP * glm::floor(origin / WRAP)), WRAP, s.clouds.height / 1000};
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
    static RainFrame falling(const render::OpenSky& s) {
        const auto& c = s.clouds;
        RainFall r;
        r.windAloft = c.wind, r.wind = .6f * c.wind; // The ground holds it back.
        r.base = std::max(100.f, c.height - s.air.seaLevel);
        float rate = c.cover > 0 ? c.rain : 0;
        for (const auto& storm : c.storms)
            rate = storm.radius > 0 ? std::max(rate, storm.rain) : rate;
        r.snow = c.snow, r.speed = glm::mix(rainSpeed(rate), 1.2f, c.snow);
        r.any = rate > 0;
        return rainFrame(r, s.time, {s.driftX, s.driftZ});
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
    void run(std::uint32_t shape, const CloudTask& task) {
        const auto block = list.add(task.tiles);
        const auto level = unsigned(task.level);
        const auto map = [&](std::uint32_t pass, std::uint32_t to) {
            list.before.push_back(SkyList::pass(pass, {{shape}, {CLOUD_NOISE}, {CLOUD_MAP}, {block}, {to, 0}}, task.groups));
        };
        switch (task.pass) {
        case CloudStep::noise: {
            const auto n = unsigned(CloudSizes::noiseSize);
            list.before.push_back(SkyList::pass(CLOUD_MAKE_NOISE, {{block}, {CLOUD_NOISE_WORK}}, task.groups));
            list.before.push_back(SkyList::place(CLOUD_NOISE_WORK, {CLOUD_NOISE, 0}, {n, n, n / Low::SLABS}, {0, 0, unsigned(task.tiles.size.z)}));
            break;
        }
        case CloudStep::noiseLevel:
            list.before.push_back(SkyList::pass(CLOUD_NOISE_LEVEL, {{CLOUD_NOISE, level - 1}, {block}, {CLOUD_NOISE_WORK}}, task.groups));
            list.before.push_back(SkyList::place(CLOUD_NOISE_WORK, {CLOUD_NOISE, level}, glm::uvec3(unsigned(task.tiles.size.w))));
            break;
        case CloudStep::boxes: map(CLOUD_MAKE_NEAR, CLOUD_NEAR); break;
        case CloudStep::columns: map(CLOUD_MAKE_FAR, CLOUD_FAR); break;
        case CloudStep::high: map(CLOUD_MAKE_HIGH, CLOUD_HIGH); break;
        }
    }
    void run(std::uint32_t shape) {
        for (const auto& task : tasks)
            run(shape, task);
    }
    void makeLow(const render::OpenSky& s, const SkyFrame& frame, bool once) {
        const auto& sizes = low.schedule.sizes();
        const auto n = unsigned(CloudSizes::noiseSize), across = unsigned(sizes.across), kinds = unsigned(sizes.high);
        items[CLOUD_NOISE] = {"Cloud noise", SkyShape::volume, SkyFormat::byte2, {n, n, n}, unsigned(CloudSizes::noiseLevels)};
        items[CLOUD_NOISE_WORK] = {"Cloud noise in work", SkyShape::numbers, SkyFormat::half4, {low.step <= Low::SLABS ? 256 * n * n / 4 : 0, 1, 1}};
        items[CLOUD_FAR] = {"Columns of clouds", SkyShape::layers, SkyFormat::half4, {across, across, 2}};
        items[CLOUD_HIGH] = {"Kinds of clouds", SkyShape::flat, SkyFormat::half4, {kinds, kinds, 1}};
        items[CLOUD_MAP] = {"No map of clouds", SkyShape::flat, SkyFormat::byte4, {1, 1, 1}};
        items[CLOUD_DEPTHS] = {"Light in clouds", SkyShape::volume, SkyFormat::half4, {CloudDepths::wide, CloudDepths::wide, CloudDepths::high * CloudDepths::levels}};
        // Storms want layers of their own, which stay until all clouds are gone. New layers mean new boxes, and so do much
        // higher or lower clouds, because a box divides its height evenly. The old ones fade out first.
        const bool stormy = std::ranges::any_of(s.clouds.storms, [](const render::SkyStorm& storm) { return storm.radius > 0; });
        const unsigned depth = unsigned(std::max(1, sizes.layers(stormy))), columns = depth > 1 ? unsigned(sizes.columns) : 1;
        auto& boxes = items[CLOUD_NEAR];
        const auto higher = cloudFrame(s, {centre.x, 0, centre.y}, sizes, {s.driftX, s.driftZ}).nearRise;
        const glm::vec2 rise(higher.y, higher.z);
        bool waits = boxes.size.z < depth || low.rise != rise;
        if (waits) {
            low.ready = once || !boxes.wanted() ? 0.f : std::max(0.f, low.ready - 2 * FADE);
            if (low.ready <= 0) {
                boxes = {"Clouds near the camera", SkyShape::layers, SkyFormat::byte4, {columns, columns, std::max(depth, boxes.size.z)}};
                low.box = CloudSchedule::farSteps, low.rise = rise;
                cloud.nearRise = higher;
                waits = false;
            }
        }
        const bool made = low.step >= Low::STEPS;
        cloud.place.w = sizes.boxes > 0 ? low.ready : 0;
        const auto shape = list.add(cloud);
        std::vector<glm::vec4> blocks; // Of the light volume.
        // Behind a cut to another light all of it is new, before the picture of the whole sky is made with it. So is one that
        // was half made.
        if (once && (low.step < Low::STEPS || renew))
            low.step = std::min(low.step, Low::STEPS - Low::LIGHT);
        while (low.step < Low::STEPS) {
            const int step = low.step++, wide = step - Low::SLABS - 1, lights = wide - Low::WIDE;
            if (step <= Low::SLABS) {
                CloudSchedule::noise(tasks);
                if (step < Low::SLABS) {
                    run(shape, tasks[std::size_t(step)]);
                } else {
                    tasks.erase(tasks.begin(), tasks.begin() + Low::SLABS);
                    run(shape);
                }
            } else if (lights < 0) {
                low.schedule.start(cloud, wide, tasks);
                run(shape);
            } else {
                const auto all = CloudDepths::everything();
                const auto at = [&](int k) { return all.begin() + long(all.size()) * k / Low::LIGHT; };
                blocks.insert(blocks.end(), at(lights), at(lights + 1));
            }
            if (!once)
                break;
        }
        low.begun = low.step >= Low::STEPS;
        // The boxes, and then a few tiles of every map in each frame.
        if (low.step > Low::SLABS + Low::WIDE && !waits) {
            if (low.box >= CloudSchedule::startSteps)
                low.ready = std::min(1.f, low.ready + FADE);
            while (low.box < CloudSchedule::startSteps) {
                low.schedule.start(cloud, low.box++, tasks);
                run(shape);
                if (!once && !tasks.empty()) // The low tier has no boxes.
                    break;
            }
            if (once)
                low.ready = 1;
        }
        if (made) {
            const auto way = glm::vec2(frame.forward.x, frame.forward.z);
            low.schedule.frame(cloud, tasks, frame.forward.w > 0 ? glm::vec2(0) : way);
            run(shape);
            if (blocks.empty())
                blocks = CloudDepths::due(turn, cloudTier(s.tier).blocks);
        }
        if (blocks.empty())
            return;
        cloud.place.w = sizes.boxes > 0 ? low.ready : 0; // Behind a cut the light comes from the boxes at once.
        const auto sky = list.add(frame), full = list.add(cloud);
        for (const auto& block : blocks) {
            auto l = lamp;
            l.block = block;
            list.before.push_back(SkyList::pass(CLOUD_MAKE_DEPTHS, {{sky}, {full}, {CLOUD_NOISE}, {CLOUD_NEAR}, {CLOUD_FAR}, {CLOUD_HIGH}, {list.add(l)}, {CLOUD_DEPTHS}},
                                                {CloudDepths::side / 8, CloudDepths::side / 8, 1}));
        }
    }
    void makeHigh(const render::OpenSky& s, const SkyFrame& frame, bool once) {
        const auto due = bake.due(s, once);
        for (std::uint32_t i = 0; i < highMaps; ++i) {
            const auto map = HighMap(i);
            const auto [size, levels] = highSize(map, s.tier);
            const bool there = highLasts(map) || !due.empty();
            items[HIGH_SEED + i] = {"Map of high clouds", SkyShape::flat, SkyFormat::byte4, there ? glm::uvec3(size, size, 1) : glm::uvec3(0), levels};
        }
        if (due.empty())
            return;
        const auto f = highFrame(s, frame);
        for (const auto& step : due) {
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
        auto l = lamp;
        l.part.x = fresh ? 0.f : float(turn % SHARES * rows);
        const glm::uvec3 groups{cloudShadowSide / 8, (fresh ? cloudShadowSide : rows) / 8, 1};
        const glm::vec2 add = glm::vec2(cloud.place) + glm::vec2(l.shadow); // Kilometres from the scene to the map.
        if (with.lows)
            list.before.push_back(SkyList::pass(CLOUD_MAKE_SHADOW, {{with.sky}, {with.shape}, {CLOUD_NOISE}, {CLOUD_NEAR}, {CLOUD_FAR}, {CLOUD_HIGH}, {list.add(l)}, {CLOUD_SHADOW}}, groups));
        if (with.highs) {
            const HighWork work{{l.part.x, cloudShadowSide, 0, with.lows ? 0 : 1}, {add, l.shadow.z, l.shadow.w}, {glm::vec2(centre / 1000.), 0, 1}};
            list.before.push_back(SkyList::pass(HIGH_SHADOW, {{with.sky}, {with.thin}, {HIGH_FIBRES}, {HIGH_CELLS}, {HIGH_WIDE}, {list.add(work)}, {CLOUD_SHADOW}}, groups));
        }
        if (with.lows)
            list.before.push_back(SkyList::pass(CLOUD_MAKE_SKYLIGHT, {{with.sky}, {with.shape}, {with.light}, {CLOUD_THROUGH}, {CLOUD_AGAIN}, {CLOUD_SHADOW}, {CLOUD_SKYLIGHT}}, {1, 1, 1}));
        CloudHead h;
        h.middle = glm::vec2(centre);
        h.plane = 1000 * l.shadow.w + s.air.seaLevel, h.perMetre = .001f / l.shadow.z;
        h.way = glm::vec2(l.toLight.x, l.toLight.z) / std::max(.03f, l.toLight.y);
        h.across = cloudShadowSide, h.sea = s.air.seaLevel;
        h.add = 1000.f * add;
        const auto& c = s.highClouds;
        h.levels = with.lows ? glm::vec2(cloud.reach) : glm::vec2(c.ripplesHeight - c.ripplesThickness, c.cirrusHeight) / 1000.f;
        h.low = with.lows;
        list.before.push_back(SkyList::pass(CLOUD_SHADOW_HEAD, {{list.add(h)}, {CLOUD_SKYLIGHT}, {CLOUD_SHADOW}}, {1, 1, 1}));
    }
    // The next rows of the picture of the whole sky, or all of them.
    void wholeSky(const render::OpenSky& s, SkyFrame frame, const Shared& with, unsigned side, bool fresh, float gain) {
        if (fresh) {
            older = newer = 0, next = 1;
            row = 0;
            gains.fill(gain);
        } else if (row == SHARES) {
            older = newer, newer = next, next = 3 - older - newer;
            row = 0;
        }
        const unsigned to = fresh ? newer : next, rows = side / SHARES;
        if (!fresh && row == 0)
            gains[next] = gain;
        frame.clock.w = gains[to];
        const auto sky = list.add(frame);
        const bool both = with.lows && with.highs;
        if (both)
            items[CLOUD_STRIP] = {"High clouds in work", SkyShape::flat, SkyFormat::half4, {side, rows, 1}};
        const glm::uvec3 groups{side / 8, rows / 8, 1};
        const std::uint32_t result = CLOUD_WHOLE + to, strip = both ? CLOUD_STRIP : CLOUD_NOTHING;
        for (unsigned i = fresh ? 0 : row, end = fresh ? SHARES : row + 1; i < end; ++i) {
            if (with.highs) {
                const HighWork work{{i * rows, side, both ? 0 : i * rows, both ? 0 : 1}, {}, {0, 0, 0, gains[to] / gain}};
                list.before.push_back(SkyList::pass(HIGH_WHOLE, {{sky}, {with.thin}, {HIGH_AIR}, {HIGH_FIBRES}, {HIGH_CELLS}, {HIGH_WIDE}, {HIGH_OPTICS}, {list.add(work)},
                                                                 {both ? strip : result}}, groups));
            }
            if (with.lows) {
                auto l = lamp;
                l.trace = {side, side, 0, 0};
                l.part.x = float(i * rows);
                l.march = s.tier == render::SkyTier::low ? glm::vec4(48, 1.3f, 90, 2) : glm::vec4(96, 1.3f, 90, 3);
                list.before.push_back(SkyList::pass(CLOUD_MAKE_WHOLE, {{sky}, {with.shape}, {CLOUD_NOISE}, {CLOUD_NEAR}, {CLOUD_FAR}, {CLOUD_HIGH}, {list.add(l)}, {CLOUD_DEPTHS},
                                                                       {CLOUD_THROUGH}, {CLOUD_AGAIN}, {CLOUD_SKYLIGHT}, {CLOUD_SHADOW}, {HIGH_OPTICS}, {with.rain}, {strip}, {result}}, groups));
            }
        }
        if (!fresh)
            ++row;
    }
    // The low clouds of a view.
    void march(unsigned slot, const render::OpenSky& s, const Shared& with, const Inputs& in, bool fresh) {
        auto& view = views[slot];
        const auto tier = cloudTier(s.tier);
        const auto part = [&](unsigned by) { return (in.size + by - 1u) / by; };
        const glm::uvec2 traces = part(tier.ratio), kept = tier.places(in.size), wide = (traces + 1u) / 2u;
        const std::uint32_t base = CLOUD_VIEWS + CLOUD_OWN * slot, trace = base + CLOUD_TRACE, places = base + CLOUD_PLACES, spots = base + CLOUD_SPOTS;
        for (unsigned i = 0; i < CLOUD_OWN; ++i) {
            const SkyItem wants = i < CLOUD_TRACE ? SkyItem{"Clouds of a view", SkyShape::flat, SkyFormat::bits2, {kept, 1}}
                                                  : SkyItem{"Rays through clouds", SkyShape::flat, SkyFormat::half4, {traces, 1}};
            if (!items[base + i].same(wants)) {
                items[base + i] = wants;
                fresh = true;
            }
        }
        grow(CLOUD_COVER, "Farthest surface", SkyFormat::single, traces);
        grow(CLOUD_SHAFTS, "Shafts of light", SkyFormat::half4, wide);
        grow(CLOUD_AROUND, "Neighbours of rays", SkyFormat::bits4, traces);
        if (fresh)
            view.rays = 0;
        auto l = lamp;
        l.trace = {traces, cloudRay(tier, view.frames)};
        l.rebuilt = {kept, tier.rebuilt, view.rays > 0 ? tier.kept : 0.f};
        l.march = tier.march;
        const auto light = list.add(l);
        const std::uint32_t now = view.frames & 1, last = 1 - now;
        const glm::uvec3 traced{(traces + 7u) / 8u, 1};
        list.before.push_back(SkyList::pass(CLOUD_MAKE_SHAFTS, {{with.sky}, {with.shape}, {light}, {CLOUD_THROUGH}, {CLOUD_AGAIN}, {CLOUD_SKYLIGHT}, {CLOUD_SHADOW}, {CLOUD_SHAFTS}},
                                            {(wide + 7u) / 8u, 1}));
        shafts = CLOUD_SHAFTS, over.used.z = float(wide.x), over.used.w = float(wide.y);
        list.after.push_back(SkyList::pass(in.many ? CLOUD_COVER_MANY : CLOUD_MAKE_COVER, {{with.sky}, {light}, {CLOUD_DEPTH}, {CLOUD_COVER}}, traced));
        list.after.push_back(SkyList::pass(CLOUD_MARCH, {{with.sky}, {with.shape}, {CLOUD_NOISE}, {CLOUD_NEAR}, {CLOUD_FAR}, {CLOUD_HIGH}, {light}, {CLOUD_DEPTHS}, {CLOUD_THROUGH},
                                                         {CLOUD_AGAIN}, {CLOUD_SKYLIGHT}, {CLOUD_COVER}, {CLOUD_SHADOW}, {HIGH_OPTICS}, {with.rain}, {trace}, {places}}, traced));
        list.after.push_back(SkyList::pass(CLOUD_MAKE_AROUND, {{with.sky}, {with.shape}, {light}, {trace}, {places}, {spots}, {CLOUD_AROUND}}, traced));
        list.after.push_back(SkyList::pass(CLOUD_REBUILD, {{with.sky}, {with.shape}, {light}, {trace}, {places}, {base + last}, {CLOUD_AROUND}, {spots}, {base + now}},
                                           {(kept + 7u) / 8u, 1}));
        picture = base + now, distances = spots;
        over.rays = {kept, glm::vec2(in.size) / glm::vec2(kept)};
        over.spot = {(.5f - glm::vec2(l.trace.z, l.trace.w)) / glm::vec2(traces), 0, 0};
        marched = true;
        ++view.frames;
        ++view.rays;
    }

    std::vector<View> views;
    Low low;
    HighBake bake;
    float highGrown = 0;
    std::vector<CloudTask> tasks;
    CloudFrame cloud;
    CloudLamp lamp;
    FlashPlaces flash; // Lightning at this moment.
    render::SkyClouds before{};
    glm::dvec2 centre{0}, moved{0}; // Metres: the camera of the window, and how far the air had moved then.
    Seen seen;
    render::SkyTier shown = render::SkyTier::off;
    std::array<float, 3> gains{1, 1, 1}; // Exposure of the three pictures of the whole sky.
    unsigned older = 0, newer = 0, next = 1, row = 0, turn = 0, idle = 0;
    unsigned behind = 0; // Frames until all of the light has followed the last change.
    bool renew = false;  // This frame makes it new at once.
    unsigned held = 0;   // Frames until no map holds what was there before the clouds last changed.
    bool begun = false; // Shadow and whole sky are there.
    bool first = true;  // Nobody has seen a picture yet.
};

} // namespace engine::gpu::detail
