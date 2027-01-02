#pragma once

#include <emscripten.h>

// Some browsers return the full source of a rejected program as the error message, several hundred kilobytes.
// The WebGPU bindings of Emscripten copy such messages to the WebAssembly stack, which is smaller, so the copy
// would overwrite the heap. Messages are therefore shortened to their beginning, which holds the reason, and
// their end, which holds the location. Lengths are UTF-16 code units, so 1800 of them take at most 5.4 KB.
// This covers the messages the engine requests through the bindings: asynchronous pipeline creation and error
// scopes. Device loss and uncaptured errors arrive through watch.hpp on the heap. A host that requests its device
// through the bindings, not as Module.preinitializedWebGPUDevice, still receives those on the stack.
EM_JS(void, raysynapse_gpu_brief, (), {
  const device = Module['preinitializedWebGPUDevice'];
  if (!device || device['raysynapseBrief']) return;
  device['raysynapseBrief'] = true;
  const brief = (text) => text.length > 2000 ? text.slice(0, 1200) + ' ... ' + text.slice(-600) : text;
  for (const name of ['createRenderPipelineAsync', 'createComputePipelineAsync']) {
    const ask = device[name];
    device[name] = (what) => ask.call(device, what).catch((error) => {
      const text = error['message'] || "";
      throw text.length > 2000 ? new globalThis['GPUPipelineError'](brief(text), { 'reason': error['reason'] || 'internal' }) : error;
    });
  }
  const pop = device['popErrorScope'];
  device['popErrorScope'] = () => pop.call(device).then((error) =>
      error && error['message'].length > 2000 ? new error.constructor(brief(error['message'])) : error);
});
