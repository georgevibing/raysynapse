#pragma once
// Outlines of the D3D12 Pipeline. Exists only with Quality::outlineSamples. The caller draws the marked
// geometry between begin() and end(), then finish() finds, spreads and shows it over the finished
// picture. The views of a frame share the images. See shaders/outline.slang and docs/outlines.md.

#include "../outline.hpp"
#include "../transport.hpp"
#include "display.hpp"
#include "pipeline.hpp"
#include <array>
#include <cstring>
#include <string>
#include <vector>

namespace engine::gpu::d3d12 {

class OutlinePass {
  public:
    using Sides = std::array<Pipeline, 2>;
    static constexpr UINT SLOTS = 1 + UINT(maxTargets);

    // mesh is the root signature of the shadow page programs, which draw the marks.
    void create(Context& context, const std::filesystem::path& directory, ID3D12RootSignature& mesh,
                std::span<const std::string> shaders, UINT sampleCount) {
        samples = sampleCount;
        folder = directory;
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

        const D3D12_DESCRIPTOR_RANGE reads{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, READS, 0, 0, 0};
        const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), table(reads)};
        root = signature(*context.gpu.Get(), params, {});
        find = screen(context, samples == 4 ? "outline-find4-ps" : "outline-find-ps", DXGI_FORMAT_R8G8_UNORM);
        spread = screen(context, "outline-spread-ps", DXGI_FORMAT_R8G8B8A8_UNORM);
        show = screen(context, "outline-show-ps", OUTPUT_FORMAT);
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SLOTS * FRAME_COUNT * READS);
        targets.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2);
        depths.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        constants = context.buffer(UINT64(SLOTS) * FRAME_COUNT * STRIDE, D3D12_RESOURCE_STATE_GENERIC_READ,
                                   D3D12_HEAP_TYPE_UPLOAD, L"Outline constants");
        const D3D12_RANGE none{};
        void* data = nullptr;
        check(constants->Map(0, &none, &data), "Map outline constants");
        mapped = static_cast<std::byte*>(data);
    }
    [[nodiscard]] bool ready() const { return root != nullptr; }
    [[nodiscard]] UINT64 bytes() const { return detail::outlineBytes(size, samples); }
    void enableHdr(Context& context) {
        if (!showHdr)
            showHdr = screen(context, "outline-show-ps", HDR_FORMAT);
    }

    // Before the list records anything. Larger images than the last ones wait for the GPU once.
    void reserve(Context& context, glm::uvec4 area, glm::uvec2 output, glm::uvec2 largest) {
        const auto next = detail::outlineImage(size, area, output, largest);
        if (next == size)
            return;
        if (marked)
            context.drain();
        size = glm::uvec2(0); // A failed allocation starts again.
        auto shape = imageDesc(next.x, next.y, DXGI_FORMAT_R24G8_TYPELESS, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        shape.SampleDesc.Count = samples;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        marked = context.create(shape, READABLE, D3D12_HEAP_TYPE_DEFAULT, L"Outlined draws", &clear);
        D3D12_DEPTH_STENCIL_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        view.ViewDimension = samples > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
        context.gpu->CreateDepthStencilView(marked.Get(), &view, depths.cpu(0));
        const auto image = [&](DXGI_FORMAT format, UINT index, const wchar_t* label) {
            auto made = context.create(imageDesc(next.x, next.y, format, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), READABLE,
                                       D3D12_HEAP_TYPE_DEFAULT, label);
            context.gpu->CreateRenderTargetView(made.Get(), nullptr, targets.cpu(index));
            return made;
        };
        found = image(DXGI_FORMAT_R8G8_UNORM, 0, L"Outline shapes");
        nearest = image(DXGI_FORMAT_R8G8B8A8_UNORM, 1, L"Outline distances");
        size = next;
    }

    // Binds the depth and stencil image. Returns the constants for the page programs, whose root
    // signature and resources the caller has bound. Mark each run with OMSetStencilRef.
    D3D12_GPU_VIRTUAL_ADDRESS begin(List& list, UINT view, UINT flight, const detail::OutlineWork& work, float packed,
                                    float time) {
        detail::PageFrame page{};
        page.matrix = work.matrix;
        page.motion = {packed, time, 0, 0};
        const auto offset = UINT64(view * FRAME_COUNT + flight) * STRIDE;
        std::memcpy(mapped + offset, &page, sizeof(page));
        transition(list, *marked.Get(), READABLE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        const auto target = depths.cpu(0);
        list.OMSetRenderTargets(0, nullptr, FALSE, &target);
        const D3D12_RECT used{0, 0, LONG(work.area.z), LONG(work.area.w)};
        list.ClearDepthStencilView(target, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 0, 0, 1, &used);
        viewport(list, work.area.z, work.area.w);
        return constants->GetGPUVirtualAddress() + offset;
    }
    [[nodiscard]] const Sides& program(int shader) const { return shader < 0 ? stock : hosts.at(size_t(shader)); }

    // scene is the resolved history of this frame, readable by pixel programs. output is a render target.
    void finish(Context& context, List& list, UINT view, UINT flight, const detail::OutlineWork& work,
                ID3D12Resource& scene, D3D12_CPU_DESCRIPTOR_HANDLE output, float hdrScale) {
        const UINT slot = view * FRAME_COUNT + flight, first = slot * READS;
        auto frame = work.frame;
        frame.other.z = hdrScale;
        std::memcpy(mapped + UINT64(slot) * STRIDE + PASSES, &frame, sizeof(frame));
        const auto read = [&](ID3D12Resource& image, UINT index, DXGI_FORMAT format, UINT plane, bool multi) {
            D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
            desc.Format = format;
            desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            if (multi) {
                desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
            } else {
                desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                desc.Texture2D.MipLevels = 1;
                desc.Texture2D.PlaneSlice = plane;
            }
            context.gpu->CreateShaderResourceView(&image, &desc, heap.cpu(first + index));
        };
        read(*marked.Get(), 0, DXGI_FORMAT_R24_UNORM_X8_TYPELESS, 0, samples > 1);
        read(*marked.Get(), 1, DXGI_FORMAT_X24_TYPELESS_G8_UINT, 1, samples > 1);
        read(scene, 2, HDR_FORMAT, 0, false);
        read(*found.Get(), 3, DXGI_FORMAT_R8G8_UNORM, 0, false);
        read(*nearest.Get(), 4, DXGI_FORMAT_R8G8B8A8_UNORM, 0, false);

        transition(list, *marked.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, READABLE);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetGraphicsRootSignature(root.Get());
        list.SetGraphicsRootConstantBufferView(0, constants->GetGPUVirtualAddress() + UINT64(slot) * STRIDE + PASSES);
        list.SetGraphicsRootDescriptorTable(1, heap.gpu(first));
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const auto draw = [&](ID3D12Resource& image, UINT index, const Pipeline& state) {
            transition(list, image, READABLE, D3D12_RESOURCE_STATE_RENDER_TARGET);
            const auto target = targets.cpu(index);
            list.OMSetRenderTargets(1, &target, FALSE, nullptr);
            list.SetPipelineState(state.Get());
            list.DrawInstanced(3, 1, 0, 0);
            transition(list, image, D3D12_RESOURCE_STATE_RENDER_TARGET, READABLE);
        };
        viewport(list, work.area.z, work.area.w);
        draw(*found.Get(), 0, find);
        draw(*nearest.Get(), 1, spread);
        const D3D12_VIEWPORT place{float(work.area.x), float(work.area.y), float(work.area.z), float(work.area.w), 0, 1};
        const D3D12_RECT cut{LONG(work.area.x), LONG(work.area.y), LONG(work.area.x + work.area.z),
                             LONG(work.area.y + work.area.w)};
        list.RSSetViewports(1, &place);
        list.RSSetScissorRects(1, &cut);
        list.OMSetRenderTargets(1, &output, FALSE, nullptr);
        list.SetPipelineState(hdrScale > 0 ? showHdr.Get() : show.Get());
        list.DrawInstanced(3, 1, 0, 0);
    }

  private:
    static constexpr UINT READS = 5, PASSES = 256, STRIDE = 1024;
    static_assert(sizeof(detail::PageFrame) <= PASSES && PASSES + sizeof(detail::OutlineFrame) <= STRIDE);
    static constexpr auto READABLE = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    Pipeline screen(Context& context, const char* name, DXGI_FORMAT format) const {
        const Shader vs(folder / "outline-vs.dxil"), ps(folder / (std::string(name) + ".dxil"));
        auto desc = graphics(root.Get(), vs, ps.code(), true, true);
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = format;
        if (format == OUTPUT_FORMAT ? std::string_view(name) == "outline-show-ps" : format == HDR_FORMAT) {
            auto& blend = desc.BlendState.RenderTarget[0];
            blend.BlendEnable = TRUE;
            blend.SrcBlend = D3D12_BLEND_SRC_ALPHA;
            blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        }
        return build(context, desc);
    }

    UINT samples = 1;
    std::filesystem::path folder;
    Sides stock;
    std::vector<Sides> hosts; // Quality::shaders order.
    ComPtr<ID3D12RootSignature> root;
    Pipeline find, spread, show, showHdr;
    Descriptors heap, targets, depths;
    Resource constants, marked, found, nearest;
    std::byte* mapped = nullptr;
    glm::uvec2 size{0};
};

} // namespace engine::gpu::d3d12
