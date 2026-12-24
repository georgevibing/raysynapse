#pragma once
// Quality::virtualGeometry, the part both backends share: which meshes are on the graphics card, and the
// lists of one frame. shaders/clusters.slang walks them. webgpu/clusters.hpp and d3d12/clusters.hpp hold the
// buffers and record the passes.

#include "../render/clusters.hpp"
#include "../render/error-scale.hpp"
#include "../render/scene.hpp"
#include "../render/shadow-pages.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::gpu::clusters {
using render::clusters::NONE;
// Places in the counters and the draw arguments. shaders/clusters.slang has the same.
enum Counter : unsigned {
    QUEUE_FROM, QUEUE_COUNT, QUEUE_NEXT, QUEUE_TAIL, GROUP_FROM, GROUP_COUNT, GROUP_NEXT, GROUP_TAIL,
    LATER_RECORDS, LATER_CLUSTERS, DRAWN_FROM, DRAWN_COUNT, DRAWN_TAIL, TRIANGLES, ROUND, FULL,
    COARSER, QUEUE_BASE, GROUP_BASE, TRIES, SERIAL, SEEDS, SHOWN, BINS
};
enum Argument : unsigned { RECORD_ARGS = 0, GROUP_ARGS = 4, LATER_ARGS = 8, INDEX_ARGS = 12, DRAW_ARGS = 24 };
constexpr unsigned VIEWS = 512, MOST_BINS = 4096;
constexpr unsigned MIPS = 16;
constexpr unsigned RETRIES = 2; // How often a round that does not fit begins again with more error.
constexpr float SPARED = 3;       // The most error that shadows take to stay below their aim.
constexpr unsigned AIM = 6u << 20; // Triangles for the shadow pages of one turn. More would show little and cost much.
// The passes take turns with the same lists: first the shadow pages that change, a few in each turn, and then the
// picture. So neither the picture nor another page ever costs a page its detail.
constexpr unsigned PICTURE = 0, SHADOWS = 1, TURNS = SHADOWS + 6;
using Counts = std::array<std::array<unsigned, BINS>, TURNS>; // What the graphics card reports of a frame.
constexpr unsigned ENTRIES = 1u << 16; // Objects with clusters. The others draw their detail levels.

// How long the lists on the graphics card are, for this many triangles. A frame that needs more is drawn with
// less detail.
struct Room {
    static constexpr unsigned MOST = 16u << 20, LEAST = 1u << 20;
    unsigned triangles, queue, groups, laterRecords, laterClusters;
    unsigned drawn; // Clusters. An index holds 25 bits of them.
    explicit Room(unsigned count = MOST)
        : triangles(count), queue(count / 32), groups(count / 32), laterRecords(count / 64), laterClusters(count / 64), drawn(count / 64) {}
    [[nodiscard]] unsigned items() const { return queue + groups + laterRecords + laterClusters; }
    [[nodiscard]] static unsigned counters() { return BINS + 2 * MOST_BINS; }
    [[nodiscard]] static unsigned arguments() { return DRAW_ARGS + 5 * 2 * MOST_BINS; }
};
constexpr float FILLED = .7f; // A list may be this full before a frame asks for more room or more error.
// How full the fullest list of a frame was.
inline float share(std::span<const unsigned> last, const Room& room) {
    return (std::max)({float(last[TRIANGLES]) / float(room.triangles), float(last[DRAWN_TAIL]) / float(room.drawn),
                       float(last[QUEUE_TAIL]) / float(room.queue), float(last[GROUP_TAIL]) / float(room.groups)});
}
// The triangles to aim for in a turn.
inline unsigned aim(unsigned turn, const Room& room) { return turn >= SHADOWS ? (std::min)(AIM, room.triangles) : room.triangles; }
// The error to start the picture with, after one that needed `last`. `seeds` are the entries of its first queue.
// Rather guess too low. That costs time and no detail, because the turn then takes more by itself.
inline float coarser(std::span<const unsigned> last, const Room& room, std::size_t seeds) {
    const float used = std::bit_cast<float>(last[COARSER]);
    if (!(used > 1) || !last[SEEDS])
        return 1;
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
        if (!now)
            now = unsigned(std::clamp((std::min)(2 * detail, std::uint64_t(3) * pixels.x * pixels.y), std::uint64_t(Room::LEAST), std::uint64_t(Room::MOST)));
        while (now < most && seeds * 4 > Room(now).queue)
            now *= 2;
        return (std::min)(now, most);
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
    glm::uvec4 place{0}; // Instance, mesh, bits, and a float: how far its shader moves a corner.
    glm::vec4 scale{0};  // Its error in pixels and in shadow texels, its size, and its size a frame ago.
};
static_assert(sizeof(Entry) == ENTRY_BYTES);
enum EntryBits : unsigned { MIRRORED = 1, BOTH_SIDES = 2, WHOLE = 4 }; // WHOLE draws all triangles of a cluster.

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

