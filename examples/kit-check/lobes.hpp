// SPDX-License-Identifier: MIT
// Material lobes on hardware (Quality::lobes). A sphere row with one lobe per sphere under one
// sun and a constant ambient, a white furnace in a uniform environment and a glass slab over a
// checker. Each frame has a CPU reference from raysynapse/render/lobes.hpp. check.mjs --lobes
// compares them. Included by main.cpp.
#pragma once
#include <raysynapse/device/device.hpp>
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/render/lobes.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>

#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <optional>
#include <tuple>
#include <string>
#include <vector>

namespace lobecheck {
using namespace raysynapse;
namespace fs = std::filesystem;
constexpr unsigned W = 960, H = 540;

enum class Setup {
    row,
    row4,
    rowPages,
    rowTarget,
    rowOutput,
    rowOff,
    rowBlend,
    rowCutout,
    rowCascades,
    rowMaps,
    rowMapsSwapped,
    rowMapsFlipped,
    rowExposureDim,
    rowExposureBright,
    rowHdr,
    rowResized,
    furnace,
    slab,
    slab4,
    globe,
    globeResized,
    shadow,
    shadowPages,
    shadowCascades,
    shadowOff,
    hostPlain,
    hostStock,
    hostBare,
    hostFlat
};
struct Step {
    const char* name;
    Setup setup;
};
constexpr std::array steps{Step{"row", Setup::row},
                           Step{"row-4x", Setup::row4},
                           Step{"row-pages", Setup::rowPages},
                           Step{"row-target", Setup::rowTarget},
                           Step{"row-output", Setup::rowOutput},
                           Step{"row-off", Setup::rowOff},
                           Step{"row-blend", Setup::rowBlend},
                           Step{"row-cutout", Setup::rowCutout},
                           Step{"row-cascades", Setup::rowCascades},
                           Step{"row-maps", Setup::rowMaps},
                           Step{"row-maps-swapped", Setup::rowMapsSwapped},
                           Step{"row-maps-flipped", Setup::rowMapsFlipped},
                           Step{"row-exposure-dim", Setup::rowExposureDim},
                           Step{"row-exposure-bright", Setup::rowExposureBright},
                           Step{"row-hdr", Setup::rowHdr},
                           Step{"row-resized", Setup::rowResized},
                           Step{"furnace", Setup::furnace},
                           Step{"slab", Setup::slab},
                           Step{"slab-4x", Setup::slab4},
                           Step{"globe", Setup::globe},
                           Step{"globe-resized", Setup::globeResized},
                           Step{"shadow", Setup::shadow},
                           Step{"shadow-pages", Setup::shadowPages},
                           Step{"shadow-cascades", Setup::shadowCascades},
                           Step{"shadow-off", Setup::shadowOff},
                           Step{"host-plain", Setup::hostPlain},
                           Step{"host-stock", Setup::hostStock},
                           Step{"host-bare", Setup::hostBare},
                           Step{"host-flat", Setup::hostFlat}};
inline bool isGlobe(Setup s) { return s == Setup::globe || s == Setup::globeResized; }
inline bool isSlab(Setup s) { return s == Setup::slab || s == Setup::slab4 || isGlobe(s); }
// Globe resized: the pipeline is made at two thirds of the view and draws a frame, then grows
// to full size, so the scene copy grows behind the glass. Compared with the globe reference.
constexpr unsigned smallW = W * 2 / 3, smallH = H * 2 / 3;
// The yard: shadows of lobed casters on a lit floor, a moving host shader and a glass pane.
inline bool isYard(Setup s) { return s >= Setup::shadow; }
inline bool isRow(Setup s) { return s != Setup::furnace && !isSlab(s) && !isYard(s); }
// Lobes on in every step but these.
inline bool lobesOn(Setup s) { return s != Setup::rowOff && s != Setup::shadowOff; }
// Row blending: every ball at this opacity. Row cutout: even balls below the cutoff.
constexpr float blendAlpha = .6f, cutAlpha = .3f, cutoff = .5f;
inline bool cutAway(Setup s, std::size_t ball) { return s == Setup::rowCutout && ball % 2 == 0; }

// Row exposure: automatic exposure held at this gain by equal limits. The first frame is a cut,
// which jumps to it, and stores the scene at Lighting::exposure = 1 / gain, so the pre-exposure
// the scene copy holds differs from the displayed gain. Every other step shows gain 1.
inline bool isExposure(Setup s) { return s == Setup::rowExposureDim || s == Setup::rowExposureBright; }
inline double exposureGain(Setup s) {
    return s == Setup::rowExposureDim ? .5 : s == Setup::rowExposureBright ? 2 : 1;
}
// Row HDR: HDR output with headroom 1 (peak = paper white), which shows the SDR picture.
// Row resized: the first frame at two thirds of the view, then full size, HDR on and off, and
// the captured frame in SDR, with the bloom pyramid reserved and drawing until that frame. Both
// compare with the row reference.
inline bool usesOutput(Setup s) { return s == Setup::rowOutput || isExposure(s) || s == Setup::rowHdr || s == Setup::rowResized; }

// Row maps: one 1 x 8 texture per MaterialLobes map, band A in the top half of the sphere's V
// and band B in the bottom half. The controls bind the transmission and specular maps and the
// sheen and specular colour maps the wrong way round, or a direction map with green flipped
// (the other handedness).
inline bool withMaps(Setup s) { return s == Setup::rowMaps || s == Setup::rowMapsSwapped || s == Setup::rowMapsFlipped; }
struct LobeMap {
    render::Format format;
    std::array<std::array<std::uint8_t, 4>, 2> bands;
};
constexpr std::array lobeMaps{
    LobeMap{render::Format::rgba8, {{{255, 0, 0, 255}, {102, 0, 0, 255}}}},       // transmission, red
    LobeMap{render::Format::srgb8, {{{255, 200, 150, 255}, {200, 120, 60, 255}}}}, // sheen colour
    LobeMap{render::Format::rgba8, {{{0, 0, 0, 255}, {0, 0, 0, 64}}}},            // sheen roughness, alpha
    LobeMap{render::Format::rgba8, {{{255, 128, 255, 255}, {191, 238, 200, 255}}}}, // direction, strength
    LobeMap{render::Format::rgba8, {{{0, 0, 0, 255}, {0, 0, 0, 128}}}},           // specular, alpha
    LobeMap{render::Format::srgb8, {{{150, 220, 255, 255}, {120, 200, 255, 255}}}}}; // specular colour
// The maps each row ball uses, in MaterialLobes::maps() order.
inline bool usesMap(std::size_t ball, std::size_t map) {
    constexpr std::array<std::array<bool, 6>, 7> uses{{{},
                                                        {false, true, true, false, false, false},
                                                        {false, false, false, true, false, false},
                                                        {false, false, false, false, true, true},
                                                        {true, false, false, false, false, false},
                                                        {},
                                                        {true, true, true, true, true, true}}};
    return uses[ball][map];
}
inline double srgbDecode(double c) { return c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4); }
// The linear texels a ball's pixel at sphere V samples, neutral where it uses no map. The coat
// maps have their own check (lobe-coat.hpp).
inline std::array<glm::vec4, render::MaterialLobes::mapCount> mapTexels(std::size_t ball, double v) {
    std::array<glm::vec4, render::MaterialLobes::mapCount> out;
    out.fill(glm::vec4(1));
    for (std::size_t i = 0; i < 6; ++i) {
        if (!usesMap(ball, i)) {
            out[i] = i == 3 ? glm::vec4(1, .5f, 1, 1) : glm::vec4(1);
            continue;
        }
        const auto& t = lobeMaps[i].bands[v < .5 ? 0 : 1];
        for (int k = 0; k < 4; ++k) {
            const double c = t[k] / 255.0;
            out[i][k] = float(k < 3 && lobeMaps[i].format == render::Format::srgb8 ? srgbDecode(c) : c);
        }
    }
    return out;
}
// Masked out: V within this of a band edge, where the bilinear lookup blends two bands.
constexpr double bandMargin = .07;

