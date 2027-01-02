#include "shaping.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>
#include <string>

#include <SheenBidi/SheenBidi.h>
#include <hb-ot.h>
#include <hb.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten/em_js.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#if defined(__EMSCRIPTEN__)
// Writes the starts of words as UTF-16 offsets and returns their number.
EM_JS(int, raysynapse_text_words, (const char16_t* text, int count, unsigned* starts), {
    const Segmenter = globalThis['Intl'] && globalThis['Intl']['Segmenter'];
    if (!Segmenter) return 0;
    const words = Module['raysynapseTextWords'] ||= new Segmenter('th', {'granularity': 'word'});
    let string = "", found = 0;
    for (let i = 0; i < count; ++i) string += String.fromCharCode(HEAPU16[(text >> 1) + i]);
    for (const part of words['segment'](string)) HEAPU32[(starts >> 2) + found++] = part['index'];
    return found;
})
#endif

namespace raysynapse::text {
namespace {
struct Release {
    void operator()(hb_blob_t* p) const { hb_blob_destroy(p); }
    void operator()(hb_face_t* p) const { hb_face_destroy(p); }
    void operator()(hb_font_t* p) const { hb_font_destroy(p); }
    void operator()(hb_buffer_t* p) const { hb_buffer_destroy(p); }
    void operator()(const _SBAlgorithm* p) const { SBAlgorithmRelease(p); }
    void operator()(const _SBParagraph* p) const { SBParagraphRelease(p); }
};
template <class T> using Owned = std::unique_ptr<T, Release>;

bool spaceless(hb_script_t script) {
    return script == HB_SCRIPT_THAI || script == HB_SCRIPT_LAO || script == HB_SCRIPT_KHMER || script == HB_SCRIPT_MYANMAR;
}
bool cursive(hb_script_t script) {
    constexpr std::array all{HB_SCRIPT_ARABIC, HB_SCRIPT_SYRIAC,  HB_SCRIPT_NKO,     HB_SCRIPT_MONGOLIAN, HB_SCRIPT_MANDAIC,
                             HB_SCRIPT_ADLAM,  HB_SCRIPT_PHAGS_PA, HB_SCRIPT_HANIFI_ROHINGYA, HB_SCRIPT_SOGDIAN,
                             HB_SCRIPT_MANICHAEAN, HB_SCRIPT_PSALTER_PAHLAVI, HB_SCRIPT_CHORASMIAN, HB_SCRIPT_OLD_UYGHUR,
                             // Scripts with letters joined by a headline.
                             HB_SCRIPT_DEVANAGARI, HB_SCRIPT_BENGALI, HB_SCRIPT_GURMUKHI};
    return std::ranges::find(all, script) != all.end();
}
// Paragraph separators of the bidirectional algorithm. Fonts::layout has split the text into lines before.
bool separator(char32_t c) {
    return c == '\r' || (c >= 0x1C && c <= 0x1E) || c == 0x85 || c == 0x2029 || c == '\n';
}
bool blank(char32_t c) {
    return c == ' ' || c == 0x3000 || (c >= 0x2000 && c <= 0x200A) || c == 0x205F || c == 0x1680;
}

void platformWords(std::u32string_view text, std::vector<unsigned>& starts) {
    std::u16string wide;
    std::vector<unsigned> back; // Maps a UTF-16 offset to its character.
    for (unsigned i = 0; i < text.size(); ++i) {
        const auto c = text[i];
        if (c > 0xFFFF) {
            wide += char16_t(0xD7C0 + (c >> 10));
            back.push_back(i);
        }
        wide += char16_t(c > 0xFFFF ? 0xDC00 + (c & 0x3FF) : c);
        back.push_back(i);
    }
#if defined(__EMSCRIPTEN__)
    std::vector<unsigned> found(wide.size() + 1);
    const int count = raysynapse_text_words(wide.data(), int(wide.size()), found.data());
    for (int i = 0; i < count; ++i)
        starts.push_back(back[found[std::size_t(i)]]);
#elif defined(_WIN32)
    // The ICU library of Windows 10.
    struct Icu {
        using Open = void* (*)(int, const char*, const char16_t*, std::int32_t, int*);
        using Set = void (*)(void*, const char16_t*, std::int32_t, int*);
        using Next = std::int32_t (*)(void*);
        Set set = nullptr;
        Next next = nullptr;
        void* words = nullptr;
        Icu() {
            for (const auto* name : {L"icu.dll", L"icuuc.dll"}) {
                const HMODULE library = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                if (!library)
                    continue;
                const auto find = [&](const char* entry) { return reinterpret_cast<void*>(GetProcAddress(library, entry)); };
                const auto open = reinterpret_cast<Open>(find("ubrk_open"));
                set = reinterpret_cast<Set>(find("ubrk_setText"));
                next = reinterpret_cast<Next>(find("ubrk_next"));
                int error = 0;
                if (open && set && next && (words = open(1, "th", nullptr, 0, &error)) && error <= 0) // 1 is UBRK_WORD.
                    return;
                words = nullptr;
            }
        }
    };
    thread_local Icu icu;
    int error = 0;
    if (!icu.words)
        return;
    icu.set(icu.words, wide.data(), std::int32_t(wide.size()), &error);
    if (error > 0)
        return;
    for (auto at = icu.next(icu.words); at >= 0 && std::size_t(at) < back.size(); at = icu.next(icu.words))
        starts.push_back(back[std::size_t(at)]);
#else
    (void)starts;
#endif
}

class Harfbuzz final : public Shaper {
    struct Font {
        Owned<hb_blob_t> blob;
        Owned<hb_face_t> face;
        Owned<hb_font_t> font;
    };
    Shaping options;
    std::vector<Font> fonts;
    Owned<hb_buffer_t> buffer{hb_buffer_create()};
    hb_unicode_funcs_t* unicode = hb_unicode_funcs_get_default();
    std::vector<std::uint32_t> codes;
    std::vector<hb_feature_t> features;
    std::u32string piece;
    std::vector<unsigned> starts;

