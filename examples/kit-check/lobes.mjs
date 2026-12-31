// SPDX-License-Identifier: MIT
// Material lobe frames against the CPU references kit-check --lobes writes next to them.
// Limits frozen in the S6 brief: mean error at most 3 SDR codes per sphere, no black (NaN)
// pixels, the furnace at most 1.02 times the background, slab edges within 2 px of Snell and
// the slab tint within 5%. Each check also runs on a negative control that must fail.
// Added in S6 fix round 1, before any run: each sphere also within 0.5 codes on average, so a
// small shader-only fault fails (the frozen 3 codes let a view-only sheen fault through at
// 0.91); transmissive shadows within 0.1 of 1 - transmission x (1 - metallic) (in fix round 2:
// binary, none below 0.5 and full from 0.5, within 0.1 of that); a moving host
// shader on a lobed material draws the same bytes as without the lobes; and the glass pane
// shows the moved silhouette within 1 px; the globe within 3 codes of the bounded offset.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';
import { eyes } from './eye.mjs';
import { hair } from './hair.mjs';
import { scatter } from './scatter.mjs';

const ROWS = ['row', 'row-4x', 'row-pages', 'row-target', 'row-output', 'row-off', 'row-blend', 'row-cutout',
  'row-cascades', 'row-maps', 'row-exposure-dim', 'row-exposure-bright', 'row-hdr', 'row-resized'];
// Negative controls for automatic exposure: glass showing the scene behind it without the gain.
const EXPOSURE_CONTROLS = ['row-exposure-dim', 'row-exposure-bright'];
// Negative controls for the lobe maps, compared with the row-maps reference: each must miss.
const MAP_CONTROLS = { 'row-maps-swapped': ['thin', 'sheen', 'specular', 'all'], 'row-maps-flipped': ['anisotropy', 'all'] };
const SHADOWS = ['shadow', 'shadow-pages', 'shadow-cascades', 'shadow-off'];
export const STEPS = [...ROWS, ...Object.keys(MAP_CONTROLS), 'furnace', 'slab', 'slab-4x', 'globe', 'globe-resized', ...SHADOWS, 'host-plain', 'host-stock', 'host-bare',
  'host-flat'];
// Lobes on a layered terrain (lobe-terrain.hpp), added in the S6 final merge round. Frozen
// before the first run: the four spheres within the row bounds above against the row
// reference; the terrain away from every object and shadow within GROUND codes of the terrain
// drawn alone with lobes off (the terrain check's own SAME); the clear pane within GROUND codes
// of the frame without it, 4 px in from its edges, also in fog; the draw order as named; lobed
// casters shadow the terrain like the stock sphere (within 0.1), glass and pane not at all
// (within 0.1 of none); the ridge leaves every sphere at most RIDGE of its unshadowed light.
// Controls: the pane tinted to 85%, the terrain moved 15 m, and the fog frame against the
// unfogged one, must each miss GROUND. The first pane control, the stock 4% reflectance, came
// within 2 codes (mean 1.65) on D3D12 and could not fail: the tint replaced it after that run.
const GROUND = 2, RIDGE = 0.6;
const GROUND_BALLS = ['stock', 'sheen', 'anisotropy', 'specular'];
const VARIANTS = [];
for (const order of ['terrain-first', 'lobed-first'])
  for (const samples of ['', '-4x'])
    for (const sun of ['', '-cascades']) VARIANTS.push({ order, name: `ground-${order}${samples}${sun}` });
export const GROUND_STEPS = [...VARIANTS.flatMap(({ name }) => [name, `${name}-bare`, `${name}-alone`]),
  'ground-pane-tinted', 'ground-fog', 'ground-fog-bare', 'ground-fog-cascades', 'ground-fog-cascades-bare',
  'ground-fog-4x', 'ground-fog-4x-bare', 'ground-fog-pages', 'ground-fog-pages-bare', 'ground-density', 'ground-density-bare', 'ground-shadows', 'ground-shadows-alone', 'ground-ridge',
  'ground-ridge-flat'];
// Mean codes per sphere: the frozen limit and the tighter one added in fix round 1.
// Added in fix round 2: the sheen sphere within 0.2 codes, which the sheen terminator without
// its softening misses (0.32 to 0.33 codes in every row but the blended one).
const FROZEN = 3, TIGHT = 0.5, SHEEN = 0.2;
const BALLS = ['stock', 'sheen', 'anisotropy', 'specular', 'thin', 'volume', 'all'];

export function readPpm(path) {
  const bytes = readFileSync(path);
  const text = bytes.subarray(0, 32).toString('latin1');
  const [magic, width, height, max] = text.split(/\s+/);
  assert.equal(magic, 'P6');
  assert.equal(max, '255');
  const start = text.indexOf('255') + 4;
  return { width: +width, height: +height, rgb: bytes.subarray(start) };
}
export function readImage(path) {
  const png = PNG.sync.read(readFileSync(path));
  const rgb = Buffer.alloc(png.width * png.height * 3);
  for (let i = 0; i < png.width * png.height; ++i)
    for (let c = 0; c < 3; ++c) rgb[i * 3 + c] = png.data[i * 4 + c];
  return { width: png.width, height: png.height, rgb };
}
// Display code back to exposed scene radiance: inverse sRGB, then inverse Reinhard.
const linear = (code) => {
  const x = code / 255;
  const mapped = x <= 0.04045 ? x / 12.92 : ((x + 0.055) / 1.055) ** 2.4;
  return mapped / Math.max(1e-6, 1 - mapped);
};

// Mean absolute error in codes per masked sphere, and black pixels where the reference is not.
export function compare(gpu, reference, mask) {
  const sums = new Map();
  for (let i = 0; i < mask.width * mask.height; ++i) {
    const ball = mask.rgb[i * 3];
    if (!ball || mask.rgb[i * 3 + 1]) continue;
    const entry = sums.get(ball) ?? { error: 0, count: 0, black: 0 };
    let dark = true, bright = false;
    for (let c = 0; c < 3; ++c) {
      entry.error += Math.abs(gpu.rgb[i * 3 + c] - reference.rgb[i * 3 + c]);
      dark &&= gpu.rgb[i * 3 + c] === 0;
      bright ||= reference.rgb[i * 3 + c] > 10;
    }
    entry.count += 3;
    if (dark && bright) ++entry.black;
    sums.set(ball, entry);
  }
  return [...sums].sort((a, b) => a[0] - b[0]).map(([ball, e]) => ({ ball: BALLS[ball - 1], mean: e.error / e.count, black: e.black }));
}

function furnace(gpu, mask, background) {
  const worst = new Map();
  for (let i = 0; i < mask.width * mask.height; ++i) {
    const ball = mask.rgb[i * 3];
    if (!ball || !mask.rgb[i * 3 + 1]) continue;
    for (let c = 0; c < 3; ++c)
      worst.set(ball, Math.max(worst.get(ball) ?? 0, linear(gpu.rgb[i * 3 + c]) / background));
  }
  return worst;
}

// Light-dark transitions along a row of the slab, to a fraction of a pixel.
function crossings(image, y, from, to, channel = 1) {
  const lum = (x) => image.rgb[(y * image.width + x) * 3 + channel];
  const out = [];
  let lo = 255, hi = 0;
  for (let x = from; x < to; ++x) [lo, hi] = [Math.min(lo, lum(x)), Math.max(hi, lum(x))];
  const mid = (lo + hi) / 2;
  for (let x = from; x + 1 < to; ++x) {
    const a = lum(x) - mid, b = lum(x + 1) - mid;
    if ((a < 0) !== (b < 0)) out.push(x + a / (a - b));
  }
  return out;
}
function displacement(gpu, edges) {
  let worst = 0, matched = 0;
  for (const row of edges) {
    if (row.x.length < 2) continue;
    const found = crossings(gpu, row.y, Math.floor(row.x[0]) - 12, Math.ceil(row.x.at(-1)) + 12);
    for (const x of row.x) {
      const near = Math.min(...found.map((f) => Math.abs(f - x)));
      worst = Math.max(worst, near);
      ++matched;
    }
  }
  return { worst, matched };
}
function tint(gpu, reference, mask) {
  const ratio = [0, 0, 0];
  let count = 0;
  const w = mask.width;
  for (let y = 3; y < mask.height - 3; ++y)
    for (let x = 3; x < w - 3; ++x) {
      const i = y * w + x;
      if (!mask.rgb[i * 3] || reference.rgb[i * 3 + 1] < 100) continue;
      let flat = true; // Away from edges: a uniform 7 x 7 reference neighbourhood.
      for (let dy = -3; dy <= 3 && flat; ++dy)
        for (let dx = -3; dx <= 3 && flat; ++dx)
          flat = Math.abs(reference.rgb[(i + dy * w + dx) * 3 + 1] - reference.rgb[i * 3 + 1]) <= 2;
      if (!flat) continue;
      for (let c = 0; c < 3; ++c) ratio[c] += linear(gpu.rgb[i * 3 + c]) / linear(reference.rgb[i * 3 + c]);
      ++count;
    }
  return { ratio: ratio.map((r) => r / count), count };
}

