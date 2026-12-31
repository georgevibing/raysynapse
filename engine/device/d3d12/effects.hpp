// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include "timing.hpp"
#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace engine::gpu::d3d12 {

// Effects that are written once, on Direct3D 12. All of them share one descriptor heap. Constants are root constants,
// and kernels with the same shape share a root signature.
class EffectContext {
    static constexpr UINT CAPACITY = 4096;
    static constexpr auto READABLE =
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    struct Heap {
        Descriptors views;
        std::vector<std::pair<UINT, UINT>> free{{0, CAPACITY}}; // First and count, in order.

        UINT take(UINT count) {
            for (auto range = free.begin(); range != free.end(); ++range) {
                if (range->second < count)
                    continue;
                const UINT first = range->first;
                range->first += count;
                if (!(range->second -= count))
                    free.erase(range);
                return first;
            }
            throw std::length_error("The descriptor heap of the effects is full");
        }
        void give(UINT first, UINT count) {
            auto next = std::ranges::lower_bound(free, first, {}, &std::pair<UINT, UINT>::first);
            if (next != free.end() && first + count == next->first)
                next->first = first, next->second += count;
            else
                next = free.insert(next, {first, count});
            if (next != free.begin() && std::prev(next)->first + std::prev(next)->second == next->first) {
                std::prev(next)->second += next->second;
                free.erase(next);
            }
        }
    };

  public:
    static constexpr unsigned flights = FRAME_COUNT;
    struct Kernel {
        ComPtr<ID3D12RootSignature> root;
        Pipeline program;
        std::vector<rhi::Slot> slots;
        UINT views = 0, buffers = 0, words = 0; // Resources in the descriptor table, as root addresses, and constants.
    };
    struct Image {
        Resource resource;
    };
    struct Buffer {
        Resource resource;
    };
    // The graphics card cannot write where the processor does, so a patched block gets a copy.
    struct Block {
        Resource upload, copy;
        UINT64 stride = 0, place = 0; // Of the frame that was written last.
    };
    // Held, so that the address of a freed resource is never mistaken for its replacement.
    struct Source {
        Resource resource;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN; // Unknown reads an image as it was made.
        UINT64 offset = 0;                        // Of a buffer.
        bool operator==(const Source& other) const {
            return resource.Get() == other.resource.Get() && format == other.format && offset == other.offset;
        }
    };
    [[nodiscard]] static Source depth(ID3D12Resource& image) { return {&image, DXGI_FORMAT_R32_FLOAT}; }
    struct Lent {
        Source source;
        D3D12_RESOURCE_STATES rest, use;
    };
    // What the programs of the scene are made for.
    struct SceneLayout {
        ID3D12RootSignature* root;
        UINT samples = 1;
    };
    struct Backdrop {
        Pipeline program;
        bool beside = false;
    };
    // The open pass of the scene, with its root signature bound. A picture beside it stands in the heap of the scene, where a
    // material has its maps, so all other root arguments stay.
    struct Scene {
        List& list;
        UINT direction, maps; // Root parameters.
        D3D12_GPU_DESCRIPTOR_HANDLE beside{};

        // SV_VertexID starts at 0 whatever the first vertex is, so a constant tells the direction of depth.
        void draw(const Backdrop& backdrop, bool reversed) const {
            if (backdrop.beside)
                list.SetGraphicsRootDescriptorTable(maps, beside);
            list.SetPipelineState(backdrop.program.Get());
            list.SetGraphicsRoot32BitConstant(direction, reversed, 0);
            list.DrawInstanced(3, 1, 0, 0);
        }
    };
    class Tables {
      public:
        Tables() = default;
        Tables(Tables&& other) noexcept { swap(other); }
        Tables& operator=(Tables&& other) noexcept {
            Tables(std::move(other)).swap(*this);
            return *this;
        }
        ~Tables() {
            if (heap)
                heap->give(first, count * width);
        }

