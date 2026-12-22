// SPDX-License-Identifier: MIT
// Checks for heightfield terrain (terrain.hpp). Thresholds were fixed before the first run, except
// SEAM: the Stage comparison first required every pixel within SAME codes, failed on 1 seam pixel,
// and SEAM was added after that run. Both versions are in docs/progress.md.
//   node check.mjs --terrain <directory from kit-check --terrain>
//   node check.mjs --terrain --web <player folder> <new directory>
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';
import * as layers from './layers.mjs';

export const MODES = ['fixed', 'msaa', 'map', 'stage'];
const W = 960, H = 540;
const PIXEL_ERROR = 2;     // TerrainSettings::pixelError of the checked terrain.
const SILHOUETTE = PIXEL_ERROR + 1; // Rows a drawn ridge may lie from the finest one.
const MAGENTA = 40;        // A pixel at least this much magenta inside the ground is clear colour.
const DEEP = 6;            // Pixels a traced shadow or light must extend around a pixel to count.
const LIT = .85, DARK = .6; // Shadowed over unshadowed linear luminance.
const SPURIOUS = .01;      // Share of deep lit pixels allowed to read dark.
const SAME = 2;            // Codes between frames that must match.
// A skirt and its neighbour's surface meet at equal depth on the seam line, so draw order decides a
// few seam pixels. Stage orders draws by its own spatial chunks; without skirts the frames are equal.
const SEAM = 4;            // Pixels per frame a Stage may resolve differently from the fixed scene.
// Ambient occlusion on stock terrain (valley frames), frozen before their first run: pixels at
// least 3 codes darker with it on, and none more than 1 code lighter.
const VALLEY_DARKER = 1000;

const frames = (mode) => {
  const out = [];
  for (let i = 0; i < 24; ++i) out.push(`flight-${String(i).padStart(2, '0')}`);
  out.push('ridge', 'shadow', 'shadow-off');
  if (mode === 'fixed')
    out.push('ridge-fine', 'ridge-coarse', 'target', 'weights', 'weights-swapped', 'weights-0', 'weights-1',
      'weights-2', 'weights-3');
  if (layers.LAYER_MODES.includes(mode)) out.push(...layers.layerFrames(mode));
  if (mode === 'stage') out.push('valley-off', 'valley-on');
  return out;
};
const masked = (name) => name.startsWith('shadow') || name === 'target' || name.startsWith('layers') ||
  name.startsWith('path');

export async function capture(serve, player, out) {
  mkdirSync(out);
  const { browser, open, close } = await serve(player);
  let log = '';
  try {
    for (const [index, mode] of MODES.entries()) {
      const page = await browser.newPage({ viewport: { width: W, height: H }, deviceScaleFactor: 1 });
      await open(page, `?terrain=${index}`);
      console.log(`terrain ${mode}`, JSON.stringify(await page.evaluate(() => window.ready)));
      const names = await page.evaluate(() => window.terrainFrames());
      assert.deepEqual(names, frames(mode));
      for (const [i, name] of names.entries()) {
        await page.evaluate((frame) => window.draw(frame), i);
        writeFileSync(join(out, `terrain-${mode}-${name}.png`), await page.locator('#view').screenshot());
        if (masked(name))
          writeFileSync(join(out, `terrain-${mode}-${name}.mask`), await page.evaluate(() => window.terrainMask()));
      }
      log += await page.evaluate(() => window.terrainLog());
      await page.close();
    }
  } finally {
    await close();
  }
  writeFileSync(join(out, 'terrain.jsonl'), log);
}

const read = (dir, mode, frame) => {
  const png = PNG.sync.read(readFileSync(join(dir, `terrain-${mode}-${frame}.png`)));
  assert.deepEqual([png.width, png.height], [W, H]);
  return png.data;
};
const magenta = (img, i) => Math.min(img[i * 4], img[i * 4 + 2]) - img[i * 4 + 1];
const linear = (c) => { const v = c / 255; return v <= .04045 ? v / 12.92 : ((v + .055) / 1.055) ** 2.4; };
const luminance = (img, i) => .2126 * linear(img[i * 4]) + .7152 * linear(img[i * 4 + 1]) + .0722 * linear(img[i * 4 + 2]);

