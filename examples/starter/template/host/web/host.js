// Canvas, quality and frame loop for the browser. The game is in main.cpp and reads keys, mouse, gamepads and
// touch itself. See ../input.hpp.
import { autoSteps, check, computer, labelOf, measureStep, pacer, pickQuality, progress, qualityLabel, refreshRate, renderSize, startLimit, stepOf, suggest } from './support.js';

const canvas = document.getElementById('view');
const params = new URLSearchParams(location.search);
const total = Number(params.get('smoke')), record = params.has('record'), scripted = record || params.get('script') === '1';
const live = !(total > 0 || scripted); // A player plays.
// What the page stores: the choice of the player, and the note about a start. See startLimit().
const SAVED = 'quality:' + location.pathname, NOTE = 'quality.start:' + location.pathname;
let quality, auto;
let table = []; // The quality steps of the game, best first. See host/resolution.hpp.
let steps = [], upscaling = false; // Those that Auto uses, and whether an upscaler draws. See autoSteps().
// Read by automated checks. state ends at "done" or "failed".
const status = (window.game = { state: 'loading', frames: 0, error: '', quality: 'high', frameMs: 0 });
// Input of the last frame.
Object.defineProperty(status, 'input', { get: () => (runtime?._inputGame ? JSON.parse(runtime.UTF8ToString(runtime._inputGame())) : {}) });

let runtime, device, limit = 8192, most = Infinity; // Longest side and most pixels of the picture.
let pace = null; // Automatic quality. Null behind the cover, once the player chooses a preset, and in scripted runs.
let snapshotWaiters = []; // Pending live window.game.snapshot() calls observed on the next frame.
// Number of completed frames before the cover is removed, at the start and after a change behind the cover.
const WARM = 3;
let covered = true, warm = WARM;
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

// What to do after an error of the graphics device. The next visit starts lower if the error came during the start.
const AGAIN = ['Reload the page.', 'If it happens again, choose a lower quality at the top right or add ?quality=low to the address.',
  'Close other tabs and programs that use the graphics card.'];
// graphics says that the error came from the graphics device. The note about the start then stays.
function fail(text, steps = [], graphics = false) {
  if (status.state === 'failed') return;
  if (!graphics) started();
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
  const { mode, tier, step } = quality;
  const reason = quality.reason ?? (mode === 'manual' ? 'Chosen by the player or address.' :
    mode === 'fixed' ? 'Fixed for the scripted run.' : auto.reason);
  status.quality = tier;
  const scene = upscaling ? null : table[step].scene; // The upscaler has a size of its own.
  status.resolution = { mode, tier, step, width: canvas.width, height: canvas.height, scene, auto: auto.preset, reason };
  const box = document.getElementById('quality');
  if (!box) return;
  const list = document.getElementById('tier');
  if (list.options.length) {
    list.options[0].textContent = `Auto (${labelOf(mode === 'auto' ? tier : auto.preset)})`;
    list.value = mode === 'manual' ? tier : 'auto';
  }
  box.title = document.getElementById('why').textContent = qualityLabel(status.resolution) + '. ' + reason;
  document.getElementById('size').textContent = `${canvas.width} × ${canvas.height}${scene && scene < 100 ? ` · ${scene}%` : ''}`;
}

let shown = 0; // Pixels of the whole display area.
function fit() {
  const { width, height } = canvas.getBoundingClientRect(), box = { width, height, ratio: window.devicePixelRatio || 1, limit };
  const full = renderSize(box), pixels = full.width * full.height;
  if (Math.abs(pixels - shown) > shown * 0.02) {
    shown = pixels;
    pace?.resize(works());
  }
  const size = renderSize({ ...box, share: table[quality.step].picture, most });
  if (canvas.width === size.width && canvas.height === size.height) return;
  Object.assign(canvas, size);
  report();
}

// Storage can be unavailable in private browsing. Both entries are stored per game.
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

