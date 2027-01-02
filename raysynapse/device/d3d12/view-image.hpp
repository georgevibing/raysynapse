#pragma once

#include "../passes/view-images.hpp"
#include "effects.hpp"
#include <string>
#include <string_view>

namespace raysynapse::gpu::d3d12 {

// D3D12 properties of an image that the scene or the resolve draws into.
struct Drawn {
    bool reverse = false;       // The clear depth is 0.
    bool readableDepth = false; // Shaders read it, which needs a typeless format. Drivers compress typed depth better.
    bool optional = false;      // Returns null without memory instead of throwing.
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE; // Of a colour image.
    NewMemory holds = NewMemory::zeroed;
};
// Clear value of a depth image, at the far plane.
[[nodiscard]] constexpr float emptyDepth(bool reverse) { return reverse ? 0.f : 1.f; }
// The display image is typeless, because materials sample it as sRGB.
[[nodiscard]] inline D3D12_RESOURCE_DESC described(const rhi::ImageDesc& wanted, bool readableDepth = false) {
    auto desc = EffectContext::described(wanted);
    if (wanted.format == rhi::Format::display)
        desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    else if (wanted.format == rhi::Format::depth && !readableDepth)
        desc.Format = DEPTH_FORMAT;
    return desc;
}
[[nodiscard]] inline Resource drawnImage(Context& context, const rhi::ImageDesc& wanted, const Drawn& how) {
    const bool deep = wanted.format == rhi::Format::depth, shown = wanted.format == rhi::Format::display;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = deep ? DEPTH_FORMAT : shown ? OUTPUT_FORMAT : HDR_FORMAT;
    if (deep)
        clear.DepthStencil = {emptyDepth(how.reverse), 0};
    else if (shown)
        clear.Color[3] = 1;
    const auto desc = described(wanted, how.readableDepth);
    const auto state = deep ? D3D12_RESOURCE_STATE_DEPTH_WRITE : how.state;
    const std::string_view label = wanted.label;
    const std::wstring name(label.begin(), label.end());
    return how.optional ? context.tryCreate(desc, state, D3D12_HEAP_TYPE_DEFAULT, name, &clear, how.holds)
                        : context.create(desc, state, D3D12_HEAP_TYPE_DEFAULT, name, &clear, how.holds);
}

// Allocation sizes as the device reports them, including alignment.
class CardSizes final : public passes::view::Sizes {
  public:
    explicit CardSizes(ID3D12Device& device) : gpu(device) {}
    [[nodiscard]] std::uint64_t of(const rhi::ImageDesc& image) const override { return size(described(image)); }
    [[nodiscard]] std::uint64_t of(const Resource& made) const { return made ? size(made->GetDesc()) : 0; }
    [[nodiscard]] std::uint64_t of(const rhi::BufferDesc& buffer) const override { return size(EffectContext::described(buffer)); }

  private:
    ID3D12Device& gpu;
    [[nodiscard]] std::uint64_t size(const D3D12_RESOURCE_DESC& desc) const { return gpu.GetResourceAllocationInfo(0, 1, &desc).SizeInBytes; }
};

} // namespace raysynapse::gpu::d3d12
