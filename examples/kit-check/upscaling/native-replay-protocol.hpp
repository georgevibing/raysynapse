#pragma once
// CPU contracts shared by the native recorded-input host and its portable test.
#include "recorded.hpp"
#include "../../../raysynapse/device/upscaling/fsr31.hpp"
#include <cmath>
#include <stdexcept>
#include <string>

namespace native_replay {
using upscale_reference::RecordedFrame;
namespace sr = raysynapse::gpu::upscaling;
inline void require(bool value, const std::string& message) {
    if (!value) throw std::runtime_error("Native replay: " + message);
}
inline sr::fsr31::Constants constants(const RecordedFrame& f) {
    sr::fsr31::Constants c;
    c.deviceToViewDepth = f.deviceToViewDepth;
    c.jitter = f.jitter; c.previousJitter = f.previousJitter;
    c.tanHalfFov = f.tanHalfFov;
    c.jitterPhaseCount = float(sr::jitterPhaseCount(f.renderSize.width, f.outputSize.width));
    c.deltaTime = f.deltaTime; c.deltaPreExposure = f.deltaPreExposure;
    c.viewSpaceToMeters = f.viewSpaceToMeters;
    c.frameIndex = float(f.frameIndex); c.invertedDepth = f.invertedDepth; c.reset = f.reset;
    return c;
}
class SequenceContract {
    sr::Extent render{}, output{}, scene{};
    std::array<float, 2> previous{};
    bool inverted = false;
    unsigned frames = 0;
    float preExposure = 1;
  public:
    void accept(const RecordedFrame& f) {
        upscale_reference::validateRecorded(f);
        require(f.frameIndex == frames, "frameIndex must increase from zero");
        require(f.previousJitter == previous, "previousJitter must match the preceding submitted frame");
        if (!frames) {
            require(f.reset && f.deltaPreExposure == 1, "first frame must reset with deltaPreExposure=1");
            render = f.renderSize; output = f.outputSize; scene = f.sceneSize; inverted = f.invertedDepth;
        } else {
            require(f.renderSize == render && f.outputSize == output && f.sceneSize == scene && f.invertedDepth == inverted,
                    "sequence changes size or depth convention");
            preExposure *= f.deltaPreExposure;
            require(std::isfinite(preExposure) && preExposure > 0, "cumulative preExposure overflow or underflow");
        }
        require(sr::fsrSize(f.renderSize, f.outputSize), "render/output size is outside FSR limits");
        previous = f.jitter; ++frames;
    }
};
inline void validateResult(std::span<const std::uint16_t> result, sr::Extent output) {
    require(result.size() == std::size_t(output.width) * output.height * 4, "RGBA16F result length");
    for (const auto value : result)
        require((value & 0x7c00u) != 0x7c00u, "nonfinite RGBA16F result");
}
} // namespace native_replay
