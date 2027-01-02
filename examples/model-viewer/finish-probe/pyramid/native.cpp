// SPDX-License-Identifier: MIT
// Schema-3 probe of the bloom pyramid on D3D12, driven by ../pyramid.mjs.
// Uploads each field as the output pass's exposed linear image (RGBA16F), runs the
// production BloomPyramid (raysynapse/device/passes/bloom.hpp, shaders/bloom.slang) and the
// display pass's bloomGlow (glow.slang), and reads the normalized blur back as float.
//   pyramid-probe request.bin response.bin [--debug]
// request:  u32 'PYR3', width, height, count, then count fields of width*height float4.
// response: u32 'PYR3', count, levels, name bytes, driver bytes, then name, driver padded
//           to 4 bytes, then count fields of width*height float4.
#include <raysynapse/device/d3d12/context.hpp>
#include <raysynapse/device/d3d12/effects.hpp>
#include <raysynapse/device/d3d12/pipeline.hpp>
#include <raysynapse/device/passes/bloom.hpp>

#include <DirectXPackedVector.h>
#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace raysynapse::gpu;
using namespace raysynapse::gpu::d3d12;
namespace {
constexpr std::uint32_t MAGIC = 0x33525950; // "PYR3"

int run(int argc, char** argv) {
    const bool debug = argc == 4 && std::string_view(argv[3]) == "--debug";
    if (argc != 3 && !debug)
        throw std::invalid_argument("Usage: pyramid-probe request.bin response.bin [--debug]");
    std::ifstream in(argv[1], std::ios::binary);
    std::uint32_t head[4]{};
    in.read(reinterpret_cast<char*>(head), sizeof(head));
    const auto [magic, width, height, count] = head;
    if (!in || magic != MAGIC || width < 8 || height < 8 || width > 4096 || height > 4096 || count == 0 || count > 4096)
        throw std::invalid_argument("Malformed pyramid request");
    const std::size_t pixels = std::size_t(width) * height;
    std::vector<float> fields(pixels * 4 * count);
    in.read(reinterpret_cast<char*>(fields.data()), std::streamsize(fields.size() * sizeof(float)));
    if (!in || in.peek() != EOF)
        throw std::invalid_argument("Pyramid request length does not match its header");

    Context context({.validate = debug});
    if (context.name.find("RTX 4090") == std::string::npos)
        throw std::runtime_error("Expected the RTX 4090, found " + context.name);
    LARGE_INTEGER umd{};
    check(context.adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd), "Query driver version");
    const auto v = std::uint64_t(umd.QuadPart);
    const std::string driver = std::format("{}.{}.{}.{}", (v >> 48) & 0xFFFF, (v >> 32) & 0xFFFF, (v >> 16) & 0xFFFF,
                                           v & 0xFFFF);
    const auto shaders = std::filesystem::path(argv[0]).parent_path() / "shaders";

