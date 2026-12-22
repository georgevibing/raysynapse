#include "sky.hpp"
#include <chrono>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string_view>

namespace {
using namespace engine::materials;
using glm::dvec3;
using glm::vec3;
constexpr double PI = std::numbers::pi;
void require(bool condition, const char* why) {
    if (!condition)
        throw std::runtime_error(why);
}
void rejects(auto f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Invalid environment accepted");
}
void limits() {
    std::array<vec3, 1> pixel{vec3(1)};
    rejects([&] { bakeEnvironment(0, 1, pixel); });
    rejects([&] { bakeEnvironment(65536, 65536, pixel); });
    rejects([&] { bakeEnvironment(1, 2, pixel); });
    rejects([&] { bakeEnvironment(1, 1, pixel, 31); });
    rejects([&] { bakeEnvironment(1, 1, pixel, 513); });
    rejects([&] { bakeEnvironment(1, 1, pixel, 32, 0); });
    rejects([&] { bakeEnvironment(1, 1, pixel, 32, 4097); });
    for (float x : {-1.f, 65505.f, INFINITY, NAN}) {
        pixel[0].b = x;
        rejects([&] { bakeEnvironment(1, 1, pixel); });
    }
    pixel[0] = {0, -0.f, 0};
    auto black = bakeEnvironment(1, 1, pixel, 32, 32);
    for (uint32_t t = 0; t < 11; t++)
        for (uint32_t y = 0; y < 32; y++)
            for (uint32_t x = 0; x < 32; x++) {
                auto i = ibl::channel(32, t, x, y);
                require(black.rgba16f[i] == 0 && black.rgba16f[i + 1] == 0 && black.rgba16f[i + 2] == 0,
                        "Nonzero radiance in the dark");
            }
    // Test storage limits separately from the cost of the maximum quality bake.
    for (uint32_t size : {32u, 64u, 128u, 256u, 512u}) {
        Environment valid{4 * size, 3 * size, std::vector<uint16_t>(48 * size * size, 0x3c00)};
        validateEnvironment(valid);
        valid.rgba16f.back() = 0;
        rejects([&] { validateEnvironment(valid); });
    }
    pixel[0] = {.125f, 128.f, 65504.f};
    auto p = bakeEnvironment(1, 1, pixel, 32, 64);
    require(p.rgba16f[0] == 0x3000 && p.rgba16f[1] == 0x5800 && p.rgba16f[2] == 0x7bff,
            "Incorrect HDR storage");
    auto bytes = encodeEnvironment(p);
    EnvironmentInfo info;
    auto copy = decodeEnvironment(bytes, "sky.rse2", &info);
    require(copy.width == 128 && copy.height == 96 && p.rgba16f == copy.rgba16f, "Round-trip mismatch");
    require(info.magic == "RSE2" && info.version == 2 && info.requiredFeatures == 0 &&
                info.toolRevision == kEnvironmentToolRevision,
            "Unexpected RSE2 metadata");

    // Verify legacy RSE1 (v1, 16-byte header) continues to decode cleanly.
    {
        std::vector<std::byte> rse1(16 + 2 * p.rgba16f.size());
        auto word = [&](size_t o, uint32_t v) {
            for (uint32_t i = 0; i < 4; i++)
                rse1[o + i] = std::byte((v >> (i * 8)) & 255);
        };
        word(0, 0x31455352);
        word(4, p.width);
        word(8, p.height);
        for (size_t i = 0; i < p.rgba16f.size(); i++) {
            rse1[16 + 2 * i] = std::byte(p.rgba16f[i] & 255);
            rse1[17 + 2 * i] = std::byte(p.rgba16f[i] >> 8);
        }
        word(12, ibl::checksum(std::span(rse1).subspan(16)));
        EnvironmentInfo v1Info;
        auto v1Copy = decodeEnvironment(rse1, "legacy.rse1", &v1Info);
        require(v1Info.magic == "RSE1" && v1Info.version == 1 && v1Copy.rgba16f == p.rgba16f,
                "Legacy RSE1 compatibility failed");
    }

    // Newer RSE3 version and unknown requiredFeatures must fail by name.
    {
        auto newer = bytes;
        newer[3] = std::byte{'3'};
        bool named = false;
        try {
            (void)decodeEnvironment(newer, "future.rse");
        } catch (const std::invalid_argument& e) {
            const std::string_view msg(e.what());
            named = msg.find("future.rse") != std::string_view::npos &&
                    msg.find("v3") != std::string_view::npos &&
                    msg.find("v1..v2") != std::string_view::npos &&
                    msg.find("bakeEnvironment") != std::string_view::npos;
        }
        require(named, "Newer RSE3 version must fail naming file, version, reader version and rebuild hint");

        auto feat = bytes;
        feat[8] = std::byte{1};
        bool featNamed = false;
        try {
            (void)decodeEnvironment(feat, "hdr.rse");
        } catch (const std::invalid_argument& e) {
            const std::string_view msg(e.what());
            featNamed = msg.find("hdr.rse") != std::string_view::npos &&
                        msg.find("0x00000001") != std::string_view::npos &&
                        msg.find("v1..v2") != std::string_view::npos &&
                        msg.find("bakeEnvironment") != std::string_view::npos;
        }
        require(featNamed, "Unknown RSE2 feature bits must fail by name");
        auto badFlags = bytes;
        badFlags[12] = std::byte{0xef};
        bool flagsNamed = false;
        try {
            (void)decodeEnvironment(badFlags, "flags.rse");
        } catch (const std::invalid_argument& e) {
            const std::string_view msg(e.what());
            flagsNamed = msg.find("flags.rse") != std::string_view::npos &&
                         msg.find("headerFlags") != std::string_view::npos &&
                         msg.find("0x000000ef") != std::string_view::npos;
        }
        require(flagsNamed, "Nonzero RSE2 headerFlags must fail by name");

        bool truncNamed = false;
        try {
            (void)decodeEnvironment(std::span(bytes).first(8), "broken.rse");
        } catch (const std::invalid_argument& e) {
            truncNamed = std::string_view(e.what()).find("broken.rse: ") == 0;
        }
        require(truncNamed, "Damaged RSE2 must prefix error with sourceName");
    }

    // Fuzz RSE2 with exhaustive truncation at every offset 0..size-1, all 8 bits of every header byte,
    // and deterministic payload bit flips (M6).
    for (size_t cut = 0; cut < bytes.size(); ++cut)
        rejects([&] { (void)decodeEnvironment(std::span(bytes).first(cut)); });
    const size_t headerEnd = 32 + kEnvironmentToolRevision.size();
    for (size_t i = 0; i < headerEnd; ++i) {
        for (int b = 0; b < 8; ++b) {
            auto fuzz = bytes;
            fuzz[i] ^= std::byte(1u << b);
            try {
                const auto decoded = decodeEnvironment(fuzz);
                require(decoded.width == p.width && decoded.height == p.height && decoded.rgba16f == p.rgba16f,
                        "Corrupted RSE2 header decoded with altered texels");
            } catch (const std::invalid_argument&) {
            }
        }
    }
    uint64_t rng = 0x5253453246555a5aULL;
    auto next = [&]() {
        rng ^= rng << 13;
        rng ^= rng >> 7;
        rng ^= rng << 17;
        return rng;
    };
    for (int trial = 0; trial < 500; ++trial) {
        auto fuzz = bytes;
        const size_t pos = static_cast<size_t>(next() % fuzz.size());
        fuzz[pos] ^= std::byte(1u << (next() % 8));
        try {
            const auto decoded = decodeEnvironment(fuzz);
            require(decoded.width == p.width && decoded.height == p.height && decoded.rgba16f == p.rgba16f,
                    "Corrupted RSE2 payload decoded with altered texels");
        } catch (const std::invalid_argument&) {
        }
    }

    for (size_t offset : std::array<size_t, 7>{0, 4, 8, 16, 20, 24, bytes.size() - 1}) {
        bytes[offset] ^= std::byte{1};
        rejects([&] { decodeEnvironment(bytes); });
        bytes[offset] ^= std::byte{1};
    }
    bytes.push_back(std::byte{0});
    rejects([&] { decodeEnvironment(bytes); });
    bytes.resize(8);
    rejects([&] { decodeEnvironment(bytes); });
    for (uint16_t h : std::array<uint16_t, 4>{0xfc00, 0x7fff, 0x7c00, 0x8001}) {
        copy.rgba16f[4 * 129] = h;
        rejects([&] { validateEnvironment(copy); });
    }
    copy = p;
    copy.rgba16f[1] ^= 1;
    rejects([&] { validateEnvironment(copy); });
    copy = p;
    copy.rgba16f[4 * (128 * 65 + 97)] = 0x4200;
    rejects([&] { validateEnvironment(copy); });
    copy = p;
    copy.width = UINT32_MAX;
    rejects([&] { validateEnvironment(copy); });
    p.rgba16f.pop_back();
    rejects([&] { encodeEnvironment(p); });
}

// Independent construction via the projected disk, integrated in double
// precision. This supplies both directional energy and strip references.
struct Reflection {
    dvec3 direction;
    double weight, fresnel;
};
std::vector<Reflection> reference(double nv, double ax, double ay, uint32_t count) {
    const dvec3 v(std::sqrt(1 - nv * nv), 0, nv);
    const dvec3 scale(ax, ay, 1);
    const dvec3 eye = glm::normalize(v * scale);
    double vo = glm::length(v * scale);
    std::vector<Reflection> result;
    result.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        double r = std::sqrt((i + .5) / count);
        double x = r * std::sin(2.399963229728653 * i);
        double y = r * std::cos(2.399963229728653 * i);
        double t = (1 + eye.z) / 2;
        y = y * t + (1 - t) * std::sqrt(1 - x * x);
        double h = std::sqrt(std::max(0., 1 - x * x - y * y));
        dvec3 m = glm::normalize(dvec3(eye.x * h - eye.z * y, x, eye.z * h + eye.x * y) * scale);
        double vh = glm::dot(v, m);
        dvec3 l = 2 * vh * m - v;
        if (l.z <= 0)
            continue;
        double weight = l.z * (nv + vo) / (l.z * vo + nv * glm::length(l * scale));
        result.push_back({l, weight / count, std::pow(1 - vh, 5)});
    }
    return result;
}
vec3 unpack(const uint16_t* v) {
    auto rg = glm::unpackHalf2x16(v[0] | (uint32_t(v[1]) << 16));
    return {rg, glm::unpackHalf2x16(v[2]).x};
}
vec3 read(const Environment& p, uint32_t tile, double x, double y) {
    uint32_t size = p.width / 4;
    uint32_t i = uint32_t(x), j = uint32_t(y);
    auto at = [&](uint32_t u, uint32_t v) {
        return unpack(p.rgba16f.data() + 4 * ((tile / 4 * size + v) * p.width + tile % 4 * size + u));
    };
    return glm::mix(glm::mix(at(i, j), at(i + 1, j), float(x - i)),
                    glm::mix(at(i, j + 1), at(i + 1, j + 1), float(x - i)), float(y - j));
}
void directional(const Environment& p) {
    double worst = 0, convergence = 0;
    for (double rough : {.1, .4, .8, 1.})
        for (double nv : {.05, .25, .5, 1.}) {
            auto integrate = [&](uint32_t count) {
                glm::dvec2 sum(0);
                for (auto& q : reference(nv, rough * rough, rough * rough, count))
                    sum += glm::dvec2(1, q.fresnel) * q.weight;
                return sum;
            };
            auto high = integrate(32768), low = integrate(16384);
            double scale = p.width / 4 - 3;
            vec3 pair = read(p, 11, 1 + scale * std::sqrt(nv), 1 + scale * rough);
            convergence = std::max({convergence, std::abs(high.x - low.x), std::abs(high.y - low.y)});
            worst = std::max({worst, std::abs(high.x - pair.x), std::abs(high.y - pair.y)});
            if (rough == 1 && nv == 1)
                require(std::abs(high.x - (1 - std::log(2.))) < .0001, "Incorrect rough conductor reference");
        }
    std::cout << "Directional table max error " << worst << " reference variation " << convergence << '\n';
    require(convergence < .003 && worst < .015, "Directional lookup outside error budget");
}
std::vector<vec3> chart(uint32_t width, uint32_t height, auto colour) {
    std::vector<vec3> image;
    for (uint32_t y = 0; y < height; y++)
        for (uint32_t x = 0; x < width; x++) {
            double phi = 2 * PI * ((x + .5) / width - .5), theta = PI * (y + .5) / height;
            image.emplace_back(colour(
                dvec3(std::cos(phi) * std::sin(theta), std::cos(theta), std::sin(phi) * std::sin(theta))));
        }
    return image;
}
void gradient() {
    auto source = chart(95, 47, [](dvec3 d) { return dvec3(1) + .5 * d; });
    auto p = bakeEnvironment(95, 47, source, 64, 256);
    double worst = 0;
    auto maximum = [](dvec3 v) { return std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)}); };
    for (uint32_t t = 0; t < 11; t++) {
        for (double q = 0; q < 62; q += .25) {
            for (double edge : {.5, 62.5}) {
                require(maximum(read(p, t, q + .5, edge) - read(p, t, 62.5 - q, edge)) < 1e-6,
                        "Horizontal edge mismatch");
                require(maximum(read(p, t, edge, q + .5) - read(p, t, edge, 62.5 - q)) < 1e-6,
                        "Vertical edge mismatch");
            }
        }
        if (t != 0 && t != 10)
            continue;
        for (auto d : chart(29, 13, [](dvec3 v) { return v; })) {
            vec3 oct = d / (std::abs(d.x) + std::abs(d.y) + std::abs(d.z));
            double x = oct.y < 0 ? std::copysign(1 - std::abs(oct.z), oct.x) : oct.x;
            double y = oct.y < 0 ? std::copysign(1 - std::abs(oct.x), oct.z) : oct.z;
            auto sample = read(p, t, 31.5 + 31 * x, 31.5 + 31 * y);
            // Lambertian cosine convolution scales the linear term by 2/3.
            auto expected = dvec3(1) + dvec3(d) * (t == 0 ? .5 : 1. / 3);
            worst = std::max(worst, maximum(expected - dvec3(sample)));
        }
    }
    std::cout << "Gradient max error " << worst << '\n';
    require(worst < .02, "Gradient orientation or irradiance mismatch");
}

