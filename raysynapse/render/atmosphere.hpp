#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace raysynapse::render::atmosphere {
// Terrestrial spherical shell. Metres, inverse metres, radians and linear RGB.
// The illuminant and view remain free to move after compilation.
struct Profile {
    double radius = 6360000., height = 60000.;
    double molecularHeight = 8000., aerosolHeight = 1200.;
    glm::dvec3 rayleigh = {5.802e-6, 13.558e-6, 33.1e-6};
    double aerosolExtinction = 4.44e-6, aerosolAlbedo = .9, asymmetry = .8;
    glm::dvec3 absorption = {.65e-6, 1.881e-6, .085e-6};
    double ozoneCentre = 25000., ozoneHalfWidth = 15000.;
    glm::dvec3 ground = {.12, .12, .12};
    double sunRadius = .004675;
};

struct Atlas {
    uint32_t width{}, height{};
    std::vector<uint16_t> rgba16f;
};

namespace detail {
using glm::dvec3;
using glm::dvec4;
inline constexpr double pi = std::numbers::pi_v<double>;
inline constexpr uint32_t W = 512, H = 256, TRANS = 192, MX = 128, MY = H - TRANS - 1;
inline void check(bool valid) {
    if (!valid)
        throw std::invalid_argument("Invalid terrestrial atmosphere");
}
inline bool bounded(dvec3 c, double upper) {
    return glm::all(glm::greaterThanEqual(c, dvec3(0))) && glm::all(glm::lessThanEqual(c, dvec3(upper)));
}
inline void validateProfile(const Profile& p) {
    check(p.radius >= 1e6 && p.radius <= 1e7 && p.height >= 30000 && p.height <= 120000 &&
          p.molecularHeight >= 2000 && p.molecularHeight <= 20000 && p.aerosolHeight >= 500 &&
          p.aerosolHeight <= 10000 && bounded(p.rayleigh, 1.e-4) && p.aerosolExtinction >= 0 &&
          p.aerosolExtinction <= 5.e-5 && p.aerosolAlbedo >= 0 && p.aerosolAlbedo <= 1 && p.asymmetry >= 0 &&
          p.asymmetry <= .90 && bounded(p.absorption, 1.e-5) && p.ozoneCentre >= 0 &&
          p.ozoneCentre <= p.height && p.ozoneHalfWidth >= 2000 && p.ozoneHalfWidth <= p.height &&
          bounded(p.ground, .9) && p.sunRadius >= .0005 && p.sunRadius <= .02);
}
inline double square(double v) {
    return v * v;
}
inline double radial(double h, double R) {
    return h * (2 * R + h);
}
inline double altitude(double h, double R, double mu, double d) {
    const double delta = radial(h, R) + d * (d + 2 * (R + h) * mu);
    return std::max(0., delta / (R + std::sqrt(std::max(0., R * R + delta))));
}
inline double horizon(double h, double R) {
    return -std::sqrt(radial(h, R)) / (R + h);
}
inline double top(const Profile& p, double h, double mu) {
    const double b = (p.radius + h) * mu;
    const double c = (p.height - h) * (2 * p.radius + h + p.height);
    return std::sqrt(b * b + c) - b;
}
inline double bottom(double R, double h, double mu) {
    const double b = -(R + h) * mu;
    return h == 0 ? 0 : radial(h, R) / (b + std::sqrt(std::max(0., b * b - radial(h, R))));
}
inline dvec3 column(const Profile& p, double h) {
    return {std::exp(-h / p.molecularHeight), std::exp(-h / p.aerosolHeight),
            std::max(0., 1. - std::abs(h - p.ozoneCentre) / p.ozoneHalfWidth)};
}
inline dvec3 depth(const Profile& p, dvec3 density) {
    return density.x * p.rayleigh + density.y * p.aerosolExtinction + density.z * p.absorption;
}
inline double phaseRay(double v) {
    return 3 * (1 + v * v) / (16 * pi);
}
inline double phaseMie(double v, double g) {
    const auto gg = g * g;
    const auto k = 1 + gg - 2 * g * std::clamp(v, -1., 1.);
    return 3 * (1 - gg) * (1 + v * v) / (8 * pi * (2 + gg) * k * std::sqrt(k));
}
// Warp solar elevations around the actual tangent at each altitude.
// All rays below its lower disk limb are occluded. Never interpolate
// through a chord of the planet.
inline double solarU(const Profile& p, double h, double mu) {
    const auto lo = horizon(h, p.radius) - p.sunRadius;
    return std::sqrt(std::clamp((mu - lo) / (1 - lo), 0., 1.));
}
inline double multipleU(double mu) {
    return .5 + .5 * std::copysign(std::sqrt(std::min(std::abs(mu), 1.)), mu);
}
inline double signedMu(unsigned x) {
    const auto a = 2. * x / (MX - 1) - 1.;
    return a * std::abs(a);
}
inline dvec3 transmitted(const Profile& p, double h, double mu) {
    const auto distance = top(p, h, mu);
    dvec3 sum(0.);
    // Use centre samples on a cosine partition to resolve the dense
    // endpoints for both ascending and descending directions.
    constexpr int steps = 96;
    static const auto splits = [] {
        std::array<double, steps + 1> pts{};
        for (int i = 1; i <= steps; ++i)
            pts[i] = .5 - .5 * std::cos(pi * i / steps);
        return pts;
    }();
    for (int i = 0; i < steps; ++i) {
        double start = splits[i] * distance, end = splits[i + 1] * distance;
        sum += (end - start) * column(p, altitude(h, p.radius, mu, (start + end) * .5));
    }
    return glm::exp(-depth(p, sum));
}

struct Table {
    uint32_t width, height;
    std::vector<dvec3> data;
    Table(unsigned w, unsigned h) : width(w), height(h), data(w * h, dvec3(0)) {}
    dvec3& at(unsigned x, unsigned y) { return data[y * width + x]; }
    dvec3 sample(double u, double v) const {
        const double px = std::clamp(u, 0., 1.) * (width - 1), py = std::clamp(v, 0., 1.) * (height - 1);
        const auto x = std::min(uint32_t(px), width - 2);
        if (height == 1)
            return data[x] + (px - x) * (data[x + 1] - data[x]);
        const auto y = std::min(uint32_t(py), height - 2);
        const auto i = y * width + x;
        const auto a = data[i] + (px - x) * (data[i + 1] - data[i]);
        const auto b = data[i + width] + (px - x) * (data[i + width + 1] - data[i + width]);
        return a + (py - y) * (b - a);
    }
};

inline Table transmission(const Profile& p) {
    Table table(W, TRANS);
    for (unsigned y = 0; y < TRANS; ++y) {
        const auto h = p.height * square(double(y) / (TRANS - 1));
        const auto tangent = horizon(h, p.radius);
        const auto low = tangent - p.sunRadius;
        // First tabulate a collimated beam with extra samples near the limb.
        constexpr unsigned n = 1024;
        std::array<dvec3, n> beam{};
        for (unsigned j = 0; j < n; ++j)
            beam[j] = transmitted(p, h, tangent + (1 - tangent) * square(double(j) / (n - 1)));
        for (unsigned x = 0; x < W; ++x) {
            const auto mu = low + (1 - low) * square(double(x) / (W - 1));
            const auto spread = p.sunRadius * std::sqrt(std::max(0., 1 - mu * mu));
            const auto lo = spread > 0 ? std::max(-1., (tangent - mu) / spread) : -1.;
            if (lo >= 1.)
                continue;
            // Integrate the visible circular segment with exact strip weights.
            dvec3 sum(0.);
            constexpr int samples = 12;
            const auto area = [](double t) {
                return (std::asin(t) + t * std::sqrt(std::max(0., 1 - t * t))) / pi;
            };
            auto previous = area(lo);
            for (int j = 0; j < samples; ++j) {
                const auto t = lo + (1 - lo) * (j + .5) / samples;
                const auto d = std::clamp((mu + spread * t - tangent) / (1 - tangent), 0., 1.);
                const auto u = (n - 1) * std::sqrt(d);
                const auto i = std::min(unsigned(u), n - 2);
                const auto next = area(std::min(1., lo + (1 - lo) * (j + 1) / samples));
                sum += (next - previous) * (beam[i] + (u - i) * (beam[i + 1] - beam[i]));
                previous = next;
            }
            table.at(x, y) = glm::clamp(sum, dvec3(0), dvec3(1));
        }
    }
    return table;
}

// For one cosine at one altitude all azimuths traverse the same radial
// densities. Integrate each segment exactly for a constant source.
struct Segment {
    double col, shift, h, v;
    dvec3 gas, dust;
};
struct Path {
    double mu, weight;
    std::vector<Segment> steps;
    double groundCol{}, groundShift{};
    dvec3 ground{};
};
inline std::vector<Path> paths(const Profile& p, double h, unsigned count, unsigned radialSteps) {
    std::vector<Path> rays;
    const auto tangent = horizon(h, p.radius);
    for (const bool sky : {false, true})
        for (unsigned i = 0; i < count; ++i) {
            double width = sky ? 1 - tangent : 1 + tangent;
            double mu = tangent + (sky ? 1 : -1) * width * square((i + .5) / count);
            Path path{mu, width * (2 * i + 1) / (2 * count * count), {}};
            const auto length = sky ? top(p, h, mu) : bottom(p.radius, h, mu);
            auto trans = dvec3(1);
            for (unsigned j = 0; j < radialSteps; ++j) {
                const auto time = [&](double u) { return length * (u * u * (3 - 2 * u)); };
                const double a = time(double(j) / radialSteps), b = time(double(j + 1) / radialSteps);
                const auto d = .5 * (a + b);
                const auto height = altitude(h, p.radius, mu, d);
                const auto density = column(p, height);
                const auto extinction = depth(p, density);
                const auto e = glm::exp(-(b - a) * extinction);
                const auto integral = trans * (1. - e) / glm::max(extinction, dvec3(1.e-20));
                path.steps.push_back({(p.radius + h) / (p.radius + height), d / (p.radius + height), height,
                                      std::sqrt(height / p.height), integral * density.x * p.rayleigh,
                                      integral * density.y * p.aerosolExtinction * p.aerosolAlbedo});
                trans *= e;
            }
            if (!sky) {
                path.ground = trans * p.ground / pi;
                path.groundCol = (p.radius + h) / p.radius;
                path.groundShift = length / p.radius;
            }
            rays.push_back(std::move(path));
        }
    return rays;
}

struct Multiple {
    Table mean{MX, MY}, down{MX, 1};
};
// Scalar angular transport after the first event, retaining spatial
// variation at every subsequent bounce. Track the integral incident on
// the ground separately to avoid reflecting the mean sphere intensity.
inline Multiple scatter(const Profile& p, const Table& sun, unsigned orders, unsigned zenith,
                        unsigned azimuth, unsigned samples) {
    Multiple result, previous;
    std::vector<std::vector<Path>> slices;
    if (!orders)
        return result;
    for (unsigned y = 0; y < MY; ++y)
        slices.push_back(paths(p, p.height * square(double(y) / (MY - 1)), zenith, samples));
    std::vector<double> angles;
    for (unsigned j = 0; j < azimuth; ++j)
        angles.push_back(std::cos(pi * square((j + .5) / azimuth)));
    for (unsigned order = 0; order < orders; ++order) {
        Multiple next;
        for (unsigned y = 0; y < MY; ++y)
            for (unsigned x = 0; x < MX; ++x) {
                const auto mu = signedMu(x);
                dvec3 mean(0), down(0);
                for (const auto& ray : slices[y]) {
                    const auto transverse = std::sqrt(std::max(0., (1. - mu * mu) * (1. - ray.mu * ray.mu)));
                    dvec3 sum(0);
                    for (unsigned j = 0; j < azimuth; ++j) {
                        const auto cosTheta = mu * ray.mu + transverse * angles[j];
                        dvec3 light(0);
                        if (!order) {
                            const auto pr = phaseRay(cosTheta), pm = phaseMie(cosTheta, p.asymmetry);
                            for (const auto& s : ray.steps) {
                                const auto local = mu * s.col + cosTheta * s.shift;
                                light += sun.sample(solarU(p, s.h, local), s.v) * (s.gas * pr + s.dust * pm);
                            }
                        } else {
                            for (const auto& s : ray.steps) {
                                const auto local = mu * s.col + cosTheta * s.shift;
                                light += previous.mean.sample(multipleU(local), s.v) * (s.gas + s.dust);
                            }
                        }
                        if (ray.groundCol > 0) {
                            const auto local = mu * ray.groundCol + cosTheta * ray.groundShift;
                            const auto irradiation =
                                order ? previous.down.sample(multipleU(local), 0.)
                                      : sun.sample(solarU(p, 0., local), 0.) * std::max(0., local);
                            light += ray.ground * irradiation;
                        }
                        sum += light * ((2. * j + 1) / (azimuth * azimuth));
                    }
                    mean += sum * ray.weight;
                    if (!y && ray.mu > 0)
                        down += sum * (4 * pi * ray.weight * ray.mu);
                }
                next.mean.at(x, y) = mean;
                result.mean.at(x, y) += mean;
                if (!y) {
                    next.down.at(x, 0) = down;
                    result.down.at(x, 0) += down;
                }
            }
        previous = std::move(next);
    }
    return result;
}

// Resolve the last scattering event directionally. The incoming field is
// the collimated beam after one event plus the spatially varying isotropic
// higher orders. Evaluate both phase lobes over the full sphere, including
// the ground. Cache their density-weighted sum for solar elevation, height,
// relative azimuth and view elevation. Bias axes towards the aerosol layer,
// low sun, the horizon and the forward lobe.
inline constexpr unsigned ANGLE = 10, SUN = 48, ALT = 7, VIEW = 9;
static_assert(ANGLE * SUN <= W && ALT * VIEW == MY);
inline Table directional(const Profile& p, const Table& sun, const Multiple& diffuse) {
    constexpr unsigned zenith = 16, azimuth = 24, samples = 32;
    Table out(ANGLE * SUN, ALT * VIEW);
    struct Bin {
        const Path* path;
        double az, weight;
    };
    for (unsigned y = 0; y < ALT; ++y) {
        const auto h = p.height * square(square(double(y) / (ALT - 1)));
        auto rays = paths(p, h, zenith, samples);
        std::vector<Bin> bins;
        for (const auto& ray : rays)
            for (unsigned i = 0; i < azimuth; ++i)
                bins.push_back(
                    {&ray, pi * square((i + .5) / azimuth), ray.weight * (2. * i + 1) / (azimuth * azimuth)});
        const auto density = column(p, h);
        const auto gas = p.rayleigh * density.x;
        const double dust = p.aerosolExtinction * p.aerosolAlbedo * density.y;
        const auto weight = gas / glm::max(gas + dust, dvec3(1e-30));
        std::vector<dvec3> kernel(ANGLE * VIEW * bins.size());
        for (unsigned v = 0; v < VIEW; ++v) {
            const auto hv = 2. * v / (VIEW - 1) - 1.;
            const auto mv = hv * std::abs(hv);
            for (unsigned a = 0; a < ANGLE; ++a) {
                const auto angle = 2 * std::asin(square(double(a) / (ANGLE - 1)));
                auto* ptr = kernel.data() + (v * ANGLE + a) * bins.size();
                dvec3 normaliser(0);
                for (size_t j = 0; j < bins.size(); ++j) {
                    const auto& b = bins[j];
                    const double mr = b.path->mu;
                    const auto phase = [&](double phi) {
                        const auto c = mv * mr + std::sqrt((1. - mv * mv) * (1. - mr * mr)) * std::cos(phi);
                        return weight * phaseRay(c) + (1. - weight) * phaseMie(c, p.asymmetry);
                    };
                    ptr[j] = b.weight * (phase(angle + b.az) + phase(angle - b.az));
                    normaliser += ptr[j];
                }
                for (size_t j = 0; j < bins.size(); ++j)
                    ptr[j] /= normaliser;
            }
        }
        std::vector<dvec3> incoming(bins.size());
        for (unsigned x = 0; x < SUN; ++x) {
            const double u = 2. * x / (SUN - 1) - 1.;
            const double mu = u * std::abs(u);
            for (size_t j = 0; j < bins.size(); ++j) {
                const auto& ray = *bins[j].path;
                const auto c =
                    mu * ray.mu + std::sqrt((1. - mu * mu) * (1. - ray.mu * ray.mu)) * std::cos(bins[j].az);
                const auto pr = phaseRay(c), pm = phaseMie(c, p.asymmetry);
                dvec3 light(0);
                for (const auto& s : ray.steps) {
                    const auto local = mu * s.col + c * s.shift;
                    const auto direct = sun.sample(solarU(p, s.h, local), s.v);
                    const auto ambient = diffuse.mean.sample(multipleU(local), s.v);
                    light += direct * (s.gas * pr + s.dust * pm) + ambient * (s.gas + s.dust);
                }
                if (ray.groundCol > 0) {
                    const double local = mu * ray.groundCol + c * ray.groundShift;
                    light += ray.ground * (diffuse.down.sample(multipleU(local), 0.) +
                                           sun.sample(solarU(p, 0., local), 0.) * std::max(0., local));
                }
                incoming[j] = light;
            }
            for (unsigned v = 0; v < VIEW; ++v)
                for (unsigned a = 0; a < ANGLE; ++a) {
                    dvec3 sum(0.);
                    const auto* ptr = kernel.data() + (v * ANGLE + a) * bins.size();
                    for (size_t j = 0; j < bins.size(); ++j)
                        sum += ptr[j] * incoming[j];
                    out.at(a * SUN + x, v * ALT + y) = sum;
                }
        }
    }
    return out;
}
inline dvec4 load(const Atlas& a, unsigned x, unsigned y) {
    const auto index = 4 * (y * W + x);
    dvec4 v;
    for (unsigned i = 0; i < 4; ++i)
        v[i] = glm::unpackHalf1x16(a.rgba16f[index + i]);
    return v;
}
inline void put(Atlas& a, unsigned x, unsigned y, dvec4 v) {
    const auto index = 4 * (y * W + x);
    for (unsigned i = 0; i < 4; ++i)
        a.rgba16f[index + i] = glm::packHalf1x16(float(v[i]));
}
inline Profile decode(const Atlas& a) {
    const auto radii = load(a, 0, 0), gas = load(a, 1, 0), dust = load(a, 2, 0), ozone = load(a, 3, 0);
    const auto ground = load(a, 4, 0);
    return {.radius = radii.x * 1000 + radii.y,
            .height = radii.z * 1000,
            .molecularHeight = gas.w * 1000,
            .aerosolHeight = dust.w * 1000,
            .rayleigh = dvec3(gas) * 1.e-6,
            .aerosolExtinction = dust.x * 1.e-6,
            .aerosolAlbedo = dust.y,
            .asymmetry = dust.z,
            .absorption = dvec3(ozone) * 1.e-6,
            .ozoneCentre = ozone.w * 1000,
            .ozoneHalfWidth = radii.w * 1000,
            .ground = dvec3(ground),
            .sunRadius = ground.w};
}
} // namespace detail

