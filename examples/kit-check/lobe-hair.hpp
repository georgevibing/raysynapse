// SPDX-License-Identifier: MIT
// Hair (MaterialLobes::hair) on hardware against raysynapse/render/hair.hpp, pixel by pixel. Six balls, where
// the way through the ball says how much hair the light crosses, and a card with nothing round it:
//   plain     strands along the texture's v
//   turned    a node that is turned, and hairRotation
//   mirrored  a node with a negative scale
//   wound     triangles that run against their normals, as hair cards often do
//   mapped    a map of strand directions, a normal map and an occlusion map
//   smooth    a material without hair
//   card      a single flat card, seen and lit at an angle. No hair lies in front of it
// A clear coat on one of them changes nothing, because hair has none.
// Steps:
//   hair, hair-4x, hair-pages, hair-cascades   one sun from the front and the side, a constant ambient
//   hair-lamp       the sun as a lamp far away without a shadow, where the renderer guesses the depth
//   hair-spot       the sun as a spotlight with a shadow page
//   hair-point      a point light nearby with six shadow pages
//   hair-behind, hair-behind-pages, hair-behind-spot   a sun behind the balls
//   hair-even       an environment of one colour and no sun
//   hair-filtered   normal maps averaged over each pixel (Effects::filterNormals)
//   hair-late       balls that get hair after the first frame
//   hair-off        a pipeline without lobes: hair is a brushed surface
//   hair-brushed    the same brushed surface, set by hand
//   hair-disabled   Effects::disableLobes
//   hair-outline, hair-outline-lamp   three cards seen almost edge-on, below a bright sky and below a lamp:
//       the first shows its outer side, the second its inner side, as hair past the outline of a head does,
//       and the third is the second with its normals turned over, so that its outer side looks down
// Included by main.cpp.
#pragma once
#include "lobe-eye.hpp"

#include <raysynapse/render/hair.hpp>

namespace lobecheck {
enum HairFlag : unsigned {
    hair4x = 1,
    hairPaged = 2,
    hairCascades = 4,
    hairLamp = 8,
    hairSpot = 16,
    hairPoint = 32,
    hairBehind = 64,
    hairRoom = 128,
    hairFiltered = 256,
    hairLate = 512,
    hairOff = 1024,
    hairBrushed = 2048,
    hairDisabled = 4096,
    hairOutline = 8192,
};
struct HairStep {
    const char* name;
    unsigned flags;
};
constexpr std::array hairSteps{
    HairStep{"hair", 0},
    HairStep{"hair-4x", hair4x},
    HairStep{"hair-pages", hairPaged},
    HairStep{"hair-cascades", hairCascades},
    HairStep{"hair-lamp", hairLamp},
    HairStep{"hair-spot", hairSpot},
    HairStep{"hair-point", hairPoint},
    HairStep{"hair-behind", hairBehind},
    HairStep{"hair-behind-pages", hairBehind | hairPaged},
    HairStep{"hair-behind-spot", hairBehind | hairSpot},
    HairStep{"hair-even", hairRoom},
    HairStep{"hair-filtered", hairFiltered},
    HairStep{"hair-late", hairLate},
    HairStep{"hair-off", hairOff},
    HairStep{"hair-brushed", hairOff | hairBrushed},
    HairStep{"hair-disabled", hairDisabled},
    HairStep{"hair-outline", hairOutline},
    HairStep{"hair-outline-lamp", hairOutline | hairLamp},
};
struct HairBall {
    const char* name;
    glm::vec2 at;
    glm::vec3 colour;
    glm::vec2 turn{0}; // Radians up and aside.
    float rotation = 0, mirror = 1;
    bool wound = false, mapped = false, hair = true, card = false;
};
struct HairCheck {
    static constexpr std::array balls{
        HairBall{.name = "plain", .at = {-.62f, .28f}, .colour = {.3f, .12f, .05f}},
        HairBall{.name = "turned", .at = {0, .28f}, .colour = {.7f, .5f, .3f}, .turn = {.4f, .5f}, .rotation = .8f},
        HairBall{.name = "mirrored", .at = {.62f, .28f}, .colour = {.3f, .12f, .05f}, .turn = {-.3f, .4f}, .rotation = -.5f, .mirror = -1},
        HairBall{.name = "wound", .at = {-.62f, -.28f}, .colour = {.7f, .5f, .3f}, .rotation = 1.2f, .wound = true},
        HairBall{.name = "mapped", .at = {0, -.28f}, .colour = {.45f, .25f, .12f}, .rotation = .3f, .mapped = true},
        HairBall{.name = "smooth", .at = {.62f, -.28f}, .colour = {.3f, .12f, .05f}, .hair = false},
        HairBall{.name = "card", .at = {-.95f, 0}, .colour = {.7f, .5f, .3f}, .turn = {0, .5f}, .card = true},
    };
    static constexpr glm::vec3 camera{0, 0, 4}, sun{-.75f, .25f, .6f}, behind{.45f, .3f, -.8f};
    static constexpr float fov = .29f, ambient = .1f, irradiance = 4, radius = .18f, reach = .06f, roughness = .3f, lampAway = 3;
    static constexpr glm::vec2 cardSize{.075f, .3f}; // Half of it.
    static constexpr std::array<std::uint8_t, 4> tilt{150, 110, 247, 255}, way{215, 45, 255, 255}, orm{140, 255, 0, 255};

