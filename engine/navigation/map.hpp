#pragma once
// Inside the module: the tiles of a map joined to each other, and what the search needs of them.
#include "navigation.hpp"
#include "sort.hpp"
#include "tile.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

namespace engine::navigation::detail {
inline constexpr std::uint32_t nobody = 0xffffffff;
inline float cross(glm::vec2 a, glm::vec2 b) { return a.x * b.y - a.y * b.x; } // Above 0 when b is to the left of a.
inline float dot(glm::vec2 a, glm::vec2 b) { return a.x * b.x + a.y * b.y; }
inline float length(glm::vec2 a) { return std::sqrt(a.x * a.x + a.y * a.y); }
inline glm::vec2 flat(glm::vec3 a) { return {a.x, a.z}; }
inline float length(glm::vec3 a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }

// A corner of a polygon, and what lies beyond the edge from it to the next corner.
struct Side {
    glm::vec2 at{0};           // World, x and z.
    float y = 0, length = 0;   // `length`: to the next one.
    std::uint32_t to = nobody; // The polygon there.
    std::uint32_t vertex : 30 = 0; // From 1, the same for the same corner of all polygons and tiles.
    std::uint32_t corner : 2 = 0;  // Whether one can walk around it: 1 is the end of a wall, 2 of ground of another kind.
};
struct Poly {
    std::uint32_t first = 0; // Of its sides.
    std::uint32_t blind = 0; // The number of a dead end, or 0 if ways can lead through here.
    std::uint16_t count = 0, door = 0; // The number of a door, or 0.
    std::uint8_t kind = 0;
    bool links = false; // One begins here.
    std::uint8_t exits = 0; // Sides with a polygon beyond.
    std::uint32_t piece = 0; // In World::pieces.
    float bottom = 0, top = 0;
    glm::vec2 low{0}, high{0};
};
struct Slot {
    std::shared_ptr<const Tile> tile; // None if the slot is free.
    int x = 0, z = 0;
    double originX = 0, originZ = 0, base = 0;
    std::uint64_t version = 0; // Of the world when its ground last changed.
    std::vector<Poly> polys;
    std::vector<Side> sides;
    std::uint32_t firstPiece = 0, firstSide = 0; // Of all in the world.
    struct Border { // An edge at the side of the tile: 0 is -x, 1 is +z, 2 is +x and 3 is -z.
        int from = 0, to = 0; // Cells along it.
        double yFrom = 0, yTo = 0; // Voxels above 0.
        std::uint16_t polygon = 0;
    };
    std::array<std::vector<Border>, 4> borders;
};
struct Piece { // Ground that hangs together inside a tile, of one kind and one door.
    std::uint8_t kind = 0;
    std::uint32_t door = 0;
    std::uint32_t island = 0;   // The same number: there is a way if every door is open and every kind is walked on.
    std::uint32_t together = 0; // The same number: there is a way for everybody.
    std::uint32_t first = 0, count = 0; // Its neighbours in World::beside.
};
struct GroundData {
    std::vector<Triangle> triangles;
};
struct MarkData {
    Mark mark; // World.
    std::uint32_t number = 0;
    char what = 0; // o, z or d.
    std::uint64_t batch = 0; // The ground has it from this batch on.
    std::uint32_t keys = 0; // Of a door.
};
struct LinkData {
    LinkSettings set;
    bool open = true;
    std::uint32_t from = nobody, to = nobody; // Its polygons, once both ends have ground.
    std::uint32_t queue = 0; // How many of all crowds are held up in front of it.
    // How long it takes, with those who go first.
    [[nodiscard]] float seconds() const { return set.seconds * (1 + float(queue > 1 ? queue - 1 : 0) / float(set.room)); }
    glm::vec3 start{0}, end{0};               // On the ground.
};
struct End { // A way out of a polygon over a link.
    std::uint32_t polygon = 0, link = 0;
    bool back = false;
};
struct Source { // What a tile is made of.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> triangles; // A ground and its triangle.
    std::vector<std::uint32_t> marks;
    std::vector<std::byte> baked; // Its ground from a file.
    bool waiting = false;
};
using Key = std::pair<int, int>; // z and x of a tile.

// Threads that build tiles. None in a browser.
class Crew {
  public:
    explicit Crew(unsigned threads);
    ~Crew();
    void add(std::function<void()> work);
    bool help(); // Does one piece on this thread. False when none waits.
    [[nodiscard]] unsigned size() const { return unsigned(threads.size()); }

