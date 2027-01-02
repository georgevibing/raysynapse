// SPDX-License-Identifier: MIT
// kit-check --receiver: shadow receivers on curved ground under a low sun (docs/sun-shadows.md).
// A corrugated sheet and a saddle, built here, are lit by a sun 5, 11, 25 and 60 degrees up,
// under four fitted cascades, nested shadow pages and, for reference, the single sun map, with
// every page filter at 1x and 4x. Each view is drawn again after ten 10 cm camera steps. A cube
// 5 cm across on the sheet and on a flat ground, a wall 2 cm thick and a post 2 cm wide test
// that the shadows stay attached and whole. Panels that lie almost along the sun's rays, under a
// lid 10 m above them and in the open, test that no sun comes through the lid. receiver.mjs reads the frames against the analytic
// shapes that describe() lists.
#pragma once
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/render/shadow-pages.hpp>

#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace receiver {
using namespace raysynapse;
namespace fs = std::filesystem;
constexpr unsigned width = 960, height = 540;

enum class Sun { cascades, pages, map };
enum class Air { none, sky, weather }; // Quality::openSky, and Quality::weather over wet ground with it.
struct Setup {
    const char* name;
    Sun sun;
    gpu::PageFilter filter;
    unsigned samples;
    bool contact = false; // With Effects::contactShadows.
    // A setup that must draw the same bytes: contact shadows that are reserved and off, or that a
    // sun without shadow pages cannot have on Direct3D 12.
    const char* same = nullptr;
    Air air = Air::none; // Only the speck views: the others measure the plain light of the host.
};
using enum gpu::PageFilter;
constexpr std::array setups{
    Setup{"cascades-soft-1x", Sun::cascades, soft, 1},    Setup{"cascades-soft-4x", Sun::cascades, soft, 4},
    Setup{"cascades-compact-1x", Sun::cascades, compact, 1}, Setup{"cascades-compact-4x", Sun::cascades, compact, 4},
    Setup{"cascades-hard-1x", Sun::cascades, hard, 1},    Setup{"cascades-hard-4x", Sun::cascades, hard, 4},
    Setup{"pages-soft-1x", Sun::pages, soft, 1},          Setup{"pages-soft-4x", Sun::pages, soft, 4},
    Setup{"pages-compact-1x", Sun::pages, compact, 1},    Setup{"pages-compact-4x", Sun::pages, compact, 4},
    Setup{"pages-hard-1x", Sun::pages, hard, 1},          Setup{"pages-hard-4x", Sun::pages, hard, 4},
    Setup{"map-1x", Sun::map, soft, 1},
    Setup{"cascades-contact-1x", Sun::cascades, soft, 1, true}, Setup{"cascades-contact-4x", Sun::cascades, soft, 4, true},
    Setup{"cascades-reserved-1x", Sun::cascades, soft, 1, false, "cascades-soft-1x"},
#ifdef __EMSCRIPTEN__
    Setup{"map-contact-1x", Sun::map, soft, 1, true},
#else
    Setup{"map-contact-1x", Sun::map, soft, 1, true, "map-1x"},
#endif
#ifdef KIT_CHECK_SKY // Camera programs of their own.
    Setup{"cascades-sky-4x", Sun::cascades, soft, 4, false, nullptr, Air::sky},
    Setup{"cascades-weather-4x", Sun::cascades, soft, 4, false, nullptr, Air::weather},
#endif
};
// Sun elevations in degrees for the speck views and for the contact views.
constexpr std::array elevations{5.f, 11.f, 25.f, 60.f};
constexpr std::array contactElevations{11.f, 60.f};
constexpr unsigned steps = 10;       // Camera steps after each speck view.
constexpr float stride = .1f;        // Metres per step, to the camera's right.
constexpr unsigned cascades = 4;     // Fitted cascades and nested pages alike.
constexpr float distance = 160;      // Fitted cascade reach in metres.
constexpr unsigned cascadePage = 1024, nestedPage = 512, divisions = 2;
constexpr float nestedExtent = 4;    // Effects::extent for nested pages: the finest half width.
// The sheet: 241 x 241 vertices 0.5 m apart from (-60, 0, -60), height 3 sin(0.175 c) cos(0.125 r)
// at column c and row r (3 sin(0.35 u) cos(0.25 v) in metres u, v from the corner). The saddle:
// 0.15 x z over +-20 m, 0.5 m apart. The sun's azimuth is that of (-0.78, 0.2, 0.59).
constexpr unsigned sheetN = 241, saddleN = 81;
constexpr float spacing = .5f, sheetAmp = 3, sheetU = .175f, sheetV = .125f, saddleK = .15f;
inline glm::vec3 azimuth() { return glm::normalize(glm::vec3(-.78f, 0, .59f)); }
inline glm::vec3 across() { const auto h = azimuth(); return {h.z, 0, -h.x}; }
inline glm::vec3 toSun(float degrees) {
    const float e = glm::radians(degrees);
    return azimuth() * std::cos(e) + glm::vec3(0, std::sin(e), 0);
}
inline float sheetHeight(unsigned c, unsigned r) {
    return sheetAmp * std::sin(float(c) * sheetU) * std::cos(float(r) * sheetV);
}

