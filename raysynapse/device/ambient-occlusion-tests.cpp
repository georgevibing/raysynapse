// CPU checks for ambient occlusion: the horizon kernel of shaders/ambient-occlusion.slang,
// ported to double precision in ambient-occlusion.hpp, against a reference that marches
// cosine-weighted rays through the same depth image. Also the settings, the constants the
// devices upload, the multiple-bounce fit and the packed field.
#include "ambient-occlusion.hpp"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cstdio>
#include <functional>
#include <string>

namespace {
using namespace raysynapse::gpu;
using namespace raysynapse::gpu::detail;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "ambient-occlusion: FAILED %s\n", what.c_str());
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

// A ray from the eye-relative origin `o` along `d` against the scene. Returns the distance.
using Scene = std::function<std::optional<double>(glm::dvec3 o, glm::dvec3 d)>;
std::optional<double> plane(glm::dvec3 o, glm::dvec3 d, glm::dvec3 point, glm::dvec3 normal) {
    const double den = glm::dot(d, normal);
    if (std::abs(den) < 1e-12)
        return std::nullopt;
    const double t = glm::dot(point - o, normal) / den;
    return t > 0 ? std::optional(t) : std::nullopt;
}
std::optional<double> box(glm::dvec3 o, glm::dvec3 d, glm::dvec3 lo, glm::dvec3 hi) {
    double near = -1e300, far = 1e300;
    for (int a = 0; a < 3; ++a) {
        if (std::abs(d[a]) < 1e-15) {
            if (o[a] < lo[a] || o[a] > hi[a])
                return std::nullopt;
            continue;
        }
        double t0 = (lo[a] - o[a]) / d[a], t1 = (hi[a] - o[a]) / d[a];
        if (t0 > t1)
            std::swap(t0, t1);
        near = std::max(near, t0);
        far = std::min(far, t1);
    }
    return near <= far && near > 0 ? std::optional(near) : std::nullopt;
}
std::optional<double> nearest(std::initializer_list<std::optional<double>> hits) {
    std::optional<double> best;
    for (const auto& h : hits)
        if (h && (!best || *h < *best))
            best = h;
    return best;
}

// Scene positions are relative to the eye. A camera looking along `forward`.
OcclusionImage render(const Scene& scene, glm::dvec3 forward, unsigned w, unsigned h, double fovY, double ortho = 0,
                      bool down = false) {
    OcclusionImage image;
    image.width = w;
    image.height = h;
    image.forward = glm::normalize(forward);
    image.right = glm::normalize(glm::cross(image.forward, down ? glm::dvec3(0, 0, -1) : glm::dvec3(0, 1, 0)));
    image.up = glm::cross(image.right, image.forward);
    image.parallel = ortho > 0;
    image.focal = image.parallel ? h / ortho : .5 * h / std::tan(fovY / 2);
    image.positions.resize(std::size_t(w) * h);
    for (unsigned y = 0; y < h; ++y)
        for (unsigned x = 0; x < w; ++x) {
            const double sx = (x + .5 - .5 * w) / image.focal, sy = (.5 * h - y - .5) / image.focal;
            glm::dvec3 o(0), d;
            if (image.parallel) {
                o = image.right * sx + image.up * sy;
                d = image.forward;
            } else {
                d = glm::normalize(image.forward + image.right * sx + image.up * sy);
            }
            if (const auto t = scene(o, d))
                image.positions[std::size_t(y) * w + x] = o + d * *t;
        }
    return image;
}

// The spatial filter averages the 4 x 4 noise pattern away on a flat neighbourhood, then
// clamps to [0, 1].
double filtered(const OcclusionImage& image, int x, int y, double radius, OcclusionQuality quality,
                unsigned frame = 0, bool accumulate = false) {
    const auto tier = occlusionTier(quality);
    const double reach = occlusionReach * image.height;
    double sum = 0;
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i)
            sum += occlusionKernel(image, x, y, radius, tier.slices, tier.steps,
                                   occlusionNoise(i, j, frame, accumulate), reach);
    return std::min(1., sum / 16);
}

