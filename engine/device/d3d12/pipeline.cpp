#include "pipeline.hpp"
#include "../../render/scene.hpp"
#include <fstream>
#include <stdexcept>

namespace engine::gpu::d3d12 {

Shader::Shader(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto length = file.tellg();
    if (!file || length < 4 || length > 16 * 1024 * 1024)
        throw std::runtime_error("Missing or invalid DXIL file: " + path.filename().string());
    content.resize(static_cast<size_t>(length));
    file.seekg(0);
    if (!file.read(content.data(), length))
        throw std::runtime_error("Truncated DXIL file");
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
    return root;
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
    Pipeline result;
    const auto hr = context.gpu->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&result));
    context.diagnostics();
    check(hr, "Create DXIL graphics pipeline");
    return result;
}

} // namespace engine::gpu::d3d12
