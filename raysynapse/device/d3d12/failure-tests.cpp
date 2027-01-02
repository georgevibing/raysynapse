// Pass marks, reports and messages after a device failure, and the upload paths of a scene. Draws nothing and uses the
// software adapter (WARP). With --hardware only the queue checks run, on the GPU.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "display.hpp"
#include "effects.hpp"
#include "geometry.hpp"
#include "texture-share.hpp"
#include "lobes.hpp"
#include "slot.hpp"
#include "targets.hpp"
#include "timing.hpp"
#include "visibility.hpp"
#include "../../render/bindings.hpp"
#include "../../render/profile.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
using namespace raysynapse;
using namespace raysynapse::gpu::d3d12;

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

// A frame can submit several lists. The time of each counts, in any order of the timer slots.
void countAll(bool software) {
    Context context({.software = software, .follow = true});
    constexpr UINT64 size = 16 << 20;
    constexpr std::array names{"Before", "First", "Second"};
    const auto from = context.buffer(size, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"From");
    const auto to = context.buffer(size, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT, L"To");
    // Timestamps of the test itself, around each pass.
    constexpr auto stamps = UINT(2 * names.size());
    const auto around = context.buffer(stamps * sizeof(UINT64), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Around");
    ComPtr<ID3D12QueryHeap> queries;
    const D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, stamps, 0};
    check(context.gpu->CreateQueryHeap(&desc, IID_PPV_ARGS(&queries)), "Create query heap");
    ComPtr<ID3D12Fence> gate;
    check(context.gpu->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate)), "Create fence");
    std::array<ComPtr<ID3D12CommandAllocator>, names.size()> allocators;
    std::array<ComPtr<List>, names.size()> lists;
    std::array<UINT64, names.size()> serials{};
    render::Profiler profiler;
    profiler.start();
    profiler.frame();
    PassTimer timer;
    // Each list waits until run() lets it go.
    const auto send = [&](UINT i) {
        allocators[i] = context.allocator(), lists[i] = context.commandList(*allocators[i].Get());
        auto& list = *lists[i].Get();
        PassTimer::Submission timed(timer, context);
        list.EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 * i);
        {
            const TimedPass pass(list, names[i]);
            list.CopyBufferRegion(to.Get(), 0, from.Get(), 0, size);
        }
        list.EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 * i + 1);
        timed.close(list);
        list.ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 * i, 2, around.Get(), 2 * i * sizeof(UINT64));
        check(context.queue->Wait(gate.Get(), i + 1), "Wait for the fence");
        serials[i] = context.submit(list);
        timed.sent(serials[i]);
    };
    const auto run = [&](UINT i) {
        check(gate->Signal(i + 1), "Signal the fence");
        context.wait(serials[i]);
    };
    send(0);
    send(1); // In the second slot, because the one before still runs.
    run(0);
    send(2); // In the first slot, which is free again.
    run(1), run(2);
    profiler.frame();
    const PassTimer::Submission reads(timer, context);
    profiler.frame();
    const auto rows = profiler.rows(render::ProfileTrack::graphics, 0);
    const auto all = profiler.summary();
    require(rows.size() == names.size() && all.gpu, "each pass has a time");
    double whole = 0, sum = 0;
    const Mapping mapped(*around.Get(), {0, stamps * sizeof(UINT64)});
    const auto* const times = reinterpret_cast<const UINT64*>(mapped.data());
    for (UINT i = 0; i < names.size(); ++i) {
        const auto row = std::ranges::find(rows, names[i], &render::ProfileRow::name);
        const double took = double(times[2 * i + 1] - times[2 * i]) * 1e3 / double(context.frequency);
        require(row != rows.end(), "each pass has a name");
        std::printf("%s: %.4f ms of %.4f\n", names[i], row->worst, took);
        whole += took, sum += row->worst;
    }
    for (const auto& row : rows)
        require(row.worst > 0, "no pass of a list that was sent earlier is cut");
    require(sum > .9 * whole && sum < 1.01 * whole, "the passes add up to the time of all lists");
}

