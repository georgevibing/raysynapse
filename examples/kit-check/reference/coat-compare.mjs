// How far each renderer is from Cycles on the clear coat comparison.
//   node coat-compare.mjs <folder> [renderer ...]     default: every other renderer in the folder
// Every picture goes through the same display curve, x / (1 + x) in sRGB, so an error is one that a
// player could see: the mean distance over a sphere in codes of 255. The rim outside 92% of the
// radius is left out, since each renderer places its edge pixels differently. Flakes are about four
// pixels wide, so a panel compares the averages of 8 x 8 pixels, without the outer 6%.
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const [, , folder, ...named] = process.argv;
const { width: W, height: H, radius, camera, spheres, panels, panelSize, lean } = JSON.parse(readFileSync(join(folder, 'scene.json'), 'utf8'));
const display = (x) => { const y = Math.max(0, x) / (1 + Math.max(0, x)); return 255 * (y <= 0.0031308 ? 12.92 * y : 1.055 * y ** (1 / 2.4) - 0.055); };
export function load(name) {
  const raw = join(folder, `${name}.f32`);
  if (existsSync(raw)) { const b = readFileSync(raw); return Float32Array.from(new Float32Array(b.buffer, b.byteOffset, W * H * 3), display); }
  const { data } = PNG.sync.read(readFileSync(join(folder, `${name}.png`)));
  return Float32Array.from({ length: W * H * 3 }, (_, i) => data[Math.floor(i / 3) * 4 + (i % 3)]);
}
const names = named.length ? named : [...new Set(readdirSync(folder).map((f) => /^(\w+)-(?:panel)?(?:sun|studio)\.(?:png|f32)$/.exec(f)?.[1]).filter((n) => n && n !== 'cycles'))];
const distance = camera.eye[2], scale = H / 2 / Math.tan(camera.fov / 2);
// A pixel belongs to a sphere where its ray meets one of 92% of the radius.
const owner = new Int16Array(W * H).fill(-1);
spheres.forEach(({ centre: [x, y] }, k) => {
  for (let py = 0; py < H; ++py) for (let px = 0; px < W; ++px) {
    const d = [(px + 0.5 - W / 2) / scale, (H / 2 - py - 0.5) / scale, -1], o = [-x, -y, distance];
    const dd = d[0] ** 2 + d[1] ** 2 + 1, od = o[0] * d[0] + o[1] * d[1] + o[2] * d[2], oo = o[0] ** 2 + o[1] ** 2 + o[2] ** 2;
    if (oo - (od * od) / dd < (0.92 * radius) ** 2) owner[py * W + px] = k;
  }
});
const panelOwner = new Int16Array(W * H).fill(-1);
panels.forEach(({ centre: [x, y] }, k) => {
  // Where the pixel's ray crosses the leaning plane through the panel's centre.
  const n = [0, Math.sin(lean), Math.cos(lean)], up = [0, Math.cos(lean), -Math.sin(lean)];
  for (let py = 0; py < H; ++py) for (let px = 0; px < W; ++px) {
    const d = [(px + 0.5 - W / 2) / scale, (H / 2 - py - 0.5) / scale, -1], o = [-x, -y, distance];
    const t = -(o[1] * n[1] + o[2] * n[2]) / (d[1] * n[1] + d[2] * n[2]), p = o.map((v, i) => v + t * d[i]);
    if (Math.abs(p[0]) < 0.47 * panelSize[0] && Math.abs(p[1] * up[1] + p[2] * up[2]) < 0.47 * panelSize[1]) panelOwner[py * W + px] = k;
  }
});
// Averages of 8 x 8 pixels that lie on one panel.
const blocks = (image) => {
  const out = [];
  for (let y = 0; y + 8 <= H; y += 8) for (let x = 0; x + 8 <= W; x += 8) {
    const at = Array.from({ length: 64 }, (_, i) => (y + (i >> 3)) * W + x + (i & 7)), k = panelOwner[at[0]];
    if (k < 0 || at.some((i) => panelOwner[i] !== k)) continue;
    out.push([k, [0, 1, 2].map((c) => at.reduce((sum, i) => sum + image[i * 3 + c], 0) / 64)]);
  }
  return out;
};
for (const shot of ['panelsun', 'panelstudio']) {
  if (!existsSync(join(folder, `cycles-${shot}.f32`))) continue;
  const truth = blocks(load(`cycles-${shot}`));
  for (const name of names) {
    if (!['png', 'f32'].some((type) => existsSync(join(folder, `${name}-${shot}.${type}`)))) continue;
    const sum = panels.map(() => [0, 0, 0]);
    blocks(load(`${name}-${shot}`)).forEach(([k, rgb], i) => rgb.forEach((v, c) => { const e = v - truth[i][1][c]; sum[k][0] += Math.abs(e); sum[k][1] += e; ++sum[k][2]; }));
    console.log(`${shot}, ${name}: ${sum.map(([a, s, n]) => `${(a / n).toFixed(2)} (${s < 0 ? '' : '+'}${(s / n).toFixed(1)})`).join('  ')}`);
  }
}
for (const shot of ['sun', 'studio']) {
  const truth = load(`cycles-${shot}`);
  for (const name of names) {
    const image = load(`${name}-${shot}`), sum = spheres.map(() => [0, 0, 0]);
    for (let i = 0; i < W * H; ++i) {
      const k = owner[i];
      if (k < 0) continue;
      for (let c = 0; c < 3; ++c) { const e = image[i * 3 + c] - truth[i * 3 + c]; sum[k][0] += Math.abs(e); sum[k][1] += e; ++sum[k][2]; }
    }
    const mean = sum.map(([a, , n]) => a / n), all = mean.reduce((a, b) => a + b) / mean.length;
    console.log(`${shot}, ${name}: mean ${all.toFixed(2)}, worst ${Math.max(...mean).toFixed(2)}`);
    for (let row = 0; row < mean.length; row += 8)
      console.log('  ' + sum.slice(row, row + 8).map(([a, s, n]) => `${(a / n).toFixed(2)} (${s < 0 ? '' : '+'}${(s / n).toFixed(1)})`.padEnd(14)).join(''));
  }
}
