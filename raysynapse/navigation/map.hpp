#pragma once
// Internal: the tiles of a map, their connections, and the data of the search.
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
#include <optional>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>

namespace raysynapse::navigation::detail {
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
    std::uint32_t to = nobody; // Polygon beyond that edge.
    std::uint32_t vertex : 29 = 0; // From 1. Shared by all polygons and tiles that meet in this corner.
    std::uint32_t split : 1 = 0;   // Not every agent can pass between all polygons around this corner.
    std::uint32_t corner : 2 = 0;  // Whether a path can bend around it: 1 is the end of a wall, 2 of ground of another kind.
};
struct Poly {
    std::uint32_t first = 0; // Index of its first side.
    std::uint32_t blind = 0; // Number of its dead end, or 0 if paths can lead through it.
    std::uint16_t count = 0, door = 0; // The number of a door, or 0.
    std::uint8_t kind = 0;
    bool links = false; // A link begins or ends here.
    bool leaps = false; // The same for jumps.
    std::uint32_t piece = 0; // In World::pieces.
    float bottom = 0, top = 0;
    glm::vec2 low{0}, high{0};
};
struct Slot {
    std::shared_ptr<const Tile> tile; // None if the slot is free.
    int x = 0, z = 0; // Of its Key.
    std::uint32_t space = 0, body = 0;
    double originX = 0, originZ = 0, base = 0;
    std::uint64_t version = 0; // Of the world when its ground last changed.
    std::vector<Poly> polys;
    std::vector<Side> sides;
    std::uint32_t firstPiece = 0, firstSide = 0, firstBeside = 0, besides = 0; // Of all in the world. See Ranges.
    std::uint64_t kinds = 0; // One bit for each kind of ground in it.
    std::uint8_t alone = 0;  // One bit for each side that has no ground beside it, in the order of `borders`.
    struct Border { // An edge at the side of the tile: 0 is -x, 1 is +z, 2 is +x and 3 is -z.
        int from = 0, to = 0; // Cells along it.
        double yFrom = 0, yTo = 0; // Voxels above 0.
        std::uint16_t polygon = 0;
    };
    std::array<std::vector<Border>, 4> borders;
    std::vector<std::uint32_t> made; // In World::leaps: the jumps that its tile has found.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> outs, ins; // A polygon of this tile, and a jump that begins or ends there. Sorted.
};
struct Leap { // Take-off and landing segment of a jump, each within one polygon.
    std::uint32_t from = nobody, to = nobody;
    std::array<glm::vec3, 2> start{}, end{};
    float top = 0, seconds = 0; // Of the curve above the higher end, and for one in the middle.
};
struct Piece { // Connected ground inside a tile, of one kind and one door.
    std::uint8_t kind = 0;
    std::uint32_t door = 0;
    std::uint32_t island = 0;   // Pieces with the same number are connected if every door is open and every kind is allowed. 0 is free.
    std::uint32_t together = 0; // Pieces with the same number are connected for every agent.
    std::uint32_t first = 0, count = 0; // Its neighbours in World::beside.
    std::uint32_t slot = 0;
};
std::string number(double value); // For messages.
// Crowds and flocks move in steps of up to 0.1 s, in which avoidance and the resolution of overlaps are stable. A longer
// update is split into equal steps, up to 10 of them.
struct Steps {
    int count = 1;
    float seconds = 0; // Of each.
};
inline Steps stepsOf(float seconds) {
    const float all = std::min(seconds, 1.f);
    const int count = std::clamp(int(std::ceil(all / .1f - 1e-3f)), 1, 10);
    return {count, all / float(count)};
}
// Allocates ranges of the long arrays that all tiles share. Other ranges never move, and freed ones are reused.
struct Ranges {
    std::uint32_t unit = 1, end = 0;
    std::map<std::uint32_t, std::vector<std::uint32_t>> free; // By size.
    [[nodiscard]] std::uint32_t size(std::uint32_t count) const { return (count + unit - 1) / unit * unit; }
    std::uint32_t take(std::uint32_t count) {
        if (!size(count))
            return 0;
        if (auto& holes = free[size(count)]; !holes.empty()) {
            const auto first = holes.back();
            holes.pop_back();
            return first;
        }
        return std::exchange(end, end + size(count));
    }
    void give(std::uint32_t first, std::uint32_t count) {
        if (size(count))
            free[size(count)].push_back(first);
    }
};
struct GroundData {
    std::vector<Triangle> triangles;
    std::uint32_t space = 0;
    std::uint64_t batch = 0, turn = 0; // As in MarkData.
    glm::vec3 low{0}, high{0};
};
struct MarkData {
    Mark mark;
    std::uint32_t number = 0, space = 0;
    char what = 0; // o, z or d.
    std::uint64_t batch = 0; // First batch in which the tiles contain it.
    std::uint64_t turn = 0;  // Turn of World::later from which all jumps account for it.
    std::uint32_t keys = 0; // Of a door.
};
struct Anchor { // Where a link is on the ground of one body.
    std::uint32_t from = nobody, to = nobody; // Its polygons, once both ends have ground.
    glm::vec3 start{0}, end{0};
    std::uint32_t startIn = 0, endIn = 0; // Their spaces.
};
struct LinkData {
    LinkSettings set;
    bool open = true, fresh = true; // `fresh`: its ground has not been searched yet.
    std::vector<Anchor> anchors; // By body.
    [[nodiscard]] const Anchor& of(std::uint32_t body) const {
        static const Anchor none;
        return body < anchors.size() ? anchors[body] : none;
    }
    std::uint32_t queue = 0; // Number of agents of all crowds that are held up in front of it.
    // Expected duration, with the queue in front of it.
    [[nodiscard]] float seconds() const { return set.wait + set.seconds * (1 + float(queue > 1 ? queue - 1 : 0) / float(set.room)); }
};
struct End { // A way out of a polygon over a link.
    std::uint32_t polygon = 0, link = 0, body = 0;
    bool back = false;
};
struct Source { // What a tile is made of.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> triangles; // A ground and its triangle.
    std::vector<std::uint32_t> marks;
    std::vector<std::byte> baked; // Its ground from a file.
    enum : std::uint8_t { nothing, jumps, ground } waiting = nothing; // What has changed there since it was built.
    std::uint64_t turn = 0; // In World::later.
};
using Key = std::pair<int, int>; // z and x of a tile.
// The world is space 0, and every platform is one more, with coordinates of its own. Their tiles lie in one table, far
// apart in x, so that tiles of different spaces are never beside each other and all else treats them alike.
inline constexpr int spaceApart = 1 << 22, mostSpaces = 511;
inline std::uint32_t spaceOf(int x) { return std::uint32_t((x + spaceApart / 2) >> 22); }
// Every body has tiles of its own in the same table, as far apart in z.
inline std::uint32_t bodyOf(int z) { return spaceOf(z); }
inline int inside(int x) { return x - int(spaceOf(x)) * spaceApart; }
inline Key keyOf(int x, int z, std::uint32_t space, std::uint32_t body) { return {z + int(body) * spaceApart, x + int(space) * spaceApart}; }
struct Space {
    std::uint32_t number = 0; // Of its handle.
    bool used = false;
    glm::vec3 at{0};
    glm::quat turn{1, 0, 0, 0};
};
struct Place { // A position in a space.
    glm::vec3 at{0};
    std::uint32_t space = 0;
};
struct Laid { // A tile and where it belongs.
    std::shared_ptr<const Tile> tile;
    std::uint32_t space = 0, body = 0;
    [[nodiscard]] int x() const { return tile->x + int(space) * spaceApart; }
    [[nodiscard]] int z() const { return tile->z + int(body) * spaceApart; }
};

