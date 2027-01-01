#include "pipeline.hpp"
#include "../cull.hpp"
#include "../../render/profile.hpp"
#include "../../render/scene.hpp"
#include "cache.hpp"
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <optional>
#include <stdexcept>

namespace engine::gpu::d3d12 {
namespace {
struct Counters {
    std::atomic<std::uint64_t> hits, misses, stores, rejected, evicted, bypassed, failures;
};
constinit Counters counters{};

// The first problem is printed once. Later ones only raise the counter.
void report(const char* reason) noexcept {
    ++counters.failures;
    static constinit std::atomic_flag shown;
    if (!shown.test_and_set())
        std::fprintf(stderr, "Pipeline cache problem. %s. Compiling normally.\n", reason);
}

// Private data slot for the content digest of a root signature or an adapter.
constexpr GUID CONTENT{0x6f0a5c1e, 0x93d4, 0x4b7a, {0xa2, 0x58, 0x1d, 0xc7, 0x3e, 0x90, 0x4b, 0x62}};

std::optional<cache::Digest> attached(ID3D12Object& object) {
    cache::Digest result{};
    auto size = static_cast<UINT>(result.size());
    if (FAILED(object.GetPrivateData(CONTENT, &size, result.data())) || size != result.size())
        return std::nullopt;
    return result;
}

// Hardware identity and user-mode driver version. Kept on the device after the first query.
std::optional<cache::Digest> environment(Context& context) {
    if (const auto known = attached(*context.gpu.Get()))
        return known;
    DXGI_ADAPTER_DESC1 desc{};
    LARGE_INTEGER driver{};
    if (FAILED(context.adapter->GetDesc1(&desc)) ||
        FAILED(context.adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver)))
        return std::nullopt;
    cache::Hasher hash;
    hash.add(desc.VendorId).add(desc.DeviceId).add(desc.SubSysId).add(desc.Revision).add(driver.QuadPart);
    const auto result = hash.finish();
    // Failure only repeats the query on the next build.
    (void)context.gpu->SetPrivateData(CONTENT, static_cast<UINT>(result.size()), result.data());
    return result;
}

// Each add returns false when a pointer is missing. The normal path then reports it.
bool add(cache::Hasher& hash, ID3D12RootSignature* root) {
    hash.add(root != nullptr);
    if (!root)
        return true; // Embedded in the shader bytes, which are hashed in full.
    const auto content = attached(*root);
    if (content)
        hash.raw(*content);
    return content.has_value();
}

bool add(cache::Hasher& hash, const D3D12_SHADER_BYTECODE& code) {
    if (code.BytecodeLength && !code.pShaderBytecode)
        return false;
    hash.sized(code.pShaderBytecode, code.BytecodeLength);
    return true;
}

void add(cache::Hasher& hash, const char* semantic) {
    hash.add(semantic != nullptr);
    if (semantic)
        hash.text(semantic);
}

bool add(cache::Hasher& hash, const D3D12_STREAM_OUTPUT_DESC& stream) {
    if ((stream.NumEntries && !stream.pSODeclaration) || (stream.NumStrides && !stream.pBufferStrides))
        return false;
    hash.add(stream.NumEntries);
    for (UINT i = 0; i < stream.NumEntries; ++i) {
        const auto& entry = stream.pSODeclaration[i];
        add(hash, entry.SemanticName);
        hash.add(entry.Stream).add(entry.SemanticIndex).add(entry.StartComponent);
        hash.add(entry.ComponentCount).add(entry.OutputSlot);
    }
    hash.add(stream.NumStrides);
    for (UINT i = 0; i < stream.NumStrides; ++i)
        hash.add(stream.pBufferStrides[i]);
    hash.add(stream.RasterizedStream);
    return true;
}

bool add(cache::Hasher& hash, const D3D12_INPUT_LAYOUT_DESC& layout) {
    if (layout.NumElements && !layout.pInputElementDescs)
        return false;
    hash.add(layout.NumElements);
    for (UINT i = 0; i < layout.NumElements; ++i) {
        const auto& item = layout.pInputElementDescs[i];
        add(hash, item.SemanticName);
        hash.add(item.SemanticIndex).add(item.Format).add(item.InputSlot).add(item.AlignedByteOffset);
        hash.add(item.InputSlotClass).add(item.InstanceDataStepRate);
    }
    return true;
}

void add(cache::Hasher& hash, const D3D12_DEPTH_STENCILOP_DESC& face) {
    hash.add(face.StencilFailOp).add(face.StencilDepthFailOp).add(face.StencilPassOp).add(face.StencilFunc);
}

// Field by field, so structure padding never enters the key.
bool add(cache::Hasher& hash, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
    hash.text("graphics");
    if (!add(hash, desc.pRootSignature))
        return false;
    for (const auto* code : {&desc.VS, &desc.PS, &desc.DS, &desc.HS, &desc.GS})
        if (!add(hash, *code))
            return false;
    if (!add(hash, desc.StreamOutput) || !add(hash, desc.InputLayout))
        return false;
    hash.add(desc.BlendState.AlphaToCoverageEnable).add(desc.BlendState.IndependentBlendEnable);
    for (const auto& target : desc.BlendState.RenderTarget) {
        hash.add(target.BlendEnable).add(target.LogicOpEnable).add(target.SrcBlend).add(target.DestBlend);
        hash.add(target.BlendOp).add(target.SrcBlendAlpha).add(target.DestBlendAlpha);
        hash.add(target.BlendOpAlpha).add(target.LogicOp).add(target.RenderTargetWriteMask);
    }
    hash.add(desc.SampleMask);
    const auto& raster = desc.RasterizerState;
    hash.add(raster.FillMode).add(raster.CullMode).add(raster.FrontCounterClockwise).add(raster.DepthBias);
    hash.add(raster.DepthBiasClamp).add(raster.SlopeScaledDepthBias).add(raster.DepthClipEnable);
    hash.add(raster.MultisampleEnable).add(raster.AntialiasedLineEnable).add(raster.ForcedSampleCount);
    hash.add(raster.ConservativeRaster);
    const auto& depth = desc.DepthStencilState;
    hash.add(depth.DepthEnable).add(depth.DepthWriteMask).add(depth.DepthFunc).add(depth.StencilEnable);
    hash.add(depth.StencilReadMask).add(depth.StencilWriteMask);
    add(hash, depth.FrontFace);
    add(hash, depth.BackFace);
    hash.add(desc.IBStripCutValue).add(desc.PrimitiveTopologyType).add(desc.NumRenderTargets);
    for (const auto format : desc.RTVFormats)
        hash.add(format);
    hash.add(desc.DSVFormat).add(desc.SampleDesc.Count).add(desc.SampleDesc.Quality);
    hash.add(desc.NodeMask).add(desc.Flags);
    return true;
}

bool add(cache::Hasher& hash, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc) {
    hash.text("compute");
    if (!add(hash, desc.pRootSignature) || !add(hash, desc.CS))
        return false;
    hash.add(desc.NodeMask).add(desc.Flags);
    return true;
}

// Read for every build, so a host can set it any time before creating a renderer.
std::filesystem::path cacheDirectory() {
    constexpr auto name = L"RAYSYNAPSE_PSO_CACHE";
    const auto size = GetEnvironmentVariableW(name, nullptr, 0);
    if (size <= 1)
        return {};
    std::wstring value(size, L'\0');
    const auto written = GetEnvironmentVariableW(name, value.data(), size);
    if (!written || written >= size) {
        report("RAYSYNAPSE_PSO_CACHE changed while it was read");
        return {};
    }
    value.resize(written);
    std::filesystem::path result(std::move(value));
    if (!result.is_absolute()) {
        report("RAYSYNAPSE_PSO_CACHE must be an absolute path");
        return {};
    }
    return result;
}

struct Entry {
    std::filesystem::path directory;
    cache::Digest key{};
    std::vector<std::byte> blob;
};

// Empty when the cache is disabled or this state cannot be keyed. Never throws.
template <class Desc> std::optional<Entry> lookup(Context& context, const Desc& desc) noexcept {
    try {
        Entry entry;
        entry.directory = cacheDirectory();
        if (entry.directory.empty())
            return std::nullopt;
        const auto machine = environment(context);
        if (!machine) {
            report("The GPU driver version is unavailable");
            return std::nullopt;
        }
        cache::Hasher hash;
        hash.text("raysynapse-pso-1").raw(*machine);
        if (desc.CachedPSO.pCachedBlob || desc.CachedPSO.CachedBlobSizeInBytes || !add(hash, desc)) {
            ++counters.bypassed;
            return std::nullopt;
        }
        entry.key = hash.finish();
        auto loaded = cache::load(entry.directory, entry.key);
        if (loaded.status == cache::Load::hit)
            entry.blob = std::move(loaded.blob);
        else if (loaded.status == cache::Load::corrupt) {
            ++counters.rejected;
            if (!cache::discard(entry.directory, entry.key))
                report("A corrupt entry could not be removed");
        } else if (loaded.status == cache::Load::failed)
            report("An entry could not be read");
        return entry;
    } catch (...) {
        report("Lookup failed");
        return std::nullopt;
    }
}

// Validation messages from a failed cache operation must not fail a later normal
// build. Call only when every earlier message has already been reported.
void clearMessages(Context& context) {
    ComPtr<ID3D12InfoQueue> messages;
    if (SUCCEEDED(context.gpu.As(&messages)))
        messages->ClearStoredMessages();
}

void save(Context& context, ID3D12PipelineState& pipeline, const Entry& entry) noexcept {
    try {
        ComPtr<ID3DBlob> blob;
        if (FAILED(pipeline.GetCachedBlob(&blob)) || !blob) {
            clearMessages(context);
            report("The driver returned no cached blob");
            return;
        }
        const auto stored = cache::store(
            entry.directory, entry.key,
            {static_cast<const std::byte*>(blob->GetBufferPointer()), blob->GetBufferSize()});
        if (stored.status == cache::Store::written)
            ++counters.stores;
        else if (stored.status == cache::Store::skipped)
            report("A driver blob is empty or over the size limit");
        else if (stored.status == cache::Store::failed)
            report("An entry could not be written");
        counters.evicted += stored.trimmed.evicted;
        if (!stored.trimmed.complete)
            report("The directory could not be brought within its limits");
    } catch (...) {
        report("Saving failed");
    }
}

HRESULT make(Context& context, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, Pipeline& result) {
    const render::Zone zone("Compile shaders");
    return context.gpu->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&result));
}

