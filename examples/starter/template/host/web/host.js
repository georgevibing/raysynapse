// Canvas, keyboard, pointer, touch, resolution and frame loop for the browser. Your game is in main.cpp.
import { TIERS, check, createTouch, pickQuality, qualityLabel, renderSize, startTier } from './support.js';

const canvas = document.getElementById('view');
const params = new URLSearchParams(location.search);
// In the order of host::Key in game.hpp.
const KEYS = ['KeyW', 'KeyA', 'KeyS', 'KeyD', 'ArrowUp', 'ArrowLeft', 'ArrowDown', 'ArrowRight', 'KeyQ', 'KeyE',
  'Space', 'Enter', 'ShiftLeft', 'Backquote', 'Digit1', 'Digit2', 'Digit3', 'Digit4'];
// Read by automated checks. state ends at "done" or "failed".
const status = (window.game = { state: 'loading', frames: 0, error: '' });
// One saved choice for each game on a site.
const SAVED = 'quality:' + location.pathname;

let runtime, device, limit = 8192;
let held = 0, edges = 0, look = [0, 0], pointer = null;
// The resolution preset in use and the one this device starts with. See support.js.
let quality = { mode: 'fixed', tier: 'full' }, auto = { tier: 'full', reason: '' };
const touch = createTouch();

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

// Say which preset is in use, who chose it and the size actually drawn.
function report() {
  status.quality = { ...quality, width: canvas.width, height: canvas.height, auto: auto.tier, reason: auto.reason };
  // A game that removed the list from index.html still gets status.quality and ?quality=.
  const list = document.getElementById('tier'), size = document.getElementById('size');
  if (list) {
    if (list.options.length) list.options[0].textContent = `Auto (${TIERS[auto.tier].label})`;
    list.value = quality.mode === 'manual' ? quality.tier : 'auto';
    list.title = qualityLabel(status.quality);
  }
  if (size) size.textContent = `${canvas.width} × ${canvas.height}`;
}
// A new size makes the game rebuild its render targets on the next frame, as a window resize does.
function fit() {
  const box = canvas.getBoundingClientRect();
  const size = renderSize({ width: box.width, height: box.height, ratio: window.devicePixelRatio || 1, tier: quality.tier, limit });
  if (canvas.width === size.width && canvas.height === size.height) return;
  Object.assign(canvas, size);
  report();
}
// Private browsing and embedded pages can refuse storage. The choice then lasts until the page closes.
function saved(tier) {
  try {
    if (tier === undefined) return localStorage.getItem(SAVED);
    if (tier) localStorage.setItem(SAVED, tier);
    else localStorage.removeItem(SAVED);
  } catch {
    // Nothing saved.
  }
  return null;
}
function menu() {
  const list = document.getElementById('tier');
  list.replaceChildren(new Option('Auto', 'auto'), ...Object.entries(TIERS).map(([tier, { label }]) => new Option(label, tier)));
  list.addEventListener('change', () => {
    quality = pickQuality({ query: list.value, auto: auto.tier });
    saved(quality.mode === 'manual' ? quality.tier : '');
    fit();
    report();
    canvas.focus({ preventScroll: true });
  });
  document.getElementById('quality').hidden = false;
  report();
}

