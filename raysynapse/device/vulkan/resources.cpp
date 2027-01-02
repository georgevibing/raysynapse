// SPDX-License-Identifier: MIT
#include "resources.hpp"
#include "geometry-memory.hpp"
#include "../rhi/effects.hpp"
#include "../transcode.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace raysynapse::gpu::vk {
namespace {
struct MemoryTypes {
    VkPhysicalDeviceMemoryProperties available{};
    VkDeviceSize limit{};

    explicit MemoryTypes(const Context& context) {
        vkGetPhysicalDeviceMemoryProperties(context.physical, &available);
        VkPhysicalDeviceMaintenance3Properties maximum{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &maximum};
        vkGetPhysicalDeviceProperties2(context.physical, &properties);
        limit = maximum.maxMemoryAllocationSize;
    }

    uint32_t select(uint32_t types, VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred) const {
        uint32_t best = UINT32_MAX;
        int score = -1;
        for (uint32_t i = 0; i < available.memoryTypeCount; ++i) {
            const auto flags = available.memoryTypes[i].propertyFlags;
            if (!(types & (1u << i)) || (flags & required) != required ||
                (flags & (VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT | VK_MEMORY_PROPERTY_PROTECTED_BIT)))
                continue;
            const auto rank =
                std::popcount(flags & preferred) * 2 +
                (!(required & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
                         !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
                     ? 1
                     : 0);
            if (rank > score) {
                best = i;
                score = rank;
            }
        }
        if (best == UINT32_MAX)
            throw std::runtime_error("No compatible Vulkan memory type for this resource");
        return best;
    }

    VkDeviceMemory allocate(VkDevice device, uint32_t type, VkDeviceSize size, VkImage image = {},
                            VkBuffer buffer = {}, VkBufferUsageFlags usage = 0) const {
        const auto heap = available.memoryTypes[type].heapIndex;
        if (size > limit || size > available.memoryHeaps[heap].size)
            throw std::invalid_argument("Resource exceeds Vulkan allocation or heap limit");
        const VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
                                                      nullptr, image, buffer};
        const void* chain = image || buffer ? &dedicated : nullptr;
#if RAYSYNAPSE_VULKAN_RAY_QUERY
        const VkMemoryAllocateFlagsInfo addresses{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, chain,
                                                   VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0};
        if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT)
            chain = &addresses;
#else
        (void)usage;
#endif
        const VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, chain, size, type};
        VkDeviceMemory memory{};
        check(vkAllocateMemory(device, &info, nullptr, &memory), "allocate Vulkan resource memory");
        return memory;
    }
};

} // namespace

VkFormat imageFormat(render::Format format) {
    using F = render::Format;
    switch (format) {
    case F::rgba8:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case F::srgb8:
        return VK_FORMAT_R8G8B8A8_SRGB;
    case F::rgba16f:
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    case F::bc7:
        return VK_FORMAT_BC7_UNORM_BLOCK;
    case F::bc7srgb:
        return VK_FORMAT_BC7_SRGB_BLOCK;
    case F::astc4x4:
        return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
    case F::astc4x4srgb:
        return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
    case F::etc2:
        return VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
    case F::etc2srgb:
        return VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK;
    default:
        throw std::invalid_argument("Unsupported Vulkan texture format " + render::formatName(format));
    }
}

bool filterable(const Context& context, VkFormat format) {
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(context.physical, format, &properties);
    constexpr VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                            VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    return (properties.optimalTilingFeatures & needed) == needed;
}
namespace {
// Atomic, because several threads can create resources.
std::uint64_t nextSerial() {
    static std::atomic<std::uint64_t> last;
    return ++last;
}
bool filterable(const Context& context, render::Format format) {
    return filterable(context, imageFormat(format));
}

VkDeviceSize alignUp(VkDeviceSize n, VkDeviceSize alignment) {
    // Both VkMemoryRequirements::alignment and the texel block sizes here are powers of two.
    if (n > UINT64_MAX - (alignment - 1))
        throw std::length_error("Vulkan resource offset overflow");
    return (n + alignment - 1) & ~(alignment - 1);
}
} // namespace