void settings() {
    rejects([] { validateOcclusion({.enabled = true, .radius = 0}); }, "AmbientOcclusion::radius");
    rejects([] { validateOcclusion({.enabled = true, .radius = 17}); }, "AmbientOcclusion::radius");
    rejects([] { validateOcclusion({.enabled = true, .radius = std::nanf("")}); }, "AmbientOcclusion::radius");
    rejects([] { validateOcclusion({.enabled = true, .strength = 1.5f}); }, "AmbientOcclusion::strength");
    rejects([] { validateOcclusion({.enabled = true, .strength = -.1f}); }, "AmbientOcclusion::strength");
    rejects([] { validateOcclusion({.enabled = true, .quality = OcclusionQuality(7)}); }, "AmbientOcclusion::quality");
    validateOcclusion({});
    expect(occlusionTier(OcclusionQuality::low).slices == 2 && occlusionTier(OcclusionQuality::high).steps == 10,
           "tiers");
}

void bounce() {
    for (float albedo : {0.f, .18f, .5f, .9f, 1.f}) {
        expect(multiBounce(1, albedo) == 1, "full visibility stays exactly 1 at albedo " + std::to_string(albedo));
        float last = 0;
        for (int i = 0; i <= 100; ++i) {
            const float v = i / 100.f, b = multiBounce(v, albedo);
            expect(b >= v - 1e-6f && b <= 1, "the bounce never darkens");
            expect(b >= last - 1e-6f, "the bounce rises with visibility");
            last = b;
        }
    }
    // Jimenez et al. 2016, figure 8: a white surface at half visibility keeps most of its light.
    expect(multiBounce(.5f, 1) > .8f && multiBounce(.5f, 0) == .5f, "albedo-aware bounce");
}

void packing() {
    for (float v : {0.f, .25f, .5f, .999f, 1.f})
        for (float d : {.05f, 1.f, 37.5f, 900.f}) {
            const auto f = unpackField(packField(v, 9, d));
            expect(std::abs(f.visibility - v) <= .5f / 4095 + 1e-6f, "visibility round trip");
            expect(f.frames == 9 && std::abs(f.depth - d) <= d / 1024, "frames and depth round trip");
        }
    expect(unpackField(packField(.5f, 99, 1)).frames == 15, "frames saturate at 15");
    expect(fromHalf(toHalf(1.f)) == 1.f && fromHalf(toHalf(65504.f)) == 65504.f, "half conversion");
}

void constantsMatchTheCamera() {
    const glm::vec3 eye(3, 1.7f, -4);
    for (bool parallel : {false, true}) {
        const glm::mat4 view = glm::lookAtRH(eye, eye + glm::normalize(glm::vec3(.3f, -.2f, -1)), {0, 1, 0});
        glm::mat4 proj = parallel ? glm::orthoRH_ZO(-8.f, 8.f, -4.5f, 4.5f, .1f, 60.f)
                                  : glm::perspectiveRH_ZO(.9f, 16 / 9.f, .1f, 60.f);
        // A jitter of a third of a pixel, as the renderer applies it.
        if (parallel)
            proj[3][0] -= 2 * .33f / 1600;
        else
            proj[2][0] += 2 * .33f / 1600;
        const glm::mat4 vp = proj * view;
        const auto f = occlusionFrame(vp, eye, {}, 1600, 900, {.enabled = true}, true, true, 5);
        expect((f.forward.w == 1) == parallel, "orthographic flag");
        const glm::vec3 world(5, .2f, -15);
        const glm::vec4 clip = vp * glm::vec4(world, 1);
        const glm::vec4 back = f.unproject * glm::vec4(glm::vec3(clip) / clip.w, 1);
        const glm::vec3 relative = glm::vec3(back) / back.w;
        expect(glm::length(relative - (world - eye)) < 1e-3f, "unprojection returns the eye-relative position");
        expect(std::abs(glm::dot(glm::vec3(f.forward), glm::vec3(f.right))) < 1e-5f &&
                   std::abs(glm::dot(glm::vec3(f.forward), glm::vec3(f.up))) < 1e-5f,
               "screen axes are perpendicular to forward despite jitter");
        const float scale = parallel ? 900 / 9.f : .5f * 900 / std::tan(.45f);
        expect(std::abs(f.up.w - scale) < 1e-2f * scale, "pixels per metre");
        // The depth key is inverse axial depth (axial if parallel), affine in the depth value.
        const float axial = glm::dot(world - eye, glm::vec3(f.forward));
        const float key = f.depth.x * (clip.z / clip.w) + f.depth.y;
        const float expected = parallel ? axial : 1 / axial;
        expect(std::abs(key - expected) < 1e-3f * expected, "depth key");
        expect(f.depth.z == 1, "clear depth");
        expect(glm::vec3(f.eye) == eye, "eye for the header");
        // The header's matrix is the inverse of unproject: eye-relative positions to clip space.
        const glm::vec4 again = glm::inverse(f.unproject) * glm::vec4(world - eye, 1);
        expect(glm::length(glm::vec2(again) / again.w - glm::vec2(clip) / clip.w) < 1e-4f, "header projection");
        expect(occlusionFrame(vp, eye, {}, 1600, 900, {.enabled = true}, true, true, 5, true).depth.z == 0,
               "reversed clear depth");
    }
}

