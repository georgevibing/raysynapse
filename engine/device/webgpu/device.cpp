#include "../transport.hpp"
#include "../passes/forward-draw.hpp"
#include "../passes/stream.hpp"
#include "map-scene.hpp"
#include "submission-check.hpp"
#include "cull.hpp"
#include "effects.hpp"
#include "../passes/hud.hpp"
#include "../passes/submission.hpp"
#include <algorithm>
#include <stdexcept>

namespace engine::gpu {
using namespace engine::webgpu;
namespace fw = passes::forward;
namespace st = passes::stream;

struct Device::Impl : MapScene {
    using MapScene::replace;
    detail::SkinUpload skin;
    fw::Display forward;
    SubmissionCheck submitted;
    void checkDisplay() const {
        submitted.check("WebGPU rejected a display submission. Recreate the device and its targets");
    }
    void send(const wgpu::CommandEncoder& encoder) {
        submitted.submit(gpu, [&] { ScenePass::submit(encoder); });
    }
    wgpu::BindGroup resources;
    wgpu::PipelineLayout sceneLayout;
    std::uint64_t submissionSerial = 0;
    Sides opaque, transparent;
    CullPass culling; // Config::gpuCulling only
    // Display inputs kept as handles. The textures are already owned by material groups.
    std::filesystem::path shaderDirectory;
    std::vector<wgpu::TextureView> sceneViews;
    std::vector<render::MaterialMaps> bound;
    bool mapsEnabled = false;

    // Optional multi-view display. Absent until setTargets or present.
    struct Feed {
        wgpu::Texture texture;
        wgpu::TextureView view, albedo; // unorm for the HUD, sRGB for scene materials
        Image depth;
        rhi::Image identity;
    };
    struct Outputs {
        webgpu::EffectContext effects; // Of the HUD.
        passes::output::HudPass<webgpu::EffectContext> hud;
        unsigned turn = 0;
        std::vector<Feed> feeds;
        std::vector<SurfaceMaterial> monitor;
    };
    std::unique_ptr<Outputs> outputs;

    Impl(render::Scene& scene, const Config& config)
        : MapScene(scene, config.canvas, sizeof(Uniforms), config.materialMaps, config.forceUncompressedTextures),
          skin(scene) {
        const auto frameLayout = layout({uniform(0, BOTH), storage(1, BOTH), sampler(2)});
        resources = group(frameLayout, {bind(0, frame), bind(1, instances), bind(2, wrap)});
        const auto vs = shader(config.shaderDirectory, "forward-vs");
        const auto ps = shader(config.shaderDirectory, "forward-ps");
        sceneLayout = pipelineLayout({frameLayout, materialLayout});
        constexpr std::array targets{OUTPUT};
        const Program program{sceneLayout, vs, ps, targets};
        opaque = pipelines(program);
        transparent = pipelines(program, true);
        if (config.gpuCulling)
            culling.enable(gpu, scene, instances, [&] { return shader(config.shaderDirectory, "cull"); });
        if (culling.onGpu()) {
            const auto& arguments = culling.argumentBuffer();
            forward.bindArguments(reinterpret_cast<uintptr_t>(arguments.Get()), arguments.GetSize(), sizeof(gpu::cull::Indexed));
        }
        const auto maps = render::bindMaterials(scene);
        const auto views = uploadScene(scene, maps);
        if (config.materialMaps)
            enableMaps(maps, views);
        shaderDirectory = config.shaderDirectory;
        sceneViews = views;
        bound = maps;
        mapsEnabled = config.materialMaps;
    }

    [[nodiscard]] fw::Commands commands() const {
        return {reinterpret_cast<uintptr_t>(culling.argumentBuffer().Get()), culling.commandCount()};
    }

