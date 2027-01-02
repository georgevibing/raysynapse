// SPDX-License-Identifier: MIT
// Eyes (MaterialLobes::iris) on hardware against raysynapse/render/lobes.hpp, pixel by pixel. Six corneas
// with stripes on the iris, so that an iris in the wrong place has the wrong colour:
//   plain     faces the camera
//   turned    looks away, up and aside
//   mirrored  a node with a negative scale
//   flipped   its texture runs the other way
//   wide      a wider pupil, an iris away from the middle of the texture and a normal map
//   painted   the same material without the cornea
// Steps:
//   eye, eye-4x, eye-pages, eye-cascades   one sun, a constant ambient
//   eye-lamp      the sun as a lamp far away, which takes the path of local lights
//   eye-spot      the sun as a spotlight with a shadow page
//   eye-even      an environment of one colour and no sun
//   eye-filtered  normal maps averaged over each pixel (Effects::filterNormals)
//   eye-late      painted eyes that get a cornea after the first frame
//   eye-off       a pipeline without lobes: all six are painted
// Included by main.cpp.
#pragma once
#include "lobes.hpp"

#include <raysynapse/render/lights.hpp>

namespace lobecheck {
// A square sRGB texture with its smaller copies, averaged as light. `bytes` holds the first level.
inline render::Texture averaged(std::string name, unsigned size, std::vector<std::uint8_t> bytes) {
    render::Texture t{std::move(name), size, size, 0, render::Format::srgb8, std::move(bytes)};
    const auto linear = [](double x) { return x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4); };
    const auto curve = [](double x) { return x <= .0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - .055; };
    std::vector<double> level;
    for (const auto byte : t.bytes)
        level.push_back(linear(byte / 255.0));
    for (t.levels = 1; size > 1; ++t.levels) {
        const std::size_t half = size / 2;
        std::vector<double> next(half * half * 4);
        for (std::size_t y = 0; y < half; ++y)
            for (std::size_t x = 0; x < half; ++x)
                for (std::size_t c = 0; c < 4; ++c) {
                    const auto at = [&](std::size_t u, std::size_t v) { return level[((2 * y + v) * size + 2 * x + u) * 4 + c]; };
                    next[(y * half + x) * 4 + c] = .25 * (at(0, 0) + at(1, 0) + at(0, 1) + at(1, 1));
                }
        for (const double x : next)
            t.bytes.push_back(std::uint8_t(std::lround(255 * curve(x))));
        level = std::move(next);
        size = unsigned(half);
    }
    return t;
}

enum EyeFlag : unsigned {
    eye4x = 1,
    eyePages = 2,
    eyeCascades = 4,
    eyeLamp = 8,
    eyeSpot = 16,
    eyeEven = 32,
    eyeFiltered = 64,
    eyeLate = 128,
    eyeOff = 256,
    eyeLid = 512,
};
struct EyeStep {
    const char* name;
    unsigned flags;
};
constexpr std::array eyeSteps{
    EyeStep{"eye", 0},
    EyeStep{"eye-4x", eye4x},
    EyeStep{"eye-pages", eyePages},
    EyeStep{"eye-cascades", eyeCascades},
    EyeStep{"eye-lamp", eyeLamp},
    EyeStep{"eye-spot", eyeSpot},
    EyeStep{"eye-even", eyeEven},
    EyeStep{"eye-filtered", eyeFiltered},
    EyeStep{"eye-late", eyeLate},
    EyeStep{"eye-off", eyeOff},
    EyeStep{"eye-lid", eyePages | eyeLid},
};
struct Eye {
    const char* name;
    glm::vec2 at;
    glm::vec2 turn{0}; // Radians up and aside.
    float mirror = 1, flip = 1;
    glm::vec2 centre{.5f};
    float iris = .2f, pupil = 0;
    bool mapped = false, cornea = true;
};
struct EyeCheck {
    static constexpr std::array eyes{
        Eye{.name = "plain", .at = {-.62f, .28f}},
        Eye{.name = "turned", .at = {0, .28f}, .turn = {-.25f, .5f}},
        Eye{.name = "mirrored", .at = {.62f, .28f}, .turn = {.2f, .4f}, .mirror = -1},
        Eye{.name = "flipped", .at = {-.62f, -.28f}, .turn = {.2f, -.4f}, .flip = -1},
        Eye{.name = "wide", .at = {0, -.28f}, .turn = {0, .3f}, .centre = {.4f, .55f}, .iris = .15f, .pupil = .6f, .mapped = true},
        Eye{.name = "painted", .at = {.62f, -.28f}, .turn = {-.25f, .5f}, .cornea = false},
    };
    static constexpr glm::vec3 camera{0, 0, 4}, sun{-.75f, .25f, .6f};
    static constexpr float fov = .29f, ambient = .1f, irradiance = 4, radius = .18f, reach = 1.25f, roughness = .4f;
    static constexpr std::array<std::uint8_t, 4> tilt{165, 105, 235, 255};

