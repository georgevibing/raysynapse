#pragma once

#include "context.hpp"
#include <string>

namespace engine::gpu::d3d12 {

void viewport(List& list, UINT width, UINT height);
void checkExtent(UINT width, UINT height);

// An optional flip chain or one offscreen display. Host overlays must release
// any wrapped image references before resizing. RTV slots start at zero.
class Display {
  public:
    void create(Context& context, HWND window, UINT width, UINT height);
    void resize(Context& context, Descriptors& rtvs, UINT width, UINT height,
                const D3D12_CLEAR_VALUE* offscreenClear = nullptr);
    void present(Context& context, bool vsync);
    [[nodiscard]] UINT acquire() const { return swap ? swap->GetCurrentBackBufferIndex() : 0; }
    [[nodiscard]] ID3D12Resource& surface(UINT index) const { return *images[index].Get(); }
    [[nodiscard]] ComPtr<IDXGISwapChain3>& chain() { return swap; }

    // Switch between 8-bit sRGB and FP16 scRGB. Drains the queue when the format changes.
    void encode(Context& context, Descriptors& rtvs, bool hdr);
    [[nodiscard]] bool hdr() const { return format == HDR_FORMAT; }
    struct Capability {
        bool hdr = false;
        float peak = 0; // Nits the display reports, zero if none.
        std::string reason;
    };
    // HDR state of the display that holds most of the window. Refreshes the
    // DXGI factory when the display set changed.
    Capability probe();

  private:
    ComPtr<IDXGISwapChain3> swap;
    std::array<Resource, FRAME_COUNT> images;
    DXGI_FORMAT format = OUTPUT_FORMAT;
    HWND window = nullptr;
    UINT width = 0, height = 0;
    ComPtr<IDXGIFactory6> probing;
};

} // namespace engine::gpu::d3d12
