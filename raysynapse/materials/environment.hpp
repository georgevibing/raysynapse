#pragma once
#include "../assets/tool-revision.hpp"
#include <glm/glm.hpp>
#include <glm/packing.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace raysynapse::materials {
// RSE1 / RSE2. One linear RGBA16F texture with 4 x 3 square tiles, no hardware mips.
// 0..9 hold GGX radiance, 10 irradiance / pi, 11 a directional response table.
// Each square includes a one-texel seam margin on every side.
inline constexpr std::string_view kEnvironmentToolRevision = assets::kToolRevision;
inline constexpr uint32_t kMinEnvironmentVersion = 1;
inline constexpr uint32_t kMaxEnvironmentVersion = 2;

namespace EnvironmentFeature {
inline constexpr uint32_t none = 0;
inline constexpr uint32_t knownMask = 0;
} // namespace EnvironmentFeature

struct EnvironmentInfo {
    std::string magic;
    uint32_t version = 0;
    uint32_t requiredFeatures = 0;
    uint32_t headerFlags = 0;
    std::string toolRevision;
};

struct Environment {
    uint32_t width{}, height{};
    std::vector<uint16_t> rgba16f;
};

namespace ibl {
constexpr float PI = std::numbers::pi_v<float>;
inline void check(bool valid) {
    if (!valid)
        throw std::invalid_argument("Invalid environment light");
}
inline void checkSize(uint32_t size) {
    check(size >= 32 && size <= 512 && std::has_single_bit(size));
}
inline size_t channel(uint32_t s, uint32_t tile, uint32_t x, uint32_t y) {
    return 4 * ((tile / 4 * s + y) * (4 * s) + tile % 4 * s + x);
}
// For an octahedral map, crossing one side reverses the coordinate along
// that side. At a corner cross both sides. The integral table clamps.
inline size_t margin(uint32_t s, uint32_t tile, uint32_t x, uint32_t y) {
    uint32_t end = s - 1;
    uint32_t i = std::clamp(x, 1u, end - 1), j = std::clamp(y, 1u, end - 1);
    if (tile < 11) {
        if (!x || x == end)
            j = end - j;
        if (!y || y == end)
            i = end - i;
    }
    return channel(s, tile, i, j);
}
inline uint32_t tileSize(uint32_t w, uint32_t h) {
    uint32_t s = w / 4;
    checkSize(s);
    check(w == 4 * s && h == 3 * s);
    return s;
}
inline uint32_t checksum(std::span<const std::byte> bytes) {
    static constexpr auto table = [] {
        std::array<uint32_t, 256> entries{};
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int bit = 0; bit < 8; bit++)
                c = (c >> 1) ^ (c & 1 ? 0xedb88320u : 0);
            entries[i] = c;
        }
        return entries;
    }();
    uint32_t c = 0xffffffff;
    for (std::byte b : bytes)
        c = (c >> 8) ^ table[(c ^ std::to_integer<uint8_t>(b)) & 255];
    return ~c;
}
} // namespace ibl

// Call once before staging caller-provided data. All four channels, including
// margins and integral lookup entries, participate in validation.
inline void validateEnvironment(const Environment& p) {
    uint32_t s = ibl::tileSize(p.width, p.height);
    ibl::check(p.rgba16f.size() == 4 * p.width * p.height);
    const auto* data = p.rgba16f.data();
    for (uint32_t t = 0; t < 12; t++)
        for (uint32_t y = 0; y < s; y++)
            for (uint32_t x = 0; x < s; x++) {
                const auto* v = data + ibl::channel(s, t, x, y);
                // Positive IEEE half words compare in the same order as their values.
                ibl::check(v[0] < 0x7c00 && v[1] < 0x7c00 && v[2] < 0x7c00 && v[3] == 0x3c00);
                if (t == 11)
                    ibl::check(v[0] >= 0x3400 && v[0] <= 0x3c00 && v[1] <= v[0] && v[2] <= 0x3c00);
                if (x == 0 || y == 0 || x == s - 1 || y == s - 1)
                    ibl::check(std::equal(v, v + 4, data + ibl::margin(s, t, x, y)));
            }
}