// Speck views: a fixture, an elevation and a camera step. Contact views: a fixture, an
// elevation and one of three lightings (shadowed, unshadowed, ambient only).
enum Fixture { sheet, saddle, cubeFlat, cubeSheet, wall, post, lid, open };
constexpr std::array fixtureNames{"sheet", "saddle", "cube-flat", "cube-sheet", "wall", "post", "lid", "open"};
// Degrees between each panel and the rays of a sun 60 degrees up. Their vertex normals lean 45
// degrees to the sun, as a normal map does, so that light which gets through shows.
constexpr std::array panelAngles{0.f, .25f, .5f, 1.f, 2.f, 3.f, 5.f, 8.f};
constexpr float panelElevation = 60, panelWidth = 2, panelHeight = 4, panelPitch = 3, lidGap = 10, panelView = 45;
enum Kind { on, off, ambient };
constexpr std::array kindNames{"on", "off", "ambient"};
struct Frame {
    Fixture fixture;
    float elevation;
    unsigned step;
    Kind kind;
    std::string name() const {
        char text[64];
        if (fixture <= saddle)
            std::snprintf(text, sizeof text, "%s-e%g-s%02u-%s", fixtureNames[fixture], elevation, step, kindNames[kind]);
        else
            std::snprintf(text, sizeof text, "%s-e%g-%s", fixtureNames[fixture], elevation, kindNames[kind]);
        return text;
    }
};
inline std::vector<Frame> frames(const Setup& setup) {
    std::vector<Frame> list;
    for (auto f : {sheet, saddle})
        for (float e : elevations)
            for (unsigned s = 0; s <= steps; ++s)
                for (auto k : {on, off})
                    list.push_back({f, e, s, k});
    if (setup.air != Air::none)
        return list;
    for (auto f : {cubeFlat, cubeSheet, wall, post})
        for (float e : contactElevations)
            for (auto k : {on, off, ambient})
                list.push_back({f, e, 0, k});
    for (auto f : {lid, open})
        for (auto k : {on, off, ambient})
            list.push_back({f, panelElevation, 0, k});
    return list;
}

// An oriented box: centre, unit axes and half sizes.
struct Box {
    glm::vec3 centre, x, y, z, half;
    glm::mat4 world() const {
        return {glm::vec4(x, 0), glm::vec4(y, 0), glm::vec4(z, 0), glm::vec4(centre, 1)};
    }
};