// Shader reads every staged program. A missing or damaged file is reported by name before any device work.
void missingPrograms() {
    // The process ID keeps parallel runs of this test apart.
    const auto file = std::filesystem::temp_directory_path() / ("raysynapse-absent-" + std::to_string(GetCurrentProcessId()) + "-ps.dxil");
    const auto refused = [&](std::string_view how = " is missing") {
        try {
            const Shader program(file);
            return program.code().BytecodeLength == 0;
        } catch (const std::runtime_error& error) {
            return std::string_view(error.what()).starts_with("The shader file " + file.filename().string() + std::string(how));
        }
    };
    const auto write = [&](std::string bytes) { std::ofstream(file, std::ios::binary) << bytes; };
    std::string whole = "DXBC" + std::string(28, '\0'); // Magic, digest, version, size and a part count of 0.
    whole[24] = char(whole.size());
    std::filesystem::remove(file);
    require(refused(), "a program that was not staged is refused by name");
    write("");
    require(refused(" has 0 bytes"), "an empty program is refused by name");
    write(whole.substr(0, 31));
    require(refused(" has 31 bytes"), "a program that was cut is refused by name");
    write("DXBC");
    require(refused(" has 4 bytes"), "a program without a length is refused by name");
    write("text" + whole.substr(4));
    require(refused(" has 32 bytes"), "another kind of file is refused by name");
    write(whole);
    require(!refused() && !refused(" has "), "the folder works once it is repaired");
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

    // The fence is never signalled, so this frame cannot begin on the queue.
    ComPtr<ID3D12Fence> never;
    check(context.gpu->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&never)), "Create fence");
    check(context.queue->Wait(never.Get(), 1), "Wait for the fence");
    frame(context, timer, *allocator.Get(), false);
    gpu::LostDevice stuck;
    context.marks.tell(stuck);
    require(stuck.finished.empty() && stuck.running.empty() && stuck.waiting == std::vector<std::string>{"First", "Second"}, "it says what has not begun");
    // Removal releases the queue, so the marks read afterwards depend on timing.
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

// A device can be removed while its queue has work, and the software adapter still executes that work. The resources that
// the commands write have to outlive the queue.
void loseBusy() {
    constexpr UINT frames = 6;
    std::array<ComPtr<ID3D12CommandAllocator>, frames> allocators;
    std::array<ComPtr<List>, frames> lists;
    ComPtr<ID3D12Fence> never;
    PassTimer timer;
    Context context({.mark = true, .software = true, .follow = true});
    check(context.gpu->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&never)), "Create fence");
    check(context.queue->Wait(never.Get(), 1), "Wait for the fence");
    for (UINT i = 0; i < frames; ++i) {
        allocators[i] = context.allocator(), lists[i] = context.commandList(*allocators[i].Get());
        const PassTimer::Submission timed(timer, context);
        for (UINT pass = 0; pass < PassMarks::PASSES; ++pass)
            const TimedPass one(*lists[i].Get(), "Pass");
        (void)context.submit(*lists[i].Get());
    }
    context.gpu->RemoveDevice();
    require(context.lost().has_value(), "a busy device is lost");
}

