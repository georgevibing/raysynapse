#pragma once

#include "dynamic-range.hpp"
#include <raysynapse/render/fx.hpp>
#include <raysynapse/render/roughness.hpp>
#include <raysynapse/render/visibility.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace model_viewer {

// Optional example for a stationary +Z-facing case. Prepare before device setup.
// The motes own the first dynamic span. An opaque rig may follow them.
struct SceneEffects {
  private:
    using Scene = raysynapse::render::Scene;
    using Geometry = raysynapse::render::fx::Geometry;
    raysynapse::render::fx::EmitterSpec dust{};
    DynamicRange motes_;
    static constexpr unsigned count = 256;
    // This example expects a flat panel. Bound the pairwise overlap check
    // on the clipped mesh at load time. projectDecal itself has no such limit.
    static constexpr std::size_t maxPlateTriangles = 256;

    struct PlateTri {
        std::array<glm::dvec2, 3> p;
        glm::dvec2 min, max;
    };

    static double cross2(glm::dvec2 a, glm::dvec2 b) noexcept { return a.x * b.y - a.y * b.x; }

    static double overlapArea(const PlateTri& a, const PlateTri& b) noexcept {
        if (a.max.x <= b.min.x || b.max.x <= a.min.x || a.max.y <= b.min.y || b.max.y <= a.min.y)
            return 0.0;
        // Intersect two CCW triangles in plate space. Each half-plane cut
        // adds at most one vertex. An edge in common contributes no area.
        std::array<glm::dvec2, 6> poly{}, next{};
        for (std::size_t i = 0; i < 3; ++i)
            poly[i] = a.p[i];
        std::size_t polyCount = 3;
        for (std::size_t e = 0; e < 3; ++e) {
            const glm::dvec2 b0 = b.p[e], edge = b.p[(e + 1) % 3] - b0;
            std::size_t out = 0;
            glm::dvec2 prev = poly[polyCount - 1];
            double prevD = cross2(edge, prev - b0);
            for (std::size_t i = 0; i < polyCount; ++i) {
                const glm::dvec2 curr = poly[i];
                const double currD = cross2(edge, curr - b0);
                if ((prevD > 0.0 && currD < 0.0) || (prevD < 0.0 && currD > 0.0)) {
                    const double t = std::clamp(prevD / (prevD - currD), 0.0, 1.0);
                    if (out == next.size()) return 1.0; // Reject a degenerate clip.
                    next[out++] = prev + (curr - prev) * t;
                }
                if (currD >= 0.0) {
                    if (out == next.size()) return 1.0;
                    next[out++] = curr;
                }
                prev = curr;
                prevD = currD;
            }
            if (out < 3)
                return 0.0;
            poly = next;
            polyCount = out;
        }
        double area2 = 0.0;
        for (std::size_t i = 1; i + 1 < polyCount; ++i)
            area2 += cross2(poly[i] - poly[0], poly[i + 1] - poly[0]);
        return area2 > 0.0 ? 0.5 * area2 : 0.0;
    }

