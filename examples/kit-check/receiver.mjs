// SPDX-License-Identifier: MIT
// check.mjs --receiver: shadow receivers on curved ground, from the frames of kit-check --receiver.
// receiver-<setup>.json lists every camera, the sun, the sheet, the saddle, the boxes and the
// cascade squares. Each pixel is traced here against the same triangles and boxes, so the lit
// ground, the true shadow edges and the contact lines are known without reading the renderer.
// Limits frozen before the first run (docs/sun-shadows.md):
//  - specks: a pixel of lit ground more than 4 px from any true shadow edge, from the sky, a box,
//    the edge of the fixture or a silhouette of the ground over ground farther away (added after
//    the first run: four samples there see two slopes), that is darker than the median of its 3 x 3 neighbourhood by
//    more than 6 SDR codes of luminance. Darkness the unshadowed frame of the same view also
//    has there (a silhouette, a crease in the shading) is shading, not a speck. Limit 0 in every
//    view and in each of the ten 10 cm camera steps after it, with cascades and nested pages.
//    This limit is not met yet: it is reported as "not met" and does not fail the run. What
//    fails the run is a regression bound on sun cascades at 1x (SPECK_BOUND below). The count
//    without the silhouette exclusion is reported beside it. The single sun map is reported
//    without a limit;
//  - contact, drawn with a point sun (Effects::penumbra 0): along lines from the back face of
//    a 5 cm cube, on a flat ground and on the sheet,
//    the first pixel darker than half way from the unshadowed to the ambient-only frame is at
//    most 1 texel of the shading page from the contact line, and every pixel after it in the
//    analytic shadow, farther than 1 texel from its sides and 2 texels from its far end, is
//    dark too. The depth tolerance shortens the far end along a low sun, as for the post's tip;
//  - wall: no lit pixel (at least half way to the unshadowed frame) in the wall's analytic
//    shadow farther than 2 texels from every edge of that shadow;
//  - panels: planes 0 to 8 degrees off the sun's rays with vertex normals that face the sun. Under a
//    lid 10 m above them no pixel, 0.3 m clear of a panel's edge, sees more than LID_LIGHT of the
//    sun. In the open the darkest and the mean visibility of each panel are reported. Added on
//    23 December 2026 before the shader change that it tests, with the limit chosen then;
//  - post: along the 2 cm post's shadow, from 1 texel past its base to 2 texels before its tip,
//    every cross-section is at least 30% darker than the unshadowed frame wherever two pixels
//    fit in the post's width (the rest is reported). As first written the rule also needed a
//    texel to fit in the width, which no cascade here does, so it enforced nothing. It was made
//    stricter before any shader change.
import assert from 'node:assert/strict';
import { once } from 'node:events';
import { readFileSync } from 'node:fs';
import { availableParallelism } from 'node:os';
import { join } from 'node:path';
import { parentPort, Worker, workerData } from 'node:worker_threads';
import { PNG } from 'pngjs';

const SPECK_CODES = 6, SPECK_EDGE = 4, SPECK_LIMIT = 0;
// A regression bound, chosen after the measurement and not the quality limit: twice the specks
// that sun cascades at 1x drew over all 88 views with the per-tap reference of 20 December 2026
// (11 on D3D12 and on WebGPU for each filter). The shaders before it drew about 10,570.
const SPECK_BOUND = { 'cascades-soft-1x': 22, 'cascades-compact-1x': 22, 'cascades-hard-1x': 22, 'cascades-contact-1x': 22 };
const CONTACT_TEXELS = 1, LEAK_TEXELS = 2, DARK = 0.5, POST_DROP = 0.3;
const LID_LIGHT = 0.02, PANEL_CLEAR = 0.3;
const SILHOUETTE = 1; // Pixels around a measured ground pixel that must all show the ground.

