#pragma once
// Clusters of triangles that a graphics card picks by itself, for Quality::virtualGeometry. The importer makes
// them. engine/assets/cluster-pack.mjs has the same layout, and engine/device/shaders/clusters.slang reads it.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <glm/glm.hpp>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace engine::render::clusters {
constexpr std::uint32_t NONE = UINT32_MAX;
constexpr std::uint32_t GROUP = 0x80000000u;   // Record::count of a group of clusters.
constexpr std::uint32_t FANOUT = 32;           // Records below one node, and clusters in a group.
constexpr std::uint32_t TRIANGLES = 128, CORNERS = 128;
constexpr std::uint32_t PAGE_WORDS = 32768;    // The largest page, 128 KB. A group lies in one page.
constexpr std::uint32_t CORNER_WORDS = 7;
constexpr std::uint32_t MOST_STEPS = 8;        // Down a tree. Eight hold a trillion groups.
constexpr std::uint32_t JOINTS = 32;           // Of a cluster, a group or a node. Those with more follow the whole body.
constexpr std::uint32_t WEIGHTS = 8;           // Joints of a corner.
constexpr std::uint32_t WHOLE = 2047;          // The sum of the weights of a corner.

// The head of a mesh. A file and a device keep several, and `record` and `page` say where each one starts.
struct Mesh {
    glm::vec3 origin{0};
    float step = 0; // A corner is origin + step times its three whole numbers.
    std::uint32_t record = 0, roots = 0, depth = 0;
    std::uint32_t page = 0, pages = 0, clusters = 0, triangles = 0;
    std::uint32_t joints = 0; // In a file, where its joints start, NONE for a mesh that follows nothing. Zero in Data.
};
static_assert(sizeof(Mesh) == 48);

// A node of the tree, or a group of clusters that are drawn or left out together.
struct Record {
    glm::vec4 bounds{0}; // A sphere around what it draws.
    glm::vec4 sphere{0}; // Something simpler replaces it where `error`, seen at the nearest point of this
    float error = 0;     // sphere, is small enough.
    std::uint32_t count = 0; // Records below it, or its clusters with GROUP set.
    std::uint32_t to = 0;    // The first record below it, or the page of the group, from those of the mesh.
    std::uint32_t at = 0;    // The first cluster in that page.
    [[nodiscard]] bool group() const noexcept { return count & GROUP; }
};
static_assert(sizeof(Record) == 48);

// The head of a cluster. A page starts with those of all its clusters.
struct Cluster {
    glm::vec4 bounds{0}, sphere{0};
    float error = 0;
    std::uint32_t size = 0;               // Triangles, and corners in the upper half.
    std::uint32_t corner = 0, triangle = 0; // Words from the start of the page.
    std::uint32_t finer = NONE;           // The page with the finer version of it, NONE for the mesh itself.
    // For a mesh that follows joints, three places in its page, each with a number in the upper half. `skin` stands right
    // behind the triangles and `own` right behind that. The vertex programs find both there.
    std::uint32_t skin = 0; // Its corners in the same order, and the joints of each. One takes 16 bits: 5 for a joint of
                            // the cluster and 11 for its weight.
    std::uint32_t own = 0;  // The joints of its corners, two in a word. `bounds` follows these.
    std::uint32_t made = 0; // The joints that `sphere` and `error` follow. None stands for the whole body.
    [[nodiscard]] std::uint32_t triangles() const noexcept { return size & 0xffff; }
    [[nodiscard]] std::uint32_t corners() const noexcept { return size >> 16; }
};
static_assert(sizeof(Cluster) == 64);

// Reads pages that are not in memory. A device asks for what a view needs and looks for the answer in a later
// frame, so nothing waits for a disk. Several devices may share one. assets::openPages reads a file or an address.
class Source {
  public:
    enum class State { none, reading, ready, failed };
    virtual ~Source() = default;
    // Start to read so many words, from this one of the file. Asking twice is one read.
    virtual void ask(std::uint64_t at, std::uint32_t words) = 0;
    // What became of it. `ready` moves the words into `out`. That and `failed` forget the read.
    virtual State take(std::uint64_t at, std::vector<std::uint32_t>& out) = 0;
    // Nobody wants it any more.
    virtual void drop(std::uint64_t at) = 0;
    // Why a read failed, for people.
    [[nodiscard]] virtual std::string error() const = 0;
};
// For every page, the other pages with the coarser versions of what it holds. A device that has a page needs
// those as well. Without them it would draw something coarser still, and that covers the page too.
struct Coarser {
    std::vector<std::uint32_t> first{0}, pages;
    [[nodiscard]] std::span<const std::uint32_t> of(std::uint32_t page) const {
        return std::span(pages).subspan(first.at(page), first.at(page + 1) - first[page]);
    }
};
// A page that its Source has.
struct Away {
    std::uint64_t at = 0; // Words from the start of the file.
    std::uint32_t words = 0, sum = 0; // How many, and their checksum().
    std::uint32_t clusters = 0;
};

