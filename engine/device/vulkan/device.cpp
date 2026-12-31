// SPDX-License-Identifier: MIT
#include "geometry.hpp"
#include "capture.hpp"
#include "../passes/forward-draw.hpp"
#include "../passes/cull.hpp"
#include "../../render/console.hpp"
#include "effects.hpp"
#include "../passes/hud.hpp"
#include "../passes/submission.hpp"
#include "pass-timing.hpp"
#include <algorithm>
#include <bit>
#include <cstdio>

namespace engine::gpu {
namespace fw = passes::forward;
namespace vk {
namespace {
struct Target {
    Image color, depth;
    View albedo;
    Framebuffer frame;
    RenderTarget shape;
    rhi::Image identity{};
    Target(Context& context, VkRenderPass pass, VkFormat depthType, RenderTarget desc, bool display)
        : shape(desc) {
        const VkExtent2D extent{desc.width, desc.height};
        const bool monitor = desc.material != UINT32_MAX;
        color = Image(context, extent, output,
                      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                          (display ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : VK_IMAGE_USAGE_SAMPLED_BIT),
                      VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, VK_SAMPLE_COUNT_1_BIT,
                      monitor ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0);
        depth = Image(context, extent, depthType, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                      VK_IMAGE_ASPECT_DEPTH_BIT);
        if (monitor) {
            VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            info.image = color.image;
            info.viewType = VK_IMAGE_VIEW_TYPE_2D;
            info.format = VK_FORMAT_R8G8B8A8_SRGB;
            info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            albedo = View::make(context.device, "Create monitor texture view", vkCreateImageView, &info);
        }
        frame = framebuffer(context.device, pass, extent, std::array{color.view, depth.view});
    }
};
struct Views {
    std::vector<Target> feeds;
    Geometry::Bindings monitors;
};
static_assert(sizeof(cull::Indexed) == sizeof(VkDrawIndexedIndirectCommand));
static_assert(offsetof(cull::Indexed, firstInstance) == offsetof(VkDrawIndexedIndirectCommand, firstInstance));

// Whether the graphics card can cull so many draws.
bool culls(const Context& context, std::size_t draws, const Buffer& instances) {
    if (!draws)
        return false;
    const char* reason = nullptr;
    const auto& limits = context.properties.limits;
    if (!context.features.drawIndirectFirstInstance)
        reason = "Culling on the CPU because drawIndirectFirstInstance is unavailable";
    else if (const auto most = limits.maxStorageBufferRange;
             draws > cull::MAX_COMMANDS || instances.size > most || draws * sizeof(cull::Bounds) > most ||
             cull::groups(draws) > limits.maxComputeWorkGroupCount[0] || cull::GROUP > limits.maxComputeWorkGroupSize[0] ||
             cull::GROUP > limits.maxComputeWorkGroupInvocations || limits.maxPerStageDescriptorStorageBuffers < 4)
        reason = "Culling on the CPU because the scene exceeds GPU limits";
    if (reason)
        render::writeLog(render::LogLevel::warning, "Vulkan", reason);
    return !reason;
}
} // namespace
} // namespace vk

struct Device::Impl {
    vk::Context context;
    vk::PassTimer timing{context};
    vk::Geometry geometry;
    Config config;
    const bool offscreen;
    VkFormat depth;
    vk::Pass display, sample;
    vk::SetLayout frameLayout;
    vk::Layout layout;
    vk::Buffer constants;
    vk::Sampler wrap;
    vk::Pool pool;
    VkDescriptorSet frame{};
    std::array<vk::Program, 4> pipelines;
    std::unique_ptr<vk::Target> window;
    vk::Views views;
    vk::Pass composite; // Of a present, with its background.
    vk::Framebuffer canvas;
    vk::EffectContext effects; // Of the HUD and the culling.
    passes::output::HudPass<vk::EffectContext> hud;
    passes::CullPass<vk::EffectContext> culling; // Config::gpuCulling only.
    fw::Display forward;
    fw::Lease flight;