// The field applies from the second frame of a view and starts again only at a cut, a new
// size, new settings or a jump of the camera.
void history() {
    const AmbientOcclusion on{.enabled = true};
    const OcclusionCamera at{{0, 1.7f, 0}, {0, 0, -1}};
    OcclusionTrack track;
    auto step = occlusionStep(track, on, 64, 32, false, false, at, true);
    expect(step.run && !step.apply, "first frame: run, apply nothing");
    occlusionRecorded(track, on, 64, 32, step);
    const OcclusionCamera walked{{.1f, 1.7f, 0}, glm::normalize(glm::vec3(.1f, 0, -1))};
    step = occlusionStep(track, on, 64, 32, false, false, walked, true);
    expect(step.apply && step.history && !step.reproject && step.read != step.write, "walking keeps the field");
    expect(occlusionConstant(step, on, 64, 32) == glm::vec4(1, 0, 64, 32), "constant with motion");
    // The renderer reset its motion (a lens or effects change): apply through the field's
    // camera, blend nothing.
    step = occlusionStep(track, on, 64, 32, false, true, walked, true);
    expect(step.apply && !step.history && step.reproject, "a reset applies through the header without history");
    expect(occlusionConstant(step, on, 64, 32) == glm::vec4(1, 1, 64, 32), "constant of a reset");
    expect(!occlusionStep(track, on, 64, 32, true, false, at, true).apply, "a cut drops it");
    expect(!occlusionStep(track, on, 64, 32, true, true, at, true).apply, "a cut with a reset drops it");
    expect(!occlusionStep(track, on, 64, 33, false, false, at, true).apply, "a new size drops it");
    expect(!occlusionStep(track, {.enabled = true, .radius = 1}, 64, 32, false, false, at, true).apply,
           "new settings drop it");
    // The renderer kept its motion, so this is speed and no jump.
    step = occlusionStep(track, on, 64, 32, false, false, {{1, 1.7f, 0}, {0, 0, -1}}, true);
    expect(step.apply && step.history && !step.reproject, "a fast camera keeps it");
    expect(!occlusionStep(track, on, 64, 32, false, true, {{1, 1.7f, 0}, {0, 0, -1}}, true).apply,
           "a jump with a reset drops it");
    expect(occlusionStep(track, on, 64, 32, false, false, {at.eye, {1, 0, 0}}, true).apply, "a fast turn keeps it");
    expect(!occlusionStep(track, on, 64, 32, false, true, {at.eye, {1, 0, 0}}, true).apply, "a turn with a reset drops it");
    step = occlusionStep(track, on, 64, 32, false, false, at, false);
    expect(step.apply && !step.history, "single sampling applies without blending");
    expect(!occlusionStep(track, {}, 64, 32, false, false, at, true).run, "off runs nothing");
    // Rays need the frames before, also in a view that keeps none. They need the probes too.
    const AmbientOcclusion rays{.enabled = true, .quality = OcclusionQuality::traced};
    occlusionRecorded(track, rays, 64, 32, step);
    step = occlusionStep(track, rays, 64, 32, false, false, at, false);
    expect(step.apply && step.history && step.frame == track.frames, "rays blend and move their noise");
    expect(occlusionConstant(step, rays, 64, 32) == glm::vec4(5, 0, 64, 32), "constant of traced light");
    expect(supportedOcclusion(rays, true).quality == OcclusionQuality::traced, "probes allow rays");
    OcclusionTrack cold;
    for (bool cut : {false, true}) {
        auto first = occlusionStep(cold, rays, 64, 32, cut, true, at, true, true);
        expect(first.run && first.current && !first.apply && !first.history && first.cameraField() == first.write &&
                   first.write != first.read, "a cold point trace reads its own result without history");
        expect(occlusionConstant(first, rays, 64, 32) == glm::vec4(4.f + 2.f / 3.f, 1, 64, 32),
               "the first point trace keeps a probe contribution and uses its camera header");
        occlusionRecorded(cold, rays, 64, 32, first);
        auto warm = occlusionStep(cold, rays, 64, 32, false, false, at, true, true);
        expect(warm.apply && warm.history && !warm.current && warm.cameraField() == first.write &&
                   warm.frame == first.frame + 1, "the next draw reads the same field and advances once");
        expect(occlusionConstant(warm, rays, 64, 32) == glm::vec4(5, 0, 64, 32), "full strength after the first draw");
    }
    expect(!occlusionStep(cold, rays, 64, 32, true, true, at, true).current, "per-pixel cuts wait for depth");
    expect(!occlusionStep(cold, on, 64, 32, true, true, at, true, true).current, "no early trace for horizons");
    expect(!occlusionStep(cold, {}, 64, 32, true, true, at, true, true).current, "no early field when disabled");
    expect(occlusionStep(cold, rays, 80, 40, false, false, at, true, true).current, "resize starts a new point field");
    const auto fallback = supportedOcclusion(rays, false);
    expect(fallback.quality == OcclusionQuality::high, "without probes the screen answers");
    expect(!occlusionStep(track, fallback, 64, 32, false, false, at, true).apply, "a changed technique starts again");
    expect(supportedOcclusion(on, false) == on, "other tiers stay");
    const auto camera = occlusionCamera(glm::inverse(glm::perspectiveRH_ZO(.9f, 2.f, .1f, 50.f) *
                                                     glm::lookAtRH(glm::vec3(1, 2, 3), glm::vec3(1, 2, 2), {0, 1, 0})),
                                        {1, 2, 3});
    expect(glm::length(camera.forward - glm::vec3(0, 0, -1)) < 1e-4f, "camera forward from the matrices");
}