// The next frame after a device loss begins normally. Until the loss is detected, it must not free or overwrite memory that
// frames in flight read.
void loseRead() {
    Context context({.software = true, .follow = true});
    EffectContext effects(context, {});
    ComPtr<ID3D12Fence> never;
    check(context.gpu->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&never)), "Create fence");
    check(context.queue->Wait(never.Get(), 1), "Wait for the fence");
    const auto allocator = context.allocator();
    const auto list = context.commandList(*allocator.Get());
    const std::array<std::byte, 256> bytes{};
    const gpu::rhi::Piece<EffectContext> all{.bytes = bytes};
    effects.begin(0);
    auto used = effects.buffer({.bytes = bytes.size(), .label = "Used by a frame"});
    const auto resource = used.resource;
    const auto holders = [&] { return resource->AddRef(), resource->Release(); };
    effects.open();
    EffectContext::Recorder(*list.Get(), effects).load(effects, used, std::span(&all, 1));
    effects.retire(std::move(used));
    const auto edit = context.stage(bytes.size());
    effects.submitted(context.submit(*list.Get()));
    context.gpu->RemoveDevice();
    const bool over = context.finished(context.latest());
    effects.begin(1);
    const auto held = holders();
    const auto next = context.stage(bytes.size());
    bool said = false;
    try {
        context.end(); // Releases the queue before the resources of its commands.
    } catch (const gpu::DeviceLost&) {
        said = true;
    }
    require(said, "the end of a lost device says so");
    require(!over, "nothing counts as finished on a lost device");
    require(held > 1, "the next frame frees what a frame on its way uses");
    require(next.buffer != edit.buffer || next.offset != edit.offset, "a scene edit fills memory that a frame on its way reads");
}

// D3D12 returns one device per adapter and process, and no new one while a reference to a lost one is held. In that case
// device creation has to fail with a message and must not select another adapter.
void loseShared() {
    const Context::Choice choice{.software = true};
    auto first = std::make_unique<Context>(choice), second = std::make_unique<Context>(choice);
    first->gpu->RemoveDevice();
    first.reset();
    std::string said;
    try {
        const Context early(choice);
    } catch (const std::runtime_error& error) {
        said = error.what();
    }
    std::printf("Beside a lost device: %s\n", said.c_str());
    require(said.contains("Destroy every Pipeline of the lost device first"), "a new device names the lost one that is still held");
    second.reset();
    require(!Context(choice).lost(), "a new device works once the lost one is gone");
}

// Render targets are destroyed before the context, so the queue has to be released first. A swap chain also holds the queue.
void loseShown(bool window) {
    constexpr UINT size = 64;
    struct Close {
        void operator()(HWND value) const noexcept { DestroyWindow(value); }
    };
    const std::unique_ptr<std::remove_pointer_t<HWND>, Close> shown(
        window ? CreateWindowExW(0, L"STATIC", L"Lost", WS_POPUP, 0, 0, size, size, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr) : nullptr);
    require(!window || shown, "a window opens");
    Context context({.software = true, .follow = true});
    Display display;
    Descriptors targets;
    targets.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, FRAME_COUNT);
    display.create(context, shown.get(), size, size);
    display.resize(context, targets, size, size);
    const auto queue = context.queue;
    const auto holders = [&] { return queue->AddRef(), queue->Release(); };
    display.end(context);
    require(holders() > 1, "a device that works keeps its queue");
    context.gpu->RemoveDevice();
    const auto refused = [&](auto&& run) {
        try {
            run();
        } catch (const gpu::DeviceLost&) {
            return true;
        }
        return false;
    };
    require(refused([&] { display.end(context); }), "the end of a lost device says so");
    require(holders() == 1, "nobody holds the queue of a lost device after its end");
    require(refused([&] { context.drain(); }) && refused([&] { context.end(); }), "what comes later says so too");
}

// Copies that Context::ahead() records for the next submission.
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
        // Copies the buffer in a frame and returns its first and last value. With `writes` the frame overwrites the first value
        // before the copy, as skinning does.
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

// Config::reservedMiB is reported as used memory. The software adapter can report no budget, so the output names the case.
void reservedMemory() {
    const Context context({.software = true, .reservedMiB = 1u << 20});
    if (const auto local = context.localMemory()) {
        require(local->used >= UINT64(1) << 40 && !local->free(), "Config::reservedMiB counts as used memory");
        require(context.optionalRoom() == UINT64(0), "no optional resource takes reserved memory");
        std::puts("Reserved memory: the adapter reports a budget, and the reserved part counts as used");
    } else {
        require(!context.optionalRoom(), "without a report the free memory is unknown");
        std::puts("Reserved memory: the adapter reports no budget, so the reserved part was not checked");
    }
}

