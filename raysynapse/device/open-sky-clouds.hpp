#pragma once
// Device side of the clouds of render::OpenSky: the constants that every backend uploads, the sizes of the maps and the
// tiles to update in a frame. GPU-free, so the portable tests check it. The cloud model is in
// render/open-sky-clouds.hpp, the passes in shaders/open-sky-cloud-bodies.slang.
//
// The maps are fixed in the moving air around the camera and addressed toroidally, so a tile keeps its texels while the
// camera moves. Three parts of the work:
//   cloudNoise     once, when clouds are first requested: csCloudNoise in slabs, then csCloudNoiseLevel for each smaller level.
//   CloudSchedule::start  all maps, after the noise and after a cut. cloudHigh and cloudFar must be complete before the
//                  first image. The near boxes may follow: until then CloudFrame::place.w is 0 and the far map draws.
//   CloudSchedule::frame  a few tiles in each later frame.
#include "../render/open-sky-clouds.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

namespace raysynapse::gpu::detail {
using CloudFrame = render::detail::CloudFrame;

// Sizes of the cloud maps. The low tier keeps one coarse box around the camera, because the far map alone shows
// vertical streaks in nearby clouds.
struct CloudSizes {
    int boxes = 3;                                 // Around the camera, each twice as wide as the last.
    int columns = 384, heights = 43;               // Of one box. Four heights share a texel and neighbours share one: 1 + 3 n.
    int stormHeights = 85;                         // The same of a storm, whose volume has half as many columns along its side.
    static constexpr int stormParts = 7;           // Parts in which its heights are generated. The anvil is one more.
    double box = 15.36, known = .25;               // Kilometres: width of the first box, and the maximum distance that it stores.
    int across = 768, high = 384;                  // Columns along the side: 64 and 256 metres wide in the two far maps, 512 in the high one.
    double farWide = 49.152, farWider = 196.608, highWide = 196.608; // In kilometres. Clouds 98 km away are half a degree above the horizon.
    int noise = 128; // Texels along a side of the noise, 1.6 kilometres wide. All tiers use levels of the same noise.
    [[nodiscard]] int layers() const { return boxes * (heights - 1) / 3; }
    // Layers of the volumes for this many storms.
    [[nodiscard]] int stormLayers(int storms) const { return storms * ((stormHeights - 1) / 3 + 1); } // The last one is the anvil.
    [[nodiscard]] int stormColumns() const { return columns / 2; }
    [[nodiscard]] std::uint64_t bytes(int storms) const {
        std::uint64_t texels = 0;
        for (auto n = std::uint64_t(noise); n > 0; n /= 2)
            texels += n * n * n;
        return texels * 2 + std::uint64_t(columns) * std::uint64_t(columns) * std::uint64_t(layers()) * 4 +
               std::uint64_t(stormColumns()) * std::uint64_t(stormColumns()) * std::uint64_t(stormLayers(storms)) * 4 +
               std::uint64_t(across) * std::uint64_t(across) * 2 * 8 + std::uint64_t(high) * std::uint64_t(high) * 8;
    }
    [[nodiscard]] int noiseLevels() const { return std::bit_width(unsigned(noise)); }
    bool operator==(const CloudSizes&) const = default;
};
[[nodiscard]] inline CloudSizes cloudSizes(render::SkyTier tier) {
    CloudSizes s;
    if (tier == render::SkyTier::low) {
        s.boxes = 1, s.columns = 256, s.heights = 43, s.box = 30.72, s.known = .75, s.noise = 64;
        s.across = 512, s.high = 256, s.farWide = 32.768, s.farWider = s.highWide = 131.072; // Rays of this tier end after 60 kilometres.
    }
    if (tier == render::SkyTier::high)
        s.columns = 512, s.heights = 64, s.box = 16.384;
    return s;
}

// Constants of one dispatch of a map pass. Each layer of the dispatch is one tile.
struct CloudTiles {
    static constexpr int most = 15;
    glm::ivec4 size{0}; // Texels along the side of a tile, number of tiles, first layer or slab, texels of the map.
    std::array<glm::vec4, most> tiles{}; // First texel, corner in the air frame. For a storm first texel, part of the heights and which storm: its volume goes with it.
};
static_assert(sizeof(CloudTiles) == 256);

enum class CloudStep { noise, noiseLevel, boxes, storms, columns, high };
// `groups` for dispatch. noiseLevel writes level `level` from the one before, boxes writes layers `tiles.size.z` times
// the layers of a box and on, storms writes the volumes of storms, columns and high write layer tiles.size.z.
struct CloudTask {
    CloudStep pass = CloudStep::noise;
    int level = 0;
    glm::uvec3 groups{0};
    CloudTiles tiles{};
};

// Per-frame state: the camera, the displacement of the air, and which boxes are ready.
inline CloudFrame cloudFrame(const render::OpenSky& sky, glm::dvec3 eye, const CloudSizes& z, glm::dvec2 lastDrift, float ready = 1,
                             const render::SkyCoverMap* map = nullptr, const render::detail::CloudNumbers* known = nullptr) {
    using render::detail::cloudMod;
    using render::detail::cloudUnit;
    CloudFrame f = render::detail::cloudState(sky, {eye.x, eye.z}, map, known);
    f.place.w = z.boxes > 0 ? ready : 0;
    const glm::dvec2 moved = (glm::dvec2(sky.driftX, sky.driftZ) - lastDrift) / 1000.;
    f.drift.x = float(moved.x), f.drift.y = float(moved.y);
    f.drift.w = std::log2(128.f / float(z.noise));
    f.eye.z = float(z.columns), f.eye.w = float(z.boxes), f.maps.w = float(z.stormHeights);
    const auto shift = [&](double wide) { return glm::vec2(cloudMod(f.unit.x * cloudUnit, wide), cloudMod(f.unit.y * cloudUnit, wide)); };
    // The heights of the boxes are quantized, so that a change of the weather rarely regenerates them.
    constexpr std::array<glm::vec2, 7> tall{{{1.5f, 1.2f}, {2.5f, 1.25f}, {4, 1.3f}, {6, 1.4f}, {9, 1.6f}, {13, 1.75f}, {20, 1.9f}}};
    glm::vec2 rise = tall.back();
    for (const auto& t : tall)
        if (t.x >= f.reach.z - f.nearRise.x) { // Storms have separate volumes, so a distant one does not affect the boxes.
            rise = t;
            break;
        }
    f.nearRise = {f.nearRise.x, rise.x, rise.y, float(z.heights)};
    for (int i = 0; i < 3; ++i) {
        const double wide = z.box * double(1 << i);
        f.boxes[std::size_t(i)] = {shift(wide), wide, z.known * double(1 << i)};
    }
    f.farPlace = {shift(z.farWide), z.farWide, float(z.across)};
    f.farWide = {shift(z.farWider), z.farWider, float(z.across)};
    f.highPlace = {shift(z.highWide), z.highWide, float(z.high)};
    return f;
}

// Shared constants while one weather blends into the next: light, shade and the air. `a` and `b`: the constants of
// their maps. `t`: 0 to 1.
inline CloudFrame cloudBetween(const CloudFrame& a, const CloudFrame& b, float t) {
    CloudFrame f = a;
    for (const auto part : {&CloudFrame::reach, &CloudFrame::heaps, &CloudFrame::rain})
        f.*part = glm::mix(a.*part, b.*part, t);
    return f;
}

// Schedules the tile updates. `out` is overwritten and keeps its capacity. Constants of one program: at most 32 blocks
// a frame.
class CloudSchedule {
    CloudSizes z_;
    unsigned turn_ = 0, far_ = 0; // Frames, and tiles of the maps far away.
    // Content of a box tile: its position in the unbounded air, the frame of its update, and whether it was
    // empty.
    struct Held { glm::ivec2 place{std::numeric_limits<int>::min()}; int since = 0; bool clear = false; };
    std::array<std::vector<Held>, 3> held_;
    // All inputs of the map of an anvil, which exists from an age of 0.25.
    using Ice = std::array<float, 8>;
    static Ice ice(const CloudFrame& f, std::size_t i) {
        const auto &a = f.storms[2 * i], &b = f.storms[2 * i + 1];
        return {a.z, std::max(.25f, a.w), b.x, b.y, f.wind.x, f.wind.y, f.habit.w, f.heaps.y};
    }
    std::array<Ice, 4> ices_{}; // What each map holds.

