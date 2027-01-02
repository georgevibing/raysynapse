#include "geometry.hpp"
#include "texture-share.hpp"
#include "../transport.hpp"
#include "../passes/scene-data.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <memory>
#include <stdexcept>

namespace raysynapse::gpu::d3d12 {
namespace baked_light = passes::baked;
namespace scene_data = passes::scene_data;
using scene_data::Stream;
using render::Format;
using render::Texture;
using render::Vertex;
namespace {

std::wstring label(Stream s) {
    const std::string_view name = scene_data::names[s];
    return {name.begin(), name.end()};
}

// Stage packed CPU containers one resource at a time. A bounded group of upload heaps
// survives each submission. It can only be released after its fence has completed.
class Upload {
  public:
    explicit Upload(Context& ctx, bool defer = false)
        : context(ctx), allocator(ctx.allocator()), list(ctx.commandList(*allocator.Get())), deferred(defer) {
    }

    // Records into the commands of the next submission. The caller keeps the staging memory until it has completed.
    Upload(Context& ctx, List& ahead) : context(ctx), list(&ahead), deferred(true) {}

    Upload(Context& ctx, std::unique_ptr<UploadBatch> completed)
        : context(ctx), allocator(std::move(completed->allocator)), list(std::move(completed->list)),
          reusable(std::move(completed->staging)), deferred(true) {
        check(allocator->Reset(), "Reset retired allocator");
        check(list->Reset(allocator.Get(), nullptr), "Reset retired map commands");
    }

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    void startFrame(ID3D12QueryHeap& queries) { list->EndQuery(&queries, D3D12_QUERY_TYPE_TIMESTAMP, 0); }
#endif

    std::unique_ptr<UploadBatch> detach() {
        return std::make_unique<UploadBatch>(
            UploadBatch{std::move(allocator), std::move(list), std::move(staging)});
    }

    // Places images in recycled heaps. `place` receives the heap of the last image.
    void reuse(ImageMemory& memory) { spare = &memory; }
    ComPtr<ID3D12Heap> place;

    [[nodiscard]] UINT64 staged() const { return stagedBytes; }
    std::vector<Resource> takeStaging() { return std::move(staging); }

    void flush() {
        if (staging.empty())
            return;
        submitAndWait();
        staging.clear();
        stagedBytes = 0;
    }

    // A single scene buffer can exceed the batch limit. In that case stage() first
    // flushes everything else. Refill that same buffer only after its copy has finished.
    Resource geometry(size_t bytes, D3D12_RESOURCE_STATES state, std::wstring_view label, const auto& fill,
                      D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) {
        if (!bytes || bytes > UINT32_MAX)
            throw std::length_error("A buffer of the scene needs " + std::to_string(bytes) +
                                    " bytes. A Direct3D 12 buffer view holds 1 to 4294967295. Reduce the vertices of the scene");
        auto target = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, label, flags);
        const auto capacity = std::min(bytes, uploadPiece);
        auto& host = stage(capacity);
        for (size_t offset = 0; offset < bytes;) {
            if (offset)
                submitAndWait();
            const auto count = std::min(capacity, bytes - offset);
            const Mapping mapped(host);
            fill(mapped.data(), offset, count);
            list->CopyBufferRegion(target.Get(), offset, &host, 0, count);
            offset += count;
        }
        transition(*list.Get(), *target.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   state | D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
        return target;
    }

    Resource geometry(std::span<const std::byte> bytes, D3D12_RESOURCE_STATES state,
                      std::wstring_view label, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) {
        return geometry(bytes.size(), state, label, [&](std::byte* to, size_t offset, size_t count) {
            std::memcpy(to, bytes.data() + offset, count);
        }, flags);
    }

