#pragma once
// Outlines of the WebGPU Pipeline. Mirrors d3d12/outline.hpp and exists only with
// Quality::outlineSamples. The caller draws the marked geometry into the pass that encode() opens. The
// rest finds, spreads and shows it over the finished picture. See shaders/outline.slang.

#include "scene-pass.hpp"
#include "../outline.hpp"
#include "timing.hpp"
#include <array>
#include <functional>
#include <utility>

namespace engine::webgpu {

class OutlinePass {
  public:
    static constexpr auto MARKS = wgpu::TextureFormat::Depth24PlusStencil8;
    static constexpr auto SHAPES = wgpu::TextureFormat::RG8Unorm;
    static constexpr auto DISTANCES = wgpu::TextureFormat::RGBA8Unorm;
    using MakeImage = std::function<Image(wgpu::Extent3D, wgpu::TextureFormat, unsigned samples)>;

    struct Programs {
        Prepared find, spread, show, showHdr;
    };
    wgpu::BindGroupLayout findLayout, spreadLayout, showLayout;

    void create(const Device& device, unsigned sampleCount) {
        using namespace wgpu;
        gpu = device;
        samples = sampleCount;
        const auto image = [&](unsigned id, TextureSampleType type, bool multi = false) {
            return BindGroupLayoutEntry{.binding = id, .visibility = FRAGMENT,
                                        .texture = {.sampleType = type, .multisampled = multi}};
        };
        const auto make = [&](std::initializer_list<BindGroupLayoutEntry> entries) {
            const BindGroupLayoutDescriptor desc{.entryCount = entries.size(), .entries = entries.begin()};
            return gpu.CreateBindGroupLayout(&desc);
        };
        constexpr auto real = TextureSampleType::UnfilterableFloat;
        findLayout = make({uniform(0, FRAGMENT), image(1, real, samples > 1), image(2, TextureSampleType::Uint, samples > 1),
                           image(3, real)});
        spreadLayout = make({uniform(0, FRAGMENT), image(4, real)});
        showLayout = make({uniform(0, FRAGMENT), image(4, real), image(5, real)});
        for (auto& turn : turns) {
            const BufferDescriptor page{.label = "Outline", .usage = BufferUsage::Uniform | BufferUsage::CopyDst, .size = sizeof(gpu::detail::PageFrame)};
            const BufferDescriptor passes{.label = "Outline", .usage = page.usage, .size = sizeof(gpu::detail::OutlineFrame)};
            turn.page = gpu.CreateBuffer(&page);
            turn.passes = gpu.CreateBuffer(&passes);
        }
    }
    [[nodiscard]] bool ready() const { return bool(findLayout); }
    [[nodiscard]] std::uint64_t bytes() const { return gpu::detail::outlineBytes(size, samples); }
    Programs programs;

    // Queue writes come before the submission of this encoder. `marks` draws the runs with the group of
    // the page constants it is handed. scene is the resolved history of this frame.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder, const gpu::detail::OutlineWork& work,
                float packed, float time, glm::uvec2 outputSize, glm::uvec2 largest, const wgpu::TextureView& scene,
                const wgpu::TextureView& output, bool hdr, const MakeImage& image,
                const std::function<void(const wgpu::RenderPassEncoder&, const wgpu::Buffer&)>& marks) {
        using namespace wgpu;
        reserve(work.area, outputSize, largest, image);
        // The last frames may still read theirs, and a write to those would hold this frame back.
        now = (now + 1) % unsigned(turns.size());
        const auto& turn = turns[now];
        gpu::detail::PageFrame page{};
        page.matrix = work.matrix;
        page.motion = {packed, time, 0, 0};
        queue.WriteBuffer(turn.page, 0, &page, sizeof(page));
        queue.WriteBuffer(turn.passes, 0, &work.frame, sizeof(work.frame));

        const RenderPassDepthStencilAttachment target{.view = marked.view,
                                                      .depthLoadOp = LoadOp::Clear,
                                                      .depthStoreOp = StoreOp::Store,
                                                      .depthClearValue = 0,
                                                      .stencilLoadOp = LoadOp::Clear,
                                                      .stencilStoreOp = StoreOp::Store};
        const RenderPassDescriptor drawing{.label = "Outlined draws", .depthStencilAttachment = &target};
        auto pass = beginPass(encoder, drawing);
        pass.SetViewport(0, 0, float(work.area.z), float(work.area.w), 0, 1);
        pass.SetScissorRect(0, 0, work.area.z, work.area.w);
        marks(pass, turn.page);
        pass.End();

        const auto screen = [&](const char* label, const TextureView& to, bool keep, const Prepared& program,
                                const BindGroup& inputs, glm::uvec4 area) {
            const auto color = attachment(to, keep);
            const RenderPassDescriptor desc{.label = label, .colorAttachmentCount = 1, .colorAttachments = &color};
            auto commands = beginPass(encoder, desc);
            commands.SetViewport(float(area.x), float(area.y), float(area.z), float(area.w), 0, 1);
            commands.SetScissorRect(area.x, area.y, area.z, area.w);
            commands.SetPipeline(program);
            commands.SetBindGroup(0, inputs);
            commands.Draw(3);
            commands.End();
        };
        const glm::uvec4 local(0, 0, work.area.z, work.area.w);
        screen("Outline shapes", found.view, false, programs.find,
               group(findLayout, {bind(0, turn.passes), bind(1, depthView), bind(2, stencilView), bind(3, scene)}), local);
        screen("Outline distances", nearest.view, false, programs.spread,
               group(spreadLayout, {bind(0, turn.passes), bind(4, found.view)}), local);
        screen("Outlines", output, true, hdr ? programs.showHdr : programs.show,
               group(showLayout, {bind(0, turn.passes), bind(4, found.view), bind(5, nearest.view)}), work.area);
    }

  private:
    void reserve(glm::uvec4 area, glm::uvec2 output, glm::uvec2 largest, const MakeImage& image) {
        const auto next = gpu::detail::outlineImage(size, area, output, largest);
        if (next == size)
            return;
        const wgpu::Extent3D extent{next.x, next.y, 1};
        const std::array fresh{image(extent, MARKS, samples), image(extent, SHAPES, 1), image(extent, DISTANCES, 1)};
        for (const auto* old : {&marked, &found, &nearest})
            gpu.retire(old->texture);
        marked = fresh[0], found = fresh[1], nearest = fresh[2];
        const wgpu::TextureViewDescriptor depth{.aspect = wgpu::TextureAspect::DepthOnly},
            stencil{.aspect = wgpu::TextureAspect::StencilOnly};
        depthView = marked.texture.CreateView(&depth);
        stencilView = marked.texture.CreateView(&stencil);
        size = next;
    }
    wgpu::BindGroup group(const wgpu::BindGroupLayout& layout, std::initializer_list<wgpu::BindGroupEntry> entries) const {
        const wgpu::BindGroupDescriptor desc{.layout = layout, .entryCount = entries.size(), .entries = entries.begin()};
        return gpu.CreateBindGroup(&desc);
    }

    struct Turn {
        wgpu::Buffer page, passes;
    };
    std::array<Turn, 4> turns;
    unsigned now = 0, samples = 1;
    Device gpu;
    Image marked, found, nearest;
    wgpu::TextureView depthView, stencilView;
    glm::uvec2 size{0};
};

} // namespace engine::webgpu