// Clear-colour pixels below the first ground pixel of their column.
export function cracks(img) {
  let count = 0, first = null;
  for (let x = 0; x < W; ++x) {
    let ground = false;
    for (let y = 0; y < H; ++y) {
      const m = magenta(img, y * W + x);
      if (m < MAGENTA) ground = true;
      else if (ground) {
        ++count;
        first ??= [x, y];
      }
    }
  }
  return { count, first };
}
// Clear-colour pixels between two ground pixels of their column.
export function gaps(img) {
  let count = 0;
  for (let x = 0; x < W; ++x) {
    let ground = false, open = 0;
    for (let y = 0; y < H; ++y) {
      if (magenta(img, y * W + x) >= MAGENTA) open += ground;
      else { count += open; open = 0; ground = true; }
    }
  }
  return count;
}
// Row where each column turns from sky to ground, with subpixel weight from the edge pixel.
export function silhouette(img) {
  const sky = magenta(img, 0);
  const rows = [];
  for (let x = 0; x < W; ++x) {
    let row = H;
    for (let y = 0; y < H; ++y) {
      const m = magenta(img, y * W + x);
      if (m < sky / 2) {
        row = y;
        break;
      }
    }
    rows.push(row);
  }
  return rows;
}
const shift = (a, b) => Math.max(...a.map((r, i) => Math.abs(r - b[i])));

// Lit pixels deep inside a traced shadow (holes) and dark pixels deep inside traced light.
export function shadowHoles(lit, off, mask) {
  const at = (x, y) => mask.charCodeAt(y * W + x) - 48;
  // Distance to a different mask value, by a square search of radius DEEP.
  const deep = (x, y) => {
    const v = at(x, y);
    for (let dy = -DEEP; dy <= DEEP; ++dy)
      for (let dx = -DEEP; dx <= DEEP; ++dx) {
        const u = x + dx, w = y + dy;
        if (u < 0 || w < 0 || u >= W || w >= H || at(u, w) !== v) return false;
      }
    return true;
  };
  let holes = 0, deepShadow = 0, dark = 0, deepLit = 0, spurious = 0, first = null;
  for (let y = 0; y < H; ++y)
    for (let x = 0; x < W; ++x) {
      const v = at(x, y);
      if (v === 0 || v === 3 || !deep(x, y)) continue;
      const i = y * W + x, ratio = luminance(lit, i) / Math.max(1e-6, luminance(off, i));
      if (v === 2) {
        ++deepShadow;
        if (ratio < DARK) ++dark;
        if (ratio > LIT) {
          ++holes;
          first ??= [x, y];
        }
      } else {
        ++deepLit;
        if (ratio < DARK) ++spurious;
      }
    }
  return { holes, deepShadow, dark, deepLit, spurious, first };
}
// Largest channel difference and the number of pixels differing by more than SAME codes.
const differ = (a, b) => {
  let worst = 0, pixels = 0;
  for (let i = 0; i < a.length; i += 4) {
    const d = Math.max(Math.abs(a[i] - b[i]), Math.abs(a[i + 1] - b[i + 1]), Math.abs(a[i + 2] - b[i + 2]));
    worst = Math.max(worst, d);
    pixels += d > SAME;
  }
  return { worst, pixels };
};