Buffer::Buffer(Context& context, VkDeviceSize bytes, VkBufferUsageFlags usage, Placement placement)
    : Buffer() {
    if (!bytes || (placement == Placement::mapped && bytes > SIZE_MAX) || !usage)
        throw std::invalid_argument("Invalid Vulkan buffer size or usage");
    size = bytes;
    device = context.device;
    storage = (usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) != 0;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    VkBuffer made{};
    check(vkCreateBuffer(device, &info, nullptr, &made), "create Vulkan buffer");
    buffer = made;
    serial = nextSerial();
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device, buffer, &requirements);
    const MemoryTypes types(context);
    VkMemoryPropertyFlags required = 0, preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    if (placement == Placement::mapped) {
        required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
        preferred = mappedPreference(usage);
    }
    const auto type = types.select(requirements.memoryTypeBits, required, preferred);
    const auto local = placement == Placement::mapped
                           ? mappedGeometryType(types.available, requirements, usage, type)
                           : type;
    // Some discrete adapters expose a small CPU-visible device heap. Probe
    // the mapping before binding so an exhausted heap can use host memory.
    if (local != type) {
        try {
            memory = types.allocate(device, local, requirements.size, {}, buffer, usage);
            void* data{};
            const auto result = vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &data);
            if (result == VK_SUCCESS)
                mapped = static_cast<std::byte*>(data);
            else {
                vkFreeMemory(device, memory, nullptr);
                memory = VK_NULL_HANDLE;
                if (result != VK_ERROR_MEMORY_MAP_FAILED && result != VK_ERROR_OUT_OF_HOST_MEMORY &&
                    result != VK_ERROR_OUT_OF_DEVICE_MEMORY)
                    check(result, "map Vulkan geometry");
            }
        } catch (const OutOfMemory&) {
            // Ordinary allocation below still propagates a genuine shortage.
        }
    }
    if (!memory)
        memory = types.allocate(device, type, requirements.size, {}, buffer, usage);
    const bool deviceMapped =
        placement == Placement::mapped && (types.available.memoryTypes[mapped ? local : type].propertyFlags &
                                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    const bool transfer = !(usage & ~(VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT));
    charge.add(context, requirements.size,
               transfer ? render::MemoryKind::transfer : render::MemoryKind::buffer,
               transfer ? "Vulkan staging"
               : (usage & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)
                   ? (deviceMapped ? "Vulkan device-mapped vertices" : "Vulkan vertices")
               : (usage & VK_BUFFER_USAGE_INDEX_BUFFER_BIT)
                   ? (deviceMapped ? "Vulkan device-mapped indices" : "Vulkan indices")
               : (usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) ? "Vulkan uniforms"
               : deviceMapped                                 ? "Vulkan device-mapped storage"
                                                              : "Vulkan storage");
    check(vkBindBufferMemory(device, buffer, memory, 0), "bind Vulkan buffer memory");
    if (placement == Placement::local || mapped)
        return;
    if (!(types.available.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
        atom = context.properties.limits.nonCoherentAtomSize;
    void* data{};
    check(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &data), "map Vulkan buffer");
    mapped = static_cast<std::byte*>(data);
}

Buffer::~Buffer() {
    if (mapped)
        vkUnmapMemory(device, memory);
    if (buffer)
        vkDestroyBuffer(device, buffer, nullptr);
    if (memory)
        vkFreeMemory(device, memory, nullptr);
}
void Buffer::swap(Buffer& other) noexcept {
    std::swap(buffer, other.buffer);
    std::swap(serial, other.serial);
    std::swap(size, other.size);
    std::swap(device, other.device);
    std::swap(memory, other.memory);
    std::swap(mapped, other.mapped);
    std::swap(atom, other.atom);
    std::swap(storage, other.storage);
    charge.swap(other.charge);
}
Buffer::Buffer(Buffer&& other) noexcept {
    swap(other);
}
Buffer& Buffer::operator=(Buffer&& other) noexcept {
    Buffer(std::move(other)).swap(*this);
    return *this;
}

VkMappedMemoryRange Buffer::range(size_t offset, size_t bytes) const {
    const auto first = VkDeviceSize(offset) & ~(atom - 1);
    const auto end = alignUp(offset + bytes, atom);
    return {VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, memory, first,
            end > size ? VK_WHOLE_SIZE : end - first};
}

void Buffer::write(const void* src, size_t bytes, size_t offset) {
    if (offset > size || bytes > size - offset || (bytes && (!mapped || !src)))
        throw std::invalid_argument("Invalid Vulkan buffer write range or source");
    if (!bytes)
        return;
    std::memcpy(mapped + offset, src, bytes);
    flush(bytes, offset);
}

void Buffer::flush(size_t bytes, size_t offset) {
    if (atom && bytes) {
        const auto dirty = range(offset, bytes);
        check(vkFlushMappedMemoryRanges(device, 1, &dirty), "flush Vulkan buffer");
    }
}

void Buffer::read(void* dst, size_t bytes, size_t offset) const {
    if (offset > size || bytes > size - offset || (bytes && (!mapped || !dst)))
        throw std::invalid_argument("Invalid Vulkan buffer read range or destination");
    if (!bytes)
        return;
    if (atom) {
        const auto fresh = range(offset, bytes);
        check(vkInvalidateMappedMemoryRanges(device, 1, &fresh), "invalidate Vulkan readback buffer");
    }
    std::memcpy(dst, mapped + offset, bytes);
}

void JoinedDraws::reserve(Context& context, size_t draws) {
    if (!context.features.multiDrawIndirect || !context.features.drawIndirectFirstInstance || draws <= asked)
        return;
    asked = std::bit_ceil(draws);
    try {
        buffer = Buffer(context, asked * sizeof(VkDrawIndexedIndirectCommand), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    } catch (const OutOfMemory&) {
        // Draws without a command in the buffer are submitted separately.
    }
}

bool hasPureDeviceLocal(const Context& context, VkDeviceSize minHeapBytes) noexcept {
    VkPhysicalDeviceMemoryProperties available{};
    vkGetPhysicalDeviceMemoryProperties(context.physical, &available);
    for (uint32_t i = 0; i < available.memoryTypeCount; ++i) {
        const auto& type = available.memoryTypes[i];
        const auto flags = type.propertyFlags;
        if ((flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
            !(flags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT |
                       VK_MEMORY_PROPERTY_PROTECTED_BIT)) &&
            available.memoryHeaps[type.heapIndex].size >= minHeapBytes)
            return true;
    }
    return false;
}

Buffer::Placement vertexPlacement(const Context& context, VkDeviceSize bytes) noexcept {
    return bytes >= localVertexThreshold && hasPureDeviceLocal(context, bytes) ? Buffer::Placement::local
                                                                               : Buffer::Placement::mapped;
}

void copyBufferRegions(Context& context, const Buffer& staging, const Buffer& target,
                       std::span<const VkBufferCopy> regions) {
    if (regions.empty())
        return;
    if (!staging.buffer || !target.buffer)
        throw std::invalid_argument("Missing Vulkan copy buffer");
    for (const auto& region : regions) {
        if (!region.size || region.srcOffset > staging.size || region.size > staging.size - region.srcOffset ||
            region.dstOffset > target.size || region.size > target.size - region.dstOffset)
            throw std::invalid_argument("Invalid Vulkan staged buffer copy range");
    }
    WaitGuard guard{context};
    const auto cmd = context.begin();
    vkCmdCopyBuffer(cmd, staging.buffer, target.buffer, uint32_t(regions.size()), regions.data());
    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    ready.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1,
                         &ready, 0, nullptr, 0, nullptr);
    guard.armed = true;
    context.submit();
    guard.armed = false;
    context.wait();
}

void copyBuffer(Context& context, Buffer& staging, const Buffer& target, size_t dstOffset,
                std::span<const std::byte> bytes) {
    if (bytes.empty())
        return;
    if (!staging.buffer || !staging.size)
        throw std::invalid_argument("Missing Vulkan staging buffer");
    if (dstOffset > target.size || bytes.size() > target.size - dstOffset)
        throw std::invalid_argument("Invalid Vulkan staged buffer copy range");
    for (size_t offset = 0; offset < bytes.size();) {
        const size_t chunk = (std::min)(size_t(staging.size), bytes.size() - offset);
        staging.write(bytes.data() + offset, chunk, 0);
        const VkBufferCopy region{0, dstOffset + offset, chunk};
        copyBufferRegions(context, staging, target, {&region, 1});
        offset += chunk;
    }
}

void StagedStream::flush() {
    if (!count)
        return;
    copyBufferRegions(context, staging, target, {regions.data(), count});
    count = 0;
    used = 0;
}

void StagedStream::write(const void* src, size_t bytes, size_t dstOffset) {
    if (!bytes)
        return;
    if (!staging.buffer || !staging.size)
        throw std::invalid_argument("Missing Vulkan staging buffer");
    if (dstOffset > target.size || bytes > target.size - dstOffset)
        throw std::invalid_argument("Invalid Vulkan staged buffer copy range");
    const auto* data = static_cast<const std::byte*>(src);
    while (bytes) {
        if (used == size_t(staging.size))
            flush();
        const bool coalesce = count && regions[count - 1].srcOffset + regions[count - 1].size == used &&
                              regions[count - 1].dstOffset + regions[count - 1].size == dstOffset;
        if (!coalesce && count == maxRegions)
            flush();
        const size_t space = size_t(staging.size) - used;
        const size_t take = (std::min)(space, bytes);
        staging.write(data, take, used);
        if (count && regions[count - 1].srcOffset + regions[count - 1].size == used &&
            regions[count - 1].dstOffset + regions[count - 1].size == dstOffset)
            regions[count - 1].size += take;
        else
            regions[count++] = {used, dstOffset, take};
        used += take;
        data += take;
        dstOffset += take;
        bytes -= take;
        if (used == size_t(staging.size))
            flush();
    }
}

struct Image::Memory {
    VkDevice device;
    VkDeviceMemory handle;
    Charge charge;
    Memory(const MemoryTypes& types, Context& context, uint32_t type, VkDeviceSize bytes,
           VkImage dedicated = {})
        : device(context.device) {
        charge.add(context, bytes, render::MemoryKind::texture,
                   dedicated ? "Vulkan image" : "Vulkan texture heap");
        handle = types.allocate(device, type, bytes, dedicated);
    }
    ~Memory() { vkFreeMemory(device, handle, nullptr); }
    Memory(const Memory&) = delete;
    Memory& operator=(const Memory&) = delete;
};

Image::Image(Context& context, VkExtent2D dimensions, VkFormat fmt, VkImageUsageFlags usage,
             VkImageAspectFlags aspect, uint32_t mips, uint32_t layers, VkSampleCountFlagBits samples,
             VkImageCreateFlags flags, uint32_t volumeDepth)
    : Image() {
    create(context, dimensions, fmt, usage, mips, layers, samples, flags, volumeDepth);
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device, image, &requirements);
    const MemoryTypes types(context);
    const auto type = types.select(requirements.memoryTypeBits, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    bind(std::make_shared<Memory>(types, context, type, requirements.size, image), 0, aspect, mips, layers,
         volumeDepth != 0);
}

void Image::create(Context& context, VkExtent2D dimensions, VkFormat fmt, VkImageUsageFlags usage,
                   uint32_t mips, uint32_t layers, VkSampleCountFlagBits samples, VkImageCreateFlags flags,
                   uint32_t volumeDepth) {
    if (!dimensions.width || !dimensions.height || !layers || !usage || !mips ||
        mips > uint32_t(std::bit_width((std::max)({dimensions.width, dimensions.height, volumeDepth}))) ||
        (volumeDepth && (layers != 1 || samples != VK_SAMPLE_COUNT_1_BIT)) ||
        (samples != VK_SAMPLE_COUNT_1_BIT && mips != 1))
        throw std::invalid_argument("Invalid Vulkan image extent, mip count, layer count or usage");
    VkImageFormatProperties limits{};
    const auto imageType = volumeDepth ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    const auto status = vkGetPhysicalDeviceImageFormatProperties(
        context.physical, fmt, imageType, VK_IMAGE_TILING_OPTIMAL, usage, flags, &limits);
    if (status == VK_ERROR_FORMAT_NOT_SUPPORTED)
        throw std::invalid_argument("Unsupported Vulkan image format and usage combination");
    check(status, "query Vulkan image limits");
    if (dimensions.width > limits.maxExtent.width || dimensions.height > limits.maxExtent.height ||
        volumeDepth > limits.maxExtent.depth || mips > limits.maxMipLevels ||
        layers > limits.maxArrayLayers || !(limits.sampleCounts & samples))
        throw std::invalid_argument("Image exceeds Vulkan dimension, layer or sample limit");
    device = context.device;
    extent = dimensions;
    format = fmt;
    sampleCount = samples;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.flags = flags;
    info.imageType = imageType;
    info.format = format;
    info.extent = {extent.width, extent.height, volumeDepth ? volumeDepth : 1};
    info.mipLevels = mips;
    info.arrayLayers = layers;
    info.samples = samples;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImage made{};
    check(vkCreateImage(device, &info, nullptr, &made), "create Vulkan image");
    image = made;
}

void Image::bind(std::shared_ptr<Memory> allocation, VkDeviceSize offset, VkImageAspectFlags aspect,
                 uint32_t mips, uint32_t layers, bool volume) {
    memory = std::move(allocation);
    check(vkBindImageMemory(device, image, memory->handle, offset), "bind Vulkan image memory");
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image;
    info.viewType = volume        ? VK_IMAGE_VIEW_TYPE_3D
                    : layers == 1 ? VK_IMAGE_VIEW_TYPE_2D
                                  : VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    info.format = format;
    info.subresourceRange = {aspect, 0, mips, 0, layers};
    VkImageView made{};
    check(vkCreateImageView(device, &info, nullptr, &made), "create Vulkan image view");
    view = made;
    serial = nextSerial();
}

Image::~Image() {
    if (view)
        vkDestroyImageView(device, view, nullptr);
    if (image)
        vkDestroyImage(device, image, nullptr);
}
void Image::swap(Image& other) noexcept {
    std::swap(image, other.image);
    std::swap(serial, other.serial);
    std::swap(view, other.view);
    std::swap(extent, other.extent);
    std::swap(format, other.format);
    std::swap(sampleCount, other.sampleCount);
    std::swap(device, other.device);
    std::swap(memory, other.memory);
}
Image::Image(Image&& other) noexcept {
    swap(other);
}
Image& Image::operator=(Image&& other) noexcept {
    Image(std::move(other)).swap(*this);
    return *this;
}

render::CompressionSupport support(const Context& context) {
    using F = render::Format;
    return {.bc = context.features.textureCompressionBC && filterable(context, F::bc7) &&
                  filterable(context, F::bc7srgb),
            .astc = context.features.textureCompressionASTC_LDR && filterable(context, F::astc4x4) &&
                    filterable(context, F::astc4x4srgb),
            .etc2 = context.features.textureCompressionETC2 && filterable(context, F::etc2) &&
                    filterable(context, F::etc2srgb)};
}

TextureSet::TextureSet(Context& context, const render::Scene& scene, const Config& config)
    : TextureSet(context, std::span<const render::Texture>(scene.textures), config) {}

TextureSet::TextureSet(Context& context, std::span<const render::Texture> textures, const Config& config) {
    std::vector<const render::Texture*> sources;
    sources.reserve(textures.size());
    for (const auto& texture : textures)
        sources.push_back(&texture);
    upload(context, sources, config);
}

TextureSet::TextureSet(Context& context, std::span<const render::Texture* const> sources,
                       const Config& config) {
    upload(context, sources, config);
}

namespace {
VkImageMemoryBarrier beforeUpload(VkImage image, uint32_t levels) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = image;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    return barrier;
}

// Upload format of a texture. The adapter rejects formats that it cannot filter.
rhi::Format known(VkFormat format) {
    using enum rhi::Format;
    switch (format) {
    case VK_FORMAT_R16G16B16A16_SFLOAT: return rgba16f;
    case VK_FORMAT_E5B9G9R9_UFLOAT_PACK32: return rgb9e5;
    case VK_FORMAT_R8G8B8A8_UNORM: return rgba8;
    case VK_FORMAT_R8_UNORM: return r8;
    case VK_FORMAT_R8G8B8A8_SRGB: return srgb8;
    case VK_FORMAT_BC7_UNORM_BLOCK: return bc7;
    case VK_FORMAT_BC7_SRGB_BLOCK: return bc7srgb;
    case VK_FORMAT_ASTC_4x4_UNORM_BLOCK: return astc4x4;
    case VK_FORMAT_ASTC_4x4_SRGB_BLOCK: return astc4x4srgb;
    case VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK: return etc2;
    case VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK: return etc2srgb;
    default: return none;
    }
}

// All potentially throwing work (including loading from a pack) must finish
// before begin(). A failed edit leaves the command pool available for retry.
void transfer(Context& context, const Buffer& staging, std::span<const Image> images,
              std::span<const VkBufferImageCopy> regions, std::span<VkImageMemoryBarrier> barriers) {
    const auto commands = context.begin();
    const auto count = static_cast<uint32_t>(images.size());
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, count, barriers.data());
    for (size_t i = 0; i < images.size(); ++i) {
        auto& barrier = barriers[i];
        const auto parts = barrier.subresourceRange.levelCount * barrier.subresourceRange.layerCount;
        vkCmdCopyBufferToImage(commands, staging.buffer, images[i].image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, parts, regions.data());
        regions = regions.subspan(parts);
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    }
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                         nullptr, 0, nullptr, count, barriers.data());
    context.submit();
    context.wait();
}
} // namespace

