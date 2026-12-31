// SPDX-License-Identifier: MIT
#pragma once
// Ray-traced shadows of the D3D12 Pipeline, with Quality::rayShadows only. Compute between the depth of a view
// and its colour, like contact-shadows.hpp, and the shade lies in the same words. See shaders/ray-shadows.slang.

#include "../lost-device.hpp"
#include "../passes/ray-trees.hpp"
#include "../passes/visibility.hpp"
#include "../output.hpp"
#include "../../render/shadow-pages.hpp"
#include "effects.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <ranges>
#include <string>
#include <utility>

namespace engine::gpu::d3d12 {

// The triangles that rays see: one tree for every different mesh, one for every animated draw and one over all
// objects. A frame builds what it can afford and nothing waits for the card.
class RayScene {
    static constexpr auto TREE = D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;
    static constexpr auto UAV = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    static constexpr auto LOCAL = D3D12_HEAP_TYPE_DEFAULT;
    static constexpr UINT64 UNSENT = UINT64_MAX; // Recorded in the open frame.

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

    struct Home {
        GpuAddress tree = 0;
        Resource memory;             // Where the tree lies, with others of its batch.
        UINT64 bytes = 0, refit = 0; // Of the memory for the tree, and of that to follow a pose.
    };
    using Trees = passes::rays::Trees<Home>;
    using Mesh = Trees::Mesh;
    // Trees as they were built, until the card has said how small they can be.
    struct Batch {
        struct Part {
            unsigned mesh, version;
            Home loose{}; // Where its tree lay, once a list has packed it.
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

    Trees trees;
    std::vector<Batch> batches, packed; // `packed`: the open list copies their trees into smaller memory.
    std::vector<Old> old;
    std::vector<D3D12_RAYTRACING_INSTANCE_DESC> objects, held;
    std::vector<Cut> cuts, heldCuts;
    Resource top, scratch, refits;
    std::vector<Sheet> sheets; // As many as frames and views need, so that none waits for the card.
    std::size_t cursor = 0, next = 0, room = 0;
    Plan plan;
    passes::visibility::MemoryWait wait, packing; // For rays at all, and to pack trees.
    bool holes = false, wrote = false;
    bool sent = true;   // Nothing has been recorded since submitted().
    bool fresh = false; // A tree changed since the one over all objects was built. A new one can lie where an old one did.

