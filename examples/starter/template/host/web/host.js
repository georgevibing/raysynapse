// Canvas, keyboard, pointer and frame loop for the browser. Your game is in main.cpp.
import { check, suggest, tuner } from './support.js';

const canvas = document.getElementById('view');
const params = new URLSearchParams(location.search);
// In the order of host::Key in game.hpp.
const KEYS = ['KeyW', 'KeyA', 'KeyS', 'KeyD', 'ArrowUp', 'ArrowLeft', 'ArrowDown', 'ArrowRight', 'KeyQ', 'KeyE',
  'Space', 'Enter', 'ShiftLeft', 'Backquote', 'Digit1', 'Digit2', 'Digit3'];
// Quality, in the order of host::Preset in game.hpp. Each draws at most this many pixels and
// this many for each point of the page. raster.hpp holds what else a preset changes.
const PRESETS = ['low', 'medium', 'high'];
const PIXELS = { low: [1280 * 720, 1], medium: [1920 * 1080, 1.5], high: [2560 * 1440, 2] };
// Read by automated checks. state ends at "done" or "failed".
const status = (window.game = { state: 'loading', frames: 0, error: '', quality: 'high', held: 0, taps: 0, frameMs: 0 });

let runtime, device, limit = 8192;
let held = 0, edges = 0, look = [0, 0], pointer = null;
let stick = null, moved = 0; // A finger on the left half, and the move keys it holds.
let tune = null; // Lowers the quality when the first seconds are slow. Off once the player chooses.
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
  const [most, sharpest] = PIXELS[status.quality];
  const ratio = Math.min(window.devicePixelRatio || 1, sharpest);
  const scale = ratio * Math.min(1, Math.sqrt(most / Math.max(1, box.width * box.height * ratio * ratio)));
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
  // A finger on the left half is a stick for W, A, S and D. Anywhere else it looks around,
  // as the mouse does, and a short tap presses Space.
  const knob = document.getElementById('stick');
  const release = () => {
    held = moved = 0;
    pointer = stick = null;
    knob.hidden = true;
  };
  window.addEventListener('blur', release);
  canvas.addEventListener('pointerdown', (event) => {
    canvas.focus({ preventScroll: true });
    try {
      canvas.setPointerCapture(event.pointerId);
    } catch {
      // The pointer is already gone. Its events still arrive while it is over the canvas.
    }
    const start = { id: event.pointerId, x: event.clientX, y: event.clientY, at: event.timeStamp, far: 0 };
    document.getElementById('hint').hidden = true;
    if (event.pointerType === 'touch' && !stick && event.clientX < window.innerWidth / 2) {
      stick = start;
      Object.assign(knob.style, { left: `${start.x}px`, top: `${start.y}px` });
      knob.firstElementChild.style.transform = '';
      knob.hidden = false;
    } else if (!pointer) pointer = start;
  });
  canvas.addEventListener('pointermove', (event) => {
    if (stick?.id === event.pointerId) {
      const x = event.clientX - stick.x, y = event.clientY - stick.y, length = Math.hypot(x, y);
      // Past a small dead zone each axis holds its key once it carries 40% of the push.
      const on = (part) => length > 14 && part > 0.4 * length;
      moved = (on(-y) ? 1 << KEYS.indexOf('KeyW') : 0) | (on(y) ? 1 << KEYS.indexOf('KeyS') : 0) |
        (on(-x) ? 1 << KEYS.indexOf('KeyA') : 0) | (on(x) ? 1 << KEYS.indexOf('KeyD') : 0);
      const reach = Math.min(1, 40 / Math.max(length, 1));
      knob.firstElementChild.style.transform = `translate(${x * reach}px, ${y * reach}px)`;
      return;
    }
    if (pointer?.id !== event.pointerId) return;
    look[0] += (event.clientX - pointer.x) * 0.004;
    look[1] += (pointer.y - event.clientY) * 0.004;
    pointer.far += Math.abs(event.clientX - pointer.x) + Math.abs(event.clientY - pointer.y);
    Object.assign(pointer, { x: event.clientX, y: event.clientY });
  });
  for (const type of ['pointerup', 'pointercancel'])
    canvas.addEventListener(type, (event) => {
      if (stick?.id === event.pointerId) {
        stick = null;
        moved = 0;
        knob.hidden = true;
      } else if (pointer?.id === event.pointerId) {
        if (type === 'pointerup' && event.pointerType === 'touch' && pointer.far < 10 && event.timeStamp - pointer.at < 300)
          edges |= 1 << KEYS.indexOf('Space'), ++status.taps;
        pointer = null;
      }
    });
}

