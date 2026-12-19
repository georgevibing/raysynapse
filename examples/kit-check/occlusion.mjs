// SPDX-License-Identifier: MIT
// Ambient occlusion drawn by kit-check --occlusion (occlusion.hpp), measured against the
// frozen criteria of docs/ambient-occlusion.md and the CPU reference of
// engine/device/ambient-occlusion.hpp over the same analytic depth.
// Run through check.mjs:
//   node check.mjs --occlusion <capture directory from kit-check --occlusion>
//   node check.mjs --occlusion --web <player folder> <new directory>
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

// Frozen before the first hardware run. Report a failure; never widen one after it.
const OPEN = 0.99; // Least visibility on an open plane, viewed from 90 down to 5 degrees.
const CREASE_MAE = 0.05; // Mean error against the CPU reference within the radius of a 90 degree crease.
const MONOTONIC = 0.01; // A band nearer the crease may be at most this much brighter than the next.
const HALO_CODES = 2; // Darkening of the far wall beside the thin post, in 8-bit codes.
const FLICKER_CODES = 1; // Standard deviation of a pixel over frames 30 to 119 of a still view.
const GHOST_CODES = 2; // Extra darkening while panning, beyond the settled view at that frame.
// How the measurements are taken, also fixed before the first run.
const FLICKER_FROM = 30;
// Pixels whose standard deviation without occlusion exceeds this in any channel are edges.
// Changed after the first run from the green channel alone: the green card matched the grey wall there.
const STILL_EDGE = 0.5;
const BAND = 0.05; // Metres of distance to the crease per monotonic band.
const POST_COLUMNS = [464, 497]; // The post's silhouette at 960 x 540, widened by 2 pixels each side.
const WALL_ROWS = 250; // Rows above this see only the far wall.
// The pan leaves out pixels whose colour without occlusion moved more than this against the
// settled view, and the side strips where content leaves the screen: a settled view there has
// already lost the occluders off screen. Both added after the first run, with the sideways move.
const PAN_MOVED = 2, PAN_BORDER = 160;
const VARIANT_DARKER = 1000; // Pixels at least 3 codes darker with occlusion on, in each variant.
const WIDTH = 960, HEIGHT = 540;

const read = (dir, name) => {
  const png = PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
  assert.deepEqual([png.width, png.height], [WIDTH, HEIGHT], name);
  return png.data;
};
// Measurement::exposed keeps the upper three bytes of the float, most significant in red.
const exposed = (data) => {
  const out = new Float32Array(WIDTH * HEIGHT), word = new DataView(new ArrayBuffer(4));
  for (let i = 0; i < out.length; ++i) {
    word.setUint32(0, (data[4 * i] << 24 | data[4 * i + 1] << 16 | data[4 * i + 2] << 8) >>> 0);
    out[i] = word.getFloat32(0);
  }
  return out;
};
// Jimenez et al. 2016, equation 10, as ambient-occlusion.hpp multiBounce, and its inverse.
const bounce = (v, albedo) => {
  const a = 2.0404 * albedo - 0.3324, b = -4.7951 * albedo + 0.6417, c = 2.7552 * albedo + 0.6903;
  return Math.min(1, Math.max(v, ((v * a + b) * v + c) * v));
};
const unbounce = (scale, albedo) => {
  let lo = 0, hi = 1;
  for (let i = 0; i < 40; ++i) {
    const mid = (lo + hi) / 2;
    if (bounce(mid, albedo) < scale) lo = mid; else hi = mid;
  }
  return (lo + hi) / 2;
};

