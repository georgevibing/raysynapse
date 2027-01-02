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

namespace raysynapse::gpu {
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

// Optional Windows reconstruction programs owned by the consuming game. Empty
// paths load nothing. With Quality::upscale present, DLSS startup must precede
// the application's first DXGI/D3D call. Malformed fields throw invalid_argument;
// unavailable files or hardware are reported in upscaling support instead.
struct VendorUpscaling {
    std::string projectId; // Stable nonzero UUID; required without an assigned applicationId.
    std::string engineVersion;
    std::uint32_t applicationId = 0; // Zero selects projectId and engineVersion.
    std::filesystem::path nvidiaRuntime, amdRuntime; // Absolute folders with upscale-runtime.json.
};

#if defined(RAYSYNAPSE_VULKAN) || defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
struct VulkanSurface;
#endif

struct Config {
    // Initial drawable size in pixels. In a browser the canvas is resized to this extent, also when a second
    // Pipeline is created on it. Pass its current size there, otherwise resize observers on the page fire.
    unsigned width, height;
    std::filesystem::path shaderDirectory;  // Directory containing staged .dxil (Windows), .wgsl (Web) or .spv (Vulkan) shaders.
    void* window = nullptr; // A borrowed HWND on Windows. Null selects offscreen rendering.
    std::string canvas = "#view";           // CSS selector for the WebGPU canvas on the web.
    // Enable the Khronos validation layer on Vulkan or Windows Graphics Tools on D3D12.
    // Warnings and errors go to the active render::Log or stderr. Vulkan raises errors
    // at a safe recording or submission boundary, never inside a validation callback.
    bool debug = false;
    // Also request GPU-assisted shader validation. Implies debug. Very slow.
    // Vulkan needs VK_EXT_validation_features. Check the layer log for coverage.
    bool debugShaders = false;
    // On with validation. D3D12 records GPU progress. Vulkan labels passes where
    // VK_EXT_debug_utils is present and includes the submitted pass list in device
    // loss reports without guessing GPU progress. See docs/graphics-failures.md.
    bool markPasses = false;
    // Keep a list of what lies in graphics memory, by name, for Pipeline::memory(). See docs/memory.md.
    bool trackMemory = false;
    // Request WARP on D3D12 or an explicit CPU Vulkan adapter for diagnostics. Very slow.
    bool softwareAdapter = false;
    // Offscreen clear hint in scene units. Match Lighting::clear or the clear passed to present.
    // The D3D12 HDR output encodes the hint at the configured paper white.
    glm::vec4 offscreenClear = Lighting{}.clear;
    bool materialMaps = false; // Forward Device only. Pipeline uses Quality::materialMaps.
    // Windows swap chains only. False presents immediately, with tearing where supported.
    bool vsync = true;
    // Forward Device::render only. Accept gpuDriven packets and cull their opaque IDs
    // on the GPU with indexed indirect draws. Stage raysynapse_stage_culling. See docs/culling.md.
    // Where GPU culling is not possible the CPU culls with the same predicate, and Device::cullingReason() reports
    // why.
    bool gpuCulling = false;
    // Windows adapter preference only. Check adapter() for the device actually used.
    // On the web the host chooses a GPUAdapter before creating this device.
    bool preferLowPower = false;
    // GPU memory in MiB that the renderer leaves to the application. Histories, mirrors, upscaling, map edits and shadow
    // pages are sized from the free memory that the driver reports, and this much of it counts as used. Has no effect in
    // a browser, which reports none. See docs/memory.md.
    unsigned reservedMiB = 0;
    // Transcode universal UASTC textures to uncompressed RGBA8/sRGB8 even when the
    // device supports block compression. Default false (off means off).
    bool forceUncompressedTextures = false;
    // Web Pipeline only, for tools that compare frames bit by bit. Each program is compiled synchronously when
    // a frame first needs it, so no pixel depends on compile timing. The page is blocked during compilation.
    // An upscaled view draws no image until the browser has validated its shaders.
    // When false, a general program that samples probe light at every pixel draws until the specialized one is
    // ready. The two can differ in the last bit.
    // Keep this false in a game: a shader that the driver rejects during synchronous compilation loses the device.
    bool repeatable = false;
    VendorUpscaling vendorUpscaling{};
#if defined(RAYSYNAPSE_VULKAN) || defined(RAYSYNAPSE_EXPERIMENTAL_VULKAN)
    // Native Vulkan builds only (RAYSYNAPSE_VULKAN). Borrowed during construction.
    // Leave empty for offscreen or a Windows HWND. Keep the host window alive through device teardown.
    const VulkanSurface* vulkanSurface = nullptr;
#endif
};

// Compilation state of the scene programs. See Pipeline::programState.
struct ProgramState {
    unsigned compiling = 0; // Programs still being compiled. Same value as Pipeline::compiling.
    // Programs rejected by the graphics driver. Most have a general fallback program that draws the same image at a
    // higher cost.
    unsigned refused = 0;
    unsigned missing = 0; // Rejected programs without a fallback. Their surfaces may be missing.
    std::string reason;   // The rejected shader and what draws instead. Empty when none was rejected.
};

struct TextureStats {
    std::uint64_t gpuBytes = 0;        // Logical GPU texture bytes resident on this device.
    std::uint64_t sourceBytes = 0;     // Logical source bytes, including mip chains read from a pack at upload.
    std::uint32_t count = 0;           // Scene textures uploaded.
    std::uint32_t compressedCount = 0; // Textures resident in a block-compressed GPU format.
    std::uint32_t transcodedCount = 0; // Textures transcoded from UASTC during upload.
    std::uint32_t uploadedMask = 0;    // Bitmask of render::Format values actually uploaded.
    render::CompressionSupport support{};
    // Preferred GPU format family for universal UASTC textures (device capability, not uploaded data).
    render::Format preferredFormat = render::Format::rgba8;
    // Samples of the anisotropic filter for material textures. 1 is trilinear. A Pipeline uses Quality::anisotropy and a
    // Device 16, or what the GPU allows. In a browser this is the requested value, because WebGPU does not report the
    // largest one.
    std::uint32_t anisotropy = 1;
    std::string fallbackReason; // Empty when hardware BC7 or ASTC 4x4 is selected; explains RGBA8 fallback otherwise.

