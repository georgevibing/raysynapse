// Compare the translated Slang math to double-precision references.
// See docs/medium.md for the build command.
#include "medium-cpu.hpp"
#include <algorithm>
#include <cmath>
#include <raysynapse/render/medium.hpp>
#include <iostream>
#include <vector>

// Use incident and transmitted angles rather than the shader's cosines.
static double fresnel(double eta, double cosine) {
  if (eta == 1.)
    return 0.;
  if (cosine >= 1.) {
    const double r = (eta - 1.) / (eta + 1.);
    return r * r;
  }
  if (cosine <= 0.)
    return 1.;
  const double i = std::acos(cosine), sine = eta * std::sin(i);
  if (sine >= 1.)
    return 1.;
  const double t = std::asin(sine);
  const double s = std::sin(i - t) / std::sin(i + t);
  const double p = std::tan(i - t) / std::tan(i + t);
  return (s * s + p * p) / 2.;
}

static bool checkDielectric() {
  std::vector<Vector<float, 4>> inputs;
  for (float eta : {.4f, 1.f / 1.5f, 1.f / 1.333f, 1.f, 1.333f, 1.5f, 2.5f}) {
    for (float d : {-3.f, 0.f, 2.f})
      for (int j = -1; j <= 2001; ++j)
        inputs.push_back({eta, float(j) / 2000.f, d, -1.f});
    if (eta > 1.f) {
      const auto critical = std::sqrt(1. - 1. / (double(eta) * eta));
      for (double offset : {-.0001, .0001})
        inputs.push_back({eta, float(critical + offset), 1.f, -1.f});
      inputs.push_back({eta, float(critical), 1.f, -2.f});
    }
  }
  std::vector<Vector<float, 4>> results(inputs.size() * 2);
  GlobalParams_0 bindings{{inputs.data(), inputs.size()},
                          {results.data(), results.size()}};
  ComputeVaryingInput groups{{0, 0, 0}, {unsigned(inputs.size()), 1, 1}};
  measureMedium(&groups, nullptr, &bindings);

  double reflectance = 0., plane = 0., boundaryError = 0.;
  std::size_t boundaries = 0;
  for (std::size_t i = 0; i < inputs.size(); ++i) {
    const auto a = inputs[i], b = results[i * 2], c = results[i * 2 + 1];
    const double expected = fresnel(a.x, a.y);
    // At the critical cosine, rounding to float can change the TIR decision.
    // Bracket that point by adjacent cosines and report its error separately.
    const bool boundary = a.w == -2.f;
    const bool badWeight =
        boundary ? b.x < fresnel(a.x, std::nextafter(a.y, 1.f)) ||
                       b.x > fresnel(a.x, std::nextafter(a.y, 0.f))
                 : (expected == 1. && b.x != 1.f) ||
                       (expected == 0. && b.x != 0.f) ||
                       std::abs(b.x - expected) > 3.e-5;
    // Reflection flips signed height and preserves both tangent projections.
    const double h = (2. * a.x - 2. * a.y + 1.25) / 3. - a.z;
    const double error = std::max(
        {std::abs((2. * b.y - 2. * b.z + b.w) / 3. - a.z + h),
         std::abs(double(b.y) + b.z - a.x - a.y),
         std::abs(double(b.y) - 2. * b.w - a.x + 2.5),
         std::abs(double(c.x) - a.x), std::abs(double(c.y) - a.y),
         std::abs(c.z - 1.25), std::abs(double(c.w) + a.y - 2. * a.z)});
    if (!std::isfinite(b.x + b.y + b.z + b.w + c.x + c.y + c.z + c.w) ||
        b.x < 0.f || b.x > 1.f || badWeight || error > 5.e-6) {
      std::cerr << "Dielectric failure at eta " << a.x << ", cosine " << a.y
                << ", plane " << a.z << ", expected " << expected << ", got "
                << b.x << ", plane error " << error << '\n';
      return false;
    }
    if (boundary) {
      ++boundaries;
      boundaryError = std::max(boundaryError, std::abs(b.x - expected));
    } else {
      reflectance = std::max(reflectance, std::abs(b.x - expected));
    }
    plane = std::max(plane, error);
  }
  std::cout << inputs.size() - boundaries
            << " dielectric samples, max reflectance error " << reflectance
            << ", plane error " << plane << ", plus " << boundaries
            << " critical samples, max error " << boundaryError << '\n';
  return true;
}

int main() {
  using namespace raysynapse::render::volume;
  std::vector<Vector<float, 4>> inputs;
  for (float tau : {0.f, .001f, .123f, 1.f, 20.f, 100.f})
    for (int c = -100; c <= 100; ++c)
      for (float g : {-.94f, -.5f, 0.f, .35f, .83f, .97f})
        for (int i = 0; i <= 6; ++i)
          inputs.push_back({tau, float(c * .01), g, float(i)});
  std::vector<Vector<float, 4>> results(inputs.size() * 2);
  GlobalParams_0 bindings{{inputs.data(), inputs.size()},
                          {results.data(), results.size()}};
  ComputeVaryingInput groups{{0, 0, 0}, {unsigned(inputs.size()), 1, 1}};
  measureMedium(&groups, nullptr, &bindings);

  double scatter = 0., bend = 0., depth = 0., transport = 0.;
  for (std::size_t i = 0; i < inputs.size(); ++i) {
    const auto a = inputs[i], b = results[i * 2], c = results[i * 2 + 1];
    auto ray = advanceRay({{0., 0., 0.}, {0., 0., 1.}}, {a.y, .1, a.z}, .27);
    auto indirect = indirectIncident({2., 4., 1.}, .81, a.x, a.w,
                                     2. * std::numbers::pi / 3.);
    if (!std::isfinite(c.x + c.y + c.z + c.w))
      return 1;
    transport = std::max(
        {transport, std::abs(indirect.y - c.x), std::abs(ray.direction.x - c.y),
         std::abs(ray.direction.y - c.z), std::abs(ray.position.z - c.w)});
    if (!std::isfinite(b.x) || !std::isfinite(b.y) || !std::isfinite(b.z) ||
        !std::isfinite(b.w)) {
      std::cerr << "Non-finite shader result at sample " << i << '\n';
      return 1;
    }
    double source = singleScatter({2., 4., 1.}, a.x, 2., .5, a.y, a.z).y;
    auto offset = refractiveStep({.0002, -.0001}, a.w, 6., .25);
    double weight = refractionWeight(2., 2. + .03 * a.w, .125);
    scatter = std::max(scatter,
                       std::abs(source - b.x) / std::max(1., std::abs(source)));
    bend = std::max({bend, std::abs(offset.x - b.y), std::abs(offset.y - b.z)});
    depth = std::max(depth, std::abs(weight - b.w));
  }
  std::cout << inputs.size() << " samples, max normalized scatter error "
            << scatter << ", bend " << bend << ", guard " << depth
            << ", two-bounce and ray " << transport << '\n';
  return !checkDielectric() || transport > 5.e-7 || scatter > 2.e-5 ||
         bend > 1.e-10 || depth > 5.e-6;
}