const sub = (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const add = (a, b) => [a[0] + b[0], a[1] + b[1], a[2] + b[2]];
const mul = (a, s) => [a[0] * s, a[1] * s, a[2] * s];
const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const norm = (a) => mul(a, 1 / Math.hypot(...a));

// A height grid drawn as the host draws it: quads split from (c, r) to (c + 1, r + 1).
function grid(n, spacing, origin, at) {
  const h = new Float64Array(n * n);
  for (let r = 0; r < n; ++r) for (let c = 0; c < n; ++c) h[r * n + c] = at(c, r);
  let lo = Infinity, hi = -Infinity, slope = 0;
  for (let r = 0; r + 1 < n; ++r)
    for (let c = 0; c + 1 < n; ++c) {
      const h00 = h[r * n + c], h10 = h[r * n + c + 1], h01 = h[(r + 1) * n + c], h11 = h[(r + 1) * n + c + 1];
      slope = Math.max(slope, Math.hypot(h10 - h00, h11 - h10), Math.hypot(h11 - h01, h01 - h00));
    }
  for (const v of h) { lo = Math.min(lo, v); hi = Math.max(hi, v); }
  const size = (n - 1) * spacing;
  return {
    box: [origin[0], lo, origin[2], origin[0] + size, hi, origin[2] + size],
    slope: slope / spacing,
    // Height and face normal at (x, z), or null outside.
    sample(x, z) {
      const u = (x - origin[0]) / spacing, v = (z - origin[2]) / spacing;
      if (!(u >= 0 && v >= 0 && u <= n - 1 && v <= n - 1)) return null;
      const c = Math.min(Math.floor(u), n - 2), r = Math.min(Math.floor(v), n - 2), fu = u - c, fv = v - r;
      const h00 = h[r * n + c], h10 = h[r * n + c + 1], h01 = h[(r + 1) * n + c], h11 = h[(r + 1) * n + c + 1];
      let gx, gz, y;
      if (fu >= fv) { gx = h10 - h00; gz = h11 - h10; y = h00 + gx * fu + gz * fv; }
      else { gx = h11 - h01; gz = h01 - h00; y = h00 + gz * fv + gx * fu; }
      return { y, n: norm([-gx / spacing, 1, -gz / spacing]) };
    },
  };
}
const flat = (half) => ({
  box: [-half, 0, -half, half, 0, half], slope: 0,
  sample: (x, z) => (Math.abs(x) <= half && Math.abs(z) <= half ? { y: 0, n: [0, 1, 0] } : null),
});

// Entry and exit of a ray through an axis-aligned box, or null.
function slab(o, d, box) {
  let t0 = 0, t1 = Infinity;
  for (let k = 0; k < 3; ++k) {
    if (Math.abs(d[k]) < 1e-12) {
      if (o[k] < box[k] - 1e-9 || o[k] > box[k + 3] + 1e-9) return null;
      continue;
    }
    let a = (box[k] - o[k]) / d[k], b = (box[k + 3] - o[k]) / d[k];
    if (a > b) [a, b] = [b, a];
    t0 = Math.max(t0, a); t1 = Math.min(t1, b);
  }
  return t0 <= t1 ? [t0, t1] : null;
}
// First hit of a ray on a height field: Lipschitz steps, then bisection.
function traceField(field, o, d) {
  if (field.slope === 0) {
    if (Math.abs(d[1]) < 1e-12) return null;
    const t = -o[1] / d[1];
    if (t <= 0) return null;
    const p = add(o, mul(d, t));
    return field.sample(p[0], p[2]) ? t : null;
  }
  const span = slab(o, d, [field.box[0], field.box[1] - 1e-3, field.box[2], field.box[3], field.box[4] + 1e-3, field.box[5]]);
  if (!span) return null;
  const rate = field.slope * Math.hypot(d[0], d[2]) + Math.abs(d[1]);
  let t = span[0], last = t;
  const gap = (t) => {
    const s = field.sample(o[0] + d[0] * t, o[2] + d[2] * t);
    return s ? o[1] + d[1] * t - s.y : Infinity;
  };
  let g = gap(t);
  if (g <= 0) return t;
  for (let i = 0; i < 100000 && t <= span[1]; ++i) {
    if (g <= 1e-5) return t;
    last = t;
    t += Math.max((g * 0.95) / rate, 2e-4);
    g = gap(t);
    if (g <= 0) {
      let a = last, b = t;
      for (let k = 0; k < 40; ++k) {
        const m = 0.5 * (a + b);
        if (gap(m) > 0) a = m; else b = m;
      }
      return b;
    }
  }
  return null;
}
function traceBox(b, o, d) {
  const rel = sub(o, b.centre), lo = [dot(rel, b.x), dot(rel, b.y), dot(rel, b.z)];
  const ld = [dot(d, b.x), dot(d, b.y), dot(d, b.z)];
  const span = slab(lo, ld, [-b.half[0], -b.half[1], -b.half[2], b.half[0], b.half[1], b.half[2]]);
  return span && span[1] > 0 ? Math.max(span[0], 0) : null;
}

function makeScene(meta, fixture) {
  const s = meta.sheet, q = meta.saddle;
  const sheet = () => grid(s.n, s.spacing, s.origin, (c, r) => s.amp * Math.sin(c * s.u) * Math.cos(r * s.v));
  const saddle = () => grid(q.n, q.spacing, q.origin, (c, r) => q.k * (q.origin[0] + c * q.spacing) * (q.origin[2] + r * q.spacing));
  if (fixture === 'sheet') return { field: sheet(), boxes: [] };
  if (fixture === 'saddle') return { field: saddle(), boxes: [] };
  if (fixture === 'cube-sheet') return { field: sheet(), boxes: [meta.boxes[3]] };
  return { field: flat(40), boxes: meta.boxes.slice(0, 3) };
}
const scenes = new Map();
function sceneOf(meta, fixture) {
  const key = fixture === 'cube-flat' || fixture === 'wall' || fixture === 'post' ? 'flat' : fixture;
  if (!scenes.has(key)) scenes.set(key, makeScene(meta, fixture));
  return scenes.get(key);
}

// Whether a point sees the sun, and which caster blocks it: -1 none, 0 the ground, 1 + i box i.
function blocker(scene, p, normal, toSun) {
  const o = add(p, mul(normal, 1e-4));
  for (const [i, b] of scene.boxes.entries()) if (traceBox(b, o, toSun) !== null) return 1 + i;
  if (dot(normal, toSun) <= 0) return 0;
  return traceField(scene.field, o, toSun) !== null ? 0 : -1;
}

function lens(meta, frame) {
  const f = frame.forward, side = norm(cross(f, [0, 1, 0])), up = cross(side, f);
  const { width, height } = meta, hy = Math.tan(frame.fovY / 2), hx = hy * width / height;
  return {
    eye: frame.eye, width, height,
    project(p) {
      const d = sub(p, frame.eye), z = dot(d, f);
      return [(dot(d, side) / (z * hx) * 0.5 + 0.5) * width, (0.5 - dot(d, up) / (z * hy) * 0.5) * height, z];
    },
    ray(px, py) {
      const x = (px / width) * 2 - 1, y = 1 - (py / height) * 2;
      return norm(add(f, add(mul(side, x * hx), mul(up, y * hy))));
    },
    // Metres per pixel at a view depth.
    footprint: (z) => (2 * z * hy) / height,
  };
}

// Per pixel: 0 sky, 1 ground, 2 a box; the hit; and whether the ground sees the sun.
const traced = new Map(), given = new Map(); // given: from another thread, without the scene and the lens.
const viewOf = (frame) => `${frame.fixture}|${frame.elevation}|${frame.step}`;
function trace(meta, frame) {
  const key = viewOf(frame);
  if (traced.has(key)) return traced.get(key);
  const scene = sceneOf(meta, frame.fixture), cam = lens(meta, frame), { width, height } = meta;
  if (given.has(key)) {
    traced.set(key, { ...given.get(key), cam, scene });
    return traced.get(key);
  }
  const shared = (Type, count) => new Type(new SharedArrayBuffer(count * Type.BYTES_PER_ELEMENT));
  const kind = shared(Uint8Array, width * height), lit = shared(Uint8Array, width * height), points = shared(Float64Array, width * height * 3);
  for (let y = 0; y < height; ++y)
    for (let x = 0; x < width; ++x) {
      const d = cam.ray(x + 0.5, y + 0.5), i = y * width + x;
      let t = traceField(scene.field, frame.eye, d), hit = t === null ? 0 : 1;
      for (const b of scene.boxes) {
        const u = traceBox(b, frame.eye, d);
        if (u !== null && (t === null || u < t)) { t = u; hit = 2; }
      }
      kind[i] = hit;
      if (!hit) continue;
      const p = add(frame.eye, mul(d, t));
      points.set(p, i * 3);
      if (hit === 1) {
        const s = scene.field.sample(p[0], p[2]);
        lit[i] = s && blocker(scene, [p[0], s.y, p[2]], s.n, frame.toSun) < 0 ? 1 : 0;
      }
    }
  const result = { kind, lit, points, cam, scene };
  traced.set(key, result);
  return result;
}

// The page that shades a point and its texel, as pageVisibility picks it, or null.
function texel(frame, p) {
  const cs = frame.cascades;
  if (!cs.length) return null;
  const f = mul(frame.toSun, -1);
  const x = norm(cross(f, Math.abs(f[1]) < 0.999 ? [0, 1, 0] : [0, 0, 1])), y = cross(x, f);
  for (const [i, c] of cs.entries()) {
    const edge = Math.max(Math.abs(dot(x, p) - c.cx), Math.abs(dot(y, p) - c.cy)) / c.half;
    if (edge > 1) continue;
    return edge <= 0.85 || i + 1 === cs.length ? c.texel : Math.max(c.texel, cs[i + 1].texel);
  }
  return null;
}

function image(dir, setup, frame) {
  const png = PNG.sync.read(readFileSync(join(dir, `receiver-${setup}-${frame}.png`)));
  const lum = new Float64Array(png.width * png.height);
  for (let i = 0; i < lum.length; ++i)
    lum[i] = 0.2126 * png.data[i * 4] + 0.7152 * png.data[i * 4 + 1] + 0.0722 * png.data[i * 4 + 2];
  return { width: png.width, height: png.height, lum };
}
function median3(img) {
  const { width: w, height: h, lum } = img, out = new Float64Array(w * h), v = new Float64Array(9);
  for (let y = 1; y + 1 < h; ++y)
    for (let x = 1; x + 1 < w; ++x) {
      let k = 0;
      for (let j = -1; j <= 1; ++j) for (let i = -1; i <= 1; ++i) v[k++] = lum[(y + j) * w + x + i];
      v.sort();
      out[y * w + x] = v[4];
    }
  return out;
}
// Pixels whose square neighbourhood of radius r all pass `ok`.
function erode(w, h, ok, r) {
  const rows = new Uint8Array(w * h), out = new Uint8Array(w * h);
  for (let y = 0; y < h; ++y) {
    let run = 0;
    const line = new Int32Array(w);
    for (let x = 0; x < w; ++x) { run = ok[y * w + x] ? run + 1 : 0; line[x] = run; }
    for (let x = 0; x < w; ++x) rows[y * w + x] = x + r < w && line[x + r] >= 2 * r + 1 ? 1 : 0;
  }
  for (let x = 0; x < w; ++x) {
    let run = 0;
    const line = new Int32Array(h);
    for (let y = 0; y < h; ++y) { run = rows[y * w + x] ? run + 1 : 0; line[y] = run; }
    for (let y = 0; y < h; ++y) out[y * w + x] = y + r < h && line[y + r] >= 2 * r + 1 ? 1 : 0;
  }
  return out;
}

// Specks in one view: lit ground, 4 px clear of every edge, darker than its 3 x 3 median.
export function specks(dir, meta, frame, offFrame) {
  const t = trace(meta, frame), { width: w, height: h } = meta;
  const on = image(dir, meta.setup, frame.name), off = image(dir, meta.setup, offFrame.name);
  const ground = new Uint8Array(w * h);
  for (let i = 0; i < w * h; ++i) ground[i] = t.kind[i] === 1 && t.lit[i] ? 1 : 0;
  const before = erode(w, h, ground, SPECK_EDGE); // The rule as first frozen, for the report.
  // A silhouette: the distance to the ground jumps by more than 5% from one pixel to the next.
  const far = (i) => Math.hypot(t.points[i * 3] - frame.eye[0], t.points[i * 3 + 1] - frame.eye[1], t.points[i * 3 + 2] - frame.eye[2]);
  for (let y = 0; y < h; ++y)
    for (let x = 0; x < w; ++x) {
      const i = y * w + x;
      if (!ground[i]) continue;
      for (const j of [x + 1 < w ? i + 1 : -1, y + 1 < h ? i + w : -1])
        if (j >= 0 && t.kind[j] === 1 && Math.abs(far(i) - far(j)) > 0.05 * Math.min(far(i), far(j))) ground[i] = ground[j] = 0;
    }
  const flank = erode(w, h, ground, SPECK_EDGE);
  const mOn = median3(on), mOff = median3(off);
  const found = [];
  let area = 0, silhouettes = 0;
  for (let y = 1; y + 1 < h; ++y)
    for (let x = 1; x + 1 < w; ++x) {
      const i = y * w + x;
      if (!before[i]) continue;
      if (!(on.lum[i] < mOn[i] - SPECK_CODES && !(off.lum[i] < mOff[i] - SPECK_CODES))) {
        if (flank[i]) ++area;
        continue;
      }
      if (flank[i]) ++area, found.push([x, y]);
      else ++silhouettes;
    }
  return { count: found.length, raw: found.length + silhouettes, area, at: found.slice(0, 8) };
}

// Linear visibility of the sun at a pixel from the shadowed, unshadowed and ambient-only frames.
const decode = (code) => { const v = code / 255; return v <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4; };
function visibility(dir, setup, frames) {
  const [on, off, amb] = frames.map((f) => image(dir, setup, f.name));
  const v = new Float64Array(on.lum.length);
  for (let i = 0; i < v.length; ++i) {
    const lo = decode(amb.lum[i]), hi = decode(off.lum[i]);
    v[i] = hi - lo > 0.01 ? (decode(on.lum[i]) - lo) / (hi - lo) : NaN;
  }
  return v;
}

// A ground pixel that shows the sample point, clear of boxes and sky, and its visibility.
function readAt(meta, t, v, q) {
  const [px, py, z] = t.cam.project(q), x = Math.floor(px), y = Math.floor(py), w = meta.width;
  if (z <= 0 || x < SILHOUETTE || y < SILHOUETTE || x + SILHOUETTE >= w || y + SILHOUETTE >= meta.height) return null;
  for (let j = -SILHOUETTE; j <= SILHOUETTE; ++j)
    for (let i = -SILHOUETTE; i <= SILHOUETTE; ++i) if (t.kind[(y + j) * w + x + i] !== 1) return null;
  const k = y * w + x, p = [t.points[k * 3], t.points[k * 3 + 1], t.points[k * 3 + 2]];
  if (Math.hypot(...sub(p, q)) > 2 * t.cam.footprint(z) + 1e-3) return null;
  return Number.isNaN(v[k]) ? null : v[k];
}
const onGround = (scene, q) => { const s = scene.field.sample(q[0], q[2]); return s ? [[q[0], s.y, q[2]], s.n] : null; };

function contact(dir, meta, frames, box) {
  const [frame] = frames, t = trace(meta, frame), v = visibility(dir, meta.setup, frames);
  const b = meta.boxes[box], n = b.y, light = mul(frame.toSun, -1);
  const u = norm(sub(light, mul(n, dot(light, n))));
  const base = add(add(b.centre, mul(b.y, -(b.half[1] - 0.001))), mul(b.z, -b.half[2]));
  const T = texel(frame, base);
  const reach = Math.max(0, b.half[0] - T), lines = [];
  const lateral = reach > 0 ? Math.max(1, Math.ceil(reach / (T / 4))) : 0;
  let worstGap = 0, holes = 0, measured = 0;
  for (let l = -lateral; l <= lateral; ++l) {
    const start = add(base, mul(b.x, lateral ? (l / lateral) * reach : 0));
    const samples = [];
    for (let k = 0; k * (T / 8) < 3; ++k) {
      const g = onGround(t.scene, add(start, mul(u, k * (T / 8))));
      if (!g) break;
      const shade = blocker(t.scene, g[0], g[1], frame.toSun) >= 0;
      if (!shade && k > 0 && samples.some((s) => s.shade)) break;
      samples.push({ s: k * (T / 8), shade, v: readAt(meta, t, v, g[0]) });
    }
    const end = Math.max(0, ...samples.filter((s) => s.shade).map((s) => s.s));
    const first = samples.find((s) => s.v !== null);
    const dark = samples.find((s) => s.v !== null && s.v < DARK);
    const gap = !first || first.s > CONTACT_TEXELS * T ? Infinity : dark ? dark.s : Infinity;
    worstGap = Math.max(worstGap, gap);
    for (const s of samples)
      if (s.v !== null && s.shade && dark && s.s >= dark.s && s.s <= end - 2 * T && s.v >= DARK) ++holes;
    measured += samples.filter((s) => s.v !== null).length;
    lines.push(gap);
  }
  return { texel: T, gap: worstGap, holes, measured, lines: lines.length };
}

function leak(dir, meta, frames) {
  const [frame] = frames, t = trace(meta, frame), v = visibility(dir, meta.setup, frames);
  const { width: w, height: h } = meta;
  let inside = 0, leaks = 0;
  const first = [];
  for (let y = SILHOUETTE; y + SILHOUETTE < h; ++y)
    for (let x = SILHOUETTE; x + SILHOUETTE < w; ++x) {
      const i = y * w + x;
      if (t.kind[i] !== 1 || Number.isNaN(v[i])) continue;
      const p = [t.points[i * 3], 0, t.points[i * 3 + 2]];
      if (blocker(t.scene, p, [0, 1, 0], frame.toSun) !== 2) continue; // Box 1 is the wall.
      const T = texel(frame, p);
      let clear = true;
      for (let a = 0; a < 16 && clear; ++a) {
        const q = [p[0] + LEAK_TEXELS * T * Math.cos((a * Math.PI) / 8), 0, p[2] + LEAK_TEXELS * T * Math.sin((a * Math.PI) / 8)];
        clear = blocker(t.scene, q, [0, 1, 0], frame.toSun) === 2;
      }
      let ground = true;
      for (let j = -SILHOUETTE; j <= SILHOUETTE; ++j)
        for (let k = -SILHOUETTE; k <= SILHOUETTE; ++k) if (t.kind[(y + j) * w + x + k] !== 1) ground = false;
      if (!clear || !ground) continue;
      ++inside;
      if (v[i] >= DARK) { ++leaks; if (first.length < 4) first.push([x, y]); }
    }
  return { inside, leaks, first };
}

// The sun on each panel: its greatest, mean and least visibility away from the edges.
function panelLight(dir, meta, frames) {
  const cam = lens(meta, frames[0]), v = visibility(dir, meta.setup, frames);
  return meta.panels.map((panel) => {
    let most = 0, least = Infinity, sum = 0, count = 0;
    const [u, w] = [panel.half[0] - PANEL_CLEAR, panel.half[2] - PANEL_CLEAR];
    for (let a = -1; a <= 1; a += 0.05)
      for (let b = -1; b <= 1; b += 0.025) {
        const [x, y] = cam.project(add(panel.centre, add(mul(panel.x, a * u), mul(panel.z, b * w))));
        const value = v[Math.floor(y) * meta.width + Math.floor(x)];
        if (Number.isNaN(value)) continue;
        most = Math.max(most, value), least = Math.min(least, value), sum += value, ++count;
      }
    return { angle: panel.angle, most, least, mean: sum / count, count, texel: texel(frames[0], panel.centre) };
  });
}

function postShadow(dir, meta, frames) {
  const [frame] = frames, t = trace(meta, frame), v = visibility(dir, meta.setup, frames);
  const b = meta.boxes[2], along = norm([-frame.toSun[0], 0, -frame.toSun[2]]);
  const base = [b.centre[0] - b.z[0] * b.half[2], 0, b.centre[2] - b.z[2] * b.half[2]];
  let end = 0;
  for (let s = 0; s < 40; s += 0.005) if (blocker(t.scene, add(base, mul(along, s)), [0, 1, 0], frame.toSun) === 3) end = s;
  let enforced = 0, broken = 0, reported = 0, weak = 0, faintest = 0;
  const where = [];
  const T0 = texel(frame, base);
  for (let s = T0; s <= end - 2 * T0; s += T0 / 4) {
    const q = add(base, mul(along, s)), T = texel(frame, q);
    if (s < T || s > end - 2 * T) continue;
    const z = t.cam.project(q)[2], px = t.cam.footprint(z);
    const halfWidth = b.half[0] + 2 * px;
    // Only cross-sections wholly inside the image: half of one at a border reads as lit.
    const inside = [-halfWidth, halfWidth].every((o) => {
      const [x, y] = t.cam.project(add(q, mul(b.x, o)));
      return x >= SILHOUETTE + 1 && y >= SILHOUETTE + 1 && x < meta.width - SILHOUETTE - 1 && y < meta.height - SILHOUETTE - 1;
    });
    if (!inside) continue;
    let least = Infinity;
    for (let o = -halfWidth; o <= halfWidth; o += px / 2) {
      const r = readAt(meta, t, v, add(q, mul(b.x, o)));
      if (r !== null) least = Math.min(least, r);
    }
    if (least === Infinity) continue;
    const ok = least <= 1 - POST_DROP;
    if (px <= b.half[0]) {
      ++enforced;
      faintest = Math.max(faintest, least);
      if (!ok && ++broken <= 4) where.push(`${s.toFixed(3)} m: ${least.toFixed(2)}`);
    }
    else { ++reported; if (!ok) ++weak; }
  }
  return { enforced, broken, reported, weak, faintest, where };
}

// A few at a time: every view is traced once, then every setup is measured with what was found.
export async function checkReceiver(dir) {
  const { setups } = JSON.parse(readFileSync(join(dir, 'receiver-cascades-soft-1x.json'), 'utf8'));
  const run = async (jobs) => {
    const done = [];
    let next = 0;
    await Promise.all(Array.from({ length: Math.min(jobs.length, Math.max(1, Math.floor(availableParallelism() / 2))) }, async () => {
      while (next < jobs.length) {
        const at = next++;
        [done[at]] = await once(new Worker(new URL(import.meta.url), { workerData: { receiver: dir, ...jobs[at] } }), 'message');
      }
    }));
    return done;
  };
  const { frames } = JSON.parse(readFileSync(join(dir, `receiver-${setups[0]}.json`), 'utf8'));
  const views = await run([...new Map(frames.map((frame) => [viewOf(frame), frame.name]))].map(([, view]) => ({ view, setup: setups[0] })));
  const parts = await run(setups.map((setup) => ({ setup, views })));
  return Object.fromEntries(['results', 'failures', 'unmet'].map((key) => [key, parts.flatMap((part) => part[key])]));
}

function checkSetups(dir, setups) {
  const results = [], failures = [], unmet = [];
  for (const setup of setups) {
    const meta = JSON.parse(readFileSync(join(dir, `receiver-${setup}.json`), 'utf8'));
    const byName = Object.fromEntries(meta.frames.map((f) => [f.name, f]));
    if (meta.same) {
      const picture = (name, frame) => readFileSync(join(dir, `receiver-${name}-${frame.name}.png`));
      const views = meta.frames.filter((f) => !f.step), other = views.filter((f) => !picture(setup, f).equals(picture(meta.same, f)));
      results.push(`${setup}: ${views.length - other.length} of ${views.length} pictures are ${meta.same} to the byte`);
      if (other.length) failures.push(`${setup}: ${other.length} pictures differ from ${meta.same}, first ${other[0].name}`);
      continue;
    }
    const limited = meta.sun !== 'map';
    // Specks in each view and its ten steps.
    const rows = [];
    let total = 0, raw = 0, views = 0;
    for (const fixture of ['sheet', 'saddle'])
      for (const e of [5, 11, 25, 60]) {
        const counts = [];
        for (let s = 0; s <= 10; ++s) {
          const stem = `${fixture}-e${e}-s${String(s).padStart(2, '0')}`;
          const r = specks(dir, meta, byName[`${stem}-on`], byName[`${stem}-off`]);
          counts.push(r.count);
          raw += r.raw;
          if (limited && r.count > SPECK_LIMIT) ++views;
        }
        total += counts.reduce((a, b) => a + b, 0);
        rows.push(`${fixture} ${e}°: ${counts[0]} (steps ${counts.slice(1).join(' ')})`);
      }
    results.push(`${setup} specks ${total} (${raw} counting silhouettes): ${rows.join('; ')}`);
    if (!limited) continue;
    if (views) unmet.push(`${setup}: ${total} specks in ${views} of 88 views`);
    if (setup in SPECK_BOUND && total > SPECK_BOUND[setup])
      failures.push(`${setup}: ${total} specks over all views, above the regression bound of ${SPECK_BOUND[setup]}`);
    const lit = (fixture, e) => ['on', 'off', 'ambient'].map((k) => byName[`${fixture}-e${e}-${k}`]);
    const under = panelLight(dir, meta, lit('lid', 60)), clear = panelLight(dir, meta, lit('open', 60));
    results.push(`${setup} panels, texel ${(under[0].texel * 100).toFixed(1)} cm, most sun under the lid: ${under.map((p) => `${p.angle}° ${p.most.toFixed(2)}`).join(', ')}`);
    results.push(`${setup} panels in the open, mean and least: ${clear.map((p) => `${p.angle}° ${p.mean.toFixed(2)} ${p.least.toFixed(2)}`).join(', ')}`);
    for (const p of under)
      if (!p.count || p.most > LID_LIGHT) failures.push(`${setup}: a panel ${p.angle}° off the rays sees ${p.most.toFixed(2)} of the sun through the lid`);
    for (const e of [11, 60]) {
      for (const [fixture, box] of [['cube-flat', 0], ['cube-sheet', 3]]) {
        const c = contact(dir, meta, lit(fixture, e), box);
        results.push(`${setup} ${fixture} ${e}°: gap ${(c.gap * 100).toFixed(2)} cm for a texel of ${(c.texel * 100).toFixed(2)} cm, ` +
          `${c.holes} lit pixels in the shadow, ${c.measured} samples on ${c.lines} lines`);
        if (!(c.gap <= CONTACT_TEXELS * c.texel)) failures.push(`${setup} ${fixture} ${e}°: the shadow starts ${(c.gap * 100).toFixed(2)} cm from the contact line, a texel is ${(c.texel * 100).toFixed(2)} cm`);
        if (c.holes) failures.push(`${setup} ${fixture} ${e}°: ${c.holes} lit samples inside the cube's shadow`);
      }
      const l = leak(dir, meta, lit('wall', e));
      results.push(`${setup} wall ${e}°: ${l.leaks} lit of ${l.inside} pixels more than ${LEAK_TEXELS} texels inside the shadow`);
      if (l.leaks || !l.inside) failures.push(`${setup} wall ${e}°: ${l.leaks} lit of ${l.inside} inner pixels, first at ${JSON.stringify(l.first)}`);
      const p = postShadow(dir, meta, lit('post', e));
      results.push(`${setup} post ${e}°: ${p.broken} of ${p.enforced} cross-sections lighter than ${1 - POST_DROP} (faintest ${p.faintest.toFixed(2)}), ` +
        `${p.weak} of ${p.reported} unresolved ones reported`);
      if (p.broken || !p.enforced)
        failures.push(`${setup} post ${e}°: ${p.broken} of ${p.enforced} cross-sections broken, at ${p.where.join(', ')} from the base`);
    }
  }
  return { results, failures, unmet };
}

if (workerData?.receiver) {
  const { receiver: dir, setup, view, views } = workerData;
  if (view) {
    const meta = JSON.parse(readFileSync(join(dir, `receiver-${setup}.json`), 'utf8')), frame = meta.frames.find((f) => f.name === view);
    const { kind, lit, points } = trace(meta, frame);
    parentPort.postMessage([viewOf(frame), { kind, lit, points }]);
  } else {
    for (const [key, found] of views) given.set(key, found);
    parentPort.postMessage(checkSetups(dir, [setup]));
  }
}