  private:
    std::mutex lock;
    std::condition_variable changed;
    std::deque<std::function<void()>> waiting;
    std::vector<std::thread> threads;
    bool closing = false;
};
struct Job {
    int x = 0, z = 0;
    std::unique_ptr<Builder> builder;
    std::atomic<bool> done = false;
};
struct Batch { // Changes of one step. Their tiles appear together, in a step that depends on their number and not on time.
    std::uint64_t number = 0, due = 0;
    std::vector<std::shared_ptr<Job>> jobs;
};

struct Request {
    std::uint32_t number = 0;
    glm::vec3 from{0}, to{0};
    Who who;
    Reach reach;
};
struct Node;
struct Scratch; // Of one search. See search.cpp.
struct Found { // The nearest ground.
    std::uint32_t polygon = nobody;
    glm::vec3 at{0};
    float cost = 0;
};

struct Around { // Only ground near to a place, and only what can be reached.
    glm::vec2 at{0};
    float within = 0;
    const std::vector<bool>& reached; // By piece.
};

struct World {
    Settings settings;
    Recipe recipe;
    std::uint32_t id = 0, numbers = 0, passed = 0, doors = 0, linkNumbers = 0;
    bool newLinks = false;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true); // Until it is gone, for crowds that outlive it.
    std::map<std::uint32_t, GroundData> grounds;
    std::map<std::uint32_t, MarkData> marks;
    std::map<std::uint32_t, LinkData> links;
    std::vector<End> ends; // Sorted by polygon.
    std::map<Key, Source> sources; // Ordered, so that every platform goes through them the same way.
    std::vector<Key> dirty;
    std::deque<Batch> batches;
    std::uint64_t step = 0, batchNumber = 0, reached = 0; // `reached`: the last batch that is ground now.
    Crew crew;

    std::unordered_map<std::uint64_t, std::uint32_t> places; // A tile to its slot.
    std::vector<Slot> slots;
    std::vector<std::uint32_t> freeSlots;
    std::vector<Piece> pieces;
    std::vector<std::uint32_t> beside;
    std::vector<std::string> problems;
    std::unordered_map<std::uint64_t, std::uint32_t> vertices;
    std::uint32_t sideCount = 0;
    struct Row { // The same as in a slot, close together for the search.
        const Poly* polys = nullptr;
        const Side* sides = nullptr;
    };
    std::vector<Row> rows;
    struct Lock {
        std::uint32_t keys = 0;
        bool open = true;
    };
    std::vector<Lock> locks{1}; // Of doors, by number.
    std::uint32_t used = 1;    // One bit for each kind of ground that there is.
    std::uint64_t changes = 0; // Grows with every change of the ground.
    std::uint64_t opened = 0;  // Grows when there may be a better way than before.
    std::uint64_t opens = 0;   // The batch that does it, or 0.
    unsigned searched = 0;
    std::uint32_t tickets = 0;
    std::deque<Request> requests;
    std::unordered_map<std::uint32_t, Path> answers;

    mutable std::mutex scratchLock;
    mutable std::vector<std::shared_ptr<Scratch>> scratches;

    explicit World(const Settings& given);

