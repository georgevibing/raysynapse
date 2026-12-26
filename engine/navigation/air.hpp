#pragma once
// Inside the module: the cells of a volume. The world is cut into cubes of 64 cells on a side. Each is a small tree: 64
// blocks of 16 cells, each of them 64 blocks of 4, and those have one bit for each cell. Whatever is free or solid as a
// whole has no children, so open air costs nothing and only the skin of the level has cells.
#include "map.hpp"
#include "volume.hpp"

#include <bit>

namespace engine::navigation::detail {
inline constexpr int cubeSide = 64;
inline constexpr std::uint16_t solid = 0xffff, open = 0xfff0; // `open` + n belongs to a free cube of 4 << n cells, the largest around it.
inline constexpr std::uint64_t whole = ~0ull;
inline constexpr std::uint8_t severalPieces = 0xff, noPiece = 0xfe;
inline constexpr std::array<glm::ivec3, 6> sidesOf{{{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}}};

using Block = std::array<std::uint16_t, 64>; // x + 4 y + 16 z.
inline int within4(glm::ivec3 v) { return (v.x & 3) | (v.y & 3) << 2 | (v.z & 3) << 4; }
// The free cells of a block of 4 that hang together with `from`.
inline std::uint64_t flood(std::uint64_t from, std::uint64_t free) {
    for (;;) {
        const auto next = free & (from | (from & 0x7777777777777777) << 1 | (from & 0xeeeeeeeeeeeeeeee) >> 1 | (from & 0x0fff0fff0fff0fff) << 4 | (from & 0xfff0fff0fff0fff0) >> 4 | from << 16 | from >> 16);
        if (next == from)
            return from;
        from = next;
    }
}
inline std::uint64_t lowest(std::uint64_t bits) { return bits & (~bits + 1); }
// The 16 cells at one side of a block, in the same order on both sides of the border between two blocks.
inline std::uint32_t faceOf(std::uint64_t cells, int side) {
    switch (side) {
    case 0:
    case 1: {
        auto x = cells >> (side == 1 ? 3 : 0) & 0x1111111111111111;
        x = (x | x >> 3) & 0x0303030303030303, x = (x | x >> 6) & 0x000f000f000f000f, x = (x | x >> 12) & 0x000000ff000000ff;
        return std::uint32_t((x | x >> 24) & 0xffff);
    }
    case 2:
    case 3: {
        const auto y = cells >> (side == 3 ? 12 : 0) & 0x000f000f000f000f;
        return std::uint32_t((y | y >> 12 | y >> 24 | y >> 36) & 0xffff);
    }
    default: return std::uint32_t(cells >> (side == 5 ? 48 : 0) & 0xffff);
    }
}
inline std::uint64_t fromFace(std::uint32_t face, int side) { // The other way around.
    std::uint64_t out = 0;
    for (; face; face &= face - 1) {
        const int i = std::countr_zero(face), a = i & 3, b = i >> 2;
        out |= 1ull << (side < 2 ? (side == 1 ? 3 : 0) | a << 2 | b << 4 : side < 4 ? a | (side == 3 ? 3 : 0) << 2 | b << 4 : a | b << 2 | (side == 5 ? 3 : 0) << 4);
    }
    return out;
}

struct Cells { // Of one cube.
    Block top{};
    std::vector<Block> nodes;
    std::vector<std::uint64_t> leaves; // One bit for each cell that is free.
    // What hangs together inside of it. Leaves whose cells are in several pieces are in `several`, with the lowest cell of each part.
    std::array<std::uint8_t, 64> topPiece{};
    std::vector<std::array<std::uint8_t, 64>> nodePiece;
    std::vector<std::uint8_t> leafPiece;
    std::vector<std::pair<std::uint32_t, std::uint8_t>> several; // The leaf << 6 | the cell. Sorted.
    std::uint32_t pieces = 0;
    [[nodiscard]] std::size_t bytes() const { return sizeof *this + nodes.capacity() * (sizeof(Block) + 64) + leaves.capacity() * 9 + several.capacity() * sizeof(several[0]); }
    [[nodiscard]] std::uint8_t pieceIn(std::uint32_t leaf, std::uint64_t part) const {
        if (leafPiece[leaf] != severalPieces)
            return leafPiece[leaf];
        const auto key = leaf << 6 | std::uint32_t(std::countr_zero(part));
        const auto at = std::ranges::lower_bound(several, key, {}, &std::pair<std::uint32_t, std::uint8_t>::first);
        return at != several.end() && at->first == key ? at->second : noPiece;
    }
};
struct Dense { // The same while it is made: every block of 4 cells, x + 16 y + 256 z.
    std::array<std::uint64_t, 4096> blocks;
};
struct Skin { // How a volume is measured.
    float cell = .25f, radius = .5f;
    // The radius in cells. A wall that is exactly a radius away does not touch, but one is never missed.
    [[nodiscard]] float reach() const { return std::max(radius / cell - 1e-3f, 1e-3f); }
    bool operator==(const Skin&) const = default;
};

// Makes one cube, in steps of about a millisecond or less.
class Digger {
  public:
    Digger(const Skin& skin, glm::ivec3 key, std::shared_ptr<const std::vector<Room>> rooms, std::vector<Triangle> triangles, std::vector<Mark> marks, std::shared_ptr<const Cells> base);
    [[nodiscard]] float cost() const;
    bool step(); // True when it is done.
    [[nodiscard]] std::size_t tests() const { return work; } // So far.
    std::shared_ptr<const Cells> base, cells; // Without and with the marks.

