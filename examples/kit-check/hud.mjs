// SPDX-License-Identifier: MIT
// HUD quads drawn by kit-check --hud (hud-check.hpp), against the same quads drawn here from 16 x 16
// samples a pixel. The controls repeat a reading with the property left out, and must miss the limit.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const W = 960, H = 540, N = 16;
const TEXTURED = 1, SHAPED = 16;
const clamp = (x, a, b) => Math.min(b, Math.max(a, x));

// Does a point of the shape's own box, measured from its middle, show?
function inside(q, x, y) {
  const w = q.rect[2] / 2, h = q.rect[3] / 2;
  if (Math.abs(x) > w || Math.abs(y) > h) return false;
  const r = Math.min(q.corner, w, h), cx = Math.abs(x) - w + r, cy = Math.abs(y) - h + r;
  if (cx > 0 && cy > 0 && cx * cx + cy * cy > r * r) return false;
  if (q.sweep >= 1) return true;
  const turn = Math.atan2(x, -y) / (2 * Math.PI);
  return (turn < 0 ? turn + 1 : turn) <= q.sweep;
}

function texel(t, u, v) {
  const x = u * t.size - 0.5, y = v * t.size - 0.5, x0 = Math.floor(x), y0 = Math.floor(y);
  const at = (i, j, c) => t.texels[(clamp(j, 0, t.size - 1) * t.size + clamp(i, 0, t.size - 1)) * 4 + c] / 255;
  return [0, 1, 2, 3].map((c) => (at(x0, y0, c) * (x0 + 1 - x) + at(x0 + 1, y0, c) * (x - x0)) * (y0 + 1 - y)
    + (at(x0, y0 + 1, c) * (x0 + 1 - x) + at(x0 + 1, y0 + 1, c) * (x - x0)) * (y - y0));
}

// Draws the quads in order. hard keeps only the middle sample of a pixel, turn scales every turn.
export function reference(log, name, { hard = false, turn: way = 1, add: light = 1 } = {}) {
  const quads = log.quads[name], out = new Float64Array(W * H * 3);
  for (const q of quads) {
    const [x, y, w, h] = q.rect, shaped = q.mode & SHAPED;
    const c = Math.cos(q.turn * way), s = Math.sin(q.turn * way), mx = x + w / 2, my = y + h / 2;
    const ex = shaped ? (Math.abs(c) * w + Math.abs(s) * h) / 2 + 1 : w / 2, ey = shaped ? (Math.abs(s) * w + Math.abs(c) * h) / 2 + 1 : h / 2;
    for (let py = Math.max(0, Math.floor(my - ey)); py < Math.min(H, Math.ceil(my + ey)); ++py)
      for (let px = Math.max(0, Math.floor(mx - ex)); px < Math.min(W, Math.ceil(mx + ex)); ++px) {
        const dx = px + 0.5 - mx, dy = py + 0.5 - my;
        let covered = 0;
        if (!shaped) covered = px + 0.5 >= x && px + 0.5 < x + w && py + 0.5 >= y && py + 0.5 < y + h ? 1 : 0;
        else if (px + 0.5 >= q.bounds[0] && py + 0.5 >= q.bounds[1] && px + 0.5 < q.bounds[2] && py + 0.5 < q.bounds[3]) {
          const n = hard ? 1 : N;
          for (let j = 0; j < n; ++j)
            for (let i = 0; i < n; ++i) {
              const sx = dx + (i + 0.5) / n - 0.5, sy = dy + (j + 0.5) / n - 0.5;
              if (inside(q, sx * c + sy * s, sy * c - sx * s)) covered += 1 / (n * n);
            }
        }
        if (!covered) continue;
        let colour = [1, 1, 1, 1];
        if (q.mode & TEXTURED) {
          const u = clamp((dx * c + dy * s) / w + 0.5, 0, 1), v = clamp((dy * c - dx * s) / h + 0.5, 0, 1);
          colour = texel(log.textures[q.source], q.uv[0] + u * q.uv[2], q.uv[1] + v * q.uv[3]);
        }
        const alpha = colour[3] * q.color[3] * covered, keep = 1 - alpha * (1 - q.add * light);
        for (let k = 0; k < 3; ++k) {
          const i = (py * W + px) * 3 + k;
          out[i] = Math.round(clamp(colour[k] * q.color[k] * alpha * 255 + out[i] * keep, 0, 255));
        }
      }
  }
  return out;
}

// The worst difference in codes and where, the share of pixels over `limit`, and the change in total light.
export function compare(shown, wanted, skip = () => false, limit = 1) {
  let worst = 0, at = [0, 0], over = 0, light = 0, sum = 0;
  for (let y = 0; y < H; ++y)
    for (let x = 0; x < W; ++x) {
      if (skip(x, y)) continue;
      let here = 0;
      for (let k = 0; k < 3; ++k) {
        const got = shown[(y * W + x) * 4 + k], want = wanted[(y * W + x) * 3 + k];
        here = Math.max(here, Math.abs(got - want));
        light += got - want, sum += want;
      }
      if (here > limit) ++over;
      if (here > worst) [worst, at] = [here, [x, y]];
    }
  return { worst, at, over, light: light / Math.max(sum, 1) };
}

