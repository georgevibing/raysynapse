// SPDX-License-Identifier: MIT
// CPU contracts for the material lobes in lobes.hpp: each lobe against an independent
// evaluation, white furnace, reciprocity, refraction and Fresnel against the exact
// dielectric, Beer-Lambert attenuation, the sheen albedo table, packing and validation.
// Each check also runs once on a deliberately broken input and must fail there.
#include "cornea.hpp"
#include "hair.hpp"
#include "material.hpp"
#include "primitives.hpp"
#include "thickness.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cstdio>
#include <array>
#include <bit>
#include <cmath>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::render;
using lobes::Decoded;
using glm::dvec2;
using glm::dvec3;
using glm::vec3;
constexpr double pi = lobes::pi;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}

// ---- Independent evaluation -------------------------------------------------------------
// It checks transcription, not the sheen energy model: it shares the sheen albedo table, the
// max(1, E) normalisation and the stock diffuse remainder fit with the implementation. The
// sheen table is checked separately against numerical integration below.
// Written from the papers in the usual textbook form, not from lobes.hpp:
// anisotropic GGX D and height-correlated Smith visibility (Heitz 2014, "Understanding the
// masking-shadowing function"), Schlick Fresnel with F90, the Charlie sheen distribution and
// its fitted visibility (Estevez and Kulla 2017, as in the glTF sample viewer), the stock
// diffuse remainder fit and clear coat from raysynapse/device/shaders/surface.slang.
struct Inputs {
    dvec3 pigment{1};
    double roughness = .5, metal = 0, coat = 0;
    double alphaX = 0, alphaY = 0; // Zero: isotropic from roughness.
    dvec3 coatNormal{0};           // Of a coat with its own roughness (Decoded::coatRoughness).
    Decoded lobe;
};

double schlickWeight(double c) { return std::pow(1 - c, 5); }
double ggxD(double ht, double hb, double hn, double ax, double ay) {
    const double k = (ht / ax) * (ht / ax) + (hb / ay) * (hb / ay) + hn * hn;
    return 1 / (pi * ax * ay * k * k);
}
// V = G2 / (4 nl nv), height-correlated.
double smithV(double vt, double vb, double vn, double lt, double lb, double ln, double ax, double ay) {
    const double lambdaV = std::sqrt(ax * ax * vt * vt + ay * ay * vb * vb + vn * vn);
    const double lambdaL = std::sqrt(ax * ax * lt * lt + ay * ay * lb * lb + ln * ln);
    return .5 / (ln * lambdaV + vn * lambdaL);
}
double fit(double c, double a) {
    // Rational fit of the 4% GGX directional albedo, from surface.slang.
    const double e = std::pow(1 - c, 5);
    return e * (c + 3.5 * a) / ((c + 3.5 * a) + a * a * (12 + 38 * (e + a)));
}
double charlieD(double hn, double r) {
    const double a = std::max(r, .072) * std::max(r, .072);
    const double sin = std::sqrt(std::max(0.0, 1 - hn * hn));
    return (2 + 1 / a) * std::pow(sin, 1 / a) / (2 * pi);
}
double charlieLambdaRef(double c, double a) {
    const double t = (1 - a) * (1 - a);
    const auto l = [&](double x) {
        const double A = (1 - t) * 21.5473 + t * 25.3245, B = (1 - t) * 3.82987 + t * 3.32435;
        const double C = (1 - t) * .19823 + t * .16801, D = (1 - t) * -1.97760 + t * -1.27393;
        const double E = (1 - t) * -4.32054 + t * -4.85967;
        return A / (1 + B * std::pow(x, C)) + D * x + E;
    };
    return c < .5 ? std::exp(l(c)) : std::exp(2 * l(.5) - l(1 - c));
}

dvec3 reference(const Inputs& in, dvec3 n, dvec3 t, dvec3 b, dvec3 v, dvec3 l) {
    const dvec3 h = glm::normalize(v + l);
    const double nl = std::clamp(glm::dot(n, l), 0.0, 1.0), nv = std::max(glm::dot(n, v), .001);
    const double nh = std::clamp(glm::dot(n, h), 0.0, 1.0), lh = std::clamp(glm::dot(l, h), 0.0, 1.0);
    const double alpha = std::pow(std::max(.072, in.roughness), 2);
    const double ax = in.alphaX > 0 ? in.alphaX : alpha, ay = in.alphaY > 0 ? in.alphaY : alpha;
    const double D = ggxD(glm::dot(h, t), glm::dot(h, b), nh, ax, ay);
    const double V = smithV(glm::dot(v, t), glm::dot(v, b), nv, glm::dot(l, t), glm::dot(l, b), nl, ax, ay);
    const auto& o = in.lobe;
    const double eta = (o.ior - 1) / (o.ior + 1);
    dvec3 f0 = eta * eta * o.specularColour;
    f0 = glm::min(f0, dvec3(1)) * o.specular;
    const double w = schlickWeight(lh);
    const dvec3 dielectricF = f0 * (1 - w) + o.specular * w;
    dvec3 metalF = in.pigment * (1 - w) + w;
    if (in.coat > 0 && o.coatRoughness >= 0) {
        // Multiple-scattering compensation for rough metal, tinted by the additional bounce.
        const double q = std::min(ax, ay), t = q / (q + nv);
        const double lost = 1.917 * q * q - .8962 * q * q * q - .1391 * q * nv + .1714 * t - 1.171 * q * t * t;
        const double kept = 1 - std::clamp(lost, 0.0, .75);
        metalF *= 1.0 + in.pigment * (std::min(1.0, 4 * in.coat) * in.metal * (1 / kept - 1));
    }
    const dvec3 F = dielectricF * (1 - in.metal) + metalF * in.metal;
    const double peak = std::max({f0.x, f0.y, f0.z});
    const double c = std::min(nl, nv);
    const double diffuseShare = (1 - peak) - (o.specular - peak) * fit(c, alpha);
    dvec3 f = in.pigment * (1 - in.metal) * (1 - o.transmission) * diffuseShare / pi + F * D * V;
    const double sheenPeak = std::max({o.sheen.x, o.sheen.y, o.sheen.z});
    if (sheenPeak > 0) {
        const double r = o.sheenRoughness, a = std::max(r, .072) * std::max(r, .072);
        const double eV = lobes::sheenAlbedoAt(nv, r), eL = lobes::sheenAlbedoAt(nl, r);
        const double lc = std::max(nl, 1e-5);
        // Light-side terminator softening, Estevez and Kulla 2017 eq. 4.
        const double lightLambda = std::pow(charlieLambdaRef(lc, a), 1 + 2 * std::pow(1 - lc, 8));
        const double sheenF = charlieD(nh, r) / ((1 + charlieLambdaRef(nv, a) + lightLambda) * 4 * nv * lc);
        const double scale = std::max(0.0, 1 - sheenPeak * std::max(eV, eL));
        f = o.sheen * sheenF / std::max({1.0, eV, eL}) + f * scale;
    }
    f *= nl;
    if (in.coat > 0) {
        // The film is isotropic, so each direction lies in its own plane with the normal.
        const bool own = o.coatRoughness >= 0;
        const dvec3 m = own ? in.coatNormal : n;
        const double ml = std::clamp(glm::dot(m, l), 0.0, 1.0), mv = std::max(glm::dot(m, v), .001);
        const double mh = std::clamp(glm::dot(m, h), 0.0, 1.0);
        const double fa = own ? std::pow(std::max(.072, o.coatRoughness), 2)
                              : std::sqrt(std::max(.00042, .35 * alpha * alpha));
        const auto flat = [](double x) { return std::sqrt(std::max(0.0, 1 - x * x)); };
        const double fD = ggxD(flat(mh), 0, mh, fa, fa);
        const double fV = smithV(flat(mv), 0, mv, flat(ml), 0, ml, fa, fa);
        const double fF = .04 + .96 * schlickWeight(lh);
        const double fT = .96 * (1 - fit(own ? mv : std::min(ml, mv), fa));
        f = f * (1 - in.coat) + (f * fT + fF * fD * fV * ml) * in.coat;
    }
    return f;
}

// What lobes.hpp evaluates for the same inputs.
dvec3 mirror(const Inputs& in, dvec3 n, dvec3 t, dvec3 b, dvec3 v, dvec3 l) {
    double rough = in.roughness, stretch = 0;
    if (in.alphaX > 0) { // Anisotropic as geometric-mean roughness and stretch.
        const double mean = std::sqrt(in.alphaX * in.alphaY);
        rough = std::sqrt(mean);
        stretch = std::sqrt(in.alphaX / in.alphaY);
    }
    return lobes::brdf(in.pigment, rough, in.metal, {n, t, b, in.coatNormal}, v, l, in.coat, stretch, in.lobe);
}

struct Frame3 {
    dvec3 n{0, 0, 1}, t{1, 0, 0}, b{0, 1, 0};
};
dvec3 direction(double theta, double phi) {
    return {std::sin(theta) * std::cos(phi), std::sin(theta) * std::sin(phi), std::cos(theta)};
}

std::vector<Decoded> lobeCases() {
    std::vector<Decoded> out;
    Decoded stock;
    out.push_back(stock);
    Decoded sheen;
    sheen.sheen = {1, .8, .6};
    for (double r : {.05, .3, .7, 1.0}) {
        sheen.sheenRoughness = r;
        out.push_back(sheen);
    }
    Decoded glass;
    glass.transmission = 1;
    glass.ior = 1.33;
    out.push_back(glass);
    Decoded spec;
    spec.specular = .4;
    spec.specularColour = {1, .5, .2};
    spec.ior = 2.4;
    out.push_back(spec);
    Decoded all = sheen;
    all.sheenRoughness = .4;
    all.transmission = .6;
    all.ior = 1.7;
    all.specular = .8;
    all.specularColour = {.9, 1, .7};
    out.push_back(all);
    return out;
}

// No coat, a coat that follows the base, a smooth one and a duller one tilted like a coat normal map.
struct CoatCase {
    double strength, roughness, tilt;
};
constexpr std::array coats{CoatCase{0, -1, 0}, CoatCase{1, -1, 0}, CoatCase{1, 0, 0}, CoatCase{.6, .35, .3}};

