#pragma once
// Quality::virtualGeometry, the part that needs no graphics card: which meshes are on the graphics card, and the
// lists of one frame. shaders/clusters.slang walks them. passes/clusters.hpp holds the buffers and records the
// passes.

#include "../render/clusters.hpp"
#include "../render/error-scale.hpp"
#include "../render/scene.hpp"
#include "../render/shadow-pages.hpp"
#include "depth-pyramid.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace engine::gpu::clusters {
using render::clusters::NONE;
// Places in the counters and the draw arguments. shaders/clusters.slang has the same.
enum Counter : unsigned {
    QUEUE_FROM, QUEUE_COUNT, QUEUE_NEXT, QUEUE_TAIL, GROUP_FROM, GROUP_COUNT, GROUP_NEXT, GROUP_TAIL,
    LATER_RECORDS, LATER_CLUSTERS, DRAWN_FROM, DRAWN_COUNT, DRAWN_TAIL, TRIANGLES, ROUND, FULL,
    COARSER, QUEUE_BASE, GROUP_BASE, TRIES, SERIAL, SEEDS, SHOWN, LACKED, TRIED, BINS
};
enum Argument : unsigned { RECORD_ARGS = 0, GROUP_ARGS = 4, LATER_ARGS = 8, INDEX_ARGS = 12, DRAW_ARGS = 24 };
constexpr unsigned VIEWS = 512, MOST_BINS = 4096;
using pyramid::MIPS;
constexpr unsigned RETRIES = 2; // How often a round that does not fit begins again with more error. See Lists::tries().
constexpr float LAST = 1e12f;   // This much error leaves the simplest version of everything. See Lists::sure().
constexpr std::size_t MOST_ALIKE = 768; // Groups of objects among which Lists::sure() searches. It takes less than 0.2 ms with them.
constexpr float SPARED = 3;       // The most error that shadows take to stay below their aim.
constexpr unsigned AIM = 6u << 20; // Triangles for the shadow pages of one turn. More would show little and cost much.
// The passes take turns with the same lists: first the shadow pages that change, a few in each turn, and then the
// picture. So neither the picture nor another page ever costs a page its detail.
constexpr unsigned PICTURE = 0, SHADOWS = 1, TURNS = SHADOWS + 6;
using Counts = std::array<std::array<unsigned, BINS>, TURNS>; // What the graphics card reports of a frame.
constexpr std::uint64_t PACE = 8ull << 20; // Bytes of pages that a picture may bring to the graphics card.
constexpr unsigned ENTRIES = 1u << 16; // Objects with clusters. The others draw their detail levels.
constexpr unsigned JOINT_ROWS = 6;         // Of the matrices in Bodies, for each joint.
constexpr unsigned MOST_JOINTS = 1u << 18; // Of the bodies that one view draws from clusters. 24 MB.

// How long the lists on the graphics card are, for this many triangles. A frame that needs more is drawn with
// less detail.
struct Room {
    static constexpr unsigned MOST = 16u << 20, LEAST = 1u << 20;
    unsigned triangles, queue, groups, laterRecords, laterClusters;
    unsigned drawn; // Clusters. An index holds 25 bits of them.
    explicit Room(unsigned count = MOST)
        : triangles(count), queue(count / 32), groups(count / 32), laterRecords(count / 64), laterClusters(count / 64), drawn(count / 64) {}
    [[nodiscard]] unsigned items() const { return queue + groups + laterRecords + laterClusters; }
    [[nodiscard]] static constexpr unsigned counters() { return BINS + 2 * MOST_BINS; }
    [[nodiscard]] static constexpr unsigned arguments() { return DRAW_ARGS + 5 * 2 * MOST_BINS; }
};
constexpr float FILLED = .7f; // A list may be this full before a frame asks for more room or more error.
// How full the fullest list of a frame was.
inline float share(std::span<const unsigned> last, const Room& room) {
    return (std::max)({float(last[TRIANGLES]) / float(room.triangles), float(last[DRAWN_TAIL]) / float(room.drawn),
                       float(last[QUEUE_TAIL]) / float(room.queue), float(last[GROUP_TAIL]) / float(room.groups)});
}
// The triangles to aim for in a turn. A browser makes its lists after the shadow pages of the first frame are planned. They are
// never shorter than LEAST, so that frame has no reason to start with more error.
inline unsigned aim(unsigned turn, const Room& room) { return turn >= SHADOWS ? std::clamp(room.triangles, Room::LEAST, AIM) : room.triangles; }
// The error to start the picture with, after one that needed `last`. `seeds` are the entries of its first queue.
// Rather guess too low. That costs time and no detail, because the turn then takes more by itself.
inline float coarser(std::span<const unsigned> last, const Room& room, std::size_t seeds) {
    const float used = std::bit_cast<float>(last[COARSER]);
    if (!(used > 1) || !last[SEEDS])
        return 1;
    if (used >= LAST) // How full its lists were says nothing about the error that would have been enough.
        return 2 * (std::max)(1.f, std::bit_cast<float>(last[TRIED]));
    // How full the lists would be. Twice the error leaves about half.
    const float least = used * share(last, room) * (std::min)(1.f, float(seeds) / float(last[SEEDS])) / FILLED;
    // Keep what fits, unless there is room to spare, so that a steady scene keeps a steady error.
    return least > .8f * used ? used : (std::max)(1.f, least);
}
// The lists begin short and grow with what a scene needs, so that a small game does not pay for a large one.
class Growth {
  public:
    unsigned most = Room::MOST; // Triangles. See Room.
    // Before a frame with `seeds` in its first queue, whose objects have `detail` triangles together. Returns the
    // triangles that the lists should hold. Guesses for the first frame and leaves the rest to saw(): a picture
    // seldom needs more than three triangles for each pixel.
    [[nodiscard]] unsigned before(unsigned now, std::size_t seeds, std::uint64_t detail, glm::uvec2 pixels) const {
        if (!now) {
            // Saturate before multiplying. The raw counts need not fit the GPU budget.
            const auto objects = (std::min)(detail, std::uint64_t(Room::MOST));
            const auto area = (std::min)(std::uint64_t(pixels.x) * pixels.y, std::uint64_t(Room::MOST));
            now = unsigned(std::clamp((std::min)(2 * objects, 3 * area),
                                      std::uint64_t(Room::LEAST), std::uint64_t(Room::MOST)));
        }
        while (now < most && seeds > Room(now).queue / 4)
            now *= 2;
        return (std::min)(now, most);
    }
    // The shortest lists whose first queue holds `seeds`, or as many of them as one can.
    [[nodiscard]] unsigned least(std::size_t seeds) const {
        const auto one = std::uint64_t(Room::LEAST) / Room(Room::LEAST).queue; // Triangles for each.
        if (seeds > most / one)
            return most;
        return unsigned((std::min)(std::bit_ceil((std::max)(seeds * one, std::uint64_t(Room::LEAST))), std::uint64_t(most)));
    }
    // After a turn that has finished. One that had to take more error waits less. A cut draws every shadow at once.
    // That passes, and is no reason to grow as far as it asks.
    unsigned saw(std::span<const unsigned> last, const Room& room, unsigned turn) {
        const auto limit = turn >= SHADOWS ? (std::min)(AIM, most) : most;
        auto& times = pressed[turn];
        const float used = std::bit_cast<float>(last[COARSER]);
        const float need = (std::max)(share(last, room) * (std::clamp)(used, 1.f, 4.f), last[FULL] ? 2.f : 0.f) / FILLED;
        if (!(need > 1) || room.triangles >= limit) {
            times = 0;
            return room.triangles;
        }
        if (++times < (turn == PICTURE && used > 1 ? HURRY : PATIENCE))
            return room.triangles;
        times = 0;
        const auto wanted = std::uint64_t(std::ceil(double(room.triangles) * need)), step = std::bit_floor(wanted) / 4;
        return unsigned((std::min)((wanted + step - 1) / step * step, std::uint64_t(limit)));
    }

  private:
    static constexpr unsigned PATIENCE = 8, HURRY = 4; // Finished frames in a row.
    std::array<unsigned, TURNS> pressed{};
};
constexpr unsigned ITEM_BYTES = 16, DRAWN_BYTES = 48, ENTRY_BYTES = 32;

struct Entry {
    glm::uvec4 place{0}; // Instance, mesh, bits, and a float: how far its shader moves a corner. A body has the place of
                         // its first joint in Bodies above the bits.
    glm::vec4 scale{0};  // Its error in pixels and in shadow texels, its size, and its size a frame ago.
};
static_assert(sizeof(Entry) == ENTRY_BYTES);
enum EntryBits : unsigned { MIRRORED = 1, BOTH_SIDES = 2, WHOLE = 4, JOINT = 256 }; // WHOLE draws all triangles of a cluster.

struct View {
    glm::mat4 vp{1};
    glm::vec4 sides{0}, depths{0};
    View() = default;
    View(const glm::mat4& matrix, glm::vec2 pixels) : vp(matrix) {
        const auto row = [&](int i) { return glm::vec4(vp[0][i], vp[1][i], vp[2][i], vp[3][i]); };
        const auto length = [](glm::vec4 plane) { return glm::length(glm::vec3(plane)); };
        const auto x = row(0), y = row(1), z = row(2), w = row(3);
        sides = {length(w + x), length(w - x), length(w + y), length(w - y)};
        depths = {length(z), length(w - z), .5f * (std::max)(length(x) * pixels.x, length(y) * pixels.y), length(w)};
    }
};
static_assert(sizeof(View) == 96);
// The error in units of a mesh that a view allows wherever a part of the mesh lies in this sphere. `scale` as in Entry.
// See `fits` in shaders/clusters.slang.
inline float allowed(const View& view, const glm::vec4& sphere, float scale) {
    const auto& m = view.vp;
    const float w = glm::dot(glm::vec4(m[0][3], m[1][3], m[2][3], m[3][3]), glm::vec4(glm::vec3(sphere), 1)), spread = view.depths.w * sphere.w;
    return (w - spread > 0 ? w - spread : w + spread < 0 ? -(w + spread) : 0) / (view.depths.z * scale);
}

struct Constants {
    glm::uvec4 sizes{0}, lists{0}, tree{0}, asks{0};
    glm::vec4 screen{0}; // Pixels or texels, 1 with reversed depth, and 1 when the depth of the last frame is of use.
    std::array<glm::uvec4, MIPS> mips{};
    glm::mat4 before{1};
    std::array<View, VIEWS> views{};
};
static_assert(sizeof(Constants) == 49552);

