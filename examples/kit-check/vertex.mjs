// SPDX-License-Identifier: MIT
// Checks for host shaders that move vertices (vertex.hpp, wave.slang). Each frame is compared
// with the analytic shape kit-check wrote to vertex.jsonl. Thresholds were fixed before the first run.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

export const MODES = ['sun', 'pages', 'msaa', 'skin', 'kept'];
export const FRAMES = ['front', 'rest', 'top', 'top-rest', 'drawn', 'culled', 'shadow', 'unshadowed', 'noplate',
  'temporal', 'velocity', 'single', 'feed', 'layers', 'lines', 'drawn-small', 'drawn-large', 'drawn-skew',
  'shadow-large', 'cache', 'velocity-front', 'trail', 'far-shadow', 'far-unshadowed', 'far-noplate', 'trail-guard',
  'trail-recenter', 'slide', 'slide-fresh'];
export const SKIN_FRAMES = ['skin-hook', 'skin-shift', 'skin-before'];
const W = 960, H = 540, SCALE = 180; // Orthographic views: 3 m over 540 rows.
const SILHOUETTE = 1, SHADOW_TEXELS = 2, GHOST = 2, EDGE = 2, SPEED = .25, TRAIL = 2;

const read = (dir, mode, frame) => {
  const png = PNG.sync.read(readFileSync(join(dir, `vertex-${mode}-${frame}.png`)));
  assert.deepEqual([png.width, png.height], [W, H]);
  return png.data;
};
const px = (img, x, y) => [img[(y * W + x) * 4], img[(y * W + x) * 4 + 1], img[(y * W + x) * 4 + 2]];
const luma = (img, x, y) => { const [r, g, b] = px(img, x, y); return .2126 * r + .7152 * g + .0722 * b; };
const red = (img, x, y) => { const [r, g, b] = px(img, x, y); return r - Math.max(g, b); };
const wave = (s, x) => s.amplitude * Math.sin(s.wavenumber * x - s.speed * s.time + s.phase);

// Largest distance in pixels between the measured top and bottom edges of the red wave and
// the analytic ones, over the columns well inside the 4 m strip. A column with no edge is Infinity.
export function silhouette(img, s, field = red, edges = ['top', 'bottom']) {
  let worst = 0;
  const level = 30; // Half of the lit wave's red excess over the dark clear colour.
  for (let c = 30; c < W - 30; ++c) {
    const x = -W / 2 / SCALE + (c + .5) / SCALE;
    if (Math.abs(x) > 1.9) continue;
    const column = [];
    for (let r = 0; r < H; ++r) column.push(field(img, c, r) > level);
    for (const edge of edges) {
      const y = (edge === 'top' ? 1.5 : .5) + wave(s, x);
      // The row the exact curve covers: the first or last whose centre lies inside the strip.
      const at = (s.eye[1] + 1.5 - y) * SCALE - .5;
      const expected = edge === 'top' ? Math.ceil(at) : Math.floor(at);
      const row = edge === 'top' ? column.indexOf(true) : column.lastIndexOf(true);
      worst = Math.max(worst, row < 0 ? Infinity : Math.abs(row - expected));
    }
  }
  return worst;
}

