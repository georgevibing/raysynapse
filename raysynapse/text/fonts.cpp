#include "shaper.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>

// Damaged input must not abort the process. add() checks the tables first.
#define STBTT_assert(x) ((void)0)
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push, 0)
#pragma warning(disable : 4505 4701 4702)
#elif defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb_truetype.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__clang__)
#pragma clang diagnostic pop
#else
#pragma GCC diagnostic pop
#endif

namespace raysynapse::text {
namespace {
constexpr char32_t replacement = 0xFFFD;
constexpr unsigned box = 0xFFFFFF; // Glyph index of the built-in box, drawn for a missing character when the font has no shape for it.

bool between(char32_t c, char32_t a, char32_t b) {
    return c >= a && c <= b;
}
// Formatting characters with no shape of their own.
bool invisible(char32_t c) {
    return c < 0x20 || between(c, 0x7F, 0x9F) || c == 0xAD || between(c, 0x200B, 0x200F) ||
           between(c, 0x202A, 0x202E) || between(c, 0x2060, 0x2069) || between(c, 0xFE00, 0xFE0F) || c == 0xFEFF;
}
bool space(char32_t c) {
    return c == ' ' || c == '\t' || c == 0x3000 || between(c, 0x2000, 0x2006) || between(c, 0x2008, 0x200A);
}
// Chinese, Japanese and Korean. Lines may break between any two of these characters.
bool ideographic(char32_t c) {
    return between(c, 0x2E80, 0x30FF) || between(c, 0x3100, 0x312F) || between(c, 0x31A0, 0x9FFF) || between(c, 0xAC00, 0xD7A3) ||
           between(c, 0xF900, 0xFAFF) || between(c, 0xFF01, 0xFF9F) || between(c, 0x20000, 0x3FFFF);
}
// Characters that must not start a line.
bool closing(char32_t c) {
    constexpr std::u32string_view set =
        U"!),.:;?]}%\u00BB\u2019\u201D\u2026\u3001\u3002\u3005\u3009\u300B\u300D\u300F\u3011\u3015\u3017\u3041\u3043"
        U"\u3045\u3047\u3049\u3063\u3083\u3085\u3087\u308E\u30A1\u30A3\u30A5\u30A7\u30A9\u30C3\u30E3\u30E5\u30E7"
        U"\u30EE\u30FB\u30FC\uFF01\uFF09\uFF0C\uFF0E\uFF1A\uFF1B\uFF1F\uFF3D\uFF5D";
    return set.find(c) != set.npos;
}
// Characters that must not end a line.
bool opening(char32_t c) {
    constexpr std::u32string_view set =
        U"([{\u00AB\u2018\u201C\u3008\u300A\u300C\u300E\u3010\u3014\u3016\uFF08\uFF3B\uFF5B";
    return set.find(c) != set.npos;
}
bool breaks(char32_t before, char32_t after) {
    if (space(after) || closing(after) || opening(before))
        return false;
    return space(before) || before == 0x200B || before == '-' || before == 0x2010 || before == 0x2013 ||
           before == 0x2014 || ideographic(before) || ideographic(after);
}
bool complex(char32_t c) {
    return between(c, 0x0590, 0x08FF) || between(c, 0x0900, 0x0DFF) || between(c, 0x0E00, 0x0FFF) ||
           between(c, 0x1000, 0x109F) || between(c, 0x1780, 0x18AF) || between(c, 0xFB1D, 0xFDFF) ||
           between(c, 0xFE70, 0xFEFC) || between(c, 0x10800, 0x10FFF) || between(c, 0x1E800, 0x1EFFF);
}

// Big-endian reads that return zero past the end. Damaged offsets cannot leave the file.
struct Bytes {
    std::span<const unsigned char> data;
    [[nodiscard]] unsigned u8(std::size_t at) const { return at < data.size() ? data[at] : 0u; }
    [[nodiscard]] unsigned u16(std::size_t at) const { return u8(at) << 8 | u8(at + 1); }
    [[nodiscard]] int i16(std::size_t at) const { return std::int16_t(u16(at)); }
    [[nodiscard]] std::size_t u32(std::size_t at) const { return std::size_t(u16(at)) << 16 | u16(at + 2); }
    [[nodiscard]] bool holds(std::size_t at, std::size_t count) const {
        return at <= data.size() && count <= data.size() - at;
    }
};
struct Table {
    std::size_t offset = 0, length = 0;
};

struct Face {
    std::vector<unsigned char> file;
    stbtt_fontinfo info{};
    int ascent = 0, descent = 0, gap = 0;
    std::vector<unsigned> next;
    std::vector<bool> usable;                      // Glyphs whose outline is safe to rasterize.
    std::vector<std::vector<std::size_t>> pairs;   // GPOS pair subtables of each kern lookup.
    Table kern;                                    // Used only without GPOS kerning.
    std::size_t map = 0;                           // The chosen character map.
    unsigned place = 0;                            // Index in a collection.