// Offline packet. RSE2 stores a 32-byte little-endian header plus UTF-8 toolRevision:
//   magic ("RSE2"), version (2), requiredFeatures, headerFlags, width, height, payload CRC-32,
//   toolRevisionLength, toolRevision[len], followed by linear RGBA16F texels.
// decodeEnvironment accepts both RSE1 (v1, 16-byte header) and RSE2 (v2).
inline std::vector<std::byte> encodeEnvironment(const Environment& p,
                                                std::string_view toolRevision = kEnvironmentToolRevision) {
    validateEnvironment(p);
    ibl::check(toolRevision.size() <= 128 && toolRevision.find('\0') == std::string_view::npos);
    const size_t headerBytes = 32 + toolRevision.size();
    std::vector<std::byte> bytes(headerBytes + 2 * p.rgba16f.size());
    auto word = [&](size_t o, uint32_t v) {
        for (uint32_t i = 0; i < 4; i++)
            bytes[o + i] = std::byte((v >> (i * 8)) & 255);
    };
    word(0, 0x32455352); // "RSE2"
    word(4, kMaxEnvironmentVersion);
    word(8, EnvironmentFeature::none);
    word(12, 0u);
    word(16, p.width);
    word(20, p.height);
    word(28, static_cast<uint32_t>(toolRevision.size()));
    for (size_t i = 0; i < toolRevision.size(); ++i)
        bytes[32 + i] = static_cast<std::byte>(static_cast<unsigned char>(toolRevision[i]));
    for (size_t i = 0; i < p.rgba16f.size(); i++) {
        bytes[headerBytes + 2 * i] = std::byte(p.rgba16f[i] & 255);
        bytes[headerBytes + 2 * i + 1] = std::byte(p.rgba16f[i] >> 8);
    }
    word(24, ibl::checksum(std::span(bytes).subspan(headerBytes)));
    return bytes;
}

