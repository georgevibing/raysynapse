// SPDX-License-Identifier: MIT
// Night Shift's platform gallery, in the ticket office's metre grid.
// Each elevation is a separate batch so picking across the counter can
// discard a whole wall before testing its triangles.
#pragma once

#include "contacts.hpp"
#include "props.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace shift::concourse {
namespace render = engine::render;
using Finish = props::MaterialId;
using props::at;
using props::pi;
using props::turnX;
using props::turnY;
using props::turnZ;

// A periodic grain shared by the stone, the dado and the enamel coffers.
// Rotate adjacent stones to break up the veins. Average mips in linear light.
inline render::Texture breccia() {
    unsigned size = 128;
    render::Texture texture{"Platform breccia", size, size, 0, render::Format::srgb8, {}};
    std::vector<float> value(size * size);
    std::uint32_t seed = 1933;
    for (unsigned j = 0; j < size; ++j)
        for (unsigned i = 0; i < size; ++i) {
            const float x = 2 * pi * float(i) / float(size), y = 2 * pi * float(j) / float(size);
            seed = 1664525u * seed + 1013904223u;
            const float grit = float(seed >> 16) / 65535.f;
            const float drift = std::sin(x + 2 * y) + .4f * std::sin(4 * x - y);
            const float fissure = std::sin(2 * x - y + drift + .11f * std::sin(8 * y + 3 * drift));
            value[j * size + i] =
                .71f + .06f * std::sin(x + drift) + .14f * grit + .14f * std::exp(-80.f * fissure * fissure);
        }
    for (;;) {
        ++texture.levels;
        for (unsigned i = 0; i < size * size; ++i) {
            const float srgb = 1.055f * std::pow(std::min(value[i], 1.f), 1.f / 2.4f) - .055f;
            texture.bytes.insert(texture.bytes.end(), 3, static_cast<std::uint8_t>(255.f * srgb + .5f));
            texture.bytes.push_back(255);
        }
        if (size == 1)
            break;
        for (unsigned j = 0; j < size / 2; ++j)
            for (unsigned i = 0; i < size / 2; ++i) {
                const auto k = 2 * (j * size + i);
                value[j * (size / 2) + i] =
                    .25f * (value[k] + value[k + 1] + value[k + size] + value[k + size + 1]);
            }
        size /= 2;
    }
    return texture;
}

struct Palette {
    Finish enamel, jade, brass, bronze, steel, opal, blue, marble, stone, glow;

    Palette(props::Builder& b, const props::Builder::TextureId& grain)
        : enamel(b.material(props::finish("Platform enamel", {.014f, .079f, .082f}, .28f, .2f),
                            {.albedo = grain})),
          jade(b.material(props::finish("Peacock faience", {.034f, .21f, .20f}, .31f, .13f))),
          brass(b.material(
              props::finish("Burnished brass", {.82f, .45f, .145f}, .29f, .74f, {.06f, .029f, .007f}))),
          bronze(b.material(
              props::finish("Cast bronze", {.46f, .20f, .055f}, .39f, .62f, {.016f, .007f, .002f}))),
          steel(b.material(props::finish("Midnight iron", {.019f, .032f, .042f}, .32f, .42f))),
          opal(b.material(
              props::finish("Gallery milk glass", {.75f, .47f, .18f}, .42f, 0, {3.15f, 1.65f, .56f}))),
          blue(b.material(
              props::finish("Clerestory glass", {.027f, .13f, .15f}, .3f, .16f, {.022f, .175f, .225f}))),
          marble(b.material(props::finish("Platform verde", {.031f, .066f, .057f}, .29f), {.albedo = grain})),
          stone(b.material(props::finish("Platform ash", {.12f, .12f, .11f}, .35f), {.albedo = grain})),
          glow(b.material(contacts::film("Platform lamplight", {1, .62f, .3f, 1}))) {}
};

