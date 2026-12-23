// The eye comparison, described once for every renderer: a ball with a cornea, one texture seen from
// the front and four lights.
//   node eye-scene.mjs <new folder>
// Writes scene.json, eye.glb and eye.mesh (what a game has: the outer surface alone), eye.png, and
// scene.txt with eye.rgba, the same for kit-check --eye-scene. For the renderer that traces light through
// the cornea: white.glb with a hole, cornea.glb, which goes on below the white, and iris.glb, the iris
// with the wall round it. light-<shot>.f32 is the sun on the iris: rays traced through the cornea on a dense
// grid. A path tracer finds a sun behind glass by chance or by a solver that leaves holes.
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';
import { glb, plain } from './mesh.mjs';

const unit = (v) => { const l = Math.hypot(...v); return v.map((x) => x / l); };
// Millimetres. The iris lies `below` the top of the cornea. All of it is about as in a human eye.
export const eye = { ball: 12, dome: 7.8, iris: 5.9, below: 3.6, ior: 1.336, uv: 0.2 };
const edge = Math.sqrt(eye.ball ** 2 - eye.iris ** 2) - Math.sqrt(eye.dome ** 2 - eye.iris ** 2);
const plane = edge + eye.dome - eye.below;
const white = (r) => Math.sqrt(Math.max(eye.ball ** 2 - r * r, 0));
// Height above the middle of the ball. The cornea runs into the white with a small round.
const clear = (r) => edge + Math.sqrt(eye.dome ** 2 - r * r), round = 0.12;
function height(r) {
  if (r >= eye.dome) return white(r);
  const near = Math.max(round - Math.abs(white(r) - clear(r)), 0) / round;
  return Math.max(white(r), clear(r)) + (near * near * round) / 4;
}
const mesh = () => ({ at: [], normal: [], uv: [], index: [] });
// Turns an outline of { r, z, n: [across, along], uv: radius in the texture } round the axis.
function lathe(m, outline, across = 192) {
  const first = m.at.length;
  for (const { r, z, n, uv } of outline)
    for (let x = 0; x <= across; ++x) {
      const a = (x / across) * 2 * Math.PI, c = Math.cos(a), s = Math.sin(a);
      m.at.push([r * c, r * s, z].map((v) => v / 1000)); m.normal.push(unit([n[0] * c, n[0] * s, n[1]]));
      m.uv.push([0.5 + (uv * c * eye.uv) / eye.iris, 0.5 - (uv * s * eye.uv) / eye.iris]);
    }
  for (let y = 0; y + 1 < outline.length; ++y)
    for (let x = 0; x < across; ++x) {
      const a = first + y * (across + 1) + x, b = a + across + 1;
      if (outline[y].r > 0) m.index.push(a, b, a + 1);
      if (outline[y + 1].r > 0) m.index.push(a + 1, b, b + 1);
    }
}
// A pole has one vertex too many.
function used(m) {
  const kept = [...new Set(m.index)].sort((a, b) => a - b), place = new Map(kept.map((v, i) => [v, i]));
  return { at: kept.map((v) => m.at[v]), normal: kept.map((v) => m.normal[v]), uv: kept.map((v) => m.uv[v]), index: m.index.map((v) => place.get(v)) };
}
const outer = mesh(), outline = [], flat = eye.iris * 1.5; // A ring of the mesh lies on the rim of the iris.
const ring = (shape, r, h = 1e-4) => ({ r, z: shape(r), n: [r ? (shape(r - h) - shape(r + h)) / (2 * h) : 0, 1], uv: r });
for (let i = 0; i <= 120; ++i) outline.push(ring(height, (i / 120) * flat));
// The back of the ball has no place in a texture seen from the front. It is white all over.
for (let i = 1, start = Math.asin(flat / eye.ball); i <= 64; ++i) {
  const a = start + (i / 64) * (Math.PI - start), r = i < 64 ? eye.ball * Math.sin(a) : 0;
  outline.push({ r, z: eye.ball * Math.cos(a), n: [Math.sin(a), Math.cos(a)], uv: flat + 0.01 * i });
}
lathe(outer, outline);
const rest = mesh();
lathe(rest, outline.slice(80));
const cornea = mesh(), below = (r) => (r <= eye.iris ? height(r) : clear(r) + (Math.max(round - white(r) + clear(r), 0) / round) ** 2 * round / 4);
lathe(cornea, Array.from({ length: 101 }, (_, i) => ring(below, (i / 80) * eye.iris)));
const inner = mesh();
lathe(inner, Array.from({ length: 33 }, (_, i) => ({ r: (i / 32) * eye.iris, z: plane, n: [0, 1], uv: (i / 32) * eye.iris })));
lathe(inner, [{ r: eye.iris, z: plane, n: [-1, 0], uv: eye.iris * 0.99 }, { r: eye.iris, z: height(eye.iris) - 0.005, n: [-1, 0], uv: eye.iris * 0.99 }]);

