// Check an ordered skin-probe capture directory: cpu-<i>.png and gpu-<i>.png.
// Usage: node check.mjs <directory> [--motion]
// --motion checks velocity captures from the probe's motion mode instead of colour.
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

// Keep in sync with the schedule in main.cpp.
const FRAMES = 7;
const REST = 0, MOVED = 1, OPPOSITE = 2, HELD = 3, RANGE = 4, RETURN = 5, REPEAT = 6;
const WIDTH = 640, HEIGHT = 360;

const ROUND = 2;            // per-channel difference treated as rounding
const VISIBLE = 16;         // per-channel difference treated as a visible change
const SPARSE = 0.0005;      // identical states: allowed fraction above ROUND
const MATCH = 0.002;        // CPU vs GPU: allowed fraction above ROUND
const MATCH_VISIBLE = 0.0005; // CPU vs GPU: allowed fraction above VISIBLE
const MATCH_MEAN = 0.05;    // CPU vs GPU: mean of the largest channel difference
const MOTION = 0.01;        // distinct poses: required fraction above VISIBLE
const RANGE_MISMATCH = 0.003; // range frame pixels matching neither source pose
const COVERAGE_IOU = 0.98;  // CPU vs GPU overlap of the moved-pixel masks

// Motion mode. Blue stores |velocity| / 16 px, so a value above 16 is just over 1 px.
const VELOCITY = 16;
const STILL = 0.0005;       // first, held and cut frames: moving pixels must stay below this
const MOVING = 0.0025;      // posed frames: moving pixels must exceed this
const STILL_FRAMES = [REST, HELD, RETURN]; // RETURN is the camera cut in motion mode
const MOVING_FRAMES = [MOVED, OPPOSITE, RANGE, REPEAT];

const args = process.argv.slice(2);
const motion = args.includes('--motion');
const paths = args.filter(arg => arg !== '--motion');
const directory = paths[0];
if (paths.length !== 1 || directory.startsWith('--') || args.length > 2) {
  console.error('Usage: node check.mjs <capture directory> [--motion]');
  process.exit(2);
}

const failures = [];
const fail = message => failures.push(message);
const percent = value => (100 * value).toFixed(3) + '%';

function load(mode, index) {
  const path = join(directory, `${mode}-${index}.png`);
  if (!existsSync(path)) throw new Error(`Missing ${path}`);
  const image = PNG.sync.read(readFileSync(path));
  if (image.width !== WIDTH || image.height !== HEIGHT)
    throw new Error(`${path} is ${image.width}x${image.height}, expected ${WIDTH}x${HEIGHT}`);
  return image.data;
}

// Largest RGB channel difference per pixel. Alpha is ignored: browser screenshots are opaque.
function difference(a, b) {
  const out = new Uint8Array(WIDTH * HEIGHT);
  for (let p = 0, i = 0; p < out.length; ++p, i += 4)
    out[p] = Math.max(Math.abs(a[i] - b[i]), Math.abs(a[i + 1] - b[i + 1]), Math.abs(a[i + 2] - b[i + 2]));
  return out;
}

function stats(d) {
  let round = 0, visible = 0, sum = 0, max = 0;
  for (const v of d) {
    if (v > ROUND) ++round;
    if (v > VISIBLE) ++visible;
    sum += v;
    if (v > max) max = v;
  }
  return { round: round / d.length, visible: visible / d.length, mean: sum / d.length, max };
}

function report(name, s) {
  console.log(`${name.padEnd(28)} >${ROUND}: ${percent(s.round).padStart(9)}  >${VISIBLE}: ${percent(s.visible).padStart(9)}` +
              `  mean ${s.mean.toFixed(4)}  max ${s.max}`);
  return s;
}

function content(mode, index, data) {
  const colors = new Set();
  let sum = 0, square = 0;
  const n = WIDTH * HEIGHT;
  for (let i = 0; i < data.length; i += 4) {
    const y = 0.2126 * data[i] + 0.7152 * data[i + 1] + 0.0722 * data[i + 2];
    sum += y;
    square += y * y;
    if (colors.size < 4096) colors.add((data[i] << 16) | (data[i + 1] << 8) | data[i + 2]);
  }
  const mean = sum / n, deviation = Math.sqrt(Math.max(0, square / n - mean * mean));
  console.log(`${mode}-${index}: mean luminance ${mean.toFixed(1)}, deviation ${deviation.toFixed(1)}, colors ${colors.size}`);
  if (deviation < 10 || colors.size < 200) fail(`${mode}-${index} looks blank or flat`);
}

// Pixels that visibly differ from the rest frame of the same mode.
const moved = (frames, index) => difference(frames[index], frames[REST]).map(v => (v > VISIBLE ? 1 : 0));

