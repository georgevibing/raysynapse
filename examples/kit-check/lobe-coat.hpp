// SPDX-License-Identifier: MIT
// Clear coat with a surface of its own (MaterialLobes::coatRoughness) on hardware. A row of
// coated spheres against the CPU model in raysynapse/render/lobes.hpp: coats that follow the base,
// smooth coats over rough, bumpy, brushed, cloth and glass bases, and coats with maps.
//   coat, coat-4x, coat-pages, coat-cascades   one sun, a constant ambient
//   coat-lamp       the sun as a lamp far away, which takes the path of local lights
//   coat-limited    maps the browser cannot bind beside the coat's: there the coat draws evenly
//   coat-none, coat-none-pages   the same row without a coat: what the sun map and pages add by themselves
//   coat-pair       a roughness map of another size than the strength map: evenly in a browser
//   coat-late       plain spheres that get their coats, without maps, after the first frame
//   coat-swapped    control: the strength and roughness maps the wrong way round
//   coat-furnace    white bases in a uniform environment
//   coat-mirror     screen reflections: a smooth coat over a black, rough, tilted base must draw
//                   what a black polished stock sphere draws (coat-mirror-stock)
//   coat-mirror-tilted, coat-mirror-off   controls: the coat tilted like its base, no reflections
//   coat-mirror-bare, coat-mirror-bare-stock   the same pair without an environment
//   coat-facing     cards of the same materials, of skin and of hair whose normals all point at the camera.
//                   Rounding puts about half of their cosines a little above one, which no pixel may show.
//                   A lamp without a shadow lights them
//   coat-facing-sun the same cards under the sun: no hair lies in front of a flat card of it
// Included by main.cpp.
#pragma once
#include "lobes.hpp"

#include <raysynapse/render/lights.hpp>

namespace lobecheck {
enum CoatFlag : unsigned {
    coat4x = 1,
    coatPages = 2,
    coatCascades = 4,
    coatLamp = 8,
    coatLimited = 16,
    coatSwapped = 32,
    coatFurnace = 64,
    coatMirrored = 128,
    coatStock = 256,
    coatTilted = 512,
    coatUnreflected = 1024,
    coatBare = 2048,
    coatNone = 4096,
    coatLate = 8192,
    coatUnpaired = 16384,
    coatFacing = 32768,
};
struct CoatStep {
    const char* name;
    unsigned flags;
};
constexpr std::array coatSteps{
    CoatStep{"coat", 0},
    CoatStep{"coat-4x", coat4x},
    CoatStep{"coat-pages", coatPages},
    CoatStep{"coat-cascades", coatCascades},
    CoatStep{"coat-lamp", coatLamp},
    CoatStep{"coat-limited", coatLimited},
    CoatStep{"coat-none", coatNone},
    CoatStep{"coat-none-pages", coatNone | coatPages},
    CoatStep{"coat-pair", coatUnpaired},
    CoatStep{"coat-late", coatLate},
    CoatStep{"coat-swapped", coatSwapped},
    CoatStep{"coat-furnace", coatFurnace},
    CoatStep{"coat-mirror", coatMirrored},
    CoatStep{"coat-mirror-stock", coatMirrored | coatStock},
    CoatStep{"coat-mirror-tilted", coatMirrored | coatTilted},
    CoatStep{"coat-mirror-off", coatMirrored | coatUnreflected},
    CoatStep{"coat-mirror-bare", coatMirrored | coatBare},
    CoatStep{"coat-mirror-bare-stock", coatMirrored | coatBare | coatStock},
    CoatStep{"coat-facing", coatFacing | coatLamp},
    CoatStep{"coat-facing-sun", coatFacing},
};

// What a reference leaves out, for the negative controls.
enum class CoatFault { none, even, uncoated, follows, bumped };

struct CoatCheck {
    struct Coated {
        Ball ball;
        float coat;
        bool tilted, mapped; // A tilted base normal map. Maps of the coat.
    };
    // One texel of a tilted base, and the two bands of each coat map. Channels a map does not
    // define hold other values, so reading the wrong one shows.
    static constexpr std::array<std::uint8_t, 4> tilt{186, 100, 228, 255};
    static constexpr std::array<LobeMap, 3> maps{
        LobeMap{render::Format::rgba8, {{{255, 40, 90, 10}, {115, 220, 30, 200}}}},   // strength, red
        LobeMap{render::Format::rgba8, {{{60, 255, 200, 30}, {240, 110, 90, 180}}}},  // roughness, green
        LobeMap{render::Format::rgba8, {{{90, 150, 238, 255}, {160, 170, 226, 255}}}}}; // normal
    static constexpr float mirrorAmbient = .3f, floorHeight = -.56f;

