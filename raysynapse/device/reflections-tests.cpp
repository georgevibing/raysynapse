// CPU contracts for screen-space reflections: the ray march of shaders/reflections.slang against a
// synthetic depth image of a floor, a far wall and a thin post, with analytic answers. Also the
// fades, the cone level, the per-view source, mirrored views and validation.
#include "passes/reflection.hpp"
#include "reflections.hpp"
#include <cmath>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::gpu;
using raysynapse::render::Perspective;
static_assert(detail::reflectionBytes(1, 1) == 24 + 24);
static_assert(detail::reflectionBytes(5, 3) == 5 * 3 * 8 + (3 * 2 + 1) * 16 + 24);
static_assert(detail::reflectionBytes(1, 15) == 15 * 8 + (8 + 4 + 2 + 1) * 16 + 28);
static_assert(detail::reflectionBytes(1920, 1080) == 27643200 + 4 * (240 * 135 + 5));
// Four 1800 x 1080 4x views fit the target budget only without the reflection reservation.
constexpr auto plain = std::uint64_t(1800) * 1080 * 100;
static_assert(4 * plain < (768u << 20));
static_assert(4 * (plain + detail::reflectionBytes(1800, 1080)) > (768u << 20));
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "reflections: FAILED %s\n", what.c_str());
        ++failures;
    }
}
template <class F> void rejects(F&& f, const char* field) {
    try {
        f();
    } catch (const std::invalid_argument& e) {
        expect(std::string(e.what()).find(field) != std::string::npos, std::string("message names ") + field);
        return;
    }
    expect(false, std::string("rejects ") + field);
}