// Threads that build tiles. None in a browser.
class Crew {
  public:
    explicit Crew(unsigned threads);
    ~Crew();
    void add(std::function<void()> work);
    bool help(); // Runs one piece of work on the calling thread. False when none waits.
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
    std::uint64_t turn = 0; // The last one of World::later that is in it, if it is one for jumps.
    std::vector<std::shared_ptr<Job>> jobs;
};

struct Request {
    std::uint32_t number = 0;
    Place from, to; // In a space. With `nobody`, a position in the world on any space.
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

struct Search { // A search for a path, which can take several steps.
    Request request;
    Found from, to;
    bool whole = false; // The goal can be reached.
    bool far = false;   // Not over the ground that is loaded.
    Path out; // In the spaces of its corners.
    std::shared_ptr<Scratch> scratch;
    unsigned again = 0; // How often a change of the ground has restarted it.
    std::vector<Space> spaces; // As they were when it began, if there are platforms.
};
struct Crowded { // Paths from many starts to one goal, searched at once from the goal.
    Search one; // Its `from` is the goal of all.
    struct Start {
        Request request;
        Found from, to;             // `to` is its own goal near the common one, or empty if that is used.
        float cost = 1e30f;         // Of the best path so far.
        std::uint32_t node = nobody; // The node that this path comes from.
        bool found = false, done = false; // `found`: no path can be shorter. `done`: it has been answered.
    };
    std::vector<Start> starts; // Sorted by polygon.
    bool whole = true;         // The goal can be reached.
    std::vector<std::pair<float, std::uint32_t>> met; // A heap of the paths that have arrived.
    std::vector<std::uint32_t> finished; // Starts that are found and have no answer yet.
    std::vector<std::uint32_t> blinds;   // Dead ends with a start in them, sorted.
    std::array<std::uint64_t, 64> near{}; // Hashed set of the polygons with a start, for a quick rejection.
    glm::vec2 low{0}, high{0}; // Bounds of all starts.
    bool boxed = false;        // Whether the bounds can be used.
    std::size_t left = 0;
    unsigned again = 0;
};

struct Part { // Of a line, from 0 to 1, and the polygon under it.
    float from = 0, to = 0;
    std::uint32_t polygon = nobody;
};
struct Around { // Only ground near to a place, and only what can be reached from it.
    glm::vec2 at{0};
    float within = 0;
    std::uint32_t polygon = nobody;
};

struct Overview; // See overview.hpp.
struct Follower { // Updates together with the map. See air.hpp.
    virtual void follow(bool all) = 0; // In every update, and with `all` in finish().

