#pragma once

#include "../../../render/frame.hpp"
#include "../context.hpp"
#include <optional>
#include <string_view>

namespace raysynapse::gpu::d3d12::upscale {

enum class Mode { disabled, superResolution, rayReconstruction };
enum class Quality { quality, balanced, performance, ultraPerformance, dlaa };
enum class Status {
    disabled,
    notBuilt,
    invalidIdentity,
    invalidRuntime,
    busy,
    initializationFailed,
    initialized,
    driverUnsupported,
    deviceUnsupported,
    deviceReady,
    proxyFailed,
    attached,
    configurationFailed,
    active,
    invalidFrame,
    evaluationFailed,
    viewLimit,
    invalidView,
    framePending,
    memoryRefused,
    shutdown,
    deviceLost
};

// Admission callbacks receive the aligned size before each native allocation. A
// refusal returns no resource. release is paired with each successful reserve,
// including a subsequent native allocation failure. They must be thread safe.
struct MemoryCallbacks {
    void* user = nullptr;
    bool (*reserve)(void*, uint64_t) = nullptr;
    void (*release)(void*, uint64_t) = nullptr;
};

// Streamline has process-wide lifetime. The application supplies its own identity,
// a trusted local plugin directory and an explicit mode. No environment reads.
struct Config {
    Mode mode = Mode::disabled;
    std::filesystem::path runtime;
    std::string projectId;
    std::string engineVersion;
    std::optional<uint32_t> applicationId; // Assigned numeric ID takes precedence.
    uint64_t memoryLimit = UINT64_MAX; // Caps callback allocations and summed feature estimates.
    MemoryCallbacks memory{};
};

// Right-handed perspective, standard [0,1] depth. Motion includes camera movement
// and projection jitter, encoded as current minus previous UV, top-left origin.
struct Camera {
    glm::mat4 viewProjection, previousVP;
    glm::vec3 eye;
    glm::vec4 jitter; // Current UV offset in xy and current minus previous in zw.
    glm::vec2 screen;
    float nearClip, farClip;
    bool reset;

    [[nodiscard]] static Camera from(const render::FrameView& view, float nearClip, float farClip) {
        return {view.viewProjection,
                view.previousVP,
                glm::vec3(view.eyeTime),
                view.jitter,
                glm::vec2(view.screen),
                nearClip,
                farClip,
                view.reset};
    }
};

inline constexpr std::array GUIDE_FORMATS{DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_R11G11B10_FLOAT,
                                          HDR_FORMAT, DXGI_FORMAT_R16_FLOAT};
struct Guides {
    ID3D12Resource* diffuse = nullptr;
    ID3D12Resource* specular = nullptr;
    ID3D12Resource* normalRoughness = nullptr;
    ID3D12Resource* hitDistance = nullptr;
    ID3D12Resource* beforeTransparency = nullptr;
};

// Borrowed through Present and GPU completion. All inputs are in
// PIXEL_SHADER_RESOURCE. The full-size output is in UNORDERED_ACCESS.
struct Images {
    ID3D12Resource& color;
    ID3D12Resource& depth;
    ID3D12Resource& velocity;
    ID3D12Resource& output;
    Guides guides{};
};

using View = uint64_t; // Caller-owned target generation; zero belongs to the legacy wrapper.
struct Support {
    Status status = Status::deviceUnsupported;
    std::array<UINT, 2> render{}, minimum{}, maximum{};
    uint64_t bytes = 0; // Zero means unreported; an estimate never guarantees allocation.
    uint32_t maxViews = 0;
};

// New SR contract: current-to-previous top-left UV without jitter, exposed linear
// Rec.709 color, a 1x1 exposure texture containing 1, preExposure=gain and
// exposureScale=gain (so DLSS preserves exposed color while rescaling history).
// Camera matrices keep Camera's jitter convention. Depth may occupy a rectangle
// in a larger one-sample attachment; motion may be RG16F or RGBA16F and padded;
// biasHint is an optional render-sized R8_UNORM current-color bias mask.
// All resources are borrowed through Present and GPU completion, including after
// a failure. The separate output is caller-owned scratch: publish only submitted
// success, and keep the last completed output until replacement is complete.
struct NormalizedImages {
    Images images;
    ID3D12Resource& exposure;
    UINT depthX = 0, depthY = 0;
    bool depthInverted = false;
    float preExposure = 1.f, exposureScale = 1.f;
    // Optional native pixel sample displacement, already converted once from
    // the common adapter's double UV. Empty preserves Camera's legacy path.
    std::optional<std::array<float, 2>> pixelSampleJitter = {};
    ID3D12Resource* biasHint = nullptr;
};

class Session final {
  public:
    explicit Session(const Config& config);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    [[nodiscard]] static bool compiled();
    [[nodiscard]] Status status() const;
    [[nodiscard]] bool active() const { return status() == Status::active; }
    [[nodiscard]] bool rayReconstruction() const;
    [[nodiscard]] std::array<UINT, 2> renderSize() const;

