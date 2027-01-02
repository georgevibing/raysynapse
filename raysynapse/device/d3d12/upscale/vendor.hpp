#pragma once

#include "../../upscaling.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

struct ID3D12Device;
struct ID3D12Resource;
struct ID3D12GraphicsCommandList;

namespace raysynapse::gpu::d3d12::upscale::vendor {

using Mode = UpscaleMode;
using Reason = UpscaleReason;
using Support = UpscaleAvailability;
using View = std::uint64_t; // Caller-owned target generation; zero is invalid.

struct Size {
    std::uint32_t width = 0, height = 0;
    bool operator==(const Size&) const = default;
};
enum class Depth { standard, reversed };
struct Settings {
    Size output{};
    Mode mode = Mode::quality;
    Depth depth = Depth::standard;
    bool operator==(const Settings&) const = default;
};

// Non-throwing, thread-safe callbacks (a vendor may call from its own thread).
// Providers serialize admission; reserve must
// atomically admit bytes or return false without charging. release balances each
// successful reserve, including failed native allocation. User data outlives the
// adapter. The provider also enforces its configured budget without callbacks.
struct Memory {
    void* user = nullptr;
    bool (*reserve)(void*, std::uint64_t) = nullptr;
    void (*release)(void*, std::uint64_t) = nullptr;
    std::uint64_t limit = 1024ULL * 1024 * 1024;
};

// Supplied by the game from its runtime lock. No discovery, download, environment
// variable or term acceptance. Signer is the exact certificate display name;
// version is the four-component Windows file version; SHA256 is 64 hex digits.
struct RuntimeFile {
    std::string name, signer, version, sha256;
};
struct Runtime {
    std::filesystem::path directory;
    std::vector<RuntimeFile> files;
};

// Borrowed resources stay alive through Present AND completion of the submission
// fence. Colour is exposed linear Rec.709 RGBA16F; motion is current-to-previous
// top-left UV without jitter, RG16F or RGBA16F. Depth may be a larger D32/R32
// texture: only [0,render.width) x [0,render.height) is valid input. Exposure is a
// 1x1 R32F texture containing 1. Output is a distinct RGBA16F UAV; it must never
// alias the caller's last completed picture. AMD masks, when supplied, are
// separate R8 planes (the API cannot select G from the packed RG8 scene mask).
// DLSS accepts an optional render-sized R8 biasHint plane
// (kBufferTypeBiasCurrentColorHint) for blended transparency, sprites and gas.
// DLSS inputs: PIXEL_SHADER_RESOURCE; AMD inputs: NON_PIXEL_SHADER_RESOURCE.
struct Images {
    ID3D12Resource* color = nullptr;
    ID3D12Resource* depth = nullptr;
    ID3D12Resource* motion = nullptr;
    ID3D12Resource* exposure = nullptr;
    ID3D12Resource* output = nullptr;
    ID3D12Resource* reactive = nullptr;
    ID3D12Resource* composition = nullptr;
    ID3D12Resource* biasHint = nullptr;
};

// Camera matrices are column-major, jittered GLM-compatible world-to-clip
// matrices. Jitter is the projected image's UV displacement, previousJitter is
// the previous frame's displacement. Both providers receive that displacement
// in render pixels. Depth is device [0,1] with Settings::depth convention, finite perspective.
struct Frame {
    std::uint64_t presentedFrame = 0; // Same increasing serial for every subview.
    Size render{};
    Images images{};
    std::array<float, 16> viewProjection{}, previousViewProjection{};
    std::array<float, 3> eye{};
    // Double UV preserves a recorded float pixel offset through normalization;
    // each provider rounds to its native float pixel value only once.
    std::array<double, 2> jitter{}, previousJitter{};
    float nearClip = .1f, farClip = 1000.f, verticalFov = 1.f;
    float preExposure = 1.f; // Actual gain used to shade colour; exposure image=1.
    float milliseconds = 16.666667f, viewSpaceToMeters = 1.f;
    bool reset = false;
};

// Per-view identity, separate from menu support. Provider/version must come from
// the prepared context; preparing another view never changes this view's answer.
struct Selection {
    UpscaleActive provider = UpscaleActive::off;
    std::string version;
    Settings settings{};
    Size render{};
};

// Both providers expose this seam. Construction/query allocate no view history.
// Serialize calls on one render thread. prepare/release/shutdown require all
// commands using affected views to be GPU-idle, with previous Present completed.
// prepare is transactional: failure leaves the old view description and caller's
// picture intact. At the four-DLSS-view cap replacement can retire an idle feature
// in its slot; failed recreation still leaves the caller's picture usable.
// encode records into an isolated open caller list; no submit, wait or Present.
// On false discard that list and ignore its output. Rebind all graphics state.
// Exactly one submitted/discarded follows each successful encode before reuse.
// submitted means the list has been queued, not that GPU work completed. discard
// resets history; neither path releases objects still referenced by a fence.
class Adapter {
  public:
    virtual ~Adapter() = default;
    [[nodiscard]] virtual Support query(Size output) = 0;
    [[nodiscard]] virtual Selection selected(View view) const = 0;
    [[nodiscard]] virtual bool prepare(View view, const Settings& settings) = 0;
    [[nodiscard]] virtual bool encode(View view, ID3D12GraphicsCommandList& list, const Frame& frame) = 0;
    virtual void submitted(View view) = 0;
    virtual void discarded(View view) = 0;
    virtual void reset(View view) = 0;
    virtual void release(View view) = 0;
    [[nodiscard]] virtual std::uint64_t bytes() const = 0;
    [[nodiscard]] virtual Reason reason() const = 0;
    [[nodiscard]] virtual std::string_view detail() const = 0;
    // Explicit vendor shutdown while D3D/DXGI objects still exist. Keep the
    // adapter/session (and interposer module) alive until proxies are destroyed.
    virtual void shutdown() = 0;
};
} // namespace raysynapse::gpu::d3d12::upscale::vendor
