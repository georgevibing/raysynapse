// SPDX-License-Identifier: MIT
export async function firstDraw(gpu, canvas, status) {
  if (!gpu) throw new Error('WebGPU is unavailable. Use a current WebGPU browser on HTTPS or localhost.');
  let adapter, device;
  try {
    adapter = await gpu.requestAdapter({ powerPreference: 'high-performance' });
    if (adapter && !adapter.info?.isFallbackAdapter && !adapter.isFallbackAdapter)
      device = await adapter.requestDevice();
  } catch (error) {
    throw new Error('WebGPU setup failed. Update your GPU driver and reload. ' + error.message);
  }
  if (!device) throw new Error('No hardware WebGPU adapter. Enable hardware acceleration and reload.');

  let failure;
  const fail = message => {
    failure = new Error(message);
    status.textContent = message;
  };
  device.addEventListener('uncapturederror', event => fail(event.error.message));
  device.lost.then(() => fail('WebGPU device lost. Reload the page to try again.'));

  // No Wasm, shaders or game module are requested until the device is available.
  status.textContent = 'Loading shaders…';
  const { default: create } = await import('./first-draw.js');
  const app = await create({ canvas, preinitializedWebGPUDevice: device });
  while (!failure) {
    const result = app._first_draw();
    if (result) {
      const name = app.UTF8ToString(result);
      if (name.startsWith('Error: ')) throw new Error(name);
      await device.queue.onSubmittedWorkDone();
      if (failure) throw failure;
      return name;
    }
    await new Promise(requestAnimationFrame);
  }
  throw failure;
}
