#pragma once

#include "context.hpp"
#include <vector>

namespace engine::gpu::d3d12 {
using Pipeline = ComPtr<ID3D12PipelineState>;

class Shader {
  public:
    explicit Shader(const std::filesystem::path& path);
    [[nodiscard]] D3D12_SHADER_BYTECODE code() const { return {content.data(), content.size()}; }

  private:
    std::vector<char> content;
};

D3D12_ROOT_PARAMETER descriptor(D3D12_ROOT_PARAMETER_TYPE type, UINT slot);
D3D12_ROOT_PARAMETER table(const D3D12_DESCRIPTOR_RANGE& range);
D3D12_STATIC_SAMPLER_DESC sampler(UINT slot, D3D12_FILTER filter, D3D12_TEXTURE_ADDRESS_MODE address);
ComPtr<ID3D12RootSignature> signature(ID3D12Device& device, std::span<const D3D12_ROOT_PARAMETER> parameters,
                                      std::span<const D3D12_STATIC_SAMPLER_DESC> samplers);

// Set target formats, optional depth bias and blend policy on the returned
// descriptor before build(). Keep the shader bytecode alive through build().
D3D12_GRAPHICS_PIPELINE_STATE_DESC graphics(ID3D12RootSignature* root, const Shader& vs,
                                            D3D12_SHADER_BYTECODE ps, bool doubleSided,
                                            bool screenPass = false, bool wireframe = false);
Pipeline build(Context& context, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc);
} // namespace engine::gpu::d3d12
