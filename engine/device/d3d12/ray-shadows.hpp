// SPDX-License-Identifier: MIT
#pragma once
// Ray-traced shadows of the D3D12 Pipeline, with Quality::rayShadows only. Compute between the depth of a view
// and its colour, like contact-shadows.hpp, and the shade lies in the same words. See shaders/ray-shadows.slang.

#include "../lost-device.hpp"
#include "../ray-shadows.hpp"
#include "../output.hpp"
#include "../../render/shadow-pages.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

namespace engine::gpu::d3d12 {

// The triangles that rays see: one tree for every different mesh, one for every animated draw and one over all
// objects. A frame builds what it can afford and nothing waits for the card.
class RayScene {
    static constexpr auto TREE = D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;
    static constexpr auto UAV = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    static constexpr auto LOCAL = D3D12_HEAP_TYPE_DEFAULT;
    static constexpr UINT64 UNSENT = UINT64_MAX; // Recorded in the open frame.
    static constexpr unsigned NONE = UINT32_MAX;
    static constexpr std::uint64_t BODY = 1ull << 63;

    static void order(List& list, ID3D12Resource* resource) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.UAV.pResource = resource;
        list.ResourceBarrier(1, &barrier);
    }
    static UINT64 aligned(UINT64 bytes) {
        constexpr UINT64 mask = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT - 1;
        return (bytes + mask) & ~mask;
    }

    struct Mesh {
        std::uint64_t key = 0;
        std::uint32_t first = 0, count = 0, uses = 0; // Its triangles in Scene::indices, and how many draws have it.
        std::uint32_t low = 0, high = 0;              // Its first and last vertex when the tree was built.
        GpuAddress tree = 0;                          // None until a frame has built it.
        Resource home;                                // Where the tree lies, with others of its batch.
        UINT64 bytes = 0, refit = 0;                  // Of the tree, and of the memory to follow a pose.
        unsigned version = 0;
        bool body = false, wanted = false, behind = false;
    };
    // Trees as they were built, until the card has said how small they can be.
    struct Batch {
        struct Part {
            unsigned mesh, version;
            UINT64 offset;
        };
        std::vector<Part> parts;
        Resource loose, sizes, back;
        UINT64 serial = UNSENT;
    };
    struct Old {
        UINT64 serial = UNSENT;
        Resource memory;
    };
    // Trees that this frame builds, with their memory.
    struct Lot {
        std::vector<unsigned> some;
        std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> shapes;
        std::vector<UINT64> places, rooms;
        Resource loose, space, sizes, back;
    };
    // Everything that a frame needs is there before its list opens. What fails then costs no more than the rays.
    struct Plan {
        bool settles = false;
        std::vector<UINT64> sizes; // Of the oldest batch, packed.
        Resource tight;
        Lot still, animated;
    };
    struct Sheet { // The objects as the card reads them, and the frame that read them last.
        Resource memory;
        UINT64 serial = 0;
    };
    struct Cut { // Of an object whose texture has holes. See shaders/ray-shadows.slang.
        std::uint32_t first = 0, map = 0;
        float least = 0; // The smallest alpha that stops light.
        std::uint32_t packed = 0;
        bool operator==(const Cut&) const = default;
    };

    std::unordered_map<std::uint64_t, unsigned> known;
    std::vector<Mesh> meshes;
    std::vector<unsigned> spare, meshOf, wanted, bodies;
    std::vector<Batch> batches;
    std::vector<Old> old;
    std::vector<D3D12_RAYTRACING_INSTANCE_DESC> objects, held;
    std::vector<Cut> cuts, heldCuts;
    std::vector<unsigned> owners; // The mesh of every object.
    Resource top, scratch, refits;
    std::vector<Sheet> sheets; // As many as frames and views need, so that none waits for the card.
    std::size_t cursor = 0, next = 0, room = 0, turn = 0;
    Plan plan;
    static constexpr unsigned PAUSE = 300;
    unsigned rest = 0, patience = 0; // Frames until memory is asked for again, after there was none: for rays, and to pack trees.
    bool remap = true, holes = false, wrote = false;
    bool fresh = false; // A tree changed since the one over all objects was built. A new one can lie where an old one did.

