// The skin comparison, described once for every renderer: the edges of shadows on a slab, spheres of
// three materials, a scanned head and thin sheets lit from behind. Every surface is purely diffuse.
//   node skin-scene.mjs <new folder> [head.glb]
// Writes scene.json, each mesh as <name>.glb and <name>.mesh, and scene.txt (the same numbers for
// kit-check --skin-scene). The head is "Infinite, 3D Head Scan by Lee Perry-Smith" (CC BY 3.0,
// www.triplegangers.com). It is read from the three.js repository and never stored in this one.
import { createHash } from 'node:crypto';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const HEAD = 'https://raw.githubusercontent.com/mrdoob/three.js/r170/examples/models/gltf/LeePerrySmith/LeePerrySmith.glb';
const HASH = '402b8a8ac9f03232e6d64b5962929703a069daf99d3c49ac8eb0e48bedc9c576';
const unit = (v) => { const l = Math.hypot(...v); return v.map((x) => x / l); };

// Distances in metres, as MaterialLobes::scatterDistance.
const light = { base: [0.8, 0.55, 0.42], distance: [0.0037, 0.0014, 0.0007] };
const dark = { base: [0.28, 0.14, 0.09], distance: [0.0032, 0.0011, 0.0005] };
const marble = { base: [0.83, 0.79, 0.75], distance: [0.0085, 0.0056, 0.0040] };

const mesh = () => ({ at: [], normal: [], uv: [], index: [] });
// Four corners, counter-clockwise from outside.
function quad(m, corners) {
  const [a, b, c] = corners, u = b.map((x, i) => x - a[i]), v = c.map((x, i) => x - a[i]);
  const n = unit([u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]]), first = m.at.length;
  corners.forEach((p, i) => { m.at.push(p); m.normal.push(n); m.uv.push([i === 1 || i === 2 ? 1 : 0, i > 1 ? 0 : 1]); });
  m.index.push(first, first + 1, first + 2, first, first + 2, first + 3);
}
// A box from `lo` to `hi`, whose top (z) may slope along y.
function box(m, lo, hi, slope = 0) {
  const p = (x, y, z) => [x ? hi[0] : lo[0], y ? hi[1] : lo[1], z ? hi[2] + (y ? slope : 0) : lo[2]];
  quad(m, [p(0, 0, 1), p(1, 0, 1), p(1, 1, 1), p(0, 1, 1)]);
  quad(m, [p(1, 0, 0), p(0, 0, 0), p(0, 1, 0), p(1, 1, 0)]);
  quad(m, [p(1, 0, 1), p(1, 0, 0), p(1, 1, 0), p(1, 1, 1)]);
  quad(m, [p(0, 0, 0), p(0, 0, 1), p(0, 1, 1), p(0, 1, 0)]);
  quad(m, [p(0, 1, 1), p(1, 1, 1), p(1, 1, 0), p(0, 1, 0)]);
  quad(m, [p(0, 0, 0), p(1, 0, 0), p(1, 0, 1), p(0, 0, 1)]);
}
function sphere(radius, across = 192, down = 96) {
  const m = mesh();
  for (let y = 0; y <= down; ++y)
    for (let x = 0; x <= across; ++x) {
      const a = (y / down) * Math.PI, b = (x / across) * 2 * Math.PI;
      const n = [Math.sin(a) * Math.sin(b), Math.cos(a), Math.sin(a) * Math.cos(b)];
      m.at.push(n.map((v) => v * radius)); m.normal.push(n); m.uv.push([x / across, y / down]);
    }
  for (let y = 0; y < down; ++y)
    for (let x = 0; x < across; ++x) {
      const a = y * (across + 1) + x, b = a + across + 1;
      if (y) m.index.push(a, b, a + 1);
      if (y < down - 1) m.index.push(a + 1, b, b + 1);
    }
  return m;
}
// Part of a hollow ball, open to +Z and closed all round: `radius` outside, `thick` through.
function shell(radius, thick, angle, across = 96, down = 32) {
  const m = mesh(), round = 8;
  // The outline in (r, z) with its normals: along the back, round the rim, along the front.
  const outline = [];
  const middle = radius - thick / 2, half = thick / 2;
  const add = (a, turn) => outline.push({
    r: middle * Math.sin(a) + half * Math.sin(a + turn), z: -middle * Math.cos(a) - half * Math.cos(a + turn),
    n: [Math.sin(a + turn), -Math.cos(a + turn)],
  });
  for (let i = 0; i <= down; ++i) add((i / down) * angle, 0);
  for (let i = 1; i < round; ++i) add(angle, (i / round) * Math.PI);
  for (let i = down; i >= 0; --i) add((i / down) * angle, Math.PI);
  for (const { r, z, n } of outline)
    for (let x = 0; x <= across; ++x) {
      const b = (x / across) * 2 * Math.PI;
      m.at.push([r * Math.cos(b), r * Math.sin(b), z]); m.normal.push([n[0] * Math.cos(b), n[0] * Math.sin(b), n[1]]);
      m.uv.push([x / across, 0]);
    }
  for (let y = 0; y + 1 < outline.length; ++y)
    for (let x = 0; x < across; ++x) {
      const a = y * (across + 1) + x, b = a + across + 1;
      m.index.push(a, a + 1, b, a + 1, b + 1, b);
    }
  return m;
}
// The scan stands about 7.9 units high. Real heads are about 0.26 m to the end of its neck.
async function head(path) {
  const bytes = path ? readFileSync(path) : Buffer.from(await (await fetch(HEAD)).arrayBuffer());
  const hash = createHash('sha256').update(bytes).digest('hex');
  if (hash !== HASH) throw Error(`The head scan has changed: ${hash}`);
  const length = bytes.readUInt32LE(12), json = JSON.parse(bytes.subarray(20, 20 + length)), start = 20 + length + 8;
  const read = (id) => {
    const a = json.accessors[id], v = json.bufferViews[a.bufferView], n = { SCALAR: 1, VEC2: 2, VEC3: 3 }[a.type];
    const at = start + (v.byteOffset ?? 0) + (a.byteOffset ?? 0), size = a.componentType === 5123 ? 2 : 4;
    const one = (i) => (size === 2 ? bytes.readUInt16LE(at + i * 2) : bytes.readFloatLE(at + i * 4));
    return n === 1 ? Array.from({ length: a.count }, (_, i) => one(i))
      : Array.from({ length: a.count }, (_, i) => Array.from({ length: n }, (_, k) => one(i * n + k)));
  };
  const { attributes, indices } = json.meshes[0].primitives[0], scale = 0.26 / 7.945;
  return { at: read(attributes.POSITION).map((p) => p.map((v) => v * scale)), normal: read(attributes.NORMAL).map(unit),
           uv: read(attributes.TEXCOORD_0), index: read(indices) };
}