HRESULT make(Context& context, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc, Pipeline& result) {
    const render::Zone zone("Compile shaders");
    return context.gpu->CreateComputePipelineState(&desc, IID_PPV_ARGS(&result));
}

template <class Desc> Pipeline create(Context& context, const Desc& desc, std::string_view action) {
    Pipeline result;
    const auto entry = lookup(context, desc);
    if (entry && !entry->blob.empty()) {
        context.diagnostics(); // Report earlier messages before a refusal can clear them.
        auto seeded = desc;
        seeded.CachedPSO = {entry->blob.data(), entry->blob.size()};
        if (SUCCEEDED(make(context, seeded, result))) {
            ++counters.hits;
            context.diagnostics();
            return result;
        }
        clearMessages(context);
        ++counters.rejected;
        if (!cache::discard(entry->directory, entry->key))
            report("A refused entry could not be removed");
        result.Reset();
    }
    const auto hr = make(context, desc, result);
    context.diagnostics();
    check(hr, action);
    if (entry) {
        ++counters.misses;
        save(context, *result.Get(), *entry);
    }
    return result;
}
} // namespace

cache::Stats cache::stats() noexcept {
    return {counters.hits,    counters.misses,   counters.stores,  counters.rejected,
            counters.evicted, counters.bypassed, counters.failures};
}