#ifdef MATERIAL_ENVIRONMENT_PROBE
// Optional CPU Slang probe. A software linear sampler reads the actual
// generated half-float atlas. The shading logic is the production shader.
struct Probe {
    std::vector<Vector<float, 4>> pixels;
    uint32_t size;
    explicit Probe(const Environment& p) : size(p.width / 4) {
        pixels.reserve(p.width * p.height);
        for (size_t i = 0; i < p.rgba16f.size(); i += 4) {
            vec3 c = unpack(p.rgba16f.data() + i);
            pixels.push_back({c.x, c.y, c.z, 1});
        }
    }
    vec3 evaluate(dvec3 n, dvec3 v, dvec3 tangent, double stretch, double rough, float metal = 1,
                  float coat = 0, vec3 pigment = vec3(1)) {
        auto vector = [](dvec3 d, float w) {
            return Vector<float, 4>{float(d.x), float(d.y), float(d.z), w};
        };
        Query_0 q{vector(n, float(size)),          vector(v, 0),
                  vector(tangent, float(stretch)), vector(pigment, 1),
                  {float(rough), metal, 1, coat},  {}};
        GlobalParams_0 inputs{{&q, 1}, {pixels.data(), pixels.size()}};
        ComputeVaryingInput dispatch{{0, 0, 0}, {1, 1, 1}};
        probeCS(&dispatch, nullptr, &inputs);
        auto c = q.result_0;
        require(c.w == 1 && std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z),
                "Bad probe result");
        return {c.x, c.y, c.z};
    }
};