// Yard casters: their shadow is render::lobes::shadowStrength(transmission, metal): opaque and
// cloth full (strength 1), glass none (0), and the two sides of the 0.5 threshold, partial
// (0.45, none) and metal glass (0.55, full).
// The glass is a thick sphere: its view of the floor shows the bounded screen offset.
struct Caster {
    const char* name;
    float transmission, metal, thickness;
    glm::vec3 sheen;
};
constexpr std::array casters{Caster{"opaque", 0, 0, 0, {0, 0, 0}}, Caster{"glass", 1, 0, .8f, {0, 0, 0}},
                             Caster{"partial", .55f, 0, 0, {0, 0, 0}}, Caster{"metal glass", 1, .55f, 0, {0, 0, 0}},
                             Caster{"cloth", 0, 0, 0, {.8f, .8f, .8f}}};
constexpr glm::vec3 yardCentre{0, 20, 0};
constexpr float yardHeight = .9f, yardSpacing = 1.6f;
inline glm::vec3 casterCentre(std::size_t i) {
    return yardCentre + glm::vec3(-4 + yardSpacing * float(i), yardHeight, 0);
}
// The wave ball (host shader "wave" with lobes) and the pane in front of it.
inline const glm::vec3 waveCentre = yardCentre + glm::vec3(4.6f, .9f, 1.6f);
constexpr glm::vec4 waveParameters{.12f, 9, 0, 0}; // Height, radians per unit, per second, phase.
inline const glm::vec3 paneCentre = waveCentre - glm::vec3(0, 0, .9f);

struct Ball {
    const char* name;
    glm::vec3 base;
    float roughness, metal;
    render::MaterialLobes lobes;
};
// One sphere per lobe, then all of them on one material.
inline std::vector<Ball> balls(bool white) {
    std::vector<Ball> out;
    const auto colour = [&](glm::vec3 c) { return white ? glm::vec3(1) : c; };
    out.push_back({"stock", colour({.8f, .3f, .2f}), .45f, 0, {}});
    render::MaterialLobes sheen;
    sheen.sheenColour = {.9f, .7f, .8f};
    sheen.sheenRoughness = .5f;
    out.push_back({"sheen", colour({.1f, .15f, .4f}), .8f, 0, sheen});
    render::MaterialLobes brushed;
    brushed.anisotropy = .8f;
    brushed.anisotropyRotation = .4f;
    out.push_back({"anisotropy", colour({.9f, .9f, .92f}), .35f, white ? 0.f : 1.f, brushed});
    render::MaterialLobes specular;
    specular.ior = 2.4f;
    specular.specular = .9f;
    specular.specularColour = {1, .6f, .3f};
    out.push_back({"specular", colour({.05f, .05f, .05f}), .3f, 0, specular});
    render::MaterialLobes thin;
    thin.transmission = 1;
    out.push_back({"thin", colour({.9f, 1, .9f}), .05f, 0, thin});
    render::MaterialLobes volume;
    volume.transmission = 1;
    volume.ior = 1.45f;
    volume.thickness = .3f;
    volume.attenuationColour = {.9f, .5f, .3f};
    volume.attenuationDistance = .5f;
    out.push_back({"volume", colour({1, 1, 1}), .2f, 0, volume});
    render::MaterialLobes all = volume;
    all.transmission = .5f;
    all.ior = 1.6f;
    all.thickness = .2f;
    all.sheenColour = {.5f, .6f, .7f};
    all.sheenRoughness = .3f;
    all.specular = .8f;
    all.specularColour = {.9f, 1, .8f};
    all.anisotropy = .5f;
    out.push_back({"all", colour({.7f, .8f, .6f}), .4f, 0, all});
    return out;
}
constexpr float radius = .5f, spacing = 1.15f;
inline glm::vec3 centre(std::size_t i) { return {-3.45f + spacing * float(i), 0, 0}; }

