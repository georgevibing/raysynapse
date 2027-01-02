// SPDX-License-Identifier: MIT
// Windowed D3D12 backbuffer capture for test hosts. Makes no DXGI or D3D12
// calls before Pipeline construction, so Streamline starts cleanly first.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wincodec.h>
#include <wrl/client.h>
#undef near
#undef far
#undef small
#include <raysynapse/device/last-pass.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace upscale_host {

struct HiddenWindow {
    HWND handle = nullptr;

    HiddenWindow(unsigned width, unsigned height, const wchar_t* className = L"RaySynapseUpscaleWindow") {
        WNDCLASSW type{};
        type.lpfnWndProc = DefWindowProcW;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = className;
        if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            throw std::runtime_error("Cannot register hidden presentation window class");
        handle = CreateWindowExW(0, type.lpszClassName, L"RaySynapse Upscaling Check", WS_OVERLAPPEDWINDOW,
                                 0, 0, static_cast<int>(width), static_cast<int>(height),
                                 nullptr, nullptr, type.hInstance, nullptr);
        if (!handle)
            throw std::runtime_error("Cannot create hidden presentation window");
    }
    HiddenWindow(const HiddenWindow&) = delete;
    HiddenWindow& operator=(const HiddenWindow&) = delete;
    ~HiddenWindow() {
        if (handle)
            DestroyWindow(handle);
    }
};

// Intercepts the display target's RENDER_TARGET -> PRESENT transition on the
// Pipeline command list right after LastPass::draw, copying the finished
// surface into a temporary readback buffer before Present() can discard it.
class WindowCapture final : public raysynapse::gpu::LastPass {
  public:
    using FrameObserver = void (*)(void*, ID3D12Device&, ID3D12CommandQueue&, const Frame&);

    static inline std::atomic<bool> inCaptureAlloc{false};

    FrameObserver observer = nullptr;
    void* observerUser = nullptr;
    LastPass* chained = nullptr;

    WindowCapture() = default;
    WindowCapture(const WindowCapture&) = delete;
    WindowCapture& operator=(const WindowCapture&) = delete;
    ~WindowCapture() override { stop(); }

    void arm() {
        wantCapture = true;
        captured = false;
        readback.Reset();
        readbackBytes = 0;
    }

    void draw(const Frame& frame) override {
        device = frame.device;
        queue = frame.queue;
        white = frame.white;
        if (observer && frame.device && frame.queue)
            observer(observerUser, *frame.device, *frame.queue, frame);
        if (chained)
            chained->draw(frame);
        if (wantCapture && frame.list && frame.device) {
            installBarrierHook(*frame.list);
            active = this;
            armedList = frame.list;
            captured = false;
            wantCapture = false;
        }
    }

    std::vector<std::uint8_t> save(const std::filesystem::path& path) {
        auto rgba = readPixels();
        writePng(path, layout.Footprint.Width, layout.Footprint.Height, rgba);
        return rgba;
    }

