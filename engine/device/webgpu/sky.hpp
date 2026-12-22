// SPDX-License-Identifier: MIT
// Quality::sky of the WebGPU Pipeline: a panorama on the far plane. Mirrors d3d12/sky.hpp.
#pragma once

#include "../../materials/sky.hpp"

#include <webgpu/webgpu_cpp.h>

namespace engine::webgpu {

class SkyPass {
  public:
    void create(const wgpu::Device& gpu, const wgpu::ShaderModule& vs, const wgpu::ShaderModule& ps,
                const wgpu::BindGroupLayout& scene, unsigned samples, const materials::SkyPicture& picture) {
        using namespace wgpu;
        const TextureDescriptor image{.label = "Sky picture",
                                      .usage = TextureUsage::TextureBinding | TextureUsage::CopyDst,
                                      .size = {picture.width, picture.height, 1},
                                      .format = TextureFormat::RGB9E5Ufloat,
                                      .mipLevelCount = picture.levels};
        const auto texture = gpu.CreateTexture(&image);
        const auto queue = gpu.GetQueue();
        const auto* texels = picture.rgb9e5.data();
        for (unsigned level = 0; level < picture.levels; ++level) {
            const Extent3D size{std::max(1u, picture.width >> level), std::max(1u, picture.height >> level), 1};
            const TexelCopyTextureInfo out{.texture = texture, .mipLevel = level};
            const TexelCopyBufferLayout rows{.bytesPerRow = size.width * 4, .rowsPerImage = size.height};
            const size_t count = size_t(size.width) * size.height;
            queue.WriteTexture(&out, texels, count * 4, &rows, &size);
            texels += count;
        }
        const BindGroupLayoutEntry sampled{.binding = 0, .visibility = ShaderStage::Fragment,
                                           .texture = {.sampleType = TextureSampleType::Float}};
        const BindGroupLayoutDescriptor schema{.entryCount = 1, .entries = &sampled};
        const auto maps = gpu.CreateBindGroupLayout(&schema);
        const BindGroupEntry entry{.binding = 0, .textureView = texture.CreateView()};
        const BindGroupDescriptor bound{.label = "Sky picture", .layout = maps, .entryCount = 1, .entries = &entry};
        group = gpu.CreateBindGroup(&bound);
        const std::array groups{scene, maps};
        const PipelineLayoutDescriptor layout{.bindGroupLayoutCount = groups.size(), .bindGroupLayouts = groups.data()};
        std::array<ColorTargetState, 2> colors{};
        colors[0].format = colors[1].format = TextureFormat::RGBA16Float;
        const FragmentState fragment{.module = ps, .entryPoint = "psSky", .targetCount = colors.size(),
                                     .targets = colors.data()};
        // Where nothing wrote depth.
        const DepthStencilState equal{.format = TextureFormat::Depth32Float, .depthWriteEnabled = false,
                                      .depthCompare = CompareFunction::Equal};
        const RenderPipelineDescriptor desc{.label = "Sky picture",
                                            .layout = gpu.CreatePipelineLayout(&layout),
                                            .vertex = {.module = vs, .entryPoint = "vsSky"},
                                            .primitive = {.topology = PrimitiveTopology::TriangleList},
                                            .depthStencil = &equal,
                                            .multisample = {.count = samples},
                                            .fragment = &fragment};
        pipeline = gpu.CreateRenderPipeline(&desc);
    }
    [[nodiscard]] bool ready() const { return bool(pipeline); }
    // After the opaque draws, with the scene's group set. Later draws bind their own maps again.
    void draw(const wgpu::RenderPassEncoder& pass, bool reversed) const {
        pass.SetPipeline(pipeline);
        pass.SetBindGroup(1, group);
        pass.Draw(3, 1, reversed ? 3 : 0);
    }

  private:
    wgpu::BindGroup group;
    wgpu::RenderPipeline pipeline;
};

} // namespace engine::webgpu
