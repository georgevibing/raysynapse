// Canvas, keyboard, pointer and frame loop for the browser. Your game is in main.cpp.
import { check } from './support.js';

const canvas = document.getElementById('view');
const params = new URLSearchParams(location.search);
// In the order of host::Key in game.hpp.
const KEYS = ['KeyW', 'KeyA', 'KeyS', 'KeyD', 'ArrowUp', 'ArrowLeft', 'ArrowDown', 'ArrowRight', 'KeyQ', 'KeyE',
  'Space', 'Enter', 'ShiftLeft', 'Backquote', 'Digit1', 'Digit2', 'Digit3'];
const MAX_PIXELS = 2560 * 1440;
// Read by automated checks. state ends at "done" or "failed".
const status = (window.game = { state: 'loading', frames: 0, error: '' });

let runtime, device, limit = 8192;
let held = 0, edges = 0, look = [0, 0], pointer = null;

function fail(text, steps = []) {
  if (status.state === 'failed') return;
  status.state = 'failed';
  status.error = text;
  document.getElementById('message').textContent = text;
  const list = document.getElementById('steps');
  list.replaceChildren(...steps.map((step) => Object.assign(document.createElement('li'), { textContent: step })));
  list.hidden = !steps.length;
  document.getElementById('bar').hidden = true;
  document.getElementById('cover').hidden = false;
  console.error([text, ...steps].join(' '));
}
// Show how much has arrived. Hosts that compress or omit the length leave the bar empty.
async function download(file, progress) {
  const reply = await fetch(file);
  if (!reply.ok) throw Error(`Cannot load ${file}, HTTP ${reply.status}`);
  const total = Number(reply.headers.get('Content-Length')), packed = reply.headers.get('Content-Encoding');
  if (!reply.body || !total || packed) return reply.arrayBuffer();
  const parts = [];
  let got = 0;
  for (const reader = reply.body.getReader(); ;) {
    const { done, value } = await reader.read();
    if (done) break;
    parts.push(value);
    progress(Math.min(1, (got += value.length) / total));
  }
  return new Blob(parts).arrayBuffer();
}
const failure = () => runtime.UTF8ToString(runtime._gameFailure());

function fit() {
  const box = canvas.getBoundingClientRect();
  const ratio = Math.min(window.devicePixelRatio || 1, 2);
  const scale = ratio * Math.min(1, Math.sqrt(MAX_PIXELS / Math.max(1, box.width * box.height * ratio * ratio)));
  const side = (length) => Math.max(16, Math.min(limit, Math.round(length * scale)));
  const width = side(box.width), height = side(box.height);
  if (canvas.width !== width || canvas.height !== height) Object.assign(canvas, { width, height });
}

function listen() {
  window.addEventListener('keydown', (event) => {
    const key = KEYS.indexOf(event.code);
    if (key < 0 || event.ctrlKey || event.metaKey || event.altKey) return;
    event.preventDefault();
    held |= 1 << key;
    if (!event.repeat) edges |= 1 << key;
  });
  window.addEventListener('keyup', (event) => {
    const key = KEYS.indexOf(event.code);
    if (key >= 0) held &= ~(1 << key);
  });
  window.addEventListener('blur', () => {
    held = 0;
    pointer = null;
  });
  canvas.addEventListener('pointerdown', (event) => {
    canvas.focus({ preventScroll: true });
    canvas.setPointerCapture(event.pointerId);
    pointer = { id: event.pointerId, x: event.clientX, y: event.clientY };
  });
  canvas.addEventListener('pointermove', (event) => {
    if (pointer?.id !== event.pointerId) return;
    look[0] += (event.clientX - pointer.x) * 0.004;
    look[1] += (pointer.y - event.clientY) * 0.004;
    Object.assign(pointer, { x: event.clientX, y: event.clientY });
  });
  for (const type of ['pointerup', 'pointercancel'])
    canvas.addEventListener(type, () => { pointer = null; });
}

let last = 0;
function frame(now) {
  if (status.state !== 'playing') return;
  const seconds = last ? Math.min(0.1, Math.max(0, (now - last) / 1000)) : 0;
  last = now;
  fit();
  if (!runtime._stepGame(seconds, canvas.width, canvas.height, held, edges, look[0], look[1])) return fail(failure());
  edges = 0;
  look = [0, 0];
  // A browser prepares the renderer's programs while the first frames are drawn, which can
  // hold one of them for half a second. The cover stays until that is over.
  if (++status.frames === 6) document.getElementById('cover').hidden = true;
  requestAnimationFrame(frame);
}
// ?smoke=N draws N scripted frames, then stops.
async function smoke(total) {
  for (; status.frames < total; ++status.frames) {
    if (status.state === 'failed') return;
    if (!runtime._scriptedGame(status.frames, canvas.width, canvas.height)) return fail(failure());
    await new Promise(requestAnimationFrame);
  }
  await device.queue.onSubmittedWorkDone();
  if (status.state !== 'failed') status.state = 'done';
}

async function boot() {
  // Nothing large is requested until the browser is known to work.
  const support = await check({ gpu: navigator.gpu, secure: window.isSecureContext, agent: navigator.userAgent });
  status.support = { ok: support.ok, slow: !!support.slow };
  if (!support.ok) {
    document.getElementById('download').hidden = !document.getElementById('download').getAttribute('href');
    return fail(support.title, support.steps);
  }
  device = await support.adapter.requestDevice();
  device.lost.then((info) => fail('The graphics device was lost. Reload the page. ' + info.message));
  device.addEventListener('uncapturederror', (event) => fail('Graphics error. ' + event.error.message));
  limit = Math.min(limit, device.limits.maxTextureDimension2D);
  const bar = document.getElementById('bar');
  // The models and fonts are most of the download. The program itself streams in beside them.
  const [{ default: create }, data] = await Promise.all([import('./game.js'), download('game.data', (part) => { bar.value = part; })]);
  bar.removeAttribute('value'); // Starting up. The bar moves without a known end.
  runtime = await create({ canvas, preinitializedWebGPUDevice: device, getPreloadedPackage: () => data,
    printErr: (line) => line && console.error(line) });
  fit();
  if (!runtime._startGame(canvas.width, canvas.height)) throw Error(failure());
  if (status.state === 'failed') return;
  // ./dev --web adds a script that puts saved files into the running game. It finds the game here.
  Object.defineProperty(status, 'runtime', { value: runtime });
  const total = Number(params.get('smoke'));
  if (total > 0) {
    document.getElementById('cover').hidden = true;
    status.state = 'smoke';
    return smoke(total);
  }
  status.state = 'playing';
  listen();
  canvas.focus({ preventScroll: true });
  requestAnimationFrame(frame);
}
boot().catch((error) => fail(error.message || String(error)));