  private:
    void dig(const Triangle& t);
    void crumble(glm::vec3 low, glm::vec3 high);
    void finish(std::shared_ptr<const Cells> made);
    void fence();
    void stamp(const Mark& mark);
    Skin skin;
    glm::dvec3 origin;
    std::shared_ptr<const std::vector<Room>> rooms;
    std::vector<Triangle> triangles;
    std::vector<Mark> marks;
    std::unique_ptr<Dense> dense;
    std::size_t at = 0, work = 0;
    int stage = 0;
    std::unordered_map<std::uint32_t, std::pair<glm::vec3, glm::vec3>> small; // Boxes around triangles that are smaller than a cell, by cell.
    std::vector<std::pair<std::uint32_t, std::pair<glm::vec3, glm::vec3>>> crumbs; // The same, when all are there.
};
[[nodiscard]] std::shared_ptr<const Cells> pack(const Dense& dense);
void unpack(const Cells& cells, Dense& dense);
[[nodiscard]] const std::shared_ptr<const Cells>& emptyCube(); // All of it is free.

struct Cube {
    glm::ivec3 key{0};
    std::shared_ptr<const Cells> base, cells; // The same without anything in the way.
    std::uint32_t firstPiece = 0;
    std::array<std::vector<std::pair<std::uint8_t, std::uint8_t>>, 3> joins; // Pieces that touch those of the next cube in x, y and z.
};
struct Seen { // The largest free cube around a cell, or the block of 4 that it is in, or solid ground.
    glm::ivec3 low{0};
    int size = 0;
    std::uint64_t free = 0; // Its cells if the size is 4. All of them in a larger free one, and none where it is solid.
};
struct Trace { // Where a straight line ends.
    bool wall = false;
    double t = 1;       // Of the line.
    int side = 0;       // In `sidesOf`: which way the wall looks.
};
struct Dig { // Cubes that appear together. See World::start.
    std::uint64_t due = 0;
    bool opens = false; // There may be a better way when they are there.
    struct Job {
        glm::ivec3 key{0};
        std::unique_ptr<Digger> digger;
        std::atomic<bool> done = false;
        bool late = false; // Something newer is there already.
    };
    std::vector<std::shared_ptr<Job>> jobs;
};
struct Stop { // A way into a free cube, or into cells of a block that hang together.
    glm::dvec3 at{0};              // Where it comes in, in cells.
    double g = 0, f = 0;           // To there, and the least that the whole way can be.
    std::uint32_t root = nobody, via = nobody; // The last corner of the way, from which one sees `at`, and the stop before.
    glm::ivec3 low{0};
    int size = 0;
    std::uint64_t part = 0;
    bool seen = false; // It is known that one sees it.
    std::uint8_t end = 0; // 0 from the start, and 1 from the goal.
};
struct FlightScratch { // Of one search. It is used again, since it is large.
    std::vector<Stop> stops; // The first is the start, and the second the goal.
    std::array<std::vector<std::pair<double, std::uint32_t>>, 2> heaps; // From the start, and from the goal.
    struct Best {
        std::uint64_t key = 0;
        double f = 0; // The least that a cube was entered with. Below 0 when it is done, and then
        std::uint32_t stop = nobody, stamp = 0; // this one was it.
    };
    std::vector<Best> table = std::vector<Best>(1024);
    std::uint32_t stamp = 0, used = 0;
    double met = 1e300; // The shortest way that goes over stops of both sides, and those two.
    std::array<std::uint32_t, 2> both{};
    void clear();
    Best& best(std::uint64_t key);
};
struct Flight { // A route that is looked for, maybe over several steps.
    std::uint32_t number = 0;
    glm::vec3 from{0}, to{0}, wish{0};
    float within = 2;
    bool begun = false, whole = false, open = false; // `open`: it takes a search.
    std::uint64_t changes = 0; // Of the volume when it began.
    unsigned again = 0;
    Route out;
    std::unique_ptr<FlightScratch> scratch;
};

struct Air final : Follower {
    VolumeSettings settings;
    std::shared_ptr<const std::vector<Room>> rooms;
    Skin skin;
    World* world;
    std::weak_ptr<bool> worldAlive;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    std::uint32_t id = 0;
    glm::ivec3 first{0}, count{0}; // Cubes of the grid, in the world.
    glm::dvec3 origin{0};
    std::vector<std::uint32_t> grid; // The number of a cube, or `nobody`. x + y + z.
    std::vector<std::uint32_t> fences; // For each place a sum of what the rooms are there, and as far around it as a body reaches.
    std::vector<Cube> cubes;
    std::vector<std::uint32_t> freeCubes;
    std::vector<std::uint32_t> islands; // Of all pieces of all cubes.
    std::uint64_t changes = 0, opened = 0, step = 0;
    bool opens = false; // Something has gone, or has come, that is not in `digs` yet.

