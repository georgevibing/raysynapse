// SPDX-License-Identifier: MIT
// Compare kit-check frames. With --web, capture them from a served player first.
//   node check.mjs <capture directory>
//   node check.mjs --web <player folder> <new directory>
// Automatic exposure and HDR output, against the CPU references in
// raysynapse/device/output-tests.cpp. --agree compares two backends' readings.
//   node check.mjs --exposure <capture directory from kit-check --exposure>
//   node check.mjs --exposure --web <player folder> <new directory>
//   node check.mjs --agree <exposure directory> <exposure directory>
// Material lobes against the CPU references written by kit-check --lobes:
//   node check.mjs --lobes <directory>        --coats, --scatter, --eyes or --hair <directory> for the clear coats, the skin, the eyes or the hair alone
//   Add --vulkan after --lobes or --coats for pictures of the Vulkan player, which joins the maps of a coat as a browser does.
//   node check.mjs --lobes --web <player folder> <new directory> <native lobes directory>
// Thin detail in motion under temporal antialiasing against a converged reference. See temporal.mjs.
//   node check.mjs --temporal <capture directory from kit-check --temporal>
//   node check.mjs --temporal --web <player folder> <new directory>
// Add --gates to fail on the frozen gates that are not met.
// Volumetric fog against the references kit-check --fog writes beside its shots (fog.mjs).
//   node check.mjs --fog <capture directory from kit-check --fog>
//   node check.mjs --fog --web <player folder> <new directory> [--games]
// Screen-space reflections against the analytic mirror images kit-check --reflections draws (reflect.mjs).
//   node check.mjs --reflections <capture directory from kit-check --reflections>
//   node check.mjs --reflections --web <player folder> <new directory>
// The bloom pyramid on a moving point, every resolve program and output route. See bloom.mjs.
//   node check.mjs --bloom <capture directory from kit-check --bloom>
//   node check.mjs --bloom --web <player folder> <new directory>
// Baked light on patches of known values. See baked.mjs.
//   node check.mjs --baked <capture directory from kit-check --baked>
//   node check.mjs --baked --web <player folder> <new directory>
// Shade behind bodies made of capsules, the same way: --shade instead of --baked.
// Temporal antialiasing behind blended panes, the same way: --panes instead of --baked.
// Pictures that the game paints, the same way: --painted.
// Host shaders that look behind their surface, the same way: --behind.
// Host shaders whose material keeps its lobes, the same way: --kept.
// A panorama behind the scene, the same way: --sky instead of --baked.
// Light layers and outlines, the same way: --marks instead of --baked. See marks.mjs.
// Focus blur, the same way: --focus. See focus.mjs.
// Models drawn from clusters, the same way: --clusters. See clusters.mjs.
// A walk that leaves out hidden objects, the same way: --culling. See culling.mjs.
// A browser without the memory for either, for a fire, for shadow pages or for another window size, one request after the other. See refused.mjs.
//   node check.mjs --refused <player folder> <folder of the player of bodies.html> <new directory> [smoke|pages|window|clusters|culling|bodies|rests]
// Small changes during play against a new pipeline, the same way: --edits. See edits.mjs.
//   node check.mjs --edits --cost <player folder>   times them in the browser. On Windows run kit-check --edits-cost
// Probe light among detailed models, the same way: --dense-light. See dense-light.mjs.
// HUD quads against a CPU drawing of the same quads, the same way: --hud instead of --baked. See hud.mjs.
// A window beside the render targets its HUD shows, the same way: --views instead of --baked. See views.mjs.
//   node check.mjs --views --cost <player folder>   times the browser. On Windows run kit-check --views-cost
// What the shadows of lamps cost in the browser. On Windows run kit-check --lamps-cost. See lamps.hpp.
//   node check.mjs --lamps --cost <player folder> [--quick]   --quick only looks whether it works
// Shadow receivers on curved ground under a low sun. See receiver.mjs.
//   node check.mjs --receiver <capture directory from kit-check --receiver>
//   node check.mjs --receiver --web <player folder> <new directory>
// --web needs Playwright. Set PLAYWRIGHT_PATH if it is installed elsewhere.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';
import { checkBloom } from './bloom.mjs';
import { checkTemporal, W, H, MARGIN, EVENT } from './temporal.mjs';
import { reach } from './reach.mjs';
import { checkCoats, checkLobeShade, checkLobes } from './lobes.mjs';
import { checkEyes } from './eye.mjs';
import { checkHair } from './hair.mjs';
import { checkScatter } from './scatter.mjs';
import { checkReceiver } from './receiver.mjs';
import * as vertex from './vertex.mjs';
import * as fog from './fog.mjs';
import * as reflections from './reflect.mjs';
import * as terrain from './terrain.mjs';

const FRAMES = ['whole', 'half', 'gone', 'hidden', 'stock', 'toon', 'cut', 'cut-discard', 'strands', 'text', 'late', 'flood', 'after', 'feed', 'loading',
  'device'];
const PANEL = [10, 10, 440, 310]; // Opaque HUD panel that holds the multilingual text.
// The sun map, nested shadow pages and camera-fitted sun cascades.
const MODES = ['sun', 'pages', 'cascades'];
const REACH = ['reach', 'motion']; // Cascade reach sets, drawn by reach.mjs's rules.

async function serve(player) {
  const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
  const port = await new Promise((done) => {
    const probe = createServer().listen(0, '127.0.0.1', () => {
      const { port } = probe.address();
      probe.close(() => done(port));
    });
  });
  const server = spawn(process.execPath, [resolve(import.meta.dirname, '../../tools/serve.mjs'), String(port), player]);
  const browser = await chromium.launch({
    channel: 'chromium',
    args: ['--enable-unsafe-webgpu', '--force-high-performance-gpu',
      ...(process.platform === 'win32' ? ['--use-angle=d3d11'] : [])],
  });
  const open = async (page, query) => {
    if (query === '?vectors' || query === '?temporal') {
      const session = await browser.newBrowserCDPSession();
      const { gpu } = await session.send('SystemInfo.getInfo');
      await session.detach();
      console.log('Chromium', browser.version(), JSON.stringify(gpu.devices.map(
        ({ deviceString, deviceId, vendorId, driverVersion }) => ({ deviceString, deviceId, vendorId, driverVersion }))));
    }
    for (let tries = 0; ; ++tries) {
      try {
        await page.goto(`http://127.0.0.1:${port}/${query}`);
        return;
      } catch (error) {
        if (tries === 20) throw error;
        await new Promise((done) => setTimeout(done, 100));
      }
    }
  };
  return { browser, open, close: async () => { await browser.close(); server.kill(); } };
}

