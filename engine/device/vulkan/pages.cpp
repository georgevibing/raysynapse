// SPDX-License-Identifier: MIT
#include "pages.hpp"
#include "clusters.hpp"
#include "draws.hpp"
#include "material.hpp"
#include "page-order.hpp"
#include "../passes/pages.hpp"
#include "../passes/scene-draws.hpp"
#include "../passes/visibility.hpp"
#include <exception>
#include <optional>
#include <semaphore>
#include <thread>

namespace engine::gpu::vk {
namespace {
constexpr auto depth = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
constexpr auto read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
constexpr auto dst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
constexpr auto transfer = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
constexpr auto aspect = VK_IMAGE_ASPECT_DEPTH_BIT;

Pass depthPass(VkDevice device, VkFormat format, bool clear) {
    VkAttachmentDescription z{};
    z.format = format;
    z.samples = VK_SAMPLE_COUNT_1_BIT;
    z.loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    z.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    z.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    z.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    z.initialLayout = z.finalLayout = depth;
    const VkAttachmentReference attachment{0, depth};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.pDepthStencilAttachment = &attachment;
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = info.subpassCount = 1;
    info.pAttachments = &z;
    info.pSubpasses = &subpass;
    return Pass::make(device, "Create shadow page pass", vkCreateRenderPass, &info);
}

Sampler shadowFilter(VkDevice device, bool compare) {
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.magFilter = info.minFilter = compare ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.compareEnable = compare;
    info.compareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
    return Sampler::make(device, "Create shadow filter", vkCreateSampler, &info);
}

struct Access {
    VkPipelineStageFlags stage;
    VkAccessFlags mask;
};
Access access(VkImageLayout layout) {
    switch (layout) {
    case read:
        return {VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_SHADER_READ_BIT};
    case depth:
        return {VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
    case src:
        return {VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT};
    case dst:
        return {VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT};
    default:
        return {VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0};
    }
}
void change(VkCommandBuffer cmd, const Image& image, unsigned first, unsigned count, VkImageLayout before,
            VkImageLayout after) {
    const auto a = access(before), b = access(after);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = a.mask;
    barrier.dstAccessMask = b.mask;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.oldLayout = before;
    barrier.newLayout = after;
    barrier.image = image.image;
    barrier.subresourceRange = {aspect, 0, 1, first, count};
    vkCmdPipelineBarrier(cmd, a.stage, b.stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}
} // namespace

// A worker only records complete page passes. It never submits, waits on a
// device fence, or shares a command pool with the camera recording thread.
struct Pages::Worker {
    struct Slot {
        Owner<VkCommandPool, vkDestroyCommandPool> pool;
        VkCommandBuffer commands{};
    };
    std::array<Slot, Context::maxFlights> slots;
    Slot* current{};
    Pages* pages{};
    const Geometry* geometry{};
    const detail::Constants* frame{};
    bool lobes{};
    std::exception_ptr error;
    std::binary_semaphore start{0}, done{0};
    std::thread thread{[this] { run(); }};

    ~Worker() {
        pages = nullptr;
        start.release();
        thread.join();
    }

    void reserve(Context& ctx, unsigned flight) {
        current = &slots[flight];
        if (current->commands)
            return;
        const VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                           VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, ctx.family};
        auto owner =
            decltype(Slot::pool)::make(ctx.device, "Create shadow command pool", vkCreateCommandPool, &pool);
        const VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr,
                                                     owner, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        VkCommandBuffer cmd{};
        check(vkAllocateCommandBuffers(ctx.device, &allocation, &cmd), "Allocate shadow commands");
        current->pool = std::move(owner);
        current->commands = cmd;
    }

    void run() {
        for (;;) {
            start.acquire();
            if (!pages)
                return;
            try {
                const auto cmd = current->commands;
                check(vkResetCommandPool(current->pool.device, current->pool, 0),
                      "Reset shadow command pool");
                const VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                                    VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
                check(vkBeginCommandBuffer(cmd, &info), "Begin shadow commands");
                geometry->bindMesh(cmd);
                pages->encode(cmd, *frame, *geometry, lobes, nullptr);
                check(vkEndCommandBuffer(cmd), "End shadow commands");
            } catch (...) {
                error = std::current_exception();
            }
            done.release();
        }
    }
};

struct Pages::State {
    static constexpr unsigned flights = Context::maxFlights;
    VkDevice device;
    std::array<Buffer, flights> tables, matrices;
    Image active, still;
    View array;
    Sampler wrap, compare, nearest;
    SetLayout bindings;
    Layout layout;
    Pool pool;
    Pass clear, load;
    MaterialPass programs;
    PageOrder order;
    bool groupCasters{};
    bool serial{};
    std::unique_ptr<Worker> worker;
    ClusterDraw collected;
    struct Layer {
        View view;
        Framebuffer target;
    };
    std::vector<Layer> layers;
    std::array<VkDescriptorSet, flights> sets{};
    unsigned activeSlot = 0;
    passes::pages::Batch batch;
    passes::SurfaceTable<SceneRecorder<>> surfaces;
    std::vector<detail::PageFrame> transforms;