    EffectContext effects(context, shaders);
    passes::output::BloomPyramid<EffectContext> bloom;
    bloom.create(effects, 1);
    // The glow pass: OutputFrame at b0, the level sum at t2, mirrored linear s0, result u0.
    D3D12_ROOT_PARAMETER frame{};
    frame.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    frame.Descriptor = {0, 0};
    const D3D12_DESCRIPTOR_RANGE sum{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 2, 0, 0};
    const D3D12_DESCRIPTOR_RANGE result{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 0};
    const std::array params{frame, table(sum), table(result)};
    const std::array samplers{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_MIRROR)};
    const auto root = signature(*context.gpu.Get(), params, samplers);
    const Shader glowCs(shaders / "pyramid-glow.dxil");
    D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
    compute.pRootSignature = root.Get();
    compute.CS = glowCs.code();
    const auto glow = build(context, compute, "Create bloom glow probe");
    Descriptors heap;
    heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2);

    const auto linear = context.create(imageDesc(width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_RESOURCE_FLAG_NONE),
                                       D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_DEFAULT, L"Probe linear");
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT64 uploadBytes = 0;
    const auto linearDesc = linear->GetDesc();
    context.gpu->GetCopyableFootprints(&linearDesc, 0, 1, 0, &layout, nullptr, nullptr, &uploadBytes);
    const auto upload = context.buffer(uploadBytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Probe field");
    const UINT64 resultBytes = pixels * 16;
    // Buffers start in COMMON and are promoted to unordered access by the dispatch.
    const auto output = context.buffer(resultBytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                       L"Probe glow", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    const auto readback = context.buffer(resultBytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Probe readback");
    const auto constants = context.buffer(256, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Probe frame");
    const UINT levels = detail::bloomLevels(width, height);
    {
        std::uint32_t frameData[28]{}; // OutputFrame: five float4, then view and frame.
        frameData[20] = 0;
        frameData[21] = width;
        frameData[22] = height;
        frameData[23] = levels;
        Mapping map(*constants.Get());
        std::memcpy(map.data(), frameData, sizeof(frameData));
    }
    const auto& levelSum = bloom.prepare(effects, 0, {linear}, {width, height});
    context.gpu->CreateShaderResourceView(levelSum.resource.Get(), nullptr, heap.cpu(0));
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.Format = DXGI_FORMAT_UNKNOWN;
    uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    uav.Buffer = {0, UINT(pixels), 16, 0, D3D12_BUFFER_UAV_FLAG_NONE};
    context.gpu->CreateUnorderedAccessView(output.Get(), nullptr, &uav, heap.cpu(1));

    constexpr auto READABLE = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    const auto allocator = context.allocator();
    const auto list = context.commandList(*allocator.Get());
    check(list->Close(), "Close new list");
    std::vector<float> results(fields.size());
    for (std::uint32_t c = 0; c < count; ++c) {
        {
            Mapping map(*upload.Get());
            for (UINT y = 0; y < height; ++y) {
                auto* row = reinterpret_cast<std::uint16_t*>(map.data() + layout.Offset + std::size_t(y) * layout.Footprint.RowPitch);
                for (UINT i = 0; i < width * 4; ++i)
                    row[i] = DirectX::PackedVector::XMConvertFloatToHalf(fields[(c * pixels + std::size_t(y) * width) * 4 + i]);
            }
        }
        check(allocator->Reset(), "Reset allocator");
        check(list->Reset(allocator.Get(), nullptr), "Reset list");
        if (c > 0)
            transition(*list.Get(), *linear.Get(), READABLE, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION to{linear.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
        D3D12_TEXTURE_COPY_LOCATION from{upload.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
        from.PlacedFootprint = layout;
        list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        transition(*list.Get(), *linear.Get(), D3D12_RESOURCE_STATE_COPY_DEST, READABLE);
        EffectContext::Recorder recorder(*list.Get(), effects);
        bloom.record(recorder, 0);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(root.Get());
        list->SetPipelineState(glow.Get());
        list->SetComputeRootConstantBufferView(0, constants->GetGPUVirtualAddress());
        list->SetComputeRootDescriptorTable(1, heap.gpu(0));
        list->SetComputeRootDescriptorTable(2, heap.gpu(1));
        list->Dispatch((width + 7) / 8, (height + 7) / 8, 1);
        transition(*list.Get(), *output.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyBufferRegion(readback.Get(), 0, output.Get(), 0, resultBytes);
        transition(*list.Get(), *output.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        context.wait(context.submit(*list.Get())); // submit closes the list.
        context.diagnostics();
        Mapping map(*readback.Get(), {0, SIZE_T(resultBytes)});
        std::memcpy(results.data() + c * pixels * 4, map.data(), resultBytes);
    }

    std::ofstream out(argv[2], std::ios::binary | std::ios::trunc);
    const std::uint32_t reply[5]{MAGIC, count, levels, std::uint32_t(context.name.size()), std::uint32_t(driver.size())};
    out.write(reinterpret_cast<const char*>(reply), sizeof(reply));
    std::string text = context.name + driver;
    text.resize((text.size() + 3) / 4 * 4, '\0');
    out.write(text.data(), std::streamsize(text.size()));
    out.write(reinterpret_cast<const char*>(results.data()), std::streamsize(results.size() * sizeof(float)));
    if (!out)
        throw std::runtime_error("Failed writing the pyramid response");
    std::cout << context.name << ' ' << driver << ' ' << count << " fields\n";
    return 0;
}
} // namespace

int main(int argc, char** argv) try {
    return run(argc, argv);
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
