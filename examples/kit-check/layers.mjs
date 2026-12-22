// SPDX-License-Identifier: MIT
// Checks for textured terrain layers (layers.hpp, terrain.hpp). Thresholds were fixed before the
// first run. Called from terrain.mjs on the same capture directory. One definition changed after
// it: path contrast was first the sand's luminance minus the path's. On the hills the sand itself
// is 28% darker at 60 m than at 10 m (slope and fog), so that measure failed at 0.62 for a reason
// that is not the path; it is now Weber contrast, 1 - path / sand. docs/progress.md has both.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';

export const LAYER_MODES = ['fixed', 'msaa', 'map'];
const SAME = 2;      // SDR codes between a layer and the stock material, and between blend and reference.
const KEEP = .7;     // Share of the near contrast a 1 m path keeps at 60 m.
const STEP = .1;     // Largest change of that share between neighbouring flight frames.
const PATHS = 12;    // Flight frames.
const NEAR = 1, FAR = 6; // Distance bands of 10 m: 5 to 15 m and 55 to 65 m.

export const layerFrames = (mode) => {
  const out = ['layers-solo', 'layers-stock-0', 'layers-stock-1', 'layers-stock-2', 'layers-stock-3',
    'layers-blend', 'layers-blend-0', 'layers-blend-1', 'layers-blend-2', 'layers-blend-3'];
  if (mode === 'fixed') {
    out.push('layers-swapped', 'layers-flipped', 'layers-blend-fine', 'layers-blend-coarse');
    for (const stem of ['path-', 'path-vertex-'])
      for (let i = 0; i < PATHS; ++i) out.push(`${stem}${String(i).padStart(2, '0')}`);
  }
  return out;
};

const linear = (c) => { const v = c / 255; return v <= .04045 ? v / 12.92 : ((v + .055) / 1.055) ** 2.4; };
const luminance = (img, p) => .2126 * linear(img[p * 4]) + .7152 * linear(img[p * 4 + 1]) + .0722 * linear(img[p * 4 + 2]);

// Largest channel difference over the pixels whose mask is `region`, and how many exceed SAME.
const compare = (a, b, mask, region) => {
  let worst = 0, over = 0, count = 0;
  for (let p = 0; p < mask.length; ++p) {
    if (mask[p] !== region) continue;
    ++count;
    const i = p * 4;
    const d = Math.max(Math.abs(a[i] - b[i]), Math.abs(a[i + 1] - b[i + 1]), Math.abs(a[i + 2] - b[i + 2]));
    worst = Math.max(worst, d);
    over += d > SAME;
  }
  return { worst, over, count };
};

// Weber contrast of the paths against the sand in one 10 m band: 1 - path / sand, from mean
// linear luminance. Lighting that scales both alike leaves it unchanged.
export function contrast(img, mask, band) {
  let path = 0, paths = 0, sand = 0, sands = 0;
  const p0 = 'a'.charCodeAt(0) + band, s0 = 'A'.charCodeAt(0) + band;
  for (let p = 0; p < mask.length; ++p) {
    const m = mask.charCodeAt(p);
    if (m === p0) { path += luminance(img, p); ++paths; }
    else if (m === s0) { sand += luminance(img, p); ++sands; }
  }
  assert(paths > 50 && sands > 50, `too few path (${paths}) or sand (${sands}) pixels in band ${band}`);
  return 1 - (path / paths) / (sand / sands);
}