// The texture. Linear colours, as the eye looks from the front.
const size = 2048, image = new PNG({ width: size, height: size });
const hash = (x, y) => { const s = Math.sin(x * 127.1 + y * 311.7) * 43758.5453; return s - Math.floor(s); };
const smooth = (a, b, x) => { const t = Math.min(1, Math.max(0, (x - a) / (b - a))); return t * t * (3 - 2 * t); };
const mix = (a, b, t) => a.map((x, i) => x + (b[i] - x) * t);
// Threads that run outwards: noise around the pupil that changes slowly with the radius.
const threads = (turn, r, n, seed) => {
  const x = turn * n, i = Math.floor(x), f = x - i, k = Math.floor(r), g = r - k, at = (p, q) => hash(((p % n) + n) % n, q + seed);
  const s = f * f * (3 - 2 * f), t = g * g * (3 - 2 * g);
  return (at(i, k) * (1 - s) + at(i + 1, k) * s) * (1 - t) + (at(i, k + 1) * (1 - s) + at(i + 1, k + 1) * s) * t;
};
const curve = (x) => (x <= 0.0031308 ? 12.92 * x : 1.055 * x ** (1 / 2.4) - 0.055);
for (let y = 0; y < size; ++y)
  for (let x = 0; x < size; ++x) {
    const u = ((x + 0.5) / size - 0.5) / eye.uv, v = (0.5 - (y + 0.5) / size) / eye.uv, r = Math.hypot(u, v), turn = Math.atan2(v, u) / (2 * Math.PI) + 0.5;
    const thread = 0.55 * threads(turn, r * 3, 90, 1) + 0.45 * threads(turn, r * 5, 210, 7);
    let c = mix([0.075, 0.13, 0.17], [0.17, 0.27, 0.32], thread);
    c = mix(c, [0.24, 0.19, 0.1], 0.6 * (1 - smooth(0.42, 0.58, r + 0.08 * thread)));  // Warmer round the pupil.
    c = mix(c, [0.02, 0.028, 0.035], smooth(0.84, 0.97, r));                           // The dark rim.
    c = mix(c, [0.68, 0.61, 0.57], smooth(0.96, 1.05, r));                             // The white.
    c = mix([0.003, 0.003, 0.003], c, smooth(0.34, 0.36, r));                          // The pupil.
    c.forEach((value, k) => { image.data[(y * size + x) * 4 + k] = Math.round(255 * curve(value)); });
    image.data[(y * size + x) * 4 + 3] = 255;
  }

