#include "probes.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace raysynapse::materials;
using glm::vec3;
using glm::vec4;

void require(bool condition, const char* why) {
    if (!condition)
        throw std::runtime_error(why);
}
void rejects(auto f, const char* why) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(why);
}
float apart(vec3 a, vec3 b) {
    const vec3 d = glm::abs(a - b);
    return std::max({d.x, d.y, d.z});
}
std::vector<vec3> directions(int count) {
    std::vector<vec3> result;
    for (int i = 0; i < count; ++i) {
        const double z = 1 - 2 * (i + .5) / count, r = std::sqrt(1 - z * z), a = 1.7 + 2.39996322972865 * i;
        result.emplace_back(glm::dvec3(r * std::cos(a), r * std::sin(a), z));
    }
    return result;
}

// Two unrelated boxes. Neither is centred, cubic or at the origin.
const std::array volumes{ProbeVolume{{-4, 0, -2}, {6, 3, 5}, {.5f, 1.4f, 1}, .5f, .4f, 1},
                         ProbeVolume{{101, -22, 40}, {103, -15, 41.5f}, {102.5f, -20, 40.4f}, .1f, 0, 1}};
const auto white = [](vec3, vec3) { return vec3(1); };

void disabled() {
    const Probes off;
    off.validate();
    require(off == Probes{}, "Default differs");
    for (float value : {off.lower.x, off.lower.w, off.upper.y, off.center.w, off.irradiance[7].z})
        require(value == 0, "Default is not zero");
    require(probeWeight(off, vec3(0)) == 0, "Disabled volume has a weight");
    const vec3 d(0, 0, 1);
    const auto same = localReflection(off, vec3(1, 2, 3), d, .3f);
    require(same.direction == d && same.roughness == .3f, "Disabled volume moves a reflection");

    auto dimmed = bakeProbes(volumes[0], white, 64);
    dimmed.center.w = 0; // A host can keep the bake and switch it off.
    dimmed.validate();
    require(probeWeight(dimmed, volumes[0].center) == 0, "Zero strength has a weight");
}