inline Environment decodeEnvironment(std::span<const std::byte> bytes, std::string_view sourceName = {},
                                     EnvironmentInfo* info = nullptr) {
    const auto failPrefix = [&](const std::invalid_argument& err) -> std::invalid_argument {
        if (sourceName.empty())
            return err;
        const std::string text(err.what());
        const std::string prefix = std::string(sourceName) + ": ";
        if (text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0)
            return err;
        return std::invalid_argument(prefix + text);
    };
    try {
    ibl::check(bytes.size() >= 16);
    auto word = [&](size_t o) {
        uint32_t v = 0;
        for (uint32_t i = 0; i < 4; i++)
            v |= std::to_integer<uint32_t>(bytes[o + i]) << (i * 8);
        return v;
    };
    const std::string label = sourceName.empty() ? std::string("environment atlas") : std::string(sourceName);
    constexpr std::string_view rebuild =
        "Rebuild from source by rebaking with raysynapse::materials::bakeEnvironment";
    const char c0 = static_cast<char>(std::to_integer<uint8_t>(bytes[0]));
    const char c1 = static_cast<char>(std::to_integer<uint8_t>(bytes[1]));
    const char c2 = static_cast<char>(std::to_integer<uint8_t>(bytes[2]));
    const char c3 = static_cast<char>(std::to_integer<uint8_t>(bytes[3]));
    ibl::check(c0 == 'R' && c1 == 'S' && c2 == 'E' && c3 >= '0' && c3 <= '9');
    const uint32_t magicVersion = static_cast<uint32_t>(c3 - '0');
    if (magicVersion < kMinEnvironmentVersion || magicVersion > kMaxEnvironmentVersion) {
        const std::string rel =
            magicVersion > kMaxEnvironmentVersion ? "is newer than this reader" : "is not supported by this reader";
        throw std::invalid_argument(label + ": environment format v" + std::to_string(magicVersion) + " " + rel +
                                    " (reader supports v" + std::to_string(kMinEnvironmentVersion) + "..v" +
                                    std::to_string(kMaxEnvironmentVersion) + "). " + std::string(rebuild));
    }

    EnvironmentInfo parsed;
    parsed.magic = {c0, c1, c2, c3};
    parsed.version = magicVersion;

    uint32_t width = 0, height = 0, expectedCrc = 0;
    size_t payloadOffset = 16;
    if (magicVersion == 1) {
        width = word(4);
        height = word(8);
        expectedCrc = word(12);
    } else {
        ibl::check(bytes.size() >= 32);
        const uint32_t headerVersion = word(4);
        if (headerVersion != magicVersion) {
            const std::string rel =
                headerVersion > kMaxEnvironmentVersion ? "is newer than this reader" : "is not supported by this reader";
            throw std::invalid_argument(label + ": environment format v" + std::to_string(headerVersion) + " " +
                                        rel + " (reader supports v" + std::to_string(kMinEnvironmentVersion) +
                                        "..v" + std::to_string(kMaxEnvironmentVersion) + "). " +
                                        std::string(rebuild));
        }
        parsed.requiredFeatures = word(8);
        const uint32_t unknown = parsed.requiredFeatures & ~EnvironmentFeature::knownMask;
        if (unknown != 0) {
            char hex[16];
            std::snprintf(hex, sizeof(hex), "0x%08x", unknown);
            throw std::invalid_argument(label + ": environment v" + std::to_string(magicVersion) +
                                        " requires unsupported feature bits " + std::string(hex) +
                                        " (reader supports v" + std::to_string(kMinEnvironmentVersion) + "..v" +
                                        std::to_string(kMaxEnvironmentVersion) + ", feature mask 0x00000000). " +
                                        std::string(rebuild));
        }
        parsed.headerFlags = word(12);
        if (parsed.headerFlags != 0) {
            char hex[16];
            std::snprintf(hex, sizeof(hex), "0x%08x", parsed.headerFlags);
            throw std::invalid_argument(label + ": environment v" + std::to_string(magicVersion) +
                                        " has unsupported headerFlags " + std::string(hex) +
                                        " (reader supports v" + std::to_string(kMinEnvironmentVersion) + "..v" +
                                        std::to_string(kMaxEnvironmentVersion) + ", headerFlags 0x00000000). " +
                                        std::string(rebuild));
        }
        width = word(16);
        height = word(20);
        expectedCrc = word(24);
        const uint32_t revLen = word(28);
        ibl::check(revLen <= 128 && bytes.size() >= 32u + revLen);
        parsed.toolRevision.resize(revLen);
        for (size_t i = 0; i < revLen; ++i) {
            const char ch = static_cast<char>(std::to_integer<uint8_t>(bytes[32 + i]));
            ibl::check(ch != '\0');
            parsed.toolRevision[i] = ch;
        }
        payloadOffset = 32u + revLen;
    }

    Environment p{width, height, {}};
    ibl::tileSize(p.width, p.height);
    const uint64_t payloadBytes = 8ULL * p.width * p.height;
    ibl::check(bytes.size() - payloadOffset == payloadBytes &&
               expectedCrc == ibl::checksum(bytes.subspan(payloadOffset)));
    p.rgba16f.resize(static_cast<size_t>(4ULL * p.width * p.height));
    for (size_t i = 0; i < p.rgba16f.size(); i++)
        p.rgba16f[i] = uint16_t(std::to_integer<unsigned>(bytes[payloadOffset + 2 * i]) |
                                std::to_integer<unsigned>(bytes[payloadOffset + 2 * i + 1]) << 8);
    validateEnvironment(p);
    if (info)
        *info = std::move(parsed);
    return p;
    } catch (const std::invalid_argument& err) {
        throw failPrefix(err);
    }
}

