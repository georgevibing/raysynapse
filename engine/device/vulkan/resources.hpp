// SPDX-License-Identifier: MIT
#pragma once

#include "../device.hpp"
#include "context.hpp"
#include <array>
#include <cstddef>
#include <memory>
#include <span>
#include <vector>

namespace engine::gpu::vk {
// The context outlives its resources. The caller waits for any GPU access before
// replacing a resource, reading a transfer result or overwriting mapped bytes.
struct Charge {
    render::detail::MemoryBook* book{};
    size_t index{};
    VkDeviceSize bytes{};
    Charge() = default;
    Charge(const Charge&) = delete;
    Charge& operator=(const Charge&) = delete;
    ~Charge() {
        if (book)
            book->remove(index, bytes);
    }
    void add(Context& context, VkDeviceSize size, render::MemoryKind kind, const char* name) {
        if (!context.memory)
            return;
        index = context.memory->add(name, kind, size);
        bytes = size;
        book = &*context.memory;
    }
    void swap(Charge& other) noexcept {
        std::swap(book, other.book);
        std::swap(index, other.index);
        std::swap(bytes, other.bytes);
    }
};
struct Buffer {
    enum class Placement { mapped, local };
    VkBuffer buffer{};
    VkDeviceSize size{};
    std::uint64_t serial{}; // Of this buffer alone. Vulkan may give a freed handle to the next one.

    Buffer() = default;
    Buffer(Context&, VkDeviceSize size, VkBufferUsageFlags usage, Placement placement = Placement::mapped);
    ~Buffer();
    Buffer(Buffer&&) noexcept;
    Buffer& operator=(Buffer&&) noexcept;
    void write(const void* src, size_t bytes, size_t offset = 0);
    // The same for bytes that `put` writes where they go.
    void fill(size_t bytes, size_t offset, const auto& put) {
        if (offset > size || bytes > size - offset || !mapped)
            throw std::invalid_argument("Invalid Vulkan buffer write range");
        put(std::span(mapped + offset, bytes));
        flush(bytes, offset);
    }
    void read(void* dst, size_t bytes, size_t offset = 0) const;
    [[nodiscard]] bool storageOn(const Context& context) const noexcept {
        return buffer && device == context.device && storage;
    }
    [[nodiscard]] bool hostMapped() const noexcept { return mapped != nullptr; }
    // Non-coherent mappings require write() to flush the aligned dirty range.
    [[nodiscard]] std::span<std::byte> coherentWriteRange(size_t bytes) const noexcept {
        if (!mapped || atom || bytes > size)
            return {};
        return {mapped, bytes};
    }

  private:
    VkDevice device{};
    VkDeviceMemory memory{};
    Charge charge;
    std::byte* mapped{};
    VkDeviceSize atom{}; // Zero for coherent memory.
    bool storage{};

    void swap(Buffer&) noexcept;
    void flush(size_t bytes, size_t offset);
    [[nodiscard]] VkMappedMemoryRange range(size_t offset, size_t bytes) const;
};

// Indirect draws that the processor writes for one frame in flight.
class JoinedDraws {
  public:
    // Once the GPU no longer reads this frame. Keeps what is there where there is no memory for more, and on a device that
    // cannot send several commands with one call or name their first instance.
    void reserve(Context& context, size_t draws);
    [[nodiscard]] VkBuffer handle() const noexcept { return buffer.buffer; }
    [[nodiscard]] VkDeviceSize size() const noexcept { return buffer.size; }
    // Empty without coherent memory, because nothing flushes it.
    [[nodiscard]] std::span<std::byte> memory() const noexcept { return buffer.coherentWriteRange(size_t(buffer.size)); }

