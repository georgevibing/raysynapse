// Checks whether this browser can run the game before anything large downloads. check() never throws. It returns
// { ok, adapter, device, title, steps } for the page to display.

const BROWSERS = 'a current Chrome or Edge on a desktop computer';

function family(agent) {
  if (/iPhone|iPad|iPod/.test(agent)) return 'ios';
  if (/Firefox\//.test(agent)) return 'firefox';
  if (/Edg\//.test(agent)) return 'edge';
  if (/Chrome\//.test(agent)) return /Android/.test(agent) ? 'android' : /Linux/.test(agent) ? 'linux' : 'chrome';
  if (/Safari\//.test(agent)) return 'safari';
  return 'other';
}

// What to do when navigator.gpu is missing, by browser. The first step is the tested route.
// The second names the version in which that browser gained WebGPU.
const OPEN = `Open this page in ${BROWSERS}.`;
const MISSING = {
  ios: [OPEN, 'On this device WebGPU arrives with iOS or iPadOS 26, in every browser.'],
  safari: [OPEN, 'Safari has WebGPU from version 26.'],
  firefox: [OPEN, 'Firefox has WebGPU from version 141 on Windows and from later versions on macOS.'],
  android: [OPEN, 'Chrome on Android has WebGPU from version 121 on Android 12 or newer.'],
  linux: ['Open chrome://flags/#enable-unsafe-webgpu, choose Enabled and restart the browser.', 'Or open this page on Windows or macOS.'],
  chrome: ['Update the browser, then check that Settings > System > Use graphics acceleration is on.'],
  edge: ['Update the browser, then check that Settings > System > Use graphics acceleration is on.'],
  other: [OPEN],
};

const ORDER = ['low', 'medium', 'high'];

// Whether the graphics share the memory of the processor, from adapter.info. Such devices report the limits of a fast
// graphics card.
export const sharesMemory = (info) => /^(apple|intel|qualcomm|arm|img)/i.test(info?.vendor ?? '');

// Where automatic quality starts, from what the browser reports about the device: { preset, highest, reason }. `preset`
// is the first one and `highest` the best one that a measurement may choose. device is { adapter, memory, cores, touch,
// limit }: the adapter from check(), the result of computer(), whether a finger is the main pointer, and the preset from
// startLimit().
export function suggest(device) {
  const info = device.adapter?.info ?? {};
  const start = startTier({ fallback: info.isFallbackAdapter, limits: device.adapter?.limits, cores: device.cores, memory: device.memory });
  let highest = start.tier, reason = start.reason + '.';
  if (start.unknown) { // Guess from the vendor name only when the adapter reports no texture limit.
    const known = /nvidia|geforce|rtx|amd|radeon/i.test(`${info.vendor ?? ''} ${info.description ?? ''}`);
    highest = known ? 'high' : 'medium';
    reason = known ? 'The browser reports NVIDIA or AMD graphics.' : 'The browser does not report the adapter limits.';
  }
  const atMost = (preset, why) => { if (ORDER.indexOf(preset) < ORDER.indexOf(highest)) [highest, reason] = [preset, why]; };
  if (device.touch) atMost('medium', 'The device is a phone or a tablet.');
  if (device.limit) atMost(device.limit, 'An earlier start at a higher quality failed.');
  if (highest === 'high' && sharesMemory(info)) return { preset: 'medium', highest, reason: 'The graphics share the memory of the processor.' };
  return { preset: highest, highest, reason };
}

// The page keeps a note in the storage while a preset starts, for example "high? 20819": the preset, a question mark and
// the day, counted from 1970. The note stays when the page ends in that time. startLimit() is then { preset, failed, day }
// with the preset below and the one that failed. Auto does not go above `preset`. A note without a question mark names that
// preset itself. null without a note, and for a note of 30 days or more, because a page can also end for another reason than
// its quality.
export function startLimit(note, today) {
  const [, preset, open, day] = /^(low|medium|high)(\?)? (\d+)$/.exec(note ?? '') ?? [];
  const age = today - Number(day);
  if (!(age >= 0 && age < 30)) return null;
  return { preset: open ? ORDER[Math.max(0, ORDER.indexOf(preset) - 1)] : preset, failed: open ? preset : '', day: Number(day) };
}

// requiredLimits for large scenes and images: what the adapter has, up to what the renderer accepts. The WebGPU defaults
// are 256 MB for a buffer, 128 MB for a storage buffer binding and 8192 pixels for each side of a texture. A limit does not
// allocate memory.
const LARGEST = { maxBufferSize: Infinity, maxStorageBufferBindingSize: Infinity, maxTextureDimension2D: 16384 };
export function largeLimits(limits) {
  const wanted = {};
  for (const [name, largest] of Object.entries(LARGEST))
    if (limits?.[name] > 0) wanted[name] = Math.min(limits[name], largest);
  return wanted;
}

// env is { gpu, secure, agent }. The page passes navigator.gpu, isSecureContext and navigator.userAgent.
export async function check(env) {
  const stop = (title, ...steps) => ({ ok: false, adapter: null, title, steps });
  if (!env.gpu) {
    // Browsers expose WebGPU only in a secure context: https or localhost.
    if (!env.secure) return stop('This page needs a secure address.', 'Open it with https:// at the start of the address.', 'If this is your site, turn on HTTPS at your web host.');
    return stop('This browser cannot show 3D graphics with WebGPU, which the game needs.', ...MISSING[family(env.agent ?? '')]);
  }
  let adapter = null;
  try {
    adapter = await env.gpu.requestAdapter({ powerPreference: 'high-performance' });
  } catch {
    // Treated as no adapter.
  }
  if (!adapter) {
    try {
      // Headless Linux containers and software WebGPU adapters require forceFallbackAdapter.
      adapter = await env.gpu.requestAdapter({ forceFallbackAdapter: true });
    } catch {
      // Treated as no adapter.
    }
  }
  if (!adapter)
    return stop('The browser has WebGPU, but no graphics adapter is available.', 'Turn on graphics acceleration in the browser settings and restart it.',
      'Update the graphics driver.', 'On a remote desktop or virtual machine, open the page on the computer itself.');
  // Request the compressed texture formats that the adapter supports and the limits for large scenes and images,
  // without requiring either. Without the formats, universal textures are transcoded to RGBA8. Without the
  // limits, the device uses the WebGPU defaults. Timestamp queries give a profiler GPU times.
  const requiredFeatures = ['texture-compression-bc', 'texture-compression-astc', 'texture-compression-etc2', 'timestamp-query', 'texture-formats-tier1']
    .filter((feature) => adapter.features?.has?.(feature));
  let device = null;
  for (const wanted of [{ requiredFeatures, requiredLimits: largeLimits(adapter.limits) }, { requiredFeatures }, {}]) {
    try {
      device = await adapter.requestDevice(wanted);
    } catch {
      // The next attempt asks for less. After the last attempt the device counts as unavailable.
    }
    if (device) break;
  }
  if (!device)
    return stop('The browser has WebGPU, but its graphics device did not start.', 'Close other tabs and programs that use the graphics card, then reload this page.',
      'Update the graphics driver.');
  // A software adapter draws correctly but slowly, so the game still starts.
  return { ok: true, adapter, device, slow: adapter.info?.isFallbackAdapter === true, title: '', steps: [] };
}

const CALM = 6000; // ms on time before the step above is tried.
const PATIENT = 30000; // The same where the GPU time says that the step above does not fit.
const PACED = 15000; // ms before a limit other than the GPU is checked again. Four times as long after each try.
const GROUP = 20; // Frames that are judged together.
const WARM = 1000, SETTLE = 160; // ms of frames that do not count, at the start and after a change.
// Share of the time for a frame that a step may take: the current one or a lower one, and a higher one.
const KEEPS = 0.9, FITS = 0.72;
const HELPS = 0.85; // A step that helps makes the frames shorter than this share.
const PASSAGE = 5000; // ms of late frames that a preset with a single step outlasts.

// Time in ms that a frame of each step may take.
const periods = (rates, display) => (at) => Math.max(1000 / display, 1000 / (rates[at] ?? 60));

// The step to start with, when the graphics card needed ms for a frame of the step at. The options are those of pacer().
export function fittingStep(steps, at, ms, { rates = [], display = 60, top = 0 } = {}) {
  if (!(ms > 0)) return at;
  const period = periods(rates, display);
  const found = steps.findIndex((work, i) => i >= top && ms * work / steps[at] <= period(i) * (i < at ? FITS : KEEPS));
  return found < 0 ? steps.length - 1 : found;
}

// Measures the graphics card behind a cover, before play: { step, ms } from fittingStep(). draw() submits one frame of the
// step at. Takes about 0.4 seconds, and twice as long where a lower step fits. A browser can report the end of the GPU work
// late, so the wait without work is subtracted. Where that wait is longer than a frame at 60, the measurement says nothing:
// the step stays and ms is 0.
export async function measureStep(device, draw, steps, at, options) {
  const wait = async (submit) => {
    submit();
    const sent = performance.now();
    await device.queue.onSubmittedWorkDone();
    return performance.now() - sent;
  };
  const empty = [];
  while (empty.length < 4) empty.push(await wait(() => device.queue.submit([])));
  const late = empty.slice(1).sort((a, b) => a - b)[1]; // The first wait includes the frames before it.
  if (late > 1000 / 60) return { step: at, ms: 0 };
  const time = async () => {
    const times = [], begun = performance.now();
    while (times.length < 28 && performance.now() - begun < 400) times.push(await wait(draw));
    // The first frames still fill memory, and other programs can delay some of them, so the faster ones count.
    const counted = times.slice(Math.min(4, times.length - 1)).sort((a, b) => a - b);
    return Math.max(0.1, counted[counted.length >> 2] - late); // A coarse clock can show no time at all.
  };
  let ms = await time();
  if (fittingStep(steps, at, ms, options) > at) ms = Math.min(ms, await time());
  return { step: fittingStep(steps, at, ms, options), ms };
}

// The steps of Auto as { at, work, rate }, where `at` is the row of the table. An upscaler sets the size of the scene
// itself. While one draws, rows that differ only in that size are one step with the lowest of their rates, and the size
// does not count in the work.
export function autoSteps(table, upscaling = false) {
  const steps = [];
  table.forEach((row, at) => {
    const before = table[at - 1], last = steps.at(-1);
    if (!upscaling || !before) steps.push({ at, work: row.work, rate: row.rate });
    else if (row.preset === before.preset && row.picture === before.picture) last.rate = Math.min(last.rate, row.rate);
    else steps.push({ at, work: last.work * row.work / before.work, rate: row.rate });
  });
  return steps;
}

// Automatic quality: chooses one of `steps` from measured frame times. steps[i] is the relative work of a step, best
// first. rates[i] is the frames a second that it has to reach, 60 by default. The target of a step is one refresh of the
// display (`display`, in Hz), or longer where the display is faster than the rate.
//
// frame() takes the milliseconds since the last frame and, where it is known, the milliseconds from the submission of a
// frame to the end of its GPU work. It returns null or { step, reason, ms }, where ms is the mean of the last frames:
//   slow     frames came late, so the first step below that fits draws
//   room     the frames were on time for a while, so the step above is tried
//   limited  less work did not shorten the frames, so something else sets their pace and the earlier step returns
// A step that fails after `room` is not tried again before resize(), and after each `limited` the frames have to be late
// for four times as long before the next step down. So the quality does not oscillate. The pace that `limited` found is
// forgotten after one minute, then after 4 and 16, because the GPU can be the limit by then. Where the GPU time is known, it
// is kept until that time is too long for the step.
//
// `top` is the highest step allowed, a number or a function of the current step. Where top(step + 1) is greater than step,
// nothing leads back, for example from another preset. Such a step follows only after less work has shortened the frames.
// A preset with a single step has nothing to compare with, so the steps below it are tried first. If they do not help, it
// returns. It takes three times as many late groups or five seconds of them to leave it, because a short heavy scene would
// cost the preset.
// `often` is the share of late frames that is accepted while the GPU is busy. `warm` is the time in ms before frames
// count. Call pause() after frames that do not count: a hidden page, compiling or a restart of the renderer. Pace in
// host/resolution.hpp has the same rules for Windows, and review/pace.txt has frame times for a test of both.
export function pacer({ steps, rates = [], step = 0, display = 60, warm = WARM, top = 0, often = 1 }) {
  const refresh = 1000 / display;
  const period = periods(rates, display);
  const highest = (at) => (typeof top === 'function' ? top(at) : top);
  const mean = () => recent.reduce((sum, ms) => sum + ms, 0) / recent.length;
  let pace = 0; // ms that a frame takes for a reason other than the GPU. 0 while none is known.
  let paced = 0; // ms since `pace` was found.
  let timed = false; // Whether the GPU time was ever known.
  let best = 0, raised = -1, proving = false, trial = null, gaps = 0;
  let doubt = 1; // Factor of the late groups that lead down. It grows with each try that did not help.
  let skip, group, held, misses, recent, waits, calm, frames, late;
  let busy = 0; // Calm times in a row with a few late frames.
  let lasted = 0; // ms of the late groups in a row.
  const target = () => period(step) + refresh / 3; // A longer frame missed a refresh.
  const slow = () => Math.max(target(), pace);
  const gpu = () => [...waits].sort((a, b) => a - b)[waits.length >> 1] ?? 0; // 0 where it is not known.
  const listen = (ignored) => {
    skip = ignored;
    group = [];
    recent = [];
    waits = [];
    held = false;
    misses = lasted = calm = frames = late = busy = 0;
  };
  const go = (to, reason) => {
    const ms = mean();
    step = to;
    proving = reason === 'room';
    listen(SETTLE);
    return { step, reason, ms };
  };
  // A display shows frames only at a refresh, so they may be half a refresh shorter than they look.
  const fitting = () => {
    const ms = (mean() - refresh / 2) / steps[step], returns = (at) => highest(at) <= step;
    let at = step + 1;
    while (at < steps.length - 1 && ms * steps[at] > period(at) * KEEPS && returns(at + 1) === returns(step + 1)) ++at;
    return at;
  };
  // Whether the step misses its target: at once where the middle frame of a group is late, otherwise after two groups in
  // a row, and after three once the step has held. A step that was just raised has to keep up in full.
  const single = () => step < steps.length - 1 && highest(step) === step && highest(step + 1) > step;
  const missed = (ms) => {
    if (skip > 0) return (skip -= ms), false;
    if (group.push(ms) < GROUP) return false;
    const middle = group.sort((a, b) => a - b)[GROUP >> 1], share = group.filter((time) => time > slow()).length / GROUP;
    const sum = group.reduce((all, time) => all + time, 0);
    group = [];
    if (share <= (proving ? 0.05 : 0.2)) return (misses = lasted = 0), (held = true), false;
    lasted += sum;
    return ++misses >= (held ? 3 : middle > slow() ? 1 : 2) * (trial || proving ? 1 : Math.max(doubt, single() && lasted < PASSAGE ? 3 : 1));
  };
  const restore = () => {
    const { from } = trial;
    // Not from the mean: a display shows frames of 24 ms as 16.7 and 33.3 ms in turn.
    pace = [...recent].sort((a, b) => a - b)[Math.floor(recent.length * 0.9)] * 1.3;
    paced = 0;
    doubt = Math.min(64, doubt * 4);
    trial = null;
    return go(from, 'limited');
  };
  const lower = () => {
    if (raised === step) best = step + 1; // Tried and failed.
    raised = -1;
    trial ??= { from: step, ms: mean() };
    const last = step === steps.length - 1, leaves = !last && highest(step + 1) > step && highest(step) < step, less = steps[step] <= steps[trial.from] * 0.45;
    if ((last || leaves || less) && step > trial.from && mean() > trial.ms * HELPS) return restore();
    if (last) return listen(SETTLE), null;
    if (leaves) trial = null;
    return go(fitting(), 'slow');
  };
  listen(warm);
  return {
    frame(ms, wait = 0) {
      // One or two long gaps are a hidden page or a stop. Several in a row are a very slow device.
      gaps = ms > 250 ? gaps + 1 : 0;
      if (gaps && gaps < 3) return listen(SETTLE), null;
      ms = Math.min(ms, 250);
      if (recent.push(ms) > GROUP) recent.shift();
      if (wait > 0) timed = true;
      if (wait > 0 && waits.push(wait) > 60) waits.shift();
      // One GPU time after a pause says little, so it takes a group of them.
      const limits = !timed || (waits.length >= GROUP && gpu() > period(step) * KEEPS);
      if (pace > target() && (paced += ms) > PACED * doubt && limits) return (pace = 0), listen(SETTLE), null;
      if (missed(ms)) return lower();
      calm += ms;
      ++frames;
      if (ms > slow()) ++late;
      if (pace > target() && recent.length === GROUP && recent.every((time) => time < target())) {
        pace = 0; // The other limit is gone.
        return listen(SETTLE), null;
      }
      if (calm < CALM) return null;
      // A step for a lower rate is on time sooner. Without shorter frames the earlier step returns, and so does an earlier
      // preset if some frames are still late.
      if (trial && step > trial.from && mean() > trial.ms * HELPS &&
          (period(step) > period(trial.from) || (highest(step) > trial.from && late > frames * 0.02))) return restore();
      trial = null;
      // The display hides how early a frame is done, and the GPU time shows it. A browser may report that time too long,
      // so a longer calm is enough too.
      const steady = late <= frames * 0.02, middle = gpu();
      // After a try that did not help, a few late frames may change only the size of the scene, and later each time.
      const near = doubt === 1 || (step < steps.length - 1 && highest(step + 1) <= step);
      busy = late > frames * often && middle > period(step) * 0.72 && near ? busy + 1 : 0;
      if (busy >= doubt) return lower();
      if (steady && step > Math.max(best, highest(step)) &&
          ((middle * steps[step - 1]) / steps[step] <= period(step - 1) * 0.96 || calm >= PATIENT)) {
        raised = step - 1;
        return go(raised, 'room');
      }
      if (proving) return (proving = false), listen(0), null;
      if (!steady) calm = frames = late = 0;
      return null;
    },
    pause() {
      listen(SETTLE);
    },
    // The work of the steps changed, for example with the size of the window. Steps that failed may be tried again.
    resize(next) {
      steps = next;
      step = Math.min(step, steps.length - 1);
      best = 0;
      doubt = 1;
      raised = -1;
      proving = false;
      trial = null;
      listen(WARM / 2);
      return step;
    },
    get step() {
      return step;
    },
    get limited() {
      return pace > target();
    },
  };
}

// Refresh rate of the display in Hz, from the times that requestAnimationFrame gives while the page loads. Work of the
// page makes some intervals several refreshes long, so the lower quartile decides. 60 where too few are known.
export function refreshRate(times) {
  const gaps = times.slice(1).map((time, i) => time - times[i]).filter((gap) => gap > 1).sort((a, b) => a - b);
  return gaps.length < 10 ? 60 : Math.round(1000 / gaps[gaps.length >> 2]);
}

// Whether to keep waiting for work in the background. count is the number of unfinished parts. True while it changes,
// and for `patience` ms after the last change.
export function progress(patience = 10000) {
  let left = 0, since = 0;
  return (count, now) => {
    if (count !== left) [left, since] = [count, now];
    return left > 0 && now - since < patience;
  };
}

// Size in pixels of the picture for a box in CSS pixels: the pixels of the display, times `share` of each side. limit is
// the device's maxTextureDimension2D and `most` the number of pixels that fit its memory. A larger picture keeps its shape
// and is scaled by the browser.
export function renderSize({ width, height, ratio = 1, share = 1, limit = 8192, most = Infinity }) {
  const scale = Math.min((ratio > 0 ? ratio : 1) * share, limit / Math.max(1, width, height), Math.sqrt(most / Math.max(1, width * height)));
  const side = (length) => Math.max(16, Math.min(limit, Math.round(length * scale) || 0));
  return { width: side(width), height: side(height) };
}

// Memory and core count as startTier() and suggest() take them. Brave randomises both values to prevent
// fingerprinting, so they count as unknown there.
export const computer = (navigator) => (navigator.brave ? {} : { memory: navigator.deviceMemory, cores: navigator.hardwareConcurrency });

// The best preset that the device's report allows, without reading a graphics card or browser name. limits are those of
// the adapter, because a device reports only what was requested. They say nothing about its speed.
export function startTier({ fallback = false, limits, cores = 0, memory = 0 } = {}) {
  const texture = Number(limits?.maxTextureDimension2D) || 0, buffer = Number(limits?.maxBufferSize) || 0;
  const start = (tier, reason) => ({ tier, reason });
  if (fallback) return start('low', 'software graphics adapter');
  if (cores > 0 && cores <= 2) return start('low', 'two processor cores or fewer');
  if (memory > 0 && memory <= 4) return start('low', '4 GB of memory or less');
  if (!texture) return { ...start('low', 'adapter limits not reported'), unknown: true };
  if (texture < 8192) return start('low', 'limited texture dimensions');
  if (texture >= 16384 && buffer >= 2 ** 30) return start('high', 'adapter reports large texture and buffer limits');
  return start('medium', 'adapter reports baseline limits');
}

const LABELS = { high: 'High', medium: 'Medium', low: 'Low' };
export const labelOf = (tier) => LABELS[tier] ?? LABELS.high;

// Selects the preset. query is ?quality=, stored is the saved choice and auto is suggest().preset. Unknown names
// are ignored, so an outdated link or a damaged save still starts the game.
export function pickQuality({ query, stored, auto, smoke = false }) {
  for (const value of [query, smoke ? null : stored]) {
    const name = value === 'full' ? 'high' : value === 'balanced' ? 'medium' : value;
    if (name === 'auto') break;
    if (Object.hasOwn(LABELS, name ?? '')) return { mode: 'manual', tier: name };
  }
  if (smoke) return { mode: 'fixed', tier: 'high' };
  return { mode: 'auto', tier: Object.hasOwn(LABELS, auto ?? '') ? auto : 'low' };
}

// First row of a preset in the table of quality steps. The table is `steps` in host/resolution.hpp.
export const stepOf = (table, preset) => Math.max(0, table.findIndex((row) => row.preset === preset));

// Label for the player, for example "Automatic: Medium, 1920 × 1080, scene at 67%". scene is the size of the scene in
// the picture in percent of each side.
export function qualityLabel({ mode, tier, width, height, scene = 100 }) {
  const who = mode === 'auto' ? 'Automatic' : mode === 'manual' ? 'Manual' : 'Fixed';
  return `${who}: ${labelOf(tier)}, ${width} × ${height}${scene && scene < 100 ? `, scene at ${scene}%` : ''}`;
}
