#pragma once
// The programs that draw a shape as a shadow page sees it, into the marks of passes/outline.hpp. They exist only with
// Quality::outlineSamples.

#include "../transport.hpp"
#include "pipeline.hpp"
#include <array>
#include <string>
#include <vector>

namespace engine::gpu::d3d12 {

class OutlineMarks {
  public:
    using Sides = std::array<Pipeline, 2>;

    // mesh is the root signature of the shadow page programs, which draw the marks.
    void create(Context& context, const std::filesystem::path& directory, ID3D12RootSignature& mesh,
                std::span<const std::string> shaders, UINT samples) {
        const auto marks = [&](const std::string& vs, const std::string& ps) {
            const Shader vertex(directory / (vs + ".dxil")), pixel(directory / (ps + ".dxil"));
            Sides sides;
            for (size_t side = 0; side < 2; ++side) {
                auto desc = graphics(&mesh, vertex, pixel.code(), side != 0);
                desc.NumRenderTargets = 0;
                desc.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
                desc.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
                desc.SampleDesc.Count = samples;
                desc.RasterizerState.MultisampleEnable = samples > 1;
                auto& test = desc.DepthStencilState;
                test.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                test.StencilEnable = TRUE;
                test.StencilReadMask = test.StencilWriteMask = 0xff;
                test.FrontFace = {D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_REPLACE,
                                  D3D12_COMPARISON_FUNC_ALWAYS};
                test.BackFace = test.FrontFace;
                sides[side] = build(context, desc);
            }
            return sides;
        };
        stock = marks("page-vs", "page-ps");
        for (const auto& name : shaders)
            hosts.push_back(marks(detail::movesVertices(directory, name) ? detail::materialVertexProgram(name, "page") : "page-vs",
                                  detail::materialProgram(name, "page")));
    }
    [[nodiscard]] const Sides& program(int shader) const { return shader < 0 ? stock : hosts.at(size_t(shader)); }

  private:
    Sides stock;
    std::vector<Sides> hosts; // Quality::shaders order.
};

} // namespace engine::gpu::d3d12
