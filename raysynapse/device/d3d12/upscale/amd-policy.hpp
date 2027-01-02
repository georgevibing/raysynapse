#pragma once
#include "vendor-state.hpp"
#include <memory>

namespace raysynapse::gpu::d3d12::upscale::vendor::detail {
struct AmdCoordinates {
    std::array<float, 2> jitterOffset{}, motionScale{};
    bool depthInverted = false;
};
inline bool amdDepthInverted(Depth depth) { return depth == Depth::reversed; }
// AMD upsample subtracts Jitter() from the input pixel position, while
// accumulate samples stableUV + Jitter()/RenderSize(). Its jitter is therefore
// the projected content displacement, not the opposite sample displacement.
// Sources: ffx_fsr3upscaler_upsample.h:307, accumulate.h:110. The API converts
// motion to pixels, then the provider divides by render size (cpp:998-999).
inline AmdCoordinates amdCoordinates(Size render, const std::array<double, 2>& projectedJitter, Depth depth) {
    const std::array scale{float(render.width), float(render.height)};
    return {{float(projectedJitter[0] * double(render.width)), float(projectedJitter[1] * double(render.height))},
            scale, amdDepthInverted(depth)};
}

struct AmdResult {
    Reason reason = Reason::none;
    std::string detail;
    explicit operator bool() const { return reason == Reason::none; }
};
struct AmdProvider {
    std::uint64_t id = 0;
    std::string name;
};
// Version names are opaque vendor display strings. Recognize only the audited
// leading semver families and preserve any suffix in the reported original name.
// A different/ambiguous spelling fails closed until its contract is reviewed.
inline UpscaleActive amdProvider(std::string_view name) {
    if (name.starts_with("FSR ")) name.remove_prefix(4);
    std::array<unsigned, 3> version{};
    for (unsigned part = 0; part < 3; ++part) {
        std::size_t digits = 0;
        while (digits < name.size() && name[digits] >= '0' && name[digits] <= '9') {
            if (digits >= 5) return UpscaleActive::off;
            version[part] = version[part] * 10 + unsigned(name[digits] - '0'); ++digits;
        }
        if (!digits || (digits > 1 && name.front() == '0')) return UpscaleActive::off;
        name.remove_prefix(digits);
        if (part < 2) { if (name.empty() || name.front() != '.') return UpscaleActive::off; name.remove_prefix(1); }
    }
    if (!name.empty()) {
        if (name.front() != ' ' && name.front() != '(') return UpscaleActive::off;
        // A second version in the label is not an unambiguous algorithm identity.
        for (std::size_t i = 1; i < name.size(); ++i)
            if (name[i] == '.' && name[i - 1] >= '0' && name[i - 1] <= '9') return UpscaleActive::off;
    }
    if (version[0] == 3 && version[1] == 1) return UpscaleActive::fsr31Runtime;
    if (version[0] == 4) return UpscaleActive::fsr4;
    return UpscaleActive::off;
}

// Production calls pass through this vendor-free boundary. The recording fake
// uses the identical lifecycle on every platform; native FFX types stay in .cpp.
// Calls retain ownership of native contexts, including failed destruction.
// A create failure leaves handle=0; finish retires any failed partial context.
class AmdCalls {
  public:
    virtual ~AmdCalls() = default;
    virtual Support support(Size) = 0;
    virtual AmdResult estimate(const Settings&, Size, std::uint64_t&) = 0;
    virtual AmdResult create(const Settings&, Size, std::uintptr_t&) = 0;
    virtual AmdResult provider(std::uintptr_t, AmdProvider&) = 0;
    virtual AmdResult requirements(std::uintptr_t, std::uint64_t&) = 0;
    virtual AmdResult dispatch(std::uintptr_t, ID3D12GraphicsCommandList&, const Frame&, bool reset) = 0;
    virtual AmdResult destroy(std::uintptr_t) = 0;
    virtual AmdResult finish() = 0; // No module unload until every context is gone.
    virtual std::uint64_t bytes() const = 0;
};
std::unique_ptr<Adapter> makeAmdTestAdapter(std::unique_ptr<AmdCalls>);
} // namespace raysynapse::gpu::d3d12::upscale::vendor::detail
