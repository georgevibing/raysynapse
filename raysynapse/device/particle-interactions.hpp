#pragma once

#include "particles.hpp"
#include <algorithm>
#include <numeric>
#include <span>
#include <vector>

namespace raysynapse::device::particles {

struct Triangle {
    std::array<float, 3> a, b, c;
};
enum class Trigger { impact = 1, death = 2 };
struct Child {
    Trigger trigger = Trigger::impact;
    unsigned count = 1, seed = 0;
    std::array<float, 3> velocity{}, variation{};
    float radius = 1, lifetime = 1;
    Vec4 style{};
    float minImpactSpeed = 0;
};

// One rule per generation, followed by a leaf record. A family owns contiguous
// generation bands across the pool. Each slot has exactly one potential parent.
struct InteractionPlan {
    static constexpr unsigned levels = 8, smallTriangles = 128, maxTriangles = 32768, maxFamily = 64;
    static constexpr unsigned firstTriangle = (levels + 1) * 5;
    std::vector<Vec4> records;
    Vec4 shape{};
    float friction = 0;
    unsigned nodes = 0;

    // At most a complete binary tree with four triangles per leaf. Non-power-of-two
    // receivers leave unused space at the end of the device allocation.
    static unsigned recordLimit(unsigned limit, bool moving = false) {
        if (limit > maxTriangles)
            throw std::invalid_argument("At most 32768 receiver triangles");
        unsigned leaves = 1;
        while (4 * leaves < limit)
            leaves *= 2;
        return firstTriangle + (moving ? 6 : 3) * limit + (limit > smallTriangles ? 2 * (2 * leaves - 1) : 0);
    }

  private:
    static void validate(const Triangle& t) {
        for (const auto& p : {t.a, t.b, t.c}) {
            for (auto v : p)
                if (!(std::abs(v) <= 1e6f))
                    throw std::invalid_argument("Invalid triangle position");
        }
        float area2 = 0;
        for (unsigned i = 0; i < 3; ++i) {
            unsigned j = (i + 1) % 3, k = (i + 2) % 3;
            float n = (t.b[j] - t.a[j]) * (t.c[k] - t.a[k]) - (t.b[k] - t.a[k]) * (t.c[j] - t.a[j]);
            area2 += n * n;
        }
        if (area2 < 1e-12f)
            throw std::invalid_argument("Degenerate particle triangle");
    }

    // Preorder. The low endpoint's fourth component skips this entire subtree.
    // Leaf ranges index the following contiguous runs of sorted triangles.
    void build(std::span<const Triangle> mesh, std::span<unsigned> ids, unsigned first) {
        ++nodes;
        const auto at = records.size();
        records.resize(at + 2);
        auto lo = mesh[ids.front()].a, hi = lo;
        for (unsigned i : ids) {
            const auto& t = mesh[i];
            for (const auto& v : {t.a, t.b, t.c}) {
                for (unsigned j = 0; j < 3; j++) {
                    lo[j] = (std::min)(lo[j], v[j]);
                    hi[j] = (std::max)(hi[j], v[j]);
                }
            }
        }
        unsigned run = 0;
        if (ids.size() <= 4) {
            run = first * 8 + unsigned(ids.size());
            for (unsigned i : ids) {
                const auto& t = mesh[i];
                auto* p = &records[firstTriangle + 3 * first++];
                p[0] = {t.a[0], t.a[1], t.a[2], float(i)};
                p[1] = {t.b[0], t.b[1], t.b[2], 0};
                p[2] = {t.c[0], t.c[1], t.c[2], 0};
            }
        } else {
            unsigned axis = 0;
            auto extent = [&](unsigned j) { return double(hi[j]) - lo[j]; };
            for (unsigned j = 1; j < 3; j++)
                if (extent(j) > extent(axis))
                    axis = j;
            auto centre = [&](unsigned i) {
                const auto& t = mesh[i];
                return double(t.a[axis]) + t.b[axis] + t.c[axis];
            };
            std::sort(ids.begin(), ids.end(), [&](unsigned a, unsigned b) {
                const auto x = centre(a), y = centre(b);
                return x == y ? a < b : x < y;
            });
            const auto half = unsigned(ids.size()) / 2;
            build(mesh, ids.first(half), first);
            build(mesh, ids.subspan(half), first + half);
        }
        records[at] = {lo[0], lo[1], lo[2], float(nodes)};
        records[at + 1] = {hi[0], hi[1], hi[2], float(run)};
    }