    Resource image(const Texture& inputSource, size_t index, std::span<const Volume> volumes,
                   std::span<const std::byte> external = {}, Resource reuse = {},
                   render::CompressionSupport support = {.bc = true},
                   std::string_view path = "D3D12 texture upload", Geometry::TextureSlot* slotOut = nullptr,
                   std::optional<detail::ResolvedTexture> ready = {}) {
        std::optional<detail::ResolvedTexture> resolved;
        if (!external.empty()) {
            if (render::isUniversalFormat(inputSource.format))
                throw std::invalid_argument(std::string(path) +
                                            " cannot pair external pixel span with universal texture format " +
                                            render::formatName(inputSource.format));
        } else if (ready) {
            resolved.emplace(std::move(*ready));
        } else {
            resolved.emplace(detail::resolveTexture(inputSource, support, path));
        }
        const Texture& source = resolved ? resolved->texture() : inputSource;
        const bool block = render::isBlockFormat(source.format);
        const auto levels = static_cast<unsigned>(std::bit_width(std::max(source.width, source.height)));
        if (source.width == 0 || source.height == 0 || source.levels == 0 ||
            (block && (source.width % 4 != 0 || source.height % 4 != 0)) ||
            source.width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            source.height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || source.levels > levels)
            throw std::runtime_error("The texture " + source.name + " is " + std::to_string(source.width) + " x " + std::to_string(source.height) +
                                     " with " + std::to_string(source.levels) + " mip levels. Each side must be 1 to " +
                                     std::to_string(D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) + (block ? " and a multiple of 4" : "") +
                                     ", with 1 to " + std::to_string(std::max(levels, 1u)) + " levels");
        auto desc = imageDesc(source.width, source.height, mapFormat(source.format), D3D12_RESOURCE_FLAG_NONE,
                              static_cast<UINT16>(source.levels));
        auto pixels = external.empty() ? std::as_bytes(std::span(source.bytes)) : external;
        if (slotOut) {
            slotOut->sourceBytes = inputSource.byteCount();
            slotOut->gpuBytes = pixels.size();
            slotOut->gpuFormat = source.format;
            slotOut->compressed = block;
            slotOut->transcoded = resolved && resolved->transcoded;
        }
        for (const auto& volume : volumes) {
            if (volume.index != index)
                continue;
            constexpr auto limit = D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION;
            if (block || !volume.height || !volume.depth || source.width > limit || volume.height > limit ||
                volume.depth > limit || source.levels != 1)
                throw std::invalid_argument("Invalid 3D texture extent");
            pixels = volume.bytes;
            desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
            desc.Height = volume.height;
            desc.DepthOrArraySize = volume.depth;
            break;
        }
        Resource target;
        if (reuse) {
            const auto prior = reuse->GetDesc();
            if (prior.Width == desc.Width && prior.Height == desc.Height &&
                prior.MipLevels == desc.MipLevels && prior.Format == desc.Format) {
                target = std::move(reuse);
                transition(*list.Get(), *target.Get(), D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE,
                           D3D12_RESOURCE_STATE_COPY_DEST);
            }
        }
        if (!target && spare)
            target = placed(desc);
        if (!target)
            target = context.create(desc, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_DEFAULT,
                                    std::format(L"Scene texture {}", index));
        copyImage(target, desc, source, pixels, 0);
        transition(*list.Get(), *target.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
        return target;
    }

    // Layers without data repeat the last entry of `pixels`.
    Resource levels(unsigned width, unsigned height, unsigned count, unsigned layers, DXGI_FORMAT format,
                    std::span<const std::span<const std::byte>> pixels, const char* name) {
        if (pixels.empty() || pixels.size() > layers)
            throw std::invalid_argument("Bad layers of a picture: " + std::string(name));
        const auto desc = imageDesc(width, height, format, D3D12_RESOURCE_FLAG_NONE, static_cast<UINT16>(count), static_cast<UINT16>(layers));
        auto target = context.create(desc, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_DEFAULT, std::wstring(name, name + std::strlen(name)));
        for (UINT i = 0; i < layers; ++i)
            copyImage(target, desc, {name, width, height, count, Format::rgba8, {}}, pixels[std::min<size_t>(i, pixels.size() - 1)], i * count);
        transition(*list.Get(), *target.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
        return target;
    }

  private:
    void submitAndWait() {
        context.wait(context.submit(*list.Get()));
        check(allocator->Reset(), "Reset upload allocator");
        check(list->Reset(allocator.Get(), nullptr), "Reset upload command list");
    }

    Resource placed(const D3D12_RESOURCE_DESC& desc) {
        const auto need = context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
        place = ImageMemory::take(spare->places, need, need + need / 4);
        if (!place) {
            D3D12_HEAP_DESC heap{};
            heap.SizeInBytes = need;
            heap.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
            heap.Properties.CreationNodeMask = heap.Properties.VisibleNodeMask = 1;
            heap.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES | (context.notZeroed ? D3D12_HEAP_FLAG_CREATE_NOT_ZEROED : D3D12_HEAP_FLAG_NONE);
            check(context.gpu->CreateHeap(&heap, IID_PPV_ARGS(&place)), "Create memory for an image");
            context.follow(*place.Get(), "Streamed textures", render::MemoryKind::texture, need);
        }
        Resource target;
        check(context.gpu->CreatePlacedResource(place.Get(), 0, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&target)),
              "Create an image that streams");
        check(target->SetName(L"Streamed texture"), "Label GPU resource");
        D3D12_RESOURCE_BARRIER alias{};
        alias.Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
        alias.Aliasing.pResourceAfter = target.Get();
        list->ResourceBarrier(1, &alias);
        return target;
    }
    void copyImage(const Resource& target, const D3D12_RESOURCE_DESC& desc, const Texture& source,
                   std::span<const std::byte> pixels, UINT firstSubresource) {
        std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, D3D12_REQ_MIP_LEVELS> layouts{};
        std::array<UINT, D3D12_REQ_MIP_LEVELS> rows{};
        std::array<UINT64, D3D12_REQ_MIP_LEVELS> rowSizes{};
        UINT64 bytes{};
        context.gpu->GetCopyableFootprints(&desc, firstSubresource, source.levels, 0, layouts.data(),
                                           rows.data(), rowSizes.data(), &bytes);
        auto& host = stage(bytes);
        const Mapping mapped(host);
        size_t used = 0;
        for (UINT mip = 0; mip < source.levels; ++mip) {
            const auto& layout = layouts[mip];
            const UINT rowCount = rows[mip] * layout.Footprint.Depth;
            if (rowSizes[mip] * rowCount > pixels.size() - used)
                throw std::runtime_error("Truncated mip chain: " + source.name);
            auto* dst = mapped.data() + layout.Offset;
            for (UINT row = 0; row < rowCount; ++row) {
                std::memcpy(dst + size_t(row) * layout.Footprint.RowPitch, pixels.data() + used,
                            rowSizes[mip]);
                used += rowSizes[mip];
            }
            D3D12_TEXTURE_COPY_LOCATION output{};
            output.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            output.pResource = target.Get();
            output.SubresourceIndex = firstSubresource + mip;
            D3D12_TEXTURE_COPY_LOCATION input{};
            input.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            input.pResource = &host;
            input.PlacedFootprint = layout;
            list->CopyTextureRegion(&output, 0, 0, 0, &input, nullptr);
        }
        if (used != pixels.size())
            throw std::runtime_error("Trailing mip data: " + source.name);
    }

    ID3D12Resource& stage(UINT64 bytes) {
        if (!deferred && stagedBytes + bytes > uploadPiece)
            flush();
        stagedBytes += bytes;
        if (spare) {
            auto host = ImageMemory::take(spare->staging, bytes, bytes * 8);
            if (!host)
                host = context.buffer(std::bit_ceil(std::max<UINT64>(bytes, 65536)), D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Staging");
            return *staging.emplace_back(std::move(host)).Get();
        }
        if (staging.size() < reusable.size() && reusable[staging.size()]->GetDesc().Width == bytes + context.reach(D3D12_HEAP_TYPE_UPLOAD))
            return *staging.emplace_back(std::move(reusable[staging.size()])).Get();
        return *staging
                    .emplace_back(context.buffer(bytes, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                 D3D12_HEAP_TYPE_UPLOAD, L"Staging"))
                    .Get();
    }

    Context& context;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<List> list;
    std::vector<Resource> staging, reusable;
    UINT64 stagedBytes = 0;
    ImageMemory* spare = nullptr;
    bool deferred; // Another owner submits the commands, so nothing can be flushed here.
};

// Power-of-two growth, so repeated appends rarely reallocate. Buffer views hold 32-bit sizes.
UINT64 roomFor(UINT64 bytes) {
    return bytes > (UINT64(1) << 31) ? UINT32_MAX : std::bit_ceil(bytes);
}
} // namespace

std::shared_ptr<Bindings> Geometry::replacePlanned(Context& context,
                                                   std::span<const render::MaterialMaps> originals,
                                                   const detail::MapSet& plan, UINT prefix,
                                                   std::shared_ptr<Bindings> next,
                                                   [[maybe_unused]] ID3D12QueryHeap* start) const {
    if (originals.size() != materialOffset.size() || materialOffset.empty() ||
        materialOffset.front() != prefix || stride != 3 || plan.table.size() != originals.size() * 3 ||
        plan.table.size() > UINT32_MAX - prefix)
        throw std::logic_error("Unexpected replacement descriptor layout");
    if (!next)
        next = std::make_shared<Bindings>();
    Upload upload = next->batch ? Upload(context, std::move(next->batch)) : Upload(context, true);
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    if (start)
        upload.startFrame(*start);
#endif
    next->textures.resize(plan.images.size());
    for (size_t i = 0; i < plan.images.size(); ++i)
        next->textures[i] = upload.image(*plan.images[i], i, {}, {}, std::move(next->textures[i]),
                                         compression, "D3D12 setMaterialMaps");
    next->batch = upload.detach();
    if (!next->heap.get()) {
        next->heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                          prefix + static_cast<UINT>(plan.table.size()));
        // A retired table needs writes only for new maps and restored originals.
        if (prefix)
            next->overridden.resize(plan.table.size(), 1);
    }
    for (UINT i = 0; i < plan.table.size(); ++i) {
        const auto id = plan.table[i];
        if (prefix) {
            if (id == UINT32_MAX && !next->overridden[i])
                continue;
            next->overridden[i] = id != UINT32_MAX;
        }
        auto* texture =
            id == UINT32_MAX ? textures.at(originals[i / 3][i % 3]).Get() : next->textures[id].Get();
        context.gpu->CreateShaderResourceView(texture, nullptr, next->heap.cpu(prefix + i));
    }
    context.diagnostics();
    return next;
}

Resource uploadAtlas(Context& context, unsigned width, unsigned height, std::span<const uint16_t> rgba) {
    Upload upload(context);
    const Texture description{"Environment", width, height, 1, Format::rgba16f, {}};
    auto image = upload.image(description, 0, {}, std::as_bytes(rgba));
    upload.flush();
    return image;
}

Resource uploadLevels(Context& context, unsigned width, unsigned height, unsigned levels, unsigned layers, DXGI_FORMAT format,
                      std::span<const std::span<const std::byte>> texels, const char* name) {
    Upload upload(context);
    auto image = upload.levels(width, height, levels, layers, format, texels, name);
    upload.flush();
    return image;
}

// Capacity for at least this many draws, with room for growth.
static std::vector<uint32_t> objectNumbers(size_t draws) {
    std::vector<uint32_t> out(std::bit_ceil(std::max<size_t>(draws, 256)));
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = uint32_t(i);
    return out;
}

void Geometry::lightViews(UINT count, bool varying) {
    const auto address = baked->GetGPUVirtualAddress();
    const auto step = UINT(baked_light::stride(lamps != nullptr));
    const UINT sky = lamps ? offsetof(baked_light::BounceSky, sky) : offsetof(render::BakedLight, sky);
    constexpr UINT mask = offsetof(render::BakedLight, lamps);
    bakedCapacity = baked->GetDesc().Width;
    // From the first value of the first row to the end of the last row.
    const auto from = [&](UINT value) -> D3D12_VERTEX_BUFFER_VIEW { return {address + value, count ? count * step - value : 0, step}; };
    bakedView = from(0);
    skyView = from(sky);
    if (lamps) {
        bakedCapacity += lamps->GetDesc().Width;
        // A zero IA stride selects this same four-byte value for every vertex.
        lampsView = {lamps->GetGPUVirtualAddress(), (varying ? count : 1u) * 4u, varying ? 4u : 0u};
    } else {
        lampsView = from(mask);
    }
}

void Geometry::upload(Context& context, Descriptors& heap, const render::Scene& scene,
                      std::span<const std::array<unsigned, 3>> materials, Layout layout) {
    if (vertices || indices || !textures.empty() || !materialOffset.empty())
        throw std::logic_error("Create fresh geometry for each scene upload");
    constexpr UINT limit = D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1;
    if (layout.reserved > limit || layout.images.size() > limit - layout.reserved)
        throw std::invalid_argument("Descriptor layout too large");
    const auto first = layout.reserved + static_cast<UINT>(layout.images.size());
    stride = layout.lobed ? LOBED_STRIDE : 3;
    if (materials.size() != scene.materials.size() || layout.lobes.size() != (layout.lobed ? materials.size() : 0) ||
        materials.size() > (limit - first) / stride)
        throw std::invalid_argument("Invalid material bindings");
    heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                std::max(1u, first + static_cast<UINT>(materials.size()) * stride));
    Upload uploader(context);
    bool split = false;
    const auto load = [&](Stream s, size_t rows, D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) {
        static_assert(std::ranges::none_of(scene_data::streams, [](Stream each) {
            return uploadPiece % scene_data::stride(each, false) || uploadPiece % scene_data::stride(each, true);
        }));
        const auto step = scene_data::stride(s, split);
        // An empty scene allocates one unused row. The first edit grows it.
        return uploader.geometry(std::max<size_t>(rows, 1) * step, state, label(s), [&](std::byte* to, size_t offset, size_t count) {
            if (rows)
                scene_data::write(scene, s, split, offset / step, count / step, scene_data::into(to));
            else
                std::memset(to, 0, count);
        }, flags);
    };
    vertices = load(Stream::vertices, scene.vertices.size(), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER,
                    layout.writableVertices ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE);
    indices = load(Stream::indices, scene.indices.size(), D3D12_RESOURCE_STATE_INDEX_BUFFER);
    vertexCapacity = vertices->GetDesc().Width;
    indexCapacity = indices->GetDesc().Width;
    vbv = {vertices->GetGPUVirtualAddress(), static_cast<UINT>(scene.vertices.size() * sizeof(Vertex)), sizeof(Vertex)};
    ibv = {indices->GetGPUVirtualAddress(), static_cast<UINT>(scene.indices.size() * sizeof(uint32_t)), DXGI_FORMAT_R32_UINT};
    if (layout.bakedLight) {
        (void)scene.bakedCount();
        split = baked_light::splits(scene);
        baked = load(Stream::light, scene.vertices.size(), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        if (split) {
            lamps = uploader.geometry(std::as_bytes(std::span(baked_light::open)), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER,
                                      label(Stream::lamps));
        }
        lightViews(static_cast<UINT>(scene.vertices.size()), false);
    }
    draws = scene.draws;
    {
        const auto all = objectNumbers(draws.size());
        const auto bytes = std::as_bytes(std::span(all));
        numbers = uploader.geometry(bytes, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, L"Object numbers");
        numbersView = {numbers->GetGPUVirtualAddress(), static_cast<UINT>(bytes.size()), sizeof(uint32_t)};
    }
    instanceRuns = scene.instanceRuns;
    if (layout.hitRecords) {
        // InstanceID is the stable draw index. Each triangle indexes the original global vertex buffer.
        std::vector<std::array<UINT, 2>> records;
        records.reserve(draws.size());
        for (const auto& draw : draws)
            records.push_back({draw.firstIndex, draw.material * 3u});
        hitDraws =
            uploader.geometry(std::as_bytes(std::span(records)), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                              L"DXR triangle and texture offsets");
    }
    textures.reserve(scene.textures.size());
    textureInfo.resize(scene.textures.size());
    constexpr std::string_view path = "D3D12 scene upload";
    detail::TexturesAhead ahead(scene.textures, compression, path);
    texture_share::Index shared;
    for (size_t i = 0; i < scene.textures.size(); ++i) {
        auto ready = ahead.take(i);
        const auto& input = scene.textures[i];
        std::optional<texture_share::Key> rememberKey;
        if (scene.textures.size() > 1 && texture_share::eligible(input, i, layout.volumes)) {
            const auto& resolved = ready.texture();
            const auto key = texture_share::fingerprint(input, resolved.format);
            if (const auto match = shared.find(key, input, scene.textures)) {
                textures.push_back(textures[*match]);
                textureInfo[i] = {input.byteCount(), resolved.bytes.size(), resolved.format,
                                  render::isBlockFormat(resolved.format), ready.transcoded};
                continue;
            }
            rememberKey = key;
        }
        textures.push_back(uploader.image(input, i, layout.volumes, {}, {}, compression, path,
                                          &textureInfo[i], std::move(ready)));
        if (rememberKey)
            shared.remember(*rememberKey, i);
    }
    uploader.flush();
    const auto bind = [&](UINT slot, UINT image) {
        context.gpu->CreateShaderResourceView(textures.at(image).Get(), nullptr, heap.cpu(slot));
    };
    for (UINT i = 0; i < layout.images.size(); ++i)
        bind(layout.reserved + i, layout.images[i]);
    UINT next = first;
    materialOffset.reserve(materials.size());
    twoSided.reserve(materials.size());
    for (size_t i = 0; i < materials.size(); ++i) {
        materialOffset.push_back(next);
        twoSided.push_back(scene.materials[i].doubleSided);
        for (const auto texture : materials[i])
            bind(next++, texture);
        if (stride == LOBED_STRIDE)
            for (const auto texture : layout.lobes[i])
                bind(next++, texture);
    }
    tableFirst = first;
    tableEnd = next;
    maps.assign(materials.begin(), materials.end());
    lobeMaps.assign(layout.lobes.begin(), layout.lobes.end());
    context.diagnostics();
}

UINT64 Geometry::collect(const Context& context) {
    UINT64 held = 0;
    std::erase_if(retired, [&](Retired& item) {
        if (!context.finished(item.serial)) {
            held += item.bytes;
            return false;
        }
        if (item.table != UINT32_MAX)
            spareTables.push_back(item.table);
        // Recycle the heap only after the last reference to its image is released.
        if (item.place && item.object.Reset() == 0)
            ImageMemory::keep(spareImages.places, std::move(item.place), item.bytes);
        if (item.staging) {
            const auto bytes = item.staging->GetDesc().Width;
            ImageMemory::keep(spareImages.staging, std::move(item.staging), bytes);
        }
        return true;
    });
    if (spareImages.held() && std::ranges::none_of(places, [](const auto& p) { return p != nullptr; }))
        spareImages = {}; // No texture is streamed.
    return held + spareImages.held();
}

SceneChange Geometry::edit(Context& context, Descriptors& heap, const render::Scene& scene,
                           const render::SceneEdit& change, size_t views) {
    constexpr UINT limit = D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1;
    const auto width = [](const Resource& buffer) { return buffer ? buffer->GetDesc().Width : 0; };
    // ComPtr::operator& releases the pointer.
    const scene_data::Each<Resource*> live{{std::addressof(vertices), std::addressof(indices), std::addressof(baked), std::addressof(lamps)}};
    std::vector<uint32_t> all;
    if (scene.draws.size() * sizeof(uint32_t) > numbersView.SizeInBytes)
        all = objectNumbers(scene.draws.size());
    const scene_data::Update update(scene, change,
                                    {.bytes = {{{{vbv.SizeInBytes, vertexCapacity}, {ibv.SizeInBytes, indexCapacity},
                                                 {bakedView.SizeInBytes, width(baked)}, {lamps ? lampsView.SizeInBytes : 0, width(lamps)}}}},
                                     .draws = draws.size(), .materials = materialOffset.size(), .textures = textures.size(),
                                     .light = baked != nullptr, .split = lamps != nullptr},
                                    {.open = 65536, .numbers = all.size() * sizeof(uint32_t)});
    const auto& patch = update.patch;
    const auto& layout = update.staged;
    for (const auto s : scene_data::streams)
        gpu::detail::requireBuffer(update.bytes[s], UINT32_MAX, scene_data::names[s]);
    if (scene.materials.size() > (limit - tableFirst) / stride)
        throw std::length_error("Scene materials exceed the descriptor limit of this device");
    const auto nextFallback = render::fallbackMaps(scene, fallback);
    auto nextMaps = render::reboundMaterials(scene, maps, nextFallback); // Empty when no binding changes.
    const std::span<const render::MaterialMaps> bindings = nextMaps.empty() ? maps : nextMaps;
    auto lobeBindings = stride == LOBED_STRIDE ? render::boundLobeMaps(scene) : std::vector<render::LobeMaps>{};
    const auto texture = [&](UINT m, UINT j) { return j < 3 ? bindings[m][j] : lobeBindings[m][j - 3]; };

    // Allocate everything that can fail first. State that frames read is still unchanged.
    draws.reserve(scene.draws.size());
    twoSided.reserve(scene.materials.size());
    context.wait(0); // Throws on a removed device. Most edits allocate nothing and would not notice it.
    SceneChange result;
    const bool pictures = !change.textures.empty();
    if (pictures)
        context.flush(); // A texture can still fail below. Its copies then form a batch of their own.
    struct Undo {
        Context* context;
        ~Undo() {
            if (context)
                context->forget();
        }
    } undo{pictures ? &context : nullptr};
    const UINT64 latest = context.latest(); // Frames up to this one read the replaced resources.
    const UINT64 serial = latest + 1;       // The copies of this edit complete with the next submission.
    std::vector<Retired> leaving;
    scene_data::Each<Resource> next;
    scene_data::Each<UINT64> prefix;
    Resource nextNumbers;
    for (const auto s : scene_data::streams) {
        if (update.grows(s)) {
            next[s] = context.buffer(roomFor(update.bytes[s]), D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                     label(s), (*live[s])->GetDesc().Flags);
            result.grew = true;
        }
        const auto held = [&](const Resource& buffer) {
            return passes::stream::Allocation{reinterpret_cast<std::uintptr_t>(buffer.Get()), width(buffer)};
        };
        prefix[s] = update.carried(s, held(*live[s]), held(next[s]));
    }
    if (!all.empty())
        nextNumbers = context.buffer(all.size() * sizeof(uint32_t), D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                     L"Object numbers");
    const auto bytes = layout.bytes;
    const auto staged = bytes ? context.stage(bytes) : Context::Staged{};
    passes::stream::checkStaging(staged.offset, bytes, staged.buffer && staged.data ? staged.buffer->GetDesc().Width : 0);
    auto* const list = bytes || result.grew || pictures ? &context.ahead() : nullptr;
    std::vector<Resource> images, staging;
    std::vector<ComPtr<ID3D12Heap>> nextPlaces;
    std::vector<TextureSlot> nextInfo;
    if (pictures) {
        Upload upload(context, *list);
        if (change.levelsOnly)
            upload.reuse(spareImages);
        images = textures;
        nextPlaces = places;
        nextInfo = textureInfo;
        images.resize(scene.textures.size());
        nextPlaces.resize(scene.textures.size());
        nextInfo.resize(scene.textures.size());
        for (UINT id = 0; id < images.size(); ++id) {
            if (!patch.replaced(id))
                continue;
            // Placed streaming heaps in `places` come only from Geometry::edit(levelsOnly) and are never shared;
            // keep the placed unshared fast path to skip the alias scan during streaming updates.
            if (images[id] && (nextPlaces[id] || !texture_share::stillShared(images, id))) {
                const auto old = images[id]->GetDesc();
                leaving.push_back({latest, images[id], {}, UINT32_MAX,
                                   nextPlaces[id] ? nextPlaces[id]->GetDesc().SizeInBytes : context.gpu->GetResourceAllocationInfo(0, 1, &old).SizeInBytes,
                                   nextPlaces[id], {}});
            }
            images[id] = upload.image(scene.textures[id], id, {}, {}, {}, compression, "D3D12 Pipeline::edit",
                                      &nextInfo[id]);
            nextPlaces[id] = std::exchange(upload.place, {});
        }
        result.uploaded = upload.staged();
        staging = upload.takeStaging();
    }
    // Materials that are new, rebound or use a replaced image get a descriptor table that no submitted frame references.
    std::vector<UINT> offsets(materialOffset);
    offsets.resize(bindings.size(), UINT32_MAX);
    std::vector<UINT> spare(spareTables);
    UINT end = tableEnd;
    for (UINT m = 0; m < bindings.size(); ++m) {
        if (!patch.dirty(m, maps, bindings[m]) && (stride == 3 || !patch.dirty(m, lobeMaps, lobeBindings[m])))
            continue;
        if (m < maps.size())
            leaving.push_back({latest, {}, {}, offsets[m], 0});
        if (!spare.empty()) {
            offsets[m] = spare.back();
            spare.pop_back();
        } else {
            offsets[m] = end;
            end += stride;
        }
        result.materials.push_back(m);
    }
    if (end > limit) // Tables of replaced materials stay reserved until their frames have completed.
        throw std::length_error("Scene materials exceed the descriptor limit of this device");
    Descriptors nextHeap;
    if (end > heap.count()) {
        const UINT64 room = std::bit_ceil(UINT64(end));
        nextHeap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                        static_cast<UINT>(std::min<UINT64>(room, limit)));
        result.tables.resize(views);
        for (auto& table : result.tables)
            table.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, nextHeap.count());
        result.materials.resize(bindings.size());
        for (UINT m = 0; m < bindings.size(); ++m)
            result.materials[m] = m;
    }
    leaving.reserve(leaving.size() + 8 + staging.size());
    retired.reserve(retired.size() + leaving.capacity());