// Largest distance in shadow texels between the measured near and far shadow edges on the
// ground and the shadow of the analytic wave. The top view looks down, image up is -z.
export function shadowEdges(img, s) {
  const toSun = s.toSun, slope = toSun[2] / toSun[1];
  // Sun map texel, or for pages a texel of the finest cascade's pages: its root page split
  // in two by the default Options::divisions.
  const texel = s.pages ? 2 * 1.02 * (s.extent / 2) / (256 - 8) / 2 : 2 * s.extent / s.resolution;
  let worst = 0;
  const z = (row) => s.eye[2] - 1.5 + (row + .5) / SCALE;
  for (let c = 0; c < W; ++c) {
    const x = -W / 2 / SCALE + (c + .5) / SCALE;
    if (Math.abs(x) > 1.8) continue;
    const near = -(.5 + wave(s, x)) * slope, far = -(1.5 + wave(s, x)) * slope;
    const values = [];
    for (let r = 0; r < H; ++r) values.push(luma(img, c, r));
    // Lit ground beyond the far edge and the shadow between the edges.
    const lit = values[Math.round((-2.4 - z(0)) * SCALE)];
    const dark = values[Math.round(((near + far) / 2 - z(0)) * SCALE)];
    if (!(lit - dark > 20)) return Infinity;
    const half = (lit + dark) / 2;
    // Interpolated crossings, scanning from the far lit ground towards the plane.
    const crossing = (from, to) => {
      for (let r = from; r !== to; r += Math.sign(to - from)) {
        const a = values[r], b = values[r + Math.sign(to - from)];
        if ((a - half) * (b - half) <= 0 && a !== b) return z(r) + Math.sign(to - from) * (a - half) / (a - b) / SCALE;
      }
      return NaN;
    };
    const middle = Math.round(((near + far) / 2 - z(0)) * SCALE);
    const farEdge = crossing(Math.round((-2.4 - z(0)) * SCALE), middle);
    const nearEdge = crossing(Math.round((-.05 * slope - z(0)) * SCALE) - 2, middle);
    const error = Math.max(Math.abs(farEdge - far), Math.abs(nearEdge - near)) / texel;
    worst = Math.max(worst, Number.isNaN(error) ? Infinity : error);
  }
  return worst;
}

// The lines frame draws the padded bounds of the wave in yellow over the front view. Finds the
// box's top and bottom rows in the image and counts box pixels, red pixels beyond those rows
// and red pixels beyond the strip's ends. `rows` must match the declared reach of 0.1 m.
export function overshoot(img, s) {
  const expected = [Math.round((s.eye[1] + 1.5 - (1.5 + .1)) * SCALE), Math.round((s.eye[1] + 1.5 - (.5 - .1)) * SCALE)];
  const yellow = (x, y) => { const [r, g, b] = px(img, x, y); return r > 200 && g > 200 && b < 80; };
  let box = 0;
  const lined = [];
  for (let y = 0; y < H; ++y) {
    let n = 0;
    for (let x = 0; x < W; ++x) n += yellow(x, y);
    box += n;
    if (n > W / 2) lined.push(y);
  }
  if (!lined.length) return { box, outside: 0, inside: 0, rows: null, expected };
  const top = lined[0], bottom = lined[lined.length - 1];
  let outside = 0, inside = 0;
  for (let y = 0; y < H; ++y)
    for (let x = 0; x < W; ++x) {
      if (yellow(x, y) || red(img, x, y) <= 30) continue;
      if (y < top - 2 || y > bottom + 2) ++outside;
      else if (Math.abs(x - W / 2) > 2.2 * SCALE) ++inside; // Red beyond the strip's ends.
    }
  return { box, outside, inside, rows: [top, bottom], expected };
}

// Velocity view in the front view: G = .5 + .5 * clamp(dy / 16 px), dy the move to the previous
// frame in pixels, down positive. Each wave column moves straight up or down by the change of
// the analytic curve over one step, in which time and the phase parameter each move by speed / 60.
// Returns the largest error in pixels over the strip's inside, away from its edges.
export function speed(img, s) {
  let worst = 0, n = 0;
  const step = s.speed / 60;
  for (let c = 0; c < W; ++c) {
    const x = -W / 2 / SCALE + (c + .5) / SCALE;
    if (Math.abs(x) > 1.8) continue;
    const now = wave(s, x), before = s.amplitude * Math.sin(s.wavenumber * x - s.speed * (s.time - 1 / 60) + s.phase + step);
    const expected = (now - before) * SCALE;
    const top = (s.eye[1] + 1.5 - (1.5 + now)) * SCALE, bottom = (s.eye[1] + 1.5 - (.5 + now)) * SCALE;
    for (let r = Math.ceil(top + 3); r < bottom - 3; ++r) {
      const [red, green] = px(img, c, r);
      const measured = (green / 255 - .5) * 32, across = (red / 255 - .5) * 32;
      worst = Math.max(worst, Math.abs(measured - expected), Math.abs(across));
      ++n;
    }
  }
  return n > 10000 ? worst : Infinity;
}

