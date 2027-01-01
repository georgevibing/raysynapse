#pragma once

#include "../output.hpp"
#include "context.hpp"
#include <optional>

namespace engine::gpu::d3d12 {

void viewport(List& list, UINT width, UINT height);
void checkExtent(UINT width, UINT height);

// An optional flip chain or one offscreen display. Host overlays must release
// any wrapped image references before resizing. RTV slots start at zero. The
// Context passed to create must outlive this display.
class Display {
  public:
    ~Display();
    void create(Context& context, HWND window, UINT width, UINT height);
    // A size that the card refuses leaves the old images in use.
    void resize(Context& context, Descriptors& rtvs, UINT width, UINT height,
                const D3D12_CLEAR_VALUE* offscreenClear = nullptr);
    void present(Context& context, bool vsync);
    // Context::end() for a device with a display. A window holds the queue until its last image goes.
    void end(Context& context);
    [[nodiscard]] UINT acquire() const { return swap ? swap->GetCurrentBackBufferIndex() : 0; }
    [[nodiscard]] ID3D12Resource& surface(UINT index) const { return *images[index].Get(); }
    [[nodiscard]] ComPtr<IDXGISwapChain3>& chain() { return swap; }

    // Switch between 8-bit sRGB and FP16 scRGB. Drains the queue when the format changes. A change that the card or the
    // window refuses leaves the old images in use.
    void encode(Context& context, Descriptors& rtvs, bool hdr, const D3D12_CLEAR_VALUE& hint);
    [[nodiscard]] bool hdr() const { return format == HDR_FORMAT; }
    // HDR state of the display that holds most of the window, or of the nearest
    // one. Refreshes the DXGI factory when the display set changed. Never
    // throws: a failed query comes back with failed set and the reason.
    detail::DisplayProbe probe() noexcept;

  private:
    [[nodiscard]] HRESULT attach(Context& context, Descriptors& rtvs); // Takes the buffers of the swap chain.
    Context* vendorContext = nullptr; // Context outlives its display.
    ComPtr<IDXGISwapChain3> swap;
    std::array<Resource, FRAME_COUNT> images;
    DXGI_FORMAT format = OUTPUT_FORMAT;
    HWND window = nullptr;
    UINT width = 0, height = 0;
    ComPtr<IDXGIFactory6> probing;
    // The last answer, reused while the factory is current and the window stays on the
    // same monitor. Windows makes the factory stale when displays or their HDR mode change.
    HMONITOR probedMonitor = nullptr;
    std::optional<detail::DisplayProbe> probed;
};

} // namespace engine::gpu::d3d12