// The most that the lists hold for one object, or for all of a turn.
struct Need {
    std::uint64_t triangles = 0, clusters = 0; // That are drawn.
    std::uint64_t groups = 0, nodes = 0;       // Records of the tree that it visits. Nodes have others below them.
    Need& operator+=(const Need& other) {
        triangles += other.triangles, clusters += other.clusters, groups += other.groups, nodes += other.nodes;
        return *this;
    }
    friend Need operator*(const Need& one, std::uint64_t count) { return {one.triangles * count, one.clusters * count, one.groups * count, one.nodes * count}; }
};
// Whether so many quarters of the lists hold that and a first queue of `seeds`. A turn may aim for fewer `triangles` than fit.
inline bool holds(const Room& room, const Need& all, std::size_t seeds, unsigned quarters, unsigned triangles) {
    return 4 * all.triangles <= std::uint64_t(quarters) * triangles && 4 * all.clusters <= std::uint64_t(quarters) * room.drawn && all.clusters <= room.laterClusters &&
           seeds + all.nodes <= room.queue && all.groups <= room.groups && all.nodes + all.groups <= room.laterRecords;
}
// What a mesh may need, by the error that a view allows where it allows least. Elsewhere something coarser draws.
class Needs {
  public:
    Needs() = default;
    explicit Needs(const render::clusters::Data& mesh) {
        namespace clusters = render::clusters;
        struct Step { // At this error in this place so many triangles and clusters more are drawn, or fewer.
            std::array<float, 5> where;
            std::int64_t triangles, pieces;
        };
        std::vector<Step> steps;
        float least = 3e38f, last = 0;
        for (const auto& r : mesh.records) {
            if (r.error > 0 && r.error < 1e20f)
                least = (std::min)(least, r.error), last = (std::max)(last, r.error);
            for (std::uint32_t k = 0; r.group() && k < (r.count & ~clusters::GROUP); ++k) {
                // Nobody knows the size of one that is still in a file, nor what is finer.
                const bool here = mesh.here(r.to);
                const auto c = here ? clusters::cluster(mesh.page(r.to), r.at + k) : clusters::Cluster{};
                const std::int64_t triangles = here ? c.triangles() : clusters::TRIANGLES;
                const bool finest = c.finer == clusters::NONE;
                steps.push_back({finest ? std::array<float, 5>{} : std::array{c.error, c.sphere.x, c.sphere.y, c.sphere.z, c.sphere.w}, triangles, 1});
                steps.push_back({{r.error, r.sphere.x, r.sphere.y, r.sphere.z, r.sphere.w}, -triangles, -1});
            }
        }
        if (last > 0)
            first = step(least);
        of.resize(last > 0 ? step(last) - first + 3 : 1);
        std::ranges::sort(steps, {}, &Step::where);
        // From the coarsest to the finest. Where a simpler version has more than what it replaces, a view that takes it there
        // alone needs that many more.
        std::int64_t triangles = 0, pieces = 0, moreTriangles = 0, morePieces = 0;
        auto next = steps.size();
        for (auto k = of.size(); k--;) {
            while (next && steps[next - 1].where[0] > at(k)) {
                std::int64_t some = 0, count = 0;
                for (const auto same = steps[next - 1].where; next && steps[next - 1].where == same; --next)
                    some += steps[next - 1].triangles, count += steps[next - 1].pieces;
                triangles -= some, pieces -= count;
                moreTriangles += (std::max)(some, std::int64_t(0)), morePieces += (std::max)(count, std::int64_t(0));
            }
            of[k].triangles = std::uint64_t((std::max)(triangles + moreTriangles, std::int64_t(0)));
            of[k].clusters = std::uint64_t((std::max)(pieces + morePieces, std::int64_t(0)));
        }
        for (const auto& r : mesh.records)
            for (std::size_t k = 0; k < of.size() && (!k || r.error > at(k)); ++k)
                ++(r.group() ? of[k].groups : of[k].nodes);
        // The lists hold 32 triangles and half a cluster for each place in the first queue. See Room.
        const auto& end = simplest();
        places = (std::max)({1.f, float(end.triangles) / 96, float(end.clusters) * 2 / 3, float(end.nodes + end.groups) / 2});
        // Around all places where an error is measured.
        const auto roots = std::span(mesh.records).first((std::min)(std::size_t(mesh.head.roots), mesh.records.size()));
        for (const auto& r : roots)
            sphere += glm::vec4(glm::vec3(r.sphere), 0) / float(roots.size());
        for (const auto& r : roots)
            sphere.w = (std::max)(sphere.w, glm::distance(glm::vec3(sphere), glm::vec3(r.sphere)) + r.sphere.w);
    }
    // `error` in units of the mesh.
    [[nodiscard]] const Need& most(float error) const {
        const auto k = step(error);
        return of[error > 0 && k >= first ? (std::min)(std::size_t(k - first) + 1, of.size() - 1) : 0];
    }
    // Its simplest version, which nothing replaces.
    [[nodiscard]] const Need& simplest() const { return of.back(); }
    // Errors a quarter of a doubling apart, from 1 on.
    static float quarters(unsigned k) { return std::array{1.f, 1.18920712f, 1.41421356f, 1.68179283f}[k % 4] * float(1ull << (k / 4)); }
    // Two errors with the same number need the same of every mesh, also when both are multiplied with one of quarters().
    static unsigned alike(float error) {
        const auto at = step(error);
        unsigned out = at;
        for (unsigned k = 1; k < 4; ++k)
            out = out << 3 | (step(error * quarters(k)) - at);
        return out;
    }
    glm::vec4 sphere{0};
    // A view whose objects have so many places together, and at most a quarter of its first queue, holds the simplest version
    // of all of them in three quarters of its lists.
    float places = 1;

  private:
    // Four steps for each doubling. The first one of `of` stands for no error at all.
    static unsigned step(float error) { return std::bit_cast<unsigned>(error) >> 21; }
    [[nodiscard]] float at(std::size_t k) const { return k ? std::bit_cast<float>(unsigned(first + k - 1) << 21) : 0; }
    unsigned first = 0;
    std::vector<Need> of = std::vector<Need>(1);
};

// Free places in a list, in order.
class Places {
    struct Gap {
        unsigned first, count;
    };
    std::vector<Gap> gaps;

  public:
    explicit Places(unsigned count = 0) {
        if (count)
            gaps.push_back({0, count});
    }
    std::optional<unsigned> take(unsigned count) {
        const auto gap = std::ranges::find_if(gaps, [&](const Gap& g) { return g.count >= count; });
        if (!count || gap == gaps.end())
            return {};
        const auto first = gap->first;
        gap->first += count;
        if (!(gap->count -= count))
            gaps.erase(gap);
        return first;
    }
    void give(unsigned first, unsigned count) {
        auto next = std::ranges::lower_bound(gaps, first, {}, &Gap::first);
        next = gaps.insert(next, {first, count});
        if (const auto after = next + 1; after != gaps.end() && next->first + next->count == after->first) {
            next->count += after->count;
            gaps.erase(after);
        }
        if (next != gaps.begin())
            if (const auto before = next - 1; before->first + before->count == next->first) {
                before->count += next->count;
                gaps.erase(next);
            }
    }
};

// Whether a device has the memory for something. Later: it has to ask first and does not know yet.
enum class Fit { yes, later, no };
constexpr const char* COMING = "The clusters are on their way to the graphics card";
constexpr const char* SHORT = "The graphics card has too little free memory for clusters";

// What is on the graphics card. `tree` holds the entries of the frame with the matrices of its bodies, the meshes, their
// records, where each page lies in `pool`, and which joints each record follows. Both grow with the meshes, and the tree
// with the joints in view. When treeBytes() rises everything in the tree copies again. When poolBytes() rises the device
// keeps what the pool held.
//
// A mesh is there with the pages of its simplest version. The others come at once while all of them fit the pool.
// Otherwise the graphics card says each frame which pages it looked for, and the most useful ones stay.
class Store {
  public:
    struct Copy {
        bool pool;             // Else into the tree.
        std::uint64_t to;      // Bytes.
        std::vector<unsigned> own;
        std::span<const std::byte> bytes; // In `own`, or in a mesh that stays while the copy waits.
        std::shared_ptr<const render::clusters::Data> keeps;
        unsigned mesh = NONE, page = NONE; // The page in the table.
    };
    // Gets a new size of the pool and says whether the device has the memory for it.
    using Makes = std::function<bool(std::uint64_t poolBytes)>;
    // For a device that must ask before it can grow: gets the new sizes, and after a yes has both. Nothing grows without
    // one. What needs the room then waits for the next follow(), and all that is there already goes on.
    std::function<Fit(std::uint64_t treeBytes, std::uint64_t poolBytes)> fits;
    Store() = default;
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;
    ~Store() {
        for (const auto i : reads)
            (void)unread(i);
    }
    // The pool never takes more than `poolBytes`.
    Store(std::uint64_t poolBytes, unsigned entries) : entryCount(entries) {
        most.words = unsigned((std::min)(poolBytes / 4, std::uint64_t(NONE - 1)));
        most.meshes = 1u << 16;
        most.records = (std::max)(8192u, most.words >> 8);
        most.pages = (std::max)(4096u, most.words >> 10);
        most.names = most.records * 4;
    }