// Row 0 holds the physical profile and diffuse ground response. Rows
// 1..192 hold solar transmission. The remaining rows encode multiple
// scattering. The sampler uses one base level with linear interpolation.
inline void validate(const Atlas& a) {
    using namespace detail;
    check(a.width == W && a.height == H && a.rgba16f.size() == 4 * W * H);
    validateProfile(decode(a));
    check(load(a, 5, 0) == dvec4(2, TRANS, MX, MY));
    for (unsigned y = 0; y < H; ++y)
        for (unsigned x = 0; x < W; ++x) {
            const auto i = 4 * (y * W + x);
            if (!y && x < 6)
                continue;
            const bool active = y ? (y <= TRANS || x < ANGLE * SUN) : (x >= 6 && x < 6 + MX);
            const auto maxWord = !active ? 0u : y && y <= TRANS ? 0x3c00u : 0x7bffu;
            check(a.rgba16f[i] <= maxWord && a.rgba16f[i + 1] <= maxWord && a.rgba16f[i + 2] <= maxWord &&
                  a.rgba16f[i + 3] == (active ? 0x3c00 : 0));
        }
}

// Recover the actual (quantised) profile after uploading a baked atlas.
// The header is small. A full payload validation belongs at the import boundary.
inline Profile profile(const Atlas& a) {
    detail::check(a.width == detail::W && a.height == detail::H &&
                  a.rgba16f.size() == 4 * detail::W * detail::H);
    const auto value = detail::decode(a);
    detail::validateProfile(value);
    return value;
}

