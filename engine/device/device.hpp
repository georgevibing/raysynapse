#pragma once

#include "../render/bindings.hpp"
#include "../render/frame.hpp"
#include "../render/lights.hpp"
#include "hud.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>

namespace engine::gpu {
struct Lighting {
    glm::vec4 clear{.025f, .035f, .05f, 1}; // Linear RGBA sky/background clear colour.
    glm::vec3 ambient{.16f};                // Linear RGB fallback ambient light when no Environment is set.
    float exposure = 1;                     // Linear exposure gain used in ExposureMode::manual.
    glm::vec3 direction{.4f, .6f, 1};       // World-space direction toward the directional sun light.
    glm::vec3 radiance{3.f};                // Linear RGB directional sun radiance.
    glm::vec3 pointPosition{0, 0, 1};       // Legacy single point/spot light world position in metres.
    glm::vec3 pointIntensity{0};            // Linear intensity with inverse-square falloff.
    // Forward cone only. Pipeline uses setLights for spots and accepts photometric fog. See docs/forward.md.
    // spotOuterCos > -1 turns the point light into a cone along this unit world
    // direction from pointPosition. Full intensity inside spotInnerCos, smooth to zero at spotOuterCos.
    glm::vec3 spotDirection{0, 0, -1};
    float spotInnerCos = 1, spotOuterCos = -1;
    // Homogeneous fog. Linear in-scattered radiance and extinction per world unit. Zero density disables it.
    glm::vec3 fogColor{0};
    float fogDensity = 0;
    // The draws the directional light reaches, as lights::Light::layers. The other terms reach every draw.
    std::uint32_t layers = render::lights::EVERY_LAYER;
    bool operator==(const Lighting&) const = default;
};

namespace detail {
// Zero while the sun and every lamp reach every layer. Else one more than the layers the sun leaves out.
[[nodiscard]] inline float layerWord(const Lighting& lighting, bool lamps = false) {
    const auto off = ~lighting.layers & render::lights::LAYERS;
    return off || lamps ? 1.f + float(off) : 0.f;
}
} // namespace detail

struct Config {
    // Initial drawable size in pixels. In a browser the canvas takes this size, also when a second
    // Pipeline starts on it. Pass its current size there, or a page that watches it sees a new window.
    unsigned width, height;
    std::filesystem::path shaderDirectory;  // Directory containing staged .dxil (Windows) or .wgsl (Web) shaders.
    void* window = nullptr; // A borrowed HWND on Windows. Null selects offscreen rendering.
    std::string canvas = "#view";           // CSS selector for the WebGPU canvas on the web.
    // Windows only: check every call with the debug layer of Windows Graphics Tools. What it finds goes to the
    // active render::Log, or to the standard error output. An error throws. In a debugger it stops at the call.
    bool debug = false;
    // With `debug`: also check what shaders read and write. Very slow.
    bool debugShaders = false;
    // Windows only: mark the passes of a frame on the graphics card, so that DeviceLost can name the one in
    // which it stopped. Costs two small writes for each pass. On with `debug`. See docs/graphics-failures.md.
    bool markPasses = false;
    // Keep a list of what lies in graphics memory, by name, for Pipeline::memory(). See docs/memory.md.
    bool trackMemory = false;
    // Windows only: draw with the processor (WARP), for a test on a computer without a graphics card. Very slow.
    bool softwareAdapter = false;
    // Offscreen clear hint in scene units. Match Lighting::clear or the clear passed to present.
    // The D3D12 HDR output encodes the hint at the configured paper white.
    glm::vec4 offscreenClear = Lighting{}.clear;
    bool materialMaps = false; // Forward Device only. Pipeline uses Quality::materialMaps.
    // Windows swap chains only. False presents immediately, with tearing where supported.
    bool vsync = true;
    // Forward Device::render only. Accept gpuDriven packets and cull their opaque IDs
    // on the GPU with indexed indirect draws. Stage engine_stage_culling. See docs/culling.md.
    bool gpuCulling = false;
    // Windows adapter preference only. Check adapter() for the device actually used.
    // On the web the host chooses a GPUAdapter before creating this device.
    bool preferLowPower = false;
    // Transcode universal UASTC textures to uncompressed RGBA8/sRGB8 even when the
    // device supports block compression. Default false (off means off).
    bool forceUncompressedTextures = false;
    // Pipeline on the web only, for tools that compare frames bit by bit. Compile each program when
    // a frame first needs it, so that no pixel depends on timing. The page stands still meanwhile.
    // Off, a fuller program draws until the leaner one is ready. It can round a last bit differently.
    bool repeatable = false;
};

struct TextureStats {
    std::uint64_t gpuBytes = 0;        // Logical GPU texture bytes resident on this device.
    std::uint64_t sourceBytes = 0;     // Stored CPU texture bytes in the scene.
    std::uint32_t count = 0;           // Scene textures uploaded.
    std::uint32_t compressedCount = 0; // Textures resident in a block-compressed GPU format.
    std::uint32_t transcodedCount = 0; // Textures transcoded from UASTC during upload.
    std::uint32_t uploadedMask = 0;    // Bitmask of render::Format values actually uploaded.
    render::CompressionSupport support{};
    // Preferred GPU format family for universal UASTC textures (device capability, not uploaded data).
    render::Format preferredFormat = render::Format::rgba8;
    std::string fallbackReason; // Empty when hardware BC7 or ASTC 4x4 is selected; explains RGBA8 fallback otherwise.