struct Constants {
    glm::uvec4 sizes{0}, lists{0}, tree{0};
    glm::vec4 screen{0}; // Pixels or texels, 1 with reversed depth, and 1 when the depth of the last frame is of use.
    std::array<glm::uvec4, MIPS> mips{};
    glm::mat4 before{1};
    std::array<View, VIEWS> views{};
};
static_assert(sizeof(Constants) == 49536);

// The sizes of a pyramid over a picture. Each texel covers whole pixels, also at an odd edge.
struct Pyramid {
    std::array<glm::uvec4, MIPS> mips{};
    unsigned levels = 0, texels = 0;
    Pyramid() = default;
    explicit Pyramid(glm::uvec2 pixels) {
        glm::uvec2 size = pixels;
        do {
            size = (size + 1u) / 2u;
            mips[levels++] = {texels, size.x, size.y, 0};
            texels += size.x * size.y;
        } while (glm::max(size.x, size.y) > 1 && levels < MIPS);
    }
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

// What is on the graphics card. `tree` holds the entries of the frame, the meshes, their records and where
// each page lies in `pool`. Both grow with the meshes. When treeBytes() rises everything in the tree copies
// again. When poolBytes() rises the device keeps what the pool held.
class Store {
  public:
    struct Copy {
        bool pool;             // Else into the tree.
        std::uint64_t to;      // Bytes.
        std::vector<std::byte> own;
        std::span<const std::byte> bytes; // In `own`, or in a mesh that stays while the copy waits.
        std::shared_ptr<const render::clusters::Data> keeps;
        unsigned mesh = NONE;
    };
    Store() = default;
    // The pool never takes more than `poolBytes`.
    Store(std::uint64_t poolBytes, unsigned entries) : entryCount(entries) {
        most.words = unsigned((std::min)(poolBytes / 4, std::uint64_t(NONE - 1)));
        most.meshes = 1u << 16;
        most.records = (std::max)(8192u, most.words >> 8);
        most.pages = (std::max)(4096u, most.words >> 10);
    }

    [[nodiscard]] unsigned meshBase() const { return entryCount * 2; } // In uvec4.
    [[nodiscard]] unsigned recordBase() const { return meshBase() + size.meshes * 3; }
    [[nodiscard]] unsigned pageBase() const { return recordBase() + size.records * 3; }
    [[nodiscard]] std::uint64_t treeBytes() const { return 16ull * pageBase() + 4ull * ((size.pages + 3) & ~3u); }
    [[nodiscard]] std::uint64_t poolBytes() const { return 4ull * size.words; }
    [[nodiscard]] std::uint64_t mostBytes() const { return 4ull * most.words; }
    [[nodiscard]] std::uint64_t used() const { return 4ull * usedWords; }
    [[nodiscard]] unsigned entries() const { return entryCount; }
    [[nodiscard]] unsigned missing() const { return absent; } // Meshes that did not fit.

    // Follow the meshes of the scene. What is new waits in `copies` for the next frame.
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
        if (!changed && set.meshes.size() == followed)
            return;
        followed = set.meshes.size();
        absent = unsigned(set.meshes.size() - count);
        Size wanted{usedWords, unsigned(count), 0, 0};
        for (std::size_t i = 0; i < count; ++i)
            if (slots[i].data) {
                wanted.words = unsigned((std::min)(std::uint64_t(NONE - 1), std::uint64_t(wanted.words) + (slots[i].there ? 0 : slots[i].data->words.size())));
                wanted.records += unsigned(slots[i].data->records.size());
                wanted.pages += slots[i].data->head.pages;
            }
        (void)grow(wanted);
        for (std::size_t i = 0; i < count; ++i)
            if (slots[i].data && !slots[i].there && !place(unsigned(i)))
                ++absent;
    }
    [[nodiscard]] bool has(std::uint32_t mesh) const { return mesh < slots.size() && slots[mesh].there; }
    [[nodiscard]] const render::clusters::Data& data(std::uint32_t mesh) const { return *slots[mesh].data; }
    [[nodiscard]] unsigned firstRecord(std::uint32_t mesh) const { return slots[mesh].record; }
    // About how many triangles the mesh has, from the usual size of one with all its simpler versions.
    [[nodiscard]] std::uint64_t triangles(std::uint32_t mesh) const { return slots[mesh].data->words.size() / 7; }
    std::vector<Copy> copies;