    // Create before DXGI. Bind one device, upgrade one flip chain before its
    // first Present, then configure before allocating the input buffers.
    [[nodiscard]] bool bind(ID3D12Device& device);
    [[nodiscard]] bool attach(ComPtr<IDXGISwapChain3>& swap);
    // Drain in-flight work before changing size or quality and before shutdown.
    [[nodiscard]] bool configure(UINT width, UINT height, Quality quality = Quality::quality);
    // The host rebinds its own command state after every dispatch, even on failure.
    [[nodiscard]] bool evaluate(ID3D12GraphicsCommandList& list, const Camera& camera, const Images& images);
    void resetHistory();
    void disable();

    // Query without a picture or feature allocation after bind; attach is not
    // required. Mode support and the driver-selected render bounds are independent
    // of the current selection. The audited process limit is at most four views.
    [[nodiscard]] Support support(UINT width, UINT height, Quality quality = Quality::quality) const;
    // Prepare publishes only validated settings. Invalid edits preserve
    // the previous settings. Feature allocation happens at the first evaluate. At a full slot count, replacement waits for collect
    // before retiring that slot; it never creates an invisible fifth feature.
    [[nodiscard]] bool prepare(View view, UINT width, UINT height, Quality quality = Quality::quality);
    [[nodiscard]] std::array<UINT, 2> renderSize(View view) const;
    // presentedFrame is monotonic for this session and identical for all subviews
    // before one Present. Each view may encode only once before submitted/discarded.
    [[nodiscard]] bool evaluate(View view, uint64_t presentedFrame, ID3D12GraphicsCommandList& list,
                                const Camera& camera, const NormalizedImages& images);
    // Report the fence from the caller's ordered submission, or discard the entire
    // unsubmitted vendor command list. Neither function submits or waits itself.
    void submitted(View view, uint64_t fence);
    void discarded(View view);
    void collect(uint64_t completedFence);
    [[nodiscard]] bool release(View view, uint64_t completedFence);
    void resetHistory(View view);
    [[nodiscard]] uint64_t bytes(View view) const;
    [[nodiscard]] uint64_t allocatedBytes() const;
    [[nodiscard]] uint64_t frameTokenCount() const;
    [[nodiscard]] int32_t nativeResult() const;
    [[nodiscard]] std::string_view detail() const;
    // Required after GPU idle, BEFORE destroying any D3D/DXGI objects. The module
    // remains loaded until Session destruction, AFTER proxies have been released.
    void shutdown();
    // True only when slShutdown failed: runtime/device must remain resident.
    [[nodiscard]] bool shutdownQuarantined() const;

  private:
    struct Api;
    std::unique_ptr<Api> api;
    Status state = Status::disabled;
};
} // namespace raysynapse::gpu::d3d12::upscale
