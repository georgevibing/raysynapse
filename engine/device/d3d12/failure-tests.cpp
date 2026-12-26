// Marks, reports and messages of a graphics card that fails. Draws nothing, and needs no graphics card:
// it uses the software adapter of Windows.
#include "timing.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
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

void lose() {
    Context context({.mark = true, .software = true});
    std::printf("%s\n", context.name.c_str());
    require(context.marks.ready(), "the software adapter can mark its passes");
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
void ahead() {
    const auto run = [](bool validate) {
        Context context({.validate = validate, .software = true, .follow = true});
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
} // namespace

int main() {
    try {
        lose();
        memory();
        messages();
        ahead();
    } catch (const std::exception& problem) {
        std::fprintf(stderr, "Graphics failure: %s\n", problem.what());
        return 1;
    }
    std::puts("The reports of a failing graphics card pass");
}