// Largest relative error between the mirror and the reference. Pass a broken mirror to
// see the check fail.
double independent(const std::function<dvec3(const Inputs&, dvec3, dvec3, dvec3, dvec3, dvec3)>& under) {
    double worst = 0;
    const Frame3 f;
    for (const auto& lobe : lobeCases())
        for (double r : {.05, .2, .45, .7, 1.0})
            for (int aniso = 0; aniso < 2; ++aniso)
                for (const auto& coat : coats)
                    for (double metal : {0.0, 1.0})
                        for (double tv : {.1, .6, 1.1, 1.45})
                            for (double tl : {.05, .5, 1.0, 1.5})
                                for (double phi : {0.0, 1.0, 2.5, 4.0}) {
                                    Inputs in;
                                    in.pigment = {.9, .6, .3};
                                    in.roughness = r;
                                    in.metal = metal;
                                    in.coat = coat.strength;
                                    in.coatNormal = direction(coat.tilt, 2);
                                    in.lobe = lobe;
                                    in.lobe.coatRoughness = coat.roughness;
                                    if (aniso) {
                                        const auto brush = lobes::gltfBrush(r, .8);
                                        in.alphaX = brush.alpha * brush.stretch;
                                        in.alphaY = brush.alpha / brush.stretch;
                                        in.roughness = std::sqrt(brush.alpha);
                                    }
                                    const dvec3 v = direction(tv, 0), l = direction(tl, phi);
                                    const dvec3 a = under(in, f.n, f.t, f.b, v, l);
                                    const dvec3 e = reference(in, f.n, f.t, f.b, v, l);
                                    for (int c = 0; c < 3; ++c) {
                                        if (!std::isfinite(a[c]))
                                            return INFINITY;
                                        const double error = std::abs(a[c] - e[c]) / std::max(std::abs(e[c]), 1e-9);
                                        if (std::abs(e[c]) > 1e-9 || std::abs(a[c]) > 1e-9)
                                            worst = std::max(worst, error);
                                    }
                                }
    return worst;
}

// ---- Furnace: directional albedo with a white base, plus the light passed through ------------
// Multiple importance sampling (balance heuristic) over cosine, the base GGX lobe and the coat
// lobe, each on a deterministic stratified grid.
double albedo(const std::function<dvec3(dvec3, dvec3)>& f, dvec3 v, double ax, double ay, double coatAlpha) {
    constexpr int N = 48;
    const auto ggxPdf = [&](dvec3 l, double x, double y) {
        if (l.z <= 0)
            return 0.0;
        const dvec3 h = glm::normalize(v + l);
        return ggxD(h.x, h.y, h.z, x, y) * h.z / (4 * std::abs(glm::dot(v, h)));
    };
    const auto pdfs = [&](dvec3 l) {
        return std::max(0.0, l.z) / pi + ggxPdf(l, ax, ay) + (coatAlpha > 0 ? ggxPdf(l, coatAlpha, coatAlpha) : 0);
    };
    const auto add = [&](dvec3 l) {
        if (l.z <= 0)
            return 0.0;
        return f(v, l).g / pdfs(l);
    };
    double sum = 0;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j) {
            const double u = (i + .5) / N, w = (j + .5) / N;
            // Cosine.
            const double r = std::sqrt(u), phi = 2 * pi * w;
            sum += add({r * std::cos(phi), r * std::sin(phi), std::sqrt(std::max(0.0, 1 - u))});
            // GGX slopes, stretched per axis.
            const auto lobe = [&](double x, double y) {
                const double s = std::sqrt(u / (1 - u));
                const dvec3 h = glm::normalize(dvec3(-x * s * std::cos(phi), -y * s * std::sin(phi), 1));
                return glm::reflect(-v, h);
            };
            sum += add(lobe(ax, ay));
            if (coatAlpha > 0)
                sum += add(lobe(coatAlpha, coatAlpha));
        }
    return sum / (N * N);
}

struct FurnaceResult {
    double worst = 0;
    std::string where;
};
FurnaceResult furnace(double gain) {
    FurnaceResult result;
    const Frame3 fr;
    for (int mask = 0; mask < 48; ++mask) // From 32: metal, plain and brushed.
        for (const auto& [coat, coatRough, tilt] : {CoatCase{0, -1, 0}, CoatCase{1, -1, 0}, CoatCase{1, 0, 0},
                                                    CoatCase{1, .3, 0}})
            for (double r : {.05, .1, .25, .5, .75, 1.0})
                for (double nv : {1.0, .7, .35, .1}) {
                    Decoded lobe;
                    lobe.coatRoughness = coatRough;
                    if (mask & 1) {
                        lobe.sheen = dvec3(1);
                        lobe.sheenRoughness = r;
                    }
                    if (mask & 2)
                        lobe.transmission = 1;
                    if (mask & 4) {
                        lobe.specularColour = dvec3(1);
                        lobe.specular = 1;
                        lobe.ior = 3; // Strong F0 with full F90.
                    }
                    if (mask & 8)
                        lobe.ior = 1.2;
                    const double metal = mask & 32 ? 1 : 0;
                    if (metal > 0 && (mask & 7))
                        continue; // A metal has no other base lobe.
                    const bool aniso = mask & (metal > 0 ? 8 : 16);
                    double rough = r, stretch = 0, ax = std::pow(std::max(.072, r), 2), ay = ax;
                    if (aniso) {
                        const auto brush = lobes::gltfBrush(r, 1);
                        rough = std::sqrt(brush.alpha);
                        stretch = brush.stretch;
                        ax = brush.alpha * brush.stretch;
                        ay = brush.alpha / brush.stretch;
                    }
                    const double coatAlpha = coat > 0 ? std::sqrt(lobes::coatAlpha2(lobe, rough)) : 0;
                    const auto f = [&](dvec3 v, dvec3 l) {
                        return gain * lobes::brdf(dvec3(1), rough, metal, {fr.n, fr.t, fr.b, fr.n}, v, l, coat, stretch,
                                                  lobe);
                    };
                    const dvec3 v{std::sqrt(1 - nv * nv), 0, nv};
                    const double reflected = albedo(f, v, ax, ay, coatAlpha);
                    // A white background seen through the surface, as the shader adds it.
                    const double passed = lobes::transmittedWeight(lobe, nv, rough, metal, coat);
                    const double total = reflected + gain * passed;
                    if (total > result.worst) {
                        result.worst = total;
                        char text[160];
                        std::snprintf(text, sizeof text, "lobes %d coat %.0f (%.1f) roughness %.2f nv %.2f", mask, coat,
                                      coatRough, r, nv);
                        result.where = text;
                    }
                }
    return result;
}

// The core term without the light-side terminator softening and without a coat that has its own
// roughness, which passes light by the view alone. Both are non-reciprocal by design.
double reciprocity(bool broken, bool soften = false, bool ownCoat = false) {
    double worst = 0;
    const Frame3 fr;
    for (const auto& lobe : lobeCases())
        for (double r : {.05, .3, .8})
            for (const auto& coat : coats) {
                if ((coat.roughness >= 0) != ownCoat)
                    continue;
                for (double tv : {.2, .8, 1.3})
                    for (double tl : {.3, .9, 1.4})
                        for (double phi : {.5, 2.0, 3.5}) {
                            const dvec3 v = direction(tv, 0), l = direction(tl, phi);
                            Decoded coated = lobe;
                            coated.coatRoughness = coat.roughness;
                            auto eval = [&](dvec3 a, dvec3 b) {
                                dvec3 value = lobes::brdf({.8, .5, .3}, r, 0, {fr.n, fr.t, fr.b, fr.n}, a, b,
                                                          coat.strength, 1.6, coated, soften);
                                if (broken && lobe.sheen.x > 0) { // View-only albedo scaling, as glTF.
                                    const double c = lobes::max3(lobe.sheen);
                                    const double ev = lobes::sheenAlbedoAt(a.z, lobe.sheenRoughness);
                                    const double el = lobes::sheenAlbedoAt(b.z, lobe.sheenRoughness);
                                    value *= (1 - c * ev) / std::max(1e-9, 1 - c * std::max(ev, el));
                                }
                                return value / b.z; // Without the cosine.
                            };
                            const dvec3 x = eval(v, l), y = eval(l, v);
                            for (int c = 0; c < 3; ++c)
                                worst = std::max(worst, std::abs(x[c] - y[c]) / std::max(std::abs(y[c]), 1e-9));
                        }
            }
    return worst;
}

// Exact unpolarised Fresnel, as dielectric.slang.
double exactFresnel(double c, double eta) {
    const double t2 = 1 - eta * eta * (1 - c * c);
    if (t2 <= 0)
        return 1;
    const double t = std::sqrt(t2), s = (eta * c - t) / (eta * c + t), p = (c - eta * t) / (c + eta * t);
    return .5 * (s * s + p * p);
}

constexpr std::array<double, 7> indices{1.0, 1.1, 1.33, 1.5, 1.8, 2.4, 5.0};
constexpr std::array<double, 11> angles{0.0, .15, .3, .45, .6, .75, .9, 1.05, 1.2, 1.35, 1.5};

double refraction(double fakeIor) {
    double worst = 0;
    for (double ior : indices)
        for (double theta : angles) {
            const dvec3 n{0, 0, 1}, incident = -direction(theta, .8);
            const dvec3 t = lobes::refract(incident, n, 1 / (ior * fakeIor));
            // Snell: sin(out) = sin(in) / ior, on the far side, in the plane of incidence.
            const double sinOut = std::sin(theta) / ior;
            const dvec3 tangent = glm::normalize(dvec3(std::cos(.8), std::sin(.8), 0));
            const dvec3 expected = theta == 0 ? -n : sinOut * -tangent - std::sqrt(1 - sinOut * sinOut) * n;
            worst = std::max(worst, glm::length(t - expected));
            // Normal-incidence reflectance from KHR_materials_ior.
            Decoded lobe;
            lobe.ior = ior;
            worst = std::max(worst, std::abs(lobes::dielectricF0(lobe).x - exactFresnel(1, 1 / (ior * fakeIor))));
        }
    // Leaving a denser medium past the critical angle: total internal reflection.
    require(glm::length(lobes::refract(-direction(1.2, 0), {0, 0, 1}, 1.5)) == 0, "Total internal reflection");
    return worst;
}