struct Image {
    std::vector<std::uint8_t> rgb = std::vector<std::uint8_t>(W * H * 3, 0);
    void set(unsigned x, unsigned y, glm::vec3 c) {
        for (int k = 0; k < 3; ++k)
            rgb[(y * W + x) * 3 + k] = std::uint8_t(std::lround(std::clamp(c[k], 0.f, 1.f) * 255));
    }
    void write(const fs::path& path) const {
        std::ofstream out(path, std::ios::binary);
        out << "P6\n" << W << ' ' << H << "\n255\n";
        out.write(reinterpret_cast<const char*>(rgb.data()), std::streamsize(rgb.size()));
    }
};
inline double srgb(double x) { return x <= .0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - .055; }
inline glm::vec3 display(glm::dvec3 hdr) {
    glm::dvec3 c = glm::max(hdr, glm::dvec3(0));
    c /= 1. + c;
    return glm::vec3(srgb(c.x), srgb(c.y), srgb(c.z));
}

struct Check {
    fs::path root;
    bool debug = false;
    render::Scene scene;
    std::vector<Ball> row, white;
    std::size_t firstBall = 0, slabNode = 0, toonNode = 0, controlNode = 0;
    std::size_t firstYard = 0, yardEnd = 0, waveNode = 0, paneNode = 0, globeNode = 0;
    // A thick glass sphere on the checker. Near its rim the volume path reaches five
    // thicknesses, so the bounded screen offset decides what it shows.
    static constexpr glm::vec3 globeCentre{-.6f, -10 + radius, .2f};
    static constexpr float globeThickness = .8f;
    // An unlit post in front of the globe: lookups that land on it keep the unrefracted pixel.
    static constexpr glm::vec3 postCentre{-.5f, -9.6f, .85f}, postHalf{.05f, .4f, .05f}, postColour{.7f, .1f, .1f};
    std::size_t postNode = 0;
    std::unique_ptr<materials::Environment> environment;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::optional<Setup> current;
    std::string refusals;

    // Row lighting. No shadow reaches a neighbour: the sun stands high in front.
    static constexpr glm::vec3 sunDirection{.25f, .7f, .65f}, sunRadiance{2.5f}, ambient{.25f};
    static constexpr glm::vec3 clear{.18f, .2f, .25f}, furnaceRadiance{1};
    static constexpr float furnaceExposure = .5f, control = .15f;
    static constexpr glm::vec3 controlCentre{0, 1.3f, 0};
    // The slab: 2 x 2 m, 0.3 m thick, on a checker of 0.25 m squares.
    static constexpr float slabThickness = .3f, square = .25f;
    static constexpr glm::vec3 lightSquare{.9f, .85f, .8f}, darkSquare{.06f, .07f, .09f};
    static render::MaterialLobes slabLobes() {
        render::MaterialLobes l;
        l.transmission = 1;
        l.ior = 1.5f;
        l.thickness = slabThickness;
        l.attenuationColour = {.6f, .8f, 1};
        l.attenuationDistance = .5f;
        return l;
    }

    Check(const fs::path& directory, bool debugLayer) : root(directory), debug(debugLayer) {
        row = balls(false);
        white = balls(true);
        render::MeshBuilder b;
        const auto sphere = b.geometry(render::sphere(radius, 192, 96));
        for (std::size_t i = 0; i < row.size(); ++i) {
            const auto& ball = row[i];
            render::Material m{.name = ball.name, .base = {ball.base, 1}, .roughness = ball.roughness,
                               .metallic = ball.metal};
            m.lobes = ball.lobes;
            const auto node = b.mesh(sphere, b.material(m), glm::translate(glm::mat4(1), centre(i))).index();
            if (i == 0)
                firstBall = node;
        }
        // A host surface shader in the same view, above the row. Not compared.
        toonNode = b.mesh(b.geometry(render::box(.4f, .4f, .4f)),
                          b.material({.name = "Toon", .base = {.2f, .7f, .3f, 1}, .roughness = .5f, .shader = 0}),
                          glm::translate(glm::mat4(1), glm::vec3(0, 1.3f, 0)))
                       .index();
        // The furnace's negative control: a white sphere that also glows, so it gains energy.
        controlNode = b.mesh(sphere, b.material({.name = "Control", .base = {1, 1, 1, 1}, .emissive = glm::vec3(control),
                                                 .roughness = .5f}),
                             glm::translate(glm::mat4(1), controlCentre))
                          .index();
        // The checker: unlit squares, and the slab resting on it.
        const auto quad = b.geometry(render::plane(square, square));
        const auto light = b.material({.name = "Light square", .base = {lightSquare, 1}, .unlit = true});
        const auto dark = b.material({.name = "Dark square", .base = {darkSquare, 1}, .unlit = true});
        for (int i = 0; i < 24; ++i)
            for (int j = 0; j < 24; ++j) {
                const glm::vec3 at((i - 11.5f) * square, -10, (j - 11.5f) * square);
                b.mesh(quad, (i + j) % 2 ? light : dark,
                       glm::rotate(glm::translate(glm::mat4(1), at), -glm::half_pi<float>(), {1, 0, 0}));
            }
        render::Material glass{.name = "Slab", .base = {1, 1, 1, 1}, .roughness = 0};
        glass.lobes = slabLobes();
        slabNode = b.mesh(b.geometry(render::box(2, slabThickness, 2)), b.material(glass),
                          glm::translate(glm::mat4(1), glm::vec3(0, -10 + slabThickness / 2, 0)))
                       .index();
        render::Material globe{.name = "Globe", .base = {1, 1, 1, 1}, .roughness = 0};
        globe.lobes = slabLobes();
        globe.lobes.thickness = globeThickness;
        globeNode = b.mesh(sphere, b.material(globe), glm::translate(glm::mat4(1), globeCentre)).index();
        postNode = b.mesh(b.geometry(render::box(2 * postHalf.x, 2 * postHalf.y, 2 * postHalf.z)),
                          b.material({.name = "Post", .base = {postColour, 1}, .unlit = true}),
                          glm::translate(glm::mat4(1), postCentre))
                       .index();
        // The yard: a lit floor, the casters, the wave ball and a thin glass pane.
        firstYard = b.mesh(b.geometry(render::plane(12, 8)),
                           b.material({.name = "Floor", .base = {.8f, .8f, .8f, 1}, .roughness = 1}),
                           glm::rotate(glm::translate(glm::mat4(1), yardCentre), -glm::half_pi<float>(), {1, 0, 0}))
                        .index();
        for (std::size_t i = 0; i < casters.size(); ++i) {
            render::Material m{.name = casters[i].name, .base = {.9f, .9f, .9f, 1}, .roughness = .3f,
                               .metallic = casters[i].metal};
            m.lobes.transmission = casters[i].transmission;
            m.lobes.thickness = casters[i].thickness;
            m.lobes.sheenColour = casters[i].sheen;
            b.mesh(sphere, b.material(m), glm::translate(glm::mat4(1), casterCentre(i)));
        }
        render::Material wave{.name = "Wave glass", .base = {.3f, .5f, .9f, 1}, .roughness = .4f, .shader = 1};
        wave.parameters = waveParameters;
        wave.displacement = waveParameters.x;
        wave.lobes = slabLobes();
        wave.lobes.sheenColour = {.5f, .5f, .5f};
        waveNode = b.mesh(sphere, b.material(wave), glm::translate(glm::mat4(1), waveCentre)).index();
        render::Material pane{.name = "Pane", .base = {1, .55f, .55f, 1}, .roughness = 0}; // Tinted, to find it.
        pane.lobes.transmission = 1;
        paneNode = b.mesh(b.geometry(render::plane(1.4f, 1.6f)), b.material(pane),
                          glm::rotate(glm::translate(glm::mat4(1), paneCentre), glm::pi<float>(), {0, 1, 0}))
                       .index();
        yardEnd = paneNode + 1;
        scene = b.finish();
        const auto band = [&](const LobeMap& map, bool flip) {
            render::Texture t{"Lobe map", 1, 8, 1, map.format, {}};
            for (int y = 0; y < 8; ++y)
                for (int k = 0; k < 4; ++k) {
                    const auto c = map.bands[y < 4 ? 0 : 1][k];
                    t.bytes.push_back(flip && k == 1 ? std::uint8_t(255 - c) : c);
                }
            scene.textures.push_back(std::move(t));
            return int(scene.textures.size() - 1);
        };
        for (std::size_t i = 0; i < lobeMaps.size(); ++i)
            mapTexture[i] = band(lobeMaps[i], false);
        flippedDirection = band(lobeMaps[3], true);
    }
    std::array<int, 6> mapTexture{};
    int flippedDirection = -1;