  private:
    struct Slot {
        std::shared_ptr<const render::clusters::Data> data;
        bool there = false;
        unsigned record = 0, page = 0;
        std::vector<unsigned> at; // Of each page in the pool.
    };
    struct Size {
        unsigned words = 0, meshes = 0, records = 0, pages = 0;
        bool operator==(const Size&) const = default;
    };
    // Room for this much, as far as it may. Grows by half at least, so that a world that loads piece by piece does
    // not move everything each time. Returns whether anything did.
    bool grow(const Size& wanted) {
        const auto old = size;
        const auto more = [](unsigned has, unsigned want, unsigned limit, unsigned step) {
            if (want <= has)
                return has;
            const auto next = (std::max)(std::uint64_t(want), std::uint64_t(has) + has / 2);
            return unsigned((std::min)((next + step - 1) / step * step, std::uint64_t(limit)));
        };
        size = {more(old.words, wanted.words, most.words, 1u << 18), more(old.meshes, wanted.meshes, most.meshes, 64),
                more(old.records, wanted.records, most.records, 1024), more(old.pages, wanted.pages, most.pages, 256)};
        if (size == old)
            return false;
        if (size.words > old.words)
            freeWords.give(old.words, size.words - old.words);
        if (size.records > old.records)
            freeRecords.give(old.records, size.records - old.records);
        if (size.pages > old.pages)
            freePages.give(old.pages, size.pages - old.pages);
        if (size.meshes != old.meshes || size.records != old.records || size.pages != old.pages) {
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
            std::erase_if(copies, [&](const Copy& c) { return c.mesh == mesh; });
            freeRecords.give(slot.record, unsigned(slot.data->records.size()));
            freePages.give(slot.page, slot.data->head.pages);
            for (unsigned p = 0; p < slot.at.size(); ++p) {
                const auto count = unsigned(slot.data->page(p).size());
                freeWords.give(slot.at[p], count);
                usedWords -= count;
            }
        }
        slot = {};
    }
    bool place(unsigned mesh) {
        // There may be enough in all and no gap that is long enough.
        Size wanted = size;
        return settle(mesh, wanted) || (grow(wanted) && settle(mesh, wanted));
    }
    // Without room it leaves in `wanted` what would be enough.
    bool settle(unsigned mesh, Size& wanted) {
        auto& slot = slots[mesh];
        const auto& data = *slot.data;
        const auto records = unsigned(data.records.size()), pages = data.head.pages;
        const auto record = freeRecords.take(records), page = freePages.take(pages);
        std::vector<unsigned> at;
        while (record && page && at.size() < pages) {
            const auto first = freeWords.take(unsigned(data.page(unsigned(at.size())).size()));
            if (!first)
                break;
            at.push_back(*first);
        }
        if (at.size() < pages) {
            for (unsigned p = 0; p < at.size(); ++p)
                freeWords.give(at[p], unsigned(data.page(p).size()));
            if (record)
                freeRecords.give(*record, records);
            if (page)
                freePages.give(*page, pages);
            if (!record)
                wanted.records += records;
            else if (!page)
                wanted.pages += pages;
            else
                wanted.words = unsigned((std::min)(std::uint64_t(size.words) + data.words.size(), std::uint64_t(most.words)));
            return false;
        }
        for (unsigned p = 0; p < pages; ++p) {
            borrow(mesh, true, 4ull * at[p], std::as_bytes(data.page(p)));
            usedWords += unsigned(data.page(p).size());
        }
        slot.record = *record;
        slot.page = *page;
        slot.at = std::move(at);
        describe(mesh);
        return slot.there = true;
    }
    // Its part of the tree.
    void describe(unsigned mesh) {
        const auto& slot = slots[mesh];
        auto head = slot.data->head;
        head.record = slot.record;
        head.page = slot.page;
        copy(mesh, false, 16ull * (meshBase() + 3 * mesh), std::span<const render::clusters::Mesh>(&head, 1));
        // A record names those below it from the start of its mesh, so it copies as it is.
        borrow(mesh, false, 16ull * (recordBase() + 3ull * slot.record), std::as_bytes(std::span(slot.data->records)));
        copy(mesh, false, 16ull * pageBase() + 4ull * slot.page, std::span<const unsigned>(slot.at));
    }
    template <class T> void copy(unsigned mesh, bool pool, std::uint64_t to, std::span<const T> values) {
        const auto bytes = std::as_bytes(values);
        auto& c = copies.emplace_back(Copy{pool, to, {bytes.begin(), bytes.end()}, {}, nullptr, mesh});
        c.bytes = c.own;
    }
    void borrow(unsigned mesh, bool pool, std::uint64_t to, std::span<const std::byte> bytes) {
        copies.push_back({pool, to, {}, bytes, slots[mesh].data, mesh});
    }
    Size size, most;
    unsigned entryCount = 0, absent = 0, usedWords = 0;
    std::size_t followed = 0;
    Places freeWords, freeRecords, freePages;
    std::vector<Slot> slots;
};

