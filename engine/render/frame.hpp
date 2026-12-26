#pragma once

#include "camera.hpp"
#include "scene.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace engine::render {
// Buffer layout shared by consuming backends. Shader-specific detail is opaque.
struct alignas(16) Instance {
    glm::mat4 world, inverseTranspose, previous;
    glm::vec4 base, emissive, surface, detail;
};
static_assert(std::is_standard_layout_v<Instance> && alignof(Instance) == 16 && sizeof(Instance) == 256);
static_assert(offsetof(Instance, world) == 0 && offsetof(Instance, inverseTranspose) == 64 &&
              offsetof(Instance, previous) == 128 && offsetof(Instance, base) == 192 &&
              offsetof(Instance, emissive) == 208 && offsetof(Instance, surface) == 224 &&
              offsetof(Instance, detail) == 240);

enum class Sampling { single, temporal, progressive };

struct ViewInput {
    Perspective camera;                     // Right-handed camera lens and pose.
    unsigned width, height;                 // Drawable viewport dimensions in pixels.
    float time = 0;                         // Elapsed time in seconds for shaders and motion.
    Sampling sampling = Sampling::single;   // Single-frame, temporal TAA, or progressive sampling.
    bool gpuDriven = false;                 // Forward Device::render only; rejected by Pipeline.
    bool jitter = true;                     // Sub-pixel jitter when Sampling::temporal.
    bool cut = false; // This frame shows another place, or the host state jumped, e.g. a lighting change.
    unsigned period = 32;                   // Temporal sequence length in frames.
    float jitterScale = 1;                   // Fraction of a pixel, (0, 1]. Temporal sampling only.
    bool sobol = false;                      // Stratified 256-phase temporal sequence instead of Halton.
    unsigned movingPeriod = 0;               // Optional Halton cycle at restart and in motion.
    // The shot this frame belongs to, from camera::Director or a counter of your own. A new number is a
    // cut. While it stays the same the renderer does not guess a cut from movement. 0 leaves it to guess.
    std::uint64_t shot = 0;
};

// How far one frame may go beyond the pace of the frame before it until the view counts as a jump.
// Speed alone is no jump, so a fast car, a roll and a zoom keep their history. Declare a real
// jump with ViewInput::cut. This guess stays for the ones a host forgets.
struct CutPolicy {
    float translation = .25f;     // World units the eye may move beyond its pace.
    float directionCosine = .94f; // Cosine of the angle the view may turn or roll beyond its pace.
    float verticalFov = .02f;     // Radians beyond the pace of a zoom. Parallel: share of the height.
};

struct FrameView {
    glm::mat4 viewProjection{1}, inverseVP{1}, previousVP{1};
    glm::vec4 screen{}, eyeTime{}, jitter{}; // jitter.xy in UV, zw change since last frame
    float previousTime = 0;
    unsigned sample = 0;
    Sampling sampling = Sampling::single;
    bool reset = true;
    bool recovering = false; // Stratified sampling while a restarted view rebuilds support.
    // Which picture of a device this is: 0 is the window, 1 + i render target i. What a policy remembers of one, for
    // example the version of a model that it drew last, must not reach another. `pictureSet` rises when the device gets
    // other targets, whose memory starts empty. Leave both at 0 if you fill this yourself and draw one picture.
    unsigned picture = 0, pictureSet = 0;
};

struct ShadowView {
    glm::mat4 viewProjection{1};
    bool refresh = true;
};

template <size_t Layers = 0> struct FramePacket {
    FrameView view;
    bool gpuDriven = false;
    std::vector<bool> wireframe;
    std::vector<Instance> instances;
    std::array<glm::mat4, Layers> shadowVP{};
    std::array<bool, Layers> refreshShadows{};
    std::array<std::vector<unsigned>, Layers> shadows;
    std::vector<unsigned> opaque, transparent;
    // Scene::draws with the triangles DrawStyle chose for this frame. Empty when every draw keeps its own.
    std::vector<Draw> ranges;
    // The different scatterDistance values of this frame's scattering materials, for the blur.
    std::vector<glm::vec3> scatter;
};
} // namespace engine::render
