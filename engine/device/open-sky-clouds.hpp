#pragma once
// The device side of the clouds of render::OpenSky: the constants that both devices upload, the sizes of the maps and
// which of their tiles are due in a frame. GPU-free, so the portable tests check it. The rules of the clouds are in
// render/open-sky-clouds.hpp, the passes in shaders/open-sky-cloud-bodies.slang.
//
// The maps rest in the moving air around the camera and repeat at their borders, so a tile keeps its texels while the
// camera flies. Three parts of the work:
//   cloudNoise     once, when clouds are first asked for: csCloudNoise in slabs, then csCloudNoiseLevel for each smaller level.
//   CloudSchedule::start  everything, after the noise and after a cut. cloudHigh and cloudFar must be whole before the
//                  first picture. The near boxes may follow: until then CloudFrame::place.w is 0 and the far map draws.
//   CloudSchedule::frame  a few tiles in each later frame.
#include "../render/open-sky-clouds.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

namespace engine::gpu::detail {
using CloudFrame = render::detail::CloudFrame;

// How large the maps are. Low has no boxes around the camera, which leaves the far map and the volumes of storms.
struct CloudSizes {
    int boxes = 3;                                 // Around the camera, each twice as wide as the last.
    int columns = 384, heights = 43;               // Of one box. Four heights share a texel and neighbours share one: 1 + 3 n.
    double box = 15.36, known = .25;               // Kilometres: width of the first box, and the longest distance that it holds.
    int across = 768, high = 384;                  // Columns along the side: 64 and 256 metres wide in the two far maps, 512 in the high one.
    double farWide = 49.152, farWider = 196.608, highWide = 196.608; // On the ground, clouds 98 kilometres away stand half a degree high.
    [[nodiscard]] int layers(bool storms) const { return (boxes + (storms ? 1 : 0)) * (heights - 1) / 3; }
    [[nodiscard]] std::uint64_t bytes(bool storms) const {
        std::uint64_t noise = 0;
        for (std::uint64_t n = noiseSize; n > 0; n /= 2)
            noise += n * n * n * 2;
        return noise + std::uint64_t(columns) * std::uint64_t(columns) * std::uint64_t(layers(storms)) * 4 +
               std::uint64_t(across) * std::uint64_t(across) * 2 * 8 + std::uint64_t(high) * std::uint64_t(high) * 8;
    }
    static constexpr int noiseSize = 128, noiseLevels = 8;
    bool operator==(const CloudSizes&) const = default;
};
[[nodiscard]] inline CloudSizes cloudSizes(render::SkyTier tier) {
    CloudSizes s;
    if (tier == render::SkyTier::low)
        s.boxes = 0, s.columns = 256, s.heights = 43;
    if (tier == render::SkyTier::high)
        s.columns = 512, s.heights = 64, s.box = 16.384;
    return s;
}

// Constants of one dispatch of a pass that makes a map. One layer of the dispatch is one tile.
struct CloudTiles {
    static constexpr int most = 15;
    glm::ivec4 size{0}; // Texels along the side of a tile, number of tiles, first layer or slab, texels of the map.
    std::array<glm::vec4, most> tiles{}; // First texel, corner in the air frame.
};
static_assert(sizeof(CloudTiles) == 256);

enum class CloudStep { noise, noiseLevel, boxes, columns, high };
// `groups` for dispatch. noiseLevel writes level `level` from the one before, boxes writes layers `tiles.size.z` times
// the layers of a box and on, columns writes layer tiles.size.z.
struct CloudTask {
    CloudStep pass = CloudStep::noise;
    int level = 0;
    glm::uvec3 groups{0};
    CloudTiles tiles{};
};

// What changes from frame to frame: the camera, how far the air has moved, and which boxes are ready.
inline CloudFrame cloudFrame(const render::OpenSky& sky, glm::dvec3 eye, const CloudSizes& z, glm::dvec2 lastDrift, float ready = 1,
                             const render::SkyCoverMap* map = nullptr) {
    using render::detail::cloudMod;
    using render::detail::cloudUnit;
    CloudFrame f = render::detail::cloudState(sky, {eye.x, eye.z}, map);
    f.place.w = z.boxes > 0 ? ready : 0;
    const glm::dvec2 moved = (glm::dvec2(sky.driftX, sky.driftZ) - lastDrift) / 1000.;
    f.drift.x = float(moved.x), f.drift.y = float(moved.y);
    f.eye.z = float(z.columns), f.eye.w = float(z.boxes);
    const auto shift = [&](double wide) { return glm::vec2(cloudMod(f.unit.x * cloudUnit, wide), cloudMod(f.unit.y * cloudUnit, wide)); };
    // The heights of the boxes come in few sizes, so that a change of the weather rarely makes them anew.
    constexpr std::array<glm::vec2, 7> tall{{{1.5f, 1.2f}, {2.5f, 1.25f}, {4, 1.3f}, {6, 1.4f}, {9, 1.6f}, {13, 1.75f}, {20, 1.9f}}};
    glm::vec2 rise = tall.back();
    for (const auto& t : tall)
        if (t.x >= f.reach.y - f.reach.x) {
            rise = t;
            break;
        }
    f.nearRise = {f.reach.x, rise.x, rise.y, float(z.heights)};
    for (int i = 0; i < 3; ++i) {
        const double wide = z.box * double(1 << i);
        f.boxes[std::size_t(i)] = {shift(wide), wide, z.known * double(1 << i)};
    }
    f.farPlace = {shift(z.farWide), z.farWide, float(z.across)};
    f.farWide = {shift(z.farWider), z.farWider, float(z.across)};
    f.highPlace = {shift(z.highWide), z.highWide, float(z.high)};
    return f;
}

// Hands out the tiles. `out` is filled anew and keeps its memory. Constants of one program: at most 32 blocks a frame.
class CloudSchedule {
    CloudSizes z_;
    unsigned turn_ = 0;
    // What a tile of a box holds: which piece of the endless air, since which frame, and whether that was empty.
    struct Held { glm::ivec2 place{std::numeric_limits<int>::min()}; int since = 0; bool clear = false; };
    std::array<std::vector<Held>, 3> held_;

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
                shift[i] = render::detail::cloudMod(f.unit[i] * render::detail::cloudUnit, wide); // What the shader adds to the air frame.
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
    // How many frames a tile may keep what it holds. Clouds that have changed jump when it is new, and a jump is seen as
    // an angle. So nothing may be older for its distance than a cloud straight above: 144 frames at 1.2 km. That leaves
    // room for half the rate far away, and again far behind the camera. `ahead` is the way of the camera along the ground,
    // or zero.
    [[nodiscard]] static int lasts(const CloudFrame& f, int i, const Grid& grid, glm::ivec2 t, glm::vec2 ahead) {
        const float wide = float(grid.step), close = 2.4f * float(1 << i);
        const glm::vec2 eye(f.eye), a = grid.corner(t), d = glm::max(glm::vec2(0), glm::max(a - eye, eye - a - wide)), way = a + .5f * wide - eye;
        const float away = glm::length(d);
        const int frames = int(float(period(i)) * std::clamp(away / close, 1.f, 2.f));
        const bool behind = away > close && glm::dot(ahead, ahead) > .25f && glm::dot(way, glm::normalize(ahead)) < .2f * glm::length(way) - .5f * wide;
        return behind ? 2 * frames : frames;
    }
    // Renews the tiles that are most overdue, `most` in a frame.
    void overdue(std::vector<CloudTask>& out, const CloudFrame& f, glm::vec2 ahead, int most) {
        struct Due { float late; int box; glm::ivec2 tile; };
        std::vector<Due> due;
        for (int i = 0; i < z_.boxes; ++i) {
            const Grid grid = box(f, i);
            for (int k = 0; k < grid.n * grid.n; ++k) {
                const glm::ivec2 t = grid.tile(k), at = grid.slot(t);
                const auto& h = held_[std::size_t(i)][std::size_t(at.y * grid.n + at.x)];
                // Air that has just come into a box goes first, nearest first.
                const float late = h.place != t ? 1e6f / float(1 + (1 << i)) : float(int(turn_) - h.since) / float(lasts(f, i, grid, t, ahead));
                if (late >= 1)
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
            // Empty air is the same everywhere, so a tile that was empty and is empty again stays as it is.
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
    [[nodiscard]] int quarter() const { return across() / 2; }
    void storms(std::vector<CloudTask>& out, const CloudFrame& f, int from, int count) const {
        const int h = quarter();
        auto w = work(CloudStep::boxes, 32, z_.boxes, z_.columns);
        int k = 0;
        for (int i = 0; i < 4; ++i) {
            const auto &a = f.storms[std::size_t(2 * i)], &b = f.storms[std::size_t(2 * i + 1)];
            if (a.z <= 0)
                continue;
            const glm::vec2 lean = glm::vec2(f.wind) * f.habit.w * std::max(0.f, b.x - f.heaps.y); // cloudStormPlace.
            const float wide = 5.2f * a.z + glm::length(lean);
            for (int j = 0; j < h * h; ++j, ++k)
                if (k >= from && k < from + count)
                    put(out, w, {glm::vec2((i % 2 * h + j % h) * 32, (i / 2 * h + j / h) * 32),
                                 glm::vec2(a) + .5f * lean + wide * (glm::vec2(j % h, j / h) / float(h) - .5f)});
        }
        if (w.tiles.size.y > 0)
            out.push_back(w);
    }
    [[nodiscard]] int stormTiles(const CloudFrame& f) const {
        int n = 0;
        for (std::size_t i = 0; i < 4; ++i)
            n += f.storms[2 * i].z > 0 ? quarter() * quarter() : 0;
        return n;
    }

public:
    explicit CloudSchedule(const CloudSizes& sizes = {}) : z_(sizes) {
        for (int i = 0; i < z_.boxes; ++i)
            held_[std::size_t(i)].resize(std::size_t(across() * across()));
    }
    [[nodiscard]] const CloudSizes& sizes() const { return z_; }

    // The noise, all of it. Its levels must run one after the other. The passes write into a buffer, one texel of two bytes
    // after the other in rows of 256 bytes, and `tiles.size.w` rows in a slice. After each task it must be copied into
    // `level` of the volume, from slice `tiles.size.z` on: 16 slices of the first level, or all of a smaller one.
    static void noise(std::vector<CloudTask>& out) {
        out.clear();
        constexpr int n = CloudSizes::noiseSize;
        for (int k = 0; k < 8; ++k) {
            CloudTask w;
            w.groups = {unsigned(n) / 16, unsigned(n) / 8, unsigned(n) / 8 / 8};
            w.tiles.size = {0, 0, n / 8 * k, n};
            out.push_back(w);
        }
        for (int level = 1; level < CloudSizes::noiseLevels; ++level) {
            CloudTask w;
            w.pass = CloudStep::noiseLevel, w.level = level;
            w.groups = {unsigned(std::max(1, (n >> level) / 16)), unsigned(std::max(1, (n >> level) / 4)), unsigned(std::max(1, (n >> level) / 4))};
            w.tiles.size = {0, 0, 0, n >> level};
            out.push_back(w);
        }
    }
    // Step 0 to startSteps - 1 of making all maps. The far maps and the high one are whole after farSteps, the boxes and
    // storms after the last. Run one step a frame, or several at once behind a cut.
    static constexpr int farSteps = 4, startSteps = 16;
    void start(const CloudFrame& f, int step, std::vector<CloudTask>& out) {
        out.clear();
        if (step < farSteps) {
            const int wide = z_.across / 64, high = z_.high / 64, some = wide * wide / farSteps;
            if (step == 0)
                square(out, f, CloudStep::high, z_.highWide, z_.high, 64, 0, 0, high * high);
            square(out, f, CloudStep::columns, z_.farWide, z_.across, 64, 0, step * some, some);
            square(out, f, CloudStep::columns, z_.farWider, z_.across, 64, 1, step * some, some);
            return;
        }
        constexpr int steps = startSteps - farSteps;
        const auto part = [&](int total) { return std::pair(total * (step - farSteps) / steps, total * (step - farSteps + 1) / steps); };
        for (int i = 0; i < z_.boxes; ++i) {
            const auto [from, to] = part(across() * across());
            square(out, f, CloudStep::boxes, z_.box * double(1 << i), z_.columns, 32, i, from, to - from);
            const Grid grid = box(f, i);
            for (int k = from; k < to; ++k) { // As if they had been written one after the other, or all would be due at once.
                const glm::ivec2 t = grid.tile(k), at = grid.slot(t);
                const double turned = double(k) * .6180339887;
                held_[std::size_t(i)][std::size_t(at.y * grid.n + at.x)] = {t, int(turn_) - int((turned - std::floor(turned)) * period(i)), false};
            }
        }
        const auto [from, to] = part(stormTiles(f));
        storms(out, f, from, to - from);
    }
    // The share of one frame. Near clouds in view are new after 144 frames, distant ones and those behind the camera
    // later, the far maps after 360 and the high one after 180. Never more than two tiles of the boxes. `ahead`: X and Z of the way the camera looks, of length 1 when it looks level. Without
    // it every way counts as seen.
    void frame(const CloudFrame& f, std::vector<CloudTask>& out, glm::vec2 ahead = {0, 0}) {
        out.clear();
        const auto turn = turn_++;
        const int slow = int(turn % 5), round = int(turn / 5 % (1u << 20));
        const int wide = z_.across / 64, high = z_.high / 64;
        if (slow == 4)
            square(out, f, CloudStep::high, z_.highWide, z_.high, 64, 0, round % (high * high), 1);
        else
            square(out, f, CloudStep::columns, slow % 2 ? z_.farWider : z_.farWide, z_.across, 64, slow % 2, (2 * round + slow / 2) % (wide * wide), 1);
        if (const int n = stormTiles(f)) // All new after 144 frames, like the clouds near by.
            if (const int every = std::max(1, 144 / n); int(turn % unsigned(every)) == 0)
                storms(out, f, int(turn / unsigned(every) % unsigned(n)), 1);
        overdue(out, f, ahead, 2);
    }
};
} // namespace engine::gpu::detail