// A planar face with independently shaded edges. The points wind towards
// the viewer. Use the same sampled points for the stone and its reveals.
inline void quad(render::Geometry& g, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d) {
    const auto first = static_cast<std::uint32_t>(g.vertices.size());
    const auto n = glm::normalize(glm::cross(b - a, d - a));
    const glm::vec4 tangent{glm::normalize(b - a), -1};
    const auto vertex = [&](glm::vec3 p, glm::vec2 uv) {
        g.vertices.push_back({p, n, uv, tangent, glm::vec4(1)});
    };
    vertex(a, {0, 1});
    vertex(b, {1, 1});
    vertex(c, {1, 0});
    vertex(d, {0, 0});
    g.indices.insert(g.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
}

// Local +Z points into the room. The inside face of the masonry is at z=0.
class Elevation {
    const Palette& p;
    glm::mat4 frame;
    props::Shape shape;

  public:
    Elevation(const Palette& palette, glm::mat4 local) : p(palette), frame(local) {}
    void finish(props::Builder& b, const char* name) { shape.bake(b).place(b, name); }
    void add(const Finish& material, render::Geometry g, const glm::mat4& m) {
        shape.add(material, std::move(g), frame * m);
    }
    void block(const Finish& m, float x, float y, float z, float w, float h, float d) {
        add(m, render::box(w, h, d), at({x, y, z}));
    }
    void disk(const Finish& m, float x, float y, float z, float radius, float depth) {
        add(m, render::cylinder(radius, radius, depth, 24), at({x, y, z}) * turnX(pi / 2));
    }

    // Soft pools and halos use the contact films' falloff, sampled on the
    // vertices so the gallery needs no extra texture or texture bindings.
    void light(float w, float h, float strength, const glm::mat4& placement) {
        auto g = render::plane(w, h, 12, 12);
        for (auto& v : g.vertices) {
            const auto uv = v.uv * 2.f - 1.f;
            const float a = std::max(0.f, 1 - glm::dot(uv, uv));
            v.color.a = strength * a * a;
        }
        add(p.glow, std::move(g), placement);
    }

    // Ribbed pilaster with a vertical opal tube and cast end caps.
    void pier(float x) {
        block(p.steel, x, 2.64f, .041f, .40f, 5.28f, .118f);
        block(p.jade, x, 2.65f, .094f, .31f, 4.65f, .095f);
        for (float s : {-1.f, 1.f}) {
            block(p.brass, x + s * .169f, 2.65f, .125f, .022f, 4.65f, .041f);
            block(p.bronze, x + s * .095f, 2.65f, .147f, .031f, 4.50f, .025f);
        }
        block(p.marble, x, .32f, .105f, .475f, .64f, .26f);
        block(p.enamel, x, 4.90f, .097f, .446f, .54f, .22f);
        for (float y : {.12f, .63f, 4.64f, 4.76f, 5.10f})
            block(p.brass, x, y, .122f, .49f, .034f, .26f);
        block(p.bronze, x, 2.84f, .169f, .23f, 1.32f, .091f);
        for (int i = -1; i <= 1; ++i) {
            const float u = x + float(i) * .080f;
            const float h = i == 0 ? 1.09f : .89f;
            add(p.opal, render::cylinder(.037f, .037f, h, 10), at({u, 2.84f, .233f}));
            for (float s : {-1.f, 1.f})
                add(p.brass, render::cylinder(.046f, .046f, .076f, 10), at({u, 2.84f + s * h * .5f, .233f}));
        }
        for (float y : {2.15f, 3.53f}) {
            disk(p.steel, x, y, .178f, .097f, .09f);
            disk(p.brass, x, y, .226f, .066f, .026f);
        }
        light(1.34f, 2.37f, .29f, at({x, 2.84f, .293f}));
    }

    // A flared sign with the same five-by-seven letterforms as the route board.
    void sign(float x, float y, std::string_view text) {
        constexpr float cell = .026f;
        const float width = float(text.size()) * 6 * cell + .18f;
        block(p.bronze, x, y, .123f, width + .06f, .358f, .098f);
        block(p.enamel, x, y, .174f, width, .309f, .022f);
        render::Geometry lettering;
        float left = x - (width - .18f - cell) * .5f;
        for (char c : text) {
            const auto& glyph = font::glyph(c);
            for (unsigned j = 0; j < 7; ++j) {
                const float v = y + (2.5f - float(j)) * cell;
                for (unsigned i = 0; i < 5; ++i) {
                    if (!font::lit(glyph, i, j))
                        continue;
                    const float u = left + float(i) * cell;
                    while (font::lit(glyph, i + 1, j))
                        ++i;
                    const float r = left + float(i + 1) * cell;
                    quad(lettering, {u, v, .19f}, {r, v, .19f}, {r, v + cell, .19f}, {u, v + cell, .19f});
                }
            }
            left += 6 * cell;
        }
        add(p.opal, std::move(lettering), glm::mat4(1));
        for (float s : {-1.f, 1.f})
            for (int i = -1; i <= 1; ++i) {
                const float w = i == 0 ? .345f : .23f;
                block(p.brass, x + s * (width + w) * .5f, y + float(i) * .065f, .128f, w, .031f, .06f);
            }
    }

    // The stone spandrel closes the wall above the elliptical fanlight.
    // The mouldings are concentric swept strips, not overlapping boxes.
    void window(float x, float radius, float spring, float rise, std::string_view board = {}) {
        const bool portal = radius > 2;
        const int steps = portal ? 48 : 32;
        const auto arc = [&](float angle, float outset, float depth) {
            return glm::vec3{x + (radius + outset) * std::cos(angle),
                             spring + (rise + outset) * std::sin(angle), depth};
        };
        render::Geometry stone;
        for (int i = 0; i < steps; ++i) {
            const auto a = arc(pi * float(i) / float(steps), 0, 0);
            const auto b = arc(pi * float(i + 1) / float(steps), 0, 0);
            const glm::vec3 reveal{0, 0, .30f};
            quad(stone, b, a, {a.x, 5.55f, 0}, {b.x, 5.55f, 0});
            quad(stone, a, b, b - reveal, a - reveal);
        }
        add(p.enamel, std::move(stone), glm::mat4(1));
        const auto trim = [&](const Finish& material, float r0, float r1, float depth, float back) {
            render::Geometry g;
            for (int i = 0; i < steps; ++i) {
                const float a = pi * float(i) / float(steps), b = pi * float(i + 1) / float(steps);
                const auto q = arc(a, r0, depth), r = arc(b, r0, depth);
                quad(g, q, arc(a, r1, depth), arc(b, r1, depth), r);
                quad(g, q, r, arc(b, r0, back), arc(a, r0, back));
                quad(g, arc(a, r1, depth), arc(a, r1, back), arc(b, r1, back), arc(b, r1, depth));
            }
            add(material, std::move(g), glm::mat4(1));
        };
        trim(p.bronze, -.065f, .152f, .049f, -.024f);
        trim(p.brass, -.072f, -.027f, .079f, .039f);
        trim(p.jade, -.024f, .104f, .063f, .045f);
        trim(p.brass, .098f, .139f, .091f, .043f);
        trim(p.blue, .034f, .056f, .071f, .061f);
        trim(p.steel, -.28f, -.239f, -.025f, -.091f);
        trim(p.brass, -.272f, -.253f, -.019f, -.042f);

        // A sunburst confined to the fanlight keeps the train in view.
        const int rays = portal ? 16 : 10;
        for (int i = 1; i < rays; ++i) {
            const float angle = pi * float(i) / float(rays);
            const auto v = arc(angle, 0, 0) - glm::vec3(x, spring, 0);
            const float len = glm::length(v);
            add(i % 2 ? p.bronze : p.brass, render::box(len, .028f, .047f),
                at({x + v.x * .5f, spring + v.y * .5f, -.10f}) * turnZ(std::atan2(v.y, v.x)));
            const auto light = arc(angle, -.15f, -.069f);
            disk(p.brass, light.x, light.y, light.z, .053f, .043f);
            disk(p.opal, light.x, light.y, light.z + .026f, .031f, .022f);
        }
        const float h = spring - .72f;
        for (float s : {-1.f, 1.f}) {
            block(p.bronze, x + s * (radius + .044f), .72f + h / 2, .016f, .185f, h, .083f);
            block(p.brass, x + s * (radius - .051f), .72f + h / 2, .033f, .034f, h, .099f);
            for (int i = 0; i < (portal ? 2 : 1); ++i) {
                const float u = x + s * radius * (portal ? (.30f + float(i) * .4f) : .59f);
                block(p.steel, u, .72f + h / 2, -.057f, .048f, h, .081f);
                block(p.bronze, u, .72f + h / 2, -.012f, .019f, h, .019f);
            }
        }
        block(p.steel, x, spring, -.021f, 2 * radius, .117f, .233f);
        block(p.brass, x, spring, .101f, 2 * radius, .023f, .027f);
        disk(p.bronze, x, spring + rise + .054f, .093f, .143f, .087f);
        disk(p.opal, x, spring + rise + .054f, .145f, .068f, .035f);
        if (!board.empty())
            sign(x, spring, board);
        else {
            disk(p.bronze, x, spring, .057f, .204f, .119f);
            disk(p.brass, x, spring, .129f, .157f, .042f);
            disk(p.blue, x, spring, .156f, .115f, .026f);
            add(p.opal, render::box(.078f, .078f, .024f), at({x, spring, .169f}) * turnZ(pi / 4));
        }
    }

    void wall(bool rear, bool east = false) {
        const float span = rear ? 15.6f : 8.51f;
        const float length = span / 2;
        block(p.enamel, 0, .35f, -.15f, span, .74f, .30f);
        block(p.marble, 0, .098f, .034f, span, .21f, .13f);
        block(p.bronze, 0, .197f, .086f, span, .025f, .059f);
        block(p.marble, 0, .664f, .025f, span, .108f, .27f);
        block(p.brass, 0, .695f, .157f, span, .026f, .017f);
        block(p.bronze, 0, .614f, .088f, span, .038f, .10f);
        block(p.steel, 0, 5.285f, .043f, span, .292f, .198f);
        block(p.brass, 0, 5.152f, .123f, span, .032f, .092f);

        const auto masonry = [&](float left, float right) {
            block(p.enamel, (left + right) * .5f, 3.135f, -.15f, right - left, 4.83f, .3f);
        };
        const float edge = rear ? 6.70f : 3.365f;
        masonry(-length, -edge);
        masonry(edge, length);
        if (rear) {
            window(0, 3, 2.60f, 2.25f, "PLATFORM 7");
            for (float s : {-1.f, 1.f}) {
                masonry(3.25f * s - .25f, 3.25f * s + .25f);
                window(s * 5.1f, 1.6f, 3.2f, 1.55f);
                pier(s * 3.25f);
                pier(s * 7.18f);
            }
        } else {
            masonry(-.325f, .325f);
            const float farSide = east ? 1.f : -1.f;
            window(-farSide * 1.845f, 1.52f, 3.2f, 1.48f, east ? "NORTH END" : "NIGHT LINE");
            window(farSide * 1.845f, 1.52f, 3.2f, 1.48f);
            pier(0);
            pier(farSide * 3.665f);
        }

        // Recessed ceramic kick panels with brass enamel diamonds.
        const auto panel = [&](float x, float w) {
            block(p.jade, x, .406f, .012f, w, .344f, .047f);
            block(p.enamel, x, .406f, .037f, w - .093f, .260f, .013f);
            for (float s : {-1.f, 1.f})
                block(p.bronze, x, .406f + s * .121f, .046f, w - .11f, .016f, .014f);
            add(p.brass, render::box(.130f, .130f, .018f), at({x, .406f, .047f}) * turnZ(pi / 4));
            add(p.jade, render::box(.085f, .085f, .016f), at({x, .406f, .056f}) * turnZ(pi / 4));
        };
        for (float s : {-1.f, 1.f}) {
            if (rear) {
                panel(s * .75f, 1.45f);
                panel(s * 2.25f, 1.45f);
                panel(s * 4.3f, 1.53f);
                panel(s * 5.90f, 1.53f);
            } else {
                panel(s * 1.085f, 1.45f);
                panel(s * 2.605f, 1.45f);
            }
        }
    }

    // The packed office ends just past the outer pair of columns. Close
    // both returns with enamel doors and fluted glass roundels. The jambs
    // sit behind the free-flight stop so the camera can inspect the doors.
    void office() {
        block(p.enamel, 0, 2.75f, -.245f, 15.8f, 5.56f, .22f);
        for (float s : {-1.f, 1.f}) {
            const float x = s * 7.20f;
            block(p.enamel, s * 7.945f, 2.75f, -.012f, .305f, 5.56f, .42f);
            block(p.jade, x, 2.64f, -.103f, 1.20f, 5.32f, .156f);
            block(p.steel, x, 1.33f, -.015f, 1.1f, 2.66f, .092f);
            block(p.enamel, x, 1.245f, .036f, .92f, 2.49f, .062f);
            for (float y : {.12f, 1.f, 2.46f, 2.68f, 4.12f, 5.11f})
                block(p.bronze, x, y, .039f, y > 2.5f ? 1.16f : .917f, .038f, .10f);
            for (float t : {-1.f, 1.f})
                block(p.brass, x + t * .5f, 1.28f, .039f, .034f, 2.56f, .046f);
            disk(p.brass, x, 1.76f, .084f, .315f, .075f);
            disk(p.steel, x, 1.76f, .13f, .274f, .037f);
            disk(p.blue, x, 1.76f, .15f, .245f, .036f);
            for (int i = -2; i <= 2; ++i)
                block(p.bronze, x + .08f * float(i), 1.76f, .175f, .017f,
                      i == 0 ? .50f : (std::abs(i) == 1 ? .47f : .39f), .019f);
            block(p.brass, x + s * .32f, 1.13f, .105f, .15f, .056f, .12f);
            for (int i = 0; i < 7; ++i)
                block(p.steel, x, 3.03f + float(i) * .125f, .004f, .88f, .066f, .079f);
        }
    }

    void floor() {
        // The last full row of the old floor ends at 5.58 m.
        block(p.steel, 0, -.177f, 3.64f, 16.25f, .28f, 8.85f);
        for (int row = -4; row <= 9; ++row)
            for (int col = -2; col < 24; ++col) {
                if (row >= 0 && col >= 0 && col < 22)
                    continue;
                const float x = (float(col) - 10.5f) * .62f, z = (8.5f - float(row)) * .62f;
                const bool dark = (col + row) % 2 != 0;
                add(dark ? p.marble : p.stone, render::box(.617f, .042f, .617f),
                    at({x, -.021f, z}) * turnY(float((col + 2 * row) % 4) * pi / 2));
            }
        for (float z : {5.62f, 5.702f, 7.28f, 7.362f})
            block(p.bronze, 0, .001f, z, 15.6f, .0028f, .028f);
        for (float s : {-1.f, 1.f}) {
            light(2.42f, 2.06f, .16f, at({s * 2.5f, contacts::floorHeight, 6.46f}) * turnX(-pi / 2));
            for (float x : {6.86f, 6.94f})
                block(p.brass, s * x, .0016f, 2.82f, .028f, .003f, 5.60f);
        }

        // A compass rose under the landing, directly in line with track seven.
        const auto centre = at({0, .003f, 6.48f}) * turnX(-pi / 2);
        add(p.enamel, render::circle(.729f, 64), centre);
        for (float radius : {.46f, .53f, .68f})
            add(p.brass, render::ring(radius, radius + .018f, 64), centre * at({0, 0, .001f}));
        for (int i = 0; i < 16; ++i) {
            const auto beam = centre * turnZ(float(i) * pi / 8);
            const float l = i % 2 ? .295f : .383f;
            add(i % 2 ? p.bronze : p.brass, render::plane(l, .047f), beam * at({.066f + l / 2, 0, .0016f}));
            add(p.brass, render::plane(.082f, .082f), beam * at({.615f, 0, .0016f}) * turnZ(pi / 4));
        }
        add(p.brass, render::circle(.13f, 32), centre * at({0, 0, .002f}));
    }

    void ceiling() {
        // Seal the roof outside the export's footprint. The new coffers sit
        // inside the existing timber bays, just above the beam faces.
        block(p.enamel, 0, 5.46f, 3.72f, 16.06f, .282f, 9.18f);
        for (int i = -7; i <= 7; ++i) {
            const float x = float(i);
            block(p.steel, x, 5.247f, 6.54f, .136f, .191f, 2.39f);
            block(p.brass, x, 5.148f, 6.54f, .061f, .022f, 2.39f);
        }
        for (float z : {5.42f, 7.50f}) {
            block(p.steel, 0, 5.238f, z, 15.6f, .22f, .245f);
            block(p.bronze, 0, 5.126f, z, 15.6f, .028f, .14f);
        }
        for (int i = -7; i < 7; ++i) {
            const float x = float(i) + .5f;
            block(p.blue, x, 5.298f, 6.46f, .848f, .072f, 1.81f);
            for (float z : {5.91f, 6.46f, 7.01f})
                block(p.bronze, x, 5.254f, z, .872f, .039f, .037f);
            for (float z : {1.37f, 3.46f}) {
                block(p.enamel, x, 5.277f, z, .80f, .055f, 1.63f);
                for (float s : {-1.f, 1.f})
                    block(p.bronze, x + s * .37f, 5.244f, z, .027f, .042f, 1.65f);
            }
        }
        for (float s : {-1.f, 1.f}) {
            block(p.steel, s * 7.12f, 5.247f, 2.59f, .22f, .2f, 5.71f);
            block(p.brass, s * 7.12f, 5.139f, 2.59f, .104f, .036f, 5.71f);
            for (float z : {1.83f, 4.21f, 6.49f})
                block(p.opal, s * 7.416f, 5.285f, z, .136f, .1f, 2.04f);

            // Stepped glass saucers on a bronze stem with an iron ceiling rose.
            const float x = s * 2.5f;
            const auto tier = [&](const Finish& material, float y, float top, float bottom, float height) {
                add(material, render::cylinder(top, bottom, height, 24), at({x, y, 6.46f}));
            };
            tier(p.bronze, 5.241f, .19f, .094f, .087f);
            tier(p.steel, 4.859f, .023f, .023f, .71f);
            tier(p.brass, 4.487f, .066f, .197f, .117f);
            tier(p.steel, 4.403f, .19f, .39f, .061f);
            tier(p.brass, 4.362f, .416f, .416f, .038f);
            tier(p.opal, 4.279f, .372f, .342f, .14f);
            tier(p.bronze, 4.202f, .36f, .36f, .033f);
            tier(p.opal, 4.157f, .253f, .226f, .077f);
            tier(p.brass, 4.107f, .24f, .24f, .029f);
            tier(p.bronze, 4.062f, .067f, .026f, .076f);
        }
    }
};

inline void build(props::Builder& b) {
    const Palette p(b, b.texture(breccia()));
    Elevation rear(p, at({0, 0, 7.75f}) * turnY(pi));
    rear.wall(true);
    rear.finish(b, "Platform seven");
    for (float s : {-1.f, 1.f}) {
        Elevation side(p, at({7.80f * s, 0, 3.805f}) * turnY(-s * pi / 2));
        side.wall(false, s > 0);
        side.finish(b, s > 0 ? "East gallery" : "West gallery");
    }
    Elevation front(p, at({0, 0, -.60f})), roof(p, glm::mat4(1)), landing(p, glm::mat4(1));
    front.office();
    front.finish(b, "Booking office returns");
    roof.ceiling();
    roof.finish(b, "Opal pendants and skylights");
    landing.floor();
    landing.finish(b, "Verde gallery floor");
}
} // namespace shift::concourse
