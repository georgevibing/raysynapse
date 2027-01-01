// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "../rhi/pending.hpp"
#include "../rhi/worker.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include "timing.hpp"
#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace engine::gpu::d3d12 {
// How a root signature names what programs find at an address, and a sampler. `filter` and `edge` are those of the program.
[[nodiscard]] inline D3D12_ROOT_PARAMETER descriptor(const rhi::Slot& slot) {
    auto made = descriptor(slot.access == rhi::BindingAccess::uniform       ? D3D12_ROOT_PARAMETER_TYPE_CBV
                           : slot.access == rhi::BindingAccess::storageRead ? D3D12_ROOT_PARAMETER_TYPE_SRV
                                                                            : D3D12_ROOT_PARAMETER_TYPE_UAV, slot.place);
    made.Descriptor.RegisterSpace = slot.space;
    return made;
}
[[nodiscard]] inline D3D12_STATIC_SAMPLER_DESC sampler(const rhi::Slot& slot, rhi::Filter filter, D3D12_TEXTURE_ADDRESS_MODE edge) {
    if (slot.compare) {
        auto made = sampler(slot.place, D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
        made.ComparisonFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        return made;
    }
    const auto wanted = slot.filter.value_or(filter);
    auto made = sampler(slot.place,
                        wanted == rhi::Filter::nearest       ? D3D12_FILTER_MIN_MAG_MIP_POINT
                        : wanted == rhi::Filter::anisotropic ? D3D12_FILTER_ANISOTROPIC
                                                             : D3D12_FILTER_MIN_MAG_MIP_LINEAR,
                        slot.repeats ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : edge);
    if (slot.across)
        made.AddressV = made.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    return made;
}

// Effects that are written once, on Direct3D 12. All of them share one descriptor heap. Constants are root constants,
// and kernels with the same shape share a root signature.
class EffectContext {
    static constexpr UINT CAPACITY = rhi::heapPlaces;
    static constexpr auto MARKS = DXGI_FORMAT_D24_UNORM_S8_UINT;
    static constexpr auto READABLE =
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    struct Heap {
        Descriptors views;
        std::vector<std::pair<UINT, UINT>> free{{0, CAPACITY}}; // First and count, in order.
        mutable Taken taken; // By the effects that bind it.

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
            throw std::length_error("The descriptor heap of the shared effects is full (" + std::to_string(CAPACITY) +
                                    " descriptors). Draw clouds in fewer views or render targets");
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
    static constexpr auto RESTS = READABLE | D3D12_RESOURCE_STATE_COPY_SOURCE; // Of a buffer: its bytes can be copied as well.
    struct Kernel {
        // Another thread writes the first two, then the last one.
        struct Apart {
            Pipeline made;
            std::string fault;
            std::atomic<bool> done = false;
        };
        ComPtr<ID3D12RootSignature> root;
        Pipeline program;
        std::shared_ptr<Apart> apart; // Instead of that one.
        std::vector<rhi::Slot> slots;
        UINT views = 0, buffers = 0, words = 0; // Resources in the descriptor table, as root addresses, and constants.
        bool clears = false, strip = false;
        std::optional<unsigned> from; // As in its description.

        [[nodiscard]] ID3D12PipelineState* compiled() const { return apart ? apart->made.Get() : program.Get(); }
    };
    struct Image {
        Resource resource;
        UINT levels = 1, layers = 1;
        DXGI_FORMAT read = DXGI_FORMAT_UNKNOWN; // Of a depth, for programs.
        float alpha = 0;                        // What draws find there first.
    };
    // A copy on its way to the processor.
    struct Return {
        enum { free, recorded, sent } state = free;
        UINT flight = 0;
        UINT64 serial = 0;
    };
    struct Buffer {
        Resource resource;
        UINT64 stride = 0; // Of one frame in flight, where the processor writes.
        std::shared_ptr<Return> back; // Where it reads.
        D3D12_RESOURCE_STATES rest = RESTS;
        D3D12_RESOURCE_STATES gives = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT; // In `arguments`.
    };
    struct Request {
        Buffer buffer;
        [[nodiscard]] rhi::Fit state() const { return buffer.resource ? rhi::Fit::yes : rhi::Fit::no; }
    };
    struct Set {
        std::vector<Image> images;
        std::vector<Buffer> buffers;
        const char* refused = nullptr;
        [[nodiscard]] rhi::Fit state() const { return images.empty() && buffers.empty() ? rhi::Fit::no : rhi::Fit::yes; }
        [[nodiscard]] const char* missing() const { return refused; }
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
        UINT level = rhi::everyLevel;             // Of an image.
        bool operator==(const Source& other) const {
            return resource.Get() == other.resource.Get() && format == other.format && offset == other.offset && level == other.level;
        }
    };
    [[nodiscard]] static Source depth(ID3D12Resource& image) { return {&image, DXGI_FORMAT_R32_FLOAT}; }
    // A level of an image of an effect, or a view that is a render target already. The second is such a view as well, or the
    // `other` image.
    struct Target {
        ID3D12Resource* own = nullptr;
        D3D12_CPU_DESCRIPTOR_HANDLE view{}, second{};
        UINT level = 0;
        const glm::vec4* background = nullptr; // Goes over all of a view that is lent, first.
        ID3D12Resource* other = nullptr;
        float alpha = 0; // What `own` starts with.
    };
    struct Marks {
        List& list;
        void number(UINT stencil) const { list.OMSetStencilRef(stencil); }
    };
    struct Lent {
        Source source;
        D3D12_RESOURCE_STATES rest, use;
    };
    // What the programs of the scene are made for.
    struct SceneLayout {
        ID3D12RootSignature* root;
        UINT samples = 1;
        bool reversed = false; // Its depth.
    };
    struct Backdrop {
        Pipeline program;
        bool beside = false;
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
            if (width)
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

  private:
    // What a list has bound for the programs of effects.
    class Bound {
      public:
        // Returns the root parameter after those of the table.
        template<bool draws>
        UINT bind(List& list, const Heap& heap, const Kernel& kernel, const Tables& tables, UINT index, UINT first = 0) {
            if (kernel.views && !std::exchange(heaped, true)) {
                ID3D12DescriptorHeap* heaps[] = {heap.views.get()};
                list.SetDescriptorHeaps(1, heaps);
                heap.taken.tables = true;
            }
            if (!holds(kernel) || drawing != draws) {
                root = kernel.root.Get(), drawing = draws;
                draws ? list.SetGraphicsRootSignature(root) : list.SetComputeRootSignature(root);
                heap.taken.roots |= draws;
                held = {};
            }
            if (std::exchange(program, kernel.compiled()) != kernel.compiled())
                list.SetPipelineState(program);
            UINT parameter = 0;
            if (kernel.words) {
                const auto* words = &tables.constants[index * tables.words];
                std::array<UINT, 64> own; // The most that a root signature holds.
                if (kernel.from) {
                    std::copy_n(words, kernel.words, own.begin());
                    own[*kernel.from] = first, words = own.data();
                }
                draws ? list.SetGraphicsRoot32BitConstants(parameter, kernel.words, words, 0)
                      : list.SetComputeRoot32BitConstants(parameter, kernel.words, words, 0);
                ++parameter;
            }
            if (kernel.views) {
                const auto views = heap.views.gpu(tables.first + index * tables.width);
                draws ? list.SetGraphicsRootDescriptorTable(parameter, views) : list.SetComputeRootDescriptorTable(parameter, views);
                ++parameter;
            }
            const auto* address = tables.addresses.data() + std::size_t(index) * tables.roots;
            auto* last = held.data();
            for (const auto& slot : kernel.slots) {
                if (!addressed(slot))
                    continue;
                if (std::exchange(*last++, *address) == *address) { // The list has it.
                    ++parameter, ++address;
                    continue;
                }
                if (slot.block)
                    draws ? list.SetGraphicsRootConstantBufferView(parameter, *address) : list.SetComputeRootConstantBufferView(parameter, *address);
                else if (slot.access == rhi::BindingAccess::storageRead)
                    draws ? list.SetGraphicsRootShaderResourceView(parameter, *address) : list.SetComputeRootShaderResourceView(parameter, *address);
                else
                    draws ? list.SetGraphicsRootUnorderedAccessView(parameter, *address) : list.SetComputeRootUnorderedAccessView(parameter, *address);
                ++parameter, ++address;
            }
            return parameter;
        }
        [[nodiscard]] bool holds(const Kernel& kernel) const { return root == kernel.root.Get(); }

      private:
        ID3D12RootSignature* root = nullptr;
        ID3D12PipelineState* program = nullptr;
        std::array<GpuAddress, 32> held{}; // Of buffers and blocks, since the root signature.
        bool drawing = false; // The root signature is that of draws.
        bool heaped = false;
    };

  public:
    // The open pass of the scene, with its root signature bound for backdrops. A picture beside one stands in the heap of the
    // scene, where a material has its maps, so all other root arguments stay. Draws with a table need the address of the
    // camera's constants instead, and that of the air of the view, or zero where it has none and no program reads it.
    struct Scene {
        List& list;
        UINT direction = 0, maps = 0; // Root parameters for a backdrop.
        D3D12_GPU_DESCRIPTOR_HANDLE beside{};
        GpuAddress frame = 0, air = 0;
        Bound bound{};

        // SV_VertexID starts at 0 whatever the first vertex is, so a constant tells the direction of depth.
        void draw(const Backdrop& backdrop, bool reversed) const {
            if (backdrop.beside)
                list.SetGraphicsRootDescriptorTable(maps, beside);
            list.SetPipelineState(backdrop.program.Get());
            list.SetGraphicsRoot32BitConstant(direction, reversed, 0);
            list.DrawInstanced(3, 1, 0, 0);
        }
        void draw(const Kernel& kernel, const Tables& tables, UINT index, rhi::Vertices vertices, bool reversed) {
            const bool fresh = !bound.holds(kernel);
            const UINT own = bound.bind<true>(list, *tables.heap, kernel, tables, index);
            if (fresh) {
                list.SetGraphicsRootConstantBufferView(own, frame);
                list.SetGraphicsRootShaderResourceView(own + 2, air ? air : frame);
                list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            }
            list.SetGraphicsRoot32BitConstant(own + 1, reversed, 0);
            list.DrawInstanced(vertices.each, vertices.many, 0, 0);
        }
    };

    class Recorder {
      public:
        // Sets its own root signatures, and for programs that see images its descriptor heap. taken() then says so.
        Recorder(List& commands, const EffectContext& owner) : list(commands), effects(owner), heap(*owner.heap) {}
        void patch(const Block& block, UINT64 at, const Lent& from, UINT64 offset, UINT64 bytes) {
            auto& copy = *block.copy.Get();
            transition(list, copy, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            list.CopyBufferRegion(&copy, 0, block.upload.Get(), block.place, block.stride);
            list.CopyBufferRegion(&copy, at, from.source.resource.Get(), from.source.offset + offset, bytes);
            transition(list, copy, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        }
        void zero(const Image&) {} // The memory of a new resource holds zeros.
        void zero(const Buffer&) {}
        void begin(const char* label) {
            pass.emplace(list, label);
            bound = {};
        }
        void part(const char* name) { named.next(name); }
        void order(std::span<const rhi::Change<EffectContext>> changes) {
            for (const auto& change : changes) {
                auto& resource = *(change.image    ? change.image->resource
                                   : change.buffer ? change.buffer->resource
                                                   : change.lent->source.resource).Get();
                // Every buffer is back in the common state when its list ends.
                const bool common = change.buffer && (change.from == rhi::State::none ||
                                                      (change.from == rhi::State::read && change.to == rhi::State::read));
                const auto state = [&](rhi::State at) {
                    return !change.buffer || (at != rhi::State::read && at != rhi::State::arguments) ? native(at)
                           : at == rhi::State::read                                                  ? change.buffer->rest
                                                                                                     : change.buffer->gives;
                };
                const auto from = common ? D3D12_RESOURCE_STATE_COMMON : state(change.from), to = state(change.to);
                if (change.level == rhi::everyLevel || from == to)
                    move(resource, from, to);
                else
                    move(*change.image, change.level, from, to);
            }
            flush();
        }
        void load(EffectContext& gpu, const Buffer& to, std::span<const rhi::Piece<EffectContext>> pieces) {
            auto& target = *to.resource.Get();
            const auto bytes = rhi::gathered(pieces);
            auto* const memory = bytes ? gpu.stage(bytes) : nullptr;
            std::optional<Mapping> mapped;
            if (memory)
                mapped.emplace(*memory);
            move(target, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST); // Its first use in this list. See order().
            flush();
            // Each copy is over before the next one begins, as long as the state stays the same.
            rhi::gather(pieces, [&](UINT64 at, const auto& piece) { piece.put({mapped->data() + at, std::size_t(piece.length())}); },
                        [&](const auto& piece, UINT64 at, bool) {
                            list.CopyBufferRegion(&target, piece.at, piece.from ? piece.from->resource.Get() : memory,
                                                  piece.from ? piece.from->offset : at, piece.length());
                        });
            move(target, D3D12_RESOURCE_STATE_COPY_DEST, to.rest);
            flush();
        }
        void load(EffectContext& gpu, const Image& to, std::span<const rhi::Stroke> strokes) {
            const auto bytes = rhi::gathered(strokes);
            if (!bytes)
                return;
            auto* const memory = gpu.stage(bytes);
            const Mapping mapped(*memory);
            const D3D12_TEXTURE_COPY_LOCATION out{to.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
            move(to, 0, READABLE, D3D12_RESOURCE_STATE_COPY_DEST);
            flush();
            // As above, a copy is over before the next one begins.
            rhi::gather(strokes, {mapped.data(), std::size_t(bytes)}, [&](const rhi::Stroke& stroke, UINT64 at, bool) {
                const auto& [left, top, width, height] = stroke.where;
                D3D12_TEXTURE_COPY_LOCATION in{memory, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
                in.PlacedFootprint = {at, {to.resource->GetDesc().Format, width, height, 1, UINT(rhi::Copy::row(width, stroke.texel))}};
                list.CopyTextureRegion(&out, left, top, 0, &in, nullptr);
            });
            move(to, 0, D3D12_RESOURCE_STATE_COPY_DEST, READABLE);
            flush();
        }
        void copy(const Image& from, const Image& to, const rhi::Copy& box) {
            constexpr auto source = D3D12_RESOURCE_STATE_COPY_SOURCE, target = D3D12_RESOURCE_STATE_COPY_DEST;
            move(from, 0, READABLE, source);
            move(to, box.level, READABLE, target);
            flush();
            // Each layer is a picture of its own here, and the slices of a volume are one.
            const bool layers = from.layers > 1 || to.layers > 1;
            for (UINT i = 0; i < (layers ? box.depth : 1); ++i) {
                const UINT first = box.from.z + i, into = box.to.z + i;
                const D3D12_TEXTURE_COPY_LOCATION in{from.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = from.layers > 1 ? first * from.levels : 0}};
                const D3D12_TEXTURE_COPY_LOCATION out{to.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX,
                                                      {.SubresourceIndex = box.level + (to.layers > 1 ? into * to.levels : 0)}};
                const UINT front = from.layers > 1 ? 0 : first;
                const D3D12_BOX texels{box.from.x, box.from.y, front, box.from.x + box.size.width, box.from.y + box.size.height, front + (layers ? 1 : box.depth)};
                list.CopyTextureRegion(&out, box.to.x, box.to.y, to.layers > 1 ? 0 : into, &in, &texels);
            }
            move(from, 0, source, READABLE);
            move(to, box.level, target, READABLE);
            flush();
        }
        void copy(const Source& from, const Image& to, const rhi::Copy& box) {
            move(to, box.level, READABLE, D3D12_RESOURCE_STATE_COPY_DEST);
            flush();
            D3D12_TEXTURE_COPY_LOCATION in{from.resource.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
            in.PlacedFootprint = {from.offset, {to.resource->GetDesc().Format, box.size.width, box.size.height, box.depth, UINT(rhi::Copy::row(box.size.width, box.texel))}};
            const D3D12_TEXTURE_COPY_LOCATION out{to.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {.SubresourceIndex = box.level}};
            list.CopyTextureRegion(&out, box.to.x, box.to.y, box.to.z, &in, nullptr);
            move(to, box.level, D3D12_RESOURCE_STATE_COPY_DEST, READABLE);
            flush();
        }
        void copy(const Source& from, const Buffer& to, UINT64 bytes) {
            if (!to.back) { // Its first use in this list. See order().
                move(*to.resource.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
                flush();
            }
            list.CopyBufferRegion(to.resource.Get(), 0, from.resource.Get(), from.offset, bytes);
            if (to.back) {
                to.back->state = Return::recorded;
                return;
            }
            move(*to.resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, to.rest);
            flush();
        }
        void copy(const Source& from, const Lent& to, std::span<const rhi::CopyRegion> regions) {
            for (const auto& region : regions)
                list.CopyBufferRegion(to.source.resource.Get(), to.source.offset + region.destination, from.resource.Get(),
                                      from.offset + region.source, region.bytes);
        }
        void copy(const Source& from, const Buffer& to, std::span<const rhi::CopyRegion> regions) {
            for (const auto& region : regions)
                list.CopyBufferRegion(to.resource.Get(), region.destination, from.resource.Get(), from.offset + region.source, region.bytes);
            if (to.back)
                to.back->state = Return::recorded;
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
            bound.bind<false>(list, heap, kernel, tables, index);
            list.Dispatch(groups.x, groups.y, groups.z);
        }
        void dispatch(const Kernel& kernel, const Tables& tables, UINT index, const Source& counts, UINT64 offset) {
            bound.bind<false>(list, heap, kernel, tables, index);
            list.ExecuteIndirect(effects.counted.Get(), 1, counts.resource.Get(), counts.offset + offset, nullptr, 0);
        }
        void draw(const Kernel& kernel, const Tables& tables, UINT index, const Target& target, const rhi::Area& area) {
            open(target, area, kernel.clears);
            draw(kernel, tables, index, rhi::Vertices{}, area);
            close(target);
        }
        void open(const Target& target, rhi::Extent size) { open(target, {0, 0, size.width, size.height}, target.own); }
        void draw(const Kernel& kernel, const Tables& tables, UINT index, rhi::Vertices vertices, const rhi::Area& part) {
            cut(part);
            bound.bind<true>(list, heap, kernel, tables, index, vertices.first);
            if (kernel.strip)
                list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            list.DrawInstanced(vertices.each, vertices.many, 0, 0);
            if (kernel.strip) // The scene relies on it.
                list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        }
        void close(const Target& target) {
            if (!target.own)
                return;
            move(*target.own, D3D12_RESOURCE_STATE_RENDER_TARGET, READABLE, target.level);
            if (target.other)
                move(*target.other, D3D12_RESOURCE_STATE_RENDER_TARGET, READABLE);
            flush();
        }
        Marks mark(const Image& image, rhi::Extent size) {
            auto& resource = *image.resource.Get();
            move(resource, READABLE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            flush();
            const auto view = effects.marks.cpu(0);
            D3D12_DEPTH_STENCIL_VIEW_DESC desc{};
            const bool alone = image.read != DXGI_FORMAT_UNKNOWN; // Without a stencil.
            desc.Format = alone ? DEPTH_FORMAT : MARKS;
            desc.ViewDimension = resource.GetDesc().SampleDesc.Count > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
            effects.context.gpu->CreateDepthStencilView(&resource, &desc, view);
            list.OMSetRenderTargets(0, nullptr, FALSE, &view);
            const D3D12_RECT used{0, 0, LONG(size.width), LONG(size.height)};
            list.ClearDepthStencilView(view, alone ? D3D12_CLEAR_FLAG_DEPTH : D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 0, 0, 1, &used);
            frame({0, 0, size.width, size.height});
            cut({0, 0, size.width, size.height});
            return {list};
        }
        void marked(const Image& image) {
            move(*image.resource.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, READABLE);
            flush();
            bound = {}; // The scene bound its own.
        }
        void end() {
            named.end();
            pass.reset();
        }

      private:
        void open(const Target& target, const rhi::Area& area, bool clears) {
            std::array views{target.view, target.second};
            if (target.own) {
                move(*target.own, READABLE, D3D12_RESOURCE_STATE_RENDER_TARGET, target.level);
                if (target.other)
                    move(*target.other, READABLE, D3D12_RESOURCE_STATE_RENDER_TARGET);
                flush();
                views[0] = effects.colour.cpu(0); // The list copies the view when it records it.
                D3D12_RENDER_TARGET_VIEW_DESC one{.Format = target.own->GetDesc().Format, .ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D};
                one.Texture2D.MipSlice = target.level;
                effects.context.gpu->CreateRenderTargetView(target.own, &one, views[0]);
                if (target.other)
                    effects.context.gpu->CreateRenderTargetView(target.other, nullptr, views[1] = effects.colour.cpu(1));
            }
            constexpr glm::vec4 zeros{};
            if (const glm::vec4 start{0, 0, 0, target.alpha}; clears || target.background)
                list.ClearRenderTargetView(views[0], &(target.background ? target.background : &start)->x, 0, nullptr);
            if (clears && target.other)
                list.ClearRenderTargetView(views[1], &zeros.x, 0, nullptr);
            frame(area);
            list.OMSetRenderTargets(views[1].ptr ? 2 : 1, views.data(), FALSE, nullptr);
            list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        }
        void frame(const rhi::Area& area) {
            const D3D12_VIEWPORT port{float(area.left), float(area.top), float(area.width), float(area.height), 0, 1};
            list.RSSetViewports(1, &port);
            inside = {};
        }
        void cut(const rhi::Area& area) {
            if (std::exchange(inside, area) == area)
                return;
            const D3D12_RECT part{LONG(area.left), LONG(area.top), LONG(area.left + area.width), LONG(area.top + area.height)};
            list.RSSetScissorRects(1, &part);
        }
        void move(const Image& image, UINT level, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
            for (UINT layer = 0; layer < image.layers; ++layer)
                move(*image.resource.Get(), from, to, level + layer * image.levels);
        }
        // Only a resource that programs write stays in its state here. It orders their writes.
        void move(ID3D12Resource& resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to,
                  UINT part = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES) {
            if (from == to && to != D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
                return;
            // Nothing runs between two barriers of one call, so what goes on at once is one of them.
            if (auto* const last = count ? &pending[count - 1] : nullptr; last && last->Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
                    last->Transition.pResource == &resource && last->Transition.Subresource == part && last->Transition.StateAfter == from) {
                last->Transition.StateAfter = to;
                return;
            }
            if (count == pending.size())
                flush();
            auto& barrier = pending[count++] = {};
            if (from == to) {
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                barrier.UAV.pResource = &resource;
            } else
                barrier.Transition = {&resource, part, from, to};
        }
        void flush() {
            if (count)
                list.ResourceBarrier(std::exchange(count, 0), pending.data());
        }
        List& list;
        const EffectContext& effects;
        const Heap& heap;
        std::array<D3D12_RESOURCE_BARRIER, 8> pending;
        UINT count = 0;
        rhi::Area inside{}; // What the scissors leave, since the viewport.
        std::optional<TimedPass> pass;
        MarkedPart named{list};
        Bound bound;
    };

    EffectContext(Context& owner, std::filesystem::path shaders)
        : context(owner), directory(std::move(shaders)), heap(std::make_shared<Heap>()) {
        colour.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2);
        marks.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1);
        counted = indirect(*context.gpu.Get(), D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH, sizeof(D3D12_DISPATCH_ARGUMENTS));
    }

    // Asks whether a submission is over. It stands before its first use, which newer compilers want of a type that they deduce.
    [[nodiscard]] auto finished() const {
        return [this](UINT64 serial) { return context.finished(serial); };
    }
    // Before the first effect of a frame, with the frame whose submission has completed.
    void begin(unsigned flight) {
        current = flight;
        staging.begin(context.latest(), finished()), retired.begin(context.latest());
        collect();
        returning([](Return& back) { back.state = Return::free; }); // Its frame was abandoned.
    }
    // When the list of the frame opens.
    void open() { retired.open(); }
    // After the frame was sent.
    void submitted(UINT64 serial) {
        staging.submitted(serial), retired.submitted(serial);
        returning([&](Return& back) { back = {Return::sent, current, serial}; });
    }
    [[nodiscard]] unsigned flight() const { return current; }
    // For whoever else draws on the same list.
    [[nodiscard]] Taken& taken() const { return heap->taken; }

    [[nodiscard]] Kernel kernel(const rhi::KernelDesc& desc) {
        auto made = layout(desc);
        if (desc.later && desc.apart) {
            apart(made, desc.file, [root = made.root, file = directory / (std::string(desc.file) + ".dxil")](ID3D12Device& device, Pipeline& to) {
                const Shader code(file);
                D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
                compute.pRootSignature = root.Get();
                compute.CS = code.code();
                return device.CreateComputePipelineState(&compute, IID_PPV_ARGS(&to));
            });
            return made;
        }
        const Shader code(directory / (std::string(desc.file) + ".dxil"));
        return kernel(std::move(made), desc, code.code());
    }
    // One that a host has in memory.
    [[nodiscard]] Kernel kernel(const rhi::KernelDesc& desc, std::span<const std::byte> code) {
        return kernel(layout(desc), desc, {code.data(), code.size()});
    }
    // The driver compiles the others while it makes them, and throws when it cannot.
    [[nodiscard]] static rhi::Compiled state(const Kernel& kernel) {
        using enum rhi::Compiled;
        return !kernel.apart ? ready : !kernel.apart->done ? coming : kernel.apart->fault.empty() ? ready : refused;
    }
    [[nodiscard]] static std::string fault(const Kernel& kernel) { return state(kernel) == rhi::Compiled::refused ? kernel.apart->fault : ""; }
    [[nodiscard]] Kernel screen(const rhi::ScreenDesc& desc) {
        if (desc.target == rhi::Format::none)
            throw std::invalid_argument("A Direct3D 12 program draws into its first target");
        auto made = layout(desc);
        const Shader vs(directory / (std::string(desc.vertex) + ".dxil")), ps(directory / (std::string(desc.pixel) + ".dxil"));
        auto drawn = graphics(made.root.Get(), vs, ps.code(), true, true);
        drawn.NumRenderTargets = desc.second == rhi::Format::none ? 1 : 2;
        drawn.RTVFormats[0] = native(desc.target);
        if (desc.second != rhi::Format::none)
            drawn.RTVFormats[1] = native(desc.second);
        if (desc.blend != rhi::Blend::none) {
            const bool layer = desc.blend == rhi::Blend::layer, most = desc.blend == rhi::Blend::most, light = desc.blend == rhi::Blend::light;
            auto& over = drawn.BlendState.RenderTarget[0];
            over.BlendEnable = !light;
            over.SrcBlend = desc.blend == rhi::Blend::over ? D3D12_BLEND_SRC_ALPHA : D3D12_BLEND_ONE;
            over.DestBlend = over.DestBlendAlpha = most ? D3D12_BLEND_ONE : D3D12_BLEND_INV_SRC_ALPHA;
            over.BlendOp = over.BlendOpAlpha = most ? D3D12_BLEND_OP_MAX : D3D12_BLEND_OP_ADD;
            if (layer || light)
                over.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            if (desc.blend == rhi::Blend::through) {
                over.DestBlend = over.DestBlendAlpha = D3D12_BLEND_SRC_ALPHA;
                over.SrcBlendAlpha = D3D12_BLEND_ZERO;
                drawn.BlendState.IndependentBlendEnable = TRUE;
                auto& sum = drawn.BlendState.RenderTarget[1] = over;
                sum.DestBlend = sum.SrcBlendAlpha = sum.DestBlendAlpha = D3D12_BLEND_ONE;
            }
        }
        drawn.SampleDesc.Count = desc.samples;
        drawn.RasterizerState.MultisampleEnable = desc.samples > 1;
        made.program = build(context, drawn);
        made.clears = desc.clears, made.strip = desc.strip, made.from = desc.from;
        return made;
    }
    // What an image or a buffer will be, for an adapter that asks for its size before it makes it.
    [[nodiscard]] static D3D12_RESOURCE_DESC described(const rhi::ImageDesc& desc) {
        const bool marks = desc.format == rhi::Format::depthStencil, alone = desc.format == rhi::Format::depth;
        auto shape = imageDesc(desc.size.width, desc.size.height, marks ? DXGI_FORMAT_R24G8_TYPELESS : alone ? DXGI_FORMAT_R32_TYPELESS : native(desc.format),
                               marks || alone ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL
                               : desc.drawn  ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET
                               : desc.either ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS
                               : desc.stored ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS
                                             : D3D12_RESOURCE_FLAG_NONE,
                               UINT16(desc.levels), UINT16(desc.depth));
        shape.SampleDesc.Count = desc.samples;
        if (desc.shape == rhi::Shape::volume)
            shape.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        return shape;
    }
    [[nodiscard]] static D3D12_RESOURCE_DESC described(const rhi::BufferDesc& desc) {
        return bufferDesc(desc.bytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    }
    [[nodiscard]] Image image(const rhi::ImageDesc& desc) { return image(desc, &Context::create); }
    [[nodiscard]] Image picture(const rhi::ImageDesc& desc, std::span<const std::span<const std::byte>> texels) {
        return {uploadLevels(context, desc.size.width, desc.size.height, desc.levels, desc.depth, native(desc.format), texels, desc.label),
                desc.levels, desc.depth};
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
    [[nodiscard]] Kernel cover(const SceneLayout& scene, const rhi::CoverDesc& desc) {
        auto made = layout(rhi::KernelDesc{desc.vertex, desc.vertexEntry, desc.label, desc.slots}, true);
        const auto file = [&](const char* name) { return directory / (std::string(name) + ".dxil"); };
        const auto describe = [root = made.root, vertex = file(desc.vertex), pixel = file(desc.pixel), samples = scene.samples,
                               reversed = scene.reversed, where = desc.where, blend = desc.blend, moves = desc.moves](auto&& make) {
            const Shader vs(vertex), ps(pixel);
            auto drawn = graphics(root.Get(), vs, ps.code(), true, true);
            drawn.NumRenderTargets = 2;
            drawn.RTVFormats[0] = drawn.RTVFormats[1] = HDR_FORMAT;
            if (blend != rhi::Blend::none) { // Light on top. What is there counts whole or by the alpha of the program.
                drawn.BlendState.IndependentBlendEnable = TRUE;
                auto& over = drawn.BlendState.RenderTarget[0];
                over.BlendEnable = TRUE;
                over.SrcBlend = over.DestBlendAlpha = D3D12_BLEND_ONE;
                over.DestBlend = blend == rhi::Blend::add ? D3D12_BLEND_ONE : D3D12_BLEND_SRC_ALPHA;
                over.SrcBlendAlpha = D3D12_BLEND_ZERO;
                over.BlendOp = over.BlendOpAlpha = D3D12_BLEND_OP_ADD;
                if (!moves)
                    drawn.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
            }
            drawn.DepthStencilState.DepthEnable = TRUE;
            drawn.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            drawn.DepthStencilState.DepthFunc = where == rhi::Where::empty     ? D3D12_COMPARISON_FUNC_EQUAL
                                                : where == rhi::Where::covered ? D3D12_COMPARISON_FUNC_NOT_EQUAL
                                                : reversed                     ? D3D12_COMPARISON_FUNC_GREATER_EQUAL
                                                                               : D3D12_COMPARISON_FUNC_LESS_EQUAL;
            drawn.DSVFormat = DEPTH_FORMAT;
            drawn.SampleDesc.Count = samples;
            drawn.RasterizerState.MultisampleEnable = samples > 1;
            return make(drawn);
        };
        if (desc.later && desc.apart)
            apart(made, desc.pixel, [describe](ID3D12Device& device, Pipeline& to) {
                return describe([&](const auto& drawn) { return device.CreateGraphicsPipelineState(&drawn, IID_PPV_ARGS(&to)); });
            });
        else
            made.program = describe([&](const auto& drawn) { return build(context, drawn); });
        return made;
    }
    // Puts a picture where a heap of the scene has the maps of a material: three and six for its lobes.
    static constexpr UINT MAPS = 9;
    void show(const Image& image, const Descriptors& scene, UINT first) const {
        for (UINT i = 0; i < MAPS; ++i)
            context.gpu->CreateShaderResourceView(image.resource.Get(), nullptr, scene.cpu(first + i));
    }
    // Puts what a source reads into a heap of the caller. A source of nothing reads zeros.
    void show(const Source& source, D3D12_CPU_DESCRIPTOR_HANDLE at, rhi::Shape shape = rhi::Shape::flat) const {
        if (source.resource)
            return read(*source.resource.Get(), source.format, shape, source.level, at);
        D3D12_SHADER_RESOURCE_VIEW_DESC none{HDR_FORMAT, D3D12_SRV_DIMENSION_TEXTURE2D, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, {}};
        none.Texture2D.MipLevels = 1;
        context.gpu->CreateShaderResourceView(nullptr, &none, at);
    }
    [[nodiscard]] Buffer buffer(const rhi::BufferDesc& desc) {
        if (auto made = request(desc); made.state() == rhi::Fit::yes)
            return std::move(made.buffer);
        const auto of = kind(desc); // Once more, to say what found no memory.
        return {context.buffer(of.bytes, of.state, of.heap, wide(desc.label), of.flags), of.stride, back(desc), of.rest, of.gives};
    }
    [[nodiscard]] Request request(const rhi::BufferDesc& desc) {
        const auto of = kind(desc);
        const auto make = [&] { return context.tryBuffer(of.bytes, of.state, of.heap, wide(desc.label), of.flags); };
        auto made = make();
        if (!made && retired.size()) { // Those still take memory.
            idle();
            collect();
            made = make();
        }
        return {{std::move(made), of.stride, back(desc), of.rest, of.gives}};
    }
    [[nodiscard]] Set request(std::span<const rhi::ImageDesc> images, std::span<const rhi::BufferDesc> buffers) {
        auto made = all(images, buffers);
        if (made.state() == rhi::Fit::no && retired.size()) { // As above.
            idle();
            collect();
            made = all(images, buffers);
        }
        return made;
    }
    [[nodiscard]] static bool free(const Buffer& buffer) { return buffer.back->state == Return::free; }
    // Not before the frame comes round again, so that every run is the same.
    [[nodiscard]] bool take(Buffer& buffer, std::span<std::byte> to, bool soon = false) {
        auto& [state, flight, serial] = *buffer.back;
        if (state != Return::sent || (flight != current && !soon) || !context.finished(serial))
            return false;
        const Mapping mapped(*buffer.resource.Get(), {0, to.size()});
        std::memcpy(to.data(), mapped.data(), to.size());
        state = Return::free;
        return true;
    }
    void write(Buffer& buffer, UINT64 at, std::span<const std::byte> bytes) {
        if (at + bytes.size() > buffer.stride)
            throw std::invalid_argument("The processor writes past its buffer");
        const Mapping mapped(*buffer.resource.Get());
        std::memcpy(mapped.data() + current * buffer.stride + at, bytes.data(), bytes.size());
    }
    void load(Buffer& to, std::span<const rhi::Piece<EffectContext>> pieces, const char* label) {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<List> list;
        Resource memory;
        UINT64 size = 0;
        rhi::turns(pieces, rhi::loadedAtOnce - context.reach(D3D12_HEAP_TYPE_UPLOAD), [&](auto some, UINT64 bytes) {
            if (size < bytes) {
                memory.Reset(); // The turn before is over.
                memory = context.tryBuffer(size = bytes, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, wide(label));
                if (!memory)
                    rhi::refuseLoad(label, bytes);
            }
            if (list) {
                check(allocator->Reset(), "Reset the allocator of a load");
                check(list->Reset(allocator.Get(), nullptr), "Reset the commands of a load");
            } else {
                allocator = context.allocator();
                list = context.commandList(*allocator.Get());
            }
            {
                const Mapping mapped(*memory.Get());
                rhi::gather(some, [&](UINT64 at, const auto& piece) { piece.put({mapped.data() + at, std::size_t(piece.length())}); },
                            [&](const auto& piece, UINT64 at, bool) { list->CopyBufferRegion(to.resource.Get(), piece.at, memory.Get(), at, piece.length()); });
            }
            context.wait(context.submit(*list.Get())); // Between two submissions the buffer is in the common state.
        });
        context.diagnostics();
    }
    void retire(Buffer&& old) { retire(std::move(old.resource)); }
    void retire(Image&& old) { retire(std::move(old.resource)); }
    void retire(Block&& old) {
        retire(std::move(old.upload));
        retire(std::move(old.copy));
    }
    [[nodiscard]] Block block(const rhi::BufferDesc& desc) {
        Block made{.stride = (desc.bytes + 511) & ~UINT64(511)}; // Rows of texels start at such a step.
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
            block.copy = context.buffer(block.stride + CONSTANT_REACH, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Patched constants of an effect");
        return {block.copy};
    }
    [[nodiscard]] static Source part(Source whole, UINT64 at, UINT64) {
        whole.offset += at;
        return whole;
    }
    [[nodiscard]] Source source(const Image& image) const { return {image.resource, image.read}; }
    [[nodiscard]] Source source(const Image& image, UINT level) const { return {image.resource, DXGI_FORMAT_UNKNOWN, 0, level}; }
    [[nodiscard]] Source source(const Buffer& buffer) const { return {buffer.resource, DXGI_FORMAT_UNKNOWN, current * buffer.stride}; }
    [[nodiscard]] Source source(const Image& image, rhi::Plane plane) const {
        return {image.resource, plane == rhi::Plane::stencil ? DXGI_FORMAT_X24_TYPELESS_G8_UINT : DXGI_FORMAT_R24_UNORM_X8_TYPELESS};
    }
    [[nodiscard]] Target target(const Image& image, UINT level = 0) const { return target(image, level, Target()); }
    [[nodiscard]] Target target(const Image& image, UINT level, const Target& second) const {
        return {.own = image.resource.Get(), .second = second.view, .level = level, .alpha = image.alpha};
    }
    [[nodiscard]] Target target(const Image& image, const Image& other) const {
        return {.own = image.resource.Get(), .other = other.resource.Get(), .alpha = image.alpha};
    }
    [[nodiscard]] static constexpr unsigned texelBytes(rhi::Format format, unsigned) { return rhi::texelBytes(format); }
    [[nodiscard]] Tables tables(const rhi::TableBudget& budget) {
        Tables made;
        made.width = rhi::places(budget.slots);
        for (const auto& slot : budget.slots)
            made.roots += addressed(slot);
        made.words = budget.constantBytes / 4;
        made.constants.resize(std::size_t(budget.tables) * made.words);
        made.addresses.resize(std::size_t(budget.tables) * made.roots);
        made.count = budget.tables;
        if (made.width) {
            if (!heap->views.get())
                heap->views.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, CAPACITY);
            made.first = heap->take(budget.tables * made.width);
        }
        made.heap = heap;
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
                write(resource, slot.shape, source->level, heap->views.cpu(view++));
            else
                read(resource, source->format, slot.shape, source->level, heap->views.cpu(view++));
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
    [[nodiscard]] Kernel kernel(Kernel made, const rhi::KernelDesc& desc, D3D12_SHADER_BYTECODE code) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature = made.root.Get();
        compute.CS = code;
        made.program = build(context, compute, "Create " + std::string(desc.label));
        return made;
    }
    // Zeroed, because Recorder::zero leaves that to the creation.
    [[nodiscard]] Image image(const rhi::ImageDesc& desc, decltype(&Context::create) make) {
        const bool alone = desc.format == rhi::Format::depth;
        D3D12_CLEAR_VALUE clear{.Format = alone ? DEPTH_FORMAT : desc.format == rhi::Format::depthStencil ? MARKS : native(desc.format)};
        if (!rhi::deep(desc.format))
            clear.Color[3] = desc.alpha;
        return {(context.*make)(described(desc), READABLE, D3D12_HEAP_TYPE_DEFAULT, wide(desc.label), rhi::deep(desc.format) || desc.drawn || desc.either ? &clear : nullptr, NewMemory::zeroed),
                desc.levels, desc.shape == rhi::Shape::volume ? 1 : desc.depth, alone ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_UNKNOWN, desc.alpha};
    }
    // Or nothing.
    [[nodiscard]] Set all(std::span<const rhi::ImageDesc> images, std::span<const rhi::BufferDesc> buffers) {
        // They leave the rest of the frame its memory. Past its budget a card moves textures over the bus each frame.
        std::vector<D3D12_RESOURCE_DESC> needed;
        for (const auto& desc : images)
            needed.push_back(described(desc));
        for (const auto& desc : buffers)
            if (const auto of = kind(desc); of.heap == D3D12_HEAP_TYPE_DEFAULT)
                needed.push_back(bufferDesc(of.bytes, of.flags));
        DXGI_QUERY_VIDEO_MEMORY_INFO memory{};
        if (!needed.empty() && SUCCEEDED(context.adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memory)) && memory.Budget &&
            memory.CurrentUsage + context.gpu->GetResourceAllocationInfo(0, UINT(needed.size()), needed.data()).SizeInBytes > memory.Budget)
            return {};
        Set made;
        for (const auto& desc : images)
            if (made.images.push_back(image(desc, &Context::tryCreate)); !made.images.back().resource)
                return {.refused = desc.label};
        for (const auto& desc : buffers) {
            const auto of = kind(desc);
            made.buffers.push_back({context.tryBuffer(of.bytes, of.state, of.heap, wide(desc.label), of.flags), of.stride, back(desc), of.rest, of.gives});
            if (!made.buffers.back().resource)
                return {.refused = desc.label};
        }
        return made;
    }
    void retire(Resource&& old) {
        if (old)
            retired.retire(std::move(old), context.latest());
    }
    [[nodiscard]] std::shared_ptr<Return> back(const rhi::BufferDesc& desc) {
        return desc.returned ? returns.emplace_back(std::make_shared<Return>()) : nullptr;
    }
    // The copies that this frame recorded.
    void returning(auto&& visit) {
        std::erase_if(returns, [](const auto& back) { return back.use_count() == 1; });
        for (const auto& back : returns)
            if (back->state == Return::recorded)
                visit(*back);
    }
    std::vector<std::shared_ptr<Return>> returns;
    struct Kind {
        UINT64 bytes, stride;
        D3D12_RESOURCE_STATES state;
        D3D12_HEAP_TYPE heap;
        D3D12_RESOURCE_FLAGS flags;
        D3D12_RESOURCE_STATES rest = RESTS, gives = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
    };
    [[nodiscard]] static Kind kind(const rhi::BufferDesc& desc) {
        const UINT64 stride = (desc.bytes + 255) & ~UINT64(255);
        if (desc.written)
            return {flights * stride, stride, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE};
        if (desc.returned)
            return {desc.bytes, 0, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE};
        return {desc.bytes + (desc.constants ? CONSTANT_REACH : 0), 0, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, desc.numbers || desc.constants ? RESTS | D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER : RESTS,
                desc.indices ? D3D12_RESOURCE_STATE_INDEX_BUFFER : D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT};
    }
    rhi::Staging<Resource> staging; // Where the processor puts what a frame copies.
    [[nodiscard]] ID3D12Resource* stage(UINT64 bytes) {
        return staging.take(bytes, finished(), [&](UINT64 room) {
            return context.buffer(room, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"What a frame loads");
        }).Get();
    }
    // One thread makes these programs. The device serves all.
    void apart(Kernel& kernel, const char* name, auto make) {
        kernel.apart = std::make_shared<Kernel::Apart>();
        compiler.add([to = kernel.apart, device = context.gpu, name = std::string(name), make = std::move(make)] {
            try {
                HRESULT result = device->GetDeviceRemovedReason(); // A lost device ends the rest at once.
                if (SUCCEEDED(result))
                    result = make(*device.Get(), to->made);
                if (FAILED(result))
                    to->fault = std::format("{}: 0x{:08X}", name, unsigned(result));
            } catch (const std::exception& error) {
                to->fault = error.what();
            }
            to->done = true;
        });
    }
    void collect() { retired.free(finished()); }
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
    // The view that an image has by itself fits all but a single layer, which would become a flat image.
    void write(ID3D12Resource& image, rhi::Shape shape, UINT level, D3D12_CPU_DESCRIPTOR_HANDLE at) const {
        if (level == rhi::everyLevel && shape != rhi::Shape::layers)
            return context.gpu->CreateUnorderedAccessView(&image, nullptr, nullptr, at);
        const UINT one = level == rhi::everyLevel ? 0 : level;
        D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
        view.Format = image.GetDesc().Format;
        if (shape == rhi::Shape::volume) {
            view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
            view.Texture3D = {one, 0, UINT(-1)};
        } else if (shape == rhi::Shape::layers) {
            view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
            view.Texture2DArray = {one, 0, UINT(-1), 0};
        } else {
            view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            view.Texture2D = {one, 0};
        }
        context.gpu->CreateUnorderedAccessView(&image, nullptr, &view, at);
    }
    void read(ID3D12Resource& image, DXGI_FORMAT format, rhi::Shape shape, UINT level, D3D12_CPU_DESCRIPTOR_HANDLE at) const {
        if (format == DXGI_FORMAT_UNKNOWN && level == rhi::everyLevel && (shape == rhi::Shape::flat || shape == rhi::Shape::volume))
            return context.gpu->CreateShaderResourceView(&image, nullptr, at);
        const UINT first = level == rhi::everyLevel ? 0 : level, levels = level == rhi::everyLevel ? UINT(-1) : 1;
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = format == DXGI_FORMAT_UNKNOWN ? image.GetDesc().Format : format;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (image.GetDesc().SampleDesc.Count > 1) {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
        } else if (shape == rhi::Shape::cube) {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
            view.TextureCube = {first, levels, 0};
        } else if (shape == rhi::Shape::layers) {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            view.Texture2DArray = {first, levels, 0, UINT(-1), 0, 0};
        } else if (shape == rhi::Shape::volume) {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
            view.Texture3D = {first, levels, 0};
        } else {
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D = {first, levels, UINT(format == DXGI_FORMAT_X24_TYPELESS_G8_UINT), 0};
        }
        context.gpu->CreateShaderResourceView(&image, &view, at);
    }
    [[nodiscard]] static D3D12_RESOURCE_STATES native(rhi::State state) {
        return state == rhi::State::write       ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS
               : state == rhi::State::arguments ? D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT
               : state == rhi::State::both      ? D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
               : state == rhi::State::filled    ? D3D12_RESOURCE_STATE_COPY_DEST
                                                : READABLE;
    }
    [[nodiscard]] static DXGI_FORMAT native(rhi::Format format) {
        switch (format) {
        case rhi::Format::rgba16f: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case rhi::Format::rg16f:
        case rhi::Format::rg16fStored: return DXGI_FORMAT_R16G16_FLOAT;
        case rhi::Format::rgb9e5: return DXGI_FORMAT_R9G9B9E5_SHAREDEXP;
        case rhi::Format::r8: return DXGI_FORMAT_R8_UNORM;
        case rhi::Format::r16f: return DXGI_FORMAT_R16_FLOAT;
        case rhi::Format::rg8: return DXGI_FORMAT_R8G8_UNORM;
        case rhi::Format::rgba8: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case rhi::Format::r32f: return DXGI_FORMAT_R32_FLOAT;
        case rhi::Format::rg32f: return DXGI_FORMAT_R32G32_FLOAT;
        case rhi::Format::rg32u: return DXGI_FORMAT_R32G32_UINT;
        case rhi::Format::rgba32u: return DXGI_FORMAT_R32G32B32A32_UINT;
        case rhi::Format::rgba16u: return DXGI_FORMAT_R16G16B16A16_UINT;
        case rhi::Format::display: return OUTPUT_FORMAT;
        case rhi::Format::srgb8: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        case rhi::Format::bc7: return DXGI_FORMAT_BC7_UNORM;
        case rhi::Format::bc7srgb: return DXGI_FORMAT_BC7_UNORM_SRGB;
        case rhi::Format::astc4x4: // No card has these here.
        case rhi::Format::astc4x4srgb:
        case rhi::Format::etc2:
        case rhi::Format::etc2srgb:
        case rhi::Format::depthStencil:
        case rhi::Format::depth:
        case rhi::Format::none: break;
        }
        throw std::invalid_argument("Unknown image format of an effect");
    }
    struct Shape {
        std::vector<rhi::Slot> slots;
        UINT words;
        rhi::Edge edge;
        rhi::Filter filter;
        bool scene; // Draws in its pass, with its constants, the direction of its depth and its air behind the table.
        ComPtr<ID3D12RootSignature> root;
    };
    [[nodiscard]] Kernel layout(const auto& desc, bool scene = false) {
        Kernel made{.root = shape(desc, scene), .slots{desc.slots.begin(), desc.slots.end()}, .words = desc.constantBytes / 4};
        for (const auto& slot : desc.slots)
            made.views += viewed(slot.access), made.buffers += addressed(slot);
        return made;
    }
    ComPtr<ID3D12RootSignature> shape(const auto& desc, bool scene) {
        using enum rhi::BindingAccess;
        Shape next{.words = desc.constantBytes / 4, .edge = desc.edge, .filter = desc.filter, .scene = scene};
        for (const auto& slot : desc.slots) // Without what the programs alone depend on.
            next.slots.push_back({.number = 0, .access = slot.access, .place = slot.place, .space = slot.space, .compare = slot.compare, .block = slot.block, .repeats = slot.repeats, .across = slot.across, .filter = slot.filter});
        for (const auto& known : shapes)
            if (known.slots == next.slots && known.words == next.words && known.edge == next.edge && known.filter == next.filter && known.scene == scene)
                return known.root;
        // One range for each image, because a program may skip numbers.
        std::vector<D3D12_DESCRIPTOR_RANGE> views;
        std::vector<D3D12_ROOT_PARAMETER> buffers;
        std::vector<D3D12_STATIC_SAMPLER_DESC> samplers;
        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        const auto address = desc.edge == rhi::Edge::mirror ? D3D12_TEXTURE_ADDRESS_MODE_MIRROR : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        for (const auto& slot : next.slots) {
            const auto [access, place] = std::pair(slot.access, slot.place);
            if (viewed(access))
                views.push_back({access == store ? D3D12_DESCRIPTOR_RANGE_TYPE_UAV : D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, place, slot.space,
                                 UINT(views.size())});
            else if (addressed(slot))
                buffers.push_back(descriptor(slot));
            else if (access == rhi::BindingAccess::sampler)
                samplers.push_back(d3d12::sampler(slot, desc.filter, address));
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
        if (scene) {
            buffers.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0));
            constants.Constants = {1, 0, 1};
            buffers.push_back(constants);
            buffers.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 8));
            buffers.back().Descriptor.RegisterSpace = 1;
        }
        parameters.insert(parameters.end(), buffers.begin(), buffers.end());
        next.root = signature(*context.gpu.Get(), parameters, samplers);
        shapes.push_back(std::move(next));
        return shapes.back().root;
    }
    Context& context;
    std::filesystem::path directory;
    rhi::Worker compiler; // The device serves every thread, and Windows keeps what the driver compiles.
    std::shared_ptr<Heap> heap;
    // Two views and one, for the draws that a recorder begins. Each writes them again, for a list copies such a view when it
    // records it. It does not copy what programs read: a place in that heap stays as it is until the work is over.
    Descriptors colour, marks;
    ComPtr<ID3D12CommandSignature> counted; // One dispatch.
    std::vector<Shape> shapes;
    unsigned current = 0;
    rhi::Pending<Resource> retired;
};

} // namespace engine::gpu::d3d12
