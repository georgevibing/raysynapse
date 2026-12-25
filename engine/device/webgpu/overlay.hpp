#pragma once

// HUD composition shared by the forward Device and the HDR Pipeline. Header
// only. Bind groups are cached per source and created on first use.

#include "scene-pass.hpp"
#include "../hud.hpp"
#include "timing.hpp"
#include <array>
#include <bit>
#include <stdexcept>
#include <vector>

namespace engine::webgpu {

class HudPass {
  public:
    [[nodiscard]] bool ready() const { return bool(state); }

    void create(const Device& device, const wgpu::Queue& queue, const wgpu::ShaderModule& vs,
                const wgpu::ShaderModule& ps) {
        using namespace wgpu;
        gpu = device;
        frameLayout =
            makeLayout({uniform(0, ShaderStage::Vertex), storage(1, ShaderStage::Vertex), sampler(2)});
        textureLayout = makeLayout({sampled(0)});
        const std::array layouts{frameLayout, textureLayout};
        const PipelineLayoutDescriptor shape{.bindGroupLayoutCount = layouts.size(),
                                             .bindGroupLayouts = layouts.data()};
        const auto pipelineLayout = gpu.CreatePipelineLayout(&shape);
        vertexModule = vs;
        pixelModule = ps;
        layout = pipelineLayout;
        auto nextState = makeState(OUTPUT);
        const BufferDescriptor constants{.label = "HUD", .usage = BufferUsage::Uniform | BufferUsage::CopyDst, .size = 16};
        for (auto& set : sets)
            set.frame = gpu.CreateBuffer(&constants);
        const SamplerDescriptor linear{.magFilter = FilterMode::Linear, .minFilter = FilterMode::Linear,
                                       .mipmapFilter = MipmapFilterMode::Linear};
        clamp = gpu.CreateSampler(&linear);
        // Untextured batches sample white. The shader ignores it, but the group must be bound.
        const TextureDescriptor white{.label = "Empty image", .usage = TextureUsage::TextureBinding | TextureUsage::CopyDst,
                                      .dimension = TextureDimension::e2D,
                                      .size = {1, 1, 1},
                                      .format = TextureFormat::RGBA8Unorm};
        const auto texture = gpu.CreateTexture(&white);
        const uint8_t pixel[4]{255, 255, 255, 255};
        const TexelCopyTextureInfo out{.texture = texture};
        const TexelCopyBufferLayout rows{.bytesPerRow = 4, .rowsPerImage = 1};
        const Extent3D one{1, 1, 1};
        queue.WriteTexture(&out, pixel, sizeof(pixel), &rows, &one);
        blank = textureGroup(texture.CreateView());
        state = std::move(nextState);
    }

    // The float canvas of an HDR window. The HUD keeps its sRGB-encoded values there.
    void enableHdr() {
        if (!hdrState)
            hdrState = makeState(HDR);
    }

    // Scene textures were replaced or added. Their groups are made again on first use.
    void forget() { textureGroups.clear(); }

    // Unorm views of the current render targets, in target order.
    void setFeeds(std::span<const wgpu::TextureView> views) {
        feedGroups.clear();
        for (const auto& view : views)
            feedGroups.push_back(textureGroup(view));
    }

    // Validate quads first. A null clear loads the existing output.
    void encode(const wgpu::Queue& queue, const wgpu::CommandEncoder& encoder,
                const wgpu::TextureView& output, wgpu::Extent3D size, std::span<const gpu::HudQuad> quads,
                std::span<const uint8_t> modes, std::span<const wgpu::TextureView> sources,
                const wgpu::Color* clear, const std::shared_ptr<const render::GlyphSheet>& sheet,
                bool hdr = false) {
        if (quads.empty() && !clear)
            return;
        if (hdr && !hdrState)
            throw std::logic_error("Enable the HDR HUD before drawing it");
        if (!quads.empty()) {
            // The HUD ends a frame. Writing what the last one still reads would hold this whole frame back.
            turn = (turn + 1) % unsigned(sets.size());
            auto& set = sets[turn];
            const auto bytes = quads.size_bytes();
            if (bytes > set.capacity) {
                set.capacity = std::bit_ceil(bytes);
                const wgpu::BufferDescriptor desc{
                    .usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst, .size = set.capacity};
                gpu.replace(set.records, gpu.CreateBuffer(&desc));
                set.group = makeGroup(frameLayout, {bind(0, set.frame), bind(1, set.records), bind(2, clamp)});
            }
            scratch.resize(quads.size());
            gpu::detail::encodeHud(quads, scratch.data(), modes);
            queue.WriteBuffer(set.records, 0, scratch.data(), bytes);
            const Constants constants{{1.f / float(size.width), 1.f / float(size.height)}, 0, 0};
            queue.WriteBuffer(set.frame, 0, &constants, sizeof(constants));
            if (sheet)
                copyGlyphs(queue, sheet);
            if (textureGroups.size() != sources.size())
                textureGroups.assign(sources.size(), {});
        }
        auto color = attachment(output, clear == nullptr);
        if (clear)
            color.clearValue = *clear;
        const wgpu::RenderPassDescriptor desc{
            .label = "HUD", .colorAttachmentCount = 1, .colorAttachments = &color};
        auto pass = beginPass(encoder, desc);
        if (!quads.empty()) {
            pass.SetPipeline(hdr ? hdrState : state);
            pass.SetBindGroup(0, sets[turn].group);
            // WebGPU instance_index includes firstInstance, so the shader base stays zero.
            gpu::Hud::forEachBatch(quads, [&](size_t first, size_t count, uint32_t key) {
                pass.SetBindGroup(1, source(key, sources));
                pass.Draw(6, static_cast<uint32_t>(count), 0, static_cast<uint32_t>(first));
            });
        }
        pass.End();
    }

