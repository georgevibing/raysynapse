// The clear coat comparison: 32 spheres, three flaked panels and two lights, described once for
// every renderer.
//   node coat-scene.mjs <new folder>
// Writes scene.json, scene.txt (the same numbers for kit-check --coat-scene), studio.f32 (512 x 256
// linear RGB, latitude and longitude as raysynapse::materials::bakeEnvironment reads it),
// studio-unreal.hdr (turned the way Unreal reads one) and flakes.png with flakes.rgba, a 256 x 256
// normal map with green up the panel.
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const steps = [0.05, 0.1, 0.2, 0.3, 0.4, 0.55, 0.75, 1];
const red = [0.5, 0.03, 0.03], gold = [0.9, 0.6, 0.2], blue = [0.05, 0.12, 0.45], silver = [0.85, 0.85, 0.85];
// Rows: the coat's roughness over paint and over metal, then the base's roughness under a coat.
const rows = [
  steps.map((r) => ({ base: red, metallic: 0, roughness: 0.5, coat: 1, coatRoughness: r })),
  steps.map((r) => ({ base: gold, metallic: 1, roughness: 0.35, coat: 1, coatRoughness: r })),
  steps.map((r) => ({ base: blue, metallic: 0, roughness: r, coat: 1, coatRoughness: 0.1 })),
  steps.map((r) => ({ base: silver, metallic: 1, roughness: r, coat: 0.6, coatRoughness: 0.1 })),
];
export const scene = {
  width: 960, height: 540, radius: 0.5,
  camera: { eye: [0, 0, 9], target: [0, 0, 0], fov: 0.6 },
  sun: { direction: [0.4, 0.55, 0.73], irradiance: 2.5 },
  spheres: rows.flatMap((row, y) => row.map((m, x) => ({ ...m, centre: [(x - 3.5) * 1.15, (1.5 - y) * 1.25, 0] }))),
  // Pieces of a car door, leaning back. Their metal flakes tilt below a smooth coat.
  lean: 0.44, panelSize: [3, 3.6],
  panels: [0.03, 0.15, 0.4].map((r, x) => ({ base: [0.45, 0.04, 0.05], metallic: 0.8, roughness: 0.35, coat: 1, coatRoughness: r,
                                             centre: [(x - 1) * 3.2, 0, 0] })),
};

// 64 x 64 flakes of 4 x 4 texels. Each one tilts its own way, by up to about 20 degrees.
export function flakes() {
  const out = Buffer.alloc(256 * 256 * 4, 255);
  let seed = 7;
  const random = () => ((seed = Math.imul(seed ^ (seed >>> 15), 0x2c1b3c6d) + 0x9e3779b9 | 0) >>> 0) / 2 ** 32;
  const tilt = Array.from({ length: 64 * 64 }, () => {
    const turn = random() * 2 * Math.PI, slope = 0.36 * random() ** 2;
    const n = [slope * Math.cos(turn), slope * Math.sin(turn), 1], length = Math.hypot(...n);
    return n.map((v) => Math.round((v / length * 0.5 + 0.5) * 255));
  });
  for (let y = 0; y < 256; ++y)
    for (let x = 0; x < 256; ++x) out.set(tilt[(y >> 2) * 64 + (x >> 2)], (y * 256 + x) * 4);
  return out;
}

const W = 512, H = 256;
// Radiance from a direction, +Y up: a dim room, a large soft box, a narrow strip and a window.
export function studio([x, y, z]) {
  const height = 0.5 + 0.5 * y, room = 0.08 + 0.3 * height * height;
  const across = Math.atan2(x, z), up = Math.asin(Math.max(-1, Math.min(1, y)));
  const box = (a, b, w, h) => {
    const edge = (d, size) => Math.max(0, Math.min(1, (size - Math.abs(d)) / 0.04 + 0.5));
    return edge(across - a, w) * edge(up - b, h);
  };
  const key = 9 * box(-0.85, 0.75, 0.38, 0.28), strip = 14 * box(0.95, 0.15, 0.07, 0.6), window = 3 * box(2.4, 0.4, 0.5, 0.35);
  return [room + key + strip * 0.8 + window * 0.6, room + key * 0.95 + strip * 0.9 + window * 0.8, room * 1.1 + key * 0.85 + strip + window];
}
const ours = (phi, theta) => [Math.cos(phi) * Math.sin(theta), Math.cos(theta), Math.sin(phi) * Math.sin(theta)];
// Unreal reads a panorama at atan2(X, -Y) round its own Z axis. Its X points away from the camera
// and its Y to the right.
const unreal = (phi, theta) => [-Math.cos(phi) * Math.sin(theta), Math.cos(theta), -Math.sin(phi) * Math.sin(theta)];
export function panorama(direction = ours) {
  const out = new Float32Array(W * H * 3);
  for (let y = 0; y < H; ++y)
    for (let x = 0; x < W; ++x) {
      // +Y up, +X at the centre, +Z at three quarters.
      const phi = ((x + 0.5) / W - 0.5) * 2 * Math.PI, theta = ((y + 0.5) / H) * Math.PI;
      out.set(studio(direction(phi, theta)), (y * W + x) * 3);
    }
  return out;
}
function radiance(rgb) {
  const head = Buffer.from(`#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y ${H} +X ${W}\n`), body = Buffer.alloc(W * H * 4);
  for (let i = 0; i < W * H; ++i) {
    const [r, g, b] = rgb.subarray(i * 3, i * 3 + 3), top = Math.max(r, g, b);
    if (top < 1e-32) continue;
    const e = Math.floor(Math.log2(top)) + 1, scale = 256 / 2 ** e;
    body.set([r * scale, g * scale, b * scale, e + 128], i * 4);
  }
  return Buffer.concat([head, body]);
}

if (process.argv[2]) {
  mkdirSync(process.argv[2], { recursive: true });
  const rgb = panorama();
  writeFileSync(join(process.argv[2], 'scene.json'), JSON.stringify(scene, null, 1));
  const { radius, camera, sun, spheres, panels, panelSize, lean } = scene;
  const line = (s) => [...s.centre, ...s.base, s.metallic, s.roughness, s.coat, s.coatRoughness];
  writeFileSync(join(process.argv[2], 'scene.txt'), [
    [radius, camera.eye[2], camera.fov, ...sun.direction, sun.irradiance, spheres.length],
    ...spheres.map(line), [panels.length, ...panelSize, lean], ...panels.map(line),
  ].map((numbers) => numbers.join(' ')).join('\n') + '\n');
  const map = new PNG({ width: 256, height: 256 });
  map.data = flakes();
  writeFileSync(join(process.argv[2], 'flakes.rgba'), map.data);
  writeFileSync(join(process.argv[2], 'flakes.png'), PNG.sync.write(map));
  writeFileSync(join(process.argv[2], 'studio.f32'), Buffer.from(rgb.buffer));
  writeFileSync(join(process.argv[2], 'studio-unreal.hdr'), radiance(panorama(unreal)));
}
