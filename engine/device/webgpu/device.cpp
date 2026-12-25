#include "../transport.hpp"
#include "map-scene.hpp"
#include "cull.hpp"
#include "overlay.hpp"
#include <algorithm>
#include <stdexcept>

namespace engine::gpu {
using namespace engine::webgpu;

struct Device::Impl : MapScene {
    using MapScene::replace;
    detail::SkinUpload skin;
    wgpu::BindGroup resources;
    Sides opaque, transparent;
    CullPass culling; // Config::gpuCulling only
    // Display inputs kept as handles. The textures are already owned by material groups.
    std::filesystem::path shaderDirectory;
    std::vector<wgpu::TextureView> sceneViews;
    std::vector<render::MaterialMaps> bound;
    std::vector<uint8_t> modes;
    std::vector<render::Format> formats;
    bool mapsEnabled = false;

    // Optional multi-view display. Absent until setTargets or present.
    struct Feed {
        wgpu::Texture texture;
        wgpu::TextureView view, albedo; // unorm for the HUD, sRGB for scene materials
        Image depth;
        RenderTarget shape;
    };
    struct Outputs {
        HudPass hud;
        std::vector<Feed> feeds;
        std::vector<uint8_t> rendered;
        std::vector<SurfaceMaterial> monitor;
        bool monitors = false;
        unsigned recorded = 0;
        DisplayStats stats;
    };
    std::unique_ptr<Outputs> outputs;

    Impl(render::Scene& scene, const Config& config)
        : MapScene(scene, config.canvas, sizeof(Uniforms), config.materialMaps, config.forceUncompressedTextures),
          skin(scene) {
        const auto frameLayout = layout({uniform(0, BOTH), storage(1, BOTH), sampler(2)});
        resources = group(frameLayout, {bind(0, frame), bind(1, instances), bind(2, wrap)});
        const auto vs = shader(config.shaderDirectory, "forward-vs");
        const auto ps = shader(config.shaderDirectory, "forward-ps");
        const auto sceneLayout = pipelineLayout({frameLayout, materialLayout});
        constexpr std::array targets{OUTPUT};
        const Program forward{sceneLayout, vs, ps, targets};
        opaque = pipelines(forward);
        transparent = pipelines(forward, true);
        if (config.gpuCulling)
            culling.enable(gpu, scene, instances, [&] { return shader(config.shaderDirectory, "cull"); });
        const auto maps = render::bindMaterials(scene);
        const auto views = uploadScene(scene, maps);
        if (config.materialMaps)
            enableMaps(maps, views);
        shaderDirectory = config.shaderDirectory;
        sceneViews = views;
        bound = maps;
        mapsEnabled = config.materialMaps;
        modes.reserve(scene.textures.size());
        formats.reserve(scene.textures.size());
        for (size_t i = 0; i < scene.textures.size(); ++i) {
            const auto fmt = uploadedFormat(i);
            formats.push_back(fmt);
            modes.push_back(detail::hudMode(fmt));
        }
    }

    Outputs& ensureOutputs() {
        if (mapsEnabled)
            throw std::logic_error("Display targets require Config::materialMaps = false");
        if (!outputs) {
            auto next = std::make_unique<Outputs>();
            next->hud.create(gpu, queue, shader(shaderDirectory, "hud-vs"),
                             shader(shaderDirectory, "hud-ps"));
            outputs = std::move(next);
        }
        return *outputs;
    }