    static bool validPlate(const Geometry& mesh) {
        if (mesh.indices.size() < 3 || mesh.indices.size() % 3 != 0)
            return false;
        const std::size_t triCount = mesh.indices.size() / 3;
        if (triCount > maxPlateTriangles)
            return false;
        // The UV mapping alone cannot distinguish adjacent panels at different depths.
        const float plane = mesh.vertices[mesh.indices.front()].position.z;
        for (auto index : mesh.indices)
            if (!(std::abs(mesh.vertices[index].position.z - plane) <= .00001f))
                return false;
        constexpr double targetArea = 0.17 * 0.09, worldAreaTol = 0.00015;
        constexpr double coverageTol = 1e-4, overlapTol = 1e-5, uvBoundTol = 1e-5;
        std::vector<PlateTri> tris;
        tris.reserve(triCount);
        double worldArea = 0.0, uvArea = 0.0;
        for (std::size_t k = 0; k < mesh.indices.size(); k += 3) {
            const auto& v0 = mesh.vertices[mesh.indices[k]];
            const auto& v1 = mesh.vertices[mesh.indices[k + 1]];
            const auto& v2 = mesh.vertices[mesh.indices[k + 2]];
            const glm::dvec2 p0{v0.position.x, v0.position.y};
            const double w2 = cross2(glm::dvec2{v1.position.x, v1.position.y} - p0,
                                     glm::dvec2{v2.position.x, v2.position.y} - p0);
            const std::array<glm::dvec2, 3> p{glm::dvec2{v0.uv.x, 1.0 - v0.uv.y},
                                              glm::dvec2{v1.uv.x, 1.0 - v1.uv.y},
                                              glm::dvec2{v2.uv.x, 1.0 - v2.uv.y}};
            const double u2 = cross2(p[1] - p[0], p[2] - p[0]);
            if (!(w2 > 0.0) || !(u2 > 0.0))
                return false;
            const glm::dvec2 lo = (glm::min)(p[0], (glm::min)(p[1], p[2]));
            const glm::dvec2 hi = (glm::max)(p[0], (glm::max)(p[1], p[2]));
            if (lo.x < -uvBoundTol || lo.y < -uvBoundTol || hi.x > 1.0 + uvBoundTol || hi.y > 1.0 + uvBoundTol)
                return false;
            worldArea += 0.5 * w2;
            uvArea += 0.5 * u2;
            tris.push_back({p, lo, hi});
        }
        // A missing piece and a duplicated piece can cancel in the area sum.
        if (std::abs(worldArea - targetArea) >= worldAreaTol || std::abs(uvArea - 1.0) > coverageTol)
            return false;
        double totalOverlap = 0.0;
        for (std::size_t i = 0; i < tris.size(); ++i)
            for (std::size_t j = i + 1; j < tris.size(); ++j) {
                totalOverlap += overlapArea(tris[i], tris[j]);
                if (totalOverlap > overlapTol)
                    return false;
            }
        return true;
    }

