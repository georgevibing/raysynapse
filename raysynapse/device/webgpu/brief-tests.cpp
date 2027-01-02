// A browser can report a rejected program with a message of several hundred kilobytes. This test passes such messages
// through the Emscripten bindings from a device emulated in JavaScript. It needs no GPU and runs in Node.
#include "brief.hpp"
#include <cstdio>
#include <cstring>
#include <emscripten/stack.h>
#include <string>
#include <string_view>
#include <webgpu/webgpu_cpp.h>

// Letters of one, three and four bytes. The last message is short and must stay unchanged.
EM_JS(void, next_message, (int kind), {
  Module['said'] = kind === 3 ? 'BEGIN short END' : 'BEGIN' + ['x', '語', '😀'][kind].repeat(400000 / [1, 3, 4][kind]) + 'END';
});
EM_JS(void, fake_device, (), {
  for (const name of ['GPUPipelineError', 'GPUValidationError', 'GPUOutOfMemoryError', 'GPUInternalError'])
    globalThis[name] = class extends Error { constructor(text, more) { super(text); this['reason'] = more?.['reason']; } };
  const refuse = () => Promise.reject(new globalThis['GPUPipelineError'](Module['said'], { 'reason': 'internal' }));
  Module['preinitializedWebGPUDevice'] = {
    'queue': {}, 'lost': new Promise(() => {}), 'createShaderModule': () => ({}), 'pushErrorScope': () => {},
    'createRenderPipelineAsync': refuse, 'createComputePipelineAsync': refuse,
    'popErrorScope': () => Promise.resolve(new globalThis['GPUInternalError'](Module['said'])),
  };
});

namespace {
// Located below the stack, where an overflowing message would be written.
unsigned char behind[1 << 20];
int kind = 0, answers = 0, faults = 0;

void check(bool fine, const char* what) {
    if (!fine)
        ++faults, std::printf("FAILED, message %d: %s\n", kind, what);
}
void next();
void hear(std::string_view text, const char* from) {
    for (const auto byte : behind)
        if (byte != 0xa5) {
            check(false, "it wrote over the memory behind the stack");
            break;
        }
    check(text.starts_with("BEGIN"), "the beginning holds the reason");
    check(text.ends_with("END"), "the end holds the place");
    check(text.size() <= 6000, "too long for a small stack");
    check(kind != 3 || text == "BEGIN short END", "a short message stays as it is");
    std::printf("message %d from %s: %zu bytes\n", kind, from, text.size());
    if (++answers % 3 == 0)
        ++kind, emscripten_async_call([](void*) { next(); }, nullptr, 0);
}
void next() {
    if (kind == 4) {
        std::printf(faults ? "%d faults\n" : "long messages: ok\n", faults);
        emscripten_force_exit(faults ? 1 : 0);
    }
    std::memset(behind, 0xa5, sizeof behind);
    next_message(kind);
    const auto device = wgpu::Device::Acquire(emscripten_webgpu_get_device());
    const wgpu::ShaderSourceWGSL code{};
    const wgpu::ShaderModuleDescriptor shader{.nextInChain = &code};
    const auto shaderModule = device.CreateShaderModule(&shader);
    const wgpu::RenderPipelineDescriptor draws{.vertex = {.module = shaderModule}};
    device.CreateRenderPipelineAsync(&draws, wgpu::CallbackMode::AllowSpontaneous,
                                     [](wgpu::CreatePipelineAsyncStatus status, wgpu::RenderPipeline, wgpu::StringView why) {
                                         check(status == wgpu::CreatePipelineAsyncStatus::InternalError, "the kind of the error");
                                         hear(why, "a program that draws");
                                     });
    const wgpu::ComputePipelineDescriptor computes{.compute = {.module = shaderModule}};
    device.CreateComputePipelineAsync(&computes, wgpu::CallbackMode::AllowSpontaneous,
                                      [](wgpu::CreatePipelineAsyncStatus status, wgpu::ComputePipeline, wgpu::StringView why) {
                                          check(status == wgpu::CreatePipelineAsyncStatus::InternalError, "the kind of the error");
                                          hear(why, "a program that computes");
                                      });
    device.PushErrorScope(wgpu::ErrorFilter::Internal);
    device.PopErrorScope(wgpu::CallbackMode::AllowSpontaneous, [](wgpu::PopErrorScopeStatus, wgpu::ErrorType type, wgpu::StringView why) {
        check(type == wgpu::ErrorType::Internal, "the kind of the error");
        hear(why, "an error scope");
    });
}
} // namespace

int main() {
    if (behind + sizeof behind > reinterpret_cast<unsigned char*>(emscripten_stack_get_end()))
        return std::puts("FAILED: this test needs its memory behind the stack"), 1;
    fake_device();
#ifndef WITHOUT_BRIEF // Define it to see the test fail.
    raysynapse_gpu_brief();
    raysynapse_gpu_brief(); // The second call has no effect.
#endif
    next();
    emscripten_exit_with_live_runtime();
}
