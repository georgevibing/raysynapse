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

export function checkLobes(dir, references = dir) {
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
  const refusals = JSON.parse(readFileSync(join(dir, 'refused.json'), 'utf8'));
  for (const { name, message } of refusals) {
    lines.push(`refused ${name}: ${message}`);
    assert(message.includes('lobes') && message !== 'accepted', `${name} was not refused by name: ${message}`);
  }
  for (const line of lines) console.log(line);
  console.log('lobes: sphere rows, furnace, slab and refusals passed');
}
