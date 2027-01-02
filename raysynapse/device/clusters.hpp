#pragma once
// CPU side of Quality::virtualGeometry: residency of cluster pages and the lists of one frame. shaders/clusters.slang
// traverses the cluster hierarchy. passes/clusters.hpp owns the buffers and records the passes.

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

namespace raysynapse::gpu::clusters {
using render::clusters::NONE;
// Indices into the counters and the draw arguments. Mirrored in shaders/clusters.slang.
enum Counter : unsigned {
    QUEUE_FROM, QUEUE_COUNT, QUEUE_NEXT, QUEUE_TAIL, GROUP_FROM, GROUP_COUNT, GROUP_NEXT, GROUP_TAIL,
    LATER_RECORDS, LATER_CLUSTERS, DRAWN_FROM, DRAWN_COUNT, DRAWN_TAIL, TRIANGLES, ROUND, FULL,
    COARSER, QUEUE_BASE, GROUP_BASE, TRIES, SERIAL, SEEDS, SHOWN, LACKED, TRIED, BINS
};
enum Argument : unsigned { RECORD_ARGS = 0, GROUP_ARGS = 4, LATER_ARGS = 8, INDEX_ARGS = 12, DRAW_ARGS = 24 };
constexpr unsigned VIEWS = 512, MOST_BINS = 4096;
using pyramid::MIPS;
constexpr unsigned RETRIES = 2; // Restarts of an overflowing round with a larger error. See Lists::tries().
constexpr float LAST = 1e12f;   // Error at which every mesh uses its coarsest level. See Lists::sure().
constexpr std::size_t MOST_ALIKE = 768; // Maximum number of object groups searched by Lists::sure(), which then takes less than 0.2 ms.
constexpr float SPARED = 3;       // Maximum error factor applied to shadows to stay within their triangle budget.
constexpr unsigned AIM = 6u << 20; // Triangle budget for the shadow pages of one turn.
// A turn is one use of the shared lists. The changed shadow pages take the first turns, a few pages each, and the
// camera view takes the last one, so the view and the shadow pages never compete for list space.
constexpr unsigned PICTURE = 0, SHADOWS = 1, TURNS = SHADOWS + 6;
using Counts = std::array<std::array<unsigned, BINS>, TURNS>; // GPU readback of one frame.
constexpr std::uint64_t PACE = 8ull << 20; // Maximum bytes of pages uploaded per frame.
constexpr unsigned ENTRIES = 1u << 16; // Objects with clusters. Further objects draw their discrete levels of detail.
constexpr unsigned JOINT_ROWS = 6;         // Rows in Bodies per joint.
constexpr unsigned MOST_JOINTS = 1u << 18; // Joints of all skinned meshes one view draws from clusters. 24 MB.

// Capacities of the GPU lists for a triangle count. A frame that needs more is drawn with a larger error.
struct Room {
    static constexpr unsigned MOST = 16u << 20, LEAST = 1u << 20;
    unsigned triangles, queue, groups, laterRecords, laterClusters;
    unsigned drawn; // Clusters. The index format has 25 bits for them.
    explicit Room(unsigned count = MOST)
        : triangles(count), queue(count / 32), groups(count / 32), laterRecords(count / 64), laterClusters(count / 64), drawn(count / 64) {}
    [[nodiscard]] unsigned items() const { return queue + groups + laterRecords + laterClusters; }
    [[nodiscard]] static constexpr unsigned counters() { return BINS + 2 * MOST_BINS; }
    [[nodiscard]] static constexpr unsigned arguments() { return DRAW_ARGS + 5 * 2 * MOST_BINS; }
};
constexpr float FILLED = .7f; // Fill level of a list above which a frame requests more capacity or a larger error.
// Fill level of the fullest list of a frame.
inline float share(std::span<const unsigned> last, const Room& room) {
    return (std::max)({float(last[TRIANGLES]) / float(room.triangles), float(last[DRAWN_TAIL]) / float(room.drawn),
                       float(last[QUEUE_TAIL]) / float(room.queue), float(last[GROUP_TAIL]) / float(room.groups)});
}
// Triangle budget of a turn. In a browser the lists are created after the shadow pages of the first frame are planned.
// They never hold less than LEAST, so that frame can assume this size.
inline unsigned aim(unsigned turn, const Room& room) { return turn >= SHADOWS ? std::clamp(room.triangles, Room::LEAST, AIM) : room.triangles; }
// Initial error factor of the camera turn, based on the last result `last`. `seeds` is the size of its first queue. A
// low estimate only costs time, because the turn restarts with a larger error when it overflows.
inline float coarser(std::span<const unsigned> last, const Room& room, std::size_t seeds) {
    const float used = std::bit_cast<float>(last[COARSER]);
    if (!(used > 1) || !last[SEEDS])
        return 1;
    if (used >= LAST) // At this error the fill level does not indicate which error would have sufficed.
        return 2 * (std::max)(1.f, std::bit_cast<float>(last[TRIED]));
    // Estimated fill level. Doubling the error roughly halves it.
    const float least = used * share(last, room) * (std::min)(1.f, float(seeds) / float(last[SEEDS])) / FILLED;
    // Keep an error that fits, unless there is clear headroom, so that it stays constant in a static scene.
    return least > .8f * used ? used : (std::max)(1.f, least);
}
// Capacity of the lists. Starts small and grows with the demand of the scene.
class Growth {
  public:
    unsigned most = Room::MOST; // Triangles. See Room.
    // Triangle capacity for a frame with `seeds` entries in its first queue, whose objects have `detail` triangles in
    // total. The first frame is estimated at up to three triangles per pixel, later frames are adjusted by saw().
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
    // Smallest capacity whose first queue holds `seeds`, limited to `most`.
    [[nodiscard]] unsigned least(std::size_t seeds) const {
        const auto one = std::uint64_t(Room::LEAST) / Room(Room::LEAST).queue; // Triangles per queue entry.
        if (seeds > most / one)
            return most;
        return unsigned((std::min)(std::bit_ceil((std::max)(seeds * one, std::uint64_t(Room::LEAST))), std::uint64_t(most)));
    }
    // Call after a turn has finished. A turn that needed a larger error grows sooner. A camera cut redraws every shadow
    // page at once, and this transient peak does not trigger growth.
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
    static constexpr unsigned PATIENCE = 8, HURRY = 4; // Consecutive finished frames.
    std::array<unsigned, TURNS> pressed{};
};
constexpr unsigned ITEM_BYTES = 16, DRAWN_BYTES = 48, ENTRY_BYTES = 32;

struct Entry {
    glm::uvec4 place{0}; // Instance, mesh, bits, vertex displacement bound as a float. For a skinned mesh, the first joint in Bodies is stored above the bits.
    glm::vec4 scale{0};  // Error scale in pixels and in shadow texels, object scale, and object scale of the last frame.
};
static_assert(sizeof(Entry) == ENTRY_BYTES);
enum EntryBits : unsigned { MIRRORED = 1, BOTH_SIDES = 2, WHOLE = 4, JOINT = 256 }; // WHOLE disables triangle culling within a cluster.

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
// Largest error in mesh units that a view allows for a bounding sphere. `scale` as in Entry. See `fits` in
// shaders/clusters.slang.
inline float allowed(const View& view, const glm::vec4& sphere, float scale) {
    const auto& m = view.vp;
    const float w = glm::dot(glm::vec4(m[0][3], m[1][3], m[2][3], m[3][3]), glm::vec4(glm::vec3(sphere), 1)), spread = view.depths.w * sphere.w;
    return (w - spread > 0 ? w - spread : w + spread < 0 ? -(w + spread) : 0) / (view.depths.z * scale);
}

struct Constants {
    glm::uvec4 sizes{0}, lists{0}, tree{0}, asks{0};
    glm::vec4 screen{0}; // Size in pixels or texels, 1 with reversed depth, 1 when the depth of the last frame is valid.
    std::array<glm::uvec4, MIPS> mips{};
    glm::mat4 before{1};
    std::array<View, VIEWS> views{};
};
static_assert(sizeof(Constants) == 49552);

// Maximum list usage of one object or of a whole turn.
struct Need {
    std::uint64_t triangles = 0, clusters = 0; // Drawn.
    std::uint64_t groups = 0, nodes = 0;       // Visited hierarchy records. Nodes have children.
    Need& operator+=(const Need& other) {
        triangles += other.triangles, clusters += other.clusters, groups += other.groups, nodes += other.nodes;
        return *this;
    }
    friend Need operator*(const Need& one, std::uint64_t count) { return {one.triangles * count, one.clusters * count, one.groups * count, one.nodes * count}; }
};
// True when `quarters` fourths of the lists hold `all` and a first queue of `seeds`. `triangles` is the budget of the
// turn.
inline bool holds(const Room& room, const Need& all, std::size_t seeds, unsigned quarters, unsigned triangles) {
    return 4 * all.triangles <= std::uint64_t(quarters) * triangles && 4 * all.clusters <= std::uint64_t(quarters) * room.drawn && all.clusters <= room.laterClusters &&
           seeds + all.nodes <= room.queue && all.groups <= room.groups && all.nodes + all.groups <= room.laterRecords;
}
// Upper bound of the list usage of a mesh as a function of the smallest error allowed by a view. Other parts of the
// mesh use coarser clusters.
class Needs {
  public:
    Needs() = default;
    explicit Needs(const render::clusters::Data& mesh) {
        namespace clusters = render::clusters;
        struct Step { // Change in the number of triangles and clusters at this error and position.
            std::array<float, 5> where;
            std::int64_t triangles, pieces;
        };
        std::vector<Step> steps;
        float least = 3e38f, last = 0;
        for (const auto& r : mesh.records) {
            if (r.error > 0 && r.error < 1e20f)
                least = (std::min)(least, r.error), last = (std::max)(last, r.error);
            for (std::uint32_t k = 0; r.group() && k < (r.count & ~clusters::GROUP); ++k) {
                // For a page that is not loaded, neither its size nor its finer clusters are known.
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
        // From coarse to fine. A coarser cluster group can have more triangles than the finer group it replaces. A view
        // that uses it only there needs the difference in addition.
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
        // The lists hold 32 triangles and half a cluster per entry of the first queue. See Room.
        const auto& end = simplest();
        places = (std::max)({1.f, float(end.triangles) / 96, float(end.clusters) * 2 / 3, float(end.nodes + end.groups) / 2});
        // Bounding sphere of all positions at which the error is evaluated.
        const auto roots = std::span(mesh.records).first((std::min)(std::size_t(mesh.head.roots), mesh.records.size()));
        for (const auto& r : roots)
            sphere += glm::vec4(glm::vec3(r.sphere), 0) / float(roots.size());
        for (const auto& r : roots)
            sphere.w = (std::max)(sphere.w, glm::distance(glm::vec3(sphere), glm::vec3(r.sphere)) + r.sphere.w);
    }
    // `error` in mesh units.
    [[nodiscard]] const Need& most(float error) const {
        const auto k = step(error);
        return of[error > 0 && k >= first ? (std::min)(std::size_t(k - first) + 1, of.size() - 1) : 0];
    }
    // The coarsest level.
    [[nodiscard]] const Need& simplest() const { return of.back(); }
    // Error factors from 1 on, four per doubling.
    static float quarters(unsigned k) { return std::array{1.f, 1.18920712f, 1.41421356f, 1.68179283f}[k % 4] * float(1ull << (k / 4)); }
    // Errors with equal keys have the same Need for every mesh, also after multiplication with quarters().
    static unsigned alike(float error) {
        const auto at = step(error);
        unsigned out = at;
        for (unsigned k = 1; k < 4; ++k)
            out = out << 3 | (step(error * quarters(k)) - at);
        return out;
    }
    glm::vec4 sphere{0};
    // Claim of the mesh on the first queue. When the claims of a view sum to at most a quarter of that queue, three
    // quarters of the lists hold the coarsest level of all its objects.
    float places = 1;

  private:
    // Four steps per doubling. Entry 0 of `of` is for zero error.
    static unsigned step(float error) { return std::bit_cast<unsigned>(error) >> 21; }
    [[nodiscard]] float at(std::size_t k) const { return k ? std::bit_cast<float>(unsigned(first + k - 1) << 21) : 0; }
    unsigned first = 0;
    std::vector<Need> of = std::vector<Need>(1);
};

// Sorted free-list allocator.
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

// Result of a memory request. later: the result is not available yet.
enum class Fit { yes, later, no };
constexpr const char* COMING = "The clusters are not in GPU memory yet";
constexpr const char* SHORT = "The GPU has too little free memory for clusters";

// GPU residency of the cluster meshes. `tree` holds the entries of the frame with the joint matrices, the meshes, their
// records, the page table into `pool`, and the joints of each record. Both buffers grow with the meshes, and the tree
// also with the joints in view. When treeBytes() grows, the whole tree is uploaded again. When poolBytes() grows, the
// device preserves the contents of the pool.
//
// A resident mesh always has the pages of its coarsest level. The remaining pages are uploaded at once while all of them
// fit the pool. Otherwise the GPU reports the requested pages each frame and the most useful ones stay resident.
class Store {
  public:
    struct Copy {
        bool pool;             // Otherwise into the tree.
        std::uint64_t to;      // Byte offset.
        std::vector<unsigned> own;
        std::span<const std::byte> bytes; // Points into `own`, or into a mesh that `keeps` holds alive.
        std::shared_ptr<const render::clusters::Data> keeps;
        unsigned mesh = NONE, page = NONE; // Index in the page table.
    };
    // Creates a larger pool. Returns false when the device has too little memory.
    using Makes = std::function<bool(std::uint64_t poolBytes)>;
    // For devices with asynchronous allocation: requests new sizes and returns Fit::yes once both are available. Until
    // then nothing grows, pending meshes wait for the next follow(), and resident data stays in use.
    std::function<Fit(std::uint64_t treeBytes, std::uint64_t poolBytes)> fits;
    Store() = default;
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;
    ~Store() {
        for (const auto i : reads)
            (void)unread(i);
    }
    // `poolBytes` is the upper limit of the pool size.
    Store(std::uint64_t poolBytes, unsigned entries) : entryCount(entries) {
        most.words = unsigned((std::min)(poolBytes / 4, std::uint64_t(NONE - 1)));
        most.meshes = 1u << 16;
        most.records = (std::max)(8192u, most.words >> 8);
        most.pages = (std::max)(4096u, most.words >> 10);
        most.names = most.records * 4;
    }

    [[nodiscard]] unsigned meshBase() const { return entryCount * 2 + size.joints * JOINT_ROWS; } // In units of uvec4.
    [[nodiscard]] unsigned recordBase() const { return meshBase() + size.meshes * 3; }
    [[nodiscard]] unsigned pageBase() const { return recordBase() + size.records * 3; }
    [[nodiscard]] unsigned nameBase() const { return pageBase() + (size.pages + 3) / 4; }
    [[nodiscard]] std::uint64_t treeBytes() const { return treeBytes(size); }
    [[nodiscard]] std::uint64_t poolBytes() const { return 4ull * size.words; }
    [[nodiscard]] std::uint64_t mostBytes() const { return 4ull * most.words; }
    [[nodiscard]] std::uint64_t used() const { return 4ull * usedWords; }
    [[nodiscard]] unsigned entries() const { return entryCount; }
    [[nodiscard]] unsigned missing() const { return absent; } // Meshes without space.
    [[nodiscard]] unsigned coming() const { return expected; } // Meshes waiting for the result of `fits`.
    [[nodiscard]] unsigned changes() const { return edits; }   // Number of added and removed meshes, as a revision counter.
    [[nodiscard]] Fit answer() const { return told; }          // Last result of `fits` in follow(), hold() or turn().
    // True when pages are streamed, the size of the page table, and the number of requested pages that are not
    // resident. Each view keeps the requests of its last readback until the next one.
    [[nodiscard]] bool streams() const { return scarce; }
    [[nodiscard]] unsigned pageCount() const { return size.pages; }
    [[nodiscard]] std::uint64_t askBytes() const { return scarce ? 4ull * size.pages : 0; }
    [[nodiscard]] std::uint64_t mostAskBytes() const { return 4ull * most.pages; } // For a pool of maximum size.
    // Before the first readback every missing page counts.
    [[nodiscard]] unsigned waiting() const {
        return looked && !clock ? unsigned(std::ranges::count_if(pages, [](const Page& p) { return p.mesh != NONE && p.at == NONE; })) : lacking;
    }
    // Call when a frame that reports page requests was submitted.
    void looks() { looked = true; }
    // Requested pages that could not be read, and the last error.
    [[nodiscard]] unsigned failed() const { return broken; }
    [[nodiscard]] const std::string& error() const { return trouble; }
    // Counter of pages uploaded after their mesh, and whether none has arrived for several frames.
    [[nodiscard]] std::uint64_t arrivals() const { return arrived; }
    [[nodiscard]] std::uint64_t arrival(unsigned mesh) const { return has(mesh) ? slots[mesh].arrival : 0; }
    void trackTiles() { tiles = true; }
    [[nodiscard]] bool quiet() const { return lastArrival + 4 < clock && reads.empty(); }
    // True when every mesh is skinned.
    [[nodiscard]] bool bodiesAlone() const { return bodies; }
    // A skinned mesh draws its discrete levels of detail until all its pages are uploaded. settled: all are uploaded.
    // owes: uploads are waiting for turn(). Pages of other meshes and requested pages are uploaded at once.
    [[nodiscard]] bool settled(std::uint32_t mesh) const { return !slots[mesh].owed; }
    [[nodiscard]] bool owes() const { return !later.empty() || (tiles && !reads.empty()); }
    // Reserves space for the matrices of `joints` joints, up to MOST_JOINTS. Call before a frame begins.
    [[nodiscard]] unsigned joints() const { return size.joints; }
    void hold(std::size_t joints) {
        auto wanted = size;
        wanted.joints = unsigned((std::min)(joints, std::size_t(MOST_JOINTS)));
        told = Fit::yes;
        (void)grow(wanted);
    }

    // Synchronizes residency with the meshes of the scene.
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
        // Without confirmed memory a new mesh is added completely or not at all. A partially resident mesh would show
        // coarse clusters, which look worse than its discrete levels of detail.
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
        if (!scarce) // Also retries pages that had no space before.
            for (unsigned i = 0, last = NONE; i < pages.size(); ++i)
                if (pages[i].mesh != NONE && pages[i].at == NONE && (told == Fit::later || !bring(i))) {
                    scarce = true;
                    expected += told == Fit::later && std::exchange(last, pages[i].mesh) != pages[i].mesh;
                }
    }
    // Page requests read back from a finished frame, one value per page of the table. 0 means not requested, larger
    // values mean a larger error without the page. See `ask` in shaders/clusters.slang.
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
    // Call once per frame. Uploads requested pages, up to `bytes` plus the remainder of the last page, and up to `bytes` of
    // deferred pages, then writes the changed page table entries into `copies`.
    //
    // poolBytes() may grow here. A device whose pool allocation can fail passes `makes`, which is called before anything is
    // placed in the new range. When it returns false, pages stay out as with a full pool.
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
            // By descending error.
            order(asks, [&](unsigned i) { return ~std::uint64_t(pages[i].want); }, false);
            asks.erase(std::ranges::unique(asks).begin(), asks.end());
            leaving.clear();
            for (unsigned i = 0; i < pages.size(); ++i)
                if (pages[i].at != NONE && !pages[i].pinned)
                    leaving.push_back(i);
            // Eviction order: pages not requested recently, oldest first, then by ascending error.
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
            if (refused) // Lower-priority reads would block the queue for more important pages.
                std::erase_if(reads, [&](unsigned i) { return pages[i].want < refused && unread(i); });
        }
        count();
        writeTable();
    }
    [[nodiscard]] bool has(std::uint32_t mesh) const { return mesh < slots.size() && slots[mesh].there; }
    [[nodiscard]] const render::clusters::Data& data(std::uint32_t mesh) const { return *slots[mesh].data; }
    [[nodiscard]] const Needs& needs(std::uint32_t mesh) const { return slots[mesh].needs; }
    [[nodiscard]] unsigned firstRecord(std::uint32_t mesh) const { return slots[mesh].record; }
    // Estimated triangle count from the average size of a mesh with all its levels.
    [[nodiscard]] std::uint64_t triangles(std::uint32_t mesh) const { return slots[mesh].words / 7; }
    std::vector<Copy> copies;