    // Record the copies. No statement throws until all of them are recorded.
    std::array<D3D12_RESOURCE_BARRIER, 5> settled{};
    UINT settling = 0;
    // Copies promote a buffer from COMMON to COPY_DEST. All buffers return to COMMON in one barrier call.
    const auto settle = [&](Resource& target) {
        auto& barrier = settled[settling++];
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {target.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COPY_DEST,
                              D3D12_RESOURCE_STATE_COMMON};
    };
    for (const auto s : scene_data::streams) {
        auto& target = next[s] ? next[s] : *live[s];
        if (prefix[s])
            list->CopyBufferRegion(target.Get(), 0, live[s]->Get(), 0, prefix[s]);
        if (s == Stream::lamps && update.opens) {
            std::memset(staged.data + layout.open.offset, 255, layout.open.size);
            for (UINT64 start = 0; start < update.bytes[s]; start += layout.open.size)
                list->CopyBufferRegion(target.Get(), start, staged.buffer, staged.offset + layout.open.offset,
                                       std::min(layout.open.size, update.bytes[s] - start));
        }
        update.write(s, [&](rhi::CopyRegion region, const auto& rows) {
            rows(scene_data::into(staged.data + region.source));
            list->CopyBufferRegion(target.Get(), region.destination, staged.buffer, staged.offset + region.source, region.bytes);
        });
        if (next[s] || !update.copies(s).empty())
            settle(target);
    }
    if (nextNumbers) {
        std::memcpy(staged.data + layout.numbers.offset, all.data(), layout.numbers.size);
        list->CopyBufferRegion(nextNumbers.Get(), 0, staged.buffer, staged.offset + layout.numbers.offset,
                               layout.numbers.size);
        settle(nextNumbers);
    }
    if (settling)
        list->ResourceBarrier(settling, settled.data());
    undo.context = nullptr;
    const auto adopt = [&](Resource& held, Resource& larger) {
        if (!larger)
            return;
        leaving.push_back({serial, held, {}, UINT32_MAX, held->GetDesc().Width});
        held = std::move(larger);
        result.grew = true;
    };
    for (const auto s : scene_data::streams)
        adopt(*live[s], next[s]);
    adopt(numbers, nextNumbers);
    if (!all.empty())
        numbersView = {numbers->GetGPUVirtualAddress(), static_cast<UINT>(all.size() * sizeof(uint32_t)), sizeof(uint32_t)};
    vertexCapacity = vertices->GetDesc().Width;
    indexCapacity = indices->GetDesc().Width;
    vbv = {vertices->GetGPUVirtualAddress(), static_cast<UINT>(update.bytes[Stream::vertices]), sizeof(Vertex)};
    ibv = {indices->GetGPUVirtualAddress(), static_cast<UINT>(update.bytes[Stream::indices]), DXGI_FORMAT_R32_UINT};
    if (baked)
        lightViews(static_cast<UINT>(scene.vertices.size()), update.varying);
    result.uploaded += bytes;
    if (result.uploaded)
        leaving.push_back({serial, {}, {}, UINT32_MAX, result.uploaded});
    for (auto& host : staging)
        if (change.levelsOnly)
            leaving.push_back({serial, {}, {}, UINT32_MAX, 0, {}, std::move(host)});
        else
            leaving.push_back({serial, std::move(host), {}, UINT32_MAX, 0});

