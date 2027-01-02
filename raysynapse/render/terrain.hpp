#pragma once
// Heightfield terrain from caller heights. Chunks at levels of detail chosen by screen error,
// skirts against cracks, CPU height, normal and ray queries, and edits of a rectangle. The
// terrain holds a copy of the heights and a fixed number of chunk slots. It draws through
// ordinary static draws: TerrainScene puts the slots in a caller-owned scene, and
// stage::TerrainModel (raysynapse/stage/terrain.hpp) puts them on a Stage. See docs/terrain.md.
//
// Needs GLM only. Nothing allocates after construction: update(), edit() and the queries
// work in storage sized when the terrain is made.

#include "camera.hpp"
#include "scene.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace raysynapse::render {

// Heights from the caller, borrowed only during the call that takes them. Sample (c, r) is at
// world x = origin.x + c * spacing, z = origin.z + r * spacing and y = origin.y + its height.
// Row-major: sample (c, r) is element r * columns + c. Give either metres or codes.
struct Heights {
    std::uint32_t columns = 0, rows = 0; // Samples along +x and +z. Both 0 (empty) or both 2 or more.
    float spacing = 1;                   // Metres between neighbouring samples.
    glm::vec3 origin{0};                 // World position of sample (0, 0) at height 0, in metres.
    std::span<const float> metres{};     // Heights in metres.
    std::span<const std::uint16_t> codes{}; // Or 16-bit heights: code * metresPerCode metres.
    float metresPerCode = 1;
    // Optional layer weights: RGBA8, one texel a sample, 4 bytes each in the same order, or empty.
    // Vertex::color carries them, divided by 255, for a host surface shader to blend layers. A
    // coarser level carries them filtered over its cell. Empty: every vertex colour is white.
    std::span<const std::uint8_t> weights{};
};

struct TerrainSettings {
    std::uint32_t chunk = 32;  // Quads along a chunk edge, at every level: 8, 16, 32, 64 or 128.
    float pixelError = 2;      // Largest drawn height error projected on screen, in pixels. 0.05 to 64.
    std::uint32_t chunks = 256; // Chunk slots: the most chunks drawn at once. 1 to 4096.
    float tiling = 1;          // Metres of ground per unit of Vertex::uv.
};

// A chunk of the quadtree: level 0 has one sample per vertex, each level up doubles the step.
struct TerrainChunk {
    std::uint32_t level = 0, column = 0, row = 0;
    bool operator==(const TerrainChunk&) const = default;
};

// What one update() or edit() cost.
struct TerrainCost {
    std::uint32_t shown = 0;       // Chunks drawn after the call.
    std::uint32_t rebuilt = 0;     // Chunks whose vertices were written.
    std::uint64_t bytes = 0;       // Vertex bytes written, 64 a vertex. Indices never change.
    std::uint64_t triangles = 0;   // Triangles in the drawn chunks, skirts included.
    float worstError = 0;          // Largest projected height error of a drawn chunk, in pixels.
    bool limited = false;          // TerrainSettings::chunks stopped refinement above pixelError.
};

// Ray query result. Distance in metres from Ray::origin.
struct TerrainHit {
    float distance;
    glm::vec3 position, normal;
};

class Terrain {
  public:
    static constexpr std::uint32_t maxSide = 16385;           // Samples along one side.
    static constexpr std::uint64_t maxSamples = 1ull << 26;   // 256 MiB of heights.
    static constexpr float maxHeight = 1.e5f;                 // Metres either side of origin.y.
    static constexpr std::uint32_t none = UINT32_MAX;
    // Largest chunk slot geometry, vertices plus indices, so it fits one WebGPU storage binding
    // beside the rest of the scene. The default 256 slots of chunk 32 take 26.6 MiB.
    static constexpr std::uint64_t maxSlotBytes = 128ull << 20;

    Terrain(const Heights& heights, const TerrainSettings& settings = {}) : settings_(settings) {
        checkSettings(settings);
        checkGrid(heights);
        columns_ = heights.columns;
        rows_ = heights.rows;
        spacing_ = heights.spacing;
        origin_ = heights.origin;
        height_.resize(std::size_t(columns_) * rows_);
        for (std::size_t i = 0; i < height_.size(); ++i)
            height_[i] = sample(heights, i);
        Q_ = settings.chunk;
        if (empty())
            return;
        if (!heights.weights.empty()) {
            weight_.emplace_back(height_.size());
            for (std::size_t i = 0; i < height_.size(); ++i)
                for (int k = 0; k < 4; ++k)
                    weight_[0][i][k] = std::uint16_t(heights.weights[4 * i + std::size_t(k)] * 257u);
        }
        tilesX_ = (columns_ - 2) / Q_ + 1;
        tilesZ_ = (rows_ - 2) / Q_ + 1;
        top_ = std::uint32_t(std::bit_width(std::bit_ceil(std::max(tilesX_, tilesZ_)) - 1));
        checkMemory();
        // Every level's node grid, finest first.
        std::uint32_t offset = 0;
        for (std::uint32_t level = 0; level <= top_; ++level) {
            const auto n = nodesAt(level);
            levels_.push_back({offset, n.x, n.y});
            offset += n.x * n.y;
        }
        nodes_.resize(offset);
        tileError_.assign(std::size_t(top_ + 1) * tilesX_ * tilesZ_, 0.f);
        refresh(0, 0, columns_ - 1, rows_ - 1);
        if (!weight_.empty()) {
            for (std::uint32_t level = 1; level <= top_; ++level)
                weight_.emplace_back(std::size_t(((columns_ - 1) >> level) + 1) * (((rows_ - 1) >> level) + 1));
            filter(0, 0, columns_ - 1, rows_ - 1);
        }
        const auto capacity = std::min<std::uint64_t>(settings.chunks, nodes_.size());
        slots_.assign(capacity, Slot{});
        selected_.reserve(capacity);
        pending_.reserve(capacity);
        heap_.reserve(capacity * 4 + 4);
        for (auto& node : nodes_)
            node.slot = none;
    }

    [[nodiscard]] bool empty() const noexcept { return columns_ == 0; }
    [[nodiscard]] std::uint32_t columns() const noexcept { return columns_; }
    [[nodiscard]] std::uint32_t rows() const noexcept { return rows_; }
    [[nodiscard]] float spacing() const noexcept { return spacing_; }
    [[nodiscard]] glm::vec3 origin() const noexcept { return origin_; }
    [[nodiscard]] const TerrainSettings& settings() const noexcept { return settings_; }
    [[nodiscard]] std::uint32_t levels() const noexcept { return empty() ? 0 : top_ + 1; }
    // Caller heights in metres, relative to origin.y, row-major.
    [[nodiscard]] std::span<const float> heights() const noexcept { return height_; }
    [[nodiscard]] std::uint64_t weightBytes() const noexcept {
        std::uint64_t bytes = 0;
        for (const auto& w : weight_)
            bytes += w.size() * sizeof(glm::u16vec4);
        return bytes;
    }
    // One TerrainScene or stage::TerrainModel draws a terrain: they share its chunk slots. They
    // call these; attach throws if another already draws it. A copy of a terrain is not attached.
    void attach(const void* by) {
        if (drawer_.by && drawer_.by != by)
            throw std::invalid_argument("Terrain already feeds a TerrainScene or TerrainModel. Give each its own Terrain");
        drawer_.by = by;
    }
    void detach(const void* by) noexcept {
        if (drawer_.by == by)
            drawer_.by = nullptr;
    }
    // Whether Heights::weights was given: vertex colours carry layer weights.
    [[nodiscard]] bool weighted() const noexcept { return !weight_.empty(); }
    // Layer weights a chunk of `level` carries at sample (c, r), 0 to 1. Level 0 is the caller's map;
    // each level up filters the one below with a 1-2-1 tent around its own samples.
    [[nodiscard]] glm::vec4 weight(std::uint32_t level, std::uint32_t c, std::uint32_t r) const {
        if (weight_.empty())
            return glm::vec4(1);
        const std::uint32_t s = 1u << level;
        if (level > top_ || c % s || r % s) // The clamped last row or column of a chunk.
            level = 0;
        const auto& w = weight_[level];
        const std::uint32_t wide = ((columns_ - 1) >> level) + 1;
        return glm::vec4(w[std::size_t(r >> level) * wide + (c >> level)]) / 65535.f;
    }