// The page starts with the quality the address names, then the one this player chose before,
// then a guess from what the browser reports, lowered to what an earlier visit measured.
// Only the guess is measured and lowered again. The box at the top right changes it.
function startingQuality(adapter) {
  const named = params.get('quality');
  let saved = null, slow = null;
  try {
    saved = localStorage.getItem('quality');
    slow = localStorage.getItem('quality.slow');
  } catch {
    // Storage is off. The guess is used each time.
  }
  let guess = suggest({ adapter, agent: navigator.userAgent, memory: navigator.deviceMemory,
    touch: window.matchMedia('(pointer: coarse)').matches && !window.matchMedia('(any-pointer: fine)').matches });
  if (PRESETS.includes(named)) return { preset: named, reason: 'The address names this quality.' };
  if (PRESETS.includes(saved)) return { preset: saved, reason: 'You chose this quality before.' };
  if (PRESETS.includes(slow) && PRESETS.indexOf(slow) < PRESETS.indexOf(guess.preset))
    guess = { preset: slow, reason: 'Frames were slow at a higher quality on an earlier visit.' };
  tune = tuner(guess.preset);
  return guess;
}
function say(text) {
  const line = document.getElementById('hint');
  line.textContent = text;
  line.hidden = false;
  setTimeout(() => { if (line.textContent === text) line.hidden = true; }, 8000);
}
// Give the game another quality. The renderer starts again, which can take a moment.
function setQuality(preset, reason) {
  const box = document.getElementById('quality');
  status.quality = box.querySelector('select').value = preset;
  box.title = document.getElementById('why').textContent = reason;
  fit();
  if (!runtime._chooseQuality(PRESETS.indexOf(preset))) fail(failure());
  last = 0;
}
function offerQuality(reason) {
  const box = document.getElementById('quality'), select = box.querySelector('select');
  select.value = status.quality;
  box.title = document.getElementById('why').textContent = reason;
  box.hidden = false;
  select.addEventListener('change', () => {
    tune?.stop(); // The player decides from here on.
    setQuality(select.value, 'You chose this quality.');
    try {
      localStorage.setItem('quality', status.quality);
    } catch {
      // Storage is off. The choice lasts until the page closes.
    }
    canvas.focus({ preventScroll: true });
  });
}

let last = 0, recent = [];
function frame(now) {
  if (status.state !== 'playing') return;
  if (preparing(now)) return (last = 0), void requestAnimationFrame(frame); // The last picture stays.
  const seconds = last ? Math.min(0.1, Math.max(0, (now - last) / 1000)) : 0;
  // Slow first seconds lower the quality once or twice, and the page says so. It never rises by itself.
  const lower = last && !document.hidden ? tune?.frame(now - last) : null;
  // game.frameMs is the middle frame time of the last 120 frames, for reports from other devices.
  if (last && recent.push(now - last) === 120) status.frameMs = Math.round(recent.sort((a, b) => a - b)[60] * 10) / 10, recent = [];
  if (lower) {
    setQuality(lower.preset, `Lowered because frames took ${Math.round(lower.median)} ms.`);
    try {
      localStorage.setItem('quality.slow', lower.preset);
    } catch {
      // Measured again on the next visit.
    }
    say(`Quality lowered to ${lower.preset}, because frames took ${Math.round(lower.median)} ms. Change it at the top right.`);
    if (status.state !== 'playing') return;
    now = 0;
  }
  last = now;
  fit();
  status.held = held | moved;
  if (!runtime._stepGame(seconds, canvas.width, canvas.height, status.held, edges, look[0], look[1])) return fail(failure());
  edges = 0;
  look = [0, 0];
  if (++status.frames !== WARM) return void requestAnimationFrame(frame);
  last = 0;
  device.queue.onSubmittedWorkDone().then(() => {
    document.getElementById('cover').hidden = true;
    requestAnimationFrame(frame);
  });
}
// ?smoke=N draws N scripted frames, then stops.
async function smoke(total) {
  for (; status.frames < total; ++status.frames) {
    if (status.state === 'failed') return;
    await prepared();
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
  const start = startingQuality(support.adapter);
  status.quality = start.preset;
  status.adapter = { vendor: support.adapter.info?.vendor ?? '', architecture: support.adapter.info?.architecture ?? '',
    description: support.adapter.info?.description ?? '' };
  device = support.device;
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
  if (!runtime._startGame(canvas.width, canvas.height, PRESETS.indexOf(status.quality))) throw Error(failure());
  await prepared();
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
  offerQuality(start.reason);
  document.getElementById('hint').hidden = !window.matchMedia('(pointer: coarse)').matches;
  listen();
  canvas.focus({ preventScroll: true });
  requestAnimationFrame(frame);
}
boot().catch((error) => fail(error.message || String(error)));
