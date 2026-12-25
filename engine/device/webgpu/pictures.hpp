#pragma once
// WebGPU textures of Quality::hostPictures, bound as group 2 of host surface programs. The queue keeps
// the order: a write lands after the frames already submitted and before the next.
#include "../pictures.hpp"
#include "scene-pass.hpp"

#include <vector>

namespace engine::webgpu {

class PictureSet {
  public:
    wgpu::BindGroupLayout layout;
    wgpu::BindGroup group;

    void create(const wgpu::Device& device, const wgpu::Queue& queue, std::span<const gpu::HostPicture> pictures) {
        writer = queue;
        const std::array slots{sampled(FIRST), sampled(FIRST + 1)};
        const wgpu::BindGroupLayoutDescriptor d{.label = "Host pictures", .entryCount = slots.size(), .entries = slots.data()};
        layout = device.CreateBindGroupLayout(&d);
        std::array<wgpu::TextureView, gpu::maxHostPictures> views;
        for (unsigned i = 0; i < views.size(); ++i) { // A picture the game did not ask for is one texel of zero.
            const auto shape = i < pictures.size() ? pictures[i] : gpu::HostPicture{1, 1};
            const wgpu::TextureDescriptor image{.label = "Host picture",
                                                .usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
                                                .size = {shape.width, shape.height, 1},
                                                .format = shape.format == gpu::Picture::r8 ? wgpu::TextureFormat::R8Unorm
                                                                                           : wgpu::TextureFormat::RGBA8Unorm};
            shapes.push_back(shape);
            images.push_back(device.CreateTexture(&image));
            views[i] = images.back().CreateView();
        }
        const std::array entries{bind(FIRST, views[0]), bind(FIRST + 1, views[1])};
        const wgpu::BindGroupDescriptor g{.label = "Host pictures", .layout = layout, .entryCount = entries.size(), .entries = entries.data()};
        group = device.CreateBindGroup(&g);
    }
    explicit operator bool() const { return bool(layout); }

    void paint(unsigned picture, const gpu::PictureRect& r, std::span<const std::uint8_t> pixels, unsigned stride) const {
        const wgpu::TexelCopyTextureInfo to{.texture = images.at(picture), .origin = {r.x, r.y, 0}};
        const wgpu::TexelCopyBufferLayout rows{.bytesPerRow = stride * gpu::detail::texelBytes(shapes[picture].format), .rowsPerImage = r.height};
        const wgpu::Extent3D extent{r.width, r.height, 1};
        writer.WriteTexture(&to, pixels.data(), pixels.size(), &rows, &extent);
    }

  private:
    static constexpr unsigned FIRST = 5; // After the terrain layers in the same group. See material.slang.
    wgpu::Queue writer;
    std::vector<gpu::HostPicture> shapes;
    std::vector<wgpu::Texture> images;
};
} // namespace engine::webgpu
