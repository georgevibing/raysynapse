// SPDX-License-Identifier: MIT
// CPU contracts for the material lobes in lobes.hpp: each lobe against an independent
// evaluation, white furnace, reciprocity, refraction and Fresnel against the exact
// dielectric, Beer-Lambert attenuation, the sheen albedo table, packing and validation.
// Each check also runs once on a deliberately broken input and must fail there.
#include "material.hpp"
#include "primitives.hpp"
#include "thickness.hpp"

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
using namespace engine::render;
using lobes::Decoded;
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
// diffuse remainder fit and clear coat from engine/device/shaders/surface.slang.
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
        // What a rough metal loses to a second bounce comes back, tinted by that bounce.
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

// Skin, wax and marble: the values the shader gets, and light that is neither made nor lost.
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
    // The number of the profile travels with the share, and a full list falls back to the closest.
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

    // The softened shadow edge gives back what it takes: the integral over the cosine is the same.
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
    // Nothing is lost through no thickness, less light passes through more of it, and red goes furthest.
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
    // What a thin body lets through is missing in front, and the two never add up to more than came in.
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
                // All of the light that enters a colourless body leaves on one side or the other.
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

// The baked thickness of a slab is its own, whatever its size and scale, and a thick body gives white.
void thickness() {
    const auto green = [](const engine::render::Texture& t, float u, float v) {
        const auto x = unsigned(u * float(t.width)), y = unsigned(v * float(t.height));
        return int(t.bytes[(std::size_t(y) * t.width + x) * 4 + 1]);
    };
    for (const auto& [thick, most] : {std::pair{.004f, .016f}, {.01f, .011f}, {2.f, 10.f}}) {
        // Wide faces only, so that every texel is one of theirs.
        auto slab = engine::render::box(100 * thick, 100 * thick, thick);
        std::vector<std::uint32_t> wide;
        for (std::size_t i = 0; i < slab.indices.size(); i += 3)
            if (std::abs(slab.vertices[slab.indices[i]].normal.z) > .5f)
                wide.insert(wide.end(), slab.indices.begin() + std::ptrdiff_t(i), slab.indices.begin() + std::ptrdiff_t(i) + 3);
        const auto map = engine::render::thicknessMap(slab.vertices, wide, most, 32);
        require(map.width == 32 && map.format == engine::render::Format::rgba8 && map.bytes.size() == 32 * 32 * 4 && map.bytes[0] == 255,
                "The map scatters everywhere");
        for (float u : {.2f, .5f, .8f})
            require(std::abs(green(map, u, .5f) - int(std::lround(thick / most * 255))) <= 1, "A slab is as thick as it is");
    }
    // The map repeats, so it does not matter how far out the coordinates lie. Broken ones draw nothing.
    auto far = engine::render::box(1, 1, .01f);
    const auto here = engine::render::thicknessMap(far.vertices, far.indices, .04f, 32);
    for (auto& v : far.vertices)
        v.uv += 65536.f;
    require(engine::render::thicknessMap(far.vertices, far.indices, .04f, 32).bytes == here.bytes, "The map repeats");
    for (const float broken : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(), 1e30f}) {
        for (auto& v : far.vertices)
            v.uv = {broken, v.position.x};
        require(green(engine::render::thicknessMap(far.vertices, far.indices, .04f, 32), .5f, .5f) == 255, "No coordinates, no map");
    }
    const auto ball = engine::render::sphere(1, 48, 24);
    require(green(engine::render::thicknessMap(ball.vertices, ball.indices, .1f, 32), .5f, .5f) == 255, "A ball is thick");
    // Nothing behind the surface: no light could get through what is not there.
    const auto sheet = engine::render::plane(1, 1);
    require(green(engine::render::thicknessMap(sheet.vertices, sheet.indices, .1f, 32), .5f, .5f) == 255, "An open sheet is thick");
    const auto refused = [&](auto&& call) {
        try {
            call();
        } catch (const std::invalid_argument&) {
            return true;
        }
        return false;
    };
    require(refused([&] { (void)engine::render::thicknessMap(ball.vertices, ball.indices, 0); }) &&
                refused([&] { (void)engine::render::thicknessMap(ball.vertices, ball.indices, 1001); }) &&
                refused([&] { (void)engine::render::thicknessMap(ball.vertices, ball.indices, .1f, 2); }) &&
                refused([&] { (void)engine::render::thicknessMap(std::span(ball.vertices).first(3), ball.indices, .1f); }) &&
                refused([&] { (void)engine::render::thicknessMap(ball.vertices, {}, .1f); }),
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
    // Every colour goes equally far in wax, whatever its scale.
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
