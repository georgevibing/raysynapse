#pragma once
// Lookup table for optical phenomena of water drops and ice crystals: rainbow, fogbow and glory, corona, the 22 degree
// halo and sun dogs. Computed from drop sizes and refractive indices, so angles, colours and brightness are consistent.
// Requires only GLM. Read by raysynapse/device/shaders/open-sky-high.slang.
//
// The table describes angular scattering only, not the amount of rain or ice. It has no effect without sunlit water or
// ice. Callers may modify it or supply their own.
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace raysynapse::render {
struct SkyOptics {
    static constexpr int angles = 512, rows = 5;
    // Water: scattered light per unit of intercepted light and steradian. Deflection below one pixel counts as
    // transmitted.
    // Ice: brightness of plates and columns relative to crushed crystals, scaled to a maximum of 1.
    enum Row {
        rain,    // Drops above 0.5 mm diameter. 30 to 60 degrees from the antisolar point.
        fogbow,  // Droplets of 10 micrometres radius. 0 to 60 degrees from the antisolar point, quadratic in the texel.
        corona,  // The same droplets, 0 to 20 degrees from the sun, quadratic. For a droplet radius r in micrometres
                 // scale the angle by 10/r and the brightness by (r/10)^2.
        halo,    // 18 to 48 degrees from the sun.
        sunDogs, // Azimuth relative to the minimum deviation, -2 to 18 degrees.
    };
    std::vector<glm::vec4> texels = std::vector<glm::vec4>(std::size_t(angles) * rows); // Row-major.
    [[nodiscard]] glm::vec3 at(Row row, double angle) const; // `angle` in degrees, in the range of the row.
};

namespace detail::optics {
inline constexpr double pi = std::numbers::pi, rad = pi / 180;
inline constexpr double sunDisc = .2679; // Angular radius of the sun, degrees.

// CIE colour matching functions after Wyman, Sloan and Shirley, Simple Analytic Approximations to the CIE XYZ Color
// Matching Functions (2013). Wavelength in nanometres.
[[nodiscard]] inline glm::dvec3 matching(double nm) {
    const auto g = [nm](double m, double below, double above) {
        const double t = (nm - m) / (nm < m ? below : above);
        return std::exp(-.5 * t * t);
    };
    return {1.056 * g(599.8, 37.9, 31) + .362 * g(442, 16, 26.7) - .065 * g(501.1, 20.4, 26.2),
            .821 * g(568.8, 46.9, 40.5) + .286 * g(530.9, 16.3, 31.1), 1.217 * g(437, 11.8, 36) + .681 * g(459, 26, 13.8)};
}
// Solar spectral irradiance above the atmosphere, W/(m2 nm).
[[nodiscard]] inline double sunlight(double nm) {
    constexpr std::array table{1.60, 1.72, 1.91, 2.05, 2.05, 1.92, 1.83, 1.85, 1.83, 1.83, 1.75, 1.69, 1.61, 1.54, 1.50, 1.42};
    const double x = std::clamp((nm - 400) / 20, 0., 14.999);
    return table[std::size_t(x)] + (table[std::size_t(x) + 1] - table[std::size_t(x)]) * (x - std::floor(x));
}
// Refractive index of water at 10 degrees Celsius after Quan and Fry 1995, and of ice after Warren and Brandt 2008.
[[nodiscard]] inline double water(double nm) { return 1.31385 + 15.826 / nm - 4382 / (nm * nm) + 1.1455e6 / (nm * nm * nm); }
[[nodiscard]] inline double ice(double nm) { return 1.3007 + 3015 / (nm * nm); }

// Integrates spectral light into the source space of `toScene`, which maps to linear sRGB.
class Spectrum {
  public:
    explicit Spectrum(const glm::dmat3& toScene, int waves) : waves(waves) {
        const glm::dmat3 toRgb = glm::transpose(glm::dmat3{{3.2406, -1.5372, -.4986}, {-.9689, 1.8758, .0415}, {.0557, -.2040, 1.0570}});
        from = glm::inverse(toScene) * toRgb;
        for (int i = 0; i < waves; ++i)
            white += from * (sunlight(wave(i)) * matching(wave(i)));
    }
    [[nodiscard]] double wave(int i) const { return 400 + 300. * (i + .5) / waves; }
    [[nodiscard]] glm::dvec3 weight(int i) const { return from * (sunlight(wave(i)) * matching(wave(i))) / white; }
    const int waves;

  private:
    glm::dmat3 from{1};
    glm::dvec3 white{0};
};
// Function sampled at uniform angles, with linear interpolation and convolution over the solar disc.
template <class T> struct Curve {
    double from, step;
    std::vector<T> values;
    Curve(double from, double to, int n) : from(from), step((to - from) / (n - 1)), values(std::size_t(n), T(0)) {}
    [[nodiscard]] double angle(std::size_t i) const { return from + step * double(i); }
    [[nodiscard]] T at(double a) const {
        const double x = std::clamp((a - from) / step, 0., double(values.size()) - 1.001);
        const auto i = std::size_t(x);
        return values[i] + (values[i + 1] - values[i]) * (x - double(i));
    }
    [[nodiscard]] T spread(double a, double radius) const {
        T sum(0);
        double all = 0;
        for (int i = -7; i <= 7; ++i) {
            const double u = i / 7.5, w = std::sqrt(1 - u * u);
            sum += at(std::abs(a + u * radius)) * w;
            all += w;
        }
        return sum / all;
    }
};

// Geometric optics of a spherical drop: light leaving after `inside` internal reflections, by angle from the antisolar
// point, per unit of incident light and steradian. Valid for drops above about 0.3 mm.
inline void bow(Curve<double>& out, double n, int inside, double share) {
    constexpr int rays = 6000;
    for (int i = 0; i < rays; ++i) {
        const double b = std::sqrt((i + .5) / rays), in = std::asin(b), within = std::asin(b / n);
        // Total deflection 2 (in - within) + inside (pi - 2 within), measured from the antisolar point.
        const double turned = 2 * (in - within) + inside * (pi - 2 * within);
        const double angle = std::abs(std::remainder(turned - pi, 2 * pi)) / rad;
        const double ci = std::cos(in), cw = std::cos(within);
        const double across = std::pow((ci - n * cw) / (ci + n * cw), 2), along = std::pow((n * ci - cw) / (n * ci + cw), 2);
        const double leaves = .5 * (std::pow(1 - across, 2) * std::pow(across, inside) + std::pow(1 - along, 2) * std::pow(along, inside));
        const double x = (angle - out.from) / out.step;
        if (x < 0 || x >= double(out.values.size()) - 1)
            continue;
        const auto k = std::size_t(x);
        const double light = share * leaves / rays / (2 * pi * std::sin(std::max(.01, angle) * rad) * out.step * rad);
        out.values[k] += light * (1 - (x - double(k)));
        out.values[k + 1] += light * (x - double(k));
    }
}

// Mie scattering by a sphere after Bohren and Huffman 1983. x: size parameter, circumference over wavelength.
class Ball {
  public:
    Ball(double x, double n) : terms(int(x + 4 * std::cbrt(x) + 2)) {
        const double y = n * x;
        std::vector<double> d(std::size_t(std::max(terms, int(y))) + 16);
        for (std::size_t k = d.size() - 1; k > 0; --k)
            d[k - 1] = double(k) / y - 1 / (d[k] + double(k) / y);
        double psi0 = std::cos(x), psi1 = std::sin(x), chi0 = -std::sin(x), chi1 = std::cos(x), caught = 0;
        for (int k = 1; k <= terms; ++k) {
            const double psi = (2 * k - 1) / x * psi1 - psi0, chi = (2 * k - 1) / x * chi1 - chi0;
            const std::complex<double> xi(psi, -chi), xi1(psi1, -chi1);
            const double p = d[std::size_t(k)] / n + k / x, q = d[std::size_t(k)] * n + k / x;
            a.push_back((p * psi - psi1) / (p * xi - xi1));
            b.push_back((q * psi - psi1) / (q * xi - xi1));
            caught += (2 * k + 1) * (std::norm(a.back()) + std::norm(b.back()));
            psi0 = psi1, psi1 = psi, chi0 = chi1, chi1 = chi;
        }
        scale = 1 / (4 * pi * caught);
    }
    // Phase function, 1/sr, normalized over the sphere.
    [[nodiscard]] double at(double cosine) const {
        std::complex<double> s1(0), s2(0);
        double pi0 = 0, pi1 = 1;
        for (int k = 1; k <= terms; ++k) {
            const double tau = k * cosine * pi1 - (k + 1) * pi0, f = double(2 * k + 1) / (double(k) * (k + 1));
            const auto &p = a[std::size_t(k - 1)], &q = b[std::size_t(k - 1)];
            s1 += f * (p * pi1 + q * tau);
            s2 += f * (p * tau + q * pi1);
            const double next = ((2 * k + 1) * cosine * pi1 - (k + 1) * pi0) / k;
            pi0 = pi1, pi1 = next;
        }
        return (std::norm(s1) + std::norm(s2)) * scale;
    }

  private:
    int terms;
    double scale = 1;
    std::vector<std::complex<double>> a, b;
};
// Maps between texel coordinate and angle in degrees for each row.
[[nodiscard]] inline double place(int row, double u) {
    switch (row) {
    case SkyOptics::rain: return 30 + 30 * u;
    case SkyOptics::fogbow: return 60 * u * u;
    case SkyOptics::corona: return 20 * u * u;
    case SkyOptics::halo: return 18 + 30 * u;
    default: return -2 + 20 * u;
    }
}
[[nodiscard]] inline double texel(int row, double angle) {
    switch (row) {
    case SkyOptics::rain: return (angle - 30) / 30;
    case SkyOptics::fogbow: return std::sqrt(std::max(0., angle / 60));
    case SkyOptics::corona: return std::sqrt(std::max(0., angle / 20));
    case SkyOptics::halo: return (angle - 18) / 30;
    default: return (angle + 2) / 20;
    }
}
} // namespace detail::optics

inline glm::vec3 SkyOptics::at(Row row, double angle) const {
    const double x = std::clamp(detail::optics::texel(row, angle), 0., 1.) * (angles - 1);
    const auto i = std::min(std::size_t(x), std::size_t(angles - 2)), first = std::size_t(row) * angles + i;
    return glm::mix(glm::vec3(texels.at(first)), glm::vec3(texels.at(first + 1)), float(x - double(i)));
}

// Minimum deviation in degrees through the 60 degree prism of a hexagonal ice crystal, the inner edge of the halo.
[[nodiscard]] inline double haloAngle(double nanometres) {
    return (2 * std::asin(.5 * detail::optics::ice(nanometres)) - detail::optics::pi / 3) / detail::optics::rad;
}
// Azimuth of the sun dogs relative to the sun, in degrees, for a solar elevation in degrees. They share its elevation.
// Negative above 60.7 degrees, where light no longer passes through horizontally oriented plates.
[[nodiscard]] inline double sunDogAzimuth(double sunHeight, double nanometres = 589) {
    using namespace detail::optics;
    const double n = ice(nanometres), s = std::sin(sunHeight * rad), c = std::cos(sunHeight * rad);
    const double half = .5 * std::sqrt(n * n - s * s) / std::max(1e-9, c);
    return half < 1 ? (2 * std::asin(half) - pi / 3) / rad : -1;
}

// Computes the table in about 50 ms. `toScene` holds the columns of the matrix from the sky's spectral channels to
// linear sRGB. The identity yields a table in linear sRGB.
[[nodiscard]] inline SkyOptics skyOptics(const glm::dmat3& toScene = glm::dmat3(1)) {
    using namespace detail::optics;
    if (!(std::abs(glm::determinant(toScene)) > 1e-12))
        throw std::invalid_argument("skyOptics: `toScene` must be a matrix that can be inverted");
    SkyOptics o;
    const auto put = [&](SkyOptics::Row row, auto&& light) {
        for (int i = 0; i < SkyOptics::angles; ++i)
            o.texels[std::size_t(row * SkyOptics::angles + i)] = glm::vec4(light(place(row, double(i) / (SkyOptics::angles - 1))), 1);
    };
    const Spectrum fine(toScene, 30), coarse(toScene, 10);
    using Colours = Curve<glm::dvec3>;

    Colours rain(28, 62, 681);
    for (int w = 0; w < fine.waves; ++w) {
        Curve<double> one(28, 62, 681);
        bow(one, water(fine.wave(w)), 1, 1);
        bow(one, water(fine.wave(w)), 2, 1);
        for (std::size_t i = 0; i < one.values.size(); ++i)
            rain.values[i] += one.values[i] * fine.weight(w);
    }
    // The drops of a shower blur the bow by about a third of a degree, in addition to the solar disc.
    put(SkyOptics::rain, [&](double a) { return .25 * (rain.spread(a - .15, sunDisc) + 2. * rain.spread(a, sunDisc) + rain.spread(a + .15, sunDisc)); });

    Colours behind(0, 62, 373), ahead(0, 31, 373);
    for (int w = 0; w < coarse.waves; ++w)
        for (int k = -1; k <= 1; ++k) {
            const Ball ball(2 * pi * 10000 * (1 + .06 * k) / coarse.wave(w), water(coarse.wave(w)));
            // Half of the Mie scattering is diffraction at small angles, which counts as transmitted. Double the
            // remainder.
            const auto weight = coarse.weight(w) * (2. / 3);
            for (std::size_t i = 0; i < behind.values.size(); ++i)
                behind.values[i] += ball.at(-std::cos(behind.angle(i) * rad)) * weight;
            for (std::size_t i = 0; i < ahead.values.size(); ++i)
                ahead.values[i] += ball.at(std::cos(ahead.angle(i) * rad)) * weight;
        }
    // Integrates over a droplet size spread of about 20 percent. Ring angles scale inversely with the radius and
    // brightness with its square, so only the first two or three rings remain.
    const auto mixed = [&](const Colours& one, double a, double differ) {
        glm::dvec3 sum(0);
        double all = 0;
        for (int k = -5; k <= 5; ++k) {
            const double size = 1 + .4 * differ * k, w = std::exp(-.08 * k * k) * size * size;
            sum += one.spread(a * size, sunDisc) * w;
            all += w / (size * size);
        }
        return sum / all;
    };
    put(SkyOptics::fogbow, [&](double a) { return glm::mix(mixed(behind, a, .12), behind.spread(a, .9), glm::smoothstep(4., 12., a)); });
    put(SkyOptics::corona, [&](double a) { return mixed(ahead, a, .2) / (1 + .04 * glm::smoothstep(4., 9., a)); });

    // No light below the angle of minimum deviation. Above it, randomly oriented crystals decay by a third within two
    // degrees.
    Colours ring(16, 50, 1361), dogs(-4, 20, 961);
    for (int w = 0; w < fine.waves; ++w) {
        const double least = haloAngle(fine.wave(w)), middle = haloAngle(589);
        for (std::size_t i = 0; i < ring.values.size(); ++i)
            if (const double over = ring.angle(i) - least; over >= 0)
                ring.values[i] += std::exp(-over / 5.2) * fine.weight(w);
        for (std::size_t i = 0; i < dogs.values.size(); ++i)
            if (const double over = dogs.angle(i) - (least - middle); over >= 0)
                dogs.values[i] += (.85 * std::exp(-over / 1.1) + .15 * std::exp(-over / 5)) * fine.weight(w);
    }
    put(SkyOptics::halo, [&](double a) { return 1.1 * ring.spread(a, sunDisc); });
    put(SkyOptics::sunDogs, [&](double a) {
        // The angles are signed, so convolve without mirroring at zero.
        glm::dvec3 sum(0);
        for (int i = -4; i <= 4; ++i)
            sum += dogs.at(a + i * sunDisc / 4.5) / 9.;
        return 1.25 * sum;
    });
    return o;
}
} // namespace raysynapse::render