// An open plane is unoccluded from every angle, down to grazing views.
void openPlane() {
    for (double grazing : {90., 45., 15., 5.}) {
        const double a = glm::radians(grazing), height = 1.7;
        const glm::dvec3 forward(0, -std::sin(a), -std::cos(a));
        const Scene floor = [&](glm::dvec3 o, glm::dvec3 d) { return plane(o, d, {0, -height, 0}, {0, 1, 0}); };
        const auto image = render(floor, forward, 320, 180, .9, 0, true);
        double worst = 1;
        for (int y = 2; y < 178; y += 7)
            for (int x = 2; x < 318; x += 7)
                if (image.at(x, y))
                    for (auto q : {OcclusionQuality::low, OcclusionQuality::medium, OcclusionQuality::high})
                        for (unsigned frame : {0u, 7u})
                            worst = std::min(worst, filtered(image, x, y, .5, q, frame, frame > 0));
        expect(worst >= .99, "open plane at " + std::to_string(grazing) + " degrees: visibility " +
                                 std::to_string(worst));
        // Each pixel alone, with any one noise cell: the filter loses cells at an edge or the sky.
        double single = 1;
        const auto tier = occlusionTier(OcclusionQuality::medium);
        for (int y = 2; y < 178; y += 7)
            for (int x = 2; x < 318; x += 7)
                if (image.at(x, y))
                    for (int cell = 0; cell < 16; cell += 3)
                        single = std::min(single, occlusionKernel(image, x, y, .5, tier.slices, tier.steps,
                                                                  occlusionNoise(cell % 4, cell / 4, 0, false),
                                                                  occlusionReach * image.height));
        expect(single >= .99, "open plane at " + std::to_string(grazing) + " degrees, one noise cell: visibility " +
                                  std::to_string(single));
        // The same floor cut by a far plane 80 m away: the last rows meet the sky.
        const Scene cut = [&](glm::dvec3 o, glm::dvec3 d) -> std::optional<double> {
            const auto t = floor(o, d);
            return t && glm::dot(o + d * *t, forward) < 80 ? t : std::nullopt;
        };
        const auto far = render(cut, forward, 320, 180, .9, 0, true);
        double edge = 1;
        for (int y = 1; y < 179; ++y)
            for (int x = 1; x < 319; x += 3)
                if (far.at(x, y) && !far.at(x, y - 1))
                    for (int row = 0; row < 3; ++row)
                        for (int cell = 0; cell < 16; cell += 5)
                            edge = std::min(edge, occlusionKernel(far, x, y + row, .5, tier.slices, tier.steps,
                                                                  occlusionNoise(cell % 4, cell / 4, 0, false),
                                                                  occlusionReach * far.height));
        // A sample whose footprint touches the sky is skipped, as one off the screen is.
        std::printf("ambient-occlusion: open plane at %.0f degrees, beside the sky: least visibility %.4f\n", grazing,
                    edge);
        expect(edge >= .99, "open plane at " + std::to_string(grazing) + " degrees beside the sky: visibility " +
                                std::to_string(edge));
    }
}

