// Canvas, quality and frame loop for the browser. The game is in main.cpp and reads keys, mouse, gamepads and
// touch itself. See ../input.hpp.
import { check, computer, suggest, tuner, pickQuality, progress, renderSize, qualityLabel, TIERS } from './support.js';

const canvas = document.getElementById('view');
const params = new URLSearchParams(location.search);
// In the order of host::Preset in game.hpp. raster.hpp holds the shadow and bloom settings.
const PRESETS = ['low', 'medium', 'high'];
const SAVED = 'quality:' + location.pathname, SLOW = 'quality.slow:' + location.pathname;
let quality, auto;
// Read by automated checks. state ends at "done" or "failed".
const status = (window.game = { state: 'loading', frames: 0, error: '', quality: 'high', frameMs: 0 });
// Input of the last frame.
Object.defineProperty(status, 'input', { get: () => (runtime?._inputGame ? JSON.parse(runtime.UTF8ToString(runtime._inputGame())) : {}) });

let runtime, device, limit = 8192;
let tune = null; // Lowers the quality when frames are late. Disabled once the player chooses a preset.
let snapshotWaiters = []; // Pending live window.game.snapshot() calls observed on the next frame.
// Number of completed frames before the cover is removed.
const WARM = 3;
let covered = true;
// An open sky generates its clouds during the first frames. The cover stays until they are ready, for at most two
// seconds.
let patience = 0;
function cloudsComing(now) {
  if (!runtime._cloudsComing()) return false;
  patience ||= now + 2000;
  return now < patience;
}
// The browser compiles the renderer's programs in the background, at the start and after a change of quality or
// shader. Drawing earlier would force a synchronous compile that blocks the page, so frames wait while programs become
// ready, and for ten seconds after the last one.
const compiling = progress();
const preparing = (now) => compiling(runtime._preparingGame(), now);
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
// Report download progress. Hosts that compress or omit the length leave the bar empty.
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

