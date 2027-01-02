#include "display.hpp"
#include "../../render/profile.hpp"
#include <stdexcept>
#include <utility>

namespace raysynapse::gpu::d3d12 {
Display::~Display() {
    if (vendorContext) vendorContext->stopVendors();
}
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

void Display::create(Context& context, HWND owner, UINT w, UINT h) {
    checkExtent(w, h);
    window = owner;
    width = w;
    height = h;
    if (context.presentation()) vendorContext = &context;
    if (window) {
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = w;
        desc.Height = h;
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
        if (auto* vendors = context.presentation()) {
            auto* owned = swap.Detach();
            try { vendors->attach(owned); }
            catch (...) { swap.Attach(owned); throw; }
            swap.Attach(owned);
        }
    }
}

void Display::resize(Context& context, Descriptors& rtvs, UINT w, UINT h,
                     const D3D12_CLEAR_VALUE* offscreenClear) {
    checkExtent(w, h);
    if (!swap) {
        // Release the old image only after the new one exists.
        auto next = context.create(imageDesc(w, h, format, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_RESOURCE_STATE_PRESENT,
                                   D3D12_HEAP_TYPE_DEFAULT, L"Offscreen display", offscreenClear);
        if (images[0])
            context.drain();
        images[0] = std::move(next);
        context.gpu->CreateRenderTargetView(images[0].Get(), nullptr, rtvs.cpu(0));
    } else {
        if (images[0]) {
            context.drain();
            for (auto& image : images)
                image.Reset();
            const auto resized = swap->ResizeBuffers(FRAME_COUNT, w, h, format, context.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0U);
            if (FAILED(resized))
                (void)attach(context, rtvs); // ResizeBuffers failed and keeps the old buffers.
            check(resized, "Resize swap chain");
        }
        check(attach(context, rtvs), "Get display buffer");
    }
    width = w;
    height = h;
}

void Display::end(Context& context) {
    try {
        context.end();
    } catch (const gpu::DeviceLost&) {
        if (!vendorContext) {
            for (auto& image : images)
                image.Reset();
            swap.Reset();
        }
        throw;
    }
}

HRESULT Display::attach(Context& context, Descriptors& rtvs) {
    for (UINT i = 0; i < FRAME_COUNT; ++i) {
        if (const auto found = swap->GetBuffer(i, IID_PPV_ARGS(&images[i])); FAILED(found))
            return found;
        context.gpu->CreateRenderTargetView(images[i].Get(), nullptr, rtvs.cpu(i));
    }
    return S_OK;
}

void Display::encode(Context& context, Descriptors& rtvs, bool hdr, const D3D12_CLEAR_VALUE& hint) {
    const auto next = hdr ? HDR_FORMAT : OUTPUT_FORMAT;
    if (next == format)
        return;
    const auto change = [&](DXGI_FORMAT to) {
        const auto kept = std::exchange(format, to);
        try {
            resize(context, rtvs, width, height, &hint);
        } catch (...) {
            format = kept; // Format of the images that resize() left in use.
            throw;
        }
    };
    const auto before = format;
    change(next);
    if (!swap)
        return;
    const auto space = hdr ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    UINT support = 0;
    if (FAILED(swap->CheckColorSpaceSupport(space, &support)) || !(support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT))
        return;
    if (const auto set = swap->SetColorSpace1(space); FAILED(set)) {
        change(before);
        check(set, "Set swap chain colour space");
    }
}

detail::DisplayProbe Display::probe() noexcept {
    if (!window)
        return {.reason = "An offscreen display has no monitor"};
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    if (probing && probing->IsCurrent() && probed && monitor == probedMonitor)
        return *probed;
    probed.reset();
    probing.Reset();
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&probing))))
        return {.reason = "Windows could not list the displays", .failed = true};
    ComPtr<IDXGIOutput6> nearest;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; !nearest && SUCCEEDED(probing->EnumAdapters1(a, &adapter)); ++a) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; !nearest && SUCCEEDED(adapter->EnumOutputs(o, &output)); ++o) {
            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(output->GetDesc(&desc)) && desc.Monitor == monitor)
                output.As(&nearest);
        }
    }
    if (!nearest)
        return {.reason = "No display output was found", .failed = true};
    DXGI_OUTPUT_DESC1 desc{};
    if (FAILED(nearest->GetDesc1(&desc)))
        return {.reason = "Windows could not describe the display", .failed = true};
    probedMonitor = monitor;
    const bool hdr = desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    probed = detail::DisplayProbe{
        .hdr = hdr,
        .peak = desc.MaxLuminance,
        .reason = hdr ? "" : "The display is not in HDR mode. Turn on Use HDR in Windows display settings"};
    return *probed;
}

void Display::present(Context& context, bool vsync) {
    if (!swap) {
        if (auto* vendors = context.presentation()) vendors->presented();
        return;
    }
    const auto flags = (!vsync && context.tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0U;
    render::Zone showing("Show the picture", render::ZoneKind::wait);
    const auto hr = swap->Present(vsync ? 1U : 0U, flags);
    showing.end();
    if (FAILED(hr)) {
        context.diagnostics();
        check(context.gpu->GetDeviceRemovedReason(), "Present device status");
        check(hr, "Present");
    }
    if (auto* vendors = context.presentation()) vendors->presented();
}

} // namespace raysynapse::gpu::d3d12
