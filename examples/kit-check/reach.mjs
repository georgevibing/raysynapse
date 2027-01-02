// SPDX-License-Identifier: MIT
// Measure the camera-fitted sun cascades drawn by kit-check against analytic shadows.
// reach.json and motion.json list the cameras, the sun and every box. The cascades are
// fitted here again from the same rules as raysynapse/render/shadow-pages.hpp, so a frame can
// be checked without reading anything back from the renderer but its pixels.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

// Frozen before tuning (docs/sun-shadows.md). Report a failure; never widen one after it.
const SHADOW_DROP = 0.3; // Mean luminance inside a footprint at least 30% below the lit ground beside it.
const PENUMBRA = 0.04; // Metres from 10% to 90% across the 2 m post's edge, 1 m above its base.
const EDGE_TEXELS = 1; // Edge movement between consecutive frames, in texels of its cascade.
const SEAM_CODES = 2; // Luminance step across a cascade blend band, in 8-bit codes.
const GHOST_CODES = 2; // A frame after a cut against a pipeline that never saw the earlier view.
// How the measurements are taken, also fixed before the first run.
const MARGIN = (texel) => 1.5 * texel + 0.1; // Distance from an analytic shadow edge for clear pixels.
const MIN_PIXELS = 20;
const MIN_CONTRAST = 15; // Codes between lit and shadowed ends of an edge segment.
const MIN_MEASURED = 48; // Of the 64 edge points, read in two frames running in every sequence.
const EDGE_ACROSS = 4; // Texels across an edge each side of a point, binned.
const EDGE_BINS = 16; // Bins across an edge, half a texel each.
const EDGE_SAMPLES = 4; // Pixels in every bin, or the image does not resolve the edge.
const EDGE_STEPS = 8; // Texel-wide stretches along an edge, up to 5 m each way, holding a pixel.
// The 64 edge points of each motion sequence: the raised turn spans the beam's shadow, the
// raised dolly the near posts and the beam's start, and the eye-height turn and walk the
// beam's shadow from 5 to 70 m away. Post ranges are metres from a shadow's base along its
// long edges 0 and 1; beam ranges are world x. Fixed from geometry before measuring.
const SEQUENCE_POINTS = {
  yaw: [{ box: 'beam', edge: 0, from: 4, to: 140, count: 32 }, { box: 'beam', edge: 1, from: 4, to: 140, count: 32 }],
  dolly: [
    { box: 1, edge: 0, from: 1, to: 13, count: 16 }, { box: 1, edge: 1, from: 7, to: 13, count: 16 },
    { box: 0, edge: 1, from: 3, to: 13, count: 16 }, { box: 'beam', edge: 0, from: 8, to: 54, count: 16 },
  ],
  'eye-yaw': [{ box: 'beam', edge: 0, from: 100, to: 156, count: 32 }, { box: 'beam', edge: 1, from: 100, to: 156, count: 32 }],
  'eye-dolly': [{ box: 'beam', edge: 0, from: 95, to: 145, count: 32 }, { box: 'beam', edge: 1, from: 95, to: 145, count: 32 }],
};