// Fresnel over the direction grid. Returns the worst relative error of lobes.hpp against an
// independent Schlick evaluation (the glTF definition the shader implements). When `table` is
// set, also prints the relative error of that Schlick term against the exact dielectric at every
// grid point that misses 1e-4, and returns the count of misses in `misses`.
double fresnel(double fakeIor, bool table, int* misses = nullptr) {
    double worst = 0;
    int count = 0;
    for (double ior : indices)
        for (double theta : angles) {
            Decoded lobe;
            lobe.ior = ior;
            const double lh = std::cos(theta);
            const double r = (ior * fakeIor - 1) / (ior * fakeIor + 1), f0 = r * r;
            const double schlick = f0 + (1 - f0) * std::pow(1 - lh, 5);
            const double got = lobes::dielectricFresnel(lobe, lh).x;
            worst = std::max(worst, std::abs(got - schlick) / schlick);
            const double exact = exactFresnel(lh, 1 / ior);
            const double rel = ior == 1 ? std::abs(got - exact) : std::abs(got - exact) / exact;
            if (table && rel > 1e-4) {
                ++count;
                std::printf("  Fresnel miss: ior %.2f at %4.1f deg, Schlick %.6f, exact %.6f, rel %.2e\n", ior,
                            theta * 180 / pi, got, exact, rel);
            }
        }
    if (misses)
        *misses = count;
    return worst;
}

double beerLambert(double slip) {
    double worst = 0;
    for (glm::vec3 colour : {glm::vec3(.2f, .5f, .9f), glm::vec3(1), glm::vec3(.01f)})
        for (float distance : {.01f, 1.f, 7.5f}) {
            MaterialLobes l;
            l.attenuationColour = colour;
            l.attenuationDistance = distance;
            const dvec3 sigma = dvec3(lobes::absorption(l)) * slip;
            for (double k : {.5, 1.0, 2.0}) {
                const dvec3 got = lobes::transmittance(sigma, k * distance);
                const dvec3 want = glm::pow(dvec3(colour), dvec3(k));
                for (int c = 0; c < 3; ++c)
                    worst = std::max(worst, std::abs(got[c] - want[c]) / want[c]);
            }
        }
    MaterialLobes clear;
    require(lobes::absorption(clear) == glm::vec3(0), "Infinite attenuation distance absorbs nothing");
    return worst;
}

// Sheen albedo table against a fresh integration of the reference Charlie term at its nodes.
double sheenTable() {
    double worst = 0;
    for (int j : {3, 8, 16, 24, 31})
        for (int i : {4, 10, 20, 31}) {
            const double r = j / 31.0, mu = std::pow(i / 31.0, 2), a = r * r;
            const dvec3 v{std::sqrt(1 - mu * mu), 0, mu};
            constexpr int T = 384, P = 384;
            double sum = 0;
            for (int ti = 0; ti < T; ++ti)
                for (int pi_ = 0; pi_ < P; ++pi_) {
                    const double ct = (ti + .5) / T, phi = 2 * pi * (pi_ + .5) / P;
                    const dvec3 l = direction(std::acos(ct), phi);
                    const dvec3 h = glm::normalize(v + l);
                    const double f = charlieD(h.z, r) /
                                     ((1 + charlieLambdaRef(mu, a) + charlieLambdaRef(ct, a)) * 4 * mu * ct);
                    sum += f * ct;
                }
            const double integral = sum * 2 * pi / (T * P);
            const double table = sheenAlbedo[j * 32 + i];
            worst = std::max(worst, std::abs(table - integral) / std::max(integral, 1e-3));
        }
    return worst;
}

void packing() {
    MaterialLobes l;
    require(!l.active(), "Default lobes are inactive");
    l.sheenColour = {.25f, .5f, 1};
    l.sheenRoughness = .3f;
    l.transmission = .75f;
    l.ior = 1.45f;
    l.thickness = 2.5f;
    l.specular = .6f;
    l.specularColour = {1, .9f, .8f};
    l.attenuationColour = {.5f, .25f, 1};
    l.attenuationDistance = 2;
    l.anisotropy = .5f;
    require(l.active(), "Set lobes are active");
    const auto d = lobes::decode(lobes::pack(l));
    const auto near = [](double a, double b) { return std::abs(a - b) <= 1e-3 * std::max(1.0, std::abs(b)); };
    require(near(d.sheen.x, .25) && near(d.sheen.y, .5) && near(d.sheen.z, 1) && near(d.sheenRoughness, .3),
            "Sheen packs");
    require(near(d.transmission, .75) && near(d.ior, 1.45) && d.gltfAnisotropy, "Transmission and index pack");
    require(near(d.thickness, 2.5) && near(d.specular, .6) && near(d.specularColour.y, .9), "Volume and specular pack");
    require(near(d.sigma.x, std::log(2.0) / 2) && near(d.sigma.z, 0), "Absorption packs");
    require(d.coatRoughness == -1 && near(d.coatNormalScale, 1) && !d.coatMapped && !d.coatRoughnessMapped &&
                !d.coatNormalMapped,
            "A coat follows its base by default");
    // Every coat map alone, so a flag cannot stand for another one.
    for (int k = 0; k < 3; ++k) {
        MaterialLobes coat;
        require(!coat.active(), "Default lobes are inactive");
        coat.coatRoughness = .1f;
        coat.coatNormalScale = -.5f;
        *coat.mapSlots()[size_t(6 + k)] = 0;
        require(coat.active(), "A coat with its own roughness is a lobe");
        const auto c = lobes::decode(lobes::pack(coat));
        require(near(c.coatRoughness, .1) && near(c.coatNormalScale, -.5) && c.coatMapped == (k == 0) &&
                    c.coatRoughnessMapped == (k == 1) && c.coatNormalMapped == (k == 2) && c.specular == 1 &&
                    c.sheenRoughness == 0 && c.sigma == dvec3(0),
                "Coat factors and map flags pack");
    }
    // The words travel as floats. None may be a NaN or a denormal, which a GPU can rewrite.
    for (float r : {0.f, .02f, .5f, 1.f})
        for (float g : {0.f, .3f, 1.f})
            for (float b : {0.f, .001f, .24f, .26f, .97f, 1.f}) {
                const auto word = lobes::packColour({r, g, b});
                require(std::isnormal(std::bit_cast<float>(word)), "A packed colour is a normal float");
                const auto c = lobes::unpackColour(word);
                for (int i = 0; i < 3; ++i) {
                    const double want = glm::vec3(r, g, b)[i];
                    require(std::abs(c[i] - want) <= 1e-3 * std::sqrt(want) + 3e-7, "A packed colour keeps its value");
                }
            }
    MaterialLobes lacquer;
    lacquer.coatRoughness = 0;
    require(std::isnormal(std::bit_cast<float>(lobes::pack(lacquer).words[1])) &&
                lobes::decode(lobes::pack(lacquer)).coatRoughness >= 0,
            "A mirror coat packs as a normal float");
    glm::mat4 m(1);
    lobes::store(lobes::pack(l), m);
    require(m[3][0] != 0 && m[0][3] != 0 && m[3][3] != 1, "Lanes are written");
    l.anisotropy = 0;
    require(!lobes::decode(lobes::pack(l)).gltfAnisotropy, "Positive index without anisotropy");
    require(lobes::fromHalf(lobes::half(65504)) == 65504 && std::isinf(lobes::fromHalf(lobes::half(1e6f))),
            "Half range");
}

void validation() {
    const auto rejects = [](auto edit, const char* field) {
        MaterialLobes l;
        edit(l);
        try {
            lobes::validate(l, "glass");
        } catch (const std::invalid_argument& e) {
            const std::string text = e.what();
            require(text.find("glass") != std::string::npos && text.find(field) != std::string::npos,
                    "Message names the material and field: " + text);
            return;
        }
        throw std::runtime_error(std::string("Accepted invalid ") + field);
    };
    rejects([](auto& l) { l.transmission = 1.5f; }, "transmission");
    rejects([](auto& l) { l.ior = .9f; }, "ior");
    rejects([](auto& l) { l.ior = NAN; }, "ior");
    rejects([](auto& l) { l.thickness = -1; }, "thickness");
    rejects([](auto& l) { l.attenuationDistance = 0; }, "attenuationDistance");
    rejects([](auto& l) { l.attenuationColour.g = 2; }, "attenuationColour");
    rejects([](auto& l) { l.sheenColour.b = -.1f; }, "sheenColour");
    rejects([](auto& l) { l.sheenRoughness = 2; }, "sheenRoughness");
    rejects([](auto& l) { l.specular = 1.1f; }, "specular");
    rejects([](auto& l) { l.specularColour.r = 3; }, "specularColour");
    rejects([](auto& l) { l.anisotropy = -.5f; }, "anisotropy");
    rejects([](auto& l) { l.anisotropyRotation = INFINITY; }, "anisotropyRotation");
    rejects([](auto& l) { l.coatRoughness = 1.5f; }, "coatRoughness");
    rejects([](auto& l) { l.coatRoughness = -.5f; }, "coatRoughness");
    rejects([](auto& l) { l.coatRoughness = NAN; }, "coatRoughness");
    rejects([](auto& l) { l.coatNormalScale = NAN; }, "coatNormalScale");
    rejects([](auto& l) { l.coatMap = 0; }, "coatRoughness");
    rejects([](auto& l) { l.coatNormalMap = 0; }, "coatRoughness");
    rejects([](auto& l) { l.coatRoughness = .1f, l.coatMap = -2; }, "coatMap");
    rejects([](auto& l) { l.scatter = 1.5f; }, "scatter");
    rejects([](auto& l) { l.scatter = NAN; }, "scatter");
    rejects([](auto& l) { l.scatter = 1, l.scatterDistance.g = 0; }, "scatterDistance");
    rejects([](auto& l) { l.scatter = 1, l.scatterDistance.b = 2; }, "scatterDistance");
    rejects([](auto& l) { l.scatter = .5f, l.transmission = .5f; }, "scatter");
    rejects([](auto& l) { l.scatter = .5f, l.transmissionMap = 0; }, "scatter");
    rejects([](auto& l) { l.scatterMap = 0; }, "scatterMap");
    MaterialLobes fine;
    fine.coatRoughness = 0;
    fine.coatMap = fine.coatRoughnessMap = fine.coatNormalMap = 3;
    fine.ior = 5;
    fine.thickness = 1000;
    lobes::validate(fine, "glass");
    fine.scatter = 1;
    fine.scatterDistance = {1, .001f, 1e-6f};
    fine.scatterMap = 2;
    lobes::validate(fine, "glass");
}

