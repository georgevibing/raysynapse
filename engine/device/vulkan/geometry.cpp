// SPDX-License-Identifier: MIT
#include "geometry.hpp"
#include "lobes.hpp"
#include "../passes/stream.hpp"
#include "../transcode.hpp"
#include <algorithm>
#include <bit>
#include <cstring>

namespace engine::gpu::vk {
namespace st = passes::stream;
namespace {
constexpr auto editableUsage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
constexpr auto vertexUsage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | editableUsage;
constexpr auto indexUsage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | editableUsage;
constexpr size_t maxDeferredBytes = 4u << 20;

struct BounceSky {
    uint32_t bounce;
    float sky;
};
using Lamps = decltype(render::BakedLight::lamps);
static_assert(sizeof(BounceSky) == 8 && sizeof(Lamps) == 4);
constexpr auto white = render::BakedLight{}.lamps;

bool allOpen(const render::Scene& scene, size_t first, size_t count) {
    bool open = true;
    render::detail::writeBaked(scene, first, count, [&](size_t, std::span<const render::BakedLight> rows) {
        open = open && std::ranges::all_of(rows, [](const auto& row) { return row.lamps == white; });
    });
    return open;
}

// Pack in bounded blocks, including when a single dense span covers the whole scene.
template <class T, class Sink>
void splitRowsTo(Sink&& sink, size_t offset, const render::Scene& scene, size_t first, size_t count) {
    std::array<T, 1024> scratch;
    render::detail::writeBaked(scene, first, count, [&](size_t at, std::span<const render::BakedLight> rows) {
        while (!rows.empty()) {
            const size_t n = std::min(rows.size(), scratch.size());
            for (size_t i = 0; i < n; ++i) {
                if constexpr (std::is_same_v<T, Lamps>)
                    scratch[i] = rows[i].lamps;
                else
                    scratch[i] = {rows[i].bounce, rows[i].sky};
            }
            sink(scratch.data(), n * sizeof(T), offset + (at - first) * sizeof(T));
            rows = rows.subspan(n);
            at += n;
        }
    });
}

// Decode only the requested rows. The callback uses absolute vertex IDs,
// while each edit occupies a separate range in the staging buffer.
template <class Sink>
void writeBakedRowsTo(Sink&& sink, size_t offset, const render::Scene& scene, size_t first, size_t count) {
    render::detail::writeBaked(scene, first, count, [&](size_t at, std::span<const render::BakedLight> rows) {
        sink(rows.data(), rows.size_bytes(), offset + (at - first) * sizeof(render::BakedLight));
    });
}

template <class T>
void splitRows(Buffer& buffer, size_t offset, const render::Scene& scene, size_t first, size_t count) {
    splitRowsTo<T>([&](const void* src, size_t n, size_t at) { buffer.write(src, n, at); }, offset, scene,
                   first, count);
}

void writeBakedRows(Buffer& buffer, size_t offset, const render::Scene& scene, size_t first, size_t count) {
    writeBakedRowsTo([&](const void* src, size_t n, size_t at) { buffer.write(src, n, at); }, offset, scene,
                     first, count);
}

bool isRgba1x1(const render::Scene& scene, unsigned id, std::array<uint8_t, 4> pixel) {
    if (id >= scene.textures.size())
        return false;
    const auto& t = scene.textures[id];
    return t.format == render::Format::rgba8 && t.width == 1 && t.height == 1 && t.levels == 1 &&
           std::ranges::equal(t.bytes, pixel);
}

bool isLobeDirection1x1(const render::Scene& scene, unsigned id) {
    if (id >= scene.textures.size())
        return false;
    const auto& t = scene.textures[id];
    static const auto bytes = render::lobeDirectionBytes();
    return t.format == render::Format::rgba16f && t.width == 1 && t.height == 1 && t.levels == 1 &&
           t.bytes == bytes;
}

unsigned findRgba1x1(const render::Scene& scene, std::array<uint8_t, 4> pixel) {
    for (unsigned i = 0; i < scene.textures.size(); ++i)
        if (isRgba1x1(scene, i, pixel))
            return i;
    throw std::invalid_argument("Keep the white and flat fallback maps the device appended");
}

unsigned findLobeDirection1x1(const render::Scene& scene) {
    for (unsigned i = 0; i < scene.textures.size(); ++i)
        if (isLobeDirection1x1(scene, i))
            return i;
    return UINT32_MAX;
}
} // namespace

Geometry::Geometry(Context& context, render::Scene& scene, const Config& config, const Quality* quality)
    : owner(context), skin(scene), draws(scene.draws), source(scene) {
    vertexBytes = scene.vertices.size() * sizeof(render::Vertex);
    indexBytes = scene.indices.size() * sizeof(uint32_t);
    if (draws.size() > context.properties.limits.maxStorageBufferRange / sizeof(render::Instance) ||
        scene.materials.size() > UINT32_MAX / 3 || scene.indices.size() > UINT32_MAX ||
        scene.vertices.size() > UINT32_MAX)
        throw std::length_error("Scene exceeds Vulkan geometry or descriptor limits");
    runs = scene.instanceRuns;
    for (const auto& draw : draws) {
        if (draw.material >= scene.materials.size() || draw.node >= scene.nodes.size() ||
            draw.firstIndex > scene.indices.size() ||
            draw.indexCount > scene.indices.size() - draw.firstIndex)
            throw std::invalid_argument("Vulkan draw references a missing material, node or index range");
    }
    for (const auto index : scene.indices)
        if (index >= scene.vertices.size())
            throw std::invalid_argument("Vulkan index references a missing vertex");
    twoSided.reserve(scene.materials.size());
    for (const auto& material : scene.materials)
        twoSided.push_back(material.doubleSided);
    maps = render::bindMaterials(scene);
    fallbackWhite = findRgba1x1(scene, {255, 255, 255, 255});
    fallbackFlat = findRgba1x1(scene, {128, 128, 255, 255});
    materials = descriptorLayout(context.device,
                                 {{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_SHADER_STAGE_FRAGMENT_BIT},
                                  {1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_SHADER_STAGE_FRAGMENT_BIT},
                                  {2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_SHADER_STAGE_FRAGMENT_BIT}});
    textures = TextureSet(context, scene, config);
    // Empty scenes still need valid descriptor ranges and index/vertex bindings.
    auto uploadMapped = [&](auto& records, VkBufferUsageFlags bufferUsage) {
        const auto bytes = std::as_bytes(std::span(records));
        Buffer buffer(context, std::max<size_t>(4, bytes.size()), bufferUsage);
        if (!bytes.empty())
            buffer.write(bytes.data(), bytes.size());
        return buffer;
    };
    const auto& limits = context.properties.limits;
    const bool direct = quality && detail::fitsSkinOutput(quality->skinning,
                                                          limits.minStorageBufferOffsetAlignment,
                                                          limits.maxStorageBufferRange);
    VkBufferUsageFlags usage = vertexUsage | RayDevice::input(context.rayQueries);
    if (direct)
        usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    {
        const auto bytes = std::as_bytes(std::span(scene.vertices));
        const auto size = std::max<size_t>(4, bytes.size());
        const auto placement = vertexPlacement(context, size);
        vertices = Buffer(context, size, usage, placement);
        if (!bytes.empty()) {
            if (vertices.hostMapped())
                vertices.write(bytes.data(), bytes.size());
            else {
                Buffer staging(context, (std::min)(VkDeviceSize(bytes.size()), maxStagingBytes),
                               VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
                copyBuffer(context, staging, vertices, 0, bytes);
            }
        }
    }
    indices = uploadMapped(scene.indices, indexUsage | RayDevice::input(context.rayQueries));
    if (quality && quality->computeBend)
        deformation = std::make_unique<Deform>(context, config, skin);
    if (quality && quality->bakedLight) {
        // Match the native split threshold. The pipeline layout stays fixed
        // when an edit later changes the lamp stride from zero to four.
        const auto count = scene.vertices.size();
        context.splitLamps = context.dynamicStride() && count >= 65536 && allOpen(scene, 0, count);
        bakedBytes = count * (context.splitLamps ? sizeof(BounceSky) : sizeof(render::BakedLight));
        baked = Buffer(context, std::max<size_t>(4, bakedBytes), vertexUsage);
        if (context.splitLamps) {
            splitRows<BounceSky>(baked, 0, scene, 0, count);
            lampBytes = sizeof(Lamps);
            lamps = Buffer(context, lampBytes, vertexUsage);
            lamps.write(white.data(), sizeof(white));
        } else
            writeBakedRows(baked, 0, scene, 0, count);
    }
    instances = Buffer(context, std::max<size_t>(1, draws.size()) * sizeof(render::Instance),
                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    original = bind(context, nullptr, config);
}

void Geometry::rememberLobes(const render::Scene& scene) {
    fallbackDirection = findLobeDirection1x1(scene);
    lobeKeys.resize(scene.materials.size());
    for (size_t i = 0; i < scene.materials.size(); ++i)
        lobeKeys[i] = {scene.materials[i].lobes.maps(), scene.materials[i].lobes.active()};
}

void Geometry::flush() {
    flushBatches(nullptr, nullptr);
}

Buffer& Geometry::editTarget(PendingWrite::Target which) {
    return which == PendingWrite::Target::vertices  ? vertices
           : which == PendingWrite::Target::indices ? indices
           : which == PendingWrite::Target::baked   ? baked
                                                    : lamps;
}

void Geometry::flushBatches(const PendingBatch* extra, Buffer* externalStaging) {
    const bool hasExtra = extra && !extra->data.empty() && !extra->ops.empty();
    if (pending.empty() && !hasExtra)
        return;
    size_t total = 0;
    bool anyLocal = false;
    const auto inspect = [&](const PendingBatch& batch) {
        st::checkStaging(total, batch.data.size(), SIZE_MAX);
        total += batch.data.size();
        for (const auto& op : batch.ops)
            if (op.bytes && !editTarget(op.target).hostMapped())
                anyLocal = true;
    };
    for (const auto& batch : pending)
        inspect(batch);
    if (hasExtra)
        inspect(*extra);
    if (!total) {
        acceptedEdits();
        return;
    }
    if (!anyLocal) {
        const auto applyDirect = [&](const PendingBatch& batch) {
            for (const auto& op : batch.ops)
                if (op.bytes)
                    editTarget(op.target).write(batch.data.data() + op.srcOffset, op.bytes, op.dstOffset);
        };
        for (const auto& batch : pending)
            applyDirect(batch);
        if (hasExtra)
            applyDirect(*extra);
        acceptedEdits();
        return;
    }
    // Allocate staging before mutating GPU buffers or clearing pending so OOM leaves state intact.
    Buffer ownedStaging;
    Buffer* staging = externalStaging && externalStaging->buffer && externalStaging->size >= total
                          ? externalStaging
                          : nullptr;
    if (!staging) {
        ownedStaging = Buffer(owner, total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        staging = &ownedStaging;
    }
    stageEdits(*staging, extra);
    WaitGuard guard{owner};
    const auto cmd = owner.begin();
    copyEdits(cmd, *staging, extra);
    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    ready.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1,
                         &ready, 0, nullptr, 0, nullptr);
    guard.armed = true;
    owner.submit();
    acceptedEdits();
    guard.armed = false;
    owner.wait();
}

void Geometry::stageEdits(Buffer& staging, const PendingBatch* extra) {
    size_t cursor = 0;
    const auto packBatch = [&](const PendingBatch& batch) {
        if (!batch.data.empty()) {
            st::checkStaging(cursor, batch.data.size(), staging.buffer ? staging.size : 0);
            for (const auto& op : batch.ops) {
                const auto& target = editTarget(op.target);
                const rhi::CopyRegion copy{op.srcOffset, op.dstOffset, op.bytes};
                if (!target.buffer || target.buffer == staging.buffer || !copy.fits(batch.data.size(), target.size))
                    throw std::length_error("Invalid staged Vulkan scene edit");
            }
            staging.write(batch.data.data(), batch.data.size(), cursor);
            cursor += batch.data.size();
        }
    };
    for (const auto& batch : pending)
        packBatch(batch);
    if (extra)
        packBatch(*extra);
}

void Geometry::copyEdits(VkCommandBuffer cmd, const Buffer& staging, const PendingBatch* extra) {
    VkMemoryBarrier order{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    order.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    order.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    size_t base = 0;
    const auto emitBatch = [&](size_t index, const PendingBatch& batch) {
        if (index)
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1,
                                 &order, 0, nullptr, 0, nullptr);
        for (const auto& op : batch.ops) {
            if (!op.bytes)
                continue;
            const VkBufferCopy copy{base + op.srcOffset, op.dstOffset, op.bytes};
            vkCmdCopyBuffer(cmd, staging.buffer, editTarget(op.target).buffer, 1, &copy);
        }
        base += batch.data.size();
    };
    for (size_t i = 0; i < pending.size(); ++i)
        emitBatch(i, pending[i]);
    if (extra)
        emitBatch(pending.size(), *extra);
}

Geometry::Bindings Geometry::bind(Context& context, std::span<const render::MaterialMaps> materialMaps,
                                  const TextureSet& textureSet, const detail::MapSet* plan,
                                  const Config& config, std::span<const VkImageView> monitors) const {
    Bindings next;
    if (materialMaps.empty())
        return next;
    const auto d = context.device;
    if (plan && !plan->images.empty()) {
        (void)detail::measureResolvedMapSet(*plan, textureSet.stats.support, "Vulkan setMaterialMaps");
        next.overlays = TextureSet(context, plan->images, config);
    }
    const auto count = uint32_t(materialMaps.size());
    next.pool = descriptorPool(d, count, {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 3 * count}});
    std::vector<VkDescriptorSetLayout> layouts(count, materials);
    next.sets.resize(count);
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = next.pool;
    alloc.descriptorSetCount = count;
    alloc.pSetLayouts = layouts.data();
    check(vkAllocateDescriptorSets(d, &alloc, next.sets.data()), "Allocate Vulkan material descriptor sets");
    std::vector<VkDescriptorImageInfo> infos(size_t(count) * 3);
    std::vector<VkWriteDescriptorSet> writes(size_t(count) * 3);
    for (size_t i = 0; i < count; ++i) {
        for (unsigned j = 0; j < 3; ++j) {
            VkImageView view = textureSet.images.at(materialMaps[i][j]).view();
            if (plan && plan->table[i * 3 + j] != UINT32_MAX)
                view = next.overlays.images.at(plan->table[i * 3 + j]).view();
            if (!j && !monitors.empty() && monitors[i])
                view = monitors[i];
            const size_t k = i * 3 + j;
            infos[k] = {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            writes[k] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr,   next.sets[i], j,      0, 1,
                         VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,       &infos[k], nullptr,      nullptr};
        }
    }
    vkUpdateDescriptorSets(d, uint32_t(writes.size()), writes.data(), 0, nullptr);
    return next;
}

Geometry::Bindings Geometry::bind(Context& context, const detail::MapSet* plan, const Config& config,
                                  std::span<const VkImageView> monitors) const {
    return bind(context, maps, textures, plan, config, monitors);
}

void Geometry::updateBindings(Context& context, const Bindings& target, std::span<const unsigned> dirty,
                              std::span<const VkImageView> monitors) const {
    if (dirty.empty() || target.sets.empty())
        return;
    const auto d = context.device;
    constexpr size_t chunk = 32;
    std::array<VkDescriptorImageInfo, chunk * 3> infos{};
    std::array<VkWriteDescriptorSet, chunk * 3> writes{};
    for (size_t base = 0; base < dirty.size(); base += chunk) {
        const size_t count = std::min(chunk, dirty.size() - base);
        for (size_t idx = 0; idx < count; ++idx) {
            const auto m = dirty[base + idx];
            const auto set = target.sets[m];
            for (unsigned j = 0; j < 3; ++j) {
                VkImageView view = textures.images[maps[m][j]].view();
                if (!j && !monitors.empty() && monitors[m])
                    view = monitors[m];
                const size_t k = idx * 3 + j;
                infos[k] = {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                writes[k] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr,   set,     j,      0, 1,
                             VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,       &infos[k], nullptr, nullptr};
            }
        }
        vkUpdateDescriptorSets(d, uint32_t(count * 3), writes.data(), 0, nullptr);
    }
}

void Geometry::upload(std::span<const render::Instance> values) {
    const st::Frame frame(skin, values, draws.size(), vertices.size, instances.size);
    const auto& ranges = frame.skin;
    if (vertices.hostMapped()) {
        for (const auto& range : ranges)
            vertices.write(range.bytes.data(), range.bytes.size(), range.offset);
    } else if (ranges.bytes) {
        const auto stagingSize = (std::min)(VkDeviceSize(ranges.bytes), maxStagingBytes);
        if (!skinStaging.buffer || skinStaging.size < stagingSize)
            skinStaging = Buffer(owner, stagingSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        StagedStream stream{owner, skinStaging, vertices};
        for (const auto& range : ranges)
            stream.write(range.bytes.data(), range.bytes.size(), range.offset);
        stream.flush();
    }
    if (!frame.instances.empty())
        instances.write(frame.instances.data(), frame.instances.size_bytes());
}

void Geometry::use(VkCommandBuffer cmd) const {
    if (deformation)
        deformation->encode(cmd, vertices);
    bindMesh(cmd);
}

void Geometry::bindMesh(VkCommandBuffer cmd) const {
    owner.bindVertex(cmd, 0, vertices.buffer, 0, sizeof(render::Vertex));
    vkCmdBindIndexBuffer(cmd, indices.buffer, 0, VK_INDEX_TYPE_UINT32);
}

void Geometry::bindLight(VkCommandBuffer cmd) const {
    if (!baked.buffer)
        return;
    owner.bindVertex(cmd, 2, baked.buffer, 0, lamps.buffer ? sizeof(BounceSky) : sizeof(render::BakedLight));
    if (lamps.buffer)
        owner.bindVertex(cmd, 3, lamps.buffer, 0, lampBytes == sizeof(Lamps) ? 0 : sizeof(Lamps));
}

namespace {
std::vector<VkBufferCopy> ranges(const st::Copies& copies) {
    std::vector<VkBufferCopy> result;
    result.reserve(copies.count());
    copies.each([&](auto, rhi::CopyRegion region) {
        result.push_back({region.source, region.destination, region.bytes});
    });
    return result;
}
} // namespace

SceneUpdate::SceneUpdate(Context& ctx, Geometry& current, render::Scene& sourceScene,
                         const render::SceneEdit& edit, const Quality& quality, const Config& config)
    : context(ctx), old(current), scene(sourceScene), nextSkin(current.skin), levelsOnly(edit.levelsOnly) {
    const st::Edit patch(scene, edit,
                         {old.vertexBytes / sizeof(render::Vertex), old.indexBytes / sizeof(uint32_t),
                          old.draws.size(), old.maps.size(), old.textures.images.size()});
    nextVertexBytes = size_t(patch.vertexBytes);
    nextIndexBytes = size_t(patch.indexBytes);
    if (scene.draws.size() > ctx.properties.limits.maxStorageBufferRange / sizeof(render::Instance) ||
        scene.materials.size() > UINT32_MAX / 3)
        throw std::length_error("Scene exceeds Vulkan geometry or descriptor limits");
    // Pipeline::edit already checked the scene topology before calling store.
    if (!levelsOnly)
        nextSkin.rebind();

    const auto bakedStride = quality.bakedLight ? (old.lampBytes ? sizeof(BounceSky) : sizeof(render::BakedLight)) : 0;
    const bool varying = quality.bakedLight && old.lampBytes &&
        (old.lampBytes > sizeof(Lamps) || std::ranges::any_of(patch.vertices, [&](auto r) {
            return !allOpen(scene, r.first, r.count);
        }));
    if (quality.bakedLight) {
        nextBakedBytes = scene.vertices.size() * bakedStride;
        if (old.lampBytes)
            nextLampBytes = (varying ? scene.vertices.size() : 1) * sizeof(Lamps);
    }
    const st::Uploads layout(patch, bakedStride, varying ? sizeof(Lamps) : 0);
    vertexCopies = ranges(layout.vertices);
    indexCopies = ranges(layout.indices);
    bakedCopies = ranges(layout.baked);
    lampCopies = ranges(layout.lamps);
    const auto vertexUploadBytes = size_t(layout.vertices.bytes());
    const auto bytes = size_t(layout.bytes);
    storage.uploaded = bytes;

    const bool editTextures = !edit.textures.empty();
    unsigned fallbackWhite = old.fallbackWhite;
    unsigned fallbackFlat = old.fallbackFlat;
    if (editTextures || !isRgba1x1(scene, fallbackWhite, {255, 255, 255, 255}) ||
        !isRgba1x1(scene, fallbackFlat, {128, 128, 255, 255})) {
        fallbackWhite = findRgba1x1(scene, {255, 255, 255, 255});
        fallbackFlat = findRgba1x1(scene, {128, 128, 255, 255});
    }
    nextFallbackWhite = fallbackWhite;
    nextFallbackFlat = fallbackFlat;
    materialsGrew = scene.materials.size() > old.maps.size();
    for (size_t m = 0; m < scene.materials.size(); ++m) {
        const auto& mat = scene.materials[m];
        for (const int index : {mat.albedo, mat.normal, mat.orm})
            if (index < -1 || (index >= 0 && size_t(index) >= scene.textures.size()))
                throw std::invalid_argument("Invalid material texture");
        const render::MaterialMaps row{mat.albedo < 0 ? fallbackWhite : unsigned(mat.albedo),
                                       mat.normal < 0 ? fallbackFlat : unsigned(mat.normal),
                                       mat.orm < 0 ? fallbackWhite : unsigned(mat.orm)};
        const bool grown = m >= old.maps.size();
        const bool changed = grown || row != old.maps[m];
        if (changed) {
            if (nextMaps.empty()) {
                nextMaps = old.maps;
                nextMaps.resize(scene.materials.size());
            }
            nextMaps[m] = row;
        }
        if (patch.dirty(m, old.maps, row))
            dirtyMaterials.push_back(unsigned(m));
    }

    if (quality.lobes) {
        const bool fallbacksOk = !editTextures && old.lobes &&
                                 old.lobeKeys.size() == scene.materials.size() &&
                                 fallbackWhite == old.fallbackWhite && fallbackFlat == old.fallbackFlat &&
                                 isLobeDirection1x1(scene, old.fallbackDirection);
        if (!fallbacksOk) {
            lobesDirty = true;
            if (editTextures && old.lobes && old.lobeKeys.size() == scene.materials.size() &&
                fallbackWhite == old.fallbackWhite && fallbackFlat == old.fallbackFlat &&
                old.fallbackDirection != UINT32_MAX && findLobeDirection1x1(scene) == old.fallbackDirection &&
                !patch.replaced(fallbackWhite) && !patch.replaced(fallbackFlat) &&
                !patch.replaced(old.fallbackDirection)) {
                lobesDirty = false;
                for (size_t m = 0; m < scene.materials.size(); ++m) {
                    const Geometry::LobeKey key{scene.materials[m].lobes.maps(),
                                                scene.materials[m].lobes.active()};
                    if (key != old.lobeKeys[m]) {
                        lobesDirty = true;
                        break;
                    }
                    if (key.active) {
                        for (const int id : key.maps)
                            if (id >= 0 && (size_t(id) >= scene.textures.size() || patch.replaced(unsigned(id)))) {
                                lobesDirty = true;
                                break;
                            }
                        if (lobesDirty)
                            break;
                    }
                }
            }
        } else {
            for (size_t m = 0; m < scene.materials.size(); ++m) {
                const Geometry::LobeKey key{scene.materials[m].lobes.maps(),
                                            scene.materials[m].lobes.active()};
                if (key != old.lobeKeys[m]) {
                    lobesDirty = true;
                    break;
                }
            }
        }
    }

    if (editTextures)
        nextTextures = old.textures.edit(ctx, scene, config, edit.textures, storage.uploaded);
    if (quality.lobes && lobesDirty) {
        nextLobes = std::make_shared<LobeMaps>(ctx, scene, textures(), config, old.lobes.get());
        nextFallbackDirection = findLobeDirection1x1(scene);
        nextLobeKeys.resize(scene.materials.size());
        for (size_t m = 0; m < scene.materials.size(); ++m)
            nextLobeKeys[m] = {scene.materials[m].lobes.maps(), scene.materials[m].lobes.active()};
    }
    if (materialsGrew)
        nextOriginal = old.bind(ctx, maps(), textures(), nullptr, config);

    const auto grow = [&](Buffer& buffer, const Buffer& prior, size_t used, size_t required,
                          VkBufferUsageFlags usage, bool allowLocal = false) {
        const auto plan = st::growth(used, required, prior.size);
        if (plan.replace) {
            // A little spare room avoids reallocating for each appended mesh.
            const auto wanted = std::bit_ceil(required);
            const auto capacity = wanted > required + required / 2 ? required : wanted;
            const auto placement = allowLocal ? vertexPlacement(ctx, capacity) : Buffer::Placement::mapped;
            buffer = Buffer(ctx, capacity, usage, placement);
            storage.grew = true;
        }
        return plan.prefix({std::uint64_t(prior.buffer), prior.size}, {std::uint64_t(buffer.buffer), buffer.size});
    };
    prefix.vertices = grow(nextVertices, old.vertices, old.vertexBytes, nextVertexBytes,
                           vertexUsage | RayDevice::input(ctx.rayQueries), true);
    prefix.indices = grow(nextIndices, old.indices, old.indexBytes, nextIndexBytes,
                          indexUsage | RayDevice::input(ctx.rayQueries));
    prefix.baked = grow(nextBaked, old.baked, old.bakedBytes, nextBakedBytes, vertexUsage);
    prefix.lamps = grow(nextLamps, old.lamps, old.lampBytes, nextLampBytes, vertexUsage);
    const auto instanceBytes = scene.draws.size() * sizeof(render::Instance);
    if (instanceBytes > old.instances.size) {
        const auto wanted = std::bit_ceil(instanceBytes);
        const auto capacity = wanted > instanceBytes + instanceBytes / 2 ? instanceBytes : wanted;
        const auto maxRange = size_t(ctx.properties.limits.maxStorageBufferRange);
        nextInstances = Buffer(ctx, std::min(capacity, maxRange), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        storage.grew = true;
    }
    storage.reserved = (nextVertices.buffer ? nextVertices.size : old.vertices.size) +
                       (nextIndices.buffer ? nextIndices.size : old.indices.size) +
                       (nextBaked.buffer ? nextBaked.size : old.baked.size) +
                       (nextLamps.buffer ? nextLamps.size : old.lamps.size);
    storage.grew |= materialsGrew || textures().images.size() > old.textures.images.size();

    moved = nextVertices.buffer || nextIndices.buffer || nextBaked.buffer || nextLamps.buffer;
    waitRequired = moved || texturesChanged() || !dirtyMaterials.empty() || lobesDirty || instancesGrew() ||
                   (bytes && old.pendingBytes + bytes > maxDeferredBytes);
    if (!waitRequired) {
        const bool idle = ctx.finished();
        if ((!idle || (!old.vertices.hostMapped() && (!vertexCopies.empty() || !old.pending.empty()))) &&
            bytes) {
            defer = true;
            deferred.data.resize(bytes);
            deferred.ops.reserve(vertexCopies.size() + indexCopies.size() + bakedCopies.size() +
                                 lampCopies.size());
            const auto stageRaw = [&](Geometry::PendingWrite::Target target, const auto& data,
                                      const auto& copies) {
                const auto source = std::as_bytes(std::span(data));
                for (const auto& copy : copies) {
                    std::memcpy(deferred.data.data() + size_t(copy.srcOffset),
                                source.data() + size_t(copy.dstOffset), size_t(copy.size));
                    deferred.ops.push_back(
                        {target, size_t(copy.srcOffset), size_t(copy.dstOffset), size_t(copy.size)});
                }
            };
            stageRaw(Geometry::PendingWrite::Target::vertices, scene.vertices, vertexCopies);
            stageRaw(Geometry::PendingWrite::Target::indices, scene.indices, indexCopies);
            const auto stageMem = [&](const void* src, size_t n, size_t at) {
                std::memcpy(deferred.data.data() + at, src, n);
            };
            for (const auto& copy : bakedCopies) {
                if (old.lampBytes)
                    splitRowsTo<BounceSky>(stageMem, size_t(copy.srcOffset), scene,
                                           size_t(copy.dstOffset) / sizeof(BounceSky),
                                           size_t(copy.size) / sizeof(BounceSky));
                else
                    writeBakedRowsTo(stageMem, size_t(copy.srcOffset), scene,
                                     size_t(copy.dstOffset) / sizeof(render::BakedLight),
                                     size_t(copy.size) / sizeof(render::BakedLight));
                deferred.ops.push_back({Geometry::PendingWrite::Target::baked, size_t(copy.srcOffset),
                                        size_t(copy.dstOffset), size_t(copy.size)});
            }
            for (const auto& copy : lampCopies) {
                splitRowsTo<Lamps>(stageMem, size_t(copy.srcOffset), scene,
                                   size_t(copy.dstOffset) / sizeof(Lamps), size_t(copy.size) / sizeof(Lamps));
                deferred.ops.push_back({Geometry::PendingWrite::Target::lamps, size_t(copy.srcOffset),
                                        size_t(copy.dstOffset), size_t(copy.size)});
            }
        }
    }
    const auto pack = [&](const auto& data, const auto& copies) {
        const auto source = std::as_bytes(std::span(data));
        for (const auto& copy : copies)
            uploads.write(source.data() + copy.dstOffset, size_t(copy.size), size_t(copy.srcOffset));
    };
    if (moved && bytes) {
        uploads = Buffer(ctx, (std::min)(VkDeviceSize(bytes), maxStagingBytes),
                         VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        if (bytes <= size_t(uploads.size)) {
            pack(scene.vertices, vertexCopies);
            pack(scene.indices, indexCopies);
            // Missing bake entries are neutral light. A shortened stream must
            // overwrite any old values for every vertex in the dirty range.
            for (const auto& copy : bakedCopies)
                if (old.lampBytes)
                    splitRows<BounceSky>(uploads, size_t(copy.srcOffset), scene,
                                         size_t(copy.dstOffset) / sizeof(BounceSky),
                                         size_t(copy.size) / sizeof(BounceSky));
                else
                    writeBakedRows(uploads, size_t(copy.srcOffset), scene,
                                   size_t(copy.dstOffset) / sizeof(render::BakedLight),
                                   size_t(copy.size) / sizeof(render::BakedLight));
            for (const auto& copy : lampCopies)
                splitRows<Lamps>(uploads, size_t(copy.srcOffset), scene, size_t(copy.dstOffset) / sizeof(Lamps),
                                 size_t(copy.size) / sizeof(Lamps));
            packedUploads = true;
        }
    } else if (!moved && !defer && vertexUploadBytes && !old.vertices.hostMapped()) {
        uploads = Buffer(ctx, (std::min)(VkDeviceSize(vertexUploadBytes), maxStagingBytes),
                         VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        if (vertexUploadBytes <= size_t(uploads.size)) {
            pack(scene.vertices, vertexCopies);
            packedUploads = true;
        }
    }
    if (!defer && !old.vertices.hostMapped() && old.pendingBytes) {
        bool pendingHasVertices = false;
        for (const auto& batch : old.pending)
            for (const auto& op : batch.ops)
                if (op.bytes && op.target == Geometry::PendingWrite::Target::vertices)
                    pendingHasVertices = true;
        if (pendingHasVertices && (!uploads.buffer || packedUploads || uploads.size < old.pendingBytes))
            flushStaging = Buffer(ctx, old.pendingBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    }

    // Reserve host containers before commit so in-place metadata updates cannot throw.
    if (!levelsOnly) {
        old.draws.reserve(scene.draws.size());
        old.twoSided.reserve(scene.materials.size());
    }
    if (defer)
        old.pending.reserve(old.pending.size() + 1);
}

void SceneUpdate::commit(bool waited) {
    auto* pendingStage = flushStaging.buffer                          ? &flushStaging
                         : uploads.buffer && !packedUploads           ? &uploads
                                                                      : nullptr;
    const auto writeVertices = [&](Buffer& dstVertices) {
        if (vertexCopies.empty())
            return;
        const auto source = std::as_bytes(std::span(scene.vertices));
        if (dstVertices.hostMapped()) {
            for (const auto& copy : vertexCopies)
                dstVertices.write(source.data() + copy.dstOffset, size_t(copy.size), size_t(copy.dstOffset));
            return;
        }
        StagedStream stream{context, uploads, dstVertices};
        for (const auto& copy : vertexCopies)
            stream.write(source.data() + copy.dstOffset, size_t(copy.size), size_t(copy.dstOffset));
        stream.flush();
    };
    const auto writeMappedTail = [&](Buffer& dstIndices, Buffer& dstBaked, Buffer& dstLamps) {
        if (!indexCopies.empty()) {
            const auto source = std::as_bytes(std::span(scene.indices));
            for (const auto& copy : indexCopies)
                dstIndices.write(source.data() + copy.dstOffset, size_t(copy.size), size_t(copy.dstOffset));
        }
        for (const auto& copy : bakedCopies)
            if (old.lampBytes)
                splitRows<BounceSky>(dstBaked, size_t(copy.dstOffset), scene,
                                     size_t(copy.dstOffset) / sizeof(BounceSky),
                                     size_t(copy.size) / sizeof(BounceSky));
            else
                writeBakedRows(dstBaked, size_t(copy.dstOffset), scene,
                               size_t(copy.dstOffset) / sizeof(render::BakedLight),
                               size_t(copy.size) / sizeof(render::BakedLight));
        for (const auto& copy : lampCopies)
            splitRows<Lamps>(dstLamps, size_t(copy.dstOffset), scene, size_t(copy.dstOffset) / sizeof(Lamps),
                             size_t(copy.size) / sizeof(Lamps));
    };
    if (moved) {
        if (!waited)
            context.wait();
        old.flushBatches(nullptr, pendingStage);
        {
            WaitGuard guard{context};
            const auto cmd = context.begin();
            const auto copy = [&](const Buffer& from, const Buffer& to, VkDeviceSize bytes) {
                if (!to.buffer || !bytes)
                    return;
                const VkBufferCopy whole{0, 0, bytes};
                vkCmdCopyBuffer(cmd, from.buffer, to.buffer, 1, &whole);
            };
            // Growth preserves the previous device data, including an unchanged
            // skin and elements the caller deliberately left out of this edit.
            VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            ready.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            ready.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
            const auto order = [&] {
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1,
                                     &ready, 0, nullptr, 0, nullptr);
            };
            order();
            copy(old.vertices, nextVertices, prefix.vertices);
            copy(old.indices, nextIndices, prefix.indices);
            copy(old.baked, nextBaked, prefix.baked);
            // Promotion must preserve the previous white masks, even for
            // rows modified on the CPU but omitted from this edit.
            if (prefix.lamps == sizeof(Lamps))
                vkCmdFillBuffer(cmd, nextLamps.buffer, 0, VK_WHOLE_SIZE, UINT32_MAX);
            else
                copy(old.lamps, nextLamps, prefix.lamps);
            if (packedUploads) {
                order();
                const auto patch = [&](const Buffer& prior, const Buffer& larger, const auto& copies) {
                    if (!copies.empty())
                        vkCmdCopyBuffer(cmd, uploads.buffer, larger.buffer ? larger.buffer : prior.buffer,
                                        uint32_t(copies.size()), copies.data());
                };
                patch(old.vertices, nextVertices, vertexCopies);
                patch(old.indices, nextIndices, indexCopies);
                patch(old.baked, nextBaked, bakedCopies);
                patch(old.lamps, nextLamps, lampCopies);
            }
            ready.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1,
                                 &ready, 0, nullptr, 0, nullptr);
            guard.armed = true;
            context.submit();
            guard.armed = false;
            context.wait();
        }
        if (uploads.buffer && !packedUploads) {
            writeVertices(nextVertices.buffer ? nextVertices : old.vertices);
            writeMappedTail(nextIndices.buffer ? nextIndices : old.indices,
                            nextBaked.buffer ? nextBaked : old.baked,
                            nextLamps.buffer ? nextLamps : old.lamps);
        }
        if (nextVertices.buffer)
            old.vertices = std::move(nextVertices);
        if (nextIndices.buffer)
            old.indices = std::move(nextIndices);
        if (nextBaked.buffer)
            old.baked = std::move(nextBaked);
        if (nextLamps.buffer)
            old.lamps = std::move(nextLamps);
    } else if (defer && !waited) {
        old.pendingBytes += deferred.data.size();
        old.pending.push_back(std::move(deferred));
    } else if (defer) {
        old.flushBatches(&deferred, nullptr);
    } else if (!vertexCopies.empty() || !indexCopies.empty() || !bakedCopies.empty() || !lampCopies.empty()) {
        if (!waited)
            context.wait();
        old.flushBatches(nullptr, pendingStage);
        if (packedUploads)
            copyBufferRegions(context, uploads, old.vertices, vertexCopies);
        else
            writeVertices(old.vertices);
        writeMappedTail(old.indices, old.baked, old.lamps);
    } else if (waited) {
        old.flushBatches(nullptr, pendingStage);
    }

    if (nextInstances.buffer)
        old.instances = std::move(nextInstances);
    old.vertexBytes = nextVertexBytes;
    old.indexBytes = nextIndexBytes;
    old.bakedBytes = nextBakedBytes;
    old.lampBytes = nextLampBytes;
    old.fallbackWhite = nextFallbackWhite;
    old.fallbackFlat = nextFallbackFlat;
    if (nextTextures)
        old.textures = std::move(*nextTextures);
    if (!nextMaps.empty())
        old.maps = std::move(nextMaps);
    if (materialsGrew)
        old.original = std::move(nextOriginal);
    else if (!dirtyMaterials.empty())
        old.updateBindings(context, old.original, dirtyMaterials);
    if (lobesDirty) {
        old.lobes = std::move(nextLobes);
        old.lobeKeys = std::move(nextLobeKeys);
        old.fallbackDirection = nextFallbackDirection;
    }
    if (!levelsOnly) {
        old.skin.rebind();
        old.draws.assign(scene.draws.begin(), scene.draws.end());
        old.runs = scene.instanceRuns;
        old.twoSided.resize(scene.materials.size());
        for (size_t i = 0; i < scene.materials.size(); ++i)
            old.twoSided[i] = scene.materials[i].doubleSided;
    }
}
} // namespace engine::gpu::vk
