#pragma once

#include "context.hpp"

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

  private:
    ComPtr<IDXGISwapChain3> swap;
    std::array<Resource, FRAME_COUNT> images;
};

} // namespace engine::gpu::d3d12