void furnace(const Environment& white) {
    Probe probe(white);
    float worst = 0, lo = 1, hi = 0;
    uint32_t count = 0;
    for (double nv : {0., .001, .05, .25, .5, .75, .9, .99, 1.})
        for (int r = 0; r <= 24; r++)
            for (float metal : {0.f, 1.f})
                for (float coat : {0.f, .7f, 1.f})
                    for (double brush : {0., 1., 1.2, 2., 3.16})
                        for (dvec3 axis : {dvec3(1, 0, 0), dvec3(0, 0, 1)}) {
                            dvec3 n(0, 1, 0), v(std::sqrt(1 - nv * nv), nv, 0);
                            auto f = probe.evaluate(n, v, axis, brush, r / 24., metal, coat);
                            auto a = probe.evaluate(n, v, axis, brush, r / 24., float(count % 101) / 100,
                                                    coat, {.03f, .5f, .97f});
                            for (int i = 0; i < 3; i++) {
                                worst = std::max(worst, std::abs(f[i] - 1));
                                lo = std::min(lo, a[i]);
                                hi = std::max(hi, a[i]);
                            }
                            count++;
                        }
    std::cout << "Furnace " << count << " white max error " << worst << " absorbent range " << lo << " to "
              << hi << '\n';
    require(worst < .002f && lo >= 0 && hi <= 1.002f, "Furnace fails");
}