// One mesh by itself: `head.record` and `head.page` are zero.
struct Data {
    Mesh head;
    std::vector<Record> records;
    std::vector<std::uint32_t> pages{0}; // Where each page starts in `words`, and where the last one ends.
    std::vector<std::uint32_t> words;
    // For a mesh that follows joints: how many joints the body has, zero for any other mesh. Then for each record where
    // its joints start in this list, with their number << 24, none for the whole body, and behind those the joints, two
    // in a word.
    std::uint32_t body = 0;
    std::vector<std::uint32_t> joints;
    // For a mesh that keeps some of its pages in a file. They take no words here. Both lists are empty when all are
    // here, and coarser() then finds the second.
    std::shared_ptr<Source> source;
    std::vector<Away> away; // By page.
    Coarser above;
    [[nodiscard]] std::span<const std::uint32_t> page(std::uint32_t i) const {
        return std::span(words).subspan(pages.at(i), pages.at(i + 1) - pages[i]);
    }
    [[nodiscard]] bool here(std::uint32_t i) const { return pages.at(i) != pages.at(i + 1); }
    [[nodiscard]] std::uint32_t size(std::uint32_t i) const { return here(i) || away.empty() ? pages.at(i + 1) - pages[i] : away.at(i).words; }
    [[nodiscard]] std::uint64_t bytes() const noexcept {
        return records.size() * sizeof(Record) + (words.size() + joints.size()) * sizeof(std::uint32_t);
    }
};

struct Set {
    std::vector<std::uint32_t> draws; // The mesh of every draw, NONE without clusters. Empty for none at all.
    // A device follows this list from frame to frame. Replace an entry to change a mesh, and leave an
    // empty one where a mesh went.
    std::vector<std::shared_ptr<const Data>> meshes;
    [[nodiscard]] bool empty() const noexcept { return meshes.empty(); }
};

inline Cluster cluster(std::span<const std::uint32_t> page, std::uint32_t slot) {
    Cluster out;
    std::memcpy(static_cast<void*>(&out), page.data() + std::size_t(slot) * (sizeof(Cluster) / 4), sizeof(Cluster));
    return out;
}

inline Coarser coarser(const Data& mesh) {
    if (!mesh.away.empty())
        return mesh.above;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> pairs;
    for (const auto& r : mesh.records)
        for (std::uint32_t k = 0; r.group() && k < (r.count & ~GROUP); ++k)
            if (const auto finer = cluster(mesh.page(r.to), r.at + k).finer; finer != NONE && finer != r.to)
                pairs.emplace_back(finer, r.to);
    std::ranges::sort(pairs);
    const auto twice = std::ranges::unique(pairs);
    pairs.erase(twice.begin(), twice.end());
    Coarser out;
    for (std::uint32_t page = 0, i = 0; page < mesh.head.pages; ++page) {
        for (; i < pairs.size() && pairs[i].first == page; ++i)
            out.pages.push_back(pairs[i].second);
        out.first.push_back(std::uint32_t(out.pages.size()));
    }
    return out;
}

// Numbers of 16 bits, two in a word, from this word on.
inline std::vector<std::uint16_t> numbers(std::span<const std::uint32_t> words, std::size_t first, std::uint32_t count) {
    std::vector<std::uint16_t> out(count);
    for (std::uint32_t i = 0; i < count; ++i)
        out[i] = std::uint16_t(words[first + i / 2] >> (16 * (i & 1)));
    return out;
}
// The joints that a record follows. None stands for the whole body.
inline std::vector<std::uint16_t> joints(const Data& mesh, std::size_t record) {
    return mesh.body ? numbers(mesh.joints, mesh.joints[record] & 0xffffff, mesh.joints[record] >> 24) : std::vector<std::uint16_t>{};
}