void mirroredViews() {
    const ReflectionState idle;
    expect(idle.technique == ReflectionTechnique::off && idle.plane == UINT32_MAX && idle.target == UINT32_MAX &&
               !idle.movingMirror,
           "no mirror before a successful submission");
    expect(std::string(reflectionName(ReflectionTechnique::planar)) == "planar", "name the active mirror");
    expect(detail::mirrorExtent(1920, 1080) == glm::uvec2(1440, 810), "high reserves three quarters per axis");
    expect(detail::mirrorExtent(5, 1) == glm::uvec2(4, 1) &&
               detail::mirrorExtent(5, 1, ReflectionQuality::medium) == glm::uvec2(3, 1),
           "round each dimension up, including a one-pixel side");
    expect(detail::mirrorBytes(1920, 1080, 1) == 29542224 && detail::mirrorBytes(1920, 1080, 4) == 93312000,
           "count colour, motion and depth, with the two mip chains only at one sample");
    expect(idle.missingMirrorBytes == 0, "no memory is missing before a view asks for a mirror");
    const auto fixed = [](unsigned w, unsigned h, unsigned samples, bool temporal = false) {
        return detail::mirrorBytes(w, h, samples, temporal) <= detail::mirrorBudget;
    };
    expect(fixed(1920, 1080, 4) && fixed(3840, 2160, 1) && !fixed(3840, 2160, 4) && !fixed(3840, 2160, 1, true) &&
               fixed(1920, 1080, 4, true),
           "without reported memory 1080p always mirrors, and 4K with one sample and no history");

    expect(detail::mirrorBytes(1920, 1080, 1, true) == 48204624 &&
               detail::mirrorBytes(1920, 1080, 4, true) == 118188624,
           "temporal mirrors filter the resolved history at both sample counts");

    // At native size the two margins may differ by one pixel. The crop
    // still has to put every camera sample on a mirror pixel centre.
    for (glm::uvec2 scene : {glm::uvec2(960, 540), glm::uvec2(965, 551), glm::uvec2(1287, 724)}) {
        const auto size = scene.x == 1287 ? scene : detail::mirrorExtent(scene.x, scene.y);
        const auto crop = detail::mirrorCrop(scene, size);
        const auto origin = (scene - size) / 2u;
        const auto p = glm::vec2(origin) + glm::vec2(8.5f, 20.5f);
        const glm::vec2 scale(2, -2);
        const auto clip = crop * glm::vec4((p / glm::vec2(scene) - .5f) * scale, .5f, 1.f);
        const auto sample = (glm::vec2(clip) / scale + .5f) * glm::vec2(size);
        expect(glm::length(sample - p + glm::vec2(origin)) < 1e-4f, "moving crop preserves sample centres");
        expect(detail::enclosed(crop, {0, 0, .5f}, glm::vec3(.1f)) &&
                   !detail::enclosed(crop, {.95f, 0, .5f}, glm::vec3(.1f)) &&
                   !detail::enclosed(crop, {0, 0, .95f}, glm::vec3(.1f)),
               "moving mirror requires fully enclosed padding and depth");
    }

    // A translated, oblique plane with unequal half extents. A screen-space flip
    // or a reflection about the origin cannot fix the far corner.
    const ReflectionPlane p{{2, -3, 4}, {.6f, .8f, 0}, {0, 0, 1}, {3, 5}, .05f};
    detail::validatePlane(p);
    detail::validatePlane({.maxRoughness = 1});
    const auto reflect = detail::mirrorTransform(p);
    const glm::vec4 corner(p.center + 3.f * p.tangent + glm::vec3(4, -3, 0), 1);
    const glm::vec4 normal(p.normal, 0);
    const auto above = corner + 2.f * normal, below = corner - 2.f * normal;
    expect(glm::length(reflect * corner - corner) < 1e-5f, "a point on the edge is stationary");
    expect(glm::length(reflect * above - below) < 1e-5f && glm::length(reflect * below - above) < 1e-5f,
           "reflect twice to return to the original point");
    expect(glm::length(reflect * normal + normal) < 1e-5f && std::abs(glm::determinant(reflect) + 1) < 1e-5f,
           "reflect directions without translation and reverse winding");
    const auto clip = detail::mirrorEquation(p);
    expect(std::abs(glm::dot(clip, corner)) < 1e-5f && glm::dot(clip, above) > 0 && glm::dot(clip, below) < 0,
           "clip the submerged side at the rectangle");

    const auto invalid = [](ReflectionPlane bad) {
        rejects([&] { detail::validatePlane(bad); }, "Quality::reflectionPlanes");
    };
    invalid({.center = {0, NAN, 0}});
    invalid({.normal = {0, 0, 0}});
    invalid({.normal = {0, 2, 0}});
    invalid({.tangent = {0, 1, 0}});
    invalid({.tangent = {NAN, 0, 0}});
    invalid({.halfExtent = {0, 1}});
    invalid({.halfExtent = {1, -1}});
    invalid({.halfExtent = {1, INFINITY}});
    for (const float v : {0.f, .049f, 1.01f, NAN})
        invalid({.maxRoughness = v});
}

// Axis-aligned boxes and a floor plane at y = 0, traced per pixel centre into axial depth.
struct Box {
    glm::vec3 lo, hi;
};
struct Scene {
    bool floor = true;
    std::vector<Box> boxes;
    std::optional<float> rayHit(glm::vec3 o, glm::vec3 d) const {
        std::optional<float> best;
        const auto keep = [&](float t) {
            if (t > 0 && (!best || t < *best))
                best = t;
        };
        if (floor && d.y < 0)
            keep(-o.y / d.y);
        for (const auto& b : boxes) {
            float t0 = 0, t1 = 1e9f;
            bool ok = true;
            for (int a = 0; a < 3 && ok; ++a) {
                if (std::abs(d[a]) < 1e-9f) {
                    ok = o[a] >= b.lo[a] && o[a] <= b.hi[a];
                    continue;
                }
                float ta = (b.lo[a] - o[a]) / d[a], tb = (b.hi[a] - o[a]) / d[a];
                if (ta > tb)
                    std::swap(ta, tb);
                t0 = std::max(t0, ta);
                t1 = std::min(t1, tb);
                ok = t0 <= t1;
            }
            if (ok)
                keep(t0);
        }
        return best;
    }
};
struct Image {
    glm::uvec2 size;
    std::vector<float> depth;
    float operator()(int x, int y) const { return depth[size_t(y) * size.x + size_t(x)]; }
};
// jitter moves each pixel's sample up to that many pixels from its centre, as the temporal
// resolve's history stores the depth of the jittered sample.
Image render(const Perspective& camera, const Scene& scene, glm::uvec2 size, float jitter = 0) {
    Image image{size, std::vector<float>(size_t(size.x) * size.y)};
    unsigned seed = 1;
    const auto random = [&] {
        seed = seed * 1664525u + 1013904223u;
        return float(seed >> 8) / float(1 << 24) - .5f;
    };
    for (unsigned y = 0; y < size.y; ++y)
        for (unsigned x = 0; x < size.x; ++x) {
            const float jx = 2 * jitter * random(), jy = 2 * jitter * random();
            const auto ray = camera.ray((float(x) + .5f + jx) / float(size.x), (float(y) + .5f + jy) / float(size.y));
            const auto t = scene.rayHit(ray->origin, ray->direction);
            image.depth[size_t(y) * size.x + x] =
                t ? glm::dot(ray->origin + ray->direction * *t - camera.eye, camera.forward) : 0.f;
        }
    return image;
}
glm::vec2 pixelOf(const Perspective& camera, glm::vec3 p, glm::uvec2 size) {
    return camera.project(p)->uv * glm::vec2(size);
}

