// CPU contract for Unicode text. Builds a small TrueType font in memory, so the
// library carries no font. No device required.
#include "hud.hpp"
#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <utility>

namespace {
using namespace engine;
using text::Align;
using text::Fonts;

int failures = 0;
void check(bool condition, const char* label) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", label);
        ++failures;
    }
}
template <class E, class F> void rejects(F&& f, const char* label) {
    try {
        f();
        check(false, label);
    } catch (const std::exception& e) {
        check(typeid(e) == typeid(E), label);
    }
}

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
std::vector<std::byte> makeFont(const std::vector<char32_t>& characters, std::pair<char32_t, char32_t> kern = {},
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

void decoding() {
    const auto all = [](std::string_view s) {
        std::u32string out;
        while (!s.empty())
            out += text::decode(s);
        return out;
    };
    check(all("aé€😀") == U"a\u00e9\u20ac\U0001F600", "one to four bytes");
    check(all("\xC0\xAF") == U"\uFFFD\uFFFD", "overlong two bytes");
    check(all("\xE0\x80\x80") == U"\uFFFD\uFFFD\uFFFD", "overlong three bytes");
    check(all("\xED\xA0\x80") == U"\uFFFD\uFFFD\uFFFD", "surrogate");
    check(all("\xF4\x90\x80\x80").size() == 4, "past the last code point");
    check(all("\xE2\x82") == U"\uFFFD" && all("\xE2\x82z") == U"\uFFFDz", "truncated sequence");
    check(all(std::string_view("\0x", 2)) == std::u32string(U"\0x", 2), "embedded zero");
    for (unsigned a = 0; a < 256; ++a)
        for (unsigned b = 0; b < 256; ++b) {
            const char bytes[]{char(a), char(b), char(0x80), 'x'};
            const auto out = all({bytes, 4});
            check(!out.empty() && out.back() == 'x', "any byte pair keeps the following text");
        }
}

void layout() {
    Fonts fonts(256);
    const auto latin = fonts.add(makeFont({U'A', U'V', U'-', 0xFFFD}, {U'A', U'V'}));
    const auto japanese = fonts.add(makeFont({U'日', U'本', U'。', U'「'}));
    const auto emoji = fonts.add(makeFont({0x1F600}));
    check(!fonts.has(latin, U'日'), "no glyph before the fallback");
    fonts.fallback(latin, japanese);
    fonts.fallback(japanese, emoji);
    check(fonts.has(latin, U'日') && fonts.has(latin, 0x1F600) && !fonts.has(latin, U'Z'), "fallback chain");
    rejects<std::invalid_argument>([&] { fonts.fallback(emoji, latin); }, "fallback cycle");
    rejects<std::invalid_argument>([&] { fonts.fallback(latin, latin); }, "fallback to itself");
    rejects<std::invalid_argument>([&] { (void)fonts.layout(9, "A"); }, "unknown font");

    // 20 px em. Advance 12, space 6, ascent 16, descent 4.
    const text::Style twenty{.size = 20};
    auto a = fonts.layout(latin, "AA", twenty);
    check(a.quads.size() == 2 && a.size == glm::vec2(24, 20) && a.lines == 1 && !a.missing, "two glyphs");
    check(a.quads[0].rect == glm::vec4(1, 2, 10, 14) && a.quads[1].rect.x == 13, "pixel rectangles");
    check(a.quads[0].uv == a.quads[1].uv, "cached glyph");
    check(fonts.measure(latin, "AA", twenty) == a.size, "measure matches layout");
    check(fonts.measure(latin, "AV", twenty).x == 22, "kerning pair");
    check(fonts.measure(latin, "A A", twenty).x == 30, "space advance");
    check(fonts.measure(latin, "A  ", twenty).x == 12, "trailing spaces");
    check(fonts.measure(latin, "AA", {.size = 20, .spacing = 3}).x == 27, "letter spacing");
    const auto empty = fonts.layout(latin, "", twenty);
    check(empty.quads.empty() && empty.size == glm::vec2(0, 20) && empty.lines == 1, "empty text keeps a line");
    const auto two = fonts.layout(latin, "A\nA", twenty);
    check(two.lines == 2 && two.quads[1].rect.y == two.quads[0].rect.y + 20 && two.size.y == 40, "line break");
    check(fonts.layout(latin, "A\xE2\x80\x8B\xC2\xADV", twenty).quads.size() == 2, "formatting characters");

    // Wrapping at spaces, hyphens and inside a long word.
    const auto wrap = [&](std::string_view s, float width) {
        return fonts.layout(latin, s, {.size = 20, .width = width}).lines;
    };
    check(wrap("AA AA", 24) == 2 && wrap("AA AA", 54) == 1 && wrap("AA-AA", 36) == 2, "word wrap");
    check(wrap("AAAAA", 24) == 3 && wrap("AAA", 5) == 3, "long word and narrow box");
    check(wrap("日本日本", 24) == 2, "ideographs wrap without spaces");
    const auto kinsoku = fonts.layout(latin, "日本。", {.size = 20, .width = 24});
    check(kinsoku.lines == 2 && kinsoku.quads[1].rect.y > kinsoku.quads[0].rect.y &&
              kinsoku.quads[1].rect.y == kinsoku.quads[2].rect.y,
          "closing mark stays with its character");
    check(fonts.layout(latin, "本「日", {.size = 20, .width = 24}).quads[1].rect.y > 16, "opening mark starts the line");

    const auto right = fonts.layout(latin, "A", {.size = 20, .width = 100, .align = Align::right});
    const auto center = fonts.layout(latin, "A", {.size = 20, .align = Align::center});
    check(right.quads[0].rect.x == 89 && center.quads[0].rect.x == -5, "alignment");

    const auto korean = fonts.add(makeFont({U'안', U'녕', U'하', U'1'}));
    const auto hangul = fonts.layout(korean, "1 안녕하", {.size = 20, .width = 31});
    check(hangul.lines == 2 && hangul.quads[1].rect.y == hangul.quads[0].rect.y, "Hangul wraps between syllables");
    const auto narrow = fonts.add(makeFont({U'1', 0x202F}));
    check(fonts.measure(narrow, "1\xE2\x80\xAF" "1", twenty).x == 36 && fonts.measure(latin, "A\xE2\x80\xAF" "A", twenty).x == 30,
          "a space uses its own advance when the font has one");

    for (const Options& none : {Options{.blankMissing = true}, Options{.dotMissing = true}}) {
        const auto boxed = fonts.layout(fonts.add(makeFont({U'A'}, {}, none)), "AZ", twenty);
        check(boxed.missing == 1 && boxed.quads.size() == 2 && boxed.size.x == 24 && boxed.quads[1].rect.x > 12 &&
                  boxed.quads[1].rect.x + boxed.quads[1].rect.z < 24,
              "a box without any replacement outline");
    }

    const auto missing = fonts.layout(latin, "Z\xFF", twenty);
    check(missing.missing == 1 && missing.quads.size() == 2 && missing.quads[0].uv == missing.quads[1].uv,
          "missing and malformed characters use U+FFFD");
    check(fonts.layout(japanese, "Z", twenty).quads.size() == 1, "box without U+FFFD");
    check(fonts.layout(latin, "A\xD7\x90", twenty).unshaped == 1, "script that needs shaping");
    for (const text::Style& bad : {text::Style{.size = 3}, text::Style{.size = NAN}, text::Style{.width = -1},
                                   text::Style{.lineHeight = -1}, text::Style{.spacing = INFINITY}})
        rejects<std::invalid_argument>([&] { (void)fonts.layout(latin, "A", bad); }, "style range");
}

void sheets() {
    rejects<std::invalid_argument>([] { Fonts bad(300); }, "sheet size");
    Fonts fonts(256);
    const auto id = fonts.add(makeFont({U'A'}));
    check(!fonts.beginFrame(), "fresh sheet");
    gpu::Hud hud, kept;
    (void)text::draw(kept, fonts, id, "A", {3.4f, 8}, {.size = 20});
    const auto first = fonts.sheet();
    check(kept.glyphSheet() == first && kept.quads()[0].rect.x == 4, "origin snaps to pixels");
    const auto uv = kept.quads()[0].uv;
    // Coverage under the recorded rectangle is the glyph itself.
    const auto inside = [](const render::GlyphSheet& sheet, glm::vec4 region) {
        const auto x = unsigned((region.x + region.z / 2) * float(sheet.size)),
                   y = unsigned((region.y + region.w / 2) * float(sheet.size));
        return sheet.coverage[y * sheet.size + x];
    };
    check(inside(*first, uv) == 255, "rasterized coverage");

    gpu::detail::GlyphUploads uploads;
    check(uploads.resized(*first), "first upload needs a texture");
    auto rows = uploads.take(first);
    check(rows.first == 0 && rows.count == 16 && rows.pixels == first->coverage.data(), "first rows");
    check(!uploads.resized(*first) && uploads.take(first).count == 0, "unchanged sheet uploads nothing");
    (void)fonts.layout(id, "A", {.size = 100});
    rows = uploads.take(first);
    check(rows.first == 16 && rows.count == 72, "only new rows");

    // One frame with more sizes than a small sheet can hold. Nothing is overwritten,
    // the rest is reported, and the next frames grow the sheet until all of it fits.
    (void)fonts.beginFrame();
    unsigned frames = 0, deferred = 1;
    for (; deferred && frames < 12; ++frames) {
        (void)fonts.beginFrame();
        deferred = 0;
        for (float size = 20; size < 220; size += 2)
            deferred += fonts.layout(id, "A", {.size = size}).deferred;
    }
    check(!deferred && frames <= 8 && fonts.sheet() != first && fonts.sheet()->size > 256, "sheet grows");
    check(kept.glyphSheet() == first && inside(*kept.glyphSheet(), uv) == 255, "a kept HUD retains its sheet");
    check(uploads.resized(*fonts.sheet()) && uploads.take(fonts.sheet()).count > 72, "new sheet uploads fully");
    rejects<std::invalid_argument>([&] { (void)text::draw(kept, fonts, id, "A", {0, 0}); }, "two sheets in one HUD");
    check(kept.size() == 1, "rejected text leaves the HUD unchanged");

    const std::array<uint8_t, 1> textures{gpu::detail::hudLinear};
    gpu::detail::checkHud(kept.quads(), textures, {});
    hud.rect({0, 0, 1, 1}, glm::vec4(1));
    (void)text::draw(hud, fonts, id, u8"AA", {0, 0});
    hud.sprite(0, {0, 0, 1, 1});
    check(hud.batches() == 2 && hud.quads()[1].mode == (gpu::HudQuad::textured | gpu::HudQuad::coverage), "batches");
    hud.clear();
    check(!hud.glyphSheet(), "clear releases the sheet");
    rejects<std::invalid_argument>([&] { hud.glyphs(nullptr, {}, {0, 0}); }, "missing sheet");
    rejects<std::invalid_argument>([&] { hud.sprite(gpu::HudQuad::glyphs, {0, 0, 1, 1}); }, "reserved texture key");
}

void damaged() {
    const auto good = makeFont({U'A', U'V'}, {U'A', U'V'});
    Fonts fonts(256);
    rejects<std::invalid_argument>([&] { fonts.add({}); }, "empty file");
    rejects<std::invalid_argument>([&] { fonts.add(good, 1); }, "face index without a collection");
    for (std::size_t length = 0; length + 4 < good.size(); ++length)
        rejects<std::invalid_argument>([&] { fonts.add(std::span(good).first(length)); }, "truncated font");
    const auto listed = fonts.add(makeFont({U'A', U'B'}, {}, {.map = 4}));
    check(fonts.has(listed, U'A') && fonts.has(listed, U'B') && !fonts.has(listed, U'C') && !fonts.has(listed, 0xFFFF),
          "glyph list with a delta");
    const auto bytes = fonts.add(makeFont({U'A', U'B'}, {}, {.map = 0}));
    check(fonts.has(bytes, U'B') && !fonts.has(bytes, U'\u4E00') && !fonts.has(bytes, 0x10FFFF), "byte map stays in range");

    // A contour with one curve control point, and a chain of parts that nests too deeply.
    Writer lone;
    for (unsigned v : {1u, 0u, 0u, 100u, 100u, 0u, 0u})
        lone.u16(v);
    lone.u8(0), lone.u16(50), lone.u16(50);
    check(!fonts.has(fonts.add(makeFont({U'A', U'B'}, {}, {.last = lone.out})), U'B'), "lone control point");
    std::vector<char32_t> names;
    for (unsigned i = 0; i < 40; ++i)
        names.push_back(0x4E00 + i);
    auto chain = makeFont(names);
    std::size_t at = 0;
    for (std::size_t i = 12; !at; i += 16)
        if (chain[i] == std::byte('g') && chain[i + 1] == std::byte('l'))
            for (std::size_t k = 8; k < 12; ++k)
                at = at << 8 | std::size_t(chain[i + k]);
    // Glyph 1 is empty and the rectangles take 36 bytes each. Every later glyph becomes one
    // part that refers to the glyph before it.
    for (unsigned g = 3; g < names.size() + 2; ++g) {
        Writer part;
        for (unsigned v : {0xFFFFu, 50u, 0u, 550u, 700u, 2u, g - 1, 0u})
            part.u16(v);
        std::ranges::copy(part.out, chain.begin() + std::ptrdiff_t(at + (g - 1) * 36));
    }
    const auto nested = fonts.add(chain);
    check(fonts.has(nested, names[0]) && fonts.has(nested, names[8]) && !fonts.has(nested, names[9]) &&
              !fonts.has(nested, names.back()),
          "parts nest up to eight levels");
    check(fonts.layout(nested, "\u4E08", {.size = 20}).quads.size() == 1, "nested glyph draws");

    // Damage each byte in turn. Every accepted file must still lay out without a crash.
    for (std::size_t at = 0; at < good.size(); ++at)
        for (unsigned value : {0u, 0x7Fu, 0xFFu}) {
            auto bad = good;
            bad[at] = std::byte(value);
            try {
                Fonts own(256);
                (void)own.layout(own.add(bad), "AV Z", {.size = 16, .width = 30});
            } catch (const std::invalid_argument&) {
            }
        }
}
} // namespace

int main() {
    decoding();
    layout();
    sheets();
    damaged();
    if (!failures)
        std::puts("text tests passed");
    return failures != 0;
}
