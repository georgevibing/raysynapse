#include "recorded.hpp"
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>

namespace upscale_reference {
namespace {
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
constexpr std::array<std::uint8_t, 8> magic{'R', 'S', 'U', 'P', 'I', 'N', 0, 1};
constexpr std::size_t headerBytes = 8 + 4 + 6 * 4 + 4 * 4 + 2 * 2 * 4 + 5 * 4 + 4;
[[noreturn]] void bad(const char* field) { throw std::invalid_argument(std::string("upscale recording: ") + field); }
std::size_t pixels(Extent size, const char* field) {
    if (!size.width || !size.height || size.width > raysynapse::gpu::upscaling::maxOutputEdge || size.height > raysynapse::gpu::upscaling::maxOutputEdge)
        bad(field);
    return std::size_t(size.width) * size.height;
}
std::size_t expectedBytes(const RecordedFrame& f) {
    const auto r = pixels(f.renderSize, "renderSize"), d = pixels(f.sceneSize, "sceneSize");
    pixels(f.outputSize, "outputSize");
    if (f.renderSize.width > f.sceneSize.width || f.renderSize.height > f.sceneSize.height ||
        f.renderSize.width > f.outputSize.width || f.renderSize.height > f.outputSize.height)
        bad("renderSize rectangle");
    // Validate in 64 bits before narrowing, including in 32-bit Wasm hosts.
    const auto bytes = std::uint64_t(headerBytes) + 8 * std::uint64_t(r) + 14 * std::uint64_t(d);
    if (bytes > recordedByteLimit)
        bad("byte limit");
    return std::size_t(bytes);
}
void scalar(float f, const char* name, bool positive = false) {
    if (!std::isfinite(f) || (positive && f <= 0))
        bad(name);
}
void metadata(const RecordedFrame& f) {
    expectedBytes(f);
    for (const auto v : f.deviceToViewDepth) scalar(v, "deviceToViewDepth");
    if (f.deviceToViewDepth[1] == 0 || f.deviceToViewDepth[2] == 0 || f.deviceToViewDepth[3] == 0)
        bad("degenerate deviceToViewDepth");
    for (const auto v : f.jitter) { scalar(v, "jitter"); if (std::abs(v) > 1) bad("jitter range"); }
    for (const auto v : f.previousJitter) { scalar(v, "previousJitter"); if (std::abs(v) > 1) bad("previousJitter range"); }
    scalar(f.exposure, "exposure", true);
    scalar(f.deltaTime, "deltaTime");
    if (f.deltaTime < 0 || f.deltaTime > 1) bad("deltaTime range");
    scalar(f.deltaPreExposure, "deltaPreExposure", true);
    scalar(f.tanHalfFov, "tanHalfFov", true);
    scalar(f.viewSpaceToMeters, "viewSpaceToMeters", true);
}
struct Writer {
    std::vector<std::byte> bytes;
    template <class T> void word(T value) {
        static_assert(std::is_unsigned_v<T>);
        for (std::size_t i = 0; i != sizeof(T); ++i)
            bytes.push_back(std::byte((value >> (i * 8)) & 255));
    }
    void real(float value) { word(std::bit_cast<std::uint32_t>(value)); }
    void extent(Extent value) { word(std::uint32_t(value.width)); word(std::uint32_t(value.height)); }
};
struct Reader {
    std::span<const std::byte> bytes;
    std::size_t at = 0;
    template <class T> T word() {
        static_assert(std::is_unsigned_v<T>);
        if (at > bytes.size() || sizeof(T) > bytes.size() - at) bad("truncated file");
        T value = 0;
        for (std::size_t i = 0; i != sizeof(T); ++i)
            value |= T(std::to_integer<unsigned>(bytes[at++])) << (8 * i);
        return value;
    }
    float real() { return std::bit_cast<float>(word<std::uint32_t>()); }
    Extent extent() { return {word<std::uint32_t>(), word<std::uint32_t>()}; }
};
} // namespace

void validateRecorded(const RecordedFrame& f) {
    metadata(f);
    const auto r = pixels(f.renderSize, "renderSize"), d = pixels(f.sceneSize, "sceneSize");
    if (f.color.size() != 4 * r) bad("color length");
    if (f.depth.size() != d) bad("depth length");
    if (f.motion.size() != 4 * d) bad("motion length");
    if (f.masks.size() != 2 * d) bad("masks length");
    for (const auto v : f.color) if ((v & 0x7c00u) == 0x7c00u) bad("non-finite color");
    for (const auto v : f.motion) if ((v & 0x7c00u) == 0x7c00u) bad("non-finite motion");
    for (const auto v : f.depth) if (!std::isfinite(v) || v < 0 || v > 1) bad("depth range");
}

std::vector<std::byte> encodeRecorded(const RecordedFrame& f) {
    validateRecorded(f);
    Writer w;
    w.bytes.reserve(expectedBytes(f));
    for (const auto v : magic) w.word(v);
    w.word(std::uint32_t(f.invertedDepth) | (std::uint32_t(f.reset) << 1));
    w.extent(f.renderSize); w.extent(f.outputSize); w.extent(f.sceneSize);
    for (const auto v : f.deviceToViewDepth) w.real(v);
    for (const auto v : f.jitter) w.real(v);
    for (const auto v : f.previousJitter) w.real(v);
    for (const auto v : {f.exposure, f.deltaTime, f.deltaPreExposure, f.tanHalfFov, f.viewSpaceToMeters}) w.real(v);
    w.word(f.frameIndex);
    for (const auto v : f.color) w.word(v);
    for (const auto v : f.depth) w.real(v);
    for (const auto v : f.motion) w.word(v);
    for (const auto v : f.masks) w.word(v);
    return std::move(w.bytes);
}

RecordedFrame decodeRecorded(std::span<const std::byte> bytes) {
    if (bytes.size() > recordedByteLimit) bad("byte limit");
    Reader r{bytes};
    for (const auto v : magic) if (r.word<std::uint8_t>() != v) bad("magic or version");
    const auto flags = r.word<std::uint32_t>();
    if (flags & ~3u) bad("flags");
    RecordedFrame f;
    f.invertedDepth = flags & 1; f.reset = flags & 2;
    f.renderSize = r.extent(); f.outputSize = r.extent(); f.sceneSize = r.extent();
    for (auto& v : f.deviceToViewDepth) v = r.real();
    for (auto& v : f.jitter) v = r.real();
    for (auto& v : f.previousJitter) v = r.real();
    f.exposure = r.real(); f.deltaTime = r.real(); f.deltaPreExposure = r.real();
    f.tanHalfFov = r.real(); f.viewSpaceToMeters = r.real(); f.frameIndex = r.word<std::uint32_t>();
    metadata(f);
    if (bytes.size() != expectedBytes(f)) bad("plane length or trailing bytes");
    const auto nr = pixels(f.renderSize, "renderSize"), nd = pixels(f.sceneSize, "sceneSize");
    f.color.resize(4 * nr); f.depth.resize(nd); f.motion.resize(4 * nd); f.masks.resize(2 * nd);
    for (auto& v : f.color) v = r.word<std::uint16_t>();
    for (auto& v : f.depth) v = r.real();
    for (auto& v : f.motion) v = r.word<std::uint16_t>();
    for (auto& v : f.masks) v = r.word<std::uint8_t>();
    validateRecorded(f);
    return f;
}
} // namespace upscale_reference
