// SPDX-License-Identifier: MIT
#include "geometry.hpp"
#include "capture.hpp"
#include "draws.hpp"
#include "../passes/forward-device.hpp"
#include "../../render/console.hpp"
#include "effects.hpp"
#include "pass-timing.hpp"
#include <algorithm>
#include <bit>
#include <cstdio>

namespace engine::gpu {
namespace fw = passes::forward;
namespace {
using namespace vk;
// An image that a view draws to, the window among them.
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
static_assert(sizeof(cull::Indexed) == sizeof(VkDrawIndexedIndirectCommand));
static_assert(offsetof(cull::Indexed, firstInstance) == offsetof(VkDrawIndexedIndirectCommand, firstInstance));

// Whether the graphics card can cull so many draws.
bool canCull(const Context& context, std::size_t draws, const Buffer& instances) {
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

// The part of gpu::Device that is Vulkan. See passes/forward-device.hpp for its calls. Each view is a submission, and the next
// one waits for it.
struct ForwardAdapter {
    using Gpu = EffectContext;
    using Recorder = SceneRecorder<>;
    using Feed = Target;
    static constexpr bool together = false, late = false;
    static constexpr auto numbering = cull::FIRST_INSTANCE_ID;

    Context context;
    PassTimer timing{context};
    Geometry geometry;
    Config config;
    const bool offscreen;
    VkFormat depth;
    Pass display, sample;
    Pass composite; // Of a present, with its background.
    SetLayout frameLayout;
    Layout layout;
    Buffer constants;
    Sampler wrap;
    Pool pool;
    VkDescriptorSet frame{};
    std::array<Program, 4> pipelines; // One-sided and two-sided, then both with blending.
    std::unique_ptr<Target> window;
    Framebuffer behind; // The window for a HUD.
    std::vector<Feed> feeds;
    Geometry::Bindings monitors;
    fw::Lease flight;
    bool viewed = false; // The open commands have a view.
    VkCommandBuffer cmd{};

    ForwardAdapter(render::Scene& scene, const Config& cfg)
        : context(cfg), geometry(context, scene, cfg), config(cfg), offscreen(!cfg.window && !cfg.vulkanSurface), depth(depthFormat(context)) {
        config.vulkanSurface = nullptr;
        const auto d = context.device;
        display = colorPass(d, depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        sample = colorPass(d, depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        composite = overlayPass(d, output, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_SAMPLE_COUNT_1_BIT, true);
        frameLayout = descriptorLayout(d, {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER},
                                           {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
                                           {2, VK_DESCRIPTOR_TYPE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT}});
        layout = pipelineLayout(d, {frameLayout, geometry.materials});
        pool = descriptorPool(d, 1, {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_SAMPLER, 1}});
        constants = Buffer(context, sizeof(Uniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        wrap = sampler(d, VK_SAMPLER_ADDRESS_MODE_REPEAT);
        frame = allocate(d, pool, frameLayout);
        bindBuffer(d, frame, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, constants);
        bindBuffer(d, frame, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, geometry.instances);
        bindSampler(d, frame, 2, wrap);
        const auto vs = shader(d, cfg.shaderDirectory / "forward-vs.spv");
        const auto ps = shader(d, cfg.shaderDirectory / "forward-ps.spv");
        for (unsigned i = 0; i < 4; i++)
            pipelines[i] = graphics(context, {.pass = display, .layout = layout, .vs = vs, .ps = ps, .twoSided = bool(i & 1), .blended = bool(i & 2)});
    }

    [[nodiscard]] EffectContext effects() { return EffectContext(context, config.shaderDirectory); }
    [[nodiscard]] bool culls(std::size_t draws) const { return canCull(context, draws, geometry.instances); }
    template<class Handle>
    [[nodiscard]] static std::uint64_t id(Handle handle) { return std::bit_cast<std::uint64_t>(handle); }
    [[nodiscard]] static std::uint64_t number(const EffectContext::Buffer& buffer) { return id(buffer.buffer); }

    [[nodiscard]] std::string adapterName() const { return context.properties.deviceName; }
    [[nodiscard]] TextureStats textureStats() const { return geometry.textures.stats; }
    [[nodiscard]] unsigned compiling() const noexcept { return 0; }
    [[nodiscard]] rhi::Extent size() const { return {window->color.extent.width, window->color.extent.height}; }
    [[nodiscard]] bool mapped() const { return config.materialMaps; }
    [[nodiscard]] const auto& formats() const { return geometry.textures.formats; }
    [[nodiscard]] std::size_t materialCount() const { return geometry.maps.size(); }
    [[nodiscard]] unsigned limit() const {
        const auto& limits = context.properties.limits;
        return std::min({limits.maxImageDimension2D, limits.maxFramebufferWidth, limits.maxFramebufferHeight,
                         limits.maxViewportDimensions[0], limits.maxViewportDimensions[1]});
    }
    [[nodiscard]] unsigned firstSkinned() const { return geometry.skin.firstDraw(); }
    [[nodiscard]] fw::Mesh mesh() const {
        return {geometry.draws, geometry.runs, {id(geometry.vertices.buffer), geometry.vertexBytes},
                {id(geometry.indices.buffer), geometry.indexBytes}, id(layout.value)};
    }
    [[nodiscard]] fw::Material<Recorder> material(bool blended, unsigned slot, bool monitored) const {
        const bool twoSided = geometry.twoSided.at(slot) != 0;
        const VkPipeline program = pipelines[2 * unsigned(blended) + twoSided];
        const auto table = (monitored ? monitors.sets : geometry.current()).at(slot);
        return {twoSided, id(program), id(table), {{program, layout}, {frame, table}}};
    }
    [[nodiscard]] static EffectContext::Source picture(const EffectContext& effects, const Feed& feed) { return effects.source(feed.color); }
    [[nodiscard]] EffectContext::Source texture(const EffectContext& effects, unsigned index) const {
        return effects.source(*geometry.textures.images.at(index).texture);
    }

    void check() const {}
    void failed() noexcept {} // The next turn starts its commands again.
    void finish() noexcept {
        try {
            context.wait();
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
        }
    }
    bool resize(unsigned w, unsigned h, const glm::vec4&) {
        if (!w || !h || w > limit() || h > limit())
            throw std::invalid_argument("Invalid Vulkan drawable size");
        if (window && w == window->shape.width && h == window->shape.height)
            return false;
        context.wait();
        auto next = std::make_unique<Target>(context, display, depth, RenderTarget{w, h}, true);
        auto shown = framebuffer(context.device, composite, {w, h}, std::array{next->color.view});
        context.resize(w, h);
        window = std::move(next), behind = std::move(shown);
        return true;
    }
    void changeMaps(std::span<const MaterialMap> maps) {
        context.wait();
        if (maps.empty()) {
            geometry.edited = {};
            return;
        }
        const detail::MapSet plan(geometry.maps.size(), maps);
        geometry.edited = geometry.bind(context, &plan, config);
    }

    [[nodiscard]] Feed feed(const RenderTarget& shape) { return {context, sample, depth, shape, false}; }
    void replace(std::vector<Feed> next, bool monitored) {
        context.wait();
        Geometry::Bindings tables;
        if (monitored) {
            std::vector<VkImageView> views(geometry.maps.size());
            for (const auto& target : next)
                if (target.shape.material != UINT32_MAX)
                    views[target.shape.material] = target.albedo;
            tables = geometry.bind(context, nullptr, config, views);
        }
        WaitGuard uploads{context};
        if (!next.empty()) {
            // A monitor can be visible before its first draw. The HUD still
            // requires an explicitly rendered image.
            const auto clears = context.begin();
            for (auto& target : next) {
                beginPass(clears, sample, target.frame, target.color.extent, {0, 0, 0, 1});
                vkCmdEndRenderPass(clears);
            }
            uploads.armed = true;
            context.submit();
        }
        feeds = std::move(next);
        monitors = std::move(tables);
        uploads.armed = false;
    }

    bool turn(EffectContext& effects, bool) {
        context.wait();
        const auto lastUse = flight.ticket().serial;
        fw::retire(flight, context.finished(lastUse) ? lastUse : 0);
        viewed = false;
        effects.begin(0);
        return true;
    }
    void open(EffectContext& effects) {
        cmd = timing.begin();
        effects.open();
    }
    [[nodiscard]] fw::Upload<EffectContext> write(EffectContext& effects, const fw::View& view) {
        geometry.upload(view.instances);
        constants.write(&view.uniforms, sizeof(view.uniforms));
        open(effects);
        return {{id(constants.buffer), constants.size}, {id(geometry.instances.buffer), geometry.instances.size}, effects.source(geometry.instances)};
    }
    [[nodiscard]] EffectContext::Recorder recorder(EffectContext&, render::ProfileName name) {
        timing.pass(name);
        return EffectContext::Recorder(cmd);
    }
    [[nodiscard]] EffectContext::Target canvas(const glm::vec4& clear) const { return {.pass = composite, .frame = behind, .background = &clear}; }
    template<class Record>
    void pass(Feed* feed, const fw::View& view, const EffectContext::Buffer* arguments, Record record) {
        const auto& target = feed ? *feed : *window;
        const auto extent = target.color.extent;
        if (view.extent != rhi::Extent{extent.width, extent.height})
            throw std::logic_error("Vulkan forward target no longer matches the prepared view");
        timing.pass("Forward");
        beginPass(cmd, feed ? sample : display, target.frame, extent, view.clear);
        geometry.bindMesh(cmd);
        const DrawSources sources{.triangles = geometry.indices.buffer, .tested = arguments ? VkBuffer(arguments->buffer) : VK_NULL_HANDLE};
        SceneRecorder to(context, cmd, sources);
        record(to);
        vkCmdEndRenderPass(cmd);
        viewed = true;
    }

    [[nodiscard]] fw::Lease& lease() { return flight; }
    // Without a view the last one keeps its lease, even when the queue refuses a HUD after it.
    [[nodiscard]] std::span<fw::Lease> leases() { return {&flight, viewed}; }
    // The queue can accept work and then fail to present it. A minimized
    // swapchain can also skip presentation while producing a valid capture.
    template<class Accepted>
    bool send(bool present, Accepted accepted) {
        const auto before = context.presented;
        bool delivered = false;
        timing.submitChecked(present ? VkImage(window->color.image) : VK_NULL_HANDLE, window->color.extent,
            [&](std::uint64_t serial, bool returned) {
                delivered = returned && (!present || offscreen || context.presented != before);
                accepted(serial);
                if (viewed)
                    geometry.skin.committed();
            },
            [&] {
                for (auto& lease : leases())
                    lease.rejected();
            });
        return delivered;
    }
};
} // namespace engine::gpu

#include "../passes/forward-calls.hpp"

namespace engine::gpu {
void Device::capture(const std::filesystem::path& path) const {
    if (!impl_->canCapture())
        throw std::logic_error("Render a frame before Vulkan capture");
    vk::capture(impl_->adapter.context, impl_->adapter.window->color, path);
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