    [[nodiscard]] unsigned meshBase() const { return entryCount * 2 + size.joints * JOINT_ROWS; } // In uvec4.
    [[nodiscard]] unsigned recordBase() const { return meshBase() + size.meshes * 3; }
    [[nodiscard]] unsigned pageBase() const { return recordBase() + size.records * 3; }
    [[nodiscard]] unsigned nameBase() const { return pageBase() + (size.pages + 3) / 4; }
    [[nodiscard]] std::uint64_t treeBytes() const { return treeBytes(size); }
    [[nodiscard]] std::uint64_t poolBytes() const { return 4ull * size.words; }
    [[nodiscard]] std::uint64_t mostBytes() const { return 4ull * most.words; }
    [[nodiscard]] std::uint64_t used() const { return 4ull * usedWords; }
    [[nodiscard]] unsigned entries() const { return entryCount; }
    [[nodiscard]] unsigned missing() const { return absent; } // Meshes that did not fit.
    [[nodiscard]] unsigned coming() const { return expected; } // Meshes that wait until `fits` knows.
    [[nodiscard]] unsigned changes() const { return edits; }   // How often meshes came or went.
    [[nodiscard]] Fit answer() const { return told; }          // What `fits` said last in follow(), hold() or turn().
    // Whether pages come and go, how long their table is, and how many are not there that a view looked for in its last
    // answer. A frame without an answer and the answer of another view do not change what a view still needs.
    [[nodiscard]] bool streams() const { return scarce; }
    [[nodiscard]] unsigned pageCount() const { return size.pages; }
    [[nodiscard]] std::uint64_t askBytes() const { return scarce ? 4ull * size.pages : 0; }
    [[nodiscard]] std::uint64_t mostAskBytes() const { return 4ull * most.pages; } // With a pool of full size.
    // Until the first answer nobody knows what a view needs, and all that is not there counts.
    [[nodiscard]] unsigned waiting() const {
        return looked && !clock ? unsigned(std::ranges::count_if(pages, [](const Page& p) { return p.mesh != NONE && p.at == NONE; })) : lacking;
    }
    // A frame that looks for pages is on its way to the graphics card.
    void looks() { looked = true; }
    // Pages that a file did not give although the last picture looked for them, and why.
    [[nodiscard]] unsigned failed() const { return broken; }
    [[nodiscard]] const std::string& error() const { return trouble; }
    // Rises whenever a page comes in after its mesh, and whether none has for a few pictures.
    [[nodiscard]] std::uint64_t arrivals() const { return arrived; }
    [[nodiscard]] std::uint64_t arrival(unsigned mesh) const { return has(mesh) ? slots[mesh].arrival : 0; }
    void trackTiles() { tiles = true; }
    [[nodiscard]] bool quiet() const { return lastArrival + 4 < clock && reads.empty(); }
    // Every mesh follows joints.
    [[nodiscard]] bool bodiesAlone() const { return bodies; }
    // A body draws its detail levels until all its pages are there. Whether they are, and whether any still waits for a
    // turn(). A page of another mesh, or one that a view asked for, comes at once.
    [[nodiscard]] bool settled(std::uint32_t mesh) const { return !slots[mesh].owed; }
    [[nodiscard]] bool owes() const { return !later.empty() || (tiles && !reads.empty()); }
    // Room for the matrices of so many joints, up to MOST_JOINTS. Before a frame begins.
    [[nodiscard]] unsigned joints() const { return size.joints; }
    void hold(std::size_t joints) {
        auto wanted = size;
        wanted.joints = unsigned((std::min)(joints, std::size_t(MOST_JOINTS)));
        told = Fit::yes;
        (void)grow(wanted);
    }

    // Follow the meshes of the scene.
    void follow(const render::clusters::Set& set) {
        const auto count = (std::min)(set.meshes.size(), std::size_t(most.meshes));
        if (slots.size() < count)
            slots.resize(count);
        bool changed = false;
        for (std::size_t i = 0; i < slots.size(); ++i) {
            const auto* now = i < count ? set.meshes[i].get() : nullptr;
            if (slots[i].data.get() == now)
                continue;
            remove(unsigned(i));
            slots[i].data = now ? set.meshes[i] : nullptr;
            changed = true;
        }
        if (!changed && set.meshes.size() == followed && !expected)
            return;
        edits += changed;
        followed = set.meshes.size();
        absent = unsigned(set.meshes.size() - count);
        expected = 0;
        Size wanted{usedWords, unsigned(count), 0, 0, 0};
        std::uint64_t all = 0;
        bool away = false;
        for (std::size_t i = 0; i < count; ++i)
            if (slots[i].data) {
                all += slots[i].data->words.size();
                away |= !slots[i].data->away.empty();
                wanted.records += unsigned(slots[i].data->records.size());
                wanted.pages += slots[i].data->head.pages;
                wanted.names += nameCount(*slots[i].data);
            }
        bodies = std::ranges::all_of(slots, [](const Slot& slot) { return !slot.data || slot.data->body; });
        scarce = away || all > most.words;
        if (!scarce)
            wanted.words = (std::max)(usedWords, unsigned(all));
        told = Fit::yes;
        (void)grow(wanted);
        // Without a yes for more room a new mesh comes as a whole or not at all. In pieces it would show coarse ones first,
        // and its detail levels look better.
        std::uint64_t whole = 0;
        for (const auto& slot : slots)
            whole += slot.there ? slot.words : 0;
        for (std::size_t i = 0; i < count; ++i)
            if (slots[i].data && !slots[i].there) {
                const auto more = whole + slots[i].data->words.size();
                // Even a small model needs a header before the first record in the tree.
                if (i < size.meshes && (told == Fit::yes || scarce || more <= size.words) && place(unsigned(i)))
                    whole = more;
                else
                    ++(told == Fit::later ? expected : absent);
            }
        if (!scarce) // Also what stayed away while there was too little room.
            for (unsigned i = 0, last = NONE; i < pages.size(); ++i)
                if (pages[i].mesh != NONE && pages[i].at == NONE && (told == Fit::later || !bring(i))) {
                    scarce = true;
                    expected += told == Fit::later && std::exchange(last, pages[i].mesh) != pages[i].mesh;
                }
    }
    // What a view looked for in a frame that has finished: a number for each page of the table, 0 for none, which
    // rises with the error that shows without the page. See `ask` in shaders/clusters.slang.
    void asked(std::span<const unsigned> wants, unsigned view = 0) {
        ++clock;
        if (lacks.size() <= view)
            lacks.resize(view + 1);
        auto& own = lacks[view];
        own.clear();
        for (unsigned i = 0; i < wants.size() && i < pages.size(); ++i)
            if (auto& page = pages[i]; wants[i] && page.mesh != NONE) {
                page.want = page.seen == clock ? (std::max)(page.want, wants[i]) : wants[i];
                page.seen = clock;
                if (page.at == NONE)
                    asks.push_back(i), own.push_back(i);
            }
    }
    // Once a frame: bring in what was asked for, at most `bytes` and what the last page has more. Then write what
    // changed in the table into `copies`. As much again of the pages that wait goes there too.
    //
    // poolBytes() may rise here. A device that cannot make a longer pool afterwards passes `makes`, which then comes
    // before anything has a place in the new part. Where it says no, pages stay away as with a full pool.
    void turn(std::uint64_t bytes, const Makes& makes = {}) {
        told = Fit::yes;
        std::size_t sent = 0;
        for (std::uint64_t taken = 0; sent < later.size() && taken < bytes; ++sent) {
            taken += later[sent].bytes.size();
            --slots[later[sent].mesh].owed;
            copies.push_back(std::move(later[sent]));
        }
        later.erase(later.begin(), later.begin() + std::ptrdiff_t(sent));
        forget();
        // A cached tile may ask just once. Poll its outstanding reads on the next turn too.
        if (tiles)
            asks.insert(asks.end(), reads.begin(), reads.end());
        if (!asks.empty()) {
            // What shows the most error comes first.
            order(asks, [&](unsigned i) { return ~std::uint64_t(pages[i].want); }, false);
            asks.erase(std::ranges::unique(asks).begin(), asks.end());
            leaving.clear();
            for (unsigned i = 0; i < pages.size(); ++i)
                if (pages[i].at != NONE && !pages[i].pinned)
                    leaving.push_back(i);
            // What nobody has looked for goes first, the longest ago first of all, and then what shows the least error.
            order(leaving, [&](unsigned i) {
                constexpr auto MOST = (std::uint64_t(1) << 31) - 1;
                return (idle(i) ? (std::min)(pages[i].seen, MOST) : MOST + 1) << 32 | pages[i].want;
            }, true);
            next = 0;
            std::uint64_t taken = 0;
            bool room = true;
            for (const auto i : asks) {
                if (pages[i].mesh == NONE || pages[i].at != NONE)
                    continue;
                if (room && taken < bytes)
                    room = chain(i, taken, makes) != Got::full;
                if (!room && !refused)
                    refused = pages[i].want;
                if (!tiles && pages[i].at != NONE)
                    ++arrived, lastArrival = clock;
            }
            asks.clear();
            leaving.clear();
            next = 0;
            if (refused) // The rest would only keep what shows more from being read.
                std::erase_if(reads, [&](unsigned i) { return pages[i].want < refused && unread(i); });
        }
        count();
        writeTable();
    }
    [[nodiscard]] bool has(std::uint32_t mesh) const { return mesh < slots.size() && slots[mesh].there; }
    [[nodiscard]] const render::clusters::Data& data(std::uint32_t mesh) const { return *slots[mesh].data; }
    [[nodiscard]] const Needs& needs(std::uint32_t mesh) const { return slots[mesh].needs; }
    [[nodiscard]] unsigned firstRecord(std::uint32_t mesh) const { return slots[mesh].record; }
    // About how many triangles the mesh has, from the usual size of one with all its simpler versions.
    [[nodiscard]] std::uint64_t triangles(std::uint32_t mesh) const { return slots[mesh].words / 7; }
    std::vector<Copy> copies;

  private:
    struct Slot {
        std::shared_ptr<const render::clusters::Data> data;
        render::clusters::Coarser coarser;
        bool there = false;
        unsigned record = 0, page = 0, name = 0;
        unsigned owed = 0;       // Its pages in `later`.
        std::uint64_t words = 0; // Of all its pages.
        Needs needs;
        std::uint64_t arrival = 0;
    };
    struct Page { // Of the table.
        unsigned mesh = NONE, number = 0;
        unsigned at = NONE;     // Its place in the pool.
        unsigned finer = 0;     // Pages that need it and are there.
        unsigned want = 0;
        bool pinned = false, changed = false, counted = false;
        std::uint64_t seen = 0; // When a view last looked for it.
        // For one that its mesh keeps in a file. `read` holds it until it has room.
        bool reading = false;
        unsigned fails = 0;
        std::uint64_t again = 0; // When to try once more.
        std::vector<unsigned> read;
    };
    enum class Got { yes, later, full };
    struct Size {
        unsigned words = 0, meshes = 0, records = 0, pages = 0;
        unsigned names = 0;  // Words that say which joints the records of bodies follow.
        unsigned joints = 0; // Whose matrices a frame has room for.
        bool operator==(const Size&) const = default;
    };
    static constexpr std::uint64_t IDLE = 60; // Pictures without a look, after which a page may go for any other.
    static constexpr unsigned READS = 64;     // Pages on their way or waiting for room, 8 MiB at most.
    // A body has the number of its joints before what its file says about the records. In whole steps of 16 bytes.
    [[nodiscard]] static unsigned nameCount(const render::clusters::Data& data) { return data.body ? (unsigned(data.joints.size()) + 4) & ~3u : 0; }
    [[nodiscard]] bool idle(unsigned i) const { return pages[i].seen + IDLE < clock; }
    // By rank, then by number, or by falling number with `down`. One kind of sort keeps a browser game small.
    void order(std::vector<unsigned>& list, const auto& rank, bool down) {
        ranked.clear();
        for (const auto i : list)
            ranked.emplace_back(rank(i), down ? ~i : i);
        std::ranges::sort(ranked);
        for (std::size_t k = 0; k < list.size(); ++k)
            list[k] = down ? ~ranked[k].second : ranked[k].second;
    }

