// SPDX-License-Identifier: MIT
#pragma once
// A host that records its own compute passes with either native backend. Every submission uploads,
// dispatches and copies back what the test asks for, and the test waits for it.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#if defined(RAYSYNAPSE_VULKAN)
#include "../../vulkan/graphics.hpp"
#else
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../d3d12/pipeline.hpp"
#endif

#ifdef _MSC_VER
#pragma warning(disable : 4324) // The checks keep blocks of constants, which are aligned to 16 bytes.
#endif

namespace kernels {
using Path = std::filesystem::path;
using Groups = std::array<uint32_t, 3>;
constexpr size_t constantStride = 256, constantBytes = 64 * constantStride, transferBytes = 1u << 20;

inline void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
template<class Error = std::invalid_argument> void refused(const char* what, auto&& run) {
    try {
        run();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error(std::string("Accepted ") + what);
}

// One shader resource. Kernels number their Vulkan bindings and Direct3D registers separately.
struct Slot {
    uint32_t binding;
    bool write;
    uint32_t place;
};

#if defined(RAYSYNAPSE_VULKAN)
namespace vk = raysynapse::gpu::vk;
class Host {
    static constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    static constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
    struct Use {
        VkPipelineStageFlags stage = 0;
        VkAccessFlags access = 0;
        bool write = false;
    };
    struct Storage {
        vk::Buffer memory;
        Use last;
    };
    struct Kernel {
        std::vector<Slot> slots;
        vk::SetLayout set;
        vk::Layout layout;
        vk::Program program;
    };
    vk::Context context;
    Path directory;
    std::vector<Storage> buffers;
    std::vector<Kernel> kernels;
    vk::Buffer constants, sources, results;
    vk::Pool pool;
    VkCommandBuffer cmd{};
    size_t used = 0, blocks = 0, copied = 0;
    std::vector<size_t> offsets;

    void use(unsigned buffer, Use next) {
        auto& last = buffers.at(buffer).last;
        if (last.stage && (last.write || next.write)) {
            VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            barrier.srcAccessMask = last.write ? last.access : 0;
            barrier.dstAccessMask = next.access;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer = buffers[buffer].memory.buffer;
            barrier.size = VK_WHOLE_SIZE;
            vkCmdPipelineBarrier(cmd, last.stage, next.stage, 0, 0, nullptr, 1, &barrier, 0, nullptr);
        }
        last = next;
    }

  public:
    explicit Host(const Path& shaders, bool debug)
        : context(raysynapse::gpu::Config{.width = 1, .height = 1, .debug = debug}), directory(shaders),
          constants(context, constantBytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT),
          sources(context, transferBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT),
          results(context, transferBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT) {}
    ~Host() {
        try {
            context.wait();
        } catch (...) {
        }
    }
    [[nodiscard]] std::string adapter() const { return context.properties.deviceName; }

    unsigned program(const char* stem, std::vector<Slot> slots) {
        std::vector<vk::Slot> all{{0, uniform, VK_SHADER_STAGE_COMPUTE_BIT}};
        for (auto slot : slots)
            all.push_back({slot.binding, storage, VK_SHADER_STAGE_COMPUTE_BIT});
        Kernel made;
        made.slots = std::move(slots);
        made.set = vk::descriptorLayout(context.device, all);
        made.layout = vk::pipelineLayout(context.device, {made.set});
        const auto code = vk::shader(context.device, directory / (std::string(stem) + ".spv"));
        made.program = vk::computePipeline(context, made.layout, code);
        kernels.push_back(std::move(made));
        return unsigned(kernels.size() - 1);
    }
    unsigned buffer(size_t bytes, const wchar_t*) {
        buffers.push_back({vk::Buffer(context, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                                          VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::Buffer::Placement::local), {}});
        return unsigned(buffers.size() - 1);
    }
    void begin() {
        context.wait();
        used = blocks = copied = 0;
        offsets.assign(buffers.size(), SIZE_MAX);
        pool = vk::descriptorPool(context.device, 64, {{uniform, 64}, {storage, 64 * 8}});
        cmd = context.begin();
    }
    void write(unsigned buffer, std::span<const std::byte> data) {
        require(used + data.size() <= transferBytes, "The upload is too large");
        sources.write(data.data(), data.size(), used);
        use(buffer, {transfer, VK_ACCESS_TRANSFER_WRITE_BIT, true});
        const VkBufferCopy region{used, 0, data.size()};
        vkCmdCopyBuffer(cmd, sources.buffer, buffers[buffer].memory.buffer, 1, &region);
        used += (data.size() + 15) & ~size_t(15);
    }
    void dispatch(unsigned program, std::span<const std::byte> block, std::span<const unsigned> bound, Groups groups) {
        const auto& kernel = kernels.at(program);
        require(bound.size() == kernel.slots.size() && blocks < 64 && block.size() <= constantStride, "Wrong bindings");
        const auto offset = blocks++ * constantStride;
        constants.write(block.data(), block.size(), offset);
        const auto set = vk::allocate(context.device, pool, kernel.set);
        vk::bindBuffer(context.device, set, 0, uniform, constants, offset, block.size());
        for (size_t i = 0; i < bound.size(); ++i) {
            const bool write = kernel.slots[i].write;
            use(bound[i], {compute, VkAccessFlags(VK_ACCESS_SHADER_READ_BIT | (write ? VK_ACCESS_SHADER_WRITE_BIT : 0)), write});
            vk::bindBuffer(context.device, set, kernel.slots[i].binding, storage, buffers[bound[i]].memory);
        }
        vk::dispatch(cmd, kernel.layout, kernel.program, set, groups[0], groups[1], groups[2]);
    }
    void read(unsigned buffer) {
        const auto bytes = buffers.at(buffer).memory.size;
        require(copied + bytes <= transferBytes, "The result is too large");
        use(buffer, {transfer, VK_ACCESS_TRANSFER_READ_BIT, false});
        const VkBufferCopy region{0, copied, bytes};
        vkCmdCopyBuffer(cmd, buffers[buffer].memory.buffer, results.buffer, 1, &region);
        offsets[buffer] = copied;
        copied += (bytes + 15) & ~size_t(15);
    }
    void submit() {
        const VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
        if (copied)
            vkCmdPipelineBarrier(cmd, transfer, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &ready, 0, nullptr, 0, nullptr);
        context.submit();
        context.wait();
    }
    template<class T> [[nodiscard]] std::vector<T> result(unsigned buffer) const {
        require(offsets.at(buffer) != SIZE_MAX, "The buffer was not copied back");
        std::vector<T> out(buffers[buffer].memory.size / sizeof(T));
        results.read(out.data(), out.size() * sizeof(T), offsets[buffer]);
        return out;
    }
};
#else
namespace dx = raysynapse::gpu::d3d12;
class Host {
    static constexpr auto common = D3D12_RESOURCE_STATE_COMMON, writing = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    struct Storage {
        dx::Resource memory;
        size_t bytes = 0;
        D3D12_RESOURCE_STATES state = common;
    };
    struct Kernel {
        std::vector<Slot> slots;
        dx::ComPtr<ID3D12RootSignature> root;
        dx::Pipeline program;
    };
    dx::Context context;
    Path directory;
    std::vector<Storage> buffers;
    std::vector<Kernel> kernels;
    dx::Resource constants, sources, results;
    dx::ComPtr<ID3D12CommandAllocator> allocator;
    dx::ComPtr<dx::List> list;
    size_t used = 0, blocks = 0, copied = 0;
    std::vector<size_t> offsets;

    void use(unsigned buffer, D3D12_RESOURCE_STATES next) {
        auto& at = buffers.at(buffer);
        if (at.state != next)
            dx::transition(*list.Get(), *at.memory.Get(), at.state, next);
        else if (next == writing) {
            D3D12_RESOURCE_BARRIER order{};
            order.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            order.UAV.pResource = at.memory.Get();
            list->ResourceBarrier(1, &order);
        }
        at.state = next;
    }

  public:
    explicit Host(const Path& shaders, bool debug)
        : context({.validate = debug}), directory(shaders),
          constants(context.buffer(constantBytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Kernel constants")),
          sources(context.buffer(transferBytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Kernel inputs")),
          results(context.buffer(transferBytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Kernel results")) {}
    ~Host() {
        try {
            context.drain();
        } catch (...) {
        }
    }
    [[nodiscard]] std::string adapter() const { return context.name; }
    [[nodiscard]] dx::Context& native() { return context; }

    unsigned program(const char* stem, std::vector<Slot> slots) {
        std::vector<D3D12_ROOT_PARAMETER> all{dx::descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0)};
        for (auto slot : slots)
            all.push_back(dx::descriptor(slot.write ? D3D12_ROOT_PARAMETER_TYPE_UAV : D3D12_ROOT_PARAMETER_TYPE_SRV, slot.place));
        Kernel made;
        made.slots = std::move(slots);
        made.root = dx::signature(*context.gpu.Get(), all, {});
        const dx::Shader code(directory / (std::string(stem) + ".dxil"));
        D3D12_COMPUTE_PIPELINE_STATE_DESC info{};
        info.pRootSignature = made.root.Get();
        info.CS = code.code();
        made.program = dx::build(context, info);
        kernels.push_back(std::move(made));
        return unsigned(kernels.size() - 1);
    }
    unsigned buffer(size_t bytes, const wchar_t* name) {
        buffers.push_back({context.buffer(bytes, common, D3D12_HEAP_TYPE_DEFAULT, name, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS), bytes});
        return unsigned(buffers.size() - 1);
    }
    void begin() {
        used = blocks = copied = 0;
        offsets.assign(buffers.size(), SIZE_MAX);
        for (auto& buffer : buffers)
            buffer.state = common; // Buffers fall back to it between submissions.
        allocator = context.allocator();
        list = context.commandList(*allocator.Get());
    }
    void write(unsigned buffer, std::span<const std::byte> data) {
        require(used + data.size() <= transferBytes, "The upload is too large");
        const dx::Mapping mapped(*sources.Get());
        std::memcpy(mapped.data() + used, data.data(), data.size());
        use(buffer, D3D12_RESOURCE_STATE_COPY_DEST);
        list->CopyBufferRegion(buffers[buffer].memory.Get(), 0, sources.Get(), used, data.size());
        used += (data.size() + 15) & ~size_t(15);
    }
    void dispatch(unsigned program, std::span<const std::byte> block, std::span<const unsigned> bound, Groups groups) {
        const auto& kernel = kernels.at(program);
        require(bound.size() == kernel.slots.size() && blocks < 64 && block.size() <= constantStride, "Wrong bindings");
        const auto offset = blocks++ * constantStride;
        {
            const dx::Mapping mapped(*constants.Get());
            std::memcpy(mapped.data() + offset, block.data(), block.size());
        }
        for (size_t i = 0; i < bound.size(); ++i)
            use(bound[i], kernel.slots[i].write ? writing : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        list->SetComputeRootSignature(kernel.root.Get());
        list->SetPipelineState(kernel.program.Get());
        list->SetComputeRootConstantBufferView(0, constants->GetGPUVirtualAddress() + offset);
        for (UINT i = 0; i < bound.size(); ++i) {
            const auto address = buffers[bound[i]].memory->GetGPUVirtualAddress();
            if (kernel.slots[i].write)
                list->SetComputeRootUnorderedAccessView(i + 1, address);
            else
                list->SetComputeRootShaderResourceView(i + 1, address);
        }
        list->Dispatch(groups[0], groups[1], groups[2]);
    }
    void read(unsigned buffer) {
        const auto bytes = buffers.at(buffer).bytes;
        require(copied + bytes <= transferBytes, "The result is too large");
        use(buffer, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyBufferRegion(results.Get(), copied, buffers[buffer].memory.Get(), 0, bytes);
        offsets[buffer] = copied;
        copied += (bytes + 15) & ~size_t(15);
    }
    void submit() {
        context.wait(context.submit(*list.Get()));
        context.diagnostics();
    }
    template<class T> [[nodiscard]] std::vector<T> result(unsigned buffer) const {
        require(offsets.at(buffer) != SIZE_MAX, "The buffer was not copied back");
        std::vector<T> out(buffers[buffer].bytes / sizeof(T));
        const dx::Mapping mapped(*results.Get(), {offsets[buffer], offsets[buffer] + out.size() * sizeof(T)});
        std::memcpy(out.data(), mapped.data() + offsets[buffer], out.size() * sizeof(T));
        return out;
    }
};
#endif

template<class T> [[nodiscard]] std::span<const std::byte> bytes(const std::vector<T>& data) { return std::as_bytes(std::span(data)); }
template<class T> [[nodiscard]] std::span<const std::byte> bytes(const T& block) { return std::as_bytes(std::span(&block, 1)); }

// An uncompressed PNG file, enough to look at a result.
struct Picture {
    uint32_t width, height;
    std::vector<std::array<uint8_t, 3>> pixels = std::vector<std::array<uint8_t, 3>>(size_t(width) * height);
    void set(int x, int y, std::array<uint8_t, 3> colour) {
        if (x >= 0 && y >= 0 && x < int(width) && y < int(height))
            pixels[size_t(y) * width + x] = colour;
    }
    void fill(int left, int top, int right, int bottom, std::array<uint8_t, 3> colour) {
        for (int y = top; y < bottom; ++y)
            for (int x = left; x < right; ++x)
                set(x, y, colour);
    }
    void frame(int left, int top, int right, int bottom, std::array<uint8_t, 3> colour) {
        for (int x = left; x < right; ++x)
            set(x, top, colour), set(x, bottom - 1, colour);
        for (int y = top; y < bottom; ++y)
            set(left, y, colour), set(right - 1, y, colour);
    }
    void save(const Path& path) const {
        std::string file("\x89PNG\r\n\x1a\n", 8);
        const auto word = [](std::string& to, uint32_t v) {
            for (int shift : {24, 16, 8, 0})
                to += char(v >> shift);
        };
        const auto chunk = [&](std::string body) {
            word(file, uint32_t(body.size() - 4));
            uint32_t crc = ~0u;
            for (const char c : body) {
                crc ^= uint8_t(c);
                for (int i = 0; i < 8; ++i)
                    crc = crc >> 1 ^ (crc & 1 ? 0xedb88320u : 0);
            }
            file += body;
            word(file, ~crc);
        };
        std::string head = "IHDR", rows, data = "IDAT\x78\x01";
        word(head, width);
        word(head, height);
        head += std::string("\x08\x02\0\0\0", 5);
        for (uint32_t y = 0; y < height; ++y) {
            rows += '\0';
            rows.append(reinterpret_cast<const char*>(pixels.data() + size_t(y) * width), size_t(width) * 3);
        }
        uint32_t a = 1, b = 0;
        for (const char c : rows)
            a = (a + uint8_t(c)) % 65521, b = (b + a) % 65521;
        for (size_t at = 0; at < rows.size(); at += 65535) {
            const auto part = rows.substr(at, 65535);
            const auto n = uint16_t(part.size()), m = uint16_t(~n);
            data += char(at + part.size() == rows.size());
            data += {char(n), char(n >> 8), char(m), char(m >> 8)};
            data += part;
        }
        word(data, b << 16 | a);
        chunk(head);
        chunk(data);
        chunk("IEND");
        std::ofstream out(path, std::ios::binary);
        out << file;
        out.close();
        require(out.good(), "Cannot write " + path.string());
    }
};
} // namespace kernels