    fs::path root;
    bool debug = false;
    render::Scene scene;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<materials::Environment> room, dusk; // One colour, and a bright sky over dark ground.
    render::Scene edges;
    int normalMap = -1, wayMap = -1, ormMap = -1;
    float side = 1; // Tangent sign of the mesh.

    static render::MaterialLobes lobes(const HairBall& b) {
        render::MaterialLobes l;
        l.ior = 1.55f;
        if (!b.hair)
            return l;
        l.hair = reach;
        l.hairAcross = .35f;
        l.hairTilt = .06f;
        l.hairRotation = b.rotation;
        return l;
    }
    static glm::mat4 place(const HairBall& b, bool mirrored = true) {
        auto m = glm::translate(glm::mat4(1), glm::vec3(b.at, 0));
        m = glm::rotate(m, b.turn.y, glm::vec3(0, 1, 0));
        m = glm::rotate(m, b.turn.x, glm::vec3(1, 0, 0));
        return glm::scale(m, glm::vec3(radius * (mirrored ? b.mirror : 1), radius, radius));
    }
    // A ball whose texture goes round it with u and down with v.
    static render::Geometry mesh() {
        constexpr unsigned rows = 128, columns = 256;
        render::Geometry g;
        for (unsigned y = 0; y <= rows; ++y)
            for (unsigned x = 0; x <= columns; ++x) {
                const double u = double(x) / columns, v = double(y) / rows, a = 2 * 3.14159265358979 * u, t = 3.14159265358979 * v;
                const glm::vec3 n(std::sin(t) * std::sin(a), std::cos(t), std::sin(t) * std::cos(a));
                g.vertices.push_back({n, n, {float(u), float(v)}, glm::vec4(0), glm::vec4(1)});
            }
        const auto at = [&](unsigned y, unsigned x) { return y * (columns + 1) + x; };
        for (unsigned y = 0; y < rows; ++y)
            for (unsigned x = 0; x < columns; ++x) {
                if (y)
                    g.indices.insert(g.indices.end(), {at(y, x), at(y + 1, x), at(y, x + 1)});
                if (y + 1 < rows)
                    g.indices.insert(g.indices.end(), {at(y, x + 1), at(y + 1, x), at(y + 1, x + 1)});
            }
        // The sign of the tangents from the engine, for one square of the ball. Their direction from above.
        render::Geometry square;
        for (const auto i : {at(rows / 2, 3), at(rows / 2, 4), at(rows / 2 + 1, 3), at(rows / 2 + 1, 4)})
            square.vertices.push_back(g.vertices[i]);
        square.indices = {0, 2, 1, 1, 2, 3};
        render::recomputeFrames(square);
        const float sign = square.vertices[0].tangent.w;
        for (std::size_t i = 0; i < g.vertices.size(); ++i) {
            const double a = 2 * 3.14159265358979 * g.vertices[i].uv.x;
            g.vertices[i].tangent = glm::vec4(std::cos(a), 0, -std::sin(a), sign);
        }
        return g;
    }

