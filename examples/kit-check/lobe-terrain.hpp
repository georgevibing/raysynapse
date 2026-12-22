// SPDX-License-Identifier: MIT
// Material lobes on a layered terrain in one pipeline and one pass (S6 final merge round). The
// terrain program binds its layers in bind group 2 (WebGPU) and the MAPS table (D3D12), where
// the lobed program reads the scene-colour copy; both must hold the right one at each draw.
// Four row spheres (stock, sheen, anisotropy, specular) stand on a layered terrain, with a thick
// glass globe and a clear pane (transmission 1, specular 0, roughness 0, thickness 0) in front
// of it. The terrain is one chunk whose centre lies nearer than the spheres (terrain draws
// first) or farther (lobed draws first). Each order runs at 1 and 4 samples, with the sun map
// and with cascades, as three frames: everything, without the pane, and the terrain alone with
// Quality::lobes off. The fog frames repeat the first order with volumetric fog; the ridge
// frames light the spheres from the side, behind a ridge of the terrain and without it.
// check.mjs --lobes compares them (lobes.mjs, checkGround). Included by main.cpp.
#pragma once
#include "layers.hpp"
#include "lobes.hpp"

#include <engine/render/terrain.hpp>

#include <sstream>

namespace lobecheck {
enum GroundFlag : unsigned {
    terrainFirst = 1,
    msaa = 2,
    cascades = 4,
    withPane = 8,
    withObjects = 16,
    lobesOffFlag = 32,
    foggedFlag = 64,
    ridgeFlag = 128,
    flatRidgeFlag = 256,
    tintedPane = 512,
    overhead = 1024,
    densityFlag = 2048, // Lighting::fogDensity instead of volumetric fog.
    localPages = 4096   // A point light with shadow pages (Quality::shadowPages 24).
};
struct GroundStep {
    std::string name;
    unsigned flags;
};
inline std::vector<GroundStep> groundSteps() {
    std::vector<GroundStep> out;
    for (const unsigned order : {unsigned(terrainFirst), 0u})
        for (const unsigned samples : {0u, unsigned(msaa)})
            for (const unsigned sun : {0u, unsigned(cascades)}) {
                const std::string name = std::string("ground-") + (order ? "terrain-first" : "lobed-first") +
                                         (samples ? "-4x" : "") + (sun ? "-cascades" : "");
                const unsigned base = order | samples | sun;
                out.push_back({name, base | withObjects | withPane});
                out.push_back({name + "-bare", base | withObjects});
                out.push_back({name + "-alone", base | lobesOffFlag});
            }
    // Control for the pane comparison: the pane tinted to 85%. The first control, the stock 4%
    // reflectance, moved the frame by at most 2 codes (it dims what passes about as much as it
    // reflects) and could not fail; this one replaced it after that run.
    out.push_back({"ground-pane-tinted", terrainFirst | withObjects | withPane | tintedPane});
    out.push_back({"ground-fog", terrainFirst | withObjects | withPane | foggedFlag});
    out.push_back({"ground-fog-bare", terrainFirst | withObjects | foggedFlag});
    out.push_back({"ground-fog-cascades", terrainFirst | withObjects | withPane | foggedFlag | cascades});
    out.push_back({"ground-fog-cascades-bare", terrainFirst | withObjects | foggedFlag | cascades});
    // Added in the GPU skinning round: fog at 4 samples and with a local light's shadow pages,
    // and the distance fog of Lighting::fogDensity.
    out.push_back({"ground-fog-4x", terrainFirst | withObjects | withPane | foggedFlag | msaa});
    out.push_back({"ground-fog-4x-bare", terrainFirst | withObjects | foggedFlag | msaa});
    out.push_back({"ground-fog-pages", terrainFirst | withObjects | withPane | foggedFlag | localPages});
    out.push_back({"ground-fog-pages-bare", terrainFirst | withObjects | foggedFlag | localPages});
    out.push_back({"ground-density", terrainFirst | withObjects | withPane | densityFlag});
    out.push_back({"ground-density-bare", terrainFirst | withObjects | densityFlag});
    // Shadows on the terrain, seen from behind: from the row camera the spheres hide their own.
    out.push_back({"ground-shadows", terrainFirst | withObjects | withPane | overhead});
    out.push_back({"ground-shadows-alone", terrainFirst | lobesOffFlag | overhead});
    out.push_back({"ground-ridge", terrainFirst | withObjects | ridgeFlag});
    out.push_back({"ground-ridge-flat", terrainFirst | withObjects | ridgeFlag | flatRidgeFlag});
    return out;
}

struct GroundCheck {
    // One chunk of 64 quads at 50 cm: 32 m square, flat at the spheres' feet.
    static constexpr std::uint32_t samples = 65;
    static constexpr float spacing = .5f, groundY = -radius, side = (samples - 1) * spacing;
    static constexpr glm::vec3 nearOrigin{-16, groundY, -13}, farOrigin{-16, groundY, -28};
    static constexpr std::size_t shown = 4; // Row spheres 0 to 3.
    static constexpr glm::vec3 paneCentre{2.8f, .2f, .4f};
    static constexpr float paneWidth = 1.5f, paneHeight = 1.4f;
    static constexpr glm::vec3 ridgeSun{.9f, .3f, .2f}; // Towards the sun in the ridge frames.
    static constexpr float ridgeX = 3.3f, ridgeTop = 4, ridgeWidth = .8f;
    static constexpr float fogExtinction = .04f;
    static glm::vec3 globeCentre() { return centre(4); }
    static render::ViewInput overheadView() {
        // From behind the spheres, where their shadows fall. The pane shows its back and is culled.
        const glm::vec3 eye(0, 4.5f, -7), target(0, -.5f, -.5f);
        return {.camera = {eye, glm::normalize(target - eye), .8f, float(W) / H, .1f, 60},
                .width = W, .height = H, .sampling = render::Sampling::single, .jitter = false};
    }
    static render::ViewInput viewFor(unsigned flags) { return flags & overhead ? overheadView() : Check::rowView(); }