// Two planes meeting at 90 degrees: the floor and a wall 3 m ahead.
struct Crease {
    double radius = .5;
    OcclusionImage image;
    Crease() {
        const glm::dvec3 eye(0, 1.6, 0); // World positions; the scene works relative to the eye.
        const Scene scene = [&](glm::dvec3 o, glm::dvec3 d) {
            return nearest({plane(o, d, glm::dvec3(0, 0, 0) - eye, {0, 1, 0}),
                            plane(o, d, glm::dvec3(0, 0, -3) - eye, {0, 0, 1})});
        };
        image = render(scene, glm::normalize(glm::dvec3(.35, -.45, -1)), 480, 270, .9);
    }
};
void crease() {
    Crease c;
    const auto& image = c.image;
    double error = 0, fine = 0, worst = 0;
    int count = 0;
    for (int y = 4; y < 266; y += 8)
        for (int x = 4; x < 476; x += 8) {
            const auto& p = image.at(x, y);
            if (!p)
                continue;
            const glm::dvec3 world = *p + glm::dvec3(0, 1.6, 0);
            const bool onFloor = std::abs(world.y) < 1e-6;
            const double gap = onFloor ? world.z + 3 : world.y; // Distance to the other plane.
            if (gap > c.radius || gap < .01)
                continue;
            const glm::dvec3 normal = onFloor ? glm::dvec3(0, 1, 0) : glm::dvec3(0, 0, 1);
            const double reference = referenceVisibility(image, x, y, normal, c.radius, 32, 192);
            const double kernel = filtered(image, x, y, c.radius, OcclusionQuality::medium);
            const auto many = occlusionKernel(image, x, y, c.radius, 32, 48, {.5, .5}, 1e9);
            error += std::abs(kernel - reference);
            fine += std::abs(many - reference);
            worst = std::max(worst, std::abs(kernel - reference));
            ++count;
        }
    expect(count > 300, "crease samples: " + std::to_string(count));
    std::printf("ambient-occlusion: crease, %d pixels within %.2f m: medium MAE %.4f (worst %.4f), "
                "32 slices MAE %.4f\n",
                count, c.radius, error / count, worst, fine / count);
    expect(error / count <= .05, "medium kernel mean error at the crease " + std::to_string(error / count));
    expect(fine / count <= .03, "the closed-form slice integral converges to the reference " + std::to_string(fine / count));
    // Monotonic toward the crease along one column of floor pixels.
    double last = 2;
    for (int y = 269; y >= 0; --y) {
        const auto& p = image.at(239, y);
        if (!p)
            continue;
        const glm::dvec3 world = *p + glm::dvec3(0, 1.6, 0);
        if (std::abs(world.y) > 1e-6 || world.z + 3 > c.radius * 1.2)
            continue;
        const double v = filtered(image, 239, y, c.radius, OcclusionQuality::medium);
        expect(v <= last + .01, "darker toward the crease at " + std::to_string(world.z + 3) + " m: " +
                                    std::to_string(v) + " after " + std::to_string(last));
        last = std::min(last, v);
    }
}