    [[nodiscard]] Bytes bytes() const { return {file}; }
    void check(std::size_t start);
    void selectMap(const Table& cmap);
    void openOutlines(const Table& cff);
    [[nodiscard]] unsigned glyph(char32_t code) const;
    void checkOutlines(const Table& glyf, const Table& loca, bool wide);
    void findPairs(const Table& gpos);
    [[nodiscard]] int kerning(unsigned left, unsigned right) const;
};

void require(bool ok) {
    if (!ok)
        throw std::invalid_argument("The font file is damaged or has an unsupported format. Use a .ttf, .otf or .ttc file with outlines");
}

// The cell of the largest sheet without the empty texel on each side, in pixels.
constexpr int largest = int(render::GlyphSheet::maxSize) - 2;

void checkStyle(const Style& style) {
    const auto check = [](bool ok, const char* name, float value, const char* range) {
        if (ok)
            return;
        std::array<char, 200> text{};
        std::snprintf(text.data(), text.size(), "Style::%s is %g. It has to be %s", name, double(value), range);
        throw std::invalid_argument(text.data());
    };
    static_assert(largest == 4094);
    constexpr float finite = 1e6f; // Keeps the sums of a long text finite.
    check(style.size > 0 && style.size <= float(largest), "size", style.size, "above 0 and at most 4094 pixels, the space of the largest glyph sheet");
    check(style.width >= 0 && std::isfinite(style.width), "width", style.width, "0 or a positive number of pixels");
    check(style.lineHeight >= 0 && style.lineHeight <= finite, "lineHeight", style.lineHeight, "from 0 to 1000000");
    check(std::abs(style.spacing) <= finite, "spacing", style.spacing, "from -1000000 to 1000000 pixels");
    check(style.align >= Align::left && style.align <= Align::end, "align", float(style.align), "a value of text::Align");
    check(style.direction >= Direction::automatic && style.direction <= Direction::rightToLeft, "direction", float(style.direction), "a value of text::Direction");
}

// stb_truetype trusts every offset. Check what it reads before it sees the file.
void Face::check(std::size_t start) {
    const auto f = bytes();
    require(f.holds(start, 12));
    const unsigned count = f.u16(start + 4);
    require(count && f.holds(start + 12, std::size_t(count) * 16));
    const auto find = [&](const char* tag) {
        for (unsigned i = 0; i < count; ++i)
            if (const auto at = start + 12 + i * 16; std::memcmp(file.data() + at, tag, 4) == 0)
                return Table{f.u32(at + 8), f.u32(at + 12)};
        return Table{};
    };
    for (unsigned i = 0; i < count; ++i)
        require(f.holds(f.u32(start + 12 + i * 16 + 8), f.u32(start + 12 + i * 16 + 12)));
    const auto head = find("head"), hhea = find("hhea"), maxp = find("maxp"), hmtx = find("hmtx"),
               cmap = find("cmap"), loca = find("loca"), glyf = find("glyf");
    require(hmtx.length && head.length >= 54 && hhea.length >= 36 && maxp.length >= 6 && cmap.length >= 4);
    const std::size_t glyphs = f.u16(maxp.offset + 4), metrics = f.u16(hhea.offset + 34);
    require(glyphs && metrics && metrics <= glyphs && hmtx.length >= metrics * 4 + (glyphs - metrics) * 2);
    const auto em = f.u16(head.offset + 18);
    require(em >= 16 && em <= 16384);
    selectMap(cmap);
    usable.assign(glyphs, true);
    if (glyf.length) {
        const bool wide = f.u16(head.offset + 50) != 0;
        require(f.u16(head.offset + 50) <= 1 && loca.length >= (glyphs + 1) * (wide ? 4 : 2));
        checkOutlines(glyf, loca, wide);
    } else {
        openOutlines(find("CFF "));
    }
    info.data = file.data();
    info.fontstart = int(start);
    info.head = int(head.offset);
    info.hhea = int(hhea.offset);
    info.hmtx = int(hmtx.offset);
    info.loca = int(loca.offset);
    info.glyf = glyf.length ? int(glyf.offset) : 0;
    info.numGlyphs = int(glyphs);
    info.indexToLocFormat = int(f.u16(head.offset + 50));
    info.svg = -1;
    findPairs(find("GPOS"));
    if (pairs.empty())
        kern = find("kern");
}

// Prefer the Unicode map with the widest range.
void Face::selectMap(const Table& cmap) {
    const auto f = bytes();
    const std::size_t maps = f.u16(cmap.offset + 2);
    require(f.holds(cmap.offset + 4, maps * 8));
    int best = 0;
    for (std::size_t i = 0; i < maps; ++i) {
        const auto record = cmap.offset + 4 + i * 8;
        const auto platform = f.u16(record), encoding = f.u16(record + 2);
        if (!(platform == 0 && encoding != 5) && !(platform == 3 && (encoding == 1 || encoding == 10)))
            continue;
        const auto at = cmap.offset + f.u32(record + 4);
        const auto format = f.u16(at);
        const int rank = format == 12 ? 5 : format == 13 ? 4 : format == 4 ? 3 : format == 6 ? 2 : format == 0 ? 1 : 0;
        const std::size_t size = format >= 12  ? 16 + std::min<std::size_t>(f.u32(at + 12), 0x110000) * 12
                                 : format == 4 ? 16 + std::size_t(f.u16(at + 6)) / 2 * 8
                                 : format == 6 ? 10 + std::size_t(f.u16(at + 8)) * 2
                                               : 262;
        if (rank <= best)
            continue;
        require(f.holds(at, size));
        best = rank;
        map = at;
    }
    require(best != 0);
}

// Glyph of a character, or 0. The caller checks that the index exists.
unsigned Face::glyph(char32_t code) const {
    const auto f = bytes();
    const std::size_t c = code;
    switch (f.u16(map)) {
    case 0:
        return c < 256 ? f.u8(map + 6 + c) : 0;
    case 6: {
        const std::size_t first = f.u16(map + 6);
        return c >= first && c - first < f.u16(map + 8) ? f.u16(map + 10 + (c - first) * 2) : 0;
    }
    case 4: {
        if (c > 0xFFFF)
            return 0;
        const std::size_t segments = f.u16(map + 6) / 2, ends = map + 14, starts = ends + 2 + segments * 2,
                          deltas = starts + segments * 2, ranges = deltas + segments * 2;
        std::size_t low = 0, high = segments;
        while (low < high) {
            const auto mid = (low + high) / 2;
            if (f.u16(ends + mid * 2) < c)
                low = mid + 1;
            else
                high = mid;
        }
        const std::size_t first = f.u16(starts + low * 2);
        if (low == segments || c < first)
            return 0;
        const unsigned delta = f.u16(deltas + low * 2), range = f.u16(ranges + low * 2);
        if (!range)
            return (unsigned(c) + delta) & 0xFFFF;
        const unsigned listed = f.u16(ranges + low * 2 + range + (c - first) * 2);
        return listed ? (listed + delta) & 0xFFFF : 0;
    }
    default: {
        std::size_t low = 0, high = std::min<std::size_t>(f.u32(map + 12), 0x110000);
        while (low < high) {
            const auto mid = (low + high) / 2, group = map + 16 + mid * 12;
            if (c < f.u32(group))
                high = mid;
            else if (c > f.u32(group + 4))
                low = mid + 1;
            else
                return unsigned(f.u32(group + 8) + (f.u16(map) == 12 ? c - f.u32(group) : 0));
        }
        return 0;
    }
    }
}

// Follows stbtt_InitFont, which assumes 512 MB of CFF data. Its buffer reads stop at the
// size given here, so the real table length keeps them inside the file.
void Face::openOutlines(const Table& cff) {
    require(cff.length >= 4 && cff.length < (1u << 30));
    info.cff = stbtt__new_buf(file.data() + cff.offset, cff.length);
    auto b = info.cff;
    stbtt__buf_skip(&b, 2);
    stbtt__buf_seek(&b, stbtt__buf_get8(&b));
    stbtt__cff_get_index(&b); // Names.
    auto top = stbtt__cff_index_get(stbtt__cff_get_index(&b), 0);
    stbtt__cff_get_index(&b); // Strings.
    info.gsubrs = stbtt__cff_get_index(&b);
    stbtt_uint32 kind = 2, shapes = 0, dicts = 0, select = 0;
    stbtt__dict_get_ints(&top, 17, 1, &shapes);
    stbtt__dict_get_ints(&top, 0x100 | 6, 1, &kind);
    stbtt__dict_get_ints(&top, 0x100 | 36, 1, &dicts);
    stbtt__dict_get_ints(&top, 0x100 | 37, 1, &select);
    info.subrs = stbtt__get_subrs(b, top);
    require(kind == 2 && shapes && shapes < cff.length && dicts < cff.length && select < cff.length);
    if (dicts) {
        require(select != 0);
        stbtt__buf_seek(&b, int(dicts));
        info.fontdicts = stbtt__cff_get_index(&b);
        info.fdselect = stbtt__buf_range(&b, int(select), b.size - int(select));
    }
    stbtt__buf_seek(&b, int(shapes));
    info.charstrings = stbtt__cff_get_index(&b);
}

void Face::checkOutlines(const Table& glyf, const Table& loca, bool wide) {
    const auto f = bytes();
    constexpr unsigned unknown = UINT32_MAX, active = UINT32_MAX - 1, broken = UINT32_MAX - 2, most = 20000;
    constexpr unsigned deepest = 8;
    std::vector<unsigned> points(usable.size(), unknown);
    std::vector<unsigned char> height(usable.size(), 0); // Levels of parts below a glyph.
    const auto visit = [&](auto& self, std::size_t glyph, unsigned depth) -> unsigned {
        if (glyph >= points.size() || depth > deepest || points[glyph] == active)
            return broken;
        if (points[glyph] != unknown)
            return points[glyph];
        points[glyph] = active;
        const auto measure = [&]() -> unsigned {
            const auto offset = [&](std::size_t i) {
                return wide ? f.u32(loca.offset + i * 4) : std::size_t(f.u16(loca.offset + i * 2)) * 2;
            };
            const auto first = offset(glyph), last = offset(glyph + 1);
            if (first == last)
                return 0;
            if (last < first || last > glyf.length || last - first < 10)
                return broken;
            const Bytes g{f.data.subspan(glyf.offset + first, last - first)};
            const int contours = g.i16(0);
            std::size_t at = 10;
            if (contours > 0) {
                int end = -1;
                std::vector<int> lone; // Contours of one point.
                for (int c = 0; c < contours; ++c, at += 2) {
                    if (!g.holds(at, 2) || int(g.u16(at)) <= end)
                        return broken;
                    if (int(g.u16(at)) == end + 1)
                        lone.push_back(end + 1);
                    end = int(g.u16(at));
                }
                at += 2 + std::size_t(g.u16(at));
                std::size_t coordinates = 0, next = 0;
                for (int left = end + 1; left > 0;) {
                    if (!g.holds(at, 1))
                        return broken;
                    const auto flag = g.u8(at++);
                    const int repeat = 1 + ((flag & 8) ? int(g.u8(at++)) : 0);
                    const auto size = [&](unsigned byte, unsigned same) { return flag & byte ? 1 : flag & same ? 0 : 2; };
                    if (repeat > left)
                        return broken;
                    // stb_truetype reads the point after a curve control point.
                    for (const int past = end + 1 - left + repeat; next < lone.size() && lone[next] < past; ++next)
                        if (!(flag & 1))
                            return broken;
                    coordinates += std::size_t(repeat) * std::size_t(size(2, 16) + size(4, 32));
                    left -= repeat;
                }
                return g.holds(at, coordinates) && end < int(most) ? unsigned(end) + 1 : broken;
            }
            if (contours == 0)
                return 0;
            unsigned total = 0, flags = 0x20;
            while (flags & 0x20) {
                if (!g.holds(at, 4))
                    return broken;
                flags = g.u16(at);
                const std::size_t child = g.u16(at + 2);
                const auto part = self(self, child, depth + 1);
                at += 4 + (flags & 1 ? 4 : 2) + (flags & 8 ? 2 : flags & 0x40 ? 4 : flags & 0x80 ? 8 : 0);
                if (part > most || (total += part) > most || !(flags & 2) || !g.holds(at, 0))
                    return broken; // Includes point-matched parts, which stb_truetype skips.
                height[glyph] = std::max<unsigned char>(height[glyph], static_cast<unsigned char>(height[child] + 1));
                if (height[glyph] > deepest)
                    return broken;
            }
            return total;
        };
        return points[glyph] = measure();
    };
    for (std::size_t i = 0; i < usable.size(); ++i)
        usable[i] = visit(visit, i, 0) <= most;
}

// Collect the pair adjustments of every kern feature, through extension lookups too.
void Face::findPairs(const Table& gpos) {
    const auto f = bytes();
    if (gpos.length < 10)
        return;
    const auto features = gpos.offset + f.u16(gpos.offset + 6), lookups = gpos.offset + f.u16(gpos.offset + 8);
    std::vector<unsigned> order;
    for (unsigned i = 0; i < f.u16(features); ++i) {
        const auto record = features + 2 + i * 6;
        if (f.u32(record) != 0x6B65726E) // kern
            continue;
        const auto feature = features + f.u16(record + 4);
        for (unsigned k = 0; k < f.u16(feature + 2) && order.size() < 1024; ++k)
            order.push_back(f.u16(feature + 4 + k * 2));
    }
    std::ranges::sort(order);
    order.erase(std::ranges::unique(order).begin(), order.end());
    for (const auto index : order) {
        if (index >= f.u16(lookups))
            continue;
        const auto lookup = lookups + f.u16(lookups + 2 + index * 2);
        const auto type = f.u16(lookup);
        std::vector<std::size_t> parts;
        for (unsigned k = 0; k < f.u16(lookup + 4); ++k) {
            auto part = lookup + f.u16(lookup + 6 + k * 2);
            auto kind = type;
            if (type == 9) {
                kind = f.u16(part + 2);
                part += f.u32(part + 4);
            }
            if (kind == 2 && f.holds(part, 10))
                parts.push_back(part);
        }
        if (!parts.empty())
            pairs.push_back(std::move(parts));
    }
}

// Index in a coverage table, or -1.
int covered(const Bytes& f, std::size_t at, unsigned glyph) {
    const unsigned format = f.u16(at);
    unsigned low = 0, high = f.u16(at + 2);
    while (low < high) {
        const unsigned mid = (low + high) / 2;
        const auto record = at + 4 + std::size_t(mid) * (format == 1 ? 2 : 6);
        const unsigned first = f.u16(record), last = format == 1 ? first : f.u16(record + 2);
        if (glyph < first)
            high = mid;
        else if (glyph > last)
            low = mid + 1;
        else
            return format == 1 ? int(mid) : format == 2 ? int(f.u16(record + 4) + glyph - first) : -1;
    }
    return -1;
}
unsigned classOf(const Bytes& f, std::size_t at, unsigned glyph) {
    if (f.u16(at) == 1) {
        const unsigned first = f.u16(at + 2);
        return glyph >= first && glyph - first < f.u16(at + 4) ? f.u16(at + 6 + std::size_t(glyph - first) * 2) : 0;
    }
    unsigned low = 0, high = f.u16(at) == 2 ? f.u16(at + 2) : 0;
    while (low < high) {
        const unsigned mid = (low + high) / 2;
        const auto record = at + 4 + std::size_t(mid) * 6;
        if (glyph < f.u16(record))
            high = mid;
        else if (glyph > f.u16(record + 2))
            low = mid + 1;
        else
            return f.u16(record + 4);
    }
    return 0;
}

int Face::kerning(unsigned left, unsigned right) const {
    const auto f = bytes();
    int total = 0;
    for (const auto& lookup : pairs)
        for (const auto part : lookup) {
            const int index = covered(f, part + f.u16(part + 2), left);
            if (index < 0)
                continue;
            const unsigned one = f.u16(part + 4), two = f.u16(part + 6);
            const std::size_t advance = std::size_t(std::popcount(one & 3u)) * 2;
            const std::size_t record = std::size_t(std::popcount(one & 255u) + std::popcount(two & 255u)) * 2;
            if (f.u16(part) == 1) {
                const auto set = part + f.u16(part + 10 + std::size_t(index) * 2);
                unsigned low = 0, high = f.u16(set);
                bool found = false;
                while (low < high && !found) {
                    const unsigned mid = (low + high) / 2;
                    const auto at = set + 2 + std::size_t(mid) * (record + 2);
                    const unsigned second = f.u16(at);
                    if (right < second)
                        high = mid;
                    else if (right > second)
                        low = mid + 1;
                    else {
                        total += one & 4 ? f.i16(at + 2 + advance) : 0;
                        found = true;
                    }
                }
                if (!found)
                    continue; // A later subtable may list this pair.
            } else if (f.u16(part) == 2) {
                const std::size_t first = classOf(f, part + f.u16(part + 8), left),
                                  second = classOf(f, part + f.u16(part + 10), right), width = f.u16(part + 14);
                if (first >= f.u16(part + 12) || second >= width)
                    continue;
                total += one & 4 ? f.i16(part + 16 + (first * width + second) * record + advance) : 0;
            } else {
                continue;
            }
            break;
        }
    if (!pairs.empty() || kern.length < 18 || f.u16(kern.offset) != 0 || (f.u16(kern.offset + 8) & 0xFF07) != 1)
        return total;
    unsigned low = 0, high = f.u16(kern.offset + 10);
    const std::size_t wanted = std::size_t(left) << 16 | right;
    while (low < high) {
        const unsigned mid = (low + high) / 2;
        const auto at = kern.offset + 18 + std::size_t(mid) * 6;
        if (wanted < f.u32(at))
            high = mid;
        else if (wanted > f.u32(at))
            low = mid + 1;
        else
            return f.i16(at + 4);
    }
    return 0;
}

struct Key {
    unsigned face, glyph, size, phase;
    bool operator==(const Key&) const = default;
};
struct Hash {
    std::size_t operator()(const Key& k) const noexcept {
        std::uint64_t h = (std::uint64_t(k.face) << 48) ^ (std::uint64_t(k.glyph) << 24) ^ (k.size << 3) ^ k.phase;
        h = (h ^ (h >> 31)) * 0x9E3779B97F4A7C15ull;
        return std::size_t(h ^ (h >> 29));
    }
};
struct Cell {
    int left, top; // Bitmap offset from the snapped pen on the baseline.
    render::GlyphSheet::Rect area;
};
struct Shelf {
    unsigned y, height, used;
};
// One laid-out character before rasterization.
struct Item {
    unsigned face, glyph;
    float x, advance;
    char32_t code;
    bool visible;
    unsigned at;
};
// Characters with one font, script and level.
struct Run {
    enum class Kind { shaped, missing, tab };
    Kind kind = Kind::shaped;
    unsigned first = 0, count = 0, face = 0;
    unsigned glyphs = 0, end = 0; // In the paragraph, from left to right.
};
struct Paragraph {
    std::vector<Character> text;
    std::vector<Run> runs;
    std::vector<Glyph> glyphs;
    std::vector<int> advance;      // Of the glyphs that start with each character, in units of its font.
    std::vector<unsigned char> cut; // Line break opportunities: 1 only if necessary, 2 preferred.
    bool rightToLeft = false;
    unsigned missing = 0;
};
constexpr std::size_t kept = 512; // Paragraphs in each of the two generations of the cache.
bool newline(char32_t c) {
    return c == '\n' || c == 0x2028 || c == 0x2029;
}
bool empty(char32_t c) { // Has an advance but no visible shape.
    return space(c) || c == 0xA0 || c == 0x2007 || c == 0x202F;
}
} // namespace

char32_t decode(std::string_view& s) noexcept {
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(s[i]); };
    const unsigned first = byte(0);
    if (first < 0x80) {
        s.remove_prefix(1);
        return first;
    }
    unsigned length = 0, low = 0x80, high = 0xBF;
    char32_t value = 0;
    if (first >= 0xC2 && first <= 0xDF) {
        length = 2;
        value = first & 0x1F;
    } else if ((first & 0xF0) == 0xE0) {
        length = 3;
        value = first & 0x0F;
        if (first == 0xE0)
            low = 0xA0; // Overlong.
        if (first == 0xED)
            high = 0x9F; // Surrogates.
    } else if (first >= 0xF0 && first <= 0xF4) {
        length = 4;
        value = first & 0x07;
        if (first == 0xF0)
            low = 0x90;
        if (first == 0xF4)
            high = 0x8F; // Past U+10FFFF.
    } else {
        s.remove_prefix(1);
        return replacement;
    }
    for (unsigned i = 1; i < length; ++i) {
        if (i >= s.size() || byte(i) < low || byte(i) > high) {
            s.remove_prefix(i);
            return replacement;
        }
        value = value << 6 | (byte(i) & 0x3Fu);
        low = 0x80;
        high = 0xBF;
    }
    s.remove_prefix(length);
    return value;
}