void limits() {
    const auto good = bakeProbes(volumes[0], white, 64);
    good.validate();
    const auto broken = [&](auto change, const char* why) {
        auto p = good;
        change(p);
        rejects([&] { p.validate(); }, why);
    };
    for (float bad : {NAN, INFINITY, -INFINITY}) {
        broken([&](Probes& p) { p.lower.x = bad; }, "Accepted nonfinite lower");
        broken([&](Probes& p) { p.lower.w = bad; }, "Accepted nonfinite fade");
        broken([&](Probes& p) { p.upper.z = bad; }, "Accepted nonfinite upper");
        broken([&](Probes& p) { p.upper.w = bad; }, "Accepted nonfinite inset");
        broken([&](Probes& p) { p.center.y = bad; }, "Accepted nonfinite center");
        broken([&](Probes& p) { p.center.w = bad; }, "Accepted nonfinite strength");
        for (int k = 0; k < 8; ++k)
            for (int c = 0; c < 4; ++c)
                broken([&](Probes& p) { p.irradiance[size_t(k)][c] = bad; }, "Accepted nonfinite corner");
    }
    Probes lone;
    lone.center.w = NAN;
    rejects([&] { lone.validate(); }, "Accepted NaN in an otherwise empty volume");
    broken([](Probes& p) { std::swap(p.lower.x, p.upper.x); }, "Accepted inverted box");
    broken([](Probes& p) { p.upper.y = p.lower.y; }, "Accepted flat box");
    broken([](Probes& p) { p.center.x = p.upper.x; }, "Accepted center on a face");
    broken([](Probes& p) { p.center.z = p.lower.z - 1; }, "Accepted center outside");
    broken([](Probes& p) { p.lower.w = 0; }, "Accepted zero fade");
    broken([](Probes& p) { p.upper.w = 1.5f; }, "Accepted crossing samples");
    broken([](Probes& p) { p.upper.w = -.1f; }, "Accepted negative inset");
    broken([](Probes& p) { p.center.w = 1.01f; }, "Accepted excess strength");
    broken([](Probes& p) { p.irradiance[3].y = -.01f; }, "Accepted negative light");
    broken([](Probes& p) { p.irradiance[3].y = 65505; }, "Accepted excess light");
    broken([](Probes& p) { p.irradiance[5].w = .5f; }, "Accepted fractional direction");
    broken([](Probes& p) { p.irradiance[5].w = 128; }, "Accepted out of range byte");
    broken([](Probes& p) { p.irradiance[5].w = float(0x7f7f7f); }, "Accepted overlong direction");
    broken([](Probes& p) { p.irradiance[5].w = 16777216; }, "Accepted unrepresentable direction");

    rejects([] { (void)bakeProbes({}, white); }, "Baked an empty box");
    rejects([] { (void)bakeProbes(volumes[0], white, 63); }, "Accepted too few samples");
    rejects([] { (void)bakeProbes(volumes[0], white, 65537); }, "Accepted too many samples");
    for (float bad : {-.01f, 65505.f, NAN, INFINITY}) {
        const auto source = [=](vec3, vec3) { return vec3(1, bad, 1); };
        rejects([&] { (void)bakeProbes(volumes[0], source, 64); }, "Accepted bad radiance");
        rejects([&] { (void)captureEnvironment(vec3(0), source, 4, 2, 32, 32); }, "Captured bad radiance");
    }
    rejects([] { (void)captureEnvironment(vec3(0), white, 0, 2); }, "Accepted empty capture");
    rejects([] { (void)captureEnvironment(vec3(0), white, 4097, 2); }, "Accepted oversized capture");
    rejects([] { (void)captureEnvironment(vec3(NAN), white, 4, 2); }, "Accepted nonfinite capture center");

    bool passed = false;
    try {
        (void)bakeProbes(volumes[0], [](vec3, vec3) -> vec3 { throw std::out_of_range("source"); });
    } catch (const std::out_of_range&) {
        passed = true;
    }
    require(passed, "Lost the callback's exception");
}

void packing() {
    require(packDirection(vec3(0)) == 0 && unpackDirection(0) == vec3(0), "Zero direction changed");
    float worst = 0;
    for (vec3 d : directions(500))
        for (float length : {.1f, .5f, 1.f})
            worst = std::max(worst, apart(unpackDirection(packDirection(d * length)), d * length));
    require(worst <= .5f / 127 + 1e-5f, "Direction round trip");
    rejects([] { (void)packDirection(vec3(0, 1.01f, 0)); }, "Packed an overlong component");
    rejects([] { (void)packDirection(vec3(0, NAN, 0)); }, "Packed a NaN");
}