// A pending pair counts towards the target budget but is not reported as resident.
void targetDetail() {
    Context context({.software = true, .follow = true});
    constexpr auto flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    constexpr UINT64 base = 1 << 20;
    TargetView target;
    target.shape.width = 64;
    target.shape.height = 32;
    target.write = 1;
    const auto pairBytes = [&](UINT64 each) {
        const auto desc = bufferDesc(each, flags);
        return 2 * context.gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
    };
    const auto pixels = [&] { return UINT64(target.shape.width) * target.shape.height; };
    const auto plan = [&](UINT64 stride) {
        const auto bytes = pixels() * stride, charge = pairBytes(bytes);
        target.temporal = {};
        target.historyWait = {};
        target.temporal.plan = {bytes, charge};
        target.imageBytes = base + charge;
        require(!context.memory().bytes && !target.temporal.bytes && target.residentBytes() == base,
                "a plan is not a resident history");
        return charge;
    };
    const auto finer = [&] { return raysynapse::gpu::passes::temporal::finer(target.temporal.bytes / 2, target.shape); };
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
    // The same steps as the pipeline takes before each temporal view. `share`: bytes per buffer in the current plan.
    const auto prepare = [&](UINT64 share, auto&& create) {
        const auto put = [&](UINT64 bytes) {
            target.setHistory(bytes ? create(bytes) : TemporalPair{});
            return target.temporal.bytes != 0;
        };
        return target.temporal.bytes || target.historyWait.reserve(share, {target.shape.width, target.shape.height}, put) || put(0);
    };
    for (const UINT64 stride : {8u, 40u}) {
        const auto charge = plan(stride);
        const auto before = calls;
        require(prepare(pixels() * stride, make) && prepare(0, make) && calls == before + 1,
                "one pair across repeated temporal views");
        require(target.imageBytes == base + charge && context.memory().bytes == charge && target.write == 1 &&
                    finer() == (stride == 40) && !target.temporal.plan.perBuffer,
                "the first draw keeps the chosen history, budget and colour index");
    }
    const auto compact = pixels() * 8, large = pixels() * 40;
    plan(40);
    require(prepare(compact, make) && !finer() && target.residentBytes() == base + pairBytes(compact),
            "reduced headroom still fits the output pair");
    plan(40);
    require(prepare(large, [&](UINT64 bytes) { return bytes > compact ? TemporalPair{} : make(bytes); }) && !finer() &&
                target.residentBytes() == base + pairBytes(compact),
            "the compact pair follows a larger one that the device refused");
    plan(40);
    require(!prepare(0, make) && target.imageBytes == base && !context.memory().bytes,
            "without room even for output, leave the budget to other views");
    const auto charge = plan(40);
    try {
        (void)prepare(large, [](UINT64) -> TemporalPair { throw std::runtime_error("interrupted"); });
        require(false, "history creation exception was swallowed");
    } catch (const std::runtime_error& error) {
        require(std::string_view(error.what()) == "interrupted", "unexpected history creation error");
    }
    require(target.imageBytes == base + charge && target.temporal.plan.perBuffer, "an exception preserves the plan");
    require(!prepare(large, [](UINT64) { return TemporalPair{}; }) && target.imageBytes == base && !context.memory().bytes,
            "a refusal releases only the reservation");
    for (unsigned i = 1; i < raysynapse::gpu::passes::visibility::MemoryWait::pause; ++i)
        require(!prepare(large, make) && target.imageBytes == base && !context.memory().bytes, "a refused history keeps the stock resolve for a while");
    require(prepare(large, make) && finer() && target.imageBytes == base + charge && context.memory().bytes == charge,
            "a refused history returns with its own charge");
    target.shape.width *= 2;
    plan(8);
    require(prepare(pixels() * 8, make) && target.temporal.bytes == UINT64(128) * 32 * 16,
            "a replacement has a fresh plan at the new size");
}

