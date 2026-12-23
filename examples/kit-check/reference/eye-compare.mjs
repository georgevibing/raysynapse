// How far each renderer is from Cycles on the eye comparison.
//   node eye-compare.mjs <folder> [renderer ...]     default: every other renderer in the folder
// Prints the mean distance in codes of 255 over the part of the eye that shows the cornea, and over the
// whole eye. In brackets: how much of it is too bright (+) or too dark (-).
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { picture } from './picture.mjs';

const [, , folder, ...named] = process.argv;
const { width: W, height: H, shots, eye: shape } = JSON.parse(readFileSync(join(folder, 'scene.json'), 'utf8'));
const files = readdirSync(folder), dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const unit = (v) => v.map((x) => x / Math.hypot(...v)), cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const total = {};
for (const { name: shot, eye, target, fov } of shots) {
  const truth = picture(folder, `cycles-${shot}`, W, H);
  const names = named.length ? named : [...new Set(files.map((f) => new RegExp(`^(\\w+)-${shot}\\.(?:png|f32)$`).exec(f)?.[1]).filter((n) => n && n !== 'cycles' && n !== 'light'))];
  // The rays that hit the ball, well inside its outline, and those of them in front of the iris.
  const z = unit(target.map((x, i) => x - eye[i])), x = unit(cross(z, [0, 1, 0])), y = cross(x, z), ball = [], cornea = [];
  for (let j = 0; j < H; ++j) for (let i = 0; i < W; ++i) {
    const u = ((2 * (i + 0.5)) / W - 1) * Math.tan(fov / 2) * (W / H), v = (1 - (2 * (j + 0.5)) / H) * Math.tan(fov / 2);
    const ray = unit(z.map((c, k) => c + u * x[k] + v * y[k])), b = dot(ray, eye), d = b * b - dot(eye, eye) + (0.98 * shape.ball / 1000) ** 2;
    if (d < 0) continue;
    const at = eye.map((c, k) => c - ray[k] * (b + Math.sqrt(d)));
    ball.push(j * W + i);
    if (at[2] > 0 && Math.hypot(at[0], at[1]) < shape.iris / 1000) cornea.push(j * W + i);
  }
  for (const name of names) {
    if (!['png', 'f32'].some((type) => existsSync(join(folder, `${name}-${shot}.${type}`)))) continue;
    const image = picture(folder, `${name}-${shot}`, W, H);
    const [front, all] = [cornea, ball].map((inside) => {
      let off = 0, lean = 0;
      for (const i of inside) for (let c = 0; c < 3; ++c) { const e = image[i * 3 + c] - truth[i * 3 + c]; off += Math.abs(e); lean += e; }
      return [off, lean].map((e) => e / (3 * inside.length));
    });
    const text = ([off, lean]) => `${off.toFixed(2)} (${lean < 0 ? '' : '+'}${lean.toFixed(1)})`;
    (total[name] ??= []).push(front[0]);
    console.log(`${shot}, ${name}: cornea ${text(front)}, eye ${text(all)}`);
  }
}
for (const [name, off] of Object.entries(total)) console.log(`${name}: cornea ${(off.reduce((a, b) => a + b, 0) / off.length).toFixed(2)} on average`);