    // Linear RGB artwork. Reduce the linear pixels in place before encoding
    // each mip. Both original textures have power-of-two dimensions.
    static raysynapse::render::Texture texture(const char* name, unsigned w, unsigned h, auto pixel) {
        raysynapse::render::Texture t{name, w, h, 0, raysynapse::render::Format::srgb8, {}};
        std::vector<glm::vec4> pixels(w * h);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x)
                pixels[y * w + x] = pixel(float(x) + .5f, float(y) + .5f);
        while (true) {
            ++t.levels;
            for (unsigned i = 0; i < w * h; ++i) {
                for (int c = 0; c < 3; ++c) {
                    const float v = pixels[i][c];
                    const float s = v <= .0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.f / 2.4f) - .055f;
                    t.bytes.push_back(static_cast<std::uint8_t>(255.f * s + .5f));
                }
                t.bytes.push_back(static_cast<std::uint8_t>(255.f * pixels[i].a + .5f));
            }
            if (w == 1 && h == 1)
                return t;
            const unsigned nw = (std::max)(1u, w / 2), nh = (std::max)(1u, h / 2);
            for (unsigned y = 0; y < nh; ++y)
                for (unsigned x = 0; x < nw; ++x) {
                    const unsigned i = 2 * (y * w + x), j = i + (h > 1 ? w : 0);
                    const unsigned dx = w > 1 ? 1 : 0;
                    pixels[y * nw + x] = .25f * (pixels[i] + pixels[i + dx] + pixels[j] + pixels[j + dx]);
                }
            w = nw;
            h = nh;
        }
    }

    // A pinstriped cream luggage plate, a stencilled 07 and brass fasteners.
    static glm::vec4 plate(float x, float y, unsigned& printed) {
        const glm::vec4 navy{.011f, .032f, .046f, 1}, red{.52f, .054f, .016f, 1};
        const float u = std::abs(x - 128.f), v = std::abs(y - 64.f);
        const float border = (std::min)(128.f - u, 64.f - v);
        if ((border > 5 && border < 9) || (border > 12 && border < 13)) {
            ++printed;
            return navy;
        }
        if ((x > 45 && x < 60) || (x > 64 && x < 68)) {
            ++printed;
            return red;
        }
        // The dark screw slots and rims share the ink colour but are bare hardware.
        const float screw = glm::length(glm::vec2{u - 99.f, v});
        if (screw < 9)
            return screw > 7 || (v < 1 && screw < 5) ? navy : glm::vec4{.71f, .4f, .12f, 1};
        const float zero = glm::length(glm::vec2{x - 109.f, (std::max)(0.f, v - 14.f)});
        if ((zero >= 12 && zero < 23) || (x >= 143 && x < 192 && y > 27 && y < 38) ||
            (y >= 38 && y < 101 && std::abs(x - 186.f + (y - 38.f) * .45f) < 6.f)) {
            ++printed;
            return navy;
        }
        return {.93f, .77f, .48f, 1};
    }

    static Geometry label(const Scene& scene, glm::vec3 center) {
        namespace fx = raysynapse::render::fx;
        fx::DecalSpec spec;
        spec.box = fx::DecalBox::fromNormal(center, {0, 0, 1}, {.085f, .045f, .004f});
        spec.minNormalDot = .99f;
        spec.surfaceOffset = .0006f;
        spec.uvMin.y = 1;
        spec.uvMax.y = 0;
        spec.node = static_cast<std::uint32_t>(scene.nodes.size());
        spec.material = static_cast<std::uint32_t>(scene.materials.size());
        std::vector<bool> visible;
        scene.updateVisibility(visible);
        for (std::uint32_t i = 0; i < scene.draws.size(); ++i) {
            const auto& d = scene.draws[i];
            if (!visible.at(d.node) || scene.materials.at(d.material).blend)
                continue;
            const auto bounds = raysynapse::render::worldBounds(d.minimum, d.maximum, scene.nodes[d.node].world);
            if (glm::any(
                    glm::greaterThan(glm::abs(bounds.center - center), bounds.half + spec.box.halfExtent)))
                continue;
            auto mesh = fx::projectDecal(scene, i, spec);
            // Reject partial, overlapped, back-facing, or overly fragmented receivers.
            if (validPlate(mesh))
                return mesh;
        }
        throw std::invalid_argument("No flat receiver at the luggage plate position");
    }

    static Geometry motes(const raysynapse::render::fx::EmitterSpec& emitter, glm::vec3 eye, glm::vec3 forward,
                          float time) {
        if (!(time >= 0.f))
            throw std::invalid_argument("Expected nonnegative scene time");
        // Prewarm for one lifetime. At 32 births/s with an 8s lifetime there
        // are always exactly 256 quads, including at a birth/death boundary.
        auto mesh =
            raysynapse::render::fx::buildParticles(emitter, time + 8.f, {eye, forward, {0, 1, 0}, false, true});
        if (mesh.vertices.size() != count * 4)
            throw std::logic_error("Particle count changed");
        // The birth and expiry bands remain completely invisible.
        for (std::size_t k = 0; k < mesh.vertices.size(); k += 4) {
            const auto p = (mesh.vertices[k].position + mesh.vertices[k + 2].position) * .5f;
            const float height = p.y - emitter.origin.y - 1.18f;
            const float fade = glm::smoothstep(0.f, .35f, 1.08f - std::abs(height)) *
                               glm::smoothstep(.10f, .45f, glm::distance(p, eye));
            for (unsigned i = 0; i < 4; ++i)
                mesh.vertices[k + i].color.a *= fade;
        }
        return mesh;
    }

  public:
    [[nodiscard]] const DynamicRange& range() const { return motes_; }
    [[nodiscard]] std::size_t liveCount() const { return motes_.vertexCount() / 4; }

    void prepare(Scene& scene, glm::vec3 decalCenter, glm::vec3 emitterCenter, bool varnish = false) {
        namespace fx = raysynapse::render::fx;
        if (scene.deform.firstDraw != UINT32_MAX || scene.deform.firstVertex != UINT32_MAX ||
            scene.deform.revision)
            throw std::invalid_argument("Scene effects require an unused deformation range");
        auto tag = label(scene, decalCenter);
        fx::EmitterSpec emitter;
        emitter.node = tag.node;
        emitter.material = tag.material + 1;
        emitter.origin = emitterCenter - glm::vec3{0, 1.18f, 0};
        emitter.spawnExtent = {1.785f, .08f, .625f};
        emitter.velocityMin = {-.024f, .295f, -.013f};
        emitter.velocityMax = {.024f, .295f, .013f};
        emitter.gravity = {};
        emitter.emitRate = 32.f;
        emitter.minLifetime = emitter.maxLifetime = 8.f;
        emitter.startSize = {.016f, .016f};
        emitter.endSize = {.012f, .012f};
        emitter.sizeVariation = .64f;
        emitter.startColor.a = .27f;
        emitter.endColor.a = .14f;
        auto cloud = motes(emitter, emitterCenter + glm::vec3{0, 0, 3}, {0, 0, -1}, 0);
        const glm::vec3 half{2.f, 1.3f, .75f};
        cloud.minimum = emitterCenter - half;
        cloud.maximum = emitterCenter + half;

        raysynapse::render::Material brass{"Enamel luggage plate"};
        brass.metallic = .35f;
        brass.roughness = .33f;
        brass.albedo = static_cast<int>(scene.textures.size());
        raysynapse::render::Material glow{"Dust in light"};
        glow.emissive = {2.1f, 1.35f, .61f};
        glow.blend = true;
        glow.albedo = brass.albedo + 1;

        const auto v = scene.vertices.size(), i = scene.indices.size(), d = scene.draws.size();
        try {
            std::vector<std::uint8_t> coverage;
            if (varnish)
                coverage.reserve(512 * 256);
            scene.textures.push_back(texture("Luggage 07", 512, 256, [&](float x, float y) {
                // Integrate the curved lettering and fasteners before building linear-light mips.
                glm::vec4 ink{0};
                unsigned printed = 0;
                for (float dy : {-.125f, .125f})
                    for (float dx : {-.125f, .125f})
                        ink += plate(.5f * x + dx, .5f * y + dy, printed);
                if (varnish)
                    coverage.push_back(static_cast<std::uint8_t>((printed * 255 + 2) / 4));
                return .25f * ink;
            }));
            scene.textures.push_back(texture("Soft mote", 32, 32, [](float x, float y) {
                const glm::vec2 q{(x - 16.f) / 15.f, (y - 16.f) / 15.f};
                const float a = (std::max)(0.f, 1.f - glm::dot(q, q));
                return glm::vec4{1, 1, 1, a * a * a};
            }));
            if (varnish) {
                const auto& base = scene.textures[brass.albedo];
                raysynapse::render::Texture orm{"Luggage 07 varnish", base.width, base.height, base.levels,
                                            raysynapse::render::Format::rgba8, {}};
                orm.bytes.assign(base.bytes.size(), 255);
                raysynapse::render::applyRoughnessMask(orm, coverage, .6f);
                brass.orm = static_cast<int>(scene.textures.size());
                scene.textures.push_back(std::move(orm));
            }
            scene.nodes.push_back({"Luggage plate and dust"});
            scene.materials.push_back(brass);
            scene.materials.push_back(glow);
            (void)fx::appendToScene(scene, tag).value();
            const auto start = static_cast<std::uint32_t>(scene.vertices.size());
            const auto draw = fx::appendToScene(scene, cloud).value();
            motes_ = DynamicRange(scene, draw, 1, start, cloud.vertices.size());
            scene.deform = {draw, start, 1};
            dust = emitter;
        } catch (...) {
            scene.draws.resize(d);
            scene.vertices.resize(v);
            scene.indices.resize(i);
            scene.textures.resize(brass.albedo);
            scene.nodes.resize(tag.node);
            scene.materials.resize(tag.material);
            throw;
        }
    }

    void update(Scene& scene, glm::vec3 eye, glm::vec3 forward, float time) const {
        if (motes_.empty())
            return;
        if (!motes_.startsTail(scene) || !motes_.matches(scene))
            throw std::logic_error("Scene effects no longer own the dynamic geometry");
        const auto cloud = motes(dust, eye, forward, time);
        std::copy(cloud.vertices.begin(), cloud.vertices.end(), scene.vertices.begin() + motes_.firstVertex());
        ++scene.deform.revision;
    }
};

} // namespace model_viewer
