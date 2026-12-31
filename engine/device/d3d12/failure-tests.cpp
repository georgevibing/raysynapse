// Marks, reports and messages of a graphics card that fails. Draws nothing, and needs no graphics card:
// it uses the software adapter of Windows. With --hardware the checks of the queue alone run on the graphics card.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "geometry.hpp"
#include "texture-share.hpp"
#include "lobes.hpp"
#include "skinning.hpp"
#include "slot.hpp"
#include "targets.hpp"
#include "timing.hpp"
#include "visibility.hpp"
#include "volumes.hpp"
#include "../../render/bindings.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace engine;
using namespace engine::gpu::d3d12;

void require(bool ok, const char* what) {
    if (!ok)
        throw std::runtime_error(what);
}
void frame(Context& context, PassTimer& timer, ID3D12CommandAllocator& allocator, bool wait) {
    const auto list = context.commandList(allocator);
    PassTimer::Submission timed(timer, context);
    for (const char* const name : {"First", "Second"}) {
        const TimedPass pass(*list.Get(), name);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        list->ResourceBarrier(1, &barrier);
    }
    timed.close(*list.Get());
    const auto serial = context.submit(*list.Get());
    timed.sent(serial);
    if (wait)
        context.wait(serial);
}

// Every staged program goes through this reader. A folder that lacks one is refused by name before any work of the device.
void missingPrograms() {
    const auto file = std::filesystem::temp_directory_path() / "engine-absent-ps.dxil";
    const auto refused = [&](std::string_view why = "Missing or invalid") {
        try {
            const Shader program(file);
            return program.code().BytecodeLength == 0;
        } catch (const std::runtime_error& error) {
            return std::string_view(error.what()).starts_with(std::string(why) + " DXIL file: engine-absent-ps.dxil");
        }
    };
    const auto write = [&](std::string bytes) { std::ofstream(file, std::ios::binary) << bytes; };
    std::string whole = "DXBC" + std::string(28, '\0'); // A mark, a digest, a version, a length and no parts.
    whole[24] = char(whole.size());
    std::filesystem::remove(file);
    require(refused(), "a program that was not staged is refused by name");
    write("");
    require(refused(), "an empty program is refused by name");
    write(whole.substr(0, 31));
    require(refused("Damaged"), "a program that was cut is refused by name");
    write("DXBC");
    require(refused("Damaged"), "a program without a length is refused by name");
    write("text" + whole.substr(4));
    require(refused("Damaged"), "another kind of file is refused by name");
    write(whole);
    require(!refused() && !refused("Damaged"), "the folder works once it is repaired");
    std::filesystem::remove(file);
    require(refused(), "nothing is kept from an earlier read");
}

void lose(bool software) {
    Context context({.mark = true, .software = software});
    std::printf("%s\n", context.name.c_str());
    require(context.marks.ready(), "the adapter can mark its passes");
    require(!context.lost(), "it works");
    PassTimer timer;
    const auto allocator = context.allocator();
    for (int i = 0; i < 20; ++i)
        frame(context, timer, *allocator.Get(), true);
    gpu::LostDevice all;
    context.marks.tell(all);
    require(all.located && all.finished.size() == 2 && all.running.empty() && all.waiting.empty(), "a frame that has ended is marked as such");

    // The queue waits for what never comes, so this frame cannot begin.
    ComPtr<ID3D12Fence> never;
    check(context.gpu->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&never)), "Create fence");
    check(context.queue->Wait(never.Get(), 1), "Wait for the fence");
    frame(context, timer, *allocator.Get(), false);
    gpu::LostDevice stuck;
    context.marks.tell(stuck);
    require(stuck.finished.empty() && stuck.running.empty() && stuck.waiting == std::vector<std::string>{"First", "Second"}, "it says what has not begun");
    // This lets the queue go, so what the marks say afterwards depends on who is faster.
    context.gpu->RemoveDevice();
    const auto about = context.lost();
    require(about.has_value(), "it is lost");
    std::printf("%s\n%s\n", about->text().c_str(), about->json().c_str());
    require(about->reason == "DXGI_ERROR_DEVICE_REMOVED" && about->located, "the reason has a name");
    require(about->finished.size() + about->running.size() + about->waiting.size() == 2, "each pass is in one list");
    try {
        (void)context.buffer(256, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Too late");
        require(false, "nothing works any more");
    } catch (const gpu::DeviceLost& error) {
        require(error.report().adapter == context.name, "the first call that fails says why");
    }
    try {
        context.wait(context.latest());
        require(false, "a wait does not hang");
    } catch (const gpu::DeviceLost&) {
    }
    try {
        (void)context.ahead();
        require(false, "a scene edit says so too");
    } catch (const gpu::DeviceLost&) {
    }
}