struct Fonts::Impl {
    std::vector<std::unique_ptr<Face>> faces;
    std::shared_ptr<render::GlyphSheet> current;
    std::shared_ptr<const render::GlyphSheet> shared;
    std::unordered_map<Key, Cell, Hash> cells;
    std::vector<Shelf> shelves;
    std::vector<unsigned char> scratch;
    std::vector<Item> items;
    std::unique_ptr<Shaper> shaper;
    std::unordered_map<std::string, Paragraph> recent, older; // Shaped paragraphs. Independent of the text size.
    std::string name;                                         // Key of a paragraph in the cache.
    std::vector<Glyph> again;
    bool overflow = false; // A glyph did not fit since the last beginFrame.
    bool clean = true;     // The sheet started empty at the last beginFrame.

    void start(unsigned size) {
        auto next = std::make_shared<render::GlyphSheet>();
        next->size = size;
        next->coverage.resize(std::size_t(size) * size);
        current = std::move(next);
        shared = current;
        cells.clear();
        shelves.clear();
    }
    void forget() {
        recent.clear();
        older.clear();
    }
    const Face& face(Id id) const {
        if (id >= faces.size())
            throw std::invalid_argument("The font " + std::to_string(id) + " is not known. Use an ID that Fonts::add() of the same object returned");
        return *faces[id];
    }
    // Depth first through the fallback chain. Cycles are rejected in fallback().
    bool find(Id id, char32_t code, unsigned& owner, unsigned& glyph) const {
        const auto& f = *faces[id];
        glyph = f.glyph(code);
        if (glyph && glyph < f.usable.size() && f.usable[glyph]) {
            owner = id;
            return true;
        }
        if (std::ranges::any_of(f.next, [&](unsigned next) { return find(next, code, owner, glyph); }))
            return true;
        owner = id; // Glyph 0 always exists. Never hand out a damaged index.
        glyph = 0;
        return false;
    }
    bool reaches(Id from, Id target) const {
        return from == target ||
               std::ranges::any_of(faces[from]->next, [&](unsigned next) { return reaches(next, target); });
    }
    bool drawable(unsigned owner, unsigned glyph) const {
        if (!faces[owner]->usable[glyph])
            return false;
        // Measure the points. A font can list a contour that covers nothing.
        stbtt_vertex* points = nullptr;
        const int count = stbtt_GetGlyphShape(&faces[owner]->info, int(glyph), &points);
        int x0 = INT_MAX, y0 = INT_MAX, x1 = INT_MIN, y1 = INT_MIN;
        for (int i = 0; i < count; ++i) {
            x0 = std::min(x0, int(points[i].x)), x1 = std::max(x1, int(points[i].x));
            y0 = std::min(y0, int(points[i].y)), y1 = std::max(y1, int(points[i].y));
        }
        stbtt_FreeShape(&faces[owner]->info, points);
        return x1 > x0 && y1 > y0;
    }
    bool place(unsigned w, unsigned h, unsigned& x, unsigned& y) {
        // Group similar heights, so many text sizes share shelves.
        unsigned shelfHeight = 8;
        while (shelfHeight < h)
            shelfHeight += std::max(4u, shelfHeight / 4);
        const auto size = current->size;
        Shelf* best = nullptr;
        for (auto& shelf : shelves)
            if (shelf.height >= h && shelf.height <= shelfHeight && size - shelf.used >= w &&
                (!best || shelf.height < best->height))
                best = &shelf;
        if (!best) {
            const unsigned top = shelves.empty() ? 0 : shelves.back().y + shelves.back().height;
            if (w > size || size - top < h)
                return false;
            shelves.push_back({top, std::min(shelfHeight, size - top), 0});
            best = &shelves.back();
        }
        x = best->used;
        y = best->y;
        best->used += w;
        return true;
    }
    const Cell* raster(const Key& key, float scale) {
        if (const auto found = cells.find(key); found != cells.end())
            return &found->second;
        const auto& info = faces[key.face]->info;
        const float shift = float(key.phase & 3) * .25f, down = float(key.phase >> 2) * .25f;
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        const int stroke = std::max(1, int(key.size) / 128);
        if (key.glyph == box) {
            x0 = stroke;
            x1 = x0 + std::max(3, int(key.size) / 16);
            y0 = -std::max(4, int(key.size) * 7 / 80);
        } else if (faces[key.face]->usable[key.glyph])
            stbtt_GetGlyphBitmapBoxSubpixel(&info, int(key.glyph), scale, scale, shift, down, &x0, &y0, &x1, &y1);
        Cell cell{x0, y0, {}};
        if (x1 > x0 && y1 > y0) {
            if (std::int64_t(x1) - x0 > largest || std::int64_t(y1) - y0 > largest)
                return nullptr; // No sheet can hold it, so a larger or an empty one would not help.
            const auto w = unsigned(x1 - x0), h = unsigned(y1 - y0);
            unsigned x = 0, y = 0;
            // One empty texel on each side keeps neighbours out of the linear filter.
            if (!place(w + 2, h + 2, x, y)) {
                overflow = true;
                return nullptr;
            }
            scratch.assign(std::size_t(w) * h, 0);
            if (key.glyph != box)
                stbtt_MakeGlyphBitmapSubpixel(&info, scratch.data(), int(w), int(h), int(w), scale, scale, shift, down,
                                              int(key.glyph));
            else
                for (unsigned i = 0; i < w * h; ++i) {
                    const int px = int(i % w), py = int(i / w), edge = std::min({px, py, int(w) - 1 - px, int(h) - 1 - py});
                    scratch[i] = edge < stroke ? 255 : 0;
                }
            cell.area = {x + 1, y + 1, w, h};
            for (unsigned row = 0; row < h; ++row)
                std::memcpy(current->coverage.data() + std::size_t(y + 1 + row) * current->size + x + 1,
                            scratch.data() + std::size_t(row) * w, w);
            current->writes.push_back(cell.area);
        }
        return &cells.emplace(key, cell).first->second;
    }
    // Adds a glyph with its pen at x and y, which counts downwards.
    void put(Layout& out, unsigned owner, unsigned glyph, unsigned sizeKey, float x, float y, bool fine, unsigned at) {
        // Quarter-pixel phases keep small text evenly spaced. Large text snaps.
        const auto snap = [&](float v) { return fine ? std::round(v * 4) : std::round(v) * 4; };
        const float across = snap(x), below = snap(y), column = std::floor(across / 4), row = std::floor(below / 4);
        const auto* cell = raster({owner, glyph, sizeKey, unsigned(across - column * 4) | unsigned(below - row * 4) << 2},
                                  stbtt_ScaleForMappingEmToPixels(&faces[owner]->info, float(sizeKey) / 8));
        if (!cell) {
            ++out.deferred;
            return;
        }
        if (!cell->area.width)
            return;
        const float texel = 1.f / float(current->size);
        const glm::vec2 extent(cell->area.width, cell->area.height);
        out.quads.push_back({{column + float(cell->left), row + float(cell->top), extent},
                             {float(cell->area.x) * texel, float(cell->area.y) * texel, extent * texel}});
        out.at.push_back(at);
    }
    // Glyph for a character that no font has.
    void standIn(Id id, unsigned& owner, unsigned& glyph) const {
        if ((!find(id, replacement, owner, glyph) || !drawable(owner, glyph)) && !drawable(owner = id, glyph = 0))
            glyph = box;
    }
    [[nodiscard]] float advanceOf(unsigned owner, unsigned glyph, float size) const {
        if (glyph == box)
            return .6f * size;
        int wide = 0, bearing = 0;
        stbtt_GetGlyphHMetrics(&faces[owner]->info, int(glyph), &wide, &bearing);
        return float(wide) * stbtt_ScaleForMappingEmToPixels(&faces[owner]->info, size);
    }
    Layout layout(Id id, std::string_view utf8, const Style& style, bool draw);
    // Layout with a shaper.
    [[nodiscard]] bool draws(unsigned face, std::span<const Character> cluster) const;
    bool cover(Id id, std::span<const Character> cluster, unsigned& owner) const;
    const Paragraph& paragraph(Id id, std::string_view text, const Style& style);
    void lines(Id id, const Paragraph& text, unsigned start, const Style& style, unsigned sizeKey, float ascent, float advance, bool draw, Layout& out);
};