  private:
    struct Slot {
        std::shared_ptr<const render::clusters::Data> data;
        render::clusters::Coarser coarser;
        bool there = false;
        unsigned record = 0, page = 0, name = 0;
        unsigned owed = 0;       // Number of its pages in `later`.
        std::uint64_t words = 0; // Size of all its pages.
        Needs needs;
        std::uint64_t arrival = 0;
    };
    struct Page { // Entry of the page table.
        unsigned mesh = NONE, number = 0;
        unsigned at = NONE;     // Offset in the pool.
        unsigned finer = 0;     // Resident pages that depend on this one.
        unsigned want = 0;
        bool pinned = false, changed = false, counted = false;
        std::uint64_t seen = 0; // Clock value of the last request.
        // For a page that is read from a file. `read` holds the data until the page has space in the pool.
        bool reading = false;
        unsigned fails = 0;
        std::uint64_t again = 0; // Clock value of the next retry.
        std::vector<unsigned> read;
    };
    enum class Got { yes, later, full };
    struct Size {
        unsigned words = 0, meshes = 0, records = 0, pages = 0;
        unsigned names = 0;  // Words for the joint lists of skinned records.
        unsigned joints = 0; // Joint capacity per frame.
        bool operator==(const Size&) const = default;
    };
    static constexpr std::uint64_t IDLE = 60; // Frames without a request after which a page can be replaced by any other.
    static constexpr unsigned READS = 64;     // Maximum pages in flight or waiting for space, at most 8 MiB.
    // The joint count followed by the joint lists of the records, rounded up to 16 bytes.
    [[nodiscard]] static unsigned nameCount(const render::clusters::Data& data) { return data.body ? (unsigned(data.joints.size()) + 4) & ~3u : 0; }
    [[nodiscard]] bool idle(unsigned i) const { return pages[i].seen + IDLE < clock; }
    // Sorts by rank, then by index, descending with `down`. A single sort instantiation reduces the size of the browser
    // build.
    void order(std::vector<unsigned>& list, const auto& rank, bool down) {
        ranked.clear();
        for (const auto i : list)
            ranked.emplace_back(rank(i), down ? ~i : i);
        std::ranges::sort(ranked);
        for (std::size_t k = 0; k < list.size(); ++k)
            list[k] = down ? ~ranked[k].second : ranked[k].second;
    }