    void setTargets(std::span<const RenderTarget> list) {
        if (mapsEnabled)
            throw std::logic_error("Display targets require Config::materialMaps = false");
        wgpu::Limits limits;
        if (gpu.GetLimits(&limits) != wgpu::Status::Success)
            throw std::runtime_error("WebGPU device limits unavailable");
        detail::validateTargets(list, materials.size(), limits.maxTextureDimension2D);
        if (outputs && outputs->recorded > 0)
            throw std::logic_error("Present the recorded views before changing targets");
        const auto retire = [&](const std::vector<Feed>& old) {
            for (const auto& feed : old)
                gpu.retire(feed.texture), gpu.retire(feed.depth.texture);
        };
        if (list.empty()) {
            if (outputs) {
                retire(std::exchange(outputs->feeds, {}));
                outputs->rendered.clear();
                outputs->monitor.clear();
                outputs->monitors = false;
                outputs->hud.setFeeds({});
            }
            return;
        }
        auto& v = ensureOutputs();
        if (std::ranges::equal(list, v.feeds, {}, {}, &Feed::shape))
            return;
        // Build the replacement first.
        const wgpu::TextureFormat decoded = wgpu::TextureFormat::BGRA8UnormSrgb;
        std::vector<Feed> next(list.size());
        auto encoder = gpu.CreateCommandEncoder();
        for (size_t i = 0; i < list.size(); ++i) {
            const wgpu::Extent3D extent{list[i].width, list[i].height, 1};
            const wgpu::TextureDescriptor desc{.label = "Display target",
                                               .usage = ATTACH,
                                               .dimension = wgpu::TextureDimension::e2D,
                                               .size = extent,
                                               .format = OUTPUT,
                                               .viewFormatCount = 1,
                                               .viewFormats = &decoded};
            auto& feed = next[i];
            feed.texture = gpu.CreateTexture(&desc);
            feed.view = feed.texture.CreateView();
            const wgpu::TextureViewDescriptor albedo{.format = decoded};
            feed.albedo = feed.texture.CreateView(&albedo);
            feed.depth = image(extent, DEPTH, wgpu::TextureUsage::RenderAttachment, "Camera depth");
            feed.shape = list[i];
            // Opaque black until the first view, so monitors never read undefined alpha.
            auto color = attachment(feed.view);
            color.clearValue = {0, 0, 0, 1};
            const wgpu::RenderPassDescriptor clear{
                .label = "Display target clear", .colorAttachmentCount = 1, .colorAttachments = &color};
            encoder.BeginRenderPass(&clear).End();
        }
        submit(encoder);
        std::vector<SurfaceMaterial> monitor;
        const bool monitors =
            std::ranges::any_of(list, [](const auto& t) { return t.material != UINT32_MAX; });
        if (monitors) {
            monitor = materials;
            for (size_t i = 0; i < list.size(); ++i) {
                const auto m = list[i].material;
                if (m == UINT32_MAX)
                    continue;
                monitor[m].maps =
                    group(materialLayout, {bind(0, next[i].albedo), bind(1, sceneViews[bound[m][1]]),
                                           bind(2, sceneViews[bound[m][2]])});
            }
        }
        std::vector<wgpu::TextureView> unorm;
        for (const auto& feed : next)
            unorm.push_back(feed.view);
        v.hud.setFeeds(unorm);
        retire(std::exchange(v.feeds, std::move(next)));
        v.monitor = std::move(monitor);
        v.monitors = monitors;
        v.rendered.assign(list.size(), 0);
    }

    // One submission per view: queue writes to the shared frame buffers stay ordered.
    void renderTo(unsigned id, const render::FramePacket<>& packet, const Lighting& lighting) {
        if (!outputs || id >= outputs->feeds.size())
            throw std::invalid_argument("Render target out of range");
        auto& v = *outputs;
        const auto& feed = v.feeds[id];
        const auto uniforms =
            makeUniforms(packet, lighting, feed.shape.width, feed.shape.height, draws.size());
        if (v.recorded >= 4 * maxTargets)
            throw std::logic_error("Present before recording more views");
        for (const auto& range : skin.ranges())
            queue.WriteBuffer(vertices, range.offset, range.bytes.data(), range.bytes.size());
        writeFrame(std::as_bytes(std::span(&uniforms, 1)), packet.instances);
        auto color = attachment(feed.view);
        const auto& clear = lighting.clear;
        color.clearValue = {clear.r, clear.g, clear.b, clear.a};
        const wgpu::RenderPassDepthStencilAttachment z{.view = feed.depth.view,
                                                       .depthLoadOp = wgpu::LoadOp::Clear,
                                                       .depthStoreOp = wgpu::StoreOp::Discard,
                                                       .depthClearValue = 1};
        const wgpu::RenderPassDescriptor desc{.label = "Display target",
                                              .colorAttachmentCount = 1,
                                              .colorAttachments = &color,
                                              .depthStencilAttachment = &z};
        auto encoder = gpu.CreateCommandEncoder();
        auto pass = encoder.BeginRenderPass(&desc);
        pass.SetBindGroup(0, resources);
        // A monitor target keeps the scene materials and never samples its own attachment.
        const bool monitor = v.monitors && feed.shape.material == UINT32_MAX;
        if (monitor)
            materials.swap(v.monitor);
        try {
            draw(pass, packet.opaque, opaque);
            if (!packet.transparent.empty())
                draw(pass, packet.transparent, transparent);
        } catch (...) {
            if (monitor)
                materials.swap(v.monitor);
            throw;
        }
        if (monitor)
            materials.swap(v.monitor);
        pass.End();
        submit(encoder);
        skin.committed();
        v.rendered[id] = 1;
        ++v.recorded;
    }