const far = 0.3, look = (degrees) => { const a = (degrees * Math.PI) / 180; return [far * Math.sin(a), 0, far * Math.cos(a)]; };
export const scene = {
  width: 1080, height: 1080, eye, plane: plane / 1000, roughness: 0.1,
  shots: [
    { name: 'front', eye: look(0), target: [0, 0, 0], fov: 2 * Math.atan(0.0125 / far), sun: unit([-0.35, 0.45, 1]), irradiance: 4, even: 0 },
    { name: 'side', eye: look(35), target: [0, 0, 0], fov: 2 * Math.atan(0.0125 / far), sun: unit([-1, 0.25, 0.35]), irradiance: 4, even: 0 },
    { name: 'low', eye: look(-15), target: [0, 0, 0], fov: 2 * Math.atan(0.0125 / far), sun: unit([0.45, -0.85, 0.6]), irradiance: 4, even: 0 },
    { name: 'even', eye: look(20), target: [0, 0, 0], fov: 2 * Math.atan(0.0125 / far), sun: [0, 1, 0], irradiance: 0, even: 1 },
  ],
};
// Irradiance of the sun on a square that just holds the iris, `n` values wide, top row first.
function light({ sun, irradiance }, n = 1024, across = 8192) {
  const map = new Float32Array(n * n), side = (2 * eye.iris) / across, cell = (2 * eye.iris) / n, tent = 2;
  for (let y = 0; y < across; ++y)
    for (let x = 0; x < across; ++x) {
      const px = (x + 0.5) * side - eye.iris, py = (y + 0.5) * side - eye.iris, r = Math.hypot(px, py);
      if (r >= eye.iris) continue;
      const slope = (height(r - 1e-4) - height(r + 1e-4)) / 2e-4 / Math.max(r, 1e-9), l = Math.hypot(px * slope, py * slope, 1);
      const n3 = [(px * slope) / l, (py * slope) / l, 1 / l], c = n3[0] * sun[0] + n3[1] * sun[1] + n3[2] * sun[2];
      if (c <= 0) continue;
      const inside = Math.sqrt(1 - (1 - c * c) / eye.ior ** 2), a = (c - eye.ior * inside) / (c + eye.ior * inside), b = (eye.ior * c - inside) / (eye.ior * c + inside);
      const way = n3.map((v, i) => v * (c / eye.ior - inside) - sun[i] / eye.ior), far = (height(r) - plane) / -way[2];
      const qx = px + way[0] * far, qy = py + way[1] * far;
      if (Math.hypot(qx, qy) >= eye.iris) continue; // The wall takes it.
      // Shared between the values around it.
      const power = (irradiance * (1 - (a * a + b * b) / 2) * c * l * side * side) / (cell * cell);
      const u = (qx + eye.iris) / cell - 0.5, v = (eye.iris - qy) / cell - 0.5;
      for (let j = Math.ceil(v - tent); j <= v + tent; ++j)
        for (let i = Math.ceil(u - tent); i <= u + tent; ++i)
          if (i >= 0 && j >= 0 && i < n && j < n) map[j * n + i] += (power * (tent - Math.abs(i - u)) * (tent - Math.abs(j - v))) / tent ** 4;
    }
  return map;
}
const folder = process.argv[2];
mkdirSync(folder, { recursive: true });
writeFileSync(join(folder, 'eye.glb'), glb(used(outer)));
writeFileSync(join(folder, 'white.glb'), glb(used(rest)));
writeFileSync(join(folder, 'cornea.glb'), glb(used(cornea)));
writeFileSync(join(folder, 'iris.glb'), glb(used(inner)));
writeFileSync(join(folder, 'eye.mesh'), plain(used(outer)));
writeFileSync(join(folder, 'eye.png'), PNG.sync.write(image));
writeFileSync(join(folder, 'eye.rgba'), image.data);
writeFileSync(join(folder, 'scene.json'), JSON.stringify(scene, null, 1));
writeFileSync(join(folder, 'scene.txt'), [
  `${scene.width} ${scene.height} ${scene.shots.length} ${size}`, `${eye.uv} ${eye.below / eye.iris} ${eye.ior} ${scene.roughness}`,
  ...scene.shots.map((s) => [s.name, ...s.eye, ...s.target, s.fov, ...s.sun, s.irradiance, s.even].join(' ')),
].join('\n') + '\n');
for (const shot of scene.shots) if (shot.irradiance) writeFileSync(join(folder, `light-${shot.name}.f32`), light(shot));
