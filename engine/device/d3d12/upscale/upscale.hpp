#pragma once

#include "../../../render/frame.hpp"
#include "../context.hpp"
#include <optional>

namespace engine::gpu::d3d12::upscale {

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
    deviceUnsupported,
    deviceReady,
    proxyFailed,
    attached,
    configurationFailed,
    active,
    invalidFrame,
    evaluationFailed
};

// Streamline has process-wide lifetime. The application supplies its own identity,
// a trusted local plugin directory and an explicit mode. No environment reads.
struct Config {
    Mode mode = Mode::disabled;
    std::filesystem::path runtime;
    std::string projectId;
    std::string engineVersion;
    std::optional<uint32_t> applicationId; // Assigned numeric ID takes precedence.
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

class Session final {
  public:
    explicit Session(const Config& config);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    [[nodiscard]] static bool compiled();
    [[nodiscard]] Status status() const { return state; }
    [[nodiscard]] bool active() const { return state == Status::active; }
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

  private:
    struct Api;
    std::unique_ptr<Api> api;
    Status state = Status::disabled;
};
} // namespace engine::gpu::d3d12::upscale
