#include "display.hpp"
#include <algorithm>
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

void Display::create(Context& context, HWND owner, UINT w, UINT h) {
    checkExtent(w, h);
    window = owner;
    width = w;
    height = h;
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
    }
}

void Display::resize(Context& context, Descriptors& rtvs, UINT w, UINT h,
                     const D3D12_CLEAR_VALUE* offscreenClear) {
    checkExtent(w, h);
    width = w;
    height = h;
    if (images[0]) {
        context.drain();
        for (auto& image : images)
            image.Reset();
        if (swap)
            check(swap->ResizeBuffers(FRAME_COUNT, width, height, format,
                                      context.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0U),
                  "Resize swap chain");
    }
    // The hint must name the surface format. HDR surfaces start black.
    D3D12_CLEAR_VALUE clear{};
    if (offscreenClear) {
        clear = *offscreenClear;
        clear.Format = format;
        if (format != OUTPUT_FORMAT)
            clear.Color[0] = clear.Color[1] = clear.Color[2] = 0;
    }
    offscreenClear = offscreenClear ? &clear : nullptr;
    const auto display = imageDesc(width, height, format, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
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

void Display::encode(Context& context, Descriptors& rtvs, bool hdr) {
    const auto next = hdr ? HDR_FORMAT : OUTPUT_FORMAT;
    if (next == format)
        return;
    context.drain();
    for (auto& image : images)
        image.Reset();
    format = next;
    if (swap) {
        check(swap->ResizeBuffers(FRAME_COUNT, width, height, format,
                                  context.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0U),
              "Change swap chain format");
        const auto space = hdr ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
        UINT support = 0;
        if (SUCCEEDED(swap->CheckColorSpaceSupport(space, &support)) &&
            (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT))
            check(swap->SetColorSpace1(space), "Set swap chain colour space");
    }
    const D3D12_CLEAR_VALUE black{format, {{0, 0, 0, 1}}};
    resize(context, rtvs, width, height, &black);
}

Display::Capability Display::probe() noexcept try {
    if (!window)
        return {false, 0, "An offscreen display has no monitor"};
    const HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    if (probing && probing->IsCurrent() && probed && monitor == probedMonitor)
        return *probed;
    probed.reset();
    probing.Reset();
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&probing))))
        return {false, 0, "Windows could not list the displays", true};
    RECT box{};
    if (!GetWindowRect(window, &box))
        return {false, 0, "The window has no position"};
    // The display holding most of the window decides, as in the Microsoft D3D12HDR sample.
    ComPtr<IDXGIOutput6> best;
    LONG most = -1;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; probing->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            DXGI_OUTPUT_DESC desc{};
            ComPtr<IDXGIOutput6> six;
            if (FAILED(output->GetDesc(&desc)) || FAILED(output.As(&six)))
                continue;
            const auto& r = desc.DesktopCoordinates;
            const LONG overlap = std::max(0L, std::min(box.right, r.right) - std::max(box.left, r.left)) *
                                 std::max(0L, std::min(box.bottom, r.bottom) - std::max(box.top, r.top));
            if (overlap > most) {
                most = overlap;
                best = six;
            }
        }
    }
    if (!best)
        return {false, 0, "No display output was found", true};
    DXGI_OUTPUT_DESC1 desc{};
    if (FAILED(best->GetDesc1(&desc)))
        return {false, 0, "Windows could not describe the display", true};
    probedMonitor = monitor;
    if (desc.ColorSpace != DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020)
        probed = Capability{false, desc.MaxLuminance,
                            "The display is not in HDR mode. Turn on Use HDR in Windows display settings"};
    else
        probed = Capability{true, desc.MaxLuminance, {}};
    return *probed;
} catch (...) {
    // Only an allocation can fail here. Allocate nothing more: an empty reason and
    // failed set, which the caller words outside this noexcept function.
    Capability failed;
    failed.failed = true;
    return failed;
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