function thumb() {
  if (!document.getElementById('touch')) return;
  const at = touch.thumb();
  document.getElementById('knob').style.transform = at ? `translate(${at.x * 75}%, ${at.y * 75}%)` : '';
  document.getElementById('stick').classList.toggle('down', !!at);
  document.getElementById('space').classList.toggle('down', (touch.held() & (1 << KEYS.indexOf('Space'))) !== 0);
}
// Nothing stays held once the page cannot see a key or a finger lift.
function letGo() {
  held = 0;
  pointer = null;
  touch.reset();
  thumb();
}
// A stick for WASD and a button for Space. Each follows its own finger, so both work at once
// while another finger on the picture still turns the view.
function fingers() {
  const box = document.getElementById('touch'), stick = document.getElementById('stick'), space = document.getElementById('space');
  // Shown at once where touch is the main pointer, and from the first touch elsewhere.
  if (matchMedia('(pointer: coarse)').matches) box.hidden = false;
  window.addEventListener('pointerdown', (event) => {
    if (event.pointerType === 'touch') box.hidden = false;
  }, true);
  const hold = (element, id) => {
    try {
      element.setPointerCapture(id);
    } catch {
      // The finger has already lifted.
    }
  };
  stick.addEventListener('pointerdown', (event) => {
    event.preventDefault();
    const edge = stick.getBoundingClientRect();
    if (touch.grab(event.pointerId, event.clientX, event.clientY, edge.left + edge.width / 2, edge.top + edge.height / 2, edge.width / 2))
      hold(stick, event.pointerId);
    thumb();
  });
  stick.addEventListener('pointermove', (event) => {
    touch.move(event.pointerId, event.clientX, event.clientY);
    thumb();
  });
  space.addEventListener('pointerdown', (event) => {
    event.preventDefault();
    if (touch.press(event.pointerId)) hold(space, event.pointerId);
    thumb();
  });
  for (const element of [stick, space]) {
    for (const type of ['pointerup', 'pointercancel', 'lostpointercapture'])
      element.addEventListener(type, (event) => {
        touch.release(event.pointerId);
        thumb();
      });
    element.addEventListener('contextmenu', (event) => event.preventDefault());
  }
}

function listen() {
  window.addEventListener('keydown', (event) => {
    const key = KEYS.indexOf(event.code);
    if (key < 0 || event.ctrlKey || event.metaKey || event.altKey) return;
    // The resolution list keeps the keys that open it and step through it.
    if (event.target === document.getElementById('tier') && /^(Enter|Space|Arrow)/.test(event.code)) return;
    event.preventDefault();
    held |= 1 << key;
    if (!event.repeat) edges |= 1 << key;
  });
  window.addEventListener('keyup', (event) => {
    const key = KEYS.indexOf(event.code);
    if (key >= 0) held &= ~(1 << key);
  });
  window.addEventListener('blur', letGo);
  window.addEventListener('pagehide', letGo);
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) letGo();
  });
  canvas.addEventListener('pointerdown', (event) => {
    canvas.focus({ preventScroll: true });
    // The first finger on the picture turns the view. Others wait until it lifts.
    if (pointer && pointer.id !== event.pointerId) return;
    canvas.setPointerCapture(event.pointerId);
    pointer = { id: event.pointerId, x: event.clientX, y: event.clientY };
  });
  canvas.addEventListener('pointermove', (event) => {
    if (pointer?.id !== event.pointerId) return;
    look[0] += (event.clientX - pointer.x) * 0.004;
    look[1] += (pointer.y - event.clientY) * 0.004;
    Object.assign(pointer, { x: event.clientX, y: event.clientY });
  });
  for (const type of ['pointerup', 'pointercancel', 'lostpointercapture'])
    canvas.addEventListener(type, (event) => {
      if (pointer?.id === event.pointerId) pointer = null;
    });
  if (document.getElementById('touch')) fingers();
  if (document.getElementById('quality')) menu();
}

let last = 0;
function frame(now) {
  if (status.state !== 'playing') return;
  const seconds = last ? Math.min(0.1, Math.max(0, (now - last) / 1000)) : 0;
  last = now;
  fit();
  if (!runtime._stepGame(seconds, canvas.width, canvas.height, held | touch.held(), edges | touch.take(), look[0], look[1])) return fail(failure());
  edges = 0;
  look = [0, 0];
  ++status.frames;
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
  // The preset is known before the first frame, so the game starts at its size and allocates once.
  // The scripted run keeps the full preset on every device so that its frames can be compared.
  // ?quality=full, balanced or low chooses one by hand, there and in play.
  const total = Number(params.get('smoke'));
  auto = startTier({ fallback: support.slow, limits: support.adapter.limits, cores: navigator.hardwareConcurrency, memory: navigator.deviceMemory,
    touch: matchMedia('(pointer: coarse)').matches });
  quality = pickQuality({ query: params.get('quality'), stored: total > 0 ? null : saved(), auto: auto.tier });
  if (total > 0 && quality.mode === 'auto') quality = { mode: 'fixed', tier: 'full' };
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
  document.getElementById('cover').hidden = true;
  report();
  if (total > 0) {
    status.state = 'smoke';
    return smoke(total);
  }
  status.state = 'playing';
  listen();
  canvas.focus({ preventScroll: true });
  requestAnimationFrame(frame);
}
boot().catch((error) => fail(error.message || String(error)));