  public:
    // Topology and input IDs come from the installed mesh. Refit in
    // reverse preorder so both children are ready before their parent.
    void updatePoses(std::span<const Triangle> before, std::span<const Triangle> after) {
        const auto count = after.size();
        if (!count || count > maxTriangles || count != before.size() || float(count) != shape[3])
            throw std::invalid_argument("Particle poses need matching triangle counts");
        for (const auto& pose : {before, after})
            for (const auto& t : pose)
                validate(t);

        const auto boxes = firstTriangle + 3 * count;
        const auto fromBase = boxes + 2 * nodes;
        records.resize(fromBase + 3 * count);
        for (unsigned i = 0; i < count; ++i) {
            unsigned k = firstTriangle + 3 * i;
            auto id = nodes ? unsigned(records[k][3]) : i;
            const auto store = [&](size_t base, const Triangle& t) {
                for (const auto& v : {t.a, t.b, t.c}) {
                    for (unsigned j = 0; j < 3; j++)
                        records[base][j] = v[j];
                    ++base;
                }
            };
            store(k, after[id]);
            store(fromBase + 3 * i, before[id]);
        }
        for (unsigned i = nodes; i > 0; --i) {
            const auto index = boxes + 2 * (i - 1);
            auto &lo = records[index], &hi = records[index + 1];
            unsigned run = unsigned(hi[3]);
            if (run) {
                const auto k = 3u * (run >> 3);
                const auto end = k + 3u * (run & 7u);
                for (unsigned j = 0; j < 3; j++) {
                    lo[j] = hi[j] = records[firstTriangle + k][j];
                    for (auto v = k; v < end; ++v) {
                        float a = records[firstTriangle + v][j], b = records[fromBase + v][j];
                        lo[j] = (std::min)(lo[j], (std::min)(a, b));
                        hi[j] = (std::max)(hi[j], (std::max)(a, b));
                    }
                }
            } else {
                const auto left = index + 2;
                const auto right = boxes + 2 * unsigned(records[left][3]);
                for (unsigned j = 0; j < 3; j++) {
                    lo[j] = (std::min)(records[left][j], records[right][j]);
                    hi[j] = (std::max)(records[left + 1][j], records[right + 1][j]);
                }
            }
        }
    }

    static InteractionPlan make(unsigned capacity, std::span<const Triangle> mesh,
                                std::span<const Child> chain, float friction) {
        if (capacity > MAX_COUNT || mesh.size() > maxTriangles || chain.size() > levels ||
            !(friction >= 0 && friction <= 1))
            throw std::invalid_argument("Check capacity, mesh, chain length and friction");
        InteractionPlan result{};
        result.friction = friction;
        result.records.reserve(recordLimit(unsigned(mesh.size())));
        result.records.resize(firstTriangle + mesh.size() * 3);
        unsigned index = firstTriangle;
        for (const auto& t : mesh) {
            validate(t);
            for (const auto& p : {t.a, t.b, t.c})
                result.records[index++] = {p[0], p[1], p[2], 0};
        }
        unsigned first = 0, width = 1;
        for (unsigned i = 0; i < chain.size(); ++i) {
            const auto& c = chain[i];
            if ((c.trigger != Trigger::impact && c.trigger != Trigger::death) || !c.count ||
                c.count >= maxFamily || c.seed > 0xffffff || !std::isfinite(c.minImpactSpeed) ||
                c.minImpactSpeed < 0 || !std::isnormal(c.radius) || c.radius <= 0 ||
                !std::isnormal(c.lifetime) || c.lifetime <= 0)
                throw std::invalid_argument("Invalid particle child rule");
            const auto next = width + (width - first) * c.count;
            if (next > maxFamily || next > capacity)
                throw std::invalid_argument("Particle family exceeds 64 slots or batch capacity");
            for (auto x : c.style)
                if (!std::isfinite(x))
                    throw std::invalid_argument("Invalid child style");
            for (unsigned j = 0; j < 3; ++j)
                if (!std::isfinite(c.velocity[j]) || !std::isfinite(c.variation[j]) || c.variation[j] < 0)
                    throw std::invalid_argument("Invalid child velocity or variation");
            auto* p = &result.records[i * 5];
            p[0] = {float(c.trigger), float(c.count), float(c.seed), float(width)};
            p[1] = {c.velocity[0], c.velocity[1], c.velocity[2], c.radius};
            p[2] = {c.variation[0], c.variation[1], c.variation[2], c.lifetime};
            p[3] = c.style;
            p[4] = {float(first), float(width), c.minImpactSpeed, 0};
            first = width;
            width = next;
        }
        result.records[chain.size() * 5 + 4] = {float(first), float(width), 0, 0};
        result.shape = {float(capacity / width), float(width), float(chain.size()), float(mesh.size())};
        if (mesh.size() > smallTriangles) {
            std::vector<unsigned> indices(mesh.size());
            std::iota(indices.begin(), indices.end(), 0u);
            result.build(mesh, indices, 0);
        }
        return result;
    }
};
} // namespace raysynapse::device::particles
