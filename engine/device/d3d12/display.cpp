#include "display.hpp"
#include <stdexcept>

namespace engine::gpu::d3d12 {
void viewport(List& list, UINT width, UINT height) {
    const D3D12_VIEWPORT screen{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    const D3D12_RECT rect{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    list.RSSetViewports(1, &screen);
    list.RSSetScissorRects(1, &rect);
}

void checkExtent(UINT width, UINT height) {
    if (!width || !height || width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        throw std::invalid_argument("Invalid render extent");
}

void Display::create(Context& context, HWND window, UINT width, UINT height) {
    checkExtent(width, height);
    if (window) {
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = OUTPUT_FORMAT;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = FRAME_COUNT;
        desc.SampleDesc.Count = 1;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Flags = context.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0U;
        ComPtr<IDXGISwapChain1> chain;
        check(context.factory->CreateSwapChainForHwnd(context.queue.Get(), window, &desc, nullptr, nullptr,
                                                      &chain),
              "Create swap chain");
        check(context.factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER), "Set window mode");
        check(chain.As(&swap), "Query flip-model swap chain");
    }
}

void Display::resize(Context& context, Descriptors& rtvs, UINT width, UINT height,
                     const D3D12_CLEAR_VALUE* offscreenClear) {
    checkExtent(width, height);
    if (images[0]) {
        context.drain();
        for (auto& image : images)
            image.Reset();
        if (swap)
            check(swap->ResizeBuffers(FRAME_COUNT, width, height, OUTPUT_FORMAT,
                                      context.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0U),
                  "Resize swap chain");
    }
    const auto display = imageDesc(width, height, OUTPUT_FORMAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    if (swap) {
        for (UINT i = 0; i < FRAME_COUNT; ++i) {
            check(swap->GetBuffer(i, IID_PPV_ARGS(&images[i])), "Get display buffer");
            context.gpu->CreateRenderTargetView(images[i].Get(), nullptr, rtvs.cpu(i));
        }
    } else {
        images[0] = context.create(display, D3D12_RESOURCE_STATE_PRESENT, D3D12_HEAP_TYPE_DEFAULT,
                                   L"Offscreen display", offscreenClear);
        context.gpu->CreateRenderTargetView(images[0].Get(), nullptr, rtvs.cpu(0));
    }
}

void Display::present(Context& context, bool vsync) {
    if (!swap)
        return;
    const auto flags = (!vsync && context.tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0U;
    const auto hr = swap->Present(vsync ? 1U : 0U, flags);
    if (FAILED(hr)) {
        context.diagnostics();
        check(context.gpu->GetDeviceRemovedReason(), "Present device status");
        check(hr, "Present");
    }
}

} // namespace engine::gpu::d3d12
