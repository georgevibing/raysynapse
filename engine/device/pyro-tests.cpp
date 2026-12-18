// Execute Slang's CPU translation of the actual four kernels. Generate
// pyro-cpu.hpp under out/ as documented in docs/pyro.md.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>
#include "pyro-cpu.hpp"

namespace {
using Cell = Vector<float, 4>;
using Pressure = Vector<float, 2>;
static_assert(sizeof(PyroParams_0) == 160 && sizeof(Cell) == 16 && sizeof(Pressure) == 8);

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

struct Stats {
    double heat{}, smoke{}, burn{}, drift{}, raw{}, residual{};
    float tip{}, peak{}, peakSmoke{};
    unsigned walls{};
};

struct Solver {
    unsigned n, count;
    PyroParams_0 params;
    std::vector<Cell> v[2], f[2];
    std::vector<Pressure> p[2];

    explicit Solver(unsigned width)
        : n(width), count(n * n * n * 2), params{{float(n), float(2 * n), float(n), .8f / n},
                                                 {-.4f, .2f, -.4f, 1.f / 60.f},
                                                 {0, 1, 0, 42},
                                                 {-.210f, .307f, .107f, .047f},
                                                 {.228f, .307f, .071f, .047f},
                                                 {-.225f, .309f, -.119f, .049f},
                                                 {.189f, .309f, -.072f, .049f},
                                                 {-.145f, .393f, -.179f, .036f},
                                                 {.121f, .389f, .183f, .036f},
                                                 {1, 1, 1, 1}} {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        for (int i = 0; i != 2; ++i) {
            v[i].assign(count, Cell{nan, nan, nan, nan});
            f[i] = v[i];
            p[i].assign(count, Pressure{nan, nan});
        }
    }

    void submit(ComputeFunc pass, unsigned field, unsigned pressure) {
        GlobalParams_0 map{&params,
                           {v[field].data(), count},
                           {f[field].data(), count},
                           {v[1 - field].data(), count},
                           {f[1 - field].data(), count},
                           {p[pressure].data(), count},
                           {p[1 - pressure].data(), count}};
        const int slices = int((n + 3) / 4);
#ifdef _OPENMP
#pragma omp parallel for num_threads(6) schedule(static)
#endif
        for (int slice = 0; slice < slices; ++slice) {
            unsigned z = unsigned(slice);
            ComputeVaryingInput groups{{0, 0, z}, {(n + 7) / 8, (2 * n + 3) / 4, z + 1}};
            pass(&groups, nullptr, &map);
        }
    }

    void tick(unsigned frame, float fuel, float wind, unsigned sweeps = 8) {
        params.control_0 = {frame / 60.f, fuel, wind, params.control_0.w};
        submit(advectMain, 0, 1);
        submit(divergenceMain, 1, 1);
        for (unsigned i = 0; i < sweeps; ++i)
            submit(pressureMain, 1, i % 2);
        submit(projectMain, 1, sweeps % 2);
    }