    fs::path root;
    bool debug = false;
    render::Scene scene;
    std::vector<Coated> row;
    std::size_t firstBall = 0, firstStrip = 0, strips = 0, firstCard = 0;
    static constexpr float cardSide = .84f;
    std::size_t cards() const { return row.size() + 2; }
    glm::vec3 cardAt(std::size_t i) const { return i < row.size() ? centre(i) : centre(i - row.size()) + glm::vec3(0, -1.1f, 0); }
    int tiltMap = -1, whiteShort = -1, whiteLong = -1, tallGloss = -1;
    std::array<int, 3> coatMaps{};
    std::unique_ptr<materials::Environment> environment;
    std::unique_ptr<gpu::Pipeline> pipeline;
    // By step: whether the pipeline drew the coats without their maps.
    std::string limits;

    static std::vector<Coated> coats() {
        std::vector<Coated> out;
        const auto own = [](float roughness) {
            render::MaterialLobes l;
            l.coatRoughness = roughness;
            return l;
        };
        auto follows = render::MaterialLobes{};
        follows.sheenColour = glm::vec3(.02f); // Anything that puts it in the lobed program.
        out.push_back({{"follows", {.7f, .1f, .08f}, .5f, 0, follows}, 1, false, false});
        out.push_back({{"smooth", {.7f, .1f, .08f}, .7f, 0, own(.12f)}, 1, false, false});
        out.push_back({{"flakes", {.3f, .35f, .5f}, .45f, 1, own(.2f)}, .6f, true, false});
        out.push_back({{"mapped", {.1f, .3f, .15f}, .6f, 0, own(.45f)}, .9f, true, true});
        auto brushed = own(.15f);
        brushed.anisotropy = .7f;
        brushed.anisotropyRotation = .4f;
        out.push_back({{"brushed", {.9f, .8f, .6f}, .35f, 1, brushed}, 1, false, true});
        auto cloth = own(.3f);
        cloth.sheenColour = {.8f, .7f, .9f};
        cloth.sheenRoughness = .5f;
        out.push_back({{"cloth", {.1f, .1f, .3f}, .8f, 0, cloth}, .5f, false, false});
        auto glass = own(.25f);
        glass.transmission = 1;
        glass.ior = 1.7f;
        glass.coatNormalScale = .5f;
        out.push_back({{"glass", {.8f, 1, .9f}, .1f, 0, glass}, 1, true, true});
        return out;
    }

    CoatCheck(const fs::path& directory, bool debugLayer) : root(directory), debug(debugLayer), row(coats()) {
        render::MeshBuilder b;
        const auto sphere = b.geometry(render::sphere(radius, 192, 96));
        for (std::size_t i = 0; i < row.size(); ++i) {
            const auto node = b.mesh(sphere, b.material({.name = row[i].ball.name}),
                                     glm::translate(glm::mat4(1), centre(i))).index();
            if (i == 0)
                firstBall = node;
        }
        // Bright strips under the row, for the reflections to show.
        const auto strip = b.geometry(render::plane(.5f, 6));
        const std::array<glm::vec3, 3> colours{{{.9f, .8f, .2f}, {.1f, .3f, .9f}, {.9f, .9f, .9f}}};
        strips = 24;
        for (std::size_t i = 0; i < strips; ++i) {
            const auto node =
                b.mesh(strip, b.material({.name = "Strip " + std::to_string(i), .base = {colours[i % 3], 1}, .unlit = true}),
                       glm::rotate(glm::translate(glm::mat4(1), glm::vec3(-5.75f + .5f * float(i), floorHeight, 0)),
                                   -glm::half_pi<float>(), {1, 0, 0}))
                    .index();
            if (i == 0)
                firstStrip = node;
        }
        const glm::vec3 eye = Check::rowView().camera.eye;
        for (std::size_t i = 0; i < cards(); ++i) {
            constexpr unsigned cells = 64;
            render::Geometry card;
            for (unsigned y = 0; y <= cells; ++y)
                for (unsigned x = 0; x <= cells; ++x) {
                    const glm::vec2 uv(float(x) / cells, float(y) / cells);
                    const auto p = cardAt(i) + glm::vec3((uv - .5f) * cardSide, 0);
                    const auto n = glm::normalize(eye - p);
                    card.vertices.push_back({p, n, uv, glm::vec4(glm::normalize(glm::cross(glm::vec3(0, 1, 0), n)), 1), glm::vec4(1)});
                    if (x == cells || y == cells)
                        continue;
                    const unsigned a = y * (cells + 1) + x, c = a + cells + 1;
                    card.indices.insert(card.indices.end(), {a, a + 1, c + 1, a, c + 1, c});
                }
            const auto node = b.mesh(b.geometry(std::move(card)), b.material({.name = "Card " + std::to_string(i)})).index();
            if (i == 0)
                firstCard = node;
        }
        scene = b.finish();
        const auto add = [&](render::Format format, unsigned width, unsigned height, auto&& texel) {
            render::Texture t{"Coat map", width, height, 1, format, {}};
            for (unsigned y = 0; y < height; ++y)
                for (unsigned x = 0; x < width; ++x)
                    for (int k = 0; k < 4; ++k)
                        t.bytes.push_back(texel(y)[k]);
            scene.textures.push_back(std::move(t));
            return int(scene.textures.size() - 1);
        };
        const std::array<std::uint8_t, 4> white{255, 255, 255, 255};
        tiltMap = add(render::Format::rgba8, 1, 1, [&](unsigned) { return tilt; });
        for (std::size_t i = 0; i < maps.size(); ++i)
            coatMaps[i] = add(maps[i].format, 1, 8, [&](unsigned y) { return maps[i].bands[y < 4 ? 0 : 1]; });
        tallGloss = add(maps[1].format, 1, 16, [&](unsigned y) { return maps[1].bands[y < 8 ? 0 : 1]; });
        // A sheen colour and a sheen roughness map of different sizes, which cannot share a texture.
        whiteShort = add(render::Format::srgb8, 1, 4, [&](unsigned) { return white; });
        whiteLong = add(render::Format::rgba8, 1, 8, [&](unsigned) { return white; });
    }

