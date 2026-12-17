#include "context.hpp"
#include <wincodec.h>
#include <stdexcept>
#include <vector>

namespace engine::gpu::d3d12 {

void Capture::record(Context& device, List& list, ID3D12Resource& surface) {
    const auto desc = surface.GetDesc();
    UINT64 size{};
    device.gpu->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &size);
    staging =
        device.buffer(size, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Display capture");
    D3D12_TEXTURE_COPY_LOCATION target{};
    target.pResource = staging.Get();
    target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    target.PlacedFootprint = layout;
    D3D12_TEXTURE_COPY_LOCATION source{};
    source.pResource = &surface;
    source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    list.CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
}

namespace {
class ComScope {
  public:
    ComScope() {
        const auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (hr == RPC_E_CHANGED_MODE)
            return; // Window's existing STA owns COM.
        check(hr, "Initialize COM for PNG");
        acquired = true;
    }
    ~ComScope() {
        if (acquired)
            CoUninitialize();
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;

  private:
    bool acquired = false;
};
} // namespace

void Capture::save(const std::filesystem::path& path) const {
    const auto& texture = layout.Footprint;
    const auto bytes = staging->GetDesc().Width;
    if (bytes > UINT32_MAX || texture.Format != OUTPUT_FORMAT)
        throw std::runtime_error("Unsupported screenshot layout");
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path());
    const Mapping data(*staging.Get(), {0, bytes});
    const ComScope com;
    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
          "Create WIC factory");
    ComPtr<IWICStream> stream;
    check(factory->CreateStream(&stream), "Create screenshot stream");
    check(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE), "Open screenshot");
    ComPtr<IWICBitmapEncoder> encoder;
    check(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), "Create PNG encoder");
    check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "Initialize PNG");
    ComPtr<IWICBitmapFrameEncode> frame;
    check(encoder->CreateNewFrame(&frame, nullptr), "Create PNG frame");
    check(frame->Initialize(nullptr), "Initialize PNG frame");
    check(frame->SetSize(texture.Width, texture.Height), "Set screenshot size");
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    check(frame->SetPixelFormat(&format), "Set PNG format");
    if (format != GUID_WICPixelFormat32bppBGRA)
        throw std::runtime_error("PNG requires BGRA8");
    // WIC accepts BGRA, while the linear display surface stores sRGB-encoded RGBA.
    // Read one padded row at a time without ever writing into the readback heap.
    std::vector<BYTE> row(texture.Width * 4U);
    for (UINT y = 0; y < texture.Height; ++y) {
        const auto* src = reinterpret_cast<const BYTE*>(data.data()) + size_t(y) * texture.RowPitch;
        for (size_t x = 0; x < row.size(); x += 4) {
            row[x] = src[x + 2];
            row[x + 1] = src[x + 1];
            row[x + 2] = src[x];
            row[x + 3] = src[x + 3];
        }
        check(frame->WritePixels(1, texture.Width * 4U, texture.Width * 4U, row.data()),
              "Write screenshot row");
    }
    check(frame->Commit(), "Commit screenshot frame");
    check(encoder->Commit(), "Commit PNG");
}

} // namespace engine::gpu::d3d12