  private:
    struct Constants {
        std::array<float, 2> inverseSize;
        uint32_t base, reserved;
    };
    static_assert(sizeof(Constants) == 16);

    Device gpu;
    wgpu::BindGroupLayout frameLayout, textureLayout;
    wgpu::RenderPipeline state, hdrState;
    wgpu::ShaderModule vertexModule, pixelModule;
    wgpu::PipelineLayout layout;

    // Premultiplied over the display image, so a sprite can also add light. Alpha accumulates coverage.
    wgpu::RenderPipeline makeState(wgpu::TextureFormat format) const {
        using namespace wgpu;
        const BlendState blend{
            .color = {BlendOperation::Add, BlendFactor::One, BlendFactor::OneMinusSrcAlpha},
            .alpha = {BlendOperation::Add, BlendFactor::One, BlendFactor::OneMinusSrcAlpha}};
        const ColorTargetState target{.format = format, .blend = &blend};
        const FragmentState fragment{
            .module = pixelModule, .entryPoint = "psHud", .targetCount = 1, .targets = &target};
        const RenderPipelineDescriptor desc{
            .label = "HUD",
            .layout = layout,
            .vertex = {.module = vertexModule, .entryPoint = "vsHud"},
            .primitive = {.topology = PrimitiveTopology::TriangleList, .cullMode = CullMode::None},
            .fragment = &fragment};
        return gpu.CreateRenderPipeline(&desc);
    }
    struct Set {
        wgpu::Buffer frame, records;
        size_t capacity = 0;
        wgpu::BindGroup group;
    };
    std::array<Set, 2> sets; // Frames take turns.
    unsigned turn = 0;
    wgpu::Sampler clamp;
    wgpu::BindGroup blank, glyphGroup;
    wgpu::Texture glyphs;
    gpu::detail::GlyphUploads uploads;

    // Queue writes stay ordered before this frame's submission.
    void copyGlyphs(const wgpu::Queue& queue, const std::shared_ptr<const render::GlyphSheet>& sheet) {
        if (!glyphs || uploads.resized(*sheet)) {
            const wgpu::TextureDescriptor desc{
                .label = "Glyph sheet",
                .usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
                .dimension = wgpu::TextureDimension::e2D,
                .size = {sheet->size, sheet->size, 1},
                .format = wgpu::TextureFormat::R8Unorm};
            gpu.replace(glyphs, gpu.CreateTexture(&desc));
            glyphGroup = textureGroup(glyphs.CreateView());
        }
        const auto rows = uploads.take(sheet);
        if (!rows.count)
            return;
        const wgpu::TexelCopyTextureInfo out{.texture = glyphs, .origin = {0, rows.first, 0}};
        const wgpu::TexelCopyBufferLayout layout{.bytesPerRow = sheet->size, .rowsPerImage = rows.count};
        const wgpu::Extent3D extent{sheet->size, rows.count, 1};
        queue.WriteTexture(&out, rows.pixels, size_t(sheet->size) * rows.count, &layout, &extent);
    }
    std::vector<wgpu::BindGroup> textureGroups, feedGroups;
    std::vector<gpu::HudQuad> scratch;

    wgpu::BindGroupLayout makeLayout(std::initializer_list<wgpu::BindGroupLayoutEntry> entries) const {
        const wgpu::BindGroupLayoutDescriptor d{.entryCount = entries.size(), .entries = entries.begin()};
        return gpu.CreateBindGroupLayout(&d);
    }
    wgpu::BindGroup makeGroup(const wgpu::BindGroupLayout& schema,
                              std::initializer_list<wgpu::BindGroupEntry> entries) const {
        const wgpu::BindGroupDescriptor d{
            .layout = schema, .entryCount = entries.size(), .entries = entries.begin()};
        return gpu.CreateBindGroup(&d);
    }
    wgpu::BindGroup textureGroup(const wgpu::TextureView& view) const {
        return makeGroup(textureLayout, {bind(0, view)});
    }
    const wgpu::BindGroup& source(uint32_t key, std::span<const wgpu::TextureView> sources) {
        if (key == gpu::HudQuad::none)
            return blank;
        if (key == gpu::HudQuad::glyphs)
            return glyphGroup;
        if (key & gpu::HudQuad::feed)
            return feedGroups.at(key & ~gpu::HudQuad::feed);
        auto& cached = textureGroups.at(key);
        if (!cached)
            cached = textureGroup(sources[key]);
        return cached;
    }
};
} // namespace engine::webgpu