// Jittered temporal front view after 60 moving frames: every pixel more than 1.5 px outside
// the analytic strip, above the ground line, must still show the clear colour.
export function trails(img, s) {
  const background = px(img, 5, 5); // The wall behind the wave.
  let worst = 0, n = 0;
  for (let c = 0; c < W; ++c) {
    const x = -W / 2 / SCALE + (c + .5) / SCALE;
    if (Math.abs(x) > 1.9) continue;
    const now = wave(s, x);
    const top = (s.eye[1] + 1.5 - (1.5 + now)) * SCALE - .5, bottom = (s.eye[1] + 1.5 - (.5 + now)) * SCALE - .5;
    for (let r = 0; r < (s.eye[1] + 1.5 - .1) * SCALE; ++r) {
      if (r > top - 1.5 && r < bottom + 1.5) continue;
      const p = px(img, c, r);
      worst = Math.max(worst, ...p.map((v, i) => Math.abs(v - background[i])));
      ++n;
    }
  }
  return n > 50000 ? worst : Infinity;
}

const count = (img, test) => {
  let n = 0;
  for (let y = 0; y < H; ++y) for (let x = 0; x < W; ++x) if (test(x, y)) ++n;
  return n;
};
const blue = (img) => count(img, (x, y) => { const [r, g, b] = px(img, x, y); return b > r + 40 && b > g + 40; });
const windowLuma = (img, [u, v]) => {
  let sum = 0, n = 0;
  for (let y = Math.round(v) - 10; y <= Math.round(v) + 10; ++y)
    for (let x = Math.round(u) - 10; x <= Math.round(u) + 10; ++x) { sum += luma(img, x, y); ++n; }
  return sum / n;
};
const sameWindow = (a, b, [u, v]) => {
  for (let y = Math.round(v) - 10; y <= Math.round(v) + 10; ++y)
    for (let x = Math.round(u) - 10; x <= Math.round(u) + 10; ++x)
      if (px(a, x, y).some((c, i) => c !== px(b, x, y)[i])) return false;
  return true;
};

// Pixels near an edge of the reference, dilated, are left out of the ghost comparison. An
// edge is a neighbour that differs by more than 6 codes in any channel.
function edges(img, radius) {
  const edge = new Uint8Array(W * H);
  for (let y = 1; y < H - 1; ++y)
    for (let x = 1; x < W - 1; ++x) {
      const c = px(img, x, y);
      for (const [dx, dy] of [[1, 0], [0, 1], [1, 1], [1, -1]])
        if (px(img, x + dx, y + dy).some((v, i) => Math.abs(v - c[i]) > 6)) {
          edge[y * W + x] = 1;
          edge[(y + dy) * W + x + dx] = 1;
        }
    }
  const out = new Uint8Array(W * H);
  for (let y = 0; y < H; ++y)
    for (let x = 0; x < W; ++x)
      if (edge[y * W + x])
        for (let j = -radius; j <= radius; ++j)
          for (let i = -radius; i <= radius; ++i)
            if (x + i >= 0 && x + i < W && y + j >= 0 && y + j < H) out[(y + j) * W + x + i] = 1;
  return out;
}

export function ghost(temporal, single) {
  const near = edges(single, EDGE);
  let worst = 0, over = 0;
  for (let i = 0; i < W * H; ++i) {
    if (near[i]) continue;
    for (let c = 0; c < 3; ++c) {
      const d = Math.abs(temporal[i * 4 + c] - single[i * 4 + c]);
      worst = Math.max(worst, d);
      if (d > GHOST) ++over;
    }
  }
  return { worst, over };
}

// Velocity view: RG = .5 + velocity / 32 px, B = |velocity| / 16 px. Wave pixels are the red
// pixels of the single-sample frame away from its edges, ground the grey ones.
export function motion(velocity, single) {
  const near = edges(single, 3);
  let wave = 0, moving = 0, ground = 0, still = 0;
  for (let y = 0; y < H; ++y)
    for (let x = 0; x < W; ++x) {
      if (near[y * W + x]) continue;
      const [r, g, b] = px(single, x, y), [vr, vg, vb] = px(velocity, x, y);
      if (r - Math.max(g, b) > 60) {
        ++wave;
        if (vb > 0) ++moving;
      } else if (Math.abs(r - g) < 6 && Math.abs(g - b) < 6 && g > 100) {
        ++ground;
        if (vb === 0 && Math.abs(vr - 128) <= 1 && Math.abs(vg - 128) <= 1) ++still;
      }
    }
  return { wave, moving, ground, still };
}

