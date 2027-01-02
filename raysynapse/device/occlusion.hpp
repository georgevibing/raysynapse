#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

// CPU reference and dispatch layout for shaders/occlusion.slang. The host owns the depth
// source. Use opaque coverage from this camera, frame, jitter, viewport and sample layout.
namespace raysynapse::gpu::visibility {
struct alignas(16) OcclusionParams {
    std::array<uint32_t, 4> target{};  // width, height, samples (1 or 4), reduction output level
    std::array<uint32_t, 4> control{}; // box count, view token, depth token, nonzero for a caster
    std::array<float, 4> lens{};       // positive focal lengths in pixels, near, far
    std::array<float, 4> guard{};      // principal point from top left, extra pixels, extra [0,1] depth
};
struct alignas(16) OcclusionBox {
    // View-space, x right, y up, z forward. Include motion, LODs and transform uncertainty.
    std::array<float, 4> minimum{}, maximum{}; // w unused
};
static_assert(sizeof(OcclusionParams) == 64 && sizeof(OcclusionBox) == 32);

struct OcclusionLevel {
    uint32_t width, height, offset; // offset in floats in the packed pyramid
};

namespace occlusion_detail {
constexpr uint32_t MAX_AXIS = 16384;
// Avoid implementation-dependent NaN min/max and subnormal flushes in both languages.
constexpr bool normalOrZero(float x) {
    const auto bits = std::bit_cast<uint32_t>(x) & 0x7fffffffu;
    return bits == 0 || (bits >= 0x00800000u && bits < 0x7f800000u);
}
constexpr float depth(float x) {
    const auto bits = std::bit_cast<uint32_t>(x);
    return bits >= 0x00800000u && bits <= 0x3f800000u ? x : 0.f;
}
constexpr bool validTarget(const OcclusionParams& p) {
    const auto [w, h, samples, level] = p.target;
    return w && h && w <= MAX_AXIS && h <= MAX_AXIS && (samples == 1 || samples == 4);
}
constexpr bool validCamera(const OcclusionParams& p) {
    const auto& c = p.control;
    if (!validTarget(p) || c[1] == 0 || c[1] != c[2] || c[3] != 0)
        return false;
    for (auto v : {p.lens, p.guard})
        for (auto x : v)
            if (!normalOrZero(x))
                return false;
    const auto [fx, fy, n, f] = p.lens;
    const auto [cx, cy, extra, bias] = p.guard;
    return fx >= 1.e-6f && fx <= 1.e8f && fy >= 1.e-6f && fy <= 1.e8f && n >= 1.e-6f && n < f &&
           f <= 1.e12f && cx >= 0 && cx <= float(p.target[0]) && cy >= 0 && cy <= float(p.target[1]) &&
           extra >= 0 && extra <= float(MAX_AXIS) && bias >= 0 && bias < 1;
}
constexpr OcclusionLevel next(OcclusionLevel a) {
    return {(a.width + 1) / 2, (a.height + 1) / 2, a.offset + a.width * a.height};
}
} // namespace occlusion_detail

// Level zero already covers 4 by 4 input pixels. Dispatch each level separately with a
// write-to-read dependency, then run queries against all the completed levels.
[[nodiscard]] constexpr OcclusionLevel occlusionLevel(const OcclusionParams& p, uint32_t level) {
    if (!occlusion_detail::validTarget(p))
        throw std::invalid_argument("Invalid occlusion target");
    OcclusionLevel result{(p.target[0] + 3) / 4, (p.target[1] + 3) / 4, 0};
    for (uint32_t i = 0; i < level; ++i) {
        if (result.width == 1 && result.height == 1)
            throw std::out_of_range("Invalid occlusion level");
        result = occlusion_detail::next(result);
    }
    return result;
}

class OcclusionPyramid {
    OcclusionParams source{};
    std::vector<float> values;
    uint32_t count{};

  public:
    [[nodiscard]] std::span<const float> data() const {
        return count ? std::span<const float>(values) : std::span<const float>{};
    }
    [[nodiscard]] uint32_t levels() const { return values.empty() ? 0u : count; }