    render::Material& material(std::size_t node) { return scene.materials[scene.draws[node].material]; }
    // Show the row, the yard or else the slab and checker.
    void show(bool showRow, bool showYard) {
        for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
            const bool ball = i >= firstBall && i < firstBall + row.size();
            const bool yard = i >= firstYard && i < yardEnd;
            scene.nodes[i].visible = showRow ? (ball || i == toonNode) : showYard ? yard : !(ball || i == toonNode || yard);
        }
        scene.nodes[controlNode].visible = false;
    }
    static render::ViewInput rowView() {
        const glm::vec3 eye(0, .6f, 7.5f);
        return {.camera = {eye, glm::normalize(glm::vec3(0) - eye), .6f, float(W) / H, .1f, 40},
                .width = W, .height = H, .sampling = render::Sampling::single, .jitter = false};
    }
    static render::ViewInput yardView() {
        // From the side the sun shadows fall towards, so each caster leaves its shadow in view.
        const glm::vec3 eye = yardCentre + glm::vec3(.3f, 5.5f, -9);
        const glm::vec3 target = yardCentre + glm::vec3(.3f, .4f, .3f);
        return {.camera = {eye, glm::normalize(target - eye), .75f, float(W) / H, .1f, 60},
                .width = W, .height = H, .sampling = render::Sampling::single, .jitter = false};
    }
    static render::ViewInput slabView() {
        const glm::vec3 eye(0, -10 + 2.2f, 2.6f);
        return {.camera = {eye, glm::normalize(glm::vec3(0, -10, 0) - eye), .8f, float(W) / H, .1f, 40},
                .width = W, .height = H, .sampling = render::Sampling::single, .jitter = false};
    }

    void use(Setup setup) {
        if (current == setup)
            return;
        pipeline.reset();
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        if (setup == Setup::globeResized)
            config.width = smallW, config.height = smallH;
        config.debug = debug;
        gpu::Quality quality{.photometric = true};
        quality.lobes = lobesOn(setup);
        quality.shaders = {"toon", "wave"};
        if (setup == Setup::row4 || setup == Setup::slab4)
            quality.sceneSamples = 4;
        if (setup == Setup::rowPages || setup == Setup::shadowPages)
            quality.shadowPages = 24;
        if (setup == Setup::rowCascades || setup == Setup::shadowCascades)
            quality.shadowPages = 4;
        if (usesOutput(setup))
            quality.outputPass = true;
        quality.bloomPyramid = setup == Setup::rowResized;
        if (setup == Setup::furnace) {
            if (!environment) {
                const std::vector<glm::vec3> uniform(64 * 32, furnaceRadiance);
                environment = std::make_unique<materials::Environment>(
                    materials::bakeEnvironment(64, 32, uniform, 32, 64));
            }
            quality.environment = environment.get();
        }
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (setup == Setup::rowPages || setup == Setup::shadowPages) {
            render::shadows::Options options;
            options.directional = true;
            options.bias = .01f;
            pipeline->setShadowPages(options);
        }
        if (setup == Setup::rowCascades || setup == Setup::shadowCascades)
            pipeline->setSunCascades(3, 40);
        current = setup;
    }

    void draw(Setup setup) {
        const bool furnace = setup == Setup::furnace, slab = isSlab(setup), yard = isYard(setup);
        const auto& balls = furnace ? white : row;
        for (std::size_t i = 0; i < balls.size(); ++i) {
            auto& m = material(firstBall + i);
            m.base = {balls[i].base, setup == Setup::rowBlend ? blendAlpha : cutAway(setup, i) ? cutAlpha : 1};
            m.metallic = balls[i].metal;
            m.blend = setup == Setup::rowBlend;
            m.cutoff = setup == Setup::rowCutout ? cutoff : 0;
            std::array<int, 6> maps;
            for (std::size_t k = 0; k < 6; ++k)
                maps[k] = withMaps(setup) && usesMap(i, k) ? mapTexture[k] : -1;
            if (setup == Setup::rowMapsSwapped) {
                std::swap(maps[0], maps[4]);
                std::swap(maps[1], maps[5]);
            }
            if (setup == Setup::rowMapsFlipped && maps[3] >= 0)
                maps[3] = flippedDirection;
            auto& l = m.lobes;
            std::tie(l.transmissionMap, l.sheenColourMap, l.sheenRoughnessMap, l.anisotropyMap, l.specularMap,
                     l.specularColourMap) = std::tuple(maps[0], maps[1], maps[2], maps[3], maps[4], maps[5]);
        }
        // The wave ball: lobes and a moving host shader, which draws without them.
        auto& wave = material(waveNode);
        wave.lobes = slabLobes();
        wave.lobes.sheenColour = {.5f, .5f, .5f};
        wave.shader = 1;
        wave.parameters = waveParameters;
        if (setup == Setup::hostPlain)
            wave.lobes = {};
        if (setup == Setup::hostStock)
            wave.shader = -1;
        if (setup == Setup::hostFlat)
            wave.parameters.x = 0;
        show(!slab && !yard, yard);
        scene.nodes[paneNode].visible = yard && setup != Setup::hostBare && setup != Setup::hostFlat;
        scene.nodes[globeNode].visible = scene.nodes[postNode].visible = isGlobe(setup);
        scene.nodes[slabNode].visible = slab && !isGlobe(setup);
        if (furnace) {
            scene.nodes[toonNode].visible = false;
            scene.nodes[controlNode].visible = true;
        }
        use(setup);
        gpu::Lighting light;
        light.direction = sunDirection;
        light.radiance = sunRadiance;
        light.ambient = ambient;
        light.clear = {clear, 1};
        if (furnace) {
            light.radiance = light.ambient = glm::vec3(0);
            light.clear = {furnaceRadiance, 1};
            light.exposure = furnaceExposure;
        }
        if (slab) {
            light.radiance = light.ambient = glm::vec3(0);
            light.clear = {0, 0, 0, 1};
        }
        if (yard)
            light.ambient = glm::vec3(0); // Shadowed floor is black, so strength reads directly.
        gpu::Effects effects{.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        if (yard)
            effects.center = yardCentre;
        const auto view = slab ? slabView() : yard ? yardView() : rowView();
        if (isExposure(setup)) {
            const auto ev = float(std::log2(1 / (1.2 * exposureGain(setup))));
            effects.exposure = {.mode = gpu::ExposureMode::automatic, .minimum = ev, .maximum = ev, .seconds = 1 / 60.f};
            light.exposure = float(1 / exposureGain(setup));
        }
        if (setup == Setup::rowHdr) {
            pipeline->setOutput({.hdr = gpu::Hdr::always, .paperWhite = 203, .peak = 203});
            pipeline->draw(view, light, effects);
            if (!pipeline->output().hdr)
                throw std::runtime_error("row-hdr: HDR output was not used: " + pipeline->output().reason);
            return;
        }
        if (setup == Setup::rowResized) {
            effects.finish.bloomFilter = gpu::BloomFilter::pyramid;
            effects.finish.bloom = .06f;
            auto small = view;
            small.width = W * 2 / 3, small.height = H * 2 / 3;
            pipeline->resize(small.width, small.height);
            pipeline->draw(small, light, effects);
            pipeline->resize(W, H);
            pipeline->draw(view, light, effects);
            pipeline->setOutput({.hdr = gpu::Hdr::always, .paperWhite = 203, .peak = 203});
            pipeline->draw(view, light, effects);
            const bool shown = pipeline->output().hdr;
            pipeline->setOutput({});
            pipeline->draw(view, light, effects);
            effects.finish.bloom = 0; // The pyramid off: the frame the row reference describes.
            pipeline->draw(view, light, effects);
            if (!shown || pipeline->output().hdr)
                throw std::runtime_error("row-resized: HDR output did not turn on and off");
            return;
        }
        if (setup == Setup::globeResized) {
            auto small = view;
            small.width = smallW, small.height = smallH;
            small.camera.aspect = float(smallW) / smallH;
            small.camera.eye.x += 1.5f; // Another picture, so a copy of this frame shows in the glass.
            pipeline->draw(small, light, effects);
            pipeline->resize(W, H);
            pipeline->draw(view, light, effects);
            return;
        }
        if (setup == Setup::rowTarget) {
            const gpu::RenderTarget target{W, H};
            gpu::Hud hud;
            hud.target(0, {0, 0, float(W), float(H)});
            pipeline->setTargets(std::span(&target, 1));
            pipeline->renderTo(0, view, light, effects);
            pipeline->present(hud);
            return;
        }
        pipeline->draw(view, light, effects);
    }

    // Refused combinations, as JSON: each must throw naming both options.
    std::string refused() {
        pipeline.reset();
        current.reset();
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        std::string json = "[";
        const auto attempt = [&](const char* name, gpu::Quality quality) {
            quality.photometric = true;
            quality.lobes = true;
            std::string message = "accepted";
            try {
                gpu::Pipeline refused(scene, config, quality);
            } catch (const std::invalid_argument& e) {
                message = e.what();
            }
            std::string quoted;
            for (const char c : message)
                quoted += c == '"' ? std::string("\\\"") : std::string(1, c);
            json += std::string(json.size() > 1 ? "," : "") + "{\"name\":\"" + name + "\",\"message\":\"" + quoted + "\"}";
        };
        attempt("tracing", {.tracing = gpu::Tracing::automatic});
        {
            std::string message = "accepted";
            try {
                gpu::Device forward(scene, config);
            } catch (const std::invalid_argument& e) {
                message = e.what();
            }
            std::string quoted;
            for (const char c : message)
                quoted += c == '"' ? std::string("\\\"") : std::string(1, c);
            json += std::string(json.size() > 1 ? "," : "") + "{\"name\":\"forward-device\",\"message\":\"" + quoted + "\"}";
        }
        attempt("sample-cutouts", {.sceneSamples = 4, .sampleCutouts = true});
        gpu::Quality joint;
        joint.jointFiltering = true;
        attempt("joint-filtering", joint);
        return json + "]";
    }

    // ---- CPU references ----------------------------------------------------------------
    struct Hit {
        double t;
        std::size_t index;
    };
    static std::optional<Hit> trace(const render::Ray& ray, bool withControl) {
        std::optional<Hit> best;
        for (std::size_t i = 0; i < 7u + withControl; ++i) {
            const glm::dvec3 o = glm::dvec3(ray.origin) - glm::dvec3(i < 7 ? centre(i) : controlCentre), d(ray.direction);
            const double b = glm::dot(o, d), c = glm::dot(o, o) - double(radius) * radius;
            const double disc = b * b - c;
            if (disc < 0)
                continue;
            const double t = -b - std::sqrt(disc);
            if (t > 0 && (!best || t < best->t))
                best = Hit{t, i};
        }
        return best;
    }
    // Exposed scene radiance of a ball at a point. `lobed` draws the lobes, else the stock
    // surface with glTF anisotropy as the legacy brush.
    static glm::dvec3 shade(const Ball& ball, glm::dvec3 n, glm::dvec3 v, bool lobed, bool furnace,
                            const render::MaterialLobes& lobes) {
        using namespace render::lobes;
        const auto decoded = lobed ? decode(pack(lobes)) : Decoded{};
        // render::sphere tangents run around the vertical axis with handedness -1.
        const glm::dvec3 t = glm::normalize(glm::dvec3(n.z, 0, -n.x));
        const glm::dvec3 axis =
            glm::normalize(t * std::cos(double(lobes.anisotropyRotation)) -
                           glm::cross(n, t) * std::sin(double(lobes.anisotropyRotation)));
        double rough = ball.roughness, stretch = 0;
        if (lobes.anisotropy > 0) {
            if (lobed) {
                const auto b = gltfBrush(rough, double(lobes.anisotropy));
                rough = std::sqrt(b.alpha);
                stretch = b.stretch;
            } else {
                stretch = 1 / std::sqrt(1 - .9 * double(lobes.anisotropy));
            }
        }
        const glm::dvec3 base(ball.base);
        const double metal = ball.metal, nv = std::max(glm::dot(n, v), .001);
        glm::dvec3 light(0);
        if (!furnace) {
            const glm::dvec3 l = glm::normalize(glm::dvec3(sunDirection));
            light += glm::dvec3(sunRadiance) * brdf(base, rough, metal, {n, axis, glm::cross(n, axis)}, v, l, 0,
                                                     stretch, decoded);
            const double e = sheenAlbedoAt(nv, decoded.sheenRoughness);
            const double diffuseWeight = (1 - decoded.transmission) * std::max(0.0, 1 - max3(decoded.sheen) * e);
            light += glm::dvec3(ambient) * (base * (1 - metal) * diffuseWeight + decoded.sheen * (e / std::max(1.0, e)));
        }
        return light;
    }
    // Background through a transmissive ball, already exposed like the scene colour.
    static glm::dvec3 passed(const Ball& ball, glm::dvec3 n, glm::dvec3 v, glm::dvec3 background,
                             const render::MaterialLobes& lobes) {
        using namespace render::lobes;
        const auto d = decode(pack(lobes));
        if (!(d.transmission > 0))
            return glm::dvec3(0);
        double length = 0;
        if (d.thickness > 0)
            length = glm::length(volumePath(v, n, d.ior, d.thickness));
        double rough = ball.roughness;
        if (lobes.anisotropy > 0)
            rough = std::sqrt(gltfBrush(rough, double(lobes.anisotropy)).alpha);
        return background * glm::dvec3(ball.base) * transmittance(d.sigma, length) *
               transmittedWeight(d, nv(n, v), rough, ball.metal);
    }
    static double nv(glm::dvec3 n, glm::dvec3 v) { return std::max(glm::dot(n, v), .001); }

    // Reference, mask and JSON notes for one step. Mask red: ball index + 1 where compared.
    // Green 255: furnace pixel. `broken` writes the negative control instead.
    // `unexposed` writes the exposure negative control: glass shows the scene behind it without
    // the displayed gain, as if the copy were exposed twice.
    void reference(Setup setup, const fs::path& out, bool broken = false, bool unexposed = false) const {
        Image colour, mask;
        const double gain = exposureGain(setup);
        const bool furnace = setup == Setup::furnace, lobed = lobesOn(setup);
        const auto& balls = furnace ? white : row;
        const auto view = rowView();
        const glm::dvec3 background = glm::dvec3(furnace ? furnaceRadiance : clear) * double(furnace ? furnaceExposure : 1);
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                const auto ray = view.camera.ray((x + .5f) / W, (y + .5f) / H);
                const auto hit = ray ? trace(*ray, furnace) : std::nullopt;
                if (!hit) {
                    colour.set(x, y, display(background * gain));
                    continue;
                }
                const glm::dvec3 p = glm::dvec3(ray->origin) + hit->t * glm::dvec3(ray->direction);
                const bool controlBall = hit->index == 7;
                const glm::dvec3 n = glm::normalize(p - glm::dvec3(controlBall ? controlCentre : centre(hit->index)));
                const glm::dvec3 v = -glm::dvec3(ray->direction);
                if (controlBall) { // Furnace only.
                    colour.set(x, y, display(background));
                    if (glm::dot(n, v) >= .3)
                        mask.set(x, y, {8 / 255.f, 1, 0});
                    continue;
                }
                auto lobes = balls[hit->index].lobes;
                const double band = std::acos(std::clamp(n.y, -1.0, 1.0)) / glm::pi<double>();
                if (withMaps(setup))
                    lobes = render::lobes::sampled(lobes, mapTexels(hit->index, band));
                if (broken) { // Negative control: sheen and transmission ignored.
                    lobes.sheenColour = glm::vec3(0);
                    lobes.transmission = 0;
                }
                glm::dvec3 hdr = shade(balls[hit->index], n, v, lobed, furnace, lobes);
                if (furnace) {
                    // A uniform environment of the background radiance: the furnace bound only.
                    hdr = background;
                }
                hdr *= gain;
                if (lobed && !furnace)
                    hdr += passed(balls[hit->index], n, v, background, lobes) * (unexposed ? 1 : gain);
                // Straight alpha over the clear colour. The scene copy holds no blended surface.
                if (setup == Setup::rowBlend)
                    hdr = hdr * double(blendAlpha) + background * gain * (1 - double(blendAlpha));
                if (cutAway(setup, hit->index))
                    hdr = background * gain;
                colour.set(x, y, display(hdr));
                const double l = glm::dot(n, glm::normalize(glm::dvec3(sunDirection)));
                const bool edge = glm::dot(n, v) < .3 ||
                                  (withMaps(setup) && (band < bandMargin || band > 1 - bandMargin ||
                                                       std::abs(band - .5) < bandMargin)),
                           terminator = l > -.05 && l < .2;
                if (!edge && (furnace || !terminator))
                    mask.set(x, y, {float(hit->index + 1) / 255.f, furnace ? 1.f : 0.f, 0});
            }
        colour.write(out);
        auto maskPath = out;
        mask.write(maskPath.replace_extension(".mask.ppm"));
    }

    // The globe over the checker, as the shader draws it: the refracted volume path projected
    // to the screen, moved at most maxScreenOffset of the shorter side, the unrefracted pixel
    // when that leaves the view, and the copy read bilinearly there. `bounded = false` is the
    // negative control: the offset clamped only to the view. `occlusion = false`
    // is the other: a lookup that lands on the nearer post shows it.
    struct Globe {
        Image colour, mask;
    };
    Globe globeReference(bool bounded, bool occlusion = true) const {
        Globe g;
        using namespace render::lobes;
        auto lobes = slabLobes();
        lobes.thickness = globeThickness;
        const auto d = decode(pack(lobes));
        const auto view = slabView();
        const auto checker = [&](glm::dvec3 q) {
            const int i = int(std::floor(q.x / square + 12)), j = int(std::floor(q.z / square + 12));
            return (i + j) % 2 ? glm::dvec3(lightSquare) : glm::dvec3(darkSquare);
        };
        const glm::dvec3 forward(view.camera.forward), eye(view.camera.eye);
        // The opaque copy at a texel centre: the post or the checker, and its view depth.
        const auto opaque = [&](int x, int y, double& depth) {
            x = std::clamp(x, 0, int(W) - 1), y = std::clamp(y, 0, int(H) - 1);
            const auto ray = view.camera.ray((x + .5f) / W, (y + .5f) / H);
            const glm::dvec3 o(ray->origin), dir(ray->direction);
            const glm::dvec3 lo = glm::dvec3(postCentre - postHalf) - o, hi = glm::dvec3(postCentre + postHalf) - o;
            const glm::dvec3 a = lo / dir, b = hi / dir;
            const double near = std::max({std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)});
            const double far = std::min({std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)});
            if (near <= far && near > 0) {
                depth = glm::dot(o + dir * near - eye, forward);
                return glm::dvec3(postColour);
            }
            const double t = (-10 - o.y) / dir.y;
            depth = glm::dot(o + dir * t - eye, forward);
            return checker(o + dir * t);
        };
        const auto copy = [&](int x, int y) {
            double unused;
            return opaque(x, y, unused);
        };
        const double reach = maxScreenOffset * std::min(W, H);
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                const auto ray = view.camera.ray((x + .5f) / W, (y + .5f) / H);
                const glm::dvec3 o(ray->origin), dir(ray->direction), c(globeCentre);
                const double b = glm::dot(o - c, dir), k = glm::dot(o - c, o - c) - double(radius) * radius;
                double hidden = 0;
                const auto front = opaque(int(x), int(y), hidden);
                const glm::dvec3 p = o + dir * (-b - std::sqrt(std::max(0.0, b * b - k)));
                if (b * b - k < 0 || hidden < glm::dot(p - eye, forward)) { // Missed, or the post is nearer.
                    g.colour.set(x, y, display(front));
                    continue;
                }
                const glm::dvec3 n = glm::normalize(p - c), v = -dir;
                const glm::dvec3 path = volumePath(v, n, d.ior, d.thickness);
                const glm::dvec2 origin(x + .5, y + .5);
                glm::dvec2 pixel = origin;
                if (const auto at = view.camera.project(glm::vec3(p + path)))
                    pixel = glm::dvec2(at->uv) * glm::dvec2(W, H);
                if (bounded) {
                    const glm::dvec2 shift = pixel - origin;
                    if (glm::length(shift) > reach)
                        pixel = origin + shift * (reach / glm::length(shift));
                    double nearer = 0;
                    const bool outside = pixel.x < 0 || pixel.y < 0 || pixel.x >= W || pixel.y >= H;
                    if (!outside)
                        (void)opaque(int(pixel.x), int(pixel.y), nearer);
                    if (outside || (occlusion && nearer < glm::dot(p - eye, forward) * .998))
                        pixel = origin;
                }
                pixel = glm::clamp(pixel, glm::dvec2(.5), glm::dvec2(W - .5, H - .5));
                const glm::dvec2 q = pixel - .5, base = glm::floor(q), f = q - base;
                const int bx = int(base.x), by = int(base.y);
                const glm::dvec3 behind = glm::mix(glm::mix(copy(bx, by), copy(bx + 1, by), f.x),
                                                   glm::mix(copy(bx, by + 1), copy(bx + 1, by + 1), f.x), f.y);
                const glm::dvec3 hdr = behind * transmittance(d.sigma, glm::length(path)) *
                                       transmittedWeight(d, nv(n, v), 0, 0);
                g.colour.set(x, y, display(hdr));
                // Away from the silhouette, where coverage and the sphere's tessellation differ.
                if (glm::dot(n, v) > .15)
                    g.mask.set(x, y, {1, 0, 0});
            }
        return g;
    }

    // The yard floor: mask red = caster index + 1 in the core of its shadow, green 255 where the
    // floor is lit and well away from every shadow, and the strengths each step expects.
    struct Yard {
        Image mask;
        std::string json;
    };
    Yard yardReference() const {
        Yard y;
        const auto view = yardView();
        const glm::dvec3 sun = glm::normalize(glm::dvec3(sunDirection));
        const auto axisDistance = [&](glm::dvec3 p, glm::dvec3 c) { // From the sun ray through p.
            const glm::dvec3 d = c - p;
            return glm::length(d - sun * glm::dot(d, sun));
        };
        const auto inFront = [&](glm::dvec3 o, glm::dvec3 d, double t) {
            for (std::size_t i = 0; i < casters.size(); ++i) {
                const glm::dvec3 q = o - glm::dvec3(casterCentre(i));
                const double b = glm::dot(q, d), c = glm::dot(q, q) - .6 * .6;
                if (b * b - c >= 0 && -b < t)
                    return true;
            }
            const glm::dvec3 q = o - glm::dvec3(waveCentre); // The wave ball and its pane.
            const double b = glm::dot(q, d), c = glm::dot(q, q) - 1.6 * 1.6;
            return b * b - c >= 0 && -b < t;
        };
        for (unsigned py = 0; py < H; ++py)
            for (unsigned px = 0; px < W; ++px) {
                const auto ray = view.camera.ray((px + .5f) / W, (py + .5f) / H);
                const glm::dvec3 o(ray->origin), d(ray->direction);
                const double t = (double(yardCentre.y) - o.y) / d.y;
                if (!(t > 0))
                    continue;
                const glm::dvec3 p = o + d * t;
                if (std::abs(p.x - yardCentre.x) > 5.5 || std::abs(p.z - yardCentre.z) > 3.5 || inFront(o, d, t))
                    continue;
                int core = 0;
                bool near = false;
                for (std::size_t i = 0; i < casters.size(); ++i) {
                    const double r = axisDistance(p, glm::dvec3(casterCentre(i)));
                    if (glm::dot(glm::dvec3(casterCentre(i)) - p, sun) > 0) {
                        if (r < .5 * radius)
                            core = int(i) + 1;
                        near = near || r < 2.2 * radius;
                    }
                }
                near = near || axisDistance(p, glm::dvec3(waveCentre)) < 2.5 || axisDistance(p, glm::dvec3(paneCentre)) < 2;
                if (core)
                    y.mask.set(px, py, {float(core) / 255.f, 0, 0});
                else if (!near)
                    y.mask.set(px, py, {0, 1, 0});
            }
        y.json = "{\"casters\":[";
        for (std::size_t i = 0; i < casters.size(); ++i) {
            char text[160];
            std::snprintf(text, sizeof text, "%s{\"name\":\"%s\",\"lobes\":%.4f,\"off\":1,\"before\":%d,\"partial\":%.4f}",
                          i ? "," : "", casters[i].name,
                          render::lobes::shadowStrength(casters[i].transmission, casters[i].metal),
                          casters[i].transmission > 0 ? 0 : 1,
                          1 - casters[i].transmission * (1 - casters[i].metal));
            y.json += text;
        }
        y.json += "]}";
        return y;
    }

    // The slab: the checker seen through it by exact Snell refraction to its far face.
    struct Slab {
        Image colour, mask;
        std::string json;
    };
    Slab slabReference(double iorOverride = 0, bool untinted = false) const {
        Slab s;
        using namespace render::lobes;
        const auto lobes = slabLobes();
        const auto d = decode(pack(lobes));
        const double ior = iorOverride > 0 ? iorOverride : d.ior;
        const auto view = slabView();
        const double top = -10 + slabThickness, floor = -10;
        const auto checker = [&](glm::dvec3 q) {
            const int i = int(std::floor(q.x / square + 12)), j = int(std::floor(q.z / square + 12));
            return (i + j) % 2 ? glm::dvec3(lightSquare) : glm::dvec3(darkSquare);
        };
        // The point on the checker seen at a pixel, through the slab top when inside it.
        double cosine = 1;
        const auto seen = [&](double fx, double fy, bool& inside, double& path) {
            const auto ray = view.camera.ray(float(fx / W), float(fy / H));
            const glm::dvec3 o(ray->origin), dir(ray->direction);
            cosine = -dir.y;
            const glm::dvec3 p = o + dir * ((top - o.y) / dir.y);
            inside = std::abs(p.x) < 1 && std::abs(p.z) < 1;
            if (!inside) {
                path = 0;
                return o + dir * ((floor - o.y) / dir.y);
            }
            const glm::dvec3 n(0, 1, 0);
            const glm::dvec3 into = glm::normalize(refract(dir, n, 1 / ior));
            path = slabThickness / -into.y;
            return p + into * path;
        };
        s.json = "{\"edges\":[";
        bool firstRow = true;
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                bool inside;
                double path;
                const auto q = seen(x + .5, y + .5, inside, path);
                glm::dvec3 hdr = checker(q);
                if (inside)
                    hdr *= (untinted ? glm::dvec3(1) : transmittance(d.sigma, path)) * transmittedWeight(d, cosine, 0, 0);
                s.colour.set(x, y, display(hdr));
                // Compare well inside the slab, away from its sides.
                bool deep = false;
                for (double dx : {-6.0, 6.0})
                    for (double dy : {-6.0, 6.0}) {
                        bool in;
                        double unused;
                        (void)seen(x + .5 + dx, y + .5 + dy, in, unused);
                        deep = deep || !in;
                    }
                if (inside && !deep)
                    s.mask.set(x, y, {1, 0, 0});
            }
        // Predicted light-dark transitions on rows through the slab, to a hundredth of a pixel.
        for (unsigned y = 150; y < 450; y += 25) {
            std::string edges;
            int previous = -1;
            for (unsigned x = 0; x + 1 < W; ++x) {
                bool a, b;
                double p0, p1;
                const auto qa = seen(x + .5, y + .5, a, p0), qb = seen(x + 1.5, y + .5, b, p1);
                if (!a || !b)
                    continue;
                const bool la = checker(qa).x > .5, lb = checker(qb).x > .5;
                (void)previous;
                if (la == lb)
                    continue;
                double lo = x + .5, hi = x + 1.5;
                for (int k = 0; k < 30; ++k) {
                    const double mid = (lo + hi) / 2;
                    bool m;
                    double pm;
                    (checker(seen(mid, y + .5, m, pm)).x > .5) == la ? lo = mid : hi = mid;
                }
                char text[32];
                std::snprintf(text, sizeof text, "%s%.3f", edges.empty() ? "" : ",", (lo + hi) / 2 - .5);
                edges += text;
            }
            s.json += std::string(firstRow ? "" : ",") + "{\"y\":" + std::to_string(y) + ",\"x\":[" + edges + "]}";
            firstRow = false;
        }
        s.json += "]}";
        return s;
    }
};
} // namespace lobecheck