  public:
    explicit Harfbuzz(Shaping wishes) : options(std::move(wishes)) {
        if (!options.words)
            options.words = platformWords;
        // Marks stay with their base letter, so that a line never starts with one.
        hb_buffer_set_cluster_level(buffer.get(), HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);
    }
    void open(std::span<const std::byte> file, unsigned index) override {
        Font f;
        f.blob.reset(hb_blob_create(reinterpret_cast<const char*>(file.data()), unsigned(file.size()), HB_MEMORY_MODE_READONLY, nullptr, nullptr));
        f.face.reset(hb_face_create(f.blob.get(), index));
        f.font.reset(hb_font_create(f.face.get())); // Uses the units of the font as scale.
        fonts.push_back(std::move(f));
    }
    bool examine(std::span<Character> text, Direction direction) override {
        if (text.empty())
            return direction == Direction::rightToLeft;
        const auto count = text.size();
        codes.resize(count);
        for (std::size_t i = 0; i < count; ++i)
            codes[i] = separator(text[i].code) ? ' ' : std::uint32_t(text[i].code);

        // Directions.
        const SBCodepointSequence sequence{SBStringEncodingUTF32, codes.data(), count};
        const Owned<const _SBAlgorithm> algorithm(SBAlgorithmCreate(&sequence));
        const SBLevel wanted = direction == Direction::automatic ? SBLevel(SBLevelDefaultLTR) : direction == Direction::rightToLeft ? 1 : 0;
        const Owned<const _SBParagraph> paragraph(algorithm ? SBAlgorithmCreateParagraph(algorithm.get(), 0, count, wanted) : nullptr);
        if (!paragraph)
            throw std::bad_alloc();
        const auto base = SBParagraphGetBaseLevel(paragraph.get());
        const auto* levels = SBParagraphGetLevelsPtr(paragraph.get());
        for (std::size_t i = 0; i < count; ++i)
            text[i].level = i < SBParagraphGetLength(paragraph.get()) ? levels[i] : base;
        bool before = false; // Tabs and the spaces before them have the level of the paragraph.
        for (std::size_t i = count; i-- > 0;)
            if (before = text[i].code == '\t' || (before && blank(text[i].code)); before)
                text[i].level = base;

        // Scripts. Common characters such as spaces, digits, punctuation and marks take the script before them, or the
        // first one that follows.
        auto current = HB_SCRIPT_COMMON;
        for (std::size_t i = 0; i < count && current == HB_SCRIPT_COMMON; ++i)
            if (const auto s = hb_unicode_script(unicode, codes[i]); named(s))
                current = s;
        for (std::size_t i = 0; i < count; ++i) {
            if (const auto s = hb_unicode_script(unicode, codes[i]); named(s))
                current = s;
            text[i].script = std::uint32_t(current);
            text[i].joined = cursive(current);
            const auto kind = hb_unicode_general_category(unicode, codes[i]);
            text[i].inside = i && (kind == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK || kind == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK ||
                                   kind == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK || codes[i] == 0x200C || codes[i] == 0x200D);
            text[i].word = i && (codes[i - 1] == 0x0F0B || codes[i - 1] == 0x1361); // Tibetan and Ethiopic word separators.
        }

        // Scripts that do not separate words.
        for (std::size_t i = 0; i < count;) {
            const auto first = i;
            while (i < count && spaceless(hb_script_t(text[i].script)))
                ++i;
            if (i == first) {
                ++i;
                continue;
            }
            piece.clear();
            starts.clear();
            for (auto k = first; k < i; ++k)
                piece += char32_t(codes[k]);
            options.words(piece, starts);
            for (const auto start : starts)
                if (start && start < piece.size())
                    text[first + start].word = true;
        }
        return base & 1;
    }
    void shape(unsigned font, std::span<const Character> text, unsigned first, unsigned count, const Wish& wish, std::vector<Glyph>& out) override {
        codes.resize(text.size());
        for (std::size_t i = 0; i < text.size(); ++i)
            codes[i] = std::uint32_t(text[i].code);
        auto* b = buffer.get();
        hb_buffer_clear_contents(b);
        // The surrounding text determines whether the letters at both ends join.
        hb_buffer_add_codepoints(b, codes.data(), int(codes.size()), first, int(count));
        const bool backwards = text[first].level & 1;
        hb_buffer_set_direction(b, backwards ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
        hb_buffer_set_script(b, hb_script_t(text[first].script));
        hb_buffer_set_language(b, wish.language.empty() ? HB_LANGUAGE_INVALID : hb_language_from_string(wish.language.data(), int(wish.language.size())));
        hb_buffer_set_flags(b, hb_buffer_flags_t(HB_BUFFER_FLAG_REMOVE_DEFAULT_IGNORABLES | (first ? 0 : HB_BUFFER_FLAG_BOT) |
                                                 (first + count < text.size() ? 0 : HB_BUFFER_FLAG_EOT)));
        features.clear();
        if (wish.spaced)
            for (const auto tag : {HB_TAG('l', 'i', 'g', 'a'), HB_TAG('c', 'l', 'i', 'g')})
                features.push_back({tag, 0, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END});
        for (auto rest = wish.features; !rest.empty();) {
            const auto comma = std::min(rest.find(','), rest.size());
            const auto name = rest.substr(0, comma);
            rest.remove_prefix(std::min(comma + 1, rest.size()));
            hb_feature_t feature;
            if (!hb_feature_from_string(name.data(), int(name.size()), &feature))
                throw std::invalid_argument("Style::features has the unknown feature \"" + std::string(name) + "\". Use OpenType tags such as tnum or -liga");
            features.push_back(feature);
        }
        hb_shape(fonts[font].font.get(), b, features.data(), unsigned(features.size()));
        unsigned length = 0;
        const auto* info = hb_buffer_get_glyph_infos(b, &length);
        const auto* place = hb_buffer_get_glyph_positions(b, &length);
        for (unsigned i = 0; i < length; ++i)
            out.push_back({info[i].codepoint, info[i].cluster, place[i].x_advance, place[i].x_offset, place[i].y_offset,
                           (hb_glyph_info_get_glyph_flags(&info[i]) & HB_GLYPH_FLAG_UNSAFE_TO_BREAK) != 0});
    }
    bool split(char32_t code, char32_t& base, char32_t& mark) const override {
        hb_codepoint_t a = 0, b = 0;
        const bool made = hb_unicode_decompose(unicode, code, &a, &b);
        base = a, mark = b;
        return made;
    }
    [[nodiscard]] char32_t join(char32_t base, char32_t mark) const override {
        hb_codepoint_t both = 0;
        return hb_unicode_compose(unicode, base, mark, &both) ? both : 0;
    }

  private:
    static bool named(hb_script_t script) {
        return script != HB_SCRIPT_COMMON && script != HB_SCRIPT_INHERITED && script != HB_SCRIPT_UNKNOWN && script != HB_SCRIPT_INVALID;
    }
};
} // namespace

std::unique_ptr<Shaper> shaper(Shaping options) {
    return std::make_unique<Harfbuzz>(std::move(options));
}
} // namespace raysynapse::text
