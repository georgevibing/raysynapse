// Joined letters, both directions, accents and words without spaces. The fonts are built in memory, so every glyph is a
// box and the tests look at which one is drawn, where, and for which character. No device required.
#include "shaping.hpp"
#include "test-font.hpp"

#include <cmath>
#include <cstdio>
#include <random>
#include <stdexcept>
#include <string>

namespace {
using namespace raysynapse::text;
using test::makeFont;

int failures = 0;
void check(bool condition, const char* label) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", label);
        ++failures;
    }
}
std::string text(std::u8string_view s) {
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}
// The first bytes of the characters from left to right.
const std::vector<unsigned>& order(const Layout& layout) {
    return layout.at;
}
using At = std::vector<unsigned>;
constexpr Style twenty{.size = 20}; // A letter is 12 wide, a space 6 and a line 20 high.

void directions() {
    Fonts fonts(256);
    const auto font = fonts.add(makeFont({U'A', U'B', U'1', U'2', U'(', U')', 0x5D0, 0x5D1, 0x5D2}));
    const auto hebrew = text(u8"אב"), mixed = text(u8"אב 12 A");
    check(fonts.layout(font, hebrew, twenty).unshaped == 2, "counted without a shaper");
    fonts.shape(shaper());
    auto l = fonts.layout(font, hebrew, twenty);
    check(!l.unshaped && !l.missing && l.rightToLeft && order(l) == At{2, 0} && l.size.x == 24, "right to left");
    check(l.quads[0].rect.x == 1 && l.quads[1].rect.x == 13, "from left to right in pixels");
    l = fonts.layout(font, mixed, twenty);
    check(l.rightToLeft && order(l) == At{8, 5, 6, 2, 0}, "digits and Latin letters inside");
    l = fonts.layout(font, text(u8"A אב B"), twenty);
    check(!l.rightToLeft && order(l) == At{0, 4, 2, 7}, "Hebrew inside Latin");
    l = fonts.layout(font, text(u8"A אב"), {.size = 20, .direction = Direction::rightToLeft});
    check(l.rightToLeft && order(l) == At{4, 2, 0}, "direction by request");
    check(!fonts.layout(font, "12", twenty).rightToLeft, "digits alone run from left to right");

    // Alignment.
    const auto left = [&](Align align, std::string_view s, float width = 100) {
        return fonts.layout(font, s, {.size = 20, .width = width, .align = align}).quads[0].rect.x;
    };
    check(left(Align::left, hebrew) == 1 && left(Align::right, hebrew) == 77 && left(Align::center, hebrew) == 39, "named sides stay");
    check(left(Align::start, hebrew) == 77 && left(Align::end, hebrew) == 1, "start is right for Hebrew");
    check(left(Align::start, "AB") == 1 && left(Align::end, "AB") == 77, "start is left for Latin");
    check(left(Align::start, hebrew, 0) == -23 && left(Align::start, "AB", 0) == 1, "around the origin");

    // The first words are on the first line.
    l = fonts.layout(font, text(u8"אב גא אב"), {.size = 20, .width = 60, .align = Align::start});
    check(l.lines == 2 && order(l) == At{7, 5, 2, 0, 12, 10} && l.size == glm::vec2(54, 40), "lines of a wrapped paragraph");
    check(l.quads[4].rect.x == 37 && l.quads[4].rect.y == l.quads[0].rect.y + 20, "the last line starts at the right");
    l = fonts.layout(font, text(u8"אב\nA"), twenty);
    check(l.lines == 2 && l.rightToLeft && order(l) == At{2, 0, 5}, "each paragraph has its own direction");
    l = fonts.layout(font, text(u8"א\tב"), twenty);
    check(order(l) == At{3, 0} && l.size.x == 48, "a tab follows the paragraph");
    l = fonts.layout(font, text(u8"אב  "), twenty);
    check(l.size.x == 24 && l.quads[0].rect.x == 1, "trailing spaces take no room on the left");
}