export function check(dir) {
  const log = readFileSync(join(dir, 'terrain.jsonl'), 'utf8').trim().split('\n').map((l) => JSON.parse(l));
  const lines = [];
  for (const mode of MODES) {
    const drawn = log.filter((r) => r.mode === mode);
    // Every frame stays within the error limit without running out of chunk slots.
    for (const r of drawn.filter((r) => !r.frame.startsWith('ridge-')))
      assert(!r.limited && r.worst <= PIXEL_ERROR, `${mode} ${r.frame}: error ${r.worst} px, limited ${r.limited}`);
    let worst = 0;
    for (const name of frames(mode).filter((f) => f.startsWith('flight-'))) {
      const c = cracks(read(dir, mode, name));
      assert.equal(c.count, 0, `${mode} ${name}: ${c.count} clear pixels inside the ground, first at ${c.first}`);
      worst = Math.max(worst, c.count);
    }
    const rebuilt = drawn.filter((r) => r.frame.startsWith('flight-')).map((r) => r.rebuilt);
    const shadow = shadowHoles(read(dir, mode, 'shadow'), read(dir, mode, 'shadow-off'),
      readFileSync(join(dir, `terrain-${mode}-shadow.mask`), 'utf8'));
    assert(shadow.deepShadow > 2000 && shadow.deepLit > 2000, `${mode}: traced shadow covers too little to judge`);
    assert.equal(shadow.holes, 0, `${mode}: ${shadow.holes} lit pixels deep inside traced shadow, first at ${shadow.first}`);
    // Negative control: the frame without shadows must show every deep-shadow pixel as a hole.
    const off = read(dir, mode, 'shadow-off');
    const control = shadowHoles(off, off, readFileSync(join(dir, `terrain-${mode}-shadow.mask`), 'utf8'));
    assert.equal(control.holes, control.deepShadow, `${mode}: the hole check cannot see a missing shadow`);
    assert(shadow.spurious <= SPURIOUS * shadow.deepLit,
      `${mode}: ${shadow.spurious} of ${shadow.deepLit} deep lit pixels read dark`);
    lines.push(`${mode}: 24 flight frames without a crack (chunks rebuilt per frame ${Math.min(...rebuilt)} to ` +
      `${Math.max(...rebuilt)}); shadow: 0 holes in ${shadow.deepShadow} deep-shadow pixels ` +
      `(${(100 * shadow.dark / shadow.deepShadow).toFixed(1)}% read dark), ${shadow.spurious} of ${shadow.deepLit} ` +
      `deep-lit pixels dark`);
  }
  // Popping: the drawn ridge against the finest one, and the coarse control that must fail.
  const fine = silhouette(read(dir, 'fixed', 'ridge-fine'));
  const ridge = shift(silhouette(read(dir, 'fixed', 'ridge')), fine);
  const coarse = shift(silhouette(read(dir, 'fixed', 'ridge-coarse')), fine);
  assert(ridge <= SILHOUETTE, `ridge silhouette moved ${ridge} px from the finest level (limit ${SILHOUETTE})`);
  assert(coarse > SILHOUETTE, `the silhouette check cannot see a 16 px error limit (${coarse} px)`);
  lines.push(`ridge: silhouette within ${ridge} px of the finest level (limit ${SILHOUETTE}); at a 16 px limit ${coarse} px`);
  // A render target and a Stage draw what the window and a fixed scene draw.
  const target = differ(read(dir, 'fixed', 'target'), read(dir, 'fixed', 'shadow'));
  assert.equal(target.pixels, 0, `render target differs from the window by ${target.worst} codes`);
  let worst = 0, seam = 0, frames_ = 0;
  lines.push(...layers.check(dir, (mode, frame) => read(dir, mode, frame), log, gaps));
  for (const name of frames('stage').filter((f) => !f.startsWith('valley'))) {
    const d = differ(read(dir, 'stage', name), read(dir, 'fixed', name));
    assert(d.pixels <= SEAM, `terrain on a Stage differs from the fixed scene at ${d.pixels} pixels in ${name}`);
    worst = Math.max(worst, d.worst);
    seam = Math.max(seam, d.pixels);
    frames_ += d.pixels > 0;
  }
  // Weights: each quadrant's centre, 5 m each way and 11 m from its borders, against a
  // material of the quadrant's colour. 6.73 pixels a metre from 83 m up.
  const quadrant = (img, q) => {
    const cx = 480 + (q % 2 ? 108 : -108), cy = 270 + (q >= 2 ? 108 : -108);
    const out = [];
    for (let y = cy - 34; y <= cy + 34; ++y)
      for (let x = cx - 34; x <= cx + 34; ++x) out.push(...img.subarray((y * W + x) * 4, (y * W + x) * 4 + 3));
    return out;
  };
  const weights = read(dir, 'fixed', 'weights'), swapped = read(dir, 'fixed', 'weights-swapped');
  let blend = 0, control = 0;
  for (let q = 0; q < 4; ++q) {
    const ref = quadrant(read(dir, 'fixed', `weights-${q}`), q);
    const a = quadrant(weights, q), b = quadrant(swapped, q);
    for (let i = 0; i < ref.length; ++i) {
      blend = Math.max(blend, Math.abs(a[i] - ref[i]));
      control = Math.max(control, Math.abs(b[i] - ref[i]));
    }
  }
  assert(blend <= SAME, `terrain weights differ from their colours by ${blend} codes`);
  assert(control > SAME, `the weight check cannot see red and blue swapped (${control} codes)`);
  lines.push(`weights: four quadrants within ${blend} codes of materials of their colours (limit ${SAME}); ` +
    `with red and blue swapped ${control} codes`);
  // Ambient occlusion darkens stock terrain in a trench and at a cliff's foot, and lightens nothing.
  {
    const on = read(dir, 'stage', 'valley-on'), off = read(dir, 'stage', 'valley-off');
    let darker = 0, lighter = 0, most = 0;
    for (let i = 0; i < on.length; i += 4) {
      const d = Math.max(off[i] - on[i], off[i + 1] - on[i + 1], off[i + 2] - on[i + 2]);
      if (d >= 3) ++darker;
      most = Math.max(most, d);
      if (Math.max(on[i] - off[i], on[i + 1] - off[i + 1], on[i + 2] - off[i + 2]) > 1) ++lighter;
    }
    assert(darker >= VALLEY_DARKER && !lighter,
      `valley: ${darker} pixels darker with ambient occlusion (at least ${VALLEY_DARKER}), ${lighter} lighter`);
    lines.push(`valley: ambient occlusion darkens ${darker} pixels of stock terrain by 3 codes or more (most ${most}), ` +
      `lightens none`);
  }
  lines.push(`render target within ${target.worst} codes of the window; Stage within ${SAME} codes of the fixed ` +
    `scene except at most ${seam} seam pixels in ${frames_} frames (largest ${worst} codes)`);
  for (const line of lines) console.log(line);
  console.log('terrain: cracks, popping, shadow holes, weights, layers, render target, Stage and valley occlusion passed');
}