function glb({ at, normal, uv, index }) {
  const low = [0, 1, 2].map((k) => Math.min(...at.map((p) => p[k]))), high = [0, 1, 2].map((k) => Math.max(...at.map((p) => p[k])));
  const parts = [Float32Array.from(at.flat()), Float32Array.from(normal.flat()), Float32Array.from(uv.flat()), Uint32Array.from(index)];
  let offset = 0;
  const views = parts.map((p) => { const v = { buffer: 0, byteOffset: offset, byteLength: p.byteLength }; offset += p.byteLength; return v; });
  let text = JSON.stringify({
    asset: { version: '2.0' }, buffers: [{ byteLength: offset }], bufferViews: views, scenes: [{ nodes: [0] }], scene: 0, nodes: [{ mesh: 0 }],
    materials: [{}], meshes: [{ primitives: [{ attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 0 }] }],
    accessors: [{ bufferView: 0, componentType: 5126, count: at.length, type: 'VEC3', min: low.map(Math.fround), max: high.map(Math.fround) },
                { bufferView: 1, componentType: 5126, count: at.length, type: 'VEC3' }, { bufferView: 2, componentType: 5126, count: at.length, type: 'VEC2' },
                { bufferView: 3, componentType: 5125, count: index.length, type: 'SCALAR' }],
  });
  text = text.padEnd(Math.ceil(text.length / 4) * 4);
  const file = Buffer.alloc(28 + text.length + offset);
  file.write('glTF'); file.writeUInt32LE(2, 4); file.writeUInt32LE(file.length, 8);
  file.writeUInt32LE(text.length, 12); file.write('JSON', 16); file.write(text, 20);
  file.writeUInt32LE(offset, 20 + text.length); file.write('BIN\0', 24 + text.length);
  parts.forEach((p, i) => Buffer.from(p.buffer).copy(file, 28 + text.length + views[i].byteOffset));
  return file;
}
function plain({ at, normal, uv, index }) {
  const vertices = Float32Array.from(at.flatMap((p, i) => [...p, ...normal[i], ...uv[i]]));
  return Buffer.concat([Buffer.from(Uint32Array.of(at.length, index.length).buffer), Buffer.from(vertices.buffer), Buffer.from(Uint32Array.from(index).buffer)]);
}