Image uploadedImage(Context& context, VkExtent2D extent, uint32_t mips, uint32_t layers, VkFormat format,
                    std::span<const std::span<const std::byte>> texels, const char* name) {
    const auto refuse = [&](const char* why) { throw std::invalid_argument(std::string(why) + " of the Vulkan picture " + name); };
    const auto kind = known(format);
    if (kind == rhi::Format::none || !filterable(context, format))
        refuse("Unsupported format");
    const auto& limits = context.properties.limits;
    if (!extent.width || !extent.height || !mips || (std::max)(extent.width, extent.height) > limits.maxImageDimension2D ||
        mips > uint32_t(std::bit_width((std::max)(extent.width, extent.height))) || texels.empty() ||
        texels.size() > layers || layers > limits.maxImageArrayLayers)
        refuse("Invalid extent");
    std::vector<VkBufferImageCopy> regions;
    regions.reserve(size_t(mips) * layers);
    VkDeviceSize each = 0;
    for (uint32_t mip = 0; mip < mips; ++mip)
        each += rhi::rows(kind, {extent.width, extent.height}, mip).all();
    for (uint32_t layer = 0; layer < layers; ++layer) {
        VkDeviceSize offset = each * (std::min<size_t>)(layer, texels.size() - 1);
        for (uint32_t mip = 0; mip < mips; ++mip) {
            regions.push_back({offset, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, mip, layer, 1}, {},
                               {(std::max)(1u, extent.width >> mip), (std::max)(1u, extent.height >> mip), 1}});
            offset += rhi::rows(kind, {extent.width, extent.height}, mip).all();
        }
    }
    Buffer staging(context, each * texels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    for (size_t i = 0; i < texels.size(); ++i) {
        if (texels[i].size() != each)
            refuse("Too few or too many texels");
        staging.write(texels[i].data(), texels[i].size(), size_t(each * i));
    }
    Image out(context, extent, format, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
              VK_IMAGE_ASPECT_COLOR_BIT, mips, layers);
    auto barrier = beforeUpload(out.image, mips);
    barrier.subresourceRange.layerCount = layers;
    transfer(context, staging, {&out, 1}, regions, {&barrier, 1});
    return out;
}