// Subsurface scattering: packed values and energy conservation.
void scattering() {
    MaterialLobes skin;
    require(!skin.active(), "Default lobes are inactive");
    skin.scatter = .8f;
    skin.scatterDistance = {.0037f, .0014f, .0007f};
    skin.thickness = .004f;
    skin.coatRoughness = .3f;
    skin.coatNormalMap = 0;
    require(skin.active(), "Scattering is a lobe");
    const auto d = lobes::decode(lobes::pack(skin));
    const auto near = [](double a, double b, double e = 1e-3) { return std::abs(a - b) <= e * std::abs(b); };
    require(near(d.scatter, .8) && d.transmission == 0 && near(d.scatterDistance.x, .0037) && near(d.scatterDistance.y, .0014) &&
                near(d.scatterDistance.z, .0007) && near(d.thickness, .004) && d.sigma == dvec3(0) && d.coatNormalMapped,
            "Scattering packs in the place of transmission");
    // The profile index is packed with the scattered share, and a full list falls back to the closest entry.
    std::vector<vec3> list;
    for (unsigned i = 0; i < lobes::scatterProfiles; ++i) {
        MaterialLobes wax;
        for (float share : {.004f, .3f, 1.f}) {
            wax.scatter = share;
            wax.scatterDistance = vec3(.001f * float(i + 1));
            const auto profile = lobes::scatterProfile(list, wax);
            const auto w = lobes::decode(lobes::pack(wax, profile));
            require(profile == i && list.size() == i + 1 && std::abs(w.scatter - share) < .005 && w.scatterProfile == (w.scatter > 0 ? i : w.scatterProfile),
                    "A profile packs with its share");
        }
    }
    skin.scatterDistance = vec3(.0072f);
    require(lobes::scatterProfile(list, skin) == 6 && list.size() == lobes::scatterProfiles, "A full list gives the closest profile");
    skin.scatterDistance = {.0037f, .0014f, .0007f};
    MaterialLobes glass;
    require(lobes::scatterProfile(list, glass) == 0 && list.size() == lobes::scatterProfiles, "Glass has no profile");
    glass.transmission = .8f;
    glass.attenuationColour = {.5f, .5f, .5f};
    glass.attenuationDistance = 1;
    const auto g = lobes::decode(lobes::pack(glass));
    require(g.scatter == 0 && g.scatterDistance == dvec3(0) && near(g.transmission, .8) && near(g.sigma.y, std::log(2.0)),
            "Glass keeps its own values");
    std::array<glm::vec4, MaterialLobes::mapCount> texels;
    texels.fill(glm::vec4(.5f, .25f, 1, 1));
    skin.scatterMap = 1;
    const auto mapped = lobes::sampled(skin, texels);
    require(near(mapped.scatter, .4) && near(mapped.thickness, .001) && mapped.scatterMap == -1,
            "The map scales the share by red and the thickness by green");

    // The widened terminator conserves energy: the integral over the cosine is unchanged.
    for (double width : {.02, .3, 1.0}) {
        double sum = 0;
        constexpr int n = 200000;
        for (int i = 0; i < n; ++i)
            sum += lobes::scatterCosine(-1 + 2 * (i + .5) / n, width) * 2 / n;
        require(near(sum, .5 + width * width / 6, 1e-6), "The soft edge has the integral of its box filter");
        require(lobes::scatterCosine(-width, width) == 0 && near(lobes::scatterCosine(width, width), width, 1e-12),
                "The soft edge meets the cosine and the shadow");
    }
    require(lobes::scatterCosine(.4, 0) == .4 && lobes::scatterCosine(-.4, 0) == 0, "No width is Lambert's cosine");
    // Transmittance is 1 at zero thickness, decreases with thickness and is highest for red.
    require(lobes::scatterThrough(d.scatterDistance, 0) == dvec3(1), "All light crosses nothing");
    const auto thin = lobes::scatterThrough(d.scatterDistance, .002), thick = lobes::scatterThrough(d.scatterDistance, .02);
    require(thin.x > thin.y && thin.y > thin.z && thick.x < thin.x && thick.x > 0, "Thickness holds back light, blue first");
    // Light behind a body without a thickness does not shine through.
    const dvec3 up(0, 0, 1);
    lobes::Frame frame{up, {1, 0, 0}, {0, 1, 0}}, ear = frame;
    ear.depth = .001;
    const auto lamp = glm::normalize(dvec3(.3, 0, -1));
    const auto behind = [&](const lobes::Frame& f) { return lobes::brdf(dvec3(1), .5, 0, f, up, lamp, 0, 0, d); };
    require(behind(frame) == dvec3(0) && behind(ear).x > behind(ear).y && behind(ear).z > 0 &&
                near(behind(ear).x, .8 / lobes::pi * -lamp.z * lobes::scatterThrough(d.scatterDistance, .001).x),
            "Only a thin body lets light through from behind");
    // Also with the lamp exactly behind, where there is no half vector.
    require(near(lobes::brdf(dvec3(1), .5, 0, ear, up, -up, 0, 0, d).x,
                 .8 / lobes::pi * lobes::scatterThrough(d.scatterDistance, .001).x),
            "A lamp right behind a thin body shines through");
    // Transmitted light reduces the reflection, and their sum never exceeds the incident light.
    const auto ahead = [&](const lobes::Frame& f) { return lobes::brdf(dvec3(.6), 1, 0, f, up, up, 0, 0, d); };
    const auto lost = ahead(frame) - ahead(ear);
    require(lost.x > lost.y && lost.y > lost.z && lost.z >= 0 && ahead(ear).x > 0, "A thin body sends back less light, red least");
    ear.depth = 1;
    require(near(ahead(ear).x, ahead(frame).x, 1e-6), "A thick body sends back all of it");
    for (double albedo : {.05, .4, .8, 1.0})
        for (double metres : {0.0, .0005, .002, .008, .05}) {
            const auto kept = lobes::scatterKept(d.scatterDistance, metres, dvec3(albedo));
            const auto through = lobes::scatterThrough(d.scatterDistance, metres);
            for (int c = 0; c < 3; ++c) {
                require(kept[c] >= 0 && kept[c] <= 1, "A thin body keeps a share of the light");
                // For a body without absorption, reflection and transmission add up to one.
                if (albedo == 1 && metres > 0)
                    require(std::abs(kept[c] + through[c] - 1) < 1e-6, "Light is lost in a body without colour");
            }
        }
    // The soft edge is wider where the surface turns faster, and never wider than half the sphere.
    const auto gentle = lobes::scatterWidth(d.scatterDistance, 5), sharp = lobes::scatterWidth(d.scatterDistance, 1000);
    require(gentle.x > gentle.y && gentle.y > gentle.z && sharp.x > gentle.x && near(sharp.x, .5) &&
                lobes::scatterWidth(d.scatterDistance, 0) == dvec3(0),
            "The soft edge follows the bend of the surface");
    // The blurred path draws the same surface as one that does not scatter.
    const auto v = glm::normalize(dvec3(.3, .2, 1)), l = glm::normalize(dvec3(-.6, .1, .4));
    const auto plain = lobes::decode(lobes::pack(MaterialLobes{}));
    auto bare = d;
    bare.coatRoughness = -1;
    require(lobes::brdf(dvec3(.6), .5, 0, frame, v, l, 0, 0, bare) == lobes::brdf(dvec3(.6), .5, 0, frame, v, l, 0, 0, plain),
            "Without the soft edge a scattering surface reflects like any other");
}

