#pragma once

#include "upscale/steps.hpp"
#include "upscale/vendor.hpp"

namespace raysynapse::gpu::d3d12 {

// Optional per-view bridge. No factory is installed in a game which does not
// prepare upscaling. Preparation runs between frames, before Slot::begin.
class UpscalePart {
  public:
    using Extent = upscaling::Extent;
    struct Ticket { std::uint64_t value = 0; };
    using Picture = passes::upscale::Picture;
    using Inputs = passes::upscale::Scene<EffectContext>;
    struct Status : passes::bridge::Status {
        UpscaleActive provider = UpscaleActive::off;
    };
    virtual ~UpscalePart() = default;
    virtual void prepareSpatial(const Inputs&) = 0;
    virtual void prepare(Extent, Extent, std::uint64_t budgetBytes, bool compositeSnapshot = false) = 0;
    // Steps that the frame records around the scene for the active upscaler. The spatial filter uses spatial() below.
    [[nodiscard]] virtual UpscaleSteps& steps() = 0;
    // Call once before the scene, which renders into its colour, its motion and the mask until the upscaler reads them.
    void begin(List& list) {
        static constexpr glm::vec4 nothing{};
        auto& around = steps();
        transition(list, *around.own(Picture::mask).resource.Get(), UpscaleLoans::REST, D3D12_RESOURCE_STATE_RENDER_TARGET);
        around.at.scene = D3D12_RESOURCE_STATE_RENDER_TARGET;
        around.begin(list, {.view = maskView(), .background = &nothing});
    }
    // Null while no upscaler is active. The transport stores mirror motion there until the upscaler overwrites it.
    [[nodiscard]] ID3D12Resource* result() {
        const auto* const found = steps().picture(Picture::result);
        return found ? found->resource.Get() : nullptr;
    }
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE resultView() { return steps().at.target(Picture::result).view; }
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE maskView() { return steps().at.target(Picture::mask).view; }
    virtual void prepareVendor(upscale::vendor::Adapter&, const upscale::vendor::Settings&, std::uint64_t, bool = false) {}
    virtual const upscale::vendor::Selection* vendorSelection() const noexcept { return nullptr; }
    virtual bool vendorActive() const noexcept { return false; }
    struct VendorProgress {
        bool transferSubmitted = false, sceneClosed = false, vendorSubmitted = false, sceneSubmitted = false;
    };
    // Once evaluation succeeds, submit scene input, then the isolated provider list. Reset the
    // original list (never its allocator) for the caller's display commands.
    // False leaves display untouched; all submitted fences remain in Context.
    virtual bool evaluateVendor(List&, ID3D12CommandAllocator&, upscale::vendor::Frame, const EffectContext::Source&, UINT,
                                VendorProgress* = nullptr, List* = nullptr) { return false; }
    virtual Status status() = 0;
    virtual std::uint64_t bytes() const noexcept = 0;
    virtual std::uint64_t vendorBytes() const noexcept { return 0; }
    // Scene color/motion enter and leave PIXEL_SHADER_RESOURCE; depth enters
    // and leaves DEPTH_WRITE. Target is already RENDER_TARGET. All heaps/root
    // bindings are private; the caller rebinds its own before subsequent draws.
    // Exposure borrows the output pass's previous adapted state; only a linear
    // finish reads it.
    virtual Ticket encode(List&, upscaling::fsr31::Constants, const EffectContext::Source& frame,
                          D3D12_CPU_DESCRIPTOR_HANDLE target, bool linear, const EffectContext::Source& exposure) = 0;
    virtual void spatial(List&, Extent render, Extent output, const EffectContext::Source& frame,
                         D3D12_CPU_DESCRIPTOR_HANDLE target, bool linear, const EffectContext::Source& exposure) = 0;
    // Call one of these for each list that contains an encode, before the next encode. A stale ticket throws.
    virtual void submitted(Ticket) = 0;
    virtual void discarded(Ticket) = 0;
    virtual void release() = 0;
    virtual void reset() = 0;
};

// One prepared bundle per Pipeline/device generation, retained across target
// replacement. Immutable program/support results are shared; each makeView()
// owns its images/history. Future vendor providers keep their device session
// and queried support here, and their view context in the returned part.
class UpscaleShared {
  public:
    virtual ~UpscaleShared() = default;
    // A cached preparation refusal still creates a view with the same reason
    // and an independent spatial fallback when its programs are available.
    [[nodiscard]] virtual std::unique_ptr<UpscalePart> makeView() const = 0;
    [[nodiscard]] virtual const UpscalePrograms& programs() const = 0;
};
inline std::shared_ptr<const UpscaleShared> (*makeUpscale)(Context&, EffectContext&, const std::filesystem::path&, bool photometric) = nullptr;

} // namespace raysynapse::gpu::d3d12