    // Fixed storage: every slot has the same vertex and index count.
    [[nodiscard]] std::uint32_t chunkVertices() const noexcept { return (Q_ + 1) * (Q_ + 1) + 4 * (Q_ + 1); }
    [[nodiscard]] std::uint32_t chunkIndices() const noexcept { return 6 * Q_ * Q_ + 4 * Q_ * 12; }
    [[nodiscard]] std::uint32_t chunkTriangles() const noexcept { return chunkIndices() / 3; }
    [[nodiscard]] std::uint32_t slots() const noexcept { return std::uint32_t(slots_.size()); }
    // GPU geometry for the slots: 64 bytes a vertex, 4 an index.
    [[nodiscard]] std::uint64_t vertexBytes() const noexcept {
        return std::uint64_t(slots()) * chunkVertices() * sizeof(Vertex);
    }
    [[nodiscard]] std::uint64_t indexBytes() const noexcept {
        return std::uint64_t(slots()) * chunkIndices() * sizeof(std::uint32_t);
    }
    // CPU memory the terrain itself holds: heights, error tables and the node tree.
    [[nodiscard]] std::uint64_t cpuBytes() const noexcept {
        return height_.size() * sizeof(float) + tileError_.size() * sizeof(float) + nodes_.size() * sizeof(Node) +
               slots_.size() * sizeof(Slot) + heap_.capacity() * sizeof(Entry) +
               (selected_.capacity() + pending_.capacity()) * sizeof(std::uint32_t) + weightBytes();
    }