detail::ReflectionConstants constantsFor(const Perspective& camera, glm::uvec2 size, ScreenReflections r = {}) {
    detail::ReflectionSource source;
    source.store(camera, 1, size, false);
    return detail::reflectionConstants(source, source.usable(false, size), 1, r, 0, {size, size});
}

detail::ReflectionHit march(const Perspective& camera, const Image& image, glm::vec3 origin, glm::vec3 direction,
                            const ScreenReflections& r = {}, float dither = .5f) {
    const auto c = constantsFor(camera, image.size, r);
    return detail::reflectionMarch(origin, glm::normalize(direction), c, image.size, dither,
                                   [&](int x, int y) { return image(x, y); });
}

const Box wall{{-20, 0, -5.5f}, {20, 20, -5}};
const Box post{{-.1f, 0, -2.1f}, {.1f, 3, -1.9f}};

void wallHit(const Perspective& camera, const char* name) {
    const glm::uvec2 size{320, 180};
    const auto image = render(camera, Scene{true, {wall}}, size);
    const glm::vec3 origin{.4f, 1, 0}, direction = glm::normalize(glm::vec3(.1f, .2f, -1));
    // The wall's front face is z = -5: travel 5 along -z.
    const glm::vec3 expected = origin + direction * (5 / -direction.z);
    for (const float dither : {0.f, .25f, .5f, .99f}) {
        const auto hit = march(camera, image, origin, direction, {}, dither);
        const auto target = pixelOf(camera, expected, size);
        expect(hit.hit(), std::string(name) + ": a ray toward the wall hits it");
        expect(glm::length(hit.pixel - target) <= 1, std::string(name) + ": the hit is within a pixel of the wall point (" +
                                                       std::to_string(glm::length(hit.pixel - target)) + " px)");
        const float distance = glm::length(expected - origin) / 20;
        expect(std::abs(hit.travelled - distance) < .02f, std::string(name) + ": travelled share of maxDistance");
    }
}
} // namespace

