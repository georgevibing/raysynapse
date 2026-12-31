// SPDX-License-Identifier: MIT
#include "hud.hpp"

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace engine::gpu::vk {
namespace {
struct HudFrame {
    float inverseWidth, inverseHeight;
    uint32_t base, reserved;
};
static_assert(sizeof(HudFrame) == 16);

void recordGlyphUpload(VkCommandBuffer commands, VkBuffer staging, VkImage image,
                       const VkBufferImageCopy& copy, bool fresh, bool replace) {
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.image = image;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.oldLayout =
        fresh || replace ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcAccessMask = fresh || replace ? 0 : VK_ACCESS_SHADER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(commands,
                         fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    vkCmdCopyBufferToImage(commands, staging, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &barrier);
}

// Preserve earlier rows on an incremental upload. A new sheet always uploads
// all its texels, including a host-provided sheet without a write history.
void uploadGlyphsNow(Context& context, Image& image, detail::GlyphUploads::Rows rows, bool fresh, bool replace) {
    const auto width = image.extent.width;
    const auto bytes = size_t(width) * rows.count;
    Buffer staging(context, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    staging.write(rows.pixels, bytes);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset.y = static_cast<int32_t>(rows.first);
    copy.imageExtent = {width, rows.count, 1};
    const auto commands = context.begin();
    recordGlyphUpload(commands, staging.buffer, image.image, copy, fresh, replace);
    context.submit();
    context.wait();
}
} // namespace

struct HudPass::State {
    SetLayout frameLayout, sourceLayout;
    Layout layout;
    Program program;
    Sampler clamp;
    Image coverage;
    Buffer glyphStage;
    VkBufferImageCopy glyphCopy{};
    bool glyphUpload = false;
    bool glyphReplace = false;
    bool coverageInitialized = false;
    detail::GlyphUploads uploads;
    detail::GlyphUploads pendingUploads;
    std::shared_ptr<const render::GlyphSheet> sheet;
    std::shared_ptr<const render::GlyphSheet> pendingSheet;
    bool hasPendingGlyphs = false;
    Buffer frame, records;
    Pool pool;
    VkDescriptorSet frameSet{};
    std::vector<VkDescriptorSet> sources;

    struct Batch {
        uint32_t first, count, slot;
    };
    std::vector<HudQuad> scratch;
    std::vector<uint32_t> lookup;
    std::vector<VkImageView> views;
    std::vector<Batch> batches;

    State(Context& context, const std::filesystem::path& directory, VkRenderPass pass) {
        const auto device = context.device;
        const auto vs = shader(device, directory / "hud-vs.spv");
        const auto ps = shader(device, directory / "hud-ps.spv");
        frameLayout =
            descriptorLayout(device, {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER},
                                      {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_VERTEX_BIT},
                                      {2, VK_DESCRIPTOR_TYPE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT}});
        sourceLayout =
            descriptorLayout(device, {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_SHADER_STAGE_FRAGMENT_BIT}});
        layout = pipelineLayout(device, {frameLayout, sourceLayout});
        program = graphics(context, {.pass = pass,
                                    .layout = layout,
                                    .vs = vs,
                                    .ps = ps,
                                    .mesh = false,
                                    .twoSided = true,
                                    .depth = false,
                                    .blended = true,
                                    .premultiplied = true});
        clamp = sampler(device, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
        frame = Buffer(context, sizeof(HudFrame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    }

    void clearPendingGlyphs() noexcept {
        glyphUpload = false;
        glyphReplace = false;
        hasPendingGlyphs = false;
        pendingSheet.reset();
    }

    void glyphs(Context& context, const std::shared_ptr<const render::GlyphSheet>& next,
                bool inlineUpload) {
        clearPendingGlyphs();
        // Even a rectangle-only draw must bind a sampled image. Its texel is ignored.
        if (!next && coverage.image && coverageInitialized)
            return;
        auto copied = uploads;
        const auto size = next ? next->size : 1u;
        const uint8_t white = 255;
        const bool replace =
            !coverage.image || !coverageInitialized || next != sheet || copied.resized(*next);
        auto rows = next ? copied.take(next) : detail::GlyphUploads::Rows{};
        if (replace)
            rows = {0, size, next ? next->coverage.data() : &white};
        if (inlineUpload) {
            if (rows.count) {
                const auto bytes = size_t(size) * rows.count;
                Image nextImage;
                const bool resizeImage = coverage.extent.width != size;
                if (resizeImage)
                    nextImage = Image(context, {size, size}, VK_FORMAT_R8_UNORM,
                                      VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
                Buffer nextStage;
                const bool growStage = !glyphStage.buffer || glyphStage.size < bytes;
                if (growStage)
                    nextStage = Buffer(context, std::bit_ceil(std::max<size_t>(bytes, 4096)),
                                       VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
                if (resizeImage) {
                    coverage = std::move(nextImage);
                    coverageInitialized = false;
                }
                if (growStage)
                    glyphStage = std::move(nextStage);
                glyphStage.write(rows.pixels, bytes);
                glyphCopy = {};
                glyphCopy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                glyphCopy.imageOffset.y = static_cast<int32_t>(rows.first);
                glyphCopy.imageExtent = {size, rows.count, 1};
                glyphUpload = true;
                glyphReplace = replace || !coverageInitialized;
            }
            pendingSheet = next;
            pendingUploads = std::move(copied);
            hasPendingGlyphs = true;
            return;
        }
        if (rows.count) {
            if (coverage.extent.width != size) {
                Image image(context, {size, size}, VK_FORMAT_R8_UNORM,
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
                uploadGlyphsNow(context, image, rows, true, true);
                coverage = std::move(image);
            } else {
                uploadGlyphsNow(context, coverage, rows, !coverageInitialized, replace);
            }
            coverageInitialized = true;
        }
        sheet = next;
        uploads = std::move(copied);
    }

    void descriptors(VkDevice device) {
        if (sources.size() < views.size()) {
            const auto count = std::bit_ceil(static_cast<uint32_t>(views.size()));
            auto next = descriptorPool(device, count + 1,
                                       {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
                                        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1},
                                        {VK_DESCRIPTOR_TYPE_SAMPLER, 1},
                                        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, count}});
            const auto constants = allocate(device, next, frameLayout);
            std::vector<VkDescriptorSet> slots(count);
            for (auto& slot : slots)
                slot = allocate(device, next, sourceLayout);
            pool = std::move(next);
            frameSet = constants;
            sources = std::move(slots);
            bindBuffer(device, frameSet, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, frame);
            bindSampler(device, frameSet, 2, clamp);
        }
        bindBuffer(device, frameSet, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, records);
        for (size_t i = 0; i < views.size(); ++i)
            bindTexture(device, sources[i], 0, views[i]);
    }
};

HudPass::HudPass(Context& device, const std::filesystem::path& directory, const TextureSet& sceneTextures,
                 VkRenderPass renderPass)
    : context(device), shaders(directory), textures(sceneTextures), pass(renderPass) {}

HudPass::~HudPass() = default;

void HudPass::prepare(const Hud& hud, VkExtent2D extent, std::span<const VkImageView> feeds,
                      std::span<const uint8_t> rendered, float white, bool inlineUpload) {
    if (state)
        state->clearPendingGlyphs();
    if (hud.empty())
        return;
    if (!extent.width || !extent.height)
        throw std::invalid_argument("HUD output must have a positive width and height");
    if (textures.formats.size() != textures.images.size())
        throw std::logic_error("Incomplete Vulkan HUD texture set");
    const auto& sheet = hud.glyphSheet();
    if (sheet && (!sheet->valid() || sheet->size > context.properties.limits.maxImageDimension2D))
        throw std::invalid_argument("Invalid or oversized Vulkan HUD glyph sheet");
    modes.resize(textures.formats.size());
    std::ranges::transform(textures.formats, modes.begin(), detail::hudMode);
    detail::checkHud(hud.quads(), modes, rendered.first(std::min(feeds.size(), rendered.size())),
                     textures.formats);
    bool blank = false;
    Hud::forEachBatch(hud.quads(), [&](size_t, size_t, uint32_t key) {
        if (key == HudQuad::none)
            blank = true;
        else if (key == HudQuad::glyphs) {
            if (!sheet)
                throw std::invalid_argument("Missing Vulkan HUD glyph sheet");
        } else if ((key & HudQuad::feed) ? !feeds[key & ~HudQuad::feed] : !textures.images[key].view()) {
            throw std::invalid_argument("Missing Vulkan HUD source image");
        }
    });

    if (!state)
        state = std::make_unique<State>(context, shaders, pass);
    auto& s = *state;
    const auto bytes = hud.quads().size_bytes();
    if (bytes > s.records.size)
        s.records = Buffer(context, std::bit_ceil(bytes), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    if (sheet || blank)
        s.glyphs(context, sheet, inlineUpload);
    s.scratch.resize(hud.size());
    detail::encodeHud(hud.quads(), s.scratch.data(), modes);
    s.records.write(s.scratch.data(), bytes);
    const HudFrame constants{1.f / float(extent.width), 1.f / float(extent.height), 0,
                             std::bit_cast<uint32_t>(white)};
    s.frame.write(&constants, sizeof(constants));

    // One descriptor per distinct source, even if alternating sprites split
    // thousands of batches. A feed or texture may have changed since last frame.
    s.lookup.assign(textures.images.size() + feeds.size() + 1, UINT32_MAX);
    s.views.clear();
    s.batches.clear();
    Hud::forEachBatch(hud.quads(), [&](size_t first, size_t count, uint32_t key) {
        const bool atlas = key == HudQuad::glyphs || key == HudQuad::none;
        const bool feed = (key & HudQuad::feed) != 0;
        const auto id = key & ~HudQuad::feed;
        auto& slot = atlas ? s.lookup.back() : s.lookup[feed ? textures.images.size() + id : id];
        if (slot == UINT32_MAX) {
            slot = static_cast<uint32_t>(s.views.size());
            s.views.push_back(atlas ? s.coverage.view : feed ? feeds[id] : textures.images[id].view());
        }
        s.batches.push_back({static_cast<uint32_t>(first), static_cast<uint32_t>(count), slot});
    });
    s.descriptors(context.device);
}

void HudPass::upload(VkCommandBuffer commands) const {
    if (!state || !state->glyphUpload)
        return;
    const auto& s = *state;
    recordGlyphUpload(commands, s.glyphStage.buffer, s.coverage.image, s.glyphCopy, !s.coverageInitialized,
                      s.glyphReplace);
}

void HudPass::submitted() noexcept {
    if (!state)
        return;
    auto& s = *state;
    if (s.glyphUpload) {
        s.coverageInitialized = true;
        s.glyphUpload = false;
        s.glyphReplace = false;
    }
    if (s.hasPendingGlyphs) {
        s.sheet = std::move(s.pendingSheet);
        s.uploads = std::move(s.pendingUploads);
        s.hasPendingGlyphs = false;
    }
}

void HudPass::draw(VkCommandBuffer commands, const Hud& hud) {
    if (hud.empty())
        return;
    const auto& s = *state;
    constexpr auto point = VK_PIPELINE_BIND_POINT_GRAPHICS;
    vkCmdBindPipeline(commands, point, s.program);
    vkCmdBindDescriptorSets(commands, point, s.layout, 0, 1, &s.frameSet, 0, nullptr);
    for (const auto& batch : s.batches) {
        vkCmdBindDescriptorSets(commands, point, s.layout, 1, 1, &s.sources[batch.slot], 0, nullptr);
        vkCmdDraw(commands, 6, batch.count, 0, batch.first);
    }
}
} // namespace engine::gpu::vk