// Shadow strength per caster: 1 - floor in its shadow core / lit floor, in linear radiance.
export function strengths(image, mask) {
  const sums = new Map();
  let lit = 0, count = 0;
  for (let i = 0; i < mask.width * mask.height; ++i) {
    const value = linear(image.rgb[i * 3 + 1]);
    if (mask.rgb[i * 3 + 1]) {
      lit += value;
      ++count;
    } else if (mask.rgb[i * 3]) {
      const e = sums.get(mask.rgb[i * 3]) ?? { sum: 0, count: 0 };
      e.sum += value;
      ++e.count;
      sums.set(mask.rgb[i * 3], e);
    }
  }
  const floor = lit / count;
  return { floor, count, casters: [...sums].sort((a, b) => a[0] - b[0]).map(([, e]) => ({ strength: 1 - e.sum / e.count / floor, count: e.count })) };
}
function shadows(read, ref, references) {
  const lines = [];
  const expected = JSON.parse(readFileSync(join(references, 'yard.json'), 'utf8')).casters;
  const mask = ref('yard.mask');
  const worst = (got, key) => Math.max(...got.casters.map((c, i) => Math.abs(c.strength - expected[i][key])));
  for (const step of SHADOWS) {
    const got = strengths(read(step), mask);
    const key = step === 'shadow-off' ? 'off' : 'lobes';
    lines.push(`${step}: shadow strength ` + got.casters.map((c, i) => `${expected[i].name} ${c.strength.toFixed(3)} ` +
      `(expected ${expected[i][key]}, ${c.count} px)`).join(', ') + ` over ${got.count} lit floor pixels`);
    assert(got.count > 1000 && got.casters.length === expected.length && got.casters.every((c) => c.count > 50),
      `${step}: too few floor pixels`);
    assert(worst(got, key) <= 0.1, `${step}: a shadow strength is ${worst(got, key).toFixed(3)} from ${key}`);
    if (key === 'lobes') {
      // Negative controls: glass as opaque (lobes off), every transmissive caster without a
      // shadow (round 1) and the partial shadow 1 - t(1 - m) of the fix-round-1 dither.
      assert(worst(got, 'off') > 0.1, `${step}: negative control passed, shadows ignore transmission`);
      assert(worst(got, 'before') > 0.1, `${step}: negative control passed, transmissive casters cast nothing`);
      assert(worst(got, 'partial') > 0.1, `${step}: negative control passed, the shadow is partial, not binary`);
    } else assert(worst(got, 'lobes') > 0.1, `${step}: negative control passed, lobes off matches lobes on`);
  }
  return lines;
}
// The wave ball has lobes and a moving host shader. It must draw the same bytes as with the
// lobes cleared, and the glass pane in front must show its moved silhouette.
function hosted(read) {
  const lines = [];
  const lobed = read('shadow'), plain = read('host-plain'), stock = read('host-stock');
  const bare = read('host-bare'), flat = read('host-flat');
  const differ = (a, b, limit = 0) => {
    let n = 0;
    for (let i = 0; i < a.rgb.length; ++i) n += Math.abs(a.rgb[i] - b.rgb[i]) > limit;
    return n;
  };
  const same = differ(lobed, plain), control = differ(lobed, stock);
  lines.push(`host shader with lobes against without: ${same} differing bytes (negative control, ` +
    `stock lobes instead of the host shader: ${control})`);
  assert.equal(same, 0, 'a moving host shader with lobes draws differently from the same shader without them');
  assert(control > 1000, 'negative control passed, the host shader and the lobes draw alike');
  // The pane: on each row, its extent is where it tints the frame. Inside it, every light-dark
  // crossing of the frame without the pane must have one within 1 px through the pane.
  const extent = (y) => {
    let first = -1, last = -1;
    for (let x = 0; x < bare.width; ++x) {
      const i = (y * bare.width + x) * 3;
      if (Math.abs(lobed.rgb[i + 1] - bare.rgb[i + 1]) > 8) [first, last] = [first < 0 ? x : first, x];
    }
    return [first + 4, last - 4];
  };
  const rows = (a, b) => {
    let worst = 0, matched = 0;
    for (let y = 0; y < bare.height; y += 2) {
      const [x0, x1] = extent(y);
      if (x1 - x0 < 24) continue;
      // Red, which the pane's tint leaves almost unchanged.
      const p = crossings(a, y, x0, x1, 0), q = crossings(b, y, x0, x1, 0);
      for (const x of q) {
        worst = Math.max(worst, Math.min(Infinity, ...p.map((f) => Math.abs(f - x))));
        ++matched;
      }
    }
    return { worst, matched };
  };
  const through = rows(lobed, bare), moved = rows(flat, bare);
  lines.push(`pane over the moving surface: ${through.matched} crossings within ${through.worst.toFixed(2)} px of ` +
    `the frame without the pane (negative control, surface not moved: ${moved.worst.toFixed(2)} px)`);
  assert(through.matched >= 20 && through.worst <= 1, `the pane shows the moved surface ${through.worst} px away`);
  assert(moved.worst > 1, 'negative control passed, the surface does not move');
  return lines;
}