    // Grows by half at least, so that a world that loads piece by piece does not move everything each time.
    [[nodiscard]] static unsigned more(unsigned has, unsigned want, unsigned limit, unsigned step) {
        if (want <= has)
            return has;
        const auto next = (std::max)(std::uint64_t(want), std::uint64_t(has) + has / 2);
        return unsigned((std::min)((next + step - 1) / step * step, std::uint64_t(limit)));
    }
    [[nodiscard]] unsigned wordsFor(unsigned wanted) const { return more(size.words, wanted, most.words, 1u << 18); }
    [[nodiscard]] std::uint64_t treeBytes(const Size& of) const {
        return 16ull * (entryCount * 2 + of.joints * JOINT_ROWS + (of.meshes + of.records) * 3 + (of.pages + 3) / 4) + 4ull * of.names;
    }
    // Room for this much, as far as it may. Returns whether anything grew.
    bool grow(const Size& wanted) {
        const auto old = size;
        const Size longer{wordsFor(wanted.words), more(old.meshes, wanted.meshes, most.meshes, 64),
                more(old.records, wanted.records, most.records, 1024), more(old.pages, wanted.pages, most.pages, 256),
                more(old.names, wanted.names, most.names, 1024), more(old.joints, wanted.joints, MOST_JOINTS, 1024)};
        if (longer == old)
            return false;
        if (fits && (told = fits(treeBytes(longer), 4ull * longer.words)) != Fit::yes)
            return false;
        size = longer;
        if (size.words > old.words)
            freeWords.give(old.words, size.words - old.words);
        if (size.records > old.records)
            freeRecords.give(old.records, size.records - old.records);
        if (size.pages > old.pages)
            freePages.give(old.pages, size.pages - old.pages);
        if (size.names > old.names)
            freeNames.give(old.names, size.names - old.names);
        pages.resize(size.pages);
        if (Size tree = size; tree.words = old.words, tree != old) {
            std::erase_if(copies, [](const Copy& c) { return !c.pool; });
            for (unsigned i = 0; i < slots.size(); ++i)
                if (slots[i].there)
                    describe(i);
        }
        return true;
    }
    void remove(unsigned mesh) {
        auto& slot = slots[mesh];
        if (slot.there) {
            // What still waits would only keep it in memory until a frame draws clusters.
            for (auto* waits : {&copies, &later})
                std::erase_if(*waits, [&](const Copy& c) { return c.mesh == mesh; });
            for (unsigned p = 0; p < slot.data->head.pages; ++p) {
                const auto i = slot.page + p;
                if (pages[i].at != NONE)
                    release(i);
                if (pages[i].reading)
                    slot.data->source->drop(slot.data->away[p].at);
                pages[i] = {};
            }
            std::erase_if(reads, [&](unsigned i) { return pages[i].mesh == NONE; });
            freeRecords.give(slot.record, unsigned(slot.data->records.size()));
            freePages.give(slot.page, slot.data->head.pages);
            if (const auto names = nameCount(*slot.data))
                freeNames.give(slot.name, names);
        }
        slot = {};
    }
    // Give a mesh its part of the tree and the pages that it always needs.
    bool place(unsigned mesh) {
        auto& slot = slots[mesh];
        const auto records = unsigned(slot.data->records.size()), count = slot.data->head.pages;
        const auto take = [&](Places& from, unsigned many, unsigned Size::*what) {
            auto first = from.take(many);
            if (auto wanted = size; !first) { // There may be enough in all and no gap that is long enough.
                wanted.*what = unsigned((std::min)(std::uint64_t(size.*what) + many, std::uint64_t(most.*what)));
                if (grow(wanted))
                    first = from.take(many);
            }
            return first;
        };
        const auto record = take(freeRecords, records, &Size::records);
        if (!record)
            return false;
        const auto first = take(freePages, count, &Size::pages);
        if (!first) {
            freeRecords.give(*record, records);
            return false;
        }
        const auto names = nameCount(*slot.data);
        const auto name = names ? take(freeNames, names, &Size::names) : 0u;
        if (!name) {
            freeRecords.give(*record, records);
            freePages.give(*first, count);
            return false;
        }
        slot.record = *record;
        slot.page = *first;
        slot.name = *name;
        slot.coarser = render::clusters::coarser(*slot.data);
        slot.needs = Needs(*slot.data);
        slot.words = 0;
        for (unsigned p = 0; p < count; ++p) {
            pages[*first + p] = {.mesh = mesh, .number = p, .pinned = slot.coarser.of(p).empty(), .seen = clock};
            slot.words += slot.data->size(p);
        }
        slot.there = true;
        for (unsigned p = 0; p < count; ++p)
            if (pages[*first + p].pinned && !bring(*first + p)) {
                const auto data = slot.data;
                remove(mesh);
                slot.data = data;
                return false;
            }
        describe(mesh);
        return true;
    }
    [[nodiscard]] unsigned words(unsigned i) const { return slots[pages[i].mesh].data->size(pages[i].number); }
    // A page and the coarser ones it needs, those first. Reads of all of them start together.
    Got chain(unsigned i, std::uint64_t& taken, const Makes& makes) {
        bool ready = fetch(i);
        for (const auto above : slots[pages[i].mesh].coarser.of(pages[i].number)) {
            const auto up = slots[pages[i].mesh].page + above;
            pages[up].want = (std::max)(pages[up].want, pages[i].want);
            pages[up].seen = clock;
            if (pages[up].at != NONE)
                continue;
            const auto got = chain(up, taken, makes);
            if (got == Got::full)
                return got;
            ready &= got == Got::yes;
        }
        if (!ready)
            return Got::later;
        taken += 4ull * words(i);
        return bring(i, makes) ? Got::yes : Got::full;
    }
    // Whether the words of a page are in memory. Else it reads them, unless what shows more had no room last time.
    bool fetch(unsigned i) {
        auto& page = pages[i];
        const auto& data = *slots[page.mesh].data;
        if (data.here(page.number) || !page.read.empty())
            return true;
        const auto& away = data.away[page.number];
        if (!page.reading) {
            if (reads.size() >= READS || clock < page.again || page.want <= ceiling)
                return false;
            data.source->ask(away.at, away.words);
            page.reading = true;
            reads.push_back(i);
        }
        std::string why;
        switch (data.source->take(away.at, page.read)) {
        case render::clusters::Source::State::reading: return false;
        case render::clusters::Source::State::ready:
            try {
                render::clusters::check(data, page.number, page.read);
                page.reading = false;
                page.fails = 0;
                return true;
            } catch (const std::runtime_error& error) {
                why = error.what();
            }
            break;
        case render::clusters::Source::State::failed: why = data.source->error(); break;
        case render::clusters::Source::State::none: break; // Another device took it.
        }
        page.read = {};
        page.reading = false;
        std::erase(reads, i);
        if (!why.empty()) {
            trouble = why;
            page.again = clock + (IDLE << (std::min)(page.fails++, 5u));
        }
        return false;
    }
    // Let go of what was read for a view that has moved on.
    void forget() {
        std::erase_if(reads, [&](unsigned i) { return (idle(i) || !(pages[i].reading || !pages[i].read.empty())) && unread(i); });
        ceiling = std::exchange(refused, 0);
    }
    bool unread(unsigned i) {
        auto& page = pages[i];
        if (std::exchange(page.reading, false))
            slots[page.mesh].data->source->drop(slots[page.mesh].data->away[page.number].at);
        page.read = {};
        return true;
    }
    bool bring(unsigned i, const Makes& makes = {}) {
        const auto count = words(i);
        auto at = freeWords.take(count);
        if (auto wanted = size; !at) {
            wanted.words = unsigned((std::min)(std::uint64_t(size.words) + count, std::uint64_t(most.words)));
            const auto longer = wordsFor(wanted.words);
            if ((longer == size.words || !makes || makes(4ull * longer)) && grow(wanted))
                at = freeWords.take(count);
        }
        if (!at && told == Fit::later) // The room is on its way, so nothing has to leave for it.
            return false;
        while (!at && leave(pages[i].want))
            at = freeWords.take(count);
        if (!at)
            return false;
        auto& page = pages[i];
        page.at = *at;
        usedWords += count;
        const auto& slot = slots[page.mesh];
        for (const auto above : slot.coarser.of(page.number))
            ++pages[slot.page + above].finer;
        if (page.read.empty()) {
            const bool waits = slot.data->body && !scarce; // Nobody asks for it, so it may take its time.
            slots[page.mesh].owed += waits;
            borrow(waits ? later : copies, page.mesh, true, 4ull * *at, std::as_bytes(slot.data->page(page.number)), i);
        } else {
            auto& c = copies.emplace_back(Copy{true, 4ull * *at, std::exchange(page.read, {}), {}, nullptr, page.mesh, i});
            c.bytes = std::as_bytes(std::span(c.own));
        }
        page.changed = true;
        if (tiles && !page.pinned) {
            slots[page.mesh].arrival = ++arrived;
            lastArrival = clock;
        }
        return true;
    }
    // Send away the page that shows least, for one that shows clearly more. Two pages would otherwise take turns.
    bool leave(unsigned want) {
        while (next < leaving.size()) {
            const auto i = leaving[next];
            auto& page = pages[i];
            if (!idle(i) && std::uint64_t(page.want) * 3 / 2 >= want)
                return false;
            ++next;
            if (page.finer || page.at == NONE)
                continue;
            const auto& slot = slots[page.mesh];
            for (const auto above : slot.coarser.of(page.number))
                --pages[slot.page + above].finer;
            std::erase_if(copies, [&](const Copy& c) { return c.page == i; });
            slots[page.mesh].owed -= unsigned(std::erase_if(later, [&](const Copy& c) { return c.page == i; }));
            release(i);
            page.changed = true;
            return true;
        }
        return false;
    }
    void release(unsigned i) {
        freeWords.give(std::exchange(pages[i].at, NONE), words(i));
        usedWords -= words(i);
    }
    // What the views still need. A view that no longer draws is out of it after a while.
    void count() {
        lacking = broken = 0;
        for (auto& own : lacks) {
            std::erase_if(own, [&](unsigned i) { return pages[i].mesh == NONE || pages[i].at != NONE || idle(i); });
            for (const auto i : own)
                if (std::exchange(pages[i].counted, true) == false)
                    ++lacking, broken += pages[i].fails > 0;
        }
        for (const auto& own : lacks)
            for (const auto i : own)
                pages[i].counted = false;
    }
    // Its part of the tree, without the table.
    void describe(unsigned mesh) {
        const auto& slot = slots[mesh];
        auto head = slot.data->head;
        head.record = slot.record;
        head.page = slot.page;
        head.joints = 0;
        if (slot.data->body) {
            head.joints = 4 * nameBase() + slot.name;
            std::vector<unsigned> names{slot.data->body};
            names.insert(names.end(), slot.data->joints.begin(), slot.data->joints.end());
            copy(mesh, 4ull * head.joints, std::span<const unsigned>(names));
        }
        copy(mesh, 16ull * (meshBase() + 3 * mesh), std::span<const render::clusters::Mesh>(&head, 1));
        // A record names those below it from the start of its mesh, so it copies as it is.
        borrow(copies, mesh, false, 16ull * (recordBase() + 3ull * slot.record), std::as_bytes(std::span(slot.data->records)));
        for (unsigned p = 0; p < head.pages; ++p)
            pages[slot.page + p].changed = true;
    }
    void writeTable() {
        for (unsigned i = 0; i < pages.size();) {
            const auto mesh = pages[i].mesh;
            std::vector<unsigned> at;
            const auto first = i;
            for (; i < pages.size() && pages[i].changed && pages[i].mesh == mesh; ++i) {
                at.push_back(pages[i].at);
                pages[i].changed = false;
            }
            if (at.empty())
                ++i;
            else
                copy(mesh, 16ull * pageBase() + 4ull * first, std::span<const unsigned>(at));
        }
    }
    template <class T> void copy(unsigned mesh, std::uint64_t to, std::span<const T> values) {
        static_assert(sizeof(T) % 4 == 0);
        std::vector<unsigned> own(values.size_bytes() / 4);
        std::memcpy(own.data(), values.data(), values.size_bytes());
        auto& c = copies.emplace_back(Copy{false, to, std::move(own), {}, nullptr, mesh});
        c.bytes = std::as_bytes(std::span(c.own));
    }
    void borrow(std::vector<Copy>& queue, unsigned mesh, bool pool, std::uint64_t to, std::span<const std::byte> bytes, unsigned page = NONE) {
        queue.push_back({pool, to, {}, bytes, slots[mesh].data, mesh, page});
    }
    Size size, most;
    unsigned entryCount = 0, absent = 0, expected = 0, edits = 0, usedWords = 0, lacking = 0, broken = 0;
    unsigned refused = 0, ceiling = 0; // What the first page without room would have shown, in this turn and the last.
    Fit told = Fit::yes;
    std::string trouble;
    bool scarce = false, looked = false;
    std::size_t followed = 0;
    bool tiles = false;
    std::uint64_t clock = 0, arrived = 0, lastArrival = 0; // Pictures that said what they looked for.
    std::vector<Copy> later; // Pages of bodies that wait for a turn().
    Places freeWords, freeRecords, freePages, freeNames;
    std::vector<Slot> slots;
    std::vector<Page> pages;
    std::vector<unsigned> asks, leaving; // Of the table. The first ones of `leaving` go first.
    std::vector<std::vector<unsigned>> lacks; // For each view, what its last answer looked for and did not find.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> ranked;
    std::vector<unsigned> reads;         // Of the table: on their way, or waiting for room.
    std::size_t next = 0;                // In `leaving`.
    bool bodies = true;                  // See bodiesAlone().
};

