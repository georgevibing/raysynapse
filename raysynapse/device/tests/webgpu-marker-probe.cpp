// SPDX-License-Identifier: MIT
// Driver-free Emdawn probe. See webgpu-marker-probe.mjs for the replay.
#include "../webgpu/timing.hpp"
#include <emscripten/emscripten.h>
#include <memory>
#include <string_view>

namespace {
using namespace raysynapse;
using Timer = webgpu::PassTimer;
render::Profiler profiler;
webgpu::Device device;
std::unique_ptr<Timer> timer;
} // namespace

extern "C" int raysynapse_gpu_own_open() { return 1; }
extern "C" void raysynapse_gpu_own_add(int, const void*) {}

extern "C" EMSCRIPTEN_KEEPALIVE void setup() {
    device = webgpu::Device(wgpu::Device::Acquire(emscripten_webgpu_get_device()));
    timer = std::make_unique<Timer>(device);
}
extern "C" EMSCRIPTEN_KEEPALIVE void start_clock() { profiler.start(); }
extern "C" EMSCRIPTEN_KEEPALIVE void drop() { timer.reset(); }

// Mode 0 submits normally, 1 abandons the recording, 2 omits the pre-submit seal, 3 adds a submission to the same frame.
extern "C" EMSCRIPTEN_KEEPALIVE unsigned emit(unsigned count, unsigned mode) {
    if (mode != 3)
        profiler.frame();
    Timer::Submission submission(*timer);
    wgpu::CommandEncoder encoder;
    unsigned issued = 0;
    for (unsigned i = 0; i < count; ++i) {
        const auto* name = i % 2 ? "Depth" : "HUD";
        auto* write = Timer::next(name);
        if (!write)
            continue;
        const auto first = write->beginningOfPassWriteIndex;
        if (first % 512 != 2 * i || write->endOfPassWriteIndex != first + 1)
            return 5000;
        if (!encoder)
            encoder = device.CreateCommandEncoder();
        const wgpu::ComputePassDescriptor desc{.label = name, .timestampWrites = write};
        const auto pass = encoder.BeginComputePass(&desc);
        pass.End();
        ++issued;
    }
    if (mode != 2)
        submission.seal(encoder);
    if (mode != 1) {
        if (encoder) {
            const auto commands = encoder.Finish();
            device.GetQueue().Submit(1, &commands);
        }
        submission.sent();
    }
    const auto& lost = Timer::last();
    if (lost.size() != std::min(count, 256u))
        return 7000;
    for (unsigned i = 0; i < lost.size(); ++i)
        if (std::string_view(lost[i]) != (i % 2 ? "Depth" : "HUD"))
            return 8000;
    return issued;
}

extern "C" EMSCRIPTEN_KEEPALIVE int measured(unsigned age) {
    const auto frame = profiler.latest(age);
    return frame && frame->gpu ? int(*frame->gpu * 1000) : -1;
}