    struct Source {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> triangles; // A ground and its triangle.
        std::vector<std::uint32_t> marks;
        bool dirty = false, again = false; // `again`: from its triangles.
        std::shared_ptr<const Cells> loaded;
    };
    std::map<std::uint32_t, Source> sources; // By place in the grid.
    std::vector<std::uint32_t> dirty;
    std::uint64_t edits = ~0ull; // Of the world, when it was looked at last.
    std::map<std::uint32_t, std::vector<std::uint32_t>> grounds; // That it knows, and the places where they are.
    std::map<std::uint32_t, Mark> marks;
    std::deque<Dig> digs;
    struct Making {
        unsigned count = 0;
        std::shared_ptr<const Cells> base; // None if it comes from triangles.
    };
    std::unordered_map<std::uint32_t, Making> making; // Places that are in `digs`.
    struct Coming {
        std::uint32_t place = 0;
        std::shared_ptr<const Cells> cells; // None leaves.
    };
    std::deque<Coming> coming;

    struct Asked {
        std::uint32_t number = 0;
        glm::vec3 from{0}, to{0};
        float within = 2;
        enum Quick : std::uint8_t { no, soon, now } quick = no; // Whether a first stretch is welcome: soon, or now since somebody stands there. The question goes on from its end.
    };
    std::deque<Asked> asked;
    std::vector<std::unique_ptr<Flight>> running; // Those that did not get done in one step, the oldest first.
    std::unordered_map<std::uint32_t, Route> answers;
    std::unordered_map<std::uint32_t, std::vector<glm::vec3>> stretches;
    std::uint32_t tickets = 0;
    unsigned searched = 0;
    double eager = 1.1; // How much more the rest of a way counts than what is behind. It looks at fewer places and may miss the shortest way by that.
    mutable std::mutex lock;
    mutable std::vector<std::unique_ptr<FlightScratch>> scratches;

    Air(World& w, const VolumeSettings& given);
    ~Air();
    void follow(bool all) override; // In every Map::update().

    // ---- volume.cpp ----
    void look();      // What is new in the world.
    void start(bool all);
    void advance(bool all);
    void stream(std::size_t most, bool atOnce = false); // `atOnce`: also those with something in them come now, and not by and by.
    std::vector<Mark> stamps(const Source& source) const;
    void put(std::span<const std::pair<std::uint32_t, std::array<std::shared_ptr<const Cells>, 2>>> all); // The base and the cells of cubes, or none.
    void join(std::uint32_t cube);
    void label();
    void soil(std::uint32_t place, bool again);
    template <class Each> void around(glm::vec3 low, glm::vec3 high, const Each& each) const; // Cubes that a box and the radius reach.
    [[nodiscard]] std::uint32_t placeOf(glm::ivec3 key) const { return std::uint32_t(key.x + count.x * (key.y + count.y * key.z)); }
    [[nodiscard]] glm::ivec3 keyOf(std::uint32_t place) const { return {int(place) % count.x, int(place) / count.x % count.y, int(place) / count.x / count.y}; }
    [[nodiscard]] double cubeSize() const { return cubeSide * double(skin.cell); }