// An outline shows an error later than light on a surface does, so a shadow may have twice as much. Not the shadow of a
// body: cloth and limbs lie close to each other, and a caster that bulges out of its own body darkens it.
constexpr float SHADOW = 2, BODY_SHADOW = .5f;

// What a draw asks for. The Pipeline collects it with the other settings of the draw.
struct Choice {
    std::uint32_t mesh = NONE;
    float pixels = 1, texels = 1; // The largest error, on screen and in a shadow page.
    float reach = 0;              // How far its shader moves a corner, in mesh units.
    bool joints = false;          // DrawStyle::joints has matrices for it.
    const char* refused = nullptr; // Why its triangles draw although it has clusters. `mesh` is NONE then.
    bool operator==(const Choice&) const = default;
};

// Whether the bodies of a view come from clusters. The passes that pick them cost the same for one body as for many, so
// detail levels draw a few triangles faster. A view whose still models come from clusters has paid for them already.
class Worth {
  public:
    // Triangles that the detail levels of the bodies in view have, and the frames with less than seven tenths of that
    // until clusters end. Only a check sets other numbers.
    // Both numbers come from one graphics card, by the recipe in docs/engineering/virtual-characters.md.
#ifdef __EMSCRIPTEN__
    static inline std::uint64_t from = 350'000;
#else
    static inline std::uint64_t from = 450'000;
#endif
    static inline unsigned hold = 60;
    // The last frame of the view handed over the matrices of its bodies. The first one with clusters needs them for the
    // motion, so detail levels draw once more before it.
    bool posed = false;
    bool hurries = false; // There was a cut while the bodies wait for their first clusters.
    // Once a frame. `must` is true where clusters draw anyway, and for a body that streams. Its pieces come when a view
    // asks for them, so a later change would show coarse ones first.
    [[nodiscard]] bool wants(bool must, std::uint64_t triangles, bool cut) {
        if (must || triangles >= (on ? from / 10 * 7 : from)) {
            on = true;
            left = hold;
        } else if (cut || !left) {
            on = false;
        } else {
            --left;
        }
        return on;
    }

  private:
    bool on = false;
    unsigned left = 0;
};

// Whether a scene draws from clusters from its first frame on. Bodies alone wait for a view with enough of them.
[[nodiscard]] inline bool stands(const render::clusters::Set& set) {
    return std::ranges::any_of(set.meshes, [](const auto& mesh) { return mesh && !mesh->body; });
}
// How many places the objects of a scene that may have clusters claim, and their triangles together, for a device that asks
// for its lists before the first frame. See Needs::places. Only a frame knows which objects do: a stage says so in
// DrawStyle::clusters and leaves Set::draws empty. So those count that are as large as one of the meshes.
struct Crowd {
    std::uint64_t detail = 0;
    std::size_t objects = 0;
};
[[nodiscard]] inline Crowd crowd(const render::Scene& scene, const Store& store) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> sizes;
    for (std::uint32_t mesh = 0; mesh < scene.clusters.meshes.size(); ++mesh)
        if (store.has(mesh))
            sizes.push_back({store.data(mesh).head.triangles, mesh});
    std::ranges::sort(sizes);
    Crowd out;
    float places = 0;
    for (const auto& draw : scene.draws)
        if (const auto same = std::ranges::lower_bound(sizes, draw.indexCount / 3, {}, &std::pair<std::uint32_t, std::uint32_t>::first);
            same != sizes.end() && same->first == draw.indexCount / 3)
            out.detail += store.triangles(same->second), places += store.needs(same->second).places;
    out.objects = std::size_t(std::ceil(places));
    return out;
}

// The matrices of the bodies that one view draws from clusters, those of this frame and those of the last frame that the
// view has drawn. They lie behind the entries in `tree`.
class Bodies {
  public:
    static constexpr unsigned ROWS = JOINT_ROWS; // Three now and three before: a column each, with a part of the shift behind it.
    std::vector<glm::vec4> rows;
    // Before the first body of a frame. `draws` of the scene, and room for so many joints.
    void begin(std::size_t draws, std::size_t joints) {
        rows.clear();
        places.clear();
        most = joints;
        now.assign(draws, {});
        if (before.size() < draws) // A frame may begin twice, first without any draw.
            before.resize(draws);
    }
    // The first joint of a draw that follows these matrices, or nothing without room. Draws of one body hand over the
    // same list and share it. `fresh` draws have no earlier pose, so they show no motion of their joints.
    [[nodiscard]] std::optional<unsigned> add(unsigned draw, std::span<const glm::mat4> joints, bool fresh) {
        const auto old = before[draw];
        const bool known = !fresh && old.count == joints.size();
        // The draws of a body follow each other, so its place is most often the last one.
        const auto same = std::ranges::find_if(places.rbegin(), places.rend(), [&](const Place& p) { return p.from == joints.data() && p.count == joints.size() && p.fresh == fresh; });
        if (same != places.rend()) {
            if (known && !std::exchange(same->known, true)) // The draws before this one were out of the last view.
                for (unsigned i = 0; i < same->count; ++i)
                    std::copy_n(last.begin() + (old.first + i) * ROWS, 3, rows.begin() + (same->first + i) * ROWS + 3);
            now[draw] = {same->first, same->count};
            return same->first;
        }
        const auto first = unsigned(rows.size() / ROWS), count = unsigned(joints.size());
        if (first + joints.size() > most)
            return {};
        for (unsigned i = 0; i < count; ++i) {
            const auto& m = joints[i];
            for (int c = 0; c < 3; ++c)
                rows.emplace_back(glm::vec3(m[c]), m[3][c]);
            for (unsigned c = 0; c < 3; ++c)
                rows.push_back(known ? last[(old.first + i) * ROWS + c] : rows[(first + i) * ROWS + c]);
        }
        places.push_back({joints.data(), first, count, fresh, known});
        now[draw] = {first, count};
        return first;
    }
    // The graphics card got this frame. Without that call the next one moves from the frame before.
    void drew() {
        std::swap(last, rows);
        std::swap(before, now);
    }