void irradiance() {
    float uniform = 0, linear = 0, spatial = 0;
    for (const auto& v : volumes) {
        const vec3 size = v.upper - v.lower;
        // A closed white room returns its own radiance for every normal.
        const auto flat = bakeProbes(v, [](vec3, vec3) { return vec3(2, .5f, 0); }, 1024);
        for (vec3 n : directions(40))
            for (vec3 f : {vec3(0), vec3(.3f, .9f, .5f), vec3(1)})
                uniform = std::max(uniform, apart(probeIrradiance(flat, v.lower + f * size, n), {2, .5f, 0}));

        // Lambert scales a linear band by 2/3, independent of the axis.
        for (vec3 axis : {vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1), glm::normalize(vec3(-1, 2, -3))}) {
            const auto slope = bakeProbes(
                v, [=](vec3, vec3 d) { return vec3(1 + .5f * glm::dot(d, axis)); }, 4096);
            for (vec3 n : directions(40))
                linear = std::max(
                    linear, apart(probeIrradiance(slope, v.center, n), vec3(1 + glm::dot(n, axis) / 3)));
        }

        // A trilinear function of position is reproduced between the samples
        // and held constant beyond them. This also fixes the corner order.
        const auto field = [&](vec3 p) {
            const vec3 t = (p - v.lower) / size;
            return vec3(1 + t.x + 2 * t.y, 1 + 3 * t.z, 1 + t.x * t.y * t.z);
        };
        const auto varying = bakeProbes(v, [&](vec3 p, vec3) { return field(p); }, 1024);
        const vec3 lo = v.lower + v.inset, hi = v.upper - v.inset;
        for (int i = 0; i < 125; ++i) {
            const vec3 f = vec3(float(i % 5), float(i / 5 % 5), float(i / 25)) / 4.f;
            const vec3 p = v.lower + f * size;
            const vec3 q = (glm::clamp(p, lo, hi) - lo) / (hi - lo);
            vec3 expected(0);
            for (int k = 0; k < 8; ++k) {
                const vec3 s(float(k & 1), float(k >> 1 & 1), float(k >> 2));
                const vec3 w = glm::mix(1.f - q, q, s);
                expected += field(glm::mix(lo, hi, s)) * (w.x * w.y * w.z);
            }
            spatial = std::max(spatial, apart(probeIrradiance(varying, p, {0, 1, 0}), expected));
        }
    }
    std::cout << "Irradiance max error uniform " << uniform << " linear " << linear << " spatial " << spatial
              << '\n';
    require(uniform < .02f, "Uniform light changed");
    require(linear < .02f, "Directional light mismatch");
    require(spatial < .05f, "Corner interpolation mismatch");

    // A single narrow source would drive an unclamped linear band negative.
    const auto spot = bakeProbes(
        volumes[0], [](vec3, vec3 d) { return vec3(d.y > .95f ? 100.f : 0.f); }, 4096);
    for (vec3 n : directions(200))
        require(probeIrradiance(spot, volumes[0].center, n).x >= 0, "Negative irradiance");
    require(probeIrradiance(spot, volumes[0].center, {0, 1, 0}).x >
                10 * probeIrradiance(spot, volumes[0].center, {0, -1, 0}).x,
            "Lost the light direction");
    const auto dark = bakeProbes(volumes[0], [](vec3, vec3) { return vec3(0); }, 64);
    require(probeIrradiance(dark, volumes[0].center, {0, 1, 0}) == vec3(0), "Light in the dark");
}

void edges() {
    for (const auto& v : volumes) {
        auto p = bakeProbes(v, white, 64);
        for (vec3 inside : {v.lower, v.upper, v.center})
            require(probeWeight(p, inside) == 1, "Faded inside the box");
        for (int axis = 0; axis < 3; ++axis)
            for (float s : {-1.f, 1.f}) {
                float last = 1;
                for (int i = 1; i <= 12; ++i) {
                    vec3 at = v.center;
                    at[axis] = (s < 0 ? v.lower : v.upper)[axis] + s * v.fade * float(i) / 10;
                    const float w = probeWeight(p, at);
                    require(w <= last + 1e-6f, "Fade is not monotonic");
                    if (i == 5)
                        require(std::abs(w - .5f) < .01f, "Fade midpoint");
                    if (i > 10)
                        require(w == 0, "Volume reaches beyond its fade");
                    last = w;
                }
            }
        p.center.w = .25f;
        require(probeWeight(p, v.center) == .25f, "Strength ignored");
    }
}

// Independent intersection. Try all six planes and keep the first hit on a face.
glm::dvec3 hitBox(glm::dvec3 from, glm::dvec3 d, glm::dvec3 lo, glm::dvec3 hi) {
    double best = INFINITY;
    for (int axis = 0; axis < 3; ++axis)
        for (double plane : {lo[axis], hi[axis]}) {
            const double t = (plane - from[axis]) / d[axis];
            if (!(t > 1e-9) || t >= best)
                continue;
            const auto p = from + d * t;
            const double slack = 1e-6 * glm::length(hi - lo);
            if (glm::all(glm::greaterThanEqual(p, lo - slack)) && glm::all(glm::lessThanEqual(p, hi + slack)))
                best = t;
        }
    require(std::isfinite(best), "Reference missed the box");
    return from + d * best;
}