// Largest channel difference and pixel count where the mask's channel holds `value`.
function worstWhere(a, b, mask, channel, value) {
  let worst = 0, count = 0;
  for (let i = 0; i < mask.width * mask.height; ++i) {
    if (mask.rgb[i * 3 + channel] !== value) continue;
    ++count;
    for (let c = 0; c < 3; ++c) worst = Math.max(worst, Math.abs(a.rgb[i * 3 + c] - b.rgb[i * 3 + c]));
  }
  return { worst, count };
}
const radiance = (img, i) => (linear(img.rgb[i * 3]) + linear(img.rgb[i * 3 + 1]) + linear(img.rgb[i * 3 + 2])) / 3;
function ground(read, ref, references) {
  const lines = [];
  const order = JSON.parse(readFileSync(join(references, 'ground.json'), 'utf8'));
  const masks = { 'terrain-first': ref('ground-terrain-first.mask'), 'lobed-first': ref('ground-lobed-first.mask') };
  const rowMask = ref('row.mask'), rowRef = ref('row');
  const balls = (step) => compare(read(step), rowRef, rowMask).filter((r) => GROUND_BALLS.includes(r.ball));
  const spheres = (step) => {
    const results = balls(step);
    assert.equal(results.length, GROUND_BALLS.length, `${step}: a sphere is missing from the mask`);
    for (const r of results) {
      assert(r.mean <= FROZEN && r.mean <= TIGHT, `${step}: ${r.ball} is ${r.mean.toFixed(2)} codes from the CPU reference`);
      if (r.ball === 'sheen') assert(r.mean <= SHEEN, `${step}: sheen is ${r.mean.toFixed(2)} codes, over ${SHEEN}`);
      assert.equal(r.black, 0, `${step}: ${r.ball} has ${r.black} black pixels`);
    }
    return results.map((r) => `${r.ball} ${r.mean.toFixed(2)}`).join(', ');
  };
  // The order the queue sorts: flags bit 1 is terrain first.
  for (const o of order) {
    const first = (o.flags & 1) === 1;
    if (o.flags & 16 && !(o.flags & 1024)) // Not the overhead view of the shadows.
      assert(first ? o.terrain < o.nearest : o.terrain > o.farthest,
        `flags ${o.flags}: terrain depth ${o.terrain} against spheres ${o.nearest} to ${o.farthest}`);
  }
  for (const { order: o, name } of VARIANTS) {
    const mask = masks[o];
    const full = read(name), bare = read(`${name}-bare`), alone = read(`${name}-alone`);
    const pane = worstWhere(full, bare, mask, 0, 50), seen = worstWhere(full, bare, mask, 2, 1);
    const terrain = worstWhere(full, alone, mask, 0, 60), terrainBare = worstWhere(bare, alone, mask, 0, 60);
    lines.push(`${name}: spheres ${spheres(name)}; without the pane ${spheres(`${name}-bare`)}; pane within ` +
      `${pane.worst} codes over ${pane.count} px; terrain within ${terrain.worst} and ${terrainBare.worst} codes of ` +
      `the terrain alone over ${terrain.count} px`);
    assert(pane.count > 2000 && seen.count > 20000, `${name}: the pane covers ${pane.count} px`);
    assert(pane.worst <= GROUND, `${name}: through the pane ${pane.worst} codes from the frame without it`);
    assert(terrain.count > 20000, `${name}: the terrain region covers ${terrain.count} px`);
    assert(terrain.worst <= GROUND && terrainBare.worst <= GROUND,
      `${name}: the terrain is ${Math.max(terrain.worst, terrainBare.worst)} codes from the terrain alone`);
  }
  const mask = masks['terrain-first'];
  const reflecting = worstWhere(read('ground-pane-tinted'), read('ground-terrain-first-bare'), mask, 0, 50);
  const moved = worstWhere(read('ground-terrain-first-alone'), read('ground-lobed-first-alone'), mask, 0, 60);
  lines.push(`negative controls: the pane tinted to 85% ${reflecting.worst} codes, the terrain moved 15 m ` +
    `${moved.worst} codes`);
  assert(reflecting.worst > GROUND, 'negative control passed: the pane check cannot see a tinted pane');
  assert(moved.worst > GROUND, 'negative control passed: the terrain check cannot see the terrain moved');
  // Fog: what the clear pane shows must equal the fogged frame without it.
  const fog = read('ground-fog'), fogBare = read('ground-fog-bare');
  const fogPane = worstWhere(fog, fogBare, mask, 0, 50);
  const clearAir = worstWhere(fogBare, read('ground-terrain-first-bare'), mask, 0, 60);
  lines.push(`ground-fog: spheres ${balls('ground-fog').map((r) => `${r.ball} ${r.mean.toFixed(2)}`).join(', ')} ` +
    `(against the unfogged reference, not bounded); pane within ${fogPane.worst} codes of the fogged frame without ` +
    `it over ${fogPane.count} px (negative control, fog against none on the terrain: ${clearAir.worst} codes)`);
  assert(fogPane.count > 2000 && fogPane.worst <= GROUND, `ground-fog: through the pane ${fogPane.worst} codes`);
  // Added after the first runs, with the same limit: fog lit through the sun cascades.
  const cascaded = worstWhere(read('ground-fog-cascades'), read('ground-fog-cascades-bare'), mask, 0, 50);
  lines.push(`ground-fog-cascades: pane within ${cascaded.worst} codes of the fogged frame without it over ${cascaded.count} px`);
  assert(cascaded.count > 2000 && cascaded.worst <= GROUND, `ground-fog-cascades: through the pane ${cascaded.worst} codes`);
  assert(clearAir.worst > GROUND, 'negative control passed: the fog frame shows no fog');
  // Added in the GPU skinning round, with the same limit: fog at 4 samples and with a local
  // light's shadow pages, and Lighting::fogDensity, with its own control.
  for (const step of ['ground-fog-4x', 'ground-fog-pages', 'ground-density']) {
    const seen = worstWhere(read(step), read(`${step}-bare`), mask, 0, 50);
    lines.push(`${step}: pane within ${seen.worst} codes of the frame without it over ${seen.count} px`);
    assert(seen.count > 2000 && seen.worst <= GROUND, `${step}: through the pane ${seen.worst} codes`);
  }
  const thinAir = worstWhere(read('ground-density-bare'), read('ground-terrain-first-bare'), mask, 0, 60);
  lines.push(`ground-density: negative control, distance fog against none on the terrain: ${thinAir.worst} codes`);
  assert(thinAir.worst > GROUND, 'negative control passed: the distance fog frame shows no fog');
  for (const r of balls('ground-fog')) assert.equal(r.black, 0, `ground-fog: ${r.ball} has black pixels`);
  // Shadows on the terrain, from above: 1 - shadow core / the same pixels, terrain alone.
  const above = ref('ground-shadows.mask');
  const strength = (img, base, core) => {
    let a = 0, b = 0, n = 0;
    for (let i = 0; i < above.width * above.height; ++i)
      if (above.rgb[i * 3 + 1] === 70 + core) [a, b, n] = [a + radiance(img, i), b + radiance(base, i), n + 1];
    return { strength: 1 - a / b, count: n };
  };
  const casters = [...GROUND_BALLS, 'globe', 'pane'].map((name, k) => ({ name, ...strength(read('ground-shadows'), read('ground-shadows-alone'), k) }));
  lines.push('ground-shadows, shadow strength on the terrain: ' + casters.map((c) => `${c.name} ${c.strength.toFixed(3)} (${c.count} px)`).join(', '));
  for (const c of casters) {
    assert(c.count > 50, `${c.name}: its shadow core covers ${c.count} px`);
    const expected = c.name === 'globe' || c.name === 'pane' ? 0 : casters[0].strength;
    assert(Math.abs(c.strength - expected) <= 0.1, `${c.name} shadows the terrain at ${c.strength.toFixed(3)}, not ${expected.toFixed(3)}`);
  }
  assert(casters[0].strength > 0.3, `the stock sphere shadows the terrain only at ${casters[0].strength.toFixed(3)}`);
  // The terrain's ridge on the spheres: light kept per sphere.
  const kept = (img, base) => {
    const sums = new Map();
    for (let i = 0; i < rowMask.width * rowMask.height; ++i) {
      const ball = rowMask.rgb[i * 3];
      if (!ball || ball > 4 || rowMask.rgb[i * 3 + 1]) continue;
      const e = sums.get(ball) ?? [0, 0];
      sums.set(ball, [e[0] + radiance(img, i), e[1] + radiance(base, i)]);
    }
    return [...sums].sort((a, b) => a[0] - b[0]).map(([ball, [a, b]]) => ({ ball: BALLS[ball - 1], kept: a / b }));
  };
  const ridged = kept(read('ground-ridge'), read('ground-ridge-flat'));
  lines.push('ground-ridge, light the spheres keep behind the ridge: ' + ridged.map((r) => `${r.ball} ${r.kept.toFixed(3)}`).join(', '));
  for (const r of ridged) assert(r.kept <= RIDGE, `ground-ridge: ${r.ball} keeps ${r.kept.toFixed(3)} of its light`);
  return lines;
}