    void drop(Resource memory) {
        if (memory)
            old.push_back({UNSENT, std::move(memory)});
    }
    void forget(Mesh& mesh) {
        drop(std::move(mesh.home));
        mesh.home.Reset();
        mesh.tree = 0, mesh.bytes = 0;
        ++mesh.version;
    }
    // The count of vertices has to stay the same while a tree follows a pose, whatever else the scene takes in.
    D3D12_RAYTRACING_GEOMETRY_DESC shape(const Geometry& geometry, const Mesh& mesh) const {
        D3D12_RAYTRACING_GEOMETRY_DESC d{};
        d.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        d.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        auto& t = d.Triangles;
        t.IndexFormat = DXGI_FORMAT_R32_UINT;
        t.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        t.IndexCount = mesh.count;
        t.VertexCount = mesh.high + 1;
        t.IndexBuffer = geometry.ibv.BufferLocation + UINT64(mesh.first) * sizeof(std::uint32_t);
        t.VertexBuffer = {geometry.vbv.BufferLocation + offsetof(render::Vertex, position), sizeof(render::Vertex)};
        return d;
    }
    static D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs(const Mesh& mesh, const D3D12_RAYTRACING_GEOMETRY_DESC& shape) {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
        in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
                   (mesh.body ? D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE
                              : D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION);
        in.NumDescs = 1;
        in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        in.pGeometryDescs = &shape;
        return in;
    }

    void follow(const render::Scene& scene) {
        for (auto& mesh : meshes)
            mesh.uses = 0;
        meshOf.assign(scene.draws.size(), NONE);
        for (unsigned id = 0; id < scene.draws.size(); ++id) {
            const auto& draw = scene.draws[id];
            if (!draw.indexCount || draw.indexCount % 3)
                continue;
            const bool body = id >= scene.deform.firstDraw;
            const auto key = body ? BODY | id : std::uint64_t(draw.firstIndex) << 32 | draw.indexCount;
            auto [place, added] = known.try_emplace(key, 0);
            if (added) {
                if (spare.empty())
                    spare.push_back(unsigned(meshes.size())), meshes.emplace_back();
                place->second = spare.back();
                spare.pop_back();
                const auto version = meshes[place->second].version;
                meshes[place->second] = {.key = key, .first = draw.firstIndex, .count = draw.indexCount, .version = version, .body = body};
            }
            auto& mesh = meshes[place->second];
            if (mesh.first != draw.firstIndex || mesh.count != draw.indexCount) { // An animated draw that shows something else.
                forget(mesh);
                mesh.first = draw.firstIndex, mesh.count = draw.indexCount;
            }
            ++mesh.uses;
            meshOf[id] = place->second;
        }
        for (unsigned i = 0; i < meshes.size(); ++i)
            if (auto& mesh = meshes[i]; !mesh.uses && mesh.count) {
                known.erase(mesh.key);
                forget(mesh);
                mesh.count = 0;
                spare.push_back(i);
            }
        remap = false;
    }

