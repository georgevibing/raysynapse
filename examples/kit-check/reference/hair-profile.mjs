// A tress looks the same all along, so a picture of it comes down to one row: the mean of every column.
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const curve = (x) => (x <= 0.0031308 ? 12.92 * x : 1.055 * x ** (1 / 2.4) - 0.055), straight = (y) => (y <= 0.04045 ? y / 12.92 : ((y + 0.055) / 1.055) ** 2.4);
export const code = (x) => 255 * curve(Math.max(x, 0) / (1 + Math.max(x, 0)));  // The tone curve of kit-check.
// Linear, before the tone curve. A PNG has been through it.
export function profile(folder, name, W, H) {
  const raw = join(folder, `${name}.f32`), sum = new Float64Array(W * 3);
  if (existsSync(raw)) {
    const b = readFileSync(raw), image = new Float32Array(b.buffer, b.byteOffset, W * H * 3);
    image.forEach((v, i) => { sum[i % (W * 3)] += v / H; });
  } else {
    const { data } = PNG.sync.read(readFileSync(join(folder, `${name}.png`)));
    for (let i = 0; i < W * H; ++i) for (let c = 0; c < 3; ++c) { const y = Math.min(straight(data[i * 4 + c] / 255), 0.999); sum[(i % W) * 3 + c] += y / (1 - y) / H; }
  }
  return sum;
}
// Columns with hair, as the angle round the tress that they show, in degrees. The camera sees 0 head-on.
export function columns({ width: W, eye, fov, tress }) {
  const out = [], far = eye[2], r = tress.radius;
  for (let x = 0; x < W; ++x) {
    const u = ((2 * (x + 0.5)) / W - 1) * Math.tan(fov / 2), l = Math.hypot(u, 1), b = far / l, d = b * b - far * far + r * r;
    if (d >= 0) { const t = (b - Math.sqrt(d)) / l; out.push({ x, turn: (Math.atan2(u * t, far - t) * 180) / Math.PI }); }
  }
  return out;
}
// Cycles, as the colour of the hair itself without the gaps between the outer strands.
export function truth(folder, shot, W, H) {
  const seen = profile(folder, `cycles-${shot}`, W, H), cover = profile(folder, `cover-${shot}`, W, H);
  return { seen: seen.map((v, i) => v / Math.max(cover[i], 1e-6)), cover };
}
// Mean distance in codes over the columns that hair covers by half or more, and how much is too bright.
export function distance(scene, folder, shot, image) {
  const { seen, cover } = truth(folder, shot, scene.width, scene.height);
  let off = 0, lean = 0, n = 0;
  for (const { x } of columns(scene)) if (cover[x * 3] >= 0.5) for (let c = 0; c < 3; ++c) { const e = code(image[x * 3 + c]) - code(seen[x * 3 + c]); off += Math.abs(e); lean += e; ++n; }
  return { off: off / n, lean: lean / n };
}
// The angle at which a highlight is brightest: the top of a parabola through everything above 80%.
export function peak(scene, values, cover) {
  const at = columns(scene).filter(({ x }) => !cover || cover[x * 3] >= 0.5), top = Math.max(...at.map(({ x }) => values[x])), s = [0, 0, 0, 0, 0], t = [0, 0, 0];
  const best = at.find(({ x }) => values[x] === top).turn;
  for (const { x, turn } of at) if (values[x] > 0.8 * top && Math.abs(turn - best) < 25) { const a = turn - best; for (let k = 0; k < 5; ++k) s[k] += a ** k; for (let k = 0; k < 3; ++k) t[k] += values[x] * a ** k; }
  const det = (m) => m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
  const slope = det([s[0], t[0], s[2], s[1], t[1], s[3], s[2], t[2], s[4]]), bend = det([s[0], s[1], t[0], s[1], s[2], t[1], s[2], s[3], t[2]]);
  return best - slope / (2 * bend);
}
// No blue goes through the marked hair: blue is the first highlight, and red less blue the light from inside.
export function highlights(scene, folder, shot, image, cover) {
  const both = Array.from({ length: scene.width }, (_, x) => [image[x * 3 + 2], image[x * 3] - image[x * 3 + 2]]);
  return [0, 1].map((k) => peak(scene, both.map((v) => v[k]), cover));
}
