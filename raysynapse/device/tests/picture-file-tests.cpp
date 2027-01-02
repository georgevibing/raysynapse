// SPDX-License-Identifier: MIT
#include "../picture-file.hpp"
#include "temporary-folder.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <glm/gtc/packing.hpp>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using raysynapse::gpu::detail::PictureRows;
using raysynapse::gpu::detail::savePicture;
using Bytes = std::vector<std::uint8_t>;

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

const fs::path folder = raysynapse::gpu::test::temporaryFolder("raysynapse-picture-file-tests");

Bytes load(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in), "No file was written");
    return {std::istreambuf_iterator<char>(in), {}};
}
std::uint32_t big(const Bytes& from, std::size_t at) {
    return std::uint32_t(from.at(at)) << 24 | std::uint32_t(from.at(at + 1)) << 16 | std::uint32_t(from.at(at + 2)) << 8 | from.at(at + 3);
}
// One bit after the other, as the standard writes it. Slow and without the tables of a real reader.
std::uint32_t crc(const std::uint8_t* bytes, std::size_t count) {
    std::uint32_t sum = UINT32_MAX;
    for (std::size_t i = 0; i < count * 8; ++i) {
        const bool bit = (sum ^ (bytes[i / 8] >> (i % 8))) & 1;
        sum = (sum >> 1) ^ (bit ? 0xedb88320u : 0u);
    }
    return ~sum;
}