// Deferred scene colour uses a 1x1 placeholder until first use. A failed allocation leaves the current image and its
// descriptors unchanged.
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

// Reads the first and last indices and both sides of the boundary between two copies.
void sceneUpload() {
    constexpr size_t limit = uploadPiece;
    for (const bool large : {false, true}) {
        Context context({.software = true, .follow = true});
        Descriptors heap;
        Geometry geometry;
        render::Scene scene;
        scene.materials.emplace_back();
        scene.textures.push_back({"White", 1, 1, 1, render::Format::rgba8, {255, 255, 255, 255}});
        const std::array<render::MaterialMaps, 1> maps{};
        if (!large) {
            Descriptors spare;
            Geometry nothing;
            nothing.upload(context, spare, scene, maps);
            require(!nothing.vbv.SizeInBytes && nothing.materialOffset.size() == 1, "a material without a mesh shows nothing");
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

// Compares every light, including the neutral suffix and the gaps between published edits. A change in Scene::baked that no
// range lists must not be uploaded.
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
        scene.baked[127].lamps = {5, 6, 7, 8}; // Changed, but outside the edited ranges.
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

// A scene may start empty and get its first mesh later.
void emptyScene(bool validate) {
    using Range = render::SceneEdit::Range;
    Context context({.validate = validate, .software = true, .follow = true});
    for (const bool more : {false, true}) { // With Quality::lobes and Quality::bakedLight, or without.
        Descriptors heap;
        Geometry geometry;
        render::Scene scene;
        const auto maps = render::bindMaterials(scene);
        const auto lobes = more ? render::bindLobeMaps(scene) : std::vector<render::LobeMaps>{};
        geometry.upload(context, heap, scene, maps, {.bakedLight = more, .lobed = more, .lobes = lobes});
        require(!geometry.vbv.SizeInBytes && !geometry.ibv.SizeInBytes && geometry.draws.empty() && geometry.materialOffset.empty(),
                "an empty scene shows nothing");
        const auto bind = [&] { // Every pass binds the geometry, also one that only clears.
            const auto allocator = context.allocator();
            const auto list = context.commandList(*allocator.Get());
            geometry.bind(*list.Get());
            context.wait(context.submit(*list.Get()));
            context.diagnostics();
        };
        bind();
        require(!geometry.bakedView.SizeInBytes && !geometry.skyView.SizeInBytes && !geometry.lampsView.SizeInBytes, "and has no baked light");
        (void)geometry.edit(context, heap, scene, {});
        bind();
        scene.nodes.emplace_back();
        scene.vertices.resize(3);
        scene.vertices[1].position = {1, 2, 3};
        scene.indices = {0, 1, 2};
        scene.materials.emplace_back();
        scene.draws.push_back({.node = 0, .material = 0, .firstIndex = 0, .indexCount = 3});
        const Range rows[]{{0, 3}};
        (void)geometry.edit(context, heap, scene, {.vertices = rows, .indices = rows});
        const auto bytes = std::as_bytes(std::span(scene.vertices));
        require(geometry.vbv.SizeInBytes == bytes.size() && geometry.ibv.SizeInBytes == 12 && geometry.draws.size() == 1 &&
                    geometry.materialOffset.size() == 1 && geometry.lobeMaps.size() == (more ? 1 : 0),
                "the first mesh arrives with its material");
        require(!more || (geometry.bakedView.SizeInBytes == 36 && geometry.skyView.SizeInBytes == 28 && geometry.lampsView.SizeInBytes == 32),
                "and with its baked light");
        bind();
        const auto result = context.buffer(bytes.size(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"First mesh");
        const auto allocator = context.allocator();
        const auto list = context.commandList(*allocator.Get());
        list->CopyBufferRegion(result.Get(), 0, geometry.vertices.Get(), 0, bytes.size());
        context.wait(context.submit(*list.Get()));
        const Mapping mapped(*result.Get(), {0, bytes.size()});
        require(!std::memcmp(mapped.data(), bytes.data(), bytes.size()), "the first mesh holds its own rows");
        context.diagnostics();
    }
}

// Recreating the resources of a device reads the texture source again. After a failed read the same scene can be uploaded
// again.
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

// Loads more than rhi::loadedAtOnce bytes into two buffers before their first frame.
void longLoad() {
    Context context({.software = true, .follow = true});
    constexpr UINT64 row = 48;
    const UINT64 turn = (gpu::rhi::loadedAtOnce - context.reach(D3D12_HEAP_TYPE_UPLOAD)) / row, rows = turn + 7, bytes = rows * row;
    const auto word = [](UINT64 at) { return uint32_t(at * 2654435761u); };
    const auto fill = [&](UINT64 at, std::span<std::byte> room) {
        for (size_t i = 0; i < room.size(); i += 4) {
            const auto value = word((at + i) / 4);
            std::memcpy(room.data() + i, &value, 4);
        }
    };
    std::vector<std::byte> plain(bytes);
    fill(0, plain);
    using Piece = gpu::rhi::Piece<EffectContext>;
    const Piece pieces[]{{.size = bytes, .pack = gpu::rhi::Pack::rows(row, fill)}, {.bytes = plain}};
    {
        EffectContext effects(context, {});
        const auto start = context.latest();
        auto lost = effects.buffer({.bytes = bytes, .label = "Lost"});
        const auto stops = [&](UINT64 at, std::span<std::byte> room) {
            if (at)
                throw std::runtime_error("Nothing more to read");
            fill(at, room);
        };
        try {
            effects.load(lost, std::array{Piece{.size = bytes, .pack = gpu::rhi::Pack::rows(row, stops)}}, "Lost");
            require(false, "a load without its second part must fail");
        } catch (const std::runtime_error& error) {
            require(std::string_view(error.what()) == "Nothing more to read", error.what());
        }
        require(context.latest() == start + 1 && context.finished(context.latest()), "a load that fails leaves nothing on the way");
    }
    require(!context.memory().bytes, "a load that fails keeps no memory");
    EffectContext effects(context, {});
    std::array<EffectContext::Buffer, 2> buffers;
    const auto start = context.latest();
    for (unsigned i = 0; i < 2; ++i) {
        buffers[i] = effects.buffer({.bytes = bytes + row, .label = "Rows"}); // One spare row.
        effects.load(buffers[i], std::span(&pieces[i], 1), "Rows");
    }
    require(context.latest() == start + 4 && context.finished(context.latest()), "each load takes two turns and waits for them");
    const auto report = context.memory();
    require(report.peak <= report.bytes + gpu::rhi::loadedAtOnce && report.uses.size() == 1, "a load keeps its memory, or takes more than one turn needs");
    const std::array<UINT64, 4> probes{0, turn - 1, turn, rows - 1};
    const auto allocator = context.allocator();
    const auto list = context.commandList(*allocator.Get());
    const auto result = context.buffer(2 * row * probes.size(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_HEAP_TYPE_READBACK, L"Loaded rows");
    for (size_t i = 0; i < 2 * probes.size(); ++i)
        list->CopyBufferRegion(result.Get(), i * row, effects.source(buffers[i % 2]).resource.Get(), probes[i / 2] * row, row);
    context.wait(context.submit(*list.Get()));
    const Mapping mapped(*result.Get(), {0, 2 * row * probes.size()});
    for (size_t i = 0; i < 2 * probes.size(); ++i) {
        std::array<std::byte, row> expected;
        fill(probes[i / 2] * row, expected);
        require(!std::memcmp(mapped.data() + i * row, expected.data(), row), "a row at the end of a turn is wrong");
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
    require(slot.upload != nullptr && slot.upload->GetDesc().Width >= block256.size() + sizeof(render::Instance) + reach,
            "initial slot upload buffer covers data, an instance that an empty scene binds, and constant reach");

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

    // Helpers without a device: eligibility, bounds of stillShared, collision checks and a full bucket.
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

        // Colliding textures beyond MAX_BUCKET are not shared.
        const auto base = makeChain(64, 11);
        std::vector<render::Texture> colliding;
        texture_share::Index index;
        for (size_t k = 0; k <= texture_share::MAX_BUCKET; ++k) {
            auto bytes = base;
            bytes[64] = std::uint8_t(bytes[64] ^ (k + 1)); // Between the sampled ranges [0, 64) and [1452, 1516).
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
        chainCollide[64] ^= 0x5Au; // Between the sampled ranges [0, 64) and [1452, 1516) of the mip chain.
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
        const auto maps = render::bindMaterials(scene); // Appends the "flat" placeholder.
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

        // Splits the shared pair {0, 1} with a levelsOnly edit into a placed heap, recycles that heap, then returns to a
        // committed resource and releases spareImages.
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
        // collect() moves completed staging into the pool, so its size is read afterwards.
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

        // Replacing the last slot of {0, 1} retires orig0 once and keeps the number of live bytes.
        scene.textures[1].bytes = makeChain(64, 222);
        const std::array<std::uint32_t, 1> edit1{1u};
        (void)geometry.edit(context, heap, scene, {.textures = edit1});
        require(retiredFor(orig0) == std::pair{1u, alloc64},
                "replacing the last slot retires the shared resource once");
        context.drain();
        require(!geometry.collect(context) &&
                    textureMemory() == std::pair{initialCount + 1, initialBytes + alloc64},
                "retired shared resource frees its backing bytes after completion");

        // Edits {13, 14} and then {15} of the group {13, 14, 15}, without a drain in between.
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

        // An edit of {16, 17, 18} that fails halfway changes nothing. A later edit of all three retires the resource once.
        auto* const orig16 = geometry.textures[16].Get();
        const auto memBeforeFail = textureMemory();
        const auto totalBeforeFail = context.memory().bytes;
        const auto retiredBeforeFail = geometry.retired.size();
        const auto offsetsBeforeFail = geometry.materialOffset;
        const auto mapsBeforeFail = geometry.maps;
        scene.textures[16].bytes = makeChain(64, 51);
        scene.textures[17].bytes.clear();
        scene.textures[17].source = makeSource(chainD, 0); // Fails on the first read, in the middle of the edit.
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

        // UASTC textures that are uploaded uncompressed are shared and keep the transcoding data of each slot.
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
                        uStats.transcodedCount == 3u,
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
            (void)list->Close(); // Invalid: the list is already closed.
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
// The culling pass for a host's own draws. No player builds it, so this test is the only one that compiles the header.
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
            countAll(false);
            lose(false);
            ahead(false);
            std::puts("The queue checks pass on the graphics card");
            return 0;
        }
        missingPrograms();
        countAll(true);
        lose(true);
        loseBusy();
        loseRead();
        loseShared();
        for (const bool window : {false, true})
            loseShown(window);
        ownCulling();
        memory();
        reservedMemory();
        targetDetail();
        sceneColour();
        sceneColourResizeRetry();
        sceneUpload();
        bakedLamps();
        emptyScene(false);
        try {
            emptyScene(true);
        } catch (const std::runtime_error& problem) {
            if (!std::string_view(problem.what()).contains("Graphics Tools"))
                throw;
            std::printf("Without the debug layer of Graphics Tools: %s\n", problem.what());
        }
        deferredImage();
        textureSharing();
        longLoad();
        slotReach();
        messages();
        ahead(true);
    } catch (const std::exception& problem) {
        std::fprintf(stderr, "Graphics failure: %s\n", problem.what());
        return 1;
    }
    std::puts("The reports of a failing graphics card pass");
}