    // Wait for the submitted copy and release the readback buffer immediately.
    std::vector<std::uint8_t> readPixels() {
        struct Reset {
            WindowCapture& self;
            ~Reset() {
                self.readback.Reset();
                self.readbackBytes = 0;
                self.captured = false;
                self.armedList = nullptr;
            }
        } cleanup{*this};

        if (!captured || !readback || !device || !queue)
            throw std::runtime_error("Windowed capture did not observe the display surface transition");

        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
            throw std::runtime_error("Windowed capture fence refused");
        struct EventHandle {
            HANDLE value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            ~EventHandle() {
                if (value)
                    CloseHandle(value);
            }
        } event;
        if (!event.value)
            throw std::runtime_error("Windowed capture event refused");
        if (FAILED(queue->Signal(fence.Get(), 1)) || FAILED(fence->SetEventOnCompletion(1, event.value)))
            throw std::runtime_error("Windowed capture fence signal failed");
        if (WaitForSingleObject(event.value, 5000) != WAIT_OBJECT_0)
            throw std::runtime_error("Windowed capture exceeded five seconds");
        if (FAILED(device->GetDeviceRemovedReason()))
            throw std::runtime_error("Graphics device lost during windowed capture");

        const auto& footprint = layout.Footprint;
        const bool isHdr = footprint.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
        const bool isSdr = footprint.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                           footprint.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        if ((!isHdr && !isSdr) || readbackBytes > UINT32_MAX)
            throw std::runtime_error("Unsupported windowed capture surface format");

        void* mapped = nullptr;
        const D3D12_RANGE readRange{0, static_cast<SIZE_T>(readbackBytes)};
        if (FAILED(readback->Map(0, &readRange, &mapped)) || !mapped)
            throw std::runtime_error("Cannot map windowed capture readback buffer");
        struct Unmap {
            ID3D12Resource* resource;
            ~Unmap() {
                const D3D12_RANGE written{0, 0};
                resource->Unmap(0, &written);
            }
        } unmap{readback.Get()};

        const auto* bytes = static_cast<const std::uint8_t*>(mapped);
        const UINT w = footprint.Width, h = footprint.Height;
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4);
        const float scale = (isHdr && white > 0.f) ? (1.f / white) : 1.f;
        for (UINT y = 0; y < h; ++y) {
            const auto* row = bytes + layout.Offset + static_cast<std::size_t>(y) * footprint.RowPitch;
            auto* dst = rgba.data() + static_cast<std::size_t>(y) * w * 4;
            if (isHdr) {
                for (UINT x = 0; x < w; ++x) {
                    for (UINT c = 0; c < 3; ++c) {
                        std::uint16_t bits = 0;
                        std::memcpy(&bits, row + (static_cast<std::size_t>(x) * 4 + c) * 2, 2);
                        dst[static_cast<std::size_t>(x) * 4 + c] = srgbByte(halfToFloat(bits) * scale);
                    }
                    dst[static_cast<std::size_t>(x) * 4 + 3] = 255;
                }
            } else {
                std::memcpy(dst, row, static_cast<std::size_t>(w) * 4);
            }
        }
        return rgba;
    }

    // Call before destroying Pipeline so no vtable patch or resource outlives it.
    void stop() {
        armedList = nullptr;
        wantCapture = false;
        captured = false;
        readback.Reset();
        readbackBytes = 0;
        device = nullptr;
        queue = nullptr;
        if (active == this)
            active = nullptr;
        if (barrierSlot && realBarrier) {
            DWORD previous = 0;
            if (VirtualProtect(barrierSlot, sizeof(void*), PAGE_READWRITE, &previous)) {
                *barrierSlot = reinterpret_cast<void*>(realBarrier);
                DWORD ignored = 0;
                (void)VirtualProtect(barrierSlot, sizeof(void*), previous, &ignored);
            }
            barrierSlot = nullptr;
            realBarrier = nullptr;
        }
    }

  private:
    using BarrierFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_RESOURCE_BARRIER*);
    static inline BarrierFn realBarrier = nullptr;
    static inline void** barrierSlot = nullptr;
    static inline WindowCapture* active = nullptr;

    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    ID3D12GraphicsCommandList* armedList = nullptr;
    Microsoft::WRL::ComPtr<ID3D12Resource> readback;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT64 readbackBytes = 0;
    float white = 1.f;
    bool wantCapture = false;
    bool captured = false;

    static void installBarrierHook(ID3D12GraphicsCommandList& list) {
        if (barrierSlot)
            return;
        // ID3D12GraphicsCommandList::ResourceBarrier is fixed at COM vtable slot 26.
        void** const entry = &(*reinterpret_cast<void***>(&list))[26];
        DWORD previous = 0;
        if (!VirtualProtect(entry, sizeof(void*), PAGE_READWRITE, &previous))
            throw std::runtime_error("Cannot observe ID3D12GraphicsCommandList::ResourceBarrier");
        realBarrier = reinterpret_cast<BarrierFn>(*entry);
        *entry = reinterpret_cast<void*>(&hookedBarrier);
        barrierSlot = entry;
        DWORD ignored = 0;
        (void)VirtualProtect(entry, sizeof(void*), previous, &ignored);
    }

    static void STDMETHODCALLTYPE hookedBarrier(ID3D12GraphicsCommandList* list, UINT count,
                                                const D3D12_RESOURCE_BARRIER* barriers) {
        if (active && list == active->armedList && count == 1 && barriers &&
            barriers[0].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
            barriers[0].Transition.StateBefore == D3D12_RESOURCE_STATE_RENDER_TARGET &&
            barriers[0].Transition.StateAfter == D3D12_RESOURCE_STATE_PRESENT &&
            barriers[0].Transition.pResource && active->device) {
            active->armedList = nullptr;
            ID3D12Resource* const surface = barriers[0].Transition.pResource;
            const auto desc = surface->GetDesc();
            UINT64 bytes = 0;
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
            active->device->GetCopyableFootprints(&desc, 0, 1, 0, &fp, nullptr, nullptr, &bytes);
            D3D12_RESOURCE_DESC buffer{};
            buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer.Width = bytes;
            buffer.Height = 1;
            buffer.DepthOrArraySize = 1;
            buffer.MipLevels = 1;
            buffer.SampleDesc.Count = 1;
            buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                             D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
            Microsoft::WRL::ComPtr<ID3D12Resource> staging;
            inCaptureAlloc.store(true, std::memory_order_relaxed);
            const HRESULT hr = active->device->CreateCommittedResource(
                &heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                nullptr, IID_PPV_ARGS(&staging));
            inCaptureAlloc.store(false, std::memory_order_relaxed);
            if (SUCCEEDED(hr) && staging) {
                D3D12_RESOURCE_BARRIER toCopy = barriers[0];
                toCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
                realBarrier(list, 1, &toCopy);
                D3D12_TEXTURE_COPY_LOCATION src{};
                src.pResource = surface;
                src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                src.SubresourceIndex = 0;
                D3D12_TEXTURE_COPY_LOCATION dst{};
                dst.pResource = staging.Get();
                dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                dst.PlacedFootprint = fp;
                list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
                D3D12_RESOURCE_BARRIER toPresent = barriers[0];
                toPresent.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
                toPresent.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
                realBarrier(list, 1, &toPresent);
                active->readback = std::move(staging);
                active->layout = fp;
                active->readbackBytes = bytes;
                active->captured = true;
                return;
            }
        }
        realBarrier(list, count, barriers);
    }

    static float halfToFloat(std::uint16_t bits) noexcept {
        const std::uint32_t sign = static_cast<std::uint32_t>(bits >> 15) << 31;
        const std::uint32_t exponent = (bits >> 10) & 31u;
        const std::uint32_t mantissa = bits & 1023u;
        std::uint32_t out = sign;
        if (exponent == 31)
            out |= 0x7f800000u | (mantissa << 13);
        else if (exponent != 0)
            out |= ((exponent + 112u) << 23) | (mantissa << 13);
        else if (mantissa != 0) {
            const float value = std::ldexp(static_cast<float>(mantissa), -24);
            return sign ? -value : value;
        }
        float value = 0.f;
        std::memcpy(&value, &out, sizeof(value));
        return value;
    }

    static std::uint8_t srgbByte(float linear) noexcept {
        const float x = std::clamp(linear, 0.f, 1.f);
        const float encoded = x <= .0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.f / 2.4f) - .055f;
        return static_cast<std::uint8_t>(std::lround(encoded * 255.f));
    }

    static void writePng(const std::filesystem::path& path, UINT w, UINT h,
                         const std::vector<std::uint8_t>& rgba) {
        if (path.has_parent_path())
            std::filesystem::create_directories(path.parent_path());
        struct ComScope {
            bool owned = false;
            ComScope() {
                const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                if (hr == RPC_E_CHANGED_MODE)
                    return;
                if (FAILED(hr))
                    throw std::runtime_error("Cannot initialize COM for PNG capture");
                owned = true;
            }
            ~ComScope() {
                if (owned)
                    CoUninitialize();
            }
        } com;
        const auto ok = [](HRESULT hr, const char* msg) {
            if (FAILED(hr))
                throw std::runtime_error(msg);
        };
        Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
        ok(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
           "Cannot create WIC factory");
        Microsoft::WRL::ComPtr<IWICStream> stream;
        ok(factory->CreateStream(&stream), "Cannot create PNG stream");
        ok(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE), "Cannot open PNG file");
        Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
        ok(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), "Cannot create PNG encoder");
        ok(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "Cannot initialize PNG encoder");
        Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
        ok(encoder->CreateNewFrame(&frame, nullptr), "Cannot create PNG frame");
        ok(frame->Initialize(nullptr), "Cannot initialize PNG frame");
        ok(frame->SetSize(w, h), "Cannot set PNG size");
        WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat32bppBGRA;
        ok(frame->SetPixelFormat(&pixelFormat), "Cannot set PNG pixel format");
        if (pixelFormat != GUID_WICPixelFormat32bppBGRA)
            throw std::runtime_error("PNG encoder requires BGRA8");
        const UINT stride = w * 4U;
        std::vector<BYTE> row(stride);
        for (UINT y = 0; y < h; ++y) {
            const auto* src = rgba.data() + static_cast<std::size_t>(y) * stride;
            for (UINT x = 0; x < stride; x += 4) {
                row[x] = src[x + 2];
                row[x + 1] = src[x + 1];
                row[x + 2] = src[x];
                row[x + 3] = 255;
            }
            ok(frame->WritePixels(1, stride, stride, row.data()), "Cannot write PNG row");
        }
        ok(frame->Commit(), "Cannot commit PNG frame");
        ok(encoder->Commit(), "Cannot commit PNG file");
    }
};