export function occlusion(dir) {
  const meta = JSON.parse(readFileSync(join(dir, 'occlusion.json'), 'utf8'));
  const { albedo, radius } = meta;
  const failures = [], results = {};
  const fail = (text) => failures.push(text);
  // Visibility per pixel from the exposed ratio of a step with and without occlusion.
  const visibility = (name) => {
    const on = exposed(read(dir, `${name}-on`)), off = exposed(read(dir, `${name}-off`));
    return Float32Array.from(on, (v, i) => (off[i] > 0 ? unbounce(Math.min(1, v / off[i]), albedo) : NaN));
  };

  // 1. An open plane, down to grazing.
  for (const angle of [90, 45, 15, 5]) {
    const v = visibility(`open-${angle}`);
    let least = 1, below = 0, counted = 0;
    for (const x of v) {
      if (Number.isNaN(x)) continue;
      ++counted;
      least = Math.min(least, x);
      if (x < OPEN) ++below;
    }
    results[`open-${angle}`] = { pixels: counted, least: +least.toFixed(4), below };
    if (counted < 1000 || below) fail(`open-${angle}: ${below} of ${counted} pixels below ${OPEN}, least ${least.toFixed(4)}`);
  }

  // 2. The crease against the CPU reference, perspective, orthographic and four samples.
  for (const [name, reference] of [['crease', meta.crease], ['ortho', meta.ortho], ['crease-4x', meta.crease]]) {
    const v = visibility(name);
    let error = 0, count = 0, worst = 0;
    const bands = [];
    for (const [x, y, expected, gap] of reference) {
      const got = v[y * WIDTH + x];
      if (Number.isNaN(got)) continue;
      const band = Math.floor(gap / BAND);
      (bands[band] ??= []).push(got);
      if (gap > radius) continue;
      error += Math.abs(got - expected);
      worst = Math.max(worst, Math.abs(got - expected));
      ++count;
    }
    const mae = error / count;
    const means = bands.map((b) => (b ? b.reduce((s, x) => s + x, 0) / b.length : NaN));
    let rise = 0;
    for (let i = 1; i < means.length; ++i)
      if (!Number.isNaN(means[i]) && !Number.isNaN(means[i - 1])) rise = Math.max(rise, means[i - 1] - means[i]);
    results[name] = { pixels: count, mae: +mae.toFixed(4), worst: +worst.toFixed(4), bands: means.map((m) => +m.toFixed(3)),
                      rise: +rise.toFixed(4) };
    if (!(count > 50) || !(mae <= CREASE_MAE)) fail(`${name}: mean error ${mae.toFixed(4)} over ${count} pixels`);
    if (rise > MONOTONIC) fail(`${name}: a band nearer the crease is ${rise.toFixed(4)} brighter`);
  }

  // 3. No dark halo on the far wall beside the thin post.
  {
    const on = read(dir, 'post-on'), off = read(dir, 'post-off');
    let worst = 0, count = 0;
    for (let y = 0; y < WALL_ROWS; ++y)
      for (let x = 0; x < WIDTH; ++x) {
        if (x >= POST_COLUMNS[0] && x <= POST_COLUMNS[1]) continue;
        const i = 4 * (y * WIDTH + x);
        const darker = Math.max(off[i] - on[i], off[i + 1] - on[i + 1], off[i + 2] - on[i + 2]);
        worst = Math.max(worst, darker);
        if (darker > HALO_CODES) ++count;
      }
    results.post = { worst, pixels: count };
    if (count) fail(`post: ${count} wall pixels more than ${HALO_CODES} codes darker, worst ${worst}`);
  }

  // 4. Direct light alone is untouched.
  {
    const on = read(dir, 'direct-on'), off = read(dir, 'direct-off');
    let count = 0;
    for (let i = 0; i < on.length; ++i) if (on[i] !== off[i]) ++count;
    let lit = 0;
    for (let i = 0; i < on.length; i += 4) if (on[i + 1] > 10) ++lit;
    results.direct = { differing: count, lit };
    if (count || lit < 10000) fail(`direct: ${count} bytes differ with ${lit} lit pixels`);
  }

  // 5. A still view does not flicker.
  {
    // The largest standard deviation of the three channels.
    const deviation = (name) => {
      const sum = new Float64Array(3 * WIDTH * HEIGHT), squares = new Float64Array(3 * WIDTH * HEIGHT);
      const n = 120 - FLICKER_FROM;
      for (let f = FLICKER_FROM; f < 120; ++f) {
        const data = read(dir, `${name}-${f}`);
        for (let i = 0; i < sum.length; ++i) {
          const c = data[4 * Math.floor(i / 3) + (i % 3)];
          sum[i] += c;
          squares[i] += c * c;
        }
      }
      const out = new Float64Array(WIDTH * HEIGHT);
      for (let i = 0; i < sum.length; ++i)
        out[Math.floor(i / 3)] = Math.max(out[Math.floor(i / 3)], Math.sqrt(Math.max(0, squares[i] / n - (sum[i] / n) ** 2)));
      return out;
    };
    const on = deviation('still-on'), off = deviation('still-off');
    let worst = 0, count = 0, measured = 0;
    for (let i = 0; i < on.length; ++i) {
      if (off[i] > STILL_EDGE) continue;
      ++measured;
      worst = Math.max(worst, on[i]);
      if (on[i] > FLICKER_CODES) ++count;
    }
    results.still = { measured, worst: +worst.toFixed(3), above: count };
    if (count) fail(`still: ${count} of ${measured} pixels deviate more than ${FLICKER_CODES} code, worst ${worst.toFixed(3)}`);
  }

  // 6. No trailing dark ghost while panning.
  {
    const ghosts = {};
    let total = 0, worst = 0;
    for (const at of [20, 40, 60, 80, 100, 119]) {
      const panOn = read(dir, `pan-on-${at}`), panOff = read(dir, `pan-off-${at}`);
      const restOn = read(dir, `settled-${at}-on`), restOff = read(dir, `settled-${at}-off`);
      let count = 0;
      for (let i = 1; i < panOn.length; i += 4) {
        const x = ((i - 1) / 4) % WIDTH;
        if (x < PAN_BORDER || x >= WIDTH - PAN_BORDER) continue;
        if ([-1, 0, 1].some((c) => Math.abs(panOff[i + c] - restOff[i + c]) > PAN_MOVED)) continue;
        const extra = (panOff[i] - panOn[i]) - (restOff[i] - restOn[i]);
        worst = Math.max(worst, extra);
        if (extra > GHOST_CODES) ++count;
      }
      ghosts[at] = count;
      total += count;
    }
    results.pan = { ghosts, worst };
    if (total) fail(`pan: ${total} pixels darker than settled by more than ${GHOST_CODES} codes, worst ${worst}`);
  }

  // 7. Every other supported path darkens the crease and never brightens.
  for (const name of ['variant-4x', 'variant-atmosphere', 'variant-cascades', 'variant-target', 'variant-shaders']) {
    const on = read(dir, `${name}-on`), off = read(dir, `${name}-off`);
    let darker = 0, brighter = 0;
    for (let i = 0; i < on.length; i += 4) {
      const d = Math.max(off[i] - on[i], off[i + 1] - on[i + 1], off[i + 2] - on[i + 2]);
      const b = Math.max(on[i] - off[i], on[i + 1] - off[i + 1], on[i + 2] - off[i + 2]);
      if (d >= 3) ++darker;
      if (b > 1) ++brighter;
    }
    results[name] = { darker, brighter };
    if (darker < VARIANT_DARKER || brighter) fail(`${name}: ${darker} pixels darker, ${brighter} brighter`);
  }

  // 8. Refusals name both settings.
  {
    const refusals = JSON.parse(readFileSync(join(dir, 'refused.json'), 'utf8'));
    const wanted = {
      alternateRaster: ['Quality::ambientOcclusion', 'Quality::alternateRaster'],
      differentialMotion: ['Quality::ambientOcclusion', 'Quality::differentialMotion'],
      computeBend: ['Quality::ambientOcclusion', 'Quality::computeBend'],
      photometric: ['Quality::ambientOcclusion', 'Quality::photometric'],
      effects: ['Effects::ambientOcclusion', 'Quality::ambientOcclusion'],
    };
    for (const { case: name, message } of refusals)
      if (!wanted[name].every((word) => message.includes(word))) fail(`refused ${name}: "${message}"`);
    results.refused = refusals.length;
    if (refusals.length !== Object.keys(wanted).length) fail(`refused: ${refusals.length} cases`);
  }

  writeFileSync(join(dir, 'occlusion-results.json'), JSON.stringify(results, null, 1));
  console.log(JSON.stringify(results));
  if (failures.length) throw Error(`occlusion: ${failures.length} checks failed\n${failures.join('\n')}`);
  console.log('occlusion: open plane, crease, halo, direct, still, pan, variant and refusal checks passed');
}