// Pixels of the red bar that differ between two frames, and how many of those are more than
// one pixel from the edge of the first frame's bar.
function bars(a, b) {
  const mask = (img) => { const m = new Uint8Array(W * H); for (let i = 0; i < W * H; ++i) m[i] = img[i * 4] - Math.max(img[i * 4 + 1], img[i * 4 + 2]) > 30 ? 1 : 0; return m; };
  const ma = mask(a), mb = mask(b);
  let differ = 0, inside = 0, area = 0;
  for (let y = 1; y < H - 1; ++y)
    for (let x = 1; x < W - 1; ++x) {
      const i = y * W + x;
      area += ma[i];
      if (ma[i] === mb[i]) continue;
      ++differ;
      const boundary = [-1, 0, 1].some((j) => [-1, 0, 1].some((k) => ma[i + j * W + k] !== ma[i]));
      if (!boundary) ++inside;
    }
  return { differ, inside, area };
}

export function check(dir) {
  const shapes = readFileSync(join(dir, 'vertex.jsonl'), 'utf8').trim().split('\n').map((line) => JSON.parse(line));
  const shape = (mode, frame) => shapes.find((s) => s.mode === mode && s.frame === frame);
  for (const mode of MODES) {
    if (mode === 'skin') {
      const [hook, shift, before] = SKIN_FRAMES.map((frame) => read(dir, mode, frame));
      const same = bars(hook, shift), other = bars(hook, before);
      console.log(`vertex skin: hook vs shift ${same.differ} edge pixels (${same.inside} inside), ` +
        `hook vs bind-space lift ${other.differ} of ${other.area}`);
      assert(same.area > 2000 && same.inside === 0, 'skin: the lift is not applied after the pose');
      assert(other.inside > 1000, 'skin: the check cannot tell the two orders apart');
      continue;
    }
    const image = Object.fromEntries(FRAMES.map((frame) => [frame, read(dir, mode, frame)]));
    const results = {};
    const front = shape(mode, 'front');
    results.front = silhouette(image.front, front);
    results.feed = silhouette(image.feed, front);
    results.layers = silhouette(image.layers, front, (img, x, y) => px(img, x, y)[0], ['top']);
    results.rest = silhouette(image.rest, front); // Negative control: the flat strip must fail.
    results.lines = overshoot(image.lines, front);
    const top = shape(mode, 'top');
    results.shadow = shadowEdges(image.top, top);
    results.shadowRest = shadowEdges(image['top-rest'], top); // Negative control.
    results.drawn = blue(image.drawn);
    results.culled = blue(image.culled);
    // The same lift under node scales of 0.1, 10 and (0.5, 2, 1), declared in mesh units.
    results.scaled = ['drawn-small', 'drawn-large', 'drawn-skew'].map((frame) => blue(image[frame]));
    const cache = shape(mode, 'cache');
    results.cache = { still: cache.still, moved: cache.moved };
    results.speed = speed(image['velocity-front'], shape(mode, 'velocity-front'));
    results.trail = trails(image.trail, shape(mode, 'trail'));
    // The same moving surface with guardHistory and with recenter.
    for (const frame of ['trail-guard', 'trail-recenter'])
      results[frame] = trails(image[frame], shape(mode, frame));
    const at = shape(mode, 'shadow').shadowAt;
    results.shadowDrop = 1 - windowLuma(image.shadow, at) / windowLuma(image.noplate, at);
    results.unshadowedSame = sameWindow(image.unshadowed, image.noplate, at);
    // The same drop over the far ground, under the finer sun pages that do not reach its rest place.
    const far = shape(mode, 'far-shadow').farAt;
    results.farDrop = 1 - windowLuma(image['far-shadow'], far) / windowLuma(image['far-noplate'], far);
    results.farUnshadowedSame = sameWindow(image['far-unshadowed'], image['far-noplate'], far);
    results.largeDrop = 1 - windowLuma(image['shadow-large'], at) / windowLuma(image.noplate, at);
    const slide = shape(mode, 'slide');
    results.slide = { updates: slide.updates, kept: slide.kept, draws: slide.draws, same: image.slide.equals(image['slide-fresh']),
      fresh: shape(mode, 'slide-fresh').updates };
    results.ghost = ghost(image.temporal, image.single);
    results.motion = motion(image.velocity, image.single);
    console.log(`vertex ${mode}:`, JSON.stringify(results));
    assert(results.front <= SILHOUETTE && results.feed <= SILHOUETTE && results.layers <= SILHOUETTE,
      `${mode}: silhouette is not the analytic wave`);
    assert(results.rest > SILHOUETTE, `${mode}: the silhouette check does not reject the flat strip`);
    assert(results.lines.rows && results.lines.rows.every((row, i) => Math.abs(row - results.lines.expected[i]) <= 3),
      `${mode}: the debug box is not at the declared reach`);
    assert(results.lines.box > 1000 && results.lines.outside > 500 && results.lines.inside === 0,
      `${mode}: the debug box does not show the crests leaving the declared bounds`);
    assert(results.shadow <= SHADOW_TEXELS, `${mode}: shadow edge is not the wave's`);
    assert(results.shadowRest > SHADOW_TEXELS, `${mode}: the shadow check does not reject the flat strip`);
    assert(results.drawn > 200 && results.culled === 0, `${mode}: declared displacement does not decide culling`);
    assert(results.scaled.every((n) => Math.abs(n - results.drawn) <= results.drawn * .05),
      `${mode}: a scaled plate's mesh-unit reach does not keep it drawn`);
    assert(results.shadowDrop > .2 && results.largeDrop > .2, `${mode}: the declared displacement casts no shadow`);
    assert(results.farDrop > .1, `${mode}: the declared displacement casts no shadow under the finer pages`);
    // A move past the declared reach is the host's error. Its shadow is then missing where the
    // shadow comes from a map or page its rest bounds do not reach: always under the sun map,
    // and under the finer shadow pages. The coarsest page holds every caster, so near the
    // origin, where only that page covers the ground, a page shadow can remain.
    const paged = mode === 'pages' || mode === 'kept';
    if (!paged) assert(results.unshadowedSame, `${mode}: an undeclared move still casts a shadow`);
    assert(results.farUnshadowedSame, `${mode}: an undeclared move still casts a shadow under the finer pages`);
    if (paged) {
      assert(results.cache.still[0] > 0 && results.cache.still[1] === 0, `${mode}: a still wave redraws shadow pages`);
      assert(results.cache.moved[1] > 0 && results.cache.moved[1] < results.cache.moved[0],
        `${mode}: a moving wave must redraw only the pages its padded bounds touch`);
    }
    assert(results.slide.same, `${mode}: a plate that slid here casts another shadow than one drawn here at once`);
    if (paged) assert(results.slide.fresh >= results.slide.updates && results.slide.updates > 0, `${mode}: the check for a sliding plate drew no page`);
    if (mode === 'kept')
      assert(results.slide.kept > 0 && results.slide.kept === results.slide.updates && results.slide.draws === results.slide.kept,
        `${mode}: a sliding plate must redraw itself alone`);
    else assert(results.slide.kept === 0, `${mode}: pages keep still depth without Quality::movingShadows`);
    assert(results.speed <= SPEED, `${mode}: wave velocity is ${results.speed} px off the analytic speed`);
    assert(results.trail <= TRAIL, `${mode}: the moving edge leaves a trail of ${results.trail} codes`);
    for (const frame of ['trail-guard', 'trail-recenter'])
      assert(results[frame] <= TRAIL, `${mode}: the moving edge leaves a trail of ${results[frame]} codes in ${frame}`);
    assert(results.ghost.worst <= GHOST, `${mode}: temporal ghost ${results.ghost.worst} codes`);
    const { wave, moving, ground, still } = results.motion;
    assert(wave > 5000 && moving >= .9 * wave, `${mode}: wave velocity ${moving} of ${wave}`);
    assert(ground > 50000 && still === ground, `${mode}: ground velocity ${still} of ${ground}`);
  }
  console.log('vertex: silhouette, shadow, bounds, temporal, velocity and skinning passed');
}
