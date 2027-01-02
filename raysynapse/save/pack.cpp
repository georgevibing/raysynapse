// Encoder and decoder for blocks in the LZ4 format, based on its public specification.
#include "pack.hpp"

#include <algorithm>
#include <bit>

namespace raysynapse::save::detail {
namespace {
constexpr unsigned hashBits = 13;
constexpr std::size_t shortest = 4, tail = 5, margin = 12; // Minimum match length and end-of-block restrictions of the format.

struct Out {
    Bytes& bytes;
    std::size_t limit, used = 0;
    bool put(std::byte value) {
        if (used >= limit)
            return false;
        bytes[used++] = value;
        return true;
    }
    bool more(std::size_t length) { // Length bytes beyond the 4-bit field.
        for (; length >= 255; length -= 255)
            if (!put(std::byte(255)))
                return false;
        return put(std::byte(length));
    }
    bool pair(std::span<const std::byte> literals, std::size_t back, std::size_t length) {
        const auto extra = back ? length - shortest : 0;
        if (!put(std::byte(std::min<std::size_t>(literals.size(), 15) << 4 | std::min<std::size_t>(extra, 15))) ||
            (literals.size() >= 15 && !more(literals.size() - 15)) || literals.size() > limit - used)
            return false;
        if (!literals.empty())
            std::memcpy(bytes.data() + used, literals.data(), literals.size());
        used += literals.size();
        return !back || (put(std::byte(back & 255)) && put(std::byte(back >> 8)) && (extra < 15 || more(extra - 15)));
    }
};
} // namespace

Bytes press(std::span<const std::byte> from) {
    const auto size = from.size();
    if (size < 32)
        return {};
    Bytes bytes(size - 1);
    Out out{bytes, bytes.size()};
    std::vector<std::uint32_t> places(std::size_t(1) << hashBits);
    const auto four = [&](std::size_t i) { return load<std::uint32_t>(from.data() + i); };
    // Hashing five bytes finds longer matches than four.
    const auto slot = [&](std::size_t i) { return std::size_t((load<std::uint64_t>(from.data() + i) << 24) * 889523592379u >> (64 - hashBits)); };
    const auto last = size - margin, end = size - tail;
    std::size_t start = 0, i = 1;
    while (i <= last) {
        auto& place = places[slot(i)];
        std::size_t before = place;
        place = std::uint32_t(i);
        if (i - before > 65535 || four(before) != four(i)) {
            i += 1 + (i - start) / 64; // Increases the step in incompressible data.
            continue;
        }
        while (i > start && before && from[i - 1] == from[before - 1])
            --i, --before;
        auto length = shortest;
        while (i + length + 8 <= end) {
            const auto differ = load<std::uint64_t>(from.data() + i + length) ^ load<std::uint64_t>(from.data() + before + length);
            if (differ) {
                length += std::size_t(std::countr_zero(differ)) / 8;
                break;
            }
            length += 8;
        }
        while (i + length < end && from[i + length] == from[before + length])
            ++length;
        if (!out.pair(from.subspan(start, i - start), i - before, length))
            return {};
        i += length;
        start = i;
        if (i <= last)
            places[slot(i - 2)] = std::uint32_t(i - 2);
    }
    if (!out.pair(from.subspan(start), 0, 0))
        return {};
    bytes.resize(out.used);
    return bytes;
}

bool unpress(std::span<const std::byte> from, std::span<std::byte> to) {
    std::size_t at = 0, out = 0;
    const auto more = [&](std::size_t& length) {
        for (unsigned byte = 255; byte == 255; length += byte) {
            if (at >= from.size() || length > to.size())
                return false;
            byte = std::to_integer<unsigned>(from[at++]);
        }
        return true;
    };
    while (at < from.size()) {
        const auto token = std::to_integer<unsigned>(from[at++]);
        std::size_t literals = token >> 4, length = token & 15;
        if ((literals == 15 && !more(literals)) || literals > from.size() - at || literals > to.size() - out)
            return false;
        if (literals)
            std::memcpy(to.data() + out, from.data() + at, literals);
        at += literals, out += literals;
        if (at == from.size())
            return out == to.size(); // The last sequence has no match.
        if (from.size() - at < 2)
            return false;
        const auto back = std::size_t(load<std::uint16_t>(from.data() + at));
        at += 2;
        if (!back || back > out || (length == 15 && !more(length)))
            return false;
        length += shortest;
        if (length > to.size() - out)
            return false;
        auto* write = to.data() + out;
        const auto* read = write - back;
        out += length;
        if (back >= 8)
            for (; length >= 8; length -= 8, write += 8, read += 8)
                std::memcpy(write, read, 8);
        while (length--)
            *write++ = *read++;
    }
    return false;
}
} // namespace raysynapse::save::detail