void TextureSet::upload(Context& context, std::span<const render::Texture* const> sources,
                        const Config& config) {
    if (sources.size() > UINT32_MAX)
        throw std::invalid_argument("Too many Vulkan textures");
    stats.support = support(context);
    stats.support.forceUncompressed = config.forceUncompressedTextures;
    stats.preferredFormat = render::selectCompressionFormat(stats.support);
    stats.fallbackReason = render::compressionFallbackReason(stats.support);
    stats.count = static_cast<uint32_t>(sources.size());

    // Validate all mip chains before creating resources or reading deferred bytes.
    constexpr auto path = "Vulkan texture upload";
    const auto limit = context.properties.limits.maxImageDimension2D;
    std::vector<VkDeviceSize> sizes;
    sizes.reserve(sources.size());
    formats.reserve(sources.size());
    for (const auto* source : sources) {
        if (!source)
            throw std::invalid_argument("Missing Vulkan texture source");
        if (source->width > limit || source->height > limit)
            throw std::invalid_argument("The texture " + source->name + " is " + std::to_string(source->width) + " x " +
                                        std::to_string(source->height) + ". This GPU takes up to " + std::to_string(limit) +
                                        " on each side");
        const auto [format, bytes] = detail::plannedTextureFormat(*source, stats.support, path);
        if (!filterable(context, format) || bytes > SIZE_MAX)
            throw std::invalid_argument("Cannot sample or stage Vulkan texture: " + source->name);
        sizes.push_back(bytes);
        formats.push_back(format);
        stats.sourceBytes += source->byteCount();
        stats.gpuBytes += bytes;
        stats.compressedCount += render::isBlockFormat(format);
        stats.transcodedCount += render::isUniversalFormat(source->format);
        stats.uploadedMask |= 1u << static_cast<uint32_t>(format);
    }

    std::vector<Image> pending(sources.size());
    images.reserve(sources.size());
    const MemoryTypes types(context);
    // Stage at most 32 MiB at once, or one larger texture. Limiting image count
    // also bounds the memory needed for the small mips' allocation padding.
    constexpr VkDeviceSize batchLimit = 32ull << 20;
    for (size_t first = 0; first < sources.size();) {
        VkDeviceSize bytes = 0;
        size_t last = first;
        while (last < sources.size() && last - first < 512) {
            const auto offset = alignUp(bytes, 16);
            if (last > first && (offset >= batchLimit || sizes[last] > batchLimit - offset))
                break;
            bytes = offset + sizes[last++];
        }
        Buffer staging(context, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        std::vector<VkBufferImageCopy> regions;
        std::vector<VkImageMemoryBarrier> barriers(last - first);
        struct Placement {
            uint32_t type;
            VkDeviceSize offset;
        };
        std::vector<Placement> placements(last - first);
        std::array<VkDeviceSize, VK_MAX_MEMORY_TYPES> totals{};
        VkDeviceSize offset = 0;
        for (size_t i = first; i < last; ++i) {
            const auto resolved = detail::resolveTexture(*sources[i], stats.support, path);
            const auto& texture = resolved.texture();
            if (texture.bytes.size() != sizes[i] || texture.format != formats[i])
                throw std::runtime_error("Vulkan texture changed during upload: " + texture.name);
            offset = alignUp(offset, 16);
            staging.write(texture.bytes.data(), texture.bytes.size(), size_t(offset));
            const auto start = offset;
            for (uint32_t mip = 0; mip < texture.levels; ++mip) {
                // Copy the logical edge, even for the final 1x1 compressed mip.
                const auto w = (std::max)(1u, texture.width >> mip);
                const auto h = (std::max)(1u, texture.height >> mip);
                regions.push_back({offset, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1}, {}, {w, h, 1}});
                offset += render::mipByteSize(texture.format, w, h);
            }
            if (offset - start != sizes[i])
                throw std::invalid_argument("Invalid Vulkan mip offsets for " + texture.name);

            auto& target = pending[i];
            target.create(context, {texture.width, texture.height}, imageFormat(texture.format),
                          VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, texture.levels, 1,
                          VK_SAMPLE_COUNT_1_BIT, 0);
            VkMemoryDedicatedRequirements dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
            VkMemoryRequirements2 requirements{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, &dedicated};
            const VkImageMemoryRequirementsInfo2 info{VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
                                                      nullptr, target.image};
            vkGetImageMemoryRequirements2(context.device, &info, &requirements);
            const auto& req = requirements.memoryRequirements;
            const auto type = types.select(req.memoryTypeBits, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            auto& total = totals[type];
            const auto position = alignUp(total, req.alignment);
            if (dedicated.requiresDedicatedAllocation || position > types.limit ||
                req.size > types.limit - position) {
                auto memory = std::make_shared<Image::Memory>(types, context, type, req.size, target.image);
                target.bind(std::move(memory), 0, VK_IMAGE_ASPECT_COLOR_BIT, texture.levels, 1);
            } else {
                placements[i - first] = {type, position};
                total = position + req.size;
            }
            barriers[i - first] = beforeUpload(target.image, texture.levels);
        }
        // Only optimal-tiled images share a heap. Each has its own aligned range.
        std::array<std::shared_ptr<Image::Memory>, VK_MAX_MEMORY_TYPES> heaps{};
        for (size_t i = first; i < last; ++i) {
            if (pending[i].memory)
                continue;
            const auto [type, position] = placements[i - first];
            auto& heap = heaps[type];
            if (!heap)
                heap = std::make_shared<Image::Memory>(types, context, type, totals[type]);
            pending[i].bind(heap, position, VK_IMAGE_ASPECT_COLOR_BIT, sources[i]->levels, 1);
        }
        transfer(context, staging, std::span(pending).subspan(first, last - first), regions, barriers);
        first = last;
    }
    for (size_t i = 0; i < pending.size(); ++i)
        images.push_back({std::make_shared<Image>(std::move(pending[i])), sources[i]->byteCount(), sizes[i],
                          render::isUniversalFormat(sources[i]->format)});
}

TextureSet TextureSet::edit(Context& context, const render::Scene& scene, const Config& config,
                            std::span<const unsigned> changed, uint64_t& uploaded) const {
    const auto count = scene.textures.size();
    if (count < images.size() || count > UINT32_MAX)
        throw std::invalid_argument("A scene cannot shrink or overflow its texture table");
    std::vector<const render::Texture*> sources;
    std::vector<bool> written(count);
    sources.reserve(changed.size());
    for (const auto id : changed) {
        if (id >= count || written[id])
            throw std::invalid_argument("List each edited texture once");
        written[id] = true;
        sources.push_back(&scene.textures[id]);
    }
    for (size_t id = images.size(); id < count; ++id)
        if (!written[id])
            throw std::invalid_argument("List every appended texture");
    TextureSet result = *this;
    if (changed.empty())
        return result;
    TextureSet replacements(context, sources, config);
    uploaded += replacements.stats.gpuBytes;
    result.images.resize(count);
    result.formats.resize(count);
    for (size_t i = 0; i < changed.size(); ++i) {
        result.images[changed[i]] = std::move(replacements.images[i]);
        result.formats[changed[i]] = replacements.formats[i];
    }
    auto& totals = result.stats;
    totals.count = uint32_t(count);
    totals.sourceBytes = totals.gpuBytes = 0;
    totals.compressedCount = totals.transcodedCount = totals.uploadedMask = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto& image = result.images[i];
        totals.sourceBytes += image.sourceBytes;
        totals.gpuBytes += image.gpuBytes;
        totals.compressedCount += render::isBlockFormat(result.formats[i]);
        totals.transcodedCount += image.transcoded;
        totals.uploadedMask |= 1u << static_cast<uint32_t>(result.formats[i]);
    }
    return result;
}
} // namespace raysynapse::gpu::vk