  private:
    Buffer buffer;
    size_t asked = 0; // Also where there was no memory, so that not every frame asks again.
};

constexpr VkDeviceSize maxStagingBytes = 16ull << 20;
constexpr VkDeviceSize localVertexThreshold = 64ull << 20;

[[nodiscard]] bool hasPureDeviceLocal(const Context& context, VkDeviceSize minHeapBytes = 0) noexcept;
[[nodiscard]] Buffer::Placement vertexPlacement(const Context& context, VkDeviceSize bytes) noexcept;

struct WaitGuard {
    Context& ctx;
    bool armed = false;
    ~WaitGuard() noexcept {
        if (!armed)
            return;
        try {
            ctx.wait();
        } catch (...) {
        }
    }
};

void copyBufferRegions(Context& context, const Buffer& staging, const Buffer& target,
                       std::span<const VkBufferCopy> regions);
void copyBuffer(Context& context, Buffer& staging, const Buffer& target, size_t dstOffset,
                std::span<const std::byte> bytes);

struct StagedStream {
    static constexpr size_t maxRegions = 64;
    Context& context;
    Buffer& staging;
    const Buffer& target;
    size_t used = 0;
    size_t count = 0;
    std::array<VkBufferCopy, maxRegions> regions{};

    void flush();
    void write(const void* src, size_t bytes, size_t dstOffset);
};

struct Image {
    VkImage image{};
    VkImageView view{};
    VkExtent2D extent{};
    VkFormat format{};
    VkSampleCountFlagBits sampleCount{};
    std::uint64_t serial{}; // As that of a buffer.

    Image() = default;
    Image(Context&, VkExtent2D, VkFormat, VkImageUsageFlags,
          VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT, uint32_t mips = 1, uint32_t layers = 1,
          VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT, VkImageCreateFlags flags = 0,
          uint32_t volumeDepth = 0);
    ~Image();
    Image(Image&&) noexcept;
    Image& operator=(Image&&) noexcept;

  private:
    friend struct TextureSet;
    struct Memory;
    VkDevice device{};
    std::shared_ptr<Memory> memory;
    void swap(Image&) noexcept;
    void create(Context&, VkExtent2D, VkFormat, VkImageUsageFlags, uint32_t mips, uint32_t layers,
                VkSampleCountFlagBits, VkImageCreateFlags, uint32_t volumeDepth = 0);
    void bind(std::shared_ptr<Memory>, VkDeviceSize offset, VkImageAspectFlags aspect, uint32_t mips,
              uint32_t layers, bool volume = false);
};

[[nodiscard]] render::CompressionSupport support(const Context&);
[[nodiscard]] VkFormat imageFormat(render::Format);
[[nodiscard]] bool filterable(const Context&, VkFormat);

// A picture, the coarsest level of each layer last. The last piece counts for the layers that have none.
[[nodiscard]] Image uploadedImage(Context&, VkExtent2D, uint32_t mips, uint32_t layers, VkFormat,
                                  std::span<const std::span<const std::byte>>, const char* name);
[[nodiscard]] inline Image uploadedImage(Context& context, VkExtent2D extent, uint32_t mips, VkFormat format, std::span<const std::byte> texels) {
    return uploadedImage(context, extent, mips, 1, format, {&texels, 1}, "atlas or panorama");
}

// Fully uploaded in source order. Distinct optimal images can share an allocation,
// but never overlap. The input and transfer buffers are released before return.
struct TextureSet {
    TextureStats stats;
    // Edits can retain an immutable image without reading its source again.
    struct Resident {
        std::shared_ptr<const Image> texture;
        uint64_t sourceBytes{}, gpuBytes{};
        bool transcoded{};
        VkImageView view() const { return texture->view; }
    };
    std::vector<Resident> images;
    std::vector<render::Format> formats;

    TextureSet() = default;
    TextureSet(Context&, const render::Scene&, const Config&);
    TextureSet(Context&, std::span<const render::Texture>, const Config&);
    TextureSet(Context&, std::span<const render::Texture* const>, const Config&);
    // A replacement is ready for binding before the current set is retired.
    TextureSet edit(Context&, const render::Scene&, const Config&, std::span<const unsigned> changed,
                    uint64_t& uploaded) const;

  private:
    void upload(Context&, std::span<const render::Texture* const>, const Config&);
};
} // namespace engine::gpu::vk