int main() {
    mirroredViews();
    const glm::uvec2 size{320, 180};
    Perspective camera{{0, 1.5f, 5}, glm::normalize(glm::vec3(0, -.12f, -1)), 1.f, 16.f / 9, .1f, 200};
    wallHit(camera, "perspective");
    Perspective parallel = camera;
    parallel.orthoHeight = 6;
    wallHit(parallel, "orthographic");

    // Up into empty sky: no surface anywhere along it.
    {
        const auto image = render(camera, Scene{true, {}}, size);
        expect(!march(camera, image, {0, 0, 0}, {0, 1, -1}).hit(), "a ray into the sky misses");
        // The same ray toward where the wall would be.
        expect(!march(camera, image, {.4f, 1, 0}, {.1f, .2f, -1}).hit(), "a ray with no wall behind misses");
        // Toward the camera: it reaches the previous eye plane and stops without folding over.
        expect(!march(camera, image, {0, 1, 0}, {0, .1f, 1}).hit(), "a ray toward the eye misses");
    }
    // Shorter than the wall: a maxDistance that ends before it is a miss, not a far hit.
    {
        const auto image = render(camera, Scene{true, {wall}}, size);
        ScreenReflections r;
        r.maxDistance = 3;
        expect(!march(camera, image, {.4f, 1, 0}, {.1f, .2f, -1}, r).hit(), "maxDistance ends the ray");
    }
    // A thin post in front of the wall. A ray that starts behind the post and passes behind it in
    // the image continues to the wall instead of stopping on the post.
    {
        const auto image = render(camera, Scene{true, {wall, post}}, size);
        const glm::vec3 origin{0, .3f, -3}, direction = glm::normalize(glm::vec3(.15f, .2f, -1));
        const glm::vec3 expected = origin + direction * (2 / -direction.z);
        const auto hit = march(camera, image, origin, direction);
        const auto start = pixelOf(camera, origin, size);
        expect(image(int(start.x), int(start.y)) < 7.5f, "the origin is hidden behind the post in the image");
        expect(hit.hit() && glm::length(hit.pixel - pixelOf(camera, expected, size)) <= 1,
               "a ray behind the thin post reaches the wall");
        // A post is as deep as it is wide, however large the thickness is.
        ScreenReflections deep;
        deep.maxThickness = 100;
        const auto passed = march(camera, image, origin, direction, deep);
        expect(passed.hit() && glm::length(passed.pixel - pixelOf(camera, expected, size)) <= 1, "and with a thickness of 100 m");
        // A wide panel with the same right edge looks like the front of something deep, and captures the ray. The
        // thickness says that it is not.
        const Box panel{{-1.5f, 0, -2.1f}, {.1f, 3, -1.9f}};
        const auto wide = render(camera, Scene{true, {wall, panel}}, size);
        const auto stopped = march(camera, wide, origin, direction);
        expect(stopped.hit() && glm::length(stopped.pixel - pixelOf(camera, expected, size)) > 4, "a wide panel counts as deep");
        ScreenReflections thin;
        thin.maxThickness = .5f;
        const auto beyond = march(camera, wide, origin, direction, thin);
        expect(beyond.hit() && glm::length(beyond.pixel - pixelOf(camera, expected, size)) <= 1,
               "with a thickness of 0.5 m a ray passes behind the panel");
    }
    // A ray that passes at least 0.1 m behind the back of a box 8 cm deep (0.18 m behind its stored
    // front) continues to the wall beyond with a thickness of 0.05 m. Control: with the default
    // the box, 0.3 m wide, stops it.
    {
        const Box slab{{-.15f, 0, -2.04f}, {.15f, 3, -1.96f}};
        const auto image = render(camera, Scene{true, {wall, slab}}, size);
        const glm::vec3 direction = glm::normalize(glm::vec3(1, .02f, -1));
        const glm::vec3 origin = glm::vec3(-.15f, .5f, -2.14f) - direction * (.85f / direction.x);
        const glm::vec3 expected = origin + direction * ((5 + origin.z) / -direction.z);
        ScreenReflections thin;
        thin.maxThickness = .05f;
        for (const float dither : {0.f, .5f, .9f}) {
            const auto hit = march(camera, image, origin, direction, thin, dither);
            expect(hit.hit() && glm::length(hit.pixel - pixelOf(camera, expected, size)) <= 1.5f,
                   "a ray 0.1 m behind a thin box reaches the wall (dither " + std::to_string(dither) + ")");
            const auto stopped = march(camera, image, origin, direction, {}, dither);
            expect(stopped.hit() && glm::length(stopped.pixel - pixelOf(camera, expected, size)) > 4,
                   "control: the default stops the ray on the box (dither " + std::to_string(dither) + ")");
        }
    }
    // A ray may end up to 3 m behind the front of an object whose visible extent suggests that depth, such as a car,
    // but not behind a post, a bench leg or a wire, with or without a wall behind them. Water on the ground changes
    // nothing of it.
    {
        const auto trace = [&](const Scene& scene, glm::vec3 origin, glm::vec3 direction, float dither, const ScreenReflections& r = {}) {
            const auto image = render(camera, scene, size);
            auto c = constantsFor(camera, size, r);
            const auto depth = [&](int x, int y) { return image(x, y); };
            const auto dry = detail::reflectionMarch(origin, glm::normalize(direction), c, size, dither, depth);
            detail::reflectWet(c);
            const auto wet = detail::reflectionMarch(origin, glm::normalize(direction), c, size, dither, depth);
            expect(dry.pixel == wet.pixel && dry.travelled == wet.travelled && dry.confidence == wet.confidence,
                   "a wet surface reflects what a dry one does (dither " + std::to_string(dither) + ")");
            return dry;
        };
        const Box car{{-.9f, .3f, -4.6f}, {.9f, 1.3f, -.5f}}, leg{{-.03f, 0, -2.1f}, {.03f, .44f, -1.7f}}, close{{-20, 0, -4.5f}, {20, 20, -4}};
        for (const float dither : {0.f, .5f, .9f}) {
            const std::string at = " (dither " + std::to_string(dither) + ")";
            // From the road below the car, 1.4 m behind its front, up to its underside.
            const glm::vec3 road{.2f, .05f, -1.9f};
            const auto below = [&](const ScreenReflections& r) { return trace({true, {wall, car}}, road, {0, .5f, -1}, dither, r); };
            const auto front = below({});
            expect(front.hit() && glm::length(front.pixel - pixelOf(camera, road, size)) < 6, "a road reflects the car above it" + at);
            expect(!(glm::length(below({.maxThickness = .3f}).pixel - front.pixel) < 6),
                   "control: with a thickness of 0.3 m it looks through the front of the car" + at);
            for (const auto& [thing, behind, name, direction] : {std::tuple{post, wall, "a post", glm::vec3(.5f, .12f, -.6f)},
                                                                 {post, close, "a post close to a wall", glm::vec3(.5f, .12f, -.6f)},
                                                                 {leg, wall, "the leg of a bench", glm::vec3(.4f, .03f, -.3f)}}) {
                const glm::vec3 origin{-.35f, .2f, -2.8f};
                const float beyond = (behind.hi.z - origin.z) / direction.z;
                const auto hit = trace({true, {behind, thing}}, origin, direction, dither);
                expect(hit.hit() && glm::length(hit.pixel - pixelOf(camera, origin + direction * beyond, size)) <= 3,
                       std::string("a ray passes behind ") + name + at);
            }
        }
    }
    // A ray that leaves the image misses.
    {
        const auto image = render(camera, Scene{true, {wall}}, size);
        expect(!march(camera, image, {0, 1, 0}, {1, 0, -.05f}).hit(), "a ray leaving the image misses");
    }
    // Mirror floor, nothing above: rays from every floor pixel must not hit the floor itself, also
    // when the stored depth is that of a sample up to half a pixel from the centre.
    for (const float jitter : {0.f, .5f}) {
        const auto image = render(camera, Scene{true, {}}, size, jitter);
        unsigned self = 0, tried = 0;
        for (unsigned y = size.y / 2 + 2; y < size.y; y += 3)
            for (unsigned x = 0; x < size.x; x += 7) {
                const auto ray = camera.ray((float(x) + .5f) / float(size.x), (float(y) + .5f) / float(size.y));
                const auto t = -ray->origin.y / ray->direction.y;
                const glm::vec3 p = ray->origin + ray->direction * t;
                const glm::vec3 r = glm::reflect(ray->direction, glm::vec3(0, 1, 0));
                ++tried;
                for (const float dither : {0.f, .5f, .9f})
                    self += march(camera, image, p, r, {}, dither).hit();
            }
        expect(tried > 100 && self == 0, "no floor pixel reflects the floor (" + std::to_string(self) + " self hits, jitter " +
                                             std::to_string(jitter) + ")");
    }

    // Fades, cone and constants.
    {
        const auto c = constantsFor(camera, size);
        expect(detail::reflectionFade({0, 90}, size, .1f, .1f, c) == 0, "the image edge fades to zero");
        expect(detail::reflectionFade({160, 90}, size, .1f, .1f, c) == 1, "the centre keeps full confidence");
        expect(detail::reflectionFade({160, 90}, size, 1, .1f, c) == 0, "the end of maxDistance fades to zero");
        expect(detail::reflectionFade({160, 90}, size, .1f, .5f, c) == 0, "maxRoughness fades to zero");
        expect(detail::reflectionFade({160, 90}, size, .1f, .37f, c) == 1, "below 0.75 maxRoughness is untouched");
        float last = -1;
        bool monotonic = true;
        for (float x = 0; x <= 40; x += 1) {
            const float f = detail::reflectionFade({x, 90}, size, .1f, .1f, c);
            monotonic &= f >= last;
            last = f;
        }
        expect(monotonic, "the edge fade rises without a step");
        expect(detail::reflectionLevel(.05f, 300) == 0, "a 0.05 mirror reads the full image");
        expect(detail::reflectionLevel(.4f, 50) < detail::reflectionLevel(.4f, 200),
               "a rough reflection blurs more with distance");
        expect(detail::reflectionLevel(.3f, 200) < detail::reflectionLevel(.5f, 200), "and with roughness");
        expect(detail::reflectionLevel(1, 4000) == float(detail::reflectionLevels), "the level is bounded");
    }
    // The source survives colour cuts but not host cuts, sizes or measurement frames.
    {
        detail::ReflectionSource source;
        expect(!source.usable(false, size), "nothing to read before the first frame");
        source.store(camera, .5f, size, false);
        expect(source.usable(false, size), "the next frame reads it");
        expect(!source.usable(true, size), "a host cut does not");
        expect(!source.usable(false, {size.x, size.y + 1}), "a new size does not");
        auto c = detail::reflectionConstants(source, false, 1, {}, 0, {size, size});
        expect(c.limits.x == 0, "an unusable source uploads zero strength");
        const auto half = (size + 1u) / 2u;
        c = detail::reflectionConstants(source, true, .7f, {}, 65, {half, size});
        expect(c.viewport == glm::uvec4(half, size), "scaled reflection history uses the active scene rectangle");
        expect(c.limits.x == .7f && c.eye.w == 2 && c.forward.w == 1, "strength, 1 / gain and the dither frame");
        source.store(camera, 1, size, true);
        expect(!source.usable(false, size), "a measurement frame stores lux, not colour");
        const auto low = detail::reflectionTier(ReflectionQuality::low);
        const auto high = detail::reflectionTier(ReflectionQuality::high);
        expect(low.steps == 16 && low.refinements == 4 && high.steps == 64 && high.refinements == 6, "tiers");
    }
    // Validation names the setting.
    {
        ScreenReflections r;
        detail::validateReflections(1, r);
        detail::validateReflections(0, r);
        rejects([&] { detail::validateReflections(1.5f, r); }, "Effects::reflections");
        rejects([&] { detail::validateReflections(NAN, r); }, "Effects::reflections");
        auto bad = r;
        bad.maxRoughness = 0;
        rejects([&] { detail::validateReflections(1, bad); }, "maxRoughness");
        bad = r;
        bad.maxDistance = 0;
        rejects([&] { detail::validateReflections(1, bad); }, "maxDistance");
        bad = r;
        bad.maxThickness = -1;
        rejects([&] { detail::validateReflections(1, bad); }, "maxThickness");
        bad = r;
        bad.edgeFade = 1;
        rejects([&] { detail::validateReflections(1, bad); }, "edgeFade");
        bad = r;
        bad.quality = ReflectionQuality(7);
        rejects([&] { detail::validateReflections(1, bad); }, "quality");
    }
    if (failures)
        return 1;
    std::puts("reflections: all checks passed");
    return 0;
}