    void drop(Resource memory) {
        if (memory)
            old.push_back({UNSENT, std::move(memory)});
    }
    [[nodiscard]] bool holds(const Batch::Part& part) const { return trees.at(part.mesh).version == part.version; }
    // The frames on their way still read them. A batch goes with the last of its trees, and does not wait to be packed.
    void retire() {
        auto gone = trees.dropped();
        if (gone.empty())
            return;
        for (auto& one : gone)
            drop(std::move(one.memory));
        for (auto batch = batches.begin(); batch != batches.end();) {
            if (std::ranges::any_of(batch->parts, [&](const auto& part) { return holds(part); })) {
                ++batch;
                continue;
            }
            drop(std::move(batch->loose)), drop(std::move(batch->sizes)), drop(std::move(batch->back));
            batch = batches.erase(batch);
        }
    }
    // The count of vertices has to stay the same while a tree follows a pose, whatever else the scene takes in.
    D3D12_RAYTRACING_GEOMETRY_DESC shape(const Geometry& geometry, const Mesh& mesh, bool whole = false) const {
        D3D12_RAYTRACING_GEOMETRY_DESC d{};
        d.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        d.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        auto& t = d.Triangles;
        t.IndexFormat = DXGI_FORMAT_R32_UINT;
        t.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        t.IndexCount = whole ? mesh.count : mesh.size;
        t.VertexCount = mesh.high + 1;
        t.IndexBuffer = geometry.ibv.BufferLocation + UINT64(whole ? mesh.first : mesh.from) * sizeof(std::uint32_t);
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

    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO need(Context& context, const Geometry& geometry, const Mesh& mesh, bool whole = false) const {
        const auto triangles = shape(geometry, mesh, whole);
        const auto in = inputs(mesh, triangles);
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{};
        context.gpu->GetRaytracingAccelerationStructurePrebuildInfo(&in, &info);
        return info;
    }
    // The memory to follow a pose. A body is also built in full there: one of them each frame, and each that changes its version.
    static UINT64 staging(const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO& info) {
        return aligned((std::max)(info.ScratchDataSizeInBytes, info.UpdateScratchDataSizeInBytes));
    }
    void lay(Context& context, const Geometry& geometry, Lot& lot) {
        if (lot.some.empty())
            return;
        UINT64 result = 0;
        passes::rays::Scratch space(D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BYTE_ALIGNMENT);
        for (const auto i : lot.some) {
            auto& mesh = trees.at(i);
            lot.shapes.push_back(shape(geometry, mesh));
            const auto info = need(context, geometry, mesh);
            const auto offset = space.place(aligned(info.ScratchDataSizeInBytes));
            if (!offset)
                throw std::runtime_error("DXR build scratch exceeds addressable memory");
            lot.places.push_back(result);
            lot.rooms.push_back(*offset);
            // A body has the memory for its whole mesh from the start, so another version never waits for more.
            const auto most = mesh.size == mesh.count ? info.ResultDataMaxSizeInBytes
                                                      : (std::max)(info.ResultDataMaxSizeInBytes, need(context, geometry, mesh, true).ResultDataMaxSizeInBytes);
            result += aligned(most);
            mesh.memory.refit = staging(info);
        }
        lot.places.push_back(result);
        lot.loose = context.buffer(result, TREE, LOCAL, L"New ray trees", UAV);
        lot.space = context.buffer(space.peak(), D3D12_RESOURCE_STATE_COMMON, LOCAL, L"Ray tree staging", UAV);
        if (trees.at(lot.some.front()).body)
            return;
        const auto bytes = lot.some.size() * 8;
        lot.sizes = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, LOCAL, L"Ray tree sizes", UAV);
        lot.back = context.buffer(bytes, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Ray tree sizes");
    }
    // Takes the memory for update().
    void reserve(Context& context, const render::Scene& scene, const Geometry& geometry, bool traces) {
        if (!packing.next() && !batches.empty() && batches.front().serial != UNSENT && context.finished(batches.front().serial)) {
            const auto& batch = batches.front();
            plan.settles = true;
            plan.sizes.resize(batch.parts.size());
            {
                const Mapping map(*batch.back.Get(), {0, plan.sizes.size() * 8});
                std::memcpy(plan.sizes.data(), map.data(), plan.sizes.size() * 8);
            }
            UINT64 bytes = 0;
            for (std::size_t i = 0; i < plan.sizes.size(); ++i)
                if (holds(batch.parts[i]))
                    bytes += aligned(plan.sizes[i]);
            try {
                if (bytes)
                    plan.tight = context.buffer(bytes, TREE, LOCAL, L"Ray trees", UAV);
            } catch (const DeviceLost&) {
                throw;
            } catch (const std::runtime_error&) { // The trees are good as they are, only larger.
                plan.settles = false;
                packing.refuse();
            }
        }
        (void)trees.share(scene, plan.still.some, plan.animated.some);
        lay(context, geometry, plan.still);
        lay(context, geometry, plan.animated);
        if (!traces)
            return;
        UINT64 space = 0;
        for (const auto i : trees.posed())
            space += trees.at(i).built ? trees.at(i).memory.refit : 0;
        if (space && (!refits || refits->GetDesc().Width < space)) {
            auto more = context.buffer(space + space / 4, D3D12_RESOURCE_STATE_COMMON, LOCAL, L"Ray trees that follow", UAV);
            drop(std::exchange(refits, std::move(more)));
        }
        if (objects.size() > room || !top) {
            const auto size = (std::max)(objects.size() + objects.size() / 2, std::size_t(64));
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS most = over();
            most.NumDescs = UINT(size);
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes{};
            context.gpu->GetRaytracingAccelerationStructurePrebuildInfo(&most, &sizes);
            auto tree = context.buffer(sizes.ResultDataMaxSizeInBytes, TREE, LOCAL, L"Ray tree of all objects", UAV);
            auto staging = context.buffer(sizes.ScratchDataSizeInBytes, D3D12_RESOURCE_STATE_COMMON, LOCAL, L"Ray tree staging", UAV);
            auto sheet = objectsFor(context, size);
            drop(std::exchange(top, std::move(tree))), drop(std::exchange(scratch, std::move(staging)));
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
                if (!holds(batch.parts[i]))
                    continue;
                auto& home = trees.at(batch.parts[i].mesh).memory;
                batch.parts[i].loose = home;
                list.CopyRaytracingAccelerationStructure(at, home.tree, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_COPY_MODE_COMPACT);
                home.tree = at, home.memory = plan.tight, home.bytes = aligned(plan.sizes[i]);
                at += home.bytes;
            }
            order(list, plan.tight.Get());
            fresh = true;
        }
        packed.push_back(std::move(batch));
    }