// GPU skinning with lobes (lobe-skin.hpp). Bounds frozen before the first run of this check:
// a. the sheen and anisotropic spheres within the row bounds; the character (mask eroded 2 px,
//    6 px clear of the pane) within SKIN_SAME code of the frame with lobes off; the character
//    through the clear pane within GROUND codes of the frame without the pane.
// b. the lobed parts (Shell glass, Cream sheen) posed on the GPU within GROUND codes of the
//    same parts posed on the CPU, at three poses and once at 4x with cascades, away from
//    silhouettes; the lobes must show: the glass part more than 2 codes and the sheen part more
//    than 0.5 code from the stock parts on average.
// c. from above, on the sun map, pages and cascades: the glass part's shadow within 0.1 of
//    none, the sheen part's within 0.1 of the stock part's; the ground posed on the GPU within
//    GROUND codes of the ground posed on the CPU.
// d. 30 frames of the clip with history: on the lobed parts, the pixels whose second
//    difference exceeds 8 codes are at most 10% more than with lobes off.
// Controls: the pane tinted to 85% must miss the pane bound; the character at another moment
// must miss SKIN_SAME; the shadow at another moment must miss GROUND; d with a 3-code flicker
// added to the lobed parts must miss its bound.
const SKIN_SAME = 1, SKIN_MOTION = 1.1, SKIN_JUMP = 8;
const SKIN_A = ['skin-a', 'skin-a-4x', 'skin-a-cascades', 'skin-a-4x-cascades'];
const SKIN_SUNS = ['map', 'pages', 'cascades'];
function partMasks(mask, erode = 0, dilate = 0) {
  const { width: w, height: h } = mask;
  const part = new Uint8Array(w * h); // 1 Shell (red), 2 Cream (green), 3 the rest (blue).
  for (let i = 0; i < w * h; ++i) {
    const [r, g, b] = [mask.rgb[i * 3], mask.rgb[i * 3 + 1], mask.rgb[i * 3 + 2]];
    const top = Math.max(r, g, b);
    if (top > 40) part[i] = r === top ? 1 : g === top ? 2 : 3;
  }
  const out = new Uint8Array(w * h);
  for (let y = 0; y < h; ++y)
    for (let x = 0; x < w; ++x) {
      const i = y * w + x;
      if (dilate) {
        let any = 0;
        for (let dy = -dilate; dy <= dilate && !any; ++dy)
          for (let dx = -dilate; dx <= dilate && !any; ++dx) {
            const u = Math.min(w - 1, Math.max(0, x + dx)), v = Math.min(h - 1, Math.max(0, y + dy));
            any = part[v * w + u];
          }
        out[i] = any ? 1 : 0;
        continue;
      }
      if (!part[i]) continue;
      let same = true;
      for (let dy = -erode; dy <= erode && same; ++dy)
        for (let dx = -erode; dx <= erode && same; ++dx) {
          const u = Math.min(w - 1, Math.max(0, x + dx)), v = Math.min(h - 1, Math.max(0, y + dy));
          same = part[v * w + u] === part[i];
        }
      if (same) out[i] = part[i];
    }
  return out;
}
function worstOn(a, b, where) {
  let worst = 0, count = 0, sum = 0;
  for (let i = 0; i < where.length; ++i) {
    if (!where[i]) continue;
    ++count;
    for (let c = 0; c < 3; ++c) {
      const d = Math.abs(a.rgb[i * 3 + c] - b.rgb[i * 3 + c]);
      worst = Math.max(worst, d);
      sum += d;
    }
  }
  return { worst, count, mean: count ? sum / count / 3 : 0 };
}
const select = (n, test) => { const out = new Uint8Array(n); for (let i = 0; i < n; ++i) out[i] = test(i) ? 1 : 0; return out; };
export function skin(read, ref) {
  const lines = [];
  const rowMask = ref('row.mask'), rowRef = ref('row'), pane = ref('skin-pane.mask');
  const n = pane.width * pane.height;
  for (const name of SKIN_A) {
    const full = read(name), bare = read(`${name}-bare`), off = read(`${name}-off`);
    const parts = partMasks(read(`${name}-mask`), 2);
    const balls = (img) => compare(img, rowRef, rowMask).filter((r) => r.ball === 'sheen' || r.ball === 'anisotropy');
    const spheres = [...balls(full), ...balls(bare)];
    assert.equal(spheres.length, 4, `${name}: a sphere is missing from the mask`);
    for (const r of spheres) {
      assert(r.mean <= TIGHT && (r.ball !== 'sheen' || r.mean <= SHEEN), `${name}: ${r.ball} is ${r.mean.toFixed(2)} codes from the CPU reference`);
      assert.equal(r.black, 0, `${name}: ${r.ball} has ${r.black} black pixels`);
    }
    const clear = select(n, (i) => parts[i] && !pane.rgb[i * 3 + 2]);
    const through = select(n, (i) => parts[i] && pane.rgb[i * 3] === 50);
    const character = worstOn(full, off, clear), characterBare = worstOn(bare, off, clear);
    const seen = worstOn(full, bare, through), paneAll = worstOn(full, bare, select(n, (i) => pane.rgb[i * 3] === 50));
    lines.push(`${name}: spheres ${spheres.slice(0, 2).map((r) => `${r.ball} ${r.mean.toFixed(2)}`).join(', ')}; character within ` +
      `${character.worst} and ${characterBare.worst} codes of lobes off over ${character.count} px; through the pane ` +
      `${seen.worst} codes over ${seen.count} character px, ${paneAll.worst} over the pane's ${paneAll.count} px`);
    assert(character.count > 1000, `${name}: the character covers ${character.count} px away from the pane`);
    assert(character.worst <= SKIN_SAME && characterBare.worst <= SKIN_SAME,
      `${name}: the character is ${Math.max(character.worst, characterBare.worst)} codes from the frame with lobes off`);
    assert(seen.count > 200, `${name}: the pane covers ${seen.count} px of the character`);
    assert(seen.worst <= GROUND && paneAll.worst <= GROUND, `${name}: through the pane ${Math.max(seen.worst, paneAll.worst)} codes`);
  }
  const parts = partMasks(read('skin-a-mask'), 2);
  const tinted = worstOn(read('skin-a-tinted'), read('skin-a-bare'), select(n, (i) => pane.rgb[i * 3] === 50));
  const moved = worstOn(read('skin-a-moved-off'), read('skin-a-off'), select(n, (i) => parts[i] && !pane.rgb[i * 3 + 2]));
  lines.push(`skin-a controls: the pane tinted to 85% ${tinted.worst} codes, the character at another moment ${moved.worst} codes`);
  assert(tinted.worst > GROUND, 'negative control passed: the pane check cannot see a tinted pane');
  assert(moved.worst > SKIN_SAME, 'negative control passed: the character check cannot see another pose');

  for (const name of ['skin-b0', 'skin-b1', 'skin-b2', 'skin-b1-4x-cascades']) {
    const gpu = read(name), cpu = read(`${name}-cpu`), mask = partMasks(read(`${name}-mask`), 2);
    const glass = worstOn(gpu, cpu, select(n, (i) => mask[i] === 1));
    const sheen = worstOn(gpu, cpu, select(n, (i) => mask[i] === 2));
    const all = worstOn(gpu, cpu, mask);
    let shows = '';
    if (!name.includes('4x')) {
      const stock = read(`${name}-stock`);
      const glassShows = worstOn(gpu, stock, select(n, (i) => mask[i] === 1));
      const sheenShows = worstOn(gpu, stock, select(n, (i) => mask[i] === 2));
      shows = `; from the stock parts: glass ${glassShows.mean.toFixed(2)}, sheen ${sheenShows.mean.toFixed(2)} codes on average`;
      assert(glassShows.mean > 2, `${name}: the glass part is ${glassShows.mean.toFixed(2)} codes from stock`);
      assert(sheenShows.mean > 0.5, `${name}: the sheen part is ${sheenShows.mean.toFixed(2)} codes from stock`);
    }
    lines.push(`${name}: posed on the GPU against the CPU: glass ${glass.worst} codes over ${glass.count} px, sheen ` +
      `${sheen.worst} over ${sheen.count} px, the whole character ${all.worst} over ${all.count} px${shows}`);
    assert(glass.count > 500 && sheen.count > 100, `${name}: the parts cover ${glass.count} and ${sheen.count} px`);
    assert(all.worst <= GROUND, `${name}: the GPU and CPU poses differ by ${all.worst} codes`);
  }

  // An eye finds its axis from the posed normal and tangent. Limits frozen before the first run.
  const seen = partMasks(read('skin-b1-mask'), 2), eyed = worstOn(read('skin-e'), read('skin-e-cpu'), seen);
  const shown = worstOn(read('skin-e'), read('skin-b1-stock'), seen);
  lines.push(`skin-e: eyes posed on the GPU against the CPU: ${eyed.mean.toFixed(3)} codes on average, ${eyed.worst} at most over ${eyed.count} px; from the stock parts ${shown.mean.toFixed(2)}`);
  assert(eyed.mean <= 0.25 && eyed.worst <= 8, `skin-e: posed on the GPU an eye is ${eyed.mean.toFixed(3)} codes off, ${eyed.worst} at most`);
  assert(shown.mean > 2, `skin-e: the eye parts are ${shown.mean.toFixed(2)} codes from stock`);
  // Hair finds its strands from them too. The same limits.
  const hairy = worstOn(read('skin-h'), read('skin-h-cpu'), seen), strands = worstOn(read('skin-h'), read('skin-b1-stock'), seen);
  lines.push(`skin-h: hair posed on the GPU against the CPU: ${hairy.mean.toFixed(3)} codes on average, ${hairy.worst} at most over ${hairy.count} px; from the stock parts ${strands.mean.toFixed(2)}`);
  assert(hairy.mean <= 0.25 && hairy.worst <= 8, `skin-h: posed on the GPU hair is ${hairy.mean.toFixed(3)} codes off, ${hairy.worst} at most`);
  assert(strands.mean > 2, `skin-h: the hair parts are ${strands.mean.toFixed(2)} codes from stock`);

  for (const sun of SKIN_SUNS) {
    const name = `skin-c-${sun}`;
    const lobed = read(name), stock = read(`${name}-stock`), noShell = read(`${name}-no-shell`), noCream = read(`${name}-no-cream`);
    const ground = partMasks(read(`${name}-mask`), 0, 3).map((v) => (v ? 0 : 1));
    const changed = (a, b) => select(n, (i) => ground[i] &&
      Math.max(...[0, 1, 2].map((c) => Math.abs(a.rgb[i * 3 + c] - b.rgb[i * 3 + c]))) > SKIN_JUMP);
    const strength = (img, base, where) => {
      let a = 0, b = 0, count = 0;
      for (let i = 0; i < n; ++i) if (where[i]) [a, b, count] = [a + radiance(img, i), b + radiance(base, i), count + 1];
      return { strength: 1 - a / b, count };
    };
    const g = changed(stock, noShell), s = changed(stock, noCream);
    const glass = strength(lobed, noShell, g), glassFull = strength(stock, noShell, g);
    const sheen = strength(lobed, noCream, s), sheenFull = strength(stock, noCream, s);
    const posed = worstOn(lobed, read(`${name}-cpu`), ground), elsewhere = worstOn(read(`${name}-moved`), lobed, ground);
    lines.push(`${name}: shadow strength of the glass part ${glass.strength.toFixed(3)} (stock ${glassFull.strength.toFixed(3)}, ` +
      `${glass.count} px), of the sheen part ${sheen.strength.toFixed(3)} (stock ${sheenFull.strength.toFixed(3)}, ${sheen.count} px); ` +
      `ground posed on the GPU within ${posed.worst} codes of the CPU over ${posed.count} px (control, another moment: ${elsewhere.worst})`);
    assert(glass.count > 50 && sheen.count > 50, `${name}: the shadow regions cover ${glass.count} and ${sheen.count} px`);
    assert(glassFull.strength > 0.3 && sheenFull.strength > 0.3, `${name}: the stock parts shadow at ${glassFull.strength.toFixed(3)} and ${sheenFull.strength.toFixed(3)}`);
    assert(Math.abs(glass.strength) <= 0.1, `${name}: the glass part shadows at ${glass.strength.toFixed(3)}`);
    assert(Math.abs(sheen.strength - sheenFull.strength) <= 0.1, `${name}: the sheen part shadows at ${sheen.strength.toFixed(3)}, not ${sheenFull.strength.toFixed(3)}`);
    assert(posed.worst <= GROUND, `${name}: the shadow posed on the GPU is ${posed.worst} codes from the CPU pose`);
    assert(elsewhere.worst > GROUND, `${name}: negative control passed, the shadow check cannot see another pose`);
  }

  // flicker: codes added to the lobed parts on even frames and taken away on odd ones (the control).
  const jumps = (prefix, flicker = 0) => {
    let count = 0;
    const at = (img, k, ch, frame) => img.rgb[k * 3 + ch] + (frame % 2 ? -flicker : flicker);
    for (let i = 1; i < 29; ++i) {
      const [a, b, c] = [read(`${prefix}${i - 1}`), read(`${prefix}${i}`), read(`${prefix}${i + 1}`)];
      const mask = partMasks(read(`skin-d-mask-${i}`));
      for (let k = 0; k < n; ++k) {
        if (mask[k] !== 1 && mask[k] !== 2) continue;
        let top = 0;
        for (let ch = 0; ch < 3; ++ch)
          top = Math.max(top, Math.abs(at(c, k, ch, i + 1) - 2 * at(b, k, ch, i) + at(a, k, ch, i - 1)));
        if (top > SKIN_JUMP) ++count;
      }
    }
    return count;
  };
  const lobedJumps = jumps('skin-d-'), offJumps = jumps('skin-d-off-');
  // Control (review G1): the lobed frames with a 3-code flicker on the lobed parts must fail.
  const flickering = jumps('skin-d-', 3);
  lines.push(`skin-d: pixels of the lobed parts with a second difference over ${SKIN_JUMP} codes in 28 frames: lobed ` +
    `${lobedJumps}, lobes off ${offJumps} (negative control, a 3-code flicker on the lobed parts: ${flickering})`);
  assert(lobedJumps <= SKIN_MOTION * offJumps, `skin-d: ${lobedJumps} jumping pixels against ${offJumps} with lobes off`);
  assert(flickering > SKIN_MOTION * offJumps, 'skin-d: negative control passed, a flicker on the lobed parts does not show');
  return lines;
}

