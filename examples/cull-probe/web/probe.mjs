// SPDX-License-Identifier: MIT
// Draw each view with CPU and GPU culling, then compare canvas pixels.
// Add ?fallback to omit indirect-first-instance and exercise host culling.
const WIDTH = 960, HEIGHT = 540;
const view = document.getElementById('view');
const status = document.getElementById('status');
const table = document.getElementById('results');
const pairs = document.getElementById('pairs');
const fallback = new URLSearchParams(location.search).has('fallback');
const PATHS = { gpu: 'GPU culling', host: 'host fallback', direct: 'direct CPU draws' };
const wanted = fallback ? 'host' : 'gpu';
const errors = [];

async function requestDevice() {
  if (!navigator.gpu) throw new Error('WebGPU is unavailable. Use a secure origin and a WebGPU browser.');
  const adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' });
  if (!adapter) throw new Error('No WebGPU adapter was found.');
  const indirect = !fallback && adapter.features.has('indirect-first-instance');
  const device = await adapter.requestDevice({ requiredFeatures: indirect ? ['indirect-first-instance'] : [] });
  device.addEventListener('uncapturederror', (event) => errors.push(event.error.message));
  device.lost.then((info) => { if (info.reason !== 'destroyed') errors.push('Device lost. ' + info.message); });
  return device;
}

// The canvas keeps its drawing only until this task ends. Copy it synchronously.
function snapshot(caption) {
  const copy = document.createElement('canvas');
  copy.width = WIDTH;
  copy.height = HEIGHT;
  const context = copy.getContext('2d', { willReadFrequently: true });
  context.drawImage(view, 0, 0);
  const figure = document.createElement('figure');
  const label = document.createElement('figcaption');
  label.textContent = caption;
  copy.style.width = '320px';
  copy.style.height = '180px';
  figure.append(copy, label);
  return { figure, data: context.getImageData(0, 0, WIDTH, HEIGHT).data };
}

function changed(a, b) {
  let count = 0;
  for (let i = 0; i < a.length; i += 4)
    if (a[i] !== b[i] || a[i + 1] !== b[i + 1] || a[i + 2] !== b[i + 2] || a[i + 3] !== b[i + 3]) ++count;
  return count;
}

function lit(data) {
  for (let i = 4; i < data.length; i += 4)
    if (data[i] !== data[0] || data[i + 1] !== data[1] || data[i + 2] !== data[2]) return true;
  return false;
}

async function run() {
  const device = await requestDevice();
  const { default: create } = await import('./cull-probe.js');
  // The renderer reports every fallback on stderr. Compare that with the route the host computed.
  let hostNotice = false;
  const printErr = (text) => {
    if (text.includes('Culling runs on the CPU')) hostNotice = true;
    console.warn(text);
  };
  const probe = await create({ canvas: view, preinitializedWebGPUDevice: device, printErr });
  const call = (ok) => { if (!ok) throw new Error(probe.UTF8ToString(probe._probe_status())); };
  const draw = (hidden, gpu, time) => {
    call(probe._probe_draw(hidden ? 1 : 0, gpu ? 1 : 0, time));
    return { expected: probe._probe_expected(), route: probe.UTF8ToString(probe._probe_route()) };
  };
  const rows = [];
  for (const runs of [false, true]) {
    hostNotice = false;
    call(probe._probe_init(WIDTH, HEIGHT, runs ? 1 : 0));
    for (let i = 0; i < 4; ++i) draw(i % 2 === 1, true, 0); // Alternate views before comparing.
    for (const time of [0, 1.7])
      for (const hidden of [false, true]) {
        const name = (hidden ? 'hidden' : 'visible') + (runs ? ' runs' : '') + (time ? ' moved' : '');
        const baseline = draw(hidden, false, time);
        const cpu = snapshot(name + ', CPU baseline');
        const { expected, route } = draw(hidden, true, time);
        const tested = snapshot(`${name}, ${PATHS[route]}`);
        if (hostNotice !== (route === 'host'))
          errors.push(`${name} computed the ${route} path but the renderer ${hostNotice ? 'reported' : 'did not report'} a fallback`);
        rows.push({ name, route, baseline: baseline.expected, expected,
          changed: changed(cpu.data, tested.data), drawn: lit(cpu.data) });
        pairs.append(cpu.figure, tested.figure);
      }
  }
  await device.queue.onSubmittedWorkDone();
  const adapter = probe.UTF8ToString(probe._probe_adapter());
  const ok = !errors.length && rows.every((row) => row.drawn && row.changed === 0);
  table.hidden = false;
  for (const row of rows) {
    const line = table.tBodies[0].insertRow();
    for (const text of [row.name, PATHS[row.route], row.baseline, row.expected, row.changed])
      line.insertCell().textContent = text;
    if (row.changed || !row.drawn || row.route !== wanted) line.className = 'bad';
  }
  const routes = [...new Set(rows.map((row) => row.route))];
  const path = routes.map((route) => PATHS[route]).join(' and ');
  const covered = rows.every((row) => row.route === wanted); // Did the intended path run?
  status.textContent = errors.length ? 'Probe error. ' + errors[0]
    : !ok ? `Views differ with ${path} on ${adapter}`
    : covered ? `All ${rows.length} views match with ${path} on ${adapter}`
    : `Views match, but ${PATHS[wanted]} was not tested. ${adapter} used ${path}`;
  status.className = ok && covered ? '' : 'bad';
  return { ok, covered, wanted, routes, adapter, rows, errors };
}

window.ready = run().then((result) => (window.probeResult = result), (error) => {
  status.textContent = 'Probe stopped. ' + error.message;
  status.className = 'bad';
  throw error;
});