    fs::path root;
    bool debug = false;
    render::Scene scene;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<materials::Environment> room;
    int stripes = -1, map = -1;
    std::array<float, eyes.size()> side{}; // Tangent signs of the meshes.

    static glm::dvec3 paint(glm::dvec2 uv) {
        constexpr double turns = 2 * 3.14159265358979 / .04;
        return .35 + .25 * glm::sin(turns * glm::dvec3(uv.x, uv.y, .7 * (uv.x + uv.y)));
    }
    static render::MaterialLobes lobes(const Eye& e) {
        render::MaterialLobes l;
        l.ior = 1.336f;
        if (!e.cornea)
            return l;
        l.iris = e.iris;
        l.irisCentre = e.centre;
        l.pupil = e.pupil;
        return l;
    }
    // The point of the mesh `p` radii of the iris from the middle, and its slope.
    static double fall(glm::dvec2 p) {
        const auto s = render::MaterialLobes{}.corneaShape;
        const double r = glm::dot(p, p);
        return r * (s.x + r * (s.y + r * s.z));
    }
    static glm::dvec3 normal(glm::dvec2 p) {
        const auto s = render::MaterialLobes{}.corneaShape;
        const double r = glm::dot(p, p);
        return glm::normalize(glm::dvec3(p * (2 * (s.x + r * (2 * s.y + 3 * r * s.z))), 1));
    }
    static glm::dvec2 uv(const Eye& e, glm::dvec2 p) { return glm::dvec2(e.centre) + glm::dvec2(p.x * e.flip, -p.y) * double(e.iris); }
    static glm::mat4 place(const Eye& e, bool mirrored = true) {
        auto m = glm::translate(glm::mat4(1), glm::vec3(e.at, 0));
        m = glm::rotate(m, e.turn.y, glm::vec3(0, 1, 0));
        m = glm::rotate(m, e.turn.x, glm::vec3(1, 0, 0));
        return glm::scale(m, glm::vec3(radius * (mirrored ? e.mirror : 1), radius, radius));
    }
    // A board between the sun and each eye. Its edge crosses the middle of the eye and it lies on the side of -x
    // of this frame, whose z points to the sun.
    static constexpr float lid = .3f, lidAway = .35f;
    static glm::mat4 lidPlace(const Eye& e) {
        const auto way = glm::normalize(sun), side = glm::normalize(glm::vec3(1, 0, 0) - way * way.x);
        return glm::mat4(glm::vec4(side, 0), glm::vec4(glm::cross(way, side), 0), glm::vec4(way, 0), glm::vec4(glm::vec3(e.at, 0) + way * lidAway, 1));
    }
    // Where a ray from p towards `way` meets one of the boards, or infinity.
    static double boarded(glm::dvec3 p, glm::dvec3 way) {
        double nearest = std::numeric_limits<double>::infinity();
        for (const auto& e : eyes) {
            const auto place = glm::dmat4(lidPlace(e));
            const glm::dvec3 z(place[2]), from = glm::dvec3(place[3]) - p;
            const double t = glm::dot(from, z) / glm::dot(way, z);
            const auto at = t * way - from;
            const double x = glm::dot(at, glm::dvec3(place[0])), y = glm::dot(at, glm::dvec3(place[1]));
            if (t > 1e-6 && x <= 0 && x >= -lid && std::abs(y) <= lid)
                nearest = std::min(nearest, t);
        }
        return nearest;
    }
    static render::Geometry mesh(const Eye& e) {
        constexpr unsigned rings = 96, sectors = 128;
        render::Geometry g;
        const auto add = [&](glm::dvec2 p) { g.vertices.push_back({glm::vec3(p, -fall(p)), glm::vec3(normal(p)), glm::vec2(uv(e, p)), glm::vec4(0), glm::vec4(1)}); };
        add({0, 0});
        for (unsigned y = 1; y <= rings; ++y)
            for (unsigned x = 0; x < sectors; ++x) {
                const double a = 2 * 3.14159265358979 * x / sectors, r = double(reach) * y / rings;
                add({r * std::cos(a), r * std::sin(a)});
            }
        const auto at = [&](unsigned y, unsigned x) { return y ? 1 + (y - 1) * sectors + x % sectors : 0; };
        for (unsigned y = 0; y < rings; ++y)
            for (unsigned x = 0; x < sectors; ++x) {
                g.indices.insert(g.indices.end(), {at(y, x), at(y + 1, x), at(y + 1, x + 1)});
                if (y)
                    g.indices.insert(g.indices.end(), {at(y, x), at(y + 1, x + 1), at(y, x + 1)});
            }
        // Tangents and their sign from the engine, the exact normal from above.
        auto framed = g;
        render::recomputeFrames(framed);
        for (std::size_t i = 0; i < g.vertices.size(); ++i) {
            const auto n = g.vertices[i].normal, t = glm::vec3(framed.vertices[i].tangent);
            const auto along = glm::dvec3(double(e.flip) * n.z, 0, -double(e.flip) * n.x); // Where u grows on the slope.
            if (glm::dot(t, glm::vec3(along)) < 0)
                throw std::runtime_error("The engine's tangent runs against the texture");
            g.vertices[i].tangent = glm::vec4(glm::normalize(glm::vec3(along)), framed.vertices[i].tangent.w);
        }
        return g;
    }