Layout Fonts::Impl::layout(Id id, std::string_view utf8, const Style& style, bool draw) {
    const auto& primary = face(id);
    checkStyle(style);
    // Quantize once, so the cache key and the metrics agree.
    const auto sizeKey = std::max(1u, unsigned(std::lround(style.size * 8)));
    const float size = float(sizeKey) / 8;
    const auto scaleOf = [&](const Face& f) { return stbtt_ScaleForMappingEmToPixels(&f.info, size); };
    const float scale = scaleOf(primary);
    const float ascent = std::round(float(primary.ascent) * scale);
    const float advance = std::max(1.f, std::round(float(primary.ascent - primary.descent + primary.gap) * scale *
                                                   style.lineHeight));
    const float limit = style.width > 0 ? style.width : std::numeric_limits<float>::infinity();

    Layout out;
    items.clear();
    float pen = 0;
    const auto flush = [&](std::size_t count) { // Emit items[0, count) as one line.
        std::size_t end = count;
        while (end && space(items[end - 1].code))
            --end;
        const float length = end ? items[end - 1].x + items[end - 1].advance - style.spacing : 0;
        out.size.x = std::max(out.size.x, length);
        const float room = style.width > 0 ? style.width - length : -length;
        const float left = style.align == Align::center                            ? room * .5f
                           : style.align == Align::right || style.align == Align::end ? room
                                                                                      : 0;
        const float baseline = ascent + advance * float(out.lines);
        ++out.lines;
        if (draw) {
            for (std::size_t i = 0; i < end; ++i) {
                const auto& item = items[i];
                if (!item.visible)
                    continue;
                put(out, item.face, item.glyph, sizeKey, left + item.x, baseline, size <= 48, item.at);
            }
        }
    };
    const auto carry = [&](std::size_t count) { // Start the next line with items[count, end).
        items.erase(items.begin(), items.begin() + std::ptrdiff_t(count));
        const float origin = items.empty() ? pen : items.front().x;
        for (auto& item : items)
            item.x -= origin;
        pen -= origin;
    };

    const float extent = float(primary.ascent - primary.descent) * scale;
    if (shaper) {
        const auto* begin = utf8.data();
        for (bool more = true; more;) {
            const auto from = unsigned(utf8.data() - begin);
            auto rest = utf8;
            std::size_t length = utf8.size();
            more = false;
            while (!rest.empty() && !more) {
                const auto at = utf8.size() - rest.size();
                if ((more = newline(decode(rest))))
                    length = at;
            }
            const auto& shaped = paragraph(id, utf8.substr(0, length), style);
            if (!from)
                out.rightToLeft = shaped.rightToLeft;
            out.missing += shaped.missing;
            lines(id, shaped, from, style, sizeKey, ascent, advance, draw, out);
            utf8 = rest;
        }
        out.size.y = advance * float(out.lines - 1) + std::ceil(extent);
        return out;
    }
    const auto* begin = utf8.data();
    while (!utf8.empty()) {
        const auto at = unsigned(utf8.data() - begin);
        const char32_t code = decode(utf8);
        if (newline(code)) {
            flush(items.size());
            items.clear();
            pen = 0;
            continue;
        }
        if (code != '\t' && invisible(code)) {
            if (code == 0x200B && !items.empty())
                items.push_back({id, 0, pen, 0, code, false, at}); // Keeps the break opportunity.
            continue;
        }
        out.unshaped += complex(code);
        unsigned owner = id, glyph = 0;
        const bool blank = empty(code);
        bool found = code != '\t' && find(id, code, owner, glyph);
        if (!found && blank && code != 0x3000)
            found = find(id, U' ', owner, glyph);
        if (!found && !blank) {
            ++out.missing;
            standIn(id, owner, glyph);
        }
        const auto& f = *faces[owner];
        const float unit = scaleOf(f);
        int wide = 0, bearing = 0;
        if (glyph == box)
            wide = int(.6f * size / unit);
        else
            stbtt_GetGlyphHMetrics(&f.info, int(glyph), &wide, &bearing);
        if (!items.empty() && items.back().face == owner && items.back().glyph && glyph && glyph != box &&
            items.back().glyph != box)
            pen += float(f.kerning(items.back().glyph, glyph)) * unit;
        Item item{owner, glyph, pen, float(wide) * unit * (code == '\t' ? 4.f : 1.f) + style.spacing, code, !blank, at};
        if (code == 0x3000 && !glyph)
            item.advance = size + style.spacing;
        items.push_back(item);
        pen += item.advance;
        // Spaces hang past the edge. Anything else moves to the next line.
        if (!blank && pen - style.spacing > limit && items.size() > 1) {
            std::size_t split = items.size() - 1;
            while (split && !breaks(items[split - 1].code, items[split].code))
                --split;
            if (!split) // One word is wider than the box. Cut it at the last character.
                split = items.size() - 1;
            flush(split);
            carry(split);
        }
    }
    flush(items.size());
    items.clear();
    out.size.y = advance * float(out.lines - 1) + std::ceil(extent);
    return out;
}