// A note is in the storage from the start of a preset until five seconds of play, or until the player leaves. It stays
// where the page ended by itself, and the next visit then starts at a lower preset. A hidden page has no note, because it
// can wait for hours while another page of the game reads it.
const today = Math.floor(Date.now() / 864e5); // The day of this visit, counted from 1970.
let starting = '', played = 0; // The preset until then, and its milliseconds of play.
let ceiling = null; // The result of startLimit(). Stored with the day of the failed start until the player chooses a quality.
let dropped = ''; // The saved choice of the player, if the last start at it failed.
const writeNote = () => stored(NOTE, starting && !document.hidden ? `${starting}? ${today}` : ceiling ? `${ceiling.preset} ${ceiling.day}` : '');
function starts(tier) {
  starting = tier;
  played = 0;
  writeNote();
}
function started() {
  if (!starting) return;
  starting = '';
  writeNote();
}

function apply(next) {
  const changed = next.step !== quality.step;
  quality = next;
  if (changed && !runtime._chooseQuality(next.step)) return fail(failure());
  follow();
  report(); // The next frame calls fit(). A canvas that gets another size is empty until something draws.
  last = 0;
  recent = [];
}
// The preset that the game draws. It can refuse the one above or choose one itself, and that one is then fixed.
function follow() {
  if (upscaling !== !!runtime._upscales()) {
    steps = autoSteps(table, (upscaling = !upscaling));
    if (pace) automatic();
    report();
  }
  const tier = runtime.UTF8ToString(runtime._activePreset());
  if (tier === quality.tier) return;
  quality = { mode: 'manual', tier, step: stepOf(table, tier), reason: 'Chosen by the game.' };
  pace = null;
  if (!runtime._chooseQuality(quality.step)) return fail(failure());
  report();
}

// Starts the game at the step in `quality`.
async function start() {
  if (status.state === 'failed') return; // The graphics device was lost during the download.
  if (live) starts(quality.tier);
  fit();
  report();
  if (!runtime._startGame(canvas.width, canvas.height, quality.step, params.get('textures') === 'uncompressed' ? 1 : 0, live ? 0 : 1)) return fail(failure());
  // Without a smaller scene the picture gets smaller instead.
  if (!runtime._scalesScene()) table = table.map((row) => ({ ...row, picture: row.picture * row.scene / 100, scene: 100 }));
  steps = autoSteps(table, upscaling);
  fit();
  await prepared();
}

const pacing = () => ({ rates: steps.map((step) => step.rate), display: refreshRate(ticks) });
const works = () => steps.map((step) => step.work);
const placeOf = (row) => steps.findLastIndex(({ at }) => at <= row); // The place of a row of the table in `steps`.
// Auto measures the graphics card behind the cover and goes to the step that fits. A better one than the first guess is
// measured too.
let measures = 0;
async function chooseStep() {
  const before = quality, from = placeOf(before.step), top = measures++ ? from : placeOf(stepOf(table, auto.highest));
  const draw = () => { if (!runtime._stepGame(0, canvas.width, canvas.height)) throw Error(failure()); };
  const { step: to, ms } = await measureStep(device, draw, works(), from, { ...pacing(), top });
  if (status.state !== 'playing') return;
  if (to >= from) measures = 2;
  if (to !== from && quality === before) {
    const step = steps[to].at, tier = table[step].preset, reason = `A frame took ${Math.round(ms * 10) / 10} ms on the graphics card at ${labelOf(before.tier)}.`;
    auto = { ...auto, preset: tier, reason };
    if (starting) starts(tier);
    apply({ mode: 'auto', tier, step });
    if (status.state !== 'playing') return;
    warm = status.frames + WARM;
  }
  requestAnimationFrame(frame);
}
// During play only the size of the scene goes up again. Another preset would change what the player sees, and some games
// stop for it.
function automatic() {
  const top = (at) => placeOf(stepOf(table, table[steps[at].at].preset));
  pace = pacer({ ...pacing(), steps: works(), step: placeOf(quality.step), top, often: 0.05 });
}