// An outline shows an error later than light on a surface does, so a shadow may have twice as much.
constexpr float SHADOW = 2;

// What a draw asks for. The Pipeline collects it with the other settings of the draw.
struct Choice {
    std::uint32_t mesh = NONE;
    float pixels = 1, texels = 1; // The largest error, on screen and in a shadow page.
    float reach = 0;              // How far its shader moves a corner, in mesh units.
    bool operator==(const Choice&) const = default;
};

class Lists;
// The view that a device draws now, and which of its draws stand for others.
class Current {
  public:
    enum class Rounds { first, second, both };
    Rounds rounds = Rounds::both;
    inline void enter(const Lists& lists, unsigned view, std::size_t draws, Rounds which);
    void leave() {
        for (const auto id : marked)
            binOf[id] = NONE;
        marked.clear();
    }
    [[nodiscard]] bool any() const { return !marked.empty(); }
    [[nodiscard]] unsigned bin(unsigned id) const { return binOf[id]; }

  private:
    std::vector<unsigned> binOf, marked;
};

// One frame: the draws with clusters leave the lists of the frame. One of each kind stays and stands for the
// others. A device draws it with the triangles that the graphics card collected for all of them.
class Lists {
  public:
    static constexpr unsigned CAMERA = 0;
    std::vector<Entry> entries;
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
        [[nodiscard]] bool active() const { return !seeds.empty(); }
    };
    std::array<Part, TURNS> parts;
    unsigned serial = 0; // See PageWatch.
    std::uint64_t detail = 0; // Triangles of all entries together, about.
    float side = 1; // Texels across a shadow page.
    std::vector<render::shadows::Update> changes; // The shadow pages, with their shorter lists.
    // By view: the camera, then two for each changed page: what stands still and what moves.
    static constexpr unsigned page(std::size_t change, bool movers) { return unsigned(1 + 2 * change + movers); }
    [[nodiscard]] std::span<const Bin> of(unsigned view) const {
        return view < places.size() ? std::span(parts[places[view].turn].bins).subspan(places[view].first, places[view].count) : std::span<const Bin>();
    }
    [[nodiscard]] unsigned first(unsigned view) const { return places.at(view).first; }
    [[nodiscard]] bool active() const { return std::ranges::any_of(parts, &Part::active); }
    // Turns of this frame, with that of the picture, and the pages of one.
    [[nodiscard]] unsigned turns() const { return SHADOWS + unsigned(firsts.size()); }
    [[nodiscard]] std::span<const render::shadows::Update> changed(unsigned turn) const {
        const auto from = firsts.at(turn - SHADOWS), to = turn - SHADOWS + 1 < firsts.size() ? firsts[turn - SHADOWS + 1] : changes.size();
        return std::span(changes).subspan(from, to - from);
    }
    // Say before the views of a changed page how many triangles it may take. The pages of a turn share its aim.
    void page(std::size_t change, float triangles, unsigned aim) {
        if (firsts.empty() || (expected > 0 && expected + triangles > FILLED * float(aim) && turns() < TURNS)) {
            firsts.push_back(change);
            expected = 0;
        }
        expected += triangles;
        parts[turns() - 1].error = std::clamp(expected / float(aim), 1.f, SPARED);
    }
    // Triangles of the clustered meshes of some draws, about.
    [[nodiscard]] static std::uint64_t weight(const Store& store, std::span<const Choice> choices, std::span<const unsigned> ids) {
        std::uint64_t sum = 0;
        for (const auto id : ids)
            if (store.has(choices[id].mesh))
                sum += store.triangles(choices[id].mesh);
        return sum;
    }

    // Before the first view of a frame.
    void begin(std::size_t draws, std::size_t materials) {
        entries.clear();
        for (auto& part : parts) {
            part.seeds.clear();
            part.bins.clear();
            part.steps = part.views = 0;
            part.error = 1;
        }
        detail = 0;
        expected = 0;
        places.clear();
        firsts.clear();
        entryOf.assign(draws, NONE);
        binOf.assign(materials * KINDS, NONE);
    }
    // The next view, the camera first and then two for each page. `ids` keeps the draws without clusters and one for each kind. `kind` is below KINDS.
    // Draws of one material and kind share everything that a device sorts by.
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
                if (!store.has(choice.mesh) || entries.size() >= store.entries() || seeds.size() >= most) {
                    ids[kept++] = id;
                    continue;
                }
                const auto key = scene.draws[id].material * KINDS + kind(id);
                if (binOf[key] == NONE) {
                    if (bins.size() == MOST_BINS) { // Its detail level draws.
                        ids[kept++] = id;
                        continue;
                    }
                    binOf[key] = unsigned(bins.size());
                    bins.push_back({id});
                    keys.push_back(key);
                    ids[kept++] = id;
                }
                const auto& data = store.data(choice.mesh);
                part.steps = (std::max)(part.steps, data.head.depth);
                part.views = view + 1;
                if (entryOf[id] == NONE)
                    detail += store.triangles(choice.mesh);
                seeds.push_back({entry(id, choice, instances[id], scene.materials[scene.draws[id].material].doubleSided), view << 16 | binOf[key], store.firstRecord(choice.mesh), data.head.roots});
            }
            ids.resize(kept);
        }
        places.push_back({turn, start, unsigned(bins.size()) - start});
        for (const auto key : keys)
            binOf[key] = NONE;
        keys.clear();
    }
    // The counters that a turn begins with. After a `cut` nothing hides anything yet, so what the turn needs says
    // nothing about the next one.
    void start(std::vector<unsigned>& counters, unsigned turn, float error, bool cut) const {
        const auto& part = parts[turn];
        counters.assign(BINS + 2 * part.bins.size(), 0);
        counters[QUEUE_TAIL] = counters[QUEUE_BASE] = unsigned(part.seeds.size());
        counters[SEEDS] = cut ? 0 : unsigned(part.seeds.size());
        counters[COARSER] = std::bit_cast<unsigned>(error);
        counters[SERIAL] = serial;
    }
    // Fill in what the shader reads apart from the views and the depth. `screen` is that of the picture.
    void describe(Constants& out, unsigned turn, const Store& store, const Room& room, glm::vec4 screen, unsigned samples) const {
        const auto& part = parts[turn];
        out.sizes = {unsigned(part.bins.size()), room.triangles, room.drawn, turn == PICTURE ? samples : 1};
        out.lists = {room.queue, room.queue + room.groups, room.queue + room.groups + room.laterRecords, room.items()};
        out.tree = {store.meshBase(), store.recordBase(), store.pageBase(), aim(turn, room)};
        out.screen = turn == PICTURE ? screen : glm::vec4(side, side, 1, -1); // Shadows have one round.
    }

  private:
    unsigned entry(unsigned id, const Choice& choice, const render::Instance& instance, bool bothSides) {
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
        entries.push_back({{id, choice.mesh, bits, std::bit_cast<unsigned>(choice.reach)},
                           {now / choice.pixels, now / choice.texels, now, before}});
        return entryOf[id];
    }
    std::vector<unsigned> entryOf, binOf, keys;
    struct Place { // Of the bins of a view.
        unsigned turn = 0, first = 0, count = 0;
    };
    std::vector<Place> places;
    std::vector<std::size_t> firsts; // The first page of each turn.
    float expected = 0;              // Triangles of the open turn.
};

