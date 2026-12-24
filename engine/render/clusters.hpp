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

// The head of a mesh. A file and a device keep several, and `record` and `page` say where each one starts.
struct Mesh {
    glm::vec3 origin{0};
    float step = 0; // A corner is origin + step times its three whole numbers.
    std::uint32_t record = 0, roots = 0, depth = 0;
    std::uint32_t page = 0, pages = 0, clusters = 0, triangles = 0, reserved = 0;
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
    std::uint32_t reserved[3]{};
    [[nodiscard]] std::uint32_t triangles() const noexcept { return size & 0xffff; }
    [[nodiscard]] std::uint32_t corners() const noexcept { return size >> 16; }
};
static_assert(sizeof(Cluster) == 64);

// One mesh by itself: `head.record` and `head.page` are zero.
struct Data {
    Mesh head;
    std::vector<Record> records;
    std::vector<std::uint32_t> pages{0}; // Where each page starts in `words`, and where the last one ends.
    std::vector<std::uint32_t> words;
    [[nodiscard]] std::span<const std::uint32_t> page(std::uint32_t i) const {
        return std::span(words).subspan(pages.at(i), pages.at(i + 1) - pages[i]);
    }
    [[nodiscard]] std::uint64_t bytes() const noexcept {
        return records.size() * sizeof(Record) + words.size() * sizeof(std::uint32_t);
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

// Everything a graphics card follows without looking: numbers of records, pages, clusters and words. Throws
// std::runtime_error. Data from a file or built by hand passes here before a device sees it.
inline void check(const Data& mesh) {
    const auto need = [](bool ok, const char* what) {
        if (!ok)
            throw std::runtime_error(std::string("Invalid clusters: ") + what);
    };
    const auto sound = [](const glm::vec4& s) {
        return std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z) && std::isfinite(s.w) && s.w >= 0;
    };
    const auto& head = mesh.head;
    const auto& records = mesh.records;
    need(sound({head.origin, 0}) && std::isfinite(head.step) && head.step > 0, "a grid without a step");
    need(head.depth >= 1 && head.depth <= MOST_STEPS, "a tree that is too deep");
    need(head.roots >= 1 && head.roots <= FANOUT && head.roots <= records.size() && !head.record && !head.page,
         "roots outside the records");
    need(head.pages >= 1 && mesh.pages.size() == std::size_t(head.pages) + 1 && mesh.pages.front() == 0 &&
             mesh.pages.back() == mesh.words.size(),
         "the pages do not fill the data");
    for (std::uint32_t p = 0; p < head.pages; ++p)
        need(mesh.pages[p] < mesh.pages[p + 1] && mesh.pages[p + 1] - mesh.pages[p] <= PAGE_WORDS, "a page of the wrong size");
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
                steps[r.to + k] = std::uint8_t(steps[i] + 1);
            }
            continue;
        }
        need(r.to < head.pages, "a group in a missing page");
        last |= r.error == (std::numeric_limits<float>::max)(); // Nothing coarser replaces it.
        const auto page = mesh.page(r.to);
        need(std::uint64_t(r.at + count) * (sizeof(Cluster) / 4) <= page.size(), "a group outside its page");
        for (std::uint32_t k = 0; k < count; ++k, ++clusters) {
            const auto c = cluster(page, r.at + k);
            need(sound(c.bounds) && sound(c.sphere) && std::isfinite(c.error) && c.error >= 0 && c.error <= r.error,
                 "a cluster without a size");
            need(c.triangles() >= 1 && c.triangles() <= TRIANGLES && c.corners() >= 3 && c.corners() <= CORNERS &&
                     c.corner <= page.size() && std::uint64_t(c.corners()) * CORNER_WORDS <= page.size() - c.corner &&
                     c.triangle <= page.size() && c.triangles() <= page.size() - c.triangle,
                 "a cluster outside its page");
            need(c.finer == NONE || c.finer < head.pages, "a finer version in a missing page");
            triangles += c.finer == NONE ? c.triangles() : 0;
            for (std::uint32_t t = 0; t < c.triangles(); ++t) {
                const auto w = page[c.triangle + t];
                need((w & 255) < c.corners() && (w >> 8 & 255) < c.corners() && (w >> 16) < c.corners(),
                     "a triangle with a missing corner");
            }
        }
    }
    need(last, "no coarsest version");
    need(clusters == head.clusters && triangles == head.triangles, "the number of clusters is wrong");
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