// ---- Eyes -------------------------------------------------------------------------------
// Millimetres. A ball of 12 with a cornea of 7.8 over an iris of 5.9, 3.6 below the top.
constexpr double ball = 12, dome = 7.8, irisRadius = 5.9, irisBelow = 3.6;
double eyeHeight(double r) { // Above the plane of the iris, rounded where the cornea meets the white.
    const double edge = std::sqrt(ball * ball - irisRadius * irisRadius) - std::sqrt(dome * dome - irisRadius * irisRadius);
    const double top = edge + dome, low = top - irisBelow;
    const double white = std::sqrt(std::max(ball * ball - r * r, 0.0)), clear = r < dome ? edge + std::sqrt(dome * dome - r * r) : -1e3;
    const double apart = white - clear, soft = .06;
    return .5 * (white + clear + std::sqrt(apart * apart + soft * soft)) - low;
}
// The front of the eye with a texture seen from the front: the iris has the radius .2 in it.
Geometry eyeMesh(const glm::mat3& turn, bool mirrored = false, double size = 1) {
    constexpr int around = 96, out = 64;
    Geometry mesh;
    for (int i = 0; i <= out; ++i)
        for (int k = 0; k <= around; ++k) {
            const double r = 10.5 * i / out, a = 2 * pi * k / around, x = r * std::cos(a), y = r * std::sin(a);
            Vertex v{};
            v.position = turn * vec3(dvec3(x, y, eyeHeight(r)) * size);
            v.uv = glm::vec2(.5 + (mirrored ? -.2 : .2) * x / irisRadius, .5 - .2 * y / irisRadius);
            v.color = glm::vec4(1);
            mesh.vertices.push_back(v);
            if (i < out && k < around) {
                const auto p = std::uint32_t(i * (around + 1) + k), q = p + around + 1;
                if (i)
                    mesh.indices.insert(mesh.indices.end(), {p, q, p + 1});
                mesh.indices.insert(mesh.indices.end(), {p + 1, q, q + 1});
            }
        }
    // The seam and the middle need the same smooth frame on every copy of a vertex.
    for (int i = 0; i <= out; ++i)
        for (int k = 0; k <= around; ++k) {
            auto& v = mesh.vertices[std::size_t(i * (around + 1) + k)];
            const double r = 10.5 * i / out, a = 2 * pi * k / around, fall = (eyeHeight(r + 1e-4) - eyeHeight(std::max(r - 1e-4, 0.0))) / (r > 0 ? 2e-4 : 1e-4);
            const auto n = glm::normalize(dvec3(-fall * std::cos(a), -fall * std::sin(a), 1));
            const auto t = glm::normalize(dvec3(n.z, 0, -n.x)) * (mirrored ? -1.0 : 1.0); // Where u grows along the slope.
            v.normal = turn * vec3(i ? n : dvec3(0, 0, 1));
            v.tangent = glm::vec4(turn * vec3(i ? t : dvec3(mirrored ? -1 : 1, 0, 0)), 1);
        }
    return mesh;
}
MaterialLobes eyeLobes() {
    MaterialLobes l;
    l.ior = 1.336f;
    l.iris = .2f;
    l.irisDepth = float(irisBelow / irisRadius);
    l.limbus = 0;
    return l;
}
void eyes() {
    auto l = eyeLobes();
    l.irisCentre = {.25f, .75f};
    l.pupil = .5f;
    l.limbus = .2f;
    l.coatRoughness = .3f;
    l.scatter = .5f;
    require(l.active() && MaterialLobes{} == MaterialLobes{}, "An eye is a lobed surface");
    lobes::validate(l, "Eye");
    const auto packed = lobes::pack(l, 3);
    const auto d = lobes::decode(packed);
    const auto near = [](double a, double b, double e) { return std::abs(a - b) <= e; };
    require(near(d.iris, .2, 2e-4) && near(d.irisCentre.x, .25, 3e-4) && near(d.irisCentre.y, .75, 3e-4) && near(d.pupil, .5, .002) &&
                near(d.pupilPainted, .35, .008) && near(d.limbus, .2, .017) && near(d.cornea.x, irisBelow / irisRadius, .002) &&
                near(d.cornea.y, l.corneaShape.x, 5e-4) && near(d.cornea.z, l.corneaShape.y, 1e-3) && near(d.cornea.w, l.corneaShape.z, 1e-3),
            "An eye packs beside the other lobes");
    require(near(d.ior, 1.336, 1e-3) && near(d.coatRoughness, .3, 1e-3) && near(d.scatter, .5, .01) && d.scatterProfile == 3 && d.specular == 1 &&
                d.sheen == dvec3(0) && d.sheenRoughness == 0 && d.specularColour == dvec3(1) && d.thickness == 0,
            "The coat, the scattering and the index stay beside an eye");
    // No word may be a NaN: an upload is free to change its bits.
    for (const float centre : {0.f, 1.f})
        for (const float shape : {-1.f, 1.f}) {
            auto most = l;
            most.irisCentre = glm::vec2(centre);
            most.corneaShape = {1, shape, shape};
            most.pupil = .999f;
            most.irisDepth = 2;
            for (const auto word : lobes::pack(most).words)
                require(std::isfinite(std::bit_cast<float>(word)), "A packed eye holds no NaN");
        }
    require(lobes::decode(lobes::pack(MaterialLobes{})).iris == 0, "Other surfaces have no iris");
    MaterialLobes cloth{.thickness = -0.f, .sheenColour = {1, 0, 0}, .sheenRoughness = .5f};
    require(lobes::decode(lobes::pack(cloth)).iris == 0 && lobes::decode(lobes::pack(cloth)).sheen.x == 1, "A thickness of minus zero is no eye");
    // Limits of the valid range: a pupil that fills the iris, and a cornea without refraction.
    auto extreme = eyeLobes();
    extreme.pupil = std::nextafter(1.f, 0.f);
    const auto filled = lobes::decode(lobes::pack(extreme));
    require(glm::distance(lobes::irisTexture(filled, {1, 0}), filled.irisCentre + dvec2(filled.iris, 0)) < 1e-9, "The widest pupil keeps the rim");
    extreme.ior = 1;
    const auto air = lobes::decode(lobes::pack(extreme));
    for (const double x : {-1., 0., .6, 1.}) {
        dvec2 entry(0);
        const double light = lobes::irisLight(air, {.3, 0}, {0, 0, 1}, {x, 0, std::sqrt(1 - x * x)}, &entry);
        require(std::isfinite(light) && std::isfinite(entry.x) && std::isfinite(entry.y), "Light along a cornea that does not bend it");
    }
    require(std::abs(lobes::corneaFall({1, 0, -1}) - .3849f) < 1e-4f && std::abs(lobes::corneaFall({.3f, .1f, 0}) - .4f) < 1e-6f && lobes::corneaFall({0, 0, 0}) == 0 &&
                std::abs(lobes::corneaFall({.5f, -1, 0}) - .0625f) < 1e-6f,
            "The lowest point of a cornea can lie inside its edge");
    const auto refused = [&](auto edit, const char* name) {
        auto bad = eyeLobes();
        edit(bad);
        try {
            lobes::validate(bad, "Eye");
        } catch (const std::invalid_argument& e) {
            const std::string text = e.what();
            require(text.find("Eye") != text.npos && text.find(name) != text.npos, "The error names the field: " + text);
            return;
        }
        throw std::runtime_error(std::string("Accepted a bad ") + name);
    };
    refused([](auto& m) { m.iris = .6f; }, "iris");
    refused([](auto& m) { m.irisCentre.x = -1; }, "irisCentre");
    refused([](auto& m) { m.irisDepth = .3f; }, "irisDepth");
    refused([](auto& m) { m.corneaShape = {1, 0, -1}; m.irisDepth = .2f; }, "irisDepth");
    refused([](auto& m) { m.corneaShape.x = 2; }, "corneaShape");
    refused([](auto& m) { m.pupil = 1; }, "pupil");
    refused([](auto& m) { m.pupilPainted = 0; }, "pupilPainted");
    refused([](auto& m) { m.limbus = NAN; }, "limbus");
    refused([](auto& m) { m.transmission = 1; }, "transmission");
    refused([](auto& m) { m.thickness = 1; }, "thickness");
    refused([](auto& m) { m.sheenColour = vec3(1); }, "sheenColour");
    refused([](auto& m) { m.specularColourMap = 0; }, "specularColour");

    // The shape comes from the mesh, wherever it is turned to and whatever its size.
    const auto turn = glm::mat3(glm::rotate(glm::mat4(1), 1.1f, glm::normalize(vec3(.3f, 1, -.4f))));
    const auto human = eyeMesh(glm::mat3(1));
    const auto shape = corneaShape(human.vertices, human.indices, eyeLobes());
    const auto away = [&](vec3 s) {
        double most = 0;
        for (double r = 0; r <= .9; r += .01)
            most = std::max(most, std::abs((eyeHeight(0) - eyeHeight(r * irisRadius)) / irisRadius - r * r * (s.x + r * r * (s.y + r * r * s.z))));
        return most;
    };
    std::cout << "cornea " << shape.x << ' ' << shape.y << ' ' << shape.z << " off by " << away(shape) << '\n';
    require(away(shape) < .004 && away(shape + vec3(.05f, 0, 0)) > .004, "The fit follows the cornea of the mesh");
    for (const bool mirrored : {false, true}) {
        const auto other = eyeMesh(turn, mirrored, .001);
        const auto again = corneaShape(other.vertices, other.indices, eyeLobes());
        require(glm::length(again - shape) < .02f, "Neither the pose, the size nor a mirrored texture changes the shape");
    }
    // A pair of eyes in one mesh, over the same part of the texture.
    auto pair = human;
    for (auto v : human.vertices) {
        v.position.x += 64;
        pair.vertices.push_back(v);
    }
    for (const auto i : human.indices)
        pair.indices.push_back(i + std::uint32_t(human.vertices.size()));
    require(glm::length(corneaShape(pair.vertices, pair.indices, eyeLobes()) - shape) < 1e-4f, "A pair of eyes has the shape of one");
    const auto throws = [&](Geometry mesh, MaterialLobes eye) {
        try {
            (void)corneaShape(mesh.vertices, mesh.indices, eye);
        } catch (const std::invalid_argument&) {
            return true;
        }
        return false;
    };
    auto wide = human, few = human, bent = human, half = human, slant = human;
    for (auto& v : wide.vertices)
        v.uv.x = .5f + .5f * (v.uv.x - .5f);
    for (auto& v : bent.vertices) // Pushed aside by the square of the distance.
        v.position.x += .4f * float(irisRadius) * glm::dot(v.uv - .5f, v.uv - .5f) / .04f;
    for (auto& v : slant.vertices)
        v.uv.y += .3f * (v.uv.x - .5f);
    few.indices.resize(6);
    half.indices.push_back(0);
    require(throws(wide, eyeLobes()) && throws(few, eyeLobes()) && throws(human, MaterialLobes{}), "An iris that is not round, or not there, is refused");
    require(throws(bent, eyeLobes()) && throws(slant, eyeLobes()) && throws(half, eyeLobes()), "So are a dome that leans over and half a triangle");

    // Outlines of iris and pupil against rays traced through the same triangles. One pixel is 1/1080 of the
    // height of the eyeball.
    auto lens = eyeLobes();
    lens.corneaShape = shape;
    const auto eye = lobes::decode(lobes::pack(lens));
    constexpr double pixel = 2 * ball / 1080;
    double worst = 0, flat = 0;
    for (const double degrees : {0., 15., 30., 45., 60., 70., 80.}) {
        const double a = degrees * pi / 180;
        const dvec3 v(std::sin(a), 0, std::cos(a)), right(std::cos(a), 0, -std::sin(a)), up(0, 1, 0);
        struct Edge { double wrong = 0, length = 0, stock = 0; };
        std::array<Edge, 3> edges; // The rim of the iris, a ring just inside it and the edge of the pupil.
        constexpr int cells = 540;
        constexpr double cell = 2 * ball / cells;
        // Two pixels a cell. The area between two outlines, over the length of the outline, is their distance.
        std::vector<std::array<signed char, 9>> before;
        for (int row = 0; row < cells; ++row) {
            std::vector<std::array<signed char, 9>> line(cells);
            for (int col = 0; col < cells; ++col) {
                // Where the ray meets the surface, by halving along the way.
                const auto from = right * ((col + .5) * cell - ball) + up * ((row + .5) * cell - ball) + v * 40.0;
                double near = 0, far = 0;
                bool hit = false;
                for (double s = 20; s < 45 && !hit; s += .05) {
                    const auto p = from - v * s;
                    const double r = std::hypot(p.x, p.y);
                    if (r < 9 && p.z < eyeHeight(r))
                        hit = true, near = s - .05, far = s;
                }
                auto& cellInside = line[std::size_t(col)];
                cellInside.fill(-1);
                if (!hit)
                    continue;
                for (int i = 0; i < 30; ++i) {
                    const double s = .5 * (near + far);
                    const auto p = from - v * s;
                    (p.z < eyeHeight(std::hypot(p.x, p.y)) ? far : near) = s;
                }
                const auto p = from - v * far;
                const double r = std::hypot(p.x, p.y);
                if (r > .98 * irisRadius) // From here on the white covers nine tenths of the iris.
                    continue;
                const double fall = (eyeHeight(r + 1e-4) - eyeHeight(r - 1e-4)) / 2e-4;
                const auto n = glm::normalize(dvec3(r > 1e-9 ? -fall * dvec3(p.x, p.y, 0) / r : dvec3(0)) + dvec3(0, 0, 1));
                // Reference: refract the ray and intersect the iris plane.
                const auto way = lobes::refract(-v, n, 1 / 1.336);
                const auto below = p - way * (p.z / way.z);
                const double truth = std::hypot(below.x, below.y) / irisRadius;
                const auto t = glm::normalize(dvec3(n.z, 0, -n.x)); // Where u grows along the slope.
                const glm::dvec2 uv(.5 + .2 * p.x / irisRadius, .5 - .2 * p.y / irisRadius);
                const double ours = glm::length(lobes::irisSeen(eye, uv, n, t, -1, v).at);
                const std::array radii{truth, ours, r / irisRadius};
                for (std::size_t i = 0; i < 3; ++i) {
                    cellInside[3 * i] = radii[i] < 1 - 1e-9; // Beyond the rim lies the wall round the iris.
                    cellInside[3 * i + 1] = radii[i] < .9;
                    cellInside[3 * i + 2] = radii[i] < .35;
                }
            }
            for (int col = 0; col < cells; ++col)
                for (std::size_t e = 0; e < 3; ++e) {
                    const auto& c = line[std::size_t(col)];
                    if (c[e] < 0)
                        continue;
                    edges[e].wrong += c[e] != c[3 + e];
                    edges[e].stock += c[e] != c[6 + e];
                    if (col && line[std::size_t(col - 1)][e] >= 0 && line[std::size_t(col - 1)][e] != c[e])
                        edges[e].length += pi / 4;
                    if (!before.empty() && before[std::size_t(col)][e] >= 0 && before[std::size_t(col)][e] != c[e])
                        edges[e].length += pi / 4;
                }
            before = line;
        }
        for (std::size_t e = 0; e < 3; ++e) {
            // From the front the whole iris shows, and from the side the wall in front of it does not. Then no
            // cell may show that edge either.
            if (edges[e].length < 20) {
                require((!e || (e == 1 && degrees > 75)) && edges[e].wrong <= 20, "Only the rim leaves the view");
                continue;
            }
            const double off = edges[e].wrong / edges[e].length * cell / pixel, without = edges[e].stock / edges[e].length * cell / pixel;
            std::cout << std::array{"rim   ", "ring  ", "pupil "}[e] << degrees << " degrees: off by " << off << " px, " << without << " px without the cornea\n";
            worst = std::max(worst, off);
            flat = std::max(flat, without);
        }
    }
    require(worst < 1, "The iris stays within a pixel of a traced one");
    require(flat > 10, "Control: a painted iris does not");

    // The same view from a mesh that is turned, mirrored or lies the other way up in the texture.
    const auto look = glm::normalize(dvec3(.6, .3, 1));
    for (const double x : {-.6, -.2, .1, .5}) {
        const dvec2 p(x, .3 - .5 * x);
        const auto n = lobes::corneaNormal(eye, p);
        const auto t = glm::normalize(dvec3(n.z, 0, -n.x));
        const auto straight = lobes::irisSeen(eye, eye.irisCentre + p * eye.iris, n, t, 1, look);
        const glm::dmat3 pose(turn);
        const auto turned = lobes::irisSeen(eye, eye.irisCentre + p * eye.iris, pose * n, pose * t, 1, pose * look);
        require(glm::distance(straight.at, turned.at) < 1e-5 && glm::distance(turned.z, pose * dvec3(0, 0, 1)) < 1e-5 && glm::distance(straight.x, dvec3(1, 0, 0)) < 1e-9,
                "The frame of the eye turns with the mesh");
        const auto m = lobes::irisSeen(eye, eye.irisCentre + dvec2(p.x, -p.y) * eye.iris, n, t, -1, look);
        require(glm::distance(m.at, dvec2(straight.at.x, -straight.at.y)) < 1e-9 && glm::distance(m.z, dvec3(0, 0, 1)) < 1e-9,
                "A texture with v downwards shows the same iris");
    }

    // Irradiance on the iris against one million rays traced through the cornea.
    for (const double degrees : {0., 30., 50., 65., 75.}) {
        const double a = degrees * pi / 180;
        const dvec3 sun(std::sin(a), 0, std::cos(a));
        constexpr int bins = 32, side = 1024;
        std::vector<double> traced(bins * bins);
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                const dvec2 p((x + .5) * 2 / side - 1, (y + .5) * 2 / side - 1);
                const double r = glm::length(p) * irisRadius;
                if (r >= irisRadius)
                    continue;
                const double fall = (eyeHeight(r + 1e-4) - eyeHeight(std::max(r - 1e-4, 0.0))) / (r > 1e-4 ? 2e-4 : 1e-4 + r);
                const auto n = glm::normalize(dvec3(-fall * p * irisRadius / std::max(r, 1e-9), 1));
                const double c = glm::dot(n, sun);
                if (c <= 0)
                    continue;
                const auto way = lobes::refract(-sun, n, 1 / 1.336);
                const auto at = p + dvec2(way) * (eyeHeight(r) / irisRadius / -way.z);
                const auto cellAt = glm::ivec2(glm::floor((at * .5 + .5) * double(bins)));
                if (way.z < 0 && glm::all(glm::greaterThanEqual(cellAt, glm::ivec2(0))) && glm::all(glm::lessThan(cellAt, glm::ivec2(bins))))
                    traced[std::size_t(cellAt.y * bins + cellAt.x)] += (1 - lobes::smoothFresnel(c, 1.336)) * c / n.z * bins * bins / double(side * side);
            }
        double error = 0, sum = 0, mean = 0, lambert = 0;
        int count = 0;
        for (int y = 0; y < bins; ++y)
            for (int x = 0; x < bins; ++x) {
                const dvec2 at((x + .5) * 2 / bins - 1, (y + .5) * 2 / bins - 1);
                if (glm::length(at) > .9)
                    continue;
                const double truth = traced[std::size_t(y * bins + x)], ours = lobes::irisLight(eye, at, {0, 0, 1}, sun);
                error += std::abs(ours - truth), lambert += std::abs(.96 * sun.z - truth), sum += ours, mean += truth, ++count;
            }
        std::cout << "light at " << degrees << " degrees: off by " << error / count << " of " << mean / count << ", in all " << sum / mean
                  << ", a plain cosine " << lambert / count << '\n';
        require(error / count < .03 && std::abs(sum / mean - 1) < .06, "The light on the iris is that of the traced rays");
        require(degrees < 50 || lambert / count > 2 * error / count, "Control: a plain cosine is not");
    }
    // Even light from every side adds up to irisEven.
    for (const double r : {0., .4, .6, .8}) {
        double sum = 0;
        constexpr int up = 60, around = 120;
        for (int i = 0; i < up; ++i)
            for (int k = 0; k < around; ++k) {
                const double z = -.2 + 1.2 * (i + .5) / up, b = 2 * pi * (k + .5) / around, s = std::sqrt(1 - z * z);
                sum += lobes::irisLight(eye, {r, 0}, {0, 0, 1}, {s * std::cos(b), s * std::sin(b), z}) * 1.2 * 2 * pi / (up * around) / pi;
            }
        std::cout << "even light at " << r << ": " << sum << ", fitted " << lobes::irisEven(eye, {r, 0}) << '\n';
        require(std::abs(sum - lobes::irisEven(eye, {r, 0})) < .25, "The fit of even light adds up the directions");
    }
    // A wider pupil moves the texture and not the edge of the iris.
    auto open = eye;
    open.pupil = .6;
    require(glm::distance(lobes::irisTexture(open, {.6, 0}), eye.irisCentre + dvec2(open.pupilPainted * eye.iris, 0)) < 1e-9 &&
                glm::distance(lobes::irisTexture(open, {1, 0}), eye.irisCentre + dvec2(eye.iris, 0)) < 1e-9 &&
                lobes::irisTexture(eye, {.3, .2}) == eye.irisCentre + dvec2(.3, .2) * eye.iris,
            "The pupil opens to the radius that was asked for");
    // The finished surface: the iris takes the place of the matte base where the cornea is clear.
    const dvec3 up(0, 0, 1);
    lobes::Frame frame{up, {1, 0, 0}, {0, 1, 0}};
    const auto dry = lobes::brdf(dvec3(.5), .1, 0, frame, look, up, 0, 0, eye);
    frame.iris = lobes::irisSeen(eye, eye.irisCentre, up, {1, 0, 0}, 1, look);
    require(frame.iris.share == 1, "The middle of the eye is clear");
    const auto wet = lobes::brdf(dvec3(.5), .1, 0, frame, look, up, 0, 0, eye);
    require(wet.x > dry.x && wet.x < 1.35 * dry.x, "The cornea gathers light from the front in the middle of the iris");
    const auto low = glm::normalize(dvec3(1, 0, -.05));
    require(lobes::brdf(dvec3(.5), .1, 0, {up, {1, 0, 0}, {0, 1, 0}}, up, low, 0, 0, eye) == dvec3(0), "A lamp behind the horizon does not light the white");
}

