// Canvas, keyboard, pointer and frame loop for the browser. Your game is in main.cpp.
import { check, suggest, tuner, pickQuality, renderSize, qualityLabel, TIERS, createTouch } from './support.js';

const canvas = document.getElementById('view');
const params = new URLSearchParams(location.search);
// In the order of host::Key in game.hpp.
const KEYS = ['KeyW', 'KeyA', 'KeyS', 'KeyD', 'ArrowUp', 'ArrowLeft', 'ArrowDown', 'ArrowRight', 'KeyQ', 'KeyE',
  'Space', 'Enter', 'ShiftLeft', 'Backquote', 'Digit1', 'Digit2', 'Digit3', 'Digit4', 'Digit5', 'Digit6',
  'KeyC'];
// In the order of host::Preset in game.hpp. raster.hpp holds the shadow and bloom settings.
const PRESETS = ['low', 'medium', 'high'];
const SAVED = 'quality:' + location.pathname, SLOW = 'quality.slow:' + location.pathname;
const touch = createTouch();
let quality, auto;
// Read by automated checks. state ends at "done" or "failed".
const status = (window.game = { state: 'loading', frames: 0, error: '', quality: 'high', held: 0, taps: 0, frameMs: 0 });

let runtime, device, limit = 8192;
let held = 0, edges = 0, look = [0, 0], pointer = null;
let floating = null; // A drag that began on the left half of the picture.
let tune = null; // Lowers the quality when frames come late. Off once the player chooses.
let snapshotWaiters = []; // Pending live window.game.snapshot() calls observed on the next frame.
// The cover lifts when the graphics card has drawn this many frames.
const WARM = 3;
// The browser compiles the renderer's programs in the background, at the start and after a
// change of quality or shader. Drawing sooner would make it compile them at once and freeze
// the page, so frames wait for it, ten seconds at most.
let since = 0;
function preparing(now) {
  if (!runtime._preparingGame()) return (since = 0), false;
  since ||= now;
  return now - since < 10000;
}
const prepared = () => new Promise((done) => {
  const wait = () => (preparing(performance.now()) ? setTimeout(wait, 8) : done());
  wait();
});

