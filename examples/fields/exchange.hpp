#pragma once
#include <raysynapse/device/pipeline.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <stdexcept>
#include <vector>

namespace stream {
constexpr unsigned particles = 8195, cells = 64 * 32;
constexpr unsigned report = cells, bins = report + 1, previous = bins + cells;
constexpr unsigned staged = previous + particles, sums = staged + particles, records = sums + 2;

// Only the resolve needs a fixed layout (the first grid). The compute kernels
// address local slots and can be reused with another set of slices.
inline std::span<const raysynapse::gpu::FieldNode> graph() {
    using namespace raysynapse::gpu;
    using enum FieldAccess;
    static constexpr FieldRange clear[]{{bins, cells, write}, {sums, 2, write}};
    static constexpr FieldRange deposit[]{
        {previous, particles}, {bins, cells, atomic}, {staged, particles, write}, {sums, 1, atomic}};
    static constexpr FieldRange gather[]{
        {staged, particles}, {bins, cells}, {previous, particles, write}, {sums, 1, atomic}};
    static constexpr FieldRange display[]{{bins, cells}, {0, cells, write}, {sums + 1, 1, atomic}};
    static constexpr FieldRange finish[]{{sums, 2}, {report, 1, write}};
    static constexpr unsigned both[]{1, 2}, deposited[]{3}, cleared[]{4};
    // Deliberately supplied in reverse. The two middle consumers share read-only bins.
    static constexpr FieldNode nodes[]{{4, 1, finish, both},
                                       {2, particles, gather, deposited},
                                       {3, cells, display, deposited},
                                       {1, particles, deposit, cleared},
                                       {0, cells, clear}};
    return nodes;
}

// Independent scalar control. Run in original particle order, without
// permutation or atomics. Compare a bounded integer checksum after gather.
class Reference {
    struct Parcel {
        int x, y, u, v;
        unsigned bin() const { return unsigned(y / 256 * 64 + x / 256); }
    };
    struct Cell {
        int mass{}, u{}, v{};
    };
    std::vector<Parcel> parcels;

  public:
    glm::vec4 step(int position, int speed, unsigned tick) {
        if (!tick) {
            parcels.clear();
            for (int i = 0; i < int(particles); ++i)
                parcels.push_back({i * 709 % 16384, i * 337 % 8192, 90 + i % 53, 0});
        }
        std::array<Cell, cells> grid{};
        int reaction = 0, contacts = 0, hash = 0;
        for (auto& p : parcels) {
            p.u += (116 - p.u) / 12;
            p.v -= p.v / 12;
            if (p.x < position && p.x + p.u >= position + speed && std::abs(p.y - 4096) < 2420) {
                const int before = p.u;
                p.u = 2 * speed - before;
                reaction += before - p.u;
                p.v += p.y < 4096 ? -49 : 49;
                ++contacts;
            }
            p.x = (p.x + p.u + 16384) % 16384;
            p.y = (p.y + p.v + 8192) % 8192;
            auto& bin = grid[p.bin()];
            ++bin.mass;
            bin.u += p.u;
            bin.v += p.v;
        }
        for (auto& p : parcels) {
            const auto& bin = grid[p.bin()];
            p.u += (bin.u / bin.mass - p.u) / 4;
            p.v += (bin.v / bin.mass - p.v) / 4;
            hash += (p.x + 3 * p.y + 7 * p.u + 19 * p.v) & 1023;
        }
        return glm::vec4(particles, reaction, hash, contacts);
    }
};

struct Exchange {
    using Clock = std::chrono::steady_clock;
    static constexpr int rest = 32 * 256;
    int position = rest, speed = 0;
    uint64_t pending{};
    Clock::time_point submitted;
    glm::vec4 expected{}, received{};
    Reference control;
    std::array<glm::vec4, 1> inputs{};

    raysynapse::gpu::FieldFrame frame(unsigned tick, bool reset, bool pause, bool clear) {
        if (reset) {
            position = rest;
            speed = 0;
        }
        if (!pause) {
            inputs.front() = glm::vec4(position, speed, tick, 0);
            expected = control.step(position, speed, tick);
        } else if (clear) {
            expected = glm::vec4(0);
        }
        pending = uint64_t(tick) + 1;
        submitted = Clock::now();
        return {.inputs = inputs,
                .reset = reset || clear,
                .passes = pause ? std::span<const raysynapse::gpu::FieldNode>{} : graph(),
                .copy = {pending, report, 1}};
    }

    bool poll(raysynapse::gpu::Pipeline& pipeline, bool movable) {
        if (!pending)
            return true;
        if (!pipeline.pollField(pending, {&received, 1})) {
            if (Clock::now() - submitted > std::chrono::seconds(10))
                throw std::runtime_error("Field readback timed out");
            return false;
        }
        if (received != expected)
            throw std::runtime_error("Particle count, impulse, checksum or contacts differ at tick " +
                                     std::to_string(pending - 1) + " (GPU " + describe(received) + ", CPU " +
                                     describe(expected) + ")");
        pending = 0;
        if (movable) {
            const int impulse = int(received.y);
            speed += (impulse - 4 * (position - rest) - 88 * speed) / 450;
            speed = std::clamp(speed, -40, 40);
            position += speed;
        }
        return true;
    }

    static std::string describe(glm::vec4 v) {
        return std::to_string(v.x) + ", " + std::to_string(v.y) + ", " + std::to_string(v.z) + ", " +
               std::to_string(v.w);
    }
};
} // namespace stream