    fs::path root;
    bool debug = false;
    render::Scene scene;
    std::vector<Ball> row = balls(false);
    std::vector<float> flat = std::vector<float>(std::size_t(samples) * samples, 0.f), raised = ridge();
    std::vector<std::uint8_t> weights = stripes();
    render::TerrainLayers layers = layers::courtyard();
    render::Terrain nearGround{{samples, samples, spacing, nearOrigin, flat, {}, 1, weights}, {.chunk = 64, .chunks = 4}};
    render::Terrain farGround{{samples, samples, spacing, farOrigin, flat, {}, 1, weights}, {.chunk = 64, .chunks = 4}};
    render::Terrain ridgeGround{{samples, samples, spacing, nearOrigin, raised, {}, 1, weights},
                                {.chunk = 64, .chunks = 4}};
    std::unique_ptr<render::TerrainScene> nearScene, farScene, ridgeScene;
    std::uint32_t nearMaterial = 0, farMaterial = 0, ridgeMaterial = 0;
    std::size_t firstBall = 0, globeNode = 0, paneNode = 0, tintedNode = 0;
    std::optional<unsigned> current;
    std::string log; // One JSON line a frame: the draw order the queue sorts.

    static std::vector<float> ridge() {
        std::vector<float> m;
        for (std::uint32_t r = 0; r < samples; ++r)
            for (std::uint32_t c = 0; c < samples; ++c) {
                const float x = nearOrigin.x + float(c) * spacing - ridgeX;
                m.push_back(ridgeTop * std::exp(-x * x / (2 * ridgeWidth * ridgeWidth)));
            }
        return m;
    }
    // Paving, gravel, moss and sand in 3 m stripes across x, blended at their borders, so a
    // terrain moved along z or x shows other texels.
    static std::vector<std::uint8_t> stripes() {
        std::vector<std::uint8_t> w;
        for (std::uint32_t r = 0; r < samples; ++r)
            for (std::uint32_t c = 0; c < samples; ++c) {
                const float u = float(c + r / 3) * spacing / 3;
                const auto k = std::uint32_t(u) % 4, next = (k + 1) % 4;
                const float f = std::clamp((u - std::floor(u) - .75f) * 4, 0.f, 1.f);
                std::array<std::uint8_t, 4> v{0, 0, 0, 0};
                v[k] = std::uint8_t(std::lround(255 * (1 - f)));
                v[next] = std::uint8_t(v[next] + std::lround(255 * f));
                w.insert(w.end(), v.begin(), v.end());
            }
        return w;
    }