// A corner as the shader reads it.
struct Corner {
    glm::vec3 position{0}, normal{0}, tangent{0};
    float handed = 1;
    glm::vec2 uv{0};
    glm::vec4 color{1};
};
inline glm::vec3 direction(std::uint32_t packed) {
    const auto part = [](std::uint32_t bits) { return (std::max)(float(std::int16_t(bits)) / 32767.f, -1.f); };
    const glm::vec2 e{part(packed & 0xffff), part(packed >> 16)};
    glm::vec3 v{e, 1.f - std::abs(e.x) - std::abs(e.y)};
    const float fold = (std::max)(-v.z, 0.f);
    v.x += v.x >= 0 ? -fold : fold;
    v.y += v.y >= 0 ? -fold : fold;
    return glm::normalize(v);
}
inline Corner corner(const Mesh& mesh, std::span<const std::uint32_t> page, const Cluster& c, std::uint32_t i) {
    const auto* w = page.data() + c.corner + std::size_t(i) * CORNER_WORDS;
    const glm::uvec3 n{w[0] & 0x1fffff, w[0] >> 21 | (w[1] & 0x3ff) << 11, w[1] >> 10 & 0x1fffff};
    const auto real = [](std::uint32_t bits) { float f; std::memcpy(&f, &bits, 4); return f; };
    return {mesh.origin + mesh.step * glm::vec3(n), direction(w[2]), direction(w[3]), w[1] >> 31 ? -1.f : 1.f,
            {real(w[4]), real(w[5])},
            glm::vec4(w[6] & 255, w[6] >> 8 & 255, w[6] >> 16 & 255, w[6] >> 24) / 255.f};
}

namespace detail {
inline void need(bool ok, const char* what) {
    if (!ok)
        throw std::runtime_error(std::string("Invalid clusters: ") + what);
}
inline bool sound(const glm::vec4& s) {
    return std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z) && std::isfinite(s.w) && s.w >= 0;
}
// A cluster in page `number` of a mesh with `pages`, whose head lies inside the page.
// `body` is the number of joints that the mesh follows.
inline Cluster check(std::span<const std::uint32_t> page, std::uint32_t slot, std::uint32_t number, std::uint32_t pages, std::uint32_t body) {
    const auto c = cluster(page, slot);
    need(sound(c.bounds) && sound(c.sphere) && std::isfinite(c.error) && c.error >= 0, "a cluster without a size");
    need(c.triangles() >= 1 && c.triangles() <= TRIANGLES && c.corners() >= 3 && c.corners() <= CORNERS &&
             c.corner <= page.size() && std::uint64_t(c.corners()) * CORNER_WORDS <= page.size() - c.corner &&
             c.triangle <= page.size() && c.triangles() <= page.size() - c.triangle,
         "a cluster outside its page");
    // Coarse pages come first, so a device that looks for the coarser ones of a page comes to an end.
    need(c.finer == NONE || (c.finer >= number && c.finer < pages), "a finer version in a missing page");
    for (std::uint32_t t = 0; t < c.triangles(); ++t) {
        const auto w = page[c.triangle + t];
        need((w & 255) < c.corners() && (w >> 8 & 255) < c.corners() && (w >> 16) < c.corners(),
             "a triangle with a missing corner");
    }
    if (!body)
        return c;
    const auto names = [&](std::uint32_t place, std::uint32_t least) {
        const std::uint32_t first = place & 0xffff, count = place >> 16;
        need(count >= least && count <= JOINTS && first <= page.size() && (count + 1) / 2 <= page.size() - first,
             "the joints of a cluster outside its page");
        for (const auto joint : numbers(page, first, count))
            need(joint < body, "a cluster that follows a missing joint");
        return count;
    };
    const std::uint32_t own = names(c.own, 1), first = c.skin & 0xffff, most = c.skin >> 16, wide = (most + 1) / 2;
    (void)names(c.made, 0);
    need(most >= 1 && most <= WEIGHTS && first <= page.size() && std::uint64_t(c.corners()) * wide <= page.size() - first,
         "the weights of a cluster outside its page");
    for (std::uint32_t i = 0; i < c.corners(); ++i) {
        std::uint32_t sum = 0;
        for (const auto n : numbers(page, first + std::size_t(i) * wide, most)) {
            need((n & (JOINTS - 1)) < own, "a corner that follows a missing joint");
            sum += n >> 5;
        }
        need(sum == WHOLE, "a corner whose weights do not add up");
    }
    need(first == c.triangle + c.triangles() && (c.own & 0xffff) == first + c.corners() * wide, "the weights of a cluster in another place");
    return c;
}
// Whether a record that knows `all` also knows these. An empty list stands for the whole body.
inline bool knows(std::vector<std::uint16_t> all, std::vector<std::uint16_t> some, bool wholeBody) {
    std::ranges::sort(all);
    std::ranges::sort(some);
    return all.empty() || (!wholeBody && std::ranges::includes(all, some));
}
// A cluster moves within the box that its group and the nodes above it are tested with.
inline void follows(const Data& mesh, std::size_t record, std::span<const std::uint32_t> page, const Cluster& c) {
    const auto all = joints(mesh, record);
    need(knows(all, numbers(page, c.own & 0xffff, c.own >> 16), false) &&
             (c.finer == NONE || knows(all, numbers(page, c.made & 0xffff, c.made >> 16), !(c.made >> 16))),
         "a cluster with a joint that its group does not know");
}
} // namespace detail

