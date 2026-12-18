import createPerf from './perf.js';
import { traceQueue } from './queue-trace.mjs';
import { captureProbe, timingProbe, trackPayload } from './probes.mjs';

export async function prepare({ samples, mode, look, hasStage = false, hasRig = false, trace = false }) {
  const canvas = document.querySelector('#view');
  if (canvas.width !== 1672 || canvas.height !== 941) throw Error('Wrong instrument size');
  if (!['capture', 'control', 'timing'].includes(mode)) throw Error('Unknown mode');
  const adapter = await navigator.gpu?.requestAdapter({ powerPreference: 'high-performance' });
  if (!adapter || adapter.info.isFallbackAdapter !== false) throw Error('Hardware WebGPU required');
  const { vendor, architecture, description, device } = adapter.info;
  const requiredFeatures = mode === 'timing' ? ['timestamp-query'] : [];
  if (adapter.features.has('texture-compression-bc')) requiredFeatures.push('texture-compression-bc');
  for (const feature of requiredFeatures) {
    if (!adapter.features.has(feature)) throw Error('Missing GPU feature ' + feature);
  }
  const gpu = await adapter.requestDevice({ requiredFeatures });
  const errors = [];
  function check() { if (errors.length) throw Error(errors.join('\n')); }
  gpu.addEventListener('uncapturederror', e => errors.push(e.error.message));
  gpu.lost.then(info => errors.push('Lost GPU device ' + info.message));
  const module = await createPerf({ canvas, preinitializedWebGPUDevice: gpu,
    printErr: message => console.warn(message), onAbort: reason => errors.push(String(reason)) });
  const pack = await fetch('/input.pack');
  if (!pack.ok) throw Error('Scene pack unavailable');
  module.FS.writeFile('/input.pack', new Uint8Array(await pack.arrayBuffer()));
  if (hasStage) {
    const file = await fetch('/input.stage');
    if (!file.ok) throw Error('Stage unavailable');
    module.FS.writeFile('/input.stage', new Uint8Array(await file.arrayBuffer()));
  }
  if (hasRig) {
    if (!hasStage) throw Error('A rig requires a static stage');
    const file = await fetch('/input.rig');
    if (!file.ok) throw Error('Rig unavailable');
    module.FS.writeFile('/input.rig', new Uint8Array(await file.arrayBuffer()));
  }
  const capture = captureProbe(gpu, canvas);
  const timing = mode === 'timing' && timingProbe(gpu, hasStage);
  // Start payload tracking after instrumentation allocation. No resizing, maps or scene replacement.
  const bytes = mode === 'timing' ? trackPayload(gpu) : null;
  let submissions = 0;
  if (mode === 'timing') {
    const queueSubmit = gpu.queue.submit.bind(gpu.queue);
    gpu.queue.submit = commands => { queueSubmit(commands); submissions++; };
  }
  const start = performance.now();
  const issue = module._preparePerf(samples, +look.studio, +look.filmic,
    look.temperature, look.contrast, look.saturation, look.bloom, look.debug, look.focal ?? 0, look.sensor ?? 24, look.ev ?? 0,
    hasRig ? 2 : +hasStage);
  if (issue) throw Error(module.UTF8ToString(issue));
  await gpu.queue.onSubmittedWorkDone();
  const setupMs = performance.now() - start;
  check();
  let observer = trace && timing ? traceQueue(gpu.queue) : null;
  function teardownObserver() {
    if (!observer) return;
    const activeObserver = observer;
    observer = null;
    try { activeObserver.restore(); } catch {}
  }
  if (observer) gpu.lost.then(teardownObserver);
  let busy = false;
  window.render = async ({ tick, yaw, pitch, zoom, light, cut = false, take = false, capture: wantCapture = false }) => {
    if (busy) throw Error('Issue one frame at a time');
    busy = true;
    try {
      check();
      submissions = 0;
      let t0, cpuMs, reason, counters;
      observer?.begin();
      try {
        t0 = performance.now();
        reason = module._renderPerf(tick, yaw, pitch, zoom, light, +cut, +take);
        cpuMs = performance.now() - t0;
      } finally {
        counters = observer?.end();
      }
      if (reason) throw Error(module.UTF8ToString(reason));
      if (timing && submissions !== 1) throw Error('Invalid WebGPU submission count ' + submissions);
      // The canvas must be copied before the browser recycles its current texture.
      // All captures are separate rows; these wall-clock samples are excluded from grading.
      const copy = wantCapture ? capture() : null;
      await gpu.queue.onSubmittedWorkDone();
      const wallMs = performance.now() - t0;
      const times = timing ? { ...await timing(), videoBytes: bytes() } : {};
      const pixels = copy ? await copy : {};
      const view = JSON.parse(module.UTF8ToString(module._inspectPerf()));
      check();
      return { cpuMs, wallMs, ...times, view, ...pixels, ...(counters && { queue: { ...counters, issued: performance.timeOrigin + t0 } }) };
    } catch (err) {
      teardownObserver();
      throw err;
    } finally { busy = false; }
  };
  return { setupMs, adapter: { vendor, architecture, description, device, fallback: false }, requiredFeatures };
}