    void lay(Context& context, const render::Scene& scene, const Geometry& geometry, Lot& lot) {
        if (lot.some.empty())
            return;
        UINT64 result = 0, staging = 0;
        for (const auto i : lot.some) {
            auto& mesh = meshes[i];
            const auto [low, high] = std::ranges::minmax(std::span(scene.indices).subspan(mesh.first, mesh.count));
            mesh.low = low, mesh.high = high;
            lot.shapes.push_back(shape(geometry, mesh));
            const auto in = inputs(mesh, lot.shapes.back());
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO need{};
            context.gpu->GetRaytracingAccelerationStructurePrebuildInfo(&in, &need);
            lot.places.push_back(result), lot.rooms.push_back(staging);
            result += aligned(need.ResultDataMaxSizeInBytes), staging += aligned(need.ScratchDataSizeInBytes);
            // One of the bodies is built again in full each frame.
            mesh.refit = aligned((std::max)(need.ScratchDataSizeInBytes, need.UpdateScratchDataSizeInBytes));
        }
        lot.places.push_back(result);
        lot.loose = context.buffer(result, TREE, LOCAL, L"New ray trees", UAV);
        lot.space = context.buffer(staging, D3D12_RESOURCE_STATE_COMMON, LOCAL, L"Ray tree staging", UAV);
        if (meshes[lot.some.front()].body)
            return;
        const auto bytes = lot.some.size() * 8;
        lot.sizes = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, LOCAL, L"Ray tree sizes", UAV);
        lot.back = context.buffer(bytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Ray tree sizes");
    }
    // Takes the memory for update().
    void reserve(Context& context, const render::Scene& scene, const Geometry& geometry, bool traces) {
        if (patience)
            --patience;
        else if (!batches.empty() && batches.front().serial != UNSENT && context.finished(batches.front().serial)) {
            const auto& batch = batches.front();
            plan.settles = true;
            plan.sizes.resize(batch.parts.size());
            {
                const Mapping map(*batch.back.Get(), {0, plan.sizes.size() * 8});
                std::memcpy(plan.sizes.data(), map.data(), plan.sizes.size() * 8);
            }
            UINT64 bytes = 0;
            for (std::size_t i = 0; i < plan.sizes.size(); ++i)
                if (meshes[batch.parts[i].mesh].version == batch.parts[i].version)
                    bytes += aligned(plan.sizes[i]);
            try {
                if (bytes)
                    plan.tight = context.buffer(bytes, TREE, LOCAL, L"Ray trees", UAV);
            } catch (const DeviceLost&) {
                throw;
            } catch (const std::runtime_error&) { // The trees are good as they are, only larger.
                plan.settles = false;
                patience = PAUSE;
            }
        }
        // Without the first one a mesh with more than a frame affords would never come.
        UINT64 sum = 0;
        for (const auto i : wanted) {
            const auto count = meshes[i].count / 3;
            if (sum && sum + count > BUDGET)
                continue;
            sum += count;
            (meshes[i].body ? plan.animated : plan.still).some.push_back(i);
        }
        lay(context, scene, geometry, plan.still);
        lay(context, scene, geometry, plan.animated);
        if (!traces)
            return;
        UINT64 staging = 0;
        for (const auto i : bodies)
            staging += meshes[i].tree ? meshes[i].refit : 0;
        if (staging && (!refits || refits->GetDesc().Width < staging)) {
            auto more = context.buffer(staging + staging / 4, D3D12_RESOURCE_STATE_COMMON, LOCAL, L"Ray trees that follow", UAV);
            drop(std::exchange(refits, std::move(more)));
        }
        if (objects.size() > room || !top) {
            const auto size = (std::max)(objects.size() + objects.size() / 2, std::size_t(64));
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS most = over();
            most.NumDescs = UINT(size);
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes{};
            context.gpu->GetRaytracingAccelerationStructurePrebuildInfo(&most, &sizes);
            auto tree = context.buffer(sizes.ResultDataMaxSizeInBytes, TREE, LOCAL, L"Ray tree of all objects", UAV);
            auto space = context.buffer(sizes.ScratchDataSizeInBytes, D3D12_RESOURCE_STATE_COMMON, LOCAL, L"Ray tree staging", UAV);
            auto sheet = objectsFor(context, size);
            drop(std::exchange(top, std::move(tree))), drop(std::exchange(scratch, std::move(space)));
            for (auto& one : sheets)
                drop(std::move(one.memory));
            sheets.clear();
            sheets.push_back({std::move(sheet)});
            room = size, next = cursor = 0, fresh = true;
            return;
        }
        for (next = 0; next < sheets.size(); ++next)
            if (context.finished(sheets[next].serial))
                return;
        sheets.push_back({objectsFor(context, room)});
    }
    static Resource objectsFor(Context& context, std::size_t count) {
        return context.buffer(count * (sizeof(D3D12_RAYTRACING_INSTANCE_DESC) + sizeof(Cut)), D3D12_RESOURCE_STATE_GENERIC_READ,
                              D3D12_HEAP_TYPE_UPLOAD, L"Ray objects");
    }
    static D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS over() {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{};
        in.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        in.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        in.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
        return in;
    }