// Lobes with ambient occlusion (lobe-occlusion.hpp), on the last of AO_FRAMES frames from a cut.
// Limits, frozen before the first run:
//   a. stock surfaces with lobes on are within AO_SAME codes of the same frame with lobes off;
//   b. occlusion darkens every lobed ball by the factor by which it darkens a stock ball of its colour in
//      its place, within AO_LIKE codes on average and AO_WORST at any pixel, skin also with its blur;
//   c. the blended card drawn after the glass pane is within AO_SAME codes of the frame without it;
//   d. balls whose lobes change nothing are within AO_SAME codes of stock balls, also with holes, at
//      four samples and in probe light;
//   e. in probe light at most 1% of the same pixels are over 4 codes from probes read at every
//      pixel, the limit of --indirect;
//   f. with traced contact they are within AO_RAYS codes of stock balls on average. The rays carry
//      small differences of the probes further, so two runs of one build differ by up to 4 codes;
//   g. glass in front of a crease is within AO_SAME codes of the frame without occlusion.
// Controls: occlusion darkens at least AO_PIXELS[part] pixels of each part by more than AO_SEEN
// codes (green) where it is drawn occluded; the pane differs by more than AO_SEEN where it hangs.
// With the transmissive pass binding the group without the field (WebGPU), c fails.
const AO_FRAMES = 6, AO_SAME = 1, AO_SEEN = 3, AO_LIKE = 1, AO_WORST = 3, AO_RAYS = .25;
const AO_PIXELS = { stock: 2000, sphere: 300, card: 300, pane: 300, window: 300 };
const AO_BALLS = ['paint', 'hair', 'sheen', 'skin', 'eye'];
// The balls stand side by side with a gap between them, so columns tell them apart.
function aoBalls(mask, width) {
  const used = Array.from({ length: width }, () => false);
  mask.forEach((v, i) => { if (v) used[i % width] = true; });
  const starts = used.flatMap((v, x) => (v && !used[x - 1] ? [x] : []));
  assert.equal(starts.length, AO_BALLS.length, 'ao-mask: a lobed ball is missing');
  return AO_BALLS.map((name, k) => [name, mask.map((v, i) => v && i % width >= starts[k] && i % width < (starts[k + 1] ?? width) ? 1 : 0)]);
}
// Light before the curve x / (1 + x) and the sRGB encoding, and back.
const aoLight = (code) => { const c = code / 255, x = c <= .04045 ? c / 12.92 : ((c + .055) / 1.055) ** 2.4; return x / (1 - Math.min(x, .999)); };
const aoCode = (light) => { const x = light / (1 + light); return 255 * (x <= .0031308 ? 12.92 * x : 1.055 * x ** (1 / 2.4) - .055); };
// ambient-occlusion.hpp, multiBounce: the light left in a crease of openness v on a surface of this colour.
const aoBounce = (v, a) => Math.min(1, Math.max(v, ((v * (2.0404 * a - .3324) - 4.7951 * a + .6417) * v + 2.7552 * a + .6903) * v));
function aoOpen(left, a) {
  let low = 0, high = 1;
  for (let i = 0; i < 24; ++i) { const v = (low + high) / 2; if (aoBounce(v, a) < left) low = v; else high = v; }
  return (low + high) / 2;
}
// How far a frame is from the one without occlusion times what occlusion leaves on a stock ball. The stock
// balls say how open each place is. Light bounces more in a crease of a brighter colour. Hair has the
// colour that it shows in even light, the others that of the stock balls.
const AO_AMBIENT = .6, AO_ALBEDO = .5;
function aoLike(frame, open, stock, plain, where, own) {
  let sum = 0, worst = 0, count = 0;
  for (let i = 0; i < where.length; ++i)
    if (where[i])
      for (let k = i * 3; k < i * 3 + 3; ++k) {
        const light = aoLight(open.rgb[k]), left = aoLight(stock.rgb[k]) / Math.max(aoLight(plain.rgb[k]), 1e-6);
        const kept = own ? aoBounce(aoOpen(left, AO_ALBEDO), Math.min(light / AO_AMBIENT, 1)) : left;
        const off = Math.abs(frame.rgb[k] - aoCode(light * kept));
        sum += off; worst = Math.max(worst, off); ++count;
      }
  return { mean: sum / count, worst };
}
function aoParts(mask, erode = 2) {
  const { width: w, height: h } = mask;
  const part = new Uint8Array(w * h); // 1 stock (blue), 2 sphere (green), 3 card (red), 4 pane (yellow), 5 window (cyan).
  for (let i = 0; i < w * h; ++i) {
    const [r, g, b] = [mask.rgb[i * 3] > 127, mask.rgb[i * 3 + 1] > 127, mask.rgb[i * 3 + 2] > 127];
    part[i] = r && g && !b ? 4 : r && !g && !b ? 3 : g && !r && !b ? 2 : b && !r && !g ? 1 : b && g && !r ? 5 : 0;
  }
  const out = new Uint8Array(w * h);
  for (let y = 0; y < h; ++y)
    for (let x = 0; x < w; ++x) {
      const i = y * w + x;
      if (!part[i]) continue;
      let same = true;
      for (let dy = -erode; dy <= erode && same; ++dy)
        for (let dx = -erode; dx <= erode && same; ++dx) {
          const u = Math.min(w - 1, Math.max(0, x + dx)), v = Math.min(h - 1, Math.max(0, y + dy));
          same = part[v * w + u] === part[i];
        }
      if (same) out[i] = part[i];
    }
  return out;
}
function meanOn(a, b, where) {
  let sum = 0, n = 0;
  for (let i = 0; i < where.length; ++i)
    if (where[i]) {
      sum += Math.abs(a.rgb[i * 3 + 1] - b.rgb[i * 3 + 1]);
      ++n;
    }
  return sum / n;
}
function farOn(a, b, where) {
  let far = 0, n = 0;
  for (let i = 0; i < where.length; ++i)
    if (where[i]) {
      if (Math.abs(a.rgb[i * 3 + 1] - b.rgb[i * 3 + 1]) > 4) ++far;
      ++n;
    }
  return far / n;
}
function darkened(occluded, open, where) {
  let n = 0;
  for (let i = 0; i < where.length; ++i)
    if (where[i] && open.rgb[i * 3 + 1] - occluded.rgb[i * 3 + 1] > AO_SEEN) ++n;
  return n;
}
function aoLobes(read, points) {
  const last = (name) => read(`${name}-${AO_FRAMES - 1}`);
  const parts = aoParts(read('ao-mask'));
  const on = (k) => select(parts.length, (i) => parts[i] === k);
  const [stock, sphere, card, pane, window] = [on(1), on(2), on(3), on(4), on(5)];
  for (const [name, part] of Object.entries({ stock, sphere, card, pane, window }))
    assert(part.reduce((n, v) => n + v, 0) >= AO_PIXELS[name], `ao-mask: too few ${name} pixels`);
  // Lobed surfaces must not send a view back from its light points to every pixel.
  for (const [step, used] of Object.entries(points)) assert.equal(used, /^ao-(points|probes)/.test(step) && !/every|none/.test(step), `${step}: light points ${used ? 'drew' : 'did not draw'}`);
  const [none, plain, blurNone] = ['ao-none', 'ao-plain', 'ao-blur-none'].map(last);
  const balls = aoBalls(sphere, none.width);
  const lines = [];
  for (const run of ['ao', 'ao-points']) {
    const title = run === 'ao' ? 'ao-lobes' : run;
    const [lobed, stockOnly, idle, blur, glass] = [title, `${run}-stock`, `${run}-idle`, `${run}-blur`, `${run}-glass`].map(last);
    const a = worstOn(lobed, stockOnly, stock), c = worstOn(glass, lobed, card), d = worstOn(idle, stockOnly, sphere);
    const like = balls.map(([name, where]) => [name, aoLike(lobed, none, stockOnly, plain, where, name === 'hair')]);
    like.push(['skin with its blur', aoLike(blur, blurNone, stockOnly, plain, balls[3][1])]);
    const seen = {
      stock: darkened(stockOnly, plain, stock), sphere: darkened(stockOnly, plain, sphere),
      card: darkened(lobed, none, card),
      ...Object.fromEntries(balls.map(([name, where]) => [name, darkened(lobed, none, where)])),
    };
    const paneShown = worstOn(glass, lobed, pane);
    lines.push(
      `${title}: stock surfaces ${a.worst} codes from lobes off over ${a.count} px; balls with idle lobes ${d.worst} codes from ` +
        `stock balls over ${d.count} px; blended card after glass ${c.worst} codes from no glass over ${c.count} px`,
      `${title}, against the shade of a stock ball: ${like.map(([name, r]) => `${name} ${r.mean.toFixed(2)} (${r.worst.toFixed(1)})`).join(', ')}`,
      `${title} controls: occlusion darkens ${seen.stock} stock px, ${seen.sphere} px of the balls drawn stock, ` +
        `${seen.card} card px; the pane changes ${paneShown.worst} codes over ${paneShown.count} px`,
    );
    assert(a.worst <= AO_SAME, `${title}: stock surfaces are ${a.worst} codes from the frame with lobes off`);
    assert(d.worst <= AO_SAME, `${title}: balls with idle lobes are ${d.worst} codes from stock balls`);
    for (const [name, r] of like)
      assert(r.mean <= AO_LIKE && r.worst <= AO_WORST, `${title}: occlusion on ${name} is ${r.mean.toFixed(2)} codes from a stock ball, ${r.worst.toFixed(1)} at worst`);
    assert(c.worst <= AO_SAME, `${title}: the blended card after glass is ${c.worst} codes from the frame without glass`);
    for (const [name, n] of Object.entries(seen))
      assert(n >= (AO_PIXELS[name] ?? AO_PIXELS.sphere), `${title}: occlusion darkens only ${n} ${name} pixels`);
    assert(paneShown.worst > AO_SEEN, `negative control passed: the glass pane of ${title} does not draw`);
  }
  // Glass writes no depth. What the shade says at its pixels is about the thing behind it.
  for (const step of ['ao-window', 'ao-points-window']) {
    const r = worstOn(last(step), last('ao-window-none'), window), behind = darkened(last('ao-lobes'), none, window);
    lines.push(`${step}: glass in front of a crease ${r.worst} codes from the frame without occlusion over ${r.count} px, which darkens ${behind} px behind it`);
    assert(behind >= AO_PIXELS.window, `${step}: occlusion darkens only ${behind} px behind the glass`);
    assert(r.worst <= AO_SAME, `${step}: glass takes the shade of what is behind it, ${r.worst} codes`);
  }
  const solid = last('ao-points-stock');
  for (const step of ['ao-points-cut', 'ao-points-4x']) {
    const r = worstOn(last(step), last(`${step}-stock`), sphere);
    lines.push(`${step}: balls with idle lobes ${r.worst} codes from stock balls over ${r.count} px`);
    assert(r.worst <= AO_SAME, `${step}: balls with idle lobes are ${r.worst} codes from stock balls`);
  }
  const [probes, probesStock, probesEvery, probesNone] = ['ao-probes', 'ao-probes-stock', 'ao-probes-every', 'ao-probes-none'].map(last);
  const all = sphere.map((v, i) => v || stock[i] || card[i]);
  const same = worstOn(probes, probesStock, all), every = farOn(probes, probesEvery, sphere), lit = darkened(probesNone, probes, sphere);
  lines.push(
    `ao-probes: balls with idle lobes, stock surfaces and a blended card ${same.worst} codes from the frame with lobes off over ${same.count} px, ` +
      `${(every * 100).toFixed(2)}% of the balls over 4 from probes at every pixel; probe light shows on ${lit} px`,
  );
  const [traced, tracedStock] = ['ao-probes-traced', 'ao-probes-traced-stock'].map(last);
  const rays = meanOn(traced, tracedStock, sphere), dim = meanOn(traced, probes, sphere), shaded = darkened(traced, probes, all);
  lines.push(
    `ao-probes-traced: balls with idle lobes ${rays.toFixed(2)} codes from stock balls on average, ` +
      `${dim.toFixed(2)} from the frame without rays; rays darken ${shaded} px`,
  );
  assert(rays <= AO_RAYS, `ao-probes-traced: idle lobes are ${rays.toFixed(2)} codes from stock balls`);
  assert(dim > AO_RAYS, 'negative control passed: the frame without rays');
  assert(shaded >= AO_PIXELS.sphere, `ao-probes-traced: rays darken only ${shaded} px`);
  assert(same.worst <= AO_SAME, `ao-probes: the frame is ${same.worst} codes from the one with lobes off at light points`);
  assert(every <= .01, `ao-probes: ${(every * 100).toFixed(2)}% of idle lobes at light points are over 4 codes from every pixel`);
  assert(lit >= AO_PIXELS.sphere, `ao-probes: probe light shows on only ${lit} px`);
  assert(worstOn(last('ao-points-cut-stock'), solid, sphere).worst > AO_SEEN, 'negative control passed: ao-points-cut has no holes');
  return lines;
}