struct Reader {
    const Bytes& from;
    std::size_t bit = 16; // After the two bytes of the zlib head.
    std::uint32_t bits(unsigned count) {
        std::uint32_t value = 0;
        for (unsigned i = 0; i < count; ++i, ++bit)
            value |= std::uint32_t((from.at(bit / 8) >> (bit % 8)) & 1) << i;
        return value;
    }
    std::uint32_t code(unsigned count, std::uint32_t before = 0) {
        for (unsigned i = 0; i < count; ++i)
            before = before << 1 | bits(1);
        return before;
    }
    unsigned symbol() {
        const auto seven = code(7);
        if (seven < 24)
            return 256 + seven;
        const auto eight = code(1, seven);
        if (eight < 0x30 + 144)
            return eight - 0x30;
        if (eight < 0xc8)
            return 280 + eight - 0xc0;
        return 144 + code(1, eight) - 0x190;
    }
};
// Stored blocks and the fixed codes, with the tables of RFC 1951, sections 3.2.5 and 3.2.6.
Bytes inflate(const Bytes& from) {
    constexpr std::array<unsigned, 29> lengths{3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    constexpr std::array<unsigned, 29> lengthBits{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    constexpr std::array<unsigned, 30> distances{1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    require((from.at(0) * 256 + from.at(1)) % 31 == 0 && (from[0] & 15) == 8 && !(from[1] & 32), "Wrong zlib head");
    Bytes out;
    Reader in{from};
    for (bool last = false; !last;) {
        last = in.bits(1);
        const auto kind = in.bits(2);
        require(kind < 2, "An unexpected kind of block");
        if (!kind) {
            in.bit = (in.bit + 7) / 8 * 8;
            const auto count = in.bits(16);
            require(in.bits(16) == (~count & 0xffff), "Wrong size of a stored block");
            for (unsigned i = 0; i < count; ++i)
                out.push_back(std::uint8_t(in.bits(8)));
            continue;
        }
        for (unsigned s; (s = in.symbol()) != 256;) {
            if (s < 256) {
                out.push_back(std::uint8_t(s));
                continue;
            }
            const auto length = lengths.at(s - 257) + in.bits(lengthBits.at(s - 257));
            const auto d = in.code(5);
            const auto distance = distances.at(d) + in.bits(d < 4 ? 0 : d / 2 - 1);
            require(distance <= out.size() && distance <= 32768, "A repeat reaches before the picture");
            for (unsigned i = 0; i < length; ++i)
                out.push_back(out[out.size() - distance]);
        }
    }
    std::uint32_t a = 1, b = 0;
    for (const auto byte : out)
        a = (a + byte) % 65521, b = (b + a) % 65521;
    const auto end = (in.bit + 7) / 8;
    require(from.size() == end + 4 && big(from, end) == (b << 16 | a), "Wrong checksum of the rows");
    return out;
}

struct Png {
    std::uint32_t width = 0, height = 0;
    Bytes pixels;
    std::size_t size = 0;
};
Png read(const fs::path& path) {
    const auto file = load(path);
    constexpr std::uint8_t signature[]{137, 80, 78, 71, 13, 10, 26, 10};
    require(file.size() > 8 && std::equal(std::begin(signature), std::end(signature), file.begin()), "Not a PNG");
    Png result;
    result.size = file.size();
    Bytes stream;
    std::vector<std::string> order;
    for (std::size_t at = 8; at < file.size();) {
        const auto count = big(file, at);
        const std::string name(file.begin() + std::ptrdiff_t(at) + 4, file.begin() + std::ptrdiff_t(at) + 8);
        require(crc(file.data() + at + 4, count + 4) == big(file, at + 8 + count), "Wrong checksum of " + name);
        if (name == "IHDR") {
            require(count == 13 && big(file, at + 16) == 0x08060000 && !file[at + 20], "Not RGBA8");
            result.width = big(file, at + 8), result.height = big(file, at + 12);
        } else if (name == "IDAT") {
            stream.insert(stream.end(), file.begin() + std::ptrdiff_t(at) + 8, file.begin() + std::ptrdiff_t(at + 8 + count));
        }
        if (order.empty() || order.back() != name)
            order.push_back(name);
        at += 12 + count;
    }
    require(order == std::vector<std::string>{"IHDR", "IDAT", "IEND"}, "Wrong order of the parts");
    const auto rows = inflate(stream);
    const auto pitch = std::size_t(result.width) * 4;
    require(rows.size() == (pitch + 1) * result.height, "Wrong number of rows");
    for (std::size_t y = 0; y < result.height; ++y) {
        const auto row = rows.begin() + std::ptrdiff_t(y * (pitch + 1));
        require(!*row, "An unexpected filter");
        result.pixels.insert(result.pixels.end(), row + 1, row + 1 + std::ptrdiff_t(pitch));
    }
    return result;
}

template<class T>
PictureRows picture(std::uint32_t width, std::uint32_t height, const std::vector<T>& pixels, float white = 0) {
    return {.width = width, .height = height, .linear = sizeof(T) == 2, .paperWhite = white,
            .read = [&pixels, height](std::uint32_t y, std::span<std::byte> row) {
                require(y < height && (y + 1) * row.size() <= pixels.size() * sizeof(T), "A row outside of the picture was read");
                std::memcpy(row.data(), reinterpret_cast<const std::byte*>(pixels.data()) + y * row.size(), row.size());
            }};
}

// Every pixel comes back: flat, with edges, noise, noise beside flat parts, and sizes at which a repeat or a block ends.
void everyPixel() {
    std::uint32_t state = 1;
    const auto noise = [&] { return std::uint8_t((state = state * 1664525 + 1013904223) >> 24); };
    for (const auto [width, height] : std::initializer_list<std::array<std::uint32_t, 2>>{{1, 1}, {2, 3}, {64, 64}, {65, 2}, {129, 40}, {8191, 3}, {8192, 3}, {16384, 2}, {33000, 2}})
        for (const unsigned kind : {0u, 1u, 2u, 3u}) {
            Bytes pixels(std::size_t(width) * height * 4);
            for (std::size_t i = 0; i < pixels.size(); ++i) {
                const auto x = i / 4 % width, y = i / 4 / width;
                pixels[i] = kind == 0 ? 200 : kind == 1 ? std::uint8_t((x / 7 + y / 5) % 3 * 90 + i % 4) : kind == 2 || x % 50 < 9 ? noise() : 17;
            }
            const auto name = std::to_string(width) + "x" + std::to_string(height) + " kind " + std::to_string(kind);
            savePicture(folder / "deep" / "picture.png", picture(width, height, pixels));
            const auto back = read(folder / "deep" / "picture.png");
            require(back.width == width && back.height == height && back.pixels == pixels, "Other pixels came back: " + name);
            const auto whole = (std::size_t(width) * 4 + 1) * height;
            require(back.size <= whole + height * (whole / height / 65535 + 1) * 5 + 200, "Larger than the pixels: " + name);
            if (kind == 0 && width >= 64 && height >= 40)
                require(back.size * 20 < whole, "A flat picture did not shrink: " + name);
        }
}

// Paper white becomes 255. Darker than black, brighter than paper and no number have an answer as well.
void light() {
    const auto half = [](float x) { return glm::packHalf1x16(x); };
    const std::vector<std::uint16_t> pixels{half(2.5f), half(1.25f), half(0), half(0),          half(-1), half(100), half(2.5f * .0031308f), half(1),
                                            0x7e00,     0x7c00,      0xfc00,  half(.5f),        half(2.5f * .5f), half(2.5f * .2158605f), 1, half(1)};
    savePicture(folder / "light.png", picture(2, 2, pixels, 200));
    require(read(folder / "light.png").pixels == Bytes{255, 188, 0, 255, 0, 255, 10, 255, 0, 255, 0, 255, 188, 128, 0, 255}, "Wrong colours of a linear picture");
    savePicture(folder / "light.pfm", picture(2, 2, pixels));
    const auto file = load(folder / "light.pfm");
    const std::string head = std::endian::native == std::endian::little ? "PF\n2 2\n-1\n" : "PF\n2 2\n1\n";
    require(file.size() == head.size() + 48 && std::equal(head.begin(), head.end(), file.begin()), "Wrong head of a float map");
    std::array<float, 12> values;
    std::memcpy(values.data(), file.data() + head.size(), sizeof(values));
    require(std::isnan(values[0]) && std::isinf(values[1]) && values[1] > 0 && std::isinf(values[2]) && values[2] < 0, "The lowest row is not first");
    require(values[3] == 1.25f && values[5] == std::ldexp(1.f, -24), "Small values changed");
    require(values[6] == 2.5f && values[7] == 1.25f && values[9] == -1 && values[10] == 100, "Bright or negative values changed");
}

template<class Error, class Test>
void refuse(const std::string& reason, Test test) {
    try {
        test();
    } catch (const Error& issue) {
        require(issue.what() == reason, std::string("Another reason: ") + issue.what());
        return;
    }
    throw std::runtime_error("Accepted: " + reason);
}
void mistakes() {
    const Bytes one(4);
    const std::vector<std::uint16_t> linear(4);
    refuse<std::invalid_argument>("A saved picture needs a path and at least one pixel", [&] { savePicture({}, picture(1, 1, one)); });
    refuse<std::invalid_argument>("A saved picture needs a path and at least one pixel", [&] { savePicture(folder / "none.png", picture(0, 1, one)); });
    refuse<std::logic_error>("An HDR capture needs the paper white", [&] { savePicture(folder / "none.png", picture(1, 1, linear)); });
    require(!fs::exists(folder / "none.png"), "A refused picture left a file");
    fs::create_directories(folder / "taken.png");
    const auto taken = (folder / "taken.png").u8string();
    refuse<std::runtime_error>("Cannot write " + std::string(taken.begin(), taken.end()), [&] { savePicture(folder / "taken.png", picture(1, 1, one)); });
}
} // namespace

int main() {
    int result = 0;
    try {
        everyPixel();
        light();
        mistakes();
        std::cout << "Saved pictures passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    return result;
}
