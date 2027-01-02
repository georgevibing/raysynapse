// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/view-images.hpp"
#include "../rhi/effects.hpp"
#include "../rhi/pending.hpp"
#include "../transport.hpp"
#include "graphics.hpp"
#include "pass-timing.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace raysynapse::gpu::vk {
[[nodiscard]] constexpr VkDescriptorType descriptorType(rhi::BindingAccess access) {
    using enum rhi::BindingAccess;
    switch (access) {
    case uniform: return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    case sample: return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    case store: return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    case rhi::BindingAccess::sampler: return VK_DESCRIPTOR_TYPE_SAMPLER;
    case storageRead:
    case storageWrite:
    case storageReadWrite: return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    }
    throw std::invalid_argument("Unknown binding of an effect");
}

// Vulkan backend of the effects that all graphics APIs share. Tables with a common lifetime share a descriptor pool and
// one buffer for their constants.
class EffectContext {
  public:
    static constexpr unsigned flights = Context::maxFlights;
    struct Kernel {
        SetLayout bindings;
        Layout layout;
        Program program;
        std::vector<Sampler> samplers; // For the sampler slots, in order.
        std::vector<rhi::Slot> slots;
        VkDeviceSize constantBytes = 0;
        bool clears = false;
    };
    // A drawn image knows its render pass. Each plane of a depth-stencil image has a view.
    struct Image : vk::Image {
        VkRenderPass pass{};
        Framebuffer frame;
        std::array<View, 2> planes;
        View array; // Array view of an image with a single layer, whose default view is 2D, and of a cube.
        std::vector<View> levels; // With several levels, and for a cube.
        std::vector<Framebuffer> frames; // One per entry of `levels`.
        // Framebuffers of a level with a second target. A camera alternates between two, such as its histories. A new one
        // replaces the older entry, whose framebuffer is retired until submitted work completes.
        struct Pair {
            std::uint64_t second = 0;
            unsigned level = 0;
            Framebuffer frame;
        };
        mutable std::array<Pair, 2> pairs;
        mutable unsigned oldest = 0;
        bool volume = false;
        float alpha = 0; // Clear value of the alpha channel.
    };
    // State of a copy for CPU readback.
    struct Return {
        enum { free, recorded, sent } state = free;
        std::uint64_t serial = 0;
    };
    struct Buffer : vk::Buffer {
        VkDeviceSize stride = 0;      // Per frame in flight, for a buffer that the CPU writes.
        std::shared_ptr<Return> back; // For a buffer that the CPU reads.
        bool numbers = false, indirect = false, indices = false, corners = false; // Uses by draws.
        bool constants = false;                                                   // Bound as a uniform buffer.
        using vk::Buffer::Buffer;
    };
    struct Request {
        Buffer buffer;
        [[nodiscard]] rhi::Fit state() const { return buffer.buffer ? rhi::Fit::yes : rhi::Fit::no; }
    };
    struct Set {
        std::vector<Image> images;
        std::vector<Buffer> buffers;
        const char* refused = nullptr;
        [[nodiscard]] rhi::Fit state() const { return images.empty() && buffers.empty() ? rhi::Fit::no : rhi::Fit::yes; }
        [[nodiscard]] const char* missing() const { return refused; }
    };
    struct Block {
        Buffer buffer;
        VkDeviceSize stride = 0, place = 0; // `place`: offset of the frame that was written last.
    };
    // An image as compute and fragment shaders read it, or a buffer. Vulkan can reuse a freed handle, so the serial
    // identifies the resource.
    struct Source {
        VkImageView view{};
        VkBuffer buffer{};
        VkDeviceSize offset = 0, bytes = 0;
        std::uint64_t serial = 0;
        VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; // Of an image, while a shader reads it.
        bool operator==(const Source&) const = default;
    };
    // Depth that the open pass tests without writing, and that its draws can also read.
    [[nodiscard]] static Source tested(const vk::Image& depth) {
        return {.view = depth.view, .serial = depth.serial, .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    }
    // The scene leaves its images and buffers readable for compute, so only resources that an effect writes need a
    // barrier.
    struct Lent {
        Source source;
        bool written = false;
        VkImage image{}; // For storage writes. Rests in the layout for reads. Lending discards the content.
        // For vertices: stages of earlier frames that can still read them, and the stage that writes them now. Afterwards
        // every stage can read them.
        VkPipelineStageFlags readers = 0, writer = 0;
    };
    // The pass starts and ends in the resting layout of the image.
    struct Target {
        VkRenderPass pass{};
        VkFramebuffer frame{};
        VkExtent2D whole{}; // For an image that the effect owns.
        float alpha = 0;    // Clear value of its alpha channel.
        // For the second target of a draw, instead of the fields above.
        VkImageView view{};
        VkFormat format{};
        std::uint64_t serial = 0;
        const glm::vec4* background = nullptr; // For a pass of the caller that clears the image.
    };
    [[nodiscard]] static Target second(const vk::Image& image) {
        return {.view = image.view, .format = image.format, .serial = image.serial};
    }
    struct Marks {
        VkCommandBuffer cmd;
        void number(unsigned stencil) const { vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, stencil); }
    };
    // Render pass, layouts and sample count for which scene programs are created.
    struct SceneLayout {
        VkRenderPass pass;
        VkPipelineLayout layout;
        VkDescriptorSetLayout bindings;
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        bool reversed = false; // Depth direction.
        VkRenderPass over = VK_NULL_HANDLE; // For blending over the colour alone on devices without independentBlend.
    };
    struct Backdrop {
        SetLayout bindings;
        Layout layout;
        Pool pool;
        VkDescriptorSet beside{};
        Program program;
    };
    class Tables {
        friend class EffectContext;
        Pool pool;
        Buffer constants;
        VkDeviceSize stride = 0;
        std::vector<VkDescriptorSet> sets;
    };
    // The open scene pass with its set bound. The recorder orders dispatches and fragment shaders. If the vertex stage of
    // a draw with a table reads dispatch results, the caller adds that barrier before opening the pass.
    struct Scene {
        VkCommandBuffer cmd;