    // Indices of one slot, for vertices starting at `base` in the scene's vertex array.
    void indices(std::uint32_t base, std::span<std::uint32_t> out) const {
        if (out.size() != chunkIndices())
            throw std::invalid_argument("Terrain indices need chunkIndices() elements");
        const auto Q = Q_, row = Q + 1;
        std::size_t n = 0;
        const auto put = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
            out[n++] = base + a;
            out[n++] = base + b;
            out[n++] = base + c;
        };
        for (std::uint32_t z = 0; z < Q; ++z)
            for (std::uint32_t x = 0; x < Q; ++x) {
                const auto v00 = z * row + x, v10 = v00 + 1, v01 = v00 + row, v11 = v01 + 1;
                put(v00, v11, v10); // Upward faces, split along the same diagonal as height().
                put(v00, v01, v11);
            }
        // Skirts hang from the four edges. Both windings, so a crack is covered from either side.
        for (std::uint32_t edge = 0; edge < 4; ++edge)
            for (std::uint32_t k = 0; k < Q; ++k) {
                const auto s0 = edgeVertex(edge, k), s1 = edgeVertex(edge, k + 1);
                const auto t0 = row * row + edge * row + k, t1 = t0 + 1;
                put(s0, s1, t1);
                put(s0, t1, t0);
                put(s0, t1, s1);
                put(s0, t0, t1);
            }
    }

    // Choose chunks for a camera and an image `viewHeight` pixels tall. Chunks that stay keep
    // their slot. New ones take free slots and are listed by pending() until written. The whole
    // terrain is always covered, in view or not, so shadows from behind the camera stay right.
    TerrainCost update(const Perspective& camera, std::uint32_t viewHeight) {
        if (viewHeight == 0)
            throw std::invalid_argument("Terrain update viewHeight must be at least 1 pixel");
        if (!camera.valid())
            throw std::invalid_argument("Terrain update needs a valid Perspective: finite eye, unit forward not "
                                        "along up, positive fovY or orthoHeight, and 0 < nearClip < farClip");
        TerrainCost cost;
        if (empty())
            return cost;
        const float scale = camera.orthographic() ? float(viewHeight) / camera.orthoHeight
                                                  : float(viewHeight) / (2 * std::tan(camera.fovY * .5f));
        const auto projected = [&](std::uint32_t id) {
            const auto& node = nodes_[id];
            if (node.error <= 0)
                return 0.f;
            if (camera.orthographic())
                return node.error * scale;
            const glm::vec3 nearest = glm::clamp(camera.eye, node.low, node.high);
            const float d = glm::length(nearest - camera.eye);
            return d > 1e-6f ? node.error * scale / d : std::numeric_limits<float>::infinity();
        };
        // Split the chunk with the largest projected error until all are within pixelError or
        // the slots run out.
        selected_.clear();
        heap_.clear();
        const auto root = index({top_, 0, 0});
        selected_.push_back(root);
        const auto consider = [&](std::uint32_t id) {
            const float e = projected(id);
            if (e > settings_.pixelError && nodeLevel(id) > 0) {
                heap_.push_back({e, id});
                std::ranges::push_heap(heap_, {}, &Entry::error);
            }
        };
        consider(root);
        std::uint32_t count = 1;
        while (!heap_.empty()) {
            std::ranges::pop_heap(heap_, {}, &Entry::error);
            const auto id = heap_.back().id;
            heap_.pop_back();
            std::uint32_t children[4];
            const auto n = childrenOf(id, children);
            if (count - 1 + n > slots()) {
                cost.limited = true;
                continue;
            }
            nodes_[id].split = true;
            count += n - 1;
            for (std::uint32_t i = 0; i < n; ++i)
                consider(children[i]);
        }
        // Collect the leaves of the cut.
        selected_.clear();
        collect(root);
        for (const auto id : selected_)
            cost.worstError = std::max(cost.worstError, projected(id));
        // Release slots of chunks no longer drawn, then place new ones.
        for (std::uint32_t s = 0; s < slots(); ++s) {
            auto& slot = slots_[s];
            if (slot.node != none && !nodes_[slot.node].keep) {
                nodes_[slot.node].slot = none;
                slot.node = none;
                slot.dirty = false;
            }
        }
        std::uint32_t free = 0;
        for (const auto id : selected_) {
            auto& node = nodes_[id];
            node.keep = false;
            if (node.slot != none)
                continue;
            while (slots_[free].node != none)
                ++free;
            node.slot = free;
            slots_[free].node = id;
            slots_[free].dirty = true;
        }
        pending_.clear();
        for (std::uint32_t s = 0; s < slots(); ++s)
            if (slots_[s].node != none && slots_[s].dirty)
                pending_.push_back(s);
        cost.shown = std::uint32_t(selected_.size());
        cost.triangles = std::uint64_t(cost.shown) * chunkTriangles();
        cost.rebuilt = std::uint32_t(pending_.size());
        cost.bytes = std::uint64_t(cost.rebuilt) * chunkVertices() * sizeof(Vertex);
        return cost;
    }

    // Slots to write before the next draw, in slot order. Cleared by written().
    [[nodiscard]] std::span<const std::uint32_t> pending() const noexcept { return pending_; }
    void written() noexcept {
        for (const auto s : pending_)
            slots_[s].dirty = false;
        pending_.clear();
    }
    [[nodiscard]] bool shown(std::uint32_t slot) const { return slots_.at(slot).node != none; }
    [[nodiscard]] std::optional<TerrainChunk> chunk(std::uint32_t slot) const {
        const auto id = slots_.at(slot).node;
        if (id == none)
            return std::nullopt;
        return describe(id);
    }
    // Write the vertices of a slot's chunk. Returns its bounds in world metres, skirts included.
    std::pair<glm::vec3, glm::vec3> write(std::uint32_t slot, std::span<Vertex> out) const {
        const auto id = slots_.at(slot).node;
        if (id == none)
            throw std::invalid_argument("Terrain slot " + std::to_string(slot) + " holds no chunk");
        return write(describe(id), out);
    }

    // Write any chunk of the tree, for tests and tools.
    std::pair<glm::vec3, glm::vec3> write(TerrainChunk chunk, std::span<Vertex> out) const {
        if (out.size() != chunkVertices())
            throw std::invalid_argument("Terrain vertices need chunkVertices() elements");
        if (empty() || chunk.level > top_ || chunk.column >= levels_[chunk.level].x ||
            chunk.row >= levels_[chunk.level].z)
            throw std::invalid_argument("Terrain chunk outside the tree");
        const std::uint32_t step = 1u << chunk.level, span = Q_ * step;
        const std::uint32_t x0 = chunk.column * span, z0 = chunk.row * span;
        const auto row = Q_ + 1;
        glm::vec3 low(std::numeric_limits<float>::max()), high(-std::numeric_limits<float>::max());
        const auto at = [&](std::uint32_t k, std::uint32_t start, std::uint32_t last) {
            return std::min(start + k * step, last);
        };
        for (std::uint32_t z = 0; z <= Q_; ++z)
            for (std::uint32_t x = 0; x <= Q_; ++x) {
                auto& v = out[z * row + x];
                v = vertex(at(x, x0, columns_ - 1), at(z, z0, rows_ - 1), step);
                low = glm::min(low, v.position);
                high = glm::max(high, v.position);
            }
        // Skirts: each hangs below its edge far enough to reach any level's surface there.
        for (std::uint32_t edge = 0; edge < 4; ++edge) {
            const float depth = skirt(chunk, edge);
            for (std::uint32_t k = 0; k <= Q_; ++k) {
                auto v = out[edgeVertex(edge, k)];
                v.position.y -= depth;
                out[row * row + edge * row + k] = v;
                low = glm::min(low, v.position);
            }
        }
        return {low, high};
    }

    // Height of the surface below a world position, in world metres, on the finest level's
    // triangles: exact at samples and matching the drawn finest surface between them.
    // Empty outside the grid.
    [[nodiscard]] std::optional<float> height(float x, float z) const {
        const auto cell = locate(x, z);
        if (!cell)
            return std::nullopt;
        return origin_.y + interpolate(*cell, [&](std::uint32_t c, std::uint32_t r) { return h(c, r); });
    }
    // Unit normal of the drawn finest surface: the vertex normals interpolated across the triangle.
    [[nodiscard]] std::optional<glm::vec3> normal(float x, float z) const {
        const auto cell = locate(x, z);
        if (!cell)
            return std::nullopt;
        const auto n = interpolate(*cell, [&](std::uint32_t c, std::uint32_t r) { return slope(c, r, 1); });
        return glm::normalize(n);
    }
    // First crossing of the finest surface along the ray, from either side, within Ray::distance.
    [[nodiscard]] std::optional<TerrainHit> raycast(const Ray& ray) const {
        if (!finite(ray.origin) || !finite(ray.direction) ||
            !(std::abs(glm::dot(ray.direction, ray.direction) - 1) < .001f) || !(ray.distance > 0) ||
            !std::isfinite(ray.distance))
            throw std::invalid_argument("Terrain raycast needs a finite ray with unit direction and positive reach");
        if (empty())
            return std::nullopt;
        // Grid space: x and z in samples, y in world metres. t stays world distance.
        const glm::dvec3 o((double(ray.origin.x) - origin_.x) / spacing_, ray.origin.y,
                           (double(ray.origin.z) - origin_.z) / spacing_);
        const glm::dvec3 d(double(ray.direction.x) / spacing_, ray.direction.y, double(ray.direction.z) / spacing_);
        double t0 = 0, t1 = ray.distance;
        const glm::dvec3 lo(0, origin_.y + lowest_ - 1e-3, 0), hi(columns_ - 1, origin_.y + highest_ + 1e-3, rows_ - 1);
        for (int a = 0; a < 3; ++a) {
            if (d[a] == 0) {
                if (o[a] < lo[a] || o[a] > hi[a])
                    return std::nullopt;
                continue;
            }
            double ta = (lo[a] - o[a]) / d[a], tb = (hi[a] - o[a]) / d[a];
            if (ta > tb)
                std::swap(ta, tb);
            t0 = std::max(t0, ta);
            t1 = std::min(t1, tb);
        }
        if (t0 > t1)
            return std::nullopt;
        // Walk the cells the ray's ground track crosses (Amanatides and Woo).
        const auto start = o + d * t0;
        long cx = std::clamp(long(std::floor(start.x)), 0L, long(columns_) - 2);
        long cz = std::clamp(long(std::floor(start.z)), 0L, long(rows_) - 2);
        const int sx = d.x > 0 ? 1 : -1, sz = d.z > 0 ? 1 : -1;
        const double inf = std::numeric_limits<double>::infinity();
        const auto next = [&](double p, long c, int s, double v) {
            if (v == 0)
                return inf;
            const double boundary = s > 0 ? double(c + 1) : double(c);
            return (boundary - p) / v;
        };
        double tx = d.x == 0 ? inf : t0 + next(start.x, cx, sx, d.x), tz = d.z == 0 ? inf : t0 + next(start.z, cz, sz, d.z);
        const double dx = d.x == 0 ? inf : std::abs(1 / d.x), dz = d.z == 0 ? inf : std::abs(1 / d.z);
        double best = inf;
        glm::dvec3 bary{};
        std::uint32_t bestCell = 0;
        bool second = false;
        for (;;) {
            for (int tri = 0; tri < 2; ++tri) {
                glm::dvec3 w;
                const double t = intersect(ray, std::uint32_t(cx), std::uint32_t(cz), tri, w);
                if (t >= 0 && t <= ray.distance && t < best) {
                    best = t;
                    bary = w;
                    bestCell = std::uint32_t(cz) * columns_ + std::uint32_t(cx);
                    second = tri == 1;
                }
            }
            const double leave = std::min(tx, tz);
            if (best <= leave + 1e-9 || leave > t1)
                break;
            if (tx < tz) {
                cx += sx;
                tx += dx;
            } else {
                cz += sz;
                tz += dz;
            }
            if (cx < 0 || cz < 0 || cx > long(columns_) - 2 || cz > long(rows_) - 2)
                break;
        }
        if (best == inf)
            return std::nullopt;
        const auto c = bestCell % columns_, r = bestCell / columns_;
        const std::array<glm::uvec2, 3> corners = second ? std::array<glm::uvec2, 3>{{{c, r}, {c, r + 1}, {c + 1, r + 1}}}
                                                         : std::array<glm::uvec2, 3>{{{c, r}, {c + 1, r + 1}, {c + 1, r}}};
        glm::vec3 n(0);
        for (int i = 0; i < 3; ++i)
            n += float(bary[i]) * slope(corners[i].x, corners[i].y, 1);
        return TerrainHit{float(best), ray.origin + ray.direction * float(best), glm::normalize(n)};
    }

    // World position of sample (c, r) exactly as the chunks draw it.
    [[nodiscard]] glm::vec3 position(std::uint32_t c, std::uint32_t r) const {
        return {origin_.x + float(c) * spacing_, origin_.y + h(c, r), origin_.z + float(r) * spacing_};
    }

    // Replace a rectangle of heights: `columns` by `rows` samples from (column, row), row-major,
    // in metres relative to origin.y. Chunks it touches are written again at the next update.
    // Throws std::invalid_argument naming the field before anything changes.
    std::uint32_t edit(std::uint32_t column, std::uint32_t row, std::uint32_t columns, std::uint32_t rows,
                       std::span<const float> metres) {
        region(column, row, columns, rows, "edit");
        if (metres.size() != std::size_t(columns) * rows)
            throw std::invalid_argument("Terrain edit metres has " + std::to_string(metres.size()) +
                                        " values for a region of " + std::to_string(std::size_t(columns) * rows));
        for (std::size_t i = 0; i < metres.size(); ++i)
            checkHeight(metres[i], "Terrain edit metres", i);
        for (std::uint32_t r = 0; r < rows; ++r)
            std::ranges::copy(metres.subspan(std::size_t(r) * columns, columns),
                              height_.begin() + std::ptrdiff_t(std::size_t(row + r) * columns_ + column));
        refresh(column, row, column + columns - 1, row + rows - 1);
        // Vertices and their normals read one finest sample around. A skirt reads every level's
        // surface along its edge, and a level's surface there moves only where the edit holds
        // one of that level's lattice samples: up to one cell of the coarsest such level away.
        const std::uint32_t c1 = column + columns - 1, r1 = row + rows - 1;
        std::uint32_t coarsest = 0;
        for (std::uint32_t level = top_; level > 0; --level) {
            const std::uint32_t s = 1u << level;
            const bool across = (column + s - 1) / s * s <= c1 || c1 == columns_ - 1;
            const bool along = (row + s - 1) / s * s <= r1 || r1 == rows_ - 1;
            if (across && along) {
                coarsest = level;
                break;
            }
        }
        return markEdit(column, row, c1, r1, coarsest);
    }

  private:
    void region(std::uint32_t column, std::uint32_t row, std::uint32_t columns, std::uint32_t rows,
                const char* what) const {
        if (empty() || columns == 0 || rows == 0 || column >= columns_ || row >= rows_ ||
            columns > columns_ - column || rows > rows_ - row)
            throw std::invalid_argument(std::string("Terrain ") + what + " region (column " + std::to_string(column) +
                                        ", row " + std::to_string(row) + ", " + std::to_string(columns) + " by " +
                                        std::to_string(rows) + ") lies outside the " + std::to_string(columns_) +
                                        " by " + std::to_string(rows_) + " grid");
    }
    // Mark drawn chunks within `reach(level)` samples of a rectangle for rewriting.
    template <class Reach>
    std::uint32_t mark(std::uint32_t column, std::uint32_t row, std::uint32_t columns, std::uint32_t rows,
                       Reach&& reachOf) {
        std::uint32_t marked = 0;
        for (auto& slot : slots_) {
            if (slot.node == none)
                continue;
            const auto c = describe(slot.node);
            const std::int64_t span = std::int64_t(Q_) << c.level, reach = reachOf(c.level);
            const std::int64_t x0 = c.column * span - reach, x1 = (c.column + 1) * span + reach;
            const std::int64_t z0 = c.row * span - reach, z1 = (c.row + 1) * span + reach;
            if (x1 >= column && x0 <= std::int64_t(column + columns - 1) && z1 >= row &&
                z0 <= std::int64_t(row + rows - 1)) {
                marked += !slot.dirty;
                slot.dirty = true;
            }
        }
        pending_.clear();
        for (std::uint32_t s = 0; s < slots(); ++s)
            if (slots_[s].node != none && slots_[s].dirty)
                pending_.push_back(s);
        return marked;
    }
    // Mark drawn chunks whose vertices read the edited samples c0..c1, r0..r1 (their normals
    // read one sample around), or whose skirts read a level's surface that moved: within one
    // cell of a level's lattice sample in the edit, for levels up to `coarsest`.
    std::uint32_t markEdit(std::int64_t c0, std::int64_t r0, std::int64_t c1, std::int64_t r1, std::uint32_t coarsest) {
        const std::int64_t lastC = columns_ - 1, lastR = rows_ - 1;
        // Whether a lattice of step s from lo, plus the clamped hi, has a point in [a, b].
        const auto lattice = [](std::int64_t a, std::int64_t b, std::int64_t lo, std::int64_t hi, std::int64_t s) {
            const std::int64_t from = std::max(a, lo), to = std::min(b, hi);
            return from <= to && (lo + (from - lo + s - 1) / s * s <= to || to == hi);
        };
        // The level's lattice samples inside [a, b], as a range, or empty.
        const auto inside = [](std::int64_t a, std::int64_t b, std::int64_t last, std::int64_t s) {
            std::int64_t lo = (a + s - 1) / s * s, hi = b / s * s;
            if (b == last) {
                hi = b;
                lo = std::min(lo, b);
            }
            return std::pair{lo, hi};
        };
        std::uint32_t marked = 0;
        for (auto& slot : slots_) {
            if (slot.node == none)
                continue;
            const auto c = describe(slot.node);
            const std::int64_t span = std::int64_t(Q_) << c.level, step = std::int64_t(1) << c.level;
            const std::int64_t x0 = c.column * span, z0 = c.row * span;
            const std::int64_t x1 = std::min(x0 + span, lastC), z1 = std::min(z0 + span, lastR);
            bool hit = lattice(c0 - 1, c1 + 1, x0, x1, step) && lattice(r0 - 1, r1 + 1, z0, z1, step);
            for (std::uint32_t level = 0; level <= coarsest && !hit; ++level) {
                const std::int64_t s = std::int64_t(1) << level;
                const auto [a, b] = inside(c0, c1, lastC, s);
                const auto [e, f] = inside(r0, r1, lastR, s);
                if (a > b || e > f)
                    continue;
                // Edge samples that read them lie strictly within one cell: an open rectangle.
                const std::int64_t A = a - s, B = b + s, C = e - s, D = f + s;
                const bool meets = A < x1 && B > x0 && C < z1 && D > z0;
                const bool within = A >= x0 && B <= x1 && C >= z0 && D <= z1;
                hit = meets && !within;
            }
            if (hit) {
                marked += !slot.dirty;
                slot.dirty = true;
            }
        }
        pending_.clear();
        for (std::uint32_t s = 0; s < slots(); ++s)
            if (slots_[s].node != none && slots_[s].dirty)
                pending_.push_back(s);
        return marked;
    }
    void checkMemory() const {
        std::uint64_t nodes = 0;
        for (std::uint32_t level = 0; level <= top_; ++level) {
            const auto n = nodesAt(level);
            nodes += std::uint64_t(n.x) * n.y;
        }
        const std::uint64_t slots = std::min<std::uint64_t>(settings_.chunks, nodes);
        const std::uint64_t geometry = slots * (std::uint64_t(chunkVertices()) * sizeof(Vertex) +
                                                std::uint64_t(chunkIndices()) * sizeof(std::uint32_t));
        if (geometry > maxSlotBytes)
            throw std::invalid_argument("Terrain slots need " + std::to_string(geometry >> 20) +
                                        " MiB of vertices and indices at TerrainSettings::chunks = " +
                                        std::to_string(settings_.chunks) + " and TerrainSettings::chunk = " +
                                        std::to_string(Q_) + "; the limit is 128 MiB. Lower either");
    }
    // Rebuild the coarser weight levels over a rectangle of finest samples changed.
    void filter(std::uint32_t c0, std::uint32_t r0, std::uint32_t c1, std::uint32_t r1) {
        for (std::uint32_t level = 1; level < weight_.size(); ++level) {
            const std::uint32_t wide = ((columns_ - 1) >> level) + 1, tall = ((rows_ - 1) >> level) + 1;
            const std::uint32_t below = ((columns_ - 1) >> (level - 1)) + 1, belowTall = ((rows_ - 1) >> (level - 1)) + 1;
            // Entries of the level below c0..c1 changed; this level's i reads 2i - 1 to 2i + 1.
            c0 = c0 / 2;
            r0 = r0 / 2;
            c1 = std::min((c1 + 1) / 2, wide - 1);
            r1 = std::min((r1 + 1) / 2, tall - 1);
            const auto& from = weight_[level - 1];
            auto& to = weight_[level];
            for (std::uint32_t j = r0; j <= r1; ++j)
                for (std::uint32_t i = c0; i <= c1; ++i) {
                    glm::vec4 sum(0);
                    float total = 0;
                    for (int dj = -1; dj <= 1; ++dj)
                        for (int di = -1; di <= 1; ++di) {
                            const std::int64_t x = std::int64_t(2 * i) + di, z = std::int64_t(2 * j) + dj;
                            if (x < 0 || z < 0 || x >= below || z >= belowTall)
                                continue;
                            const float k = float((2 - std::abs(di)) * (2 - std::abs(dj)));
                            sum += k * glm::vec4(from[std::size_t(z) * below + std::size_t(x)]);
                            total += k;
                        }
                    to[std::size_t(j) * wide + i] = glm::u16vec4(glm::round(sum / total));
                }
        }
    }

  public:

    // Replace layer weights over a rectangle of samples: RGBA8, 4 bytes a sample, row-major in the
    // rectangle. Checks everything first and changes nothing on failure. Marks the drawn chunks
    // whose colours change, like edit(). Returns how many it marked.
    std::uint32_t paint(std::uint32_t column, std::uint32_t row, std::uint32_t columns, std::uint32_t rows,
                        std::span<const std::uint8_t> rgba) {
        if (weight_.empty())
            throw std::invalid_argument("Terrain paint needs a terrain built with Heights::weights");
        region(column, row, columns, rows, "paint");
        if (rgba.size() != 4 * std::size_t(columns) * rows)
            throw std::invalid_argument("Terrain paint rgba has " + std::to_string(rgba.size()) +
                                        " bytes for a region of " + std::to_string(std::size_t(columns) * rows) +
                                        " samples; RGBA8 needs 4 a sample");
        for (std::uint32_t r = 0; r < rows; ++r)
            for (std::uint32_t c = 0; c < columns; ++c)
                for (int k = 0; k < 4; ++k)
                    weight_[0][std::size_t(row + r) * columns_ + column + c][k] =
                        std::uint16_t(rgba[4 * (std::size_t(r) * columns + c) + std::size_t(k)] * 257u);
        filter(column, row, column + columns - 1, row + rows - 1);
        // A level-L weight reads the level below one of its samples each way, and so on down:
        // 2^(L-1) + ... + 1 = 2^L - 1 finest samples.
        return mark(column, row, columns, rows, [](std::uint32_t level) { return (std::int64_t(1) << level) - 1; });
    }

    // Largest vertical distance in metres between a chunk's mesh and the finest surface over
    // the chunk and every finer chunk inside it.
    [[nodiscard]] float error(TerrainChunk chunk) const { return nodes_.at(index(chunk)).error; }
    // Height of a chunk's level-`level` surface on the lines of the grid, as the chunks draw it.
    // The surface a level draws, at sample (c, r), in metres relative to origin.y: the level's
    // lattice heights split along the same diagonal as every chunk.
    [[nodiscard]] float levelHeight(std::uint32_t level, std::uint32_t c, std::uint32_t r) const {
        const std::uint32_t s = 1u << level;
        std::uint32_t c0 = c / s * s, r0 = r / s * s;
        std::uint32_t c1 = std::min(c0 + s, columns_ - 1), r1 = std::min(r0 + s, rows_ - 1);
        if (c0 == columns_ - 1)
            c1 = c0;
        if (r0 == rows_ - 1)
            r1 = r0;
        const float u = c1 == c0 ? 0.f : float(c - c0) / float(c1 - c0);
        const float v = r1 == r0 ? 0.f : float(r - r0) / float(r1 - r0);
        const float h00 = h(c0, r0), h10 = h(c1, r0), h01 = h(c0, r1), h11 = h(c1, r1);
        return u >= v ? h00 + u * (h10 - h00) + v * (h11 - h10) : h00 + v * (h01 - h00) + u * (h11 - h01);
    }

  private:
    struct Node {
        float error = 0;
        glm::vec3 low{0}, high{0};
        std::uint32_t slot = UINT32_MAX;
        bool split = false, keep = false;
    };
    struct Slot {
        std::uint32_t node = UINT32_MAX;
        bool dirty = false;
    };
    struct Entry {
        float error;
        std::uint32_t id;
    };
    struct Level {
        std::uint32_t offset, x, z;
    };
    struct Cell {
        std::uint32_t c, r;
        float u, v;
    };

    TerrainSettings settings_;
    std::uint32_t columns_ = 0, rows_ = 0, Q_ = 32, tilesX_ = 0, tilesZ_ = 0, top_ = 0;
    float spacing_ = 1, lowest_ = 0, highest_ = 0;
    glm::vec3 origin_{0};
    std::vector<float> height_;
    std::vector<std::vector<glm::u16vec4>> weight_; // [level][sample of the level], 65535 = 1.
    struct Drawer {
        const void* by = nullptr;
        Drawer() = default;
        Drawer(const Drawer&) noexcept {}
        Drawer& operator=(const Drawer&) noexcept { return *this; }
    } drawer_;
    std::vector<float> tileError_; // [level][tile]: the level's mesh against the finest, over one leaf tile.
    std::vector<Level> levels_;
    std::vector<Node> nodes_;
    std::vector<Slot> slots_;
    std::vector<std::uint32_t> selected_, pending_;
    std::vector<Entry> heap_;

    static bool finite(glm::vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
    static void checkSettings(const TerrainSettings& s) {
        if (s.chunk != 8 && s.chunk != 16 && s.chunk != 32 && s.chunk != 64 && s.chunk != 128)
            throw std::invalid_argument("TerrainSettings::chunk must be 8, 16, 32, 64 or 128 quads");
        if (!(s.pixelError >= .05f && s.pixelError <= 64))
            throw std::invalid_argument("TerrainSettings::pixelError must be from 0.05 to 64 pixels");
        if (s.chunks < 1 || s.chunks > 4096)
            throw std::invalid_argument("TerrainSettings::chunks must be from 1 to 4096");
        if (!(s.tiling > 0) || !std::isfinite(s.tiling) || s.tiling > 1e6f)
            throw std::invalid_argument("TerrainSettings::tiling must be a positive number of metres");
    }
    static void checkHeight(float value, const char* field, std::size_t i) {
        if (!std::isfinite(value) || std::abs(value) > maxHeight)
            throw std::invalid_argument(std::string(field) + "[" + std::to_string(i) +
                                        "] must be finite and within 100000 metres");
    }
    static void checkGrid(const Heights& g) {
        if ((g.columns == 0) != (g.rows == 0) || g.columns == 1 || g.rows == 1)
            throw std::invalid_argument("Terrain Heights::columns and Heights::rows must both be 0 or both at least 2");
        if (g.columns > maxSide || g.rows > maxSide || std::uint64_t(g.columns) * g.rows > maxSamples)
            throw std::invalid_argument("Terrain Heights::columns and Heights::rows allow at most 16385 a side and "
                                        "67108864 samples");
        if (!(g.spacing > 0) || !std::isfinite(g.spacing) || g.spacing > 1e4f)
            throw std::invalid_argument("Terrain Heights::spacing must be positive, finite metres");
        if (!finite(g.origin) || glm::any(glm::greaterThan(glm::abs(g.origin), glm::vec3(1e7f))))
            throw std::invalid_argument("Terrain Heights::origin must be finite and within 10000 km");
        const std::size_t n = std::size_t(g.columns) * g.rows;
        if (!g.metres.empty() && !g.codes.empty())
            throw std::invalid_argument("Terrain Heights takes metres or codes, not both");
        if (n && g.metres.size() != n && g.codes.size() != n)
            throw std::invalid_argument("Terrain Heights::metres or Heights::codes must hold columns * rows = " +
                                        std::to_string(n) + " samples");
        if (!n && (!g.metres.empty() || !g.codes.empty()))
            throw std::invalid_argument("Terrain Heights::metres and Heights::codes must be empty for an empty grid");
        if (!g.codes.empty() && (!(g.metresPerCode > 0) || !std::isfinite(g.metresPerCode) ||
                                 65535.f * g.metresPerCode > maxHeight))
            throw std::invalid_argument("Terrain Heights::metresPerCode must be positive and keep heights within 100000 metres");
        if (!g.metres.empty())
            for (std::size_t i = 0; i < n; ++i)
                checkHeight(g.metres[i], "Terrain Heights::metres", i);
        if (!g.weights.empty() && g.weights.size() != 4 * n)
            throw std::invalid_argument("Terrain Heights::weights has " + std::to_string(g.weights.size()) +
                                        " bytes; RGBA8 at one texel a sample needs 4 * columns * rows = " +
                                        std::to_string(4 * n));
        if (n && (float(g.columns - 1) * g.spacing > 2e7f || float(g.rows - 1) * g.spacing > 2e7f))
            throw std::invalid_argument("Terrain Heights::spacing times the grid size must stay within 20000 km");
    }
    static float sample(const Heights& g, std::size_t i) {
        return g.metres.empty() ? float(g.codes[i]) * g.metresPerCode : g.metres[i];
    }

    [[nodiscard]] float h(std::uint32_t c, std::uint32_t r) const { return height_[std::size_t(r) * columns_ + c]; }
    [[nodiscard]] glm::uvec2 nodesAt(std::uint32_t level) const {
        const std::uint32_t tiles = 1u << level;
        return {(tilesX_ + tiles - 1) / tiles, (tilesZ_ + tiles - 1) / tiles};
    }
    [[nodiscard]] std::uint32_t index(TerrainChunk c) const {
        if (c.level > top_ || c.column >= levels_[c.level].x || c.row >= levels_[c.level].z)
            throw std::invalid_argument("Terrain chunk outside the tree");
        const auto& l = levels_[c.level];
        return l.offset + c.row * l.x + c.column;
    }
    [[nodiscard]] std::uint32_t nodeLevel(std::uint32_t id) const {
        std::uint32_t level = 0;
        while (level < top_ && id >= levels_[level + 1].offset)
            ++level;
        return level;
    }
    [[nodiscard]] TerrainChunk describe(std::uint32_t id) const {
        const auto level = nodeLevel(id);
        const auto& l = levels_[level];
        const auto local = id - l.offset;
        return {level, local % l.x, local / l.x};
    }
    std::uint32_t childrenOf(std::uint32_t id, std::uint32_t (&out)[4]) const {
        const auto c = describe(id);
        std::uint32_t n = 0;
        if (c.level == 0)
            return 0;
        const auto& l = levels_[c.level - 1];
        for (std::uint32_t dz = 0; dz < 2; ++dz)
            for (std::uint32_t dx = 0; dx < 2; ++dx) {
                const auto x = 2 * c.column + dx, z = 2 * c.row + dz;
                if (x < l.x && z < l.z)
                    out[n++] = l.offset + z * l.x + x;
            }
        return n;
    }
    void collect(std::uint32_t id) {
        auto& node = nodes_[id];
        if (!node.split) {
            node.keep = true;
            selected_.push_back(id);
            return;
        }
        node.split = false;
        std::uint32_t children[4];
        const auto n = childrenOf(id, children);
        for (std::uint32_t i = 0; i < n; ++i)
            collect(children[i]);
    }
    [[nodiscard]] std::uint32_t edgeVertex(std::uint32_t edge, std::uint32_t k) const {
        const auto row = Q_ + 1;
        switch (edge) {
        case 0: return k;                    // z = first row, along +x
        case 1: return k * row + Q_;         // x = last column, along +z
        case 2: return Q_ * row + k;         // z = last row, along +x
        default: return k * row;             // x = first column, along +z
        }
    }

    // Slopes over `step` samples either side, clamped at the border. Returns an unnormalized
    // normal (-dh/dx, 1, -dh/dz).
    [[nodiscard]] glm::vec3 slope(std::uint32_t c, std::uint32_t r, std::uint32_t step) const {
        const auto left = std::min(c, step), right = std::min(columns_ - 1 - c, step);
        const auto down = std::min(r, step), up = std::min(rows_ - 1 - r, step);
        const float dx = (h(c + right, r) - h(c - left, r)) / (float(left + right) * spacing_);
        const float dz = (h(c, r + up) - h(c, r - down)) / (float(down + up) * spacing_);
        return glm::normalize(glm::vec3(-dx, 1, -dz));
    }
    // Normals come from the finest heights at every level, so the vertices two chunks of
    // different levels share get the same normal and lighting does not step at the border.
    [[nodiscard]] Vertex vertex(std::uint32_t c, std::uint32_t r, std::uint32_t step) const {
        const auto n = slope(c, r, 1);
        // Tangent along +x in the surface. u follows +x and v follows +z, so the bitangent
        // cross(n, t) * w must point along +z: w = -1.
        auto t = glm::vec3(1, 0, 0) - n * n.x;
        t = glm::normalize(t);
        const auto p = position(c, r);
        const glm::vec2 uv(float(c) * spacing_ / settings_.tiling, float(r) * spacing_ / settings_.tiling);
        return {p, n, uv, glm::vec4(t, -1), weight(std::uint32_t(std::countr_zero(step)), c, r)};
    }

    [[nodiscard]] std::optional<Cell> locate(float x, float z) const {
        if (empty() || !std::isfinite(x) || !std::isfinite(z))
            return std::nullopt;
        const double fx = (double(x) - origin_.x) / spacing_, fz = (double(z) - origin_.z) / spacing_;
        if (fx < 0 || fz < 0 || fx > columns_ - 1 || fz > rows_ - 1)
            return std::nullopt;
        const auto c = std::min(std::uint32_t(fx), columns_ - 2), r = std::min(std::uint32_t(fz), rows_ - 2);
        return Cell{c, r, float(fx - c), float(fz - r)};
    }
    template <class F>
    [[nodiscard]] auto interpolate(const Cell& cell, F&& f) const -> std::invoke_result_t<F&, std::uint32_t, std::uint32_t> {
        const auto c = cell.c, r = cell.r;
        const float u = cell.u, v = cell.v;
        if (u >= v) // Triangle (00, 11, 10)
            return f(c, r) * (1 - u) + f(c + 1, r) * (u - v) + f(c + 1, r + 1) * v;
        return f(c, r) * (1 - v) + f(c, r + 1) * (v - u) + f(c + 1, r + 1) * u; // (00, 01, 11)
    }
    // Ray against one triangle of a finest cell, in double precision on the drawn positions.
    // Returns the distance or -1. `w` receives the barycentric weights of the corners in the
    // order (00, 11, 10) or (00, 01, 11).
    [[nodiscard]] double intersect(const Ray& ray, std::uint32_t c, std::uint32_t r, int tri, glm::dvec3& w) const {
        const glm::dvec3 a(position(c, r));
        const glm::dvec3 b(tri == 0 ? position(c + 1, r + 1) : position(c, r + 1));
        const glm::dvec3 d3(tri == 0 ? position(c + 1, r) : position(c + 1, r + 1));
        return triangle(glm::dvec3(ray.origin), glm::dvec3(ray.direction), a, b, d3, w);
    }

  public:
    // Möller and Trumbore, inclusive edges, both sides. The tests check it against a plane and
    // edge test of their own.
    static double triangle(glm::dvec3 o, glm::dvec3 d, glm::dvec3 a, glm::dvec3 b, glm::dvec3 c, glm::dvec3& w) {
        const auto e1 = b - a, e2 = c - a;
        const auto p = glm::cross(d, e2);
        const double det = glm::dot(e1, p);
        if (det == 0)
            return -1;
        const double inv = 1 / det;
        const auto s = o - a;
        const double u = glm::dot(s, p) * inv;
        if (u < 0 || u > 1)
            return -1;
        const auto q = glm::cross(s, e1);
        const double v = glm::dot(d, q) * inv;
        if (v < 0 || u + v > 1)
            return -1;
        const double t = glm::dot(e2, q) * inv;
        w = {1 - u - v, u, v};
        return t >= 0 ? t : -1;
    }

  private:
    // How far the skirt on `edge` of a chunk hangs below its edge, in metres: down to the lowest
    // surface any level draws along that edge, plus one cell of the chunk's level so a crack
    // of less than a pixel is covered too. Zero on the border of the grid, where nothing joins.
    [[nodiscard]] float skirt(TerrainChunk chunk, std::uint32_t edge) const {
        const std::uint32_t step = 1u << chunk.level, span = Q_ * step;
        const std::uint32_t x0 = chunk.column * span, z0 = chunk.row * span;
        const std::uint32_t x1 = std::min(x0 + span, columns_ - 1), z1 = std::min(z0 + span, rows_ - 1);
        const bool alongX = edge == 0 || edge == 2;
        const std::uint32_t line = edge == 0 ? z0 : edge == 1 ? x1 : edge == 2 ? z1 : x0;
        if ((alongX && (line == 0 || line == rows_ - 1)) || (!alongX && (line == 0 || line == columns_ - 1)))
            return 0;
        const std::uint32_t from = alongX ? x0 : z0, to = alongX ? x1 : z1;
        float depth = 0;
        for (std::uint32_t p = from; p <= to; ++p) {
            const auto c = alongX ? p : line, r = alongX ? line : p;
            const float mine = levelHeight(chunk.level, c, r);
            float lowest = mine;
            for (std::uint32_t level = 0; level <= top_; ++level)
                lowest = std::min(lowest, levelHeight(level, c, r));
            depth = std::max(depth, mine - lowest);
        }
        return depth + float(step) * spacing_;
    }

    // Recompute tile errors, node errors and node bounds over a rectangle of samples.
    void refresh(std::uint32_t c0, std::uint32_t r0, std::uint32_t c1, std::uint32_t r1) {
        // First and last item of size `size` holding samples [a, b], items sharing their end sample.
        const auto items = [](std::uint32_t a, std::uint32_t b, std::uint32_t size, std::uint32_t count) {
            return glm::uvec2((a > 0 ? a - 1 : 0) / size, std::min(count - 1, b / size));
        };
        for (std::uint32_t level = 0; level <= top_; ++level) {
            const std::uint32_t s = 1u << level;
            // Samples whose level surface changed: the level cells around the region.
            const std::uint32_t a0 = c0 > 0 ? (c0 - 1) / s * s : 0, b0 = r0 > 0 ? (r0 - 1) / s * s : 0;
            const std::uint32_t a1 = std::min(columns_ - 1, (c1 / s + 1) * s), b1 = std::min(rows_ - 1, (r1 / s + 1) * s);
            const auto tx = items(a0, a1, Q_, tilesX_), tz = items(b0, b1, Q_, tilesZ_);
            for (std::uint32_t z = tz.x; z <= tz.y; ++z)
                for (std::uint32_t x = tx.x; x <= tx.y; ++x) {
                    float worst = 0;
                    if (level > 0) {
                        const std::uint32_t xa = x * Q_, za = z * Q_;
                        const std::uint32_t xb = std::min(xa + Q_, columns_ - 1), zb = std::min(za + Q_, rows_ - 1);
                        for (std::uint32_t r = za; r <= zb; ++r)
                            for (std::uint32_t c = xa; c <= xb; ++c)
                                worst = std::max(worst, std::abs(levelHeight(level, c, r) - h(c, r)));
                    }
                    tileError_[(std::size_t(level) * tilesZ_ + z) * tilesX_ + x] = worst;
                }
            // Nodes over those samples. Children were refreshed at the level below.
            const auto& l = levels_[level];
            const auto nx = items(a0, a1, Q_ * s, l.x), nz = items(b0, b1, Q_ * s, l.z);
            for (std::uint32_t z = nz.x; z <= nz.y; ++z)
                for (std::uint32_t x = nx.x; x <= nx.y; ++x) {
                    const auto id = l.offset + z * l.x + x;
                    auto& node = nodes_[id];
                    float worst = 0, low = std::numeric_limits<float>::max(), high = -low;
                    const std::uint32_t t0x = x * s, t0z = z * s;
                    const std::uint32_t t1x = std::min(tilesX_, t0x + s), t1z = std::min(tilesZ_, t0z + s);
                    for (std::uint32_t tz2 = t0z; tz2 < t1z; ++tz2)
                        for (std::uint32_t tx2 = t0x; tx2 < t1x; ++tx2)
                            worst = std::max(worst, tileError_[(std::size_t(level) * tilesZ_ + tz2) * tilesX_ + tx2]);
                    const std::uint32_t span = Q_ * s;
                    const std::uint32_t xa = x * span, za = z * span;
                    const std::uint32_t xb = std::min(xa + span, columns_ - 1), zb = std::min(za + span, rows_ - 1);
                    if (level == 0) {
                        for (std::uint32_t r = za; r <= zb; ++r)
                            for (std::uint32_t c = xa; c <= xb; ++c) {
                                low = std::min(low, h(c, r));
                                high = std::max(high, h(c, r));
                            }
                    } else {
                        std::uint32_t children[4];
                        const auto n = childrenOf(id, children);
                        for (std::uint32_t i = 0; i < n; ++i) {
                            const auto& child = nodes_[children[i]];
                            worst = std::max(worst, child.error);
                            low = std::min(low, child.low.y - origin_.y);
                            high = std::max(high, child.high.y - origin_.y);
                        }
                    }
                    node.error = worst;
                    node.low = {origin_.x + float(xa) * spacing_, origin_.y + low, origin_.z + float(za) * spacing_};
                    node.high = {origin_.x + float(xb) * spacing_, origin_.y + high, origin_.z + float(zb) * spacing_};
                }
        }
        lowest_ = nodes_.back().low.y - origin_.y;
        highest_ = nodes_.back().high.y - origin_.y;
    }
};