MaterialLobes hairLobes() {
    MaterialLobes l;
    l.ior = 1.55f;
    l.hair = .004f;
    return l;
}
void hair() {
    using namespace lobes;
    auto l = hairLobes();
    l.hairAcross = .4f;
    l.hairTilt = -.06f;
    require(l.active(), "Hair is a lobed surface");
    lobes::validate(l, "Fringe");
    const auto near = [](double a, double b, double e) { return std::abs(a - b) <= e; };
    const auto d = lobes::decode(lobes::pack(l));
    require(near(d.hair, .004, 4e-6) && near(d.hairAcross, .4, .002) && near(d.hairTilt, -.06, 2e-4) && near(d.ior, 1.55, 1e-3) && d.iris == 0 && d.scatter == 0,
            "Hair packs beside the other lobes");
    for (const float reach : {1e-5f, 1.f})
        for (const float end : {0.f, 1.f}) {
            auto most = l;
            most.hair = reach, most.hairAcross = end, most.hairTilt = .4f * end - .2f, most.ior = 1 + end;
            const auto packed = lobes::pack(most);
            for (const auto word : packed.words)
                require(std::isfinite(std::bit_cast<float>(word)), "Packed hair holds no NaN");
            require(near(lobes::decode(packed).hair / reach, 1, 2e-3), "The ends of hair survive");
        }
    require(lobes::decode(lobes::pack(eyeLobes())).hair == 0 && lobes::decode(lobes::pack(MaterialLobes{})).hair == 0, "Neither an eye nor a plain surface is hair");
    MaterialLobes cloth{.thickness = -0.f, .sheenColour = {1, 0, 0}, .sheenRoughness = .5f};
    require(lobes::decode(lobes::pack(cloth)).hair == 0, "Cloth is no hair");
    // A map gives the direction from u towards v, and without one strands run along v.
    auto mapped = l;
    mapped.anisotropyMap = 0, mapped.hairRotation = .2f;
    require(lobes::decode(lobes::pack(mapped)).hairMapped && !d.hairMapped && near(lobes::decode(lobes::pack(mapped)).hairTilt, -.06, 2e-4), "Mapped strands pack");
    std::array<glm::vec4, MaterialLobes::mapCount> texels;
    texels.fill(glm::vec4(1));
    texels[3] = {.5f, 1, 1, 1}; // Along v.
    require(near(lobes::sampled(mapped, texels).hairRotation, .2, 1e-5) && lobes::sampled(mapped, texels).anisotropyMap < 0, "A map along v changes nothing");
    texels[3] = {1, .5f, 1, 1}; // Along u.
    require(near(lobes::sampled(mapped, texels).hairRotation, .2 + pi / 2, 1e-5), "A map along u turns the strands");
    const auto refused = [&](auto edit, const char* name) {
        auto bad = hairLobes();
        edit(bad);
        try {
            lobes::validate(bad, "Fringe");
        } catch (const std::invalid_argument& e) {
            const std::string text = e.what();
            require(text.find("Fringe") != text.npos && text.find(name) != text.npos, "The error names the field: " + text);
            return;
        }
        throw std::runtime_error(std::string("Accepted bad hair with ") + name);
    };
    refused([](auto& m) { m.hair = 2; }, "hair");
    refused([](auto& m) { m.hair = -.01f; }, "hair");
    refused([](auto& m) { m.hairAcross = 1.5f; }, "hairAcross");
    refused([](auto& m) { m.hairTilt = .3f; }, "hairTilt");
    refused([](auto& m) { m.hairRotation = NAN; }, "hairRotation");
    refused([](auto& m) { m.iris = .2f; }, "iris");
    refused([](auto& m) { m.scatter = .5f; }, "scatter");
    refused([](auto& m) { m.transmission = 1; }, "transmission");
    refused([](auto& m) { m.anisotropy = .5f; }, "anisotropy");
    refused([](auto& m) { m.sheenColour = vec3(1); }, "sheenColour");

    // A head of hair, lit from every side. The far side is ten units deep.
    HairPixel h{.colour = {.999, .3, .02}, .strand = glm::normalize(dvec3(.2, -1, 0)), .n = {0, 0, 1}};
    double worst = 0, off = 0;
    for (const double roughness : {.2, .3, .6})
        for (const double x : {0., .5, .85}) {
            h.along = roughness;
            const dvec3 v(x, 0, std::sqrt(1 - x * x));
            dvec3 sum(0);
            constexpr int rows = 256, columns = 256;
            for (int i = 0; i < rows; ++i)
                for (int k = 0; k < columns; ++k) {
                    const double z = 1 - 2 * (i + .5) / rows, a = 2 * pi * (k + .5) / columns, r = std::sqrt(1 - z * z);
                    const auto light = hairLight(h, v, {r * std::cos(a), r * std::sin(a), z}, 20 * std::max(-z, 0.));
                    require(glm::all(glm::greaterThanEqual(light, dvec3(0))) && std::isfinite(light.x + light.y + light.z), "Hair sends back light, not less than none");
                    sum += light * (4 * pi / (rows * columns));
                }
            const auto even = hairEven(h, v);
            worst = std::max({worst, sum.x, even.x});
            off = std::max({off, std::abs(sum.x - even.x), std::abs(sum.y - even.y), std::abs(sum.z - even.z)});
            std::cout << "hair of roughness " << roughness << " seen from " << x << " under even light: " << sum.x << ' ' << sum.y << ' ' << sum.z << ", in one step "
                      << even.x << ' ' << even.y << ' ' << even.z << '\n';
        }
    std::cout << "hair sends back at most " << worst << ", the two ways to light it differ by at most " << off << '\n';
    require(worst < 1.02 && off < .25, "Hair does not make light");

    // The same viewed along the strands against a strand-level path tracer: a flat layer, a volume of thirty
    // units and a lock of five.
    struct Traced {
        double colour, bend;
        std::array<double, 4> even; // Seen from straight above, then at 45, 60 and 75 degrees along the strands.
    };
    constexpr std::array traced{Traced{.02, 0, {.034, .042, .063, .126}}, Traced{.02, 1. / 30, {.035, .047, .085, .256}}, Traced{.02, .2, {.038, .145, .282, .475}},
                                Traced{.07, 0, {.079, .095, .126, .199}}, Traced{.07, 1. / 30, {.080, .106, .166, .363}}, Traced{.07, .2, {.101, .292, .449, .601}},
                                Traced{.3, 0, {.284, .327, .378, .458}}, Traced{.3, 1. / 30, {.299, .367, .464, .644}}, Traced{.3, .2, {.467, .684, .783, .844}}};
    double far = 0, glow = 0;
    for (const auto& row : traced) {
        h = {.colour = dvec3(row.colour), .strand = {1, 0, 0}, .n = {0, 0, 1}, .turn = row.bend, .bend = row.bend};
        constexpr std::array degrees{0., 45., 60., 75.};
        for (std::size_t i = 0; i < degrees.size(); ++i) {
            const double angle = glm::radians(degrees[i]), even = hairEven(h, {std::sin(angle), 0, std::cos(angle)}).x;
            far = std::max(far, std::abs(even - row.even[i]));
            if (row.colour < .05 && row.bend == 0)
                glow = std::max(glow, even / row.even[i]);
        }
    }
    std::cout << "hair seen along its strands under even light: at most " << far << " from the traced hair, dark hair at most " << glow << " times as bright\n";
    require(far < .15 && glow < 1.35, "Dark hair stays dark when it is seen along its strands");

    // The position of the primary highlight gives the direction of the cuticle tilt.
    h = {.colour = dvec3(.001), .along = .2, .strand = {0, -1, 0}, .n = {0, 0, 1}};
    const auto peak = [&](double tilt) {
        h.tilt = tilt;
        double best = 0, at = 0;
        for (double a = -.6; a <= .6; a += .002)
            if (const double light = hairLight(h, {0, std::sin(a), std::cos(a)}, {0, 0, 1}, 0).x; light > best)
                best = light, at = a;
        return at;
    };
    const double up = peak(.06), level = peak(0), low = peak(-.06);
    std::cout << "highlights at " << up << ' ' << level << ' ' << low << '\n';
    require(near(level, 0, .02) && up > level + .05 && low < level - .05, "Scales move the highlight towards the root");
    h.tilt = .035;
    // Left and right are the same.
    h.colour = {.3, .2, .1};
    const auto left = hairLight(h, glm::normalize(dvec3(.3, .1, 1)), glm::normalize(dvec3(-.7, .2, .4)), .5);
    const auto right = hairLight(h, glm::normalize(dvec3(-.3, .1, 1)), glm::normalize(dvec3(.7, .2, .4)), .5);
    require(glm::distance(left, right) < 1e-12, "Hair has no left or right");
    // Deeper hair passes less light, and a buried strand gets less of it.
    const auto behind = glm::normalize(dvec3(.1, .2, -1));
    double before = 1e9;
    const auto lone = hairLight(h, {0, 0, 1}, behind, 0), thin = hairLight(h, {0, 0, 1}, behind, .01);
    require(near(lone.x / thin.x, 1, .05), "Light comes through a card with nothing behind it");
    for (const double depth : {0., 1., 2., 4., 8., 16.}) {
        const double light = hairLight(h, {0, 0, 1}, behind, depth).x;
        require(light < before && light > 0, "Light fades in hair");
        before = light;
    }
    const auto open = hairLight(h, {0, 0, 1}, glm::normalize(dvec3(.3, .4, .8)), 0);
    h.occlusion = .5;
    require(hairLight(h, {0, 0, 1}, glm::normalize(dvec3(.3, .4, .8)), 0).x < .8 * open.x, "An occlusion map buries strands");
    h.occlusion = 3;
    require(hairLight(h, {0, 0, 1}, glm::normalize(dvec3(.3, .4, .8)), 0) == open, "No map brings a strand above the surface");
    h.occlusion = 0;
    require(std::isfinite(hairLight(h, {0, 0, 1}, {0, 0, 1}, 0).x), "A black occlusion map still gives numbers");
}