void letters() {
    // One glyph for each form of the letter beh, as in fonts from before OpenType. 2 is alone, 3 last, 4 first, 5 between.
    const auto file = makeFont({0x628, 0xFE90, 0xFE91, 0xFE92, 0xFE8F, U'(', U')', U'a', U'b'});
    auto s = shaper();
    s->open(file, 0);
    const auto shape = [&](std::u32string_view codes, unsigned first = 0, unsigned count = 0, Wish wish = {}) {
        std::vector<Character> all;
        for (const auto c : codes)
            all.push_back({c, unsigned(all.size())});
        s->examine(all, Direction::automatic);
        std::vector<Glyph> out;
        s->shape(0, all, first, count ? count : unsigned(all.size()), wish, out);
        std::vector<unsigned> indices;
        for (const auto& glyph : out)
            indices.push_back(glyph.index);
        return indices;
    };
    const auto joined = shape(U"\u0628\u0628\u0628");
    check(joined == At{3, 5, 4}, "first, middle and last form");
    check(shape(U"\u0628\u0628\u0628", 0, 2) == At{5, 4} && shape(U"\u0628\u0628\u0628", 2, 1) == At{3}, "a cut keeps the joins");
    check(shape(U"\u0628\u200C\u0628").size() == 2 && shape(U"\u0628\u200C\u0628") != shape(U"\u0628\u0628"), "a non-joiner parts them");
    check(shape(U"\u0628\u200D") == At{4}, "a joiner joins to nothing");
    check(shape(U"\u0628)")[0] == 7, "brackets turn around");

    Fonts fonts(256);
    const auto font = fonts.add(file);
    fonts.shape(shaper());
    const auto word = text(u8"بببب");
    const auto one = fonts.layout(font, word, twenty);
    check(one.size.x == 48 && one.quads.size() == 4 && !one.missing, "an Arabic word");
    check(fonts.layout(font, word, {.size = 20, .spacing = 5}).size.x == 48, "joined letters are not spaced");
    check(fonts.layout(font, "ab", {.size = 20, .spacing = 5}).size.x == 29, "others are");
    const auto cut = fonts.layout(font, word, {.size = 20, .width = 26, .align = Align::start});
    check(cut.lines == 2 && order(cut) == At{2, 0, 6, 4}, "a word wider than the box is cut");
}

void accents() {
    Fonts fonts(256);
    const auto whole = fonts.add(makeFont({U'e', 0xE9})), parts = fonts.add(makeFont({U'e', 0x301})), plain = fonts.add(makeFont({U'e', U'x'}));
    fonts.shape(shaper());
    check(fonts.layout(whole, text(u8"e\u0301"), twenty).quads.size() == 1, "two characters become the glyph that the font has");
    const auto split = fonts.layout(parts, text(u8"\u00E9x"), twenty);
    check(split.quads.size() == 3 && split.missing == 1 && split.at[0] == 0 && split.at[1] == 0, "one becomes the two that it has");
    check(fonts.layout(plain, text(u8"e\u0301"), twenty).missing == 1, "a missing accent is counted");
    fonts.fallback(plain, parts);
    const auto other = fonts.layout(plain, text(u8"xe\u0301x"), twenty);
    check(other.quads.size() == 4 && !other.missing, "a letter and its accent come from one font");
    for (float width = 1; width < 60; width += 7) {
        const auto l = fonts.layout(plain, text(u8"xe\u0301e\u0301"), {.size = 20, .width = width});
        for (std::size_t i = 1; i < l.quads.size(); ++i)
            check(l.at[i] != 2 || l.quads[i].rect.y == l.quads[i - 1].rect.y, "no line starts with an accent");
    }
}

void words() {
    const auto file = makeFont({0xE01, 0xE02, U'a'});
    const auto thai = text(u8"กกกขขข"); // Split into two words by the test dictionary.
    {
        Fonts fonts(256);
        const auto font = fonts.add(file);
        fonts.shape(shaper({.words = [](std::u32string_view s, std::vector<unsigned>& starts) {
            for (unsigned i = 1; i < s.size(); ++i)
                if (s[i] != s[i - 1])
                    starts.push_back(i);
        }}));
        const auto l = fonts.layout(font, thai, {.size = 20, .width = 60});
        check(l.lines == 2 && l.size.x == 36, "words of the caller");
        check(fonts.layout(font, "aaaaaa", {.size = 20, .width = 60}).size.x == 60, "other scripts are not asked");
    }
#if defined(__EMSCRIPTEN__) || defined(_WIN32)
    Fonts fonts(256); // Two words, twice. Each has three letters and no separator.
    const auto real = fonts.add(makeFont({0xE0A, 0xE32, 0xE27, 0xE42, 0xE25, 0xE01}));
    fonts.shape(shaper());
    const auto l = fonts.layout(real, text(u8"ชาวโลกชาวโลก"), {.size = 20, .width = 60});
    check(l.lines == 4 && l.size.x == 36 && !l.missing, "the platform knows Thai words");
#endif
}

