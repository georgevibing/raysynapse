#include <raysynapse/device/passes/field-simulation.hpp>
#include <raysynapse/device/webgpu/effects.hpp>
#include <raysynapse/device/webgpu/submission-check.hpp>
#include <emscripten/emscripten.h>
#include <array>
#include <memory>
#include <stdexcept>
#include <string_view>

// The device library has these. A field binds ranges of buffers, without their help.
namespace raysynapse::webgpu {
wgpu::BindGroupEntry bind(unsigned, const wgpu::TextureView&) { throw std::logic_error("A field reads no image"); }
wgpu::BindGroupEntry bind(unsigned, const wgpu::Buffer&) { throw std::logic_error("A field has no constants of a table"); }
wgpu::BindGroupEntry bind(unsigned, const wgpu::Sampler&) { throw std::logic_error("A field has no sampler"); }
} // namespace raysynapse::webgpu

// The list of what a pipeline made, which own.hpp keeps in the page. This page frees nothing early.
extern "C" {
int raysynapse_gpu_own_open() { return 1; }
void raysynapse_gpu_own_add(int, const void*) {}
void raysynapse_gpu_own_retire(const void*, const void*) {}
void raysynapse_gpu_own_close(int, const void*) {}
}

namespace {
using Context = raysynapse::webgpu::EffectContext;
// The field of a pipeline, over the browser's own adapter. Only its shader does nothing.
struct Owner {
    raysynapse::webgpu::Device device{wgpu::Device::Acquire(emscripten_webgpu_get_device())};
    Context context{device, [this](const char*) {
        const wgpu::ShaderModuleDescriptor desc{};
        return device.CreateShaderModule(&desc);
    }, {}};
    raysynapse::gpu::passes::field::Simulation<Context> field{context, {1, 257}};
    unsigned turn = 0;
};
std::unique_ptr<Owner> owner;
raysynapse::webgpu::SubmissionCheck submission;
enum Result { pending = 0, success = 1, invalid = -1, wrongData = -2, failed = -3 };

Owner& open() {
    if (!owner)
        owner = std::make_unique<Owner>();
    return *owner;
}
} // namespace

extern "C" {
// A paused frame with a snapshot, as a view records and submits it.
EMSCRIPTEN_KEEPALIVE int ask(unsigned tag) {
    auto& [device, context, field, turn] = open();
    const std::array inputs{glm::vec4(1)};
    context.begin(turn);
    try {
        field.prepare(context, {.inputs = inputs, .steps = 0, .copy = {tag, 255, 2}});
    } catch (const std::invalid_argument&) {
        return invalid;
    }
    const auto encoder = device.CreateCommandEncoder();
    context.open();
    Context::Recorder recorder(encoder);
    field.record(context, recorder);
    const auto commands = encoder.Finish();
    device.GetQueue().Submit(1, &commands);
    turn ^= 1;
    context.submitted();
    field.submitted();
    return success;
}

EMSCRIPTEN_KEEPALIVE int pollCopy(unsigned tag, unsigned length) {
    const std::array untouched{glm::vec4(-1.f), glm::vec4(-1.f)};
    auto values = untouched;
    if (!owner || length > values.size())
        return invalid;
    try {
        if (!owner->field.poll(owner->context, tag, std::span(values).first(length)))
            return values == untouched ? pending : wrongData;
        return values[0].x == 255.f && values[1].x == 256.f ? success : wrongData;
    } catch (const std::invalid_argument&) {
        return values == untouched ? invalid : wrongData;
    } catch (const std::runtime_error&) {
        return values == untouched ? failed : wrongData;
    }
}

EMSCRIPTEN_KEEPALIVE int update(unsigned mode) {
    const auto& device = open().device;
    try {
        if (!mode)
            return success;
        const auto work = [mode] {
            if (mode == 2 || mode == 4)
                throw std::runtime_error("abandoned");
        };
        mode < 3 ? submission.observe(device, work) : submission.submit(device, work);
        return success;
    } catch (const std::runtime_error&) {
        return failed;
    }
}

EMSCRIPTEN_KEEPALIVE int reportedReason() {
    try {
        submission.check("Recreate the device");
        return 0;
    } catch (const std::runtime_error& error) {
        return std::string_view(error.what()).contains("injected");
    }
}

// What a pipeline looks at before each frame.
EMSCRIPTEN_KEEPALIVE int checkSubmission() {
    try {
        submission.check("Unconfirmed submission");
        owner->field.confirm(owner->context);
        return success;
    } catch (const std::runtime_error&) {
        return failed;
    }
}

EMSCRIPTEN_KEEPALIVE void drop() {
    owner.reset();
    submission = {};
}
}