struct Check {
    render::Scene scene;
    // Nodes: sheet, saddle, flat ground, cube on the ground, wall, post, cube on the sheet, panels, lid.
    std::array<unsigned, 9> nodes{};
    std::array<Box, panelAngles.size()> panels{}; // y is the plane's normal, z runs up along the rays.
    std::array<Box, 4> boxes{}; // cube on the ground, wall, post, cube on the sheet
    glm::vec3 sheetNormal{0}, sheetPoint{0};
    std::array<render::Bounds, 9> bounds{};
    Setup setup;
    std::unique_ptr<gpu::Pipeline> pipeline;

    Check(const fs::path& root, unsigned index, bool debug) : setup(setups.at(index)) {
        render::MeshBuilder b;
        auto ground = b.material({.name = "Ground", .base = {.42f, .4f, .3f, 1}, .roughness = .95f});
        auto stone = b.material({.name = "Caster", .base = {.7f, .62f, .5f, 1}, .roughness = .7f});
        const auto grid = [&](unsigned n, glm::vec3 origin, auto height) {
            render::Geometry g;
            for (unsigned r = 0; r < n; ++r)
                for (unsigned c = 0; c < n; ++c) {
                    const auto cl = c ? c - 1 : c, cr = c + 1 < n ? c + 1 : c, rd = r ? r - 1 : r, ru = r + 1 < n ? r + 1 : r;
                    const float dx = (height(cr, r) - height(cl, r)) / (float(cr - cl) * spacing);
                    const float dz = (height(c, ru) - height(c, rd)) / (float(ru - rd) * spacing);
                    const auto normal = glm::normalize(glm::vec3(-dx, 1, -dz));
                    const auto t = glm::normalize(glm::vec3(1, 0, 0) - normal * normal.x);
                    g.vertices.push_back({origin + glm::vec3(float(c) * spacing, height(c, r), float(r) * spacing), normal,
                                          {float(c) * spacing, float(r) * spacing}, {t, -1}, glm::vec4(1)});
                }
            for (unsigned r = 0; r + 1 < n; ++r)
                for (unsigned c = 0; c + 1 < n; ++c) {
                    const unsigned v00 = r * n + c, v10 = v00 + 1, v01 = v00 + n, v11 = v01 + 1;
                    g.indices.insert(g.indices.end(), {v00, v11, v10, v00, v01, v11});
                }
            return g;
        };
        const glm::vec3 sheetOrigin(-60, 0, -60), saddleOrigin(-20, 0, -20);
        const auto saddleHeight = [&](unsigned c, unsigned r) {
            return saddleK * (saddleOrigin.x + float(c) * spacing) * (saddleOrigin.z + float(r) * spacing);
        };
        nodes[0] = unsigned(b.mesh(b.geometry(grid(sheetN, sheetOrigin, sheetHeight)), ground).index());
        nodes[1] = unsigned(b.mesh(b.geometry(grid(saddleN, saddleOrigin, saddleHeight)), ground).index());
        nodes[2] = unsigned(b.mesh(b.geometry(render::plane(80, 80)), ground,
                                   glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0})).index());
        // Casters stand on their receivers, sunk 1 mm. A face of each looks along the sun's azimuth.
        const auto h = azimuth(), p = across(), up = glm::vec3(0, 1, 0);
        boxes[0] = {glm::vec3(0, .024f, 0), p, up, h, glm::vec3(.025f)};
        boxes[1] = {-5.f * p + glm::vec3(0, 1.499f, 0), p, up, h, glm::vec3(1, 1.5f, .01f)};
        boxes[2] = {3.f * p + glm::vec3(0, .999f, 0), p, up, h, glm::vec3(.01f, 1, .01f)};
        // The cube on the sheet rests on a triangle near (5, 0) that an 11 degree sun reaches over
        // 40 m of the sheet, the one whose n.l is nearest 0.5: a curved flank, not a crest.
        const auto clear = [&](glm::vec3 from) {
            for (float s = .5f; s < 40; s += .25f) {
                const auto q = from + toSun(11) * s;
                const float u = (q.x - sheetOrigin.x) / spacing, v = (q.z - sheetOrigin.z) / spacing;
                if (q.y < sheetAmp * std::sin(u * sheetU) * std::cos(v * sheetV) + .3f)
                    return false;
            }
            return true;
        };
        float best = 2;
        for (unsigned r = 110; r < 130; ++r)
            for (unsigned c = 120; c < 140; ++c)
                for (int half = 0; half < 2; ++half) {
                    const auto at = [&](unsigned cc, unsigned rr) {
                        return sheetOrigin + glm::vec3(float(cc) * spacing, sheetHeight(cc, rr), float(rr) * spacing);
                    };
                    const glm::vec3 a = at(c, r), bb = half ? at(c, r + 1) : at(c + 1, r + 1),
                                    cc = half ? at(c + 1, r + 1) : at(c + 1, r);
                    const auto n = glm::normalize(glm::cross(bb - a, cc - a));
                    const float score = std::abs(glm::dot(n, toSun(11)) - .5f);
                    if (score < best && clear((a + bb + cc) / 3.f)) {
                        best = score;
                        sheetNormal = n;
                        sheetPoint = (a + bb + cc) / 3.f;
                    }
                }
        {
            const auto z = glm::normalize(h - sheetNormal * glm::dot(h, sheetNormal));
            boxes[3] = {sheetPoint + sheetNormal * .024f, glm::cross(sheetNormal, z), sheetNormal, z, glm::vec3(.025f)};
        }
        const auto cube = b.geometry(render::box(.05f, .05f, .05f));
        nodes[3] = unsigned(b.mesh(cube, stone, boxes[0].world()).index());
        nodes[4] = unsigned(b.mesh(b.geometry(render::box(2, 3, .02f)), stone, boxes[1].world()).index());
        nodes[5] = unsigned(b.mesh(b.geometry(render::box(.02f, 2, .02f)), stone, boxes[2].world()).index());
        nodes[6] = unsigned(b.mesh(cube, stone, boxes[3].world()).index());
        {
            const auto s = toSun(panelElevation), side = glm::cross(p, s);
            render::Geometry g;
            for (unsigned i = 0; i < panels.size(); ++i) {
                const float tilt = glm::radians(panelAngles[i]);
                const auto n = side * std::cos(tilt) + s * std::sin(tilt), z = glm::normalize(glm::cross(p, n)) * -1.f;
                const auto centre = p * (panelPitch * (float(i) - .5f * float(panels.size() - 1)));
                panels[i] = {centre, p, n, glm::dot(z, s) > 0 ? z : -z, {.5f * panelWidth, 0, .5f * panelHeight}};
                const auto first = unsigned(g.vertices.size());
                for (int corner = 0; corner < 4; ++corner) {
                    const float u = corner == 1 || corner == 2 ? 1.f : -1.f, w = corner >= 2 ? 1.f : -1.f;
                    g.vertices.push_back({centre + p * (u * panels[i].half.x) + panels[i].z * (w * panels[i].half.z),
                                          glm::normalize(n + s), {u, w}, {p, 1}, glm::vec4(1)});
                }
                const auto face = glm::cross(p * 2.f, panels[i].z * 2.f); // Of the corners 0, 1, 2.
                for (unsigned c : glm::dot(face, n) > 0 ? std::array{0u, 1u, 2u, 0u, 2u, 3u} : std::array{0u, 2u, 1u, 0u, 3u, 2u})
                    g.indices.push_back(first + c);
            }
            nodes[7] = unsigned(b.mesh(b.geometry(std::move(g)), ground).index());
            const Box cover{s * (lidGap + .5f * panelHeight), p, s, side, glm::vec3(30, .1f, 30)};
            nodes[8] = unsigned(b.mesh(b.geometry(render::box(60, .2f, 60)), stone, cover.world()).index());
        }
        scene = b.finish();
        for (unsigned i = 0; i < nodes.size(); ++i) {
            const auto& d = scene.draws[nodes[i]];
            bounds[i] = render::worldBounds(d.minimum, d.maximum, scene.nodes[nodes[i]].world);
        }
        gpu::Config config{.width = width, .height = height, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.shadowResolution = setup.sun == Sun::map ? 2048u : 1024u, .sceneSamples = setup.samples,
                             .photometric = true};
        quality.pageFilter = setup.filter;
        quality.contactShadows = setup.contact || setup.same;
        quality.openSky = setup.air != Air::none;
        quality.weather = quality.outputPass = setup.air == Air::weather;
        if (setup.sun == Sun::cascades) {
            quality.shadowPages = cascades;
            quality.pageSize = cascadePage;
        } else if (setup.sun == Sun::pages) {
            quality.shadowPages = 24;
            quality.pageSize = nestedPage;
        }
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        if (setup.sun == Sun::cascades)
            pipeline->setShadowPages(render::shadows::Options::sun(cascades, distance));
        else if (setup.sun == Sun::pages) {
            render::shadows::Options options;
            options.directional = true;
            options.cascades = cascades;
            options.divisions = divisions;
            pipeline->setShadowPages(options);
        }
    }

    // Visible nodes of a fixture, in the order of `nodes`.
    static std::array<bool, 9> shown(Fixture f) {
        if (f >= lid)
            return {false, false, false, false, false, false, false, true, f == lid};
        if (f == sheet)
            return {true, false, false, false, false, false, false};
        if (f == saddle)
            return {false, true, false, false, false, false, false};
        if (f == cubeSheet)
            return {true, false, false, false, false, false, true};
        return {false, false, true, true, true, true, false};
    }
    static render::Perspective look(glm::vec3 eye, glm::vec3 at) {
        return {eye, glm::normalize(at - eye), .9f, float(width) / height, .1f, 600};
    }
    // Where the camera looks, and from where.
    std::pair<glm::vec3, glm::vec3> aim(const Frame& f) const {
        const auto h = azimuth(), p = across(), up = glm::vec3(0, 1, 0);
        switch (f.fixture) {
        case sheet:
            return {{40, 14, 30}, {0, 0, -5}};
        case saddle:
            return {{-24, 72, 30}, {-2, 0, 4}};
        case cubeFlat: {
            const auto at = -h * .145f;
            return {at + p * .9f + up * .5f, at};
        }
        case cubeSheet: {
            const auto& c = boxes[3];
            const auto at = c.centre - c.y * .024f - c.z * .145f;
            return {at + c.x * .9f + c.y * .5f, at};
        }
        case wall: {
            const float reach = std::min(.5f * 3 / std::tan(glm::radians(f.elevation)), 6.f);
            const auto at = boxes[1].centre - glm::vec3(0, 1.499f, 0) - h * reach;
            return {at + p * 6.f + up * 5.f, at};
        }
        case post: {
            const float reach = .5f * 2 / std::tan(glm::radians(f.elevation));
            const auto at = boxes[2].centre - glm::vec3(0, .999f, 0) - h * reach;
            return {at + p * 2.5f + up * 2.5f, at};
        }
        case lid:
        case open:
            return {glm::cross(p, toSun(panelElevation)) * panelView, {0, 0, 0}};
        }
        return {};
    }
    render::Perspective camera(const Frame& f) const {
        auto [eye, at] = aim(f);
        const auto view = look(eye, at);
        const auto right = glm::normalize(glm::cross(view.forward, glm::vec3(0, 1, 0)));
        const auto shift = right * (stride * float(f.step));
        return look(eye + shift, at + shift);
    }

    void draw(unsigned index) {
        const auto list = frames(setup);
        const auto& f = list.at(index);
        const auto show = shown(f.fixture);
        for (unsigned i = 0; i < nodes.size(); ++i)
            scene.nodes[nodes[i]].visible = show[i];
        gpu::Lighting light;
        light.direction = toSun(f.elevation);
        light.radiance = glm::vec3(f.kind == ambient ? 0.f : 3.f);
        light.ambient = glm::vec3(.12f);
        const auto view = camera(f);
        const auto target = aim(f).second;
        gpu::Effects effects{.center = target, .extent = setup.sun == Sun::map ? (f.fixture <= saddle ? 80.f : 8.f)
                                                                                : nestedExtent,
                             .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.shadows = f.kind != off;
        effects.contactShadows.enabled = setup.contact;
        if (setup.air != Air::none) {
            effects.openSky.tier = render::SkyTier::medium;
            effects.openSky.sun = toSun(f.elevation);
        }
        if (setup.air == Air::weather)
            effects.groundWater.wetness = .7f;
        // The contact views use a point sun: the penumbra of the sun's disc lightens the middle
        // of a 5 cm cube's shadow a few texels from it, which is not the receiver's doing.
        if (f.fixture > saddle)
            effects.penumbra = 0;
        pipeline->draw({.camera = view, .width = width, .height = height, .sampling = render::Sampling::single,
                        .jitter = false},
                       light, effects);
        // The view says whether it drew them. A sun without light or shadows has none.
        if (pipeline->contactShadows() != (setup.contact && !setup.same && f.kind == on))
            throw std::runtime_error(std::string(setup.name) + " " + f.name() + ": Pipeline::contactShadows() is wrong");
    }

    // Which page shades a point, as pageVisibility picks it: each cascade's square in light
    // space (snapped centre along the light's x and y axes, half width) and its texel in metres.
    std::string cascadeJson(const Frame& f) const {
        if (setup.sun == Sun::map)
            return "[]";
        const auto sun = glm::normalize(toSun(f.elevation));
        const auto x = render::shadows::detail::right(-sun), y = glm::cross(x, -sun);
        const auto view = camera(f);
        std::string json = "[";
        const auto square = [&](glm::vec3 centre, float radius, float interior, float texel) {
            const float step = 2 * radius / interior;
            const auto snap = [&](glm::vec3 axis) { return std::round(glm::dot(axis, centre) / step) * step; };
            char text[160];
            std::snprintf(text, sizeof text, "%s{\"cx\":%.9g,\"cy\":%.9g,\"half\":%.9g,\"texel\":%.9g}",
                          json.size() > 1 ? "," : "", snap(x), snap(y), radius, texel);
            json += text;
        };
        if (setup.sun == Sun::cascades) {
            const float interior = float(cascadePage - 2 * render::shadows::GUARD);
            const auto ends = render::shadows::sunSplits(cascades, view.nearClip, std::min(distance, view.farClip),
                                                         render::shadows::Options{}.sunSplit);
            float from = view.nearClip;
            for (unsigned i = 0; i < cascades; ++i) {
                const auto slice = render::shadows::sunSlice(view, from, ends[i]);
                const float radius = slice.radius * 1.02f;
                square(slice.center, radius, interior, 2 * radius / interior);
                from = ends[i];
            }
        } else {
            // Nested pages around Effects::center, grown by powers of two over every visible bound.
            const float interior = float(nestedPage - 2 * render::shadows::GUARD);
            const auto focus = aim(f).second;
            const auto show = shown(f.fixture);
            float radius = nestedExtent;
            for (unsigned i = 0; i < bounds.size(); ++i)
                if (show[i])
                    radius = std::max(radius, glm::length(glm::abs(bounds[i].center - focus) + bounds[i].half));
            if (radius > nestedExtent)
                radius = nestedExtent * std::exp2(std::ceil(std::log2(radius / nestedExtent)));
            for (unsigned i = 0; i < cascades; ++i) {
                const float half = std::ldexp(radius, -int(cascades - 1 - i)) * 1.02f;
                square(focus, half, interior, 2 * half / interior / float(divisions));
            }
        }
        return json + "]";
    }

    std::string describe() const {
        const auto vec = [](glm::vec3 v) {
            char text[96];
            std::snprintf(text, sizeof text, "[%.9g,%.9g,%.9g]", v.x, v.y, v.z);
            return std::string(text);
        };
        std::string json = "{\"setup\":\"" + std::string(setup.name) + "\",\"setups\":[";
        for (unsigned i = 0; i < setups.size(); ++i)
            json += std::string(i ? "," : "") + "\"" + setups[i].name + "\"";
        json += "],\"sun\":\"" + std::string(setup.sun == Sun::cascades ? "cascades" : setup.sun == Sun::pages ? "pages" : "map") +
                "\",\"samples\":" + std::to_string(setup.samples) +
                (setup.same ? ",\"same\":\"" + std::string(setup.same) + "\"" : std::string()) + (setup.air != Air::none ? ",\"air\":true" : "") + ",\"width\":" + std::to_string(width) +
                ",\"height\":" + std::to_string(height);
        char text[256];
        std::snprintf(text, sizeof text,
                      ",\"sheet\":{\"n\":%u,\"spacing\":%g,\"origin\":[-60,0,-60],\"amp\":%g,\"u\":%g,\"v\":%g}"
                      ",\"saddle\":{\"n\":%u,\"spacing\":%g,\"origin\":[-20,0,-20],\"k\":%g}",
                      sheetN, spacing, sheetAmp, sheetU, sheetV, saddleN, spacing, saddleK);
        json += text;
        json += ",\"boxes\":[";
        for (unsigned i = 0; i < boxes.size(); ++i) {
            const auto& b = boxes[i];
            json += std::string(i ? "," : "") + "{\"centre\":" + vec(b.centre) + ",\"x\":" + vec(b.x) + ",\"y\":" + vec(b.y) +
                    ",\"z\":" + vec(b.z) + ",\"half\":" + vec(b.half) + "}";
        }
        json += "],\"panels\":[";
        for (unsigned i = 0; i < panels.size(); ++i)
            json += std::string(i ? "," : "") + "{\"angle\":" + std::to_string(panelAngles[i]) + ",\"centre\":" + vec(panels[i].centre) +
                    ",\"x\":" + vec(panels[i].x) + ",\"z\":" + vec(panels[i].z) + ",\"half\":" + vec(panels[i].half) + "}";
        json += "],\"frames\":[";
        const auto list = frames(setup);
        for (unsigned i = 0; i < list.size(); ++i) {
            const auto& f = list[i];
            const auto c = camera(f);
            json += std::string(i ? "," : "") + "{\"name\":\"" + f.name() + "\",\"fixture\":\"" + fixtureNames[f.fixture] +
                    "\",\"elevation\":" + std::to_string(f.elevation) + ",\"step\":" + std::to_string(f.step) +
                    ",\"kind\":\"" + kindNames[f.kind] + "\",\"toSun\":" + vec(glm::normalize(toSun(f.elevation))) +
                    ",\"eye\":" + vec(c.eye) + ",\"forward\":" + vec(c.forward) + ",\"fovY\":" + std::to_string(c.fovY) +
                    ",\"cascades\":" + cascadeJson(f) + "}";
        }
        return json + "]}";
    }
};

#ifndef __EMSCRIPTEN__
// kit-check <new folder> --receiver: every setup's frames and receiver-<setup>.json.
inline int run(const fs::path& root, const fs::path& out, bool debug) {
    for (unsigned s = 0; s < setups.size(); ++s) {
        Check check(root, s, debug);
        const auto list = frames(setups[s]);
        std::ofstream(out / ("receiver-" + std::string(setups[s].name) + ".json")) << check.describe();
        std::cout << "receiver " << setups[s].name << ' ' << check.pipeline->adapter() << '\n';
        for (unsigned i = 0; i < list.size(); ++i) {
            if (check.setup.same && list[i].step)
                continue; // The first step of each view is enough to compare bytes.
            check.draw(i);
            check.pipeline->capture(out / ("receiver-" + std::string(setups[s].name) + "-" + list[i].name() + ".png"));
        }
    }
    return 0;
}
#endif
} // namespace receiver