const sub = (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const add = (a, b) => [a[0] + b[0], a[1] + b[1], a[2] + b[2]];
const mul = (a, s) => [a[0] * s, a[1] * s, a[2] * s];
const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const norm = (a) => mul(a, 1 / Math.hypot(...a));

// The renderer's Perspective: right-handed, y up, depth along forward.
function lens(frame, width, height) {
  const f = frame.forward, side = norm(cross(f, [0, 1, 0])), up = cross(side, f);
  const aspect = width / height, ortho = frame.ortho > 0;
  const hy = ortho ? frame.ortho / 2 : Math.tan(frame.fovY / 2), hx = hy * aspect;
  return {
    ...frame, side, up, hx, hy, ortho, width, height,
    // Continuous pixel coordinates, pixel centres at i + 0.5, and depth along forward.
    project(p) {
      const d = sub(p, frame.eye), z = dot(d, f), w = ortho ? 1 : z;
      return [(dot(d, side) / (w * hx) * 0.5 + 0.5) * width, (0.5 - dot(d, up) / (w * hy) * 0.5) * height, z];
    },
    ray(px, py) {
      const x = (px / width) * 2 - 1, y = 1 - (py / height) * 2;
      const across = add(mul(side, x * hx), mul(up, y * hy));
      return ortho ? { origin: add(frame.eye, across), dir: f } : { origin: frame.eye, dir: add(f, across) };
    },
  };
}

// Fitted cascades, as Set::build makes them: splits, bounding spheres, snapped squares and a
// depth range over the casters toward the sun and the receivers away from it. `at` picks a
// cascade the way pageVisibility does, blending in the outer 15% of the square or the depth.
// The ground and every box count as casters and receivers.
function cascades(meta, cam) {
  const toSun = norm(meta.toSun), f = mul(toSun, -1);
  const x = norm(cross(f, Math.abs(f[1]) < 0.999 ? [0, 1, 0] : [0, 0, 1])), y = cross(x, f);
  const ax = x.map(Math.abs), ay = y.map(Math.abs), az = toSun.map(Math.abs);
  const n = cam.ortho ? 1 : meta.cascades, near = cam.near, reach = Math.min(meta.distance, cam.far);
  const k2 = cam.hx * cam.hx + cam.hy * cam.hy;
  const boxes = [...meta.boxes, meta.ground].map((b) => ({
    c: mul(add(b.min, b.max), 0.5), h: mul(sub(b.max, b.min), 0.5),
  }));
  const out = [];
  let from = near;
  for (let i = 1; i <= n; ++i) {
    const t = i / n;
    const to = i === n ? reach : meta.split * near * Math.pow(reach / near, t) + (1 - meta.split) * (near + (reach - near) * t);
    let along, radius;
    if (cam.ortho) {
      along = 0.5 * (from + to);
      radius = Math.sqrt(0.25 * (to - from) ** 2 + k2);
    } else {
      along = Math.min(to, 0.5 * (from + to) * (1 + k2));
      radius = Math.max(Math.sqrt((along - from) ** 2 + k2 * from * from), Math.sqrt((to - along) ** 2 + k2 * to * to));
    }
    const centre = add(cam.eye, mul(cam.forward, along));
    const r = radius * 1.02, step = (2 * r) / meta.interior;
    const middle = [dot(x, centre), dot(y, centre), dot(toSun, centre)];
    let top = r, low = r;
    for (const b of boxes) {
      const at = [dot(x, b.c), dot(y, b.c), dot(toSun, b.c)], half = [dot(ax, b.h), dot(ay, b.h), dot(az, b.h)];
      if (Math.abs(at[0] - middle[0]) > half[0] + r + step || Math.abs(at[1] - middle[1]) > half[1] + r + step) continue;
      top = Math.max(top, at[2] + half[2] - middle[2]);
      low = Math.max(low, middle[2] - (at[2] - half[2]));
    }
    const spare = 0.25 * (top + low + 2 * step);
    const quantize = (v) => r * 2 ** Math.ceil(Math.log2((v + step + spare) / r));
    const above = quantize(top), below = quantize(low);
    const snap = (axis) => Math.round(dot(axis, centre) / step) * step;
    out.push({ r, texel: step, cx: snap(x), cy: snap(y), bottom: snap(toSun) - below, range: above + below, from, to });
    from = to;
  }
  return {
    list: out,
    at(p) {
      let blend = 0, previous = -1;
      for (let i = 0; i < out.length; ++i) {
        const c = out[i];
        const z = (dot(toSun, p) - c.bottom) / c.range;
        const edge = Math.max(Math.abs(dot(x, p) - c.cx) / c.r, Math.abs(dot(y, p) - c.cy) / c.r, Math.abs(2 * z - 1));
        if (edge > 1 && blend > 0) return { index: previous, blend: 0, edge, texel: out[previous].texel };
        if (edge > 1) continue;
        if (blend > 0) return { index: previous, blend, edge, texel: Math.max(out[previous].texel, c.texel) };
        if (edge <= 0.85 || i + 1 === out.length) return { index: i, blend: 0, edge, texel: c.texel };
        previous = i;
        blend = Math.min(1, Math.max(0, (edge - 0.85) / 0.15));
      }
      return null;
    },
  };
}

function slab(origin, dir, box) {
  let t0 = 0, t1 = Infinity;
  for (let a = 0; a < 3; ++a) {
    if (Math.abs(dir[a]) < 1e-12) {
      if (origin[a] < box.min[a] || origin[a] > box.max[a]) return Infinity;
      continue;
    }
    let u = (box.min[a] - origin[a]) / dir[a], v = (box.max[a] - origin[a]) / dir[a];
    if (u > v) [u, v] = [v, u];
    t0 = Math.max(t0, u);
    t1 = Math.min(t1, v);
    if (t0 > t1) return Infinity;
  }
  return t0;
}

// Ground footprint of a box lit along toSun: the convex hull of its projected corners.
function footprint(box, toSun) {
  const pts = [];
  for (let i = 0; i < 8; ++i) {
    const c = [i & 1 ? box.max[0] : box.min[0], i & 2 ? box.max[1] : box.min[1], i & 4 ? box.max[2] : box.min[2]];
    const t = c[1] / toSun[1];
    pts.push([c[0] - t * toSun[0], c[2] - t * toSun[2], c[1]]);
  }
  pts.sort((a, b) => a[0] - b[0] || a[1] - b[1]);
  const turn = (o, a, b) => (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]);
  const hull = [];
  for (const pass of [pts, [...pts].reverse()]) {
    const start = hull.length;
    for (const p of pass) {
      while (hull.length >= start + 2 && turn(hull[hull.length - 2], hull[hull.length - 1], p) <= 0) hull.pop();
      hull.push(p);
    }
    hull.pop();
  }
  return hull; // Counter-clockwise in (x, z), third value is the source height.
}
// Signed distance to a convex counter-clockwise polygon in (x, z): positive inside.
function signed(hull, q) {
  let inside = Infinity, nearest = Infinity;
  for (let i = 0; i < hull.length; ++i) {
    const a = hull[i], b = hull[(i + 1) % hull.length];
    const ex = b[0] - a[0], ez = b[1] - a[1], len2 = ex * ex + ez * ez;
    inside = Math.min(inside, (ex * (q[1] - a[1]) - ez * (q[0] - a[0])) / Math.sqrt(len2));
    const t = Math.max(0, Math.min(1, ((q[0] - a[0]) * ex + (q[1] - a[1]) * ez) / len2));
    nearest = Math.min(nearest, Math.hypot(q[0] - a[0] - t * ex, q[1] - a[1] - t * ez));
  }
  return inside >= 0 ? inside : -nearest;
}