      private:
        friend class EffectContext;
        void swap(Tables& other) noexcept {
            std::swap(heap, other.heap);
            std::swap(first, other.first);
            std::swap(count, other.count);
            std::swap(width, other.width);
            std::swap(roots, other.roots);
            std::swap(words, other.words);
            constants.swap(other.constants);
            addresses.swap(other.addresses);
        }
        std::shared_ptr<Heap> heap;
        UINT first = 0, count = 0, width = 0, roots = 0, words = 0; // The last three are the most that one table has.
        std::vector<UINT> constants;
        std::vector<D3D12_GPU_VIRTUAL_ADDRESS> addresses;
    };

    class Recorder {
      public:
        // Sets its own descriptor heap and compute root signature. The caller sets its own again afterwards.
        Recorder(List& commands, const EffectContext& effects) : list(commands), heap(*effects.heap) {}
        void patch(const Block& block, UINT64 at, const Lent& from, UINT64 offset, UINT64 bytes) {
            auto& copy = *block.copy.Get();
            transition(list, copy, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            list.CopyBufferRegion(&copy, 0, block.upload.Get(), block.place, block.stride);
            list.CopyBufferRegion(&copy, at, from.source.resource.Get(), from.source.offset + offset, bytes);
            transition(list, copy, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        }
        void begin(const char* label) {
            pass.emplace(list, label);
            ID3D12DescriptorHeap* heaps[] = {heap.views.get()};
            list.SetDescriptorHeaps(1, heaps);
            root = nullptr;
            program = nullptr;
        }
        void order(std::span<const rhi::Change<EffectContext>> changes) {
            for (const auto& change : changes) {
                auto& resource = *(change.image    ? change.image->resource
                                   : change.buffer ? change.buffer->resource
                                                   : change.lent->source.resource).Get();
                move(resource, native(change.from), native(change.to));
            }
            flush();
        }
        void borrow(std::span<const Lent* const> loans) {
            for (const auto* lent : loans)
                if (lent->rest != lent->use)
                    move(*lent->source.resource.Get(), lent->rest, lent->use);
            flush();
        }
        void again(const Lent& lent) {
            move(*lent.source.resource.Get(), lent.use, lent.use);
            flush();
        }
        void give(std::span<const Lent* const> loans) {
            for (const auto* lent : loans)
                if (lent->rest != lent->use)
                    move(*lent->source.resource.Get(), lent->use, lent->rest);
            flush();
        }
        void dispatch(const Kernel& kernel, const Tables& tables, UINT index, rhi::Groups groups) {
            if (std::exchange(root, kernel.root.Get()) != kernel.root.Get())
                list.SetComputeRootSignature(root);
            if (std::exchange(program, kernel.program.Get()) != kernel.program.Get())
                list.SetPipelineState(program);
            UINT parameter = 0;
            if (kernel.words)
                list.SetComputeRoot32BitConstants(parameter++, kernel.words, &tables.constants[index * tables.words], 0);
            if (kernel.views)
                list.SetComputeRootDescriptorTable(parameter++, heap.views.gpu(tables.first + index * tables.width));
            const auto* address = tables.addresses.data() + std::size_t(index) * tables.roots;
            for (const auto& slot : kernel.slots)
                if (slot.block)
                    list.SetComputeRootConstantBufferView(parameter++, *address++);
                else if (slot.access == rhi::BindingAccess::storageRead)
                    list.SetComputeRootShaderResourceView(parameter++, *address++);
                else if (stored(slot.access))
                    list.SetComputeRootUnorderedAccessView(parameter++, *address++);
            list.Dispatch(groups.x, groups.y, groups.z);
        }
        void end() { pass.reset(); }

      private:
        // Only a resource that programs write stays in its state here. It orders their writes.
        void move(ID3D12Resource& resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            if (from == to && to != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
                return;
            if (count == pending.size())
                flush();
            auto& barrier = pending[count++] = {};
            if (from == to) {
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                barrier.UAV.pResource = &resource;
            } else
                barrier.Transition = {&resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        }
        void flush() {
            if (count)
                list.ResourceBarrier(std::exchange(count, 0), pending.data());
        }
        List& list;
        const Heap& heap;
        std::array<D3D12_RESOURCE_BARRIER, 8> pending;
        UINT count = 0;
        std::optional<TimedPass> pass;
        ID3D12RootSignature* root = nullptr;
        ID3D12PipelineState* program = nullptr;
    };

    EffectContext(Context& owner, std::filesystem::path shaders)
        : context(owner), directory(std::move(shaders)), heap(std::make_shared<Heap>()) {
        heap->views.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, CAPACITY);
    }

    // Before the first effect of a frame, with the frame whose submission has completed.
    void begin(unsigned flight) { current = flight; }
    [[nodiscard]] unsigned flight() const { return current; }

    [[nodiscard]] Kernel kernel(const rhi::KernelDesc& desc) {
        Kernel made{.root = shape(desc), .slots{desc.slots.begin(), desc.slots.end()}, .words = desc.constantBytes / 4};
        for (const auto& slot : desc.slots)
            made.views += viewed(slot.access), made.buffers += addressed(slot);
        const Shader code(directory / (std::string(desc.file) + ".dxil"));
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature = made.root.Get();
        compute.CS = code.code();
        made.program = build(context, compute, "Create " + std::string(desc.label));
        return made;
    }
    [[nodiscard]] Image image(const rhi::ImageDesc& desc) {
        return {context.create(imageDesc(desc.size.width, desc.size.height, native(desc.format), D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),
                               READABLE, D3D12_HEAP_TYPE_DEFAULT, wide(desc.label))};
    }
    [[nodiscard]] Image picture(const rhi::ImageDesc& desc, std::span<const std::byte> texels) {
        return {uploadLevels(context, desc.size.width, desc.size.height, desc.levels, native(desc.format), texels, desc.label)};
    }
    [[nodiscard]] Backdrop backdrop(const SceneLayout& scene, const rhi::BackdropDesc& wanted, const Image* beside) {
        const Shader vs(directory / (std::string(wanted.vertex) + ".dxil")), ps(directory / (std::string(wanted.pixel) + ".dxil"));
        auto desc = graphics(scene.root, vs, ps.code(), true, true);
        desc.NumRenderTargets = 2;
        desc.RTVFormats[0] = desc.RTVFormats[1] = HDR_FORMAT;
        if (wanted.over) {
            desc.BlendState.IndependentBlendEnable = TRUE;
            auto& over = desc.BlendState.RenderTarget[0];
            over.BlendEnable = TRUE;
            over.SrcBlend = over.SrcBlendAlpha = D3D12_BLEND_ONE;
            over.DestBlend = over.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
            over.BlendOp = over.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            desc.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
        }
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_EQUAL;
        desc.DSVFormat = DEPTH_FORMAT;
        desc.SampleDesc.Count = scene.samples;
        desc.RasterizerState.MultisampleEnable = scene.samples > 1;
        return {build(context, desc), beside != nullptr};
    }
    // Puts a picture where a heap of the scene has the maps of a material: three and six for its lobes.
    static constexpr UINT MAPS = 9;
    void show(const Image& image, const Descriptors& scene, UINT first) const {
        for (UINT i = 0; i < MAPS; ++i)
            context.gpu->CreateShaderResourceView(image.resource.Get(), nullptr, scene.cpu(first + i));
    }
    [[nodiscard]] Buffer buffer(const rhi::BufferDesc& desc) {
        return {context.buffer(desc.bytes, READABLE, D3D12_HEAP_TYPE_DEFAULT, wide(desc.label),
                               D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)};
    }
    [[nodiscard]] Block block(const rhi::BufferDesc& desc) {
        Block made{.stride = (desc.bytes + 255) & ~UINT64(255)};
        made.upload = context.buffer(flights * made.stride, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, wide(desc.label));
        return made;
    }
    [[nodiscard]] Source write(Block& block, std::span<const std::byte> bytes, bool patched) {
        if (bytes.size() > block.stride)
            throw std::invalid_argument("The constants do not fit their block");
        block.place = current * block.stride;
        {
            const Mapping mapped(*block.upload.Get());
            std::memcpy(mapped.data() + block.place, bytes.data(), bytes.size());
        }
        if (!patched)
            return {block.upload, DXGI_FORMAT_UNKNOWN, block.place};
        if (!block.copy)
            block.copy = context.buffer(block.stride, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Patched constants of an effect");
        return {block.copy};
    }
    [[nodiscard]] Source source(const Image& image) const { return {image.resource}; }
    [[nodiscard]] Source source(const Buffer& buffer) const { return {buffer.resource}; }
    [[nodiscard]] Tables tables(const rhi::TableBudget& budget) {
        Tables made;
        for (const auto& slot : budget.slots)
            made.width += viewed(slot.access), made.roots += addressed(slot);
        made.words = budget.constantBytes / 4;
        made.constants.resize(std::size_t(budget.tables) * made.words);
        made.addresses.resize(std::size_t(budget.tables) * made.roots);
        made.count = budget.tables;
        if (made.width) {
            made.first = heap->take(budget.tables * made.width);
            made.heap = heap;
        }
        return made;
    }
    void fill(Tables& tables, UINT index, const Kernel& kernel, std::span<const Source> sources) {
        if (index >= tables.count || sources.size() != std::size_t(kernel.views) + kernel.buffers ||
            kernel.views > tables.width || kernel.buffers > tables.roots)
            throw std::invalid_argument("A binding table does not match its kernel");
        auto* address = tables.addresses.data() + std::size_t(index) * tables.roots;
        auto view = tables.first + index * tables.width;
        auto source = sources.begin();
        for (const auto& slot : kernel.slots) {
            if (!slot.resource())
                continue;
            auto& resource = *source->resource.Get();
            if (addressed(slot))
                *address++ = resource.GetGPUVirtualAddress() + source->offset;
            else if (slot.access == rhi::BindingAccess::store)
                context.gpu->CreateUnorderedAccessView(&resource, nullptr, nullptr, heap->views.cpu(view++));
            else
                read(resource, source->format, slot.shape, heap->views.cpu(view++));
            ++source;
        }
    }
    void constants(Tables& tables, UINT index, std::span<const std::byte> bytes) {
        if (index >= tables.count || bytes.size() > 4 * std::size_t(tables.words))
            throw std::invalid_argument("A binding table does not match its constants");
        if (!bytes.empty())
            std::memcpy(&tables.constants[index * tables.words], bytes.data(), bytes.size());
    }
    void idle() { context.drain(); }

  private:
    // Images are in descriptor tables. Buffers go by address, so another buffer needs no descriptor.
    [[nodiscard]] static bool viewed(rhi::BindingAccess access) {
        return access == rhi::BindingAccess::sample || access == rhi::BindingAccess::store;
    }
    [[nodiscard]] static bool stored(rhi::BindingAccess access) {
        return access == rhi::BindingAccess::storageWrite || access == rhi::BindingAccess::storageReadWrite;
    }
    [[nodiscard]] static bool addressed(const rhi::Slot& slot) {
        return slot.block || slot.access == rhi::BindingAccess::storageRead || stored(slot.access);
    }
    [[nodiscard]] static std::wstring wide(std::string_view name) { return {name.begin(), name.end()}; }
    void read(ID3D12Resource& image, DXGI_FORMAT format, rhi::Shape shape, D3D12_CPU_DESCRIPTOR_HANDLE at) const {
        if (format == DXGI_FORMAT_UNKNOWN)
            return context.gpu->CreateShaderResourceView(&image, nullptr, at);
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = format;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (image.GetDesc().SampleDesc.Count > 1) {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
        } else if (shape == rhi::Shape::layers) {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            view.Texture2DArray.MipLevels = view.Texture2DArray.ArraySize = UINT(-1);
        } else {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipLevels = UINT(-1);
        }
        context.gpu->CreateShaderResourceView(&image, &view, at);
    }
    [[nodiscard]] static D3D12_RESOURCE_STATES native(rhi::State state) {
        return state == rhi::State::write ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : READABLE;
    }
    [[nodiscard]] static DXGI_FORMAT native(rhi::Format format) {
        switch (format) {
        case rhi::Format::rgba16f: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case rhi::Format::rgb9e5: return DXGI_FORMAT_R9G9B9E5_SHAREDEXP;
        case rhi::Format::none: break;
        }
        throw std::invalid_argument("Unknown image format of an effect");
    }
    struct Shape {
        std::vector<rhi::Slot> slots;
        UINT words;
        rhi::Edge edge;
        rhi::Filter filter;
        ComPtr<ID3D12RootSignature> root;
    };
    ComPtr<ID3D12RootSignature> shape(const rhi::KernelDesc& desc) {
        using enum rhi::BindingAccess;
        Shape next{.words = desc.constantBytes / 4, .edge = desc.edge, .filter = desc.filter};
        for (const auto& slot : desc.slots) // Without what the programs alone depend on.
            next.slots.push_back({.number = 0, .access = slot.access, .place = slot.place, .space = slot.space, .compare = slot.compare, .block = slot.block});
        for (const auto& known : shapes)
            if (known.slots == next.slots && known.words == next.words && known.edge == next.edge && known.filter == next.filter)
                return known.root;
        // One range for each image, because a program may skip numbers.
        std::vector<D3D12_DESCRIPTOR_RANGE> views;
        std::vector<D3D12_ROOT_PARAMETER> buffers;
        std::vector<D3D12_STATIC_SAMPLER_DESC> samplers;
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        const auto address = desc.edge == rhi::Edge::mirror ? D3D12_TEXTURE_ADDRESS_MODE_MIRROR : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        const auto filter = desc.filter == rhi::Filter::nearest ? D3D12_FILTER_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        for (const auto& slot : next.slots) {
            const auto [access, place] = std::pair(slot.access, slot.place);
            if (viewed(access))
                views.push_back({access == store ? D3D12_DESCRIPTOR_RANGE_TYPE_UAV : D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, place, slot.space,
                                 UINT(views.size())});
            else if (addressed(slot)) {
                buffers.push_back(descriptor(slot.block       ? D3D12_ROOT_PARAMETER_TYPE_CBV
                                             : stored(access) ? D3D12_ROOT_PARAMETER_TYPE_UAV
                                                              : D3D12_ROOT_PARAMETER_TYPE_SRV, place));
                buffers.back().Descriptor.RegisterSpace = slot.space;
            } else if (slot.compare) {
                samplers.push_back(d3d12::sampler(place, D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP));
                samplers.back().ComparisonFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
            } else if (access == rhi::BindingAccess::sampler)
                samplers.push_back(d3d12::sampler(place, filter, address));
            else
                constants.Constants = {place, 0, next.words};
        }
        std::vector<D3D12_ROOT_PARAMETER> parameters;
        if (next.words)
            parameters.push_back(constants);
        if (!views.empty()) {
            D3D12_ROOT_PARAMETER table{};
            table.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            table.DescriptorTable = {UINT(views.size()), views.data()};
            parameters.push_back(table);
        }
        parameters.insert(parameters.end(), buffers.begin(), buffers.end());
        next.root = signature(*context.gpu.Get(), parameters, samplers);
        shapes.push_back(std::move(next));
        return shapes.back().root;
    }
    Context& context;
    std::filesystem::path directory;
    std::shared_ptr<Heap> heap;
    std::vector<Shape> shapes;
    unsigned current = 0;
};

} // namespace engine::gpu::d3d12