    Outputs& ensureOutputs() {
        if (mapsEnabled)
            throw std::logic_error("Display targets require Config::materialMaps = false");
        if (!outputs) {
            auto next = std::make_unique<Outputs>(webgpu::EffectContext(
                gpu, [this](const char* file) { return shader(shaderDirectory, file); },
                [this](const Program& program, bool over, bool later) { return pipeline(program, over, false, later, nullptr, later); }));
            next->hud.create(next->effects, 1);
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
        const auto replacement = forward.targets(list, materials.size(), limits.maxTextureDimension2D, mapsEnabled);
        if (!replacement.changed)
            return;
        const auto retire = [&](const std::vector<Feed>& old) {
            for (const auto& feed : old)
                gpu.retire(feed.texture), gpu.retire(feed.depth.texture);
        };
        if (list.empty()) {
            if (outputs) {
                retire(std::exchange(outputs->feeds, {}));
                outputs->monitor.clear();
                outputs->hud.forget();
            }
            forward.install(replacement);
            return;
        }
        auto& v = ensureOutputs();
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
            feed.identity = replacement.images[i];
            // Opaque black until the first view, so monitors never read undefined alpha.
            auto color = attachment(feed.view);
            color.clearValue = {0, 0, 0, 1};
            const wgpu::RenderPassDescriptor clear{
                .label = "Display target clear", .colorAttachmentCount = 1, .colorAttachments = &color};
            encoder.BeginRenderPass(&clear).End();
        }
        send(encoder);
        std::vector<SurfaceMaterial> monitor;
        if (replacement.monitors) {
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
        v.hud.forget();
        retire(std::exchange(v.feeds, std::move(next)));
        v.monitor = std::move(monitor);
        forward.install(replacement);
    }

    // One submission per view keeps writes to the shared frame buffers ordered.
    void encode(fw::View& view, const wgpu::TextureView& target, const wgpu::TextureView& depthView,
                const char* label) {
        const st::Frame upload(skin, view.instances, draws.size(), vertices.GetSize(), instances.GetSize());
        const auto id = [](const auto& native) { return reinterpret_cast<std::uintptr_t>(native.Get()); };
        const auto& tables = view.monitors ? outputs->monitor : materials;
        const fw::Mesh mesh{draws, instanceRuns, {id(vertices), vertices.GetSize()}, {id(indices), indices.GetSize()},
                            id(sceneLayout)};
        fw::Batch batch(view, mesh, &culling.selected(), [&](bool blended, unsigned slot) {
            const auto& m = tables.at(slot);
            const auto& prepared = (blended ? transparent : opaque)[m.doubleSided];
            if (!prepared)
                throw std::runtime_error("Missing WebGPU forward program");
            if (prepared.refused())
                return fw::Material{m.doubleSided, 0, id(m.maps), true};
            const wgpu::RenderPipeline& pipeline = prepared;
            return fw::Material{m.doubleSided, id(pipeline), id(m.maps)};
        });
        auto flight = std::make_shared<fw::Lease>();
        batch.bind(*flight, {id(frame), frame.GetSize()}, {id(instances), instances.GetSize()});
        for (const auto& range : upload.skin)
            queue.WriteBuffer(vertices, range.offset, range.bytes.data(), range.bytes.size());
        writeFrame(std::as_bytes(std::span(&view.uniforms, 1)), upload.instances);
        auto color = attachment(target);
        const auto& clear = view.clear;
        color.clearValue = {clear.r, clear.g, clear.b, clear.a};
        const wgpu::RenderPassDepthStencilAttachment z{.view = depthView,
                                                       .depthLoadOp = wgpu::LoadOp::Clear,
                                                       .depthStoreOp = wgpu::StoreOp::Discard,
                                                       .depthClearValue = 1};
        const wgpu::RenderPassDescriptor desc{.label = label,
                                              .colorAttachmentCount = 1,
                                              .colorAttachments = &color,
                                              .depthStencilAttachment = &z};
        auto encoder = gpu.CreateCommandEncoder();
        view.dispatch([&] { return commands(); },
                      [&] { culling.encode(queue, encoder, view.uniforms.viewProjection, view.instances.size()); });
        auto pass = encoder.BeginRenderPass(&desc);
        pass.SetBindGroup(0, resources);
        pass.SetVertexBuffer(0, vertices);
        pass.SetIndexBuffer(indices, wgpu::IndexFormat::Uint32);
        unsigned previous = UINT32_MAX;
        batch.record([&] { return commands(); }, [&](const rhi::GraphicsBinding& state) {
            const auto program = state.pipeline.handle.id.slot;
            if (previous != program) {
                pass.SetPipeline((program < 2 ? opaque : transparent)[program % 2]);
                previous = program;
            }
            pass.SetBindGroup(1, tables[state.material.handle.id.slot].maps);
        }, [&](rhi::Indexed call) {
            pass.DrawIndexed(call.indexCount, call.instanceCount, call.firstIndex, 0, call.firstInstance);
        }, [&](const rhi::Indirect& run) {
            for (unsigned i = 0; i < run.count; ++i)
                pass.DrawIndexedIndirect(culling.argumentBuffer(), run.offset(i));
        });
        pass.End();
        fw::Submission submission(*flight);
        send(encoder);
        const auto accepted = submission.accepted(++submissionSerial);
        queue.OnSubmittedWorkDone(wgpu::CallbackMode::AllowSpontaneous,
            [flight, accepted](wgpu::QueueWorkDoneStatus status, wgpu::StringView) {
                if (status != wgpu::QueueWorkDoneStatus::Success || !flight->complete(accepted))
                    flight->quarantine();
            });
    }

    void renderTo(unsigned id, const render::FramePacket<>& packet, const Lighting& lighting) {
        if (!outputs || id >= outputs->feeds.size())
            throw std::invalid_argument("Render target out of range");
        const auto& feed = outputs->feeds[id];
        auto view = forward.target(id, feed.identity, packet, lighting, draws.size());
        encode(view, feed.view, feed.depth.view, "Display target");
        skin.committed();
        forward.recorded(view);
    }

    void present(const Hud& hud, glm::vec4 clear) {
        validateLighting({.clear = clear});
        auto& v = ensureOutputs();
        detail::checkHud(hud.quads(), formats(), forward.drawn());
        const auto output = acquire();
        if (!output) {
            forward.missed();
            return;
        }
        auto encoder = gpu.CreateCommandEncoder();
        v.effects.begin(v.turn);
        v.effects.open();
        v.hud.prepare(v.effects, 0, hud, {size.width, size.height}, false, 0, formats(), [&](std::uint32_t key) {
            return webgpu::EffectContext::Source{.view = key & HudQuad::feed ? v.feeds.at(key & ~HudQuad::feed).view : sceneViews.at(key)};
        });
        webgpu::EffectContext::Recorder recorder(encoder);
        v.hud.record(v.effects, recorder, {.view = output.CreateView(), .keeps = false, .background = {clear.r, clear.g, clear.b, clear.a}});
        send(encoder);
        passes::submitted(0, v.effects, v.hud);
        v.turn ^= 1u;
        forward.presented(forward.submitted(hud));
    }

    void resize(unsigned width, unsigned height) {
        checkMaps();
        if (!width || !height)
            throw std::invalid_argument("WebGPU requires positive canvas dimensions");
        configure(width, height);
        forward.resized();
    }

    void render(const render::FramePacket<>& packet, const Lighting& lighting) {
        auto view = forward.window(packet, lighting, {size.width, size.height}, draws.size(), culling.enabled());
        view.cull([&] { return commands(); },
                  [&] { return culling.prepare(draws, view.opaque, instanceRuns, skin.firstDraw()); },
                  [&] { return culling.survivors(view.uniforms.viewProjection, view.instances, view.opaque); });
        checkMaps();
        const auto output = acquire();
        if (!output)
            return;

        Submission submission(*this);
        encode(view, output.CreateView(), depth.view, "Forward");
        submission.submitted();
        skin.committed();
        forward.rendered();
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
    impl_->checkDisplay();
    impl_->resize(width, height);
}
void Device::resize(unsigned width, unsigned height, glm::vec4 offscreenClear) {
    // The canvas owns the colour attachment. Keep input checks portable.
    validateLighting({.clear = offscreenClear});
    resize(width, height);
}
void Device::setMaterialMaps(std::span<const MaterialMap> maps) {
    impl_->checkDisplay();
    prepareMaps(maps);
    impl_->replace(maps);
}
void Device::render(const render::FramePacket<>& packet, const Lighting& lighting) {
    impl_->checkDisplay();
    impl_->render(packet, lighting);
}
void Device::setTargets(std::span<const RenderTarget> targets) {
    impl_->checkDisplay();
    impl_->setTargets(targets);
}
void Device::renderTo(unsigned target, const render::FramePacket<>& packet, const Lighting& lighting) {
    impl_->checkDisplay();
    impl_->renderTo(target, packet, lighting);
}
void Device::present(const Hud& hud, glm::vec4 clear) {
    impl_->checkDisplay();
    impl_->present(hud, clear);
}
DisplayStats Device::displayStats() const {
    impl_->checkDisplay();
    return impl_->forward.stats();
}
} // namespace engine::gpu