// A thin post 2 m away in front of a wall 20 m behind it. The wall beside the post's
// silhouette must not darken: the post is far outside the radius.
void thinPost() {
    const Scene scene = [&](glm::dvec3 o, glm::dvec3 d) {
        return nearest({plane(o, d, {0, 0, -22}, {0, 0, 1}), box(o, d, {-.05, -3, -2.05}, {.05, 3, -1.95})});
    };
    const auto image = render(scene, {0, 0, -1}, 320, 180, .9);
    double worst = 1;
    for (int y = 10; y < 170; ++y)
        for (int x = 120; x < 200; ++x) {
            const auto& p = image.at(x, y);
            if (!p || p->z > -21)
                continue; // Only the wall.
            for (auto q : {OcclusionQuality::low, OcclusionQuality::medium, OcclusionQuality::high})
                for (double radius : {.5, 2.})
                    worst = std::min(worst, filtered(image, x, y, radius, q, 3, true));
        }
    expect(worst >= .99, "no halo on the wall behind a thin post: " + std::to_string(worst));
}

// The orthographic kernel against its reference, at the same crease.
void parallel() {
    const glm::dvec3 eye(0, 4, 4);
    const Scene scene = [&](glm::dvec3 o, glm::dvec3 d) {
        return nearest({plane(o, d, glm::dvec3(0, 0, 0) - eye, {0, 1, 0}),
                        plane(o, d, glm::dvec3(0, 0, -1) - eye, {0, 0, 1})});
    };
    const auto image = render(scene, glm::normalize(glm::dvec3(.3, -.6, -1)), 320, 180, 0, 4);
    double error = 0;
    int count = 0;
    for (int y = 4; y < 176; y += 4)
        for (int x = 4; x < 316; x += 4) {
            const auto& p = image.at(x, y);
            if (!p)
                continue;
            const glm::dvec3 world = *p + eye;
            const bool onFloor = std::abs(world.y) < 1e-6;
            const double gap = onFloor ? world.z + 1 : world.y;
            if (gap > .5 || gap < .01)
                continue;
            const glm::dvec3 normal = onFloor ? glm::dvec3(0, 1, 0) : glm::dvec3(0, 0, 1);
            error += std::abs(filtered(image, x, y, .5, OcclusionQuality::medium) -
                              referenceVisibility(image, x, y, normal, .5, 32, 192));
            ++count;
        }
    expect(count > 50 && error / count <= .05, "orthographic crease mean error " + std::to_string(error / count));
}
} // namespace

int main() {
    settings();
    bounce();
    packing();
    constantsMatchTheCamera();
    history();
    openPlane();
    crease();
    thinPost();
    parallel();
    if (failures) {
        std::fprintf(stderr, "ambient-occlusion: %d failures\n", failures);
        return 1;
    }
    std::puts("ambient-occlusion: settings, bounce, packing, constants, history, open plane, crease, thin post and "
              "orthographic passed");
    return 0;
}
