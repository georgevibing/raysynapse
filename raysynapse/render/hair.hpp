// SPDX-License-Identifier: MIT
#pragma once
// Light on hair, for MaterialLobes::hair. The double-precision mirror of the hair functions in
// raysynapse/device/shaders/lobes.slang, for tests and readback hosts. See docs/hair.md.
//
// Single scattering follows Chiang et al. 2016, "A Practical and Controllable Hair and Fur Model for
// Production Path Tracing", with closed-form approximations of the azimuthal integrals. Multiple scattering
// is a fit to path-traced reference volumes of hair strands. See docs/engineering/how-it-works.md#hair.
#include "lobes.hpp"

namespace raysynapse::render::lobes {
// Shading inputs of a hair fragment. All directions point away from the surface.
struct HairPixel {
    glm::dvec3 colour{0};        // Multiple-scattering albedo in white light. See MaterialLobes::hair.
    double along = .3;           // Longitudinal roughness, from the material.
    double across = .3;          // MaterialLobes::hairAcross.
    double tilt = .035;          // MaterialLobes::hairTilt, radians.
    double ior = 1.55;
    glm::dvec3 strand{0, -1, 0}; // Tangent from root to tip.
    glm::dvec3 n{0, 0, 1};       // Mesh normal, facing the viewer.
    double turn = 0;             // Strand curvature: radians over one MaterialLobes::hair of depth.
    double bend = 0;             // Surface curvature along the view direction in the same unit. Not negative.
    double occlusion = 1;        // From the occlusion map: depth of the strand below its neighbours.
};

// Upper bound of the hair colour for energy conservation. Natural hair stays below it.
constexpr double hairLightest = .84;
// exp(-a) I0(a), after Olivares et al. 2018.
inline double bessel(double a) {
    return .5 * (1 + std::exp(-2 * a)) / std::sqrt(std::sqrt(1 + a * a / 4)) * (1 + .24273 * a * a) / (1 + .43023 * a * a);
}
struct HairAngles {
    double si, ci, so, co; // Sine and cosine of the inclination to the strand's normal plane, for light and view.
};
// Longitudinal scattering function (d'Eon et al. 2011) with the cuticle tilt `shift`.
inline double hairAlong(const HairAngles& a, double shift, double variance) {
    const double s = std::sin(shift), c = std::cos(shift);
    const double so = a.so * c + a.co * s, co = std::max(a.co * c - a.so * s, 0.0);
    return std::exp((a.ci * co - a.si * so - 1) / variance) * bessel(a.ci * co / variance) /
           (variance * (1 - std::exp(-2 / variance)));
}
// Normalized box of half width `width` with logistic edges.
inline double hairBox(double x, double width, double s) {
    const auto sum = [&](double y) { return 1 / (1 + std::exp(-std::clamp(y / s, -60.0, 60.0))); };
    return (sum(x + width) - sum(x - width)) / (2 * width);
}
inline double hairVariance(double along) {
    const double b = std::clamp(along, .072, 1.0);
    return square(.726 * b + .812 * b * b + 3.7 * std::pow(b, 20.0));
}
// Relative amount of hair behind the visible strands. Decreases toward silhouettes.
inline double hairWayOut(double xo, double co, double bend) {
    return std::pow(xo, .457) * std::pow(co, 1.313) * std::pow(std::max(bend, 1e-5), -.561);
}
// Single scattering by one strand: reflection (R), transmission (TT) and internal reflection (TRT), per
// radian and steradian. As the sum over p of Chiang et al.
inline glm::dvec3 hairStrand(const HairPixel& h, glm::dvec3 colour, const HairAngles& a, double cphi) {
    const double b = std::clamp(h.across, .05, 1.0), b2 = b * b;
    const double s = .6266570687 * (.265 * b + 1.194 * b2 + 5.372 * std::pow(b, 22.0));
    const double curl = 5.969 - .215 * b + b2 * (2.532 - 10.73 * b + 5.574 * b2 + .245 * b2 * b);
    const double v = hairVariance(h.along), shift = -h.tilt;
    const double cd = std::sqrt(std::max(.5 * (1 + a.ci * a.co + a.si * a.so), 0.0));
    const double f0 = square((h.ior - 1) / (h.ior + 1));
    const auto fresnel = [&](double c) { return f0 + (1 - f0) * pow5(1 - saturate(c)); };
    const double phi = std::acos(std::clamp(cphi, -1.0, 1.0)), half = std::max(.5 + .5 * cphi, 0.0);
    const double inside = std::sqrt(1 - (1 - cd * cd) / square(h.ior));
    const double pass = square(1 - fresnel(.666 * cd)), again = fresnel(.284 * cd);
    const double wide = .966 * std::pow(std::max(cd, .05), -.389);
    const double mirror = hairAlong(a, -2 * shift, v) * fresnel(cd * std::sqrt(half + .426 * s)) * std::sqrt(half + 1.149 * s * s) * .25;
    const double through = hairAlong(a, shift, .25 * v) * pass * (hairBox(pi - phi, wide, s) + hairBox(pi + phi, wide, s));
    const double back = hairAlong(a, 4 * shift, 4 * v) * pass * again *
                        (.328 * (.645 * hairBox(phi, .301, s) + .355 * hairBox(phi, 1.936, s)) + .007 * again / (1 - again));
    glm::dvec3 sum(mirror);
    for (int c = 0; c < 3; ++c) {
        const double sigma = square(std::log(colour[c]) / curl) / inside;
        sum[c] += through * std::exp(-2.006 * sigma) + back * std::exp(-3.62 * sigma);
    }
    return sum;
}

// Radiance toward v for unit irradiance from l perpendicular to the light, after `depth` of hair in units of
// MaterialLobes::hair. `parts` receives single scattering, scattering near the surface, transmission through
// the volume and the diffuse remainder.
inline glm::dvec3 hairLight(const HairPixel& h, glm::dvec3 v, glm::dvec3 l, double depth, std::array<glm::dvec3, 4>* parts = nullptr) {
    const auto colour = glm::clamp(h.colour, .001, hairLightest);
    HairAngles a;
    a.si = std::clamp(glm::dot(h.strand, l), -.999, .999);
    a.so = std::clamp(glm::dot(h.strand, v), -.999, .999);
    a.ci = std::sqrt(1 - a.si * a.si);
    a.co = std::sqrt(1 - a.so * a.so);
    const auto li = (l - h.strand * a.si) / a.ci, vo = (v - h.strand * a.so) / a.co;
    const double ci = a.ci, xi = glm::dot(h.n, li), xo = std::max(glm::dot(h.n, vo), .02), viewed = a.co;
    const double cphi = glm::dot(li, vo);
    // Fresnel reflection at grazing angles brightens dark hair near silhouettes.
    const double slant = std::max(1 - std::sqrt(std::max(.5 * (1 + a.ci * a.co + a.si * a.so), 0.0)), 1e-6);
    const double wayOut = hairWayOut(xo, viewed, h.bend);
    glm::dvec3 lifted; // Colour including that contribution.
    for (int c = 0; c < 3; ++c) {
        const double glance = std::min(2.48 * std::pow(slant, 1.156) * std::exp(-.111 * std::pow(-std::log(colour[c]), 1.577) * wayOut), .95);
        lifted[c] = std::min(colour[c] + (1 - colour[c]) * glance, .995);
    }
    // Visible strands lie slightly below the surface, so adjust the tangent by the curvature.
    const double turn = std::clamp(h.turn * a.so / std::max(a.co, .25), -.3, .3), ts = std::sin(turn), tc = std::cos(turn);
    a.so = std::clamp(a.so * tc + a.co * xo * ts, -.999, .999);
    a.si = std::clamp(a.si * tc + a.ci * xi * ts, -.999, .999);
    a.ci = std::sqrt(1 - a.si * a.si);
    a.co = std::sqrt(1 - a.so * a.so);
    // Converts ambient occlusion to an optical depth n. Uniform sky light is attenuated by 2 E3(n), close to
    // exp(-n / .6).
    const double buried = -.6 * std::log(std::clamp(h.occlusion, .02, 1.0)) / std::max(xi, .2);
    const double n = std::min(depth + buried, 60.0) * ci * (1 - .458 * (1 - ci)), shift = -h.tilt, variance = hairVariance(h.along);
    const double lit = std::max(xi, 0.0), out = std::exp(-n);
    // Fraction of the light whose first scattering event is at the visible strand.
    double y = std::max(-xi, .001) / xo;
    y = std::abs(y - 1) < .01 ? 1.01 : y;
    const double thin = std::max(n, .02); // Avoids 0 / 0. In thinner hair the light meets this strand first.
    const double first = xi > 0 ? out * lit / (lit + xo)
                                : std::min(y * (std::exp(-thin) - std::exp(-thin * y)) / ((y - 1) * (1 - std::exp(-thin * y))), 1.0) *
                                      std::min(1.0, 2 * y / (1 + y));
    const auto one = hairStrand(h, colour, a, cphi) * (ci * first);
    const double deep = hairAlong(a, std::min(8.471 + .226 * n, 25.0) * shift, variance * (.348 + .516 * n)) *
                        (1 - std::exp(-6 * n)) * (std::max(-xi, 0.0) + .306) * std::exp(-2.625 * cphi) * (xo + .165) / 1.165;
    glm::dvec3 near(0), far(0), even(0);
    // The lobe width after several bounces depends on the colour. Green approximates all channels.
    const double middle = lifted.g, few = 1.272 + .775 * middle, most = few + 1.612 + 4.407 * middle;
    const double narrow = hairAlong(a, few * shift, variance * .4 * few), broad = hairAlong(a, most * shift, variance * 1.215 * most);
    for (int c = 0; c < 3; ++c) {
        const double C = lifted[c], L = -std::log(C);
        const double many = saturate(.76 - .36 * C), open = .914 + .483 * L;
        near[c] = ci * 1.627 * C * std::exp(-1.498 * C - (.293 + .195 * L) * cphi) * out * lit / (lit + xo) *
                  (open + lit) * (open + xo) / square(open + 1) *
                  ((1 - many) * narrow + many * broad);
        far[c] = ci * .047 * std::pow(C, .559) * std::exp(-(.105 * std::pow(L, 1.132) + .067) * n) * deep;
        even[c] = .085 * std::pow(C, 1.303) * std::exp(-(1 + L) * ci * xi - (.278 + .102 * L) * n) * (xo * viewed + .244) / 1.244;
    }
    if (parts)
        *parts = {one, near, far, even};
    return one + near + far + even;
}
// Directional albedo under uniform illumination.
inline glm::dvec3 hairEven(const HairPixel& h, glm::dvec3 v) {
    const double so = std::clamp(glm::dot(h.strand, v), -.999, .999), co = std::sqrt(1 - so * so);
    const double xo = std::max(glm::dot(h.n, v) / co, .02);
    const double flat = 1 - xo * co, wayOut = hairWayOut(xo, co, h.bend);
    glm::dvec3 even;
    for (int c = 0; c < 3; ++c) {
        const double colour = std::clamp(h.colour[c], .001, hairLightest);
        const double deep = saturate(colour + (1 - colour) * (.015 + .095 * flat * flat + colour * (flat - .037)));
        // Near silhouettes the volume is thin and transmits light from behind.
        even[c] = 1 - (1 - deep) * (1 - std::exp(.406 * std::log(colour) * wayOut));
    }
    return even;
}
} // namespace raysynapse::render::lobes