void Current::enter(const Lists& lists, unsigned view, std::size_t draws, Rounds which) {
    leave();
    rounds = which;
    if (binOf.size() < draws)
        binOf.resize(draws, NONE);
    const auto first = lists.first(view);
    for (const auto& bin : lists.of(view)) {
        binOf[bin.draw] = first + unsigned(marked.size());
        marked.push_back(bin.draw);
    }
}

// A shadow page stays for many frames. One that was drawn with more error than asked, because its turn was too
// short, draws again when there is time for it. What a page took says how many share a turn the next time.
class PageWatch {
  public:
    // Triangles that a page takes with all its detail, or `guess` for one that never drew.
    [[nodiscard]] float expects(unsigned slot, float guess) const { return slot < pages.size() && pages[slot].seen ? pages[slot].full : guess; }
    // The next frame draws these pages. Returns its number, which comes back in SERIAL.
    unsigned drew(const Lists& lists) {
        if (frames.size() == KEPT) { // Its answer never came. Without it nobody knows how its pages look.
            const auto old = std::move(frames.front());
            frames.erase(frames.begin());
            for (const auto& slots : old.turns)
                for (const auto slot : slots)
                    if (!pending(slot))
                        pages[slot].error = SPARED, lost = true;
        }
        auto& frame = frames.emplace_back(Frame{++serial, {}});
        for (unsigned turn = SHADOWS; turn < lists.turns(); ++turn) {
            auto& slots = frame.turns.emplace_back();
            for (const auto& change : lists.changed(turn)) {
                slots.push_back(change.slot);
                if (change.slot >= pages.size())
                    pages.resize(change.slot + 1);
                auto& page = pages[change.slot];
                if (!page.asked)
                    page.tries = 0; // Something in it changed.
                page.asked = false;
            }
        }
        return serial;
    }
    // Give the counters of every frame that has finished since, and what a turn aims for. Returns the pages to
    // draw again now.
    std::span<const unsigned> again(std::span<const Counts> finished, unsigned aim) {
        out.clear();
        const float all = FILLED * float(aim);
        float left = all;
        bool told = std::exchange(lost, false);
        for (const auto& last : finished)
            told |= learn(last, left = all);
        if (!told)
            return out;
        const bool calm = left > .5f * all;
        for (unsigned slot = 0; slot < pages.size() && out.size() < MOST; ++slot) {
            auto& page = pages[slot];
            // Worth it when it gets clearly better.
            const float need = (std::min)(page.full, float(aim)), next = (std::max)(1.f, page.full / float(aim));
            if (page.error <= (next > 1 ? 1.3f * next : 1) || page.asked || page.tries >= TRIES_EACH || pending(slot))
                continue;
            if (need > left && !(calm && out.empty())) // A large one goes alone.
                continue;
            left -= need;
            page.asked = true;
            ++page.tries;
            out.push_back(slot);
        }
        return out;
    }
    // Pages that show more error than asked.
    [[nodiscard]] std::size_t waiting() const { return std::size_t(std::ranges::count_if(pages, [](const Page& page) { return page.error > 1; })); }