    static CloudTask work(CloudStep pass, int side, int layer, int texels) {
        CloudTask w;
        w.pass = pass;
        w.groups = {unsigned(side) / 8, unsigned(side) / 8, 0};
        w.tiles.size = {side, 0, layer, texels};
        return w;
    }
    static void put(std::vector<CloudTask>& out, CloudTask& w, glm::vec4 tile) {
        w.tiles.tiles[std::size_t(w.tiles.size.y++)] = tile;
        ++w.groups.z;
        if (w.tiles.size.y == CloudTiles::most) {
            out.push_back(w);
            w.tiles.size.y = 0, w.groups.z = 0;
        }
    }
    // The tiles of a map that lie around the camera.
    struct Grid {
        int n, side;
        double step;
        glm::ivec2 first{0};
        glm::dvec2 shift{0};
        Grid(const CloudFrame& f, double wide, int texels, int across) : n(texels / across), side(across), step(wide / n) {
            for (int i = 0; i < 2; ++i) {
                shift[i] = render::detail::cloudMod(f.unit[i] * render::detail::cloudUnit, wide); // The shader adds this to the air frame.
                first[i] = int(std::floor((double(f.eye[i]) + shift[i]) / step + .5)) - n / 2;
            }
        }
        [[nodiscard]] glm::ivec2 tile(int k) const { return first + glm::ivec2(k % n, k / n); }
        [[nodiscard]] glm::ivec2 slot(glm::ivec2 t) const { return ((t % n) + n) % n; }
        [[nodiscard]] glm::vec2 corner(glm::ivec2 t) const { return glm::vec2(glm::dvec2(t) * step - shift); }
        [[nodiscard]] glm::vec4 block(glm::ivec2 t) const { return {glm::vec2(slot(t) * side), corner(t)}; }
    };
    // `from` and `count` of them.
    void square(std::vector<CloudTask>& out, const CloudFrame& f, CloudStep pass, double wide, int texels, int side, int layer, int from, int count) const {
        const Grid grid(f, wide, texels, side);
        auto w = work(pass, side, layer, texels);
        for (int k = from; k < std::min(grid.n * grid.n, from + count); ++k)
            put(out, w, grid.block(grid.tile(k)));
        if (w.tiles.size.y > 0)
            out.push_back(w);
    }
    [[nodiscard]] Grid box(const CloudFrame& f, int i) const { return {f, z_.box * double(1 << i), z_.columns, 32}; }
    [[nodiscard]] static int period(int i) { return 144 << i; }
    // Maximum age of a tile in frames. Evolving clouds jump when their tile is updated, and the visible jump is
    // angular. The limit keeps that angle at or below the one of a cloud straight above, at 1.2 km and 144 frames.
    // Distant tiles update at down to half that rate, and distant tiles behind the camera at half of that again.
    // `ahead`: horizontal view direction, or zero.
    [[nodiscard]] static int lasts(const CloudFrame& f, int i, const Grid& grid, glm::ivec2 t, glm::vec2 ahead) {
        const float wide = float(grid.step), close = 2.4f * float(1 << i);
        const glm::vec2 eye(f.eye), a = grid.corner(t), d = glm::max(glm::vec2(0), glm::max(a - eye, eye - a - wide)), way = a + .5f * wide - eye;
        const float away = glm::length(d);
        const int frames = int(float(period(i)) * std::clamp(away / close, 1.f, 2.f));
        const bool behind = away > close && glm::dot(ahead, ahead) > .25f && glm::dot(way, glm::normalize(ahead)) < .2f * glm::length(way) - .5f * wide;
        return behind ? 2 * frames : frames;
    }
    // Updates the most overdue tiles, `most` in a frame, or with `waits` only the ones that have just
    // entered a box.
    void overdue(std::vector<CloudTask>& out, const CloudFrame& f, glm::vec2 ahead, int most, bool waits) {
        struct Due { float late; int box; glm::ivec2 tile; };
        std::vector<Due> due;
        for (int i = 0; i < z_.boxes; ++i) {
            const Grid grid = box(f, i);
            for (int k = 0; k < grid.n * grid.n; ++k) {
                const glm::ivec2 t = grid.tile(k), at = grid.slot(t);
                const auto& h = held_[std::size_t(i)][std::size_t(at.y * grid.n + at.x)];
                // Tiles that have just entered a box come first, nearest first.
                const float late = h.place != t ? 1e6f / float(1 + (1 << i)) : float(int(turn_) - h.since) / float(lasts(f, i, grid, t, ahead));
                if (late >= (waits ? 1e5f : 1.f))
                    due.push_back({late, i, t});
            }
        }
        std::ranges::stable_sort(due, std::greater{}, &Due::late);
        const render::detail::CloudReader read{f};
        std::array<CloudTask, 3> tasks;
        for (int i = 0; i < 3; ++i)
            tasks[std::size_t(i)] = work(CloudStep::boxes, 32, i, z_.columns);
        int written = 0, looked = 0;
        for (const auto& [late, i, t] : due) {
            if (written >= most || looked++ >= 4 * most)
                break;
            const Grid grid = box(f, i);
            const glm::ivec2 at = grid.slot(t);
            auto& h = held_[std::size_t(i)][std::size_t(at.y * grid.n + at.x)];
            // All empty tiles are identical, so a tile that stays empty is not written.
            const bool clear = read.clear(grid.corner(t), float(grid.step), float(z_.known) * float(1 << i) + .05f), same = clear && h.clear;
            h = {t, int(turn_), clear};
            if (!same)
                put(out, tasks[std::size_t(i)], grid.block(t)), ++written;
        }
        for (const auto& w : tasks)
            if (w.tiles.size.y > 0)
                out.push_back(w);
    }
    [[nodiscard]] int across() const { return z_.columns / 32; }
    [[nodiscard]] int stormAcross() const { return z_.stormColumns() / 32; }
    // Tile `k` of storm `i`, in a scattered order that spreads the costly tiles in the middle of a storm.
    void put(std::vector<CloudTask>& out, CloudTask& w, int i, int k, bool anvil = true) const {
        const int h = stormAcross(), n = k * 787 % stormTiles(), j = n / (CloudSizes::stormParts + 1), part = n % (CloudSizes::stormParts + 1); // 787 is prime and divides no tile count.
        if (anvil || part < CloudSizes::stormParts)
            put(out, w, {j % h * 32, j / h * 32, part, i});
    }

public:
    // `turn`: continues the frame count of another schedule.
    explicit CloudSchedule(const CloudSizes& sizes = {}, unsigned turn = 0) : z_(sizes), turn_(turn) {
        for (int i = 0; i < z_.boxes; ++i)
            held_[std::size_t(i)].resize(std::size_t(across() * across()));
    }
    [[nodiscard]] const CloudSizes& sizes() const { return z_; }
    [[nodiscard]] unsigned turn() const { return turn_; }