  protected:
    ~Follower() = default;
};
struct Coming { // A tile that is streamed in, or removed if it has no bytes.
    Key key;
    std::shared_ptr<const std::vector<std::byte>> bytes;
    std::size_t at = 0; // Offset of its header.
};
struct World {
    Settings settings;
    std::vector<Recipe> recipes; // By body.
    Recipe recipe;               // The first of them, for the cells and the size of a tile, which are the same for all.
    std::uint32_t id = 0, numbers = 0, passed = 0, doors = 0, linkNumbers = 0, platforms = 0, lost = 0; // Handles that were given out, and platforms that are gone.
    std::vector<Space> spaces{{0, true, {}, {1, 0, 0, 0}}};
    bool newLinks = false;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true); // Expires with the world, for crowds that outlive it.
    std::map<std::uint32_t, GroundData> grounds;
    std::map<std::uint32_t, MarkData> marks;
    std::map<std::uint32_t, LinkData> links;
    std::vector<End> ends, arrivals; // Sorted by polygon. `arrivals` has the polygon where the way over the link ends.
    std::map<Key, Source> sources; // Ordered, so that the order of iteration is the same on every platform.
    std::vector<Key> dirty;
    struct Late {
        Key key;
        std::uint64_t turn = 0, step = 0;
    };
    std::deque<Late> later; // Tiles whose jumps can have changed. A few are built at a time, when no ground waits or after two seconds.
    std::uint64_t lastTurn = 0, turnsDone = 0; // Of `later`: the last one that was given out, and all up to that one are done.
    std::vector<std::uint32_t> recent; // Grounds that are not in all jumps yet.
    std::deque<Batch> batches;
    std::vector<std::shared_ptr<const Overview>> overviews; // By body, or empty.
    std::set<Key> unloaded; // Tiles that had ground and are not loaded.
    std::deque<Coming> coming;
    unsigned paused = 0; // Steps in which `coming` was held back for a long search.
    std::uint64_t step = 0, batchNumber = 0, reached = 0; // `reached`: the last batch that is ground now.
    Crew crew;