  private:
    struct Range {
        unsigned first = 0, count = 0;
    };
    struct Place {
        const glm::mat4* from;
        unsigned first, count;
        bool fresh, known; // Known: the rows have an earlier pose.
    };
    std::vector<Place> places;
    std::vector<Range> now, before; // By draw. No joints for one that was not there.
    std::vector<glm::vec4> last;
    std::size_t most = 0;
};

// Whether a view looks again for what the last depth hid. The first round picks everything without that, so the picture is
// the same, and in a browser a view where little stands behind something else is drawn faster in one round. Direct3D 12
// always looks, because a pass costs next to nothing there.
class Second {
  public:
    // Clusters behind something that pay for a look, for each pixel, and the frames from one look to the next of a view that
    // has fewer. Only a check sets other numbers.
    static inline float least = 1 / 1024.f;
    static inline unsigned rest = 16;
    static inline unsigned skipped = 0; // Looks that all views left out, for a check.
    // Once a frame. The first of two frames only leaves a depth for the other. `streams` as Store::streams(): a frame
    // without a look also asks for pieces that are hidden, and in a full pool they would keep out what shows.
    [[nodiscard]] bool looks(bool streams) {
        rested = streams || held >= least ? 0 : (rested + 1) % rest;
        skipped += rested > 1;
        if (rested < 2)
            plain = passes;
        return rested < 2;
    }
    // Before looks(): the triangles in view that have no clusters. A look also draws their depth first, so that the light
    // runs only on what shows. Where they are so many more than in the last look that one would pay, this frame looks.
    void sees(std::uint64_t triangles, std::uint64_t pixels) {
        passes = float(triangles);
        if (passes - plain >= least * EACH * float(pixels))
            held = 3e38f;
    }
    // What a frame that had a depth to compare with found. It may come back after a cut, so it brings the cuts() of its frame.
    void saw(std::span<const unsigned> last, std::uint64_t pixels, unsigned of) {
        if (of != cut)
            return;
        const float back = float(last[LATER_CLUSTERS]) + float(GROUP) * float(last[LATER_RECORDS]), shown = float(last[DRAWN_TAIL] - last[DRAWN_FROM]);
        held = (back - shown) / float(pixels);
        drawn = float(last[DRAWN_TAIL]);
    }
    // What a frame without that drew. Where it is so much more than after the last look that a look would pay, some of it may
    // stand behind something: a quick turn to a wall does not wait for the next look.
    void drew(std::span<const unsigned> last, std::uint64_t pixels, unsigned of) {
        if (of == cut && float(last[DRAWN_TAIL]) - drawn >= least * float(pixels))
            held = 3e38f;
    }
    // After a cut. What the frames before it hid says nothing about the new place.
    void forget() { held = 3e38f, ++cut; }
    [[nodiscard]] unsigned cuts() const { return cut; }

  private:
    static constexpr unsigned GROUP = 8; // About as many clusters of a group are drawn.
    static constexpr float EACH = 100;   // Triangles of a cluster, about.
    float held = 3e38f; // Clusters for each pixel that were hidden in the last look. Before it a view looks.
    float drawn = 0; // Clusters, in the last look.
    float plain = 0, passes = 0; // Triangles without clusters, in the last look and in this frame.
    unsigned rested = 0, cut = 0;
};

class Lists;
// The view that a device draws now, and which of its draws stand for others.
class Current {
  public:
    enum class Rounds { first, second, both, none };
    Rounds rounds = Rounds::both;
    inline void enter(const Lists& lists, unsigned view, std::size_t draws, Rounds which);
    void leave() {
        for (const auto id : marked)
            binOf[id] = NONE;
        marked.clear();
    }
    [[nodiscard]] bool any() const { return !marked.empty(); }
    [[nodiscard]] unsigned bin(unsigned id) const { return binOf.at(id); }

  private:
    std::vector<unsigned> binOf, marked;
};

// With how much more error than asked the picture is sure to fit its lists, whatever hides or does not. The last try of a
// round takes it, so that no model is ever left out, and no try takes more. The first round has three quarters of the lists.
// The second one may have to draw everything once more in the last quarter. LAST where no error is known to be enough, as
// around an eye inside a large model.
struct Sure {
    float first = 0, second = 0;
};
// How a turn begins: with how much more error than asked, and how often it may begin again.
struct Plan {
    float error = 1;
    unsigned tries = 0;
    Sure sure;
    unsigned triangles = 0; // Not 0 where the second round is sure to fit only once the lists hold so many. See Room.
};

// One frame: the draws with clusters leave the lists of the frame. One of each kind stays and stands for the
// others. A device draws it with the triangles that the graphics card collected for all of them.
class Lists {
  public:
    static constexpr unsigned CAMERA = 0;
    std::vector<Entry> entries;
    Bodies bodies;
    struct Bin {
        unsigned draw; // It stands for all.
    };
    // What one turn picks.
    struct Part {
        std::vector<glm::uvec4> seeds; // The first queue: entry, view and bin, first record, records.
        std::vector<Bin> bins;
        unsigned steps = 0;  // Down the deepest tree.
        unsigned views = 0;  // Up to the last one it reads.
        float error = 1;     // For shadows: to start with. See coarser() for the picture.
        bool hides = false;  // Something in it may be hidden. Nothing hides a body yet.
        bool fine = false;   // For shadows: something in it asks for less error than usual.
        float places = 0;    // For the picture: see Needs::places.
        [[nodiscard]] bool active() const { return !seeds.empty(); }
        // How long a first queue it wants. See Growth.
        [[nodiscard]] std::size_t wants() const { return (std::max)(seeds.size(), std::size_t(std::ceil(places))); }
    };
    std::array<Part, TURNS> parts;
    unsigned serial = 0; // See PageWatch.
    std::uint64_t detail = 0; // Triangles of all entries together, about.
    unsigned crowded = 0; // Draws in the camera's view that keep their triangles because the lists are full.
    bool casts = false; // The shadow pages take the bodies that have matrices from clusters too.
    float side = 1; // Texels across a shadow page.
    std::vector<render::shadows::Update> changes; // The shadow pages, with their shorter lists.
    // By view: the camera, then two for each changed page: what stands still and what moves.
    static constexpr unsigned page(std::size_t change, bool movers) { return unsigned(1 + 2 * change + movers); }
    [[nodiscard]] std::span<const Bin> of(unsigned view) const {
        if (view >= places.size())
            return {};
        const auto& place = places[view];
        const auto& bins = parts.at(place.turn).bins;
        if (place.first > bins.size() || place.count > bins.size() - place.first)
            throw std::invalid_argument("Incomplete cluster view bins");
        return std::span(bins).subspan(place.first, place.count);
    }
    [[nodiscard]] unsigned first(unsigned view) const { return places.at(view).first; }
    [[nodiscard]] bool active() const { return std::ranges::any_of(parts, &Part::active); }
    // Turns of this frame, with that of the picture, and the pages of one.
    [[nodiscard]] unsigned turns() const { return SHADOWS + unsigned(firsts.size()); }
    [[nodiscard]] std::span<const render::shadows::Update> changed(unsigned turn) const {
        const auto from = firsts.at(turn - SHADOWS), to = turn - SHADOWS + 1 < firsts.size() ? firsts[turn - SHADOWS + 1] : changes.size();
        return std::span(changes).subspan(from, to - from);
    }
    // Say before the views of a changed page how many triangles it may take, and the error to begin with where that is known.
    // The pages of a turn share its aim and its error. So one that has to begin with much gets a turn for itself, as long
    // as there is one.
    void page(std::size_t change, float triangles, unsigned aim, float from = 1) {
        const bool much = from > SPARED, filled = expected > 0 && expected + triangles > FILLED * float(aim);
        if (firsts.empty() || ((filled || much || alone) && turns() < TURNS)) {
            firsts.push_back(change);
            expected = 0;
        }
        alone = much;
        expected += triangles;
        auto& error = parts[turns() - 1].error;
        error = (std::max)({error, std::clamp(expected / float(aim), 1.f, SPARED), from});
    }
    // Those of some draws in a page that may come from clusters, and the triangles of their meshes, about. Without the bodies that
    // cast the shadow of their triangles.
    struct Weight {
        std::size_t draws = 0;
        std::uint64_t triangles = 0;
    };
    [[nodiscard]] Weight weight(const Store& store, std::span<const Choice> choices, std::span<const unsigned> ids) const {
        Weight sum;
        for (const auto id : ids)
            if (store.has(choices[id].mesh) && (!choices[id].joints || (casts && posed(id))))
                ++sum.draws, sum.triangles += store.triangles(choices[id].mesh);
        return sum;
    }

    // Triangles of the camera's `draws` that no list took. One that stands for others does not count.
    [[nodiscard]] std::uint64_t plain(std::span<const render::Draw> draws, std::span<const unsigned> ids) const {
        std::uint64_t sum = 0;
        for (const auto id : ids)
            sum += draws[id].indexCount / 3;
        for (const auto& bin : of(CAMERA))
            sum -= (std::min)(sum, std::uint64_t(draws[bin.draw].indexCount / 3)); // One that is not in `ids` never wraps the sum.
        return sum;
    }

