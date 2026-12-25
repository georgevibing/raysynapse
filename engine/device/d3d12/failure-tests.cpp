// Marks, reports and messages of a graphics card that fails. Draws nothing, and needs no graphics card:
// it uses the software adapter of Windows.
#include "timing.hpp"

#include <cstdio>
#include <stdexcept>
#include <string>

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
    context.gpu->RemoveDevice();
    const auto about = context.lost();
    require(about.has_value(), "it is lost");
    std::printf("%s\n%s\n", about->text().c_str(), about->json().c_str());
    require(about->reason == "DXGI_ERROR_DEVICE_REMOVED" && about->located, "the reason has a name");
    require(about->finished.empty() && about->running.empty() && about->waiting == std::vector<std::string>{"First", "Second"}, "it says what had not begun");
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
        messages();
    } catch (const std::exception& problem) {
        std::fprintf(stderr, "Graphics failure: %s\n", problem.what());
        return 1;
    }
    std::puts("The reports of a failing graphics card pass");
}