async function capture(player, out) {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const load = async (query, width, height) => {
      const page = await browser.newPage({ viewport: { width, height }, deviceScaleFactor: 1 });
      await open(page, query);
      return page;
    };
    for (const mode of MODES) {
      const page = await load(mode === 'sun' ? '' : `?${mode}`, 960, 540);
      console.log(mode, JSON.stringify(await page.evaluate(() => window.ready)));
      for (const [i, name] of FRAMES.entries()) {
        await page.evaluate((frame) => window.draw(frame), i);
        writeFileSync(join(out, `${mode}-${name}.png`), await page.locator('#view').screenshot());
      }
      await page.close();
    }
    // Surface shaders that move vertices. One page per mode.
    let shapes = '';
    for (const [index, mode] of vertex.MODES.entries()) {
      const page = await load(`?vertex=${index}`, 960, 540);
      console.log(`vertex ${mode}`, JSON.stringify(await page.evaluate(() => window.ready)));
      for (const [i, name] of (mode === 'skin' ? vertex.SKIN_FRAMES : vertex.FRAMES).entries()) {
        await page.evaluate((frame) => window.draw(frame), i);
        writeFileSync(join(out, `vertex-${mode}-${name}.png`), await page.locator('#view').screenshot());
      }
      shapes += await page.evaluate(() => window.vertexLog());
      await page.close();
    }
    writeFileSync(join(out, 'vertex.jsonl'), shapes);
    for (const [set, name] of REACH.entries()) {
      const page = await load(`?reach=${set}`, 3840, 2160);
      console.log(name, JSON.stringify(await page.evaluate(() => window.ready)));
      const meta = await page.evaluate(() => window.frames);
      writeFileSync(join(out, `${name}.json`), JSON.stringify(meta));
      for (const [i, frame] of meta.frames.entries()) {
        await page.evaluate((index) => window.draw(index), i);
        writeFileSync(join(out, `${frame.name}.png`), await page.locator('#view').screenshot());
      }
      await page.close();
    }
  } finally {
    await close();
  }
}

// One page per receiver setup: its frames, then receiver-<setup>.json.
async function captureReceiver(player, out) {
  mkdirSync(out, { recursive: true });
  const { browser, open, close } = await serve(player);
  try {
    // Each setup has a page and a device of its own, so a few of them draw at the same time.
    let next = 1, count = 1;
    const draw = async (setup) => {
      const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
      await open(page, `?receiver=${setup}`);
      const ready = await page.evaluate(() => window.ready);
      const meta = await page.evaluate(() => window.frames);
      count = meta.setups.length;
      console.log(`receiver ${meta.setup}`, JSON.stringify(ready));
      writeFileSync(join(out, `receiver-${meta.setup}.json`), JSON.stringify(meta));
      for (const [i, frame] of meta.frames.entries()) {
        if (meta.same && frame.step) continue; // The first step of each view is enough to compare bytes.
        await page.evaluate((index) => window.draw(index), i);
        writeFileSync(join(out, `receiver-${meta.setup}-${frame.name}.png`), await page.locator('#view').screenshot());
      }
      await page.close();
    };
    await draw(0);
    await Promise.all(Array.from({ length: 5 }, async () => { while (next < count) await draw(next++); }));
  } finally {
    await close();
  }
}

async function receivers(dir) {
  const { results, failures, unmet } = await checkReceiver(dir);
  for (const line of results) console.log(line);
  assert.equal(failures.length, 0, `receiver: ${failures.length} failures\n${failures.join('\n')}`);
  console.log('receiver: contacts attached, wall and post shadows whole, cascade specks within the regression bound');
  // The frozen limit is 0 specks in every view. Until it is met, report it without failing.
  for (const line of unmet) console.log(`receiver: limit of 0 specks not met: ${line}`);
}

async function captureExposure(player, out, kind = 'exposure') {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
    await open(page, `?${kind}`);
    console.log('exposure', JSON.stringify(await page.evaluate(() => window.ready)));
    const steps = [];
    if (kind === 'exposure') {
      const timed = await page.evaluate(() => window.checkPanels());
      console.log('LastPass refused and restored.', timed ? 'Both panel frames timed.' : 'Timestamp queries unavailable.');
      await page.evaluate(() => window.checkPoses());
      console.log('A target after a refused window shows its own pose.');
      const { calls, defaultLimit } = await page.evaluate(() => window.checkPresents());
      assert.equal(calls, 3, 'one display query at setup, one per 30 presents');
      console.log('HDR rechecked on target and HUD-only presents. Fog grid boundary:', defaultLimit ? 'passed' : 'different device limit, skipped');
    }
    const count = await page.evaluate(() => window.exposureSteps());
    for (let i = 0; i < count; ++i) {
      const info = await page.evaluate((s) => window.exposureInfo(s), i);
      let step;
      if (info.trace) {
        const readings = [];
        for (let frame = 0; frame < info.frames; ++frame) {
          readings.push(await page.evaluate(([s, f]) => window.exposureDraw(s, f), [i, frame]));
          writeFileSync(join(out, `${info.name}-${frame}.png`), await page.locator('#view').screenshot());
        }
        step = await page.evaluate(([s, r]) => window.exposureFinish(s, r), [i, readings]);
      } else {
        step = await page.evaluate((s) => window.exposureStep(s), i);
      }
      if (step.output.refused === undefined && kind === 'exposure')
        writeFileSync(join(out, `${step.name}.png`), await page.locator('#view').screenshot());
      steps.push(step);
    }
    writeFileSync(join(out, `${kind}.json`), JSON.stringify({ steps }));
  } finally {
    await close();
  }
}