    std::unordered_map<std::uint64_t, std::uint32_t> places; // A tile to its slot.
    std::vector<Slot> slots;
    std::vector<std::uint32_t> freeSlots;
    std::vector<Piece> pieces;
    std::vector<std::uint32_t> beside;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> joints; // Pieces with a link between them, sorted.
    Ranges sideRanges{64, 0, {}}, pieceRanges{4, 0, {}}, besideRanges{8, 0, {}};
    std::uint32_t labels = 0, blindNumbers = 0;
    std::vector<std::uint32_t> groupOf, nextOf; // Used in relabel().
    std::vector<std::uint32_t> loose; // Polygons that a link has left since the last change.
    std::vector<Leap> leaps; // Every jump, and the holes that are free.
    std::vector<std::uint32_t> freeLeaps;
    std::vector<std::string> problems;
    struct Vertex {
        std::uint64_t key = 0;
        std::uint32_t uses = 0, walls = 0; // `walls` is the number of wall edges that begin here. With two, parts of the ground only touch in this point.
    };
    std::vector<Vertex> corners{1}; // By number, from 1.
    std::vector<std::uint32_t> freeCorners;
    std::unordered_map<std::uint64_t, std::uint32_t> vertices; // The key to the number.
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
    std::uint64_t used = 1;    // One bit for each kind of ground that there is.
    std::vector<Follower*> followers;
    std::uint64_t edits = 0;   // Grows with every change of `grounds`, of `marks` and of doors.
    std::array<std::uint32_t, 2 * crouch> tilesOf{}; // Number of tiles with each kind.
    std::uint64_t changes = 0; // Grows with every change of the ground.
    std::uint64_t opened = 0;  // Grows when a better route can have appeared.
    std::uint64_t opens = 0;   // The batch that does it, or 0.
    std::uint64_t opensLater = 0, opensLast = 0; // The turn that does it for jumps, or 0, and the last one that will.
    unsigned searched = 0;
    std::uint32_t tickets = 0;
    std::deque<Request> requests, longer; // `longer`: those that need more than their share of a step, one after the other.
    std::optional<Search> running;        // The first of these.
    std::optional<Crowded> crowded;
    unsigned alone = 0; // Requests to answer before it looks again for some with one goal.
    std::unordered_map<std::uint32_t, Path> answers;

    mutable Stats counted; // At change `countedAt`.
    mutable std::uint64_t countedAt = ~0ull;
    mutable std::mutex scratchLock;
    mutable std::vector<std::shared_ptr<Scratch>> scratches;
    mutable std::string stopped; // The first search since the last update that ended at its limit. Guarded by `scratchLock`, because path() can run on several threads.
    std::size_t mostNodes = 0;   // Limit of one search, or 0 to derive it from the size of the map. Tests set it.

    explicit World(const Settings& given);

    static std::uint64_t placeKey(int x, int z) { return std::uint64_t(std::uint32_t(x)) << 32 | std::uint32_t(z); }
    [[nodiscard]] double tileSize() const { return recipe.side * double(recipe.cell); }
    [[nodiscard]] int tileAt(double at) const { return int(std::floor(at / tileSize())); }
    // Greatest x and z of ground and marks, in metres from the origin. Farther away their tiles would get the keys of another
    // body or platform. touch() adds a border of up to 14 tiles.
    [[nodiscard]] double range() const { return std::min(1e6, (spaceApart / 2 - 16) * tileSize()); }
    [[nodiscard]] std::uint32_t slotAt(int x, int z) const {
        const auto at = places.find(placeKey(x, z));
        return at == places.end() ? nobody : at->second;
    }
    void problem(std::string text);
    void report(); // Moves `stopped` to the problems.