    State(Context& ctx, const Config& config, const Quality& quality, const Geometry& geometry)
        : device(ctx.device) {
        groupCasters = !config.debugShaders;
        for (unsigned k = 0; k < flights; ++k) {
            tables[k] = Buffer(ctx, render::shadows::MAX_BYTES, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            matrices[k] =
                Buffer(ctx, sizeof(detail::PageFrame) * quality.shadowPages, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        }
        const auto count = quality.shadowPages;
        const VkExtent2D extent{quality.pageSize, quality.pageSize};
        if (count > ctx.properties.limits.maxImageArrayLayers ||
            extent.width > ctx.properties.limits.maxFramebufferWidth ||
            extent.height > ctx.properties.limits.maxFramebufferHeight)
            throw std::length_error("Shadow pages exceed Vulkan device limits");
        // Keep D32 for reversed page depth. Linear comparison sampling does not
        // require ordinary linear filtering. The other page sampler is nearest.
        const auto usage = sampledDepthUsage | (quality.movingShadows ? transfer : 0);
        const auto format = depthFormat(ctx, {.usage = usage, .requireD32 = true});
        constexpr VkImageUsageFlags copy = transfer | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (quality.movingShadows)
            (void)depthFormat(ctx, {.usage = copy, .requireD32 = true});
        active = Image(ctx, extent, format, usage, aspect, 1, count);
        if (quality.movingShadows)
            still = Image(ctx, extent, format, copy, aspect, 1, count);
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = active.image;
        view.format = format;
        // A single reserved page still uses a Texture2DArray in the receiver.
        view.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        view.subresourceRange = {aspect, 0, 1, 0, count};
        array = View::make(device, "Create shadow page array view", vkCreateImageView, &view);
        clear = depthPass(device, format, true);
        load = depthPass(device, format, false);
        layers.resize(count);
        for (unsigned i = 0; i < count; ++i) {
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.subresourceRange = {aspect, 0, 1, i, 1};
            auto& layer = layers[i];
            layer.view = View::make(device, "Create shadow page layer", vkCreateImageView, &view);
            layer.target = framebuffer(device, clear, extent, std::array{layer.view.value});
        }
        wrap = sampler(device, VK_SAMPLER_ADDRESS_MODE_REPEAT,
                       ctx.features.samplerAnisotropy
                           ? (std::min)(8.f, ctx.properties.limits.maxSamplerAnisotropy)
                           : 1.f);
        compare = shadowFilter(device, true);
        nearest = shadowFilter(device, false);
        constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
        bindings =
            descriptorLayout(device, {{0, uniform}, {1, storage}, {2, filter, VK_SHADER_STAGE_FRAGMENT_BIT}});
        pool = descriptorPool(device, flights, {{uniform, flights}, {storage, flights}, {filter, flights}});
        for (unsigned k = 0; k < flights; ++k) {
            sets[k] = allocate(device, pool, bindings);
            const VkDescriptorBufferInfo range{matrices[k].buffer, 0, sizeof(detail::PageFrame)};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = sets[k];
            write.descriptorCount = 1;
            write.descriptorType = uniform;
            write.pBufferInfo = &range;
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
            bindBuffer(device, sets[k], 1, storage, geometry.instances);
            bindSampler(device, sets[k], 2, wrap);
        }
        layout = materialLayout(device, bindings, geometry);
        MaterialShaders stages(ctx, config.shaderDirectory, quality);
        const auto vs = stages("page-vs"), ps = stages("page-ps");
        const Graphics page{.pass = clear,
                            .layout = layout,
                            .vs = vs,
                            .ps = ps,
                            .compare = VK_COMPARE_OP_GREATER,
                            .depthOnly = true};
        programs.build(stages, page, "page", "page-ps");
        collected.configure(page, bindings, quality, "page-ps", "page-ps", true);
        const auto cmd = ctx.begin();
        change(cmd, active, 0, count, VK_IMAGE_LAYOUT_UNDEFINED, read);
        if (still.image)
            change(cmd, still, 0, count, VK_IMAGE_LAYOUT_UNDEFINED, read);
        ctx.submit();
        ctx.wait();
    }
};

Pages::Pages(Context& ctx, const Config& config, const Quality& quality, const Geometry& geometry)
    : state(std::make_unique<State>(ctx, config, quality, geometry)) {}
Pages::~Pages() = default;
void Pages::bind(VkDescriptorSet set, unsigned flight) const {
    const auto& p = *state;
    bindBuffer(p.device, set, 7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, p.tables[flight]);
    bindTexture(p.device, set, 8, p.array);
    bindSampler(p.device, set, 9, p.compare);
    bindSampler(p.device, set, 10, p.nearest);
}
const Buffer& Pages::table(unsigned flight) const { return state->tables[flight]; }
std::pair<VkImageView, std::uint64_t> Pages::layers() const { return {state->array, state->active.serial}; }
void Pages::rebind(const Geometry& geometry) noexcept {
    rebind(geometry.instances, 0);
}
void Pages::rebind(const Buffer& instances, unsigned flight) noexcept {
    const auto& p = *state;
    bindBuffer(p.device, p.sets[flight], 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, instances);
}
void Pages::prepare(std::span<const uint32_t> words, std::span<const render::shadows::Update> changes,
                    unsigned flight) {
    auto& p = *state;
    const passes::pages::Batch batch(words, changes, p.active.extent.width, p.layers.size(), bool(p.still.image));
    p.activeSlot = flight;
    p.tables[flight].write(words.data(), words.size_bytes());
    p.transforms.resize(changes.size());
    p.batch = batch;
}
bool Pages::changed() const {
    return !state->batch.empty();
}
Pages::Recording::Recording(Context& ctx, Pages* pages, const detail::Constants& frame,
                            const Geometry& geometry, bool lobes) {
    if (!pages || geometry.runs || geometry.source.preserveOpaqueOrder)
        return;
    auto& p = *pages->state;
    if (p.serial || !p.groupCasters || p.batch.draws() < 512)
        return;
    // beginSlot has already retired this slot on the queue. If optional
    // recording resources are unavailable, keep encoding on the caller.
    try {
        if (!p.worker)
            p.worker = std::make_unique<Worker>();
        ctx.reserveSplit();
        p.worker->reserve(ctx, p.activeSlot);
    } catch (const std::system_error&) {
        p.serial = true;
    } catch (const OutOfMemory&) {
        p.serial = true;
    } catch (const std::bad_alloc&) {
        p.serial = true;
    }
    if (p.serial)
        return;
    pending = p.worker.get();
    pending->pages = pages;
    pending->frame = &frame;
    pending->geometry = &geometry;
    pending->lobes = lobes;
    pending->start.release();
}

VkCommandBuffer Pages::Recording::commands() const {
    return pending ? pending->current->commands : VK_NULL_HANDLE;
}

Pages::Recording::~Recording() {
    if (pending) {
        pending->done.acquire();
        pending->error = nullptr;
    }
}

void Pages::Recording::finish() {
    if (auto* worker = std::exchange(pending, nullptr)) {
        worker->done.acquire();
        if (worker->error)
            std::rethrow_exception(std::exchange(worker->error, nullptr));
    }
}

void Pages::encode(VkCommandBuffer cmd, const detail::Constants& frame, const Geometry& geometry, bool lobes,
                   const Clusters* taken) {
    auto& p = *state;
    if (p.batch.empty())
        return;
    const auto size = p.active.extent;
    p.batch.constants<detail::PageFrame>(frame.temporal.z, frame.eyeTime.w, [&](size_t i, unsigned, const detail::PageFrame& value) {
        p.transforms[i] = value;
    });
    p.matrices[p.activeSlot].write(p.transforms.data(), p.transforms.size() * sizeof(detail::PageFrame));
    const VkViewport viewport{0, float(size.height), float(size.width), -float(size.height), 0, 1};
    const VkRect2D rect{{}, size};
    const VkClearValue zero{};
    const auto& materials = geometry.current();
    p.surfaces.begin(geometry.source.materials.size());
    DrawSources sources{.triangles = geometry.indices.buffer};
    if (taken)
        taken->picks.lend(sources);
    const auto layer = [&](size_t changeIndex, const auto& page, const auto& batch) {
        const auto slot = page.slot;
        VkImageLayout layout = read;
        const uint32_t offset = uint32_t(changeIndex * sizeof(detail::PageFrame));
        const auto draw = [&](size_t, const auto&, std::span<const unsigned> ids, bool clear) {
            change(cmd, p.active, slot, 1, layout, depth);
            layout = depth;
            VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            begin.renderPass = clear ? p.clear.value : p.load.value;
            begin.framebuffer = p.layers[slot].target;
            begin.renderArea = rect;
            begin.clearValueCount = 1;
            begin.pClearValues = &zero;
            vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &rect);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 0, 1,
                                    &p.sets[p.activeSlot], 1, &offset);
            const auto ranges =
                page.ranges.empty() ? std::span<const render::Draw>(geometry.draws) : page.ranges;
            if (taken)
                taken->rounds.page(changeIndex, !clear);
            else if (p.groupCasters && !geometry.runs && !geometry.source.preserveOpaqueOrder)
                ids = p.order.group(ids, ranges, geometry.source.materials, lobes);
            SceneRecorder<> to(geometry.owner, cmd, sources);
            passes::record(to, {.draws = ranges, .runs = geometry.runs, .gathered = taken ? &taken->gathered : nullptr}, ids,
                           [&](unsigned material, bool collected, auto& bound) {
                if (collected)
                    p.collected.surface(bound, taken->picks, geometry, materials, material, {p.programs, lobes});
                else
                    bound = p.surfaces.get(material, [&](auto& found) {
                        surface(found, p.programs, p.layout, geometry, materials, material, lobes);
                    });
            });
            vkCmdEndRenderPass(cmd);
        };
        batch.record(draw, [&](const auto& transfers) {
            transfers.copies([&](unsigned, bool save) {
                const auto target = save ? src : dst;
                change(cmd, p.active, slot, 1, layout, target);
                layout = target;
                const auto other = save ? dst : src;
                change(cmd, p.still, slot, 1, read, other);
                const VkImageSubresourceLayers layer{aspect, 0, slot, 1};
                const VkImageCopy copy{layer, {}, layer, {}, {size.width, size.height, 1}};
                const auto from = save ? p.active.image : p.still.image;
                const auto to = save ? p.still.image : p.active.image;
                vkCmdCopyImage(cmd, from, src, to, dst, 1, &copy);
                change(cmd, p.still, slot, 1, other, read);
            });
        });
        if (layout != read)
            change(cmd, p.active, slot, 1, layout, read);
    };
    p.batch.turns(taken ? &taken->lists : nullptr, [&](unsigned turn) {
        EffectContext::Recorder recorder(cmd);
        taken->picks.pick(taken->effects, recorder, turn);
    }, [&](const auto& pages) { pages.layers(layer); });
}
} // namespace engine::gpu::vk
