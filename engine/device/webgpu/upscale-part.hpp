#pragma once

#include "effects.hpp"
#include "../upscaling/cloud-inputs.hpp"
#include "../upscaling/fsr31.hpp"
#include "../upscaling/plan.hpp"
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
    struct Ticket { std::uint64_t value = 0; };
    using Source = EffectContext::Source;
    using CloudInputs = gpu::upscaling::CloudInputs<Source, Source>;
    struct Inputs {
        wgpu::Texture color, motion, depth; // Single-sample D-sized scene attachments.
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
    // The shaders come from `shaderDirectory` once their group is there. The context has to load them from it too.
    virtual void create(const Device&, EffectContext&, gpu::UpscaleFormatTier, bool photometric,
                        const std::filesystem::path& shaderDirectory, SharedPrograms = {}) = 0;
    [[nodiscard]] virtual SharedPrograms sharedPrograms() const = 0;
    // Setup/edit boundary. Prepares the allocation-independent spatial filter even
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
    // The steps of passes/upscale.hpp around the scene, in the order of bridge::Masks. `frame` holds the constants of the
    // scene. The first one clears the masks, which only blended camera pipelines attach.
    virtual void beginMasks(const wgpu::CommandEncoder&) = 0;
    virtual void reflections(const wgpu::CommandEncoder&, const Source& frame) = 0;
    // After the sky has encoded its maps. False if this view has no place for its high clouds.
    [[nodiscard]] virtual bool take(const CloudInputs&) = 0;
    virtual void clouds(const wgpu::CommandEncoder&, bool cut) = 0;
    virtual void snapshot(const wgpu::CommandEncoder&, const Source& frame) = 0;
    virtual void composite(const wgpu::CommandEncoder&, const Source& frame) = 0;
    virtual void coverage(const wgpu::CommandEncoder&, const Source& frame, const gpu::detail::VolumeFrame& smoke) = 0;
    virtual void remember(const wgpu::CommandEncoder&) = 0;
    [[nodiscard]] virtual wgpu::TextureView maskView() const = 0;
    // No allocations/compilation. The owner must use the matching accepted size,
    // and call submitted/discarded exactly once for a nonzero returned ticket.
    [[nodiscard]] virtual Ticket encode(const wgpu::CommandEncoder&, gpu::upscaling::fsr31::Constants,
                                        const wgpu::TextureView& target, bool linear, const Source& frame,
                                        const Source& exposure) = 0;
    // History-free enlargement directly from existing attachments, even after OOM.
    // Check status().spatialReady before acquiring an output. A stale/not-ready
    // call is a logic error; successful encoding always returns true.
    virtual bool spatial(const wgpu::CommandEncoder&, Extent render, Extent output,
                         const wgpu::TextureView& target, bool linear, const Source& frame,
                         const Source& exposure) = 0;
    virtual void submitted(Ticket) = 0;
    virtual void discarded(Ticket) = 0;
    virtual void reset() = 0;
    virtual void release() = 0; // Drop SR histories/bridges, retain prepared programs and the spatial filter.
    // Borrowed for subsequent passes of this view, until prepare/prepareSpatial/
    // release or destruction. RGB is exposed linear Rec.709; alpha is physical
    // axial depth in engine units (zero sky), not the FSR history lock channel.
    [[nodiscard]] virtual wgpu::Texture resultTexture() const = 0;
    [[nodiscard]] virtual wgpu::TextureView resultView() const = 0;
};

inline std::unique_ptr<UpscalePart> (*makeUpscale)() = nullptr;

} // namespace engine::webgpu