function fail(text, steps = []) {
  if (status.state === 'failed') return;
  status.state = 'failed';
  status.error = text;
  if (runtime?._gameFailurePhase) status.failurePhase = runtime.UTF8ToString(runtime._gameFailurePhase());
  for (const waiter of snapshotWaiters.splice(0)) waiter.reject(Object.assign(Error(text), { code: 'RS-RUN-EXCEPTION' }));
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
// Read texture upload stats on demand instead of formatting and parsing JSON every frame.
Object.defineProperty(status, 'textures', {
  enumerable: true,
  configurable: true,
  get() {
    if (!runtime?._gameTextureStats) return null;
    try {
      return JSON.parse(runtime.UTF8ToString(runtime._gameTextureStats()));
    } catch {
      return null;
    }
  },
});

// The quality name stays available to existing hosts. Resolution adds the reason and actual pixel size.
function report() {
  const { mode, tier } = quality;
  const reason = mode === 'manual' ? 'Chosen by the player or address.' :
    mode === 'fixed' ? 'Fixed for the scripted run.' : (quality.reason ?? auto.reason);
  status.quality = tier;
  status.resolution = { mode, tier, width: canvas.width, height: canvas.height, auto: auto.preset, reason };
  const box = document.getElementById('quality');
  if (!box) return;
  const list = document.getElementById('tier');
  if (list.options.length) {
    list.options[0].textContent = `Auto (${TIERS[mode === 'auto' ? tier : auto.preset].label})`;
    list.value = mode === 'manual' ? tier : 'auto';
  }
  box.title = document.getElementById('why').textContent = qualityLabel(status.resolution) + '. ' + reason;
  document.getElementById('size').textContent = `${canvas.width} × ${canvas.height}`;
}

function fit() {
  const box = canvas.getBoundingClientRect();
  const size = renderSize({ width: box.width, height: box.height, ratio: window.devicePixelRatio || 1, tier: quality.tier, limit });
  if (canvas.width === size.width && canvas.height === size.height) return;
  Object.assign(canvas, size);
  report();
}

// A private page can refuse storage. Manual choices and measurements are scoped to this game.
function stored(key, value) {
  try {
    if (value === undefined) return localStorage.getItem(key);
    if (value) localStorage.setItem(key, value);
    else localStorage.removeItem(key);
  } catch {
    // When storage is off, the choice lasts until the page closes.
  }
  return null;
}

function apply(next) {
  const changed = next.tier !== quality.tier;
  quality = next;
  fit();
  report();
  if (changed && !runtime._chooseQuality(PRESETS.indexOf(next.tier))) return fail(failure());
  last = 0;
  recent = [];
}

function menu() {
  const list = document.getElementById('tier');
  list.replaceChildren(new Option('Auto', 'auto'), ...Object.entries(TIERS).map(([tier, { label }]) => new Option(label, tier)));
  list.addEventListener('change', () => {
    const next = pickQuality({ query: list.value, auto: auto.preset });
    tune = next.mode === 'auto' ? tuner(next.tier) : null;
    stored(SAVED, next.mode === 'manual' ? next.tier : '');
    if (next.mode === 'auto') stored(SLOW, '');
    document.getElementById('hint').hidden = true;
    apply(next);
    canvas.focus({ preventScroll: true });
  });
  document.getElementById('quality').hidden = false;
  report();
}

function thumb() {
  if (!document.getElementById('touch')) return;
  const at = touch.thumb();
  document.getElementById('knob').style.transform = at ? `translate(${at.x * 75}%, ${at.y * 75}%)` : '';
  const stick = document.getElementById('stick');
  stick.classList.toggle('down', !!at);
  if (!floating) stick.style.cssText = '';
  document.getElementById('space').classList.toggle('down', (touch.held() & (1 << KEYS.indexOf('Space'))) !== 0);
}
// Nothing stays held once the page cannot see a key or a finger lift.
function letGo() {
  held = edges = last = 0;
  look = [0, 0];
  pointer = floating = null;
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
    document.getElementById('hint').hidden = true;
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
    if (touch.press(event.pointerId)) {
      hold(space, event.pointerId);
      ++status.taps;
    }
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
    try {
      canvas.setPointerCapture(event.pointerId);
    } catch {
      // The pointer is already gone. Its events still arrive while it is over the canvas.
    }
    const start = { id: event.pointerId, x: event.clientX, y: event.clientY, at: event.timeStamp, far: 0 };
    // A drag on the left half recentres the same stick under the finger.
    const stick = document.getElementById('stick');
    if (stick && event.pointerType === 'touch' && event.clientX < window.innerWidth / 2) {
      const radius = stick.getBoundingClientRect().width / 2;
      if (touch.grab(start.id, start.x, start.y, start.x, start.y, radius)) {
        floating = start.id;
        Object.assign(stick.style, { left: `${start.x - radius}px`, top: `${start.y - radius}px`, bottom: 'auto', pointerEvents: 'none' });
        thumb();
      }
    } else if (!pointer) pointer = start;
  });
  canvas.addEventListener('pointermove', (event) => {
    if (floating === event.pointerId) {
      touch.move(floating, event.clientX, event.clientY);
      thumb();
      return;
    }
    if (pointer?.id !== event.pointerId) return;
    look[0] += (event.clientX - pointer.x) * 0.004;
    look[1] += (pointer.y - event.clientY) * 0.004;
    pointer.far += Math.abs(event.clientX - pointer.x) + Math.abs(event.clientY - pointer.y);
    Object.assign(pointer, { x: event.clientX, y: event.clientY });
  });
  for (const type of ['pointerup', 'pointercancel', 'lostpointercapture'])
    canvas.addEventListener(type, (event) => {
      if (floating === event.pointerId) {
        touch.release(floating);
        floating = null;
        thumb();
      } else if (pointer?.id === event.pointerId) {
        if (type === 'pointerup' && event.pointerType === 'touch' && pointer.far < 10 && event.timeStamp - pointer.at < 300)
          edges |= 1 << KEYS.indexOf('Space'), ++status.taps;
        pointer = null;
      }
    });
  if (document.getElementById('touch')) fingers();
  if (document.getElementById('quality')) menu();
}

