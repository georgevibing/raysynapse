#include "air.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <utility>

// Builds a volume: the cells where the body fits, how they are connected, and the updates after changes of a map.
namespace raysynapse::navigation {
namespace detail {
namespace {
constexpr float slack = 1e-3f; // In cells. See Skin::reach().
[[noreturn]] void refuse(const std::string& why) { throw std::invalid_argument("Navigation: " + why); }
bool finite(glm::vec3 p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::abs(p.x) < 1e6f && std::abs(p.y) < 1e6f && std::abs(p.z) < 1e6f; }
float dot3(glm::vec3 a, glm::vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float sum(glm::vec3 a) { return std::abs(a.x) + std::abs(a.y) + std::abs(a.z); }
glm::ivec3 blockAt(int i) { return {i & 15, i >> 4 & 15, i >> 8}; }
int blockOf(glm::ivec3 b) { return b.x | b.y << 4 | b.z << 8; }

// Vector from a point to the nearest point of a triangle. After Ericson, Real-Time Collision Detection, 5.1.5.
struct Facet {
    glm::vec3 a, ab, ac, bc;
    explicit Facet(const std::array<glm::vec3, 3>& p) : a(p[0]), ab(p[1] - p[0]), ac(p[2] - p[0]), bc(p[2] - p[1]) {}
    [[nodiscard]] glm::vec3 from(glm::vec3 p) const {
        const auto ap = p - a;
        const float d1 = dot3(ab, ap), d2 = dot3(ac, ap);
        if (d1 <= 0 && d2 <= 0)
            return -ap;
        const auto bp = ap - ab;
        const float d3 = dot3(ab, bp), d4 = dot3(ac, bp);
        if (d3 >= 0 && d4 <= d3)
            return -bp;
        const float vc = d1 * d4 - d3 * d2;
        if (vc <= 0 && d1 >= 0 && d3 <= 0)
            return ab * (d1 - d3 > 0 ? d1 / (d1 - d3) : 0) - ap;
        const auto cp = ap - ac;
        const float d5 = dot3(ab, cp), d6 = dot3(ac, cp);
        if (d6 >= 0 && d5 <= d6)
            return -cp;
        const float vb = d5 * d2 - d1 * d6;
        if (vb <= 0 && d2 >= 0 && d6 <= 0)
            return ac * (d2 - d6 > 0 ? d2 / (d2 - d6) : 0) - ap;
        const float va = d3 * d6 - d5 * d4, e = d4 - d3, f = d5 - d6;
        if (va <= 0 && e >= 0 && f >= 0)
            return bc * (e + f > 0 ? e / (e + f) : 0) - bp;
        const float whole_ = va + vb + vc;
        return whole_ > 0 ? ab * (vb / whole_) + ac * (vc / whole_) - ap : -ap;
    }
};
// Whether something can be nearer than the radius to a box, from the vector between it and the middle of the box. The test
// uses the plane across that vector. It can report too much, but never misses a contact.
bool near(glm::vec3 away, float half, float radius) {
    const float size = dot3(away, away);
    return size - half * sum(away) < radius * std::sqrt(size) || size == 0;
}
// Whether a convex shape is nearer than the radius to a cell. `from` gives the vector from a point to the nearest point of
// the shape, and `least` the minimum of the shape along a vector. Alternating projections approach the nearest pair of points.
template <class From, class Least> bool touching(glm::vec3 middle, glm::vec3 away, float radius, const From& from, const Least& least) {
    for (int i = 0; i < 4; ++i) {
        const auto p = glm::clamp(middle + away, middle - .5f, middle + .5f), to = from(p);
        const float size = std::sqrt(dot3(to, to));
        if (size < radius)
            return true;
        if (least(p, to) - dot3(to, middle - p) - sum(to) * .5f >= radius * size) // A plane separates them.
            return false;
        away = p + to - middle;
    }
    return true;
}
// Visits every block of 4 cells within reach of a shape, and then its cells.
template <class Touches> void carve(Dense& dense, std::size_t& work, glm::vec3 low, glm::vec3 high, const Touches& touches) {
    const auto from = [](float v) { return std::clamp(int(std::floor(v)) >> 2, 0, 16); };
    const auto to = [](float v) { return std::clamp((int(std::floor(v)) >> 2) + 1, 0, 16); };
    for (int z0 = from(low.z) & ~3; z0 < to(high.z); z0 += 4)
        for (int y0 = from(low.y) & ~3; y0 < to(high.y); y0 += 4)
            for (int x0 = from(low.x) & ~3; x0 < to(high.x); x0 += 4) {
                ++work;
                if (!touches(glm::vec3(x0, y0, z0) * 4.f + 8.f, 8.f))
                    continue;
                for (int z = std::max(z0, from(low.z)); z < std::min(z0 + 4, to(high.z)); ++z)
                    for (int y = std::max(y0, from(low.y)); y < std::min(y0 + 4, to(high.y)); ++y)
                        for (int x = std::max(x0, from(low.x)); x < std::min(x0 + 4, to(high.x)); ++x) {
                            auto& block = dense.blocks[std::size_t(blockOf({x, y, z}))];
                            const auto corner = glm::vec3(x, y, z) * 4.f;
                            ++work;
                            if (!block || !touches(corner + 2.f, 2.f))
                                continue;
                            work += std::size_t(std::popcount(block));
                            for (auto rest = block; rest; rest &= rest - 1) {
                                const int i = std::countr_zero(rest);
                                if (touches(corner + glm::vec3(i & 3, i >> 2 & 3, i >> 4) + .5f, .5f))
                                    block &= ~(1ull << i);
                            }
                        }
            }
}
// Whether the union of some boxes covers another box.
bool covered(glm::dvec3 low, glm::dvec3 high, std::span<const Room> by) {
    constexpr double thin = 1e-4;
    if (high.x - low.x < thin || high.y - low.y < thin || high.z - low.z < thin)
        return true;
    for (std::size_t i = 0; i < by.size(); ++i) {
        const glm::dvec3 a(by[i].low), b(by[i].high);
        if (a.x >= high.x || a.y >= high.y || a.z >= high.z || b.x <= low.x || b.y <= low.y || b.z <= low.z)
            continue;
        for (int k = 0; k < 3; ++k) { // The parts that stick out have to be in other boxes.
            auto lower = high, upper = low;
            lower[k] = std::max(a[k], low[k]), upper[k] = std::min(b[k], high[k]);
            if (!covered(low, lower, by.subspan(i + 1)) || !covered(upper, high, by.subspan(i + 1)))
                return false;
            low[k] = std::max(low[k], a[k]), high[k] = std::min(high[k], b[k]);
        }
        return true;
    }
    return false;
}
} // namespace

// ---- One cube ----
const std::shared_ptr<const Cells>& emptyCube() {
    static const auto one = [] {
        auto cells = std::make_shared<Cells>();
        cells->top.fill(open + 4), cells->pieces = 1;
        return std::shared_ptr<const Cells>(std::move(cells));
    }();
    return one;
}
void unpack(const Cells& cells, Dense& dense) {
    for (int i = 0; i < 4096; ++i) {
        const auto b = blockAt(i);
        auto code = cells.top[std::size_t(within4({b.x >> 2, b.y >> 2, b.z >> 2}))];
        if (code < open)
            code = cells.nodes[code][std::size_t(within4(b))];
        dense.blocks[std::size_t(i)] = code == solid ? 0 : code >= open ? whole : cells.leaves[code];
    }
}
std::shared_ptr<const Cells> pack(const Dense& given) {
    if (std::ranges::all_of(given.blocks, [](auto block) { return block == whole; }))
        return emptyCube();
    auto blocks = given.blocks;
    // Connected components. Every block has its parts, and parts that touch are joined.
    std::vector<std::uint64_t> parts;
    std::array<std::uint32_t, 4097> first{};
    for (std::size_t i = 0; i < 4096; ++i) {
        first[i] = std::uint32_t(parts.size());
        for (auto rest = blocks[i]; rest;) {
            const auto part = rest == whole ? whole : flood(lowest(rest), rest);
            parts.push_back(part), rest &= ~part;
        }
    }
    first[4096] = std::uint32_t(parts.size());
    std::vector<std::uint32_t> up(parts.size());
    for (std::size_t i = 0; i < up.size(); ++i)
        up[i] = std::uint32_t(i);
    const auto root = [&](std::uint32_t i) {
        while (up[i] != i)
            i = up[i] = up[up[i]];
        return i;
    };
    struct Group {
        std::uint32_t cells = 0;
        std::uint8_t piece = noPiece;
        bool inside = true; // It does not get to the border of the cube.
    };
    for (int i = 0; i < 4096; ++i) {
        const auto b = blockAt(i);
        for (int axis = 0; axis < 3; ++axis) {
            if (b[axis] == 15)
                continue;
            const auto next = std::size_t(i + (1 << axis * 4));
            for (auto p = first[std::size_t(i)]; p < first[std::size_t(i) + 1]; ++p)
                for (auto q = first[next]; q < first[next + 1]; ++q)
                    if (faceOf(parts[p], axis * 2 + 1) & faceOf(parts[q], axis * 2))
                        if (const auto a = root(p), c = root(q); a != c)
                            up[std::max(a, c)] = std::min(a, c); // The lowest one stays, so the numbers do not depend on the order.
        }
    }
    std::vector<Group> groups(parts.size());
    for (int i = 0; i < 4096; ++i) {
        const auto b = blockAt(i);
        for (auto p = first[std::size_t(i)]; p < first[std::size_t(i) + 1]; ++p) {
            auto& group = groups[root(p)];
            group.cells += std::uint32_t(std::popcount(parts[p]));
            for (int axis = 0; axis < 3 && group.inside; ++axis)
                group.inside = !((b[axis] == 0 && faceOf(parts[p], axis * 2)) || (b[axis] == 15 && faceOf(parts[p], axis * 2 + 1)));
        }
    }
    // Small holes inside of walls are dropped. The number of a piece has 8 bits: of more than 250 pieces
    // the smallest are dropped.
    std::vector<std::uint32_t> sizes;
    for (std::size_t p = 0; p < parts.size(); ++p)
        if (up[p] == p)
            groups[p].inside && groups[p].cells < 64 ? void(groups[p].cells = 0) : sizes.push_back(groups[p].cells);
    std::uint32_t least = 1;
    if (sizes.size() > 250)
        detail::sort(sizes, std::greater<>()), least = sizes[250] + 1;
    auto out = std::make_shared<Cells>();
    for (std::size_t p = 0; p < parts.size(); ++p)
        if (up[p] == p && groups[p].cells >= least)
            groups[p].piece = std::uint8_t(out->pieces++);
    out->lost = std::uint32_t(sizes.size()) - out->pieces;
    // The tree. The largest free cube around each block first.
    std::array<std::uint8_t, 4096> level{};
    for (std::size_t i = 0; i < 4096; ++i)
        level[i] = blocks[i] == whole;
    for (int size = 2; size <= 16; size *= 2)
        for (int z = 0; z < 16; z += size)
            for (int y = 0; y < 16; y += size)
                for (int x = 0; x < 16; x += size) {
                    const auto all = [&](const auto& each) {
                        for (int c = 0; c < size; ++c)
                            for (int b = 0; b < size; ++b)
                                for (int a = 0; a < size; ++a)
                                    if (!each(level[std::size_t(blockOf({x + a, y + b, z + c}))]))
                                        return;
                    };
                    bool full = true;
                    const auto below = std::uint8_t(std::bit_width(unsigned(size)) - 1);
                    all([&](std::uint8_t& one) { return full = one >= below; });
                    if (full)
                        all([&](std::uint8_t& one) { return one = std::uint8_t(below + 1), true; });
                }
    for (int t = 0; t < 64; ++t) {
        const auto corner = glm::ivec3(t & 3, t >> 2 & 3, t >> 4) * 4;
        Block node;
        std::array<std::uint8_t, 64> pieces;
        bool same = true;
        for (int n = 0; n < 64; ++n) {
            const auto i = std::size_t(blockOf(corner + glm::ivec3(n & 3, n >> 2 & 3, n >> 4)));
            std::uint64_t kept = 0;
            std::uint8_t piece = noPiece;
            for (auto p = first[i]; p < first[i + 1]; ++p)
                if (const auto own = groups[root(p)].piece; own != noPiece)
                    piece = kept && piece != own ? severalPieces : piece == severalPieces ? piece : own, kept |= parts[p];
            auto& code = node[std::size_t(n)];
            code = !kept ? solid : level[i] ? std::uint16_t(open + level[i] - 1) : std::uint16_t(out->leaves.size());
            pieces[std::size_t(n)] = piece;
            if (code < open) {
                const auto leaf = std::uint32_t(code);
                out->leaves.push_back(kept), out->leafPiece.push_back(piece);
                if (piece == severalPieces)
                    for (auto p = first[i]; p < first[i + 1]; ++p)
                        if (const auto own = groups[root(p)].piece; own != noPiece)
                            out->several.emplace_back(leaf << 6 | std::uint32_t(std::countr_zero(parts[p])), own);
            }
            same = same && code == node[0] && (code == solid || code >= open + 2);
        }
        if (same)
            out->top[std::size_t(t)] = node[0], out->topPiece[std::size_t(t)] = pieces[0];
        else
            out->top[std::size_t(t)] = std::uint16_t(out->nodes.size()), out->nodes.push_back(node), out->nodePiece.push_back(pieces);
    }
    out->nodes.shrink_to_fit(), out->nodePiece.shrink_to_fit(), out->leaves.shrink_to_fit(), out->leafPiece.shrink_to_fit();
    return out;
}

Digger::Digger(const Skin& skin_, glm::ivec3 key_, std::shared_ptr<const std::vector<Room>> rooms_, std::vector<Triangle> triangles_, std::vector<Mark> marks_, std::shared_ptr<const Cells> base_)
    : base(std::move(base_)), skin(skin_), origin(glm::dvec3(key_) * (cubeSide * double(skin_.cell))), rooms(std::move(rooms_)), triangles(std::move(triangles_)), marks(std::move(marks_)) {}
float Digger::cost() const { // Estimate in milliseconds on a slow computer. Only from the triangles, so that it is the same everywhere.
    const float radius = skin.radius / skin.cell;
    float tests_ = 0;
    for (const auto& t : triangles) {
        std::array<glm::vec3, 3> p;
        for (std::size_t i = 0; i < 3; ++i)
            p[i] = glm::vec3((glm::dvec3(t.points[i]) - origin) / double(skin.cell));
        const auto size = glm::max(glm::min(glm::max(p[0], glm::max(p[1], p[2])), glm::vec3(cubeSide)) - glm::max(glm::min(p[0], glm::min(p[1], p[2])), glm::vec3(0)), glm::vec3(0)) + radius;
        const auto a = p[1] - p[0], b = p[2] - p[0];
        const glm::vec3 normal(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
        const float area = std::sqrt(dot3(normal, normal)) / 2 + radius * std::sqrt(std::max({dot3(a, a), dot3(b, b), dot3(b - a, b - a)}));
        tests_ += std::min(area, std::max({size.x * size.y, size.y * size.z, size.z * size.x})) * (2 * radius + 5) + 60;
    }
    return base ? .6f + float(marks.size()) * .1f : .8f + tests_ * 2e-5f + float(marks.size()) * .1f;
}
bool Digger::step() {
    const auto enough = work + 15000; // Tests of cells.
    switch (stage) {
    case 0:
        dense = std::make_unique<Dense>();
        if (base)
            return unpack(*base, *dense), stage = 4, false;
        dense->blocks.fill(whole), fence();
        return stage = 1, false;
    case 1:
        while (at < triangles.size() && work < enough)
            dig(triangles[at++]);
        if (at == triangles.size())
            crumbs.assign(small.begin(), small.end()), small = {}, at = 0, stage = 2;
        return false;
    case 2:
        while (at < crumbs.size() && work < enough)
            crumble(crumbs[at].second.first, crumbs[at].second.second), ++at;
        if (at == crumbs.size())
            stage = 3;
        return false;
    case 3:
        base = pack(*dense), stage = 4;
        return !marks.empty() ? false : (finish(base), true);
    case 4:
        for (const auto& mark : marks)
            stamp(mark);
        finish(marks.empty() ? base : pack(*dense));
        return true;
    default: return true;
    }
}
void Digger::finish(std::shared_ptr<const Cells> made) { cells = std::move(made), dense.reset(), triangles = {}, marks = {}, crumbs = {}, stage = 5; }
void Digger::dig(const Triangle& t) {
    std::array<glm::vec3, 3> p;
    for (std::size_t i = 0; i < 3; ++i)
        p[i] = glm::vec3((glm::dvec3(t.points[i]) - origin) / double(skin.cell));
    const auto low = glm::min(p[0], glm::min(p[1], p[2])), high = glm::max(p[0], glm::max(p[1], p[2])), size = high - low;
    const float radius = skin.reach();
    if (std::max({size.x, size.y, size.z}) < .5f) { // Small triangles in one cell are merged into one box.
        const auto v = glm::ivec3(glm::floor(low)) + 256;
        if (v.x < 0 || v.y < 0 || v.z < 0 || v.x > 1023 || v.y > 1023 || v.z > 1023)
            return;
        const auto [entry, added] = small.try_emplace(std::uint32_t(v.x | v.y << 10 | v.z << 20), low, high);
        if (!added)
            entry->second = {glm::min(entry->second.first, low), glm::max(entry->second.second, high)};
        return;
    }
    const Facet facet(p);
    auto normal = glm::vec3(facet.ab.y * facet.ac.z - facet.ab.z * facet.ac.y, facet.ab.z * facet.ac.x - facet.ab.x * facet.ac.z, facet.ab.x * facet.ac.y - facet.ab.y * facet.ac.x);
    const float area = std::sqrt(dot3(normal, normal));
    normal = area > 0 ? normal / area : glm::vec3(0);
    const float broad = sum(normal);
    carve(*dense, work, low - radius, high + radius, [&](glm::vec3 middle, float half) {
        if (std::abs(dot3(normal, middle - facet.a)) >= radius + half * broad + slack)
            return false;
        const auto away = facet.from(middle);
        const auto least = [&](glm::vec3 from, glm::vec3 to) { return std::min({dot3(to, p[0] - from), dot3(to, p[1] - from), dot3(to, p[2] - from)}); };
        return near(away, half, radius) && (half > .5f || touching(middle, away, radius, [&](glm::vec3 at_) { return facet.from(at_); }, least));
    });
}
void Digger::crumble(glm::vec3 low, glm::vec3 high) {
    const float radius = skin.reach();
    carve(*dense, work, low - radius, high + radius, [&](glm::vec3 middle, float half) {
        const auto off = glm::max(glm::max(low - middle, middle - high) - half, glm::vec3(0));
        return dot3(off, off) < radius * radius;
    });
}
// Removes the cells outside of the rooms.
void Digger::fence() {
    const double cell = double(skin.cell), more = double(skin.reach()) * cell;
    const auto lowOf = [&](glm::ivec3 at_) { return origin + glm::dvec3(at_) * cell - more; };
    const auto highOf = [&](glm::ivec3 at_, int size) { return origin + glm::dvec3(at_ + size) * cell + more; };
    // Only the rooms that touch a part, since there can be thousands of them.
    const auto touched = [&](std::span<const Room> by, glm::ivec3 at_, int size, std::vector<Room>& out) {
        const auto low = lowOf(at_), high = highOf(at_, size);
        out.clear();
        for (const auto& room : by)
            if (double(room.low.x) < high.x && double(room.low.y) < high.y && double(room.low.z) < high.z && double(room.high.x) > low.x && double(room.high.y) > low.y && double(room.high.z) > low.z)
                out.push_back(room);
    };
    std::vector<Room> here_, there, close; // Of the cube, of a block of 16 cells and of one of 4.
    touched(*rooms, {0, 0, 0}, cubeSide, here_);
    const auto fits = [&](std::span<const Room> by, glm::ivec3 at_, int size) { return covered(lowOf(at_), highOf(at_, size), by); };
    for (int t = 0; t < 64; ++t) {
        const auto corner = glm::ivec3(t & 3, t >> 2 & 3, t >> 4) * 16;
        touched(here_, corner, 16, there);
        if (fits(there, corner, 16))
            continue;
        for (int n = 0; n < 64; ++n) {
            const auto here = corner + glm::ivec3(n & 3, n >> 2 & 3, n >> 4) * 4;
            touched(there, here, 4, close);
            if (fits(close, here, 4))
                continue;
            auto& block = dense->blocks[std::size_t(blockOf({here.x >> 2, here.y >> 2, here.z >> 2}))];
            const auto low = origin + glm::dvec3(here) * cell, high = origin + glm::dvec3(here + 4) * cell;
            if (std::ranges::none_of(close, [&](const Room& room) { return double(room.low.x) < high.x && double(room.low.y) < high.y && double(room.low.z) < high.z && double(room.high.x) > low.x && double(room.high.y) > low.y && double(room.high.z) > low.z; }))
                block = 0;
            else
                for (int i = 0; i < 64; ++i)
                    if (!fits(close, here + glm::ivec3(i & 3, i >> 2 & 3, i >> 4), 1))
                        block &= ~(1ull << i);
        }
    }
}
void Digger::stamp(const Mark& mark) {
    const float cell = skin.cell, radius = skin.reach(), bottom = float((double(mark.low) - origin.y) / double(cell)), top = float((double(mark.high) - origin.y) / double(cell));
    std::vector<glm::vec2> outline;
    for (const auto p : mark.outline)
        outline.emplace_back(float((double(p.x) - origin.x) / double(cell)), float((double(p.y) - origin.z) / double(cell)));
    const glm::vec2 centre(float((double(mark.centre.x) - origin.x) / double(cell)), float((double(mark.centre.y) - origin.z) / double(cell)));
    glm::vec2 low = centre - mark.radius / cell, high = centre + mark.radius / cell;
    for (std::size_t i = 0; i < outline.size(); ++i)
        low = i ? glm::min(low, outline[i]) : outline[i], high = i ? glm::max(high, outline[i]) : outline[i];
    const auto from = [&](glm::vec3 at_) {
        glm::vec2 away(0);
        const glm::vec2 flat_(at_.x, at_.z);
        if (outline.empty()) {
            away = centre - flat_;
            const float size = length(away), inner = mark.radius / cell;
            away = size > inner ? away * ((size - inner) / size) : glm::vec2(0);
        } else {
            bool in = true;
            float best = 1e30f;
            for (std::size_t i = 0; i < outline.size(); ++i) {
                const auto a = outline[i], side = outline[(i + 1) % outline.size()] - a;
                in = in && cross(side, flat_ - a) >= 0;
                const auto to = a + side * std::clamp(dot(side, flat_ - a) / std::max(dot(side, side), 1e-12f), 0.f, 1.f) - flat_;
                if (const float size = dot(to, to); size < best)
                    best = size, away = to;
            }
            if (in)
                away = glm::vec2(0);
        }
        return glm::vec3(away.x, std::max(bottom - at_.y, 0.f) - std::max(at_.y - top, 0.f), away.y);
    };
    const auto least = [&](glm::vec3 at_, glm::vec3 to) {
        const float up = to.y * ((to.y > 0 ? bottom : top) - at_.y);
        const glm::vec2 way(to.x, to.z), flat_(at_.x, at_.z);
        if (outline.empty())
            return up + dot(way, centre - flat_) - length(way) * mark.radius / cell;
        float side = 1e30f;
        for (const auto corner_ : outline)
            side = std::min(side, dot(way, corner_ - flat_));
        return up + side;
    };
    carve(*dense, work, glm::vec3(low.x, bottom, low.y) - radius, glm::vec3(high.x, top, high.y) + radius, [&](glm::vec3 middle, float half) {
        const auto away = from(middle);
        return near(away, half, radius) && (half > .5f || touching(middle, away, radius, from, least));
    });
}

// ---- All of them ----
Air::Air(World& w, const VolumeSettings& given) : settings(given), world(&w), worldAlive(w.alive) {
    if (!(settings.radius > 0) || settings.radius > 1000)
        refuse("VolumeSettings::radius is " + number(double(settings.radius)) + " m. It must be more than 0 and at most 1000 m");
    if (settings.cell == 0)
        settings.cell = settings.radius / 2;
    if (!(settings.cell > 0) || !std::isfinite(settings.cell) || settings.radius / settings.cell > 32)
        refuse("VolumeSettings::cell is " + number(double(settings.cell)) + " m. It must be more than 0, and a radius of " + number(double(settings.radius)) + " m can have 32 of them");
    if (settings.rooms.empty())
        refuse("VolumeSettings::rooms is empty. Give at least one box of air or water");
    if (!settings.searched)
        refuse("VolumeSettings::searched must be 1 or more");
    skin = {settings.cell, settings.radius};
    glm::dvec3 low(1e30), high(-1e30);
    for (const auto& room : settings.rooms) {
        if (!finite(room.low) || !finite(room.high) || !(room.low.x < room.high.x && room.low.y < room.high.y && room.low.z < room.high.z))
            refuse("The high corner of a Room must be above the low one in x, y and z");
        low = glm::min(low, glm::dvec3(room.low)), high = glm::max(high, glm::dvec3(room.high));
    }
    rooms = std::make_shared<const std::vector<Room>>(settings.rooms);
    double cubes_ = 1;
    for (int k = 0; k < 3; ++k)
        cubes_ *= std::ceil(high[k] / cubeSize()) - std::floor(low[k] / cubeSize());
    if (cubes_ > 4e6)
        refuse("The rooms take " + number(cubes_) + " cubes of " + number(cubeSize()) + " m. The maximum is 4 million. Use a larger VolumeSettings::cell than " + number(double(settings.cell)) + " m");
    for (int k = 0; k < 3; ++k)
        first[k] = int(std::floor(low[k] / cubeSize())), count[k] = int(std::ceil(high[k] / cubeSize())) - first[k];
    origin = glm::dvec3(first) * cubeSize();
    grid.assign(std::size_t(cubes_), nobody), fences.assign(grid.size(), 0);
    for (const auto& room : *rooms)
        around(room.low, room.high, [&](glm::ivec3 key) {
            const double more = double(skin.reach()) * double(skin.cell);
            const auto corner = glm::dvec3(key + first) * cubeSize();
            const std::array<glm::dvec3, 2> part{glm::max(glm::dvec3(room.low), corner - more), glm::min(glm::dvec3(room.high), corner + cubeSize() + more)};
            if (part[0].x < part[1].x && part[0].y < part[1].y && part[0].z < part[1].z)
                fences[placeOf(key)] += std::uint32_t(hash(std::as_bytes(std::span(part))) >> 16); // In any order of the rooms.
        });
    static std::atomic<std::uint32_t> volumes = 0;
    id = ++volumes | 0x40000000; // Bit 30 keeps the ids apart from those of maps, since both give out tickets.
    opens = settings.built;
    if (settings.built)
        for (std::uint32_t place = 0; place < grid.size(); ++place)
            soil(place, true);
    w.followers.push_back(this);
}
Air::~Air() {
    *alive = false;
    if (!worldAlive.expired())
        std::erase(world->followers, this);
}
void Air::soil(std::uint32_t place, bool again) {
    auto& source = sources[place];
    source.again |= again;
    if (!std::exchange(source.dirty, true))
        dirty.push_back(place);
}
template <class Each> void Air::around(glm::vec3 low, glm::vec3 high, const Each& each) const {
    glm::ivec3 from, to;
    for (int k = 0; k < 3; ++k)
        from[k] = int(std::clamp(std::floor((double(low[k]) - double(skin.radius) - origin[k]) / cubeSize()), 0., double(count[k]))), to[k] = int(std::clamp(std::floor((double(high[k]) + double(skin.radius) - origin[k]) / cubeSize()), -1., count[k] - 1.));
    for (int z = from.z; z <= to.z; ++z)
        for (int y = from.y; y <= to.y; ++y)
            for (int x = from.x; x <= to.x; ++x)
                each(glm::ivec3(x, y, z));
}
void Air::look() {
    if (std::exchange(edits, world->edits) == world->edits)
        return;
    if (settings.built) {
        std::erase_if(grounds, [&](const auto& old) {
            if (world->grounds.contains(old.first))
                return false;
            for (const auto place : old.second)
                std::erase_if(sources[place].triangles, [&](const auto& one) { return one.first == old.first; }), soil(place, true);
            return opens = true, true;
        });
        const float half = float(cubeSize() / 2);
        for (const auto& [one, ground] : world->grounds) {
            if (ground.space || grounds.contains(one))
                continue;
            auto& places = grounds[one];
            const auto& triangles = ground.triangles;
            for (std::uint32_t i = 0; i < triangles.size(); ++i) {
                const auto& p = triangles[i].points;
                const auto low = glm::min(p[0], glm::min(p[1], p[2])), high = glm::max(p[0], glm::max(p[1], p[2])), size = high - low;
                const bool large = std::max({size.x, size.y, size.z}) > half;
                const Facet facet(p);
                around(low, high, [&](glm::ivec3 key) {
                    if (large && !near(facet.from(glm::vec3(origin + (glm::dvec3(key) + .5) * cubeSize())), half, skin.radius))
                        return;
                    sources[placeOf(key)].triangles.emplace_back(one, i), soil(placeOf(key), true), places.push_back(placeOf(key));
                });
            }
            detail::sort(places);
            places.erase(std::unique(places.begin(), places.end()), places.end()), places.shrink_to_fit();
        }
    }
    const auto stands = [&](const MarkData& mark) { return !mark.space && (mark.what == 'o' || (mark.what == 'd' && !world->locks[mark.number].open)); };
    const auto touch = [&](const Mark& mark, const auto& change) {
        glm::vec2 low = mark.centre - mark.radius, high = mark.centre + mark.radius;
        for (std::size_t i = 0; i < mark.outline.size(); ++i)
            low = i ? glm::min(low, mark.outline[i]) : mark.outline[i], high = i ? glm::max(high, mark.outline[i]) : mark.outline[i];
        around({low.x, mark.low, low.y}, {high.x, mark.high, high.y}, [&](glm::ivec3 key) { change(sources[placeOf(key)].marks), soil(placeOf(key), false); });
    };
    std::erase_if(marks, [&](const auto& one) {
        const auto at = world->marks.find(one.first);
        if (at != world->marks.end() && stands(at->second) && at->second.mark == one.second)
            return false;
        touch(one.second, [&](auto& all) { std::erase(all, one.first); });
        return opens = true, true;
    });
    for (const auto& [number_, mark] : world->marks)
        if (stands(mark) && marks.emplace(number_, mark.mark).second)
            touch(mark.mark, [&](auto& all) { all.insert(std::ranges::upper_bound(all, number_), number_); });
}
std::vector<Mark> Air::stamps(const Source& source) const {
    std::vector<Mark> out;
    for (const auto mark : source.marks)
        out.push_back(marks.at(mark));
    return out;
}
void Air::start(bool all) {
    if (dirty.empty() || (!all && digs.size() > 1)) // Further changes are collected and built together.
        return;
    detail::sort(dirty);
    Dig dig;
    double cost = 0;
    for (const auto place : dirty) {
        auto& source = sources[place];
        source.dirty = false;
        const auto key = keyOf(place);
        const auto at = grid[place];
        const auto made = making.find(place); // A cube that is being built counts, and not the one that is there.
        auto base = std::exchange(source.again, false) ? nullptr : made != making.end() ? made->second.base : at != nobody ? cubes[at].base : nullptr;
        if (source.loaded)
            base = std::exchange(source.loaded, nullptr);
        if (base || settings.built) {
            auto job = std::make_shared<Dig::Job>();
            std::vector<Triangle> triangles;
            if (!base) {
                triangles.reserve(source.triangles.size());
                for (const auto& [ground, index] : source.triangles)
                    triangles.push_back(world->grounds.at(ground).triangles[index]);
            }
            const bool nothing = triangles.empty() && source.marks.empty();
            auto& now = making[place];
            ++now.count, now.base = base;
            job->key = key, job->digger = std::make_unique<Digger>(skin, key + first, rooms, std::move(triangles), stamps(source), std::move(base));
            cost += nothing ? .02 : double(job->digger->cost());
            dig.jobs.push_back(job);
            if (world->crew.size())
                world->crew.add([job] {
                    while (!job->digger->step()) {}
                    job->done = true;
                });
        }
        if (source.triangles.empty() && source.marks.empty())
            sources.erase(place);
    }
    dirty.clear(), dig.opens = std::exchange(opens, false);
    dig.due = std::max(step, digs.empty() ? 0 : digs.back().due) + std::uint64_t(std::ceil(cost)); // The same step on every computer.
    digs.push_back(std::move(dig));
}
void Air::advance(bool all) {
    using Clock = std::chrono::steady_clock;
    const auto until = Clock::now() + std::chrono::microseconds(1000);
    if (!world->crew.size())
        for (auto& dig : digs)
            for (auto& job : dig.jobs)
                while (!job->done && (all || dig.due <= step || Clock::now() < until))
                    job->done = job->digger->step();
    while (!digs.empty() && (all || digs.front().due <= step)) {
        std::vector<std::pair<std::uint32_t, std::array<std::shared_ptr<const Cells>, 2>>> made;
        for (auto& job : digs.front().jobs) {
            while (!job->done)
                if (!world->crew.help())
                    std::this_thread::yield();
            const auto place = placeOf(job->key);
            if (!job->late)
                made.push_back({place, {job->digger->base, job->digger->cells}});
            if (const auto at = making.find(place); !--at->second.count)
                making.erase(at);
        }
        opened += digs.front().opens; // Only now, since agents search again once per change.
        digs.pop_front();
        put(made);
    }
}
void Air::follow(bool all) {
    ++step;
    look();
    stream(all ? ~std::size_t(0) : 3 + coming.size() / 64);
    start(all);
    advance(all);
    serve();
}
void Air::put(std::span<const std::pair<std::uint32_t, std::array<std::shared_ptr<const Cells>, 2>>> all) {
    if (all.empty())
        return;
    std::vector<std::uint32_t> again;
    bool other = false; // The connections have changed.
    for (const auto& [place, cells] : all) {
        const auto key = keyOf(place);
        auto& at = grid[place];
        if (!cells[1]) {
            if (at != nobody)
                cubes[at] = {}, freeCubes.push_back(at), at = nobody, other = true;
        } else {
            if (at == nobody) {
                if (freeCubes.empty())
                    at = std::uint32_t(cubes.size()), cubes.emplace_back();
                else
                    at = freeCubes.back(), freeCubes.pop_back();
                other = true;
            }
            auto& cube = cubes[at];
            other = other || !cube.cells || cube.cells->pieces != cells[1]->pieces;
            cube.key = key, cube.base = cells[0], cube.cells = cells[1];
            if (const auto lost = cells[1]->lost) {
                const auto middle = origin + (glm::dvec3(key) + .5) * cubeSize();
                world->problem("The volume has " + std::to_string(lost) + " separate pieces of free space too many in the " + number(cubeSize()) + " m around " + number(middle.x) + ", " + number(middle.y) + ", " + number(middle.z) + ", where 250 are kept. The smallest count as solid. Use a smaller VolumeSettings::cell");
            }
            again.push_back(place);
        }
        for (int axis = 0; axis < 3; ++axis)
            if (auto before = key; before[axis]-- > 0)
                again.push_back(placeOf(before));
    }
    detail::sort(again);
    again.erase(std::unique(again.begin(), again.end()), again.end());
    for (const auto place : again)
        if (grid[place] != nobody) {
            const auto old = cubes[grid[place]].joins;
            join(grid[place]);
            other = other || old != cubes[grid[place]].joins;
        }
    ++changes;
    if (other)
        label();
}
void Air::join(std::uint32_t index) {
    auto& cube = cubes[index];
    struct Looked {
        std::uint64_t free = 0;
        std::uint8_t piece = noPiece;
        std::uint32_t leaf = 0;
    };
    const auto look_ = [](const Cells& c, glm::ivec3 b) -> Looked {
        const auto t = std::size_t(within4({b.x >> 2, b.y >> 2, b.z >> 2})), n = std::size_t(within4(b));
        const auto code = c.top[t];
        if (code >= open)
            return {code == solid ? 0 : whole, c.topPiece[t], 0};
        const auto inner = c.nodes[code][n];
        if (inner >= open)
            return {inner == solid ? 0 : whole, c.nodePiece[code][n], 0};
        return {c.leaves[inner], c.leafPiece[inner], inner};
    };
    for (int axis = 0; axis < 3; ++axis) {
        auto& pairs = cube.joins[std::size_t(axis)];
        pairs.clear();
        auto key = cube.key;
        if (++key[axis] >= count[axis] || grid[placeOf(key)] == nobody)
            continue;
        const auto &a = *cube.cells, &b = *cubes[grid[placeOf(key)]].cells;
        if (&a == emptyCube().get() && &b == emptyCube().get()) {
            pairs.emplace_back(0, 0);
            continue;
        }
        const int u = (axis + 1) % 3, v = (axis + 2) % 3;
        for (int i = 0; i < 256; ++i) {
            glm::ivec3 here(0), there(0);
            here[axis] = 15, here[u] = there[u] = i & 15, here[v] = there[v] = i >> 4;
            const auto p = look_(a, here), q = look_(b, there);
            const auto shared = faceOf(p.free, axis * 2 + 1) & faceOf(q.free, axis * 2);
            for (auto rest = shared; rest;) { // Usually once.
                const auto bit = rest & (~rest + 1);
                const auto mine = p.piece == severalPieces ? flood(fromFace(bit, axis * 2 + 1), p.free) : p.free, theirs = q.piece == severalPieces ? flood(fromFace(bit, axis * 2), q.free) : q.free;
                const std::pair one(p.piece == severalPieces ? a.pieceIn(p.leaf, mine) : p.piece, q.piece == severalPieces ? b.pieceIn(q.leaf, theirs) : q.piece);
                if (one.first < noPiece && one.second < noPiece && (pairs.empty() || pairs.back() != one))
                    pairs.push_back(one);
                rest &= ~(faceOf(mine, axis * 2 + 1) & faceOf(theirs, axis * 2));
            }
        }
        detail::sort(pairs);
        pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    }
}
void Air::label() {
    std::uint32_t total = 0;
    for (auto& cube : cubes)
        cube.firstPiece = total, total += cube.cells ? cube.cells->pieces : 0;
    islands.resize(total);
    for (std::uint32_t i = 0; i < total; ++i)
        islands[i] = i;
    const auto root = [&](std::uint32_t i) {
        while (islands[i] != i)
            i = islands[i] = islands[islands[i]];
        return i;
    };
    for (const auto& cube : cubes)
        for (int axis = 0; cube.cells && axis < 3; ++axis)
            if (const auto& pairs = cube.joins[std::size_t(axis)]; !pairs.empty()) {
                auto key = cube.key;
                ++key[axis];
                const auto next = cubes[grid[placeOf(key)]].firstPiece;
                for (const auto& [mine, theirs] : pairs)
                    if (const auto a = root(cube.firstPiece + mine), b = root(next + theirs); a != b)
                        islands[std::max(a, b)] = std::min(a, b);
            }
    for (std::uint32_t i = 0; i < total; ++i) // Their roots come first.
        islands[i] = islands[i] == i ? i : islands[islands[i]];
    for (auto& island : islands)
        ++island; // From 1.
}
std::uint32_t Air::islandAt(glm::ivec3 v) const {
    const auto* cube = cubeAt(v);
    if (!cube)
        return 0;
    const auto& c = *cube->cells;
    const auto t = std::size_t(within4({v.x >> 4, v.y >> 4, v.z >> 4})), n = std::size_t(within4({v.x >> 2, v.y >> 2, v.z >> 2}));
    auto piece = c.topPiece[t];
    if (const auto code = c.top[t]; code == solid)
        return 0;
    else if (code < open) {
        piece = c.nodePiece[code][n];
        if (const auto inner = c.nodes[code][n]; inner == solid)
            return 0;
        else if (inner < open) {
            const auto bit = 1ull << within4(v);
            if (!(c.leaves[inner] & bit))
                return 0;
            piece = c.leafPiece[inner] == severalPieces ? c.pieceIn(inner, flood(bit, c.leaves[inner])) : c.leafPiece[inner];
        }
    }
    return piece < noPiece ? islands[cube->firstPiece + piece] : 0;
}

// ---- Files ----
namespace {
constexpr char magic[4]{'R', 'S', 'V', 'L'};
constexpr std::uint32_t fileVersion = 1;
struct FileHead {
    char magic[4];
    std::uint32_t version, cubes;
    Skin skin;
};
struct CubeHead {
    glm::ivec3 key; // From the origin of the world.
    std::uint32_t nodes, leaves, several, pieces, rooms; // `rooms`: the hash in Air::fences. The cube is only used where it is the same.
    std::uint64_t sum;
};
static_assert(sizeof(FileHead) == 20 && sizeof(CubeHead) == 40);
struct Kept { // In a file.
    std::uint32_t at;
    std::uint32_t piece;
};
std::size_t sizeOf(const CubeHead& head) { return sizeof(Block) + 64 + head.nodes * (sizeof(Block) + std::size_t(64)) + head.leaves * std::size_t(9) + head.several * sizeof(Kept); }
template <class T> void write(std::vector<std::byte>& out, const T* from, std::size_t count) {
    const auto at = out.size();
    out.resize(at + count * sizeof(T));
    if (count)
        std::memcpy(out.data() + at, from, count * sizeof(T));
}
std::shared_ptr<const Cells> readCube(const CubeHead& head, std::span<const std::byte> bytes) {
    if (hash(bytes) != head.sum || head.pieces > 250 || head.leaves > 4096 || head.nodes > 64)
        return nullptr;
    auto out = std::make_shared<Cells>();
    const auto read = [&](auto* to, std::size_t count) {
        const auto size = count * sizeof(*to);
        if (size)
            std::memcpy(to, bytes.data(), size);
        bytes = bytes.subspan(size);
    };
    out->nodes.resize(head.nodes), out->nodePiece.resize(head.nodes), out->leaves.resize(head.leaves), out->leafPiece.resize(head.leaves), out->pieces = head.pieces;
    read(out->top.data(), 64), read(out->topPiece.data(), 64), read(out->nodes.data(), head.nodes), read(out->nodePiece.data(), head.nodes), read(out->leaves.data(), head.leaves), read(out->leafPiece.data(), head.leaves);
    std::vector<Kept> several(head.several);
    read(several.data(), head.several);
    for (const auto& one : several)
        out->several.emplace_back(one.at, std::uint8_t(one.piece));
    const auto fits = [&](std::uint16_t code, std::uint8_t piece, std::size_t below, int low, int high) { return code == solid || (code < open ? code < below : code >= open + low && code <= open + high && piece < head.pieces); };
    for (std::size_t i = 0; i < 64; ++i)
        if (!fits(out->top[i], out->topPiece[i], head.nodes, 2, 4))
            return nullptr;
    for (std::size_t n = 0; n < head.nodes; ++n)
        for (std::size_t i = 0; i < 64; ++i)
            if (!fits(out->nodes[n][i], out->nodePiece[n][i], head.leaves, 0, 1))
                return nullptr;
    if (!std::ranges::all_of(out->leafPiece, [&](auto piece) { return piece == severalPieces || piece < head.pieces; }) || !std::ranges::all_of(several, [&](const Kept& one) { return one.piece < head.pieces; }))
        return nullptr;
    if (out->nodes.empty() && out->top == emptyCube()->top)
        return emptyCube();
    return out;
}
bool in(const Air& air, const Area& area, glm::ivec3 key) {
    const auto at = air.origin + (glm::dvec3(key) + .5) * air.cubeSize();
    return at.x >= double(area.low.x) && at.z >= double(area.low.y) && at.x < double(area.high.x) && at.z < double(area.high.y);
}
Report read(Air& air, std::span<const std::byte> bytes, std::vector<std::pair<std::uint32_t, std::shared_ptr<const Cells>>>& out) {
    Report report;
    FileHead head;
    if (bytes.size() < sizeof head)
        return report.why = "The data was not made by Volume::bake()", report;
    std::memcpy(&head, bytes.data(), sizeof head);
    if (std::memcmp(head.magic, magic, 4) != 0)
        return report.why = "The data was not made by Volume::bake()", report;
    if (head.version != fileVersion)
        return report.why = "The volume was made by another version of the engine (" + std::to_string(head.version) + ", and this one reads " + std::to_string(fileVersion) + "). Bake it again", report;
    if (!(head.skin == air.skin))
        return report.why = "The volume was baked for a radius of " + number(double(head.skin.radius)) + " m and cells of " + number(double(head.skin.cell)) + " m, and this one has " + number(double(air.skin.radius)) + " and " + number(double(air.skin.cell)) + ". Bake it with the same settings", report;
    bytes = bytes.subspan(sizeof head);
    for (std::uint32_t i = 0; i < head.cubes; ++i) {
        CubeHead one;
        if (bytes.size() < sizeof one)
            return report.why = "The volume ends too early, after " + std::to_string(i) + " of " + std::to_string(head.cubes) + " cubes", report;
        std::memcpy(&one, bytes.data(), sizeof one);
        bytes = bytes.subspan(sizeof one);
        if (one.nodes > 64 || one.leaves > 4096 || one.several > 65536 || bytes.size() < sizeOf(one))
            return report.why = "The volume ends too early, after " + std::to_string(i) + " of " + std::to_string(head.cubes) + " cubes", report;
        auto cells = readCube(one, bytes.first(sizeOf(one)));
        bytes = bytes.subspan(sizeOf(one));
        glm::ivec3 key(0);
        bool inside_ = true;
        for (int k = 0; k < 3; ++k) {
            const auto off = std::int64_t(one.key[k]) - air.first[k];
            inside_ = inside_ && off >= 0 && off < air.count[k];
            key[k] = int(inside_ ? off : 0);
        }
        const bool same = cells && inside_ && one.rooms == air.fences[air.placeOf(key)];
        if (!same)
            report.refused.push_back({one.key.x, one.key.z, !cells ? "It is damaged" : !inside_ ? "It is outside of all rooms of this volume" : "The rooms were others there when it was baked. Bake it again"});
        else
            out.emplace_back(air.placeOf(key), std::move(cells)), ++report.tiles;
    }
    return report;
}
// Drops older cubes that wait for these places.
void leave(Air& air, std::span<const std::pair<std::uint32_t, std::shared_ptr<const Cells>>> all) {
    if (air.coming.empty())
        return;
    std::vector<bool> newer(air.grid.size());
    for (const auto& one : all)
        newer[one.first] = true;
    std::erase_if(air.coming, [&](const auto& one) { return newer[one.place]; });
}
} // namespace
void Air::stream(std::size_t most, bool atOnce) {
    std::vector<std::pair<std::uint32_t, std::array<std::shared_ptr<const Cells>, 2>>> now;
    for (; most && !coming.empty(); --most) {
        auto [place, cells] = std::move(coming.front());
        coming.pop_front();
        if (const auto made = making.find(place); made != making.end()) {
            made->second.base = cells; // Later changes start from this one.
            for (auto& dig : digs)
                for (auto& job : dig.jobs)
                    job->late |= placeOf(job->key) == place;
        }
        const auto source = sources.find(place);
        if (source != sources.end())
            source->second.loaded = nullptr;
        if (!cells || source == sources.end() || source->second.marks.empty())
            now.push_back({place, {cells, cells}});
        else if (!atOnce)
            source->second.loaded = std::move(cells), soil(place, false), opens = true;
        else {
            Digger digger(skin, keyOf(place) + first, rooms, {}, stamps(source->second), std::move(cells));
            while (!digger.step()) {}
            now.push_back({place, {digger.base, digger.cells}});
        }
        ++opened;
    }
    put(now);
}
} // namespace detail

using namespace detail;

Volume::Volume(Map& map, const VolumeSettings& settings) : air(std::make_unique<Air>(Access::of(map), settings)) {}
Volume::~Volume() = default;
Volume::Volume(Volume&&) noexcept = default;
Volume& Volume::operator=(Volume&&) noexcept = default;

std::vector<std::byte> Volume::bake(const Area& area) const {
    std::vector<std::byte> out;
    FileHead head{{magic[0], magic[1], magic[2], magic[3]}, fileVersion, 0, air->skin};
    write(out, &head, 1);
    for (const auto at : air->grid) { // In the order of the grid.
        if (at == nobody || !in(*air, area, air->cubes[at].key))
            continue;
        const auto& cube = air->cubes[at];
        const auto& c = *cube.base;
        CubeHead one{cube.key + air->first, std::uint32_t(c.nodes.size()), std::uint32_t(c.leaves.size()), std::uint32_t(c.several.size()), c.pieces, air->fences[air->placeOf(cube.key)], 0};
        std::vector<Kept> several;
        for (const auto& [cell, piece] : c.several)
            several.push_back({cell, piece});
        const auto from = out.size();
        write(out, &one, 1), write(out, c.top.data(), 64), write(out, c.topPiece.data(), 64), write(out, c.nodes.data(), c.nodes.size()), write(out, c.nodePiece.data(), c.nodePiece.size()), write(out, c.leaves.data(), c.leaves.size()), write(out, c.leafPiece.data(), c.leafPiece.size()), write(out, several.data(), several.size());
        one.sum = hash(std::span(out).subspan(from + sizeof one));
        std::memcpy(out.data() + from, &one, sizeof one), ++head.cubes;
    }
    std::memcpy(out.data(), &head, sizeof head);
    return out;
}
Report Volume::load(std::span<const std::byte> bytes) {
    std::vector<std::pair<std::uint32_t, std::shared_ptr<const Cells>>> all;
    auto report = read(*air, bytes, all);
    if (!report.why.empty())
        return report.tiles = 0, report;
    leave(*air, all);
    const auto waiting = std::exchange(air->coming, {});
    for (auto& [place, cells] : all)
        air->coming.push_back({place, std::move(cells)});
    air->look(), air->stream(~std::size_t(0), true);
    air->coming = waiting;
    return report;
}
Report Volume::stream(std::vector<std::byte> bytes) {
    std::vector<std::pair<std::uint32_t, std::shared_ptr<const Cells>>> all;
    auto report = read(*air, bytes, all);
    if (!report.why.empty())
        return report.tiles = 0, report;
    leave(*air, all);
    for (auto& [place, cells] : all)
        air->coming.push_back({place, std::move(cells)});
    return report;
}
void Volume::unload(const Area& area) {
    std::erase_if(air->coming, [&](const auto& one) { return in(*air, area, air->keyOf(one.place)); });
    for (std::uint32_t place = 0; place < air->grid.size(); ++place)
        if (const auto source = air->sources.find(place); (air->grid[place] != nobody || air->making.contains(place) || (source != air->sources.end() && source->second.loaded)) && in(*air, area, air->keyOf(place)))
            air->coming.push_back({place, nullptr});
}
const VolumeSettings& Volume::settings() const { return air->settings; }
std::uint32_t Volume::id() const { return air->id; }
VolumeStats Volume::stats() const {
    VolumeStats out;
    out.searched = air->searched, out.waiting = unsigned(air->dirty.size() + air->coming.size());
    for (const auto& dig : air->digs)
        out.waiting += unsigned(dig.jobs.size());
    out.bytes = air->grid.capacity() * 4 + air->fences.capacity() * 4 + air->cubes.capacity() * sizeof(Cube) + air->islands.capacity() * 4;
    for (const auto& cube : air->cubes)
        if (cube.cells) {
            ++out.cubes;
            for (const auto& pairs : cube.joins)
                out.bytes += pairs.capacity() * 2;
            out.bytes += cube.cells == emptyCube() ? 0 : cube.cells->bytes();
            out.bytes += cube.base == cube.cells || cube.base == emptyCube() ? 0 : cube.base->bytes();
        }
    for (std::uint32_t i = 0; i < air->islands.size(); ++i)
        out.islands += air->islands[i] == i + 1;
    return out;
}
} // namespace raysynapse::navigation
