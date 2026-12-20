import { readFileSync } from 'node:fs';
export const SCHEMA_VERSION = 2;
const W = 21, H = 16, grey = (v) => [v, v, v];
export const LUMA = Object.freeze([0.2126, 0.7152, 0.0722]);
export const GATES = Object.freeze({
  maxSdrCodeError: 2, maxNeutralSpreadCodes: 1, maxLinearRelError: 1e-3, maxLinearAbsError: 1e-4,
  maxBloomCentroidErrorPx: 0.5, maxBloomEnergyErrorRatio: 0.03, maxDarkLeak: 1e-6,
});
const clamp = (v, lo, hi) => (v < lo ? lo : v > hi ? hi : v);
const luma = (c) => c[0] * LUMA[0] + c[1] * LUMA[1] + c[2] * LUMA[2];
const peak3 = (c) => Math.max(c[0], c[1], c[2]);
function assertNum(v, name, lo = -Infinity, hi = Infinity) {
  if (typeof v !== 'number' || !Number.isFinite(v) || v < lo || v > hi) throw new RangeError(`${name} must be finite in [${lo}, ${hi}]`);
  return v;
}
function assertVec3(v, name, lo = 0, hi = Infinity) {
  if (!Array.isArray(v) || v.length !== 3) throw new RangeError(`${name} must be [r, g, b]`);
  return [assertNum(v[0], `${name}[0]`, lo, hi), assertNum(v[1], `${name}[1]`, lo, hi), assertNum(v[2], `${name}[2]`, lo, hi)];
}
export function normalizeFinish(finish = {}) {
  if (!finish || typeof finish !== 'object' || Array.isArray(finish)) throw new RangeError('finish must be an object');
  const { filmic = false, temperature = 0, contrast = 1, saturation = 1, bloom = 0 } = finish;
  if (typeof filmic !== 'boolean') throw new RangeError('finish.filmic must be boolean');
  assertNum(temperature, 'temperature', -1, 1); assertNum(contrast, 'contrast', .5, 2);
  assertNum(saturation, 'saturation', 0, 2); assertNum(bloom, 'bloom', 0, 1);
  return { filmic, temperature, contrast, saturation, bloom };
}
// P1.1 double-precision formulas matching engine/device/shaders/display.slang
export const shoulderGain = (p) => (p + 0.15) / (p * p + 0.7 * p + 0.25);
export const highlightFade = (p) => { const x = Math.max(0, (p - 1) / (p + 5)); return 0.5 * x * x * (3 - 2 * x); };
export const contrastLuma = (y, k) => (k === 1 || y <= 0 || y >= 1 ? y : y <= 0.18 ? 0.18 * (y / 0.18) ** k : 1 - 0.82 * ((1 - y) / 0.82) ** k);
export const chromaGain = (y, t, lo, hi, sat) => Math.min(sat * (t / Math.max(y, 1e-12)), t / Math.max(y - lo, 1e-12), (1 - t) / Math.max(hi - y, 1e-12));
export const linearToSrgb = (rgb) => rgb.map((v) => { const m = clamp(v, 0, 1); return m <= 0.0031308 ? 12.92 * m : 1.055 * Math.max(m, 1e-6) ** (1 / 2.4) - 0.055; });
export const toDisplay = (linear) => linearToSrgb(linear.map((v) => { const c = Math.max(0, v); return c / (1 + c); }));
export function whiteBalance(linear, temperature) {
  const g = [2 ** (0.3 * temperature), 1, 2 ** (-0.35 * temperature)], y = luma(g);
  return [linear[0] * (g[0] / y), linear[1] * (g[1] / y), linear[2] * (g[2] / y)];
}
export function filmicShoulder(linear) {
  const p = peak3(linear), mapped = linear.map((v) => v * shoulderGain(p)), white = peak3(mapped), t = highlightFade(p);
  return mapped.map((v) => v + (white - v) * t);
}
export function toFinishedDisplay(linear, finish = {}) {
  const f = normalizeFinish(finish);
  let c = assertVec3(linear, 'linear', -65504, 65504).map((v) => Math.max(0, v));
  if (f.temperature !== 0) c = whiteBalance(c, f.temperature);
  let mapped = f.filmic ? filmicShoulder(c) : c.map((v) => v / (1 + v));
  if (f.contrast !== 1 || f.saturation !== 1) {
    const y = clamp(luma(mapped), 0, 1), target = contrastLuma(y, f.contrast);
    const g = chromaGain(y, target, Math.min(...mapped), Math.max(...mapped), f.saturation);
    mapped = mapped.map((v) => target + (v - y) * g);
  }
  return linearToSrgb(mapped);
}
// P1.2 double-precision bloom matching display.slang + resolve.slang
export const bloomGain = (p) => { const s = clamp(p - 0.5, 0, 1), e = Math.max(p - 1, 0.5 * s * s); return e / (1 + e * 0.125) / Math.max(p, 1e-6); };
export const bloomWeight = (o) => ([6, 4, 1][Math.abs(o)] ?? 0) / 16;
export const bloomIndex = (i, n) => { const r = Math.max(i, -1 - i); return Math.max(0, Math.min(r, 2 * n - 1 - r)); };
export const bloomExtract = (rgb, exp = 1) => { const c = rgb.map((v) => Math.max(0, v * exp)), g = bloomGain(peak3(c)); return c.map((v) => v * g); };
export const analyticCentroid1D = (i, n) => (i === 0 ? 7 / 16 : i === 1 ? 17 / 16 : i === n - 2 ? n - 2 - 1 / 16 : i === n - 1 ? n - 1 - 7 / 16 : i);
export function opticalBloomAt(field, width, height, px, py, exposure = 1) {
  let r = 0, g = 0, b = 0;
  for (let dy = -2; dy <= 2; dy++) {
    const wy = bloomWeight(dy), sy = bloomIndex(py + dy, height);
    for (let dx = -2; dx <= 2; dx++) {
      const w = wy * bloomWeight(dx), ex = bloomExtract(field(bloomIndex(px + dx, width), sy), exposure);
      r += ex[0] * w; g += ex[1] * w; b += ex[2] * w;
    }
  }
  return [r, g, b];
}
export function splatPoint(cx, cy, rgb) {
  assertNum(cx, 'x', 0, 16383); assertNum(cy, 'y', 0, 16383); assertVec3(rgb, 'radiance', 0, 65504);
  const taps = [];
  for (let y = Math.floor(cy); y <= Math.ceil(cy); y++) for (let x = Math.floor(cx); x <= Math.ceil(cx); x++) {
    const weight = (1 - Math.abs(cx-x)) * (1 - Math.abs(cy-y));
    taps.push({ x, y, weight, rgb: rgb.map(v => v * weight) });
  }
  return taps;
}
// Independent integral of the soft knee. Threshold before distributing subpixel
// coverage for the target, after coverage for the current single-pass baseline.
function extractedY(rgb, exposure) {
  const peak = peak3(rgb) * exposure;
  if (peak <= .5) return 0;
  const excess = peak < 1.5 ? (peak - .5) ** 2 / 2 : peak - 1;
  return (luma(rgb) / peak3(rgb)) * 8 * excess / (8 + excess);
}
export function analyticBloomPoint(cx, cy, rgb, width, height, exposure = 1) {
  for (const n of [width, height]) if (!Number.isInteger(n) || n < 5 || n > 16384) throw new RangeError('Invalid extent');
  assertNum(cx, 'x', 0, width-1); assertNum(cy, 'y', 0, height-1);
  assertNum(exposure, 'exposure', 1e-9, 1e9);
  const taps = splatPoint(cx, cy, rgb), supersampledEnergy = extractedY(rgb, exposure);
  let analyticEnergy = 0, ax = 0, ay = 0, tx = 0, ty = 0;
  for (const t of taps) {
    const e = extractedY(t.rgb, exposure), x = analyticCentroid1D(t.x, width), y = analyticCentroid1D(t.y, height);
    analyticEnergy += e; ax += x * e; ay += y * e; tx += x * t.weight; ty += y * t.weight;
  }
  return { taps, analyticEnergy, supersampledEnergy, supersampledCentroid: [tx, ty],
    analyticCentroid: analyticEnergy > 0 ? [ax / analyticEnergy, ay / analyticEnergy] : null };
}
const relative = (a, b) => Math.abs(a - b) / Math.max(b, 1e-12);
function distance(a, b) { return a && b ? Math.hypot(a[0] - b[0], a[1] - b[1]) : null; }
export function measureBloomPoint(cx, cy, rgb, width = W, height = H, exposure = 1) {
  const ref = analyticBloomPoint(cx, cy, rgb, width, height, exposure);
  const { taps, analyticEnergy, analyticCentroid, supersampledEnergy, supersampledCentroid } = ref;
  const field = (x, y) => taps.find(t => t.x === x && t.y === y)?.rgb ?? grey(0);
  let gridEnergy = 0, gx = 0, gy = 0;
  // No nonzero samples beyond the 5x5 impulse footprint, including reflected edges.
  for (let y = Math.max(0, Math.floor(cy)-2); y <= Math.min(height-1, Math.ceil(cy)+2); y++) {
    for (let x = Math.max(0, Math.floor(cx)-2); x <= Math.min(width-1, Math.ceil(cx)+2); x++) {
      const e = luma(opticalBloomAt(field, width, height, x, y, exposure));
      gridEnergy += e; gx += x * e; gy += y * e;
    }
  }
  const gridCentroid = gridEnergy ? [gx / gridEnergy, gy / gridEnergy] : null;
  return { coord: [cx, cy], inputLinear: rgb, gridEnergy, analyticEnergy, supersampledEnergy,
    gridCentroid, analyticCentroid, supersampledCentroid, sourceOffsetPx: distance(gridCentroid, [cx, cy]),
    energyErrorVsAnalytic: relative(gridEnergy, analyticEnergy), centroidErrorVsAnalytic: distance(gridCentroid, analyticCentroid),
    energyErrorVsSupersampled: relative(gridEnergy, supersampledEnergy), centroidErrorVsSupersampled: distance(gridCentroid, supersampledCentroid) };
}
export function buildReferenceSuite(finish = { filmic: true, temperature: 0, contrast: 1, saturation: 1, bloom: 0.12 }) {
  const f = normalizeFinish(finish);
  const sw = (id, coord, inputLinear, extra = {}, halo = bloomExtract(inputLinear)) => ({
    id, coord, inputLinear, ...extra,
    disabledLinear: inputLinear.map((v) => Math.max(0, v)),
    disabledEncoded: toDisplay(inputLinear),
    // Each swatch is a separate constant field. Bloom is additive in exposed linear units.
    finishedEncoded: toFinishedDisplay(inputLinear.map((v,i) => v + .25 * f.bloom * halo[i]), f),
  });
  const ramp20Stop = Array.from({ length: 21 }, (_, i) => {
    const ev = i - 10, v = 0.18 * 2 ** ev;
    return sw(`ramp_${ev}`, [i, 0], [v, v, v], { ev, neutral: true, rampOrder: i });
  });
  const brightSwatches = [
    ['bright_neutral_16', [0, 1], [16, 16, 16]], ['bright_neutral_64', [1, 1], [64, 64, 64]],
    ['bright_warm_sign', [2, 1], [12, 4, 0.5]], ['bright_cyan_sign', [3, 1], [0.5, 10, 14]],
    ['bright_magenta', [4, 1], [16, 0.8, 12]],
  ].map(([id, coord, rgb]) => sw(id, coord, rgb));
  const saturatedChart = [
    ['chart_black', [0, 2], [0, 0, 0]], ['chart_grey18', [1, 2], [0.18, 0.18, 0.18]], ['chart_white', [2, 2], [1, 1, 1]],
    ['chart_skin_dark', [3, 2], [0.12, 0.07, 0.05]], ['chart_skin_light', [4, 2], [0.45, 0.28, 0.2]],
    ['chart_red', [5, 2], [0.95, 0.04, 0.02]], ['chart_green', [6, 2], [0.03, 0.85, 0.05]],
    ['chart_blue', [7, 2], [0.02, 0.08, 0.95]], ['sign_amber', [8, 2], [4, 1.4, 0.08]],
  ].map(([id, coord, rgb]) => sw(id, coord, rgb));
  const phases32 = Array.from({ length: 32 }, (_, p) => ({ id: `bloom_phase_${p}`, kind: 'phase', phase: p, ...measureBloomPoint(6 + p / 8, 8, [8, 8, 8], W, H) }));
  const centerEdge = [['bloom_center', 10, 8], ['bloom_edge_x0', 0, 8], ['bloom_edge_xm', W - 1, 8], ['bloom_corner', 0, 0], ['bloom_edge_y0', 10, 0], ['bloom_edge_ym', 10, H-1]]
    .map(([id, x, y]) => ({ id, kind: id === 'bloom_center' ? 'center' : 'edge', ...measureBloomPoint(x, y, [8, 8, 8], W, H) }));
  const constantGrey = [0.18, 2.0].map((v) => ({
    id: 'bloom_flat_' + v, kind: 'constant', coord: [10, 8], inputLinear: grey(v), level: v, center: opticalBloomAt(() => [v, v, v], W, H, 10, 8), edge: opticalBloomAt(() => [v, v, v], W, H, 0, 0), analytic: bloomExtract([v, v, v]),
  }));
  return {
    schemaVersion: SCHEMA_VERSION, mode: 'cpu-reference', hardwareStatus: 'unverified-cpu-only', hardwarePassed: false,
    dimensions: { width: W, height: H }, exposure: 1, finish: f, gates: GATES,
    colour: { ramp20Stop, brightSwatches, saturatedChart },
    bloom: { phases32, centerEdge, constantGrey, emptyField: { id: 'bloom_empty', kind: 'empty', coord: [10, 8], inputLinear: grey(0), maxLeak: peak3(opticalBloomAt(() => [0, 0, 0], W, H, 10, 8)) } },
  };
}
function requireValue(ok, label) { if (!ok) throw new RangeError(label); }
function matchRows(rows, expected, label) {
  requireValue(Array.isArray(rows) && rows.length === expected.length, 'Incomplete ' + label);
  const byId = new Map(rows.map(row => [row?.id, row]));
  return expected.map(ref => {
    const row = byId.get(ref.id);
    for (const key of ['coord', 'inputLinear']) {
      const values = row?.[key];
      requireValue(values?.length === ref[key].length && Array.isArray(values) &&
        ref[key].every((v, i) => v === values[i]), ref.id + ' missing or wrong ' + key);
    }
    requireValue(ref.kind === row.kind, ref.id + ' wrong kind');
    return [row, ref];
  });
}
const toCode = v => Math.round(255 * v);
export function evaluateProbe(input) {
  requireValue(input?.schemaVersion === SCHEMA_VERSION && input.exposure === 1 &&
    input.dimensions?.width === W && input.dimensions?.height === H, 'Expected schema 2, 21x16 at unity exposure');
  const { device, finish } = input;
  requireValue(['d3d12', 'webgpu'].includes(device?.backend) && device.isFallbackAdapter === false &&
    typeof device.adapter === 'string' && /\bRTX 4090\b/i.test(device.adapter) && device.samples === 4 && device.driver?.trim?.() &&
    (device.backend !== 'webgpu' || device.browser?.trim?.()) && /^[a-f0-9]{40}$/.test(device.revision) &&
    [device.shaderSha256, device.playerSha256].every(hash => typeof hash === 'string' && /^[a-f0-9]{64}$/.test(hash)), 'Missing hardware provenance');
  requireValue(finish?.filmic === true && finish.bloom > 0 && finish.temperature === 0 &&
    Number.isFinite(finish.contrast) && Number.isFinite(finish.saturation) && (finish.debug ?? 0) === 0, 'Inactive or incomplete finish');
  const { colour, bloom } = buildReferenceSuite(finish), failures = [];
  const colours = matchRows(input.colourReadbacks, Object.values(colour).flat(), 'colourReadbacks');
  const fields = matchRows(input.bloomReadbacks, Object.values(bloom).flat(), 'bloomReadbacks');
  const disabledLinearSummary = { count: colours.length, maxAbsError: 0 };
  const makeSummary = () => ({ count: colours.length, maxSdrCodeError: 0, maxNeutralSpreadCodes: 0, rampReversals: 0 });
  const disabledEncodedSummary = makeSummary(), finishedEncodedSummary = makeSummary(), previous = {};
  for (const [row, ref] of colours) {
    const linear = assertVec3(row.disabledLinear, ref.id + '.disabledLinear', 0, 65504);
    linear.forEach((v, c) => {
      const err = Math.abs(v - ref.disabledLinear[c]);
      disabledLinearSummary.maxAbsError = Math.max(disabledLinearSummary.maxAbsError, err);
      if (err > Math.max(GATES.maxLinearAbsError, GATES.maxLinearRelError * ref.disabledLinear[c])) failures.push(ref.id + ' disabledLinear ' + c);
    });
    for (const [key, summary] of Object.entries({ disabledEncoded: disabledEncodedSummary, finishedEncoded: finishedEncodedSummary })) {
      const values = assertVec3(row[key], ref.id + '.' + key, 0, 1), codes = values.map(toCode);
      requireValue(values.every((v, i) => Math.abs(255*v-codes[i]) < 1e-4), ref.id + ' expected normalized UNORM8 ' + key);
      const err = Math.max(...codes.map((v, c) => Math.abs(v - 255*ref[key][c])));
      summary.maxSdrCodeError = Math.max(summary.maxSdrCodeError, err);
      if (err > GATES.maxSdrCodeError) failures.push(ref.id + ' ' + key + ' error ' + err);
      if (new Set(ref.inputLinear).size === 1) {
        const spread = Math.max(...codes) - Math.min(...codes); summary.maxNeutralSpreadCodes = Math.max(summary.maxNeutralSpreadCodes, spread);
        if (spread > GATES.maxNeutralSpreadCodes) failures.push(ref.id + ' ' + key + ' neutral spread ' + spread);
      }
      if (ref.rampOrder !== undefined) {
        if (codes.some((v, c) => v < previous[key]?.[c])) { summary.rampReversals++; failures.push(ref.id + ' ' + key + ' reversal'); }
        previous[key] = codes;
      }
    }
  }
  let maxEnergyErrorRatio = 0, maxCentroidErrorPx = 0, maxDarkLeak = 0, maxSourceOffsetPx = 0;
  for (const [row, ref] of fields) {
    const { linearRGB } = row, flat = ref.kind === 'constant' || ref.kind === 'empty';
    requireValue(Array.isArray(linearRGB) && linearRGB.length === W*H*3, ref.id + ' incomplete linearRGB');
    let energy = 0, gx = 0, gy = 0, leak = 0, err = 0, missing = 0;
    for (let i = 0; i < linearRGB.length; i++) {
      const v = assertNum(linearRGB[i], ref.id, 0, 65504), pixel = Math.floor(i/3), x = pixel % W, y = Math.floor(pixel/W);
      const e = v * LUMA[i%3];
      energy += e; gx += x * e; gy += y * e;
      if (flat && ref.analytic?.[i%3]) err = Math.max(err, relative(v, ref.analytic[i%3]));
      else if (flat || Math.abs(x-ref.coord[0]) >= 3 || Math.abs(y-ref.coord[1]) >= 3) leak = Math.max(leak, v);
      else if (!v) missing++;
    }
    if (!flat) {
      err = relative(energy, ref.supersampledEnergy);
      if (!energy) failures.push(ref.id + ' empty impulse');
      else {
        const centroid = [gx/energy, gy/energy], shift = distance(centroid, ref.supersampledCentroid);
        maxSourceOffsetPx = Math.max(maxSourceOffsetPx, distance(centroid, ref.coord));
        maxCentroidErrorPx = Math.max(maxCentroidErrorPx, shift);
        if (shift > GATES.maxBloomCentroidErrorPx) failures.push(ref.id + ' centroid err ' + shift);
      }
    }
    maxDarkLeak = Math.max(maxDarkLeak, leak); maxEnergyErrorRatio = Math.max(maxEnergyErrorRatio, err);
    if (missing) failures.push(ref.id + ' missing halo channels ' + missing);
    if (leak > GATES.maxDarkLeak) failures.push(ref.id + ' dark leak ' + leak);
    if (err > GATES.maxBloomEnergyErrorRatio) failures.push(ref.id + ' energy err ' + err);
  }
  return { schemaVersion: SCHEMA_VERSION, mode: 'offline-readbacks', hardwareStatus: 'unverified-offline', hardwarePassed: false,
    numericPassed: !failures.length, device, disabledLinearSummary, disabledEncodedSummary, finishedEncodedSummary,
    bloomSummary: { count: fields.length, maxEnergyErrorRatio, maxCentroidErrorPx, maxSourceOffsetPx, maxDarkLeak }, failures };
}
// ---------------------------------------------------------------------------
// Schema 3: the bloom pyramid (Finish::bloomFilter pyramid), written from the
// description in docs/finish.md, not from the shader. Double precision, linear,
// mirrored edges. Schema 2 above stays as recorded.
export const PYRAMID_SCHEMA_VERSION = 3;
const PW = 96, PH = 64;
// Mirrors detail::bloomLevels: half size first, then halve until the short side
// is about 4 texels at the last level, at most 6 levels.
export function bloomLevels(width, height) {
  const short = Math.min(width, height);
  return Math.max(1, Math.min(6, Math.floor(Math.log2(Math.max(short, 1))) - 2));
}
const mirror = (i, n) => { const p = ((i % (2 * n)) + 2 * n) % (2 * n); return p < n ? p : 2 * n - 1 - p; };
// A level is { w, h, data: Float64Array(w*h*3) }.
const level = (w, h) => ({ w, h, data: new Float64Array(w * h * 3) });
// Bilinear sample at a position in texel units (texel i spans [i, i+1]) with mirrored addressing.
function sample(img, u, v, out) {
  const x = u - 0.5, y = v - 0.5, x0 = Math.floor(x), y0 = Math.floor(y), fx = x - x0, fy = y - y0;
  out[0] = out[1] = out[2] = 0;
  for (const [dx, wx] of [[0, 1 - fx], [1, fx]]) for (const [dy, wy] of [[0, 1 - fy], [1, fy]]) {
    const w = wx * wy;
    if (!w) continue;
    const k = (mirror(y0 + dy, img.h) * img.w + mirror(x0 + dx, img.w)) * 3;
    out[0] += w * img.data[k]; out[1] += w * img.data[k + 1]; out[2] += w * img.data[k + 2];
  }
  return out;
}
const DOWN = [[-1, -1, .5 / 4], [1, -1, .5 / 4], [-1, 1, .5 / 4], [1, 1, .5 / 4]];
for (const [cx, cy] of [[-1, -1], [1, -1], [-1, 1], [1, 1]])
  for (const [ox, oy] of [[-1, -1], [1, -1], [-1, 1], [1, 1]]) DOWN.push([cx + ox, cy + oy, .125 / 4]);