function image(dir, name) {
  const png = PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
  const { width, height, data } = png;
  const lum = new Float32Array(width * height);
  for (let i = 0; i < lum.length; ++i) lum[i] = 0.2126 * data[4 * i] + 0.7152 * data[4 * i + 1] + 0.0722 * data[4 * i + 2];
  return {
    width, height, data, lum,
    // Bilinear between pixel centres. Null outside the image.
    sample(px, py) {
      const x = px - 0.5, y = py - 0.5, x0 = Math.floor(x), y0 = Math.floor(y);
      if (x0 < 0 || y0 < 0 || x0 + 1 >= width || y0 + 1 >= height) return null;
      const fx = x - x0, fy = y - y0, at = (u, v) => lum[v * width + u];
      return (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
    },
  };
}

function scene(meta) {
  const toSun = norm(meta.toSun);
  const boxes = meta.boxes.map((b) => ({ ...b, hull: footprint(b, toSun) }));
  return {
    toSun, boxes,
    // The ground point seen through a pixel centre, or null when a box or the sky is in the way.
    ground(cam, px, py) {
      const { origin, dir } = cam.ray(px, py);
      if (dir[1] >= 0) return null;
      const t = -origin[1] / dir[1];
      for (const box of boxes) if (slab(origin, dir, box) < t) return null;
      return add(origin, mul(dir, t));
    },
    visible(cam, p) {
      const [px, py, z] = cam.project(p);
      if (!(z > cam.near) || px < 1 || py < 1 || px > cam.width - 1 || py > cam.height - 1) return false;
      const { origin, dir } = cam.ray(px, py);
      const t = (p[1] - origin[1]) / dir[1];
      return boxes.every((box) => !(slab(origin, dir, box) < t - 1e-4));
    },
    // Signed distance to each footprint: positive inside the shadow.
    depth: (q) => boxes.map((b) => signed(b.hull, [q[0], q[2]])),
  };
}

// Each post shadows the ground, measured in every cascade it falls in.
function coverage(dir, meta, world, name) {
  const img = image(dir, name);
  const cam = lens(meta.frames.find((f) => f.name === name), img.width, img.height);
  const fit = cascades(meta, cam);
  const posts = world.boxes.filter((b) => b.post !== undefined);
  const inside = posts.map(() => [0, 0]), beside = posts.map(() => [0, 0]);
  const used = new Set();
  for (let py = 0; py < img.height; ++py)
    for (let px = 0; px < img.width; ++px) {
      const q = world.ground(cam, px + 0.5, py + 0.5);
      if (!q) continue;
      const at = fit.at(q);
      if (!at) continue;
      const margin = MARGIN(at.texel), d = world.depth(q), y = img.lum[py * img.width + px];
      for (const [k, post] of posts.entries()) {
        const own = d[world.boxes.indexOf(post)];
        if (own >= margin && d.every((v, j) => j === world.boxes.indexOf(post) || v <= -margin)) {
          inside[k][0] += y;
          ++inside[k][1];
          used.add(at.index);
        } else if (own < -margin && own > -margin - 1.5 && d.every((v) => v <= -margin)) {
          beside[k][0] += y;
          ++beside[k][1];
        }
      }
    }
  const report = posts.map((post, k) => {
    assert(inside[k][1] >= MIN_PIXELS && beside[k][1] >= MIN_PIXELS,
      `${name}: post ${post.post} has ${inside[k][1]} shadow and ${beside[k][1]} lit pixels to measure`);
    const dark = inside[k][0] / inside[k][1], lit = beside[k][0] / beside[k][1];
    return { post: post.post, dark, lit, drop: 1 - dark / lit, pixels: inside[k][1] };
  });
  return { report, cascades: [...used].sort(), cam, img, fit };
}

// The 10% to 90% width across each visible long edge of the 2 m post where it is cast from
// the lowest height of 1 m or more in view. Higher casters have wider physical penumbrae.
function penumbra(dir, meta, world, name) {
  const img = image(dir, name);
  const cam = lens(meta.frames.find((f) => f.name === name), img.width, img.height);
  const post = world.boxes.find((b) => b.post === 0), hull = post.hull;
  const t = 1 / Math.tan(Math.asin(world.toSun[1])); // Ground run per metre of height.
  const along = norm([-world.toSun[0], 0, -world.toSun[2]]);
  const widths = [];
  for (let i = 0; i < hull.length; ++i) {
    const a = hull[i], b = hull[(i + 1) % hull.length];
    const e = norm([b[0] - a[0], 0, b[1] - a[1]]);
    if (Math.abs(Math.abs(dot(e, along)) - 1) > 1e-4) continue; // Only the long edges cast by vertical corners.
    const base = a[2] === 0 && b[2] !== 0 ? a : b[2] === 0 && a[2] !== 0 ? b : null;
    if (!base) continue;
    const out = [e[2], 0, -e[0]]; // Right of a counter-clockwise edge points outside.
    let samples = [], caster = 0;
    for (caster = 1; caster <= 5 && samples.length < 301; caster += 0.5) {
      const p = [base[0] + along[0] * t * caster, 0, base[1] + along[2] * t * caster];
      samples = [];
      for (let s = -0.15; s <= 0.15 + 1e-9; s += 0.001) {
        const q = add(p, mul(out, s));
        if (!world.visible(cam, q)) break;
        const [px, py] = cam.project(q);
        samples.push([s, img.sample(px, py)]);
      }
      if (samples.some(([, v]) => v === null)) samples = [];
    }
    if (samples.length < 301) continue;
    const mean = (list) => list.reduce((sum, [, v]) => sum + v, 0) / list.length;
    const dark = mean(samples.slice(0, 40)), lit = mean(samples.slice(-40));
    if (lit - dark < MIN_CONTRAST) continue;
    const cross = (level) => {
      for (let j = 1; j < samples.length; ++j) {
        const [s0, v0] = samples[j - 1], [s1, v1] = samples[j];
        const n0 = (v0 - dark) / (lit - dark), n1 = (v1 - dark) / (lit - dark);
        if (n0 < level && n1 >= level) return s0 + ((level - n0) / (n1 - n0)) * (s1 - s0);
      }
      return NaN;
    };
    widths.push({ width: cross(0.9) - cross(0.1), caster: caster - 0.5 });
  }
  assert(widths.length > 0, `${name}: no edge of the 2 m post could be measured`);
  return widths;
}

// Edges of the posts' shadows stay put while the camera turns and moves.
function motion(dir, meta, world, prefix) {
  const frames = meta.frames.filter((f) => f.name.startsWith(prefix + '-'));
  const posts = world.boxes.filter((b) => b.post !== undefined);
  const along = norm([-world.toSun[0], 0, -world.toSun[2]]);
  const fade = meta.distance * 0.9;
  // 64 points on the shadow edges each sequence is framed on, chosen from the geometry
  // alone (SEQUENCE_POINTS). Probes sit well inside or outside every shadow.
  const edges = [], probes = [];
  const longEdges = (box, direction) => {
    const hull = box.hull, out = [];
    for (let i = 0; i < hull.length; ++i) {
      const a = hull[i], b = hull[(i + 1) % hull.length];
      const e = norm([b[0] - a[0], 0, b[1] - a[1]]), length = Math.hypot(b[0] - a[0], b[1] - a[1]);
      if (Math.abs(Math.abs(dot(e, direction)) - 1) > 1e-4 || length < 5) continue;
      out.push({ a, b, e, length, out: [e[2], 0, -e[0]] });
    }
    assert.equal(out.length, 2, 'expected two long shadow edges');
    return out;
  };
  for (const { box: key, edge: k, from, to, count } of SEQUENCE_POINTS[prefix]) {
    const box = key === 'beam' ? world.boxes.find((b) => b.post === undefined) : world.boxes.find((b) => b.post === key);
    const id = world.boxes.indexOf(box);
    const { a, e, length, out } = longEdges(box, key === 'beam' ? [1, 0, 0] : along)[k];
    for (let j = 0; j < count; ++j) {
      // Beam ranges are world x; post ranges are metres from the shadow's base.
      const d = key === 'beam' ? (from + ((to - from) * j) / (count - 1) - a[0]) / e[0] : from + ((to - from) * j) / (count - 1);
      edges.push({ post: key, id, out, reach: Math.min(5, 0.5 * Math.min(d, length - d)),
        p: [a[0] + e[0] * d, 0, a[1] + e[2] * d] });
    }
  }
  for (const post of posts) {
    const hull = post.hull;
    const mid = hull.reduce((s, v) => [s[0] + v[0] / hull.length, s[1] + v[1] / hull.length], [0, 0]);
    const side = [along[2], 0, -along[0]];
    for (const f of [-0.25, 0, 0.25]) {
      const centre = [mid[0] + along[0] * f * 10, 0, mid[1] + along[2] * f * 10];
      probes.push({ post: post.post, shadow: true, p: centre });
      for (const s of [-1, 1]) probes.push({ post: post.post, shadow: false, p: add(centre, mul(side, s * 3.5)) });
    }
  }
  const beam = world.boxes.find((b) => b.post === undefined);
  const strip = (beam.hull.reduce((s, v) => s + v[1], 0)) / beam.hull.length;
  for (const x of [10, 25, 45, 70, 90, 110, 125, 135]) {
    probes.push({ post: 'beam', shadow: true, p: [x, 0, strip] });
    for (const s of [-1, 1]) probes.push({ post: 'beam', shadow: false, p: [x, 0, strip + s * 4] });
  }
  assert.equal(edges.length, 64);
  const results = [];
  for (const frame of frames) {
    const img = image(dir, frame.name), cam = lens(frame, img.width, img.height), fit = cascades(meta, cam);
    // Where the edge crosses the point, averaged over a stretch of it. Every pixel whose
    // centre sees the ground within EDGE_ALONG texels along the edge and EDGE_ACROSS across
    // it is binned by its distance across, so steps along the edge average out and only the
    // resolution across the edge, in the image, matters.
    const readEdge = (pt) => {
      const [px, py, z] = cam.project(pt.p);
      if (!(z > cam.near) || px < 0 || py < 0 || px >= img.width || py >= img.height) return { drop: 'out of view' };
      if (!(z < fade)) return { drop: 'beyond the fade' };
      const at = fit.at(pt.p);
      if (!at) return { drop: 'beyond the cascades' };
      if (!world.visible(cam, pt.p)) return { drop: 'hidden' };
      const texel = at.texel, across = EDGE_ACROSS * texel, length = pt.reach;
      const e = [-pt.out[2], 0, pt.out[0]];
      let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
      for (const sa of [-1, 1])
        for (const sb of [-1, 1]) {
          const [qx, qy, qz] = cam.project(add(pt.p, add(mul(e, sa * length), mul(pt.out, sb * across))));
          if (!(qz > cam.near)) return { drop: 'out of view' };
          x0 = Math.min(x0, qx), y0 = Math.min(y0, qy), x1 = Math.max(x1, qx), y1 = Math.max(y1, qy);
        }
      x0 = Math.max(0, Math.floor(x0)), y0 = Math.max(0, Math.floor(y0));
      x1 = Math.min(img.width - 1, Math.ceil(x1)), y1 = Math.min(img.height - 1, Math.ceil(y1));
      const bins = Array.from({ length: EDGE_BINS }, () => [0, 0]), width = (2 * across) / EDGE_BINS;
      const steps = new Set();
      for (let j = y0; j <= y1; ++j)
        for (let i = x0; i <= x1; ++i) {
          const q = world.ground(cam, i + 0.5, j + 0.5);
          if (!q) continue;
          const d = sub(q, pt.p), a = dot(d, e), s = dot(d, pt.out);
          if (Math.abs(a) > length || Math.abs(s) >= across) continue;
          if (world.depth(q).some((v, k) => k !== pt.id && v > -MARGIN(texel))) return { drop: 'another shadow nearby' };
          const bin = bins[Math.floor((s + across) / width)];
          bin[0] += img.lum[j * img.width + i];
          ++bin[1];
          steps.add(Math.floor(a / texel));
        }
      if (bins.some(([, count]) => count < EDGE_SAMPLES)) return { drop: 'not resolved across the edge' };
      // The staircase of a shadow-map edge repeats every texel or so along it: sampled at too
      // few places along the edge, its phase alone moves the estimate.
      if (steps.size < EDGE_STEPS) return { drop: 'too few texels along the edge' };
      const mean = bins.map(([sum, count]) => sum / count);
      const dark = (mean[0] + mean[1]) / 2, lit = (mean[EDGE_BINS - 1] + mean[EDGE_BINS - 2]) / 2;
      if (lit - dark < MIN_CONTRAST) return { drop: 'too little contrast' };
      // A step from dark at -across to lit at +across: the lit share of the span puts the edge.
      const share = mean.reduce((sum, v) => sum + Math.min(1, Math.max(0, (v - dark) / (lit - dark))), 0) / EDGE_BINS;
      return { u: across - 2 * across * share, texel, index: at.index };
    };
    // The pixel that holds the probe, judged by the ground point at its centre.
    const readProbe = (pt) => {
      const [px, py, z] = cam.project(pt.p);
      const i = Math.floor(px), j = Math.floor(py);
      if (!(z < fade) || i < 0 || j < 0 || i >= img.width || j >= img.height) return null;
      const q = world.ground(cam, i + 0.5, j + 0.5), at = q && fit.at(q);
      if (!at) return null;
      const d = world.depth(q), m = MARGIN(at.texel);
      // Away from every edge: deep inside one shadow or clear of all.
      if (pt.shadow ? !d.some((v) => v >= m) : !d.every((v) => v <= -m)) return null;
      return img.lum[j * img.width + i];
    };
    results.push({ name: frame.name, edges: edges.map(readEdge), probes: probes.map(readProbe) });
  }
  // Movement between consecutive frames where a point was read in both.
  let pairs = 0, worst = 0;
  const failures = [];
  for (let f = 1; f < results.length; ++f)
    for (let i = 0; i < edges.length; ++i) {
      const a = results[f - 1].edges[i], b = results[f].edges[i];
      if (a.drop || b.drop) continue;
      ++pairs;
      const texels = Math.abs(b.u - a.u) / Math.max(a.texel, b.texel);
      worst = Math.max(worst, texels);
      if (texels > EDGE_TEXELS) failures.push(`${results[f].name} point ${i} (post ${edges[i].post}): ${texels.toFixed(2)} texels`);
    }
  const readings = results.flatMap((r) => r.probes.map((v, i) => ({ v, probe: probes[i], name: r.name }))).filter((r) => r.v !== null);
  const median = (list) => list.sort((a, b) => a - b)[Math.floor(list.length / 2)];
  const lit = median(readings.filter((r) => !r.probe.shadow).map((r) => r.v));
  const dark = median(readings.filter((r) => r.probe.shadow).map((r) => r.v));
  const middle = (lit + dark) / 2;
  const flips = readings.filter((r) => (r.v < middle) !== r.probe.shadow);
  const measured = edges.map((_, i) => results.some((r, f) => f && !r.edges[i].drop && !results[f - 1].edges[i].drop));
  const perPost = [0, 1, 'beam'].map((post) => measured.filter((m, i) => m && edges[i].post === post).length);
  const cascadesSeen = [...new Set(results.flatMap((r) => r.edges.filter((e) => !e.drop).map((e) => e.index)))].sort();
  // Why each unmeasured point was never read in two frames running: its commonest reason.
  const dropped = {};
  edges.forEach((_, i) => {
    if (measured[i]) return;
    const reasons = {};
    for (const r of results) if (r.edges[i].drop) reasons[r.edges[i].drop] = (reasons[r.edges[i].drop] ?? 0) + 1;
    const reason = Object.entries(reasons).sort((a, b) => b[1] - a[1])[0]?.[0] ?? 'read in no two frames running';
    (dropped[reason] ??= []).push(i);
  });
  return { pairs, worst, failures, flips, probes: readings.length, lit, dark, measuredPoints: measured.filter(Boolean).length,
    perPost, cascadesSeen, dropped, frames: frames.length };
}

// Luminance along ground lines that cross every cascade boundary, one pixel at a time.
function seams(dir, meta, world, name) {
  const img = image(dir, name);
  const cam = lens(meta.frames.find((f) => f.name === name), img.width, img.height);
  const fit = cascades(meta, cam), beam = world.boxes.find((b) => b.post === undefined);
  const height = (beam.min[1] + beam.max[1]) / 2, z = (beam.min[2] + beam.max[2]) / 2 - (height / world.toSun[1]) * world.toSun[2];
  const lines = [{ kind: 'shadow', z }, { kind: 'lit', z: z - 4 }, { kind: 'lit', z: z + 4.5 }];
  const fade = meta.distance * 0.9 - 5;
  const out = [];
  for (const line of lines) {
    let last = null, worstBand = 0, worstAll = 0;
    const crossed = new Set();
    // From beside the camera outward along x, the way the view faces.
    const way = Math.sign(cam.forward[0]);
    for (let x = cam.eye[0] + 3 * way; Math.abs(x) < 235; x += 0.002 * way) {
      const q = [x, 0, line.z];
      const [px, py, depth] = cam.project(q);
      if (!(depth < fade)) break;
      // Clear of every silhouette by more than the bilinear footprint, or a post's face
      // blends into the sample.
      if (!world.visible(cam, q) || [[-1.5, 0], [1.5, 0], [0, -1.5], [0, 1.5]].some(([dx, dy]) => !world.ground(cam, px + dx, py + dy))) {
        last = null;
        continue;
      }
      const d = world.depth(q), at = fit.at(q);
      if (!at) break;
      const clear = line.kind === 'shadow' ? d.some((v) => v >= MARGIN(at.texel)) : d.every((v) => v <= -MARGIN(at.texel));
      if (!clear) {
        last = null;
        continue;
      }
      if (last && Math.hypot(px - last.px, py - last.py) < 1) continue;
      const v = img.sample(px, py);
      if (v === null) {
        last = null;
        continue;
      }
      const here = { px, py, v, at };
      if (last) {
        const step = Math.abs(v - last.v);
        worstAll = Math.max(worstAll, step);
        if (at.blend || last.at.blend || at.index !== last.at.index) {
          worstBand = Math.max(worstBand, step);
          if (at.index !== last.at.index) crossed.add(`${last.at.index}-${at.index}`);
        }
      }
      last = here;
    }
    out.push({ ...line, worstBand, worstAll, crossed: [...crossed].sort() });
  }
  return out;
}

function ghost(dir) {
  const cut = image(dir, 'cut'), fresh = image(dir, 'fresh'), settled = image(dir, 'settled');
  let worst = 0, over = 0, moved = 0;
  for (let i = 0; i < cut.data.length; i += 4)
    for (let c = 0; c < 3; ++c) {
      const d = Math.abs(cut.data[i + c] - fresh.data[i + c]);
      worst = Math.max(worst, d);
      if (d > GHOST_CODES) ++over;
      if (cut.data[i + c] !== settled.data[i + c]) ++moved;
    }
  return { worst, over, moved };
}

export function reach(dir) {
  const meta = JSON.parse(readFileSync(join(dir, 'reach.json'), 'utf8'));
  const world = scene(meta);
  for (const name of ['reach', 'reach-msaa', 'reach-ortho', 'reach-feed']) {
    const { report, cascades: used } = coverage(dir, meta, world, name);
    for (const r of report)
      assert(r.drop >= SHADOW_DROP, `${name}: post ${r.post} shadow is only ${(100 * r.drop).toFixed(1)}% darker`);
    console.log(`${name}: every post shadowed, cascades ${used.join(',')} measured, drops ${report
      .map((r) => `${(100 * r.drop).toFixed(0)}% (${r.pixels} px)`).join(' ')}`);
  }
  const widths = penumbra(dir, meta, world, 'reach');
  const text = widths.map((w) => `${(100 * w.width).toFixed(2)} cm cast from ${w.caster} m`).join(', ');
  for (const w of widths) assert(w.width <= PENUMBRA, `reach: 2 m post penumbra ${text}`);
  console.log(`reach: 2 m post penumbra ${text}`);
  // A dissolved post leaves no shadow in any cascade, exactly like a hidden one.
  const pixels = (a, b) => {
    const x = image(dir, a).data, y = image(dir, b).data;
    let n = 0;
    for (let i = 0; i < x.length; i += 4) if (x[i] !== y[i] || x[i + 1] !== y[i + 1] || x[i + 2] !== y[i + 2]) ++n;
    return n;
  };
  assert.equal(pixels('reach-gone', 'reach-hidden'), 0, 'reach: a dissolved post differs from a hidden one');
  assert(pixels('reach-half', 'reach') > 10000 && pixels('reach-half', 'reach-gone') > 10000, 'reach: dissolve');
  const gone = coverage(dir, meta, world, 'reach-gone');
  for (const r of gone.report)
    assert(r.drop < 0.02, `reach-gone: post ${r.post} still casts ${(100 * r.drop).toFixed(1)}% shadow`);
  console.log(`reach: dissolved posts leave no shadow in cascades ${gone.cascades.join(',')}, feed differs in ${pixels('reach-feed', 'reach')} px`);

  const moving = JSON.parse(readFileSync(join(dir, 'motion.json'), 'utf8'));
  const movingWorld = scene(moving);
  // The raised turn sees the far cascades and the lower dolly the near ones; the eye-height
  // turn and walk see them as a player does. Between them every cascade is measured, and each
  // sequence must read at least MIN_MEASURED of the 64 points in two frames running.
  const seen = new Set();
  for (const prefix of ['yaw', 'dolly', 'eye-yaw', 'eye-dolly']) {
    const m = motion(dir, moving, movingWorld, prefix);
    m.cascadesSeen.forEach((c) => seen.add(c));
    const dropped = Object.entries(m.dropped).map(([why, list]) => `${list.length} ${why} (${list.join(',')})`).join('; ');
    console.log(`${prefix}: ${m.frames} frames, ${m.measuredPoints}/64 edge points (${m.perPost.join('/')} on the 2 m post, 10 m post and beam) measured in ${m.pairs} pairs in cascades ${m.cascadesSeen.join(',')}, worst ${m.worst
      .toFixed(2)} texels, ${m.probes} lit/shadow probe readings (lit ${m.lit.toFixed(0)}, shadow ${m.dark.toFixed(0)}), ${m.flips.length} flips`);
    console.log(`${prefix}: dropped ${dropped || 'none'}`);
    assert(m.measuredPoints >= MIN_MEASURED, `${prefix}: only ${m.measuredPoints} of 64 edge points could be measured`);
    assert.deepEqual(m.failures, [], `${prefix}: edges moved more than ${EDGE_TEXELS} texel`);
    assert.deepEqual(m.flips.map((f) => `${f.name} post ${f.probe.post} ${f.probe.shadow ? 'shadow' : 'lit'} ${f.v.toFixed(1)}`), [],
      `${prefix}: a point away from an edge changed sides`);
  }
  assert.deepEqual([...seen].sort(), [0, 1, 2, 3], 'motion: edges were not measured in every cascade');
  // Across the sun and twice facing away from it, where a cascade's depth range ends nearest
  // the camera: every boundary on the way is crossed through a blend band.
  // Boundaries each line must cross, for the shadow line and the two lit lines. Facing
  // north-west the lit line south of the beam's shadow is out of view.
  const all = ['0-1', '1-2', '2-3'];
  const crossings = { seam: [all, all, all], 'seam-270': [all, all, all], 'seam-315': [['0-1', '1-2'], all, []] };
  for (const [name, lines] of Object.entries(crossings))
    for (const [k, line] of seams(dir, moving, movingWorld, name).entries()) {
      const needed = lines[k];
      if (!needed.length) continue;
      console.log(`${name} ${line.kind} z=${line.z.toFixed(2)}: crossed ${line.crossed.join(' ')}, worst step ${line.worstBand
        .toFixed(2)} codes in blend bands, ${line.worstAll.toFixed(2)} anywhere`);
      assert(needed.every((b) => line.crossed.includes(b)), `${name} ${line.kind}: not every boundary crossed`);
      assert(line.worstBand <= SEAM_CODES, `${name} ${line.kind}: ${line.worstBand.toFixed(2)} code step at a cascade boundary`);
    }
  // The beam's shadow spans every cascade. Dissolved, it matches the hidden beam exactly.
  assert.equal(pixels('seam-gone', 'seam-hidden'), 0, 'seam: a dissolved beam differs from a hidden one');
  assert(pixels('seam', 'seam-gone') > 50000, 'seam: dissolving the beam changed nothing');
  console.log(`seam: dissolved beam matches the hidden beam across cascades 0-3`);
  const g = ghost(dir);
  console.log(`cut: worst ${g.worst} codes against a fresh pipeline, ${g.over} values over ${GHOST_CODES}`);
  assert(g.moved > 100000, 'cut: the view did not change');
  assert.equal(g.over, 0, 'cut: a shadow from the earlier view remains');
}
