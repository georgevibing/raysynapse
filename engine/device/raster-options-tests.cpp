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
    for (auto [option, needed, reason] : requirements) {
        RasterOptions request;
        request[option] = true;
        try {
            request.checkRequirements();
            throw std::runtime_error("Missed required setting");
        } catch (const std::invalid_argument& error) {
            const std::string_view text = error.what();
            // Joint filtering has two prerequisites. Check each independently below.
            if (!text.contains(optionNames[unsigned(option)]))
                throw;
        }
        // A runtime switch can require a reserved pass which itself requires
        // a particular camera. Enable the full chain before removing one link.
        for (unsigned depth = 0; depth < size; ++depth) {
            bool changed = false;
            for (auto r : requirements)
                if (request[r.option] && !request[r.needed])
                    changed = request[r.needed] = true;
            if (!changed)
                break;
        }
        request.checkRequirements();
        request[needed] = false;
        try {
            request.checkRequirements();
            throw std::runtime_error("Accepted a missing prerequisite");
        } catch (const std::invalid_argument& error) {
            const std::string_view text = error.what();
            if (!text.contains(optionNames[unsigned(needed)]) || !text.contains(reason))
                throw;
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
    q.fogTile = 8;
    for (auto scale : {TemporalScale::off, TemporalScale::native, TemporalScale::percent67, TemporalScale::percent50}) {
        q.temporalScale = scale;
        rasterOptions(q).check();
    }
    Effects fx;
    if (q.diffuseGrid || fx.diffuseLight != DiffuseLight::off || fx.diffuseSamples != 8)
        throw std::runtime_error("Scene lighting must be opt-in");
    fx.diffuseLight = DiffuseLight::automatic;
    for (unsigned scenario = 0; scenario < 3; ++scenario) {
        Quality request;
        request.diffuseGrid = true;
        request.photometric = scenario != 0;
        request.indirectSurfaces = scenario == 1;
        if (scenario == 2)
            request.tracing = Tracing::automatic;
        try {
            frameOptions(rasterOptions(request), fx, false).check();
            throw std::runtime_error("Accepted incompatible scene lighting");
        } catch (const std::invalid_argument& error) {
            if (!std::string_view(error.what()).contains("Quality::diffuseGrid"))
                throw;
        }
    }
    for (auto mode : {DiffuseLight::low, DiffuseLight::shared, DiffuseLight::automatic}) {
        fx.diffuseLight = mode;
        frameOptions(rasterOptions({.photometric = true, .diffuseGrid = true}), fx, false).check();
    }
    fx.diffuseLight = DiffuseLight::off;
    fx.exposure.mode = ExposureMode::automatic;
    try {
        frameOptions(rasterOptions({}), fx, false).check();
        throw std::runtime_error("Unreserved automatic exposure");
    } catch (const std::invalid_argument&) {}
    frameOptions(rasterOptions({.photometric = true, .outputPass = true}), fx, false).check();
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
              << " direct exclusions, " << std::size(requirements) << " requirements\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