    void release() { pipeline.reset(); }
    void draw(const CoatStep& step) {
        pipeline.reset();
        const auto flags = step.flags;
        const bool mirror = flags & coatMirrored, furnace = flags & coatFurnace;
        for (std::size_t i = 0; i < row.size(); ++i) {
            const auto& [ball, coat, tilted, mapped] = row[i];
            auto& m = scene.materials[scene.draws[firstBall + i].material];
            m = {.name = ball.name, .base = {furnace ? glm::vec3(1) : ball.base, 1}, .roughness = ball.roughness,
                 .metallic = furnace ? 0 : ball.metal};
            m.coat = flags & coatNone ? 0 : coat;
            m.lobes = ball.lobes;
            m.normal = tilted ? tiltMap : -1;
            if (flags & coatNone)
                m.lobes.coatRoughness = -1;
            else if (mapped && !furnace && !(flags & coatLate)) {
                m.lobes.coatMap = coatMaps[flags & coatSwapped ? 1 : 0];
                m.lobes.coatRoughnessMap = coatMaps[flags & coatSwapped ? 0 : 1];
                if (flags & coatUnpaired)
                    m.lobes.coatRoughnessMap = tallGloss;
                m.lobes.coatNormalMap = coatMaps[2];
            }
            if (flags & coatLimited && ball.lobes.sheenRoughness > 0) {
                m.lobes.sheenColourMap = whiteShort;
                m.lobes.sheenRoughnessMap = whiteLong;
            }
            if (mirror) {
                const float polish = .08f + .07f * float(i);
                m = {.name = ball.name, .base = {0, 0, 0, 1}, .roughness = polish};
                if (!(flags & coatStock)) {
                    m.roughness = .9f;
                    m.normal = tiltMap;
                    m.coat = 1;
                    m.lobes.specular = 0;
                    m.lobes.coatRoughness = polish;
                    m.lobes.coatNormalMap = flags & coatTilted ? tiltMap : -1;
                }
            }
        }
        for (std::size_t i = 0; i < strips; ++i)
            scene.nodes[firstStrip + i].visible = mirror;
        for (std::size_t i = 0; i < row.size(); ++i)
            scene.nodes[firstBall + i].visible = !(flags & coatFacing);
        for (std::size_t i = 0; i < cards(); ++i) {
            const auto node = firstCard + i;
            scene.nodes[node].visible = flags & coatFacing;
            auto& m = scene.materials[scene.draws[node].material];
            const auto name = m.name;
            if (i < row.size())
                m = {.name = name, .base = {row[i].ball.base, 1}, .roughness = row[i].ball.roughness, .metallic = row[i].ball.metal,
                     .coat = row[i].coat, .lobes = row[i].ball.lobes};
            else if (i == row.size())
                m = {.name = name, .base = {.8f, .5f, .4f, 1}, .roughness = .4f, .lobes = {.scatter = 1, .scatterDistance = {.01f, .004f, .002f}}};
            else
                m = {.name = name, .base = {.2f, .1f, .05f, 1}, .roughness = .3f, .lobes = {.ior = 1.55f, .hair = .003f}};
        }
        scene.updateWorld();

        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.photometric = true};
        quality.lobes = true;
        quality.sceneSamples = flags & coat4x ? 4 : 1;
        quality.shadowPages = flags & coatPages ? 24 : flags & coatCascades ? 4 : 0;
        quality.screenReflections = mirror;
        if (furnace || (mirror && !(flags & coatBare))) {
            const std::vector<glm::vec3> uniform(64 * 32, furnace ? Check::furnaceRadiance : glm::vec3(mirrorAmbient));
            environment = std::make_unique<materials::Environment>(materials::bakeEnvironment(64, 32, uniform, 32, 64));
            quality.environment = environment.get();
        }
        const auto finished = scene.materials;
        if (flags & coatLate)
            for (auto& m : scene.materials)
                m.lobes = {}, m.coat = render::Material{}.coat;
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (flags & coatPages) {
            render::shadows::Options options;
            options.directional = true;
            options.bias = .01f;
            pipeline->setShadowPages(options);
        }
        if (flags & coatCascades)
            pipeline->setSunCascades(3, 40);
        gpu::Lighting light;
        light.direction = Check::sunDirection;
        light.radiance = Check::sunRadiance;
        light.ambient = Check::ambient;
        light.clear = {Check::clear, 1};
        if (furnace) {
            light.radiance = light.ambient = glm::vec3(0);
            light.clear = {Check::furnaceRadiance, 1};
            light.exposure = Check::furnaceExposure;
        }
        if (mirror)
            light.ambient = glm::vec3(0);
        if (flags & coatLamp) {
            // As far as the sun for a row a few metres wide: 4 km away, brighter by the square.
            constexpr float away = 4000;
            const std::array lamps{render::lights::Light{.position = glm::normalize(Check::sunDirection) * away,
                                                          .intensity = Check::sunRadiance * away * away}};
            pipeline->setLights(lamps);
            light.radiance = glm::vec3(0);
        }
        gpu::Effects effects{.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.reflections = mirror && !(flags & coatUnreflected) ? 1.f : 0.f;
        auto view = Check::rowView();
        if (flags & coatLate) {
            pipeline->draw(view, light, effects);
            std::ranges::copy(finished, scene.materials.begin());
        }
        // A reflection continues from the frame before it.
        for (int i = 0; i < (mirror ? 4 : 1); ++i)
            pipeline->draw(view, light, effects);
        limits += std::string(limits.empty() ? "" : ",") + '"' + step.name + "\":" + (pipeline->coatMapsLimited() ? "true" : "false");
    }
    std::string describe() const { return "{" + limits + "}"; }