// Copies that the next submission takes along.
void ahead(bool software) {
    const auto run = [&](bool validate) {
        Context context({.validate = validate, .software = software, .follow = true});
        constexpr UINT64 size = 64 * sizeof(unsigned);
        const auto target = context.buffer(size, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Target");
        const auto result = context.buffer(size, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Result");
        const auto settle = [&](List& list) { transition(list, *target.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON); };
        const auto put = [&](unsigned value) {
            const auto from = context.stage(size);
            std::fill_n(reinterpret_cast<unsigned*>(from.data), 64, value);
            auto& list = context.ahead();
            list.CopyBufferRegion(target.Get(), 0, from.buffer, from.offset, size);
            settle(list);
        };
        const auto allocator = context.allocator();
        const auto list = context.commandList(*allocator.Get());
        check(list->Close(), "Close");
        // What a frame reads when it copies the buffer, and writes into it afterwards, as an animated character does.
        const auto frame = [&](bool writes) {
            check(allocator->Reset(), "Reset"), check(list->Reset(allocator.Get(), nullptr), "Reset");
            if (writes) {
                const auto from = context.stage(4);
                *reinterpret_cast<unsigned*>(from.data) = 1000;
                list->CopyBufferRegion(target.Get(), 0, from.buffer, from.offset, 4);
                transition(*list.Get(), *target.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_GENERIC_READ);
            }
            list->CopyBufferRegion(result.Get(), 0, target.Get(), 0, size);
            context.wait(context.submit(*list.Get()));
            const Mapping mapped(*result.Get(), {0, SIZE_T(size)});
            const auto* const read = reinterpret_cast<const unsigned*>(mapped.data());
            return std::pair{read[0], read[63]};
        };
        const auto count = [&](std::string_view name) {
            const auto report = context.memory();
            const auto at = std::ranges::find(report.uses, name, &render::MemoryUse::name);
            return at == report.uses.end() ? 0u : unsigned(at->count);
        };
        (void)frame(false);
        require(!count("Scene edits"), "a scene that nobody edits takes nothing");
        for (unsigned i = 1; i <= 200; ++i) {
            put(i);
            if (i % 3 == 0)
                put(i + 500);
            const unsigned last = i % 3 == 0 ? i + 500 : i;
            const bool writes = i % 2 == 0;
            require(frame(writes) == std::pair{writes ? 1000u : last, last}, "a frame sees the edits before it, the last one on top");
        }
        require(count("Scene edits") == 1, "one piece of memory serves them all");
        put(7);
        {
            const auto gone = context.buffer(size, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Refused");
            context.ahead().CopyBufferRegion(gone.Get(), 0, target.Get(), 0, size);
        }
        context.forget();
        require(frame(false).second == 200, "a refused edit leaves nothing");
        put(8);
        context.drain();
        require(frame(false).second == 8, "and one that waits is not lost");
        const auto before = context.latest();
        for (unsigned i = 0; i < 1000; ++i)
            put(i), context.changed(size);
        require(context.latest() > before && context.latest() < before + 100, "without frames they go in groups");
        require(frame(false).second == 999, "in their order");
        {
            const auto large = context.stage(20 << 20);
            std::memset(large.data, 1, 20 << 20);
        }
        (void)frame(false), (void)frame(false);
        require(count("Scene edits") <= 16 && context.memory().bytes < 8 << 20, "a large one gives its memory back");
        context.diagnostics();
    };
    run(false);
    try {
        run(true);
    } catch (const std::runtime_error& problem) {
        if (!std::string_view(problem.what()).contains("Graphics Tools"))
            throw;
        std::printf("Without the debug layer of Graphics Tools: %s\n", problem.what());
    }
}

void memory() {
    Context context({.software = true, .follow = true});
    require(context.memory().tracked && !context.memory().bytes, "nothing is there");
    auto one = context.buffer(100'000, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Numbers");
    auto two = context.buffer(100'000, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Numbers");
    const auto image = context.create(imageDesc(256, 256, HDR_FORMAT, D3D12_RESOURCE_FLAG_NONE), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_DEFAULT, L"Picture");
    auto report = context.memory();
    std::printf("%s\n%s\n", report.text().c_str(), report.json().c_str());
    require(report.uses.size() == 2 && report.uses[0].name == "Picture" && report.uses[1].count == 2, "by name, the largest first");
    require(report.uses[0].bytes >= 256 * 256 * 8 && report.uses[1].bytes >= 200'000 && report.bytes == report.uses[0].bytes + report.uses[1].bytes, "with their size");
    require(report.program > 1'000'000, "and the program");
    one.Reset(), two.Reset();
    report = context.memory();
    require(report.uses.size() == 1 && report.peak > report.bytes, "what is gone leaves the list");
    require(report.workingSet && *report.workingSet > 0 && report.peakWorkingSet >= report.workingSet &&
            report.peakCommit >= report.program && report.failedResourceAllocations == 0, "Windows process high water marks");
    {
        const auto up = context.buffer(4096, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Copy");
        const auto down = context.buffer(4096, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Copy");
        const auto withCopies = context.memory();
        require(withCopies.transfers && withCopies.transfers->upload >= 4096 && withCopies.transfers->readback >= 4096 &&
                withCopies.bytes == report.bytes + withCopies.transfers->upload + withCopies.transfers->readback,
                "transfer totals agree with default plus upload and readback heaps");
    }
    const auto after = context.memory();
    require(after.bytes == report.bytes && after.transfers && !after.transfers->upload && !after.transfers->readback &&
            after.transfers->peakUpload > 0 && after.transfers->peakReadback > 0, "retiring both copies preserves their peaks");
}

// Charge a pending pair to the target budget without reporting it as resident.
void targetDetail() {
    Context context({.software = true, .follow = true});
    constexpr auto flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    constexpr UINT64 base = 1 << 20;
    TargetView target;
    target.shape.width = 64;
    target.shape.height = 32;
    target.write = 1;
    const auto plan = [&](UINT64 stride) {
        const auto bytes = UINT64(target.shape.width) * target.shape.height * stride;
        const auto desc = bufferDesc(bytes, flags);
        const auto charge = 2 * context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
        target.temporal = {};
        target.temporal.plan = {bytes, charge};
        target.imageBytes = base + charge;
        require(!context.memory().bytes && !target.temporal.bytes && target.residentBytes() == base,
                "a plan is not a resident history");
        return charge;
    };
    unsigned calls = 0;
    const auto make = [&](UINT64 bytes) {
        ++calls;
        TemporalPair pair;
        for (auto& side : pair.data)
            side = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"Temporal detail", flags);
        pair.bytes = bytes * 2;
        pair.allocationBytes = context.memory().bytes;
        return pair;
    };
    for (const UINT64 stride : {8u, 40u}) {
        const auto charge = plan(stride);
        const auto before = calls;
        require(target.prepareDetail(charge, make) && target.prepareDetail(0, make) && calls == before + 1,
                "one pair across repeated temporal views");
        require(target.imageBytes == base + charge && context.memory().bytes == charge && target.write == 1 &&
                    target.temporal.enhanced == (stride == 40) && !target.temporal.plan.perBuffer,
                "the first draw keeps the chosen history, budget and colour index");
    }
    const auto minimum = minimumHistory(target.shape.width, target.shape.height);
    plan(40);
    require(target.prepareDetail(minimum, make) && !target.temporal.enhanced && target.residentBytes() == base + minimum,
            "reduced headroom still fits the output pair");
    plan(40);
    require(!target.prepareDetail(minimum - 1, make) && target.imageBytes == base && !context.memory().bytes,
            "without room even for output, leave the budget to other views");
    const auto charge = plan(40);
    try {
        target.prepareDetail(charge, [](UINT64) -> TemporalPair { throw std::runtime_error("interrupted"); });
        require(false, "history creation exception was swallowed");
    } catch (const std::runtime_error& error) {
        require(std::string_view(error.what()) == "interrupted", "unexpected history creation error");
    }
    require(target.imageBytes == base + charge && target.temporal.plan.perBuffer, "an exception preserves the plan");
    require(!target.prepareDetail(charge, [](UINT64) { return TemporalPair{}; }) && !target.prepareDetail(charge, make) &&
                target.imageBytes == base && !context.memory().bytes,
            "a refusal releases only the reservation and keeps stock until a reset");
    target.shape.width *= 2;
    const auto resized = plan(8);
    require(target.prepareDetail(resized, make) && target.temporal.bytes == UINT64(128) * 32 * 16,
            "a replacement has a fresh plan at the new size");
}

// Deferred scene colour keeps a tiny 1x1 placeholder until first use, grows cleanly,
// and rolls back without mutating the live image or descriptors when allocation fails.
void sceneColour() {
    for (const bool seeing : {false, true}) {
        Context context({.software = true, .follow = true});
        EffectContext effects(context, {});
        Descriptors heap;
        heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SceneColour::VIEWS);
        SceneColour colour;
        colour.seeing = seeing;
        const auto& live = colour.picture;
        const auto grow = [&](UINT w, UINT h) {
            auto next = colour.prepare(effects, w, h);
            context.drain();
            colour.picture = std::move(next);
            colour.views(context, heap);
        };
        require(!colour.fits(1, 1), "unallocated scene colour fits nothing");

        grow(1, 1);
        const auto placeholderBytes = context.memory().bytes;
        require(live.colour.resource && bool(live.distance.resource) == seeing && colour.fits(1, 1) && !colour.fits(1920, 1080) &&
                    live.levels == 1 && placeholderBytes < (1ull << 20),
                "1x1 placeholder keeps valid descriptors without 1080p memory cost");

        const auto expectInvalidGrow = [&](UINT expectedW, UINT expectedH, UINT expectedLevels) {
            const auto* const keptImage = live.colour.resource.Get();
            const auto* const keptDistance = live.distance.resource.Get();
            const auto keptBytes = context.memory().bytes;
            bool failed = false;
            try {
                auto bad = colour.prepare(effects, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION + 1, 1080);
                (void)bad;
            } catch (const std::runtime_error&) {
                failed = true;
            }
            require(failed && live.colour.resource.Get() == keptImage && live.distance.resource.Get() == keptDistance &&
                        live.size == gpu::rhi::Extent{expectedW, expectedH} && live.levels == expectedLevels &&
                        context.memory().bytes == keptBytes,
                    "failed growth preserves the live scene colour image, dimensions and memory");
        };
        expectInvalidGrow(1, 1, 1);

        grow(1920, 1080);
        require(colour.fits(1920, 1080) && colour.fits(1280, 720) && !colour.fits(2048, 1080) &&
                    live.size == gpu::rhi::Extent{1920, 1080} && live.levels == 11 &&
                    context.memory().bytes > placeholderBytes + (20ull << 20),
                "first use grows to cover the view with full mip chain and views");
        expectInvalidGrow(1920, 1080, 11);

        grow(2048, 720);
        require(colour.fits(2048, 1080) && live.size == gpu::rhi::Extent{2048, 1080} && live.levels == 12,
                "subsequent resize growth updates dimensions and levels");
        context.diagnostics();
    }
    {
        Context context({.software = true});
        EffectContext effects(context, {});
        SceneColour colour;
        colour.picture = colour.prepare(effects, 1, 1);
        const auto* const kept = colour.picture.colour.resource.Get();
        context.gpu->RemoveDevice();
        bool lost = false;
        try {
            (void)colour.prepare(effects, 1920, 1080);
        } catch (const gpu::DeviceLost&) {
            lost = true;
        }
        require(lost && colour.picture.colour.resource.Get() == kept && colour.picture.size == gpu::rhi::Extent{1, 1} &&
                    colour.picture.levels == 1,
                "device loss during scene colour growth throws DeviceLost and leaves placeholder intact");
    }
}

// Read the first and last indices and both sides of the break between two copies.
void sceneUpload() {
    constexpr size_t limit = gpu::detail::MapSet::limit;
    for (const bool large : {false, true}) {
        Context context({.software = true, .follow = true});
        Descriptors heap;
        Geometry geometry;
        render::Scene scene;
        scene.materials.emplace_back();
        scene.textures.push_back({"White", 1, 1, 1, render::Format::rgba8, {255, 255, 255, 255}});
        const std::array<render::MaterialMaps, 1> maps{};
        if (!large) {
            try {
                geometry.upload(context, heap, scene, maps);
                require(false, "empty geometry must be refused");
            } catch (const std::invalid_argument&) {
            }
        }
        scene.vertices.resize(3);
        const size_t split = large ? limit / sizeof(uint32_t) : 3;
        scene.indices.resize(split + (large ? 3 * 262144 : 3));
        scene.indices[0] = 1;
        scene.indices[split - 1] = 2;
        scene.indices.back() = 2;
        scene.baked.push_back({.bounce = 27, .sky = .25f});
        geometry.upload(context, heap, scene, maps, {.bakedLight = large, .writableVertices = large});
        require(bool(geometry.vertices->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == large &&
                    !(geometry.indices->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),
                "only a requested vertex buffer accepts pose writes");
        require((geometry.vertices->GetGPUVirtualAddress() + sizeof(render::Vertex)) %
                        D3D12_RAW_UAV_SRV_BYTE_ALIGNMENT == 0,
                "a one-vertex prefix preserves the root UAV alignment");
        const auto report = context.memory();
        require(std::ranges::none_of(report.uses, [](const auto& use) { return use.kind == render::MemoryKind::transfer; }),
                "all startup staging is released");
        require(report.peak <= report.bytes + limit + context.reach(D3D12_HEAP_TYPE_UPLOAD),
                "even one oversized scene buffer stays within the upload budget");
        require(bool(geometry.baked) == large, "baked light is optional");
        const auto allocator = context.allocator();
        const auto list = context.commandList(*allocator.Get());
        const auto result = context.buffer(64, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Samples");
        list->CopyBufferRegion(result.Get(), 0, geometry.indices.Get(), 0, 4);
        list->CopyBufferRegion(result.Get(), 4, geometry.indices.Get(), 4 * (split - 1), 8);
        list->CopyBufferRegion(result.Get(), 12, geometry.indices.Get(), 4 * (scene.indices.size() - 1), 4);
        if (large)
            list->CopyBufferRegion(result.Get(), 16, geometry.baked.Get(), 0, 3 * sizeof(render::BakedLight));
        context.wait(context.submit(*list.Get()));
        const Mapping mapped(*result.Get(), {0, 64});
        constexpr std::array<uint32_t, 4> expected{1, 2, 0, 2};
        require(!std::memcmp(mapped.data(), expected.data(), sizeof(expected)), "all index copies reach their offsets");
        if (large) {
            const std::array<render::BakedLight, 3> light{scene.baked.front(), {}, {}};
            require(!std::memcmp(mapped.data() + 16, light.data(), sizeof(light)), "the baked light tail is neutral");
        }
        context.diagnostics();
    }
}

// Compare every light, including the neutral suffix and the holes between
// published edits. An unlisted change in Scene::baked must stay on the CPU.
void bakedLamps() {
    using Light = render::BakedLight;
    using Range = render::SceneEdit::Range;
    constexpr unsigned count = 65536;
    enum class Fixture { belowThreshold, tinted, neutral };
    enum class Storage { interleaved, constant, stream };
    Context context({.software = true, .follow = true});
    for (auto fixture : {Fixture::belowThreshold, Fixture::tinted, Fixture::neutral}) {
        Descriptors heap;
        Geometry geometry;
        render::Scene scene;
        scene.vertices.resize(fixture == Fixture::belowThreshold ? count - 1 : count);
        scene.indices = {0, 1, 2};
        scene.materials.emplace_back();
        const auto maps = render::bindMaterials(scene);
        scene.baked.resize(count - 3);
        scene.baked[1] = {.bounce = 27, .sky = .25f};
        scene.baked[127] = {.bounce = 81, .sky = .625f};
        if (fixture == Fixture::tinted)
            scene.baked.back().lamps = {255, 255, 255, 254};
        auto expected = scene.baked;
        geometry.upload(context, heap, scene, maps, {.bakedLight = true});
        require(scene.baked == expected, "upload preserves CPU baked light");
        expected.resize(scene.vertices.size());
        const auto verify = [&](Storage storage) {
            const bool split = storage != Storage::interleaved, constant = storage == Storage::constant;
            const size_t stride = split ? 8 : sizeof(Light);
            const size_t bytes = stride * expected.size();
            const size_t lampBytes = split ? (constant ? 4 : 4 * expected.size()) : 0;
            const size_t sky = split ? 4 : 8;
            require(geometry.baked && geometry.bakedView.BufferLocation == geometry.baked->GetGPUVirtualAddress() &&
                        geometry.bakedView.StrideInBytes == stride && geometry.bakedView.SizeInBytes == bytes &&
                        geometry.skyView.BufferLocation == geometry.bakedView.BufferLocation + sky &&
                        geometry.skyView.StrideInBytes == stride && geometry.skyView.SizeInBytes == bytes - sky &&
                        bool(geometry.lamps) == split,
                    "baked light view matches the live vertices");
            if (split)
                require(geometry.lampsView.BufferLocation == geometry.lamps->GetGPUVirtualAddress() &&
                            geometry.lampsView.StrideInBytes == (constant ? 0u : 4u) &&
                            geometry.lampsView.SizeInBytes == lampBytes &&
                            (!constant || geometry.lamps->GetDesc().Width == 4),
                        "one shared white word or one lamp word per vertex");
            else
                require(geometry.lampsView.BufferLocation == geometry.bakedView.BufferLocation + 4 &&
                            geometry.lampsView.StrideInBytes == stride && geometry.lampsView.SizeInBytes == bytes - 4,
                        "interleaved lamp view selects the middle word");
            require(geometry.bakedCapacity == geometry.baked->GetDesc().Width + (split ? geometry.lamps->GetDesc().Width : 0),
                    "baked capacity counts both streams once");
            const auto result = context.buffer(bytes + lampBytes, D3D12_RESOURCE_STATE_COPY_DEST,
                                               D3D12_HEAP_TYPE_READBACK, L"Baked light check");
            const auto allocator = context.allocator();
            const auto list = context.commandList(*allocator.Get());
            list->CopyBufferRegion(result.Get(), 0, geometry.baked.Get(), 0, bytes);
            if (split)
                list->CopyBufferRegion(result.Get(), bytes, geometry.lamps.Get(), 0, lampBytes);
            context.wait(context.submit(*list.Get()));
            const Mapping mapped(*result.Get(), {0, bytes + lampBytes});
            for (size_t i = 0; i < expected.size(); ++i) {
                Light got;
                const auto* row = mapped.data() + i * stride;
                if (split) {
                    std::memcpy(&got.bounce, row, 4);
                    std::memcpy(&got.sky, row + 4, 4);
                    std::memcpy(got.lamps.data(), mapped.data() + bytes + (constant ? 0 : i * 4), 4);
                } else {
                    std::memcpy(&got, row, sizeof(got));
                }
                if (got != expected[i])
                    throw std::runtime_error("Wrong baked light at vertex " + std::to_string(i));
            }
            require(!geometry.collect(context), "completed lamp edits retire their buffers");
            context.diagnostics();
        };
        if (fixture != Fixture::neutral) {
            verify(Storage::interleaved);
            continue;
        }
        verify(Storage::constant);
        const auto edit = [&](const auto& ranges) {
            const auto cpu = scene.baked;
            const auto result = geometry.edit(context, heap, scene, {.vertices = ranges});
            require(cpu == scene.baked, "lamp edits preserve the CPU light data");
            expected.resize(scene.vertices.size());
            for (const auto& range : ranges)
                for (auto i = range.first; i < range.first + range.count; ++i)
                    expected[i] = i < cpu.size() ? cpu[i] : Light{};
            return result;
        };
        scene.vertices[9].position.x = 2;
        edit(std::array{Range{9, 1}});
        verify(Storage::constant);

        scene.baked[1].lamps = {1, 2, 3, 4};
        scene.baked[127].lamps = {5, 6, 7, 8}; // Pending in the gap.
        scene.baked.back() = {.bounce = 77, .lamps = {9, 10, 11, 12}, .sky = .5f};
        edit(std::array{Range{1, 2}, Range{count - 4, 4}});
        verify(Storage::stream);

        scene.vertices.resize(count + 5);
        scene.baked.resize(count + 3);
        scene.baked.back() = {.bounce = 123, .lamps = {13, 14, 15, 16}, .sky = .125f};
        require(edit(std::array{Range{count, 5}}).grew, "growing geometry keeps the promoted lamp stream");
        verify(Storage::stream);

        scene.baked[1].lamps = Light{}.lamps;
        edit(std::array{Range{1, 1}, Range{127, 1}});
        verify(Storage::stream);
    }
}

// Recreating a device's resources reads the original source again. A failed
// read leaves the same scene available for the retry.
void deferredImage() {
    struct Image final : render::TextureSource {
        std::array<uint8_t, 4> pixel{12, 86, 145, 255};
        mutable unsigned reads = 0;
        bool missing = false;
        size_t size() const noexcept override { return pixel.size(); }
        void read(std::span<uint8_t> out) const override {
            ++reads;
            if (missing)
                throw std::runtime_error("Missing pixel");
            require(out.size() == pixel.size(), "one complete image requested");
            std::ranges::copy(pixel, out.begin());
        }
    };
    Context context({.software = true});
    const auto source = std::make_shared<Image>();
    render::Scene scene;
    scene.vertices.resize(3);
    scene.indices = {0, 1, 2};
    scene.materials.emplace_back();
    scene.textures.push_back({"Swatch", 1, 1, 1, render::Format::rgba8, {}, {}, source});
    const std::array<render::MaterialMaps, 1> maps{};
    for (unsigned attempt = 1; attempt <= 3; ++attempt) {
        Descriptors heap;
        Geometry geometry;
        source->missing = attempt == 2;
        try {
            geometry.upload(context, heap, scene, maps);
            require(!source->missing, "the uploading device must report a failed read");
        } catch (const std::runtime_error& error) {
            if (!source->missing || std::string_view(error.what()) != "Missing pixel")
                throw;
        }
        require(source->reads == attempt && scene.textures[0].source == source && scene.textures[0].bytes.empty(),
                "each upload reads once and keeps the source in the scene");
        if (source->missing)
            continue;
        const auto stats = geometry.textureStats();
        require(stats.sourceBytes == 4 && stats.gpuBytes == 4 && !stats.transcodedCount,
                "the full image counts even without owned bytes");
        const auto allocator = context.allocator();
        const auto list = context.commandList(*allocator.Get());
        const auto result = context.buffer(256, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Pixel");
        D3D12_TEXTURE_COPY_LOCATION from{}, to{};
        from.pResource = geometry.textures.front().Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.pResource = result.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        const auto desc = from.pResource->GetDesc();
        context.gpu->GetCopyableFootprints(&desc, 0, 1, 0, &to.PlacedFootprint, nullptr, nullptr, nullptr);
        transition(*list.Get(), *from.pResource, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        context.wait(context.submit(*list.Get()));
        const Mapping mapped(*result.Get(), {0, 4});
        require(!std::memcmp(mapped.data(), source->pixel.data(), 4), "the same texel reaches the device again");
        context.diagnostics();
    }
}

void skinRetry(render::Skinning::Weights format) {
    render::Scene scene;
    scene.draws.resize(1);
    scene.deform = {0, 0, 0};
    scene.vertices.resize(3, {glm::vec3(0), glm::vec3(0), glm::vec2(0), glm::vec4(0), glm::vec4(0)});
    std::vector<render::SkinWeights> weights(3);
    for (auto& weight : weights)
        weight.weights[0] = 1;
    const render::SkinActor actor{scene.vertices, weights, 1, 0};
    render::Skinning setup(scene, std::span(&actor, 1), render::Skinning::Rest::scene,
                           render::Skinning::Output::separate, format);
    SkinUpdates uploads;
    const auto plan = [&] {
        uploads.begin(); // No commit between calls simulates an abandoned command list.
        return uploads.plan(setup);
    };
    const auto needsWeights = [&] { return uploads.needsWeights(setup, setup.vertices()); };
    require(plan() && needsWeights() && plan() && needsWeights(),
            "retry both streams when no data reached the device");
    uploads.committed();
    require(!needsWeights() && uploads.needsWeights(setup, 0), "fixed weights stay valid in the same buffers only");
    require(setup.restart(0), "reset motion before drawing the uploaded character");
    require(!plan() && uploads.pieces.empty() && !plan() && uploads.pieces.empty(),
            "retrying a pose keeps the completed upload");

    auto shape = scene.vertices;
    const std::array<render::SkinRun, 2> changes{{{0, 1}, {2, 1}}};
    for (const auto& change : changes) {
        shape[change.first].position.x = 1;
        require(setup.reshape(0, shape, std::span(&change, 1)), "reshape one vertex");
        require(!plan() && !needsWeights(), "a partial reshape uploads only the changed rest vertices");
    }
    uploads.begin();
    uploads.committed(); // An intervening view without a pose must not adopt the abandoned changes.
    require(!plan() && std::ranges::equal(uploads.pieces, changes), "retry every unsubmitted change");
    const render::SkinRun overlap{0, 2};
    for (int i = 0; i < 8; ++i) {
        shape[0].position.x += 1;
        require(setup.reshape(0, shape, std::span(&overlap, 1)), "edit the same range before a retry");
        require(!plan() && uploads.pieces.size() == 1 && uploads.pieces.front() == render::SkinRun{0, 3},
                "upload each final vertex once even with overlapping retries");
    }
    uploads.committed();
    require(!plan() && uploads.pieces.empty(), "do not replay submitted changes");
    for (int i = 0; i < 300; ++i) {
        shape[0].position.x += 1;
        require(setup.reshape(0, shape), "reshape until the change history expires");
    }
    require(plan() && !needsWeights(), "expired history resends all rest vertices but keeps fixed weights");
    uploads.submitted.reset();
    require(plan() && needsWeights() && uploads.pieces.size() == 1 && uploads.pieces.front().count == 3,
            "replacement storage needs both streams after an abandoned copy");

    render::Skinning growing(scene);
    const auto id = growing.add(actor);
    SkinUpdates live;
    (void)live.plan(growing);
    live.committed();
    require(growing.remove(id), "free the actor slot");
    weights[0].joints[0] = 1;
    const render::SkinActor other{scene.vertices, weights, 2, 0};
    require(growing.add(other) == id && !live.plan(growing) && !live.pieces.empty() &&
                live.needsWeights(growing, growing.vertices()),
            "a new actor in a reused slot needs new weights");
}

void fixedSkin(render::Skinning::Output destination, size_t weightBytes = 64) {
    Context context({.software = true, .follow = true});
    const auto before = context.latest();
    constexpr size_t limit = 32u << 20;
    const size_t stride = sizeof(render::Vertex) + weightBytes;
    const size_t split = (limit - context.reach(D3D12_HEAP_TYPE_UPLOAD)) / stride;
    const size_t count = limit / stride + 7;
    render::Scene scene;
    scene.draws.resize(1);
    scene.deform = {0, 0, 0};
    scene.vertices.resize(count, {glm::vec3(0), glm::vec3(0), glm::vec2(0), glm::vec4(0), glm::vec4(0)});
    std::vector<render::SkinWeights> weights(count);
    for (size_t i = 0; i < count; ++i) {
        scene.vertices[i].position.x = float(i);
        weights[i].weights[7] = 1;
        weights[i].joints[7] = uint32_t(i % 5);
    }
    {
        render::Scene triangle;
        triangle.draws.resize(1);
        triangle.deform = {0, 0, 0};
        triangle.vertices.assign(scene.vertices.begin(), scene.vertices.begin() + 3);
        const render::SkinActor part{triangle.vertices, std::span(weights).first(3), 5, 0};
        const render::Skinning setup(triangle, std::span(&part, 1));
        require(!SkinStorage::initial(context, setup).source, "a small fixed setup still uploads with its first pose");
    }
    {
        render::Skinning growing(scene);
        growing.follow();
        require(!SkinStorage::initial(context, growing).source, "a growing setup stays on the frame path");
    }
    if (weightBytes == 48) {
        // Distinct counts on either side of the staging refill. The highest
        // global joint appears in both halves of a packed word.
        weights[split - 1] = {{65535, 3, 0, 0, 1, 0, 5, 65535}, {.23f, .11f, 0, 0, .15f, 0, .3f, .2101f}};
        weights[split] = {{65535, 65535, 1, 0, 3, 1, 2, 4}, {.1f, .2f, .15f, .15f, .075f, .125f, .03f, .1701f}};
    }
    const render::SkinActor actor{scene.vertices, weights, weightBytes == 48 ? 65536u : 5u, 0};
    using Weights = render::Skinning::Weights;
    const render::Skinning fixed(scene, std::span(&actor, 1), render::Skinning::Rest::scene, destination,
                                 weightBytes == 64 ? Weights::full : Weights::compact);
    ++scene.deform.revision;
    try {
        (void)SkinStorage::initial(context, fixed);
        require(false, "stale borrowed vertices must fail");
    } catch (const std::invalid_argument&) {
    }
    --scene.deform.revision;
    require(context.latest() == before && !context.memory().bytes, "no refused or editable upload reached the queue");
    const auto data = SkinStorage::initial(context, fixed);
    require(context.latest() == before + 2 && context.finished(context.latest()), "both skin uploads completed");
    const bool direct = destination == render::Skinning::Output::scene;
    require(data.source->GetDesc().Width == fixed.rest().size_bytes() &&
                fixed.compactWeights() == (weightBytes == 32) && fixed.weightStride() == weightBytes &&
                data.influences->GetDesc().Width == count * weightBytes &&
                (direct ? !data.scratch : data.scratch && data.scratch->GetDesc().Width == fixed.rest().size_bytes()),
            "fixed skin storage fits the actual count, with a separate result only when requested");
    const auto report = context.memory();
    require(report.peak <= report.bytes + limit && report.uses.size() == (direct ? 2u : 3u), "bounded skin staging is gone");
    const std::array<size_t, 4> probes{0, split - 1, split, count - 1};
    const auto allocator = context.allocator();
    const auto list = context.commandList(*allocator.Get());
    const auto result = context.buffer(stride * probes.size(), D3D12_RESOURCE_STATE_COPY_DEST,
                                       D3D12_HEAP_TYPE_READBACK, L"Skin samples");
    for (size_t i = 0; i < probes.size(); ++i) {
        list->CopyBufferRegion(result.Get(), i * stride, data.source.Get(),
                               probes[i] * sizeof(render::Vertex), sizeof(render::Vertex));
        list->CopyBufferRegion(result.Get(), i * stride + sizeof(render::Vertex), data.influences.Get(),
                               probes[i] * weightBytes, weightBytes);
    }
    context.wait(context.submit(*list.Get()));
    const Mapping mapped(*result.Get(), {0, stride * probes.size()});
    for (size_t i = 0; i < probes.size(); ++i) {
        const auto* at = mapped.data() + i * stride;
        const render::detail::SkinFour four{{uint32_t(probes[i] % 5)}, {1}};
        const auto row = fixed.influence(probes[i]);
        render::detail::SkinPairs paired;
        const void* expected = &row;
        if (weightBytes == 32)
            expected = &four;
        if (weightBytes == 48) {
            std::memcpy(paired.weights, row.weights, sizeof(row.weights));
            for (unsigned j = 0; j < 4; ++j)
                paired.joints[j] = row.joints[2 * j] | (row.joints[2 * j + 1] << 16);
            expected = &paired;
        }
        require(!std::memcmp(at, &fixed.rest()[probes[i]], sizeof(render::Vertex)) &&
                    !std::memcmp(at + sizeof(render::Vertex), expected, weightBytes),
                "both streams survived staging reuse at the boundary");
    }
    context.diagnostics();
}

void slotReach() {
    Context context({.software = true});
    const UINT64 reach = context.reach(D3D12_HEAP_TYPE_UPLOAD);
    require(reach > 0, "software upload buffers carry constant reach");

    Slot slot;
    const std::array<std::byte, 256> block256{};
    const std::array<std::byte, 768> block768{};

    slot.serial = context.submit(slot.begin(context, block256, {}));
    context.wait(slot.serial);
    require(slot.upload != nullptr && slot.upload->GetDesc().Width >= block256.size() + reach,
            "initial slot upload buffer covers data and constant reach");

    slot.serial = context.submit(slot.begin(context, block768, {}));
    context.wait(slot.serial);
    require(slot.upload != nullptr && slot.upload->GetDesc().Width >= block768.size() + reach,
            "grown slot upload buffer covers data and constant reach");
    const ID3D12Resource* const grown = slot.upload.Get();

    slot.serial = context.submit(slot.begin(context, block768, {}));
    context.wait(slot.serial);
    require(slot.upload.Get() == grown,
            "slot upload buffer is reused for the same size");
}

void volumeSolids() {
    const UINT allOne = UINT(D3D12_FORMAT_SUPPORT1_TEXTURE3D) | UINT(D3D12_FORMAT_SUPPORT1_SHADER_LOAD) |
                        UINT(D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE) |
                        UINT(D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW);
    require(VolumePass::solidsFormat(static_cast<D3D12_FORMAT_SUPPORT1>(allOne),
                                     D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) == VolumePass::SOLIDS,
            "two-channel solids require 3D texture, SRV load/sample and typed UAV store only (typed UAV load optional)");
    for (const auto missing : {D3D12_FORMAT_SUPPORT1_TEXTURE3D, D3D12_FORMAT_SUPPORT1_SHADER_LOAD,
                               D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE, D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW})
        require(VolumePass::solidsFormat(static_cast<D3D12_FORMAT_SUPPORT1>(allOne & ~UINT(missing)),
                                         D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) == HDR_FORMAT,
                "missing any required Support1 flag falls back to HDR_FORMAT");
    require(VolumePass::solidsFormat(static_cast<D3D12_FORMAT_SUPPORT1>(allOne), D3D12_FORMAT_SUPPORT2_NONE) == HDR_FORMAT,
            "missing typed UAV store falls back to HDR_FORMAT");

    // Both formats can fit in the same 64 KiB allocation for small grids.
    // Compare committed bytes across many whole tiles.
    constexpr glm::uvec3 cells{64, 64, 64};
    constexpr std::uint64_t count = std::uint64_t(cells.x) * cells.y * cells.z;
    require(VolumePass::slotBytes(cells, VolumePass::SOLIDS) == gpu::detail::volumeBytes(cells) - count * 4 &&
                VolumePass::slotBytes(cells, HDR_FORMAT) == gpu::detail::volumeBytes(cells),
            "volume slot accounting reflects two-channel solids and four-channel fallback");

    Context context({.software = true, .follow = true});
    const auto chosen = VolumePass::solidsFormat(*context.gpu.Get());
    require(chosen == VolumePass::SOLIDS, "WARP FL12_0 selects two-channel R16G16_FLOAT solids");
    const auto make = [&](DXGI_FORMAT format) {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        desc.Width = cells.x;
        desc.Height = cells.y;
        desc.DepthOrArraySize = UINT16(cells.z);
        desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        const D3D12_HEAP_PROPERTIES place{D3D12_HEAP_TYPE_DEFAULT};
        Resource made;
        check(context.gpu->CreateCommittedResource(&place, D3D12_HEAP_FLAG_NONE, &desc, VolumePass::READS, nullptr,
                                                   IID_PPV_ARGS(&made)),
              "Create volume solids probe");
        const auto bytes = context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
        return std::pair{std::move(made), bytes};
    };
    const auto [narrow, narrowBytes] = make(chosen);
    const auto [wide, wideBytes] = make(HDR_FORMAT);
    require(narrow->GetDesc().Format == VolumePass::SOLIDS && wide->GetDesc().Format == HDR_FORMAT &&
                narrowBytes < wideBytes,
            "native R16G16_FLOAT 3D solids take less GPU memory than RGBA16F");
    Descriptors heap;
    heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2);
    context.gpu->CreateUnorderedAccessView(narrow.Get(), nullptr, nullptr, heap.cpu(0));
    context.gpu->CreateShaderResourceView(narrow.Get(), nullptr, heap.cpu(1));
    context.diagnostics();
}

void sceneColourResizeRetry() {
    Context context({.software = true});
    EffectContext effects(context, {});
    Descriptors srvs, rtvs;
    srvs.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SceneColour::VIEWS);
    rtvs.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, FRAME_COUNT);
    Display display;
    display.resize(context, rtvs, 64, 64);
    SceneColour colour;
    colour.seeing = true;
    const auto& live = colour.picture;
    colour.picture = colour.prepare(effects, 64, 64);
    colour.views(context, srvs);

    const auto* const liveDisplay = &display.surface(0);
    const auto* const liveColour = live.colour.resource.Get();
    const auto* const liveDistance = live.distance.resource.Get();

    const UINT oversized = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION + 1;
    require(!colour.fits(oversized, oversized), "oversized resize needs a larger scene-colour copy");
    bool failed = false;
    try {
        auto next = colour.prepare(effects, oversized, oversized);
        display.resize(context, rtvs, oversized, oversized);
        context.drain();
        colour.picture = std::move(next);
    } catch (const std::runtime_error&) {
        failed = true;
    }
    require(failed, "staged scene-colour allocation failure aborts before display resize");
    const auto unchanged = display.surface(0).GetDesc();
    require(&display.surface(0) == liveDisplay && unchanged.Width == 64u && unchanged.Height == 64u,
            "failed scene-colour staging leaves the live display surface and dimensions intact");
    require(live.colour.resource.Get() == liveColour && live.distance.resource.Get() == liveDistance &&
                live.size == gpu::rhi::Extent{64, 64} && colour.fits(64, 64),
            "failed scene-colour staging leaves the live transmission images intact");

    require(!colour.fits(128, 96), "larger retry still needs to grow scene-colour");
    auto next = colour.prepare(effects, 128, 96);
    require(bool(next) && next.size == gpu::rhi::Extent{128, 96}, "retry prepares the replacement copy");
    display.resize(context, rtvs, 128, 96);
    context.drain();
    colour.picture = std::move(next);
    colour.views(context, srvs);
    const auto grown = display.surface(0).GetDesc();
    require(grown.Width == 128u && grown.Height == 96u, "retry resizes the display surface");
    require(live.colour.resource.Get() != liveColour && live.distance.resource.Get() != liveDistance &&
                live.size == gpu::rhi::Extent{128, 96} && colour.fits(128, 96),
            "retry adopts and rebinds the grown scene-colour images");
    context.diagnostics();
}

void textureSharing() {
    struct Source final : render::TextureSource {
        std::vector<std::uint8_t> data;
        mutable std::atomic_uint reads{0};
        unsigned failAfter = UINT32_MAX;
        std::size_t size() const noexcept override { return data.size(); }
        void read(std::span<std::uint8_t> out) const override {
            if (++reads > failAfter)
                throw std::runtime_error("Simulated texture read failure");
            require(out.size() == data.size(), "complete texture source read");
            std::ranges::copy(data, out.begin());
        }
    };
    const auto makeChain = [](unsigned side, std::uint8_t seed) {
        const unsigned levels = unsigned(std::bit_width(side));
        std::vector<std::uint8_t> bytes(size_t(render::textureByteSize(render::Format::rgba8, side, side, levels)));
        for (size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = std::uint8_t((seed + i * 37u + (i >> 8) * 13u) & 255u);
        return bytes;
    };
    const auto makeSource = [](std::vector<std::uint8_t> data, unsigned failAfter = UINT32_MAX) {
        auto s = std::make_shared<Source>();
        s->data = std::move(data);
        s->failAfter = failAfter;
        return s;
    };

    // Pure helper checks: eligibility, stillShared bounds, collision verification and bucket saturation skip.
    {
        const render::Texture placeholder{"white", 1, 1, 1, render::Format::rgba8, {255, 255, 255, 255}};
        render::Texture streamed{"stream", 4, 4, 1, render::Format::rgba8, std::vector<std::uint8_t>(64, 1)};
        streamed.finer = std::make_shared<render::FinerLevels>();
        const render::Texture deferred{"def", 4, 4, 1, render::Format::rgba8, {}, {}, makeSource(std::vector<std::uint8_t>(64, 3))};
        const render::Texture normal{"normal", 4, 4, 1, render::Format::rgba8, std::vector<std::uint8_t>(64, 2)};
        const std::array<Volume, 1> vols{{{3u, 4, 2, {}}}};
        require(!texture_share::eligible(placeholder, 0, {}) && !texture_share::eligible(streamed, 1, {}) &&
                    !texture_share::eligible(deferred, 2, {}) && !texture_share::eligible(normal, 3, vols) &&
                    texture_share::eligible(normal, 4, vols),
                "skip placeholders, streams, source-backed textures and external volumes");
        require(!texture_share::stillShared({}, 0) && !texture_share::stillShared({}, 5),
                "stillShared guards out-of-range slot indices");

        // Extra collisions beyond MAX_BUCKET cleanly skip sharing instead of false-matching or growing unboundedly.
        const auto base = makeChain(64, 11);
        std::vector<render::Texture> colliding;
        texture_share::Index index;
        for (size_t k = 0; k <= texture_share::MAX_BUCKET; ++k) {
            auto bytes = base;
            bytes[64] = std::uint8_t(bytes[64] ^ (k + 1)); // Between sample windows [0..64) and [1452..1516).
            colliding.push_back({"c" + std::to_string(k), 64, 64, 7, render::Format::rgba8, std::move(bytes)});
            const auto key = texture_share::fingerprint(colliding.back(), render::Format::rgba8);
            require(!index.find(key, colliding.back(), colliding), "distinct colliding texture never false-matches");
            index.remember(key, k);
        }
        const auto key0 = texture_share::fingerprint(colliding[0], render::Format::rgba8);
        const auto keyExtra = texture_share::fingerprint(colliding.back(), render::Format::rgba8);
        require(key0 == keyExtra && index.find(key0, colliding[0], colliding) == std::optional<size_t>(0) &&
                    !index.find(keyExtra, colliding.back(), colliding),
                "first MAX_BUCKET colliding representatives match while extra collisions skip");
    }

    const auto run = [&](bool validate) {
        Context context({.validate = validate, .software = true, .follow = true});
        render::Scene scene;
        scene.vertices.resize(3);
        scene.indices = {0, 1, 2};

        const auto chainA = makeChain(64, 17);
        auto chainCollide = chainA;
        chainCollide[64] ^= 0x5Au; // Between sample windows [0..64) and [1452..1516) on 64x64 full mip chain.
        const auto chainB = makeChain(64, 91);
        const auto chainC = makeChain(64, 143);
        const auto chainD = makeChain(64, 189);
        const std::vector<std::uint8_t> small4(64, 77);
        const std::vector<std::byte> volBytes(4 * 4 * 2 * 4, std::byte{9});
        const auto s0 = makeSource(chainA);
        const auto s1 = makeSource(chainA);

        require(texture_share::fingerprint({"a", 64, 64, 7, render::Format::rgba8, chainA}, render::Format::rgba8) ==
                    texture_share::fingerprint({"c", 64, 64, 7, render::Format::rgba8, chainCollide}, render::Format::rgba8),
                "collision fixture must share sample fingerprint");

        scene.textures.push_back({"dup0", 64, 64, 7, render::Format::rgba8, chainA});                 // 0
        scene.textures.push_back({"dup1", 64, 64, 7, render::Format::rgba8, chainA});                 // 1 -> shares 0
        scene.textures.push_back({"collide", 64, 64, 7, render::Format::rgba8, chainCollide});        // 2 -> differs at byte 64
        scene.textures.push_back({"srgbSameBytes", 64, 64, 7, render::Format::srgb8, chainA});        // 3 -> differs in format
        scene.textures.push_back({"distinct", 64, 64, 7, render::Format::rgba8, chainB});             // 4 -> distinct key
        scene.textures.push_back({"src0", 64, 64, 7, render::Format::rgba8, {}, {}, s0});             // 5 -> source-backed skipped
        scene.textures.push_back({"src1", 64, 64, 7, render::Format::rgba8, {}, {}, s1});             // 6 -> source-backed skipped
        scene.textures.push_back({"white", 1, 1, 1, render::Format::rgba8, {255, 255, 255, 255}});    // 7 -> placeholder
        scene.textures.push_back({"free", 1, 1, 1, render::Format::rgba8, {255, 255, 255, 255}});     // 8 -> placeholder
        scene.textures.push_back({"stream", 4, 4, 1, render::Format::rgba8, small4, std::make_shared<render::FinerLevels>()}); // 9 -> stream
        scene.textures.push_back({"staticSameAsStream", 4, 4, 1, render::Format::rgba8, small4});     // 10 -> must not share stream
        scene.textures.push_back({"vol", 4, 4, 1, render::Format::rgba8, small4});                    // 11 -> external volume
        scene.textures.push_back({"staticSameAsVol", 4, 4, 1, render::Format::rgba8, small4});        // 12 -> shares 10, not 11
        scene.textures.push_back({"triA0", 64, 64, 7, render::Format::rgba8, chainC});                // 13
        scene.textures.push_back({"triA1", 64, 64, 7, render::Format::rgba8, chainC});                // 14 -> shares 13
        scene.textures.push_back({"triA2", 64, 64, 7, render::Format::rgba8, chainC});                // 15 -> shares 13
        scene.textures.push_back({"triB0", 64, 64, 7, render::Format::rgba8, chainD});                // 16
        scene.textures.push_back({"triB1", 64, 64, 7, render::Format::rgba8, chainD});                // 17 -> shares 16
        scene.textures.push_back({"triB2", 64, 64, 7, render::Format::rgba8, chainD});                // 18 -> shares 16

        size_t uastcBase = SIZE_MAX;
        if (gpu::detail::hasBasisTranscoder()) {
            constexpr std::array<std::uint8_t, 16> block{23, 153, 76, 230, 63, 181, 138, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            std::vector<std::uint8_t> uBytes(48);
            for (size_t b = 0; b < 3; ++b)
                std::ranges::copy(block, uBytes.begin() + std::ptrdiff_t(b * 16));
            uastcBase = scene.textures.size();
            scene.textures.push_back({"u0", 4, 4, 3, render::Format::uastc, uBytes});
            scene.textures.push_back({"u1", 4, 4, 3, render::Format::uastc, uBytes});
            scene.textures.push_back({"uSrgb", 4, 4, 3, render::Format::uastcsrgb, uBytes});
        }

        scene.materials.push_back({.name = "m0", .albedo = 0, .normal = 1, .orm = 2});
        scene.materials.push_back({.name = "m1", .albedo = 13, .normal = 14, .orm = 15});
        scene.materials.push_back({.name = "m2", .albedo = 16, .normal = 17, .orm = 18});
        const auto maps = render::bindMaterials(scene); // Appends "flat" placeholder.
        const std::array<Volume, 1> volumes{{{11u, 4, 2, volBytes}}};

        Descriptors heap;
        Geometry geometry;
        geometry.upload(context, heap, scene, maps, {.volumes = volumes});

        require(geometry.textures[0].Get() == geometry.textures[1].Get(), "identical in-memory mip chains share one resource");
        require(geometry.textures[2].Get() != geometry.textures[0].Get(), "sample collision with different interior byte is never shared");
        require(geometry.textures[3].Get() != geometry.textures[0].Get(), "different format with identical bytes is never shared");
        require(geometry.textures[4].Get() != geometry.textures[0].Get(), "distinct textures keep separate resources");
        require(geometry.textures[5].Get() != geometry.textures[0].Get() &&
                    geometry.textures[5].Get() != geometry.textures[6].Get() &&
                    s0->reads == 1 && s1->reads == 1,
                "source-backed textures skip sharing and are read once");
        require(geometry.textures[7].Get() != geometry.textures[8].Get(), "1x1 placeholders are skipped");
        require(geometry.textures[9].Get() != geometry.textures[10].Get(), "streaming textures are skipped");
        require(geometry.textures[11]->GetDesc().Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D &&
                    geometry.textures[11].Get() != geometry.textures[12].Get() &&
                    geometry.textures[10].Get() == geometry.textures[12].Get(),
                "external 3D volume is skipped while identical static 2D copies share");
        require(geometry.textures[13].Get() == geometry.textures[14].Get() &&
                    geometry.textures[13].Get() == geometry.textures[15].Get() &&
                    geometry.textures[16].Get() == geometry.textures[17].Get() &&
                    geometry.textures[16].Get() == geometry.textures[18].Get(),
                "identical in-memory groups share one resource each");

        size_t expectedShared = 6; // {1->0}, {12->10}, {14,15->13}, {17,18->16}
        if (uastcBase != SIZE_MAX) {
            require(geometry.textures[uastcBase].Get() == geometry.textures[uastcBase + 1].Get() &&
                        geometry.textures[uastcBase].Get() != geometry.textures[uastcBase + 2].Get(),
                    "identical in-memory UASTC pairs share transcoded BC7 and stay distinct from sRGB");
            ++expectedShared;
        }

        const auto stats = geometry.textureStats();
        std::uint64_t expectedSourceBytes = 0;
        for (const auto& t : scene.textures)
            expectedSourceBytes += t.byteCount();
        require(stats.count == scene.textures.size() && stats.sourceBytes == expectedSourceBytes &&
                    geometry.sourceFormats().size() == scene.textures.size() &&
                    (uastcBase == SIZE_MAX ? stats.transcodedCount == 0u : stats.transcodedCount == 3u),
                "per-slot logical metadata and counts are preserved");

        const auto textureMemory = [&] {
            std::pair<std::uint64_t, std::uint64_t> out{0, 0};
            for (const auto& use : context.memory().uses)
                if (use.kind == render::MemoryKind::texture)
                    out.first += use.count, out.second += use.bytes;
            return out;
        };
        const auto [initialCount, initialBytes] = textureMemory();
        require(initialCount == scene.textures.size() - expectedShared,
                "actual D3D12 memory tracking reflects shared GPU resources");

        const auto readTexel = [&](ID3D12Resource* resource, UINT mip, UINT x, UINT y) {
            const auto allocator = context.allocator();
            const auto list = context.commandList(*allocator.Get());
            const auto desc = resource->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
            UINT64 total = 0;
            context.gpu->GetCopyableFootprints(&desc, mip, 1, 0, &fp, nullptr, nullptr, &total);
            const auto out = context.buffer(total, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Texel");
            D3D12_TEXTURE_COPY_LOCATION from{}, to{};
            from.pResource = resource;
            from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            from.SubresourceIndex = mip;
            to.pResource = out.Get();
            to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            to.PlacedFootprint = fp;
            transition(*list.Get(), *resource, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
            transition(*list.Get(), *resource, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
            context.wait(context.submit(*list.Get()));
            const Mapping mapped(*out.Get(), {0, SIZE_T(total)});
            std::array<std::uint8_t, 4> pixel{};
            std::memcpy(pixel.data(), mapped.data() + fp.Offset + SIZE_T(y) * fp.Footprint.RowPitch + SIZE_T(x) * 4, 4);
            return pixel;
        };
        const auto at = [](const std::vector<std::uint8_t>& buf, size_t offset) {
            return std::array<std::uint8_t, 4>{buf[offset], buf[offset + 1], buf[offset + 2], buf[offset + 3]};
        };
        const auto retiredFor = [&](ID3D12Resource* ptr) {
            std::pair<unsigned, UINT64> info{0, 0};
            for (const auto& item : geometry.retired)
                if (item.object.Get() == ptr)
                    ++info.first, info.second += item.bytes;
            return info;
        };
        require(readTexel(geometry.textures[0].Get(), 0, 16, 0) == at(chainA, 64) &&
                    readTexel(geometry.textures[2].Get(), 0, 16, 0) == at(chainCollide, 64) &&
                    readTexel(geometry.textures[1].Get(), 6, 0, 0) == at(chainA, chainA.size() - 4),
                "GPU texels match across mip 0, collision offset, and mip tail");

        // Split shared pair {0, 1} via levelsOnly placed heap, recycle it, then return to committed and reclaim spareImages.
        auto* const orig0 = geometry.textures[0].Get();
        const auto desc0 = orig0->GetDesc();
        const auto alloc64 = context.gpu->GetResourceAllocationInfo(0, 1, &desc0).SizeInBytes;
        const auto edited0 = makeChain(64, 205);
        scene.textures[0].bytes = edited0;
        const std::array<std::uint32_t, 1> edit0{0u};
        (void)geometry.edit(context, heap, scene, {.textures = edit0, .levelsOnly = true});
        require(geometry.textures[0].Get() != orig0 && geometry.textures[1].Get() == orig0 &&
                    geometry.places[0] != nullptr && !geometry.places[1] &&
                    retiredFor(orig0) == std::pair{0u, UINT64(0)},
                "levelsOnly split moves only edited slot to a placed heap with zero retirement on sibling");
        auto* const firstPlace = geometry.places[0].Get();
        context.drain();
        // collect moves completed staging into the pool. Read its size only after the move.
        const auto heldAfterSplit = geometry.collect(context);
        require(heldAfterSplit == geometry.spareImages.held() &&
                    textureMemory() == std::pair{initialCount + 1, initialBytes + alloc64},
                "levelsOnly split increases live backing texture bytes by one allocation");
        require(readTexel(geometry.textures[0].Get(), 0, 0, 0) == at(edited0, 0) &&
                    readTexel(geometry.textures[1].Get(), 0, 0, 0) == at(chainA, 0),
                "levelsOnly split preserves sibling GPU bytes");

        scene.textures[0].bytes = makeChain(64, 206);
        (void)geometry.edit(context, heap, scene, {.textures = edit0, .levelsOnly = true});
        context.drain();
        (void)geometry.collect(context);
        scene.textures[0].bytes = makeChain(64, 207);
        (void)geometry.edit(context, heap, scene, {.textures = edit0, .levelsOnly = true});
        require(geometry.places[0].Get() == firstPlace, "unshared placed heap recycles across levelsOnly edits");
        context.drain();
        (void)geometry.collect(context);

        scene.textures[0].bytes = edited0;
        (void)geometry.edit(context, heap, scene, {.textures = edit0, .levelsOnly = false});
        context.drain();
        require(!geometry.collect(context) && !geometry.spareImages.held() && !geometry.places[0] &&
                    textureMemory() == std::pair{initialCount + 1, initialBytes + alloc64},
                "returning to committed reclaims all spareImages while sibling remains live");

        // Replace last remaining slot of {0, 1}: retires orig0 once and keeps live byte count constant.
        scene.textures[1].bytes = makeChain(64, 222);
        const std::array<std::uint32_t, 1> edit1{1u};
        (void)geometry.edit(context, heap, scene, {.textures = edit1});
        require(retiredFor(orig0) == std::pair{1u, alloc64},
                "replacing the last slot retires the shared resource once");
        context.drain();
        require(!geometry.collect(context) &&
                    textureMemory() == std::pair{initialCount + 1, initialBytes + alloc64},
                "retired shared resource frees its backing bytes after completion");

        // Partial multi-id edit {13, 14} followed back-to-back (no drain) by {15} on 3-way group {13, 14, 15}.
        auto* const orig13 = geometry.textures[13].Get();
        const auto serialBefore = context.latest();
        scene.textures[13].bytes = makeChain(64, 31);
        scene.textures[14].bytes = makeChain(64, 32);
        const std::array<std::uint32_t, 2> editPartial{13u, 14u};
        (void)geometry.edit(context, heap, scene, {.textures = editPartial});
        require(geometry.textures[13].Get() != orig13 && geometry.textures[14].Get() != orig13 &&
                    geometry.textures[15].Get() == orig13 && retiredFor(orig13) == std::pair{0u, UINT64(0)},
                "partial multi-id edit keeps remaining sibling live with zero retirement charge");
        scene.textures[15].bytes = makeChain(64, 33);
        const std::array<std::uint32_t, 1> editLast{15u};
        (void)geometry.edit(context, heap, scene, {.textures = editLast});
        UINT64 retiredSerial = 0;
        for (const auto& item : geometry.retired)
            if (item.object.Get() == orig13)
                retiredSerial = item.serial;
        require(retiredFor(orig13) == std::pair{1u, alloc64} && retiredSerial > serialBefore,
                "back-to-back final edit retires shared resource once past flushed serial");
        context.drain();
        require(!geometry.collect(context) &&
                    textureMemory() == std::pair{initialCount + 3, initialBytes + 3 * alloc64},
                "back-to-back split and final retirement account for exact backing bytes");

        // Failed mid-multi-id edit on 3-way group {16, 17, 18} rolls back cleanly, then all-3 edit retires once.
        auto* const orig16 = geometry.textures[16].Get();
        const auto memBeforeFail = textureMemory();
        const auto totalBeforeFail = context.memory().bytes;
        const auto retiredBeforeFail = geometry.retired.size();
        const auto offsetsBeforeFail = geometry.materialOffset;
        const auto mapsBeforeFail = geometry.maps;
        scene.textures[16].bytes = makeChain(64, 51);
        scene.textures[17].bytes.clear();
        scene.textures[17].source = makeSource(chainD, 0); // Fails on first read mid-edit.
        scene.textures[18].bytes = makeChain(64, 53);
        const std::array<std::uint32_t, 3> editTri{16u, 17u, 18u};
        bool editFailed = false;
        try {
            (void)geometry.edit(context, heap, scene, {.textures = editTri});
        } catch (const std::runtime_error&) {
            editFailed = true;
        }
        require(editFailed && geometry.textures[16].Get() == orig16 && geometry.textures[17].Get() == orig16 &&
                    geometry.textures[18].Get() == orig16 && geometry.retired.size() == retiredBeforeFail &&
                    geometry.materialOffset == offsetsBeforeFail && geometry.maps == mapsBeforeFail &&
                    textureMemory() == memBeforeFail && context.memory().bytes == totalBeforeFail,
                "failed mid-multi-id edit preserves shared group, descriptors and backing bytes");
        require(readTexel(geometry.textures[16].Get(), 0, 0, 0) == at(chainD, 0),
                "failed edit leaves shared GPU image untouched");

        scene.textures[17].source.reset();
        scene.textures[17].bytes = makeChain(64, 52);
        (void)geometry.edit(context, heap, scene, {.textures = editTri});
        require(retiredFor(orig16) == std::pair{1u, alloc64},
                "replacing every slot of a shared group in one edit retires the resource once");
        context.drain();
        require(!geometry.collect(context) &&
                    textureMemory() == std::pair{initialCount + 5, initialBytes + 5 * alloc64},
                "simultaneous 3-way replacement accounts for exact backing bytes");
        require(readTexel(geometry.textures[16].Get(), 0, 0, 0) == at(scene.textures[16].bytes, 0) &&
                    readTexel(geometry.textures[17].Get(), 0, 0, 0) == at(scene.textures[17].bytes, 0) &&
                    readTexel(geometry.textures[18].Get(), 0, 0, 0) == at(scene.textures[18].bytes, 0),
                "all three replacements carry distinct GPU texels");

        // Forced uncompressed UASTC sharing stays lossless and preserves per-slot transcoded metadata.
        if (gpu::detail::hasBasisTranscoder()) {
            render::Scene uScene;
            uScene.vertices.resize(3);
            uScene.indices = {0, 1, 2};
            constexpr std::array<std::uint8_t, 16> block{23, 153, 76, 230, 63, 181, 138, 0, 0, 0, 0, 0, 0, 0, 0, 0};
            std::vector<std::uint8_t> uBytes(48);
            for (size_t b = 0; b < 3; ++b)
                std::ranges::copy(block, uBytes.begin() + std::ptrdiff_t(b * 16));
            uScene.textures.push_back({"u0", 4, 4, 3, render::Format::uastc, uBytes});
            uScene.textures.push_back({"u1", 4, 4, 3, render::Format::uastc, uBytes});
            uScene.textures.push_back({"uSrgb", 4, 4, 3, render::Format::uastcsrgb, uBytes});
            uScene.materials.push_back({.name = "u", .albedo = 0, .normal = 1, .orm = 2});
            const auto uMaps = render::bindMaterials(uScene);
            Descriptors uHeap;
            Geometry uGeo;
            uGeo.compression.forceUncompressed = true;
            uGeo.upload(context, uHeap, uScene, uMaps);
            const auto uStats = uGeo.textureStats();
            require(uGeo.textures[0].Get() == uGeo.textures[1].Get() &&
                        uGeo.textures[0].Get() != uGeo.textures[2].Get() &&
                        uGeo.textures[0]->GetDesc().Format == DXGI_FORMAT_R8G8B8A8_UNORM &&
                        uStats.transcodedCount == 3u && uGeo.sourceFormats()[0] == render::Format::uastc,
                    "forceUncompressed UASTC pair shares resolved RGBA8 without losing metadata");
        }
        context.diagnostics();
    };
    run(false);
    try {
        run(true);
    } catch (const std::runtime_error& problem) {
        if (!std::string_view(problem.what()).contains("Graphics Tools"))
            throw;
        std::printf("Without the debug layer of Graphics Tools: %s\n", problem.what());
    }
}

void messages() {
    render::Log log;
    log.show(render::LogLevel::detail);
    log.start();
    std::string error;
    try {
        Context context({.validate = true, .software = true});
        for (int i = 0; i < 3; ++i) {
            const auto allocator = context.allocator();
            const auto list = context.commandList(*allocator.Get());
            (void)list->Close();
            (void)list->Close(); // Once is right.
            try {
                context.diagnostics();
            } catch (const std::runtime_error& problem) {
                error = problem.what();
            }
        }
    } catch (const std::runtime_error& problem) {
        std::printf("Without the debug layer of Graphics Tools: %s\n", problem.what());
        return;
    }
    std::printf("%s\n%s\n", error.c_str(), log.json().c_str());
    require(error.starts_with("D3D12 validation error: D3D12 ["), "an error of the debug layer throws with its text");
    unsigned told = 0, counted = 0;
    for (const auto& line : log.last()) {
        told += line.level == render::LogLevel::error;
        counted += line.text.find("3 times: D3D12 [") != std::string::npos;
    }
    require(told >= 1 && counted >= 1, "it is told once and counted");
}
// The culling pass for a game's own draws. No player builds it, so this keeps the header compiling.
void ownCulling() {
    Context context({.software = true});
    VisibilityPass pass;
    const auto refused = [](auto&& run) {
        try {
            run();
        } catch (const std::logic_error&) {
            return true;
        }
        return false;
    };
    require(refused([&] { pass.create(context, "", {}, 1, true); }), "a plan without meshes is refused");
    require(!pass.bytes(), "a refused plan allocates nothing");
    require(refused([&] { (void)pass.results(); }), "counters need a measured pass");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--hardware") {
            lose(false);
            ahead(false);
            std::puts("The queue checks pass on the graphics card");
            return 0;
        }
        missingPrograms();
        lose(true);
        ownCulling();
        memory();
        targetDetail();
        sceneColour();
        sceneColourResizeRetry();
        sceneUpload();
        bakedLamps();
        deferredImage();
        textureSharing();
        skinRetry(render::Skinning::Weights::full);
        skinRetry(render::Skinning::Weights::compact);
        fixedSkin(render::Skinning::Output::separate);
        fixedSkin(render::Skinning::Output::scene);
        fixedSkin(render::Skinning::Output::scene, 32);
        fixedSkin(render::Skinning::Output::scene, 48);
        slotReach();
        volumeSolids();
        messages();
        ahead(true);
    } catch (const std::exception& problem) {
        std::fprintf(stderr, "Graphics failure: %s\n", problem.what());
        return 1;
    }
    std::puts("The reports of a failing graphics card pass");
}
