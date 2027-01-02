// Tests the mip levels that the TypeScript package makes for images of a page.
#include "../packages/raysynapse/native/picture.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using raysynapse::stage::Map;
using Texel = std::array<int, 4>;

int main() {
    int failures = 0;
    const auto check = [&](bool good, const std::string& what) {
        if (!good)
            std::fprintf(stderr, "FAILED: %s\n", what.c_str()), ++failures;
    };
    const auto make = [](unsigned width, unsigned height, const std::vector<Texel>& texels, Map map) {
        std::vector<std::uint8_t> bytes;
        for (const auto& texel : texels)
            for (const int value : texel)
                bytes.push_back(std::uint8_t(value));
        return package::picture("test", width, height, reinterpret_cast<std::uintptr_t>(bytes.data()), map);
    };
    // Compares one texel of a level. Each channel may differ by one step of 8 bits.
    const auto same = [&](const raysynapse::render::Texture& image, unsigned level, unsigned x, unsigned y, const Texel& wanted, const std::string& what) {
        std::size_t at = 0;
        unsigned width = image.width, height = image.height;
        for (unsigned i = 0; i < level; ++i) {
            at += std::size_t(width) * height * 4;
            width = std::max(1u, width / 2), height = std::max(1u, height / 2);
        }
        at += (std::size_t(y) * width + x) * 4;
        if (at + 4 > image.bytes.size())
            return check(false, what + ": the texel is missing");
        Texel got{};
        bool close = true;
        for (std::size_t c = 0; c < 4; ++c) {
            got[c] = image.bytes[at + c];
            close = close && std::abs(got[c] - wanted[c]) <= 1;
        }
        std::string text;
        for (const int value : got)
            text += " " + std::to_string(value);
        check(close, what + ": got" + text);
    };
    constexpr Texel black{0, 0, 0, 255}, white{255, 255, 255, 255};

    // Odd sizes. 5 x 3 texels where only the last column is white, and the same turned by 90 degrees.
    std::vector<Texel> column(15, black), row(15, black);
    for (std::size_t i = 0; i < 3; ++i)
        column[i * 5 + 4] = row[12 + i] = white;
    const auto wide = make(5, 3, column, Map::surface), tall = make(3, 5, row, Map::surface);
    check(wide.levels == 3 && wide.bytes.size() == (15 + 2 + 1) * 4, "5 x 3 texels have the levels 2 x 1 and 1 x 1");
    same(wide, 1, 0, 0, black, "The left half of 5 columns has none of the last one");
    same(wide, 1, 1, 0, {102, 102, 102, 255}, "The last of 5 columns is 2/5 of the right half");
    same(wide, 2, 0, 0, {51, 51, 51, 255}, "The last level is the average of 5 columns");
    same(tall, 1, 0, 0, black, "The upper half of 5 rows has none of the last one");
    same(tall, 1, 0, 1, {102, 102, 102, 255}, "The last of 5 rows is 2/5 of the lower half");
    same(tall, 2, 0, 0, {51, 51, 51, 255}, "The last level is the average of 5 rows");

    // A cut-out edge: an opaque green texel beside a transparent red one.
    constexpr Texel leaf{0, 255, 0, 255}, hidden{255, 0, 0, 0};
    same(make(2, 2, {leaf, hidden, leaf, hidden}, Map::colour), 1, 0, 0, {0, 255, 0, 128}, "Transparent texels do not tint the edge");
    same(make(3, 1, {leaf, hidden, hidden}, Map::colour), 1, 0, 0, {0, 255, 0, 85}, "Nor at an odd size");
    constexpr Texel clear{10, 200, 30, 0};
    same(make(2, 2, {clear, clear, clear, clear}, Map::colour), 1, 0, 0, clear, "Transparent texels alone keep their colour");

    // Colour is averaged in linear light. The channels of other maps are independent numbers.
    same(make(2, 1, {black, white}, Map::colour), 1, 0, 0, {188, 188, 188, 255}, "Colour is averaged in linear light");
    same(make(2, 1, {black, white}, Map::surface), 1, 0, 0, {128, 128, 128, 255}, "Numbers are averaged as they are");
    same(make(2, 1, {leaf, hidden}, Map::surface), 1, 0, 0, {128, 128, 0, 128}, "Alpha is no weight for numbers");

    for (const auto& [width, height] : {std::pair{0u, 4u}, std::pair{4u, 0u}}) {
        bool refused = false;
        try {
            (void)make(width, height, {}, Map::colour);
        } catch (const std::invalid_argument&) {
            refused = true;
        }
        check(refused, "An image without texels is refused");
    }
    if (!failures)
        std::puts("Package images passed");
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