    // The trees of one batch, each as small as it can be, once the card has finished them.
    void settle(List& list) {
        if (!plan.settles)
            return;
        auto batch = std::move(batches.front());
        batches.erase(batches.begin());
        if (plan.tight) {
            UINT64 at = plan.tight->GetGPUVirtualAddress();
            for (std::size_t i = 0; i < plan.sizes.size(); ++i) {
                auto& mesh = meshes[batch.parts[i].mesh];
                if (mesh.version != batch.parts[i].version)
                    continue;
                list.CopyRaytracingAccelerationStructure(at, mesh.tree, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
                mesh.tree = at, mesh.home = plan.tight, mesh.bytes = aligned(plan.sizes[i]);
                at += mesh.bytes;
            }
            order(list, plan.tight.Get());
            fresh = true;
        }
        drop(std::move(batch.loose));
    }

    void build(List& list, Lot& lot) {
        if (lot.some.empty())
            return;
        Batch batch;
        const bool still = lot.sizes != nullptr;
        for (std::size_t i = 0; i < lot.some.size(); ++i) {
            auto& mesh = meshes[lot.some[i]];
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
            desc.Inputs = inputs(mesh, lot.shapes[i]);
            desc.DestAccelerationStructureData = mesh.tree = lot.loose->GetGPUVirtualAddress() + lot.places[i];
            desc.ScratchAccelerationStructureData = lot.space->GetGPUVirtualAddress() + lot.rooms[i];
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC ask{
                still ? lot.sizes->GetGPUVirtualAddress() + 8 * i : 0, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE};
            list.BuildRaytracingAccelerationStructure(&desc, still, still ? &ask : nullptr);
            mesh.home = lot.loose, mesh.bytes = lot.places[i + 1] - lot.places[i], mesh.behind = false;
            ++mesh.version;
            batch.parts.push_back({lot.some[i], mesh.version, lot.places[i]});
        }
        order(list, lot.loose.Get());
        fresh = true;
        drop(std::move(lot.space));
        if (!still)
            return;
        transition(list, *lot.sizes.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list.CopyResource(lot.back.Get(), lot.sizes.Get());
        batch.loose = std::move(lot.loose), batch.sizes = std::move(lot.sizes), batch.back = std::move(lot.back);
        batches.push_back(std::move(batch));
    }

    // Trees of animated draws follow the pose. A tree that only follows gets slower, so one a frame is built again.
    bool pose(List& list, const Geometry& geometry) {
        std::vector<unsigned> some;
        for (const auto i : bodies)
            if (meshes[i].tree && meshes[i].behind)
                some.push_back(i);
        if (some.empty())
            return false;
        ++turn;
        order(list, nullptr); // The frame before may still trace them.
        UINT64 at = refits->GetGPUVirtualAddress();
        for (std::size_t i = 0; i < some.size(); ++i) {
            auto& mesh = meshes[some[i]];
            const auto triangles = shape(geometry, mesh);
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
            desc.Inputs = inputs(mesh, triangles);
            desc.DestAccelerationStructureData = mesh.tree;
            desc.ScratchAccelerationStructureData = at;
            if (i != turn % some.size()) {
                desc.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
                desc.SourceAccelerationStructureData = mesh.tree;
            }
            list.BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
            at += mesh.refit;
            mesh.behind = false;
        }
        order(list, nullptr);
        return true;
    }

  public:
    static constexpr UINT64 BUDGET = 500'000; // Triangles that one frame builds, or one mesh with more.

    struct Look {
        bool ready = false;  // The trees of all casters are there when this frame traces.
        bool mapped = false; // Some casters are in the shadow maps alone, so those count as well.
        bool full = false;   // The trees would take more than half of the memory that is free, or found none.
    };
    enum class Caster { rays, maps, none };
    // After every edit, with the size of the scene before it.
    void edited(const render::SceneEdit& change, std::size_t vertices, std::size_t indices, const render::Scene& scene) {
        remap = true, rest = 0;
        const auto touches = [](std::span<const render::SceneEdit::Range> ranges, std::uint64_t first, std::uint64_t end) {
            for (const auto& r : ranges)
                if (r.first < end && std::uint64_t(r.first) + r.count > first)
                    return true;
            return false;
        };
        const bool moved = touches(change.vertices, 0, vertices), other = touches(change.indices, 0, indices);
        if (!moved && !other && scene.vertices.size() >= vertices)
            return;
        for (auto& mesh : meshes) {
            const bool shaped = moved && touches(change.vertices, mesh.low, std::uint64_t(mesh.high) + 1);
            if (mesh.tree && ((other && touches(change.indices, mesh.first, std::uint64_t(mesh.first) + mesh.count)) ||
                              (shaped && !mesh.body) || mesh.high >= scene.vertices.size()))
                forget(mesh);
            mesh.behind |= mesh.body && shaped;
        }
    }
    // The card has too little memory for a view: the maps draw for a few seconds.
    void pause() { rest = PAUSE; }
    [[nodiscard]] bool resting() const { return rest > 0; }
    // The animated vertices changed, whether or not this view traces.
    void posed() {
        for (auto& mesh : meshes)
            mesh.behind |= mesh.body;
    }
    [[nodiscard]] GpuAddress address() const { return top->GetGPUVirtualAddress(); }
    [[nodiscard]] GpuAddress cutAddress() const { return sheets[cursor].memory->GetGPUVirtualAddress() + room * sizeof(D3D12_RAYTRACING_INSTANCE_DESC); }
    [[nodiscard]] bool cutouts() const { return holes; }
    [[nodiscard]] UINT64 bytes() const {
        UINT64 all = top ? top->GetDesc().Width : 0;
        for (const auto& mesh : meshes)
            all += mesh.bytes;
        return all;
    }
    [[nodiscard]] UINT64 triangles() const {
        UINT64 all = 0;
        for (const auto& mesh : meshes)
            all += mesh.tree ? mesh.count / 3 : 0;
        return all;
    }

    // What throws shadows in this view, and the memory for it. Before the frame opens its list. `kind` says who holds a draw: the
    // maps where it has another shape on screen than in Scene::indices, and nobody where light goes through it.
    // `memory` tells how many bytes are free. It is asked only while trees are missing.
    Look look(Context& context, const render::Scene& scene, const Geometry& geometry, std::span<const render::Instance> instances,
              std::span<const render::shadows::State> casters, unsigned packed, const auto& kind, const auto& memory) {
        if (remap)
            follow(scene);
        plan = {};
        objects.clear(), cuts.clear(), owners.clear(), wanted.clear(), bodies.clear();
        if (rest) {
            --rest;
            return {.full = true};
        }
        for (auto& mesh : meshes)
            mesh.wanted = false;
        holes = false;
        Look result;
        UINT64 missing = 0;
        for (unsigned id = 0; id < meshOf.size(); ++id) {
            if (meshOf[id] == NONE || !casters[id].visible || !casters[id].castsShadow)
                continue;
            const auto& material = scene.materials[scene.draws[id].material];
            const auto& inst = instances[id];
            if (const auto k = kind(id, material, inst); k != Caster::rays) {
                result.mapped |= k == Caster::maps;
                continue;
            }
            const bool cut = material.cutoff > 0 && inst.surface.w > 0;
            if (cut && inst.surface.w > inst.base.a)
                continue;
            auto& mesh = meshes[meshOf[id]];
            if (!mesh.wanted) {
                mesh.wanted = true;
                if (mesh.body)
                    bodies.push_back(meshOf[id]);
                if (!mesh.tree)
                    wanted.push_back(meshOf[id]), missing += mesh.count / 3;
            }
            owners.push_back(meshOf[id]);
            cuts.push_back(cut ? Cut{mesh.first, geometry.materialOffset[scene.draws[id].material], inst.surface.w / inst.base.a, id >= packed} : Cut{});
            holes |= cut;
            auto& o = objects.emplace_back();
            o = {};
            for (int row = 0; row < 3; ++row)
                for (int column = 0; column < 4; ++column)
                    o.Transform[row][column] = inst.world[column][row];
            o.InstanceID = id;
            o.InstanceMask = 1;
            // Rays tell the two sides of a triangle apart only where they start inside a body. ray-shadows.slang, blocked.
            // They go by the order of the corners before the object is placed, and a mirrored copy has it the other way round.
            o.Flags = (cut ? D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE : D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_OPAQUE) |
                      (glm::determinant(glm::mat3(inst.world)) < 0 ? D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_FRONT_COUNTERCLOCKWISE : 0);
        }
        // A packed triangle takes about 64 bytes. A new one takes 160 more until the card has packed it. Both
        // sides shrink as trees arrive, the left one faster, so a scene that fits at first fits to the end.
        if (missing)
            if (const std::optional<std::uint64_t> free = memory(); free && missing * 64 + (std::min)(missing, BUDGET) * 160 > *free / 2)
                result.full = true, wanted.clear();
        result.ready = missing <= BUDGET && !result.full;
        try {
            reserve(context, scene, geometry, result.ready);
        } catch (const DeviceLost&) {
            throw;
        } catch (const std::runtime_error&) { // The card has no more memory. The maps draw, and a few seconds later this asks again.
            plan = {};
            pause();
            result.full = true, result.ready = false;
        }
        return result;
    }

    // Into the open frame, after look() and once the pose lies in the vertex buffer.
    void update(List& list, const Geometry& geometry, bool traces) {
        settle(list);
        build(list, plan.still);
        build(list, plan.animated);
        plan = {};
        if (!traces)
            return;
        const bool follows = pose(list, geometry);
        for (std::size_t i = 0; i < objects.size(); ++i)
            objects[i].AccelerationStructure = meshes[owners[i]].tree;
        if (!fresh && !follows && objects.size() == held.size() && cuts == heldCuts &&
            !std::memcmp(objects.data(), held.data(), objects.size() * sizeof(objects.front())))
            return;
        cursor = next;
        if (!objects.empty()) {
            const Mapping map(*sheets[cursor].memory.Get());
            std::memcpy(map.data(), objects.data(), objects.size() * sizeof(objects.front()));
            std::memcpy(map.data() + room * sizeof(objects.front()), cuts.data(), cuts.size() * sizeof(Cut));
        }
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
        desc.Inputs = over();
        desc.Inputs.NumDescs = UINT(objects.size());
        desc.Inputs.InstanceDescs = sheets[cursor].memory->GetGPUVirtualAddress();
        desc.DestAccelerationStructureData = top->GetGPUVirtualAddress();
        desc.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
        order(list, top.Get());
        order(list, scratch.Get());
        list.BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
        order(list, top.Get());
        held = objects, heldCuts = cuts;
        wrote = true, fresh = false;
    }
    void submitted(const Context& context, UINT64 serial) {
        std::erase_if(old, [&](const Old& o) { return o.serial != UNSENT && context.finished(o.serial); });
        // Frames after this one may read the same objects, so the latest of them counts.
        if (!sheets.empty() && (!held.empty() || wrote))
            sheets[cursor].serial = serial;
        wrote = false;
        for (auto& batch : batches)
            if (batch.serial == UNSENT)
                batch.serial = serial;
        for (auto& o : old)
            if (o.serial == UNSENT)
                o.serial = serial;
    }
};

class RayShadowPass {
  public:
    static constexpr UINT SLOTS = 1 + UINT(maxTargets); // Window, then each render target.
    RayScene scene;

    void create(Context& context, const std::filesystem::path& directory) {
        const D3D12_DESCRIPTOR_RANGE image{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0}, maps{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 0, 1, 0};
        const std::array copying{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), table(image), descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 1)};
        copyRoot = signature(*context.gpu.Get(), copying, {});
        const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 1), descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 1),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 2), descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 3),
                                descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 4), table(maps)};
        const std::array wrap{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP)};
        root = signature(*context.gpu.Get(), params, wrap);
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SLOTS * FRAME_COUNT);
        constants = context.buffer(SLOTS * FRAME_COUNT * STEP, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Ray shadow constants");
        // All programs now, so that no frame waits for a compiler.
        const auto load = [&](Pipeline& program, ID3D12RootSignature& layout, const char* name) {
            const Shader code(directory / name);
            D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
            compute.pRootSignature = &layout;
            compute.CS = code.code();
            program = build(context, compute, "Create ray-traced shadows");
        };
        load(copies[0], *copyRoot.Get(), "ray-depth.dxil"), load(copies[1], *copyRoot.Get(), "ray-depth4.dxil");
        load(first[0], *root.Get(), "ray-first.dxil"), load(first[1], *root.Get(), "ray-first-cut.dxil");
        load(edge[0], *root.Get(), "ray-edge.dxil"), load(edge[1], *root.Get(), "ray-edge-cut.dxil");
        load(smooth, *root.Get(), "ray-smooth.dxil");
    }
    [[nodiscard]] bool created() const { return root != nullptr; }
    // Before the frame opens its list: the memory between the passes.
    void prepare(Context& context, unsigned width, unsigned height) {
        const auto bytes = std::max<UINT64>(64, UINT64(width) * height * 12);
        if (!work || work->GetDesc().Width < bytes) {
            context.drain();
            work = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Ray shadow work", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        }
    }
    // As ContactPass::record. `maps` is the heap that Geometry::materialOffset counts in.
    void record(Context& context, List& list, UINT slot, UINT flight, UINT samples, ID3D12Resource& depth, ID3D12Resource& light,
                const Geometry& geometry, const Descriptors& maps, const detail::RayFrame& frame) {
        const UINT at = slot * FRAME_COUNT + flight;
        D3D12_SHADER_RESOURCE_VIEW_DESC z{};
        z.Format = DXGI_FORMAT_R32_FLOAT;
        z.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        z.ViewDimension = samples == 4 ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        if (samples != 4)
            z.Texture2D.MipLevels = 1;
        context.gpu->CreateShaderResourceView(&depth, &z, heap.cpu(at));
        {
            const Mapping map(*constants.Get());
            std::memcpy(map.data() + at * STEP, &frame, sizeof(frame));
        }
        const auto block = constants->GetGPUVirtualAddress() + at * STEP;
        constexpr auto pixel = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        constexpr auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        const auto run = [&](const Pipeline& program) {
            list.SetPipelineState(program.Get());
            list.Dispatch((frame.layout.y + 7) / 8, (frame.layout.z + 7) / 8, 1);
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            list.ResourceBarrier(1, &barrier);
        };
        // The depth goes to a buffer first, because the textures of leaves lie in another heap.
        transition(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        transition(list, light, pixel, write);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(copyRoot.Get());
        list.SetComputeRootConstantBufferView(0, block);
        list.SetComputeRootDescriptorTable(1, heap.gpu(at));
        list.SetComputeRootUnorderedAccessView(2, work->GetGPUVirtualAddress());
        run(copies[samples > 1]);
        heaps[0] = maps.get();
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(root.Get());
        list.SetComputeRootConstantBufferView(0, block);
        list.SetComputeRootUnorderedAccessView(1, light.GetGPUVirtualAddress());
        list.SetComputeRootUnorderedAccessView(2, work->GetGPUVirtualAddress());
        list.SetComputeRootShaderResourceView(3, scene.address());
        list.SetComputeRootShaderResourceView(4, geometry.vbv.BufferLocation);
        list.SetComputeRootShaderResourceView(5, geometry.ibv.BufferLocation);
        list.SetComputeRootShaderResourceView(6, scene.cutAddress());
        list.SetComputeRootDescriptorTable(7, maps.gpu(0));
        const bool cut = scene.cutouts();
        run(first[cut]);
        run(edge[cut]);
        run(smooth);
        transition(list, light, write, pixel);
        transition(list, depth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    }

  private:
    static constexpr UINT64 STEP = 512;
    static_assert(sizeof(detail::RayFrame) <= STEP);
    ComPtr<ID3D12RootSignature> copyRoot, root;
    std::array<Pipeline, 2> copies, first, edge; // One sample and four. Then without and with cut-out textures.
    Pipeline smooth;
    Descriptors heap;
    Resource constants, work;
};

} // namespace engine::gpu::d3d12