// Karis-style suppression evaluated here only: weight each 4-tap box by 1 / (1 + k * peak).
function down(src, fireflies = 0) {
  const dst = level(Math.ceil(src.w / 2), Math.ceil(src.h / 2)), t = [0, 0, 0];
  for (let y = 0; y < dst.h; y++) for (let x = 0; x < dst.w; x++) {
    const u = 2 * x + 1, v = 2 * y + 1, k = (y * dst.w + x) * 3;
    if (!fireflies) {
      for (const [ox, oy, w] of DOWN) {
        sample(src, u + ox, v + oy, t);
        dst.data[k] += w * t[0]; dst.data[k + 1] += w * t[1]; dst.data[k + 2] += w * t[2];
      }
      continue;
    }
    // Five boxes of four taps: centre (weight 1/2) and four corners (1/8 each).
    const boxes = [[[-1, -1], [1, -1], [-1, 1], [1, 1], .5]];
    for (const [cx, cy] of [[-1, -1], [1, -1], [-1, 1], [1, 1]])
      boxes.push([[cx - 1, cy - 1], [cx + 1, cy - 1], [cx - 1, cy + 1], [cx + 1, cy + 1], .125]);
    let total = 0; const sum = [0, 0, 0];
    for (const box of boxes) {
      const c = [0, 0, 0];
      for (const [ox, oy] of box.slice(0, 4)) { sample(src, u + ox, v + oy, t); c[0] += t[0] / 4; c[1] += t[1] / 4; c[2] += t[2] / 4; }
      const w = box[4] / (1 + fireflies * peak3(c));
      total += w; sum[0] += w * c[0]; sum[1] += w * c[1]; sum[2] += w * c[2];
    }
    dst.data[k] = sum[0] / total; dst.data[k + 1] = sum[1] / total; dst.data[k + 2] = sum[2] / total;
  }
  return dst;
}
const TENT = [];
for (let j = -1; j <= 1; j++) for (let i = -1; i <= 1; i++) TENT.push([i, j, (2 - Math.abs(i)) * (2 - Math.abs(j)) / 16]);
// Tent over the coarse level at fine texel (x, y): the fine centre lies at half its coordinate.
function tentAt(coarse, x, y, out) {
  const u = (x + 0.5) / 2, v = (y + 0.5) / 2, t = [0, 0, 0];
  out[0] = out[1] = out[2] = 0;
  for (const [i, j, w] of TENT) {
    sample(coarse, u + i, v + j, t);
    out[0] += w * t[0]; out[1] += w * t[1]; out[2] += w * t[2];
  }
  return out;
}
// The normalized pyramid blur of a full-size field (the value the output pass mixes in).
export function pyramidBloom(field, width, height, { levels = bloomLevels(width, height), fireflies = 0 } = {}) {
  const base = level(width, height);
  base.data.set(field);
  const downs = [down(base, fireflies)];
  for (let i = 1; i < levels; i++) downs.push(down(downs[i - 1]));
  let up = downs[levels - 1];
  const t = [0, 0, 0];
  for (let i = levels - 2; i >= 0; i--) {
    const fine = level(downs[i].w, downs[i].h);
    for (let y = 0; y < fine.h; y++) for (let x = 0; x < fine.w; x++) {
      tentAt(up, x, y, t);
      const k = (y * fine.w + x) * 3;
      for (let c = 0; c < 3; c++) fine.data[k + c] = downs[i].data[k + c] + t[c];
    }
    up = fine;
  }
  const out = new Float64Array(width * height * 3);
  for (let y = 0; y < height; y++) for (let x = 0; x < width; x++) {
    tentAt(up, x, y, t);
    const k = (y * width + x) * 3;
    for (let c = 0; c < 3; c++) out[k + c] = t[c] / levels;
  }
  return out;
}
function splatField(cx, cy, rgb, width, height) {
  const field = new Float64Array(width * height * 3);
  for (const t of splatPoint(cx, cy, rgb)) {
    if (t.x >= width || t.y >= height || !t.weight) continue;
    const k = (t.y * width + t.x) * 3;
    for (let c = 0; c < 3; c++) field[k + c] += t.rgb[c];
  }
  return field;
}
// The linear field a probe uploads for a schema-3 case: a bilinear splat, a flat grey or black.
export function pyramidField(ref, width = PW, height = PH) {
  if (ref.kind === 'constant' || ref.kind === 'empty') {
    const field = new Float64Array(width * height * 3);
    for (let i = 0; i < field.length; i++) field[i] = ref.inputLinear[i % 3];
    return field;
  }
  return splatField(ref.coord[0], ref.coord[1], ref.inputLinear, width, height);
}
export function fieldMoments(values, width) {
  let energy = 0, gx = 0, gy = 0;
  for (let i = 0; i < values.length; i++) {
    const pixel = Math.floor(i / 3), x = pixel % width, y = Math.floor(pixel / width), e = values[i] * LUMA[i % 3];
    energy += e; gx += x * e; gy += y * e;
  }
  return { energy, centroid: energy ? [gx / energy, gy / energy] : null };
}
// Root-mean-square radius of the halo about the source: a shape witness across phases.
function haloRadius(values, width, cx, cy) {
  let all = 0, second = 0;
  for (let i = 0; i < values.length; i++) {
    const pixel = Math.floor(i / 3), x = pixel % width, y = Math.floor(pixel / width), e = values[i] * LUMA[i % 3];
    all += e; second += e * ((x - cx) ** 2 + (y - cy) ** 2);
  }
  return all ? Math.sqrt(second / all) : 0;
}
// The reference of a point: its own energy and position (a linear filter with unit gain
// keeps both), and the double-precision pyramid response, which must agree with them.
export function measurePyramidPoint(cx, cy, rgb, { width = PW, height = PH, fireflies = 0 } = {}) {
  assertNum(cx, 'x', 0, width - 1); assertNum(cy, 'y', 0, height - 1);
  const input = fieldMoments(splatField(cx, cy, rgb, width, height), width);
  const response = pyramidBloom(splatField(cx, cy, rgb, width, height), width, height, { fireflies });
  const own = fieldMoments(response, width);
  return { coord: [cx, cy], inputLinear: rgb, supersampledEnergy: input.energy, supersampledCentroid: input.centroid,
    pyramidEnergy: own.energy, pyramidCentroid: own.centroid, radius: haloRadius(response, width, cx, cy),
    energyErrorVsSupersampled: relative(own.energy, input.energy), centroidErrorVsSupersampled: distance(own.centroid, input.centroid) };
}
export function buildPyramidSuite(finish = { filmic: true, temperature: 0, contrast: 1, saturation: 1, bloom: 0.12 }) {
  const f = normalizeFinish(finish);
  const phases32 = Array.from({ length: 32 }, (_, p) => ({ id: `pyramid_phase_${p}`, kind: 'phase', phase: p, ...measurePyramidPoint(40 + p / 8, 32, [8, 8, 8]) }));
  const centerEdge = [['pyramid_center', 48, 32], ['pyramid_edge_x0', 0, 32], ['pyramid_edge_xm', PW - 1, 32], ['pyramid_corner', 0, 0], ['pyramid_edge_y0', 48, 0], ['pyramid_edge_ym', 48, PH - 1]]
    .map(([id, x, y]) => ({ id, kind: id === 'pyramid_center' ? 'center' : 'edge', ...measurePyramidPoint(x, y, [8, 8, 8]) }));
  // Bright colour separately: a linear filter keeps the hue of the halo.
  const colour = [{ id: 'pyramid_warm', kind: 'center', ...measurePyramidPoint(48.375, 31.625, [12, 4, 0.5]) }];
  const constantGrey = [0.18, 2.0].map((v) => ({ id: 'pyramid_flat_' + v, kind: 'constant', coord: [48, 32], inputLinear: grey(v), level: v, analytic: grey(v) }));
  return {
    schemaVersion: PYRAMID_SCHEMA_VERSION, mode: 'cpu-reference', hardwareStatus: 'unverified-cpu-only', hardwarePassed: false,
    dimensions: { width: PW, height: PH }, levels: bloomLevels(PW, PH), exposure: 1, finish: f, gates: GATES,
    bloom: { phases32, centerEdge, colour, constantGrey, emptyField: { id: 'pyramid_empty', kind: 'empty', coord: [48, 32], inputLinear: grey(0) } },
  };
}
// Linear readbacks of the pyramid result before the mix, row-major RGB, one per case.
// Points compare with their own energy and position (3%, 0.5 px): an interior point
// keeps both exactly. A point at an edge compares with the double-precision pyramid,
// whose mirrored edge moves the centroid inward as the schema-2 kernel does.
export function evaluatePyramidProbe(input) {
  requireValue(input?.schemaVersion === PYRAMID_SCHEMA_VERSION && input.exposure === 1 &&
    input.dimensions?.width === PW && input.dimensions?.height === PH && input.levels === bloomLevels(PW, PH),
  `Expected schema 3, ${PW}x${PH} with ${bloomLevels(PW, PH)} levels at unity exposure`);
  const { device } = input;
  requireValue(['d3d12', 'webgpu'].includes(device?.backend) && device.isFallbackAdapter === false &&
    typeof device.adapter === 'string' && /\bRTX 4090\b/i.test(device.adapter) && device.input === 'rgba16f-linear' && device.driver?.trim?.() &&
    (device.backend !== 'webgpu' || device.browser?.trim?.()) && /^[a-f0-9]{40}$/.test(device.revision) &&
    [device.shaderSha256, device.playerSha256].every(hash => typeof hash === 'string' && /^[a-f0-9]{64}$/.test(hash)), 'Missing hardware provenance');
  const { bloom } = buildPyramidSuite(input.finish), failures = [];
  const fields = matchRows(input.bloomReadbacks, Object.values(bloom).flat(), 'bloomReadbacks');
  let maxEnergyErrorRatio = 0, maxCentroidErrorPx = 0, maxDarkLeak = 0, maxFieldError = 0, maxSourceOffsetPx = 0;
  const near = [];
  for (const [row, ref] of fields) {
    const { linearRGB } = row, flat = ref.kind === 'constant' || ref.kind === 'empty';
    requireValue(Array.isArray(linearRGB) && linearRGB.length === PW * PH * 3, ref.id + ' incomplete linearRGB');
    linearRGB.forEach((v) => assertNum(v, ref.id, 0, 65504));
    let err = 0, leak = 0;
    if (flat) {
      for (let i = 0; i < linearRGB.length; i++) {
        if (ref.kind === 'empty') leak = Math.max(leak, linearRGB[i]);
        else err = Math.max(err, relative(linearRGB[i], ref.analytic[i % 3]));
      }
    } else {
      const own = fieldMoments(linearRGB, PW);
      if (!own.energy) { failures.push(ref.id + ' empty impulse'); continue; }
      const edge = ref.kind === 'edge';
      const targetEnergy = edge ? ref.pyramidEnergy : ref.supersampledEnergy;
      const targetCentroid = edge ? ref.pyramidCentroid : ref.supersampledCentroid;
      err = relative(own.energy, targetEnergy);
      const shift = distance(own.centroid, targetCentroid);
      maxCentroidErrorPx = Math.max(maxCentroidErrorPx, shift);
      maxSourceOffsetPx = Math.max(maxSourceOffsetPx, distance(own.centroid, ref.coord));
      if (shift > GATES.maxBloomCentroidErrorPx) failures.push(ref.id + ' centroid err ' + shift);
      // Agreement with the double-precision field, as a witness that the GPU runs this filter.
      const expected = pyramidBloom(splatField(ref.coord[0], ref.coord[1], ref.inputLinear, PW, PH), PW, PH);
      let peak = 0, diff = 0;
      for (let i = 0; i < expected.length; i++) { peak = Math.max(peak, expected[i]); diff = Math.max(diff, Math.abs(expected[i] - linearRGB[i])); }
      maxFieldError = Math.max(maxFieldError, diff / peak);
      if (ref.kind === 'phase') near.push(haloRadius(linearRGB, PW, ref.coord[0], ref.coord[1]));
    }
    maxDarkLeak = Math.max(maxDarkLeak, leak); maxEnergyErrorRatio = Math.max(maxEnergyErrorRatio, err);
    if (leak > GATES.maxDarkLeak) failures.push(ref.id + ' dark leak ' + leak);
    if (err > GATES.maxBloomEnergyErrorRatio) failures.push(ref.id + ' energy err ' + err);
  }
  return { schemaVersion: PYRAMID_SCHEMA_VERSION, mode: 'offline-readbacks', hardwareStatus: 'unverified-offline', hardwarePassed: false,
    numericPassed: !failures.length, device,
    bloomSummary: { count: fields.length, maxEnergyErrorRatio, maxCentroidErrorPx, maxSourceOffsetPx, maxDarkLeak,
      maxFieldErrorOfPeak: maxFieldError, haloRadiusRange: near.length ? [Math.min(...near), Math.max(...near)] : null }, failures };
}
if (import.meta.main) {
  const args = process.argv.slice(2);
  try {
    if (!args.length || (args.length === 1 && args[0] === '--reference')) console.log(JSON.stringify(buildReferenceSuite(), null, 2));
    else if (args.length === 2 && args[0] === '--reference' && args[1] === '3') console.log(JSON.stringify(buildPyramidSuite(), null, 2));
    else if (args.length === 2 && args[0] === '--eval') {
      const capture = JSON.parse(readFileSync(args[1], 'utf8'));
      const report = capture?.schemaVersion === PYRAMID_SCHEMA_VERSION ? evaluatePyramidProbe(capture) : evaluateProbe(capture);
      console.log(JSON.stringify(report, null, 2));
      if (!report.numericPassed) process.exitCode = 1;
    } else throw Error('Usage: node finish-oracle.mjs [--reference [3] | --eval probe.json]');
  } catch (e) {
    console.error(JSON.stringify({ hardwarePassed: false, numericPassed: false, error: e.message }));
    process.exitCode = 2;
  }
}