  private:
    static constexpr unsigned MOST = 16, TRIES_EACH = 8, KEPT = 16;
    struct Frame {
        unsigned serial;
        std::vector<std::vector<unsigned>> turns;
    };
    struct Page {
        float error = 1, full = 0;
        unsigned tries = 0;
        bool seen = false, asked = false;
    };
    bool learn(const Counts& last, float& left) {
        const auto frame = std::ranges::find(frames, last[PICTURE][SERIAL], &Frame::serial);
        if (frame == frames.end())
            return false;
        for (std::size_t turn = 0; turn < frame->turns.size(); ++turn) {
            const auto& counts = last[SHADOWS + turn];
            const auto& slots = frame->turns[turn];
            const float error = counts[FULL] ? 1e6f : (std::max)(1.f, std::bit_cast<float>(counts[COARSER])), drawn = float(counts[TRIANGLES]);
            for (const auto slot : slots)
                pages[slot] = {error, drawn * (std::min)(error, 8.f) / float(slots.size()), pages[slot].tries, true, pages[slot].asked};
            left -= drawn;
        }
        frames.erase(frame);
        return true;
    }
    // Drawn again since, and not told yet how that went.
    [[nodiscard]] bool pending(unsigned slot) const {
        return std::ranges::any_of(frames, [&](const Frame& frame) {
            return std::ranges::any_of(frame.turns, [&](const auto& slots) { return std::ranges::contains(slots, slot); });
        });
    }
    std::vector<Frame> frames;
    std::vector<Page> pages; // By slot.
    std::vector<unsigned> out;
    unsigned serial = 0;
    bool lost = false;
};
} // namespace engine::gpu::clusters
