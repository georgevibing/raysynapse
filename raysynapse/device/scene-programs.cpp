// SPDX-License-Identifier: MIT
#include "passes/scene-programs.hpp"
#include "passes/clusters.hpp"
#include "passes/depth-pyramid.hpp"
#include "passes/hidden-objects.hpp"
#include "transport.hpp"
#include <algorithm>

namespace raysynapse::gpu::passes::programs {
// The build lays the variants of a program over each other in the order of these parts.
Names::Names(const Settings& settings) : of(settings) {
    const auto& q = of.quality;
    light = q.bakedLight ? "baked-" : q.diffuseGrid && q.photometric && !of.traced && !q.indirectSurfaces ? "grid-" : "";
    physical = q.atmosphere ? "atmosphere-" : q.photometric ? "physical-" : "";
    pass = of.traced ? "ray" : q.shadowPages ? detail::pageProgram(q) : "scene";
    camera.air = of.traits.wholeAir ? "" : air(q);
    camera.rays = of.rays && q.shadowPages && !q.directionalRefinement && !of.traced;
    plain = of.traits.shorter && !q.probeEnvironment && !q.indirectSurfaces && light.empty();
}
const char* Names::air(const Quality& q) { return q.weather ? "weather-" : q.openSky ? "sky-" : ""; }
bool Names::plainBeside() const { return plain && of.quality.screenReflections; }
const std::string& Names::host(Surface s) const { return of.quality.shaders.at(std::size_t(s.shader)); }
std::string Names::stem(Surface s) const { return s.shader < 0 ? "" : "material-" + host(s) + "-"; }
std::string Names::vertex(Look look, Surface s, Corners corners, bool moves) const {
    const auto& q = of.quality;
    const auto own = moves ? stem(s) : std::string();
    if (look == Look::sun)
        return own + "light-vs";
    if (look == Look::page || look == Look::marks || look == Look::solidPage)
        return own + (corners != Corners::list ? "cluster-" : look == Look::solidPage && of.traits.positions ? "solid-" : "") + "page-vs";
    const std::string baked = q.bakedLight ? "baked-" : "";
    if (corners != Corners::list)
        return baked + own + "cluster-" + (corners == Corners::clusterLayer && of.traits.layerVertices ? "layer" : "scene") + "-vs";
    if (look == Look::thin)
        return q.bakedLight                ? "baked-physical-thin-vs"
               : q.differentialMotion      ? "physical-thin-motion-vs"
               : q.directionalRefinement   ? "physical-thin-pages-vs"
                                           : "physical-thin-vs";
    if (moves)
        return baked + own + "scene-vs";
    const std::string lit = of.traits.litVertices && q.photometric ? "physical-" : "";
    return q.bakedLight              ? "baked-" + lit + "scene-vs"
           : q.differentialMotion    ? "physical-motion-scene-vs"
           : q.directionalRefinement ? "pages-scene-vs"
                                     : lit + "scene-vs";
}
std::string Names::pixel(Look look, Surface s, Version v) const {
    const auto name = shades(look, s, v);
    return name.empty() ? name : name + "-ps";
}
std::string Names::shades(Look look, Surface s, Version v) const {
    const auto& q = of.quality;
    const auto lobes = s.lobes == Lobes::none ? "" : s.lobes == Lobes::packed ? "lobes-packed-" : "lobes-";
    const std::string scaled = !v.scaled ? "" : blends(look) || look == Look::thin ? "upscale-camera-blend-" : "upscale-camera-";
    switch (look) {
    case Look::depth:
    case Look::solidPage:
        return {};
    case Look::cutDepth:
        return scaled + stem(s) + "cut-depth";
    case Look::sun:
        return (s.lobes != Lobes::none ? "lobes-" : s.shader < 0 ? physical : stem(s)) + "light";
    case Look::page:
    case Look::marks:
        return (s.lobes != Lobes::none ? "lobes-" : stem(s)) + "page";
    case Look::record:
    case Look::recordBehind:
        return detail::CameraVariant{camera.air}.name(stem(s) + "surface");
    case Look::joint:
        return detail::CameraVariant{camera.air, false, light}.name(physical + "joint");
    default:
        break;
    }
    const bool less = v.plain || (plain && !q.screenReflections && s.shader >= 0 && s.lobes == Lobes::none);
    const auto name = [&](const std::string& last) {
        const detail::CameraVariant own{camera.air, camera.rays, less ? std::string_view("plain-") : light};
        return scaled + (v.points && of.traits.points == Points::file ? "points-" + own.name(last) : own.name(last, v.bare));
    };
    if (look == Look::skin)
        return name(std::string(lobes) + "scatter-" + pass);
    if (s.lobes != Lobes::none) // One program with and without ambient occlusion.
        return name(stem(s) + lobes + pass);
    if (s.shader >= 0) // Layered terrain receives no ambient occlusion, but occludes other surfaces through its depth.
        return name(stem(s) + (q.ambientOcclusion && host(s) != terrainLayersShader ? "occlusion-" : "") + pass);
    const bool cut = look == Look::cutSamples || look == Look::cutLayers;
    return name(physical + (cut ? "coverage-" : q.differentialMotion ? "motion-" : "") + (q.indirectSurfaces ? "indirect-" : "") +
                (q.ambientOcclusion ? "occlusion-" : "") + pass);
}

State state(const Settings& of, Look look, Surface s, Version v) {
    const auto& q = of.quality;
    State made;
    const auto two = [&](Target first = {}, Target second = {}) { made.colours = {first, second}, made.targets = 2; };
    made.numbers = made.baked = v.corners == Corners::list;
    made.baked = made.baked && q.bakedLight;
    made.samples = q.sceneSamples;
    made.reversed = q.reversedDepth;
    switch (look) {
    case Look::sun:
        made.numbers = made.baked = made.reversed = false;
        made.samples = 1;
        two();
        return made;
    case Look::page:
    case Look::solidPage:
    case Look::marks:
        made.numbers = made.baked = false;
        // Vulkan skips equal depths, with the same resulting map. Use one setting once both are measured.
        made.reversed = true;
        made.marks = look == Look::marks;
        made.samples = made.marks ? q.outlineSamples : 1;
        return made;
    case Look::depth:
    case Look::cutDepth:
        if (of.traits.inside)
            two({.writes = Channels::none}, {.writes = Channels::none});
        return made;
    case Look::layers:
    case Look::cutLayers:
        made.test = Test::always, made.writesDepth = false;
        made.each = look == Look::cutLayers;
        // A layer writes no motion, so its second target can use the blend state of the first where all
        // targets must match.
        two({.blend = Blend::count, .writes = Channels::red},
            of.traits.splitBlend ? Target{.blend = Blend::count, .writes = Channels::red} : Target{.writes = Channels::none});
        return made;
    case Look::skin:
        made.colours = {Target{}, Target{}, Target{}, Target{.colour = Colour::surface}}, made.targets = 4;
        return made;
    case Look::thin: {
        // The part of a pixel that a strip covers also belongs to its motion, for a history of that pixel.
        const bool history = q.sceneSamples == 1 && (q.temporalScale != TemporalScale::off || q.upscale);
        made.widths = true;
        two({.blend = Blend::over}, {.blend = history ? Blend::bands : Blend::off});
        break;
    }
    case Look::blended:
    case Look::emitter:
    case Look::coverage: {
        // Source-over order holds on each sample. With Quality::separateCoverage two programs share the samples.
        const bool halves = q.separateCoverage && s == Surface{} && look != Look::emitter;
        made.writesDepth = false;
        made.emits = q.photometric;
        if (halves)
            made.mask = look == Look::coverage ? 0xau : 0x5u;
        two({.blend = Blend::over}, halves || look == Look::emitter ? Target{.blend = Blend::forget} : Target{.writes = Channels::none});
        if (of.traits.splitBlend)
            made.colours = {made.colours[look == Look::emitter ? 1 : 0]}, made.targets = 1;
        break;
    }
    case Look::behind:
    case Look::recordBehind:
        made.writesDepth = false;
        if (of.traits.matches && s != Surface{})
            made.test = Test::same;
        [[fallthrough]];
    default:
        made.each = look == Look::cutSamples;
        two();
    }
    if (v.scaled && (Names::blends(look) || look == Look::thin)) {
        // The motion and depth of the opaque surface behind are kept, also behind an emitter. The mask stores the
        // coverage.
        made.colours[1].writes = Channels::none;
        made.colours[2] = {Colour::mask, Blend::most, Channels::redGreen};
        made.targets = 3;
    }
    return made;
}

unsigned parts(const Quality& q, Version v) {
    auto held = unsigned(detail::PART_ALL) | detail::wholeAir(q.openSky, q.weather);
    if (v.points)
        held &= ~unsigned(detail::PART_PROBES);
    if (v.corners == Corners::clusterLayer)
        held |= detail::PART_CLUSTERS;
    return held;
}

namespace {
// Traits of a host shader, from its staged files. `staged(name)` takes a program name, or a marker file with its
// extension.
struct Host {
    bool moves = false;    // Has vertex programs of its own.
    bool clusters = false; // Also has every vertex program that reads clusters.
    bool lobes = false;    // Keeps the lobes of its materials.
    bool cuts = false;     // Has its own depth program, because it discards.
    bool holes = false;    // Discards by itself, so its own depth program applies to every material.
    bool depth = false;    // Supports a depth prepass: with its own program, or with the stock one if it never discards.
};
} // namespace

std::vector<Program> list(const Settings& of, const std::function<bool(const std::string& name)>& staged) {
    const auto& q = of.quality;
    const Names names(of);
    std::vector<Program> all;
    std::vector<Host> hosts;
    const bool pages = q.shadowPages != 0, casts = pages || q.weather; // The weather shelter map is drawn like a shadow page.
    const bool upscales = q.photometric && q.upscale && q.sceneSamples == 1;
    const auto add = [&](Look look, Surface s, Version v = {}) {
        const bool moves = s.shader >= 0 && hosts[std::size_t(s.shader)].moves;
        const auto one = [&](Version version) {
            const bool shadow = look == Look::sun || look == Look::page || look == Look::solidPage || look == Look::marks;
            const auto seen = look == Look::depth && s.shader >= 0 && hosts[std::size_t(s.shader)].holes ? Look::cutDepth : look;
            all.push_back({look, s, version, names.vertex(look, s, version.corners, moves), names.pixel(seen, s, version), state(of, look, s, version),
                           shadow ? 0u : parts(q, version)});
        };
        const auto both = [&](Version version) {
            one(version);
            const bool biased = look == Look::cutDepth || look == Look::whole || look == Look::behind || look == Look::cutSamples || look == Look::skin ||
                                (look == Look::thin && of.traits.thinScaled) || Names::blends(look);
            if (upscales && biased)
                version.scaled = true, one(version);
        };
        both(v);
        const bool gathers = !Names::blends(look) && look != Look::sun && look != Look::thin && look != Look::layers && look != Look::cutLayers &&
                             look != Look::marks && !(look == Look::solidPage && of.traits.positions);
        if (!of.clusters || !gathers || (moves && !hosts[std::size_t(s.shader)].clusters))
            return;
        v.corners = Corners::clusters;
        both(v);
        if (look != Look::page && look != Look::depth && look != Look::cutDepth)
            v.corners = Corners::clusterLayer, both(v);
    };
    // The reflection capture programs of a surface, and their shorter variants, where they are
    // staged.
    const auto records = [&](Surface s, bool after) {
        if (of.traits.shorter && q.screenReflections && staged(names.pixel(Look::record, s, {}))) {
            if (after)
                add(Look::recordBehind, s);
            add(Look::record, s);
        }
    };
    const bool lean = of.traits.points == Points::parts && pages && q.diffuseGrid && !q.differentialMotion;
    const bool emitters = q.photometric && (!q.separateCoverage || of.traits.splitBlend);
    const auto camera = [&](Surface s, bool after, const Host& host = {}) {
        add(Look::whole, s);
        if (lean)
            add(Look::whole, s, {.points = true});
        if (of.depth || !of.traits.setsDepth) { // Otherwise its whole program writes the depth.
            if (host.depth)
                add(Look::depth, s);
            if (host.cuts)
                add(Look::cutDepth, s);
        }
        if (after && !of.traits.setsDepth)
            add(Look::behind, s);
        add(Look::blended, s);
        if (emitters && (s.lobes == Lobes::none || of.traits.lobedEmitters))
            add(Look::emitter, s);
        if (q.layerInspection)
            add(Look::layers, s);
    };

    const Surface stock{};
    bool points = false;
    if (!of.traced)
        add(Look::sun, stock);
    add(Look::whole, stock);
    if (lean)
        add(Look::whole, stock, {.points = true});
    if (of.depth) {
        add(Look::depth, stock);
        // A cut-out that is drawn once, or with samples of its own, writes its depth as it draws.
        if (of.traits.cutsOnce ? q.sceneSamples == 1 : !of.traits.setsDepth || !q.sampleCutouts)
            add(Look::cutDepth, stock);
        if (!of.traits.setsDepth)
            add(Look::behind, stock);
        if (of.traits.shorter && staged(names.pixel(Look::whole, stock, {.bare = true}))) {
            add(Look::whole, stock, {.bare = true});
            add(Look::behind, stock, {.bare = true});
            constexpr Version only{.points = true, .bare = true};
            if (of.traits.points == Points::file && !q.upscale && q.sceneSamples == 1 && staged(names.pixel(Look::behind, stock, only)))
                points = true, add(Look::behind, stock, only);
        }
        records(stock, true);
    }
    if (of.thin)
        add(Look::thin, stock);
    if (q.layerInspection)
        add(Look::layers, stock);
    if (q.jointFiltering)
        add(Look::joint, stock);
    if (q.sampleCutouts) {
        add(Look::cutSamples, stock);
        if (q.layerInspection)
            add(Look::cutLayers, stock);
    }
    if (q.separateCoverage)
        add(Look::coverage, stock);
    add(Look::blended, stock);
    if (emitters)
        add(Look::emitter, stock);
    if (casts)
        add(Look::page, stock);
    if (casts && of.traits.solidPages && (!of.traits.positions || (points && staged(names.vertex(Look::solidPage, stock, Corners::list, false)))))
        add(Look::solidPage, stock);
    if (of.marks)
        add(Look::marks, stock);

    for (int i = 0; i < int(q.shaders.size()); ++i) {
        const Surface own{i};
        const auto stem = names.stem(own);
        hosts.push_back({.moves = staged(stem + "scene-vs"),
                         .clusters = detail::movesClusters(names.host(own), q.bakedLight, of.traits.layerVertices, staged),
                         .lobes = q.lobes && staged(stem + "lobes-scene-ps"),
                         .cuts = staged(names.pixel(Look::cutDepth, own, {})),
                         .holes = of.traits.holes && !staged(stem + "solid.txt")});
        auto& host = hosts.back();
        // Layered terrain without its own depth program has no prepass.
        host.depth = host.cuts || (of.depth && names.host(own) != terrainLayersShader && staged(stem + "solid.txt"));
        add(Look::sun, own);
        camera(own, host.depth, host);
        if (names.plainBeside()) {
            add(Look::whole, own, {.plain = true});
            add(Look::blended, own, {.plain = true});
            if (host.depth)
                add(Look::behind, own, {.plain = true});
        }
        if (pages)
            records(own, host.depth);
        if (casts)
            add(Look::page, own);
        if (of.marks)
            add(Look::marks, own);
    }
    if (q.lobes) {
        const auto lobed = [&](int shader) {
            if (of.traits.packs)
                camera({shader, Lobes::packed}, true);
            camera({shader, Lobes::separate}, true);
        };
        // The sun map and shadow pages of a transmissive surface attenuate its shadow.
        const Surface own{-1, Lobes::separate};
        add(Look::sun, own);
        if (casts)
            add(Look::page, own);
        lobed(-1);
        for (int i = 0; i < int(hosts.size()); ++i)
            if (hosts[std::size_t(i)].lobes)
                lobed(i);
        if (q.scatterBlur)
            add(Look::skin, {-1, of.traits.packs ? Lobes::packed : Lobes::separate});
    }
    return all;
}

namespace {
std::vector<std::string> pyramidFiles() {
    std::vector<std::string> all(visibility::coverPrograms.begin(), visibility::coverPrograms.end()); // The host can change the sample count later.
    all.emplace_back(visibility::reduceProgram);
    return all;
}
} // namespace

std::vector<std::string> clusterFiles(const Settings& of) {
    auto all = pyramidFiles();
    for (const auto& program : selection::clusterPrograms)
        all.emplace_back(program.file);
    const Names names(of);
    all.push_back(names.vertex(Look::page, {}, Corners::clusters, false));
    all.push_back(names.vertex(Look::whole, {}, Corners::clusters, false));
    if (of.traits.layerVertices)
        all.push_back(names.vertex(Look::whole, {}, Corners::clusterLayer, false));
    return all;
}
const char* missingClusterFile(const Settings& of, const std::function<bool(const std::string&)>& staged) {
    for (const auto& file : clusterFiles(of))
        if (!staged(file))
            return file.starts_with("baked-") ? "Its shaders for Quality::bakedLight are not staged. Call raysynapse_stage_baked_light after raysynapse_stage_virtual_geometry"
                                              : "Its shaders are not staged. Call raysynapse_stage_virtual_geometry";
    return nullptr;
}

std::vector<std::string> cullingFiles() {
    auto all = pyramidFiles();
    all.insert(all.end(), visibility::hiddenPrograms.begin(), visibility::hiddenPrograms.end());
    return all;
}
const char* missingCullingFile(const std::function<bool(const std::string&)>& staged) {
    return std::ranges::all_of(cullingFiles(), staged) ? nullptr : "Its shaders are not staged. Call raysynapse_stage_occlusion_culling";
}
} // namespace raysynapse::gpu::passes::programs
