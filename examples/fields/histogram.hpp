#pragma once
#include <raysynapse/device/pipeline.hpp>
#include <array>
#include <bit>
#include <chrono>
#include <stdexcept>
#include <vector>

namespace histogram {
constexpr unsigned records = 65536, samples = records - 513;
inline std::span<const raysynapse::gpu::FieldNode> graph() {
    using namespace raysynapse::gpu;
    using enum FieldAccess;
    static constexpr FieldRange clear[]{{0, 257, write}};
    static constexpr FieldRange vote[]{{0, 256, atomic}, {256, 1, atomic}, {257, samples, write}};
    static constexpr FieldRange publish[]{{0, 256}, {records - 256, 256, write}};
    static constexpr unsigned cleared[]{0}, counted[]{1};
    static constexpr FieldNode nodes[]{
        {0, 257, clear}, {1, samples, vote, cleared}, {2, 256, publish, counted}};
    return nodes;
}

struct Histogram {
    using Clock = std::chrono::steady_clock;
    Clock::time_point submitted;
    uint64_t pending{};
    std::array<glm::vec4, 1> inputs{};
    std::vector<glm::vec4> data = std::vector<glm::vec4>(records);
    bool zero{};

    raysynapse::gpu::FieldFrame frame(unsigned tick, bool reset, bool pause, bool clear) {
        inputs.front() = glm::vec4(tick * 5, 0, 0, 0);
        pending = tick + 1;
        zero = clear;
        submitted = Clock::now();
        return {.inputs = inputs,
                .reset = reset || clear,
                .passes = pause ? std::span<const raysynapse::gpu::FieldNode>{} : graph(),
                .copy = {pending, 0, records}};
    }

    bool poll(raysynapse::gpu::Pipeline& pipeline, bool) {
        if (!pending)
            return true;
        if (!pipeline.pollField(pending, data)) {
            if (Clock::now() - submitted > std::chrono::seconds(10))
                throw std::runtime_error("Histogram readback timed out");
            return false;
        }
        pending = 0;
        if (zero) {
            for (const auto& value : data)
                if (value != glm::vec4(0))
                    throw std::runtime_error("Histogram reset left stale records");
            return true;
        }
        if (std::bit_cast<unsigned>(data[256].x) != samples)
            throw std::runtime_error("Wrong histogram append count");
        std::array<unsigned, 256> frequency{};
        std::vector<bool> seen(samples);
        for (unsigned i = 0; i < samples; ++i) {
            // Arrival order is unspecified, but each sample must occur exactly once.
            const auto v = data[i + 257];
            if (!(v.x >= 0 && v.x < float(samples)) || v.w != 1 || seen[unsigned(v.x)])
                throw std::runtime_error("Duplicate or missing sample in append list");
            const auto index = unsigned(v.x);
            seen[index] = true;
            const auto p = (index * 37 + unsigned(inputs.front().x)) % 256;
            const auto bin = (p * p / 256 + unsigned(inputs.front().x)) % 256;
            if (v.x != float(index) || v.y != float(bin))
                throw std::runtime_error("Incorrect append contents");
            ++frequency[bin];
        }
        for (unsigned i = 0; i < frequency.size(); ++i)
            if (std::bit_cast<unsigned>(data[i].x) != frequency[i] ||
                data[records - 256 + i].x != float(frequency[i]))
                throw std::runtime_error("Incorrect histogram bin");
        return true;
    }
};
} // namespace histogram