    // Grows by at least half, so that incremental loading does not reallocate every time.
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
    // Grows the buffers toward `wanted` within their limits. Returns true when anything grew.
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
            // Pending copies would keep the removed mesh in memory until the next frame with clusters.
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
    // Allocates the tree range of a mesh and uploads its permanently resident pages.
    bool place(unsigned mesh) {
        auto& slot = slots[mesh];
        const auto records = unsigned(slot.data->records.size()), count = slot.data->head.pages;
        const auto take = [&](Places& from, unsigned many, unsigned Size::*what) {
            auto first = from.take(many);
            if (auto wanted = size; !first) { // The free space can be fragmented.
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
    // Uploads a page after the coarser pages it depends on. Reads of all of them start together.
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
    // True when the data of a page is in memory. Otherwise starts a read, unless more important pages had no space in
    // the last turn.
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
        case render::clusters::Source::State::none: break; // Consumed by another device.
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
    // Discards data read for requests that are no longer current.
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
        if (!at && told == Fit::later) // The pool is about to grow, so nothing is evicted.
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
            const bool waits = slot.data->body && !scarce; // Not requested by a view, so the upload can be deferred.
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
    // Evicts the page with the smallest error when the new one is at least 1.5 times as important. This hysteresis
    // prevents two pages from replacing each other repeatedly.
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
    // Counts the pages the views still need. Requests of views that stopped drawing expire.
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
    // Uploads the tree range of a mesh, without the page table.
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
        // Child indices are relative to the first record of the mesh, so the records are copied unchanged.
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
    unsigned refused = 0, ceiling = 0; // Want of the first page without space, in this turn and the last.
    Fit told = Fit::yes;
    std::string trouble;
    bool scarce = false, looked = false;
    std::size_t followed = 0;
    bool tiles = false;
    std::uint64_t clock = 0, arrived = 0, lastArrival = 0; // clock counts readbacks with page requests.
    std::vector<Copy> later; // Pages of skinned meshes deferred to turn().
    Places freeWords, freeRecords, freePages, freeNames;
    std::vector<Slot> slots;
    std::vector<Page> pages;
    std::vector<unsigned> asks, leaving; // Page table indices. `leaving` is in eviction order.
    std::vector<std::vector<unsigned>> lacks; // Per view: pages requested by its last readback that are not resident.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> ranked;
    std::vector<unsigned> reads;         // Page table indices of pages in flight or waiting for space.
    std::size_t next = 0;                // Position in `leaving`.
    bool bodies = true;                  // See bodiesAlone().
};

// Error factor for shadows relative to the camera view. Shadow outlines tolerate a larger error than shading. Skinned
// meshes use a smaller one, because a simplified caster that extends beyond its surface causes self-shadowing.
constexpr float SHADOW = 2, BODY_SHADOW = .5f;

// Cluster settings of a draw, collected by the Pipeline with its other settings.
struct Choice {
    std::uint32_t mesh = NONE;
    float pixels = 1, texels = 1; // Maximum error on screen and in a shadow page, in pixels and texels.
    float reach = 0;              // Maximum vertex displacement by the shader in mesh units.
    bool joints = false;          // DrawStyle::joints provides its matrices.
    const char* refused = nullptr; // Why the draw uses its triangles although it has clusters. `mesh` is NONE in that case.
    bool operator==(const Choice&) const = default;
};

// Decides whether the skinned meshes of a view are drawn from clusters. Culling has a fixed cost per view, so discrete
// levels of detail are faster at low triangle counts. When static meshes of the view use clusters, this cost is already
// paid.
class Worth {
  public:
    // from: triangle count of the discrete levels in view at which clusters are enabled. hold: frames below 70 % of it
    // after which they are disabled. Modified only by tests. The defaults are measured on one GPU, as described in
    // docs/engineering/virtual-characters.md.
#ifdef __EMSCRIPTEN__
    static inline std::uint64_t from = 350'000;
#else
    static inline std::uint64_t from = 450'000;
#endif
    static inline unsigned hold = 60;
    // True when the last frame of the view stored the joint matrices. The first frame with clusters needs them for
    // motion vectors, so the discrete levels are drawn for one more frame.
    bool posed = false;
    bool hurries = false; // A camera cut happened while the skinned meshes wait for their first clusters.
    // Call once per frame. `must` is true where clusters are drawn anyway, and for a streamed skinned mesh, whose pages
    // are only loaded on request and would first appear coarse after a later switch.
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

// True when a scene uses clusters from its first frame. Skinned meshes alone wait for a view with enough triangles.
[[nodiscard]] inline bool stands(const render::clusters::Set& set) {
    return std::ranges::any_of(set.meshes, [](const auto& mesh) { return mesh && !mesh->body; });
}
// Estimates the first queue size and the total triangle count of a scene, for a device that allocates its lists before
// the first frame. See Needs::places. The objects with clusters are known only per frame, since a Stage sets
// DrawStyle::clusters and leaves Set::draws empty. Draws are therefore matched to the meshes by triangle count.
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

// Joint matrices of the skinned meshes one view draws from clusters, for this frame and for the last drawn one. Stored
// after the entries in `tree`.
class Bodies {
  public:
    static constexpr unsigned ROWS = JOINT_ROWS; // Three rows for the current and three for the previous matrix. Each holds a column and a translation component.
    std::vector<glm::vec4> rows;
    // Call before the first skinned mesh of a frame. `draws` is the draw count of the scene, `joints` the joint
    // capacity.
    void begin(std::size_t draws, std::size_t joints) {
        rows.clear();
        places.clear();
        most = joints;
        now.assign(draws, {});
        if (before.size() < draws) // A frame can begin twice, the first time without draws.
            before.resize(draws);
    }
    // Returns the first joint of a draw with these matrices, or nothing without space. Draws that pass the same array
    // share it. `fresh` draws have no previous pose, so their joints have no motion.
    [[nodiscard]] std::optional<unsigned> add(unsigned draw, std::span<const glm::mat4> joints, bool fresh) {
        const auto old = before[draw];
        const bool known = !fresh && old.count == joints.size();
        // Draws of one skinned mesh are usually consecutive, so the search starts at the end.
        const auto same = std::ranges::find_if(places.rbegin(), places.rend(), [&](const Place& p) { return p.from == joints.data() && p.count == joints.size() && p.fresh == fresh; });
        if (same != places.rend()) {
            if (known && !std::exchange(same->known, true)) // The earlier draws with this array were not visible in the last frame.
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
    // Call after the frame was submitted. Otherwise the next frame computes motion relative to the previous submitted
    // one.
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
        bool fresh, known; // known: the rows hold a previous pose.
    };
    std::vector<Place> places;
    std::vector<Range> now, before; // By draw. Empty for a draw without matrices.
    std::vector<glm::vec4> last;
    std::size_t most = 0;
};

// Decides whether a view runs the second occlusion round. Without it the first round draws everything in the frustum.
// The image is the same, and in a browser one round is faster when little is occluded. Direct3D 12 always runs both,
// because an additional pass is cheap there.
class Second {
  public:
    // least: occluded clusters per pixel at which a second round pays off. rest: frames between trial rounds of a view
    // below that. Modified only by tests.
    static inline float least = 1 / 1024.f;
    static inline unsigned rest = 16;
    static inline unsigned skipped = 0; // Skipped rounds of all views, for tests.
    // Call once per frame. The first of two consecutive rounds only provides the depth for the other. `streams` as
    // Store::streams(): without occlusion culling a frame also requests hidden pages, which would displace visible ones
    // from a full pool.
    [[nodiscard]] bool looks(bool streams) {
        rested = streams || held >= least ? 0 : (rested + 1) % rest;
        skipped += rested > 1;
        if (rested < 2)
            plain = passes;
        return rested < 2;
    }
    // Call before looks() with the number of visible triangles without clusters. A second round also draws a depth
    // prepass for them, which reduces overdraw. When their number has grown enough since the last round, this frame
    // runs one.
    void sees(std::uint64_t triangles, std::uint64_t pixels) {
        passes = float(triangles);
        if (passes - plain >= least * EACH * float(pixels))
            held = 3e38f;
    }
    // Results of a frame with occlusion culling. They can arrive after a camera cut, so `of` is the cuts() value of
    // their frame.
    void saw(std::span<const unsigned> last, std::uint64_t pixels, unsigned of) {
        if (of != cut)
            return;
        const float back = float(last[LATER_CLUSTERS]) + float(GROUP) * float(last[LATER_RECORDS]), shown = float(last[DRAWN_TAIL] - last[DRAWN_FROM]);
        held = (back - shown) / float(pixels);
        drawn = float(last[DRAWN_TAIL]);
    }
    // Results of a frame without occlusion culling. When it drew clearly more than the last frame with culling, for
    // example after a fast turn, the next round runs immediately.
    void drew(std::span<const unsigned> last, std::uint64_t pixels, unsigned of) {
        if (of == cut && float(last[DRAWN_TAIL]) - drawn >= least * float(pixels))
            held = 3e38f;
    }
    // Call after a camera cut, which invalidates the previous results.
    void forget() { held = 3e38f, ++cut; }
    [[nodiscard]] unsigned cuts() const { return cut; }

  private:
    static constexpr unsigned GROUP = 8; // Estimated number of drawn clusters per group.
    static constexpr float EACH = 100;   // Estimated triangles per cluster.
    float held = 3e38f; // Occluded clusters per pixel in the last round. The initial value forces a round.
    float drawn = 0; // Clusters drawn in the last round.
    float plain = 0, passes = 0; // Triangles without clusters, in the last round and in this frame.
    unsigned rested = 0, cut = 0;
};

class Lists;
// The view being drawn, and the draws in it that represent a bin.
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

// Error factors at which the camera turn is guaranteed to fit its lists, independent of occlusion. The last try of a
// round uses them, so no object is ever omitted. The first round may use three quarters of the lists, and the second
// may have to draw everything again in the last quarter. LAST when no smaller factor is guaranteed, as for a camera
// inside a large mesh.
struct Sure {
    float first = 0, second = 0;
};
// Initial error factor of a turn and its maximum number of restarts.
struct Plan {
    float error = 1;
    unsigned tries = 0;
    Sure sure;
    unsigned triangles = 0; // Nonzero when the second round is guaranteed to fit only after the lists grow to this size. See Room.
};

// Cluster draws of one frame. Draws with clusters are removed from the draw lists of the frame. One draw per bin
// remains and represents the others: the device draws it with the triangles the GPU collected for the whole bin.
class Lists {
  public:
    static constexpr unsigned CAMERA = 0;
    std::vector<Entry> entries;
    Bodies bodies;
    struct Bin {
        unsigned draw; // Representative draw of the bin.
    };
    // Input of one turn.
    struct Part {
        std::vector<glm::uvec4> seeds; // The first queue: entry, view and bin, first record, records.
        std::vector<Bin> bins;
        unsigned steps = 0;  // Depth of the deepest hierarchy.
        unsigned views = 0;  // One past the last view it reads.
        float error = 1;     // Initial error factor for shadows. See coarser() for the camera view.
        bool hides = false;  // Contains objects that can be occluded. Skinned meshes are not tested.
        bool fine = false;   // For shadows: contains an object with a smaller error than the default.
        float places = 0;    // For the camera view: see Needs::places.
        [[nodiscard]] bool active() const { return !seeds.empty(); }
        // Requested size of the first queue. See Growth.
        [[nodiscard]] std::size_t wants() const { return (std::max)(seeds.size(), std::size_t(std::ceil(places))); }
    };
    std::array<Part, TURNS> parts;
    unsigned serial = 0; // See PageWatch.
    std::uint64_t detail = 0; // Estimated triangles of all entries.
    unsigned crowded = 0; // Draws in the camera view that keep their triangles because the lists are full.
    bool casts = false; // Shadow pages also draw skinned meshes with matrices from clusters.
    float side = 1; // Side length of a shadow page in texels.
    std::vector<render::shadows::Update> changes; // The shadow pages with their reduced draw lists.
    // View index: the camera, then two per changed page, for static and for moving casters.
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
    // Number of turns in this frame including the camera turn, and the shadow pages of one turn.
    [[nodiscard]] unsigned turns() const { return SHADOWS + unsigned(firsts.size()); }
    [[nodiscard]] std::span<const render::shadows::Update> changed(unsigned turn) const {
        const auto from = firsts.at(turn - SHADOWS), to = turn - SHADOWS + 1 < firsts.size() ? firsts[turn - SHADOWS + 1] : changes.size();
        return std::span(changes).subspan(from, to - from);
    }
    // Call before the views of a changed page with its expected triangle count and, where known, its initial error. The
    // pages of a turn share its budget and its error, so a page with a large initial error gets its own turn while one
    // is available.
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
    // Number of draws in a page that can use clusters, and their estimated triangles. Excludes skinned meshes whose
    // shadows use their triangles.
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

    // Triangles of the camera's `draws` that are not drawn from clusters. Representative draws are not counted.
    [[nodiscard]] std::uint64_t plain(std::span<const render::Draw> draws, std::span<const unsigned> ids) const {
        std::uint64_t sum = 0;
        for (const auto id : ids)
            sum += draws[id].indexCount / 3;
        for (const auto& bin : of(CAMERA))
            sum -= (std::min)(sum, std::uint64_t(draws[bin.draw].indexCount / 3)); // Saturates when a representative is not in `ids`.
        return sum;
    }

    // Call before the first view of a frame. `joints` is the joint capacity. See Store::hold.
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
    // Adds the next view: the camera first, then two per shadow page. `ids` keeps the draws without clusters and one
    // representative per bin. `kind` returns a value below KINDS. Draws of one material and kind share all device
    // state. A skinned mesh needs pose() first, and without `casts` it keeps its triangles in the shadow pages.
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
                // The camera view accepts only as many objects as fit at their coarsest level, so none of them is
                // omitted.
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
    // Initial counter values of a turn. After a `cut` there is no occlusion, so the usage of this turn is not used to
    // predict the next one.
    void start(std::vector<unsigned>& counters, unsigned turn, float error, bool cut) const {
        const auto& part = parts[turn];
        counters.assign(Lists::counters(part), 0);
        counters[QUEUE_TAIL] = counters[QUEUE_BASE] = unsigned(part.seeds.size());
        counters[SEEDS] = cut ? 0 : unsigned(part.seeds.size());
        counters[COARSER] = std::bit_cast<unsigned>(error);
        counters[SERIAL] = serial;
    }
    // Maximum number of restarts of a turn with a larger error. Zero when the lists hold anything its objects can need
    // in these views, because unused restarts also cost GPU time. Shadows with a finer error get one more, since their
    // finest clusters stay selected while the error grows. The camera turn also gets one more, which is guaranteed to
    // fit.
    [[nodiscard]] unsigned tries(unsigned turn, const Store& store, const Room& room, std::span<const View> views) const {
        const auto& part = parts[turn];
        Need all;
        for (const auto& seed : part.seeds) {
            const auto& one = entries[seed.x];
            const auto view = seed.y >> 16;
            // Joint transforms can stretch a mesh, so its full detail is assumed.
            const float error = store.data(one.place.y).body ? 0 : .99f * allowed(views[view], spheres[seed.x], view == CAMERA ? one.scale.x : one.scale.y);
            all += store.needs(one.place.y).most(error);
            // The first camera round leaves a quarter of the lists for the second.
            if (!holds(room, all, part.seeds.size(), turn == PICTURE ? 3 : 4, aim(turn, room)))
                return RETRIES + (part.fine || turn == PICTURE);
        }
        return 0;
    }
    // Initial state of a turn, based on the last result `last`.
    [[nodiscard]] Plan plan(unsigned turn, const Store& store, const Room& room, std::span<const View> views, std::span<const unsigned> last) const {
        const auto& part = parts[turn];
        Plan out{part.error, tries(turn, store, room, views), {}, 0};
        if (turn != PICTURE)
            return out;
        out.error = coarser(last, room, part.seeds.size());
        if (!out.tries)
            return out;
        out.sure = sure(store, room, views);
        if (out.sure.second == LAST) { // The second round may fall back to the coarsest level of everything, which must fit a quarter of the lists.
            Need simplest;
            for (const auto& one : groups)
                simplest += one.needs->simplest() * one.count;
            for (std::size_t i = groups.empty() ? 0 : part.seeds.size(); i < part.seeds.size(); ++i)
                simplest += store.needs(entries[part.seeds[i].x].place.y).simplest();
            for (auto longer = room.triangles; longer < Room::MOST && !holds(Room(longer), simplest, part.seeds.size(), 1, longer); out.triangles = longer)
                longer = (std::min)(2 * longer, Room::MOST);
        }
        if (out.error >= out.sure.first) // No overflow is possible.
            out.error = out.sure.first, out.tries = 0, out.sure = {};
        return out;
    }
    [[nodiscard]] Sure sure(const Store& store, const Room& room, std::span<const View> views) const {
        const auto& seeds = parts[PICTURE].seeds;
        // Objects of one mesh with the same Need at every tested error are grouped, so a crowd is evaluated once.
        groups.clear();
        slots.assign(std::bit_ceil(2 * seeds.size()), 0);
        for (const auto& seed : seeds) {
            const auto& one = entries[seed.x];
            const auto mesh = one.place.y;
            // Joint transforms can stretch a mesh, so its full detail is assumed.
            const float error = store.data(mesh).body ? 0 : .99f * allowed(views[CAMERA], spheres[seed.x], one.scale.x);
            const auto key = std::uint64_t(mesh) << 32 | Needs::alike(error);
            for (auto at = key * 0x9e3779b97f4a7c15 >> 32;; ++at) {
                auto& place = slots[at & (slots.size() - 1)];
                if (!place) {
                    if (groups.size() == MOST_ALIKE) { // Bounds the CPU cost per frame.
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
    // Fills in the shader constants except the views and the depth pyramid. `screen` and `sure` belong to the camera
    // turn.
    void describe(Constants& out, unsigned turn, const Store& store, const Room& room, glm::vec4 screen, unsigned samples, Sure sure = {}) const {
        const auto& part = parts[turn];
        out.sizes = {unsigned(part.bins.size()), room.triangles, room.drawn, turn == PICTURE ? samples : 1};
        out.lists = {room.queue, room.queue + room.groups, room.queue + room.groups + room.laterRecords, room.items()};
        out.tree = {store.meshBase(), store.recordBase(), store.pageBase(), aim(turn, room)};
        if (turn != PICTURE)
            sure = {};
        out.asks = {store.streams() ? Room::counters() : 0, 2 * unsigned(entries.size()), std::bit_cast<unsigned>(sure.first), std::bit_cast<unsigned>(sure.second)};
        out.screen = turn == PICTURE ? screen : glm::vec4(side, side, 1, -1); // Shadows use one round.
    }

    // Assigns joint matrices to a draw before the camera view. Returns why its triangles are drawn instead, or null.
    const char* pose(const Store& store, unsigned id, const Choice& choice, std::span<const glm::mat4> joints, bool fresh) {
        const auto body = store.data(choice.mesh).body;
        if (!body)
            return "Its clusters have no joint data";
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
    // Draws the mesh from its triangles after all. Its matrices are kept as the previous pose of the next frame.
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
    std::vector<glm::vec4> spheres; // World-space bounding sphere of each entry.
    // Scratch memory of sure(): objects with the same Need, and the error the camera allows for them.
    struct Alike {
        std::uint64_t key;
        const Needs* needs;
        float error;
        unsigned count;
    };
    mutable std::vector<Alike> groups;
    mutable std::vector<unsigned> slots; // Hash table from key to group index plus one.
    struct Place { // Bin range of a view.
        unsigned turn = 0, first = 0, count = 0;
    };
    std::vector<Place> places;
    std::vector<std::size_t> firsts; // First page of each turn.
    float expected = 0;              // Triangles in the current turn.
    bool alone = false;              // The page of the current turn has a large initial error and does not share it.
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

// Tracks the quality of cached shadow pages. A page drawn with a larger error than requested, because its turn exceeded
// the budget, is redrawn when there is capacity. A page that used coarser clusters because pages were missing is
// redrawn after they arrive. The measured triangle count determines how many pages share a turn.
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
    // Triangles of a page at full detail, or `guess` for one that was never drawn.
    [[nodiscard]] float expects(unsigned slot, float guess) const { return slot < pages.size() && pages[slot].seen ? pages[slot].full : guess; }
    // Initial error factor for the page Update::key. A page that did not fit continues from its last factor.
    [[nodiscard]] float begins(unsigned slot, std::uint64_t key) const { return slot < pages.size() && pages[slot].key == key ? pages[slot].from : 1; }
    // The displayed error factor, and whether parts of the shadow are still missing.
    [[nodiscard]] float error(unsigned slot) const { return slot < pages.size() ? pages[slot].error : 1; }
    [[nodiscard]] bool torn(unsigned slot) const { return slot < pages.size() && pages[slot].torn; }
    static constexpr float LIMIT = 1 << 16; // Upper bound of the initial error factor. Every mesh reaches its coarsest level well below it.
    // Call when the next frame draws these pages with the clusters of Store::arrivals(). Returns the frame serial,
    // which is read back in SERIAL.
    unsigned drew(const Lists& lists, std::uint64_t arrivals = 0) {
        if (frames.size() == KEPT) { // The readback was lost, so the quality of its pages is unknown.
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
                if (page.key != change.key) // The slot holds a different page now.
                    page.key = change.key, page.from = 1, page.torn = false;
                if (!page.asked)
                    page.tries = 0; // The content of the page changed.
                page.asked = false;
            }
        }
        return serial;
    }
    // Evaluates the counters of every frame finished since the last call. `aim` is the triangle budget of a turn.
    // Returns the pages to redraw now. `quiet` is true when no more clusters are arriving.
    std::span<const unsigned> again(std::span<const Counts> finished, unsigned aim, std::uint64_t arrivals = 0,
                                    bool quiet = true, const Store* store = nullptr) {
        out.clear();
        const float all = FILLED * float(aim);
        float left = all;
        bool told = std::exchange(lost, false);
        for (const auto& last : finished)
            told |= learn(last, left = all, .25f * float(aim));
        if (aimed && aim > aimed) // The budget has grown.
            for (auto& page : pages)
                page.from = (std::max)(1.f, page.from * float(aimed) / float(aim));
        aimed = aim;
        if (!told && !store)
            return out;
        const bool calm = left > .5f * all;
        for (unsigned slot = 0; slot < pages.size() && out.size() < MOST; ++slot) {
            auto& page = pages[slot];
            // Redraw only for a clear improvement.
            const float need = (std::min)(page.full, float(aim)), next = (std::max)({1.f, page.full / float(aim), page.from});
            // An incomplete page is redrawn until it is complete. If LIMIT does not suffice, it is retried every REST
            // frames.
            const bool better = page.torn ? (std::min)(page.from, page.error) < LIMIT || serial - page.drawn >= REST
                                          : page.error > (next > 1 ? 1.3f * next : 1) && page.tries < TRIES_EACH;
            const auto came = [&](unsigned mesh) { return store->arrival(mesh) > page.arrivals; };
            const bool finer = page.lacked && arrivals != page.arrivals &&
                (store && page.tracked ? std::ranges::any_of(page.meshes, came) || std::ranges::any_of(page.movers, came)
                                       : quiet || serial - page.drawn >= PATIENCE);
            if (!((told && better) || finer) || page.asked || (pending(slot) && !(finer && store && page.tracked)))
                continue;
            if (need > left && !(calm && out.empty())) // A page above the budget gets its own turn.
                continue;
            left -= need;
            page.asked = true;
            page.tries += better && !page.torn;
            out.push_back(slot);
        }
        return out;
    }
    // Number of pages displayed with a larger error than requested.
    [[nodiscard]] std::size_t waiting() const { return std::size_t(std::ranges::count_if(pages, [](const Page& page) { return page.error > 1; })); }

  private:
    static constexpr unsigned MOST = 16, TRIES_EACH = 8, KEPT = 16;
    static constexpr unsigned PATIENCE = 30; // Frames a page waits while clusters keep arriving.
    static constexpr unsigned REST = 300;    // Frames between retries of a page that does not fit at any error.
    struct Frame {
        unsigned serial;
        std::uint64_t arrivals;
        std::vector<std::vector<std::pair<unsigned, std::uint64_t>>> turns; // Slots with the key of their page.
    };
    struct Page {
        float error = 1, full = 0;
        float from = 1; // Initial error factor, see begins().
        std::uint64_t key = 0;
        unsigned tries = 0;
        bool seen = false, asked = false, lacked = false, torn = false;
        unsigned drawn = 0; // Serial of the frame that drew it.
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
                // Doubling the error roughly halves the triangle count. A page well below the budget lowers its error
                // in steps that aim at half of the budget. The last step to full detail then fits as well.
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
    // True when the page was redrawn and its result has not been read back yet.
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
    std::vector<Page> pages; // Indexed by slot.
    std::vector<unsigned> out;
    unsigned serial = 0, aimed = 0; // aimed: budget used in the last call.
    bool lost = false;
};
} // namespace raysynapse::gpu::clusters