bool Fonts::Impl::draws(unsigned owner, std::span<const Character> cluster) const {
    const auto& f = *faces[owner];
    const auto has = [&](char32_t c) {
        const auto glyph = f.glyph(c);
        return glyph && glyph < f.usable.size() && f.usable[glyph];
    };
    const auto either = [&](char32_t c) { // The character itself, or its decomposition.
        char32_t base = 0, mark = 0;
        return has(c) || (empty(c) && has(' ')) || (shaper->split(c, base, mark) && has(base) && (!mark || has(mark)));
    };
    for (std::size_t i = 0; i < cluster.size(); ++i) {
        const auto c = cluster[i].code;
        if (invisible(c) || either(c))
            continue;
        const auto both = i ? shaper->join(cluster[i - 1].code, c) : 0;
        if (!both || !has(both))
            return false;
    }
    return true;
}
// Depth first through the fallback chain, as find.
bool Fonts::Impl::cover(Id id, std::span<const Character> cluster, unsigned& owner) const {
    if (draws(id, cluster)) {
        owner = id;
        return true;
    }
    return std::ranges::any_of(faces[id]->next, [&](unsigned next) { return cover(next, cluster, owner); });
}

const Paragraph& Fonts::Impl::paragraph(Id id, std::string_view text, const Style& style) {
    name.assign(text);
    name += '\0';
    name.append(style.language) += '\0';
    name.append(style.features) += '\0';
    name += char('0' + int(style.direction) + (style.spacing != 0 ? 4 : 0));
    name += std::to_string(id);
    if (const auto found = recent.find(name); found != recent.end())
        return found->second;
    if (recent.size() >= kept) {
        older = std::move(recent);
        recent.clear();
    }
    if (auto found = older.extract(name))
        return recent.insert(std::move(found)).position->second;

    Paragraph out;
    for (auto rest = text; !rest.empty();) {
        const auto at = unsigned(text.size() - rest.size());
        const auto code = decode(rest);
        if (code == '\t' || !(code < 0x20 || between(code, 0x7F, 0x9F))) // Control characters are not drawn.
            out.text.push_back({code, at});
    }
    const auto count = unsigned(out.text.size());
    out.rightToLeft = shaper->examine(out.text, style.direction);
    const Wish wish{style.language, style.features, style.spacing != 0};
    for (unsigned i = 0; i < count;) {
        unsigned end = i + 1;
        while (end < count && out.text[end].inside && out.text[i].code != '\t')
            ++end;
        const auto cluster = std::span(out.text).subspan(i, end - i);
        Run next{Run::Kind::shaped, i, end - i, id};
        if (cluster[0].code == '\t')
            next.kind = Run::Kind::tab;
        else if (!cover(id, cluster, next.face) && !cover(id, cluster.first(1), next.face))
            next.kind = Run::Kind::missing;
        if (!out.runs.empty()) {
            auto& last = out.runs.back();
            const auto &a = out.text[last.first], &b = cluster[0];
            if (last.kind == next.kind && last.face == next.face && a.level == b.level && a.script == b.script) {
                last.count += next.count;
                i = end;
                continue;
            }
        }
        out.runs.push_back(next);
        i = end;
    }
    out.advance.assign(count, 0);
    out.cut.assign(count, 0);
    for (auto& run : out.runs) {
        run.glyphs = unsigned(out.glyphs.size());
        if (run.kind == Run::Kind::shaped) {
            shaper->shape(run.face, out.text, run.first, run.count, wish, out.glyphs);
            for (auto i = std::size_t(run.glyphs); i < out.glyphs.size(); ++i) {
                auto& glyph = out.glyphs[i];
                const auto& usable = faces[run.face]->usable;
                if (glyph.index >= usable.size() || !usable[glyph.index])
                    glyph.index = 0;
                out.missing += !glyph.index;
                out.advance[glyph.character] += glyph.advance;
                out.cut[glyph.character] = 1;
            }
        } else {
            for (auto i = run.first; i < run.first + run.count; ++i)
                out.cut[i] = !out.text[i].inside;
            out.missing += run.kind == Run::Kind::missing ? run.count : 0;
        }
        run.end = unsigned(out.glyphs.size());
    }
    // A line can start at a glyph between two characters that allow a break.
    char32_t before = 0;
    bool glued = false;
    for (unsigned i = 0; i < count; ++i) {
        const auto code = out.text[i].code;
        if (invisible(code) && code != 0x200B && code != '\t') {
            glued |= code == 0x2060 || code == 0xFEFF;
            continue;
        }
        if (out.cut[i] && before && !glued && (out.text[i].word || breaks(before, code)))
            out.cut[i] = 2;
        before = code;
        glued = false;
    }
    return recent.insert_or_assign(name, std::move(out)).first->second;
}