// Material lobe frames from the browser. The CPU references come from a native run.
async function captureLobes(player, out) {
  mkdirSync(out);
  // The families of steps share nothing. Each has a browser of its own, because compiling blocks every page of one
  // browser, and draws its steps in order.
  const draw = async (family) => {
    const { browser, open, close } = await serve(player);
    try {
      const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
      await open(page, '?lobes');
      const ready = await page.evaluate(() => window.ready), names = await page.evaluate(() => window.lobes.names());
      const at = ['skin', 'ao', 'coat'].map((name) => names.findIndex((n) => n.split('-')[0] === name)), cuts = [0, ...at, names.length];
      if (cuts.some((cut, i) => i && cut <= cuts[i - 1])) throw Error(`The families of lobe steps are out of order: ${cuts}`);
      console.log('lobes', cuts[family], 'to', cuts[family + 1], JSON.stringify(ready));
      for (let i = cuts[family]; i < cuts[family + 1]; ++i) {
        await page.evaluate((step) => window.lobes.draw(step), i);
        writeFileSync(join(out, `${names[i]}.png`), await page.locator('#view').screenshot());
      }
      if (family === 0) writeFileSync(join(out, 'refused.json'), await page.evaluate(() => window.lobes.refused()));
      if (family === 2) writeFileSync(join(out, 'ao.json'), await page.evaluate(() => window.lobes.shades()));
      if (family === 3) {
        writeFileSync(join(out, 'coat.json'), await page.evaluate(() => window.lobes.coats()));
        writeFileSync(join(out, 'scatter.json'), await page.evaluate(() => window.lobes.scatters()));
      }
      const errors = await page.evaluate(() => window.errors);
      if (errors.length) throw Error(errors.join('\n'));
    } finally {
      await close();
    }
  };
  await Promise.all([0, 1, 2, 3].map(draw));
}

// Thin detail in motion: every frame of every step at the size it draws. See temporal.mjs.
async function captureTemporal(player, out) {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width: 960, height: 540 }, deviceScaleFactor: 1 });
    await open(page, '?temporal');
    console.log('temporal', JSON.stringify(await page.evaluate(() => window.ready)));
    const steps = [];
    for (let i = 0; ; ++i) {
      const step = await page.evaluate((s) => window.temporalStep(s), i);
      if (!step) break;
      for (let frame = 0; frame < step.frames; ++frame) {
        const scale = step.event === 'reference' ? step.samples : 1;
        const small = step.event === 'resize' && frame >= EVENT && frame < EVENT + 3;
        const [width, height] = step.event === 'reference' ? [(W + MARGIN) * scale, H * scale]
          : small ? [W * 3 / 4, H * 3 / 4] : [W, H];
        await page.setViewportSize({ width: Math.max(width, 960), height: Math.max(height, 540) });
        await page.evaluate(([s, f, w, h]) => window.temporalFrame(s, f, w, h), [i, frame, width, height]);
        writeFileSync(join(out, `${step.name}-${frame}.png`), await page.locator('#view').screenshot());
      }
      steps.push(await page.evaluate((s) => window.temporalStep(s), i));
    }
    writeFileSync(join(out, 'temporal.json'), JSON.stringify({ steps }));
  } finally {
    await close();
  }
}

// CPU references, as in raysynapse/device/output-tests.cpp and shaders/display.slang.
const srgb = (x) => (x <= 0.0031308 ? 12.92 * x : 1.055 * x ** (1 / 2.4) - 0.055);
const reinhard = (x) => x / (1 + x);
const lift = (s, headroom) => s * (1 + (headroom - 1) * Math.min(Math.max(s, 0), 1) ** 3);
const code = (x) => Math.round(255 * Math.min(Math.max(x, 0), 1));

function readPfm(path) {
  const bytes = readFileSync(path);
  let at = 0;
  const line = () => {
    const end = bytes.indexOf(10, at);
    const text = bytes.subarray(at, end).toString('latin1');
    at = end + 1;
    return text;
  };
  assert.equal(line(), 'PF');
  const [width, height] = line().split(' ').map(Number);
  assert(Number(line()) < 0, 'little-endian float map');
  const data = new Float32Array(bytes.buffer.slice(bytes.byteOffset + at, bytes.byteOffset + at + width * height * 12));
  return { width, height, at: (x, y) => [0, 1, 2].map((c) => data[((height - 1 - y) * width + x) * 3 + c]) };
}

