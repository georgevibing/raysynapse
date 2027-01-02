// SPDX-License-Identifier: MIT
#include "picture-file.hpp"
#include "output.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <glm/gtc/packing.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace raysynapse::gpu::detail {
namespace {
using Bytes = std::vector<std::uint8_t>;

void big(Bytes& out, std::uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8)
        out.push_back(std::uint8_t(value >> shift));
}

// A PNG chunk (W3C, section 5.3): size, type, data and a CRC of the last two.
void chunk(std::ostream& out, std::string_view name, std::span<const std::uint8_t> body) {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> made{};
        for (std::uint32_t i = 0; i < made.size(); ++i) {
            made[i] = i;
            for (int bit = 0; bit < 8; ++bit)
                made[i] = (made[i] >> 1) ^ ((made[i] & 1u) ? 0xedb88320u : 0u);
        }
        return made;
    }();
    Bytes head, tail;
    big(head, std::uint32_t(body.size()));
    head.insert(head.end(), name.begin(), name.end());
    std::uint32_t sum = UINT32_MAX;
    for (const auto part : {std::span<const std::uint8_t>(head).subspan(4), body})
        for (const auto byte : part)
            sum = (sum >> 8) ^ table[(sum ^ byte) & 255];
    big(tail, ~sum);
    for (const auto part : {std::span<const std::uint8_t>(head), body, std::span<const std::uint8_t>(tail)})
        out.write(reinterpret_cast<const char*>(part.data()), std::streamsize(part.size()));
}

// One zlib stream (RFC 1950 and 1951) of rows with the same size. A row repeats the previous pixel or the row above
// with the fixed Huffman codes, or is stored uncompressed where that is shorter. Avoids a dependency on a compression
// library.
class Squeeze {
  public:
    Bytes out{0x78, 0x01};

    void row(std::span<const std::uint8_t> now, bool last) {
        const auto size = out.size();
        const auto held = held_;
        const auto count = count_;
        put(last, 1), put(1, 2);
        for (std::size_t at = 0; at < now.size();) {
            const auto left = at < PIXEL ? 0 : run(now, at, now.data() + at - PIXEL);
            const auto above = above_.size() == now.size() && now.size() <= FAR ? run(now, at, above_.data() + at) : 0;
            if (const auto most = std::max(left, above); most < NEAR) {
                literal(now[at++]);
            } else {
                repeat(most, left >= above ? PIXEL : now.size());
                at += most;
            }
        }
        code(0, 7); // End of block.
        const auto blocks = (now.size() + STORED - 1) / STORED;
        if (out.size() - size > now.size() + blocks * 5) {
            out.resize(size), held_ = held, count_ = count;
            store(now, last);
        }
        above_.assign(now.begin(), now.end());
        for (auto rest = now; !rest.empty(); rest = rest.subspan(std::min(rest.size(), STEPS))) {
            for (const auto byte : rest.first(std::min(rest.size(), STEPS)))
                low_ += byte, high_ += low_;
            low_ %= PRIME, high_ %= PRIME;
        }
        if (last) {
            align();
            big(out, (high_ << 16) | low_);
        }
    }

  private:
    static constexpr std::size_t PIXEL = 4, NEAR = 3, LONGEST = 258, FAR = 32768, STORED = 65535;
    static constexpr std::uint32_t PRIME = 65521;
    static constexpr std::size_t STEPS = 5552; // Maximum number of bytes before the sums overflow 32 bits.