    [[nodiscard]] std::string uploadedFormats() const { return render::formatListFromMask(uploadedMask); }
};

// Thread-safe CPU pre-transcoding helpers so a host or background worker (such as
// engine::assets::Stream) can transcode universal UASTC textures off the render thread
// before calling Device/Pipeline/Pipeline::edit/MeshStream. Allocates one output buffer
// per universal texture. Throws std::invalid_argument on unsupported formats or when
// ENGINE_BASIS_TRANSCODER=OFF.
[[nodiscard]] render::Texture prepareTexture(const render::Texture& source, render::CompressionSupport support,
                                             std::string_view path = "prepareTexture");
std::uint32_t prepareSceneTextures(render::Scene& scene, render::CompressionSupport support,
                                   std::string_view path = "prepareSceneTextures");
// What a Device or Pipeline made with `config` will report, before there is one. A Pipeline transcodes
// a universal texture every time it is made. Prepare the scene once with this and a new Pipeline, for
// example for another quality level, uploads the finished blocks. In a browser the host's device must exist.
[[nodiscard]] render::CompressionSupport compressionSupport(const Config& config = {});

void validateLighting(const Lighting& lighting);

struct alignas(16) Uniforms {
    glm::mat4 viewProjection;
    glm::vec4 eyeTime, ambientExposure, direction, radiance, pointPosition, pointIntensity;
    glm::vec4 reserved[6];
};
static_assert(sizeof(Uniforms) == 256 && offsetof(Uniforms, eyeTime) == 64 &&
              offsetof(Uniforms, pointIntensity) == 144);
// gpuDriven accepts packets prepared for a matching GPU culler.
Uniforms makeUniforms(const render::FramePacket<>& packet, const Lighting& lighting, unsigned width,
                      unsigned height, size_t drawCount, bool gpuDriven = false);

// Full set of overlays on the original bindings. Texture bytes are borrowed
// only until setMaterialMaps returns. Omitted maps revert to their originals.
enum class Channel : unsigned { albedo, normal, orm };
struct MaterialMap {
    unsigned material;
    Channel channel;
    const render::Texture* pixels;
};

class Device final {
  public:
    Device(render::Scene& scene, const Config& config);
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    [[nodiscard]] std::string adapter() const;
    [[nodiscard]] TextureStats textureStats() const;
    [[nodiscard]] render::CompressionSupport compressionSupport() const { return textureStats().support; }
    [[nodiscard]] render::Texture prepareTexture(const render::Texture& image) const {
        return gpu::prepareTexture(image, compressionSupport(), "Device::prepareTexture");
    }
    // Render pipelines the browser is still compiling in the background. Zero on Windows,
    // where they are ready when the constructor returns. Drawing while this is not zero is
    // correct, and compiles what the frame needs at that moment, which can hold the page for
    // a second. To avoid that, skip drawing until it is zero.
    [[nodiscard]] unsigned compiling() const noexcept;
    void resize(unsigned width, unsigned height);
    // Replace the hint when changing extent. Same-size requests keep the current surface.
    void resize(unsigned width, unsigned height, glm::vec4 offscreenClear);
    // Render-thread operation between draws. Supply the entire set of
    // replacements. An empty set restores all initial texture bindings.
    // The scene and its material factors stay unchanged.
    void setMaterialMaps(std::span<const MaterialMap> overrides);
    void render(const render::FramePacket<>& packet, const Lighting& lighting = {});

    // Optional multi-view display. See docs/display.md. Requires materialMaps off.
    // Reallocates (and on D3D12 waits for the GPU) only when the set changes. Empty releases all.
    // Feeds keep their contents across frames until the set changes.
    // After renderTo(), call present() before setTargets() or render(). Both throw otherwise.
    void setTargets(std::span<const RenderTarget> targets);
    // Record one view into a target. The packet must be prepared at the target size.
    // Rejects gpuDriven packets even when Config::gpuCulling is enabled.
    // D3D12 records views into one command list that present() submits. WebGPU submits each view.
    // Do not change the scene's skin between the first renderTo() and present() of a frame.
    void renderTo(unsigned target, const render::FramePacket<>& packet, const Lighting& lighting = {});
    // Clear the window, composite the HUD after tone mapping and present.
    // A HUD validation error keeps the recorded views. Retry with a corrected or empty Hud.
    void present(const Hud& hud, glm::vec4 clear = {0, 0, 0, 1});
    [[nodiscard]] DisplayStats displayStats() const;
#ifndef __EMSCRIPTEN__
    void capture(const std::filesystem::path& path) const;
#endif

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::vector<uint8_t> mapNormals;
    void initMaps(const render::Scene& scene, bool enabled);
    void prepareMaps(std::span<const MaterialMap> maps) const;
};
} // namespace engine::gpu
