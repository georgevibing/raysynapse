#pragma once

#include "upscaling.hpp"
#include "../upscaling/cloud-inputs.hpp"
#include <array>
#include <filesystem>

namespace engine::webgpu {

// Optional, per-view bridge. No factory is installed unless engine_upscaling is
// linked. The owner keeps the window/loop, scene attachments and frame uniforms.
class UpscalePart {
  public:
    // Share only within one Pipeline/device. Every view retains its own bindings,
    // constants and history; the handle survives target replacement.
    struct Programs {
        virtual ~Programs() = default;
        // After a failure, forgets a download that failed too, so that the next set starts again. False for a usable set.
        [[nodiscard]] virtual bool retire() const = 0;
    };
    using SharedPrograms = std::shared_ptr<Programs>;
    using Extent = gpu::upscaling::Extent;
    using Load = gpu::upscaling::Fsr31::Load;
    using Ticket = gpu::upscaling::Fsr31::Ticket;
    using CloudInputs = gpu::upscaling::CloudInputs<wgpu::TextureView, wgpu::BindGroupEntry>;
    struct Inputs {
        wgpu::Texture color, motion, depth; // Single-sample D-sized scene attachments.
        std::array<wgpu::Buffer, 2> frames; // Existing alternating 1024-byte frame uniforms.
        wgpu::Texture reflection; // Optional physical reflection radiance, before scene shading.
    };
    struct Status {
        enum class State { empty, preparing, ready, failed } state = State::empty;
        bool spatialReady = false;
        bool groupReady = false; // Optional shader group unpacked; camera prewarming may read it.
        Extent render{}, output{}; // Accepted FSR extent only; never a pending request.
        gpu::UpscaleReason reason = gpu::UpscaleReason::notPrepared;
        std::string detail;
        std::uint64_t bytes = 0; // Live plus retired bridge/graph payload, including small state.
    };
    virtual ~UpscalePart() = default;
    virtual void create(const Device&, const Load&, gpu::UpscaleFormatTier,
                        wgpu::TextureFormat displayFormat, bool photometric,
                        const std::filesystem::path& shaderDirectory, SharedPrograms = {}) = 0;
    [[nodiscard]] virtual SharedPrograms sharedPrograms() const = 0;
    // Setup/edit boundary. Prepares allocation-independent spatial bindings even
    // when an FSR allocation was refused. Poll status; never wait on the browser.
    virtual void prepareSpatial(const Inputs&) = 0;
    // Complete replacement, admitted against this view's live+retiring budget.
    // Failure forgets the candidate size and releases SR resources; spatial stays.
    virtual void prepare(Extent render, Extent output, std::uint64_t budgetBytes, bool compositeSnapshot = false) = 0;
    // Sole setup-progress point: call after computing this view's current budget,
    // including other views and retirement. May allocate/compile while preparing.
    // prepareSpatial/prepare record edits; status is a read-only snapshot.
    virtual void progress(std::uint64_t budgetBytes) = 0;
    [[nodiscard]] virtual Status status() = 0;
    // Clear once before scene draws. Only blended camera pipelines attach this
    // RG8 image. Snapshot/composite surround colour readers without replaying geometry.
    virtual void beginMasks(const wgpu::CommandEncoder&) = 0;
    virtual void snapshot(const wgpu::CommandEncoder&, unsigned frameIndex) = 0;
    virtual void composite(const wgpu::CommandEncoder&, unsigned frameIndex) = 0;
    virtual void reflectionMask(const wgpu::CommandEncoder&, unsigned frameIndex) = 0;
    virtual void reflectionSnapshot(const wgpu::CommandEncoder&, unsigned frameIndex) = 0;
    // Called after the sky encodes its existing maps. Empty inputs return true
    // without allocating; changed active inputs cache bind groups once.
    [[nodiscard]] virtual bool prepareClouds(const CloudInputs&) = 0;
    // Before low clouds and before snapshot(). Borrows the one snapshot as a
    // temporary high-cloud picture, leaving it free for subsequent compositors.
    virtual void clouds(const wgpu::CommandEncoder&, bool reset) = 0;
    // Conservative coverage for a compositor with no surface motion, in render pixels.
    virtual void reactive(const wgpu::CommandEncoder&, std::array<unsigned, 4> rectangle) = 0;
    [[nodiscard]] virtual wgpu::TextureView maskView() const = 0;
    // No allocations/compilation. The owner must use the matching accepted size,
    // and call submitted/discarded exactly once for a nonzero returned ticket.
    [[nodiscard]] virtual Ticket encode(const wgpu::CommandEncoder&, gpu::upscaling::fsr31::Constants,
                                        const wgpu::TextureView& target, bool linear, unsigned frameIndex,
                                        const wgpu::BindGroup& exposure) = 0;
    // History-free enlargement directly from existing attachments, even after OOM.
    // Check status().spatialReady before acquiring an output. A stale/not-ready
    // call is a logic error; successful encoding always returns true.
    virtual bool spatial(const wgpu::CommandEncoder&, Extent render, Extent output,
                         const wgpu::TextureView& target, bool linear, unsigned frameIndex,
                         const wgpu::BindGroup& exposure) = 0;
    virtual void submitted(Ticket) = 0;
    virtual void discarded(Ticket) = 0;
    virtual void reset() = 0;
    virtual void release() = 0; // Drop SR histories/bridges, retain prepared programs/spatial bindings.
    // Borrowed for subsequent passes of this view, until prepare/prepareSpatial/
    // release or destruction. RGB is exposed linear Rec.709; alpha is physical
    // axial depth in engine units (zero sky), not the FSR history lock channel.
    [[nodiscard]] virtual wgpu::Texture resultTexture() const = 0;
    [[nodiscard]] virtual wgpu::TextureView resultView() const = 0;
};

inline std::unique_ptr<UpscalePart> (*makeUpscale)() = nullptr;

} // namespace engine::webgpu