// Differs only in a break mark, across which a shaper applies kerning.
void sameAsBefore() {
    const auto file = makeFont({U'A', U'V', U'-', 0xFFFD, U'日', U'本', U'。'}, {U'A', U'V'});
    Fonts with(256), without(256);
    const auto a = with.add(file), b = without.add(file);
    with.shape(shaper());
    const std::string samples[]{"", "A", "AVA", "A  ", "A AV\nVA", "AA AA", "AA-AA", "AAAAA", "A\tV", text(u8"日本日本。A"), "\xC3", "Zq A", "\n\n", "A\xC2\xA0V A"};
    for (const auto& s : samples)
        for (const float width : {0.f, 5.f, 24.f, 40.f, 100.f})
            for (const float spacing : {0.f, 2.f})
                for (const auto align : {Align::left, Align::center, Align::right}) {
                    const Style style{.size = 20, .width = width, .spacing = spacing, .align = align};
                    const auto x = with.layout(a, s, style), y = without.layout(b, s, style);
                    bool same = x.quads.size() == y.quads.size() && x.lines == y.lines && x.missing == y.missing && x.at == y.at &&
                                std::abs(x.size.x - y.size.x) < .01f && x.size.y == y.size.y;
                    for (std::size_t i = 0; same && i < x.quads.size(); ++i)
                        same = std::abs(x.quads[i].rect.x - y.quads[i].rect.x) <= 1 && x.quads[i].rect.y == y.quads[i].rect.y;
                    if (!same)
                        std::fprintf(stderr, "\"%s\" at width %.0f, spacing %.0f: %zu glyphs in %u lines %.2f wide, before %zu in %u, %.2f\n", s.c_str(), double(width),
                                     double(spacing), x.quads.size(), x.lines, double(x.size.x), y.quads.size(), y.lines, double(y.size.x));
                    check(same, "simple text looks as before");
                }
}

void mistakes() {
    Fonts fonts(256);
    const auto font = fonts.add(makeFont({U'A', 0x628, 0x5D0}));
    fonts.shape(shaper());
    const auto later = fonts.add(makeFont({U'B'})); // Shaping also applies to fonts added later.
    fonts.fallback(font, later);
    check(!fonts.layout(font, "AB", twenty).missing, "a font added later");
    try {
        (void)fonts.layout(font, "A", {.size = 20, .features = "tnum,what?"});
        check(false, "unknown feature");
    } catch (const std::invalid_argument& e) {
        check(std::string(e.what()).find("what?") != std::string::npos, "the message names the feature");
    }
    check(fonts.layout(font, "A", {.size = 20, .language = "ar", .features = "tnum,-liga"}).quads.size() == 1, "features and a language");
    check(fonts.measure(font, text(u8"א A"), twenty) == fonts.layout(font, text(u8"א A"), twenty).size, "measure matches layout");
    fonts.shape(nullptr);
    check(fonts.layout(font, text(u8"א"), twenty).unshaped == 1, "a shaper can be taken away");
}

void anything() {
    Fonts fonts(256);
    const auto first = fonts.add(makeFont({U'A', U' ', 0x628, 0x5D0, 0x301, 0xE01, 0x915, 0x94D}));
    fonts.fallback(first, fonts.add(makeFont({U'1', U'(', 0x64E, 0x93F, 0x1F600, U'日'})));
    fonts.shape(shaper());
    constexpr char32_t some[]{U'A',   U' ',   U'1',   U'(',   U'\n',  U'\t',  U'\r',  0x628,  0x5D0,  0x301,  0xE01,   0x915,  0x94D,  0x93F,  0x64E, 0x200B, 0x200C,
                              0x200D, 0x200E, 0x200F, 0x202A, 0x202B, 0x202C, 0x202E, 0x2066, 0x2067, 0x2069, 0x1F600, 0x2029, 0x3000, 0xFFFD, 0x65E5, 0xAD,   0x2060};
    std::mt19937 random(7);
    for (int round = 0; round < 6000; ++round) {
        std::string s;
        for (auto left = random() % 24; left > 0; --left) {
            const auto c = random() % 8 ? some[random() % std::size(some)] : char32_t(random() % 0x3000);
            if (c < 0x80)
                s += char(c);
            else if (c < 0x800)
                s += char(0xC0 | c >> 6), s += char(0x80 | (c & 63));
            else if (c < 0x10000)
                s += char(0xE0 | c >> 12), s += char(0x80 | (c >> 6 & 63)), s += char(0x80 | (c & 63));
            else
                s += char(0xF0 | c >> 18), s += char(0x80 | (c >> 12 & 63)), s += char(0x80 | (c >> 6 & 63)), s += char(0x80 | (c & 63));
        }
        const Style style{.size = 20, .width = random() % 3 ? float(random() % 90) : 0, .spacing = random() % 4 ? 0.f : 3.f, .align = Align(random() % 5), .direction = Direction(random() % 3)};
        if (random() % 4 == 0)
            (void)fonts.beginFrame();
        const auto l = fonts.layout(first, s, style);
        bool good = l.quads.size() == l.at.size() && l.lines && std::isfinite(l.size.x) && l.size.x >= 0 && fonts.measure(first, s, style) == l.size;
        for (std::size_t i = 0; good && i < l.at.size(); ++i)
            good = l.at[i] < s.size() && (s[l.at[i]] & 0xC0) != 0x80 && std::isfinite(l.quads[i].rect.x);
        check(good, "any text");
        if (failures > 20)
            return;
    }
}
} // namespace

int main() {
    directions();
    letters();
    accents();
    words();
    sameAsBefore();
    mistakes();
    anything();
    if (!failures)
        std::puts("shaping tests passed");
    return failures != 0;
}
