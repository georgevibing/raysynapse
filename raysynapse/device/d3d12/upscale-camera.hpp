#pragma once

#include "pipeline.hpp"
#include "../upscaling.hpp"

namespace raysynapse::gpu::d3d12 {

// Optional camera-only mip bias. The ordinary draw selection still chooses the
// short/full, depth-first, cut-out, material, side and cluster program. This
// object substitutes that selected program's fragment stage. Blended variants
// additionally write the shared RG8 reactive/coverage attachment, preserving the
// opaque motion. It allocates no images and reuses the ordinary root signature.
// Construct only for a present Quality::upscale and a one-sample profile.
class UpscaleCameras {
  public:
    explicit UpscaleCameras(Context& context);
    ~UpscaleCameras();
    UpscaleCameras(const UpscaleCameras&) = delete;
    UpscaleCameras& operator=(const UpscaleCameras&) = delete;

    // Called while constructing ordinary programs. `description` is that of the
    // biased one without its fragment stage, which `fragment` names. Nothing reads
    // that file or compiles the program at this point.
    void remember(const Pipeline& ordinary, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& description, std::filesystem::path fragment);
    // A request/size edit permits refused variants to try again when next
    // selected. Successful programs and work already compiling are retained.
    void retryFailed();
    // A short program draws with its ordinary full counterpart until ready.
    // A refused short program keeps that full counterpart, as in the browser.
    void fallback(const Pipeline& shortProgram, const Pipeline& fullProgram);

    // Before recording a view, collect completed work and choose the route.
    // pick() records a demand only for a program the view actually draws with.
    void begin(bool active);
    // After begin(), previously demanded full routes may still be compiling.
    // The owner can hold the picture before opening another command list.
    [[nodiscard]] bool waiting() const;
    [[nodiscard]] ID3D12PipelineState* pick(const Pipeline& ordinary);
    // After recording, starts at most one background batch. A false result
    // requires discarding the unsubmitted list, keeping the last good picture.
    // No original, unbiased stand-in is ever permitted to reach submission.
    [[nodiscard]] bool finish();
    [[nodiscard]] UpscaleReason reason() const;
    [[nodiscard]] const std::string& detail() const;
    struct Stats {
        unsigned requested = 0, ready = 0, failed = 0;
    };
    [[nodiscard]] Stats stats() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace raysynapse::gpu::d3d12
