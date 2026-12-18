#pragma once

#include "volumes.hpp"
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace engine::render::volume {

// Both vectors point along light propagation. Positive g favors forward
// scattering. Equivalent cosine for camera rays is dot(viewRay, toLight).
inline double henyeyGreenstein(double cosine, double g) {
    if (!(std::abs(cosine) <= 1. && std::abs(g) < 1.))
        throw std::invalid_argument("Phase cosine must be in [-1,1] and asymmetry in (-1,1)");
    const double a = std::abs(g), k = 1. - a;
    const double d = k * k + 2. * (a - g * cosine);
    return k * (1. + a) / (4. * std::numbers::pi * d * std::sqrt(d));
}

// One directional light. Return linear radiance per metre for integrate().
// Optical depth describes the path to the light, not the path to the eye.
inline glm::dvec3 singleScatter(glm::dvec3 irradiance, double opticalDepth, double extinction,
                                double albedo, double cosine, double g) {
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(irradiance[i]) || irradiance[i] < 0.)
            throw std::invalid_argument("Irradiance must be finite and nonnegative");
    if (!std::isfinite(opticalDepth) || opticalDepth < 0. || !std::isfinite(extinction) ||
        extinction < 0. || !(albedo >= 0. && albedo <= 1.))
        throw std::invalid_argument("Use finite nonnegative depths and extinction, albedo in [0,1]");
    return irradiance * (std::exp(-opticalDepth) * henyeyGreenstein(cosine, g) * albedo * extinction);
}

// Reuse a colored medium from the homogeneous volume API. Its albedo
// applies to scattering alone; total extinction stays scalar.
inline glm::dvec3 singleScatter(glm::dvec3 irradiance, double opticalDepth,
                                const volumes::Medium& medium, double cosine) {
    volumes::validate(medium);
    return glm::dvec3(medium.albedo) *
           singleScatter(irradiance, opticalDepth, medium.extinction, 1., cosine, medium.asymmetry);
}

// First-order image displacement in tangent space. Pass the transverse
// gradient of log(refractive index) per metre, projected onto image axes.
// All distances use the same unbent eye ray in metres.
inline glm::dvec2 refractiveStep(glm::dvec2 projectedGradient, double distanceToSample,
                                 double distanceToSurface, double stepMetres) {
    if (!std::isfinite(projectedGradient.x) || !std::isfinite(projectedGradient.y) ||
        !std::isfinite(distanceToSurface) || distanceToSurface <= 0. ||
        !(distanceToSample >= 0. && distanceToSample <= distanceToSurface) ||
        !std::isfinite(stepMetres) || stepMetres < 0.)
        throw std::invalid_argument("Use a finite gradient and a sample on the visible ray segment");
    return projectedGradient * ((1. - distanceToSample / distanceToSurface) * stepMetres);
}

// Test each footprint sample in positive, linear view depth. Zero is sky.
// Spend rejected bilinear weights on the unwarped color to avoid edge halos.
inline double refractionWeight(double centerDepth, double tapDepth, double tolerance) {
    if (!std::isfinite(centerDepth) || !std::isfinite(tapDepth) || centerDepth < 0. || tapDepth < 0. ||
        !std::isfinite(tolerance) || tolerance <= 0.)
        throw std::invalid_argument("Use finite nonnegative depths and a positive tolerance");
    if (centerDepth == 0. || tapDepth == 0.)
        return 0.;
    return 1. - glm::smoothstep(.5 * tolerance, tolerance, std::abs(tapDepth - centerDepth));
}

} // namespace engine::render::volume