    if (pictures) {
        textures = std::move(images);
        places = std::move(nextPlaces);
        textureInfo = std::move(nextInfo);
    }
    if (nextHeap.get()) {
        leaving.push_back({latest, {}, std::move(heap), UINT32_MAX, 0});
        heap = std::move(nextHeap);
        result.heapReplaced = result.grew = true;
    }
    for (const auto m : result.materials)
        for (UINT j = 0; j < stride; ++j)
            context.gpu->CreateShaderResourceView(textures.at(texture(m, j)).Get(), nullptr,
                                                  heap.cpu(offsets[m] + j));
    materialOffset = std::move(offsets);
    spareTables = std::move(spare);
    tableEnd = end;
    fallback = nextFallback;
    if (!nextMaps.empty())
        maps = std::move(nextMaps);
    lobeMaps = std::move(lobeBindings);
    twoSided.resize(maps.size());
    for (size_t m = 0; m < maps.size(); ++m)
        twoSided[m] = scene.materials[m].doubleSided;
    draws = scene.draws;
    instanceRuns = scene.instanceRuns;
    retired.insert(retired.end(), std::make_move_iterator(leaving.begin()),
                   std::make_move_iterator(leaving.end()));
    context.changed(result.uploaded);
    context.diagnostics();
    return result;
}

} // namespace raysynapse::gpu::d3d12