    // Before the first view of a frame, with room for the matrices of so many `joints`. See Store::hold.
    void begin(std::size_t draws, std::size_t materials, std::size_t joints = 0) {
        entries.clear();
        spheres.clear();
        bodies.begin(draws, joints);
        crowded = 0;
        casts = false;
        for (auto& part : parts) {
            part.seeds.clear();
            part.bins.clear();
            part.steps = part.views = 0;
            part.places = 0;
            part.error = 1;
            part.hides = part.fine = false;
        }
        detail = 0;
        expected = 0;
        alone = false;
        places.clear();
        firsts.clear();
        entryOf.assign(draws, NONE);
        jointOf.assign(draws, NONE);
        binOf.assign(materials * KINDS, NONE);
    }
    // The next view, the camera first and then two for each page. `ids` keeps the draws without clusters and one for each kind. `kind` is below KINDS.
    // Draws of one material and kind share everything that a device sorts by. A body needs its matrices from pose() first,
    // and keeps its triangles in the shadow pages without `casts`.
    static constexpr unsigned KINDS = 4;
    template <class Kind>
    void add(const Store& store, std::size_t most, const render::Scene& scene, std::span<const render::Instance> instances,
             std::span<const Choice> choices, std::vector<unsigned>& ids, Kind&& kind) {
        const auto view = unsigned(places.size()), turn = view == CAMERA ? PICTURE : turns() - 1;
        auto& part = parts[turn];
        auto& seeds = part.seeds;
        auto& bins = part.bins;
        const auto start = unsigned(bins.size());
        if (view < VIEWS) {
            std::size_t kept = 0;
            for (const auto id : ids) {
                const auto& choice = choices[id];
                if (!store.has(choice.mesh) || choice.joints != (store.data(choice.mesh).body != 0) ||
                    (choice.joints && !((view == CAMERA || casts) && posed(id)))) {
                    ids[kept++] = id;
                    continue;
                }
                const auto key = scene.draws[id].material * KINDS + kind(id);
                // The picture never takes more objects than those whose simplest versions fit, so none of them is left out.
                const float wanted = view == CAMERA ? part.places + store.needs(choice.mesh).places : 0;
                if (entries.size() >= store.entries() || seeds.size() >= most || 4 * wanted > float(most) || (binOf[key] == NONE && bins.size() == MOST_BINS)) {
                    crowded += view == CAMERA;
                    ids[kept++] = id;
                    continue;
                }
                if (binOf[key] == NONE) {
                    binOf[key] = unsigned(bins.size());
                    bins.push_back({id});
                    keys.push_back(key);
                    ids[kept++] = id;
                }
                part.places = wanted;
                const auto& data = store.data(choice.mesh);
                part.steps = (std::max)(part.steps, data.head.depth);
                part.views = view + 1;
                part.hides |= !choice.joints;
                part.fine |= view != CAMERA && choice.texels < (choice.joints ? BODY_SHADOW : SHADOW);
                if (entryOf[id] == NONE)
                    detail += store.triangles(choice.mesh);
                seeds.push_back({entry(store, id, choice, instances[id], scene.materials[scene.draws[id].material].doubleSided), view << 16 | binOf[key], store.firstRecord(choice.mesh), data.head.roots});
            }
            ids.resize(kept);
        }
        places.push_back({turn, start, unsigned(bins.size()) - start});
        for (const auto key : keys)
            binOf[key] = NONE;
        keys.clear();
    }
    [[nodiscard]] static std::size_t counters(const Part& part) { return BINS + 2 * part.bins.size(); }
    // The counters that a turn begins with. After a `cut` nothing hides anything yet, so what the turn needs says
    // nothing about the next one.
    void start(std::vector<unsigned>& counters, unsigned turn, float error, bool cut) const {
        const auto& part = parts[turn];
        counters.assign(Lists::counters(part), 0);
        counters[QUEUE_TAIL] = counters[QUEUE_BASE] = unsigned(part.seeds.size());
        counters[SEEDS] = cut ? 0 : unsigned(part.seeds.size());
        counters[COARSER] = std::bit_cast<unsigned>(error);
        counters[SERIAL] = serial;
    }
    // How often a turn may have to begin again with more error: never when its lists are long enough for anything that its
    // objects can need in these views. The steps for that cost time even when they find nothing to do. Shadows of finer
    // detail have one more, and so has the picture, whose last one is sure to fit. The finest pieces stay the finest ones while
    // their error grows, so the usual tries can be too few.
    [[nodiscard]] unsigned tries(unsigned turn, const Store& store, const Room& room, std::span<const View> views) const {
        const auto& part = parts[turn];
        Need all;
        for (const auto& seed : part.seeds) {
            const auto& one = entries[seed.x];
            const auto view = seed.y >> 16;
            // Joints may stretch a body, so it may need all it has.
            const float error = store.data(one.place.y).body ? 0 : .99f * allowed(views[view], spheres[seed.x], view == CAMERA ? one.scale.x : one.scale.y);
            all += store.needs(one.place.y).most(error);
            // The first round of the picture leaves a quarter for its second.
            if (!holds(room, all, part.seeds.size(), turn == PICTURE ? 3 : 4, aim(turn, room)))
                return RETRIES + (part.fine || turn == PICTURE);
        }
        return 0;
    }
    // What a turn begins with, after one that needed `last`.
    [[nodiscard]] Plan plan(unsigned turn, const Store& store, const Room& room, std::span<const View> views, std::span<const unsigned> last) const {
        const auto& part = parts[turn];
        Plan out{part.error, tries(turn, store, room, views), {}, 0};
        if (turn != PICTURE)
            return out;
        out.error = coarser(last, room, part.seeds.size());
        if (!out.tries)
            return out;
        out.sure = sure(store, room, views);
        if (out.sure.second == LAST) { // The second round may end with the simplest of everything, so a quarter has to hold that.
            Need simplest;
            for (const auto& one : groups)
                simplest += one.needs->simplest() * one.count;
            for (std::size_t i = groups.empty() ? 0 : part.seeds.size(); i < part.seeds.size(); ++i)
                simplest += store.needs(entries[part.seeds[i].x].place.y).simplest();
            for (auto longer = room.triangles; longer < Room::MOST && !holds(Room(longer), simplest, part.seeds.size(), 1, longer); out.triangles = longer)
                longer = (std::min)(2 * longer, Room::MOST);
        }
        if (out.error >= out.sure.first) // Then nothing can overflow.
            out.error = out.sure.first, out.tries = 0, out.sure = {};
        return out;
    }
    [[nodiscard]] Sure sure(const Store& store, const Room& room, std::span<const View> views) const {
        const auto& seeds = parts[PICTURE].seeds;
        // Objects of one mesh that need the same with every error below count as one, so that a crowd takes one pass.
        groups.clear();
        slots.assign(std::bit_ceil(2 * seeds.size()), 0);
        for (const auto& seed : seeds) {
            const auto& one = entries[seed.x];
            const auto mesh = one.place.y;
            // Joints may stretch a body, so it may need all it has.
            const float error = store.data(mesh).body ? 0 : .99f * allowed(views[CAMERA], spheres[seed.x], one.scale.x);
            const auto key = std::uint64_t(mesh) << 32 | Needs::alike(error);
            for (auto at = key * 0x9e3779b97f4a7c15 >> 32;; ++at) {
                auto& place = slots[at & (slots.size() - 1)];
                if (!place) {
                    if (groups.size() == MOST_ALIKE) { // To search among more would cost every frame too much.
                        groups.clear();
                        return {LAST, LAST};
                    }
                    groups.push_back({key, &store.needs(mesh), error, 0}), place = unsigned(groups.size());
                }
                if (groups[place - 1].key == key) {
                    ++groups[place - 1].count;
                    break;
                }
            }
        }
        const auto fits = [&](unsigned k, unsigned quarters) {
            Need all;
            return std::ranges::all_of(groups, [&](const Alike& one) { return holds(room, all += one.needs->most(one.error * Needs::quarters(k)) * one.count, seeds.size(), quarters, room.triangles); });
        };
        constexpr unsigned NEVER = 80;
        const auto find = [&](unsigned from, unsigned quarters) {
            auto k = from;
            while (k < NEVER && !fits(k, quarters))
                k += 4;
            for (const unsigned back : {2u, 1u})
                if (k > from && k < NEVER && fits(k - back, quarters))
                    k -= back;
            return k;
        };
        const auto first = find(0, 3), second = find(first, 1);
        return {first < NEVER ? Needs::quarters(first) : LAST, second < NEVER ? Needs::quarters(second) : LAST};
    }
    // Fill in what the shader reads apart from the views and the depth. `screen` is that of the picture, and so is `sure`.
    void describe(Constants& out, unsigned turn, const Store& store, const Room& room, glm::vec4 screen, unsigned samples, Sure sure = {}) const {
        const auto& part = parts[turn];
        out.sizes = {unsigned(part.bins.size()), room.triangles, room.drawn, turn == PICTURE ? samples : 1};
        out.lists = {room.queue, room.queue + room.groups, room.queue + room.groups + room.laterRecords, room.items()};
        out.tree = {store.meshBase(), store.recordBase(), store.pageBase(), aim(turn, room)};
        if (turn != PICTURE)
            sure = {};
        out.asks = {store.streams() ? Room::counters() : 0, 2 * unsigned(entries.size()), std::bit_cast<unsigned>(sure.first), std::bit_cast<unsigned>(sure.second)};
        out.screen = turn == PICTURE ? screen : glm::vec4(side, side, 1, -1); // Shadows have one round.
    }

    // Give a draw its matrices, before the camera's view. Returns why its triangles draw instead, or null.
    const char* pose(const Store& store, unsigned id, const Choice& choice, std::span<const glm::mat4> joints, bool fresh) {
        const auto body = store.data(choice.mesh).body;
        if (!body)
            return "Its clusters follow no joints";
        if (joints.size() != body)
            return "DrawStyle::joints needs a matrix for each joint of its clusters";
        const auto first = bodies.add(id, joints, fresh);
        if (!first)
            return store.answer() == Fit::later ? COMING
                   : store.answer() == Fit::no  ? SHORT
                                                : "The animated models in view have more than 262,144 joints";
        jointOf[id] = *first;
        return nullptr;
    }
    // Its triangles draw it after all. The matrices stay, as the last ones of the next frame.
    void leave(unsigned id) { jointOf[id] = NONE; }
    [[nodiscard]] bool posed(unsigned id) const { return jointOf[id] != NONE; }

  private:
    unsigned entry(const Store& store, unsigned id, const Choice& choice, const render::Instance& instance, bool bothSides) {
        if (entryOf[id] != NONE)
            return entryOf[id];
        entryOf[id] = unsigned(entries.size());
        const auto size = [](const glm::mat4& m) { return float(render::ErrorScale::stretch(m)); };
        const float now = size(instance.world);
        const float before = std::memcmp(&instance.previous, &instance.world, sizeof(glm::mat4)) ? size(instance.previous) : now;
        unsigned bits = 0;
        if (glm::determinant(glm::mat3(instance.world)) < 0)
            bits |= MIRRORED;
        if (bothSides)
            bits |= BOTH_SIDES;
        if (choice.reach > 0)
            bits |= WHOLE;
        if (posed(id))
            bits |= jointOf[id] * JOINT;
        entries.push_back({{id, choice.mesh, bits, std::bit_cast<unsigned>(choice.reach)},
                           {now / choice.pixels, now / choice.texels, now, before}});
        const auto& local = store.needs(choice.mesh).sphere;
        spheres.emplace_back(glm::vec3(instance.world * glm::vec4(glm::vec3(local), 1)), (local.w + choice.reach) * now);
        return entryOf[id];
    }
    std::vector<unsigned> entryOf, jointOf, binOf, keys;
    std::vector<glm::vec4> spheres; // Around each entry, in the world.
    // Only sure() fills these, and keeps their memory: objects that need the same, with the error that the camera allows them.
    struct Alike {
        std::uint64_t key;
        const Needs* needs;
        float error;
        unsigned count;
    };
    mutable std::vector<Alike> groups;
    mutable std::vector<unsigned> slots; // By their keys, one more than where they are.
    struct Place { // Of the bins of a view.
        unsigned turn = 0, first = 0, count = 0;
    };
    std::vector<Place> places;
    std::vector<std::size_t> firsts; // The first page of each turn.
    float expected = 0;              // Triangles of the open turn.
    bool alone = false;              // Its page begins with much error and shares it with nobody.
};