function say(text) {
  const line = document.getElementById('hint');
  line.textContent = text;
  line.hidden = false;
  setTimeout(() => { if (line.textContent === text) line.hidden = true; }, 8000);
}
let last = 0, recent = [];
function frame(now) {
  if (status.state !== 'playing') return;
  if (preparing(now)) return (last = 0), void requestAnimationFrame(frame); // The last picture stays.
  const seconds = last ? Math.min(0.1, Math.max(0, (now - last) / 1000)) : 0;
  // Late frames lower the quality once or twice, and the page says so. It never rises by itself.
  const lower = last && !document.hidden ? tune?.frame(now - last) : null;
  // game.frameMs is the middle frame time of the last 120 frames, for reports from other devices.
  if (last && recent.push(now - last) === 120) status.frameMs = Math.round(recent.sort((a, b) => a - b)[60] * 10) / 10, recent = [];
  if (lower) {
    const why = lower.median > 25 ? `frames took ${Math.round(lower.median)} ms` : `${Math.round(lower.late * 100)}% of the frames came late`;
    apply({ mode: 'auto', tier: lower.preset, reason: `Lowered because ${why}.` });
    stored(SLOW, lower.preset);
    if (status.state !== 'playing') return;
    requestAnimationFrame(frame);
    say(`Quality lowered to ${lower.preset}, because ${why}. Change it at the top right.`);
    return;
  }
  last = now;
  fit();
  status.held = held | touch.held();
  const captureState = snapshotWaiters.length > 0 && runtime._observeGameState;
  if (captureState) runtime._observeGameState(1);
  const ok = runtime._stepGame(seconds, canvas.width, canvas.height, status.held, edges | touch.take(), look[0], look[1]);
  if (captureState) runtime._observeGameState(0);
  if (!ok) return fail(failure());
  if (captureState) {
    const snap = JSON.parse(runtime.UTF8ToString(runtime._stateGame()));
    for (const waiter of snapshotWaiters.splice(0)) waiter.resolve(snap);
  }
  edges = 0;
  look = [0, 0];
  if (++status.frames !== WARM) return void requestAnimationFrame(frame);
  last = 0;
  device.queue.onSubmittedWorkDone().then(() => {
    if (status.state !== 'playing') return;
    document.getElementById('cover').hidden = true;
    requestAnimationFrame(frame);
  });
}
// ?smoke=N draws N scripted frames, then stops. With &step it waits for game.step() after each
// frame, so a test can save every frame.
async function smoke(total) {
  const stepping = new URLSearchParams(location.search).has('step');
  const times = [];
  for (; status.frames < total; ++status.frames) {
    if (status.state === 'failed') return;
    await prepared();
    const last = status.frames + 1 === total;
    if (last && runtime._observeGameState) runtime._observeGameState(1);
    const t0 = performance.now();
    const ok = runtime._scriptedGame(status.frames, canvas.width, canvas.height);
    if (last && runtime._observeGameState) runtime._observeGameState(0);
    if (!ok) return fail(failure());
    times.push(performance.now() - t0);
    if (typeof window.__rsProgress === 'function') window.__rsProgress(status.frames + 1);
    await new Promise(requestAnimationFrame);
    if (stepping) await new Promise((go) => (status.step = () => go(delete status.step)));
  }
  await device.queue.onSubmittedWorkDone();
  if (times.length) {
    const sorted = times.slice().sort((a, b) => a - b);
    status.timing = { medianMs: sorted[sorted.length >> 1], worstMs: sorted[sorted.length - 1] };
  }
  if (status.state !== 'failed') status.state = 'done';
}