const [, , folder, scan] = process.argv;
mkdirSync(folder, { recursive: true });
const slab = mesh(); box(slab, [-0.15, -0.1, -0.06], [0.15, 0.1, 0]);
// The sun stands 45 degrees to the left, so a wall `h` high at x = -0.09 has the edge of its shadow at
// x = h - 0.09: one long slope, one straight edge and teeth of 1, 2, 4 and 8 mm.
const wall = mesh(), edge = (y0, y1, x0, x1 = x0) => box(wall, [-0.092, y0, 0], [-0.09, y1, 0.09 + x0], x1 - x0);
edge(-0.05, -0.0125, -0.02, 0.012);
edge(-0.0125, -0.004, 0.012);
let y = -0.004;
for (const width of [0.001, 0.002, 0.004, 0.008]) { edge(y, y + width, -0.016); edge(y + width, y + 2 * width, 0.016); y += 2 * width; }
edge(y, 0.06, -0.01);

const thin = [0.002, 0.004, 0.008];
const meshes = { slab, wall, head: await head(scan), small: sphere(0.012), middle: sphere(0.022), large: sphere(0.04) };
thin.forEach((t, i) => { meshes[`sheet${i}`] = shell(0.03, t, 1.1); });
// Real skin spreads about a third as far. The ears are as thick as the scan has them.
const real = { base: light.base, distance: [0.0011, 0.0004, 0.0002] };
const row = [['small', -0.075], ['middle', -0.036], ['large', 0.03]];
export const scene = {
  width: 960, height: 540,
  shots: [
    { name: 'edge', eye: [0, 0.002, 0.5], target: [0, 0.002, 0], fov: 0.12, sun: unit([-1, 0, 1]), irradiance: 4, shadows: true,
      things: [{ mesh: 'slab', at: [0, 0, 0], ...light }, { mesh: 'wall', at: [0, 0, 0], base: [0, 0, 0] }] },
    { name: 'spheres', eye: [0, 0, 1.2], target: [0, 0, 0], fov: 0.24, sun: unit([-0.9, 0.35, 0.3]), irradiance: 4, shadows: false,
      things: [light, dark, marble].flatMap((m, i) => row.map(([name, x]) => ({ mesh: name, at: [x * 1.25, (1 - i) * 0.092, 0], ...m }))) },
    { name: 'head', eye: [0.1, 0.03, 0.9], target: [0, 0.01, 0.02], fov: 0.3, sun: unit([-0.8, 0.45, 0.45]), irradiance: 4, shadows: true,
      things: [{ mesh: 'head', at: [0, 0, 0], ...light }] },
    { name: 'thin', eye: [0, 0, 0.9], target: [0, 0, 0], fov: 0.13, sun: unit([0.25, 0.3, -0.9]), irradiance: 8, shadows: true,
      things: thin.map((t, i) => ({ mesh: `sheet${i}`, at: [(i - 1) * 0.06, 0, 0.02], thickness: t, ...light })) },
    // One ear, with the sun behind it. A thickness below zero: baked from the mesh, up to that many metres.
    { name: 'ear', eye: [-0.13, 0.05, 0.45], target: [-0.05, 0.045, 0], fov: 0.2, sun: unit([-0.35, 0.3, -0.9]), irradiance: 10, shadows: true,
      things: [{ mesh: 'head', at: [0, 0, 0], thickness: -0.022, ...real }] },
  ],
};
for (const [name, m] of Object.entries(meshes)) { writeFileSync(join(folder, `${name}.glb`), glb(m)); writeFileSync(join(folder, `${name}.mesh`), plain(m)); }
writeFileSync(join(folder, 'scene.json'), JSON.stringify(scene, null, 1));
const lines = [`${scene.width} ${scene.height} ${scene.shots.length}`];
for (const s of scene.shots) {
  lines.push([s.name, ...s.eye, ...s.target, s.fov, ...s.sun, s.irradiance, Number(s.shadows), s.things.length].join(' '));
  for (const t of s.things) lines.push([t.mesh, ...t.at, ...t.base, ...(t.distance ?? [0, 0, 0]), t.thickness ?? 0].join(' '));
}
writeFileSync(join(folder, 'scene.txt'), lines.join('\n') + '\n');