function checkExposure(dir) {
  const { steps } = JSON.parse(readFileSync(join(dir, 'exposure.json'), 'utf8'));
  const step = Object.fromEntries(steps.map((s) => [s.name, s]));
  const png = (name) => PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
  const pixel = (image, x, y) => [0, 1, 2].map((c) => image.data[(y * image.width + x) * 4 + c]);
  const results = [];

  // 1. A full-view grey card at three luminances 6 EV apart converges to mid-grey.
  const grey = code(srgb(reinhard(1 / 9.6)));
  for (const name of ['card-low', 'card-mid', 'card-high']) {
    const image = png(name);
    let worst = 0;
    for (let y = 170; y < 370; y += 4)
      for (let x = 380; x < 580; x += 4) for (const c of pixel(image, x, y)) worst = Math.max(worst, Math.abs(c - grey));
    assert(worst <= 2, `${name}: card is ${worst} codes from mid-grey ${grey}`);
    results.push(`${name} EV100 ${step[name].final.ev100.toFixed(3)} within ${worst} codes of ${grey}`);
  }
  for (const [a, b] of [['card-low', 'card-mid'], ['card-mid', 'card-high']]) {
    const apart = step[b].final.metered - step[a].final.metered;
    assert(Math.abs(apart - 6) < 0.05, `${a} to ${b}: metered ${apart.toFixed(3)} EV apart`);
  }
  // 2. A small very bright emitter on a 95% black frame barely moves the card.
  const shift = step['spot-emitter'].final.ev100 - step.spot.final.ev100;
  assert(Math.abs(shift) <= 0.5, `emitter moves the card ${shift.toFixed(3)} EV`);
  results.push(`emitter shift ${shift.toFixed(3)} EV`);

  // 3. A 4 EV step follows the time constant at two frame rates without overshoot.
  for (const [name, hz] of [['step-30', 30], ['step-60', 60]]) {
    const all = step[name].readings.filter(Boolean);
    const change = steps[steps.indexOf(step[name]) - 1].final.frame + 10; // Last frame before the step
    const before = all.find((r) => r.frame === change)?.ev100 ?? step['card-mid'].final.ev100;
    const target = step[name].final.metered;
    const rate = 3; // Exposure::brighter default
    const tau = Math.round(hz / rate);
    // Readings arrive without waiting, so a frame may be skipped. Take the nearest one.
    const at = all.filter((r) => r.frame > change)
      .reduce((a, b) => (Math.abs(b.frame - change - tau) < Math.abs(a.frame - change - tau) ? b : a));
    assert(Math.abs(at.frame - change - tau) <= 2, `${name}: no reading near the time constant`);
    const covered = (at.ev100 - before) / (target - before);
    const expected = 1 - Math.exp((-rate * (at.frame - change)) / hz);
    assert(Math.abs(covered / expected - 1) <= 0.1, `${name}: covered ${covered.toFixed(3)} at the time constant`);
    const overshoot = Math.max(...all.map((r) => r.ev100)) - target;
    assert(overshoot <= 0.1, `${name}: overshoot ${overshoot.toFixed(3)} EV`);
    let worst = 0;
    for (const r of all.filter((r) => r.frame > change)) {
      const t = (r.frame - change) / hz;
      worst = Math.max(worst, Math.abs(r.ev100 - (target + (before - target) * Math.exp(-rate * t))));
    }
    results.push(`${name} covered ${(covered * 100).toFixed(1)}% for ${(expected * 100).toFixed(1)}% at frame ${at.frame - change}, overshoot ${overshoot.toFixed(3)} EV, ` +
      `largest error ${worst.toFixed(3)} EV over ${all.length} readings`);
  }

  // 4. Jittered temporal history keeps up with adaptation and with the exposure toggles.
  // RMS in display codes over every channel. Frozen before the first run: 1 code.
  const limit = 1;
  const rms = (one, two) => {
    let sum = 0;
    for (let i = 0; i < one.data.length; i += 4)
      for (let c = 0; c < 3; ++c) sum += (one.data[i + c] - two.data[i + c]) ** 2;
    return Math.sqrt(sum / (one.data.length * 0.75));
  };
  const frames = (name) => Array.from({ length: step[name].readings.length }, (_, i) => png(`${name}-${i}`));
  const auto = step['temporal-auto'], manual = step['temporal-manual'];
  assert.equal(auto.final.frame, auto.output.frames, 'temporal-auto: the final reading is of its last frame');
  assert(Math.abs(manual.final.gain / auto.final.gain - 1) < 1e-5, 'temporal-manual uses the final automatic gain');
  const adapting = auto.final.metered - auto.final.ev100;
  assert(Math.abs(adapting) > 0.1, `temporal-auto settled (${adapting.toFixed(3)} EV), so it no longer tests rescaling`);
  const autoFrames = frames('temporal-auto'), manualFrames = frames('temporal-manual');
  const reference = manualFrames.at(-1);
  const series = {
    auto: autoFrames.map((f) => +rms(f, reference).toFixed(3)),
    manual: manualFrames.map((f) => +rms(f, reference).toFixed(3)),
  };
  const last = autoFrames.length - 1;
  const below = (list) => list.findIndex((v, i) => list.slice(i).every((w) => w <= limit));
  results.push(`temporal-auto ${adapting.toFixed(3)} EV from its target at frame ${last}; RMS to the fresh reference ` +
    `${series.auto[last]} codes, under ${limit} from frame ${below(series.auto)}; temporal-manual under ${limit} from frame ${below(series.manual)}`);
  results.push(`temporal-auto RMS by frame ${series.auto.join(' ')}`);
  results.push(`temporal-manual RMS by frame ${series.manual.join(' ')}`);
  assert(series.auto[last] <= limit && series.manual[last] <= limit,
    `temporal-auto is ${series.auto[last]} codes RMS from a fresh reference at frame ${last}`);
  // Automatic to manual at frame 60, HDR at 90. Each frame matches the fresh run from a cut at 60.
  const toggled = frames('toggle'), fresh = frames('toggle-fresh');
  const toggleRms = fresh.map((f, k) => +rms(toggled[60 + k], f).toFixed(3));
  results.push(`toggle RMS to the fresh run by frame from 60: ${toggleRms.join(' ')}`);
  const worstToggle = toggleRms.indexOf(Math.max(...toggleRms));
  assert(toggleRms[worstToggle] <= limit, `toggle frame ${60 + worstToggle} is ${toggleRms[worstToggle]} codes RMS from the fresh run`);
  assert(step.toggle.output.hdr && step['toggle-fresh'].output.hdr, 'toggle: HDR output was used');
  writeFileSync(join(dir, 'temporal-series.json'), JSON.stringify({ limit, ...series, toggle: toggleRms }));

  // Bloom extracted at the displayed gain while adapting. Frozen before the first run: 1.5 codes.
  {
    const one = png('bloom-auto'), two = png('bloom-manual');
    assert(Math.abs(step['bloom-manual'].final.gain / step['bloom-auto'].final.gain - 1) < 1e-5, 'bloom-manual gain');
    let sum = 0, count = 0, worst = 0;
    for (let y = 42; y < 242; ++y)
      for (let x = 635; x < 835; ++x)
        for (let c = 0; c < 3; ++c) {
          const d = one.data[(y * one.width + x) * 4 + c] - two.data[(y * one.width + x) * 4 + c];
          sum += d * d;
          ++count;
          worst = Math.max(worst, Math.abs(d));
        }
    const halo = Math.sqrt(sum / count);
    results.push(`bloom-auto halo ${halo.toFixed(3)} codes RMS from bloom-manual at the same gain, largest ${worst}`);
    assert(halo <= 1.5, `bloom-auto halo is ${halo.toFixed(3)} codes RMS from bloom-manual`);
    // Chosen after both values were known, so it tells the extractions apart: 2 codes at the
    // displayed gain, 8 when bloom is extracted at the pre-exposure. The 1.5 RMS limit stays as frozen.
    assert(worst <= 4, `bloom-auto halo differs by ${worst} codes from bloom-manual, more than 4: bloom is extracted at the pre-exposure`);
  }

  // 5. Each render target meters its own view. A replaced target leaves no reading behind.
  const target = step['target-auto'];
  const targetReading = target.readings.filter((r, i) => i % 2 === 0 && r).at(-1);
  assert(Math.abs(target.final.metered - step['card-low'].final.metered) < 0.05, 'target-auto: window meters the dim card');
  assert(Math.abs(targetReading.metered - step['card-high'].final.metered) < 0.05, 'target-auto: target meters the bright card');
  results.push(`target-auto window ${target.final.metered.toFixed(3)} EV, target ${targetReading.metered.toFixed(3)} EV`);
  const swap = step['target-swap'];
  const after = swap.readings.slice(30).filter(Boolean);
  for (const r of after)
    assert(Math.abs(r.metered - step['card-low'].final.metered) < 0.05 && r.frame <= 10,
      `target-swap: a reading of the replaced target (${r.metered.toFixed(3)} EV, frame ${r.frame}) reached the new one`);
  assert(swap.final && Math.abs(swap.final.metered - step['card-low'].final.metered) < 0.05, 'target-swap: final reading');
  results.push(`target-swap ${after.length} readings after the swap, all of the new target (${swap.final.metered.toFixed(3)} EV)`);

  // 6. Other resolve programs and the refused combination.
  {
    const image = png('samples-4');
    let worst = 0;
    for (let y = 170; y < 370; y += 4)
      for (let x = 380; x < 580; x += 4) for (const c of pixel(image, x, y)) worst = Math.max(worst, Math.abs(c - grey));
    assert(worst <= 2, `samples-4: card is ${worst} codes from mid-grey ${grey}`);
    results.push(`samples-4 within ${worst} codes of ${grey}`);
  }
  for (const name of ['atmosphere', 'atmosphere-4']) {
    const { final } = step[name];
    assert(final && Number.isFinite(final.ev100), `${name}: no reading`);
    const image = png(name);
    let sum = 0;
    for (let i = 0; i < image.data.length; i += 4) sum += (image.data[i] + image.data[i + 1] + image.data[i + 2]) / 3;
    const mean = sum / (image.data.length / 4);
    assert(mean > 20 && mean < 235, `${name}: mean code ${mean.toFixed(1)}`);
    results.push(`${name} EV100 ${final.ev100.toFixed(3)}, mean code ${mean.toFixed(1)}`);
  }
  assert(Math.abs(step.atmosphere.final.metered - step['atmosphere-4'].final.metered) < 0.25, 'atmosphere: 4 samples meter alike');
  const refusal = 'Quality::outputPass cannot be combined with Tracing::automatic or Tracing::required';
  assert.equal(step['dxr-refused'].output.refused, refusal);
  results.push(`dxr-refused: ${refusal}`);

  // 7. HDR encoding: linear scRGB on D3D12, extended sRGB on a browser canvas.
  for (const [name, level] of [['hdr-dark', 0.25], ['hdr-mid', 1], ['hdr-bright', 16]]) {
    const { output, canvas } = step[name];
    assert(output.hdr, `${name}: HDR output was not used: ${output.reason}`);
    const headroom = output.peak / output.paperWhite;
    const display = lift(reinhard(level), headroom);
    if (canvas) {
      assert.equal(canvas.format, 'rgba16float', `${name}: canvas format`);
      assert.equal(canvas.toneMapping?.mode, 'extended', `${name}: canvas tone mapping`);
      // The screenshot is the browser's SDR rendition: encoded values clip at 1.
      const got = pixel(png(name), 480, 270);
      const want = code(srgb(display));
      assert(got.every((c) => Math.abs(c - want) <= 1), `${name}: canvas shows ${got} for ${want}`);
      results.push(`${name} canvas ${canvas.format} ${canvas.toneMapping.mode}, code ${got[0]} for ${want}`);
      // The HUD keeps its SDR codes on the extended canvas.
      const hud = pixel(png(name), 60, 50);
      assert(hud.every((c, i) => Math.abs(c - code([0.2, 0.6, 0.9][i])) <= 1), `${name}: HUD shows ${hud}`);
      const added = pixel(png(name), 240, 60), turned = pixel(png(name), 360, 60);
      assert(added.every((c, i) => Math.abs(c - code(Math.min(1, srgb(display) + [0.15, 0.1, 0.05][i]))) <= 1), `${name}: added light shows ${added}`);
      assert(turned.every((c, i) => Math.abs(c - hud[i]) <= 1), `${name}: a turned box shows ${turned}`);
    } else {
      const scrgb = display * output.paperWhite / 80;
      const step = 2 ** (Math.floor(Math.log2(scrgb)) - 10); // One FP16 code at this value
      const got = readPfm(join(dir, `${name}.pfm`)).at(480, 270);
      assert(got.every((v) => Math.abs(v - scrgb) <= step), `${name}: scRGB ${got} for ${scrgb}`);
      const sdr = pixel(png(name), 480, 270);
      const want = code(srgb(Math.min(display, 1)));
      assert(sdr.every((c) => Math.abs(c - want) <= 1), `${name}: SDR rendition ${sdr} for ${want}`);
      results.push(`${name} scRGB ${got[0].toFixed(5)} for ${scrgb.toFixed(5)} (one code ${step.toFixed(5)})`);
      // The HUD composites at paper white: its sRGB codes decoded, times paperWhite / 80.
      const decode = (x) => (x <= 0.04045 ? x / 12.92 : ((x + 0.055) / 1.055) ** 2.4);
      const hud = readPfm(join(dir, `${name}.pfm`)).at(60, 50);
      const colour = [0.2, 0.6, 0.9];
      assert(hud.every((v, i) => Math.abs(v / (decode(colour[i]) * output.paperWhite / 80) - 1) < 0.002),
        `${name}: HUD scRGB ${hud}`);
      // Added light and a turned box, in linear light over the card.
      const added = readPfm(join(dir, `${name}.pfm`)).at(240, 60), turned = readPfm(join(dir, `${name}.pfm`)).at(360, 60);
      assert(added.every((v, i) => Math.abs(v / (scrgb + 0.5 * decode([0.3, 0.2, 0.1][i]) * output.paperWhite / 80) - 1) < 0.002),
        `${name}: added light scRGB ${added}`);
      assert(turned.every((v, i) => Math.abs(v / hud[i] - 1) < 0.002), `${name}: a turned box scRGB ${turned}`);
      const shown = pixel(png(name), 60, 50);
      assert(shown.every((c, i) => Math.abs(c - code(colour[i])) <= 1), `${name}: HUD rendition ${shown}`);
    }
  }
  // A HUD-only present takes encoded clear colour, even on an HDR display.
  const loading = step['hdr-clear'];
  assert(loading?.output.hdr && loading.output.frames === 0, 'hdr-clear: expected HDR with no scene draw');
  if (loading.canvas) {
    assert.equal(loading.canvas.format, 'rgba16float');
    assert.equal(loading.canvas.toneMapping?.mode, 'extended');
  }
  for (const [x, y, colour] of [[480, 270, [.25, .5, .75]], [60, 50, [.2, .6, .9]]]) {
    const got = pixel(png('hdr-clear'), x, y);
    assert(got.every((c, i) => Math.abs(c - code(colour[i])) <= 1), 'hdr-clear: unexpected colour ' + got);
    if (!loading.canvas) {
      const linear = readPfm(join(dir, 'hdr-clear.pfm')).at(x, y);
      assert(linear.every((v, i) => Math.abs(v / (((colour[i] + .055) / 1.055) ** 2.4 *
        loading.output.paperWhite / 80) - 1) < .002), 'hdr-clear: scRGB ' + linear);
    }
    results.push('hdr-clear ' + x + ',' + y + ' shows ' + got);
  }
  for (const line of results) console.log(line);
  console.log('exposure: metering, emitter, adaptation, temporal, toggle, target, variant and HDR checks passed');
  return step;
}