inline std::vector<std::uint8_t> readPngRgba(const std::filesystem::path& path) {
    struct ComScope {
        bool owned = false;
        ComScope() {
            const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (hr == RPC_E_CHANGED_MODE)
                return;
            if (FAILED(hr))
                throw std::runtime_error("Cannot initialize COM for PNG readback");
            owned = true;
        }
        ~ComScope() {
            if (owned)
                CoUninitialize();
        }
    } com;
    const auto ok = [](HRESULT hr, const char* msg) {
        if (FAILED(hr))
            throw std::runtime_error(msg);
    };
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    ok(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
       "Cannot create WIC factory");
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    ok(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder),
       "Cannot open PNG file");
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    ok(decoder->GetFrame(0, &frame), "Cannot read PNG frame");
    UINT w = 0, h = 0;
    ok(frame->GetSize(&w, &h), "Cannot query PNG dimensions");
    if (!w || !h || w > 16384 || h > 16384)
        throw std::runtime_error("Invalid PNG dimensions");
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    ok(factory->CreateFormatConverter(&converter), "Cannot create PNG format converter");
    ok(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                             WICBitmapPaletteTypeCustom),
       "Cannot convert PNG to RGBA8");
    const UINT stride = w * 4u;
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(stride) * h);
    ok(converter->CopyPixels(nullptr, stride, static_cast<UINT>(rgba.size()), rgba.data()),
       "Cannot copy PNG pixels");
    return rgba;
}

inline void requireNonBlankPicture(const std::vector<std::uint8_t>& rgba, const char* label) {
    if (rgba.size() < 4 || (rgba.size() % 4) != 0)
        throw std::runtime_error(std::string(label) + ": invalid picture buffer");
    std::uint8_t low[3]{255, 255, 255}, high[3]{0, 0, 0};
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        for (unsigned c = 0; c < 3; ++c) {
            low[c] = (std::min)(low[c], rgba[i + c]);
            high[c] = (std::max)(high[c], rgba[i + c]);
        }
    }
    if ((std::max)((std::max)(high[0], high[1]), high[2]) <= 8)
        throw std::runtime_error(std::string(label) + ": picture is black");
    if (high[0] - low[0] < 16 && high[1] - low[1] < 16 && high[2] - low[2] < 16)
        throw std::runtime_error(std::string(label) + ": picture is flat");
}

} // namespace upscale_host
