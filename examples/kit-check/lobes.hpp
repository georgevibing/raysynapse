// SPDX-License-Identifier: MIT
// Material lobes on hardware (Quality::lobes). A sphere row with one lobe per sphere under one
// sun and a constant ambient, a white furnace in a uniform environment and a glass slab over a
// checker. Each frame has a CPU reference from engine/render/lobes.hpp. check.mjs --lobes
// compares them. Included by main.cpp.
#pragma once
#include <engine/device/pipeline.hpp>
#include <engine/materials/environment.hpp>
#include <engine/render/lobes.hpp>
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>

#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lobecheck {
using namespace engine;
namespace fs = std::filesystem;
constexpr unsigned W = 960, H = 540;

enum class Setup { row, row4, rowPages, rowTarget, rowOutput, rowOff, furnace, slab, slab4 };
struct Step {
    const char* name;
    Setup setup;
};
constexpr std::array steps{Step{"row", Setup::row},           Step{"row-4x", Setup::row4},
                           Step{"row-pages", Setup::rowPages},   Step{"row-target", Setup::rowTarget},
                           Step{"row-output", Setup::rowOutput}, Step{"row-off", Setup::rowOff},
                           Step{"furnace", Setup::furnace},      Step{"slab", Setup::slab},
                           Step{"slab-4x", Setup::slab4}};
inline bool isRow(Setup s) { return s != Setup::furnace && s != Setup::slab && s != Setup::slab4; }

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
        scene = b.finish();
    }

    render::Material& material(std::size_t node) { return scene.materials[scene.draws[node].material]; }
    void showRow(bool show) {
        for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
            const bool ball = i >= firstBall && i < firstBall + row.size();
            scene.nodes[i].visible = show ? (ball || i == toonNode) : !(ball || i == toonNode || i == controlNode);
        }
        scene.nodes[controlNode].visible = false;
    }
    static render::ViewInput rowView() {
        const glm::vec3 eye(0, .6f, 7.5f);
        return {.camera = {eye, glm::normalize(glm::vec3(0) - eye), .6f, float(W) / H, .1f, 40},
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
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view"};
        config.debug = debug;
        gpu::Quality quality{.photometric = true};
        quality.lobes = setup != Setup::rowOff;
        quality.shaders = {"toon"};
        if (setup == Setup::row4 || setup == Setup::slab4)
            quality.sceneSamples = 4;
        if (setup == Setup::rowPages)
            quality.shadowPages = 24;
        if (setup == Setup::rowOutput)
            quality.outputPass = true;
        if (setup == Setup::furnace) {
            if (!environment) {
                const std::vector<glm::vec3> uniform(64 * 32, furnaceRadiance);
                environment = std::make_unique<materials::Environment>(
                    materials::bakeEnvironment(64, 32, uniform, 32, 64));
            }
            quality.environment = environment.get();
        }
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (setup == Setup::rowPages) {
            render::shadows::Options options;
            options.directional = true;
            options.bias = .01f;
            pipeline->setShadowPages(options);
        }
        current = setup;
    }

    void draw(Setup setup) {
        const bool furnace = setup == Setup::furnace, slab = setup == Setup::slab || setup == Setup::slab4;
        const auto& balls = furnace ? white : row;
        for (std::size_t i = 0; i < balls.size(); ++i) {
            auto& m = material(firstBall + i);
            m.base = {balls[i].base, 1};
            m.metallic = balls[i].metal;
        }
        showRow(!slab);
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
        gpu::Effects effects{.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        const auto view = slab ? slabView() : rowView();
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
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view"};
        std::string json = "[";
        const auto attempt = [&](const char* name, gpu::Quality quality, bool hostMaterial = false) {
            quality.photometric = true;
            quality.lobes = true;
            std::string message = "accepted";
            const auto shader = material(firstBall + 1).shader;
            if (hostMaterial)
                material(firstBall + 1).shader = 0;
            try {
                gpu::Pipeline refused(scene, config, quality);
                if (hostMaterial)
                    refused.draw(rowView());
            } catch (const std::invalid_argument& e) {
                message = e.what();
            }
            material(firstBall + 1).shader = shader;
            std::string quoted;
            for (const char c : message)
                quoted += c == '"' ? std::string("\\\"") : std::string(1, c);
            json += std::string(json.size() > 1 ? "," : "") + "{\"name\":\"" + name + "\",\"message\":\"" + quoted + "\"}";
        };
        attempt("tracing", {.tracing = gpu::Tracing::automatic});
        attempt("sample-cutouts", {.sceneSamples = 4, .sampleCutouts = true});
        gpu::Quality host;
        host.shaders = {"toon"};
        attempt("host-material", host, true);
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
    void reference(Setup setup, const fs::path& out, bool broken = false) const {
        Image colour, mask;
        const bool furnace = setup == Setup::furnace, lobed = setup != Setup::rowOff;
        const auto& balls = furnace ? white : row;
        const auto view = rowView();
        const glm::dvec3 background = glm::dvec3(furnace ? furnaceRadiance : clear) * double(furnace ? furnaceExposure : 1);
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                const auto ray = view.camera.ray((x + .5f) / W, (y + .5f) / H);
                const auto hit = ray ? trace(*ray, furnace) : std::nullopt;
                if (!hit) {
                    colour.set(x, y, display(background));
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
                if (broken) { // Negative control: sheen and transmission ignored.
                    lobes.sheenColour = glm::vec3(0);
                    lobes.transmission = 0;
                }
                glm::dvec3 hdr = shade(balls[hit->index], n, v, lobed, furnace, lobes);
                if (furnace) {
                    // A uniform environment of the background radiance: the furnace bound only.
                    hdr = background;
                }
                if (lobed && !furnace)
                    hdr += passed(balls[hit->index], n, v, background, lobes);
                colour.set(x, y, display(hdr));
                const double l = glm::dot(n, glm::normalize(glm::dvec3(sunDirection)));
                const bool edge = glm::dot(n, v) < .3, terminator = l > -.05 && l < .2;
                if (!edge && (furnace || !terminator))
                    mask.set(x, y, {float(hit->index + 1) / 255.f, furnace ? 1.f : 0.f, 0});
            }
        colour.write(out);
        auto maskPath = out;
        mask.write(maskPath.replace_extension(".mask.ppm"));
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