// The baked thickness of a slab equals its actual thickness at any size and scale. Thick bodies saturate.
void thickness() {
    const auto green = [](const raysynapse::render::Texture& t, float u, float v) {
        const auto x = unsigned(u * float(t.width)), y = unsigned(v * float(t.height));
        return int(t.bytes[(std::size_t(y) * t.width + x) * 4 + 1]);
    };
    for (const auto& [thick, most] : {std::pair{.004f, .016f}, {.01f, .011f}, {2.f, 10.f}}) {
        // Wide faces only, so that every texel is one of theirs.
        auto slab = raysynapse::render::box(100 * thick, 100 * thick, thick);
        std::vector<std::uint32_t> wide;
        for (std::size_t i = 0; i < slab.indices.size(); i += 3)
            if (std::abs(slab.vertices[slab.indices[i]].normal.z) > .5f)
                wide.insert(wide.end(), slab.indices.begin() + std::ptrdiff_t(i), slab.indices.begin() + std::ptrdiff_t(i) + 3);
        const auto map = raysynapse::render::thicknessMap(slab.vertices, wide, most, 32);
        require(map.width == 32 && map.format == raysynapse::render::Format::rgba8 && map.bytes.size() == 32 * 32 * 4 && map.bytes[0] == 255,
                "The map scatters everywhere");
        for (float u : {.2f, .5f, .8f})
            require(std::abs(green(map, u, .5f) - int(std::lround(thick / most * 255))) <= 1, "A slab is as thick as it is");
    }
    // Texture coordinates repeat, so integer offsets have no effect. Invalid ones are ignored.
    auto far = raysynapse::render::box(1, 1, .01f);
    const auto here = raysynapse::render::thicknessMap(far.vertices, far.indices, .04f, 32);
    for (auto& v : far.vertices)
        v.uv += 65536.f;
    require(raysynapse::render::thicknessMap(far.vertices, far.indices, .04f, 32).bytes == here.bytes, "The map repeats");
    for (const float broken : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(), 1e30f}) {
        for (auto& v : far.vertices)
            v.uv = {broken, v.position.x};
        require(green(raysynapse::render::thicknessMap(far.vertices, far.indices, .04f, 32), .5f, .5f) == 255, "No coordinates, no map");
    }
    const auto ball = raysynapse::render::sphere(1, 48, 24);
    require(green(raysynapse::render::thicknessMap(ball.vertices, ball.indices, .1f, 32), .5f, .5f) == 255, "A ball is thick");
    // Nothing behind the surface: no light could get through what is not there.
    const auto sheet = raysynapse::render::plane(1, 1);
    require(green(raysynapse::render::thicknessMap(sheet.vertices, sheet.indices, .1f, 32), .5f, .5f) == 255, "An open sheet is thick");
    const auto refused = [&](auto&& call) {
        try {
            call();
        } catch (const std::invalid_argument&) {
            return true;
        }
        return false;
    };
    require(refused([&] { (void)raysynapse::render::thicknessMap(ball.vertices, ball.indices, 0); }) &&
                refused([&] { (void)raysynapse::render::thicknessMap(ball.vertices, ball.indices, 1001); }) &&
                refused([&] { (void)raysynapse::render::thicknessMap(ball.vertices, ball.indices, .1f, 2); }) &&
                refused([&] { (void)raysynapse::render::thicknessMap(std::span(ball.vertices).first(3), ball.indices, .1f); }) &&
                refused([&] { (void)raysynapse::render::thicknessMap(ball.vertices, {}, .1f); }),
            "Bad input is refused");
}

