// SPDX-License-Identifier: MIT
// Quality::sky of the D3D12 Pipeline: a panorama on the far plane. See docs/sky.md.
#pragma once

#include "../../materials/sky.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"

namespace engine::gpu::d3d12 {

class SkyPass {
  public:
    // The picture takes the place of a material's maps, so each view keeps its root arguments.
    // A material table holds three maps and six lobe maps. All show the picture.
    static constexpr UINT DESCRIPTORS = 9;
    UINT srv = 0; // First of them in each view's heap.

    void create(Context& context, const std::filesystem::path& directory, ID3D12RootSignature& mesh, UINT samples,
                const materials::SkyPicture& picture) {
        texture = uploadLevels(context, picture.width, picture.height, picture.levels, DXGI_FORMAT_R9G9B9E5_SHAREDEXP,
                               std::as_bytes(std::span(picture.rgb9e5)), "sky picture");
        const Shader vs(directory / "sky-vs.dxil"), ps(directory / "sky-ps.dxil");
        auto desc = graphics(&mesh, vs, ps.code(), true, true);
        desc.NumRenderTargets = 2;
        desc.RTVFormats[0] = desc.RTVFormats[1] = HDR_FORMAT;
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL; // Where nothing wrote depth.
        desc.DSVFormat = DEPTH_FORMAT;
        desc.SampleDesc.Count = samples;
        desc.RasterizerState.MultisampleEnable = samples > 1;
        pipeline = build(context, desc);
    }
    [[nodiscard]] bool ready() const { return pipeline != nullptr; }
    void views(ID3D12Device& gpu, const Descriptors& table) const {
        for (UINT i = 0; ready() && i < DESCRIPTORS; ++i)
            gpu.CreateShaderResourceView(texture.Get(), nullptr, table.cpu(srv + i));
    }
    // After the opaque draws, with the scene's root signature, targets and frame constants set.
    void draw(List& list, const Descriptors& table, UINT material, UINT constant, bool reversed) const {
        list.SetGraphicsRootDescriptorTable(material, table.gpu(srv));
        list.SetPipelineState(pipeline.Get());
        list.SetGraphicsRoot32BitConstant(constant, reversed, 0);
        list.DrawInstanced(3, 1, 0, 0);
    }

  private:
    Resource texture;
    Pipeline pipeline;
};

} // namespace engine::gpu::d3d12
