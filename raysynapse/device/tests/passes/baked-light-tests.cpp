// SPDX-License-Identifier: MIT
#include "../../passes/baked-light.hpp"
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace raysynapse;
namespace baked = gpu::passes::baked;

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

render::BakedLight row(std::size_t at, bool lamps) {
    const auto n = std::uint32_t(at * 2654435761u);
    render::BakedLight light{.bounce = n, .sky = float(n % 251) / 250};
    if (lamps && at % 3)
        light.lamps = {std::uint8_t(n), std::uint8_t(n >> 8), std::uint8_t(n >> 16), std::uint8_t(n >> 24)};
    return light;
}

// `known` rows have values, the other vertices none.
render::Scene scene(std::size_t vertices, std::size_t known, bool lamps, bool compact) {
    render::Scene made;
    made.vertices.resize(vertices);
    std::vector<render::BakedLight> rows(known);
    for (std::size_t i = 0; i < known; ++i)
        rows[i] = row(i, lamps);
    if (compact)
        made.packedBaked = render::BakedStorage(rows);
    else
        made.baked = std::move(rows);
    return made;
}

// What the device should hold, straight from the values.
template<class Row>
std::vector<std::byte> expected(std::size_t first, std::size_t count, std::size_t known, bool lamps) {
    std::vector<std::byte> bytes(count * sizeof(Row));
    for (std::size_t i = 0; i < count; ++i) {
        const auto light = first + i < known ? row(first + i, lamps) : render::BakedLight{};
        const auto at = bytes.data() + i * sizeof(Row);
        if constexpr (std::is_same_v<Row, baked::Lamps>)
            std::memcpy(at, light.lamps.data(), 4);
        else if constexpr (std::is_same_v<Row, baked::BounceSky>)
            std::memcpy(at, &light.bounce, 4), std::memcpy(at + 4, &light.sky, 4);
        else
            std::memcpy(at, &light, sizeof(light));
    }
    return bytes;
}

// Copies like a device and remembers each byte that nothing or more than one write filled.
struct Memory {
    std::vector<std::byte> bytes;
    std::vector<int> writes;
    explicit Memory(std::size_t size) : bytes(size), writes(size) {}
    void operator()(const void* data, std::size_t size, std::size_t offset) {
        require(offset + size <= bytes.size(), "A row lies outside of its range");
        std::memcpy(bytes.data() + offset, data, size);
        for (std::size_t i = 0; i < size; ++i)
            ++writes[offset + i];
    }
    [[nodiscard]] bool once() const { return std::ranges::all_of(writes, [](int n) { return n == 1; }); }
};

void rows() {
    constexpr std::size_t known = 5000, vertices = 11000;
    struct Range {
        std::size_t first, count;
    };
    // Inside, over the border of a block, over the last row with a value, after it, one row, none.
    constexpr Range ranges[]{{0, vertices}, {17, 100}, {1000, 60}, {1023, 2050}, {known - 3, 9}, {known, 6000}, {4999, 1}, {40, 0}};
    for (const bool compact : {false, true})
        for (const bool lamps : {false, true}) {
            const auto from = scene(vertices, known, lamps, compact);
            for (const auto [first, count] : ranges) {
                const auto name = std::to_string(first) + " + " + std::to_string(count) + (compact ? " compact" : "") + (lamps ? " lamps" : "");
                const auto check = [&]<class Row>(const Row&, auto send) {
                    Memory memory(count * sizeof(Row));
                    send(memory);
                    require(memory.once(), "Rows are missing or written twice: " + name);
                    require(memory.bytes == expected<Row>(first, count, known, lamps), "Wrong bytes: " + name);
                };
                check(render::BakedLight{}, [&](auto& to) { baked::write(from, first, count, false, to); });
                check(baked::BounceSky{}, [&](auto& to) { baked::write(from, first, count, true, to); });
                check(baked::Lamps{}, [&](auto& to) { baked::write<baked::Lamps>(from, first, count, to); });
                bool open = true;
                for (std::size_t i = first; i < first + count; ++i)
                    open = open && (i >= known || row(i, lamps).lamps == baked::open);
                require(baked::allOpen(from, first, count) == open, "Wrong answer about open lamps: " + name);
            }
        }
}

// One covered lamp anywhere keeps the masks, also in the last row of the last block.
void choice() {
    require(baked::stride(false) == 12 && baked::stride(true) == 8, "Wrong strides");
    for (const bool compact : {false, true}) {
        require(baked::splits(scene(65536, 65536, false, compact)), "Open lamps take memory for each vertex");
        require(baked::splits(scene(70000, 10, false, compact)), "Vertices without values count as covered");
        require(!baked::splits(scene(65535, 65535, false, compact)), "A small scene pays for one more buffer");
        for (const std::size_t at : {0u, 1023u, 1024u, 69999u}) {
            auto from = scene(70000, 70000, false, false);
            from.baked[at].lamps[3] = 254;
            if (compact)
                from.packedBaked = render::BakedStorage(from.baked), from.baked.clear();
            require(!baked::splits(from), "A covered lamp was lost at " + std::to_string(at));
            require(baked::allOpen(from, at + 1, 70000 - at - 1) && baked::allOpen(from, 0, at), "A neighbour counts as covered");
        }
    }
}
} // namespace

int main() {
    try {
        rows();
        choice();
        std::cout << "Rows of baked light passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