inline std::uint32_t checksum(std::span<const std::uint32_t> words) noexcept {
    std::uint32_t sum = 2166136261u;
    for (const auto w : words)
        sum = (sum ^ w) * 16777619u;
    return sum;
}
// What a Source read for a page. Throws std::runtime_error as check() does.
inline void check(const Data& mesh, std::uint32_t page, std::span<const std::uint32_t> words) {
    const auto& away = mesh.away.at(page);
    detail::need(words.size() == away.words && checksum(words) == away.sum, "a page that belongs to another import");
    std::vector<Cluster> clusters;
    for (std::uint32_t slot = 0; slot < away.clusters; ++slot)
        clusters.push_back(detail::check(words, slot, page, mesh.head.pages, mesh.body));
    for (std::size_t i = 0; mesh.body && i < mesh.records.size(); ++i)
        if (const auto& r = mesh.records[i]; r.group() && r.to == page)
            for (std::uint32_t k = 0; k < (r.count & ~GROUP); ++k)
                detail::follows(mesh, i, words, clusters.at(std::size_t(r.at) + k));
}

// Everything a graphics card follows without looking: numbers of records, pages, clusters and words. Throws
// std::runtime_error. Data from a file or built by hand passes here before a device sees it.
inline void check(const Data& mesh) {
    using detail::need, detail::sound;
    const auto& head = mesh.head;
    const auto& records = mesh.records;
    need(sound({head.origin, 0}) && std::isfinite(head.step) && head.step > 0, "a grid without a step");
    need(head.depth >= 1 && head.depth <= MOST_STEPS, "a tree that is too deep");
    need(head.roots >= 1 && head.roots <= FANOUT && head.roots <= records.size() && !head.record && !head.page,
         "roots outside the records");
    need(head.pages >= 1 && mesh.pages.size() == std::size_t(head.pages) + 1 && mesh.pages.front() == 0 &&
             mesh.pages.back() == mesh.words.size(),
         "the pages do not fill the data");
    const bool whole = mesh.away.empty();
    need(whole || (mesh.source && mesh.away.size() == head.pages && mesh.above.first.size() == std::size_t(head.pages) + 1 &&
                   mesh.above.first.front() == 0 && mesh.above.first.back() == mesh.above.pages.size()),
         "pages in a file that nothing reads");
    for (std::uint32_t p = 0; p < head.pages; ++p) {
        need(mesh.pages[p] <= mesh.pages[p + 1] && mesh.size(p) >= 1 && mesh.size(p) <= PAGE_WORDS, "a page of the wrong size");
        if (whole)
            continue;
        const auto from = mesh.above.first[p], to = mesh.above.first[p + 1];
        need(from <= to && to <= mesh.above.pages.size() && (from < to || mesh.here(p)), "no coarser version of a page");
        for (auto i = from; i < to; ++i)
            need(mesh.above.pages[i] < p, "a coarser version in a missing page");
    }
    if (mesh.body) {
        need(mesh.joints.size() >= records.size(), "a record without joints");
        std::size_t end = records.size();
        for (std::size_t i = 0; i < records.size(); ++i) {
            const std::uint32_t first = mesh.joints[i] & 0xffffff, count = mesh.joints[i] >> 24;
            need(count <= JOINTS && first >= records.size() && first <= mesh.joints.size() && (count + 1) / 2 <= mesh.joints.size() - first,
                 "the joints of a record outside its mesh");
            for (const auto joint : joints(mesh, i))
                need(joint < mesh.body, "a record that follows a missing joint");
            end = (std::max)(end, std::size_t(first) + (count + 1) / 2);
        }
        need(end == mesh.joints.size(), "joints that no record follows");
    } else {
        need(mesh.joints.empty(), "joints in a mesh without a body");
    }
    // Records only point down, so one pass in order visits every parent first.
    std::vector<std::uint8_t> steps(records.size());
    std::fill_n(steps.begin(), head.roots, std::uint8_t(1));
    std::uint64_t clusters = 0, triangles = 0;
    bool last = false;
    for (std::size_t i = 0; i < records.size(); ++i) {
        const auto& r = records[i];
        const std::uint32_t count = r.count & ~GROUP;
        need(steps[i], "a record without a parent");
        need(sound(r.bounds) && sound(r.sphere) && std::isfinite(r.error) && r.error >= 0, "a record without a size");
        need(count >= 1 && count <= FANOUT, "a record with too many below it");
        if (!r.group()) {
            need(steps[i] < head.depth && r.to > i && r.to < records.size() && count <= records.size() - r.to,
                 "a node outside its tree");
            for (std::uint32_t k = 0; k < count; ++k) {
                need(!steps[r.to + k], "a record with two parents");
                if (mesh.body)
                    need(detail::knows(joints(mesh, i), joints(mesh, r.to + k), joints(mesh, r.to + k).empty()),
                         "a record with a joint that the one above it does not know");
                steps[r.to + k] = std::uint8_t(steps[i] + 1);
            }
            continue;
        }
        need(r.to < head.pages, "a group in a missing page");
        const bool simplest = r.error == (std::numeric_limits<float>::max)(); // Nothing coarser replaces it.
        last |= simplest;
        need(std::uint64_t(r.at) + count <= mesh.size(r.to) / (sizeof(Cluster) / 4), "a group outside its page");
        clusters += count;
        if (!mesh.here(r.to)) {
            need(!simplest && std::uint64_t(r.at) + count <= mesh.away[r.to].clusters, "a coarsest version that is not here");
            continue;
        }
        for (std::uint32_t k = 0; k < count; ++k) {
            const auto c = detail::check(mesh.page(r.to), r.at + k, r.to, head.pages, mesh.body);
            need(c.error <= r.error, "a cluster without a size");
            if (mesh.body)
                detail::follows(mesh, i, mesh.page(r.to), c);
            triangles += c.finer == NONE ? c.triangles() : 0;
        }
    }
    need(last, "no coarsest version");
    need(clusters == head.clusters && (!whole || triangles == head.triangles), "the number of clusters is wrong");
}
inline void check(const Set& set, std::size_t draws) {
    if (set.draws.empty() && set.empty())
        return;
    if (set.draws.size() != draws)
        throw std::runtime_error("Invalid clusters: one mesh for every draw expected");
    for (const auto mesh : set.draws)
        if (mesh != NONE && (mesh >= set.meshes.size() || !set.meshes[mesh]))
            throw std::runtime_error("Invalid clusters: a draw names a missing mesh");
}

// The clusters that a view draws, as pairs of a page of the mesh and a number in it. The graphics card picks
// the same ones. fits(sphere, error) says whether an error around a sphere is small enough to show.
template <class Fits>
std::vector<std::pair<std::uint32_t, std::uint32_t>> pick(const Data& mesh, Fits&& fits) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out, now{{0, mesh.head.roots}}, next;
    while (!now.empty()) {
        next.clear();
        for (const auto& [first, count] : now)
            for (auto i = first; i < first + count; ++i) {
                const auto& r = mesh.records[i];
                if (fits(r.sphere, r.error))
                    continue;
                if (!r.group()) {
                    next.push_back({r.to, r.count});
                    continue;
                }
                const auto page = mesh.page(r.to);
                for (std::uint32_t k = 0; k < (r.count & ~GROUP); ++k)
                    if (const auto c = cluster(page, r.at + k); fits(c.sphere, c.error))
                        out.push_back({r.to, r.at + k});
            }
        std::swap(now, next);
    }
    return out;
}
} // namespace engine::render::clusters