        // The shader derives the depth direction from the first vertex index.
        void draw(const Backdrop& backdrop, bool reversed) const {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, backdrop.program);
            if (backdrop.beside)
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, backdrop.layout, 1, 1, &backdrop.beside, 0, nullptr);
            vkCmdDraw(cmd, 3, 1, reversed ? 3 : 0, 0);
        }
        void draw(const Kernel& kernel, const Tables& tables, unsigned index, rhi::Vertices vertices, bool reversed) const {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, kernel.program);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, kernel.layout, 1, 1, &tables.sets[index], 0, nullptr);
            vkCmdDraw(cmd, vertices.each, vertices.many, reversed ? 3 : 0, 0);
        }
    };

    class Recorder {
      public:
        // With a timer, the effect names its own passes. Otherwise the caller has already named the pass.
        explicit Recorder(VkCommandBuffer commands, PassTimer* timer = nullptr) : cmd(commands), timing(timer) {}
        [[nodiscard]] VkCommandBuffer commands() const { return cmd; }
        void patch(const Block& block, VkDeviceSize at, const Lent& from, VkDeviceSize offset, VkDeviceSize bytes) {
            const VkBufferCopy region{from.source.offset + offset, block.place + at, bytes};
            vkCmdCopyBuffer(cmd, from.source.buffer, block.buffer.buffer, 1, &region);
            VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            ready.dstAccessMask = VK_ACCESS_UNIFORM_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, reading | first(block.buffer), 0, 1, &ready, 0, nullptr,
                                 0, nullptr);
        }
        void zero(const Image& image) {
            constexpr auto target = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            constexpr VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
            VkImageMemoryBarrier turn{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, target,
                                      VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image.image, all};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &turn);
            const VkClearColorValue nothing{};
            vkCmdClearColorImage(cmd, image.image, target, &nothing, 1, &all);
            turn.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, turn.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            turn.oldLayout = target, turn.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, reading, 0, 0, nullptr, 0, nullptr, 1, &turn);
        }
        void zero(const Buffer& buffer) {
            vkCmdFillBuffer(cmd, buffer.buffer, 0, VK_WHOLE_SIZE, 0);
            const VkBufferMemoryBarrier ready{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                                              VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | bound(buffer), VK_QUEUE_FAMILY_IGNORED,
                                              VK_QUEUE_FAMILY_IGNORED, buffer.buffer, 0, VK_WHOLE_SIZE};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, reading | first(buffer), 0, 0, nullptr, 1, &ready, 0, nullptr);
        }
        void load(EffectContext& gpu, const Buffer& to, std::span<const rhi::Piece<EffectContext>> pieces) {
            constexpr auto moving = VK_PIPELINE_STAGE_TRANSFER_BIT;
            const auto wait = [&](VkBuffer buffer, VkDeviceSize offset, VkDeviceSize size, VkAccessFlags wrote, VkAccessFlags next,
                                  VkPipelineStageFlags first, VkPipelineStageFlags then) {
                if (buffers == bufferWork.size())
                    flush();
                bufferWork[buffers++] = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, wrote, next, VK_QUEUE_FAMILY_IGNORED,
                                         VK_QUEUE_FAMILY_IGNORED, buffer, offset, size};
                before |= first, after |= then;
            };
            constexpr VkAccessFlags wrote = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            for (const auto& piece : pieces)
                if (piece.from && piece.size)
                    wait(piece.from->buffer, piece.from->offset, piece.size, wrote, VK_ACCESS_TRANSFER_READ_BIT, reading | moving, moving);
            wait(to.buffer, 0, VK_WHOLE_SIZE, wrote, VK_ACCESS_TRANSFER_WRITE_BIT, reading | moving | drawn(to), moving);
            flush();
            const auto bytes = rhi::gathered(pieces);
            auto* const memory = bytes ? gpu.stage(bytes) : nullptr;
            rhi::gather(pieces, [&](VkDeviceSize at, const auto& piece) { put(*memory, at, piece); },
                        [&](const auto& piece, VkDeviceSize at, bool over) {
                            if (over) {
                                wait(to.buffer, piece.at, piece.length(), VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, moving, moving);
                                flush();
                            }
                            const VkBufferCopy region{piece.from ? piece.from->offset : at, piece.at, piece.length()};
                            vkCmdCopyBuffer(cmd, piece.from ? piece.from->buffer : memory->buffer, to.buffer, 1, &region);
                        });
            wait(to.buffer, 0, VK_WHOLE_SIZE, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, moving, reading);
            rests(to);
            flush();
        }
        void load(EffectContext& gpu, const Image& to, std::span<const rhi::Stroke> strokes) {
            constexpr auto target = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            constexpr VkAccessFlags wrote = VK_ACCESS_TRANSFER_WRITE_BIT;
            const auto bytes = rhi::gathered(strokes);
            if (!bytes)
                return;
            auto& memory = *gpu.stage(bytes);
            lend(to, 0, target, wrote);
            ready();
            memory.fill(std::size_t(bytes), 0, [&](std::span<std::byte> room) {
                rhi::gather(strokes, room, [&](const rhi::Stroke& stroke, VkDeviceSize at, bool over) {
                    if (over) {
                        move(to, 0, target, target, wrote, wrote);
                        before = after = VK_PIPELINE_STAGE_TRANSFER_BIT;
                        flush();
                    }
                    const auto& [left, top, width, height] = stroke.where;
                    const VkBufferImageCopy region{at, std::uint32_t(rhi::Copy::row(width, stroke.texel) / stroke.texel), 0, layers(to, 0, 0, 1),
                                                   {std::int32_t(left), std::int32_t(top), 0}, {width, height, 1}};
                    vkCmdCopyBufferToImage(cmd, memory.buffer, to.image, target, 1, &region);
                });
            });
            settle(to, 0, target, wrote);
            flush();
        }
        void copy(const Image& from, const Image& to, const rhi::Copy& box) {
            constexpr auto source = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            lend(from, 0, source, VK_ACCESS_TRANSFER_READ_BIT);
            lend(to, box.level, target, VK_ACCESS_TRANSFER_WRITE_BIT);
            ready();
            VkImageCopy region{};
            region.srcSubresource = layers(from, 0, box.from.z, box.depth);
            region.srcOffset = offset(from, box.from);
            region.dstSubresource = layers(to, box.level, box.to.z, box.depth);
            region.dstOffset = offset(to, box.to);
            region.extent = {box.size.width, box.size.height, to.volume ? box.depth : 1};
            vkCmdCopyImage(cmd, from.image, source, to.image, target, 1, &region);
            settle(from, 0, source, 0);
            settle(to, box.level, target, VK_ACCESS_TRANSFER_WRITE_BIT);
            flush();
        }
        void copy(const Source& from, const Image& to, const rhi::Copy& box) {
            constexpr auto target = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            lend(to, box.level, target, VK_ACCESS_TRANSFER_WRITE_BIT);
            bufferWork[buffers++] = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                                     VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, from.buffer, from.offset, from.bytes};
            ready();
            VkBufferImageCopy region{};
            region.bufferOffset = from.offset;
            region.bufferRowLength = std::uint32_t(rhi::Copy::row(box.size.width, box.texel) / box.texel);
            region.bufferImageHeight = box.size.height;
            region.imageSubresource = layers(to, box.level, box.to.z, box.depth);
            region.imageOffset = offset(to, box.to);
            region.imageExtent = {box.size.width, box.size.height, to.volume ? box.depth : 1};
            vkCmdCopyBufferToImage(cmd, from.buffer, to.image, target, 1, &region);
            settle(to, box.level, target, VK_ACCESS_TRANSFER_WRITE_BIT); // This barrier also covers a later write to the buffer.
            flush();
        }
        void copy(const Source& from, const Buffer& to, VkDeviceSize bytes) {
            const auto between = [&](VkBuffer buffer, VkDeviceSize offset, VkAccessFlags wrote, VkAccessFlags next) {
                bufferWork[buffers++] = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, wrote, next, VK_QUEUE_FAMILY_IGNORED,
                                         VK_QUEUE_FAMILY_IGNORED, buffer, offset, bytes};
            };
            between(from.buffer, from.offset, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            between(to.buffer, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
            before = reading | drawn(to), after = VK_PIPELINE_STAGE_TRANSFER_BIT;
            flush();
            const VkBufferCopy region{from.offset, 0, bytes};
            vkCmdCopyBuffer(cmd, from.buffer, to.buffer, 1, &region);
            between(to.buffer, 0, VK_ACCESS_TRANSFER_WRITE_BIT, to.back ? VK_ACCESS_HOST_READ_BIT : VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
            before = VK_PIPELINE_STAGE_TRANSFER_BIT, after = to.back ? reading | VK_PIPELINE_STAGE_HOST_BIT : reading;
            rests(to);
            flush();
            if (to.back)
                to.back->state = Return::recorded;
        }
        void copy(const Source& from, const Lent& to, std::span<const rhi::CopyRegion> regions) {
            ranges(from, to.source.buffer, to.source.offset, regions);
            // Orders a later write to the source after this read.
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, reading, 0, 0, nullptr, 0, nullptr, 0, nullptr);
        }
        void copy(const Source& from, const Buffer& to, std::span<const rhi::CopyRegion> regions) {
            ranges(from, to.buffer, 0, regions);
            VkBufferMemoryBarrier done{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT,
                                       VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, to.buffer, 0, VK_WHOLE_SIZE};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, reading | (to.back ? VK_PIPELINE_STAGE_HOST_BIT : 0), 0, 0, nullptr,
                                 to.back ? 1 : 0, &done, 0, nullptr);
            if (to.back)
                to.back->state = Return::recorded;
        }
        void begin(const char* label) {
            if (timing)
                timing->passNamed(label);
        }
        void part(const char*) {}
        void order(std::span<const rhi::Change<EffectContext>> changes) {
            for (const auto& change : changes)
                if (change.from == rhi::State::read && change.to == rhi::State::read)
                    continue; // The barrier after the write also covers later frames.
                else if (change.image)
                    add(change.image->image, change.from, change.to, change.level);
                else if (change.lent)
                    add(change.lent->source.buffer, change.lent->source.offset, change.lent->source.bytes, change.from, change.to);
                else
                    add(*change.buffer, change.from, change.to);
            flush();
        }
        void borrow(std::span<const Lent* const> loans) {
            for (const auto* lent : loans)
                if (lent->image)
                    add(lent->image, rhi::State::none, rhi::State::write);
                else if (lent->writer)
                    add(lent->source, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, poses(*lent, true), lent->readers, lent->writer);
            flush();
        }
        void again(const Lent& lent) {
            wait(lent, rhi::State::write);
            flush();
        }
        void give(std::span<const Lent* const> loans) {
            for (const auto* lent : loans)
                if (lent->written)
                    wait(*lent, rhi::State::read);
                else if (lent->writer)
                    add(lent->source, poses(*lent), VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, lent->writer,
                        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
            flush();
        }
        void dispatch(const Kernel& kernel, const Tables& tables, unsigned index, rhi::Groups groups) {
            vk::dispatch(cmd, kernel.layout, kernel.program, tables.sets[index], groups.x, groups.y, groups.z);
        }
        void dispatch(const Kernel& kernel, const Tables& tables, unsigned index, const Source& counts, VkDeviceSize offset) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, kernel.program);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, kernel.layout, 0, 1, &tables.sets[index], 0, nullptr);
            vkCmdDispatchIndirect(cmd, counts.buffer, counts.offset + offset);
        }
        void draw(const Kernel& kernel, const Tables& tables, unsigned index, const Target& target, const rhi::Area& area) {
            open(target.pass, target.frame, area, kernel.clears ? target.whole : VkExtent2D{}, start(target));
            draw(kernel, tables, index, rhi::Vertices{}, area);
            close(target);
        }
        void open(const Target& target, rhi::Extent size) { open(target.pass, target.frame, {0, 0, size.width, size.height}, target.whole, start(target)); }
        void draw(const Kernel& kernel, const Tables& tables, unsigned index, rhi::Vertices vertices, const rhi::Area& part) {
            cut(part);
            if (std::exchange(program, VkPipeline(kernel.program)) != kernel.program)
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, kernel.program);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, kernel.layout, 0, 1, &tables.sets[index], 0, nullptr);
            vkCmdDraw(cmd, vertices.each, vertices.many, 0, vertices.first);
        }
        void close(const Target&) { vkCmdEndRenderPass(cmd); }
        Marks mark(const Image& image, rhi::Extent size) {
            open(image.pass, image.frame, {0, 0, size.width, size.height}, {});
            cut({0, 0, size.width, size.height});
            return {cmd};
        }
        void marked(const Image&) { vkCmdEndRenderPass(cmd); }
        void end() {}

      private:
        [[nodiscard]] static glm::vec4 start(const Target& target) { return target.background ? *target.background : glm::vec4(0, 0, 0, target.alpha); }
        void open(VkRenderPass target, VkFramebuffer frame, const rhi::Area& area, VkExtent2D whole, glm::vec4 from = {}) {
            const std::array<VkClearValue, 2> clear{VkClearValue{.color = {{from.r, from.g, from.b, from.a}}}};
            VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            pass.renderPass = target;
            pass.framebuffer = frame;
            pass.renderArea = whole.width ? VkRect2D{{}, whole} : rectangle(area);
            pass.clearValueCount = std::uint32_t(clear.size());
            pass.pClearValues = clear.data();
            vkCmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
            inside = {};
            // Vulkan clip space has Y down, so the viewport height is negative.
            const VkViewport view{float(area.left), float(area.top + area.height), float(area.width), -float(area.height), 0, 1};
            vkCmdSetViewport(cmd, 0, 1, &view);
            program = {};
        }
        void cut(const rhi::Area& area) {
            if (std::exchange(inside, area) == area)
                return;
            const auto part = rectangle(area);
            vkCmdSetScissor(cmd, 0, 1, &part);
        }
        [[nodiscard]] static VkRect2D rectangle(const rhi::Area& area) {
            return {{std::int32_t(area.left), std::int32_t(area.top)}, {area.width, area.height}};
        }
        static constexpr auto reading = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        // For copies. An image leaves its resting layout for the copy and returns to it.
        [[nodiscard]] static VkImageSubresourceLayers layers(const Image& image, unsigned level, unsigned first, unsigned count) {
            return {VK_IMAGE_ASPECT_COLOR_BIT, level, image.volume ? 0 : first, image.volume ? 1 : count};
        }
        [[nodiscard]] static VkOffset3D offset(const Image& image, const rhi::Copy::Place& at) {
            return {std::int32_t(at.x), std::int32_t(at.y), image.volume ? std::int32_t(at.z) : 0};
        }
        void move(const Image& image, unsigned level, VkImageLayout from, VkImageLayout to, VkAccessFlags wrote, VkAccessFlags next) {
            imageWork[images++] = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, wrote, next, from, to, VK_QUEUE_FAMILY_IGNORED,
                                   VK_QUEUE_FAMILY_IGNORED, image.image, {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, VK_REMAINING_ARRAY_LAYERS}};
        }
        void lend(const Image& image, unsigned level, VkImageLayout to, VkAccessFlags use) {
            move(image, level, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, to, 0, use);
        }
        void settle(const Image& image, unsigned level, VkImageLayout from, VkAccessFlags wrote) {
            move(image, level, from, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, wrote, VK_ACCESS_SHADER_READ_BIT);
            before = VK_PIPELINE_STAGE_TRANSFER_BIT, after = reading;
        }
        void ready() {
            before = reading, after = VK_PIPELINE_STAGE_TRANSFER_BIT;
            flush();
        }
        void ranges(const Source& from, VkBuffer to, VkDeviceSize at, std::span<const rhi::CopyRegion> regions) {
            bufferWork[buffers++] = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                                     VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, from.buffer, from.offset, from.bytes};
            ready();
            for (const auto& region : regions) {
                const VkBufferCopy one{from.offset + region.source, at + region.destination, region.bytes};
                vkCmdCopyBuffer(cmd, from.buffer, to, 1, &one);
            }
        }
        // Access mask for the source of a barrier. After a read, an execution dependency is enough.
        [[nodiscard]] static VkAccessFlags wrote(rhi::State from) {
            return from == rhi::State::write    ? VkAccessFlags(VK_ACCESS_SHADER_WRITE_BIT)
                   : from == rhi::State::filled ? VkAccessFlags(VK_ACCESS_TRANSFER_WRITE_BIT)
                                                : 0;
        }
        [[nodiscard]] static VkPipelineStageFlags stage(rhi::State state, bool indices) {
            constexpr auto counts = VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT; // Includes the arguments of a dispatch.
            return state == rhi::State::write       ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
                   : state == rhi::State::arguments ? (indices ? VK_PIPELINE_STAGE_VERTEX_INPUT_BIT : counts)
                   : state == rhi::State::both      ? counts | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
                   : state == rhi::State::filled    ? VK_PIPELINE_STAGE_TRANSFER_BIT
                                                    : reading;
        }
        void stages(rhi::State from, rhi::State to, bool indices = false) { before |= stage(from, indices), after |= stage(to, indices); }
        // For borrowed resources that a dispatch wrote.
        void wait(const Lent& lent, rhi::State to) {
            if (lent.image)
                add(lent.image, rhi::State::write, to);
            else
                add(lent.source.buffer, lent.source.offset, lent.source.bytes, rhi::State::write, rhi::State::none);
        }
        void add(VkImage image, rhi::State from, rhi::State to, unsigned level = rhi::everyLevel) {
            const auto layout = [](rhi::State state) {
                return state == rhi::State::write  ? VK_IMAGE_LAYOUT_GENERAL
                       : state == rhi::State::read ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                                   : VK_IMAGE_LAYOUT_UNDEFINED;
            };
            if (images == imageWork.size())
                flush();
            VkAccessFlags next = VK_ACCESS_SHADER_READ_BIT;
            if (to == rhi::State::write)
                next = from == rhi::State::none ? VK_ACCESS_SHADER_WRITE_BIT : next | VK_ACCESS_SHADER_WRITE_BIT;
            imageWork[images++] = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, wrote(from), next, layout(from), layout(to),
                                   VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image,
                                   {VK_IMAGE_ASPECT_COLOR_BIT, level == rhi::everyLevel ? 0 : level,
                                    level == rhi::everyLevel ? VK_REMAINING_MIP_LEVELS : 1, 0, VK_REMAINING_ARRAY_LAYERS}};
            stages(from, to);
        }
        void add(const Buffer& buffer, rhi::State from, rhi::State to) {
            add(buffer.buffer, 0, VK_WHOLE_SIZE, from, to, buffer.indices);
            if (from == rhi::State::none || from == rhi::State::read)
                before |= drawn(buffer);
            if (to == rhi::State::read)
                rests(buffer);
        }
        // Stages in which draws of an earlier frame can still read the buffer.
        [[nodiscard]] static VkPipelineStageFlags drawn(const Buffer& buffer) {
            return (buffer.numbers || buffer.indices ? VK_PIPELINE_STAGE_VERTEX_INPUT_BIT : 0) |
                   (buffer.indirect ? VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT : 0) | first(buffer);
        }
        // The vertex stage, if it reads the buffer.
        [[nodiscard]] static VkPipelineStageFlags first(const Buffer& buffer) {
            return buffer.corners ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : 0;
        }
        // Additional access by descriptor tables.
        [[nodiscard]] static VkAccessFlags bound(const Buffer& buffer) { return buffer.constants ? VK_ACCESS_UNIFORM_READ_BIT : 0; }
        // Extends the last barrier to every use of the buffer in this frame.
        void rests(const Buffer& buffer) {
            after |= first(buffer);
            bufferWork[buffers - 1].dstAccessMask |= bound(buffer);
            if (buffer.numbers)
                after |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, bufferWork[buffers - 1].dstAccessMask |= VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
        }
        void add(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize bytes, rhi::State from, rhi::State to, bool indices = false) {
            if (buffers == bufferWork.size())
                flush();
            const VkAccessFlags next = to == rhi::State::arguments ? (indices ? VK_ACCESS_INDEX_READ_BIT : VK_ACCESS_INDIRECT_COMMAND_READ_BIT)
                                       : to == rhi::State::both    ? VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT
                                       : to == rhi::State::filled  ? VK_ACCESS_TRANSFER_WRITE_BIT
                                                                   : VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            bufferWork[buffers++] = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, wrote(from), next, VK_QUEUE_FAMILY_IGNORED,
                                     VK_QUEUE_FAMILY_IGNORED, buffer, offset, bytes};
            stages(from, to, indices);
        }
        // For vertex data, which fixed-function stages also read. A program that writes a pose can read parts of the
        // previous one.
        static VkAccessFlags poses(const Lent& lent, bool reads = false) {
            return lent.writer == VK_PIPELINE_STAGE_TRANSFER_BIT ? VK_ACCESS_TRANSFER_WRITE_BIT
                                                                 : VK_ACCESS_SHADER_WRITE_BIT | (reads ? VK_ACCESS_SHADER_READ_BIT : 0u);
        }
        void add(const Source& of, VkAccessFlags from, VkAccessFlags to, VkPipelineStageFlags first, VkPipelineStageFlags then) {
            if (buffers == bufferWork.size())
                flush();
            bufferWork[buffers++] = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, from, to, VK_QUEUE_FAMILY_IGNORED,
                                     VK_QUEUE_FAMILY_IGNORED, of.buffer, of.offset, of.bytes};
            before |= first, after |= then;
        }
        void flush() {
            if (images || buffers)
                vkCmdPipelineBarrier(cmd, before, after, 0, 0, nullptr, buffers, bufferWork.data(), images, imageWork.data());
            images = buffers = 0;
            before = after = 0;
        }
        VkCommandBuffer cmd;
        PassTimer* timing;
        VkPipeline program{}; // Of the last draw in the open pass.
        rhi::Area inside{};   // The current scissor.
        std::array<VkImageMemoryBarrier, 8> imageWork;
        std::array<VkBufferMemoryBarrier, 8> bufferWork;
        std::uint32_t images = 0, buffers = 0;
        VkPipelineStageFlags before = 0, after = 0;
    };

    EffectContext(Context& owner, std::filesystem::path shaders) : context(owner), directory(std::move(shaders)) {}
    // Predicate for completed submissions. Declared before its first use, because GCC and Clang require that for a
    // deduced return type.
    [[nodiscard]] auto finished() const {
        return [this](std::uint64_t serial) { return context.finished(serial); };
    }
    // Call before the first effect of a frame. The previous submission of this flight has completed.
    void begin(unsigned flight) {
        current = flight;
        staging.begin(context.submittedSerial(), finished()), retired.begin(context.submittedSerial());
        collect();
        returning([](Return& back) { back.state = Return::free; }); // Its frame was abandoned.
    }
    // Call when the command list of the frame opens.
    void open() { retired.open(); }
    // Call after the frame was submitted.
    void submitted(std::uint64_t serial) {
        staging.submitted(serial), retired.submitted(serial);
        returning([&](Return& back) { back = {Return::sent, serial}; });
    }
    [[nodiscard]] unsigned flight() const { return current; }
    [[nodiscard]] std::uint64_t extraBytes() const noexcept { return staging.extra(); }

    // Compiles synchronously, including programs that other backends compile in the background.
    [[nodiscard]] Kernel kernel(const rhi::KernelDesc& desc) {
        auto made = layout(desc, VK_SHADER_STAGE_COMPUTE_BIT);
        made.program = computePipeline(context, made.layout, load(desc.file));
        return made;
    }
    // Vulkan compiles during creation and throws on failure.
    [[nodiscard]] static rhi::Compiled state(const Kernel&) { return rhi::Compiled::ready; }
    [[nodiscard]] static const char* fault(const Kernel&) { return ""; }
    [[nodiscard]] Kernel screen(const rhi::ScreenDesc& desc) {
        auto made = layout(desc, VK_SHADER_STAGE_FRAGMENT_BIT | (desc.corners ? VK_SHADER_STAGE_VERTEX_BIT : 0));
        const bool over = desc.blend != rhi::Blend::none, layer = desc.blend == rhi::Blend::layer, light = desc.blend == rhi::Blend::light;
        const bool through = desc.blend == rhi::Blend::through; // The effect owns both targets.
        if (through && !context.features.independentBlend)
            throw std::invalid_argument("Two targets of a Vulkan program that blend apart need independentBlend");
        const auto vs = load(desc.vertex), ps = load(desc.pixel);
        const bool two = desc.second != rhi::Format::none;
        const auto samples = VkSampleCountFlagBits(desc.samples);
        if (desc.target == rhi::Format::none)
            throw std::invalid_argument("A Vulkan program draws into its first target");
        made.clears = desc.clears;
        made.program = graphics(context, {.pass = pass(native(desc.target), (over && !through) || desc.keeps, two ? native(desc.second) : VK_FORMAT_UNDEFINED, samples),
                                          .layout = made.layout,
                                          .vs = vs,
                                          .ps = ps,
                                          .mesh = false,
                                          .twoSided = true,
                                          .depth = false,
                                          .blended = over && !light,
                                          .premultiplied = layer || through || desc.blend == rhi::Blend::stack,
                                          .dual = two,
                                          .samples = samples,
                                          .preserveAlpha = layer || light,
                                          .through = through,
                                          .strip = desc.strip,
                                          .maskMaximum = desc.blend == rhi::Blend::most});
        return made;
    }
    [[nodiscard]] Image image(const rhi::ImageDesc& desc) {
        const VkExtent2D size{desc.size.width, desc.size.height};
        if (rhi::deep(desc.format)) {
            const bool stencil = desc.format == rhi::Format::depthStencil;
            const auto& [format, pass] = marking(desc.samples, stencil);
            Image made{vk::Image(context, size, format, sampledDepthUsage, VK_IMAGE_ASPECT_DEPTH_BIT | (stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0), 1, 1,
                                 VkSampleCountFlagBits(desc.samples)), pass};
            for (const auto plane : {rhi::Plane::depth, rhi::Plane::stencil}) {
                if (!stencil) // The view of the whole image covers its only plane.
                    break;
                VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                info.image = made.image;
                info.viewType = VK_IMAGE_VIEW_TYPE_2D;
                info.format = format;
                info.subresourceRange = {VkImageAspectFlags(plane == rhi::Plane::depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_STENCIL_BIT), 0, 1, 0, 1};
                made.planes[unsigned(plane)] = View::make(context.device, "Create Vulkan effect plane", vkCreateImageView, &info);
            }
            made.frame = framebuffer(context.device, pass, size, std::array{made.view});
            return made;
        }
        const bool volume = desc.shape == rhi::Shape::volume, cube = desc.shape == rhi::Shape::cube;
        const VkImageUsageFlags written = (desc.drawn || desc.either ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0) |
                                          (desc.stored && !desc.drawn ? VK_IMAGE_USAGE_STORAGE_BIT : 0) |
                                          (desc.zeroed || desc.copied ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0) |
                                          (desc.copied ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
        Image made{vk::Image(context, size, native(desc.format), written | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                             desc.levels, volume ? 1 : desc.depth, VkSampleCountFlagBits(desc.samples), cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0,
                             volume ? desc.depth : 0)};
        made.volume = volume;
        const auto part = [&](std::uint32_t first, std::uint32_t count, bool faces = false) {
            VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            info.image = made.image;
            info.viewType = volume                                     ? VK_IMAGE_VIEW_TYPE_3D
                            : faces                                    ? VK_IMAGE_VIEW_TYPE_CUBE
                            : cube || desc.shape == rhi::Shape::layers ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
                                                                       : VK_IMAGE_VIEW_TYPE_2D;
            info.format = made.format;
            info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, first, count, 0, VK_REMAINING_ARRAY_LAYERS};
            return View::make(context.device, "Create a Vulkan view of an effect", vkCreateImageView, &info);
        };
        if (cube || (desc.shape == rhi::Shape::layers && desc.depth == 1))
            made.array = part(0, desc.levels, cube);
        for (unsigned level = 0; (desc.levels > 1 || cube) && level < desc.levels; ++level)
            made.levels.push_back(part(level, 1));
        if (!(desc.drawn || desc.either) || desc.samples > 1)
            return made;
        made.alpha = desc.alpha;
        made.pass = pass(native(desc.format), false);
        if (made.levels.empty())
            made.frame = framebuffer(context.device, made.pass, size, std::array{made.view});
        for (unsigned level = 0; level < made.levels.size(); ++level)
            made.frames.push_back(framebuffer(context.device, made.pass, extent(made, level), std::array{made.levels[level].value}));
        return made;
    }
    [[nodiscard]] Image picture(const rhi::ImageDesc& desc, std::span<const std::span<const std::byte>> texels) {
        return {uploadedImage(context, {desc.size.width, desc.size.height}, desc.levels, desc.depth, native(desc.format), texels, desc.label)};
    }
    [[nodiscard]] Target target(const Image& image, unsigned level = 0) const {
        return {image.pass, image.levels.empty() ? image.frame : image.frames.at(level), extent(image, level), image.alpha};
    }
    [[nodiscard]] Target target(const Image& image, unsigned level, const Target& second) {
        const auto both = pass(image.format, false, second.format);
        const auto same = [&](const Image::Pair& pair) { return pair.second == second.serial && pair.level == level; };
        auto known = std::ranges::find_if(image.pairs, same);
        if (known == image.pairs.end()) {
            known = image.pairs.begin() + (image.oldest ^= 1u);
            if (known->second) // This frame may already have used it.
                retired.retire({.frame = std::move(known->frame)}, context.submittedSerial());
            const VkImageView first = image.levels.empty() ? image.view : image.levels.at(level).value;
            known->frame = framebuffer(context.device, both, extent(image, level), std::array{first, second.view});
            known->second = second.serial, known->level = level;
        }
        return {both, known->frame, extent(image, level), image.alpha};
    }
    [[nodiscard]] Target target(const Image& image, const Image& other) { return target(image, 0, second(other)); }
    // Render pass for blending into a borrowed colour image. The caller creates the framebuffer with it.
    [[nodiscard]] VkRenderPass over(VkFormat format, VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT) {
        return pass(format, true, VK_FORMAT_UNDEFINED, samples);
    }
    // Render pass for a depth image that programs mark.
    [[nodiscard]] VkRenderPass marks(unsigned samples, bool stencil = true) { return marking(samples, stencil).pass; }
    [[nodiscard]] unsigned texelBytes(rhi::Format format, unsigned samples) {
        const bool wide = format == rhi::Format::depthStencil && marking(samples, true).format != VK_FORMAT_D24_UNORM_S8_UINT;
        return wide || format == rhi::Format::rg16fStored ? 8 : rhi::texelBytes(format);
    }
    [[nodiscard]] Backdrop backdrop(const SceneLayout& scene, const rhi::BackdropDesc& desc, const Image* beside) {
        const auto d = context.device;
        Backdrop made;
        if (beside) {
            made.bindings = descriptorLayout(d, {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_SHADER_STAGE_FRAGMENT_BIT}});
            made.layout = pipelineLayout(d, {scene.bindings, made.bindings});
            made.pool = descriptorPool(d, 1, {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1}});
            made.beside = allocate(d, made.pool, made.bindings);
            bindTexture(d, made.beside, 0, beside->view);
        }
        const auto vs = load(desc.vertex), ps = load(desc.pixel);
        const bool alone = desc.over && scene.over;
        made.program = graphics(context, {.pass = alone ? scene.over : scene.pass,
                                          .layout = beside ? VkPipelineLayout(made.layout) : scene.layout,
                                          .vs = vs,
                                          .ps = ps,
                                          .mesh = false,
                                          .twoSided = true,
                                          .depthWrite = false,
                                          .blended = desc.over,
                                          .premultiplied = desc.over,
                                          .dual = !alone,
                                          .samples = scene.samples,
                                          .compare = VK_COMPARE_OP_EQUAL});
        return made;
    }
    [[nodiscard]] Kernel cover(const SceneLayout& scene, const rhi::CoverDesc& desc) {
        if (desc.blend != rhi::Blend::none && !context.features.independentBlend) // Without independentBlend both targets blend alike.
            throw std::invalid_argument(std::string(desc.label) + " needs Vulkan independentBlend");
        auto made = layout(rhi::KernelDesc{desc.vertex, desc.vertexEntry, desc.label, desc.slots},
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, scene.bindings);
        const auto vs = load(desc.vertex), ps = load(desc.pixel);
        made.program = graphics(context, {.pass = scene.pass,
                                          .layout = made.layout,
                                          .vs = vs,
                                          .ps = ps,
                                          .mesh = false,
                                          .twoSided = true,
                                          .depthWrite = false,
                                          .dual = true,
                                          .samples = scene.samples,
                                          .compare = desc.where == rhi::Where::empty     ? VK_COMPARE_OP_EQUAL
                                                     : desc.where == rhi::Where::covered ? VK_COMPARE_OP_NOT_EQUAL
                                                     : scene.reversed                    ? VK_COMPARE_OP_GREATER_OR_EQUAL
                                                                                         : VK_COMPARE_OP_LESS_OR_EQUAL,
                                          .additive = desc.blend == rhi::Blend::add,
                                          .cloud = desc.blend == rhi::Blend::fade,
                                          .cloudMotion = desc.moves});
        return made;
    }
    [[nodiscard]] Buffer buffer(const rhi::BufferDesc& desc) {
        try {
            return fresh(desc);
        } catch (const OutOfMemory&) {
            if (!retired.size())
                throw;
        }
        idle(); // Retired resources still occupy memory.
        collect();
        return fresh(desc);
    }
    [[nodiscard]] Request request(const rhi::BufferDesc& desc) {
        if (desc.bytes > context.properties.limits.maxStorageBufferRange)
            return {};
        try {
            return {buffer(desc)};
        } catch (const OutOfMemory&) {
            return {};
        }
    }
    [[nodiscard]] Set request(std::span<const rhi::ImageDesc> images, std::span<const rhi::BufferDesc> buffers) {
        // Estimated from the texels, because Vulkan reports the size of an image only after its creation.
        const passes::view::Sizes sizes;
        std::uint64_t needed = 0;
        for (const auto& desc : images)
            needed += sizes.of(desc);
        for (const auto& desc : buffers)
            needed += desc.written || desc.returned ? 0 : sizes.of(desc);
        const auto all = [&]() -> Set {
            Set made, none;
            if (const auto left = context.optionalRoom(); needed && left && needed > *left) {
                none.refused = images.empty() ? buffers.front().label : images.front().label;
                return none;
            }
            try {
                for (const auto& desc : images)
                    none.refused = desc.label, made.images.push_back(image(desc));
                for (const auto& desc : buffers)
                    none.refused = desc.label, made.buffers.push_back(fresh(desc));
            } catch (const OutOfMemory&) {
                return none;
            }
            return made;
        };
        auto made = all();
        if (made.state() == rhi::Fit::no && retired.size()) { // Free retired resources and retry.
            idle();
            collect();
            made = all();
        }
        return made;
    }
    void retire(Buffer&& old) { retired.retire({.buffer = std::move(old)}, context.submittedSerial()); }
    void retire(Image&& old) { retired.retire({.image = std::move(old)}, context.submittedSerial()); }
    void retire(Block&& old) { retire(std::move(old.buffer)); }
    void write(Buffer& buffer, VkDeviceSize at, std::span<const std::byte> bytes) {
        if (at + bytes.size() > buffer.stride)
            throw std::invalid_argument("A CPU write exceeds the size of its buffer");
        buffer.write(bytes.data(), bytes.size(), std::size_t(current * buffer.stride + at));
    }
    void load(Buffer& to, std::span<const rhi::Piece<EffectContext>> pieces, const char* label) {
        vk::Buffer memory;
        std::vector<VkBufferCopy> regions;
        const auto send = [&] { copyBufferRegions(context, memory, to, regions), regions.clear(); }; // Waits for completion.
        rhi::turns(pieces, rhi::loadedAtOnce, [&](auto some, VkDeviceSize bytes) {
            if (memory.size < bytes)
                try {
                    memory = {};
                    memory = vk::Buffer(context, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
                } catch (const OutOfMemory&) {
                    rhi::refuseLoad(label, bytes);
                }
            rhi::gather(some, [&](VkDeviceSize at, const auto& piece) { put(memory, at, piece); },
                        [&](const auto& piece, VkDeviceSize at, bool over) {
                            if (over)
                                send();
                            regions.push_back({at, piece.at, piece.length()});
                        });
            send();
        });
    }
    [[nodiscard]] static bool free(const Buffer& buffer) { return buffer.back->state == Return::free; }
    // A frame begins after the previous one of its view has completed, so the result does not depend on GPU speed.
    [[nodiscard]] bool take(Buffer& buffer, std::span<std::byte> to, bool = false) {
        auto& [state, serial] = *buffer.back;
        if (state != Return::sent || !context.finished(serial))
            return false;
        buffer.read(to.data(), to.size());
        state = Return::free;
        return true;
    }
    [[nodiscard]] Block block(const rhi::BufferDesc& desc) {
        const auto step = (std::max)(VkDeviceSize(256), context.properties.limits.minUniformBufferOffsetAlignment); // 256 is also a valid row pitch for texel data.
        const auto stride = (desc.bytes + step - 1) / step * step;
        Buffer made(context, flights * stride, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        made.corners = desc.corners;
        return {std::move(made), stride};
    }
    [[nodiscard]] Source write(Block& block, std::span<const std::byte> bytes, bool) {
        if (bytes.size() > block.stride)
            throw std::invalid_argument("The constants do not fit their block");
        block.place = current * block.stride;
        block.buffer.write(bytes.data(), bytes.size(), std::size_t(block.place));
        return {.buffer = block.buffer.buffer, .offset = block.place, .bytes = block.stride, .serial = block.buffer.serial};
    }
    [[nodiscard]] static Source part(Source whole, VkDeviceSize at, VkDeviceSize bytes) {
        whole.offset += at, whole.bytes = bytes;
        return whole;
    }
    [[nodiscard]] Source source(const vk::Image& image) const { return {.view = image.view, .serial = image.serial}; }
    [[nodiscard]] Source source(const Image& image) const {
        return {.view = image.array.value ? image.array.value : image.view, .serial = image.serial};
    }
    [[nodiscard]] Source source(const Image& image, unsigned level) const {
        return image.levels.empty() ? source(image) : Source{.view = image.levels.at(level), .serial = image.serial};
    }
    [[nodiscard]] Source source(const Image& image, rhi::Plane plane) const {
        return {.view = image.planes[unsigned(plane)], .serial = image.serial};
    }
    [[nodiscard]] Source source(const vk::Buffer& buffer) const { return {.buffer = buffer.buffer, .bytes = buffer.size, .serial = buffer.serial}; }
    [[nodiscard]] Source source(const Buffer& buffer) const {
        return {.buffer = buffer.buffer, .offset = current * buffer.stride, .bytes = buffer.stride ? buffer.stride : buffer.size, .serial = buffer.serial};
    }
    [[nodiscard]] Tables tables(const rhi::TableBudget& budget) {
        Tables made;
        made.sets.resize(budget.tables);
        std::vector<VkDescriptorPoolSize> sizes;
        for (const auto& slot : budget.slots) {
            const auto kind = descriptorType(slot.access);
            auto known = std::ranges::find(sizes, kind, &VkDescriptorPoolSize::type);
            if (known == sizes.end())
                known = sizes.insert(known, {kind, 0});
            known->descriptorCount += budget.tables;
        }
        made.pool = descriptorPool(context.device, budget.tables, sizes);
        if (budget.constantBytes) {
            const auto step = (std::max)(VkDeviceSize(1), context.properties.limits.minUniformBufferOffsetAlignment);
            made.stride = (budget.constantBytes + step - 1) / step * step;
            made.constants = Buffer(context, budget.tables * made.stride, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        }
        return made;
    }
    void fill(Tables& tables, unsigned index, const Kernel& kernel, std::span<const Source> sources) {
        using enum rhi::BindingAccess;
        if (index >= tables.sets.size() || sources.size() != rhi::resources(kernel.slots) || kernel.constantBytes > tables.stride)
            throw std::invalid_argument("A binding table does not match its kernel");
        const auto d = context.device;
        auto& set = tables.sets[index];
        if (!set)
            set = allocate(d, tables.pool, kernel.bindings);
        auto source = sources.begin();
        auto next = kernel.samplers.begin();
        for (const auto& slot : kernel.slots) {
            if (slot.block) {
                bindBuffer(d, set, slot.number, {source->buffer, source->offset, source->bytes}, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
                ++source;
            } else if (slot.access == uniform)
                bindBuffer(d, set, slot.number, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, tables.constants, index * tables.stride,
                           kernel.constantBytes);
            else if (slot.access == rhi::BindingAccess::sampler)
                bindSampler(d, set, slot.number, *next++);
            else if (slot.access == sample) {
                bindTexture(d, set, slot.number, source->view, source->layout);
                ++source;
            } else if (slot.access == store)
                bindStorageImage(d, set, slot.number, (source++)->view);
            else {
                bindBuffer(d, set, slot.number, {source->buffer, source->offset, source->bytes});
                ++source;
            }
        }
    }
    void constants(Tables& tables, unsigned index, std::span<const std::byte> bytes) {
        if (index >= tables.sets.size() || bytes.size() > tables.stride)
            throw std::invalid_argument("A binding table does not match its constants");
        if (!bytes.empty())
            tables.constants.write(bytes.data(), bytes.size(), std::size_t(index * tables.stride));
    }
    void idle() { context.wait(); }

  private:
    [[nodiscard]] Buffer fresh(const rhi::BufferDesc& desc) {
        gpu::detail::requireBuffer(desc.bytes, context.properties.limits.maxStorageBufferRange, desc.label);
        // A CPU-written buffer gets no transfer destination usage, which also determines the memory type of a mapped
        // buffer.
        const VkBufferUsageFlags use = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                       (desc.written ? 0 : VK_BUFFER_USAGE_TRANSFER_DST_BIT) |
                                       (desc.indirect ? VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT : 0) |
                                       (desc.numbers ? VK_BUFFER_USAGE_VERTEX_BUFFER_BIT : 0) |
                                       (desc.indices ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT : 0) |
                                       (desc.constants ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT : 0);
        if (desc.returned) {
            Buffer made(context, desc.bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            made.back = returns.emplace_back(std::make_shared<Return>());
            return made;
        }
        if (!desc.written) {
            Buffer made(context, desc.bytes, use, Buffer::Placement::local);
            made.numbers = desc.numbers, made.indirect = desc.indirect, made.indices = desc.indices, made.corners = desc.corners, made.constants = desc.constants;
            return made;
        }
        const auto step = (std::max)(VkDeviceSize(4), context.properties.limits.minStorageBufferOffsetAlignment);
        const auto stride = (desc.bytes + step - 1) / step * step;
        Buffer made(context, flights * stride, use);
        made.stride = stride;
        return made;
    }
    static void put(vk::Buffer& memory, VkDeviceSize at, const rhi::Piece<EffectContext>& piece) {
        memory.fill(std::size_t(piece.length()), std::size_t(at), [&](std::span<std::byte> room) { piece.put(room); });
    }
    // Visits the copies that this frame recorded.
    void returning(auto&& visit) {
        std::erase_if(returns, [](const auto& back) { return back.use_count() == 1; });
        for (const auto& back : returns)
            if (back->state == Return::recorded)
                visit(*back);
    }
    std::vector<std::shared_ptr<Return>> returns;
    rhi::Staging<Buffer> staging; // Upload memory for the copies of a frame.
    [[nodiscard]] Buffer* stage(VkDeviceSize bytes) {
        return &staging.take(bytes, finished(), [&](VkDeviceSize room) { return Buffer(context, room, VK_BUFFER_USAGE_TRANSFER_SRC_BIT); });
    }
    void collect() { retired.free(finished()); }
    struct Marking {
        VkFormat format{};
        Pass pass;
    };
    [[nodiscard]] Module load(const char* file) const { return shader(context.device, directory / (std::string(file) + ".spv")); }
    // With `scene`, the bindings are descriptor set 1, after the scene set.
    [[nodiscard]] Kernel layout(const auto& desc, VkShaderStageFlags stage, VkDescriptorSetLayout scene = {}) const {
        Kernel made;
        made.slots.assign(desc.slots.begin(), desc.slots.end());
        made.constantBytes = desc.constantBytes;
        std::vector<Slot> slots;
        for (const auto& slot : desc.slots) {
            slots.push_back({slot.number, descriptorType(slot.access), stage});
            if (slot.access == rhi::BindingAccess::sampler)
                made.samplers.push_back(slot.compare ? comparison() : sampler(desc, slot));
        }
        made.bindings = descriptorLayout(context.device, slots);
        made.layout = scene ? pipelineLayout(context.device, {scene, made.bindings}) : pipelineLayout(context.device, {made.bindings});
        return made;
    }
    [[nodiscard]] static VkExtent2D extent(const Image& image, unsigned level) {
        return {(std::max)(1u, image.extent.width >> level), (std::max)(1u, image.extent.height >> level)};
    }
    // Load operation: keep the content, or discard it. Discarding still waits for shaders that read the previous content.
    [[nodiscard]] VkRenderPass pass(VkFormat format, bool keeps, VkFormat second = VK_FORMAT_UNDEFINED,
                                    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT) {
        auto& known = passes[{format, second, keeps, samples}];
        if (!known)
            known = keeps ? overlayPass(context.device, format, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, samples)
                          : colorPass(context.device, VK_FORMAT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, format,
                                      second != VK_FORMAT_UNDEFINED, samples, false, false, {.second = second});
        return known;
    }
    [[nodiscard]] const Marking& marking(unsigned samples, bool stencil) {
        auto& known = markings[{samples, stencil}];
        if (known.pass)
            return known;
        const DepthProfile request{sampledDepthUsage, VkSampleCountFlagBits(samples)};
        for (auto format : {stencil ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT, stencil ? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_D32_SFLOAT})
            if (!known.format && request.accepts(depthSupport(context, format, sampledDepthUsage)))
                known.format = format;
        if (!known.format)
            throw std::invalid_argument("No sampled Vulkan depth format for this number of samples");
        const VkAttachmentDescription z{0, known.format, request.samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
                                        VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_IMAGE_LAYOUT_UNDEFINED,
                                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkAttachmentReference attachment{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.pDepthStencilAttachment = &attachment;
        constexpr VkPipelineStageFlags tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        constexpr VkAccessFlags writes = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        constexpr VkPipelineStageFlags programs = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        // The previous frame can still read the image.
        const VkSubpassDependency dependencies[] = {
            {VK_SUBPASS_EXTERNAL, 0, tests | programs, tests, writes,
             writes | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT, 0},
            {0, VK_SUBPASS_EXTERNAL, tests, programs, writes, VK_ACCESS_SHADER_READ_BIT, 0}};
        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        info.attachmentCount = info.subpassCount = 1;
        info.pAttachments = &z;
        info.pSubpasses = &subpass;
        info.dependencyCount = 2;
        info.pDependencies = dependencies;
        known.pass = Pass::make(context.device, "Create Vulkan marking pass", vkCreateRenderPass, &info);
        return known;
    }
    [[nodiscard]] Sampler sampler(const auto& desc, const rhi::Slot& slot) const {
        const auto wanted = slot.filter.value_or(desc.filter);
        const auto address = slot.repeats ? VK_SAMPLER_ADDRESS_MODE_REPEAT : desc.edge == rhi::Edge::mirror ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.addressModeU = address;
        info.addressModeV = info.addressModeW = slot.across ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : address;
        info.maxLod = VK_LOD_CLAMP_NONE; // All levels, as on the other backends.
        if (wanted != rhi::Filter::nearest) {
            info.magFilter = info.minFilter = VK_FILTER_LINEAR;
            info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
            info.maxAnisotropy = wanted == rhi::Filter::anisotropic ? context.anisotropy : 1.f;
            info.anisotropyEnable = info.maxAnisotropy > 1;
        }
        return Sampler::make(context.device, "Create Vulkan effect sampler", vkCreateSampler, &info);
    }
    [[nodiscard]] Sampler comparison() const {
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter = info.minFilter = VK_FILTER_LINEAR;
        info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.compareEnable = VK_TRUE;
        info.compareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
        return Sampler::make(context.device, "Create Vulkan effect comparison", vkCreateSampler, &info);
    }
    [[nodiscard]] static VkFormat native(rhi::Format format) {
        switch (format) {
        case rhi::Format::rg16fStored: // The shaders declare rgba16f.
        case rhi::Format::rgba16f: return hdr;
        case rhi::Format::rg16f: return VK_FORMAT_R16G16_SFLOAT;
        case rhi::Format::rgb9e5: return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
        case rhi::Format::r8: return VK_FORMAT_R8_UNORM;
        case rhi::Format::r16f: return VK_FORMAT_R16_SFLOAT;
        case rhi::Format::rg8: return VK_FORMAT_R8G8_UNORM;
        case rhi::Format::rgba8: return VK_FORMAT_R8G8B8A8_UNORM;
        case rhi::Format::r32f: return VK_FORMAT_R32_SFLOAT;
        case rhi::Format::rg32f: return VK_FORMAT_R32G32_SFLOAT;
        case rhi::Format::rg32u: return VK_FORMAT_R32G32_UINT;
        case rhi::Format::rgba32u: return VK_FORMAT_R32G32B32A32_UINT;
        case rhi::Format::rgba16u: return VK_FORMAT_R16G16B16A16_UINT;
        case rhi::Format::display: return output;
        case rhi::Format::srgb8: return VK_FORMAT_R8G8B8A8_SRGB;
        case rhi::Format::bc7: return VK_FORMAT_BC7_UNORM_BLOCK;
        case rhi::Format::bc7srgb: return VK_FORMAT_BC7_SRGB_BLOCK;
        case rhi::Format::astc4x4: return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
        case rhi::Format::astc4x4srgb: return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
        case rhi::Format::etc2: return VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
        case rhi::Format::etc2srgb: return VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK;
        case rhi::Format::depthStencil:
        case rhi::Format::depth:
        case rhi::Format::none: break;
        }
        throw std::invalid_argument("Unknown image format of an effect");
    }
    Context& context;
    std::filesystem::path directory;
    std::map<std::tuple<VkFormat, VkFormat, bool, VkSampleCountFlagBits>, Pass> passes;
    std::map<std::pair<unsigned, bool>, Marking> markings; // Keyed by sample count and whether the format has a stencil.
    unsigned current = 0;
    struct Retired {
        Buffer buffer{};
        Image image{};
        Framebuffer frame{};
    };
    rhi::Pending<Retired> retired;
};

} // namespace raysynapse::gpu::vk