// Offline only. Keep the prior atlas valid while rebuilding after a
// composition change. Solar angle and illuminance do not require a bake.
inline Atlas bake(const Profile& input = {}) {
    using namespace detail;
    validateProfile(input);
    Atlas a{W, H, std::vector<uint16_t>(4 * W * H)};
    const auto radius = glm::unpackHalf1x16(glm::packHalf1x16(float(input.radius * .001)));
    put(a, 0, 0,
        {radius, input.radius - double(radius) * 1000, input.height * .001, input.ozoneHalfWidth * .001});
    put(a, 1, 0, {input.rayleigh * 1.e6, input.molecularHeight * .001});
    put(a, 2, 0,
        {input.aerosolExtinction * 1.e6, input.aerosolAlbedo, input.asymmetry, input.aerosolHeight * .001});
    put(a, 3, 0, {input.absorption * 1.e6, input.ozoneCentre * .001});
    put(a, 4, 0, {input.ground, input.sunRadius});
    put(a, 5, 0, {2, TRANS, MX, MY});
    const auto p = decode(a);
    validateProfile(p);
    const auto sun = transmission(p);
    const auto diffuse = scatter(p, sun, 4, 8, 10, 20);
    for (unsigned y = 0; y < TRANS; ++y)
        for (unsigned x = 0; x < W; ++x)
            put(a, x, 1 + y, {sun.data[y * W + x], 1});
    const auto dir = directional(p, sun, diffuse);
    for (unsigned y = 0; y < dir.height; ++y)
        for (unsigned x = 0; x < dir.width; ++x)
            put(a, x, 1 + TRANS + y, {dir.data[y * dir.width + x], 1});
    for (unsigned x = 0; x < MX; ++x)
        put(a, 6 + x, 0, {diffuse.down.data[x], 1});
    validate(a);
    return a;
}
} // namespace raysynapse::render::atmosphere