constexpr size_t TICKS = 241;
using Curve = std::array<double, TICKS>;
double strip(dvec3 d) {
    return .025 + 8 * std::exp(-.5 * d.x * d.x / (.09 * .09)) * std::pow(std::max(d.y, 0.), 2);
}
double angle(size_t j) {
    return -1.48 + 2 * 1.48 * double(j) / (TICKS - 1);
}
Curve integrate(const std::vector<Reflection>& points, const Curve& diffuse = {}) {
    Curve values{};
    for (size_t j = 0; j < TICKS; j++) {
        double c = std::cos(angle(j)), s = std::sin(angle(j)), energy = 0;
        for (auto& q : points) {
            auto d = q.direction;
            values[j] += q.weight * strip({d.x * c + d.z * s, d.z * c - d.x * s, d.y});
            energy += q.weight;
        }
        values[j] += (1 - energy) * diffuse[j];
    }
    return values;
}
struct StripReference {
    uint32_t samples;
    Curve broad;
    explicit StripReference(uint32_t count) : samples(count) {
        std::vector<Reflection> points;
        for (uint32_t i = 0; i < count; i++) {
            double r = std::sqrt((i + .5) / count), azimuth = 2.399963229728653 * i;
            points.push_back(
                {{r * std::sin(azimuth), r * std::cos(azimuth), std::sqrt(1 - r * r)}, 1. / count, 0});
        }
        broad = integrate(points);
    }
    Curve response(double nv, double rough, double stretch, bool rotate) const {
        double ax = rough * rough * stretch, ay = rough * rough / stretch;
        if (rotate)
            std::swap(ax, ay);
        return integrate(reference(nv, ax, ay, samples), broad);
    }
};
size_t width(const Curve& curve) {
    auto range = std::minmax_element(curve.begin(), curve.end());
    return size_t(std::count_if(curve.begin(), curve.end(),
                                [&](double v) { return v > .5 * (*range.first + *range.second); }));
}
void strips() {
    auto source = chart(512, 256, [](dvec3 d) { return vec3(float(strip(d))); });
    auto start = std::chrono::steady_clock::now();
    Environment atlas = bakeEnvironment(512, 256, source);
    auto baked = std::chrono::steady_clock::now();
    auto bytes = encodeEnvironment(atlas);
    auto encoded = std::chrono::steady_clock::now();
    Environment copy = decodeEnvironment(bytes);
    auto end = std::chrono::steady_clock::now();
    auto ms = [](auto t) { return std::chrono::duration<double, std::milli>(t).count(); };
    std::cout << "Bake " << ms(baked - start) << " ms encode " << ms(encoded - baked) << " ms reload "
              << ms(end - encoded) << " ms\n";
    Probe probe(copy);
    StripReference fine(32768), coarse(16384);
    double sum = 0, isotropic = 0, convergence = 0;
    struct Errors {
        double sum = 0, isotropic = 0;
        uint32_t count = 0;
    };
    constexpr std::array views{1., .5, .1};
    std::array<Errors, views.size()> errors;
    uint32_t count = 0;
    for (double rough : {.1, .4, .8})
        for (double nv : views)
            for (double stretch : {1., 1.75, 2.4}) {
                size_t first = 0, refFirst = 0;
                for (bool rotate : {false, true}) {
                    Curve f = fine.response(nv, rough, stretch, rotate),
                          g = coarse.response(nv, rough, stretch, rotate), data{};
                    for (size_t j = 0; j < TICKS; j++) {
                        double c = std::cos(angle(j)), s = std::sin(angle(j));
                        dvec3 n(s, c, 0), t(c, -s, 0), v = nv * n + std::sqrt(1 - nv * nv) * t;
                        dvec3 axis = rotate ? dvec3(0, 0, 1) : t;
                        auto a = probe.evaluate(n, v, axis, stretch == 1 ? 0 : stretch, rough);
                        auto b = probe.evaluate(n, v, axis, 0, rough);
                        data[j] = a.x;
                        convergence = std::max(convergence, std::abs(f[j] - g[j]));
                        double error = (a.x - f[j]) * (a.x - f[j]), control = (b.x - f[j]) * (b.x - f[j]);
                        sum += error;
                        isotropic += control;
                        if (stretch > 1) {
                            auto& e = errors[std::find(views.begin(), views.end(), nv) - views.begin()];
                            e.sum += error;
                            e.isotropic += control;
                            e.count++;
                        }
                        count++;
                    }
                    if (!rotate) {
                        first = width(data);
                        refFirst = width(f);
                    } else if (nv == 1 && stretch > 1) {
                        std::cout << "Brush " << rough << " x" << stretch << " widths " << first << '/'
                                  << width(data) << " reference " << refFirst << '/' << width(f) << '\n';
                        require(first > width(data) && refFirst > width(f), "Lost anisotropy");
                    }
                }
            }
    for (size_t i = 0; i < errors.size(); i++) {
        const auto& e = errors[i];
        std::cout << "Brush view " << views[i] << " RMS " << std::sqrt(e.sum / e.count) << " vs "
                  << std::sqrt(e.isotropic / e.count) << '\n';
    }
    double rms = std::sqrt(sum / count), old = std::sqrt(isotropic / count);
    std::cout << "Strip " << count << " max reference difference " << convergence << " RMS " << rms << " vs "
              << old << '\n';
    require(convergence < .003 && rms + convergence < old, "No conclusive strip improvement");
}