    GroundCheck(const fs::path& directory, bool debugLayer) : root(directory), debug(debugLayer) {
        render::MeshBuilder b;
        const auto sphere = b.geometry(render::sphere(radius, 192, 96));
        for (std::size_t i = 0; i < shown; ++i) {
            render::Material m{.name = row[i].name, .base = {row[i].base, 1}, .roughness = row[i].roughness,
                               .metallic = row[i].metal};
            m.lobes = row[i].lobes;
            const auto node = b.mesh(sphere, b.material(m), glm::translate(glm::mat4(1), centre(i))).index();
            if (i == 0)
                firstBall = node;
        }
        render::Material globe{.name = "Globe", .base = {1, 1, 1, 1}, .roughness = 0};
        globe.lobes.transmission = 1;
        globe.lobes.thickness = .4f;
        globeNode = b.mesh(sphere, b.material(globe), glm::translate(glm::mat4(1), globeCentre())).index();
        render::Material pane{.name = "Clear pane", .base = {1, 1, 1, 1}, .roughness = 0};
        pane.lobes.transmission = 1;
        pane.lobes.specular = 0; // No reflection: the pane passes the scene behind it unchanged.
        const auto quad = b.geometry(render::plane(paneWidth, paneHeight));
        paneNode = b.mesh(quad, b.material(pane), glm::translate(glm::mat4(1), paneCentre)).index();
        pane.name = "Tinted pane";
        pane.base = {.85f, .85f, .85f, 1};
        tintedNode = b.mesh(quad, b.material(pane), glm::translate(glm::mat4(1), paneCentre)).index();
        scene = b.finish();
        const auto add = [&](const char* name) {
            scene.materials.push_back({.name = name, .roughness = 1, .shader = 0});
            return std::uint32_t(scene.materials.size() - 1);
        };
        nearMaterial = add("Ground near");
        farMaterial = add("Ground far");
        ridgeMaterial = add("Ground ridge");
        nearScene = std::make_unique<render::TerrainScene>(scene, nearGround, nearMaterial);
        farScene = std::make_unique<render::TerrainScene>(scene, farGround, farMaterial);
        ridgeScene = std::make_unique<render::TerrainScene>(scene, ridgeGround, ridgeMaterial);
    }

    void release(std::unique_ptr<gpu::Pipeline>& pipeline) {
        pipeline.reset();
        current.reset();
    }

    void use(unsigned flags, std::unique_ptr<gpu::Pipeline>& pipeline) {
        const unsigned key = flags & (msaa | cascades | lobesOffFlag | foggedFlag | localPages);
        if (current == key && pipeline)
            return;
        pipeline.reset();
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.photometric = true};
        quality.lobes = !(flags & lobesOffFlag);
        quality.shaders = {std::string(gpu::terrainLayersShader)};
        if (flags & msaa)
            quality.sceneSamples = 4;
        if (flags & cascades)
            quality.shadowPages = 4;
        if (flags & foggedFlag)
            quality.fogTile = 8;
        if (flags & localPages)
            quality.shadowPages = 24;
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (flags & cascades)
            pipeline->setSunCascades(3, 40);
        if (flags & localPages) {
            // A warm point light above and behind the pane, its shadow in pages.
            const render::lights::Light lamp{.position = {1.5f, 2.5f, -1.5f}, .range = 8, .intensity = {6, 4.5f, 3}};
            pipeline->setLights(std::span(&lamp, 1));
            render::shadows::Options options;
            options.lights = {0};
            pipeline->setShadowPages(options);
        }
        (void)pipeline->setTerrainLayers(nearMaterial, layers, nearGround);
        (void)pipeline->setTerrainLayers(farMaterial, layers, farGround);
        (void)pipeline->setTerrainLayers(ridgeMaterial, layers, ridgeGround);
        current = key;
    }