    // ---- CPU reference -----------------------------------------------------------------
    static glm::dvec3 texel(const std::array<std::uint8_t, 4>& t) { return glm::dvec3(t[0], t[1], t[2]) / 255.; }
    // The tangent-space normal `m` (0-1) on a sphere, as readSurface turns it.
    static glm::dvec3 bend(glm::dvec3 n, glm::dvec3 m, double scale) {
        m = m * 2. - 1.;
        const glm::dvec3 t = glm::normalize(glm::dvec3(n.z, 0, -n.x)), b = -glm::cross(n, t);
        return glm::normalize(n * m.z + (m.x * t + m.y * b) * scale);
    }
    void reference(const fs::path& out, bool lamp = false, CoatFault fault = CoatFault::none) const {
        using namespace render::lobes;
        Image colour, mask;
        const auto view = Check::rowView();
        const glm::dvec3 background(Check::clear), sun = glm::normalize(glm::dvec3(Check::sunDirection));
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                const auto ray = view.camera.ray((x + .5f) / W, (y + .5f) / H);
                const auto hit = ray ? Check::trace(*ray, false) : std::nullopt;
                if (!hit) {
                    colour.set(x, y, display(background));
                    continue;
                }
                const auto& [ball, strength, tilted, mapped] = row[hit->index];
                const glm::dvec3 p = glm::dvec3(ray->origin) + hit->t * glm::dvec3(ray->direction);
                const glm::dvec3 smooth = glm::normalize(p - glm::dvec3(centre(hit->index))), v = -glm::dvec3(ray->direction);
                const glm::dvec3 n = tilted ? bend(smooth, texel(tilt), 1) : smooth;
                const double band = std::acos(std::clamp(smooth.y, -1.0, 1.0)) / glm::pi<double>();
                auto lobes = ball.lobes;
                double coat = strength;
                glm::dvec3 c = lobes.coatRoughness >= 0 ? smooth : n;
                if (mapped && fault != CoatFault::even) {
                    const auto at = [&](std::size_t k) { return texel(maps[k].bands[band < .5 ? 0 : 1]); };
                    std::array<glm::vec4, render::MaterialLobes::mapCount> texels;
                    texels.fill(glm::vec4(1));
                    texels[3] = {1, .5f, 1, 1};
                    texels[7] = glm::vec4(at(1), 1);
                    lobes.coatRoughnessMap = 0; // Any map: the texel above is what it holds.
                    lobes = sampled(lobes, texels);
                    coat *= at(0).r;
                    c = bend(smooth, at(2), double(lobes.coatNormalScale));
                }
                if (fault == CoatFault::uncoated)
                    coat = 0;
                if (fault == CoatFault::follows)
                    lobes.coatRoughness = -1, c = n;
                if (fault == CoatFault::bumped)
                    c = n;
                const auto decoded = decode(pack(lobes));
                const glm::dvec3 t = glm::normalize(glm::dvec3(n.z, 0, -n.x));
                const glm::dvec3 axis = glm::normalize(t * std::cos(double(lobes.anisotropyRotation)) -
                                                       glm::cross(n, t) * std::sin(double(lobes.anisotropyRotation)));
                double rough = ball.roughness, stretch = 0;
                if (lobes.anisotropy > 0) {
                    const auto brush = gltfBrush(rough, double(lobes.anisotropy));
                    rough = std::sqrt(brush.alpha);
                    stretch = brush.stretch;
                }
                const glm::dvec3 base(ball.base);
                const double metal = ball.metal, nv = std::max(glm::dot(n, v), .001), cv = std::max(glm::dot(c, v), .001);
                // The mesh shadows its own far side from the sun. A lamp here casts no shadow.
                const double facing = glm::dot(smooth, sun);
                glm::dvec3 hdr = lamp || facing > 0 ? glm::dvec3(Check::sunRadiance) *
                                                          brdf(base, rough, metal, {n, axis, glm::cross(n, axis), c}, v,
                                                               sun, coat, stretch, decoded)
                                                    : glm::dvec3(0);
                const double e = sheenAlbedoAt(nv, decoded.sheenRoughness);
                hdr += glm::dvec3(Check::ambient) *
                       (base * (1 - metal) * (1 - decoded.transmission) * std::max(0.0, 1 - max3(decoded.sheen) * e) +
                        decoded.sheen * (e / std::max(1.0, e)));
                if (decoded.transmission > 0)
                    hdr += background * base * transmittedWeight(decoded, nv, rough, metal, coat, cv);
                colour.set(x, y, display(hdr));
                const bool edge = glm::dot(smooth, v) < .3 || glm::dot(n, v) < .1 || glm::dot(c, v) < .1 ||
                                  (mapped && (band < bandMargin || band > 1 - bandMargin || std::abs(band - .5) < bandMargin));
                // Blue: turned away from the sun, but with bumps that still face it. Only the shadow map
                // keeps the light out there.
                if (!edge && !(facing > -.05 && facing < .2))
                    mask.set(x, y, {float(hit->index + 1) / 255.f, 0, tilted && facing < 0 ? 1.f : 0.f});
            }
        colour.write(out);
        auto maskPath = out;
        mask.write(maskPath.replace_extension(".mask.ppm"));
    }
    // Which card each pixel shows, a little inside its edge.
    void facing(const fs::path& out) const {
        Image mask;
        const auto view = Check::rowView();
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x)
                if (const auto ray = view.camera.ray((x + .5f) / W, (y + .5f) / H))
                    for (std::size_t i = 0; i < cards(); ++i) {
                        const auto p = ray->origin - ray->direction * (ray->origin.z / ray->direction.z) - cardAt(i);
                        if (std::max(std::abs(p.x), std::abs(p.y)) < cardSide * .5f - .03f)
                            mask.set(x, y, {float(i + 1) / 255.f, 0, 0});
                    }
        mask.write(out);
    }
    void references(const fs::path& out) const {
        facing(out / "coat-facing.mask.ppm");
        reference(out / "coat.ppm");
        reference(out / "coat-lamp.ppm", true);
        reference(out / "coat-even.ppm", false, CoatFault::even);
        reference(out / "coat-uncoated.ppm", false, CoatFault::uncoated);
        reference(out / "coat-follows.ppm", false, CoatFault::follows);
        reference(out / "coat-bumped.ppm", false, CoatFault::bumped);
    }
};
} // namespace lobecheck