void identify(ID3D12RootSignature& root, std::span<const std::byte> serialized) {
    if (serialized.empty())
        throw std::invalid_argument("Empty serialized root signature");
    const auto content = cache::digest(serialized);
    // Without the digest build() counts a bypass and compiles normally.
    (void)root.SetPrivateData(CONTENT, static_cast<UINT>(content.size()), content.data());
}

Shader::Shader(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto length = file.tellg();
    if (!file || length < 4 || length > 16 * 1024 * 1024)
        throw std::runtime_error("Missing or invalid DXIL file: " + path.filename().string());
    content.resize(static_cast<size_t>(length));
    file.seekg(0);
    // A DXIL container starts with a mark and states its own length. The device refuses a damaged one with a code alone.
    constexpr size_t LENGTH_AT = 24;
    std::uint32_t stated = 0;
    const bool read = bool(file.read(content.data(), length));
    if (read && content.size() >= LENGTH_AT + sizeof(stated))
        std::memcpy(&stated, content.data() + LENGTH_AT, sizeof(stated));
    if (!std::string_view(content.data(), 4).starts_with("DXBC") || stated != content.size())
        throw std::runtime_error("Damaged DXIL file: " + path.filename().string() + ". Stage the matching .dxil files.");
}

D3D12_ROOT_PARAMETER descriptor(D3D12_ROOT_PARAMETER_TYPE type, UINT slot) {
    D3D12_ROOT_PARAMETER result{};
    result.ParameterType = type;
    result.Descriptor.ShaderRegister = slot;
    return result;
}

D3D12_ROOT_PARAMETER table(const D3D12_DESCRIPTOR_RANGE& range) {
    D3D12_ROOT_PARAMETER result{};
    result.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    result.DescriptorTable = {1, &range};
    return result;
}