export function check(dir, read, log, gaps) {
  const lines = [];
  const mask = (mode, frame) => readFileSync(join(dir, `terrain-${mode}-${frame}.mask`), 'utf8');
  for (const mode of LAYER_MODES) {
    // Each layer alone, and the slope in paving, against the stock material with the same maps.
    const solo = read(mode, 'layers-solo'), regions = mask(mode, 'layers-solo');
    let worst = 0;
    for (let k = 0; k < 4; ++k) {
      const d = compare(solo, read(mode, `layers-stock-${k}`), regions, String(k + 1));
      assert(d.count > 2000, `${mode}: layer ${k} covers ${d.count} pixels`);
      assert(d.worst <= SAME, `${mode}: layer ${k} alone differs from the stock material by ${d.worst} codes`);
      worst = Math.max(worst, d.worst);
    }
    const slope = compare(solo, read(mode, 'layers-stock-0'), regions, '6');
    assert(slope.count > 20000, `${mode}: the slope covers ${slope.count} pixels`);
    assert(slope.worst <= SAME, `${mode}: the slope differs from the stock material by ${slope.worst} codes`);
    // Plain layers blended by quadrant weights against one colour a quadrant.
    const blendMask = mask(mode, 'layers-blend');
    const levels = (frame) => log.find((r) => r.mode === mode && r.frame === frame).levels;
    let blend = 0;
    const variants = mode === 'fixed' ? ['layers-blend-fine', 'layers-blend', 'layers-blend-coarse'] : ['layers-blend'];
    for (const frame of variants)
      for (let q = 0; q < 4; ++q) {
        const d = compare(read(mode, frame), read(mode, `layers-blend-${q}`), blendMask, String(q + 1));
        assert(d.count > 2000, `${mode}: quadrant ${q} covers ${d.count} pixels`);
        assert(d.worst <= SAME, `${mode} ${frame}: quadrant ${q} differs from its blend by ${d.worst} codes`);
        blend = Math.max(blend, d.worst);
      }
    // At 4x samples a layer weight can pass zero at a triangle's edge. It must not cut the ground.
    for (const frame of ['layers-solo', 'layers-blend']) {
      const open = gaps(read(mode, frame));
      assert.equal(open, 0, `${mode} ${frame}: the background shows through the ground at ${open} pixels`);
    }
    let shown = 'level ' + Math.log2(levels('layers-blend'));
    if (mode === 'fixed') {
      const all = variants.map((f) => levels(f));
      assert.deepEqual(all, [1, 2, 4], `the blend frames drew levels ${all}, not 0, 1 and 2`);
      shown = 'levels 0, 1 and 2';
      // Controls: two layers swapped, and every normal map's green channel flipped.
      const swapped = read(mode, 'layers-swapped');
      const control = [0, 1].map((k) => compare(swapped, read(mode, `layers-stock-${k}`), regions, String(k + 1)).worst);
      assert(Math.min(...control) > SAME, `the layer check cannot see layers 0 and 1 swapped (${control} codes)`);
      const flipped = compare(read(mode, 'layers-flipped'), read(mode, 'layers-stock-0'), regions, '6');
      assert(flipped.worst > SAME, `the slope check cannot see a flipped normal map (${flipped.worst} codes)`);
      lines.push(`layers ${mode}: controls fail as they must: layers 0 and 1 swapped ${control.join(' and ')} codes, ` +
        `normal maps flipped ${flipped.worst} codes at ${flipped.over} slope pixels`);
    }
    lines.push(`layers ${mode}: each layer alone within ${worst} codes of the stock material (limit ${SAME}), the ` +
      `25 degree slope within ${slope.worst}; blend quadrants within ${blend} codes at ${shown}`);
  }
  // The paths: contrast at 60 m against 10 m in every flight frame, and no step between frames.
  const share = (stem) => {
    const out = [];
    for (let i = 0; i < PATHS; ++i) {
      const frame = `${stem}${String(i).padStart(2, '0')}`;
      const img = read('fixed', frame), m = mask('fixed', frame);
      out.push(contrast(img, m, FAR) / contrast(img, m, NEAR));
    }
    return out;
  };
  const kept = share('path-'), vertex = share('path-vertex-');
  const steps = kept.slice(1).map((v, i) => Math.abs(v - kept[i]));
  const rebuilt = log.filter((r) => r.mode === 'fixed' && /^path-\d/.test(r.frame)).slice(1).map((r) => r.rebuilt);
  assert(rebuilt.some((n) => n > 0), 'no chunk changed level during the path flight');
  assert(Math.min(...kept) >= KEEP, `a 1 m path at 60 m keeps ${Math.min(...kept).toFixed(2)} of its near contrast`);
  assert(Math.max(...steps) <= STEP, `the path contrast at 60 m steps by ${Math.max(...steps).toFixed(3)} between frames`);
  assert(Math.min(...vertex) < KEEP, `the path check cannot see vertex-colour weights (${Math.min(...vertex).toFixed(2)})`);
  const flip = log.find((r) => r.mode === 'fixed' && r.frame === 'layers-flipped');
  lines.push(`layers: a 1 m path at 60 m keeps ${Math.min(...kept).toFixed(2)} to ${Math.max(...kept).toFixed(2)} of its ` +
    `contrast at 10 m (limit ${KEEP}), steps at most ${Math.max(...steps).toFixed(3)} between frames while ` +
    `${rebuilt.reduce((a, b) => a + b, 0)} chunks changed; as vertex colours ${Math.min(...vertex).toFixed(2)} to ` +
    `${Math.max(...vertex).toFixed(2)}`);
  lines.push(`layers: first upload ${(flip.layerBytes / 1048576).toFixed(2)} MiB for four materials; replacing the ` +
    `yard's four layers sends ${(flip.flipBytes / 1048576).toFixed(2)} MiB in ${flip.flipMs.toFixed(1)} ms (indicative)`);
  return lines;
}