// A device that can redraw terrain: chunks change through edit(SceneEdit). The forward
// gpu::Device has no edit() and would keep the first chunks it uploaded, so it is refused.
template <class Device>
concept TerrainDevice = requires(Device& device) { device.edit(SceneEdit{}); };

// Refuse a device that cannot follow terrain chunks, by name, before anything is sent.
// TerrainScene::sync calls it. With stage::TerrainModel, call it once after making the
// pipeline. A device with editable() (gpu::Pipeline) is asked whether it takes scene edits:
// ray tracing, Quality::computeBend and Quality::materialMaps refuse them.
template <class Device> void checkTerrainDevice(const Device& device) {
    static_assert(TerrainDevice<Device>, "Terrain needs a device with edit(SceneEdit), such as gpu::Pipeline. "
                                         "The forward gpu::Device cannot redraw terrain chunks");
    if constexpr (requires { bool(device.editable()); })
        if (!device.editable())
            throw std::invalid_argument("Terrain chunks change through scene edits, which need Tracing::raster, "
                                        "Quality::computeBend = false and Quality::materialMaps = false");
}

// Terrain slots in a caller-owned scene: one node, one draw and one block of vertices and indices
// for each slot, appended at construction. Create it before the renderer or device that draws
// the scene. Keep the scene and the terrain alive and at the same address while it is used.
// Hidden slots have their node made invisible. Do not move the nodes: the terrain is placed by
// Heights::origin, and update() throws if a node's transform is not the identity.
class TerrainScene {
  public:
    TerrainScene(Scene& scene, Terrain& terrain, std::uint32_t material) : scene_(scene), terrain_(terrain) {
        if (material >= scene.materials.size())
            throw std::invalid_argument("TerrainScene material index is not in the scene");
        if (scene.materials[material].doubleSided || scene.materials[material].blend)
            throw std::invalid_argument("TerrainScene material " + scene.materials[material].name +
                                        " must be opaque and single-sided: skirts are wound both ways");
        if (scene.deform.firstDraw != UINT32_MAX || scene.deform.firstVertex != UINT32_MAX)
            throw std::invalid_argument("TerrainScene must be added before the scene's animated range");
        const auto slots = terrain.slots(), V = terrain.chunkVertices(), I = terrain.chunkIndices();
        if (!slots)
            return;
        terrain.attach(this); // Throws before the scene changes; attached again below.
        terrain.detach(this);
        firstNode_ = std::uint32_t(scene.nodes.size());
        firstDraw_ = std::uint32_t(scene.draws.size());
        firstVertex_ = std::uint32_t(scene.vertices.size());
        firstIndex_ = std::uint32_t(scene.indices.size());
        const Vertex rest{terrain.origin(), {0, 1, 0}, {0, 0}, {1, 0, 0, -1}, glm::vec4(1)};
        scene.vertices.resize(scene.vertices.size() + std::size_t(slots) * V, rest);
        scene.indices.resize(scene.indices.size() + std::size_t(slots) * I);
        for (std::uint32_t s = 0; s < slots; ++s) {
            terrain.indices(firstVertex_ + s * V,
                            std::span(scene.indices).subspan(firstIndex_ + std::size_t(s) * I, I));
            scene.nodes.push_back({"Terrain chunk", -1, glm::mat4(1), glm::mat4(1), false});
            scene.draws.push_back({firstNode_ + s, material, firstIndex_ + s * I, I, terrain.origin(), terrain.origin()});
        }
        vertexRanges_.reserve(slots);
        drawRanges_.reserve(slots);
        terrain.attach(this);
    }
    ~TerrainScene() { terrain_.detach(this); }
    TerrainScene(const TerrainScene&) = delete;
    TerrainScene& operator=(const TerrainScene&) = delete;