    EyeCheck(const fs::path& directory, bool debugLayer) : root(directory), debug(debugLayer) {
        render::MeshBuilder b;
        for (std::size_t i = 0; i < eyes.size(); ++i) {
            const auto g = mesh(eyes[i]);
            side[i] = g.vertices[0].tangent.w;
            b.mesh(b.geometry(g), b.material({.name = eyes[i].name}), place(eyes[i], false));
        }
        const auto board = b.material({.name = "Board"});
        for (const auto& e : eyes)
            b.mesh(b.geometry(render::plane(lid, 2 * lid)), board, glm::translate(lidPlace(e), glm::vec3(-.5f * lid, 0, 0)));
        scene = b.finish();
        // A builder takes no mirrored node. A Stage draws one with its triangles the other way round.
        for (std::size_t i = 0; i < eyes.size(); ++i)
            if (const auto& draw = scene.draws[i]; eyes[i].mirror < 0) {
                scene.nodes[draw.node].local = scene.nodes[draw.node].world = place(eyes[i]);
                for (std::uint32_t k = 0; k < draw.indexCount; k += 3)
                    std::swap(scene.indices[draw.firstIndex + k + 1], scene.indices[draw.firstIndex + k + 2]);
            }
        constexpr unsigned size = 1024;
        std::vector<std::uint8_t> bytes;
        for (unsigned y = 0; y < size; ++y)
            for (unsigned x = 0; x < size; ++x) {
                const auto c = paint({(x + .5) / size, (y + .5) / size});
                for (int k = 0; k < 3; ++k)
                    bytes.push_back(std::uint8_t(std::lround(255 * (c[k] <= .0031308 ? 12.92 * c[k] : 1.055 * std::pow(c[k], 1 / 2.4) - .055))));
                bytes.push_back(255);
            }
        scene.textures.push_back(averaged("Stripes", size, std::move(bytes)));
        stripes = int(scene.textures.size() - 1);
        scene.textures.push_back({"Tilt", 1, 1, 1, render::Format::rgba8, {tilt.begin(), tilt.end()}});
        map = int(scene.textures.size() - 1);
    }
    static render::ViewInput view() {
        return {.camera = {camera, {0, 0, -1}, fov, float(W) / H, .1f, 20}, .width = W, .height = H,
                .sampling = render::Sampling::single, .jitter = false};
    }
    void release() { pipeline.reset(); }
    void draw(const EyeStep& step) {
        pipeline.reset();
        const auto flags = step.flags;
        for (std::size_t i = eyes.size(); i < scene.draws.size(); ++i)
            scene.nodes[scene.draws[i].node].visible = flags & eyeLid;
        const auto dress = [&](bool corneas) {
            for (std::size_t i = 0; i < eyes.size(); ++i) {
                const auto& e = eyes[i];
                auto& m = scene.materials[scene.draws[i].material];
                m = {.name = e.name, .roughness = roughness};
                m.albedo = stripes;
                m.normal = e.mapped ? map : -1;
                m.lobes = lobes(e);
                // The highlight of a tilted normal is another check's matter, and so is that of an environment.
                m.lobes.specular = e.mapped || flags & eyeEven ? 0.f : 1.f;
                if (!corneas)
                    m.lobes.iris = 0;
            }
        };
        dress(!(flags & eyeLate));
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.shadowResolution = 2048, .photometric = true};
        quality.lobes = !(flags & eyeOff);
        quality.sceneSamples = flags & eye4x ? 4 : 1;
        quality.shadowPages = flags & eyePages ? 24 : flags & (eyeCascades | eyeSpot) ? 4 : 0;
        if (flags & eyeSpot)
            quality.pageSize = 1024;
        if (flags & eyeEven) {
            if (!room)
                room = std::make_unique<materials::Environment>(
                    materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, glm::vec3(1)), 32, 64));
            quality.environment = room.get();
        }
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (flags & eyePages) {
            render::shadows::Options options;
            options.directional = true;
            options.bias = .002f;
            pipeline->setShadowPages(options);
        }
        if (flags & eyeCascades)
            pipeline->setSunCascades(3, 8);
        gpu::Lighting light;
        light.direction = glm::normalize(sun);
        light.radiance = glm::vec3(flags & (eyeEven | eyeLamp | eyeSpot) ? 0 : irradiance);
        light.ambient = glm::vec3(flags & eyeEven ? 0 : ambient);
        light.clear = {0, 0, 0, 1};
        if (flags & (eyeLamp | eyeSpot)) {
            const float distance = flags & eyeLamp ? 4000.f : 200.f;
            const auto way = glm::normalize(sun);
            render::lights::Light lamp{.position = way * distance, .intensity = glm::vec3(irradiance * distance * distance)};
            if (flags & eyeSpot)
                lamp.direction = -way, lamp.outer = .0075f, lamp.inner = .007f;
            pipeline->setLights(std::span(&lamp, 1), {.reconstructSpots = bool(flags & eyeSpot)});
            if (flags & eyeSpot) {
                render::shadows::Options options;
                options.lights = {0};
                options.divisions = 1;
                options.bias = .002f;
                pipeline->setShadowPages(options);
            }
        }
        gpu::Effects effects{.extent = 1.4f, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.bias = .001f;
        effects.penumbra = 0;
        effects.environmentScale = ambient;
        effects.filterNormals = bool(flags & eyeFiltered);
        auto input = view();
        if (flags & eyeLate) {
            pipeline->draw(input, light, effects);
            dress(true);
        }
        input.cut = true;
        pipeline->draw(input, light, effects);
    }

    // ---- CPU reference -----------------------------------------------------------------
    struct Reference {
        bool sunny = true, corneas = true, lobed = true; // Without lobes: the stock surface.
        double handed = 1; // Minus one: a control that takes the texture for its mirror image.
        int lid = 0;       // One: the boards stand. Two: a control that looks for them from the pixel alone.
    };
    // Red of the mask is the eye, counted from one.
    void reference(const fs::path& out, Reference how) const {
        using namespace render::lobes;
        Image colour, mask;
        const auto input = view();
        const glm::dvec3 l = glm::normalize(glm::dvec3(sun));
        struct Hit {
            std::size_t eye;
            glm::dvec2 p;
        };
        std::array<glm::dmat4, eyes.size()> world, local;
        std::array<Decoded, eyes.size()> decoded;
        for (std::size_t i = 0; i < eyes.size(); ++i) {
            world[i] = glm::dmat4(place(eyes[i])), local[i] = glm::inverse(world[i]);
            auto m = lobes(eyes[i]);
            m.specular = eyes[i].mapped || !how.sunny ? 0.f : 1.f;
            if (!how.corneas)
                m.iris = 0;
            decoded[i] = decode(pack(how.lobed ? m : render::MaterialLobes{}));
        }
        const auto hit = [&](double x, double y) {
            std::optional<Hit> best;
            const auto ray = input.camera.ray(float(x / W), float(y / H));
            for (std::size_t i = 0; i < eyes.size() && !best; ++i) { // They stand side by side.
                const glm::dvec3 o = local[i] * glm::dvec4(ray->origin, 1), d = local[i] * glm::dvec4(ray->direction, 0);
                const auto over = [&](double t) { const auto p = o + t * d; return p.z + fall(p); };
                // Steps to the first crossing, then halves.
                const double middle = -glm::dot(o, d) / glm::dot(d, d), step = .02 / glm::length(d);
                for (double t = middle - 2.5 / glm::length(d); t < middle + 2.5 / glm::length(d); t += step) {
                    if (!(over(t) > 0 && over(t + step) <= 0))
                        continue;
                    double low = t, high = t + step;
                    for (int k = 0; k < 50; ++k)
                        (over(.5 * (low + high)) > 0 ? low : high) = .5 * (low + high);
                    const glm::dvec2 p = o + low * d;
                    if (glm::length(p) < reach)
                        best = Hit{i, p};
                    break;
                }
            }
            return best;
        };
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                const auto here = hit(x + .5, y + .5);
                if (!here)
                    continue;
                const auto& e = eyes[here->eye];
                const auto& lobe = decoded[here->eye];
                const auto p = here->p;
                const auto flat = normal(p);
                const glm::dvec3 up(world[here->eye] * glm::dvec4(flat / double(radius), 0)); // Scales by one number, or its negative.
                const auto n = glm::normalize(up);
                const auto t = glm::normalize(glm::dvec3(world[here->eye] * glm::dvec4(double(e.flip) * flat.z, 0, -double(e.flip) * flat.x, 0)));
                // Down the slope where the texture's v grows.
                const auto down = glm::dvec3(world[here->eye] * glm::dvec4(glm::cross(flat, glm::dvec3(flat.z, 0, -flat.x)) * -1., 0));
                const double handed = (glm::dot(glm::cross(n, t), down) < 0 ? -1 : 1) * how.handed;
                const glm::dvec3 v = glm::normalize(-glm::dvec3(input.camera.ray(float((x + .5) / W), float((y + .5) / H))->direction));
                const auto at = uv(e, p);
                Frame frame{.n = n, .t = t, .b = glm::cross(n, t)};
                auto base = paint(at);
                const auto texel = glm::dvec3(tilt[0], tilt[1], tilt[2]) / 255. * 2. - 1.;
                const double sign = side[here->eye] * (e.mirror < 0 ? -1 : 1);
                if (e.mapped)
                    frame.n = glm::normalize(t * texel.x + glm::cross(n, t) * (texel.y * sign) + n * texel.z);
                double even = 1;
                if (lobe.iris > 0) {
                    frame.iris = irisSeen(lobe, at, n, t, handed, v);
                    const double share = frame.iris.share;
                    if (share > 0) {
                        base = glm::mix(base, paint(irisTexture(lobe, frame.iris.at)), share);
                        if (e.mapped)
                            frame.iris.relief = glm::normalize(glm::dvec3(texel.x, texel.y * sign * handed, texel.z));
                        frame.n = glm::normalize(glm::mix(frame.n, n, share));
                        even = glm::mix(1., irisEven(lobe, frame.iris.at), share);
                    }
                }
                glm::dvec3 hdr = base * (double(ambient) * even);
                if (how.sunny) {
                    auto light = brdf(base, roughness, 0, frame, v, l, 0, 0, lobe);
                    if (how.lid) {
                        // The light on the iris crossed the cornea elsewhere, so it has a shadow of its own.
                        const auto middle = glm::dvec3(e.at, 0);
                        const glm::dvec3 surface(world[here->eye] * glm::dvec4(p, -fall(p), 1));
                        glm::dvec3 iris(0), in = surface;
                        if (const auto& seen = frame.iris; seen.share > 0) {
                            glm::dvec2 entry(0);
                            const double share = irisLight(lobe, seen.at, seen.relief, {glm::dot(seen.x, l), glm::dot(seen.y, l), glm::dot(seen.z, l)}, &entry);
                            iris = base * (seen.share * share * (1 - smoothFresnel(std::max(glm::dot(frame.n, v), .001), lobe.ior)) / pi);
                            if (how.lid == 1)
                                in = middle + double(radius) * (seen.x * entry.x + seen.y * entry.y - seen.z * fall(entry));
                        }
                        const auto open = [&](glm::dvec3 q) { return std::isinf(boarded(q, l)) ? 1. : 0.; };
                        light = (light - iris) * open(surface) + iris * open(in);
                    }
                    hdr += double(irradiance) * light;
                }
                colour.set(x, y, display(hdr));
                // Three pixels in from every outline.
                bool inside = true;
                for (const auto& [a, b] : {std::pair{-3, 0}, {3, 0}, {0, -3}, {0, 3}, {-3, -3}, {3, 3}, {-3, 3}, {3, -3}}) {
                    const auto next = hit(x + .5 + a, y + .5 + b);
                    inside = inside && next && next->eye == here->eye && glm::length(next->p - p) < .2;
                }
                // No eye shows behind a board.
                if (how.lid)
                    inside = inside && std::isinf(boarded(glm::dvec3(camera), -v));
                if (inside)
                    mask.set(x, y, {float(here->eye + 1) / 255.f, 0, 0});
            }
        colour.write(out);
        auto maskPath = out;
        mask.write(maskPath.replace_extension(".mask.ppm"));
    }
    void references(const fs::path& out) const {
        reference(out / "eye.ppm", {});
        reference(out / "eye-even.ppm", {.sunny = false});
        reference(out / "eye-painted.ppm", {.corneas = false});
        reference(out / "eye-stock.ppm", {.corneas = false, .lobed = false});
        reference(out / "eye-lid.ppm", {.lid = 1});
        reference(out / "eye-lid-flat.ppm", {.lid = 2});
        reference(out / "eye-handed.ppm", {.handed = -1});
        std::ofstream names(out / "eye-names.json");
        names << '[';
        for (std::size_t i = 0; i < eyes.size(); ++i)
            names << (i ? "," : "") << '"' << eyes[i].name << '"';
        names << ']';
    }
};
} // namespace lobecheck
