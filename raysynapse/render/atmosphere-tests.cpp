#include "atmosphere.hpp"
#include "outdoor.hpp"
#include <chrono>
#include <iostream>

namespace {
namespace sky = raysynapse::render::atmosphere;
using glm::dvec3;
using sky::Profile;
constexpr double pi = std::numbers::pi_v<double>;
void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
void rejects(auto f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Missing atmosphere validation");
}
double maximum(dvec3 c) {
    return std::max({std::abs(c.x), std::abs(c.y), std::abs(c.z)});
}

// Independent direct-sun control. Cartesian chord length, uniform Simpson
// integration of density and a circular cross-section in angular space.
dvec3 beam(const Profile& p, double h, double elevation, int n) {
    const auto r = p.radius + h;
    const auto sine = std::sin(elevation);
    const auto impact = r * std::cos(elevation);
    const auto reach = std::sqrt((p.radius + p.height) * (p.radius + p.height) - impact * impact) - sine * r;
    dvec3 thickness(0.);
    for (int j = 0; j <= n; ++j) {
        const auto x = reach * j / n + sine * r;
        const auto z = std::sqrt(x * x + impact * impact) - p.radius;
        const auto molecular = std::exp(-z / p.molecularHeight);
        const auto haze = std::exp(-z / p.aerosolHeight);
        const auto ozone = std::max(0., 1. - std::abs(z - p.ozoneCentre) / p.ozoneHalfWidth);
        thickness += (j == 0 || j == n ? 1.
                      : j % 2          ? 4.
                                       : 2.) *
                     (molecular * p.rayleigh + haze * p.aerosolExtinction + ozone * p.absorption);
    }
    return glm::exp(-thickness * (reach / (3 * n)));
}
dvec3 solar(const Profile& p, double h, double elevation, int n) {
    const auto horizon = -std::acos(p.radius / (p.radius + h));
    const auto first = std::asin(std::clamp((horizon - elevation) / p.sunRadius, -1., 1.));
    const auto arc = pi * .5 - first;
    dvec3 total(0.);
    for (int j = 0; j <= n; ++j) {
        const auto a = first + j * arc / n;
        const auto w = std::cos(a);
        total += (j == 0 || j == n ? 1.
                  : j % 2          ? 4.
                                   : 2.) *
                 w * w * beam(p, h, elevation + p.sunRadius * std::sin(a), n * 16);
    }
    return total * (2 * arc / (3 * n * pi));
}
dvec3 lookup(const sky::Atlas& a, const Profile& p, double h, double elevation) {
    const auto u = sky::detail::solarU(p, h, std::sin(elevation)) * 511.;
    const auto v = std::sqrt(h / p.height) * 191. + 1;
    const auto x = std::min(unsigned(u), 510u), y = std::min(unsigned(v), 191u);
    const auto s = [&](unsigned i, unsigned j) { return dvec3(sky::detail::load(a, i, j)); };
    return glm::mix(glm::mix(s(x, y), s(x + 1, y), u - x), glm::mix(s(x, y + 1), s(x + 1, y + 1), u - x),
                    v - y);
}
void route(Profile p) {
    const auto start = std::chrono::steady_clock::now();
    auto a = sky::bake(p);
    require(sky::profile(a).height == p.height, "Sky shell height lost during bake");
    const auto sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    for (double h : {0., 2000.}) {
        double worst = 0, noise = 0, off = 0, jump = 0;
        std::array<dvec3, 120> path{};
        for (unsigned tick = 0; tick < 240; ++tick) {
            const auto idx = tick < 120 ? tick : 239 - tick;
            const auto angle = (-2. + 17. * idx / 119.) * pi / 180.;
            const auto sample = lookup(a, p, h, angle);
            if (tick >= 120) {
                require(sample == path[idx], "Reversal was history-dependent");
                continue;
            }
            path[tick] = sample;
            const auto baseline = dvec3(raysynapse::render::solarTransmittance(float(std::sin(angle))));
            const auto truth = solar(p, h, angle, 32);
            const auto coarse = solar(p, h, angle, 16);
            worst = std::max(worst, maximum(sample - truth));
            noise = std::max(noise, maximum(coarse - truth));
            off = std::max(off, maximum(baseline - truth));
            if (tick)
                jump = std::max(jump, maximum((sample - path[tick - 1]) -
                                              (truth - solar(p, h, angle - 17. * pi / (180 * 119), 32))));
            require(sky::detail::bounded(sample, 1.), "Invalid transmission");
            if (angle + p.sunRadius < -std::acos(p.radius / (p.radius + h)))
                require(sample == dvec3(0.), "Sun leaked behind planet");
        }
        std::cout << "bake " << sec << " s, h " << h << ", aerosol " << p.aerosolExtinction << " peak "
                  << worst << " vs " << off << ", refinement " << noise << ", motion " << jump << '\n';
        require(noise < .005 / 3 && worst <= .005 && jump <= .005 && worst + noise < off,
                "Transmission control failed");
    }
    const auto size = a.rgba16f.size();
    require(size * 2 == 1048576, "Unbounded sky atlas");
    for (size_t i : {size_t(0), size_t(20), size_t(2048), size_t(193 * 512 * 4), size - 1}) {
        const auto keep = a.rgba16f[i];
        a.rgba16f[i] = 0x7e00u;
        rejects([&] { sky::validate(a); });
        a.rgba16f[i] = keep;
    }
    a.rgba16f.pop_back();
    rejects([&] { sky::validate(a); });
}
} // namespace

int main() try {
    Profile p;
    rejects([] { sky::validate({}); });
    rejects([] { (void)sky::profile({}); });
    rejects([] { sky::bake({.radius = -1.}); });
    rejects([] { sky::bake({.aerosolHeight = 0.}); });
    rejects([] { sky::bake({.absorption = {0, 0, NAN}}); });
    rejects([] { sky::bake({.sunRadius = 0.}); });
    route(p);
    p.aerosolExtinction *= 2;
    route(p);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
