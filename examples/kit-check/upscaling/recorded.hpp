#pragma once
// Canonical, graphics-API-independent input for an isolated upscaler replay. No authored content.
#include "../../../raysynapse/device/upscaling/plan.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace upscale_reference {
using raysynapse::gpu::upscaling::Extent;

// One image before tone mapping. Pixels are tightly packed, top-left first. Motion xy is
// current-to-previous UV without jitter; zw is retained physical axial depth. Depth,
// motion and masks have the physical scene extent; their top-left render rectangle is
// used. Colour is render-sized exposed linear Rec.709 with attachment scaling undone.
// Nonreset frames depend on earlier submitted frames in the same recorded sequence.
struct RecordedFrame {
    Extent renderSize{}, outputSize{}, sceneSize{};
    std::array<float, 4> deviceToViewDepth{1.0001f, -0.10001f, 1, 1};
    std::array<float, 2> jitter{}, previousJitter{}; // Render pixels.
    float exposure = 1, deltaTime = 1.f / 60, deltaPreExposure = 1;
    float tanHalfFov = 1, viewSpaceToMeters = 1; // Horizontal half-FOV tangent, as in AMD's constants.
    std::uint32_t frameIndex = 0;
    bool invertedDepth = false, reset = true;
    std::vector<std::uint16_t> color;  // R x RGBA, IEEE binary16.
    std::vector<float> depth;          // D x device depth [0,1], IEEE binary32.
    std::vector<std::uint16_t> motion; // D x RGBA, IEEE binary16.
    std::vector<std::uint8_t> masks;   // D x RG: reactive, transparency/composition UNORM8.
};

// Version 1 is explicitly little-endian; no compiler struct/padding is serialized. Each
// file contains one frame and must end at its last mask byte. Edges are in [1,16384]; the
// render rectangle must fit both the scene and output. Invalid input throws
// invalid_argument naming the field. The byte limit is checked before any plane allocates.
inline constexpr std::size_t recordedByteLimit = 1024ull * 1024 * 1024;
void validateRecorded(const RecordedFrame&);
[[nodiscard]] std::vector<std::byte> encodeRecorded(const RecordedFrame&);
[[nodiscard]] RecordedFrame decodeRecorded(std::span<const std::byte>);

} // namespace upscale_reference
