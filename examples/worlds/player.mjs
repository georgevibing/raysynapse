// SPDX-License-Identifier: MIT
// The page side of the worlds player. The page gives a canvas and calls draw() once a frame.
// The program, its shaders and its content are one folder for each world, loaded here and only here.
//   const scene = await createWorld(canvas, 'choir', failed, signal, {...addressOptions(), progress});
//   progress(share, stage)   from 0 to 1 while the scene arrives ('load') and again while its shaders compile ('prepare')
//   scene.camera(t, aspect)  the guided route at t seconds: {eye, target, fov, speed}
//   scene.draw(t, pose)      one frame. Without a pose the camera follows the route
//   scene.close()            stops and gives the device back
//   scene.state()            what is drawn and how, for tools
import { pacer } from './pace.mjs';
import { startTier, tuner } from './support.js';
import { unpack } from './unpack.mjs';

export const worlds = ['choir', 'heliopause', 'meridian', 'flats'];
const TIERS = ['low', 'medium', 'high'];
const COST = [.3, .55, 1]; // About what a pixel costs in each tier.
const SMALLEST = 640 * 360;
const OFTEN = .04; // The share of late frames that a film may have for a few seconds.
const KEEPS = 15, FITS = 12; // Milliseconds of the graphics card that keep a step, and that allow another one.
// The second of each film that costs the most. The first seconds of 'flats film' cost more, but at the size that suits its lamps they hold too.
const DEAREST = { choir: 12, heliopause: 12.5, meridian: 10.8, flats: 6, 'flats film': 11 };
const settled = new Map(); // The step at which each world and variant ran last. Gone when the page is closed.

// Every step the automatic quality may take from this tier down. Fewer pixels first, then a simpler picture.
export function stepsFrom(tier, full) {
  const steps = [];
  for (let level = tier; level >= 0; --level)
    for (const share of level === tier ? [1, .75, .56] : level ? [.8, .6] : [.75, .5, .36]) {
      const kept = Math.min(1, Math.max(SMALLEST / full, share));
      const cost = kept * COST[level] * full;
      if (!steps.length || cost < steps.at(-1).cost * .95) steps.push({ tier: level, share: kept, cost });
    }
  return steps;
}

// The step to start with, when the graphics card needed ms for a frame of the step at.
export function fittingStep(steps, at, ms) {
  if (!(ms > 0)) return at;
  const found = steps.findIndex((step, i) => ms * step.cost / steps[at].cost <= (i === at ? KEEPS : FITS));
  return found < 0 ? steps.length - 1 : found;
}

// The highest step that the film may go back up to from the step at. limit is the cost that the measurement allows.
// Leaving the simple level stops the picture for up to 0.6 seconds, so only the next start does that.
export function highestStep(steps, at, limit) {
  const fits = steps.findIndex(step => step.cost <= limit * 1.001);
  return Math.max(fits < 0 ? steps.length - 1 : fits, steps[at].tier ? 0 : steps.findIndex(step => !step.tier));
}

// The step of an earlier visit. In a window of another size, the first one that costs no more.
export function sameStep(steps, known) {
  const same = steps.findIndex(step => step.tier === known.tier && step.share === known.share);
  const found = same < 0 ? steps.findIndex(step => step.cost <= known.cost * 1.01) : same;
  return found < 0 ? steps.length - 1 : found;
}

// Options of the address, for tests and tools: ?quality=low|medium|high, ?scale=0.5, ?variant=NAME.
export function addressOptions(search = globalThis.location?.search ?? '') {
  const query = new URLSearchParams(search), scale = Number(query.get('scale') ?? NaN);
  const quality = TIERS.indexOf(query.get('quality'));
  return { quality: quality < 0 ? undefined : quality, scale: scale >= .25 && scale <= 1 ? scale : undefined, variant: query.get('variant') ?? '' };
}

async function openDevice(signal) {
  const adapter = await navigator.gpu?.requestAdapter({ powerPreference: 'high-performance' });
  if (!adapter) throw new Error('WebGPU is unavailable. Try a current desktop browser with hardware acceleration.');
  signal?.throwIfAborted();
  const wanted = ['texture-compression-bc', 'texture-compression-astc', 'texture-compression-etc2'].filter(name => adapter.features.has(name));
  const device = await adapter.requestDevice({ label: 'RaySynapse', requiredFeatures: wanted });
  return { adapter, device };
}

// The scene is one large file. Report how much of it has arrived.
export async function receive(response, progress) {
  if (!response.ok) throw new Error('Could not load the scene. Check your connection.');
  const size = Number(response.headers.get('content-length')), encoded = response.headers.has('content-encoding');
  if (!progress || !size) return response.arrayBuffer();
  const parts = [], reader = response.body.getReader();
  let at = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    parts.push(value);
    at += value.length;
    // A server that packs the file once more states that smaller size. The scene is packed already, so the two are close.
    progress(Math.min(.99, at / size), 'load');
  }
  if (!encoded && at !== size) throw new Error('Could not load the whole scene. Check your connection.');
  progress(1, 'load');
  return new Blob(parts).arrayBuffer();
}