#endif

// A sky picture, its turn and the .hdr reader.
void skyPictures() {
    const auto refused = [](auto&& call, std::string_view expected) {
        try {
            call();
        } catch (const std::exception& e) {
            if (std::string_view(e.what()).find(expected) != std::string_view::npos)
                return;
            throw std::runtime_error("Expected '" + std::string(expected) + "' in: " + e.what());
        }
        throw std::runtime_error("Expected a refusal: " + std::string(expected));
    };
    Panorama p{8, 4, {}};
    for (int i = 0; i < 32; ++i)
        p.pixels.push_back(vec3(float(i % 8) + 1, i / 8 == 0 ? 0.f : .25f, 2));
    const auto sky = makeSkyPicture(p);
    validateSkyPicture(sky);
    require(sky.levels == 4 && sky.rgb9e5.size() == 32 + 8 + 2 + 1, "A sky picture has every level");
    require(glm::length(glm::unpackF3x9_E1x5(sky.rgb9e5[3]) - vec3(4, 0, 2)) < .02f, "Texels keep their colour");
    // The top row covers (1 - cos 45) / 2 of the sphere. The brightest channel sets the steps, 1/64 here.
    const auto mean = glm::unpackF3x9_E1x5(sky.rgb9e5.back());
    require(std::abs(mean.x - 4.5f) < .02f && std::abs(mean.y - .25f * (1 - .1464466f)) < .009f, "The last level is the mean of the sphere");
    turnPanorama(p, PI / 2);
    require(p.pixels[2].x == 1 && p.pixels[0].x == 7 && p.pixels[10].x == 1, "A quarter turn moves two of eight columns");
    turnPanorama(p, -PI / 2);
    require(p.pixels[0].x == 1, "And back");
    const std::vector<vec3> bad(32, vec3(-1));
    refused([&] { (void)makeSkyPicture(8, 4, bad); }, "zero or more");
    refused([&] { (void)makeSkyPicture(8, 5, p.pixels); }, "one colour for each");
    refused([&] { (void)makeSkyPicture(16384, 4, {}); }, "Make this one smaller");
    auto broken = sky;
    broken.levels = 1;
    refused([&] { validateSkyPicture(broken); }, "all its levels");

    const auto bytes = [](std::string_view text) {
        const auto view = std::as_bytes(std::span(text));
        return std::vector<std::byte>(view.begin(), view.end());
    };
    // One row of a run and a literal, one plain row. (128, 64, 32, 129) is (1, .5, .25).
    std::string file = "#?RADIANCE\n# a comment\nEXPOSURE=2\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 8\n";
    file += std::string("\2\2\0\10", 4);
    for (const char c : {char(128), char(64), char(32), char(129)}) {
        file += char(128 + 5);
        file += c;
        file += char(3);
        file += std::string(3, c);
    }
    for (int i = 0; i < 8; ++i)
        file += std::string("\200\100\40\202", 4);
    const auto read = readRadianceHdr(bytes(file), "dusk.hdr");
    require(read.width == 8 && read.height == 2 && read.pixels[0] == vec3(.5f, .25f, .125f) && read.pixels[7] == read.pixels[0] &&
                read.pixels[8] == vec3(1, .5f, .25f), "A Radiance file reads with its exposure taken out");
    refused([&] { (void)readRadianceHdr(bytes(file.substr(0, file.size() - 1)), "dusk.hdr"); }, "dusk.hdr: the file ends early");
    refused([&] { (void)loadRadianceHdr("no-such-folder/dusk.hdr"); }, "dusk.hdr: the file cannot be opened");
    refused([&] { (void)readRadianceHdr(bytes("GIF89a\n"), "dusk.hdr"); }, "not a Radiance file");
    auto xyz = file;
    xyz.replace(xyz.find("rgbe"), 4, "xyze");
    refused([&] { (void)readRadianceHdr(bytes(xyz)); }, "32-bit_rle_xyze");
    auto flipped = file;
    flipped.replace(flipped.find("-Y"), 2, "+Y");
    refused([&] { (void)readRadianceHdr(bytes(flipped)); }, "+Y 2 +X 8");
    auto torn = file;
    torn[torn.find("\n-Y") + 15] = char(127); // The first run is a literal longer than the row.
    refused([&] { (void)readRadianceHdr(bytes(torn)); }, "row 0 is damaged");
    for (std::size_t cut = 0; cut < file.size(); ++cut) // No prefix reads past the end.
        refused([&] { (void)readRadianceHdr(bytes(file.substr(0, cut)), "cut.hdr"); }, "cut.hdr");
}
} // namespace
int main() {
    try {
        limits();
        gradient();
        skyPictures();
        auto white = bakeEnvironment(1, 1, std::array{vec3(1)});
        require(white.rgba16f.size() * sizeof(uint16_t) == 1572864, "Unexpected atlas size");
        directional(white);
#ifdef MATERIAL_ENVIRONMENT_PROBE
        furnace(white);
        strips();
#endif
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