void Current::enter(const Lists& lists, unsigned view, std::size_t draws, Rounds which) {
    const auto first = lists.first(view);
    const auto bins = lists.of(view);
    if (first > MOST_BINS || bins.size() > MOST_BINS - first ||
        std::ranges::any_of(bins, [&](const auto& bin) { return bin.draw >= draws; }))
        throw std::invalid_argument("Invalid cluster view bins");
    // Both reservations can fail. Keep the previous turn intact until we
    // have space and can safely forget even IDs beyond a smaller scene.
    binOf.reserve(draws);
    marked.reserve(bins.size());
    leave();
    binOf.resize(draws, NONE);
    rounds = which;
    for (const auto& bin : bins) {
        binOf[bin.draw] = first + unsigned(marked.size());
        marked.push_back(bin.draw);
    }
}

// A shadow page stays for many frames. One that was drawn with more error than asked, because its turn was too
// short, draws again when there is time for it. So does one that drew something coarser for want of clusters, when
// more have come. What a page took says how many share a turn the next time.
class PageWatch {
  public:
    // Record dependencies before Lists::add removes the draws that will use clusters.
    void casters(const render::shadows::Update& change, std::span<const Choice> choices) {
        if (change.slot >= pages.size())
            pages.resize(change.slot + 1);
        auto& page = pages[change.slot];
        if (change.clears()) {
            page.meshes.clear();
            page.lacked = false;
            for (auto id : change.draws)
                if (auto mesh = choices[id].mesh; mesh != NONE)
                    page.meshes.push_back(mesh);
            std::ranges::sort(page.meshes);
            page.meshes.erase(std::ranges::unique(page.meshes).begin(), page.meshes.end());
        }
        // A saved layer keeps its own readback even if movers draw every frame.
        page.tracked = true;
        page.movers.clear();
        for (auto id : change.movers)
            if (auto mesh = choices[id].mesh; mesh != NONE)
                page.movers.push_back(mesh);
    }
    // Triangles that a page takes with all its detail, or `guess` for one that never drew.
    [[nodiscard]] float expects(unsigned slot, float guess) const { return slot < pages.size() && pages[slot].seen ? pages[slot].full : guess; }
    // The error that the page Update::key begins with. One that did not fit goes on where it ended.
    [[nodiscard]] float begins(unsigned slot, std::uint64_t key) const { return slot < pages.size() && pages[slot].key == key ? pages[slot].from : 1; }
    // How much more error than asked it shows, and whether a part of its shadow is missing all the same.
    [[nodiscard]] float error(unsigned slot) const { return slot < pages.size() ? pages[slot].error : 1; }
    [[nodiscard]] bool torn(unsigned slot) const { return slot < pages.size() && pages[slot].torn; }
    static constexpr float LIMIT = 1 << 16; // No page begins with more. The coarsest shape of a model stands long before that.
    // The next frame draws these pages, with the clusters of Store::arrivals(). Returns its number, which comes back
    // in SERIAL.
    unsigned drew(const Lists& lists, std::uint64_t arrivals = 0) {
        if (frames.size() == KEPT) { // Its answer never came. Without it nobody knows how its pages look.
            const auto old = std::move(frames.front());
            frames.erase(frames.begin());
            for (const auto& slots : old.turns)
                for (const auto slot : slots)
                    if (!pending(slot.first))
                        pages[slot.first].error = SPARED, lost = true;
        }
        auto& frame = frames.emplace_back(Frame{++serial, arrivals, {}});
        for (unsigned turn = SHADOWS; turn < lists.turns(); ++turn) {
            auto& slots = frame.turns.emplace_back();
            for (const auto& change : lists.changed(turn)) {
                slots.emplace_back(change.slot, change.key);
                if (change.slot >= pages.size())
                    pages.resize(change.slot + 1);
                auto& page = pages[change.slot];
                page.submitted = frame.serial;
                if (change.clears() || page.key != change.key)
                    page.base = frame.serial;
                if (page.key != change.key) // The slot has another page now, which has had no hole.
                    page.key = change.key, page.from = 1, page.torn = false;
                if (!page.asked)
                    page.tries = 0; // Something in it changed.
                page.asked = false;
            }
        }
        return serial;
    }
    // Give the counters of every frame that has finished since, and what a turn aims for. Returns the pages to
    // draw again now. `quiet` when no more clusters are coming.
    std::span<const unsigned> again(std::span<const Counts> finished, unsigned aim, std::uint64_t arrivals = 0,
                                    bool quiet = true, const Store* store = nullptr) {
        out.clear();
        const float all = FILLED * float(aim);
        float left = all;
        bool told = std::exchange(lost, false);
        for (const auto& last : finished)
            told |= learn(last, left = all, .25f * float(aim));
        if (aimed && aim > aimed) // The lists have grown.
            for (auto& page : pages)
                page.from = (std::max)(1.f, page.from * float(aimed) / float(aim));
        aimed = aim;
        if (!told && !store)
            return out;
        const bool calm = left > .5f * all;
        for (unsigned slot = 0; slot < pages.size() && out.size() < MOST; ++slot) {
            auto& page = pages[slot];
            // Worth it when it gets clearly better.
            const float need = (std::min)(page.full, float(aim)), next = (std::max)({1.f, page.full / float(aim), page.from});
            // One with a hole goes on until it has none. If not even LIMIT helps, it looks again now and then.
            const bool better = page.torn ? (std::min)(page.from, page.error) < LIMIT || serial - page.drawn >= REST
                                          : page.error > (next > 1 ? 1.3f * next : 1) && page.tries < TRIES_EACH;
            const auto came = [&](unsigned mesh) { return store->arrival(mesh) > page.arrivals; };
            const bool finer = page.lacked && arrivals != page.arrivals &&
                (store && page.tracked ? std::ranges::any_of(page.meshes, came) || std::ranges::any_of(page.movers, came)
                                       : quiet || serial - page.drawn >= PATIENCE);
            if (!((told && better) || finer) || page.asked || (pending(slot) && !(finer && store && page.tracked)))
                continue;
            if (need > left && !(calm && out.empty())) // A large one goes alone.
                continue;
            left -= need;
            page.asked = true;
            page.tries += better && !page.torn;
            out.push_back(slot);
        }
        return out;
    }
    // Pages that show more error than asked.
    [[nodiscard]] std::size_t waiting() const { return std::size_t(std::ranges::count_if(pages, [](const Page& page) { return page.error > 1; })); }

  private:
    static constexpr unsigned MOST = 16, TRIES_EACH = 8, KEPT = 16;
    static constexpr unsigned PATIENCE = 30; // Frames that a page waits while clusters keep coming.
    static constexpr unsigned REST = 300;    // And one that fits with no error.
    struct Frame {
        unsigned serial;
        std::uint64_t arrivals;
        std::vector<std::vector<std::pair<unsigned, std::uint64_t>>> turns; // Slots, and which page each one had.
    };
    struct Page {
        float error = 1, full = 0;
        float from = 1; // See begins().
        std::uint64_t key = 0;
        unsigned tries = 0;
        bool seen = false, asked = false, lacked = false, torn = false;
        unsigned drawn = 0; // The number of that frame.
        unsigned submitted = 0, base = 0;
        bool tracked = false;
        std::vector<unsigned> meshes, movers;
        std::uint64_t arrivals = 0;
    };
    bool learn(const Counts& last, float& left, float few) {
        const auto frame = std::ranges::find(frames, last[PICTURE][SERIAL], &Frame::serial);
        if (frame == frames.end())
            return false;
        for (std::size_t turn = 0; turn < frame->turns.size(); ++turn) {
            const auto& counts = last[SHADOWS + turn];
            const auto& slots = frame->turns[turn];
            const bool torn = counts[FULL] != 0;
            const float took = (std::max)(1.f, std::bit_cast<float>(counts[COARSER])), drawn = float(counts[TRIANGLES]);
            for (const auto& [slot, key] : slots) {
                auto& page = pages[slot];
                if (page.key != key)
                    continue;
                if (page.tracked && page.base == frame->serial) {
                    page.lacked = counts[LACKED] != 0;
                    page.arrivals = frame->arrivals;
                }
                if (page.submitted != frame->serial)
                    continue;
                page.error = took;
                page.full = drawn * (torn ? 8.f : (std::min)(took, 8.f)) / float(slots.size());
                page.seen = true;
                if (!page.tracked || !page.lacked) {
                    page.lacked = counts[LACKED] != 0;
                    page.arrivals = frame->arrivals;
                }
                page.drawn = frame->serial;
                // Twice the error leaves about half of the triangles. One that takes few comes back in steps, to half of
                // what fits. From there a last small step to all of its detail fits as well.
                page.torn = torn;
                page.from = torn ? (std::min)(2 * took, LIMIT) : page.from * (drawn < few ? (std::max)(.5f * drawn / few, 1.f / 16) : 1);
                if (page.from < 1.4f)
                    page.from = 1;
            }
            left -= drawn;
        }
        frames.erase(frame);
        return true;
    }
    // Drawn again since, and not told yet how that went.
    [[nodiscard]] bool pending(unsigned slot) const {
        return std::ranges::any_of(frames, [&](const Frame& frame) {
            if (frame.serial != pages[slot].submitted)
                return false;
            return std::ranges::any_of(frame.turns, [&](const auto& slots) {
                return std::ranges::find(slots, slot, &std::pair<unsigned, std::uint64_t>::first) != slots.end();
            });
        });
    }
    std::vector<Frame> frames;
    std::vector<Page> pages; // By slot.
    std::vector<unsigned> out;
    unsigned serial = 0, aimed = 0; // What a turn aimed for the last time.
    bool lost = false;
};
} // namespace engine::gpu::clusters