// How far the shaders are. Small ones are done first and the few large ones take most of the time.
export const prepared = (left, all) => all ? 1 - Math.sqrt(Math.min(1, left / all)) : 1;

export async function createWorld(canvas, id, onFailure = console.error, signal, options = addressOptions()) {
  if (!worlds.includes(id)) throw new Error('Unknown world');
  const { adapter, device } = await openDevice(signal);
  let runtime = null, closed = false, looping = 0, remember = () => {};
  function close() {
    if (closed) return;
    closed = true;
    remember();
    cancelAnimationFrame(looping);
    try { runtime?._stopWorld(); } catch { /* The runtime may already have stopped. */ }
    runtime = null;
    device.destroy();
  }
  const fail = error => { if (!closed) { close(); onFailure(error); } };
  device.lost.then(lost => { if (lost.reason !== 'destroyed') fail(new Error('The graphics device was lost. ' + lost.message)); });
  device.addEventListener('uncapturederror', event => fail(new Error(event.error?.message ?? 'The graphics device rejected a command')));
  signal?.addEventListener('abort', close, { once: true });

  const text = address => address ? runtime.UTF8ToString(address) : '';
  const check = code => { if (code < 0) throw new Error(text(runtime._failureWorld()) || 'The scene failed'); };
  try {
    const folder = new URL(id + '/', import.meta.url);
    const [{ default: start }, data] = await Promise.all([
      import(new URL('world.js', folder)),
      fetch(new URL('world.data', folder), { signal }).then(response => receive(response, options.progress)).then(unpack),
    ]);
    signal?.throwIfAborted();
    // The program finds its canvas by id. Leave the id that the page gave it.
    if (!canvas.id) canvas.id = 'world-canvas';
    runtime = await start({
      canvas, preinitializedWebGPUDevice: device, printErr: line => line && console.error(line),
      getPreloadedPackage: () => data,
    });
    signal?.throwIfAborted();

    // The first guess for this device. Measured frames then move it.
    const { vendor = '', isFallbackAdapter = false } = adapter.info ?? {};
    const guess = TIERS.indexOf(startTier({ fallback: isFallbackAdapter, limits: adapter.limits, cores: navigator.hardwareConcurrency,
      memory: navigator.deviceMemory, touch: matchMedia('(pointer:coarse)').matches }).tier);
    const shared = /^(apple|intel|qualcomm|arm|img)/i.test(vendor); // These share memory with the processor.
    const fixed = options.quality !== undefined || options.scale !== undefined;
    let tier = options.quality ?? (shared ? Math.min(guess, 1) : guess), scale = options.scale ?? 1;
    let page = { width: canvas.width, height: canvas.height }, own = null, steps = [], pace = null, reason = fixed ? 'set in the address' : 'first guess for this device';
    const measure = () => page.width * page.height;
    const played = options.variant ? `${id} ${options.variant}` : id, known = settled.get(played);
    // A film has cheap moments right after dear ones. The measurement knows the dearest, so nothing goes above it.
    let limit = known?.limit ?? Infinity, needed = known?.needed ?? 0;
    const begin = step => { pace = pacer({ tuner, steps: steps.map(step => step.cost), step, often: OFTEN, top: at => highestStep(steps, at, limit) }); };
    if (!fixed) {
      steps = stepsFrom(tier, measure());
      // Most of these devices need the simple level. A faster one leaves it before the film starts.
      begin(known ? sameStep(steps, known) : shared ? steps.findIndex(step => !step.tier) : 0);
      if (known) reason = 'the last visit ran at this level';
    }
    // The page sets the size it wants. A slower device draws fewer pixels over the same place.
    function fit() {
      if (!own || canvas.width !== own.width || canvas.height !== own.height) {
        const before = measure();
        page = { width: canvas.width, height: canvas.height };
        if (pace && Math.abs(measure() - before) > before * .02) {
          const top = steps[0].tier;
          steps = stepsFrom(top, measure());
          pace.resize(steps.map(step => step.cost));
        }
      }
      if (pace) ({ tier, share: scale } = { ...steps[pace.step] });
      const side = Math.sqrt(scale);
      own = { width: Math.max(16, Math.round(page.width * side)), height: Math.max(16, Math.round(page.height * side)) };
      if (canvas.width !== own.width || canvas.height !== own.height) Object.assign(canvas, own);
    }
    fit();
    const name = runtime.stringToNewUTF8(id), place = runtime.stringToNewUTF8('#' + CSS.escape(canvas.id));
    const variant = options.variant ? runtime.stringToNewUTF8(options.variant) : 0;
    const numbers = runtime._numbersWorld();
    check(runtime._startWorld(name, place, canvas.width, canvas.height, tier));
    // The browser compiles the programs side by side while the page keeps running. A frame that is drawn
    // earlier compiles what it needs again, one after another, and the whole page stands still.
    const alive = () => {
      signal?.throwIfAborted();
      if (closed) throw new Error('The graphics device was lost');
    };
    async function compiled(from, to) {
      for (let all = 0, left; (left = runtime._preparingWorld());) {
        all = Math.max(all, left);
        options.progress?.(from + (to - from) * prepared(left, all), 'prepare');
        await new Promise(resolve => setTimeout(resolve, 16));
        alive();
      }
    }
    const guessed = pace && !known;
    await compiled(0, guessed ? .9 : 1);

    let drawnTier = tier, last = null, called = 0, again = 0, waiting = false, wait = 0, frames = 0;
    function change() {
      if (tier === drawnTier) return;
      check(runtime._selectWorld(drawnTier = tier));
      // The program has set the canvas to its size at the start. Undo that, or it reads as a new window.
      if (canvas.width !== own.width || canvas.height !== own.height) Object.assign(canvas, own);
    }
    function render(t, seconds, pose) {
      fit();
      change();
      if (pose) runtime.HEAPF64.set([...pose.eye, ...pose.target, pose.fov], numbers >> 3);
      check(runtime._drawWorld(t, seconds, canvas.width, canvas.height, pose ? numbers : 0, pose ? 0 : variant));
      ++frames;
      if (!pace || waiting) return;
      waiting = true;
      const sent = performance.now();
      device.queue.onSubmittedWorkDone().then(() => { wait = performance.now() - sent; waiting = false; }, () => {});
    }
    // How long the graphics card needs for the dearest moment. The first frames still fill its memory, and
    // another program can hold up some of the others, so the faster ones count.
    async function measured() {
      const times = [], begun = performance.now();
      for (let i = 0; i < 28 && (times.length < 4 || performance.now() - begun < 400); ++i) {
        render(DEAREST[played] ?? DEAREST[id], 0);
        const sent = performance.now();
        await device.queue.onSubmittedWorkDone();
        alive();
        if (i > 3) times.push(performance.now() - sent);
      }
      return times.sort((a, b) => a - b)[times.length >> 2];
    }
    if (guessed) {
      const shown = canvas.style.visibility;
      canvas.style.visibility = 'hidden'; // Nobody should see that moment yet.
      try {
        let ms = await measured();
        // Look twice before giving up quality.
        if (fittingStep(steps, pace.step, ms) > pace.step) ms = Math.min(ms, await measured());
        const step = fittingStep(steps, pace.step, ms);
        if (ms > 0) limit = Math.max(steps[step].cost, steps[pace.step].cost * FITS / ms);
        needed = ms;
        reason = 'measured before the start';
        if (step !== pace.step) {
          begin(step);
          fit();
          change();
          await compiled(.9, 1);
        }
        render(0, 0);
        frames = 0;
      } finally {
        canvas.style.visibility = shown;
      }
    }
    // After the page stops drawing, a few more frames of the same moment gather the fine detail.
    function settle() {
      looping = 0;
      if (closed || !again) return;
      if (performance.now() - called > 40) {
        --again;
        try { render(last.t, 0, last.pose); } catch (error) { return fail(error); }
      }
      looping = requestAnimationFrame(settle);
    }
    remember = () => { if (pace && frames > 300) settled.set(played, { ...steps[pace.step], limit, needed }); };
    return {
      camera(t, aspect = 16 / 9) {
        check(runtime._cameraWorld(t, aspect, variant, numbers));
        const v = [...runtime.HEAPF64.subarray(numbers >> 3, (numbers >> 3) + 8)];
        return { eye: v.slice(0, 3), target: v.slice(3, 6), fov: v[6], speed: v[7] };
      },
      draw(t, pose) {
        if (closed) return;
        const now = performance.now(), interval = now - called;
        let step = last ? t - last.t : 0;
        if (step < -9) step += 18;
        const moving = step > 0 && step < .1;
        render(t, moving ? step : 0, pose);
        if (pace && last && interval < 1000) {
          const change = moving ? pace.frame(interval, wait) : null;
          if (change) reason = { slow: 'frames came late', room: 'the graphics card has room', limited: 'fewer pixels did not help' }[change.reason];
        } else pace?.pause();
        wait = 0;
        last = { t, pose: pose && { eye: [...pose.eye], target: [...pose.target], fov: pose.fov } };
        called = now;
        again = 48;
        looping ||= requestAnimationFrame(settle);
      },
      state() {
        return { ...JSON.parse(text(runtime._statusWorld())), auto: !!pace, step: pace?.step ?? 0, steps: steps.length || 1,
          scale: +Math.sqrt(scale).toFixed(3), measured: +needed.toFixed(1), reason, drawn: frames, settling: again };
      },
      device,
      close,
    };
  } catch (error) {
    close();
    throw error;
  }
}