    // ---- Reading ----
    [[nodiscard]] glm::dvec3 local(glm::vec3 p) const { return (glm::dvec3(p) - origin) / double(skin.cell); } // In cells.
    [[nodiscard]] glm::vec3 global(glm::dvec3 p) const { return glm::vec3(origin + p * double(skin.cell)); }
    [[nodiscard]] static glm::ivec3 cellOf(glm::dvec3 p) { return {int(std::floor(p.x)), int(std::floor(p.y)), int(std::floor(p.z))}; }
    [[nodiscard]] const Cube* cubeAt(glm::ivec3 v) const {
        const auto k = glm::ivec3(v.x >> 6, v.y >> 6, v.z >> 6);
        if (k.x < 0 || k.y < 0 || k.z < 0 || k.x >= count.x || k.y >= count.y || k.z >= count.z)
            return nullptr;
        const auto at = grid[placeOf(k)];
        return at == nobody ? nullptr : &cubes[at];
    }
    // `bare` is always the level alone, without anything that a game has put there.
    [[nodiscard]] Seen see(glm::ivec3 v, bool bare = false) const {
        const auto* cube = cubeAt(v);
        return cube ? seeIn(bare ? *cube->base : *cube->cells, v) : Seen{v & -cubeSide, cubeSide, 0};
    }
    [[nodiscard]] static Seen seeIn(const Cells& c, glm::ivec3 v) {
        auto code = c.top[std::size_t(within4(v >> 4))];
        if (code == solid)
            return {v & -16, 16, 0};
        if (code < open) {
            code = c.nodes[code][std::size_t(within4(v >> 2))];
            if (code == solid)
                return {v & -4, 4, 0};
            if (code < open)
                return {v & -4, 4, c.leaves[code]};
        }
        const int size = 4 << (code - open);
        return {v & -size, size, whole};
    }
    struct Look { // The same for many cells that are near to each other.
        const Air& air;
        bool bare = false;
        glm::ivec3 key{-1};
        const Cells* cells = nullptr;
        [[nodiscard]] Seen see(glm::ivec3 v) {
            if (const auto k = v >> 6; k != key) {
                const auto* cube = air.cubeAt(v);
                key = k, cells = !cube ? nullptr : bare ? cube->base.get() : cube->cells.get();
            }
            return cells ? seeIn(*cells, v) : Seen{v & -cubeSide, cubeSide, 0};
        }
    };
    [[nodiscard]] bool gone(glm::ivec3 v) const { // A part of the world that is not loaded.
        const auto k = v >> 6;
        return k.x >= 0 && k.y >= 0 && k.z >= 0 && k.x < count.x && k.y < count.y && k.z < count.z && grid[placeOf(k)] == nobody;
    }
    [[nodiscard]] bool free(glm::ivec3 v, bool bare = false) const { return see(v, bare).free >> within4(v) & 1; }
    [[nodiscard]] std::uint32_t islandAt(glm::ivec3 v) const; // 0 if it is not free.
    [[nodiscard]] Trace trace(glm::dvec3 a, glm::dvec3 b, bool bare = false) const;
    [[nodiscard]] bool clear(glm::vec3 a, glm::vec3 b) const { return !trace(local(a), local(b)).wall; }

    // ---- fly.cpp ----
    [[nodiscard]] std::optional<glm::vec3> nearest(glm::vec3 point, float within, std::uint32_t island = 0, bool inSight = false) const; // On this island, or on any. `inSight`: no wall of the level is between them.
    [[nodiscard]] std::pair<glm::vec3, bool> wayOut(glm::vec3 at) const; // Of what stands there, and whether no wall of the level is in between.
    [[nodiscard]] bool apart(glm::vec3 to, glm::vec3 nearest_) const { return nearest_ != to && free(cellOf(local(to))); } // It is a free place itself, but on another island than the nearest one.
    [[nodiscard]] glm::vec3 slide(glm::vec3 from, glm::vec3 to, bool bare = false) const;
    void begin(Flight& flight) const;
    [[nodiscard]] bool missing(glm::vec3 to, std::uint32_t island) const; // The way may go on where nothing is loaded.
    [[nodiscard]] bool search(Flight& flight, unsigned most) const; // True when the route is there.
    void lay(Flight& flight) const;                     // The corners of it.
    void lay(const FlightScratch& s, std::uint32_t last, glm::vec3 from, std::vector<glm::vec3>& line) const; // From one end to a stop.
    void pull(std::vector<glm::vec3>& corners) const;   // As short as it gets without going around anything on another side.
    void done(Flight& flight) const;
    [[nodiscard]] Route path(glm::vec3 from, glm::vec3 to, float within) const;
    std::uint32_t ask(glm::vec3 from, glm::vec3 to, float within, Asked::Quick quick = Asked::no);
    [[nodiscard]] Asked* waits(std::uint32_t number); // None if it is under way or answered.
    void hurry(Asked& one);
    void forget(std::uint32_t number);
    void serve();
};
} // namespace engine::navigation::detail
namespace engine::navigation {
struct VolumeAccess {
    static detail::Air& of(Volume& volume) { return *volume.air; }
};
} // namespace engine::navigation