    // The complete noise. Its levels must run in sequence. The passes write into a buffer, one texel of two bytes after
    // the other in rows of 256 bytes, and `tiles.size.w` rows in a slice. After each task it must be copied into
    // `level` of the volume, from slice `tiles.size.z` on: an eighth of the first level, or all of a smaller one.
    void noise(std::vector<CloudTask>& out) const {
        out.clear();
        const int n = z_.noise;
        for (int k = 0; k < 8; ++k) {
            CloudTask w;
            w.groups = {unsigned(n) / 16, unsigned(n) / 8, unsigned(n) / 8 / 8};
            w.tiles.size = {0, 0, n / 8 * k, n};
            out.push_back(w);
        }
        for (int level = 1; level < z_.noiseLevels(); ++level) {
            CloudTask w;
            w.pass = CloudStep::noiseLevel, w.level = level;
            w.groups = {unsigned(std::max(1, (n >> level) / 16)), unsigned(std::max(1, (n >> level) / 4)), unsigned(std::max(1, (n >> level) / 4))};
            w.tiles.size = {0, 0, 0, n >> level};
            out.push_back(w);
        }
    }
    // The volume of storm `i` has stormTiles() tiles. Writes a range of them, for a new storm.
    [[nodiscard]] int stormTiles() const { return stormAcross() * stormAcross() * (CloudSizes::stormParts + 1); }
    void storm(int i, int from, int count, std::vector<CloudTask>& out) {
        out.clear();
        ices_[std::size_t(i)] = {}; // Its tiles can come from several frames.
        auto w = work(CloudStep::storms, 32, 0, z_.stormColumns());
        for (int k = from; k < std::min(stormTiles(), from + count); ++k)
            put(out, w, i, k);
        if (w.tiles.size.y > 0)
            out.push_back(w);
    }
    // Step 0 to startSteps - 1 of generating all maps except those of storms. The far maps and the high one are
    // complete after farSteps, the boxes after the last step. Run one step a frame, several at once after a cut, or
    // `part` of `parts` of one.
    static constexpr int farSteps = 4, startSteps = 16;
    static constexpr int stormRound = 288; // Frames in which frame() updates a storm once.
    void start(const CloudFrame& f, int step, std::vector<CloudTask>& out, int part = 0, int parts = 1) {
        out.clear();
        if (step < farSteps) {
            const int wide = z_.across / 64, high = z_.high / 64, some = wide * wide / farSteps;
            const int from = step * some + some * part / parts, count = some * (part + 1) / parts - some * part / parts;
            if (step == 0)
                square(out, f, CloudStep::high, z_.highWide, z_.high, 64, int(f.maps.x), high * high * part / parts, high * high * (part + 1) / parts - high * high * part / parts);
            square(out, f, CloudStep::columns, z_.farWide, z_.across, 64, 0, from, count);
            square(out, f, CloudStep::columns, z_.farWider, z_.across, 64, 1, from, count);
            return;
        }
        const int steps = (startSteps - farSteps) * parts, now = (step - farSteps) * parts + part;
        for (int i = 0; i < z_.boxes; ++i) {
            const int total = across() * across(), from = total * now / steps, to = total * (now + 1) / steps;
            square(out, f, CloudStep::boxes, z_.box * double(1 << i), z_.columns, 32, i, from, to - from);
            const Grid grid = box(f, i);
            for (int k = from; k < to; ++k) { // Staggered update times, so that not all tiles become due in the same frame.
                const glm::ivec2 t = grid.tile(k), at = grid.slot(t);
                const double turned = double(k) * .6180339887;
                held_[std::size_t(i)][std::size_t(at.y * grid.n + at.x)] = {t, int(turn_) - int((turned - std::floor(turned)) * period(i)), false};
            }
        }
    }
    // The updates of one frame. Nearby clouds in view are updated within 144 frames, distant ones and those behind the
    // camera later, the far maps within 360 and the high one within 180. At most two box tiles a frame. `ahead`: X and
    // Z of the view direction, of length 1 for a horizontal view. Without it every direction counts as visible.
    // `waits`: while another set of maps exists, only storms, tiles that enter a box and, at half rate, the far maps
    // are updated. Storms belong to no set, so only one schedule requests them.
    void frame(const CloudFrame& f, std::vector<CloudTask>& out, glm::vec2 ahead = {0, 0}, bool waits = false, bool storms = true) {
        out.clear();
        const auto turn = turn_++;
        const bool rests = waits && turn % 2 != 0; // The far maps of both sets need updates.
        const int slow = int(far_ % 5), round = int(far_ / 5 % (1u << 20));
        const int wide = z_.across / 64, high = z_.high / 64;
        far_ += !rests;
        if (slow == 4 && !rests)
            square(out, f, CloudStep::high, z_.highWide, z_.high, 64, int(f.maps.x), round % (high * high), 1);
        else if (!rests)
            square(out, f, CloudStep::columns, slow % 2 ? z_.farWider : z_.farWide, z_.across, 64, slow % 2, (2 * round + slow / 2) % (wide * wide), 1);
        // Full update within 288 frames, which is enough for a distant storm whose convection rises by a few metres a
        // second. Storms are interleaved.
        auto w = work(CloudStep::storms, 32, 0, z_.stormColumns());
        for (int i = 0; i < 4 && storms; ++i) {
            const int at = (int(turn % stormRound) + i * stormRound / 4) % stormRound, all = stormTiles();
            for (int k = at * all / stormRound; k < (at + 1) * all / stormRound && f.storms[std::size_t(2 * i)].z > 0; ++k)
                put(out, w, i, k, false);
        }
        // An anvil grows by up to 200 m/s, so its map is updated as a whole to avoid visible tile borders. Only when it
        // changes, and for one storm in a frame.
        for (unsigned k = 0; k < 4 && storms; ++k) {
            const std::size_t i = (turn + k) % 4;
            if (f.storms[2 * i].z <= 0 || ices_[i] == ice(f, i))
                continue;
            ices_[i] = ice(f, i);
            for (int j = 0, h = stormAcross(); j < h * h; ++j)
                put(out, w, {j % h * 32, j / h * 32, CloudSizes::stormParts, int(i)});
            break;
        }
        if (w.tiles.size.y > 0)
            out.push_back(w);
        overdue(out, f, ahead, 2, waits);
    }
};
} // namespace raysynapse::gpu::detail