function agree(a, b) {
  const one = JSON.parse(readFileSync(join(a, 'exposure.json'), 'utf8')).steps;
  const two = JSON.parse(readFileSync(join(b, 'exposure.json'), 'utf8')).steps;
  let worst = 0;
  for (const [i, s] of one.entries()) {
    if (!s.final || s.name.startsWith('hdr')) continue;
    assert.equal(s.name, two[i].name);
    const d = Math.abs(s.final.ev100 - two[i].final.ev100);
    assert(d <= 0.05, `${s.name}: backends differ by ${d.toFixed(4)} EV`);
    worst = Math.max(worst, d);
  }
  console.log(`backends agree within ${worst.toFixed(4)} EV`);
}

async function check(dir) {
  for (const mode of MODES) {
    const image = Object.fromEntries(FRAMES.map((name) => {
      const png = PNG.sync.read(readFileSync(join(dir, `${mode}-${name}.png`)));
      assert.deepEqual([png.width, png.height], [960, 540]);
      return [name, png.data];
    }));
    // Pixels that differ inside a rectangle, the whole image by default.
    const differ = (a, b, [x0, y0, x1, y1] = [0, 0, 960, 540]) => {
      let count = 0;
      for (let y = y0; y < y1; ++y)
        for (let x = x0; x < x1; ++x) {
          const at = (y * 960 + x) * 4;
          if ([0, 1, 2].some((c) => image[a][at + c] !== image[b][at + c])) ++count;
        }
      return count;
    };
    const same = (a, b, box) => assert.equal(differ(a, b, box), 0, `${mode}: ${a} and ${b} differ`);
    same('whole', 'stock'); // An inactive host shader is the stock surface.
    same('gone', 'hidden'); // Nothing left behind in the view or in any shadow.
    assert(differ('half', 'whole') > 5000 && differ('half', 'gone') > 2000, `${mode}: dissolve`);
    assert(differ('toon', 'stock') > 10000, `${mode}: toon`);
    same('cut', 'cut-discard'); // Holes through alpha and the cutoff, or through a discard.
    assert(differ('cut', 'stock') > 10000, `${mode}: holes`);
    assert(differ('strands', 'stock') > 5000, `${mode}: strands`);
    // The floor fills this box behind both objects. A pixel cut out of the colour but not out of the
    // depth shows the clear colour there instead.
    let empty = 0;
    for (let y = 200; y < 330; ++y)
      for (let x = 200; x < 760; ++x) {
        const at = (y * 960 + x) * 4;
        if ([0, 1, 2].every((c) => image.strands[at + c] === image.stock[c])) ++empty;
      }
    assert.equal(empty, 0, `${mode}: ${empty} pixels between the strands show nothing`);
    for (const other of ['late', 'after', 'feed', 'loading', 'device']) same('text', other, PANEL);
    // A present with no view, over a window that showed the scene: black, the default clear,
    // everywhere outside the HUD.
    let background = 0;
    for (let y = 320; y < 540; ++y)
      for (let x = 0; x < 960; ++x) {
        const at = (y * 960 + x) * 4;
        if (image.loading[at] || image.loading[at + 1] || image.loading[at + 2]) ++background;
      }
    assert.equal(background, 0, `${mode}: the loading frame shows ${background} pixels that are not the clear colour`);
    let lit = 0;
    for (let y = 20; y < 240; ++y)
      for (let x = 24; x < 300; ++x) if (image.text[(y * 960 + x) * 4] > 128) ++lit;
    assert(lit > 3000 && lit < 20000, `${mode}: ${lit} text pixels`);
    console.log(`${mode}: dissolve, toon and text passed (${lit} text pixels)`);
  }
  vertex.check(dir);
  reach(dir);
  await receivers(dir);
}

