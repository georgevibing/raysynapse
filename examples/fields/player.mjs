const modes = [
  'run',
  'off',
  'reset',
  'pause',
  'resize',
  'resume',
  'clear',
  'uncoupled',
  'fixed',
  'snapshots',
  'recenter',
];

export async function acquire(gpu) {
  const help = 'Use HTTPS or localhost in a WebGPU browser with hardware acceleration enabled.';
  if (!gpu) throw new Error(`WebGPU unavailable. ${help}`);
  const candidate =
    (await gpu.requestAdapter({ powerPreference: 'high-performance' })) ??
    (await gpu.requestAdapter());
  if (!candidate || candidate.info?.isFallbackAdapter || candidate.isFallbackAdapter)
    throw new Error(`No hardware WebGPU adapter. ${help}`);
  const { vendor, architecture, description, device: id } = candidate.info ?? {};
  if (/swiftshader|llvmpipe|software adapter/i.test(`${architecture} ${description}`))
    throw new Error(`Software rendering unavailable for field captures. ${help}`);
  const device = await candidate.requestDevice();
  return {
    device,
    adapter: { vendor, architecture, description, device: id, isFallbackAdapter: false },
  };
}

if (typeof document !== 'undefined') {
  const canvas = document.querySelector('#view');
  const output = document.querySelector('output');
  const nextFrame = () => new Promise(requestAnimationFrame);
  let busy = false;
  let lost;
  function fail(error) {
    document.body.dataset.ready = 'false';
    output.textContent = `${error.message}\nReload to retry the capture.`;
  }
  function deviceFailure(error) {
    lost = error;
    fail(error);
  }
  async function load() {
    const { device, adapter } = await acquire(navigator.gpu);
    window.adapter = adapter;
    device.addEventListener('uncapturederror', (event) => deviceFailure(event.error));
    device.lost.then((info) => deviceFailure(new Error(info.message || 'WebGPU device lost.')));
    const create = (await import('./fields.js')).default;
    const wasm = await create({ canvas, preinitializedWebGPUDevice: device });
    if (lost) throw lost;
    if (!busy) {
      document.body.dataset.ready = 'idle';
      output.textContent = 'Ready for capture. Append ?frames=60&samples=1&mode=run to this URL.';
    }
    return { wasm, adapter, device };
  }
  const ready = load();
  ready.catch(fail);
  window.run = async (frames = 60, samples = 1, mode = 'run') => {
    if (busy) throw new Error('Wait for the current capture to finish.');
    busy = true;
    window.report = null;
    document.body.dataset.ready = 'running';
    try {
      if (!Number.isInteger(frames) || frames < 1 || frames > 3600)
        throw new Error('Use an integer frame count from 1 to 3600.');
      if (samples !== 1 && samples !== 4) throw new Error('Use samples=1 or samples=4.');
      if (!modes.includes(mode)) throw new Error(`Choose a mode from ${modes.join(', ')}.`);
      const { wasm, adapter, device } = await ready;
      const message = () => wasm.UTF8ToString(wasm._message());
      if (lost) throw lost;
      if (!wasm._beginTake(frames, samples, modes.indexOf(mode))) throw new Error(message());
      const backend = message();
      output.textContent = `${backend} · Capturing ${frames} ticks…`;
      let draws = 0;
      const deadline = performance.now() + 20000 + frames * 300;
      for (;;) {
        if (performance.now() > deadline) throw new Error('Field capture timed out.');
        await nextFrame();
        if (lost) throw lost;
        const status = wasm._advanceTake();
        if (!status) throw new Error(message());
        if (status <= 2) draws++;
        if (status === 2 || status === 4) break;
      }
      await device.queue.onSubmittedWorkDone();
      await nextFrame();
      if (lost) throw lost;
      window.report = { adapter, backend, frames, samples, mode, draws, result: message() };
      output.textContent = JSON.stringify(window.report);
      document.body.dataset.ready = 'true';
      return window.report;
    } catch (error) {
      fail(error);
      throw error;
    } finally {
      busy = false;
    }
  };
  const query = new URLSearchParams(location.search);
  if (query.has('frames'))
    window
      .run(
        Number(query.get('frames')),
        Number(query.get('samples') ?? 1),
        query.get('mode') ?? 'run',
      )
      .catch(fail);
}