// How bright each line across a small grid is: the light within half a gap on either side, in codes.
export function lines(image, left, side, { size, pitch }) {
  const gap = side / size * pitch, sums = [0];
  for (let x = 0; x < W; ++x) sums.push(sums[x] + image[((40 + Math.floor(gap)) * W + x) * 4]); // Between two rows of lines.
  const to = (x) => sums[Math.floor(x)] + (sums[Math.floor(x) + 1] - sums[Math.floor(x)]) * (x - Math.floor(x));
  return Array.from({ length: size / pitch - 2 }, (_, i) => {
    const middle = left + (i + 1.53125) * gap;
    return to(middle + gap / 2) - to(middle - gap / 2);
  });
}

export function check(dir) {
  const log = JSON.parse(readFileSync(join(dir, 'hud.json'), 'utf8'));
  const images = Object.fromEntries(log.shots.map((name) => {
    const png = PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
    assert.deepEqual([png.width, png.height], [W, H]);
    return [name, png.data];
  }));
  const failures = [];
  const grade = (name, most, light = 1, skip) => {
    const r = compare(images[name], reference(log, name), skip);
    console.log(`hud ${name}: worst ${r.worst} codes at ${r.at}, ${r.over} pixels over 1, light ${(r.light * 100).toFixed(3)}%`);
    if (r.worst > most) failures.push(`${name}: ${r.worst} codes at ${r.at}, limit ${most}`);
    if (Math.abs(r.light) > light) failures.push(`${name}: total light off by ${(r.light * 100).toFixed(2)}%`);
  };
  const control = (name, change, least) => {
    const { worst } = compare(images[name], reference(log, name, change));
    if (worst < least) failures.push(`${name}: the control ${JSON.stringify(change)} differs by only ${worst} codes`);
  };
  grade('ordinary', 1);
  // Edges: a straight one at 45 degrees may miss the true cover by 4.3%, or 11 codes, and a line
  // thinner than a pixel by 9%, or 23 codes. The light of a whole edge or line stays right.
  grade('turned', 24, 0.005);
  grade('round', 24, 0.005);
  // The tip of a sweep is a wedge that one distance cannot describe.
  const tips = log.quads.sweeps.filter((q) => q.sweep < 1).map((q) => [q.rect[0] + q.rect[2] / 2, q.rect[1] + q.rect[3] / 2]);
  grade('sweeps', 16, 0.005, (x, y) => tips.some(([a, b]) => Math.hypot(x + 0.5 - a, y + 0.5 - b) < 2.5));
  grade('added', 16, 0.005);
  grade('open', 16, 0.005);
  grade('clipped', 16, 0.005);
  control('turned', { hard: true }, 100);
  control('turned', { turn: -1 }, 100);
  control('round', { hard: true }, 100);
  control('added', { add: 0 }, 60);
  // The clip changes nothing inside and leaves nothing outside.
  let leaked = 0, changed = 0;
  for (let y = 0; y < H; ++y)
    for (let x = 0; x < W; ++x) {
      const i = (y * W + x) * 4, within = x >= 120 && x < 760 && y >= 100 && y < 181;
      for (let k = 0; k < 3; ++k) {
        if (within && images.clipped[i + k] !== images.open[i + k]) ++changed;
        if (!within && images.clipped[i + k] !== images.clipped[k]) ++leaked;
      }
    }
  if (leaked || changed) failures.push(`clipped: ${leaked} values outside the clip, ${changed} changed inside`);
  // Lines of a grid at a third of its size: each keeps its light. With one level some go out.
  const side = log.quads.small[0].rect[2], want = 255 * side / log.grid.size;
  const spread = (left) => Math.max(...lines(images.small, left, side, log.grid).map((v) => Math.abs(v / want - 1)));
  const [levels, one, round] = [40, 240, 440].map(spread);
  console.log(`hud small: a line's light is off by at most ${(levels * 100).toFixed(1)}%, ${(round * 100).toFixed(1)}% shaped, ${(one * 100).toFixed(1)}% with one level`);
  if (levels > 0.2 || round > 0.2) failures.push(`small: a line's light is off by ${levels} and ${round}`);
  if (one < 0.6) failures.push(`small: the control with one level is off by only ${one}`);
  // The camera's picture is the same on an upright, a rounded and an upside-down screen.
  let screen = 0, corner = 0, lit = new Set();
  for (let y = 0; y < 180; ++y)
    for (let x = 0; x < 320; ++x)
      for (let k = 0; k < 3; ++k) {
        const plain = images.screen[((40 + y) * W + 40 + x) * 4 + k];
        lit.add(plain);
        const cut = Math.min(x, 319 - x) < 25 && Math.min(y, 179 - y) < 25;
        const rounded = images.screen[((40 + y) * W + 400 + x) * 4 + k];
        if (!cut) screen = Math.max(screen, Math.abs(plain - rounded));
        else if ((x === 0 || x === 319) && (y === 0 || y === 179)) corner = Math.max(corner, rounded);
        screen = Math.max(screen, Math.abs(plain - images.screen[((280 + 179 - y) * W + 40 + 319 - x) * 4 + k]));
      }
  console.log(`hud screen: ${screen} codes between the three screens, corner shows ${corner}`);
  if (screen > 1 || corner || lit.size < 3) failures.push(`screen: ${screen} codes, corner ${corner}, ${lit.size} values`);
  const same = compare(images.forward, Float64Array.from({ length: W * H * 3 }, (_, i) => images.open[Math.floor(i / 3) * 4 + i % 3]));
  if (same.worst) failures.push(`forward: Device and Pipeline differ by ${same.worst} codes at ${same.at}`);
  assert.equal(failures.length, 0, `\n${failures.join('\n')}`);
  console.log('hud: ordinary quads, turns, corners, sweeps, added light, clip, small grid, screens and both transports passed');
}