    void build(List& list, Lot& lot) {
        if (lot.some.empty())
            return;
        Batch batch;
        const bool still = lot.sizes != nullptr;
        for (std::size_t i = 0; i < lot.some.size(); ++i) {
            auto& mesh = trees.build(lot.some[i]);
            auto& home = mesh.memory;
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
            desc.Inputs = inputs(mesh, lot.shapes[i]);
            desc.DestAccelerationStructureData = home.tree = lot.loose->GetGPUVirtualAddress() + lot.places[i];
            desc.ScratchAccelerationStructureData = lot.space->GetGPUVirtualAddress() + lot.rooms[i];
            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC ask{
                still ? lot.sizes->GetGPUVirtualAddress() + 8 * i : 0, D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_COMPACTED_SIZE};
            list.BuildRaytracingAccelerationStructure(&desc, still, still ? &ask : nullptr);
            home.memory = lot.loose, home.bytes = lot.places[i + 1] - lot.places[i];
            batch.parts.push_back({lot.some[i], mesh.version});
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

    // Trees of animated draws follow the pose.
    void pose(List& list, const Geometry& geometry) {
        UINT64 at = refits->GetGPUVirtualAddress();
        trees.pose([&](const Mesh& mesh, bool follows) {
            const auto triangles = shape(geometry, mesh);
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
            desc.Inputs = inputs(mesh, triangles);
            desc.DestAccelerationStructureData = mesh.memory.tree;
            desc.ScratchAccelerationStructureData = at;
            if (follows) {
                desc.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
                desc.SourceAccelerationStructureData = mesh.memory.tree;
            }
            list.BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
            at += mesh.memory.refit;
        });
    }

  public:
    static constexpr UINT64 BUDGET = passes::rays::triangleBudget;

    struct Look {
        bool ready = false;  // The trees of all casters are there when this frame traces.
        bool mapped = false; // Some casters are in the shadow maps alone, so those count as well.
        bool full = false;   // The trees would take more than half of the memory that is free, or found none.
        bool empty = false;  // Rays have nothing to hit.
    };
    // After every edit, with the size of the scene before it.
    void edited(const render::SceneEdit& change, std::size_t vertices, std::size_t indices, const render::Scene& scene) {
        wait.retry(), packing.retry();
        trees.edited(change, vertices, indices, scene);
        retire();
    }
    // The card has too little memory for a view: the maps draw for a few seconds.
    void pause() { wait.refuse(); }
    [[nodiscard]] bool resting() const { return wait.rests(); }
    // The animated vertices changed, whether or not this view traces.
    void posed() { trees.moved(); }
    [[nodiscard]] GpuAddress address() const { return top->GetGPUVirtualAddress(); }
    [[nodiscard]] GpuAddress cutAddress() const { return sheets[cursor].memory->GetGPUVirtualAddress() + room * sizeof(D3D12_RAYTRACING_INSTANCE_DESC); }
    [[nodiscard]] bool cutouts() const { return holes; }
    [[nodiscard]] UINT64 bytes() const {
        UINT64 all = top ? top->GetDesc().Width : 0;
        for (const auto& mesh : trees.all())
            all += mesh.memory.bytes;
        return all;
    }
    [[nodiscard]] UINT64 triangles() const { return trees.triangles(); }

    // What throws shadows in this view, and the memory for it. Before the frame opens its list. `kind` gives the
    // passes::rays::Caster of a draw, which says who holds its shadow.
    // `levels` is Pipeline's choice for the animated draws, see detail::rayDraw. `memory` tells how many bytes are free. It is
    // asked only while trees are missing.
    Look look(Context& context, const render::Scene& scene, const Geometry& geometry, std::span<const render::Instance> instances,
              std::span<const render::shadows::State> casters, std::span<const std::uint8_t> levels, unsigned packed, const auto& kind, const auto& memory) {
        trees.begin(scene);
        retire();
        plan = {};
        objects.clear(), cuts.clear();
        if (wait.next())
            return {.full = true};
        holes = false;
        const auto measure = [&](Mesh& mesh) {
            const auto info = need(context, geometry, mesh);
            mesh.memory.refit = staging(info);
            return info.ResultDataMaxSizeInBytes <= mesh.memory.bytes;
        };
        const auto [mapped, missing, whole] = trees.find(scene, instances, casters, levels, kind, measure,
            [&](unsigned id, const Mesh& mesh, passes::rays::Caster chosen, const render::Instance& inst) {
                const bool cut = chosen.cut;
                cuts.push_back(cut ? Cut{mesh.from, geometry.materialOffset[scene.draws[id].material], inst.surface.w / inst.base.a, id >= packed} : Cut{});
                holes |= cut;
                auto& o = objects.emplace_back();
                o = {};
                passes::rays::transform(o.Transform, inst.world);
                o.InstanceID = id;
                o.InstanceMask = 1;
                // Rays tell the two sides of a triangle apart only where they start inside a body. ray-shadows.slang, blocked.
                // They go by the order of the corners before the object is placed, and a mirrored copy has it the other way round.
                o.Flags = (cut ? D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE : D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_OPAQUE) |
                          (chosen.mirrored ? D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_FRONT_COUNTERCLOCKWISE : 0);
            });
        retire();
        Look result{.mapped = mapped};
        // A packed triangle takes about 64 bytes. A new one takes 160 more until the card has packed it. Both
        // sides shrink as trees arrive, the left one faster, so a scene that fits at first fits to the end.
        if (missing)
            if (const std::optional<std::uint64_t> free = memory(); free && whole * 64 + (std::min)(missing, BUDGET) * 160 > *free / 2) {
                pause(); // As after a failed allocation.
                result.full = true, trees.refuse();
            }
        result.empty = objects.empty();
        result.ready = missing <= BUDGET && !result.full && !result.empty;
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
        if (traces && (!top || !scratch || next >= sheets.size() || !sheets[next].memory ||
                       objects.size() > room || trees.objects().size() != objects.size() || cuts.size() != objects.size()))
            throw std::logic_error("Missing or incomplete DXR shadow scene reservation");
        sent = false;
        settle(list);
        build(list, plan.still);
        build(list, plan.animated);
        plan = {};
        if (!traces)
            return;
        const auto late = trees.late();
        for (std::size_t i = 0; i < objects.size(); ++i)
            objects[i].AccelerationStructure = trees.at(trees.objects()[i]).memory.tree;
        const bool changed = passes::rays::rebuild(fresh || late || cuts != heldCuts, objects, held);
        const passes::rays::Builds builds(late, changed, passes::rays::Reader::compute);
        if (!builds.pending())
            return;

        cursor = next;
        auto& sheet = *sheets[cursor].memory.Get();
        const auto start = sheet.GetGPUVirtualAddress();
        if (passes::rays::bind(start, sheet.GetDesc().Width, room * (sizeof(objects.front()) + sizeof(Cut)),
                              D3D12_RAYTRACING_INSTANCE_DESCS_BYTE_ALIGNMENT) != start)
            throw std::invalid_argument("Misaligned DXR shadow instances");
        if (!objects.empty()) {
            const Mapping map(sheet);
            std::memcpy(map.data(), objects.data(), objects.size() * sizeof(objects.front()));
            std::memcpy(map.data() + room * sizeof(objects.front()), cuts.data(), cuts.size() * sizeof(Cut));
        }
        const auto barrier = [&](passes::rays::Dependency edge, passes::rays::Reader) {
            using enum passes::rays::Dependency;
            if (edge == sceneToQueries)
                order(list, top.Get());
            else if (late)
                order(list, nullptr); // Posed trees may share several earlier batches.
            else {
                order(list, top.Get());
                order(list, scratch.Get());
            }
        };
        builds.record(barrier, [&](UINT) { pose(list, geometry); }, [&] {
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC desc{};
            desc.Inputs = over();
            desc.Inputs.NumDescs = UINT(objects.size());
            desc.Inputs.InstanceDescs = start;
            desc.DestAccelerationStructureData = top->GetGPUVirtualAddress();
            desc.ScratchAccelerationStructureData = scratch->GetGPUVirtualAddress();
            list.BuildRaytracingAccelerationStructure(&desc, 0, nullptr);
        });
        held = objects, heldCuts = cuts;
        wrote = true, fresh = false;
    }
    // The list with update() never ran, and nothing is on its way any more. Its new trees are gone, and those that it
    // copied are still where they were.
    void lost() {
        if (std::exchange(sent, true))
            return;
        trees.lost();
        for (auto& batch : packed | std::views::reverse) {
            for (auto& part : batch.parts)
                if (holds(part) && part.loose.memory)
                    trees.at(part.mesh).memory = std::exchange(part.loose, {});
            batches.insert(batches.begin(), std::move(batch));
        }
        packed.clear();
        std::erase_if(batches, [](const Batch& batch) { return batch.serial == UNSENT; });
        (void)trees.dropped();
        old.clear(), held.clear(), heldCuts.clear();
        fresh = true, wrote = false;
    }
    void submitted(const Context& context, UINT64 serial) {
        sent = true;
        trees.sent();
        for (auto& batch : packed)
            drop(std::move(batch.loose));
        packed.clear();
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
        using Kernel = passes::rays::Kernel;
        const auto load = [&](Pipeline& program, ID3D12RootSignature& layout, Kernel kernel, unsigned samples, bool cuts = false) {
            const Shader code(directory / (std::string(passes::rays::program(kernel, samples, cuts)) + ".dxil"));
            D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
            compute.pRootSignature = &layout;
            compute.CS = code.code();
            program = build(context, compute, "Create ray-traced shadows");
        };
        load(copies[0], *copyRoot.Get(), Kernel::depth, 1);
        load(copies[1], *copyRoot.Get(), Kernel::depth, 4);
        for (bool cuts : {false, true})
            load(first[cuts], *root.Get(), Kernel::first, 1, cuts);
        for (bool cuts : {false, true})
            load(edge[cuts], *root.Get(), Kernel::edge, 1, cuts);
        load(smooth, *root.Get(), Kernel::smooth, 1);
    }
    [[nodiscard]] bool created() const { return root != nullptr; }
    // Before the frame opens its list: the memory between the passes.
    void prepare(Context& context, const passes::rays::Shadows& batch) {
        const auto bytes = std::max<UINT64>(64, batch.scratch);
        if (!work || work->GetDesc().Width < bytes) {
            context.drain();
            work = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Ray shadow work", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        }
    }
    // As ContactPass::record. `maps` is the heap that Geometry::materialOffset counts in.
    void record(Context& context, List& list, UINT slot, UINT flight, ID3D12Resource& depth, ID3D12Resource& light,
                const Geometry& geometry, const Descriptors& maps, const passes::rays::Shadows& batch,
                const detail::RayFrame& frame) {
        if (slot >= SLOTS || flight >= FRAME_COUNT || !work || work.Get() == &light)
            throw std::invalid_argument("Invalid DXR ray shadow slot or storage");
        batch.check(depth.GetDesc().SampleDesc.Count, work->GetDesc().Width, light.GetDesc().Width);
        const UINT samples = batch.samples;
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
        constexpr auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        // The depth goes to a buffer first, because the textures of leaves lie in another heap.
        transition(list, depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        transition(list, light, EffectContext::RESTS, write);
        ID3D12DescriptorHeap* heaps[] = {heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        list.SetComputeRootSignature(copyRoot.Get());
        list.SetComputeRootConstantBufferView(0, block);
        list.SetComputeRootDescriptorTable(1, heap.gpu(at));
        list.SetComputeRootUnorderedAccessView(2, work->GetGPUVirtualAddress());
        batch.record(scene.cutouts(), [&](passes::rays::Step step, rhi::Extent groups) {
            using Kernel = passes::rays::Kernel;
            switch (step.kernel) {
            case Kernel::depth:
                list.SetPipelineState(copies[samples > 1].Get());
                break;
            case Kernel::first:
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
                list.SetPipelineState(first[step.cutouts].Get());
                break;
            case Kernel::edge:
                list.SetPipelineState(edge[step.cutouts].Get());
                break;
            case Kernel::smooth:
                list.SetPipelineState(smooth.Get());
                break;
            }
            list.Dispatch(groups.width, groups.height, 1);
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            list.ResourceBarrier(1, &barrier);
        });
        transition(list, light, write, EffectContext::RESTS);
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