    static std::uint64_t placeKey(int x, int z) { return std::uint64_t(std::uint32_t(x)) << 32 | std::uint32_t(z); }
    [[nodiscard]] double tileSize() const { return recipe.side * double(recipe.cell); }
    [[nodiscard]] int tileAt(double at) const { return int(std::floor(at / tileSize())); }
    [[nodiscard]] std::uint32_t slotAt(int x, int z) const {
        const auto at = places.find(placeKey(x, z));
        return at == places.end() ? nobody : at->second;
    }
    void problem(std::string text);

    // ---- Building: map.cpp ----
    void touch(glm::vec2 low, glm::vec2 high, const std::function<void(const Key&, Source&)>& change);
    void start(); // A batch of everything that is dirty.
    void advance(bool all);
    void publish(std::span<const std::shared_ptr<const Tile>> tiles);
    void place(std::shared_ptr<const Tile> tile);
    void ring(std::uint32_t slot);
    void turn(std::uint32_t slot);
    void islands();
    void anchor(); // Finds the ground of all links.
    void blinds(); // Finds all dead ends.

    // ---- Reading ----
    [[nodiscard]] const Slot& slotOf(std::uint32_t polygon) const { return slots[polygon >> 12]; }
    [[nodiscard]] const Poly& poly(std::uint32_t polygon) const { return slots[polygon >> 12].polys[polygon & 0xfff]; }
    [[nodiscard]] bool there(std::uint32_t polygon) const { return polygon >> 12 < slots.size() && (polygon & 0xfff) < slots[polygon >> 12].polys.size(); }
    [[nodiscard]] std::span<const Side> sides(std::uint32_t polygon) const {
        const auto& slot = slotOf(polygon);
        const auto& p = slot.polys[polygon & 0xfff];
        return {slot.sides.data() + p.first, p.count};
    }
    [[nodiscard]] bool doorOpen(std::uint32_t door, const Who& who) const {
        return door >= locks.size() || locks[door].open || (locks[door].keys & who.keys);
    }
    [[nodiscard]] bool allows(std::uint8_t kind, std::uint32_t door, const Who& who) const {
        return who.price[kind] < never && (!door || doorOpen(door, who));
    }
    [[nodiscard]] bool allows(const Poly& p, const Who& who) const { return allows(p.kind, p.door, who); }

    // ---- queries.cpp ----
    [[nodiscard]] float height(std::uint32_t polygon, glm::vec2 at) const;
    [[nodiscard]] glm::vec2 clamp(std::uint32_t polygon, glm::vec2 at) const; // The nearest place in a polygon.
    [[nodiscard]] Found nearest(glm::vec3 point, const Reach& reach, const Who& who) const;
    // The place nearest to `goal` that can be reached from a piece. `pieces` has a mark for each that can.
    [[nodiscard]] Found nearestOf(glm::vec3 goal, const std::vector<bool>& pieces) const;
    enum class Way { no, yes, ask };
    [[nodiscard]] Way way(std::uint32_t from, std::uint32_t to, const Who& who, std::vector<bool>* all = nullptr) const;
    // Walks straight from a place in a polygon. Gives the polygons that it crosses to `through`.
    Hit walk(std::uint32_t& polygon, glm::vec2 from, glm::vec2 to, const Who& who, std::vector<std::uint32_t>* through = nullptr) const;

    [[nodiscard]] std::optional<Spot> random(const std::function<float()>& roll, const Who& who, const Around* around = nullptr) const;

    // ---- search.cpp ----
    void path(Path& out, const Found& from, const Found& to, const Who& who) const;
    [[nodiscard]] Path path(glm::vec3 from, glm::vec3 to, const Who& who, const Reach& reach) const;
    void serve(); // Answers requests until the work of one step is done.
    [[nodiscard]] bool fresh(const Path& path, const Who& who) const;
};
} // namespace engine::navigation::detail
namespace engine::navigation {
struct Access {
    static detail::World& of(Map& map) { return *map.world; }
    static const detail::World& of(const Map& map) { return *map.world; }
};
} // namespace engine::navigation