    Impl(render::Scene& scene, const Config& cfg)
        : context(cfg), geometry(context, scene, cfg), config(cfg), offscreen(!cfg.window && !cfg.vulkanSurface),
          depth(vk::depthFormat(context)), effects(context, cfg.shaderDirectory) {
        config.vulkanSurface = nullptr;
        const auto d = context.device;
        display = vk::colorPass(d, depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        sample = vk::colorPass(d, depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        composite = vk::overlayPass(d, vk::output, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_SAMPLE_COUNT_1_BIT, true);
        frameLayout =
            vk::descriptorLayout(d, {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER},
                                     {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
                                     {2, VK_DESCRIPTOR_TYPE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT}});
        layout = vk::pipelineLayout(d, {frameLayout, geometry.materials});
        pool = vk::descriptorPool(d, 1,
                                  {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
                                   {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1},
                                   {VK_DESCRIPTOR_TYPE_SAMPLER, 1}});
        constants = vk::Buffer(context, sizeof(Uniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        wrap = vk::sampler(d, VK_SAMPLER_ADDRESS_MODE_REPEAT);
        frame = vk::allocate(d, pool, frameLayout);
        vk::bindBuffer(d, frame, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, constants);
        vk::bindBuffer(d, frame, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, geometry.instances);
        vk::bindSampler(d, frame, 2, wrap);
        const auto vs = vk::shader(d, cfg.shaderDirectory / "forward-vs.spv");
        const auto ps = vk::shader(d, cfg.shaderDirectory / "forward-ps.spv");
        for (unsigned i = 0; i < 4; i++)
            pipelines[i] = vk::graphics(context, {.pass = display,
                                            .layout = layout,
                                            .vs = vs,
                                            .ps = ps,
                                            .twoSided = bool(i & 1),
                                            .blended = bool(i & 2)});
        if (cfg.gpuCulling) {
            culling.create(effects, scene, cull::FIRST_INSTANCE_ID, vk::culls(context, scene.draws.size(), geometry.instances));
            if (const auto* const arguments = culling.arguments())
                forward.bindArguments(std::bit_cast<uint64_t>(arguments->buffer), culling.argumentBytes(), sizeof(cull::Indexed));
        }
        resize(cfg.width, cfg.height, cfg.offscreenClear);
    }
    ~Impl() {
        try {
            context.wait();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
        }
    }
    unsigned maxExtent() const {
        const auto& limits = context.properties.limits;
        return std::min({limits.maxImageDimension2D, limits.maxFramebufferWidth, limits.maxFramebufferHeight,
                         limits.maxViewportDimensions[0], limits.maxViewportDimensions[1]});
    }
    void resize(unsigned w, unsigned h, glm::vec4 clear) {
        validateLighting({.clear = clear});
        if (!w || !h || w > maxExtent() || h > maxExtent())
            throw std::invalid_argument("Invalid Vulkan drawable size");
        if (window && w == window->shape.width && h == window->shape.height)
            return;
        context.wait();
        auto next = std::make_unique<vk::Target>(context, display, depth, RenderTarget{w, h}, true);
        auto shown = vk::framebuffer(context.device, composite, {w, h}, std::array{next->color.view});
        context.resize(w, h);
        window = std::move(next), canvas = std::move(shown);
        config.offscreenClear = clear;
        forward.resized();
    }
    void targets(std::span<const RenderTarget> targets) {
        const auto plan = forward.targets(targets, geometry.maps.size(), maxExtent(), config.materialMaps);
        if (!plan.changed)
            return;
        context.wait();
        vk::Views next;
        next.feeds.reserve(targets.size());
        std::vector<VkImageView> monitors(plan.monitors ? geometry.maps.size() : 0);
        for (size_t i = 0; i < targets.size(); ++i) {
            const auto& shape = targets[i];
            auto& target = next.feeds.emplace_back(context, sample, depth, shape, false);
            target.identity = plan.images[i];
            if (shape.material != UINT32_MAX)
                monitors[shape.material] = target.albedo;
        }
        if (plan.monitors)
            next.monitors = geometry.bind(context, nullptr, config, monitors);
        vk::WaitGuard uploads{context};
        if (!next.feeds.empty()) {
            // A monitor can be visible before its first draw. The HUD still
            // requires an explicitly rendered image.
            const auto cmd = context.begin();
            for (auto& target : next.feeds) {
                vk::beginPass(cmd, sample, target.frame, target.color.extent, {0, 0, 0, 1});
                vkCmdEndRenderPass(cmd);
            }
            uploads.armed = true;
            context.submit();
        }
        forward.install(plan);
        views = std::move(next);
        uploads.armed = false;
    }
    // The queue can accept work and then fail to present it. A minimized
    // swapchain can also skip presentation while producing a valid capture.
    template <class Accepted>
    bool submit(VkImage image, VkExtent2D size, Accepted accepted, fw::Lease* work = nullptr) {
        const auto shown = context.presented;
        bool delivered = false;
        timing.submitChecked(image, size,
            [&](std::uint64_t, bool returned) {
                delivered = returned && (!image || offscreen || context.presented != shown);
                accepted(delivered);
            },
            [&] {
                // A HUD-only rejection cannot release a lost draw's lease.
                if (work)
                    work->rejected();
            });
        return delivered;
    }
    [[nodiscard]] fw::Commands commands() const {
        const auto* const arguments = culling.arguments();
        if (!arguments)
            return {};
        return {std::bit_cast<uint64_t>(arguments->buffer), culling.selected().commands.size()};
    }
    void draw(vk::Target& target, fw::View& view) {
        const bool displayFrame = &target == window.get();
        const auto size = target.color.extent;
        if (view.extent != rhi::Extent{size.width, size.height})
            throw std::logic_error("Vulkan forward target no longer matches the prepared view");
        context.wait();
        const auto lastUse = flight.ticket().serial;
        fw::retire(flight, context.finished(lastUse) ? lastUse : 0);
        effects.begin(0);
        const auto arguments = [this] { return commands(); };
        view.cull(arguments, [&] { return culling.prepare(geometry.draws, view.opaque, geometry.skin.firstDraw(), geometry.runs); },
                  [&] { return culling.survivors(view.uniforms.viewProjection, view.instances, view.opaque); });
        const auto id = [](auto handle) { return std::bit_cast<uint64_t>(handle); };
        const auto& materials = view.monitors ? views.monitors.sets : geometry.current();
        const fw::Mesh mesh{geometry.draws, geometry.runs, {id(geometry.vertices.buffer), geometry.vertexBytes},
                            {id(geometry.indices.buffer), geometry.indexBytes}, id(layout.value)};
        fw::Batch batch(view, mesh, &culling.selected(), [&](bool blended, unsigned slot) {
            const bool side = geometry.twoSided.at(slot) != 0;
            return fw::Material{side, id(pipelines[2 * unsigned(blended) + side].value), id(materials.at(slot))};
        });
        batch.bind(flight, {id(constants.buffer), constants.size},
                   {id(geometry.instances.buffer), geometry.instances.size});
        geometry.upload(view.instances);
        constants.write(&view.uniforms, sizeof(view.uniforms));
        const bool culled = view.indirect();
        const auto cmd = timing.begin();
        effects.open();
        view.dispatch(arguments, [&] {
            timing.pass("Cull");
            vk::EffectContext::Recorder recorder(cmd);
            culling.record(effects, recorder, view.uniforms.viewProjection, effects.source(geometry.instances), view.instances.size());
        });
        timing.pass("Forward");
        vk::beginPass(cmd, displayFrame ? display : sample, target.frame, size, view.clear);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &frame, 0, nullptr);
        geometry.bindMesh(cmd);
        unsigned previous = UINT32_MAX, material = UINT32_MAX;
        batch.record(arguments, [&](const rhi::GraphicsBinding& state) {
            const auto program = state.pipeline.handle.id.slot;
            const auto slot = state.material.handle.id.slot;
            if (previous != program) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[program]);
                previous = program;
            }
            if (material != slot) {
                material = slot;
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &materials[slot], 0, nullptr);
            }
        }, [&](rhi::Indexed call) {
            vkCmdDrawIndexed(cmd, call.indexCount, call.instanceCount, call.firstIndex, 0, call.firstInstance);
        }, [&](const rhi::Indirect& run) {
            // Preserve the single-command path without multiDrawIndirect.
            for (unsigned i = 0; i < run.count; ++i)
                vkCmdDrawIndexedIndirect(cmd, culling.arguments()->buffer, run.offset(i), 1, run.stride);
        });
        vkCmdEndRenderPass(cmd);
        fw::Submission submission(flight);
        submit(displayFrame ? target.color.image : VK_NULL_HANDLE, size, [&](bool) {
            submission.accepted(context.submittedSerial());
            passes::submitted(context.submittedSerial(), effects, culled ? &culling : nullptr);
            geometry.skin.committed();
            if (!displayFrame)
                forward.recorded(view);
        }, &flight);
        if (displayFrame)
            forward.rendered();
    }
    void present(const Hud& overlay, glm::vec4 clear) {
        if (config.materialMaps)
            throw std::logic_error("Display targets require Config::materialMaps = false");
        validateLighting({.clear = clear});
        detail::checkHud(overlay.quads(), geometry.textures.formats, forward.drawn());
        context.wait();
        const auto size = window->color.extent;
        effects.begin(0);
        if (!overlay.empty() && !hud.ready())
            hud.create(effects, 1);
        hud.prepare(effects, 0, overlay, {size.width, size.height}, false, 0, geometry.textures.formats, [&](std::uint32_t key) {
            return effects.source(key & HudQuad::feed ? views.feeds.at(key & ~HudQuad::feed).color : *geometry.textures.images.at(key).texture);
        });
        const auto cmd = timing.begin();
        effects.open();
        timing.pass(overlay.empty() ? render::ProfileName("Clear") : render::ProfileName("HUD"));
        vk::EffectContext::Recorder recorder(cmd);
        hud.record(effects, recorder, {.pass = composite, .frame = canvas, .background = &clear});
        const bool shown = submit(window->color.image, size, [&](bool delivered) {
            passes::submitted(context.submittedSerial(), effects, hud);
            const auto token = forward.submitted(overlay);
            if (delivered)
                forward.presented(token);
            else
                forward.missed();
        });
        if (!shown)
            forward.rendered();
    }
};

Device::Device(render::Scene& scene, const Config& config) {
    initMaps(scene, config.materialMaps);
    impl_ = std::make_unique<Impl>(scene, config);
}
Device::~Device() = default;
std::string Device::adapter() const {
    return impl_->context.properties.deviceName;
}
TextureStats Device::textureStats() const {
    return impl_->geometry.textures.stats;
}
unsigned Device::compiling() const noexcept {
    return 0;
}
void Device::resize(unsigned w, unsigned h) {
    impl_->resize(w, h, impl_->config.offscreenClear);
}
void Device::resize(unsigned w, unsigned h, glm::vec4 hint) {
    impl_->resize(w, h, hint);
}
void Device::render(const render::FramePacket<>& packet, const Lighting& lighting) {
    auto& p = *impl_;
    const auto size = p.window->color.extent;
    auto view = p.forward.window(packet, lighting, {size.width, size.height}, p.geometry.draws.size(),
                                 p.culling.enabled());
    p.draw(*p.window, view);
}
void Device::setTargets(std::span<const RenderTarget> targets) {
    impl_->targets(targets);
}
void Device::renderTo(unsigned id, const render::FramePacket<>& packet, const Lighting& lighting) {
    if (id >= impl_->views.feeds.size())
        throw std::invalid_argument("Render target out of range");
    auto& feed = impl_->views.feeds[id];
    auto view = impl_->forward.target(id, feed.identity, packet, lighting, impl_->geometry.draws.size());
    impl_->draw(feed, view);
}
void Device::present(const Hud& hud, glm::vec4 clear) {
    impl_->present(hud, clear);
}
DisplayStats Device::displayStats() const {
    return impl_->forward.stats();
}
void Device::setMaterialMaps(std::span<const MaterialMap> maps) {
    prepareMaps(maps);
    auto& g = impl_->geometry;
    impl_->context.wait();
    if (maps.empty())
        g.edited = {};
    else {
        const detail::MapSet plan(g.maps.size(), maps);
        g.edited = g.bind(impl_->context, &plan, impl_->config);
    }
}
void Device::capture(const std::filesystem::path& path) const {
    if (!impl_->forward.canCapture())
        throw std::logic_error("Render a frame before Vulkan capture");
    vk::capture(impl_->context, impl_->window->color, path);
}
render::CompressionSupport compressionSupport(const Config& config) {
    auto request = config;
    request.window = nullptr;
    request.vulkanSurface = nullptr;
    const vk::Context context(request);
    auto result = vk::support(context);
    result.forceUncompressed = config.forceUncompressedTextures;
    return result;
}
} // namespace engine::gpu