    void draw(unsigned flags, std::unique_ptr<gpu::Pipeline>& pipeline) {
        const bool objects = flags & withObjects, ridged = flags & ridgeFlag;
        for (std::size_t i = 0; i < shown; ++i)
            scene.nodes[firstBall + i].visible = objects;
        scene.nodes[globeNode].visible = objects && !ridged;
        scene.nodes[paneNode].visible = objects && (flags & withPane) && !(flags & tintedPane);
        scene.nodes[tintedNode].visible = objects && (flags & withPane) && (flags & tintedPane);
        use(flags, pipeline);
        const auto view = viewFor(flags);
        auto* active = ridged ? (flags & flatRidgeFlag ? nearScene.get() : ridgeScene.get())
                       : flags & terrainFirst ? nearScene.get()
                                              : farScene.get();
        // The three grounds are the last nodes of the scene.
        for (std::size_t n = nearScene->firstNode(); n < scene.nodes.size(); ++n)
            scene.nodes[n].visible = false;
        (void)active->update(view.camera, H);
        (void)active->sync(*pipeline);
        record(flags, *active, view);

        gpu::Lighting light;
        light.direction = ridged ? ridgeSun : Check::sunDirection;
        light.radiance = Check::sunRadiance;
        light.ambient = Check::ambient;
        light.clear = {Check::clear, 1};
        gpu::Effects effects{.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        if (flags & foggedFlag)
            effects.fog.extinction = fogExtinction;
        if (flags & densityFlag) {
            light.fogDensity = fogExtinction;
            light.fogColor = {.5f, .55f, .6f};
        }
        pipeline->draw(view, light, effects);
    }

    // The queue sorts opaque draws by the view depth of their bounds' centre.
    void record(unsigned flags, const render::TerrainScene& t, const render::ViewInput& view) {
        const glm::vec3 eye = view.camera.eye, forward = view.camera.forward;
        float terrain = -1;
        for (std::uint32_t s = 0; s < nearGround.slots(); ++s) // The same for every ground.
            if (scene.nodes[t.firstNode() + s].visible) {
                const auto& d = scene.draws[t.firstDraw() + s];
                terrain = glm::dot((d.minimum + d.maximum) * .5f - eye, forward);
            }
        float nearest = 1e9f, farthest = 0;
        for (std::size_t i = 0; i < shown; ++i) {
            const float depth = glm::dot(centre(i) - eye, forward);
            nearest = std::min(nearest, depth);
            farthest = std::max(farthest, depth);
        }
        std::ostringstream line;
        line << "{\"flags\":" << flags << ",\"terrain\":" << terrain << ",\"nearest\":" << nearest
             << ",\"farthest\":" << farthest << "}";
        log += (log.empty() ? "[" : ",") + line.str();
    }
    std::string describe() const { return log.empty() ? "[]" : log + "]"; }

    // ---- The mask: which pixels each comparison reads -------------------------------------
    // Red: 50 inside the pane, 4 px from its edges; 60 terrain away from every object and its
    // shadow. Green: 70 + k where the terrain lies in object k's shadow core (spheres 0 to 3,
    // the globe 4, the pane 5) and nothing but the clear pane is in front. Blue: 1 where the
    // view meets the terrain.
    struct Hit {
        bool ground = false, pane = false, object = false;
        glm::dvec3 point{0};
    };
    static bool sphereHit(glm::dvec3 o, glm::dvec3 d, glm::dvec3 c, double r) {
        const glm::dvec3 q = o - c;
        const double b = glm::dot(q, d), k = glm::dot(q, q) - r * r, disc = b * b - k;
        return disc >= 0 && -b + std::sqrt(disc) > 0;
    }
    static bool paneHit(glm::dvec3 o, glm::dvec3 d, double grow) {
        if (std::abs(d.z) < 1e-9)
            return false;
        const double t = (double(paneCentre.z) - o.z) / d.z;
        if (t <= 0)
            return false;
        const glm::dvec3 p = o + t * d;
        return std::abs(p.x - paneCentre.x) <= paneWidth / 2 + grow && std::abs(p.y - paneCentre.y) <= paneHeight / 2 + grow;
    }
    static glm::dvec3 objectCentre(std::size_t k) { return glm::dvec3(k < shown ? centre(k) : globeCentre()); }
    Image mask(bool nearOrder, const render::ViewInput& view = Check::rowView()) const {
        const glm::dvec3 origin = glm::dvec3(nearOrder ? nearOrigin : farOrigin);
        const glm::dvec3 sun = glm::normalize(glm::dvec3(Check::sunDirection));
        std::vector<std::uint8_t> pane(W * H), inside(W * H);
        std::vector<Hit> hits(W * H);
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                const auto ray = view.camera.ray((x + .5f) / W, (y + .5f) / H);
                if (!ray)
                    continue;
                const glm::dvec3 o(ray->origin), d(ray->direction);
                auto& h = hits[y * W + x];
                h.pane = paneHit(o, d, 0);
                for (std::size_t k = 0; k < shown + 1; ++k)
                    h.object = h.object || sphereHit(o, d, objectCentre(k), radius * 1.2);
                if (d.y < 0) {
                    const double t = (groundY - o.y) / d.y;
                    h.point = o + t * d;
                    const double m = 1; // Metres from the terrain's edges and skirts.
                    h.ground = h.point.x > origin.x + m && h.point.x < origin.x + side - m &&
                               h.point.z > origin.z + m && h.point.z < origin.z + side - m;
                }
                pane[y * W + x] = h.pane;
            }
        // The pane 4 px in from its edges, and the band 6 px around them.
        const auto all = [&](int x, int y, int r, bool want) {
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    const int u = std::clamp(x + dx, 0, int(W) - 1), v = std::clamp(y + dy, 0, int(H) - 1);
                    if (bool(pane[std::size_t(v) * W + std::size_t(u)]) != want)
                        return false;
                }
            return true;
        };
        Image out;
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                const auto& h = hits[y * W + x];
                const bool interior = all(int(x), int(y), 4, true), clearOfPane = all(int(x), int(y), 6, false);
                float red = 0, green = 0, blue = h.ground ? 1 / 255.f : 0;
                if (interior && !h.object)
                    red = 50 / 255.f;
                if (h.ground && !h.object && (interior || clearOfPane)) {
                    bool shaded = paneHit(h.point, sun, .15);
                    for (std::size_t k = 0; k < shown + 1; ++k)
                        shaded = shaded || sphereHit(h.point, sun, objectCentre(k), radius * 1.3);
                    if (!shaded && clearOfPane)
                        red = 60 / 255.f;
                    int core = -1;
                    for (std::size_t k = 0; k < shown + 1; ++k)
                        if (sphereHit(h.point, sun, objectCentre(k), radius * .6))
                            core = int(k);
                    if (core < 0 && paneHit(h.point, sun, -.15))
                        core = 5;
                    if (core >= 0)
                        green = float(70 + core) / 255.f;
                }
                out.set(x, y, {red, green, blue});
            }
        return out;
    }
};
} // namespace lobecheck