    void present(const Hud& hud, glm::vec4 clear) {
        validateLighting({.clear = clear});
        auto& v = ensureOutputs();
        detail::checkHud(hud.quads(), modes, v.rendered, formats, sourceFormats());
        const auto output = acquire();
        if (!output) {
            v.recorded = 0;
            return;
        }
        auto encoder = gpu.CreateCommandEncoder();
        const wgpu::Color background{clear.r, clear.g, clear.b, clear.a};
        v.hud.encode(queue, encoder, output.CreateView(), size, hud.quads(), modes, sceneViews, &background,
                     hud.glyphSheet());
        submit(encoder);
        v.stats = {v.recorded, hud.size(), hud.batches()};
        v.recorded = 0;
    }

    void resize(unsigned width, unsigned height) {
        checkMaps();
        if (!width || !height)
            throw std::invalid_argument("WebGPU requires positive canvas dimensions");
        configure(width, height);
    }

    void render(const render::FramePacket<>& packet, const Lighting& lighting) {
        if (outputs && outputs->recorded > 0)
            throw std::logic_error("Present the recorded views before rendering to the window");
        const auto uniforms =
            makeUniforms(packet, lighting, size.width, size.height, draws.size(), culling.enabled());
        // Plan before acquiring. Without the GPU path, cull on the host with the same test.
        std::span<const unsigned> solid = packet.opaque;
        const bool indirect =
            packet.gpuDriven && culling.prepare(draws, solid, instanceRuns, skin.firstDraw());
        if (packet.gpuDriven && !indirect)
            solid = culling.survivors(packet.view.viewProjection, packet.instances, packet.opaque);
        checkMaps();
        const auto output = acquire();
        if (!output)
            return;

        Submission submission(*this);
        for (const auto& range : skin.ranges())
            queue.WriteBuffer(vertices, range.offset, range.bytes.data(), range.bytes.size());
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
        if (indirect)
            culling.encode(queue, encoder, packet.view.viewProjection, packet.instances.size());
        auto pass = encoder.BeginRenderPass(&desc);
        pass.SetBindGroup(0, resources);
        if (indirect)
            culling.draw(pass, vertices, indices, materials, opaque);
        else
            draw(pass, solid, opaque);
        if (!packet.transparent.empty())
            draw(pass, packet.transparent, transparent);
        pass.End();
        submit(encoder);
        submission.submitted();
        skin.committed();
    }
};

Device::Device(render::Scene& scene, const Config& config)
    : impl_((detail::checkForwardLobes(scene), std::make_unique<Impl>(scene, config))) { // Before the canvas.
    initMaps(scene, config.materialMaps);
    resize(config.width, config.height, config.offscreenClear);
}
Device::~Device() = default;
std::string Device::adapter() const {
    return impl_->adapterName();
}
TextureStats Device::textureStats() const {
    return impl_->textureStats();
}
unsigned Device::compiling() const noexcept {
    return impl_->compiling();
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
void Device::setTargets(std::span<const RenderTarget> targets) {
    impl_->setTargets(targets);
}
void Device::renderTo(unsigned target, const render::FramePacket<>& packet, const Lighting& lighting) {
    impl_->renderTo(target, packet, lighting);
}
void Device::present(const Hud& hud, glm::vec4 clear) {
    impl_->present(hud, clear);
}
DisplayStats Device::displayStats() const {
    return impl_->outputs ? impl_->outputs->stats : DisplayStats{};
}
} // namespace engine::gpu
