#include "geometry.hpp"
#include "../transport.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <stdexcept>

namespace engine::gpu::d3d12 {
using render::Format;
using render::Texture;
using render::Vertex;
namespace {

// Stage packed CPU containers one resource at a time. A bounded group of upload heaps
// survives each submission. It can only be released after its fence has completed.
class Upload {
  public:
    explicit Upload(Context& ctx, bool defer = false)
        : context(ctx), allocator(ctx.allocator()), list(ctx.commandList(*allocator.Get())), deferred(defer) {
    }

    // Into commands that the next submission runs. The caller keeps the staging until then.
    Upload(Context& ctx, List& ahead) : context(ctx), list(&ahead), deferred(true), unbounded(true) {}

    Upload(Context& ctx, std::unique_ptr<UploadBatch> completed)
        : context(ctx), allocator(std::move(completed->allocator)), list(std::move(completed->list)),
          reusable(std::move(completed->staging)), deferred(true) {
        check(allocator->Reset(), "Reset retired allocator");
        check(list->Reset(allocator.Get(), nullptr), "Reset retired map commands");
    }

#ifdef ENGINE_STUDIO_BENCHMARK
    void startFrame(ID3D12QueryHeap& queries) { list->EndQuery(&queries, D3D12_QUERY_TYPE_TIMESTAMP, 0); }
#endif

    std::unique_ptr<UploadBatch> detach() {
        return std::make_unique<UploadBatch>(
            UploadBatch{std::move(allocator), std::move(list), std::move(staging)});
    }

    // Take the memory of images from here. The memory of the last one is in `place`.
    void reuse(ImageMemory& memory) { spare = &memory; }
    ComPtr<ID3D12Heap> place;

    [[nodiscard]] UINT64 staged() const { return stagedBytes; }
    std::vector<Resource> takeStaging() { return std::move(staging); }

    void flush() {
        if (staging.empty())
            return;
        context.wait(context.submit(*list.Get()));
        staging.clear();
        stagedBytes = 0;
        check(allocator->Reset(), "Reset upload allocator");
        check(list->Reset(allocator.Get(), nullptr), "Reset upload command list");
    }