// Clear coat with its own surface (lobe-coat.hpp). Limits frozen before the first run: every
// sphere within TIGHT codes of the CPU model on average and no black pixels; the furnace at most
// 1.02 times the background; a coat over a black, rough, tilted base within TIGHT codes of the
// polished stock sphere it must look like, with its screen reflections. In a browser or on Vulkan
// without room for the coat's maps (coat-limited), or with a pair of them that cannot be joined (coat-pair), the coat
// draws evenly and Pipeline says so. Plain spheres
// that get a coat without maps after the first frame draw it at once (coat-late).
// A bumpy base turned away from the sun is measured in coat-lamp alone. Elsewhere its bumps still face
// the sun and show what the shadow map lets through, with or without a coat. There the coat must not
// show more of it than the bare sphere does (coat-none, coat-none-pages).
// Controls that must miss TIGHT: the model without a coat, with a coat that follows its base, with
// a coat on the bumps of its base; the strength and roughness maps swapped; the mirrors with the
// coat tilted and without reflections, on the three glossiest spheres.
// Cards that face the camera in every pixel (coat-facing) change by at most SPECK codes from a pixel to the next.
// The control puts one white pixel on a card. Sheen read 180 before its cosine had a limit. The hair keeps to that
// under the sun too (coat-facing-sun). It read 10 before the sun map of a scene with hair kept precise depth.
const SPECK = 3;
const COATS = ['follows', 'smooth', 'flakes', 'mapped', 'brushed', 'cloth', 'glass'];
const COAT_ROWS = ['coat', 'coat-4x', 'coat-pages', 'coat-cascades', 'coat-lamp', 'coat-limited', 'coat-pair', 'coat-late'];
function coat(read, ref, dir, packed) {
  const lines = [];
  const limits = JSON.parse(readFileSync(join(dir, 'coat.json'), 'utf8'));
  const mask = ref('coat.mask');
  const part = (keep) => {
    const rgb = Uint8Array.from(mask.rgb);
    for (let i = 0; i < rgb.length; i += 3) if (!keep(rgb[i + 2])) rgb[i] = 0;
    return { ...mask, rgb };
  };
  const sunny = part((away) => !away), away = part((away) => away);
  const show = (results) => results.map((r) => `${r.ball} ${r.mean.toFixed(2)}`).join(', ');
  const measure = (image, reference, where = mask) => {
    const results = compare(image, reference, where).map((r, i) => ({ ...r, ball: COATS[i] }));
    assert.equal(results.length, COATS.length, 'A coated sphere is missing from the mask');
    return results;
  };
  for (const step of COAT_ROWS) {
    assert.equal(limits[step], packed && ['coat-limited', 'coat-pair'].includes(step), `${step}: Pipeline::coatMapsLimited says ${limits[step]}`);
    const lamp = step === 'coat-lamp';
    const results = measure(read(step), ref(lamp ? step : limits[step] || step === 'coat-late' ? 'coat-even' : 'coat'), lamp ? mask : sunny);
    lines.push(`${step}${limits[step] ? ' (drawn evenly)' : ''}: ${show(results)}`);
    for (const r of results) {
      assert(r.mean <= TIGHT, `${step}: ${r.ball} is ${r.mean.toFixed(2)} codes from the CPU reference`);
      assert.equal(r.black, 0, `${step}: ${r.ball} has ${r.black} black pixels where the reference is lit`);
    }
  }
  for (const [step, bare] of [['coat', 'coat-none'], ['coat-pages', 'coat-none-pages']]) {
    const leak = (name, reference) => compare(read(name), ref(reference), away).map((r) => r.mean);
    const coated = leak(step, 'coat'), uncoated = leak(bare, 'coat-uncoated');
    const list = (means) => means.map((x) => x.toFixed(2)).join(', ');
    lines.push(`${step}, bumps turned away from the sun: ${list(coated)}, without a coat ${list(uncoated)}`);
    assert.equal(coated.length, 3, 'A bumpy sphere is missing from the mask');
    coated.forEach((x, i) => assert(x <= uncoated[i], `${step}: the coat shows more light through the shadow map than ${bare}`));
  }
  const drawn = read('coat');
  const mapped = ['mapped', 'brushed', 'glass'];
  const controls = {
    'coat-uncoated': COATS, 'coat-follows': COATS.filter((x) => x !== 'follows'), 'coat-bumped': ['flakes', 'mapped', 'brushed', 'glass'],
    'coat-even': mapped,
  };
  const missed = (name, results, names) => {
    lines.push(`negative control, ${name}: ${show(results)}`);
    for (const ball of names) assert(results.find((r) => r.ball === ball).mean > TIGHT, `negative control passed for ${ball}: ${name}`);
  };
  for (const [name, names] of Object.entries(controls)) missed(name, measure(drawn, ref(name)), names);
  missed('coat-swapped', measure(read('coat-swapped'), ref('coat')), mapped);
  let gain = 0;
  const bright = read('coat-furnace');
  for (let i = 0; i < mask.width * mask.height; ++i)
    if (mask.rgb[i * 3]) for (let c = 0; c < 3; ++c) gain = Math.max(gain, linear(bright.rgb[i * 3 + c]) / 0.5);
  lines.push(`coat-furnace: at most ${gain.toFixed(4)} of the background`);
  assert(gain > 0.7 && gain <= 1.02, `coat-furnace: ${gain}`);
  for (const [step, stock] of [['coat-mirror', 'coat-mirror-stock'], ['coat-mirror-bare', 'coat-mirror-bare-stock']]) {
    const results = measure(read(step), read(stock));
    lines.push(`${step} against a polished sphere: ${show(results)}`);
    for (const r of results) assert(r.mean <= TIGHT, `${step}: ${r.ball} is ${r.mean.toFixed(2)} codes from ${stock}`);
  }
  for (const step of ['coat-mirror-tilted', 'coat-mirror-off'])
    missed(step, measure(read(step), read('coat-mirror-stock')), COATS.slice(0, 3));
  const cards = ref('coat-facing.mask'), names = [...COATS, 'skin', 'hair'];
  const specks = (image) => {
    const worst = names.map(() => -1), at = (x, y) => (y * cards.width + x) * 3;
    for (let y = 0; y + 1 < cards.height; ++y)
      for (let x = 0; x + 1 < cards.width; ++x) {
        const i = at(x, y), card = cards.rgb[i];
        if (!card) continue;
        for (const j of [at(x + 1, y), at(x, y + 1)])
          if (cards.rgb[j] === card)
            for (let c = 0; c < 3; ++c) worst[card - 1] = Math.max(worst[card - 1], Math.abs(image.rgb[i + c] - image.rgb[j + c]));
      }
    return worst;
  };
  const facing = read('coat-facing'), worst = specks(facing);
  lines.push(`coat-facing, the largest step between two pixels: ${names.map((name, i) => `${name} ${worst[i]}`).join(', ')}`);
  worst.forEach((step, i) => assert(step >= 0 && step <= SPECK, `coat-facing: two pixels of the ${names[i]} card are ${step} codes apart`));
  const sun = specks(read('coat-facing-sun'))[8];
  lines.push(`coat-facing-sun: hair ${sun}`);
  assert(sun >= 0 && sun <= SPECK, `coat-facing-sun: two pixels of the hair card are ${sun} codes apart`);
  const spoiled = { ...facing, rgb: Uint8Array.from(facing.rgb) };
  spoiled.rgb.fill(255, cards.rgb.indexOf(6) + 3 * 20, cards.rgb.indexOf(6) + 3 * 21);
  assert(specks(spoiled)[5] > SPECK, 'negative control passed: a white pixel on the cloth card was not seen');
  return lines;
}

