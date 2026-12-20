// SPDX-License-Identifier: MIT
#include "raster-options.hpp"
#include <iostream>

using namespace engine::gpu;
using namespace engine::gpu::detail;

int main() try {
    constexpr unsigned size = unsigned(Option::count);
    static_assert(std::size(optionNames) == size);
    bool excluded[size][size]{};
    for (auto [x, y] : conflicts) {
        const auto i = unsigned(x), j = unsigned(y);
        if (i == j || excluded[i][j])
            throw std::runtime_error("Duplicate or self exclusion");
        excluded[i][j] = excluded[j][i] = true;
    }
    unsigned refused = 0;
    for (unsigned i = 0; i < size; ++i)
        for (unsigned j = i + 1; j < size; ++j) {
            RasterOptions pair;
            pair.active[i] = pair.active[j] = true;
            try {
                pair.validate();
                if (excluded[i][j])
                    throw std::runtime_error("Missed exclusion");
            } catch (const std::invalid_argument& error) {
                const std::string_view message = error.what();
                if (!excluded[i][j] || !message.contains(optionNames[i]) || !message.contains(optionNames[j]))
                    throw;
                ++refused;
            }
        }
    Quality q{.photometric = true};
    q.sunCascades = 3;
    q.sunDistance = 35;
    resolveCascades(q);
    if (q.shadowPages != 3)
        throw std::runtime_error("Failed to derive page count");
    q.shadowPages = 8;
    resolveCascades(q);
    if (q.shadowPages != 8)
        throw std::runtime_error("Overwrote explicit page count");
    q.shadowPages = 1;
    try {
        resolveCascades(q);
        throw std::runtime_error("Accepted short page pool");
    } catch (const std::invalid_argument&) {}
    q.shadowPages = 3;
    q.ambientOcclusion = q.screenReflections = true;
    try {
        rasterOptions(q).validate();
        throw std::runtime_error("Accepted simultaneous occlusion and reflections");
    } catch (const std::invalid_argument&) {}
    Effects fx;
    fx.packedMotion.infer(true);
    fx.filterNormals.infer(true);
    if (!fx.packedMotion || !fx.filterNormals)
        throw std::runtime_error("Inference failed");
    fx.packedMotion = fx.filterNormals = false;
    fx.packedMotion.infer(true);
    fx.filterNormals.infer(true);
    if (fx.packedMotion || fx.filterNormals)
        throw std::runtime_error("Ignored explicit false");
    std::cout << size << " fields and calls, " << size * (size - 1) / 2 << " pairs, " << refused
              << " direct exclusions\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