void Fonts::Impl::lines(Id id, const Paragraph& p, unsigned start, const Style& style, unsigned sizeKey, float ascent, float advance, bool draw,
                        Layout& out) {
    const float size = float(sizeKey) / 8;
    const float limit = style.width > 0 ? style.width : std::numeric_limits<float>::infinity();
    const auto count = unsigned(p.text.size());
    const Wish wish{style.language, style.features, style.spacing != 0};
    const float gap = advanceOf(id, faces[id]->glyph(' '), size) * 4;
    const auto spacing = [&](unsigned i) { return p.text[i].joined ? 0.f : style.spacing; };
    unsigned owner = id, stand = 0;
    if (std::ranges::any_of(p.runs, [](const Run& run) { return run.kind == Run::Kind::missing; }))
        standIn(id, owner, stand);
    const float boxed = stand ? advanceOf(owner, stand, size) : advanceOf(id, 0, size);

    struct Part {
        const Run* run;
        unsigned first, end;
        std::uint8_t level;
    };
    std::vector<Part> parts;
    const auto flush = [&](unsigned first, unsigned end) {
        while (end > first && (space(p.text[end - 1].code) || (invisible(p.text[end - 1].code) && !p.advance[end - 1])))
            --end;
        parts.clear();
        for (const auto& run : p.runs) {
            const auto a = std::max(first, run.first), b = std::min(end, run.first + run.count);
            if (a < b)
                parts.push_back({&run, a, b, p.text[run.first].level});
        }
        // Reverses each run of a level or higher, from the highest level down to 1.
        int top = 0;
        for (const auto& part : parts)
            top = std::max(top, int(part.level));
        for (int level = top; level > 0; --level)
            for (auto a = parts.begin(); a != parts.end();) {
                a = std::find_if(a, parts.end(), [&](const Part& part) { return part.level >= level; });
                const auto b = std::find_if(a, parts.end(), [&](const Part& part) { return part.level < level; });
                std::reverse(a, b);
                a = b;
            }
        struct Placed {
            unsigned owner, glyph;
            float x, y;
            bool fine;
            unsigned at;
        };
        thread_local std::vector<Placed> placed;
        placed.clear();
        float pen = 0, tail = 0; // `tail` is the spacing after the last character, which the width excludes.
        for (const auto& part : parts) {
            const auto& run = *part.run;
            if (run.kind != Run::Kind::shaped) {
                for (auto i = part.first; i < part.end; ++i) {
                    if (p.text[i].inside)
                        continue;
                    if (run.kind == Run::Kind::missing)
                        placed.push_back({owner, stand, pen, 0, size <= 48, p.text[i].at});
                    pen += (run.kind == Run::Kind::tab ? gap : boxed) + (tail = style.spacing);
                }
                continue;
            }
            auto glyphs = std::span(p.glyphs).subspan(run.glyphs, run.end - run.glyphs);
            // Glyphs at a cut can change. The surrounding text still determines how they join.
            const auto whole = [&](unsigned at) {
                return std::ranges::any_of(glyphs, [&](const Glyph& glyph) { return glyph.character == at && glyph.whole; });
            };
            if ((part.first > run.first && whole(part.first)) || (part.end < run.first + run.count && whole(part.end))) {
                again.clear();
                shaper->shape(run.face, p.text, part.first, part.end - part.first, wish, again);
                glyphs = again;
            }
            const float unit = stbtt_ScaleForMappingEmToPixels(&faces[run.face]->info, size);
            unsigned last = UINT_MAX;
            for (const auto& glyph : glyphs) {
                const auto at = glyph.character;
                if (at < part.first || at >= part.end)
                    continue;
                if (last != UINT_MAX && last != at)
                    pen += spacing(last);
                last = at;
                const auto& usable = faces[run.face]->usable;
                const auto index = glyph.index < usable.size() ? glyph.index : 0;
                if (index || !empty(p.text[at].code))
                    placed.push_back({run.face, index, pen + float(glyph.x) * unit, -float(glyph.y) * unit, size <= 48 || p.text[at].joined, p.text[at].at});
                pen += float(glyph.advance) * unit;
            }
            if (last != UINT_MAX)
                pen += tail = spacing(last);
        }
        const float length = parts.empty() ? 0 : pen - tail;
        out.size.x = std::max(out.size.x, length);
        const float room = style.width > 0 ? style.width - length : -length;
        const bool right = style.align == Align::right || style.align == (p.rightToLeft ? Align::start : Align::end);
        const float left = style.align == Align::center ? room * .5f : right ? room : 0, baseline = ascent + advance * float(out.lines);
        ++out.lines;
        if (draw)
            for (const auto& glyph : placed)
                put(out, glyph.owner, glyph.glyph, sizeKey, left + glyph.x, baseline + glyph.y, glyph.fine, start + glyph.at);
    };

    // Widths in reading order.
    std::size_t run = 0;
    const auto width = [&](unsigned i) {
        while (i >= p.runs[run].first + p.runs[run].count)
            ++run;
        while (i < p.runs[run].first)
            --run;
        const auto& r = p.runs[run];
        if (!p.cut[i])
            return 0.f;
        if (r.kind != Run::Kind::shaped)
            return (r.kind == Run::Kind::tab ? gap : boxed) + style.spacing;
        return float(p.advance[i]) * stbtt_ScaleForMappingEmToPixels(&faces[r.face]->info, size) + spacing(i);
    };
    unsigned first = 0;
    float pen = 0;
    for (unsigned i = 0; i < count; ++i) {
        pen += width(i);
        if (empty(p.text[i].code) || pen - spacing(i) <= limit || !p.cut[i] || i == first)
            continue;
        unsigned split = i;
        while (split > first && p.cut[split] != 2)
            --split;
        if (split == first)
            split = i;
        flush(first, split);
        first = split;
        pen = 0;
        for (auto k = split; k <= i; ++k)
            pen += width(k);
    }
    flush(first, count);
}