export function checkLobeShade(dir) {
  const points = JSON.parse(readFileSync(join(dir, 'ao.json'), 'utf8'));
  for (const line of aoLobes((name) => readImage(join(dir, `${name}.png`)), points)) console.log(line);
  console.log('lobe shade: passed');
}
export function checkCoats(dir, packed = false) {
  const lines = coat((name) => readImage(join(dir, `${name}.png`)), (name) => readPpm(join(dir, `${name}.ppm`)), dir, packed);
  console.log(lines.join('\n'));
  console.log('coats: passed');
}
// `packed`: these pictures come from a backend that joins maps in pairs, so some coats draw evenly.
export function checkLobes(dir, references = dir, packed = dir !== references) {
  const lines = [];
  const read = (name) => readImage(join(dir, `${name}.png`));
  const ref = (name) => readPpm(join(references, `${name}.ppm`));
  for (const step of ROWS) {
    const results = compare(read(step), ref(step), ref(`${step}.mask`));
    lines.push(`${step}: ` + results.map((r) => `${r.ball} ${r.mean.toFixed(2)}`).join(', '));
    for (const r of results) {
      assert(r.mean <= FROZEN, `${step}: ${r.ball} is ${r.mean.toFixed(2)} codes from the CPU reference`);
      assert(r.mean <= TIGHT, `${step}: ${r.ball} is ${r.mean.toFixed(2)} codes, over the ${TIGHT} bound`);
      if (r.ball === 'sheen')
        assert(r.mean <= SHEEN, `${step}: sheen is ${r.mean.toFixed(2)} codes, over the ${SHEEN} bound`);
      assert.equal(r.black, 0, `${step}: ${r.ball} has ${r.black} black pixels where the reference is lit`);
    }
  }
  // Negative control: the reference without sheen and transmission must not match.
  const broken = compare(read('row'), ref('row-negative'), ref('row.mask'));
  lines.push('negative control, row without sheen and transmission: ' + broken.map((r) => `${r.ball} ${r.mean.toFixed(2)}`).join(', '));
  for (const name of ['sheen', 'thin', 'volume', 'all'])
    assert(broken.find((r) => r.ball === name).mean > 3, `negative control passed for ${name}`);
  for (const step of EXPOSURE_CONTROLS) {
    const results = compare(read(step), ref(`${step}-unexposed`), ref(`${step}.mask`));
    lines.push(`negative control, ${step} with unexposed glass: ` + results.map((r) => `${r.ball} ${r.mean.toFixed(2)}`).join(', '));
    for (const name of ['thin', 'volume'])
      assert(results.find((r) => r.ball === name).mean > TIGHT, `negative control passed for ${name} in ${step}`);
  }
  for (const [step, names] of Object.entries(MAP_CONTROLS)) {
    const results = compare(read(step), ref('row-maps'), ref('row-maps.mask'));
    lines.push(`negative control, ${step}: ` + results.map((r) => `${r.ball} ${r.mean.toFixed(2)}`).join(', '));
    // Each listed ball must miss the bound that the maps meet. One miss is enough.
    assert(names.some((name) => results.find((r) => r.ball === name).mean > TIGHT),
      `negative control passed: ${step} matches the row-maps reference`);
  }

  const background = linear(ref('furnace').rgb[0]);
  const heat = furnace(read('furnace'), ref('furnace.mask'), background);
  const named = (ball) => (ball === 8 ? 'control' : BALLS[ball - 1]);
  lines.push('furnace, largest radiance over background: ' + [...heat].map(([b, v]) => `${named(b)} ${v.toFixed(4)}`).join(', '));
  for (const [ball, value] of heat)
    if (ball !== 8) assert(value <= 1.02, `furnace: ${named(ball)} reaches ${value.toFixed(4)} of the background`);
  assert(heat.get(8) > 1.02, `negative control: the glowing sphere reaches only ${heat.get(8)?.toFixed(4)}`);

  lines.push(...shadows(read, ref, references));
  lines.push(...hosted(read));
  lines.push(...ground(read, ref, references));
  lines.push(...skin(read, ref));
  lines.push(...aoLobes(read, JSON.parse(readFileSync(join(dir, 'ao.json'), 'utf8'))));
  lines.push(...scatter(read, ref, dir, references));
  lines.push(...eyes(read, ref, dir, references));
  lines.push(...hair(read, ref, dir, references));

  const edges = JSON.parse(readFileSync(join(references, 'slab.json'), 'utf8')).edges;
  const wrong = JSON.parse(readFileSync(join(references, 'slab-negative.json'), 'utf8')).edges;
  for (const step of ['slab', 'slab-4x']) {
    const image = read(step);
    const moved = displacement(image, edges);
    const unrefracted = displacement(image, wrong);
    const colour = tint(image, ref('slab'), ref('slab.mask'));
    const plain = tint(image, ref('slab-untinted'), ref('slab.mask'));
    lines.push(`${step}: ${moved.matched} edges within ${moved.worst.toFixed(2)} px of Snell ` +
      `(negative control, no refraction: ${unrefracted.worst.toFixed(2)} px); tint ratio ` +
      `${colour.ratio.map((r) => r.toFixed(4)).join(' ')} over ${colour.count} pixels ` +
      `(negative control, no absorption: ${plain.ratio.map((r) => r.toFixed(4)).join(' ')})`);
    assert(moved.matched > 20 && moved.worst <= 2, `${step}: an edge is ${moved.worst.toFixed(2)} px from Snell`);
    assert(unrefracted.worst > 2, `${step}: negative control passed, edges ignore refraction`);
    assert(colour.count > 1000 && colour.ratio.every((r) => Math.abs(r - 1) <= 0.05), `${step}: tint ${colour.ratio}`);
    assert(plain.ratio.some((r) => Math.abs(r - 1) > 0.05), `${step}: negative control passed, tint ignores absorption`);
  }
  // The globe: the bounded screen offset against its CPU mirror, and the unbounded one. Globe
  // resized draws it after the pipeline grows from two thirds of the view (fix round 2), so a
  // scene copy left at the old size or bound to the old image shows.
  // Lookups that land on the post in front keep the unrefracted pixel: pixels far from the
  // reference that shows the post instead.
  const far = (a, b, m) => {
    let n = 0;
    for (let i = 0; i < m.width * m.height; ++i)
      if (m.rgb[i * 3] && Math.abs(a.rgb[i * 3] - b.rgb[i * 3]) + Math.abs(a.rgb[i * 3 + 1] - b.rgb[i * 3 + 1]) > 40) ++n;
    return n;
  };
  for (const step of ['globe', 'globe-resized']) {
    const [globe] = compare(read(step), ref('globe'), ref('globe.mask'));
    const [loose] = compare(read(step), ref('globe-unbounded'), ref('globe.mask'));
    lines.push(`${step}: ${globe.mean.toFixed(2)} codes from the bounded offset (negative control, unbounded: ` +
      `${loose.mean.toFixed(2)})`);
    assert(globe.mean <= FROZEN && globe.black === 0, `${step}: ${globe.mean.toFixed(2)} codes from the CPU reference`);
    assert(loose.mean > FROZEN, `${step}: negative control passed, the offset is not bounded`);
    const kept = far(read(step), ref('globe'), ref('globe.mask'));
    const shown = far(read(step), ref('globe-through'), ref('globe.mask'));
    lines.push(`${step}: ${kept} pixels off the reference (negative control, the post seen through the glass: ${shown})`);
    assert(kept <= 20 && shown > 100, `${step}: lookups onto the nearer post do not keep the unrefracted pixel`);
  }
  lines.push(...coat(read, ref, dir, packed));
  const refusals = JSON.parse(readFileSync(join(dir, 'refused.json'), 'utf8'));
  for (const { name, message } of refusals) {
    lines.push(`refused ${name}: ${message}`);
    assert(message.includes('lobes') && message !== 'accepted', `${name} was not refused by name: ${message}`);
  }
  for (const line of lines) console.log(line);
  console.log('lobes: sphere rows, furnace, slab and refusals passed');
}
