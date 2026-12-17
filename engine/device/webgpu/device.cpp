#include "../transport.hpp"
#include "map-scene.hpp"
#include <stdexcept>

namespace engine::gpu {
using namespace engine::webgpu;

struct Device::Impl : MapScene {
    using MapScene::replace;
    detail::SkinUpload skin;
    wgpu::BindGroup resources;
    Sides opaque, transparent;

    Impl(render::Scene& scene, const Config& config)
        : MapScene(scene, config.canvas, sizeof(Uniforms), config.materialMaps), skin(scene) {
        const auto frameLayout = layout({uniform(0, BOTH), storage(1, BOTH), sampler(2)});
        resources = group(frameLayout, {bind(0, frame), bind(1, instances), bind(2, wrap)});
        const auto vs = shader(config.shaderDirectory, "forward-vs");
        const auto ps = shader(config.shaderDirectory, "forward-ps");
        const auto sceneLayout = pipelineLayout({frameLayout, materialLayout});
        constexpr std::array targets{OUTPUT};
        const Program forward{sceneLayout, vs, ps, targets};
        opaque = pipelines(forward);
        transparent = pipelines(forward, true);
        const auto maps = render::bindMaterials(scene);
        const auto views = uploadScene(scene, maps);
        if (config.materialMaps)
            enableMaps(maps, views);
    }

    void resize(unsigned width, unsigned height) {
        checkMaps();
        if (!width || !height)
            throw std::invalid_argument("WebGPU requires positive canvas dimensions");
        configure(width, height);
    }

    void render(const render::FramePacket<>& packet, const Lighting& lighting) {
        const auto uniforms = makeUniforms(packet, lighting, size.width, size.height, draws.size());
        checkMaps();
        const auto output = acquire();
        if (!output)
            return;

        Submission submission(*this);
        const auto bytes = skin.changed();
        if (!bytes.empty())
            queue.WriteBuffer(vertices, skin.offset(), bytes.data(), bytes.size());
        writeFrame(std::as_bytes(std::span(&uniforms, 1)), packet.instances);
        auto color = attachment(output.CreateView());
        const auto& clear = lighting.clear;
        color.clearValue = {clear.r, clear.g, clear.b, clear.a};
        const wgpu::RenderPassDepthStencilAttachment z{.view = depth.view,
                                                       .depthLoadOp = wgpu::LoadOp::Clear,
                                                       .depthStoreOp = wgpu::StoreOp::Discard,
                                                       .depthClearValue = 1};
        const wgpu::RenderPassDescriptor desc{.label = "Forward",
                                              .colorAttachmentCount = 1,
                                              .colorAttachments = &color,
                                              .depthStencilAttachment = &z};
        auto encoder = gpu.CreateCommandEncoder();
        auto pass = encoder.BeginRenderPass(&desc);
        pass.SetBindGroup(0, resources);
        draw(pass, packet.opaque, opaque);
        if (!packet.transparent.empty())
            draw(pass, packet.transparent, transparent);
        pass.End();
        submit(encoder);
        submission.submitted();
        skin.committed();
    }
};

Device::Device(render::Scene& scene, const Config& config) : impl_(std::make_unique<Impl>(scene, config)) {
    initMaps(scene, config.materialMaps);
    resize(config.width, config.height, config.offscreenClear);
}
Device::~Device() = default;
std::string Device::adapter() const {
    return impl_->adapterName();
}
void Device::resize(unsigned width, unsigned height) {
    impl_->resize(width, height);
}
void Device::resize(unsigned width, unsigned height, glm::vec4 offscreenClear) {
    // The canvas owns the colour attachment. Keep input checks portable.
    validateLighting({.clear = offscreenClear});
    resize(width, height);
}
void Device::setMaterialMaps(std::span<const MaterialMap> maps) {
    prepareMaps(maps);
    impl_->replace(maps);
}
void Device::render(const render::FramePacket<>& packet, const Lighting& lighting) {
    impl_->render(packet, lighting);
}
} // namespace engine::gpu