Fonts::Fonts(unsigned sheetSize) : impl(std::make_unique<Impl>()) {
    if (sheetSize < render::GlyphSheet::minSize || sheetSize > render::GlyphSheet::maxSize ||
        (sheetSize & (sheetSize - 1)))
        throw std::invalid_argument("The glyph sheet has " + std::to_string(sheetSize) + " pixels on a side. It has to be a power of two from 256 to 4096");
    impl->start(sheetSize);
}
Fonts::~Fonts() = default;

Fonts::Id Fonts::add(std::span<const std::byte> file, unsigned index) {
    auto face = std::make_unique<Face>();
    face->file.resize(file.size());
    if (!file.empty())
        std::memcpy(face->file.data(), file.data(), file.size());
    auto& bytes = face->file;
    require(bytes.size() >= 16 && bytes.size() <= std::size_t(std::numeric_limits<int>::max()));
    std::size_t start = 0;
    if (std::memcmp(bytes.data(), "ttcf", 4) == 0) {
        const auto count = face->bytes().u32(8);
        if (index >= count || (bytes.size() - 12) / 4 <= index)
            throw std::invalid_argument("The font collection has no face " + std::to_string(index) + ". It has " + std::to_string(count));
        start = face->bytes().u32(12 + std::size_t(index) * 4);
    } else if (index) {
        throw std::invalid_argument("The font file has one face, so its index is 0. It was " + std::to_string(index));
    }
    face->check(start);
    stbtt_GetFontVMetrics(&face->info, &face->ascent, &face->descent, &face->gap);
    if (face->ascent <= face->descent)
        throw std::invalid_argument("The font file has no usable line metrics: its ascent is not above its descent");
    impl->faces.push_back(std::move(face));
    if (impl->shaper)
        impl->shaper->open(std::as_bytes(std::span(impl->faces.back()->file)), index);
    impl->faces.back()->place = index;
    return Id(impl->faces.size() - 1);
}
void Fonts::shape(std::unique_ptr<Shaper> with) {
    if (with)
        for (const auto& face : impl->faces)
            with->open(std::as_bytes(std::span(face->file)), face->place);
    impl->shaper = std::move(with);
    impl->forget();
}
void Fonts::fallback(Id font, Id next) {
    (void)impl->face(font);
    (void)impl->face(next);
    if (impl->reaches(next, font))
        throw std::invalid_argument("Fonts::fallback() would form a cycle: font " + std::to_string(next) + " already leads to font " + std::to_string(font));
    impl->faces[font]->next.push_back(next);
    impl->forget();
}
bool Fonts::has(Id font, char32_t character) const {
    (void)impl->face(font);
    unsigned owner = 0, glyph = 0;
    return character <= 0x10FFFF && impl->find(font, character, owner, glyph);
}
bool Fonts::beginFrame() {
    auto& state = *impl;
    const auto size = state.current->size;
    const unsigned used = state.shelves.empty() ? 0 : state.shelves.back().y + state.shelves.back().height;
    if (!state.overflow && used <= size - size / 4) {
        state.clean = state.cells.empty();
        return false;
    }
    // Grows when a single frame filled a sheet that started empty.
    const bool grow = state.clean && size < render::GlyphSheet::maxSize;
    const bool stuck = state.clean && !grow && !state.overflow;
    if (stuck)
        return false;
    state.start(grow ? size * 2 : size);
    state.overflow = false;
    state.clean = true;
    return true;
}
Layout Fonts::layout(Id font, std::string_view utf8, const Style& style) {
    return impl->layout(font, utf8, style, true);
}
glm::vec2 Fonts::measure(Id font, std::string_view utf8, const Style& style) {
    return impl->layout(font, utf8, style, false).size;
}
const std::shared_ptr<const render::GlyphSheet>& Fonts::sheet() const noexcept {
    return impl->shared;
}
} // namespace raysynapse::text