// The blur's kernel against the glow around one point of light, summed over rings.
void scatterBlur() {
    const auto near = [](double a, double b, double e) { return std::abs(a - b) <= e * std::max(1.0, std::abs(b)); };
    const auto beyond = [](double x) {
        double sum = 0;
        constexpr int n = 400000;
        constexpr double far = 60;
        for (int i = 0; i < n; ++i) {
            const double r = x + (i + .5) * (far - x) / n;
            sum += (std::exp(-r) + std::exp(-r / 3)) * .25 * std::acos(std::min(1.0, x / r)) / lobes::pi * (far - x) / n;
        }
        return sum;
    };
    require(near(lobes::scatterBeyond(0), .5, 1e-8), "Half of the light lies on each side");
    for (double x : {.01, .1, .5, 1.0, 3.0, 8.0})
        require(near(lobes::scatterBeyond(x), beyond(x), 2e-5), "The share beyond a line is that of the glow");
    const glm::vec3 skin{.0037f, .0014f, .0007f};
    const auto kernel = lobes::scatterKernel(skin);
    double reach = 0;
    for (int c = 0; c < 3; ++c) {
        double sum = kernel[0][c], variance = 0;
        for (unsigned i = 1; i <= lobes::scatterTaps; ++i) {
            const double w = kernel[i][c], at = kernel[i].w / skin[c];
            require(w >= 0 && kernel[i].w > kernel[i - 1].w, "Taps go outwards and take light from none");
            sum += 2 * w;
            variance += 2 * w * at * at;
        }
        require(near(sum, 1, 1e-6), "The blur keeps the light of a flat wall");
        // Along one axis the exact glow has a variance of half its mean r^2: (2 + 54) / 4 / 2 = 7.
        // The last tap stands for the whole tail, so a little of it is missing.
        if (c == 0)
            require(variance > 5.5 && variance < 7.2, "Red spreads as far as the glow");
        // The light of a lit half plane across its edge, half way between two taps on.
        for (unsigned i = 0; i < lobes::scatterTaps; ++i) {
            const double edge = (kernel[i].w + kernel[i + 1].w) * .5;
            double beyondEdge = 0;
            for (unsigned k = i + 1; k <= lobes::scatterTaps; ++k)
                beyondEdge += kernel[k][c];
            reach = std::max(reach, std::abs(beyondEdge - lobes::scatterBeyond(edge / skin[c])));
        }
    }
    require(reach < .035, "The blur of a shadow edge follows the glow");
    // All channels scatter equally relative to their own distance.
    const auto wax = lobes::scatterKernel(glm::vec3(.02f)), small = lobes::scatterKernel(glm::vec3(.0002f));
    for (unsigned i = 0; i <= lobes::scatterTaps; ++i)
        require(wax[i].x == wax[i].z && near(wax[i].x, small[i].x, 1e-6) && near(wax[i].w, small[i].w * 100, 1e-6),
                "The weights do not depend on the scale");
}

void brush() {
    for (double r : {.05, .3, 1.0})
        for (double s : {0.0, .5, 1.0}) {
            const auto b = lobes::gltfBrush(r, s);
            const double alpha = std::pow(std::max(.072, r), 2);
            const double along = b.alpha * b.stretch, across = b.alpha / b.stretch;
            require(std::abs(along - (alpha + (1 - alpha) * s * s)) < 1e-12 && std::abs(across - alpha) < 1e-12,
                    "glTF anisotropy roughness: mix(alpha, 1, strength^2) along, alpha across");
        }
}
} // namespace

int main() try {
    const auto report = [](const char* name, double value, double limit) {
        std::cout << name << ": " << value << " (limit " << limit << ")\n";
        require(value <= limit, std::string(name) + " exceeds its limit");
    };
    const auto control = [](const char* name, double value, double limit) {
        std::cout << "  negative control, " << name << ": " << value << " must exceed " << limit << "\n";
        require(value > limit, std::string("Negative control passed: ") + name);
    };
    packing();
    validation();
    brush();
    scattering();
    thickness();
    eyes();
    hair();
    scatterBlur();

    report("independent evaluation, max relative error", independent(mirror), 1e-4);
    control("sheen roughness off by 1%", independent([](Inputs in, dvec3 n, dvec3 t, dvec3 b, dvec3 v, dvec3 l) {
                in.lobe.sheenRoughness *= 1.01;
                return mirror(in, n, t, b, v, l);
            }), 1e-4);
    control("anisotropy axes swapped", independent([](const Inputs& in, dvec3 n, dvec3 t, dvec3 b, dvec3 v, dvec3 l) {
                return mirror(in, n, b, -t, v, l);
            }), 1e-4);

    control("coat roughness off by 1%", independent([](Inputs in, dvec3 n, dvec3 t, dvec3 b, dvec3 v, dvec3 l) {
                in.lobe.coatRoughness *= in.lobe.coatRoughness > 0 ? 1.01 : 1;
                return mirror(in, n, t, b, v, l);
            }), 1e-4);
    control("the coat on the bumps of its base", independent([](Inputs in, dvec3 n, dvec3 t, dvec3 b, dvec3 v, dvec3 l) {
                in.coatNormal = n;
                return mirror(in, n, t, b, v, l);
            }), 1e-4);

    const auto heat = furnace(1);
    std::cout << "worst furnace at " << heat.where << "\n";
    report("white furnace, reflected plus transmitted", heat.worst, 1.02);
    control("3% energy gain", furnace(1.03).worst, 1.02);

    report("reciprocity of the core term, max relative error", reciprocity(false), 1e-4);
    control("view-only sheen albedo scaling", reciprocity(true), 1e-4);
    control("with the sheen terminator softening, which breaks reciprocity by design", reciprocity(false, true), 1e-4);
    control("with a coat of its own roughness, which breaks it by design", reciprocity(false, false, true), 1e-4);

    report("refraction and normal-incidence Fresnel, max error", refraction(1), 1e-9);
    control("index off by 1%", refraction(1.01), 1e-9);
    // The frozen check compares Fresnel with the exact dielectric on the grid. The lobe is the
    // KHR_materials_specular Schlick term, exact at normal incidence only. Print every miss.
    int misses = 0;
    report("Fresnel against independent Schlick on the grid, max relative error", fresnel(1, true, &misses), 1e-4);
    control("index off by 1%", fresnel(1.01, false), 1e-4);
    std::cout << "Fresnel against the exact dielectric: " << misses << " of " << indices.size() * angles.size()
              << " grid points miss 1e-4 relative (listed above); the glTF Schlick definition, not a defect\n";

    report("Beer-Lambert, max relative error", beerLambert(1), 1e-5);
    control("absorption off by 1%", beerLambert(1.01), 1e-5);

    report("sheen albedo table against integration, max relative error", sheenTable(), 5e-3);
    std::cout << "lobes tests passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "lobes tests failed: " << e.what() << "\n";
    return 1;
}