    // ---- Building: map.cpp ----
    void touch(glm::vec2 low, glm::vec2 high, std::uint32_t space, const std::function<void(const Key&, Source&, bool)>& change); // `true` where it is too far away for the ground itself.
    void start(bool all); // A batch of everything that is dirty.
    void start(const std::vector<Key>& keys, std::uint64_t turn_);
    // In steps. `known` keeps the polygons of a place for the other bodies, so that the cost of all tiles takes linear time.
    [[nodiscard]] double costOf(const Key& key, const Source& source, std::map<Key, std::size_t>& known) const;
    void took(std::uint64_t turn_); // All jumps up to that turn are up to date.
    void advance(bool all);
    void publish(std::span<const Laid> tiles);
    void bring(std::span<const Laid> tiles); // From a file, or without polygons when they leave.
    void stream(std::size_t most);
    // Reads one tile from its head on. None if it is damaged.
    Laid read(std::span<const std::byte> bytes, std::size_t at, std::uint32_t space, std::uint32_t body, std::vector<Refused>* refused);
    void place(const Laid& laid);
    void clear(std::uint32_t slot);
    void ring(std::uint32_t slot);
    void turn(std::uint32_t slot);
    void leave(std::span<const Side> sides); // Their corners.

    // ---- Connectivity: joined.cpp. Each function only visits what is near a change ----
    void anchor(const std::vector<Key>& placed, std::vector<std::uint32_t>& again, std::vector<std::uint32_t>& tied); // Finds the ground of links.
    void ground(glm::vec3 a, glm::vec3 b, std::uint32_t space, std::uint32_t body, std::vector<Part>& out) const; // Under a line.
    std::vector<std::uint32_t> jumpers(std::span<const Laid> tiles) const; // The slots whose jumps can touch these tiles.
    void unleap(std::uint32_t slot, std::vector<std::uint32_t>& again, std::vector<std::uint32_t>& tied); // Takes out its jumps.
    void leap(std::uint32_t slot, std::vector<std::uint32_t>& again, std::vector<std::uint32_t>& tied);
    void relabel(std::span<const std::uint32_t> seeds, bool linked); // Which pieces are one island.
    void reopen(std::uint32_t polygon, std::vector<std::uint32_t>& again); // The whole dead end that it is in.
    void blinds(std::vector<std::uint32_t> open); // Finds dead ends.

    // ---- Reading ----
    [[nodiscard]] const Slot& slotOf(std::uint32_t polygon) const { return slots[polygon >> 12]; }
    [[nodiscard]] const Body& body(std::uint32_t index) const { return index ? settings.others[index - 1] : settings.body; }
    [[nodiscard]] const Anchor& anchorOf(const End& end) const { return links.at(end.link).of(end.body); }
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
    [[nodiscard]] static float priceOf(std::size_t kind, const Who& who) { return kind < crouch ? who.price[kind] : who.price[kind - crouch] * who.crouching; }
    [[nodiscard]] bool allows(std::uint8_t kind, std::uint32_t door, const Who& who) const {
        return priceOf(kind, who) < never && (!door || doorOpen(door, who));
    }
    [[nodiscard]] bool allows(const Poly& p, const Who& who) const { return allows(p.kind, p.door, who); }

    // ---- queries.cpp ----
    [[nodiscard]] float height(std::uint32_t polygon, glm::vec2 at) const;
    [[nodiscard]] glm::vec2 clamp(std::uint32_t polygon, glm::vec2 at) const; // The nearest place in a polygon.
    [[nodiscard]] std::vector<std::uint32_t> slotsAround(glm::vec2 at, float side, std::uint32_t space, std::uint32_t body) const;
    [[nodiscard]] Found nearest(glm::vec3 point, const Reach& reach, const Who& who, std::uint32_t space) const;
    [[nodiscard]] Found nearest(const Place& place, const Reach& reach, const Who& who) const; // Of all spaces if it has none.
    // The place nearest to `goal` that can be reached from a piece. `pieces` has a mark for each that can.
    [[nodiscard]] Found nearestOf(const Place& goal, const std::vector<bool>& pieces) const;
    enum class Way { no, yes, ask };
    [[nodiscard]] Way way(std::uint32_t from, std::uint32_t to, const Who& who, std::vector<bool>* all = nullptr) const;
    bool grazes(std::uint32_t& polygon, glm::vec2 at, glm::vec2& ahead, const Who& who) const;
    // Walks straight from a place in a polygon. Gives the polygons that it crosses to `through`.
    Hit walk(std::uint32_t& polygon, glm::vec2 from, glm::vec2 to, const Who& who, std::vector<std::uint32_t>* through = nullptr) const;