void parallax() {
    double corrected = 0, distant = 0;
    for (const auto& v : volumes) {
        const auto p = bakeProbes(v, white, 64);
        const vec3 size = v.upper - v.lower;
        const double scale = glm::length(size);
        for (vec3 f : {vec3(.1f, .2f, .8f), vec3(.9f, .05f, .4f), vec3(.5f, .9f, .15f)})
            for (vec3 d : directions(300)) {
                const vec3 from = v.lower + f * size;
                const auto r = localReflection(p, from, d, .3f);
                require(std::abs(glm::length(r.direction) - 1) < 1e-5f, "Direction is not unit length");
                require(r.roughness >= .3f * .3f - 1e-6f && r.roughness <= .3f + 1e-6f,
                        "Contact roughness out of range");
                const auto expected = hitBox(from, d, v.lower, v.upper);
                // From the capture position the new direction must see the same point.
                const auto seen = hitBox(v.center, r.direction, v.lower, v.upper);
                const auto old = hitBox(v.center, d, v.lower, v.upper);
                corrected = std::max(corrected, glm::length(seen - expected) / scale);
                distant = std::max(distant, glm::length(old - expected) / scale);
            }
        for (vec3 d : directions(60)) {
            const auto r = localReflection(p, v.center, d, .4f);
            require(apart(r.direction, d) < 1e-4f && std::abs(r.roughness - .4f) < 1e-4f,
                    "Changed a reflection at the capture position");
        }
        // Axis-parallel rays and receivers on a face stay finite.
        for (int axis = 0; axis < 3; ++axis)
            for (float s : {-1.f, 1.f})
                for (vec3 from : {v.lower, v.upper, v.center, v.upper + .5f * v.fade}) {
                    vec3 d(0);
                    d[axis] = s;
                    const auto r = localReflection(p, from, d, .2f);
                    require(std::abs(glm::length(r.direction) - 1) < 1e-4f && std::isfinite(r.roughness),
                            "Degenerate reflection");
                }
        const vec3 outside = v.upper + 2 * v.fade;
        require(localReflection(p, outside, {1, 0, 0}, .2f).direction == vec3(1, 0, 0),
                "Corrected beyond the volume");
    }
    std::cout << "Reflected hit max error " << corrected << " of the diagonal, distant atlas " << distant
              << '\n';
    require(corrected < .001 && distant > .1, "Parallax correction misses the wall");
}

void capture() {
    const vec3 center(3, 4, 5);
    const auto p = captureEnvironment(
        center,
        [&](vec3 from, vec3 d) {
            require(from == center, "Capture moved");
            return 1.f + .5f * d;
        },
        64, 32, 32, 32);
    require(p.width == 128 && p.height == 96, "Capture atlas size");
    const auto texel = [&](uint32_t x, uint32_t y) {
        const auto* v = p.rgba16f.data() + ibl::channel(32, 0, x, y);
        const auto rg = glm::unpackHalf2x16(v[0] | (uint32_t(v[1]) << 16));
        return vec3(rg.x, rg.y, glm::unpackHalf2x16(v[2]).x);
    };
    // Octahedral X runs across and Z runs down. +Y is at the centre.
    require(apart(texel(30, 15), {1.5f, 1, 1}) < .06f && apart(texel(1, 15), {.5f, 1, 1}) < .06f,
            "Capture X orientation");
    require(apart(texel(15, 30), {1, 1, 1.5f}) < .06f && apart(texel(15, 1), {1, 1, .5f}) < .06f,
            "Capture Z orientation");
    require(apart(texel(15, 15), {1, 1.5f, 1}) < .06f, "Capture Y orientation");
}
} // namespace

int main() {
    try {
        disabled();
        limits();
        packing();
        irradiance();
        edges();
        parallax();
        capture();
        std::cout << "Local probes pass\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