    [[nodiscard]] std::uint32_t firstDraw() const noexcept { return firstDraw_; }
    [[nodiscard]] std::uint32_t firstNode() const noexcept { return firstNode_; }

    // Choose detail for the view and write the chunks that changed into the scene. Call between
    // frames, then send edit() to the device before drawing (or call sync).
    TerrainCost update(const Perspective& camera, std::uint32_t viewHeight) {
        checkNodes();
        auto cost = terrain_.update(camera, viewHeight);
        apply();
        return cost;
    }
    // Change heights. Throws before anything changes; the last terrain keeps drawing.
    TerrainCost edit(std::uint32_t column, std::uint32_t row, std::uint32_t columns, std::uint32_t rows,
                     std::span<const float> metres) {
        (void)terrain_.edit(column, row, columns, rows, metres);
        return changed();
    }
    // Change layer weights (Terrain::paint). Throws before anything changes.
    TerrainCost paint(std::uint32_t column, std::uint32_t row, std::uint32_t columns, std::uint32_t rows,
                      std::span<const std::uint8_t> rgba) {
        (void)terrain_.paint(column, row, columns, rows, rgba);
        return changed();
    }

  private:
    TerrainCost changed() {
        TerrainCost cost;
        cost.rebuilt = std::uint32_t(terrain_.pending().size());
        cost.bytes = std::uint64_t(cost.rebuilt) * terrain_.chunkVertices() * sizeof(Vertex);
        apply();
        for (std::uint32_t s = 0; s < terrain_.slots(); ++s)
            cost.shown += terrain_.shown(s);
        cost.triangles = std::uint64_t(cost.shown) * terrain_.chunkTriangles();
        return cost;
    }