function checkSequence(mode, frames) {
  console.log(`\n${mode.toUpperCase()} sequence`);
  frames.forEach((data, index) => content(mode, index, data));
  const distinct = (a, b, label) => {
    const s = report(`${mode} ${label}`, stats(difference(frames[a], frames[b])));
    if (s.visible < MOTION) fail(`${mode}: ${label} changed only ${percent(s.visible)} (need ${percent(MOTION)})`);
  };
  const same = (a, b, label) => {
    const s = report(`${mode} ${label}`, stats(difference(frames[a], frames[b])));
    if (s.round > SPARSE) fail(`${mode}: ${label} differs in ${percent(s.round)} (allow ${percent(SPARSE)})`);
  };
  distinct(REST, MOVED, 'rest -> moved');
  distinct(MOVED, OPPOSITE, 'moved -> opposite');
  distinct(REST, OPPOSITE, 'rest -> opposite');
  same(OPPOSITE, HELD, 'held pose');
  distinct(HELD, RANGE, 'first actor only');
  distinct(MOVED, RANGE, 'second actor kept');
  same(REST, RETURN, 'rest return');
  same(MOVED, REPEAT, 'repeat after slots');
  // The range frame shows the first actor as in MOVED and the second as in OPPOSITE.
  const a = difference(frames[RANGE], frames[MOVED]), b = difference(frames[RANGE], frames[OPPOSITE]);
  let neither = 0;
  for (let p = 0; p < a.length; ++p) if (Math.min(a[p], b[p]) > VISIBLE) ++neither;
  console.log(`${mode} range composite mismatch ${percent(neither / a.length)}`);
  if (neither / a.length > RANGE_MISMATCH)
    fail(`${mode}: range frame matches neither source pose in ${percent(neither / a.length)} (allow ${percent(RANGE_MISMATCH)})`);
}

function compareModes(cpu, gpu) {
  console.log('\nCPU vs GPU');
  for (let i = 0; i < FRAMES; ++i) {
    const s = report(`frame ${i}`, stats(difference(cpu[i], gpu[i])));
    if (s.round > MATCH || s.visible > MATCH_VISIBLE || s.mean > MATCH_MEAN)
      fail(`frame ${i}: CPU and GPU differ (>${ROUND} ${percent(s.round)}, >${VISIBLE} ${percent(s.visible)}, mean ${s.mean.toFixed(4)})`);
    if (i === REST) continue;
    const m = moved(cpu, i), n = moved(gpu, i);
    let both = 0, either = 0;
    for (let p = 0; p < m.length; ++p) {
      both += m[p] & n[p];
      either += m[p] | n[p];
    }
    const iou = either ? both / either : 1;
    console.log(`frame ${i} moved coverage: cpu ${m.reduce((x, y) => x + y, 0)} px, gpu ${n.reduce((x, y) => x + y, 0)} px, IoU ${iou.toFixed(4)}`);
    if (i === RETURN) {
      if (either / m.length > SPARSE) fail(`frame ${i}: rest return still moved in ${percent(either / m.length)}`);
    } else if (iou < COVERAGE_IOU) {
      fail(`frame ${i}: CPU/GPU moved coverage IoU ${iou.toFixed(4)} < ${COVERAGE_IOU}`);
    }
  }
}

function velocityMask(data) {
  const out = new Uint8Array(WIDTH * HEIGHT);
  for (let p = 0, i = 2; p < out.length; ++p, i += 4) out[p] = data[i] > VELOCITY ? 1 : 0;
  return out;
}

const coverage = mask => mask.reduce((x, y) => x + y, 0) / mask.length;

function overlap(m, n) {
  let both = 0, either = 0;
  for (let p = 0; p < m.length; ++p) {
    both += m[p] & n[p];
    either += m[p] | n[p];
  }
  return either ? both / either : 1;
}

function checkMotion(cpu, gpu) {
  const masks = { cpu: cpu.map(velocityMask), gpu: gpu.map(velocityMask) };
  for (const [mode, list] of Object.entries(masks)) {
    console.log(`\n${mode.toUpperCase()} velocity`);
    list.forEach((mask, i) => {
      const area = coverage(mask);
      console.log(`${mode}-${i}: moving ${percent(area)}`);
      if (STILL_FRAMES.includes(i) && area >= STILL)
        fail(`${mode}-${i}: ${percent(area)} moving, expected still (below ${percent(STILL)})`);
      if (MOVING_FRAMES.includes(i) && area <= MOVING)
        fail(`${mode}-${i}: only ${percent(area)} moving (need more than ${percent(MOVING)})`);
    });
    const repeat = overlap(list[MOVED], list[REPEAT]);
    console.log(`${mode} repeat ${MOVED}/${REPEAT} IoU ${repeat.toFixed(4)}`);
    if (repeat <= COVERAGE_IOU)
      fail(`${mode}: frames ${MOVED} and ${REPEAT} moving IoU ${repeat.toFixed(4)}, need more than ${COVERAGE_IOU}`);
  }
  console.log('\nCPU vs GPU');
  for (let i = 0; i < FRAMES; ++i) {
    const s = report(`frame ${i}`, stats(difference(cpu[i], gpu[i])));
    if (s.round > MATCH || s.visible > MATCH_VISIBLE || s.mean > MATCH_MEAN)
      fail(`frame ${i}: CPU and GPU velocity differ (>${ROUND} ${percent(s.round)}, >${VISIBLE} ${percent(s.visible)}, mean ${s.mean.toFixed(4)})`);
    if (!MOVING_FRAMES.includes(i)) continue;
    const iou = overlap(masks.cpu[i], masks.gpu[i]);
    console.log(`frame ${i} moving IoU ${iou.toFixed(4)}`);
    if (iou <= COVERAGE_IOU) fail(`frame ${i}: CPU/GPU moving IoU ${iou.toFixed(4)}, need more than ${COVERAGE_IOU}`);
  }
}

try {
  const capture = mode => Array.from({ length: FRAMES }, (_, i) => load(mode, i));
  const cpu = capture('cpu'), gpu = capture('gpu');
  if (motion) {
    checkMotion(cpu, gpu);
  } else {
    checkSequence('cpu', cpu);
    checkSequence('gpu', gpu);
    compareModes(cpu, gpu);
  }
} catch (error) {
  fail(error.message);
}
if (failures.length) {
  console.error(`\nFAIL (${failures.length})`);
  for (const message of failures) console.error(`- ${message}`);
  process.exit(1);
}
console.log('\nPASS');