namespace ibl {
using glm::vec2;
using glm::vec3;
// Area-weighted latitude-longitude mip chain. Source and coarser rows
// cover equal polar-angle intervals, hence unequal solid angles.
struct Level {
    uint32_t w, h;
    std::vector<vec3> texels;
    vec3 poles[2]{};
    void averagePoles() {
        for (uint32_t x = 0; x < w; x++) {
            poles[0] += texels[x];
            poles[1] += texels[(h - 1) * w + x];
        }
        poles[0] /= float(w);
        poles[1] /= float(w);
    }
    vec3 sample(float u, float v) const {
        float x = u * float(w) - .5f, y = v * float(h) - .5f;
        int left = int(std::floor(x)), top = int(std::floor(y));
        uint32_t l = left < 0 ? w - 1 : uint32_t(left), r = l == w - 1 ? 0 : l + 1;
        auto row = [&](uint32_t j) {
            return glm::mix(texels[j * w + l], texels[j * w + r], x - float(left));
        };
        if (top < 0)
            return glm::mix(poles[0], row(0), 1 + 2 * y);
        if (top >= int(h) - 1)
            return glm::mix(poles[1], row(h - 1), 1 - 2 * (y - float(h - 1)));
        return glm::mix(row(uint32_t(top)), row(uint32_t(top) + 1), y - float(top));
    }
    Level reduce() const {
        uint32_t a = std::max(1u, w / 2), b = std::max(1u, h / 2);
        Level out{a, b, std::vector<vec3>(a * b)};
        // Split odd footprints at exact source pixel boundaries.
        auto latitude = [&](double v) { return std::cos(std::numbers::pi * v / h); };
        for (uint32_t j = 0; j < b; j++) {
            double from = double(j) * h / b, to = double(j + 1) * h / b;
            double normalise = 1 / ((latitude(from) - latitude(to)) * w / a);
            for (uint32_t y = uint32_t(from); y < to; y++) {
                double area = latitude(std::max(from, double(y))) - latitude(std::min(to, double(y + 1)));
                for (uint32_t i = 0; i < a; i++) {
                    double left = double(i) * w / a, right = double(i + 1) * w / a;
                    for (uint32_t x = uint32_t(left); x < right; x++) {
                        double width = std::min(right, double(x + 1)) - std::max(left, double(x));
                        out.texels[j * a + i] += texels[y * w + x] * float(width * area * normalise);
                    }
                }
            }
        }
        out.averagePoles();
        return out;
    }
};

inline vec3 radiance(const std::vector<Level>& env, vec3 d, float solidAngle) {
    const Level& first = env.front();
    float u = std::clamp(.5f + std::atan2(d.z, d.x) / (2 * PI), 0.f, 1.f);
    float v = std::acos(std::clamp(d.y, -1.f, 1.f)) / PI;
    // Bound the isotropic filter by its polar-angle span. Dividing by the
    // shrinking local area of a longitude cell creates a ring of blur at
    // each pole. Average the limiting longitude at the pole in Level::sample.
    float pixelArea = (2 * PI * PI) / float(first.w * first.h);
    float level = std::clamp(.5f * std::log2(solidAngle / pixelArea), 0.f, float(env.size() - 1));
    uint32_t i = uint32_t(level);
    vec3 a = env[i].sample(u, v);
    if (i + 1 == env.size() || float(i) == level)
        return a;
    return glm::mix(a, env[i + 1].sample(u, v), level - float(i));
}

// Low-discrepancy quadrature shared by every pixel. Avoid both endpoints
// of the radial distribution, including the singular zero-width case.
struct Point {
    float x, y, z;
};
inline std::vector<Point> sequence(uint32_t count) {
    std::vector<Point> points(count);
    for (uint32_t i = 0; i < count; i++) {
        double phi = 2.39996322972865332 * double(i);
        points[i] = {float(std::cos(phi)), float(std::sin(phi)), (float(i) + .5f) / float(count)};
    }
    return points;
}
inline float smithG1(float cosine, float a2) {
    return 2 * cosine / (cosine + std::sqrt(cosine * cosine * (1 - a2) + a2));
}

// Visible-normal quadrature for the Schlick split and the mean exit
// direction. V lies in the xz plane. Masking uses height-correlated Smith.
inline vec3 integral(float nv, float rough, std::span<const Point> points) {
    float alpha = std::max(.072f, rough);
    alpha *= alpha;
    float a2 = alpha * alpha;
    float vx = std::sqrt(std::max(0.f, 1 - nv * nv));
    float stretch = std::sqrt(vx * vx * a2 + nv * nv);
    float sx = vx * alpha / stretch, sz = nv / stretch;
    float energy = 0, edge = 0, meanX = 0, meanZ = 0;
    for (auto p : points) {
        float z = 1 - p.z * (1 + sz);
        float radius = std::sqrt(std::max(0.f, 1 - z * z));
        // Spherical cap -> stretched half vector -> original normal.
        vec3 h = glm::normalize(vec3((sx + p.x * radius) * alpha, p.y * radius * alpha, sz + z));
        float vh = std::clamp(vx * h.x + nv * h.z, 0.f, 1.f);
        float nl = 2 * vh * h.z - nv;
        if (nl <= 0)
            continue;
        float g = nl * (stretch + nv) / (nl * stretch + nv * std::sqrt(nl * nl * (1 - a2) + a2));
        float t = 1 - vh, t2 = t * t;
        energy += g;
        edge += g * t2 * t2 * t;
        meanX += g * (2 * vh * h.x - vx);
        meanZ += g * nl;
    }
    // Transform the first angular moment into a blend from mirror to normal.
    float horizontal = std::max(0.f, -meanX) / std::max(.001f, vx);
    float vertical = std::max(0.f, meanZ - horizontal * nv);
    return {std::min(1.f, energy / float(points.size())), std::min(1.f, edge / float(points.size())),
            vertical / std::max(.001f, horizontal + vertical)};
}
struct Tap {
    vec3 local;
    float omega, weight;
};
inline std::vector<Tap> kernel(uint32_t tile, std::span<const Point> points) {
    bool diffuse = tile == 10;
    float alpha = float(tile * tile) / 81.f, a2 = alpha * alpha;
    if (tile == 0)
        return {{{0, 0, 1}, 0, 1}};
    std::vector<Tap> taps;
    float sum = 0;
    for (auto p : points) {
        // For V=N the GGX reflected-direction PDF is D(H)/4. Cancel the
        // sampled density analytically. Only G1(L) remains as weight.
        float nl = diffuse ? std::sqrt(1 - p.z) : (1 - p.z * (1 + a2)) / (1 - p.z * (1 - a2));
        if (nl <= 0)
            continue;
        float xy = std::sqrt(std::max(0.f, 1 - nl * nl));
        float term = (1 - nl) + a2 * (1 + nl);
        float inversePdf = diffuse ? PI / nl : PI * term * term / a2;
        float weight = diffuse ? 1.f : smithG1(nl, a2);
        taps.push_back({{xy * p.x, xy * p.y, nl}, inversePdf / float(points.size()), weight});
        sum += weight;
    }
    for (auto& tap : taps)
        tap.weight /= sum;
    return taps;
}
inline vec3 convolve(const std::vector<Level>& env, std::span<const Tap> taps, float x, float y,
                     float pixel) {
    vec3 n{x, 1 - std::abs(x) - std::abs(y), y};
    if (n.y < 0) {
        n.x = std::copysign(1 - std::abs(y), x);
        n.z = std::copysign(1 - std::abs(x), y);
    }
    float invLength = 1 / glm::length(n);
    float footprint = pixel * invLength * invLength * invLength;
    n *= invLength;
    vec3 tangent = glm::normalize(glm::cross(std::abs(n.y) < .9999f ? vec3(0, 1, 0) : vec3(1, 0, 0), n));
    vec3 bitangent = glm::cross(n, tangent);
    vec3 total(0);
    for (const Tap& tap : taps) {
        vec3 d = tangent * tap.local.x + bitangent * tap.local.y + n * tap.local.z;
        total += radiance(env, d, std::max(footprint, tap.omega)) * tap.weight;
    }
    return total;
}
inline void store(Environment& out, size_t pos, vec3 rgb) {
    // Canonicalise negative zero for unsigned half-word validation.
    for (int c = 0; c < 3; c++)
        rgb[c] = rgb[c] > 0 ? std::min(rgb[c], 65504.f) : 0.f;
    auto rg = glm::packHalf2x16({rgb.x, rgb.y}), ba = glm::packHalf2x16({rgb.z, 1});
    out.rgba16f[pos] = uint16_t(rg);
    out.rgba16f[pos + 1] = uint16_t(rg >> 16);
    out.rgba16f[pos + 2] = uint16_t(ba);
    out.rgba16f[pos + 3] = uint16_t(ba >> 16);
}
} // namespace ibl

