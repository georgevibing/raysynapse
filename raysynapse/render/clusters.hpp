#pragma once
// Triangle clusters with a level-of-detail hierarchy that the GPU selects from, for Quality::virtualGeometry. Built by
// the importer. The layout is shared with raysynapse/assets/cluster-pack.mjs and raysynapse/device/shaders/clusters.slang.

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

namespace raysynapse::render::clusters {
constexpr std::uint32_t NONE = UINT32_MAX;
constexpr std::uint32_t GROUP = 0x80000000u;   // Flag in Record::count for a group of clusters.
constexpr std::uint32_t FANOUT = 32;           // Maximum children per node, and clusters per group.
constexpr std::uint32_t TRIANGLES = 128, CORNERS = 128;
constexpr std::uint32_t PAGE_WORDS = 32768;    // Maximum page size, 128 KB. A group never spans pages.
constexpr std::uint32_t CORNER_WORDS = 7;
constexpr std::uint32_t MOST_STEPS = 8;        // Maximum tree depth. 32^8 is about 10^12 groups.
// Maximum joints per cluster (5-bit index), group or node. With more, the bounds of the whole body are used.
constexpr std::uint32_t JOINTS = 32;
constexpr std::uint32_t WEIGHTS = 8;           // Maximum joint influences per vertex.
constexpr std::uint32_t WHOLE = 2047;          // Sum of the weights of a vertex, 11 bits.

// Header of a mesh. A file or a device stores several meshes, and `record` and `page` are their start offsets.
struct Mesh {
    glm::vec3 origin{0};
    float step = 0; // Quantization step. Position = origin + step * three integers.
    std::uint32_t record = 0, roots = 0, depth = 0;
    std::uint32_t page = 0, pages = 0, clusters = 0, triangles = 0;
    std::uint32_t joints = 0; // Offset of its joint data in a file, NONE without skinning. Zero in Data.
};
static_assert(sizeof(Mesh) == 48);

// A node of the hierarchy, or a group of clusters that are selected together.
struct Record {
    glm::vec4 bounds{0}; // Bounding sphere for culling.
    glm::vec4 sphere{0}; // Bounding sphere for the error. The simpler version is used when `error`,
    float error = 0;     // projected at the closest point of `sphere`, is small enough.
    std::uint32_t count = 0; // Number of children, or of clusters with GROUP set.
    std::uint32_t to = 0;    // First child record, or page of the group, relative to the mesh.
    std::uint32_t at = 0;    // First cluster in that page.
    [[nodiscard]] bool group() const noexcept { return count & GROUP; }
};
static_assert(sizeof(Record) == 48);

// Header of a cluster. A page starts with the headers of all its clusters.
struct Cluster {
    glm::vec4 bounds{0}, sphere{0};
    float error = 0;
    std::uint32_t size = 0;               // Triangle count, and vertex count in the upper 16 bits.
    std::uint32_t corner = 0, triangle = 0; // Word offsets in the page.
    std::uint32_t finer = NONE;           // Page of the next finer version. NONE for the original mesh.
    // For skinned meshes, three offsets in the page with a count in the upper 16 bits. `skin` follows the triangles
    // directly and `own` follows `skin`. The vertex shaders rely on this order.
    std::uint32_t skin = 0; // Per-vertex influences, 16 bits each: 5 bits for the index into the joints of
                            // the cluster and 11 bits for the weight.
    std::uint32_t own = 0;  // Joint indices of its vertices, two per word. `bounds` moves with these joints.
    std::uint32_t made = 0; // Joints that `sphere` and `error` move with. None means the whole body.
    [[nodiscard]] std::uint32_t triangles() const noexcept { return size & 0xffff; }
    [[nodiscard]] std::uint32_t corners() const noexcept { return size >> 16; }
};
static_assert(sizeof(Cluster) == 64);

// Asynchronous page reader for streaming. A device requests pages and polls for them in later frames without blocking.
// May be shared by several devices. assets::openPages reads from a file or a URL.
class Source {
  public:
    enum class State { none, reading, ready, failed };
    virtual ~Source() = default;
    // Requests `words` words at word offset `at`. Repeated requests are merged.
    virtual void ask(std::uint64_t at, std::uint32_t words) = 0;
    // Polls a request. `ready` moves the data into `out`. `ready` and `failed` complete the request.
    virtual State take(std::uint64_t at, std::vector<std::uint32_t>& out) = 0;
    // Cancels a request.
    virtual void drop(std::uint64_t at) = 0;
    // Reason for a failed read, as a readable message.
    [[nodiscard]] virtual std::string error() const = 0;
};
// For each page, the pages with the next coarser version of its content. They must be resident together with the page,
// because the selection would otherwise fall back to an even coarser version.
struct Coarser {
    std::vector<std::uint32_t> first{0}, pages;
    [[nodiscard]] std::span<const std::uint32_t> of(std::uint32_t page) const {
        return std::span(pages).subspan(first.at(page), first.at(page + 1) - first[page]);
    }
};
// A page that is read through the Source.
struct Away {
    std::uint64_t at = 0; // Word offset in the file.
    std::uint32_t words = 0, sum = 0; // Size in words, and checksum().
    std::uint32_t clusters = 0;
};

// A single mesh. `head.record` and `head.page` are zero.
struct Data {
    Mesh head;
    std::vector<Record> records;
    std::vector<std::uint32_t> pages{0}; // Start of each page in `words`, followed by the end of the last one.
    std::vector<std::uint32_t> words;
    // For skinned meshes: the number of joints of the skeleton, otherwise zero. `joints` starts with one entry per
    // record, the offset of its joint list in the lower 24 bits and the count in the upper 8 bits. A count of zero
    // means the whole body. The lists follow with two joint indices per word.
    std::uint32_t body = 0;
    std::vector<std::uint32_t> joints;
    // For streamed meshes: the source, the location of each page that is not stored in `words`, and the coarser pages
    // of each page. All three are empty when `words` holds every page, and coarser() then computes the last one.
    std::shared_ptr<Source> source;
    std::vector<Away> away; // Indexed by page.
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
    std::vector<std::uint32_t> draws; // Mesh index per draw, NONE without clusters. Empty if no draw has clusters.
    // Devices compare this list between frames. Replace an entry to change a mesh and reset it to remove one.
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

// Unpacks 16-bit values, two per word, starting at word `first`.
inline std::vector<std::uint16_t> numbers(std::span<const std::uint32_t> words, std::size_t first, std::uint32_t count) {
    std::vector<std::uint16_t> out(count);
    for (std::uint32_t i = 0; i < count; ++i)
        out[i] = std::uint16_t(words[first + i / 2] >> (16 * (i & 1)));
    return out;
}
// The joints that affect a record. Empty means the whole body.
inline std::vector<std::uint16_t> joints(const Data& mesh, std::size_t record) {
    return mesh.body ? numbers(mesh.joints, mesh.joints[record] & 0xffffff, mesh.joints[record] >> 24) : std::vector<std::uint16_t>{};
}

// A decoded vertex, as in the shader.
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
// Validates a cluster of page `number`. Its header must lie inside the page. `pages` is the page count of the mesh and
// `body` the number of joints.
inline Cluster check(std::span<const std::uint32_t> page, std::uint32_t slot, std::uint32_t number, std::uint32_t pages, std::uint32_t body) {
    const auto c = cluster(page, slot);
    need(sound(c.bounds) && sound(c.sphere) && std::isfinite(c.error) && c.error >= 0, "a cluster without a size");
    need(c.triangles() >= 1 && c.triangles() <= TRIANGLES && c.corners() >= 3 && c.corners() <= CORNERS &&
             c.corner <= page.size() && std::uint64_t(c.corners()) * CORNER_WORDS <= page.size() - c.corner &&
             c.triangle <= page.size() && c.triangles() <= page.size() - c.triangle,
         "a cluster outside its page");
    // A finer page has a higher or equal index, which guarantees that a search for coarser pages terminates.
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
    need(first == c.triangle + c.triangles() && (c.own & 0xffff) == first + c.corners() * wide, "the weights of a cluster in another place");
    for (std::uint32_t i = 0; i < c.corners(); ++i) {
        std::uint32_t sum = 0;
        for (const auto n : numbers(page, first + std::size_t(i) * wide, most)) {
            need((n & (JOINTS - 1)) < own, "a corner that follows a missing joint");
            sum += n >> 5;
        }
        need(sum == WHOLE, "a corner whose weights do not add up");
    }
    return c;
}
// Whether `all` contains every joint of `some`. An empty list means the whole body.
inline bool knows(std::vector<std::uint16_t> all, std::vector<std::uint16_t> some, bool wholeBody) {
    std::ranges::sort(all);
    std::ranges::sort(some);
    return all.empty() || (!wholeBody && std::ranges::includes(all, some));
}
// The joints of a cluster must be a subset of those of its group, so that the group bounds contain it.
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
// Validates a page read by a Source. Throws std::runtime_error.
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

// Validates all indices and sizes that the shaders use without bounds checks. Throws std::runtime_error. Required for
// data from files and for custom data.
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
    // Children have higher indices than their parent, so one pass in order visits every parent first.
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
        const bool simplest = r.error == (std::numeric_limits<float>::max)(); // The coarsest version.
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

// CPU reference of the GPU selection: pairs of page and cluster index. `fits(sphere, error)` returns whether the
// projected error is acceptable.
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
} // namespace raysynapse::render::clusters
