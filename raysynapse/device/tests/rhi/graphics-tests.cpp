// SPDX-License-Identifier: MIT
#include "../../rhi/graphics.hpp"
#include <iostream>

namespace {
using namespace raysynapse::gpu::rhi;
constexpr Domain deviceKey{1, 2};
constexpr Mesh mesh{{{{{deviceKey, 0, 1}}, 1}, {0, 192}, 192},
                    {{{{deviceKey, 1, 3}}, 2}, {32, 24}, 128}, 32, 4};
constexpr GraphicsBinding state{{{{deviceKey, 2, 1}}, 9}, {{{deviceKey, 0, 1}}, 12}, {{{deviceKey, 7, 4}}, 13}};

void require(bool ok) {
    if (!ok)
        throw std::runtime_error("Incorrect indexed draw range");
}

template<class Call> void reject(Call call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Expected refusal before graphics recording");
}

void direct() {
    GraphicsEncoder encoder(deviceKey, mesh, 5);
    encoder.validate(state);
    const auto draw = encoder.indexed({3, 3, 3, 2});
    require(draw.firstInstance == 3 && draw.indexCount == 3 && draw.firstIndex == 3 && draw.instanceCount == 2);
    reject([&] { (void)encoder.indexed({4, 3, 0, 1}); });
    reject([&] { (void)encoder.indexed({1, UINT32_MAX, 0, 1}); });
    reject([&] { (void)encoder.indexed({3, 3, 4, 2}); });
    reject([&] { (void)encoder.indexed({0, 3, UINT32_MAX, 2}); });
    auto bad = mesh;
    bad.indices.range.offset = 33;
    reject([&] { (void)GraphicsEncoder(deviceKey, bad, 5); });
    bad = mesh;
    bad.vertices.capacity--;
    reject([&] { (void)GraphicsEncoder(deviceKey, bad, 5); });
    reject([&] { (void)GraphicsEncoder({1, 3}, mesh, 5); });
    auto changed = state;
    ++changed.layout.handle.id.domain.epoch;
    reject([&] { encoder.validate(changed); });
    changed = state;
    changed.material.handle.id.generation = 0;
    reject([&] { encoder.validate(changed); });
}

void indirect(unsigned stride) {
    GraphicsEncoder encoder(deviceKey, mesh, 5);
    const Indirect source{{{{{deviceKey, 2, 2}}, 4}, {12, 4 * stride}, 12 + 4 * stride}, 71, stride, 4};
    const auto part = encoder.indirect(source, 71, 1, 3);
    require(part.count == 3 && part.stride == stride && part.version == 71 &&
            part.offset(0) == 12 + stride && part.offset(2) == 12 + 3 * stride &&
            part.arguments.range.size == 3 * stride);
    reject([&] { (void)encoder.indirect(source, 70, 0, 1); });
    reject([&] { (void)encoder.indirect(source, 71, 0, 0); });
    reject([&] { (void)encoder.indirect(source, 71, 1, UINT32_MAX); });
    const auto bad = [&](auto corrupt) {
        auto stale = source;
        corrupt(stale);
        reject([&] { (void)encoder.indirect(stale, 71, 0, 1); });
    };
    bad([](Indirect& stream) { --stream.arguments.capacity; });
    bad([](Indirect& stream) { --stream.arguments.range.offset; });
    bad([](Indirect& stream) { stream.arguments.range.offset = UINT64_MAX - 3; });
    bad([](Indirect& stream) { stream.arguments.buffer = mesh.indices.buffer; });
    bad([](Indirect& stream) { stream.arguments.buffer.handle.id.domain.device++; });
    bad([](Indirect& stream) { stream.count++; });
    bad([](Indirect& stream) { stream.stride = 16; });
    try {
        (void)part.offset(3);
    } catch (const std::out_of_range&) {
        return;
    }
    throw std::runtime_error("Accepted a command outside its material run");
}
} // namespace

int main() try {
    direct();
    indirect(20);
    indirect(24);
    std::cout << "Typed graphics bindings and indexed argument ranges passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