D3D12_STATIC_SAMPLER_DESC sampler(UINT slot, D3D12_FILTER filter, D3D12_TEXTURE_ADDRESS_MODE address) {
    D3D12_STATIC_SAMPLER_DESC result{};
    result.Filter = filter;
    result.AddressU = result.AddressV = result.AddressW = address;
    result.MaxAnisotropy = 8;
    result.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    result.MaxLOD = D3D12_FLOAT32_MAX;
    result.ShaderRegister = slot;
    return result;
}

ComPtr<ID3D12RootSignature> signature(ID3D12Device& device, std::span<const D3D12_ROOT_PARAMETER> parameters,
                                      std::span<const D3D12_STATIC_SAMPLER_DESC> samplers) {
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = static_cast<UINT>(parameters.size());
    desc.pParameters = parameters.data();
    desc.NumStaticSamplers = static_cast<UINT>(samplers.size());
    desc.pStaticSamplers = samplers.data();
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ComPtr<ID3DBlob> bytes, error;
    HRESULT result = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &bytes, &error);
    if (FAILED(result) && error)
        throw std::runtime_error(static_cast<const char*>(error->GetBufferPointer()));
    check(result, "Serialize root signature");
    ComPtr<ID3D12RootSignature> root;
    check(
        device.CreateRootSignature(0, bytes->GetBufferPointer(), bytes->GetBufferSize(), IID_PPV_ARGS(&root)),
        "Create root signature");
    identify(*root.Get(), {static_cast<const std::byte*>(bytes->GetBufferPointer()), bytes->GetBufferSize()});
    return root;
}

ComPtr<ID3D12CommandSignature> indirect(ID3D12Device& device, D3D12_INDIRECT_ARGUMENT_TYPE type, UINT stride) {
    const D3D12_INDIRECT_ARGUMENT_DESC what{.Type = type};
    const D3D12_COMMAND_SIGNATURE_DESC desc{stride, 1, &what, 0};
    ComPtr<ID3D12CommandSignature> made;
    check(device.CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&made)), "Create an indirect call");
    return made;
}

ComPtr<ID3D12CommandSignature> indirect(ID3D12Device& device, ID3D12RootSignature& root, UINT parameter) {
    std::array<D3D12_INDIRECT_ARGUMENT_DESC, 2> arguments{};
    arguments[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
    arguments[0].Constant = {parameter, 0, 1};
    arguments[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
    const D3D12_COMMAND_SIGNATURE_DESC desc{sizeof(cull::RootIndexed), UINT(arguments.size()), arguments.data(), 0};
    ComPtr<ID3D12CommandSignature> made;
    check(device.CreateCommandSignature(&desc, &root, IID_PPV_ARGS(&made)), "Create an indirect draw");
    return made;
}

D3D12_GRAPHICS_PIPELINE_STATE_DESC graphics(ID3D12RootSignature* root, const Shader& vs,
                                            D3D12_SHADER_BYTECODE ps, bool doubleSided, bool screenPass,
                                            bool wireframe) {
    using render::Vertex;
    static constexpr D3D12_INPUT_ELEMENT_DESC attributes[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, position),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, normal),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, uv),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TANGENT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Vertex, tangent),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Vertex, color),
         D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = root;
    desc.VS = vs.code();
    desc.PS = ps;
    desc.SampleMask = UINT_MAX;
    desc.SampleDesc.Count = 1;
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    auto& raster = desc.RasterizerState;
    raster.FillMode = wireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
    raster.CullMode = (doubleSided || screenPass) ? D3D12_CULL_MODE_NONE : D3D12_CULL_MODE_BACK;
    raster.FrontCounterClockwise = TRUE;
    raster.DepthClipEnable = TRUE;
    for (auto& target : desc.BlendState.RenderTarget) {
        target.SrcBlend = target.SrcBlendAlpha = D3D12_BLEND_ONE;
        target.DestBlend = target.DestBlendAlpha = D3D12_BLEND_ZERO;
        target.BlendOp = target.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        target.LogicOp = D3D12_LOGIC_OP_NOOP;
        target.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    }
    if (!screenPass) {
        desc.InputLayout = {attributes, static_cast<UINT>(std::size(attributes))};
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
        desc.DSVFormat = DEPTH_FORMAT;
    }
    return desc;
}

Pipeline build(Context& context, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
    return create(context, desc, "Create DXIL graphics pipeline");
}

Pipeline build(Context& context, const D3D12_COMPUTE_PIPELINE_STATE_DESC& desc, std::string_view action) {
    return create(context, desc, action);
}

} // namespace engine::gpu::d3d12