async function boot() {
  // Nothing large is requested until the browser is known to work.
  const support = await check({ gpu: navigator.gpu, secure: window.isSecureContext, agent: navigator.userAgent });
  status.support = { ok: support.ok, slow: !!support.slow, title: support.title, steps: support.steps };
  if (!support.ok) {
    document.getElementById('download').hidden = !document.getElementById('download').getAttribute('href');
    return fail(support.title, support.steps);
  }
  const total = Number(params.get('smoke')), scripted = params.get('script') === '1';
  auto = suggest({ adapter: support.adapter, agent: navigator.userAgent, memory: navigator.deviceMemory,
    cores: navigator.hardwareConcurrency, touch: matchMedia('(pointer: coarse)').matches && !matchMedia('(any-pointer: fine)').matches });
  quality = pickQuality({ query: params.get('quality'), stored: stored(SAVED), slow: stored(SLOW), auto: auto.preset, smoke: total > 0 || scripted });
  if (quality.mode === 'auto' && quality.tier !== auto.preset)
    quality.reason = 'Frames were slow at a higher quality on an earlier visit.';
  tune = quality.mode === 'auto' ? tuner(quality.tier) : null;
  status.adapter = { vendor: support.adapter.info?.vendor ?? '', architecture: support.adapter.info?.architecture ?? '',
    description: support.adapter.info?.description ?? '' };
  device = support.device;
  device.lost.then((info) => {
    const reason = info?.reason || 'unknown';
    const message = info?.message || '';
    status.deviceLost = { reason, message };
    fail(`The graphics device was lost (reason: ${reason}). Reload the page.${message ? ' ' + message : ''}`);
  });
  device.addEventListener('uncapturederror', (event) => fail('Graphics error. ' + event.error.message));
  limit = Math.min(limit, device.limits.maxTextureDimension2D);
  const bar = document.getElementById('bar');
  // The models and fonts are most of the download. The program itself streams in beside them.
  const [{ default: create }, data] = await Promise.all([import('./game.js'), download('game.data', (part) => { bar.value = part; })]);
  bar.removeAttribute('value'); // Starting up. The bar moves without a known end.
  runtime = await create({ canvas, preinitializedWebGPUDevice: device, getPreloadedPackage: () => data,
    printErr: (line) => line && console.error(line) });
  fit();
  report();
  if (runtime.FS) {
    const loc = params.get('locale') || 'en-US';
    try { runtime.FS.writeFile('/locale.txt', loc); } catch {}
  }
  const forceUncompressed = params.get('textures') === 'uncompressed' ? 1 : 0;
  if (!runtime._startGame(canvas.width, canvas.height, PRESETS.indexOf(status.quality), forceUncompressed, total > 0 || scripted ? 1 : 0)) throw Error(failure());
  await prepared();
  if (status.state === 'failed') return;
  // ./dev --web adds a script that puts saved files into the running game. It finds the game here.
  Object.defineProperty(status, 'runtime', { value: runtime });
  // Complete state snapshot on demand (zero cost during ordinary frames until called).
  // In live play, observes the next rendered frame so camera and frame stats are always complete.
  Object.defineProperty(status, 'snapshot', { value: () => {
    if (status.state === 'failed') return Promise.reject(Object.assign(Error(status.error || 'Game failed'), { code: 'RS-RUN-EXCEPTION' }));
    if (status.state === 'done' || status.state === 'script' || status.state === 'smoke')
      return Promise.resolve(JSON.parse(runtime.UTF8ToString(runtime._stateGame())));
    if (status.state !== 'playing')
      return Promise.reject(Object.assign(Error(`Game is not running (state: ${status.state})`), { code: 'RS-RUN-START' }));
    return new Promise((resolve, reject) => snapshotWaiters.push({ resolve, reject }));
  } });
  if (total > 0) {
    document.getElementById('cover').hidden = true;
    status.state = 'smoke';
    return smoke(total);
  }
  if (scripted) {
    document.getElementById('cover').hidden = true;
    Object.defineProperty(status, 'step', { value: async (seconds, heldBits, edgeBits, lookX, lookY, wantState, film) => {
      if (status.state === 'failed') return -1;
      await prepared();
      const t0 = performance.now();
      if (!runtime._stepScriptGame(seconds, canvas.width, canvas.height, heldBits, edgeBits, lookX, lookY, wantState ? 1 : 0, film ? 1 : 0)) {
        fail(failure());
        return -1;
      }
      const ms = performance.now() - t0;
      ++status.frames;
      await new Promise(requestAnimationFrame);
      if (wantState || film) await device.queue.onSubmittedWorkDone();
      return ms;
    } });
    status.state = 'script';
    return;
  }
  status.state = 'playing';
  listen();
  canvas.focus({ preventScroll: true });
  requestAnimationFrame(frame);
}
boot().catch((error) => fail(error.message || String(error)));