// Storage can be unavailable in private browsing. Choices and measurements are stored per game.
function stored(key, value) {
  try {
    if (value === undefined) return localStorage.getItem(key);
    if (value) localStorage.setItem(key, value);
    else localStorage.removeItem(key);
  } catch {
    // Without storage the choice lasts until the page closes.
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
  const upscale = document.getElementById('upscale');
  if (upscale && runtime._upscaleMenu()) {
    upscale.hidden = false;
    for (const id of ['upscale-mode', 'upscale-technique']) document.getElementById(id).addEventListener('change', () => {
      const mode = document.getElementById('upscale-mode'), technique = document.getElementById('upscale-technique');
      if (!runtime._chooseUpscale(Number(mode.value), Number(technique.value))) {
        console.error(failure());
        say('Could not change upscaling. Choose another mode or reload the player.');
      }
      mode.value = String(runtime._upscaleChoice(0));
      technique.value = String(runtime._upscaleChoice(1));
      reportUpscale(performance.now(), true);
      canvas.focus({ preventScroll: true });
    });
    reportUpscale(performance.now(), true);
  }
}

let nextUpscaleReport = 0;
function reportUpscale(now = performance.now(), force = false) {
  if (!runtime._upscaleMenu() || (!force && now < nextUpscaleReport)) return;
  nextUpscaleReport = now + 250;
  const choices = document.getElementById('upscale-technique');
  const mask = runtime._upscaleTechniques();
  if (choices.dataset.mask !== String(mask)) {
    choices.replaceChildren();
    const labels = ['Automatic', 'NVIDIA DLSS', 'AMD runtime', 'Built-in FSR', 'Temporal reconstruction'];
    labels.forEach((label, value) => { if (mask & (1 << value)) choices.add(new Option(label, value)); });
    choices.dataset.mask = String(mask);
  }
  const requested = runtime._upscaleChoice(1);
  choices.value = String(mask & (1 << requested) ? requested : 0);
  const text = runtime.UTF8ToString(runtime._upscaleStatus());
  const line = document.getElementById('upscale-status');
  if (line && line.textContent !== text) line.textContent = text;
}

// The game finds the stick and the button of index.html by their data-input attribute and tracks touches itself.
function listen() {
  const box = document.getElementById('touch');
  // Visible at once where touch is the main pointer, and after the first touch elsewhere.
  if (box && matchMedia('(pointer: coarse)').matches) box.hidden = false;
  window.addEventListener('pointerdown', (event) => {
    if (box && event.pointerType === 'touch') box.hidden = false;
    if (box) document.getElementById('hint').hidden = true;
  }, true);
  // Exclude the time in the background from the game clock.
  for (const type of ['blur', 'pagehide']) window.addEventListener(type, () => { last = 0; });
  document.addEventListener('visibilitychange', () => { if (document.hidden) last = 0; });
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
  if (preparing(now)) return (last = 0), void requestAnimationFrame(frame); // The canvas keeps the last frame.
  const seconds = last ? Math.min(0.1, Math.max(0, (now - last) / 1000)) : 0;
  // Late frames can lower the quality, which the page reports. It is never raised automatically.
  const lower = last && !document.hidden ? tune?.frame(now - last) : null;
  // game.frameMs is the median frame time of the last 120 frames, for reports from other devices.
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
  const captureState = snapshotWaiters.length > 0 && runtime._observeGameState;
  if (captureState) runtime._observeGameState(1);
  const ok = runtime._stepGame(seconds, canvas.width, canvas.height);
  if (captureState) runtime._observeGameState(0);
  if (!ok) return fail(failure());
  reportUpscale(now);
  if (captureState) {
    const snap = JSON.parse(runtime.UTF8ToString(runtime._stateGame()));
    for (const waiter of snapshotWaiters.splice(0)) waiter.resolve(snap);
  }
  if (++status.frames < WARM || !covered) return void requestAnimationFrame(frame);
  last = 0; // The game clock does not advance behind the cover, and the wait does not count as a slow frame.
  if (cloudsComing(now)) return void requestAnimationFrame(frame);
  covered = false;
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

// ?record waits for ./dev measure, which plays frames without waiting for the display. frames is a number of
// frames of the game's own script or a list of [held, edges, lookX, lookY]. The first `warm` frames are not
// counted.
async function measure(frames, seconds, warm) {
  const list = Array.isArray(frames) ? frames : null, total = list ? list.length : frames, sent = [];
  runtime._recordGame(total, warm);
  for (let i = 0; i < total; ++i) {
    if (status.state === 'failed') return null;
    await prepared();
    const ok = list ? runtime._stepScriptGame(seconds, canvas.width, canvas.height, ...list[i], 0, 0) : runtime._scriptedGame(i, canvas.width, canvas.height);
    if (!ok) return fail(failure()), null;
    ++status.frames;
    if (typeof window.__rsProgress === 'function' && status.frames % 30 === 0) window.__rsProgress(status.frames);
    // At most two frames are in flight, as with a display.
    sent.push(device.queue.onSubmittedWorkDone());
    if (sent.length > 2) await sent.shift();
    await new Promise(requestAnimationFrame);
  }
  await Promise.all(sent);
  runtime._recordGame(0, 0);
  if (status.state !== 'failed') status.state = 'done';
  return { summary: status.profile(), table: status.profile('csv'), trace: status.profile('trace') };
}

async function boot() {
  // Nothing large is requested until WebGPU support is confirmed.
  const support = await check({ gpu: navigator.gpu, secure: window.isSecureContext, agent: navigator.userAgent });
  status.support = { ok: support.ok, slow: !!support.slow, title: support.title, steps: support.steps };
  if (!support.ok) {
    document.getElementById('download').hidden = !document.getElementById('download').getAttribute('href');
    return fail(support.title, support.steps);
  }
  const total = Number(params.get('smoke')), record = params.has('record'), scripted = record || params.get('script') === '1';
  auto = suggest({ adapter: support.adapter, agent: navigator.userAgent, ...computer(navigator),
    touch: matchMedia('(pointer: coarse)').matches && !matchMedia('(any-pointer: fine)').matches });
  quality = pickQuality({ query: params.get('quality'), stored: stored(SAVED), slow: stored(SLOW), auto: auto.preset, smoke: total > 0 || scripted });
  if (quality.mode === 'auto' && quality.tier !== auto.preset)
    quality.reason = 'Frames were slow at a higher quality on an earlier visit.';
  tune = quality.mode === 'auto' ? tuner(quality.tier) : null;
  status.adapter = { vendor: support.adapter.info?.vendor ?? '', architecture: support.adapter.info?.architecture ?? '',
    description: support.adapter.info?.description ?? '' };
  device = support.device;
  device.lost.then(async (info) => {
    const reason = info?.reason || 'unknown';
    const message = info?.message || '';
    await null; // Let the device-lost handler of the renderer run first.
    const report = runtime?._lostGame ? JSON.parse(runtime.UTF8ToString(runtime._lostGame())) : null;
    status.deviceLost = { reason, message, report };
    fail(`The graphics device was lost (reason: ${reason}). Reload the page.${message ? ' ' + message : ''}`);
  });
  device.addEventListener('uncapturederror', (event) => fail('Graphics error. ' + event.error.message));
  limit = Math.min(limit, device.limits.maxTextureDimension2D);
  const bar = document.getElementById('bar');
  // The models and fonts are most of the download. The program streams in parallel.
  const [{ default: create }, data] = await Promise.all([import('./game.js'), download('game.data', (part) => { bar.value = part; })]);
  bar.removeAttribute('value'); // Initialising: indeterminate progress.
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
  // ./dev --web injects a script that replaces saved files in the running game through this property.
  Object.defineProperty(status, 'runtime', { value: runtime });
  // For the browser console and for scripts: game.console('help'), game.log(), game.profile(). Each returns null
  // until the game starts its engine::render::Console, Log or Profiler. game.profile('csv') has one row per frame
  // and game.profile('trace') is a Perfetto trace.
  const told = (call) => JSON.parse(runtime.UTF8ToString(call()));
  Object.defineProperties(status, {
    console: { value: (line = 'help') => { runtime.FS.writeFile('/console.txt', String(line)); return told(runtime._consoleGame); } },
    log: { value: () => told(runtime._logGame) },
    profile: { value: (kind = 'json') => {
      const text = runtime.UTF8ToString(runtime._profileGame(['json', 'csv', 'trace'].indexOf(kind)));
      return !text ? null : kind === 'json' ? JSON.parse(text) : text;
    } },
  });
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
  if (record) {
    document.getElementById('cover').hidden = true;
    status.state = 'record';
    Object.defineProperty(status, 'measure', { value: measure });
    return;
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
