#pragma once
// What the clouds of Quality::openSky do in each frame of a view, as a list of passes that both devices run: see
// sky-graph.hpp. The shaders are open-sky-cloud-*.slang. GPU-free. See docs/open-sky.md.

#include "fog.hpp"
#include "sky-graph.hpp"
#include "../render/open-sky.hpp"
#include <cmath>

namespace engine::gpu::detail {
// Mirrors CloudLamp in the shaders: light, maps and sizes of one frame.
struct alignas(16) CloudLamp {
    glm::vec4 toLight{0};              // Unit, toward the sun or the moon. w: radius of its disc.
    glm::vec4 power{0};                // Its illuminance above the air. w: 1 without what the light volume held before.
    std::array<glm::vec4, 3> place{};  // Light volume, one level each.
    glm::vec4 block{0};                // The block of it that this pass renews.
    glm::vec4 shadow{0};               // Map of cloud shadow: kilometres to add to x and z, its width, height of its plane.
    glm::vec4 part{0};                 // First row that this frame renews, texels across, camera in the air frame.
    glm::vec4 march{0};                // Longest step count, factor on a step, range in kilometres, live steps to the light.
    glm::vec4 trace{0};                // Traced pixels across and down, place of the sample in its pixel.
    glm::vec4 rebuilt{0};              // Rebuilt pixels across and down, pixels of the view that one is wide, rays that history holds.
    glm::vec4 depth{0};                // Turns the depth buffer into metres along the axis.
    std::array<glm::vec4, 6> flash{}; // Lightning now, as FlashPlaces::places in open-sky-bolt.hpp.
};
static_assert(sizeof(CloudLamp) == 288);

// The clouds themselves. Mirrors CloudFrame in the shaders.
struct alignas(16) CloudFrame {
    glm::vec4 layer{0}; // Base and thickness in kilometres, cover, extinction per kilometre.
    glm::vec4 drift{0}; // Kilometres the air has moved, wrapped, then since the last frame.
};

// Mirrors CloudOver in open-sky-over.slang.
struct alignas(16) CloudOver {
    glm::vec4 depth{0}; // As CloudLamp::depth.
    glm::vec4 whole{0}; // How much of the two pictures of the whole sky, exposed as this view.
    glm::vec4 moved{0}; // Kilometres that the clouds have moved since the last frame, x and z.
    glm::vec4 flash{0}; // Light of lightning now, exposed.
};

// The head of the map of cloud shadow but for its mean. See CLOUD_HEADER in fog.slang.
struct alignas(16) CloudHead {
    glm::vec2 middle{0};                         // Metres of the scene.
    float plane = 0, perMetre = 0;               // Height of its plane there, 1/width.
    glm::vec2 way{0};                            // Metres toward x and z for each metre of height.
    std::uint32_t across = 0;
    float sea = 0;                               // Metres of the scene.
    glm::vec2 add{0}, unused{0};                 // Metres.
};
static_assert(sizeof(CloudHead) == 48);

inline constexpr unsigned cloudHeader = 6;       // Elements of 8 bytes before the texels of the shadow map, CLOUD_HEADER in fog.slang.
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
    CLOUD_NOISE = CLOUD_GIVEN, CLOUD_SHADOW, CLOUD_WHOLE, CLOUD_COVER = CLOUD_WHOLE + 3, CLOUD_TRACE, CLOUD_PLACES,
    CLOUD_VIEWS // Four for each view: the picture in two copies, then its distances.
};
enum CloudPass : std::uint32_t {
    CLOUD_MAKE_NOISE, CLOUD_NOISE_LEVEL, CLOUD_MAKE_SHADOW, CLOUD_SHADOW_HEAD, CLOUD_MAKE_WHOLE, CLOUD_MAKE_COVER, CLOUD_COVER_MANY,
    CLOUD_MARCH, CLOUD_REBUILD, CLOUD_PASSES
};
namespace clouds {
using enum SkyBind;
using enum SkyShape;
using enum SkyFormat;
inline constexpr SkyBinding SKY{0, constants, 0}, CLOUD{1, constants, 1}, SMOOTH{2, smooth, 0}, WRAP{3, wrap, 1}, NOISE{4, reads, 0, volume}, LAMP{10, constants, 2};
inline constexpr std::array noise{CLOUD, SkyBinding{30, writes, 0, volume, byte4}};
inline constexpr std::array level{NOISE, SkyBinding{30, writes, 0, volume, byte4}};
inline constexpr std::array shadow{SKY, CLOUD, SMOOTH, WRAP, NOISE, LAMP, SkyBinding{30, writes, 0, numbers, half4, 8}};
inline constexpr std::array head{CLOUD, SkyBinding{30, writes, 0, numbers, half4, 8}};
inline constexpr std::array whole{SKY, CLOUD, SMOOTH, WRAP, NOISE, LAMP, SkyBinding{12, reads, 7}, SkyBinding{13, reads, 8}, SkyBinding{30, writes, 0, flat, half4}};
inline constexpr std::array cover{SKY, LAMP, SkyBinding{12, exact, 7}, SkyBinding{30, writes, 0, flat, single}};
inline constexpr std::array coverMany{SKY, LAMP, SkyBinding{12, many, 7}, SkyBinding{30, writes, 0, flat, single}};
inline constexpr std::array march{SKY, CLOUD, SMOOTH, WRAP, NOISE, LAMP, SkyBinding{12, reads, 7}, SkyBinding{13, reads, 8}, SkyBinding{15, exact, 10},
                                  SkyBinding{30, writes, 0, flat, half4}, SkyBinding{31, writes, 1, flat, half4}};
inline constexpr std::array rebuild{SKY, CLOUD, SMOOTH, LAMP, SkyBinding{11, reads, 6}, SkyBinding{12, reads, 7}, SkyBinding{13, reads, 8}, SkyBinding{14, reads, 9},
                                    SkyBinding{30, writes, 0, flat, half4}, SkyBinding{31, writes, 1, flat, half4}};
inline constexpr std::array<SkyProgram, CLOUD_PASSES> programs{{
    {"open-sky-cloud-noise", "csCloudNoise", noise},
    {"open-sky-cloud-noise-level", "csCloudNoiseLevel", level},
    {"open-sky-cloud-shadow", "csCloudShadow", shadow},
    {"open-sky-cloud-head", "csCloudHead", head},
    {"open-sky-cloud-whole", "csCloudWhole", whole},
    {"open-sky-cloud-cover", "csCloudCover", cover},
    {"open-sky-cloud-cover-many", "csCloudCover", coverMany},
    {"open-sky-cloud-march", "csCloudMarch", march},
    {"open-sky-cloud-rebuild", "csCloudRebuild", rebuild},
}};
} // namespace clouds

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
    float inWhole = 0;      // Exposure of this view over that of whole[1], for the light of the sky. 0 without clouds.
    bool on = false;        // There are clouds in this frame.
    bool marched = false;   // The view has a picture of its own.
    std::uint32_t picture = 0, distances = 0; // Of that view.

    explicit CloudWork(unsigned slots = 1) : items(CLOUD_VIEWS + 4 * slots), views(slots) {
        for (std::uint32_t i = 0; i < CLOUD_GIVEN; ++i)
            items[i].name = "Sky";
    }

    template <class Frame>
    void plan(unsigned slot, const render::OpenSky& s, const Frame& frame, const Inputs& in) {
        list.clear();
        on = marched = false;
        inWhole = 0;
        auto& view = views.at(slot);
        if (s.clouds.cover <= 0 || !in.ready) {
            view.rays = 0;
            if (s.clouds.cover <= 0 && ++idle == 4 * unsigned(views.size()) + 120) // Clouds may come back soon.
                forget();
            return;
        }
        idle = 0;
        const bool first = !items[CLOUD_NOISE].wanted(), fresh = first || in.cut || !begun;
        if (first) {
            items[CLOUD_NOISE] = {"Cloud noise", SkyShape::volume, SkyFormat::byte4, {NOISE, NOISE, NOISE}, 6};
            items[CLOUD_SHADOW] = {"Cloud shadow", SkyShape::numbers, SkyFormat::half4, {unsigned(cloudShadowBytes), 1, 1}};
        }
        const unsigned side = s.tier == render::SkyTier::low ? 768 : 256;
        if (items[CLOUD_WHOLE].size.x != side) {
            for (unsigned i = 0; i < 3; ++i)
                items[CLOUD_WHOLE + i] = {"Whole sky with clouds", SkyShape::flat, SkyFormat::half4, {side, side, 1}};
            begun = false;
        }

        const auto cloud = cloudFrame(s, view);
        const auto sky = list.add(frame), shape = list.add(cloud);
        auto lamp = this->lamp(s, frame, in);
        if (first) {
            list.before.push_back(SkyList::pass(CLOUD_MAKE_NOISE, {{shape}, {CLOUD_NOISE, 0}}, glm::uvec3(NOISE / 4)));
            for (unsigned i = 1; i < items[CLOUD_NOISE].levels; ++i)
                list.before.push_back(SkyList::pass(CLOUD_NOISE_LEVEL, {{CLOUD_NOISE, i - 1}, {CLOUD_NOISE, i}}, glm::uvec3(std::max(1u, (NOISE >> i) / 4))));
        }
        if (in.drives) {
            constexpr unsigned rows = cloudShadowSide / SHARES;
            lamp.part.x = fresh ? 0.f : float(turn % SHARES * rows);
            const auto block = list.add(lamp);
            list.before.push_back(SkyList::pass(CLOUD_MAKE_SHADOW, {{sky}, {shape}, {CLOUD_NOISE}, {block}, {CLOUD_SHADOW}},
                                                {cloudShadowSide / 8, (fresh ? cloudShadowSide : rows) / 8, 1}));
            list.before.push_back(SkyList::pass(CLOUD_SHADOW_HEAD, {{list.add(head(s, lamp, frame.eye))}, {CLOUD_SHADOW}}, {1, 1, 1}));
            wholeSky(s, frame, shape, lamp, side, fresh, in.gain);
            begun = true;
            ++turn;
        }
        on = begun;
        const auto share = [&](unsigned i, float t) { return t * in.gain / gains[i]; };
        const float t = newer == older ? 1.f : float(row) / SHARES;
        whole = {CLOUD_WHOLE + older, CLOUD_WHOLE + newer};
        over = {in.depth, {share(older, 1 - t), share(newer, t), t, 0}, {cloud.drift.z, cloud.drift.w, 0, 0}, {}};
        inWhole = in.gain / gains[newer];

        if (s.tier == render::SkyTier::low || in.size.x < 256 || !on)
            return;
        const bool fine = s.tier == render::SkyTier::high;
        const unsigned ratio = fine ? 2 : 4, wide = fine ? 1 : 2, across = ratio / wide;
        const auto part = [&](unsigned by) { return (in.size + by - 1u) / by; };
        const glm::uvec2 T = part(ratio), R = part(wide);
        const std::uint32_t base = CLOUD_VIEWS + 4 * slot;
        for (unsigned i = 0; i < 4; ++i) {
            const SkyItem wants{i < 2 ? "Clouds of a view" : "Distances of clouds", SkyShape::flat, SkyFormat::half4, {R, 1}};
            if (!items[base + i].same(wants)) {
                items[base + i] = wants;
                view.rays = 0;
            }
        }
        // Views share what lives for one frame. It grows to the largest one.
        const auto room = glm::max(T, glm::uvec2(items[CLOUD_TRACE].size));
        items[CLOUD_COVER] = {"Farthest surface", SkyShape::flat, SkyFormat::single, {room, 1}};
        items[CLOUD_TRACE] = {"Rays through clouds", SkyShape::flat, SkyFormat::half4, {room, 1}};
        items[CLOUD_PLACES] = {"Distances of those", SkyShape::flat, SkyFormat::half4, {room, 1}};
        if (fresh || in.cut)
            view.rays = 0;
        // Which of the rebuilt pixels under a traced one gets the ray now.
        constexpr std::array<unsigned, 4> order{0, 3, 1, 2};
        const unsigned spot = across == 1 ? 0 : order[view.frames % order.size()];
        lamp.trace = {T, (glm::vec2(spot % across, spot / across) + .5f) / float(across)};
        lamp.rebuilt = {R, wide, view.rays > 0 ? 8.f : 0.f};
        lamp.march = fine ? glm::vec4(160, .8f, 150, 4) : glm::vec4(96, 1.3f, 90, 3);
        const auto block = list.add(lamp);
        const std::uint32_t now = view.frames & 1, last = 1 - now;
        const glm::uvec3 traced{(T + 7u) / 8u, 1}, rebuilt{(R + 7u) / 8u, 1};
        list.after.push_back(SkyList::pass(in.many ? CLOUD_COVER_MANY : CLOUD_MAKE_COVER, {{sky}, {block}, {CLOUD_DEPTH}, {CLOUD_COVER}}, traced));
        list.after.push_back(SkyList::pass(CLOUD_MARCH, {{sky}, {shape}, {CLOUD_NOISE}, {block}, {CLOUD_THROUGH}, {CLOUD_AGAIN}, {CLOUD_COVER}, {CLOUD_TRACE}, {CLOUD_PLACES}}, traced));
        list.after.push_back(SkyList::pass(CLOUD_REBUILD, {{sky}, {shape}, {block}, {CLOUD_TRACE}, {CLOUD_PLACES}, {base + last}, {base + 2 + last}, {base + now}, {base + 2 + now}},
                                           rebuilt));
        picture = base + now, distances = base + 2 + now;
        marched = true;
        ++view.frames;
        ++view.rays;
    }
    void release(unsigned slot) {
        views.at(slot) = {};
        for (unsigned i = 0; i < 4; ++i)
            items[CLOUD_VIEWS + 4 * slot + i].size = {};
    }
    // The clouds are gone, or the programs or the images are new.
    void forget() {
        for (auto& item : items)
            item.size = {};
        for (auto& view : views)
            view = {};
        begun = false;
    }

  private:
    struct View {
        unsigned frames = 0;
        unsigned rays = 0; // Frames that its picture holds.
        double driftX = 0, driftZ = 0;
        bool drifted = false;
    };
    static constexpr unsigned NOISE = 64;
    static constexpr unsigned SHARES = 16; // Frames that a turn of the maps takes.
    static constexpr double WRAP = 48;     // Kilometres after which everything repeats in the air.

    static CloudFrame cloudFrame(const render::OpenSky& s, View& view) {
        const auto wrapped = [](double metres) {
            const double km = metres / 1000;
            return float(km - std::floor(km / WRAP) * WRAP);
        };
        const auto& c = s.clouds;
        const float x = view.drifted ? float((s.driftX - view.driftX) / 1000) : 0.f, z = view.drifted ? float((s.driftZ - view.driftZ) / 1000) : 0.f;
        view.driftX = s.driftX, view.driftZ = s.driftZ, view.drifted = true;
        return {{c.height / 1000, c.thickness / 1000, c.cover, 40 * c.density}, {wrapped(s.driftX), wrapped(s.driftZ), x, z}};
    }
    template <class Frame>
    static CloudLamp lamp(const render::OpenSky& s, const Frame& frame, const Inputs& in) {
        CloudLamp l;
        const bool sunny = frame.sun.y > -.06f;
        l.toLight = sunny ? frame.sun : frame.moon;
        l.power = {glm::vec3(sunny ? frame.sunLight : frame.moonLight), in.cut ? 1.f : 0.f};
        const auto add = [](double metres) { return float(-metres / 1000 + std::ceil(metres / 1000 / WRAP) * WRAP); };
        l.shadow = {add(s.driftX), add(s.driftZ), WRAP, s.clouds.height / 1000};
        l.part.y = float(cloudShadowSide);
        l.depth = in.depth;
        return l;
    }
    static CloudHead head(const render::OpenSky& s, const CloudLamp& l, glm::vec3 eye) {
        CloudHead h;
        h.middle = {eye.x, eye.z};
        h.plane = 1000 * l.shadow.w + s.air.seaLevel, h.perMetre = .001f / l.shadow.z;
        h.way = glm::vec2(l.toLight.x, l.toLight.z) / std::max(.03f, l.toLight.y);
        h.across = cloudShadowSide, h.sea = s.air.seaLevel;
        h.add = 1000.f * glm::vec2(l.shadow);
        return h;
    }
    template <class Frame>
    void wholeSky(const render::OpenSky& s, Frame frame, std::uint32_t shape, CloudLamp lamp, unsigned side, bool fresh, float gain) {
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
        lamp.trace = {side, side, 0, 0};
        lamp.part.x = fresh ? 0.f : float(row * rows);
        lamp.march = {48, s.tier == render::SkyTier::low ? 1.3f : 2.f, 90, 2};
        const auto sky = list.add(frame), block = list.add(lamp);
        list.before.push_back(SkyList::pass(CLOUD_MAKE_WHOLE, {{sky}, {shape}, {CLOUD_NOISE}, {block}, {CLOUD_THROUGH}, {CLOUD_AGAIN}, {CLOUD_WHOLE + to}},
                                            {side / 8, (fresh ? side : rows) / 8, 1}));
        if (!fresh)
            ++row;
    }

    std::vector<View> views;
    std::array<float, 3> gains{1, 1, 1}; // Exposure of the three pictures of the whole sky.
    unsigned older = 0, newer = 0, next = 1, row = 0, turn = 0, idle = 0;
    bool begun = false; // Shadow and whole sky are there.
};

} // namespace engine::gpu::detail