    Resource geometry(std::span<const std::byte> bytes, D3D12_RESOURCE_STATES state,
                      std::wstring_view label) {
        if (bytes.empty() || bytes.size() > UINT32_MAX)
            throw std::invalid_argument("Bad geometry size");
        auto target =
            context.buffer(bytes.size(), D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, label);
        auto& host = stage(bytes.size());
        const Mapping mapped(host);
        std::memcpy(mapped.data(), bytes.data(), bytes.size());
        list->CopyBufferRegion(target.Get(), 0, &host, 0, bytes.size());
        transition(*list.Get(), *target.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   state | D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
        return target;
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
        if (source.width == 0 || source.height == 0 || source.levels == 0 ||
            (block && (source.width % 4 != 0 || source.height % 4 != 0)) ||
            source.width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            source.height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            source.levels > static_cast<unsigned>(std::bit_width(std::max(source.width, source.height))))
            throw std::runtime_error("Bad texture: " + source.name);
        auto desc = imageDesc(source.width, source.height, mapFormat(source.format), D3D12_RESOURCE_FLAG_NONE,
                              static_cast<UINT16>(source.levels));
        auto pixels = external.empty() ? std::as_bytes(std::span(source.bytes)) : external;
        if (slotOut) {
            slotOut->sourceBytes = inputSource.bytes.size();
            slotOut->gpuBytes = pixels.size();
            slotOut->sourceFormat = inputSource.format;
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

    Resource array(std::span<const Texture> layers) {
        if (layers.empty() || layers.size() > D3D12_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION)
            throw std::invalid_argument("Invalid texture array size");
        const auto& src = layers.front();
        if (!src.width || !src.height || !src.levels || src.width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            src.height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            src.levels > unsigned(std::bit_width(std::max(src.width, src.height))))
            throw std::invalid_argument("Invalid texture array extent or mip count");
        auto desc = imageDesc(src.width, src.height, mapFormat(src.format), D3D12_RESOURCE_FLAG_NONE,
                              static_cast<UINT16>(src.levels));
        desc.DepthOrArraySize = static_cast<UINT16>(layers.size());
        auto target =
            context.create(desc, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_DEFAULT, L"Texture array");
        for (UINT i = 0; i < layers.size(); ++i) {
            const auto& layer = layers[i];
            if (src.width != layer.width || src.height != layer.height || src.levels != layer.levels ||
                src.format != layer.format)
                throw std::invalid_argument("Incompatible texture array layer");
            copyImage(target, desc, layer, std::as_bytes(std::span(layer.bytes)), i * src.levels);
        }
        transition(*list.Get(), *target.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                   D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
        return target;
    }

    Resource levels(unsigned width, unsigned height, unsigned count, DXGI_FORMAT format, std::span<const std::byte> pixels,
                    const char* name) {
        const auto desc = imageDesc(width, height, format, D3D12_RESOURCE_FLAG_NONE, static_cast<UINT16>(count));
        auto target = context.create(desc, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_DEFAULT, L"Texture levels");
        copyImage(target, desc, {name, width, height, count, Format::rgba8, {}}, pixels, 0);
        transition(*list.Get(), *target.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
        return target;
    }

  private:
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
        if (!unbounded && stagedBytes + bytes > detail::MapSet::limit) {
            if (deferred)
                throw std::invalid_argument("Replacement staging overflow");
            flush();
        }
        stagedBytes += bytes;
        if (spare) {
            auto host = ImageMemory::take(spare->staging, bytes, bytes * 8);
            if (!host)
                host = context.buffer(std::bit_ceil(std::max<UINT64>(bytes, 65536)), D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Staging");
            return *staging.emplace_back(std::move(host)).Get();
        }
        if (staging.size() < reusable.size() && reusable[staging.size()]->GetDesc().Width == bytes)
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
    bool deferred, unbounded = false;
};

// Twice what is needed, so repeated appends replace a buffer only now and then.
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
#ifdef ENGINE_STUDIO_BENCHMARK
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

Resource uploadAtlas(Context& context, unsigned width, unsigned height, std::span<const uint8_t> rgba) {
    Upload upload(context);
    const Texture description{"RGBA8 atlas", width, height, 1, Format::rgba8, {}};
    auto image = upload.image(description, 0, {}, std::as_bytes(rgba));
    upload.flush();
    return image;
}

Resource uploadLevels(Context& context, unsigned width, unsigned height, unsigned levels, DXGI_FORMAT format,
                      std::span<const std::byte> bytes, const char* name) {
    Upload upload(context);
    auto image = upload.levels(width, height, levels, format, bytes, name);
    upload.flush();
    return image;
}

Resource uploadArray(Context& context, std::span<const Texture> layers) {
    Upload upload(context);
    auto image = upload.array(layers);
    upload.flush();
    return image;
}

// For at least this many draws, with room so that a growing scene seldom needs more.
static std::vector<uint32_t> objectNumbers(size_t draws) {
    std::vector<uint32_t> out(std::bit_ceil(std::max<size_t>(draws, 256)));
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = uint32_t(i);
    return out;
}

void Geometry::upload(Context& context, Descriptors& heap, const render::Scene& scene,
                      std::span<const std::array<unsigned, 3>> materials, Layout layout) {
    if (vertices || indices || !textures.empty() || !materialOffset.empty())
        throw std::logic_error("Create fresh geometry for each scene upload");
    constexpr UINT limit = D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1;
    if (layout.reserved > limit || layout.images.size() > limit - layout.reserved)
        throw std::invalid_argument("Descriptor layout too large");
    const auto first = layout.reserved + static_cast<UINT>(layout.images.size());
    stride = layout.lobes.empty() ? 3 : LOBED_STRIDE;
    if (materials.empty() || materials.size() != scene.materials.size() ||
        (!layout.lobes.empty() && layout.lobes.size() != materials.size()) ||
        materials.size() > (limit - first) / stride)
        throw std::invalid_argument("Invalid material bindings");
    heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                first + static_cast<UINT>(materials.size()) * stride);
    Upload uploader(context);
    const auto vertexBytes = std::as_bytes(std::span(scene.vertices));
    const auto indexBytes = std::as_bytes(std::span(scene.indices));
    vertices =
        uploader.geometry(vertexBytes, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, L"Scene vertices");
    indices = uploader.geometry(indexBytes, D3D12_RESOURCE_STATE_INDEX_BUFFER, L"Scene indices");
    vbv = {vertices->GetGPUVirtualAddress(), static_cast<UINT>(vertexBytes.size()), sizeof(Vertex)};
    ibv = {indices->GetGPUVirtualAddress(), static_cast<UINT>(indexBytes.size()), DXGI_FORMAT_R32_UINT};
    vertexCapacity = vertexBytes.size();
    indexCapacity = indexBytes.size();
    if (layout.bakedLight) {
        const auto stream = render::detail::bakedRange(scene, 0, scene.vertices.size());
        const auto bytes = std::as_bytes(std::span(stream));
        baked = uploader.geometry(bytes, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, L"Baked light");
        bakedView = {baked->GetGPUVirtualAddress(), static_cast<UINT>(bytes.size()), sizeof(render::BakedLight)};
        bakedCapacity = bytes.size();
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
    sourceFormatList.resize(scene.textures.size());
    constexpr std::string_view path = "D3D12 scene upload";
    detail::TexturesAhead ahead(scene.textures, compression, path);
    for (size_t i = 0; i < scene.textures.size(); ++i) {
        textures.push_back(uploader.image(scene.textures[i], i, layout.volumes, {}, {}, compression, path,
                                          &textureInfo[i], ahead.take(i)));
        sourceFormatList[i] = scene.textures[i].format;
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
        // Only when nobody else holds the image that was there.
        if (item.place && item.object.Reset() == 0)
            ImageMemory::keep(spareImages.places, std::move(item.place), item.bytes);
        if (item.staging) {
            const auto bytes = item.staging->GetDesc().Width;
            ImageMemory::keep(spareImages.staging, std::move(item.staging), bytes);
        }
        return true;
    });
    if (spareImages.held() && std::ranges::none_of(places, [](const auto& p) { return p != nullptr; }))
        spareImages = {}; // Nothing streams any more.
    return held + spareImages.held();
}

SceneChange Geometry::edit(Context& context, Descriptors& heap, const render::Scene& scene,
                           const render::SceneEdit& change) {
    constexpr UINT limit = D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1;
    if (hitDraws)
        throw std::logic_error("Scene edits need Tracing::raster. Create a new pipeline for a ray traced scene");
    const UINT64 vertexBytes = scene.vertices.size() * sizeof(Vertex);
    const UINT64 indexBytes = scene.indices.size() * sizeof(uint32_t);
    const UINT64 vertexUsed = vbv.SizeInBytes, indexUsed = ibv.SizeInBytes;
    if (vertexBytes < vertexUsed || indexBytes < indexUsed || scene.draws.size() < draws.size() ||
        scene.materials.size() < materialOffset.size() || scene.textures.size() < textures.size())
        throw std::invalid_argument("A scene can only grow under its device");
    gpu::detail::requireBuffer(vertexBytes, UINT32_MAX, "Scene vertices");
    gpu::detail::requireBuffer(indexBytes, UINT32_MAX, "Scene indices");
    if (scene.materials.size() > (limit - tableFirst) / stride)
        throw std::length_error("Scene materials exceed the descriptor limit of this device");
    // Appended elements that are not listed stay unwritten until a later edit lists them.
    const auto inside = [](std::span<const render::SceneEdit::Range> ranges, size_t count) {
        return std::ranges::all_of(ranges, [&](const auto& r) { return r.first <= count && r.count <= count - r.first; });
    };
    if (!inside(change.vertices, scene.vertices.size()) || !inside(change.indices, scene.indices.size()))
        throw std::invalid_argument("Edited vertices or indices are outside the scene");
    std::vector<uint8_t> replaced(scene.textures.size(), 0);
    for (const auto id : change.textures) {
        if (id >= scene.textures.size() || replaced[id])
            throw std::invalid_argument("List each edited texture once");
        replaced[id] = 1;
    }
    for (size_t id = textures.size(); id < scene.textures.size(); ++id)
        if (!replaced[id])
            throw std::invalid_argument("List every appended texture");
    const auto bindings = render::boundMaterials(scene);
    const auto lobeBindings = stride == LOBED_STRIDE ? render::boundLobeMaps(scene) : std::vector<render::LobeMaps>{};
    const auto texture = [&](UINT m, UINT j) { return j < 3 ? bindings[m][j] : lobeBindings[m][j - 3]; };

    // Allocate everything that can fail first. Nothing the frames read has changed yet.
    context.wait(0); // Throws when the graphics card has stopped. Most edits ask it for nothing new.
    SceneChange result;
    const bool pictures = !change.textures.empty();
    if (pictures)
        context.flush(); // An image can still be refused below. Its copies then go alone.
    struct Undo {
        Context* context;
        ~Undo() {
            if (context)
                context->forget();
        }
    } undo{pictures ? &context : nullptr};
    const UINT64 latest = context.latest(); // Frames up to this one read what the edit replaces.
    const UINT64 serial = latest + 1;       // Its own copies are done with the next submission.
    std::vector<Retired> leaving;
    Resource nextVertices, nextIndices, nextBaked, nextNumbers;
    const UINT64 bakedBytes = baked ? scene.vertices.size() * sizeof(render::BakedLight) : 0;
    if (vertexBytes > vertexCapacity)
        nextVertices = context.buffer(roomFor(vertexBytes), D3D12_RESOURCE_STATE_COMMON,
                                      D3D12_HEAP_TYPE_DEFAULT, L"Scene vertices");
    if (indexBytes > indexCapacity)
        nextIndices = context.buffer(roomFor(indexBytes), D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                     L"Scene indices");
    if (bakedBytes > bakedCapacity)
        nextBaked = context.buffer(roomFor(bakedBytes), D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                   L"Baked light");
    std::vector<uint32_t> all;
    if (scene.draws.size() * sizeof(uint32_t) > numbersView.SizeInBytes) {
        all = objectNumbers(scene.draws.size());
        nextNumbers = context.buffer(all.size() * sizeof(uint32_t), D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                     L"Object numbers");
    }
    const auto amount = [](std::span<const render::SceneEdit::Range> ranges) {
        UINT64 count = 0;
        for (const auto& r : ranges)
            count += r.count;
        return count;
    };
    const UINT64 bytes = amount(change.vertices) * (sizeof(Vertex) + (baked ? sizeof(render::BakedLight) : 0)) +
                         amount(change.indices) * sizeof(uint32_t) + all.size() * sizeof(uint32_t);
    const auto staged = bytes ? context.stage(bytes) : Context::Staged{};
    const bool copies = bytes || nextVertices || nextIndices || nextBaked;
    auto* const list = copies || pictures ? &context.ahead() : nullptr;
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
        for (size_t id = 0; id < images.size(); ++id) {
            if (!replaced[id])
                continue;
            if (images[id]) {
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
    // Materials that are new, bound differently or showing a replaced image get a table
    // no submitted frame refers to.
    std::vector<UINT> offsets(materialOffset);
    offsets.resize(bindings.size(), UINT32_MAX);
    std::vector<UINT> spare(spareTables);
    UINT end = tableEnd;
    for (UINT m = 0; m < bindings.size(); ++m) {
        const bool known = m < maps.size();
        if (known && bindings[m] == maps[m] &&
            std::ranges::none_of(bindings[m], [&](unsigned id) { return replaced[id] != 0; }) &&
            (stride == 3 || (lobeBindings[m] == lobeMaps[m] &&
                             std::ranges::none_of(lobeBindings[m], [&](unsigned id) { return replaced[id] != 0; }))))
            continue;
        if (known)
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
    if (end > limit) // Tables of replaced materials stay reserved until their frames are done.
        throw std::length_error("Scene materials exceed the descriptor limit of this device");
    Descriptors nextHeap;
    if (end > heap.count()) {
        const UINT64 room = std::bit_ceil(UINT64(end));
        nextHeap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                        static_cast<UINT>(std::min<UINT64>(room, limit)));
        result.materials.resize(bindings.size());
        for (UINT m = 0; m < bindings.size(); ++m)
            result.materials[m] = m;
    }
    leaving.reserve(leaving.size() + 8 + staging.size());
    retired.reserve(retired.size() + leaving.capacity());

    // Record the copies. From here on nothing throws until all of them are in place.
    std::array<D3D12_RESOURCE_BARRIER, 4> settled{};
    UINT settling = 0;
    UINT64 at = staged.offset;
    const auto put = [&](ID3D12Resource& target, UINT64 offset, UINT64 size) {
        list->CopyBufferRegion(&target, offset, staged.buffer, at, size);
        at += size;
    };
    const auto here = [&] { return staged.data + (at - staged.offset); };
    // A buffer is in COMMON here and the copy moves it to COPY_DEST. Afterwards every buffer goes back at once.
    const auto settle = [&](Resource& target) {
        auto& barrier = settled[settling++];
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {target.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COPY_DEST,
                              D3D12_RESOURCE_STATE_COMMON};
    };
    const auto fill = [&](Resource& live, Resource& next, UINT64 used,
                          std::span<const render::SceneEdit::Range> ranges, UINT64 size, const auto& write) {
        auto& target = next ? next : live;
        bool written = false;
        if (next) {
            list->CopyBufferRegion(next.Get(), 0, live.Get(), 0, used);
            written = true;
        }
        for (const auto& r : ranges)
            if (r.count) {
                write(here(), r);
                put(*target.Get(), r.first * size, r.count * size);
                written = true;
            }
        if (written)
            settle(target);
    };
    fill(vertices, nextVertices, vertexUsed, change.vertices, sizeof(Vertex), [&](std::byte* to, auto r) {
        std::memcpy(to, scene.vertices.data() + r.first, r.count * sizeof(Vertex));
    });
    fill(indices, nextIndices, indexUsed, change.indices, sizeof(uint32_t), [&](std::byte* to, auto r) {
        std::memcpy(to, scene.indices.data() + r.first, r.count * sizeof(uint32_t));
    });
    if (baked)
        fill(baked, nextBaked, bakedView.SizeInBytes, change.vertices, sizeof(render::BakedLight),
             [&](std::byte* to, auto r) { render::detail::bakedRange(scene, r.first, {reinterpret_cast<render::BakedLight*>(to), r.count}); });
    if (nextNumbers) {
        std::memcpy(here(), all.data(), all.size() * sizeof(uint32_t));
        put(*nextNumbers.Get(), 0, all.size() * sizeof(uint32_t));
        settle(nextNumbers);
    }
    if (settling)
        list->ResourceBarrier(settling, settled.data());
    undo.context = nullptr;
    const auto adopt = [&](Resource& live, Resource& next) {
        if (!next)
            return;
        leaving.push_back({serial, live, {}, UINT32_MAX, live->GetDesc().Width});
        live = std::move(next);
        result.grew = true;
    };
    adopt(vertices, nextVertices);
    adopt(indices, nextIndices);
    adopt(baked, nextBaked);
    adopt(numbers, nextNumbers);
    if (!all.empty())
        numbersView = {numbers->GetGPUVirtualAddress(), static_cast<UINT>(all.size() * sizeof(uint32_t)), sizeof(uint32_t)};
    vertexCapacity = vertices->GetDesc().Width;
    indexCapacity = indices->GetDesc().Width;
    vbv = {vertices->GetGPUVirtualAddress(), static_cast<UINT>(vertexBytes), sizeof(Vertex)};
    ibv = {indices->GetGPUVirtualAddress(), static_cast<UINT>(indexBytes), DXGI_FORMAT_R32_UINT};
    if (baked) {
        bakedCapacity = baked->GetDesc().Width;
        bakedView = {baked->GetGPUVirtualAddress(), static_cast<UINT>(bakedBytes), sizeof(render::BakedLight)};
    }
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
        sourceFormatList.resize(textureInfo.size());
        for (size_t i = 0; i < textureInfo.size(); ++i)
            sourceFormatList[i] = textureInfo[i].sourceFormat;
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
    maps = bindings;
    lobeMaps = lobeBindings;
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

} // namespace engine::gpu::d3d12