    [[nodiscard]] std::string uploadedFormats() const { return render::formatListFromMask(uploadedMask); }
};

// Thread-safe CPU pre-transcoding helpers so a host or background worker (such as
// raysynapse::assets::Stream) can transcode universal UASTC textures off the render thread
// before calling Device/Pipeline/Pipeline::edit/MeshStream. Allocates one output buffer
// per universal texture. Throws std::invalid_argument on unsupported formats or when
// RAYSYNAPSE_BASIS_TRANSCODER=OFF.
[[nodiscard]] render::Texture prepareTexture(const render::Texture& source, render::CompressionSupport support,
                                             std::string_view path = "prepareTexture");
std::uint32_t prepareSceneTextures(render::Scene& scene, render::CompressionSupport support,
                                   std::string_view path = "prepareSceneTextures");
// Predicts what a Device or Pipeline created with `config` will report, before one exists. A Pipeline transcodes
// universal textures each time it is constructed. Preparing the scene once with this result lets later Pipelines,
// for example for another quality level, upload the finished blocks. In a browser the host's device must exist.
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
    // where they are ready when the constructor returns. Drawing while this is nonzero is correct, but compiles
    // the programs the frame needs synchronously, which can block the page for about a second. To avoid that,
    // skip drawing until it is zero.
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
    // Clear the window to an sRGB colour, composite the HUD after tone mapping and present.
    // A HUD validation error keeps the recorded views. Retry with a corrected or empty Hud.
    void present(const Hud& hud, glm::vec4 clear = {0, 0, 0, 1});
    [[nodiscard]] DisplayStats displayStats() const;
    // Why gpuDriven packets are culled on the CPU although Config::gpuCulling is set: the scene has no draws or too
    // many, or the GPU lacks a capability. Empty while the GPU culls, and when the option is off.
    [[nodiscard]] std::string cullingReason() const;
#if !defined(__EMSCRIPTEN__) || defined(RAYSYNAPSE_WEB_PROFILES) // As in pipeline.hpp.
    void capture(const std::filesystem::path& path) const;
#endif

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::vector<uint8_t> mapNormals;
    void initMaps(const render::Scene& scene, bool enabled);
    void prepareMaps(std::span<const MaterialMap> maps) const;
};
} // namespace raysynapse::gpu