function bloom(dir) {
  const { results } = checkBloom(dir);
  for (const line of results) console.log(line);
  console.log('bloom: pyramid halo, routes, variants, flat card, dark field and refusals passed');
}

// Measures the stock resolve. Fails on a regression: history across a cut, a second target changing
// the first, or a walk that loses history. The frozen gates of docs/qualification.md are not met by
// the stock path and are listed; --gates fails on them too.
function temporal(dir, strict = true) {
  const { results, gates } = checkTemporal(dir, { strict });
  for (const line of results) console.log(line);
  console.log(`temporal: cuts, render targets and the walk passed; ${gates.length} frozen gate results ` +
    `not met by the tested resolves (docs/roadmap.md#parked-issues)`);
}

const args = process.argv.slice(2);
const gates = args.includes('--gates') ? 'gates' : true;
if (gates === 'gates') args.splice(args.indexOf('--gates'), 1);
if (args[0] === '--vectors') {
  const { capture, check } = await import('./vectors.mjs');
  if (args[1] === '--web' && args.length === 4) await capture(serve, args[2], args[3]);
  else if (args.length !== 2) throw Error('Usage: node check.mjs --vectors [--web <player folder>] <directory>');
  check(args.at(-1));
} else if (args[0] === '--indirect-cost') {
  const { captureCost, checkCost } = await import('./indirect-cost.mjs');
  if (args[1] === '--web' && args.length === 4) await captureCost(serve, args[2], args[3]);
  else if (args.length !== 2) throw Error('Usage: node check.mjs --indirect-cost [--web <player folder>] <directory>');
  checkCost(args.at(-1));
} else if (args[0] === '--indirect') {
  const { capture, check } = await import('./indirect.mjs');
  if (args[1] === '--web' && args.length === 4) await capture(serve, args[2], args[3]);
  else if (args.length !== 2) throw Error('Usage: node check.mjs --indirect [--web <player folder>] <directory>');
  check(args.at(-1));
} else if (args[0] === '--baked' || args[0] === '--shade' || args[0] === '--rays' || args[0] === '--panes' || args[0] === '--painted' || args[0] === '--behind' || args[0] === '--kept' || args[0] === '--sky' || args[0] === '--marks') {
  const { capture, check } = await import('./baked.mjs');
  const kind = args[0].slice(2);
  if (args[1] === '--web' && args.length === 4) await capture(serve, args[2], args[3], kind);
  else if (args.length !== 2) throw Error(`Usage: node check.mjs --${kind} [--web <player folder>] <directory>`);
  check(args.at(-1), kind);
  if (kind === 'marks') (await import('./marks.mjs')).checkMarks(args.at(-1));
  if (kind === 'rays') (await import('./baked.mjs')).checkEdges(args.at(-1), kind);
} else if (args[0] === '--focus') {
  const [{ capture }, { checkFocus }] = await Promise.all([import('./baked.mjs'), import('./focus.mjs')]);
  if (args[1] === '--web' && args.length === 4) await capture(serve, args[2], args[3], 'focus');
  else if (args.length !== 2) throw Error('Usage: node check.mjs --focus [--web <player folder>] <directory>');
  checkFocus(args.at(-1));
} else if (args[0] === '--clusters') {
  const [{ capture }, { checkClusters }] = await Promise.all([import('./baked.mjs'), import('./clusters.mjs')]);
  if (args[1] === '--web' && args.length === 4) await capture(serve, args[2], args[3], 'clusters');
  else if (args.length !== 2) throw Error('Usage: node check.mjs --clusters [--web <player folder>] <directory>');
  checkClusters(args.at(-1), args[1] === '--web');
} else if (args[0] === '--cluster-layer') {
  const [{ capture }, { checkClusterLayer }] = await Promise.all([import('./baked.mjs'), import('./cluster-layer.mjs')]);
  if (args[1] === '--web' && args.length === 4) await capture(serve, args[2], args[3], 'cluster-layer');
  else if (args.length !== 2) throw Error('Usage: node check.mjs --cluster-layer [--web <player folder>] <directory>');
  checkClusterLayer(args.at(-1));
} else if (args[0] === '--culling') {
  const [{ capture }, { checkCulling }] = await Promise.all([import('./baked.mjs'), import('./culling.mjs')]);
  if (args[1] === '--web' && args.length === 4) await capture(serve, args[2], args[3], 'culling');
  else if (args.length !== 2) throw Error('Usage: node check.mjs --culling [--web <player folder>] <directory>');
  checkCulling(args.at(-1));
} else if (args[0] === '--refused' && (args.length === 4 || args.length === 5)) {
  await (await import('./refused.mjs')).check(serve, args.slice(1, 3), args[3], args[4]);
} else if (args[0] === '--scroll') {
  const { captureScroll, checkScroll } = await import('./scroll.mjs');
  const half = ['--first-half', '--second-half'].indexOf(args[4]);
  if (args[1] === '--web' && args.length === (half < 0 ? 4 : 5)) await captureScroll(serve, args[2], args[3], half);
  else if (args.length !== 2) throw Error('Usage: node check.mjs --scroll [--web <player folder>] <directory> [--first-half|--second-half]');
  if (half < 0) checkScroll(args.at(-1));
} else if (args[0] === '--edits' && args[1] === '--cost' && args.length === 3) {
  await (await import('./edits.mjs')).cost(serve, args[2]);
} else if (args[0] === '--edits') {
  const [{ capture }, { checkEdits }] = await Promise.all([import('./baked.mjs'), import('./edits.mjs')]);
  if (args[1] === '--web' && args.length === 4) await capture(serve, args[2], args[3], 'edits');
  else if (args.length !== 2) throw Error('Usage: node check.mjs --edits [--web <player folder>] <directory> | --edits --cost <player folder>');
  checkEdits(args.at(-1));
} else if (args[0] === '--dense-light') {
  const [{ capture }, { checkDenseLight }] = await Promise.all([import('./baked.mjs'), import('./dense-light.mjs')]);
  if (args[1] === '--web' && args.length === 4) await capture(serve, args[2], args[3], 'denselight');
  else if (args.length !== 2) throw Error('Usage: node check.mjs --dense-light [--web <player folder>] <directory>');
  checkDenseLight(args.at(-1));
} else if (args[0] === '--hud') {
  const [{ capture }, { check }] = await Promise.all([import('./baked.mjs'), import('./hud.mjs')]);
  if (args[1] === '--web' && args.length === 4) await capture(serve, args[2], args[3], 'hud');
  else if (args.length !== 2) throw Error('Usage: node check.mjs --hud [--web <player folder>] <directory>');
  check(args.at(-1));
} else if (args[0] === '--views' && args[1] === '--cost' && args.length === 3) {
  await (await import('./views.mjs')).cost(serve, args[2]);
} else if (args[0] === '--views') {
  const [{ capture }, { check }] = await Promise.all([import('./baked.mjs'), import('./views.mjs')]);
  if (args[1] === '--web' && args.length === 4) await capture(serve, args[2], args[3], 'views');
  else if (args.length !== 2) throw Error('Usage: node check.mjs --views [--web <player folder>] <directory> | --views --cost <player folder>');
  check(args.at(-1));
} else if (args[0] === '--lamps') {
  if (args[1] !== '--cost' || args.length < 3 || (args[3] ?? '--quick') !== '--quick' || args.length > 4) throw Error('Usage: node check.mjs --lamps --cost <player folder> [--quick]');
  const { browser, open, close } = await serve(args[2]);
  try {
    const page = await browser.newPage({ viewport: { width: 1920, height: 1080 }, deviceScaleFactor: 1 });
    await open(page, '?lamps=cost' + (args[3] ? '&quick' : ''));
    await page.evaluate(() => window.ready);
    console.log(await page.evaluate(() => window.times));
  } finally {
    await close();
  }
} else if (args[0] === '--options') {
  const { capture, check, part } = await import('./options.mjs');
  const [, wanted] = args[1] === '--part' ? args.splice(1, 2) : [];
  part(wanted);
  if (args[1] === '--web' && args.length === 4) await capture(serve, args[2], args[3], wanted);
  else if (args.length !== 2) throw Error('Usage: node check.mjs --options [--part <n>/<count>] [--web <player folder>] <directory>');
  check(args.at(-1), wanted);
} else if (args[0] === '--lobes' && args.length === 2) checkLobes(args[1]);
else if (args[0] === '--lobes' && args[1] === '--vulkan' && args.length === 3) checkLobes(args[2], args[2], true);
else if (args[0] === '--coats' && args[1] === '--vulkan' && args.length === 3) checkCoats(args[2], true);
else if (args[0] === '--coats' && args.length === 2) checkCoats(args[1]);
else if (args[0] === '--scatter' && args.length === 2) checkScatter(args[1]);
else if (args[0] === '--eyes' && args.length === 2) checkEyes(args[1]);
else if (args[0] === '--hair' && args.length === 2) checkHair(args[1]);
else if (args[0] === '--lobe-shade' && args.length === 2) checkLobeShade(args[1]);
else if (args[0] === '--lobes' && args[1] === '--web' && args.length === 5) {
  await captureLobes(args[2], args[3]);
  checkLobes(args[3], args[4]);
} else if (args[0] === '--occlusion') {
  const { captureOcclusion, occlusion } = await import('./occlusion.mjs');
  if (args[1] === '--web' && args.length === 4) await captureOcclusion(args[2], args[3], serve);
  else if (args.length !== 2) throw Error('Usage: node check.mjs --occlusion [--web <player folder>] <directory>');
  occlusion(args.at(-1));
} else if (args[0] === '--receiver' && args[1] === '--web' && args.length === 4) {
  await captureReceiver(args[2], args[3]);
  await receivers(args[3]);
} else if (args[0] === '--receiver' && args.length === 2) await receivers(args[1]);
else if (args[0] === '--temporal' && args[1] === '--web' && args.length === 4) {
  await captureTemporal(args[2], args[3]);
  temporal(args[3], gates);
} else if (args[0] === '--temporal' && args.length === 2) temporal(args[1], gates);
else if (args[0] === '--bloom' && args[1] === '--web' && args.length === 4) {
  await captureExposure(args[2], args[3], 'bloom');
  bloom(args[3]);
} else if (args[0] === '--bloom' && args.length === 2) bloom(args[1]);
else if (args[0] === '--exposure' && args[1] === '--web' && args.length === 4) {
  await captureExposure(args[2], args[3]);
  checkExposure(args[3]);
} else if (args[0] === '--exposure' && args.length === 2) checkExposure(args[1]);
else if (args[0] === '--fog' && args[1] === '--web' && (args.length === 4 || (args.length === 5 && args[4] === '--games'))) {
  await fog.capture(serve, args[2], args[3], args[4] === '--games');
  fog.check(args[3]);
} else if (args[0] === '--fog' && args.length === 2) fog.check(args[1]);
else if (args[0] === '--reflections' && args[1] === '--web' && args.length === 4) {
  await reflections.capture(serve, args[2], args[3]);
  reflections.check(args[3]);
} else if (args[0] === '--reflections' && args.length === 2) reflections.check(args[1]);
else if (args[0] === '--agree' && args.length === 3) agree(args[1], args[2]);
else if (args[0] === '--terrain' && args[1] === '--web' && args.length === 4) {
  await terrain.capture(serve, args[2], args[3]);
  terrain.check(args[3]);
} else if (args[0] === '--terrain' && args.length === 2) terrain.check(args[1]);
else if (args[0] === '--web' && args.length === 3) {
  await capture(args[1], args[2]);
  await captureReceiver(args[1], args[2]);
  await check(args[2]);
} else if (args.length === 1 && !args[0].startsWith('-')) await check(args[0]);
else throw Error('Usage: node check.mjs <capture directory> | --web <player folder> <new directory> | --exposure [--web <player folder>] <directory> | --agree <directory> <directory> | --fog [--web <player folder>] <directory> | --bloom [--web <player folder>] <directory> | --terrain [--web <player folder>] <directory> | --lobes <directory> | --lobes --web <player folder> <new directory> <native lobes directory> | --receiver [--web <player folder>] <directory> | --temporal [--gates] [--web <player folder>] <directory> | --vectors [--web <player folder>] <directory> | --options [--web <player folder>] <directory> | --indirect [--web <player folder>] <directory> | --indirect-cost [--web <player folder>] <directory> | --occlusion [--web <player folder>] <directory> | --reflections [--web <player folder>] <directory> | --baked [--web <player folder>] <directory> | --views [--web <player folder>] <directory> | --views --cost <player folder> | --edits [--web <player folder>] <directory> | --edits --cost <player folder>');