    // Row-major pixel order, then consecutive samples of each pixel. Zero is clear.
    // A bad frame cannot leave an older pyramid eligible for rejecting boxes.
    void build(const OcclusionParams& p, std::span<const float> samples) {
        count = 0;
        source = {};
        const auto first = occlusionLevel(p, 0);
        const auto [w, h, n, ignored] = p.target;
        if (samples.size() != size_t(w) * h * n)
            throw std::invalid_argument("Invalid occlusion sample count");
        uint32_t total = 1;
        auto last = first;
        while (last.width > 1 || last.height > 1) {
            last = occlusion_detail::next(last);
            ++total;
        }
        std::vector<float> packed(last.offset + 1);
        OcclusionLevel input{w, h, 0}, output = first;
        for (uint32_t i = 0; i < total; ++i) {
            const uint32_t side = i == 0 ? 4 : 2;
            for (uint32_t y = 0; y < output.height; ++y)
                for (uint32_t x = 0; x < output.width; ++x) {
                    const uint32_t endX = (x + 1) * side, endY = (y + 1) * side;
                    float farthest = 0;
                    // Incomplete tiles include uncovered samples. They must fail open.
                    if (endX <= input.width && endY <= input.height) {
                        farthest = 1;
                        for (uint32_t v = y * side; v < endY; ++v)
                            for (uint32_t u = x * side; u < endX; ++u) {
                                const auto offset = input.offset + v * input.width + u;
                                if (i == 0) {
                                    for (uint32_t s = 0; s < n; ++s)
                                        farthest = std::min(farthest,
                                                            occlusion_detail::depth(samples[offset * n + s]));
                                } else {
                                    farthest = std::min(farthest, packed[offset]);
                                }
                            }
                    }
                    packed[output.offset + y * output.width + x] = farthest;
                }
            input = output;
            output = occlusion_detail::next(output);
        }
        source = p;
        values = std::move(packed);
        count = total;
    }

    // A nonzero token identifies exactly one immutable camera/depth snapshot. Reissue it
    // after any change of camera, projection, sample pattern, frame, geometry or viewport.
    [[nodiscard]] bool occluded(const OcclusionParams& p, const OcclusionBox& box) const {
        using namespace occlusion_detail;
        if (!levels() || !validCamera(p) || !validCamera(source) || source.control[2] != p.control[1] ||
            p.lens != source.lens || p.guard[0] != source.guard[0] || p.guard[1] != source.guard[1])
            return false;
        const auto& a = box.minimum;
        const auto& b = box.maximum;
        for (unsigned i = 0; i < 3; ++i)
            if (source.target[i] != p.target[i] || !normalOrZero(a[i]) || !normalOrZero(b[i]) ||
                a[i] > b[i] || a[i] < -1.e12f || b[i] > 1.e12f)
                return false;
        if (a[2] <= p.lens[2] || b[2] >= p.lens[3])
            return false;

        // For each signed numerator, division by one of the two depth extrema gives
        // the most outward projected bound. Pad before rounding to inclusive pixels.
        std::array<uint32_t, 2> lo{}, hi{};
        const float pad = 1.f + p.guard[2];
        for (unsigned i = 0; i < 2; ++i) {
            const float m = i ? -b[1] : a[0], n = i ? -a[1] : b[0];
            const float left = p.guard[i] + m / (m < 0 ? a[2] : b[2]) * p.lens[i] - pad;
            const float right = p.guard[i] + n / (n > 0 ? a[2] : b[2]) * p.lens[i] + pad;
            if (!(left > 0.f && left <= right && right < float(p.target[i])))
                return false;
            lo[i] = uint32_t(left) / 4;
            hi[i] = uint32_t(right) / 4;
        }
        auto level = occlusionLevel(p, 0);
        while (hi[0] - lo[0] > 1 || hi[1] - lo[1] > 1) {
            for (unsigned i = 0; i < 2; ++i) {
                lo[i] /= 2;
                hi[i] /= 2;
            }
            level = next(level);
        }
        // Near/z is an upper bound on finite reverse depth. Keep ties and a further
        // 64 binary32 epsilons of relative margin for projection arithmetic.
        const float nearest = (p.lens[2] / a[2]) * (1.f + 0x1p-17f) + p.guard[3];
        for (uint32_t y = lo[1]; y <= hi[1]; ++y)
            for (uint32_t x = lo[0]; x <= hi[0]; ++x)
                if (!(nearest < values[level.offset + y * level.width + x]))
                    return false;
        return true;
    }
};
} // namespace raysynapse::gpu::visibility