    [[nodiscard]] Found random(const std::function<float()>& roll, const Who& who, const Around* around = nullptr) const;
    [[nodiscard]] Found slide(std::uint32_t polygon, glm::vec2 from, glm::vec2 to, const Who& who) const; // As far as walls allow.

    // ---- Spaces. None of this costs anything in a map without platforms ----
    [[nodiscard]] std::uint32_t space(std::uint32_t polygon) const { return slotOf(polygon).space; }
    [[nodiscard]] static glm::vec3 outOf(const Space& s, glm::vec3 p) { return s.at + s.turn * p; } // Into the world.
    [[nodiscard]] static glm::vec3 into(const Space& s, glm::vec3 p) { return glm::conjugate(s.turn) * (p - s.at); }
    [[nodiscard]] static glm::vec3 seenFrom(std::span<const Space> all, std::uint32_t from, const Place& place) { // The same place in another space.
        if (place.space == from)
            return place.at;
        const auto at = place.space ? outOf(all[place.space], place.at) : place.at;
        return from ? into(all[from], at) : at;
    }
    [[nodiscard]] glm::vec3 seenFrom(std::uint32_t from, const Place& place) const { return seenFrom(spaces, from, place); }
    [[nodiscard]] float between(const Place& a, const Place& b) const { return length(seenFrom(a.space, b) - a.at); }
    [[nodiscard]] Platform handle(std::uint32_t index) const { return index ? Platform{spaces[index].number, id} : Platform{}; }
    std::uint32_t indexOf(Platform platform, const char* what); // Of its space, and 0 for none. `nobody`, and a problem, if it is not of this map.
    [[nodiscard]] std::uint32_t indexOf(std::uint32_t number) const; // Or `nobody`.
    [[nodiscard]] bool together(const LinkData& link, std::uint32_t body) const; // Its ends, so that one can cross it now.
    void show(Path& path) const; // Its corners in the world.

    // ---- search.cpp ----
    // Continues until about `most` polygons are done. True when the search is finished. It can only
    // continue if nothing has changed.
    bool search(Search& one, unsigned most) const { return spread<false>(one, nullptr, most); }
    template <bool many> bool spread(Search& one, Crowded* all, unsigned most) const;
    void trace(const Search& one, std::uint32_t last, const Found& to, bool back, Path& out) const;
    void tighten(Path& out, std::size_t corner, const Leap& leap, const Who& who) const;
    [[nodiscard]] const Leap* leapAt(const Place& from, const Place& to, std::uint32_t body) const;
    void begin(Search& one) const;
    bool gather();            // Takes requests with one goal out of the queue, if there are enough of them.
    void begin(Crowded& all); // From the start, also when the ground has changed.
    bool go(Crowded& all, unsigned most); // True when all have a path.
    [[nodiscard]] std::optional<Path> answer(const Crowded& all, const Crowded::Start& start) const; // Empty if it needs a search of its own.
    void again(Request request); // Back to its place in the queue.
    // ---- overview.cpp: ground that is not loaded ----
    [[nodiscard]] const Overview* overviewOf(std::uint32_t body) const { return body < overviews.size() ? overviews[body].get() : nullptr; }
    [[nodiscard]] bool missing(const Key& tile) const;
    [[nodiscard]] bool missing(glm::vec3 point, float side, std::uint32_t body) const;
    bool beyond(Search& one) const; // Whether the route continues there. The path then ends in front of it.
    [[nodiscard]] Path path(const Place& from, const Place& to, const Who& who, const Reach& reach) const;
    std::uint32_t ask(const Place& from, const Place& to, const Who& who, const Reach& reach);
    std::optional<Path> take(std::uint32_t ticket);
    void serve(); // Answers requests until the work of one step is done.
    [[nodiscard]] bool fresh(const Path& path, const Who& who) const;
};
void checked(const World& world, const Who& who); // Throws if there is no such body.
} // namespace raysynapse::navigation::detail
namespace raysynapse::navigation {
struct Access {
    static detail::World& of(Map& map) { return *map.world; }
    static const detail::World& of(const Map& map) { return *map.world; }
};
} // namespace raysynapse::navigation