// Offline operation. Linear scene radiance with +Y up, +X at (0.5,0.5),
// +Z at (0.75,0.5). Equirectangular texel centres are half a pixel in.
// One sample count controls the quadrature. No random seed or platform state.
inline Environment bakeEnvironment(uint32_t width, uint32_t height, std::span<const glm::vec3> linearLatLong,
                                   uint32_t tileSize = 128, uint32_t samples = 256) {
    ibl::checkSize(tileSize);
    ibl::check(samples >= 32 && samples <= 4096);
    ibl::check(width && height && width <= 16384 && height <= 8192 && width * height <= 33554432 &&
               linearLatLong.size() == width * height);
    for (auto rgb : linearLatLong)
        ibl::check(glm::all(glm::greaterThanEqual(rgb, glm::vec3(0))) &&
                   glm::all(glm::lessThanEqual(rgb, glm::vec3(65504))));
    std::vector<ibl::Level> levels;
    levels.push_back({width, height, {linearLatLong.begin(), linearLatLong.end()}});
    levels.front().averagePoles();
    while (levels.back().w > 1 || levels.back().h > 1)
        levels.push_back(levels.back().reduce());
    uint32_t s = tileSize;
    Environment out{4 * s, 3 * s, std::vector<uint16_t>(48 * s * s)};
    auto sequence = ibl::sequence(samples);
    auto table = ibl::sequence(std::max(512u, samples));
    float pixel = 2.f / float(s - 2);
    for (uint32_t tile = 0; tile < 12; tile++) {
        auto taps = tile < 11 ? ibl::kernel(tile, sequence) : std::vector<ibl::Tap>{};
        for (uint32_t y = 1; y < s - 1; y++)
            for (uint32_t x = 1; x < s - 1; x++) {
                glm::vec3 value;
                if (tile == 11) {
                    float cosine = float(x - 1) / float(s - 3);
                    value = ibl::integral(cosine * cosine, float(y - 1) / float(s - 3), table);
                } else if (levels.size() == 1)
                    value = levels.front().texels.front();
                else
                    value = ibl::convolve(levels, taps, pixel * (float(x) - .5f) - 1,
                                          pixel * (float(y) - .5f) - 1, pixel * pixel);
                size_t pos = ibl::channel(s, tile, x, y);
                ibl::store(out, pos, value);
                // At normal incidence the mirror and normal coincide. The
                // moment ratio is indeterminate. Use its one-sided limit so
                // the brushed taps stay stable through the final interval.
                if (tile == 11 && x == s - 2)
                    out.rgba16f[pos + 2] = out.rgba16f[pos - 2];
            }
        for (uint32_t y = 0; y < s; y++)
            for (uint32_t x = 0; x < s; x++)
                if (!x || !y || x == s - 1 || y == s - 1)
                    std::copy_n(out.rgba16f.data() + ibl::margin(s, tile, x, y), 4,
                                out.rgba16f.data() + ibl::channel(s, tile, x, y));
    }
    validateEnvironment(out);
    return out;
}
} // namespace raysynapse::materials