    // Its texture has u to the right and v down.
    static render::Geometry card() {
        render::Geometry g;
        for (const glm::vec2 c : {glm::vec2(-1, 1), {1, 1}, {-1, -1}, {1, -1}})
            g.vertices.push_back({glm::vec3(c * cardSize / radius, 0), {0, 0, 1}, {.5f + .5f * c.x, .5f - .5f * c.y}, glm::vec4(0), glm::vec4(1)});
        g.indices = {0, 2, 1, 1, 2, 3};
        render::recomputeFrames(g);
        return g;
    }

    HairCheck(const fs::path& directory, bool debugLayer) : root(directory), debug(debugLayer) {
        render::MeshBuilder b;
        const auto g = mesh();
        side = g.vertices[0].tangent.w;
        for (const auto& ball : balls)
            b.mesh(b.geometry(ball.card ? card() : g), b.material({.name = ball.name}), place(ball, false));
        scene = b.finish();
        // A builder takes no mirrored node. A Stage draws one with its triangles the other way round.
        for (std::size_t i = 0; i < balls.size(); ++i) {
            const auto& draw = scene.draws[i];
            if (balls[i].mirror < 0)
                scene.nodes[draw.node].local = scene.nodes[draw.node].world = place(balls[i]);
            if (balls[i].mirror < 0 || balls[i].wound)
                for (std::uint32_t k = 0; k < draw.indexCount; k += 3)
                    std::swap(scene.indices[draw.firstIndex + k + 1], scene.indices[draw.firstIndex + k + 2]);
        }
        const auto map = [&](const char* name, const std::array<std::uint8_t, 4>& texel) {
            scene.textures.push_back({name, 1, 1, 1, render::Format::rgba8, {texel.begin(), texel.end()}});
            return int(scene.textures.size() - 1);
        };
        normalMap = map("Tilt", tilt), wayMap = map("Strands", way), ormMap = map("Occlusion", orm);
    }
    static render::ViewInput view() {
        return {.camera = {camera, {0, 0, -1}, fov, float(W) / H, .1f, 20}, .width = W, .height = H,
                .sampling = render::Sampling::single, .jitter = false};
    }
    void release() { pipeline.reset(); }
    void drawOutline(bool lamp) {
        constexpr float slant = .105f;
        render::MeshBuilder b;
        for (int i = 0; i < 3; ++i) {
            const glm::vec3 at(0, .36f - .36f * float(i), 0), toEye = glm::normalize(camera - at);
            const auto up = glm::normalize(glm::vec3(0, 1, 0) - toEye * toEye.y);
            const auto out = glm::normalize(up * std::cos(slant) + toEye * (i == 0 ? 1.f : -1.f) * std::sin(slant));
            const auto along = glm::cross(glm::vec3(1, 0, 0), out);
            render::Geometry g; // Its strands run along v, from side to side.
            for (const glm::vec2 c : {glm::vec2(-1, 1), {1, 1}, {-1, -1}, {1, -1}})
                g.vertices.push_back({at + glm::vec3(1, 0, 0) * (c.x * .7f) + along * (c.y * .8f), i == 2 ? -out : out,
                                      {.5f + .5f * c.y, .5f + .5f * c.x}, glm::vec4(0), glm::vec4(1)});
            g.indices = {0, 2, 1, 1, 2, 3};
            render::recomputeFrames(g); // For the tangents. It takes the normals from the triangles.
            for (auto& v : g.vertices)
                v.normal = i == 2 ? -out : out;
            render::Material m{.name = "Lock", .base = {.3f, .12f, .05f, 1}, .roughness = roughness};
            m.doubleSided = true;
            m.lobes.ior = 1.55f;
            m.lobes.hair = reach;
            b.mesh(b.geometry(g), b.material(m), glm::mat4(1));
        }
        edges = b.finish();
        if (!dusk) {
            std::vector<glm::vec3> sky(64 * 32, glm::vec3(1));
            std::fill(sky.begin() + 64 * 16, sky.end(), glm::vec3(.02f));
            dusk = std::make_unique<materials::Environment>(materials::bakeEnvironment(64, 32, sky, 32, 64));
        }
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.photometric = true};
        quality.lobes = true;
        quality.environment = dusk.get();
        pipeline = std::make_unique<gpu::Pipeline>(edges, config, quality);
        gpu::Lighting light;
        light.radiance = light.ambient = glm::vec3(0);
        light.clear = {0, 0, 0, 1};
        const render::lights::Light above{.position = {0, 4000, 0}, .intensity = glm::vec3(irradiance * 1.6e7f)};
        if (lamp)
            pipeline->setLights(std::span(&above, 1), {});
        gpu::Effects effects{.extent = 1.4f, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.environmentScale = lamp ? 0.f : 1.f;
        auto input = view();
        input.cut = true;
        pipeline->draw(input, light, effects);
    }
    void draw(const HairStep& step) {
        pipeline.reset();
        const auto flags = step.flags;
        if (flags & hairOutline)
            return drawOutline(flags & hairLamp);
        const auto dress = [&](bool hairy) {
            for (std::size_t i = 0; i < balls.size(); ++i) {
                const auto& ball = balls[i];
                auto& m = scene.materials[scene.draws[i].material];
                m = {.name = ball.name, .base = glm::vec4(ball.colour, 1), .roughness = roughness};
                m.doubleSided = ball.wound || ball.card;
                m.coat = ball.hair && ball.rotation == .8f && hairy ? 1.f : 0.f;
                m.normal = ball.mapped ? normalMap : -1;
                m.orm = ball.mapped ? ormMap : -1;
                m.lobes = lobes(ball);
                if (!hairy)
                    m.lobes = {.ior = 1.55f};
                if (ball.mapped) // The pipeline binds the textures it finds when it is made.
                    m.lobes.anisotropyMap = wayMap;
                if (ball.hair && flags & hairBrushed) {
                    m.lobes.anisotropy = .75f;
                    m.lobes.anisotropyRotation = -ball.rotation;
                }
            }
        };
        dress(!(flags & (hairLate | hairBrushed)));
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.shadowResolution = 2048, .photometric = true};
        quality.lobes = !(flags & hairOff);
        quality.sceneSamples = flags & hair4x ? 4 : 1;
        quality.shadowPages = flags & hairPaged ? 24 : flags & hairPoint ? 6 : flags & (hairCascades | hairSpot) ? 4 : 0;
        if (flags & (hairSpot | hairPoint))
            quality.pageSize = 1024;
        if (flags & hairRoom) {
            if (!room)
                room = std::make_unique<materials::Environment>(
                    materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, glm::vec3(1)), 32, 64));
            quality.environment = room.get();
        }
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (flags & (hairPaged | hairPoint)) {
            render::shadows::Options options;
            options.directional = flags & hairPaged;
            options.point = flags & hairPoint;
            if (flags & hairPoint)
                options.divisions = 1;
            options.bias = .002f;
            pipeline->setShadowPages(options);
        }
        if (flags & hairCascades)
            pipeline->setSunCascades(3, 8);
        const auto toLight = glm::normalize(flags & hairBehind ? behind : sun);
        gpu::Lighting light;
        light.direction = toLight;
        light.radiance = glm::vec3(flags & (hairRoom | hairLamp | hairSpot | hairPoint) ? 0 : irradiance);
        light.ambient = glm::vec3(flags & hairRoom ? 0 : ambient);
        light.clear = {0, 0, 0, 1};
        if (flags & hairPoint) {
            light.pointPosition = toLight * lampAway;
            light.pointIntensity = glm::vec3(irradiance * lampAway * lampAway);
        }
        if (flags & (hairLamp | hairSpot)) {
            const float distance = flags & hairLamp ? 4000.f : 200.f;
            render::lights::Light lamp{.position = toLight * distance, .intensity = glm::vec3(irradiance * distance * distance)};
            if (flags & hairSpot)
                lamp.direction = -toLight, lamp.outer = .0075f, lamp.inner = .007f;
            pipeline->setLights(std::span(&lamp, 1), {.reconstructSpots = bool(flags & hairSpot)});
            if (flags & hairSpot) {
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
        effects.filterNormals = bool(flags & hairFiltered);
        effects.disableLobes = bool(flags & hairDisabled);
        auto input = view();
        if (flags & hairLate) {
            pipeline->draw(input, light, effects);
            dress(true);
        }
        input.cut = true;
        pipeline->draw(input, light, effects);
    }

    // ---- CPU reference -----------------------------------------------------------------
    enum class Lamp { sun, behind, guess, point, none };
    struct Reference {
        Lamp lamp = Lamp::sun;
        bool deep = true, across = false, open = false; // Controls: no depth, strands a quarter turn away, no occlusion map.
    };
    // Red of the mask is the ball, counted from one.
    void reference(const fs::path& out, Reference how) const {
        using namespace render::lobes;
        Image colour, mask;
        const auto input = view();
        struct Hit {
            std::size_t ball;
            glm::dvec3 n, v, at;
        };
        std::array<glm::dmat3, balls.size()> turn;
        for (std::size_t i = 0; i < balls.size(); ++i)
            turn[i] = glm::dmat3(place(balls[i])) / double(radius);
        const auto hit = [&](double x, double y) {
            std::optional<Hit> best;
            const auto ray = input.camera.ray(float(x / W), float(y / H));
            const auto d = glm::normalize(glm::dvec3(ray->direction));
            for (std::size_t i = 0; i < balls.size() && !best; ++i) { // They stand side by side.
                const auto o = glm::dvec3(ray->origin) - glm::dvec3(balls[i].at, 0);
                if (balls[i].card) {
                    const auto p = o - d * (glm::dot(o, turn[i][2]) / glm::dot(d, turn[i][2]));
                    if (std::abs(glm::dot(p, turn[i][0])) < cardSize.x && std::abs(glm::dot(p, turn[i][1])) < cardSize.y)
                        best = Hit{i, turn[i][2], -d, p};
                    continue;
                }
                const double b = glm::dot(o, d), c = glm::dot(o, o) - double(radius) * radius;
                if (b * b > c) {
                    const auto p = o + d * (-b - std::sqrt(b * b - c));
                    best = Hit{i, glm::normalize(p), -d, p};
                }
            }
            return best;
        };
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                const auto here = hit(x + .5, y + .5);
                if (!here)
                    continue;
                const auto& ball = balls[here->ball];
                const auto n = here->n, v = here->v;
                const auto local = glm::transpose(turn[here->ball]) * n; // A turn, or a turn and a mirror.
                const double around = std::hypot(local.x, local.z);
                // Where the texture's u and v grow, on a ball and on the card, whose normal is its z.
                const auto t = turn[here->ball] * glm::dvec3(local.z, 0, -local.x) / std::max(around, 1e-6);
                const auto down = turn[here->ball] * glm::dvec3(local.x * local.y, -around * around, local.z * local.y) / std::max(around, 1e-6);
                const double bend = ball.card ? 0 : 1 / double(radius);
                auto shaded = n;
                const auto unpack = [](const std::array<std::uint8_t, 4>& p) { return glm::dvec3(p[0], p[1], p[2]) / 255. * 2. - 1.; };
                if (ball.mapped) {
                    const auto m = unpack(tilt);
                    shaded = glm::normalize(t * m.x + glm::cross(n, t) * (m.y * side) + n * m.z);
                }
                auto l = glm::normalize(glm::dvec3(how.lamp == Lamp::behind ? behind : sun));
                double power = irradiance;
                if (how.lamp == Lamp::point) {
                    const auto away = l * double(lampAway) - (glm::dvec3(ball.at, 0) + here->at);
                    power = irradiance * lampAway * lampAway / glm::dot(away, away);
                    l = glm::normalize(away);
                }
                const double facing = glm::dot(n, l);
                glm::dvec3 hdr(0);
                const auto m = decode(pack(lobes(ball)));
                if (m.hair > 0) {
                    // Radians from u towards v.
                    double way = pi / 2 - ball.rotation;
                    if (ball.mapped)
                        way = std::atan2(unpack(HairCheck::way).y, unpack(HairCheck::way).x) - ball.rotation;
                    if (how.across)
                        way += pi / 2;
                    HairPixel h;
                    h.colour = ball.colour;
                    h.along = roughness;
                    h.across = m.hairAcross;
                    h.tilt = m.hairTilt;
                    h.ior = m.ior;
                    h.n = shaded;
                    h.strand = t * std::cos(way) + down * std::sin(way);
                    h.strand = glm::normalize(h.strand - shaded * glm::dot(h.strand, shaded));
                    const double flat = glm::dot(h.strand, n);
                    h.turn = m.hair * bend * (1 - flat * flat);
                    // A ball turns alike in every direction along its own surface, which a normal map leaves.
                    const auto beside = glm::cross(shaded, h.strand);
                    const double level = glm::dot(beside, n), s = glm::dot(v, h.strand), b = glm::dot(v, beside), away = s * flat + b * level;
                    const double mean = 1 - .5 * (flat * flat + level * level);
                    h.bend = m.hair * bend * (s * s + b * b - away * away + .05 * mean) / (s * s + b * b + .05);
                    h.occlusion = ball.mapped && !how.open ? orm[0] / 255. : 1;
                    const double depth = how.lamp == Lamp::guess ? 10 * std::max(-glm::dot(shaded, l), 0.) : ball.card ? 0 : 2 * radius * std::max(-facing, 0.) / m.hair;
                    hdr = hairEven(h, v) * (double(ambient) * (ball.mapped ? orm[0] / 255. : 1));
                    if (how.lamp != Lamp::none)
                        hdr += power * hairLight(h, v, l, how.deep ? depth : 0);
                } else {
                    const Frame frame{.n = n, .t = t, .b = glm::cross(n, t)};
                    hdr = glm::dvec3(ball.colour) * double(ambient);
                    if (how.lamp != Lamp::none && facing > 0)
                        hdr += power * brdf(ball.colour, roughness, 0, frame, v, l, 0, 0, decode(pack(render::MaterialLobes{})));
                }
                colour.set(x, y, display(hdr));
                // Three pixels in from every outline, and off the poles of the texture.
                bool inside = around > .25 && (ball.hair || how.lamp != Lamp::none);
                for (const auto& [a, b] : {std::pair{-3, 0}, {3, 0}, {0, -3}, {0, 3}, {-3, -3}, {3, 3}, {-3, 3}, {3, -3}})
                    inside = inside && hit(x + .5 + a, y + .5 + b);
                if (inside)
                    mask.set(x, y, {float(here->ball + 1) / 255.f, 0, 0});
            }
        colour.write(out);
        auto maskPath = out;
        mask.write(maskPath.replace_extension(".mask.ppm"));
    }
    void references(const fs::path& out) const {
        reference(out / "hair.ppm", {});
        reference(out / "hair-behind.ppm", {.lamp = Lamp::behind});
        reference(out / "hair-guess.ppm", {.lamp = Lamp::guess});
        reference(out / "hair-point.ppm", {.lamp = Lamp::point});
        reference(out / "hair-even.ppm", {.lamp = Lamp::none});
        reference(out / "hair-thin.ppm", {.lamp = Lamp::behind, .deep = false});
        reference(out / "hair-across.ppm", {.across = true});
        reference(out / "hair-open.ppm", {.open = true});
        std::ofstream names(out / "hair-names.json");
        names << '[';
        for (std::size_t i = 0; i < balls.size(); ++i)
            names << (i ? "," : "") << '"' << balls[i].name << '"';
        names << ']';
    }
};
} // namespace lobecheck