  public:
    // What the device has not been sent yet. Valid until the next update, edit or sync.
    [[nodiscard]] SceneEdit edit() const noexcept { return {vertexRanges_, {}, {}, drawRanges_}; }
    // Send the pending change through device.edit(). Refuses a device that cannot follow the
    // terrain (checkTerrainDevice) and moved chunk nodes first. A throwing device keeps the
    // change pending.
    template <TerrainDevice Device> auto sync(Device& device) -> std::optional<decltype(device.edit(SceneEdit{}))> {
        checkTerrainDevice(device);
        checkNodes();
        if (vertexRanges_.empty() && drawRanges_.empty())
            return std::nullopt;
        auto result = device.edit(edit());
        vertexRanges_.clear();
        drawRanges_.clear();
        return result;
    }

  private:
    Scene& scene_;
    Terrain& terrain_;
    std::uint32_t firstNode_ = 0, firstDraw_ = 0, firstVertex_ = 0, firstIndex_ = 0;
    std::vector<SceneEdit::Range> vertexRanges_, drawRanges_;

    void checkNodes() const {
        for (std::uint32_t s = 0; s < terrain_.slots(); ++s) {
            const auto& node = scene_.nodes.at(firstNode_ + s);
            if (node.local != glm::mat4(1) || node.parent >= 0)
                throw std::invalid_argument("Terrain chunk nodes must keep the identity transform. Place the "
                                            "terrain with Heights::origin");
        }
    }
    void apply() {
        const auto V = terrain_.chunkVertices();
        for (const auto s : terrain_.pending()) {
            const auto bounds = terrain_.write(
                s, std::span(scene_.vertices).subspan(firstVertex_ + std::size_t(s) * V, V));
            auto& draw = scene_.draws[firstDraw_ + s];
            draw.minimum = bounds.first;
            draw.maximum = bounds.second;
            add(vertexRanges_, {firstVertex_ + s * V, V});
            add(drawRanges_, {firstDraw_ + s, 1});
        }
        terrain_.written();
        for (std::uint32_t s = 0; s < terrain_.slots(); ++s)
            scene_.nodes[firstNode_ + s].visible = terrain_.shown(s);
    }
    static void add(std::vector<SceneEdit::Range>& list, SceneEdit::Range range) {
        if (!list.empty() && list.back().first + list.back().count == range.first) {
            list.back().count += range.count;
            return;
        }
        for (auto& r : list) // An edit after an update can list a slot again.
            if (range.first >= r.first && range.first + range.count <= r.first + r.count)
                return;
        list.push_back(range);
    }
};
} // namespace raysynapse::render