    Stats inspect() const {
        Stats total;
        const unsigned dz = n * n * 2;
        for (unsigned i = 0; i < count; ++i) {
            const auto c = f[0][i], u = v[0][i];
            require(c.x >= 0 && c.x <= 1 && c.y >= 0 && c.y <= 1.3f && c.z >= 0 && c.z <= 1 && c.w >= 0 &&
                        c.w <= 1.25f,
                    "Scalar escaped its physical range");
            require(u.x * u.x + u.y * u.y + u.z * u.z <= 16.001f && std::abs(u.w) <= 1.0001f,
                    "Invalid velocity or tracer");
            require(std::isfinite(p[0][i].x) && std::isfinite(p[0][i].y), "Invalid pressure");
            unsigned x = i % n, y = (i / n) % (2 * n), z = i / dz;
            if (v[1][i].w == -2.f) {
                ++total.walls;
                require(c.x + c.y + c.z + c.w == 0 && u.x == 0 && u.y == 0 && u.z == 0, "Gas inside wood");
                require((!x || v[0][i - 1].x == 0) && (!y || v[0][i - n].y == 0) &&
                            (!z || v[0][i - dz].z == 0),
                        "Nonzero flux into wood");
                continue;
            }
            float t = std::clamp((c.y - .14f) / .58f, 0.f, 1.f);
            float expansion = params.grid_0.w * 5.2f * c.x * t * t * (3.f - 2.f * t);
            double residual = u.x + u.y + u.z - (x ? v[0][i - 1].x : params.control_0.z) -
                              (y ? v[0][i - n].y : 0) - (z ? v[0][i - dz].z : 0) - expansion;
            total.residual += residual * residual;
            total.raw += p[0][i].y * p[0][i].y;
            total.heat += c.y;
            total.smoke += c.z;
            total.burn += c.w;
            total.drift += u.x * c.z;
            total.peak = std::max(total.peak, c.y);
            total.peakSmoke = std::max(total.peakSmoke, c.z);
            if (c.y > .38f && c.w > .05f)
                total.tip = std::max(total.tip, params.origin_0.y + (float(y) + .5f) * params.grid_0.w);
        }
        require(total.walls > 0, "Empty obstacle mask");
        if (total.residual > 1.001 * total.raw + 1.e-7) {
            std::cerr << "Divergence at tick " << std::lround(60 * params.control_0.x) << " input squared "
                      << total.raw << " projected squared " << total.residual << '\n';
            throw std::runtime_error("Projection increased divergence");
        }
        return total;
    }
};

void resetAndTransport() {
    // Prime the guard lanes, then restart without clearing any resources.
    Solver s(23);
    s.params.options_0.x = 7;
    s.tick(1, 1, .2f);
    s.inspect();
    const auto first = s.f[0], velocity = s.v[0];
    const auto pressure = s.p[0];
    s.params.options_0.x = 0;
    s.tick(2, 1, .2f);
    s.params.options_0.x = 7;
    s.tick(1, 1, .2f);
    require(std::memcmp(first.data(), s.f[0].data(), first.size() * sizeof(Cell)) == 0,
            "Nonrepeatable reset");
    require(std::memcmp(velocity.data(), s.v[0].data(), velocity.size() * sizeof(Cell)) == 0,
            "Residual velocity");
    require(std::memcmp(pressure.data(), s.p[0].data(), pressure.size() * sizeof(Pressure)) == 0,
            "Residual pressure");
    s.params.control_0.w += 1.f;
    s.tick(1, 1, .2f);
    require(std::memcmp(first.data(), s.f[0].data(), first.size() * sizeof(Cell)) != 0, "Seed had no effect");
    s.tick(1, 0, 0);
    auto blank = s.inspect();
    require(blank.heat + blank.burn + blank.smoke == 0, "Unlit restart retained old fields");

    // Translate a smooth quadratic scalar by exactly a quarter cell. At
    // this interior point the correction must remove interpolation bias.
    unsigned i = 11 + 23 * (27 + 46 * 11);
    for (unsigned j = 0; j < s.count; ++j) {
        float x = float(j % 23) / 23.f;
        s.f[0][j].z = x * x;
    }
    s.v[0][i].x = .25f * s.params.grid_0.w / s.params.origin_0.w;
    s.params.control_0.x = 1.f;
    s.params.options_0.x = 0;
    s.submit(advectMain, 0, 1);
    float linear = s.f[1][i].z;
    s.params.options_0.x = 1;
    s.submit(advectMain, 0, 1);
    float exact = (10.75f / 23.f) * (10.75f / 23.f) * std::exp(-.89f / 60.f);
    require(std::abs(s.f[1][i].z - exact) < 1.e-6f && linear - exact > .0001f, "Quadratic transport control");
}

void burn(unsigned width, unsigned mode) {
    Solver s(width);
    s.params.options_0.x = float(mode);
    std::cout << "width=" << width << " mode=" << mode << '\n';
    double raw = 0., residual = 0.;
    for (unsigned frame = 1; frame <= 180; ++frame) {
        float wind = frame <= 60 ? 0.f : frame <= 90 ? .8f : frame <= 120 ? -.8f : 0.f;
        s.tick(frame, frame <= 120 ? 1.f : 0.f, wind);
        Stats value = s.inspect();
        raw += value.raw;
        residual += value.residual;
        if (frame % 15 == 0)
            std::cout << frame << " peak=" << value.peak << " tip=" << value.tip
                      << " soot=" << value.peakSmoke
                      << " drift=" << value.drift / std::max(value.smoke, 1.e-9)
                      << " residual=" << std::sqrt(value.residual / std::max(value.raw, 1.e-9)) << '\n';
        if (frame == 60)
            require(value.peak > .7 && value.tip > .45 && value.smoke > 0., "Ignition and rise");
        if (frame == 90 || frame == 120)
            require(value.drift * wind > .1 * value.smoke, "Smoke did not follow reversed wind");
        if (frame == 180)
            require(value.peak < .18 && value.peakSmoke > .001, "Smoke must outlive the flame");
    }
    std::cout << "Overall RMS ratio " << std::sqrt(residual / raw) << std::endl;
}
} // namespace

int main(int argc, char** argv) try {
    resetAndTransport();
    bool full = argc == 2 && std::string_view(argv[1]) == "--full";
    require(argc == 1 || full, "Usage: pyro-tests [--full]");
    for (unsigned mode = 0; mode < 8; ++mode)
        burn(full ? 64 : 32, mode);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
