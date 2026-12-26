#pragma once
// Runs the passes of a list on Direct3D 12: see ../sky-graph.hpp. Mirrors webgpu/sky-graph.hpp. Images rest readable
// between the passes and between lists. Buffers do so within a list, and each list finds them in the common state.
// Every command slot has descriptors and constants of its own, which are free again when it records its next frame.

#include "../sky-graph.hpp"
#include "pipeline.hpp"
#include "timing.hpp"
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace engine::gpu::d3d12 {

class SkyGraph {
  public:
    static constexpr auto READS = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    static constexpr auto SHARED = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_COPY_SOURCE; // Buffers.
    static constexpr UINT SRVS = 16, UAVS = 3, PER_PASS = SRVS + UAVS;

    // `given`: the first items, which give() sets. They are readable whenever a pass reads them.
    void create(Context& context, const std::filesystem::path& directory, std::span<const detail::SkyProgram> list, std::uint32_t given) {
        auto& gpu = *context.gpu.Get();
        programs = list;
        count = given;
        images.clear();
        bytes = 0;
        const D3D12_DESCRIPTOR_RANGE reads{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, SRVS, 0, 0, 0}, writes{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, UAVS, 0, 0, 0};
        const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 1),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 2), descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 3), table(reads), table(writes)};
        const std::array samplers{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP),
                                  sampler(1, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP)};
        root = signature(gpu, params, samplers);
        runs.clear();
        folder = directory;
        for (const auto& program : list) // A game that forgot to stage them hears it now, not with its first cloud.
            if (std::string name = std::string(program.name) + ".dxil"; !std::filesystem::exists(folder / name))
                throw std::runtime_error("Missing or invalid DXIL file: " + name);
    }
    ~SkyGraph() {
        if (stop)
            *stop = true; // The program that is being made ends, the rest is left.
    }
    using More = std::function<void(ID3D12Device&, const std::filesystem::path&)>;
    // Makes the programs in the background, the first time that something needs them. Whether they are there. `more` runs
    // on that thread too, for what else must be there with them. It throws what goes wrong.
    [[nodiscard]] bool want(Context& context, const More& more) {
        if (!runs.empty())
            return true;
        if (!stop) {
            stop = std::make_shared<std::atomic<bool>>(false);
            coming = std::async(std::launch::async, compile, context.gpu, root, folder, programs, stop, more);
        }
        if (!coming.valid() || coming.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return false;
        auto made = coming.get();
        context.diagnostics();
        why = std::move(made.why);
        if (why.empty())
            runs = std::move(made.runs);
        return !runs.empty();
    }
    // Why they will never be ready. Empty while there is hope.
    [[nodiscard]] const std::string& fault() const { return why; }
    [[nodiscard]] std::uint64_t memory() const { return bytes; }
    [[nodiscard]] ID3D12Resource& resource(std::uint32_t id) const { return *images.at(id).resource.Get(); }
    // `view`: how to read it, for depth.
    void give(std::uint32_t id, ID3D12Resource* texture, const D3D12_SHADER_RESOURCE_VIEW_DESC* view = nullptr) {
        if (images.size() <= id)
            images.resize(id + 1);
        images[id].lent = texture;
        images[id].view = view ? std::optional(*view) : std::nullopt;
    }

    // Makes and drops what the items say, and takes the constants. Before the first run() of a view. `more`: tables of
    // descriptors for the draws of the caller. `owner`: the command slot.
    void begin(Context& context, std::span<const detail::SkyItem> items, const detail::SkyList& list, UINT more, const void* owner) {
        now = &slots[owner];
        now->retired.clear();
        now->used = 0;
        images.resize(std::max(images.size(), items.size()));
        for (std::uint32_t i = count; i < items.size(); ++i) {
            auto& image = images[i];
            if (!image.made.same(items[i]))
                make(context, image, items[i]);
            else if (image.made.shape == detail::SkyShape::numbers)
                std::ranges::fill(image.states, D3D12_RESOURCE_STATE_COMMON);
        }
        const UINT tables = UINT(list.before.size() + list.after.size()) + more;
        if (tables > now->tables) {
            now->tables = std::max(16u, 2 * tables);
            now->heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, now->tables * PER_PASS);
        }
        if (list.constants.empty())
            return;
        if (!now->constants || now->constants->GetDesc().Width < list.constants.size() + CONSTANT_REACH)
            now->constants = context.buffer(std::max<UINT64>(4096, 2 * list.constants.size()) + CONSTANT_REACH, D3D12_RESOURCE_STATE_GENERIC_READ,
                                            D3D12_HEAP_TYPE_UPLOAD, L"Sky pass constants");
        const Mapping mapped(*now->constants.Get());
        std::memcpy(mapped.data(), list.constants.data(), list.constants.size());
    }
    // The caller binds its own heap and root signature again.
    void run(Context& context, List& list, std::span<const detail::SkyPass> passes, const char* label) {
        if (passes.empty())
            return;
        const TimedPass timed(list, label);
        MarkedPart part(list);
        auto& gpu = *context.gpu.Get();
        ID3D12DescriptorHeap* heaps[] = {now->heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(root.Get());
        const auto constants = now->constants->GetGPUVirtualAddress();
        for (UINT i = 0; i < 4; ++i) // A program does not read all of them. Each has an address nevertheless.
            list.SetComputeRootConstantBufferView(i, constants);
        std::uint32_t before = detail::SkyPass::COPY;
        for (const auto& pass : passes) {
            if (pass.program == detail::SkyPass::COPY) {
                auto &from = images[pass.uses[0].id], &to = images[pass.uses[1].id];
                enter(from, 0, D3D12_RESOURCE_STATE_COPY_SOURCE, false);
                enter(to, 0, D3D12_RESOURCE_STATE_COPY_DEST, false);
                flush(list);
                const D3D12_TEXTURE_COPY_LOCATION source{from.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}},
                    target{to.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
                const D3D12_BOX box{0, 0, 0, pass.groups.x, pass.groups.y, pass.groups.z};
                list.CopyTextureRegion(&target, pass.origin.x, pass.origin.y, pass.origin.z, &source, &box);
                before = pass.program;
                continue;
            }
            if (pass.program == detail::SkyPass::FILL) {
                auto& to = images[pass.uses[1].id];
                enter(to, 0, D3D12_RESOURCE_STATE_COPY_DEST, false);
                flush(list);
                D3D12_TEXTURE_COPY_LOCATION source{now->constants.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
                source.PlacedFootprint = {pass.uses[0].id, {format(to.made.format), to.made.size.x, to.made.size.y, 1, detail::SkyList::row(to.made.size.x, to.made.format)}};
                const D3D12_TEXTURE_COPY_LOCATION target{to.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
                list.CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
                before = pass.program;
                continue;
            }
            if (pass.program == detail::SkyPass::PLACE) {
                auto &from = images[pass.uses[0].id], &to = images[pass.uses[1].id];
                enter(from, 0, SHARED, false);
                enter(to, pass.uses[1].level, D3D12_RESOURCE_STATE_COPY_DEST, false);
                flush(list);
                D3D12_TEXTURE_COPY_LOCATION source{from.resource.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
                source.PlacedFootprint = {0, {format(to.made.format), pass.groups.x, pass.groups.y, pass.groups.z, detail::SkyList::row(pass.groups.x, to.made.format)}};
                D3D12_TEXTURE_COPY_LOCATION target{to.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
                target.SubresourceIndex = pass.uses[1].level;
                list.CopyTextureRegion(&target, pass.origin.x, pass.origin.y, pass.origin.z, &source, nullptr);
                before = pass.program;
                continue;
            }
            const auto& program = programs[pass.program];
            const UINT at = claim();
            empty(gpu, at);
            // Tiles that one program writes in turns never touch each other. Another program waits for them.
            const bool same = pass.program == before;
            before = pass.program;
            if (!same)
                part.next(program.name);
            detail::skyUses(program, pass, [&](const detail::SkyBinding& bind, const detail::SkyUse& use) {
                if (bind.kind == detail::SkyBind::constants) {
                    list.SetComputeRootConstantBufferView(bind.slot, constants + use.id);
                    return;
                }
                auto& image = images[use.id];
                if (bind.kind == detail::SkyBind::writes) {
                    enter(image, use.level, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, !same);
                    writeView(gpu, image, bind, use.level, now->heap.cpu(at + SRVS + bind.slot));
                } else {
                    if (!image.lent)
                        enter(image, use.level, image.made.shape == detail::SkyShape::numbers ? SHARED : READS, false);
                    readView(gpu, image, bind, use.level, now->heap.cpu(at + bind.slot));
                }
            });
            flush(list);
            list.SetComputeRootDescriptorTable(4, now->heap.gpu(at));
            list.SetComputeRootDescriptorTable(5, now->heap.gpu(at + SRVS));
            list.SetPipelineState(runs[pass.program].Get());
            list.Dispatch(pass.groups.x, pass.groups.y, pass.groups.z);
        }
        for (std::uint32_t i = count; i < images.size(); ++i)
            if (images[i].resource)
                enter(images[i], detail::SkyUse::ALL, images[i].made.shape == detail::SkyShape::numbers ? SHARED : READS, false);
        flush(list);
    }
    // A table for a draw: the first descriptors read these images. Set heap() before it.
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE seen(Context& context, std::initializer_list<std::uint32_t> ids) {
        const UINT at = claim();
        empty(*context.gpu.Get(), at);
        UINT k = at;
        for (const auto id : ids) {
            if (images[id].lent || images[id].resource) // Otherwise it stays an empty one.
                readView(*context.gpu.Get(), images[id], {}, detail::SkyUse::ALL, now->heap.cpu(k));
            ++k;
        }
        return now->heap.gpu(at);
    }
    [[nodiscard]] ID3D12DescriptorHeap* heap() const { return now->heap.get(); }

  private:
    struct Image {
        detail::SkyItem made;
        Resource resource;
        std::vector<D3D12_RESOURCE_STATES> states; // Of each level.
        ID3D12Resource* lent = nullptr;
        std::optional<D3D12_SHADER_RESOURCE_VIEW_DESC> view;
    };
    struct Slot {
        Descriptors heap;
        UINT tables = 0, used = 0;
        Resource constants;
        std::vector<Resource> retired; // Read by frames up to this one.
    };
    static DXGI_FORMAT format(detail::SkyFormat f) {
        return f == detail::SkyFormat::half4   ? DXGI_FORMAT_R16G16B16A16_FLOAT
               : f == detail::SkyFormat::byte4 ? DXGI_FORMAT_R8G8B8A8_UNORM
               : f == detail::SkyFormat::byte2 ? DXGI_FORMAT_R8G8_UNORM
               : f == detail::SkyFormat::bits2 ? DXGI_FORMAT_R32G32_UINT
               : f == detail::SkyFormat::bits4 ? DXGI_FORMAT_R32G32B32A32_UINT
                                               : DXGI_FORMAT_R32_FLOAT;
    }
    UINT claim() {
        if (now->used == now->tables)
            throw std::logic_error("The sky has no room for another table of descriptors");
        return now->used++ * PER_PASS;
    }
    // A table has a valid descriptor in every place.
    void empty(ID3D12Device& gpu, UINT at) const {
        D3D12_SHADER_RESOURCE_VIEW_DESC none{HDR_FORMAT, D3D12_SRV_DIMENSION_TEXTURE2D, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, {}};
        none.Texture2D.MipLevels = 1;
        const D3D12_UNORDERED_ACCESS_VIEW_DESC nowhere{HDR_FORMAT, D3D12_UAV_DIMENSION_TEXTURE2D, {}};
        for (UINT k = 0; k < SRVS; ++k)
            gpu.CreateShaderResourceView(nullptr, &none, now->heap.cpu(at + k));
        for (UINT k = 0; k < UAVS; ++k)
            gpu.CreateUnorderedAccessView(nullptr, nullptr, &nowhere, now->heap.cpu(at + SRVS + k));
    }
    static void readView(ID3D12Device& gpu, const Image& image, const detail::SkyBinding& bind, std::uint32_t level, D3D12_CPU_DESCRIPTOR_HANDLE to) {
        if (image.lent) {
            gpu.CreateShaderResourceView(image.lent, image.view ? &*image.view : nullptr, to);
            return;
        }
        const auto& item = image.made;
        D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
        desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        const UINT first = level == detail::SkyUse::ALL ? 0 : level, levels = level == detail::SkyUse::ALL ? item.levels : 1;
        if (item.shape == detail::SkyShape::numbers) {
            desc.Format = DXGI_FORMAT_UNKNOWN;
            desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            desc.Buffer = {0, item.size.x / std::max<UINT>(1, bind.stride), bind.stride, D3D12_BUFFER_SRV_FLAG_NONE};
        } else {
            desc.Format = format(item.format);
            if (item.shape == detail::SkyShape::volume) {
                desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
                desc.Texture3D = {first, levels, 0};
            } else if (item.shape == detail::SkyShape::layers) {
                desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                desc.Texture2DArray = {first, levels, 0, item.size.z, 0, 0};
            } else {
                desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                desc.Texture2D = {first, levels, 0, 0};
            }
        }
        gpu.CreateShaderResourceView(image.resource.Get(), &desc, to);
    }
    static void writeView(ID3D12Device& gpu, const Image& image, const detail::SkyBinding& bind, std::uint32_t level, D3D12_CPU_DESCRIPTOR_HANDLE to) {
        const auto& item = image.made;
        const UINT at = level == detail::SkyUse::ALL ? 0 : level;
        D3D12_UNORDERED_ACCESS_VIEW_DESC desc{};
        if (item.shape == detail::SkyShape::numbers) {
            desc.Format = DXGI_FORMAT_UNKNOWN;
            desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            desc.Buffer = {0, item.size.x / std::max<UINT>(1, bind.stride), bind.stride, 0, D3D12_BUFFER_UAV_FLAG_NONE};
        } else {
            desc.Format = format(item.format);
            if (item.shape == detail::SkyShape::volume) {
                desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
                desc.Texture3D = {at, 0, std::max(1u, item.size.z >> at)};
            } else if (item.shape == detail::SkyShape::layers) {
                desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
                desc.Texture2DArray = {at, 0, item.size.z, 0};
            } else {
                desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                desc.Texture2D = {at, 0};
            }
        }
        gpu.CreateUnorderedAccessView(image.resource.Get(), nullptr, &desc, to);
    }
    void make(Context& context, Image& image, const detail::SkyItem& item) {
        bytes -= image.made.bytes();
        if (image.resource)
            now->retired.push_back(std::move(image.resource));
        image = {.made = item};
        if (!item.wanted())
            return;
        bytes += item.bytes();
        const std::string text(item.name);
        const std::wstring name(text.begin(), text.end());
        if (item.shape == detail::SkyShape::numbers) {
            image.states = {D3D12_RESOURCE_STATE_COMMON};
            image.resource = context.buffer(item.size.x, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, name, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            return;
        }
        auto desc = imageDesc(item.size.x, item.size.y, format(item.format),
                              item.format == detail::SkyFormat::byte2 ? D3D12_RESOURCE_FLAG_NONE : D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, UINT16(item.levels), UINT16(item.size.z));
        if (item.shape == detail::SkyShape::volume)
            desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        image.states.assign(item.levels, READS);
        image.resource = context.create(desc, READS, D3D12_HEAP_TYPE_DEFAULT, name);
    }
    // Brings one level or all of them into a state. `waits`: a pass that wrote it before must be done.
    void enter(Image& image, std::uint32_t level, D3D12_RESOURCE_STATES to, bool waits) {
        const bool volume = image.made.shape == detail::SkyShape::volume, numbers = image.made.shape == detail::SkyShape::numbers;
        bool wait = false;
        for (std::uint32_t i = 0; i < image.states.size(); ++i) {
            if (level != detail::SkyUse::ALL && i != level)
                continue;
            if (image.states[i] == to) {
                wait |= waits && to == D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
                continue;
            }
            const UINT layers = volume || numbers ? 1 : image.made.size.z;
            for (UINT layer = 0; layer < layers; ++layer) {
                D3D12_RESOURCE_BARRIER b{};
                b.Transition = {image.resource.Get(), i + layer * image.made.levels, image.states[i], to};
                waiting.push_back(b);
            }
            image.states[i] = to;
        }
        if (wait) {
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            b.UAV.pResource = image.resource.Get();
            waiting.push_back(b);
        }
    }
    void flush(List& list) {
        if (!waiting.empty())
            list.ResourceBarrier(UINT(waiting.size()), waiting.data());
        waiting.clear();
    }

    struct Made {
        std::vector<Pipeline> runs;
        std::string why;
    };
    // On a thread of its own. The device may be used from every thread, and Windows keeps what the driver compiles.
    static Made compile(decltype(Context::gpu) device, ComPtr<ID3D12RootSignature> layout, std::filesystem::path directory,
                        std::span<const detail::SkyProgram> list, std::shared_ptr<std::atomic<bool>> halt, More more) {
        Made made;
        try {
            for (const auto& program : list) {
                if (*halt)
                    break;
                const Shader code(directory / (std::string(program.name) + ".dxil"));
                D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
                desc.pRootSignature = layout.Get();
                desc.CS = code.code();
                Pipeline run;
                if (const HRESULT hr = device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&run)); FAILED(hr)) {
                    made.why = std::format("{}: 0x{:08X}", program.name, static_cast<unsigned>(hr));
                    break;
                }
                made.runs.push_back(std::move(run));
            }
            if (made.why.empty() && !*halt)
                more(*device.Get(), directory);
        } catch (const std::exception& e) {
            made.why = e.what();
        }
        return made;
    }

    std::span<const detail::SkyProgram> programs;
    std::filesystem::path folder;
    std::shared_ptr<std::atomic<bool>> stop;
    std::future<Made> coming;
    std::string why;
    ComPtr<ID3D12RootSignature> root;
    std::vector<Pipeline> runs;
    std::vector<Image> images;
    std::unordered_map<const void*, Slot> slots;
    Slot* now = nullptr; // The one that records.
    std::vector<D3D12_RESOURCE_BARRIER> waiting;
    std::uint64_t bytes = 0;
    std::uint32_t count = 0;
};

} // namespace engine::gpu::d3d12