function menu() {
  const list = document.getElementById('tier');
  list.replaceChildren(new Option('Auto', 'auto'), ...['high', 'medium', 'low'].map((tier) => new Option(labelOf(tier), tier)));
  list.addEventListener('change', () => {
    const next = pickQuality({ query: list.value, auto: auto.preset });
    next.step = stepOf(table, next.tier);
    document.getElementById('hint').hidden = true;
    pace = null;
    ceiling = null;
    starts(next.tier);
    apply(next);
    if (status.state !== 'playing') return;
    stored(SAVED, quality.mode === 'manual' ? quality.tier : '');
    if (quality.mode === 'auto') automatic();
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
  // Exclude the time in the background from the game clock and from the automatic quality.
  const leave = () => { last = 0; pace?.pause(); };
  for (const type of ['blur', 'pagehide']) window.addEventListener(type, leave);
  document.addEventListener('visibilitychange', leave);
  if (document.getElementById('quality')) menu();
}

function say(text) {
  const line = document.getElementById('hint');
  line.textContent = text;
  line.hidden = false;
  setTimeout(() => { if (line.textContent === text) line.hidden = true; }, 8000);
}
// Refresh rate of the display: the times of the last callbacks while the page loads. See refreshRate().
const ticks = [];
function tick(now) {
  if (status.state !== 'loading') return;
  if (ticks.push(now) > 240) ticks.shift();
  requestAnimationFrame(tick);
}
// Milliseconds from the submission of the last measured frame to the end of its GPU work.
let gpu = 0, measuring = false;
function timeGpu() {
  if (!pace || measuring) return;
  measuring = true;
  const sent = performance.now();
  device.queue.onSubmittedWorkDone().then(() => { gpu = performance.now() - sent; measuring = false; }, () => {});
}
const WHY = {
  slow: (ms) => `frames took ${Math.round(ms * 10) / 10} ms`,
  room: () => 'the graphics card has time to spare',
  limited: () => 'a lower quality did not shorten the frames',
};
let last = 0, recent = [];
function frame(now) {
  if (status.state !== 'playing') return;
  if (preparing(now)) { // The canvas keeps the last frame.
    last = 0;
    pace?.pause();
    return void requestAnimationFrame(frame);
  }
  const seconds = last ? Math.min(0.1, Math.max(0, (now - last) / 1000)) : 0;
  const change = last && !document.hidden ? pace?.frame(now - last, gpu) : null;
  gpu = 0;
  // game.frameMs is the median frame time of the last 120 frames, for reports from other devices.
  if (last && recent.push(now - last) === 120) status.frameMs = Math.round(recent.sort((a, b) => a - b)[60] * 10) / 10, recent = [];
  if (starting && last && (played += Math.min(250, now - last)) > 5000) started();
  if (change) {
    const { reason, ms } = change, { at: step } = steps[change.step], before = quality.tier, tier = table[step].preset, why = WHY[reason](ms);
    apply({ mode: 'auto', tier, step, reason: `${reason === 'slow' ? 'Lowered' : 'Raised'} because ${why}.` });
    if (status.state !== 'playing') return;
    requestAnimationFrame(frame);
    // A change of the scene size alone appears only in the quality box.
    if (quality.tier !== before) say(`Quality ${reason === 'slow' ? 'lowered' : 'raised'} to ${tier}, because ${why}. Change it at the top right.`);
    return;
  }
  last = now;
  fit();
  const captureState = snapshotWaiters.length > 0 && runtime._observeGameState;
  if (captureState) runtime._observeGameState(1);
  const ok = runtime._stepGame(seconds, canvas.width, canvas.height);
  if (captureState) runtime._observeGameState(0);
  if (!ok) return fail(failure());
  follow();
  timeGpu();
  reportUpscale(now);
  if (captureState) {
    const snap = JSON.parse(runtime.UTF8ToString(runtime._stateGame()));
    for (const waiter of snapshotWaiters.splice(0)) waiter.resolve(snap);
  }
  if (++status.frames < warm || !covered) return void requestAnimationFrame(frame);
  last = 0; // The game clock does not advance behind the cover, and the wait does not count as a slow frame.
  if (cloudsComing(now)) return void requestAnimationFrame(frame);
  if (quality.mode === 'auto' && measures < 2) return void chooseStep().catch((error) => fail(error.message));
  covered = false;
  device.queue.onSubmittedWorkDone().then(() => {
    if (status.state !== 'playing') return;
    document.getElementById('cover').hidden = true;
    if (quality.mode === 'auto') automatic();
    if (dropped) say(`The last start at ${labelOf(dropped)} failed, so that choice is no longer saved. Change the quality at the top right.`);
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
  if (live) {
    stored('quality.slow:' + location.pathname, ''); // Stored by 0.1.0-alpha.14 and earlier.
    const saved = pickQuality({ stored: stored(SAVED) });
    ceiling = startLimit(stored(NOTE), today);
    if (saved.mode === 'manual' && ceiling?.failed === saved.tier) { // The page does not choose that preset again by itself.
      dropped = saved.tier;
      stored(SAVED, '');
    }
    const leaves = () => { if (status.state !== 'failed') started(); };
    window.addEventListener('pagehide', leaves);
    document.addEventListener('visibilitychange', () => { if (starting && status.state !== 'failed') writeNote(); });
  }
  auto = suggest({ adapter: support.adapter, touch: matchMedia('(pointer: coarse)').matches, limit: ceiling?.preset, ...computer(navigator) });
  quality = pickQuality({ query: params.get('quality'), stored: stored(SAVED), auto: auto.preset, smoke: !live });
  requestAnimationFrame(tick);
  status.adapter = { vendor: support.adapter.info?.vendor ?? '', architecture: support.adapter.info?.architecture ?? '',
    description: support.adapter.info?.description ?? '' };
  device = support.device;
  device.lost.then(async (info) => {
    const reason = info?.reason || 'unknown';
    const message = info?.message || '';
    await null; // Let the device-lost handler of the renderer run first.
    const report = runtime?._lostGame ? JSON.parse(runtime.UTF8ToString(runtime._lostGame())) : null;
    status.deviceLost = { reason, message, report };
    fail(`The graphics device was lost (reason: ${reason}). Reload the page.${message ? ' ' + message : ''}`, AGAIN.slice(1), true);
  });
  device.addEventListener('uncapturederror', (event) => fail('Graphics error. ' + event.error.message, AGAIN, true));
  limit = Math.min(limit, device.limits.maxTextureDimension2D);
  const bar = document.getElementById('bar');
  // The models and fonts are most of the download. The program streams in parallel.
  const [{ default: create }, data] = await Promise.all([import('./game.js'), download('game.data', (part) => { bar.value = part; })]);
  bar.removeAttribute('value'); // Initialising: indeterminate progress.
  runtime = await create({ canvas, preinitializedWebGPUDevice: device, getPreloadedPackage: () => data,
    printErr: (line) => line && console.error(line) });
  table = JSON.parse(runtime.UTF8ToString(runtime._qualitySteps()));
  most = runtime._pictureLimit();
  quality.step = stepOf(table, quality.tier);
  if (runtime.FS) {
    const loc = params.get('locale') || 'en-US';
    try { runtime.FS.writeFile('/locale.txt', loc); } catch {}
  }
  await start();
  if (status.state === 'failed') return;
  // ./dev --web injects a script that replaces saved files in the running game through this property.
  Object.defineProperty(status, 'runtime', { value: runtime });
  // For the browser console and for scripts: game.console('help'), game.log(), game.profile(). Each returns null
  // until the game starts its raysynapse::render::Console, Log or Profiler. game.profile('csv') has one row per frame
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
