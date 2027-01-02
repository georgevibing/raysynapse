// SPDX-License-Identifier: MIT
#include "raster-options.hpp"
#include "../render/atmosphere.hpp"
#include <iostream>
#include <limits>
#include <tuple>

using namespace raysynapse::gpu;
using namespace raysynapse::gpu::detail;

static void checkProgrammableOptions() {
    const ResolveProgram program{};
    const auto pixels = rasterOptions({.photometric = true, .resolve = &program});
    const auto grid = rasterOptions({.photometric = true, .field = {1, 16}});
    const auto graph = rasterOptions({.photometric = true, .field = {1, 16, true}});
    Effects fx;
    fx.resolve.enabled = true;
    frameOptions(pixels, fx, false).check();
    const auto refuse = [](const RasterOptions& options, std::string_view expected) {
        try {
            options.check();
            throw std::runtime_error("Accepted incompatible programmable shading");
        } catch (const std::invalid_argument& error) {
            if (!std::string_view(error.what()).contains(expected))
                throw;
        }
    };
    for (auto options : {grid, graph, pixels}) {
        frameOptions(options, {}, false).check();
        if (options[Option::Quality_field])
            refuse(frameOptions(options, fx, false), "Quality::resolve");
        for (auto other : {Option::Quality_outputPass, Option::Quality_alternateRaster, Option::Quality_temporalScale,
                           Option::Quality_tracing, Option::Quality_atmosphere, Option::Pipeline_setTargets}) {
            auto incompatible = options;
            incompatible[other] = true;
            refuse(incompatible, optionNames[unsigned(other)]);
        }
        options[Option::Quality_photometric] = false;
        refuse(options, "Quality::photometric");
    }
    refuse(rasterOptions({.photometric = true, .resolve = &program, .field = {1, 1}}), "Quality::field");
    refuse(frameOptions(rasterOptions({.photometric = true}), fx, false), "Effects::resolve");
}

// Passes that copy the scene, glass or a host shader that reads the scene behind its surface, have no binding for the
// copy beside the image of an atmosphere: see cameraTable in passes/scene-table.hpp. Every backend relies on this
// refusal.
static void checkCopiesInAtmosphere() {
    const raysynapse::render::atmosphere::Atlas air;
    Quality copies[2]{{.photometric = true}, {.photometric = true}};
    copies[0].lobes = true;
    copies[1].shaders = {"behind"};
    for (auto& quality : copies) {
        rasterOptions(quality).check();
        quality.atmosphere = &air;
        try {
            rasterOptions(quality).check();
        } catch (const std::invalid_argument& error) {
            const std::string_view message = error.what();
            if (message.contains("Quality::atmosphere") && message.contains(quality.lobes ? "Quality::lobes" : "Quality::shaders"))
                continue;
            throw;
        }
        throw std::runtime_error("Accepted a copy of the scene in an atmosphere");
    }
}

// Pipeline::editable answers from the table that refuses the edit.
static void checkWhatTakesAnEdit() {
    const auto edit = Option::Pipeline_edit;
    const auto takes = rasterOptions({.photometric = true}), maps = rasterOptions({.photometric = true, .materialMaps = true}),
               bend = rasterOptions({.computeBend = true, .photometric = true});
    takes.call(edit);
    if (!takes.takes(edit) || maps.takes(edit) || bend.takes(edit))
        throw std::runtime_error("The table takes an edit that it refuses, or the other way round");
}

int main() try {
    checkProgrammableOptions();
    checkCopiesInAtmosphere();
    checkWhatTakesAnEdit();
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
    // The wide maps take two more pages.
    q.shadowPages = 0;
    q.sunReach = 300;
    resolveCascades(q);
    if (q.shadowPages != 5)
        throw std::runtime_error("Failed to add the pages of the wide sun maps");
    for (const auto& [pages, distance, reach] : {std::tuple(4u, 35.f, 300.f), std::tuple(5u, 35.f, 35.f), std::tuple(5u, 35.f, -1.f),
                                                 std::tuple(5u, 35.f, std::numeric_limits<float>::infinity()), std::tuple(5u, 0.f, 300.f)}) {
        Quality bad = q;
        bad.shadowPages = pages, bad.sunDistance = distance, bad.sunReach = reach;
        try {
            resolveCascades(bad);
        } catch (const std::invalid_argument&) {
            continue;
        }
        throw std::runtime_error("Accepted wide sun maps without their pages, their cascades or their metres");
    }
    q.sunReach = 0;
    q.shadowPages = 3;
    q.ambientOcclusion = q.screenReflections = true;
    q.fogTile = 8;
    for (auto scale : {TemporalScale::off, TemporalScale::native, TemporalScale::percent67, TemporalScale::percent50}) {
        q.temporalScale = scale;
        rasterOptions(q).check();
    }
    Effects fx;
    if (q.diffuseGrid || q.diffuseTextureMips || fx.diffuseLight != DiffuseLight::off || fx.diffuseSamples != 8 ||
        fx.probeTracing != ProbeTracing::software)
        throw std::runtime_error("Scene lighting must be opt-in");
    Quality textured;
    textured.photometric = true;
    textured.diffuseTextureMips = true;
    try {
        rasterOptions(textured).check();
        throw std::runtime_error("Accepted textured bounce without a grid");
    } catch (const std::invalid_argument& error) {
        if (!std::string_view(error.what()).contains("Quality::diffuseTextureMips"))
            throw;
    }
    textured.diffuseGrid = true;
    rasterOptions(textured).check();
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
    for (auto mode : {DiffuseLight::low, DiffuseLight::shared, DiffuseLight::automatic, DiffuseLight::probes}) {
        fx.diffuseLight = mode;
        for (auto points : {LightPoints::automatic, LightPoints::everyPixel}) {
            fx.lightPoints = points;
            frameOptions(rasterOptions({.photometric = true, .diffuseGrid = true}), fx, false).check();
        }
    }
    fx.probeTracing = ProbeTracing::preferHardware;
    frameOptions(rasterOptions({.photometric = true, .diffuseGrid = true}), fx, false).check();
    fx.lightPoints = LightPoints::automatic;
    fx.diffuseLight = DiffuseLight::off;
    frameOptions(rasterOptions({}), fx, false).check();
    fx.probeTracing = ProbeTracing::software;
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
