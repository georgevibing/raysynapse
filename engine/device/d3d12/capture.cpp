#include "context.hpp"
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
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

namespace {
float half(uint16_t bits) {
    const uint32_t sign = uint32_t(bits >> 15) << 31, exponent = (bits >> 10) & 31u, mantissa = bits & 1023u;
    uint32_t out = sign;
    if (exponent == 31)
        out |= 0x7f800000u | (mantissa << 13);
    else if (exponent != 0)
        out |= ((exponent + 112u) << 23) | (mantissa << 13);
    else if (mantissa != 0) {
        const float value = std::ldexp(float(mantissa), -24);
        return sign ? -value : value;
    }
    float value;
    std::memcpy(&value, &out, sizeof(value));
    return value;
}
uint8_t srgbByte(float linear) {
    const float x = std::clamp(linear, 0.f, 1.f);
    const float encoded = x <= .0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.f / 2.4f) - .055f;
    return uint8_t(std::lround(encoded * 255.f));
}
} // namespace

void Capture::save(const std::filesystem::path& path, float paperWhite) const {
    const auto& texture = layout.Footprint;
    const auto bytes = staging->GetDesc().Width;
    const bool hdr = texture.Format == HDR_FORMAT;
    if (bytes > UINT32_MAX || (texture.Format != OUTPUT_FORMAT && !hdr))
        throw std::runtime_error("Unsupported screenshot layout");
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path());
    const Mapping data(*staging.Get(), {0, bytes});
    const auto texel = [&](UINT x, UINT y, UINT c) {
        uint16_t bits;
        std::memcpy(&bits, data.data() + size_t(y) * texture.RowPitch + (size_t(x) * 4 + c) * 2, 2);
        return half(bits);
    };
    if (hdr && path.extension() == ".pfm") {
        // Portable float map: bottom row first, little-endian scale.
        std::ofstream out(path, std::ios::binary);
        out << "PF\n" << texture.Width << ' ' << texture.Height << "\n-1\n";
        std::vector<float> row(size_t(texture.Width) * 3);
        for (UINT y = texture.Height; y-- > 0;) {
            for (UINT x = 0; x < texture.Width; ++x)
                for (UINT c = 0; c < 3; ++c)
                    row[size_t(x) * 3 + c] = texel(x, y, c);
            out.write(reinterpret_cast<const char*>(row.data()), std::streamsize(row.size() * sizeof(float)));
        }
        if (!out)
            throw std::runtime_error("Cannot write " + path.string());
        return;
    }
    if (hdr && !(paperWhite > 0))
        throw std::logic_error("An HDR capture needs the paper white");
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
        if (hdr) {
            // scRGB 1 is 80 nits. Paper white becomes display white.
            const float scale = 80.f / paperWhite;
            for (UINT x = 0; x < texture.Width; ++x) {
                row[x * 4] = srgbByte(texel(x, y, 2) * scale);
                row[x * 4 + 1] = srgbByte(texel(x, y, 1) * scale);
                row[x * 4 + 2] = srgbByte(texel(x, y, 0) * scale);
                row[x * 4 + 3] = 255;
            }
            check(frame->WritePixels(1, texture.Width * 4U, texture.Width * 4U, row.data()), "Write screenshot row");
            continue;
        }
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