    static std::size_t run(std::span<const std::uint8_t> now, std::size_t at, const std::uint8_t* from) {
        const auto most = std::min(now.size() - at, LONGEST);
        std::size_t same = 0;
        while (same < most && now[at + same] == from[same])
            ++same;
        return same;
    }
    void put(std::uint32_t bits, unsigned count) { // Least significant bit first.
        held_ |= std::uint64_t(bits) << count_;
        for (count_ += count; count_ >= 8; count_ -= 8, held_ >>= 8)
            out.push_back(std::uint8_t(held_));
    }
    void code(std::uint32_t bits, unsigned count) { // Most significant bit first.
        std::uint32_t turned = 0;
        for (unsigned i = 0; i < count; ++i)
            turned |= ((bits >> i) & 1u) << (count - 1 - i);
        put(turned, count);
    }
    void align() {
        if (count_)
            put(0, 8 - count_);
    }
    void literal(unsigned value) { value < 144 ? code(0x30 + value, 8) : code(0x190 + value - 144, 9); }
    // Codes above 8 (for a length) and 4 (for a distance) cover ranges of 2, 4, 8 and more values, selected by the
    // extra bits after them.
    void repeat(std::size_t length, std::size_t distance) {
        if (length == LONGEST) {
            code(0xc0 + 285 - 280, 8);
        } else {
            const auto n = unsigned(length - NEAR);
            const auto extra = n < 8 ? 0u : unsigned(std::bit_width(n)) - 3;
            const auto symbol = 257 + (n < 8 ? n : 4 * extra + (n >> extra));
            symbol < 280 ? code(symbol - 256, 7) : code(0xc0 + symbol - 280, 8);
            put(n & ((1u << extra) - 1), extra);
        }
        const auto n = unsigned(distance - 1);
        const auto extra = n < 4 ? 0u : unsigned(std::bit_width(n)) - 2;
        code(n < 4 ? n : 2 * extra + (n >> extra), 5);
        put(n & ((1u << extra) - 1), extra);
    }
    void store(std::span<const std::uint8_t> now, bool last) {
        while (!now.empty()) {
            const auto part = now.first(std::min(now.size(), STORED));
            now = now.subspan(part.size());
            put(last && now.empty(), 3), align();
            const auto n = std::uint32_t(part.size());
            for (const auto half : {n, ~n})
                put(half & 0xffff, 16);
            out.insert(out.end(), part.begin(), part.end());
        }
    }

    Bytes above_;
    std::uint64_t held_ = 0;
    unsigned count_ = 0;
    std::uint32_t low_ = 1, high_ = 0;
};

std::uint8_t display(float linear) {
    if (!(linear > 0))
        return 0;
    const auto x = std::min(linear, 1.f);
    return std::uint8_t(std::lround((x <= .0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.f / 2.4f) - .055f) * 255.f));
}

void png(std::ostream& out, const PictureRows& picture) {
    out.write("\x89PNG\r\n\x1a\n", 8);
    Bytes head;
    big(head, picture.width), big(head, picture.height);
    head.insert(head.end(), {8, 6, 0, 0, 0}); // RGBA8 without interlacing.
    chunk(out, "IHDR", head);
    const auto pitch = std::size_t(picture.width) * 4;
    Bytes row(pitch + 1); // Each row begins with its filter type: none.
    std::vector<std::uint16_t> source(picture.linear ? pitch : 0);
    const float scale = picture.linear ? scRgbWhite / picture.paperWhite : 0.f;
    Squeeze stream;
    for (std::uint32_t y = 0; y < picture.height; ++y) {
        if (!picture.linear) {
            picture.read(y, std::as_writable_bytes(std::span(row)).subspan(1));
        } else {
            picture.read(y, std::as_writable_bytes(std::span(source)));
            for (std::size_t x = 0; x < pitch; ++x)
                row[x + 1] = x % 4 == 3 ? 255 : display(glm::unpackHalf1x16(source[x]) * scale);
        }
        const bool last = y + 1 == picture.height;
        stream.row(row, last);
        if (last || stream.out.size() > 65536) {
            chunk(out, "IDAT", stream.out);
            stream.out.clear();
        }
    }
    chunk(out, "IEND", {});
}

// A portable float map keeps negative values and values above display white. Its first row is the bottom
// one.
void pfm(std::ostream& out, const PictureRows& picture) {
    out << "PF\n" << picture.width << ' ' << picture.height << (std::endian::native == std::endian::little ? "\n-1\n" : "\n1\n");
    std::vector<std::uint16_t> source(std::size_t(picture.width) * 4);
    std::vector<float> row(std::size_t(picture.width) * 3);
    for (auto y = picture.height; y-- > 0;) {
        picture.read(y, std::as_writable_bytes(std::span(source)));
        for (std::size_t x = 0; x < picture.width; ++x)
            for (std::size_t c = 0; c < 3; ++c)
                row[x * 3 + c] = glm::unpackHalf1x16(source[x * 4 + c]);
        out.write(reinterpret_cast<const char*>(row.data()), std::streamsize(row.size() * sizeof(float)));
    }
}
} // namespace

void savePicture(const std::filesystem::path& path, const PictureRows& picture) {
    if (path.empty() || !picture.width || !picture.height || !picture.read)
        throw std::invalid_argument("A saved picture needs a path and at least one pixel");
    const bool raw = picture.linear && path.extension() == ".pfm";
    if (picture.linear && !raw && !(picture.paperWhite > 0 && std::isfinite(picture.paperWhite)))
        throw std::logic_error("An HDR capture needs the paper white");
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    if (out)
        raw ? pfm(out, picture) : png(out, picture);
    out.close();
    if (!out) {
        const auto name = path.u8string();
        throw std::runtime_error("Cannot write " + std::string(name.begin(), name.end()));
    }
}
} // namespace raysynapse::gpu::detail
