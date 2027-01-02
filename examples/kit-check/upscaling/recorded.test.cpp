// Canonical recorded-input and native-replay protocol contracts. CPU-only; no graphics API or authored pictures.
#include "native-replay-protocol.hpp"
#include "recorded.hpp"
#include <cstdio>
#include <stdexcept>
#include <string_view>

using namespace upscale_reference;
namespace {
unsigned failures = 0;
void check(bool good, const char* message) {
    if (!good) { ++failures; std::printf("FAILED: %s\n", message); }
}
template<class E = std::invalid_argument, class F> void rejects(F&& f, std::string_view field) {
    try { f(); check(false, "wrong input was accepted"); }
    catch (const E& e) {
        check(std::string_view(e.what()).find(field) != std::string_view::npos, "error names the setting");
    } catch (...) { check(false, "wrong input used the wrong exception"); }
}
void recordedSizes() {
    RecordedFrame f;
    f.renderSize = f.sceneSize = {64,64}; f.outputSize = {5120,2160};
    f.color.resize(64*64*4); f.depth.resize(64*64,.5f);
    f.motion.resize(64*64*4); f.masks.resize(64*64*2);
    const auto decoded = decodeRecorded(encodeRecorded(f));
    check(decoded.outputSize == f.outputSize && decoded.renderSize == f.renderSize,
          "recorded wide output round trips independently of device support");
    f.renderSize = f.sceneSize = f.outputSize = {5120,1440};
    rejects([&] { validateRecorded(f); }, "color length"); // Extent/bytes pass before plane validation.
    f.renderSize = f.sceneSize = f.outputSize = {7680,4320};
    rejects([&] { validateRecorded(f); }, "color length");
    f.renderSize = f.sceneSize = f.outputSize = {16384,16384};
    rejects([&] { validateRecorded(f); }, "byte limit"); // Must reject before a 32-bit size_t sum can wrap.
}
RecordedFrame validFrame(unsigned index, std::array<float, 2> jitter, std::array<float, 2> previous) {
    RecordedFrame f;
    f.renderSize = {64, 64}; f.outputSize = f.sceneSize = {96, 96};
    f.frameIndex = index; f.reset = index == 0; f.jitter = jitter; f.previousJitter = previous;
    f.color.resize(64 * 64 * 4, 0x3c00);
    f.depth.resize(96 * 96, .5f); f.motion.resize(96 * 96 * 4, 0); f.masks.resize(96 * 96 * 2, 0);
    return f;
}
void nativeReplayProtocol() {
    const auto first = validFrame(0, {.25f, -.125f}, {0, 0});
    const auto c = native_replay::constants(first);
    check(c.jitter == first.jitter && c.previousJitter == first.previousJitter && c.reset == 1 &&
          c.jitterPhaseCount == float(raysynapse::gpu::upscaling::jitterPhaseCount(64, 96)),
          "native replay copies constants and derives AMD jitter phase count");
    native_replay::SequenceContract contract;
    contract.accept(first);
    auto second = validFrame(1, {-.25f, .125f}, first.jitter);
    second.deltaPreExposure = .5f;
    contract.accept(second);
    auto badPrevious = validFrame(2, {0, 0}, {0, 0});
    rejects<std::runtime_error>([&] { contract.accept(badPrevious); }, "previousJitter");
    auto badIndex = validFrame(4, {0, 0}, second.jitter);
    rejects<std::runtime_error>([&] { contract.accept(badIndex); }, "frameIndex");
    auto resized = validFrame(2, {0, 0}, second.jitter);
    resized.outputSize = {128, 128};
    rejects<std::runtime_error>([&] { contract.accept(resized); }, "size");
    auto badFirst = first; badFirst.reset = false;
    rejects<std::runtime_error>([&] { native_replay::SequenceContract{}.accept(badFirst); }, "first frame");
    auto tiny = first; tiny.renderSize = {63, 64}; tiny.color.resize(63 * 64 * 4, 0);
    rejects<std::runtime_error>([&] { native_replay::SequenceContract{}.accept(tiny); }, "FSR limits");
    std::vector<std::uint16_t> pixels(96 * 96 * 4, 0x3c00);
    native_replay::validateResult(pixels, {96, 96});
    pixels[17] = 0x7c00;
    rejects<std::runtime_error>([&] { native_replay::validateResult(pixels, {96, 96}); }, "nonfinite");
    pixels[17] = 0x7e00;
    rejects<std::runtime_error>([&] { native_replay::validateResult(pixels, {96, 96}); }, "nonfinite");
    pixels.pop_back();
    rejects<std::runtime_error>([&] { native_replay::validateResult(pixels, {96, 96}); }, "length");
}
} // namespace

int main() {
    recordedSizes();
    nativeReplayProtocol();
    std::printf("upscaling recording: %u failure(s)\n", failures);
    return failures ? 1 : 0;
}