// The same steps in Chromium WebGPU, captured from the canvas.
export async function captureOcclusion(player, out, serve) {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  try {
    const page = await browser.newPage({ viewport: { width: WIDTH, height: HEIGHT }, deviceScaleFactor: 1 });
    await open(page, '?occlusion');
    console.log('occlusion', JSON.stringify(await page.evaluate(() => window.ready)));
    const meta = await page.evaluate(() => window.occlusionDescribe());
    writeFileSync(join(out, 'occlusion.json'), JSON.stringify(meta));
    const shot = async (name) => writeFileSync(join(out, `${name}.png`), await page.locator('#view').screenshot());
    for (const [index, step] of meta.steps.entries()) {
      if (step.kind === 5) { // refused
        await page.evaluate((s) => window.occlusionDraw(s, 0), index);
        writeFileSync(join(out, 'refused.json'), JSON.stringify(await page.evaluate(() => window.occlusionRefusals())));
        continue;
      }
      for (let frame = 0; frame < step.frames; ++frame) {
        await page.evaluate(([s, f]) => window.occlusionDraw(s, f), [index, frame]);
        if (step.kind === 3) await shot(`${step.name}-${frame}`); // moving
      }
      if (step.kind !== 3) await shot(step.name);
    }
  } finally {
    await close();
  }
}
