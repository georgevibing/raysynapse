#pragma once
// Builds a small TrueType font in memory, so the library and its tests carry none. For tests only.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace test {
struct Writer {
    std::vector<std::byte> out;
    void u8(unsigned v) { out.push_back(std::byte(v & 255)); }
    void u16(unsigned v) {
        u8(v >> 8);
        u8(v);
    }
    void u32(std::uint32_t v) {
        u16(v >> 16);
        u16(v & 0xFFFF);
    }
};
// 1000 units per em, ascent 800, descent -200. Glyph 0 is the box for missing characters.
// Every visible glyph is a 500 x 700 rectangle with a 600 advance. Glyph 1 is the space.
struct Options {
    bool blankMissing = false; // Glyph 0 has no outline.
    bool dotMissing = false;   // Glyph 0 is one point, which covers nothing.
    unsigned map = 12;         // Character map format. 0 and 4 hold only 'A' and 'B'.
    std::vector<std::byte> last{}; // Replaces the outline of the last glyph.
};
inline std::vector<std::byte> makeFont(const std::vector<char32_t>& characters, std::pair<char32_t, char32_t> kern = {},
                                const Options& options = {}) {
    const auto glyphs = unsigned(characters.size()) + 2;
    const auto id = [&](char32_t c) {
        return unsigned(std::ranges::find(characters, c) - characters.begin()) + 2;
    };
    Writer head, hhea, maxp, hmtx, cmap, loca, glyf, pairs;
    head.u32(0x10000), head.u32(0), head.u32(0), head.u32(0x5F0F3CF5), head.u16(0), head.u16(1000);
    for (int i = 0; i < 4; ++i)
        head.u32(0);
    head.u16(50), head.u16(0), head.u16(550), head.u16(700), head.u16(0), head.u16(8), head.u16(2), head.u16(1),
        head.u16(0);
    hhea.u32(0x10000), hhea.u16(800), hhea.u16(unsigned(-200)), hhea.u16(0), hhea.u16(600);
    for (int i = 0; i < 11; ++i)
        hhea.u16(0);
    hhea.u16(0), hhea.u16(glyphs);
    hhea.out.resize(36);
    hhea.out[34] = std::byte(glyphs >> 8), hhea.out[35] = std::byte(glyphs & 255);
    maxp.u32(0x5000), maxp.u16(glyphs);
    for (unsigned g = 0; g < glyphs; ++g) {
        hmtx.u16(g == 1 ? 300 : 600), hmtx.u16(50);
        loca.u32(std::uint32_t(glyf.out.size()));
        if (g == 1 || (!g && options.blankMissing))
            continue;
        if (!g && options.dotMissing) {
            for (unsigned v : {1u, 0u, 0u, 0u, 0u, 0u, 0u, 0x0100u, 0u, 0u})
                glyf.u16(v);
            continue;
        }
        if (g + 1 == glyphs && !options.last.empty()) {
            glyf.out.insert(glyf.out.end(), options.last.begin(), options.last.end());
            while (glyf.out.size() % 4)
                glyf.u8(0);
            continue;
        }
        glyf.u16(1), glyf.u16(50), glyf.u16(0), glyf.u16(550), glyf.u16(700); // One contour and its box.
        glyf.u16(3), glyf.u16(0);                                             // Last point, no hinting.
        for (int i = 0; i < 4; ++i)
            glyf.u8(1); // On curve, 16-bit deltas.
        for (int d : {50, 0, 500, 0})
            glyf.u16(unsigned(d));
        for (int d : {0, 700, 0, -700})
            glyf.u16(unsigned(d));
        while (glyf.out.size() % 4)
            glyf.u8(0);
    }
    loca.u32(std::uint32_t(glyf.out.size()));
    auto sorted = characters;
    sorted.push_back(U' ');
    std::ranges::sort(sorted);
    cmap.u16(0), cmap.u16(1), cmap.u16(3), cmap.u16(10), cmap.u32(12);
    if (options.map == 12) {
        cmap.u16(12), cmap.u16(0), cmap.u32(std::uint32_t(16 + sorted.size() * 12)), cmap.u32(0),
            cmap.u32(std::uint32_t(sorted.size()));
        for (const auto c : sorted)
            cmap.u32(c), cmap.u32(c), cmap.u32(c == U' ' ? 1 : id(c));
    } else if (options.map == 4) { // One range through a glyph list with a delta of 1.
        for (unsigned v : {4u, 36u, 0u, 4u, 4u, 1u, 0u, 66u, 0xFFFFu, 0u, 65u, 0xFFFFu, 1u, 1u, 4u, 0u, 1u, 2u})
            cmap.u16(v);
    } else { // Declares far more bytes than it has.
        cmap.u16(0), cmap.u16(0xFFFF), cmap.u16(0);
        for (unsigned c = 0; c < 256; ++c)
            cmap.u8(c == 'A' ? 2 : c == 'B' ? 3 : 0);
    }
    std::vector<std::pair<const char*, Writer*>> tables{{"cmap", &cmap}, {"glyf", &glyf}, {"head", &head},
                                                        {"hhea", &hhea}, {"hmtx", &hmtx}};
    if (kern.first) {
        pairs.u16(0), pairs.u16(1), pairs.u16(0), pairs.u16(20), pairs.u16(1), pairs.u16(1), pairs.u16(6),
            pairs.u16(0), pairs.u16(0), pairs.u16(id(kern.first)), pairs.u16(id(kern.second)), pairs.u16(unsigned(-100));
        tables.push_back({"kern", &pairs});
    }
    tables.push_back({"loca", &loca});
    tables.push_back({"maxp", &maxp});
    Writer file;
    file.u32(0x10000), file.u16(unsigned(tables.size())), file.u16(0), file.u16(0), file.u16(0);
    auto offset = std::uint32_t(12 + tables.size() * 16);
    for (const auto& [tag, table] : tables) {
        for (int i = 0; i < 4; ++i)
            file.u8(unsigned(tag[i]));
        file.u32(0), file.u32(offset), file.u32(std::uint32_t(table->out.size()));
        offset += std::uint32_t((table->out.size() + 3) / 4 * 4);
    }
    for (const auto& entry : tables) {
        file.out.insert(file.out.end(), entry.second->out.begin(), entry.second->out.end());
        while (file.out.size() % 4)
            file.u8(0);
    }
    return file.out;
}
} // namespace test
