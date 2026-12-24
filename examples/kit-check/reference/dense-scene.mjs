// Make the scene of the dense comparison: a generated stone town that every renderer draws the same way.
//   node dense-scene.mjs <new folder> [town | scan]
// `town` has more than a hundred times the triangles of Meridian. `scan` has the same objects in the same
// places with twenty times finer meshes. Writes one <mesh>.glb and <mesh>.pack for each shape, scene.json for
// the other renderers and scene.txt for kit-check, with the placements, the light and every camera pose.
import { spawnSync } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const [, , to, size = 'town'] = process.argv;
if (!to || !['town', 'scan'].includes(size)) throw Error('Usage: node dense-scene.mjs <new folder> [town | scan]');
const folder = resolve(to), finer = size === 'scan' ? Math.sqrt(20) : 1, turn = 2 * Math.PI;
mkdirSync(folder, { recursive: true });

// Value noise of a position, the same on both sides of every seam.
const mix = (a, b, t) => a + (b - a) * t, ease = (t) => t * t * (3 - 2 * t);
const hash = (x, y, z) => { let h = Math.imul(x, 374761393) ^ Math.imul(y, 668265263) ^ Math.imul(z, 2147483647); h = Math.imul(h ^ (h >>> 13), 1274126177); return ((h ^ (h >>> 16)) >>> 0) / 2 ** 32; };
const noise = (x, y, z) => {
  const X = Math.floor(x), Y = Math.floor(y), Z = Math.floor(z), u = ease(x - X), v = ease(y - Y), w = ease(z - Z);
  const row = (j, k) => mix(hash(X, Y + j, Z + k), hash(X + 1, Y + j, Z + k), u);
  return mix(mix(row(0, 0), row(1, 0), v), mix(row(0, 1), row(1, 1), v), w) - .5;
};
const rough = (p, scale, layers) => { let sum = 0, high = 1; for (let i = 0; i < layers; ++i, high *= .5, scale *= 2.03) sum += high * noise(p[0] * scale + 17 * i, p[1] * scale, p[2] * scale); return sum; };
const unit = (v) => { const l = Math.hypot(...v) || 1; return v.map((x) => x / l); };
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];

// A shape is a list of patches [columns, rows, (u, v) => position], each a grid that faces du x dv.
function mesh(patches) {
  const grids = patches.map(([across, down, at]) => [Math.max(2, Math.round(across * finer)), Math.max(2, Math.round(down * finer)), at]);
  const vertices = grids.reduce((n, [a, d]) => n + (a + 1) * (d + 1), 0), corners = grids.reduce((n, [a, d]) => n + 6 * a * d, 0);
  const position = new Float32Array(3 * vertices), normal = new Float32Array(3 * vertices), uv = new Float32Array(2 * vertices), index = new Uint32Array(corners);
  let v = 0, c = 0;
  for (const [across, down, at] of grids) {
    const first = v, step = 1e-4;
    for (let y = 0; y <= down; ++y) for (let x = 0; x <= across; ++x, ++v) {
      const s = x / across, t = y / down, near = Math.min(1 - step, Math.max(step, t)); // The middle of a round end has no direction.
      const apart = (a, b) => a.map((q, k) => q - b[k]);
      position.set(at(s, t), 3 * v); uv.set([s, t], 2 * v);
      normal.set(unit(cross(apart(at(s + step, near), at(s - step, near)), apart(at(s, near + step), at(s, near - step)))), 3 * v);
    }
    for (let y = 0; y < down; ++y) for (let x = 0; x < across; ++x, c += 6) {
      const a = first + y * (across + 1) + x, b = a + across + 1;
      index.set([a, a + 1, b + 1, a, b + 1, b], c);
    }
  }
  return { position, normal, uv, index };
}
function glb({ position, normal, uv, index }, name) {
  const low = [Infinity, Infinity, Infinity], high = low.map((x) => -x);
  for (let i = 0; i < position.length; ++i) { low[i % 3] = Math.min(low[i % 3], position[i]); high[i % 3] = Math.max(high[i % 3], position[i]); }
  let offset = 0;
  const parts = [position, normal, uv, index], views = parts.map((p) => { const v = { buffer: 0, byteOffset: offset, byteLength: p.byteLength }; offset += p.byteLength; return v; });
  let text = JSON.stringify({
    asset: { version: '2.0' }, buffers: [{ byteLength: offset }], bufferViews: views, scenes: [{ nodes: [0] }], scene: 0, nodes: [{ mesh: 0, name }],
    materials: [{ name, pbrMetallicRoughness: { baseColorFactor: [...shapes[name].colour, 1], metallicFactor: 0, roughnessFactor: .85 } }],
    meshes: [{ name, primitives: [{ attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 0 }] }],
    accessors: [{ bufferView: 0, componentType: 5126, count: position.length / 3, type: 'VEC3', min: low, max: high },
                { bufferView: 1, componentType: 5126, count: position.length / 3, type: 'VEC3' }, { bufferView: 2, componentType: 5126, count: uv.length / 2, type: 'VEC2' },
                { bufferView: 3, componentType: 5125, count: index.length, type: 'SCALAR' }],
  });
  text = text.padEnd(Math.ceil(text.length / 4) * 4);
  const head = Buffer.alloc(20 + text.length + 8);
  head.write('glTF'); head.writeUInt32LE(2, 4); head.writeUInt32LE(head.length + offset, 8);
  head.writeUInt32LE(text.length, 12); head.write('JSON', 16); head.write(text, 20);
  head.writeUInt32LE(offset, 20 + text.length); head.write('BIN\0', 24 + text.length);
  return Buffer.concat([head, ...parts.map((p) => Buffer.from(p.buffer))]);
}

// Bricks with sunken joints, d metres deep, in a wall of courses .25 m high.
const bricks = (x, y, d) => {
  const row = Math.floor(y / .25), along = x / .5 + (row & 1) * .5, u = Math.abs(along - Math.floor(along) - .5) * .5, v = Math.abs(y / .25 - row - .5) * .25;
  const edge = Math.min(.25 - u, .125 - v);
  return d * (ease(Math.min(1, Math.max(0, edge / .025))) - 1) + d * .6 * (hash(Math.floor(along), row, 7) - .5);
};
// A box from its middle, with a relief on each side that fades out at the edges, so the box stays closed.
const box = (half, grids, relief) => [[0, 1, 2], [1, 2, 0], [2, 0, 1]].flatMap(([k, a, b]) => [1, -1].map((side) => {
  const [across, down] = grids[k];
  return [across, down, (s, t) => {
    const p = [0, 0, 0], u = side > 0 ? s : 1 - s;
    p[k] = side * half[k]; p[a] = (2 * u - 1) * half[a]; p[b] = (2 * t - 1) * half[b];
    const rim = Math.min(half[a] - Math.abs(p[a]), half[b] - Math.abs(p[b])), fade = ease(Math.min(1, Math.max(0, rim / .05)));
    p[k] += side * fade * relief(p, k);
    return p;
  }];
}));
// A closed turned shape: the radius over the height, plus a relief.
const turned = (across, down, high, radius, relief) => [[across, down, (s, t) => {
  const a = -turn * s, y = high * t, end = Math.min(1, 12 * t, 12 * (1 - t)), r = Math.max(0, radius(t) + Math.max(0, end) * relief(((s % 1) + 1) % 1, y));
  return [r * Math.cos(a), y, r * Math.sin(a)];
}], ...[[0, -1], [1, 1]].map(([t, way]) => [across, 3, (s, k) => [radius(t) * k * Math.cos(way * turn * s), high * t, radius(t) * k * Math.sin(way * turn * s)]])];
const stone = (n, seed, size) => [[0, 1, 2], [1, 2, 0], [2, 0, 1]].flatMap(([k, a, b]) => [1, -1].map((side) => [n, n, (s, t) => {
  const p = [0, 0, 0];
  p[k] = side; p[a] = Math.tan((side > 0 ? 2 * s - 1 : 1 - 2 * s) * Math.PI / 4); p[b] = Math.tan((2 * t - 1) * Math.PI / 4);
  const d = unit(p), q = d.map((x) => x + seed), r = 1 + .75 * rough(q, 1.6, 3) + .10 * rough(q, 12, 3) - .12 * Math.abs(rough(q, 5, 2));
  return d.map((x, c) => x * r * size[c]);
}]));
const shapes = {
  wall: { colour: [.52, .46, .38], patches: box([2, 1.5, .2], [[4, 24], [32, 8], [80, 62]], (p, k) => (k === 2 ? bricks(p[0] + 2, p[1] + 1.5, .035) : 0) + .02 * rough(p, 9, 3)) },
  arch: { colour: [.56, .50, .41], patches: [
    ...box([.35, 1.5, .3], [[20, 32], [6, 6], [22, 32]], (p) => bricks(p[0] + p[2] + 2, p[1] + 1.5, .03) + .02 * rough(p, 9, 3)).map(([a, d, at]) => [a, d, (s, t) => { const p = at(s, t); return [p[0] - 1.65, p[1], p[2]]; }]),
    ...box([.35, 1.5, .3], [[20, 32], [6, 6], [22, 32]], (p) => bricks(p[0] + p[2] + 7, p[1] + 1.5, .03) + .02 * rough(p, 9, 3)).map(([a, d, at]) => [a, d, (s, t) => { const p = at(s, t); return [p[0] + 1.65, p[1], p[2]]; }]),
    ...box([1.3, .35, .3], [[14, 12], [40, 14], [44, 14]], (p) => bricks(p[1] + 2, p[0] + 9, .03) + .02 * rough(p, 9, 3)).map(([a, d, at]) => [a, d, (s, t) => { const p = at(s, t), y = p[0] / 1.3; return [p[0], p[1] + .75 + .4 * (1 - y * y), p[2]]; }])] },
  slab: { colour: [.38, .36, .33], patches: box([2, .1, 2], [[4, 12], [52, 52], [12, 4]], (p, k) => {
    if (k !== 1 || p[1] < 0) return 0;
    let near = 9, next = 9; // The two nearest of the scattered middles make a cobble.
    const x = p[0] * 3.5, z = p[2] * 3.5;
    for (let i = -1; i < 2; ++i) for (let j = -1; j < 2; ++j) {
      const X = Math.floor(x) + i, Z = Math.floor(z) + j, d = Math.hypot(X + .2 + .6 * hash(X, 3, Z) - x, Z + .2 + .6 * hash(X, 5, Z) - z);
      if (d < near) { next = near; near = d; } else if (d < next) next = d;
    }
    return .05 * ease(Math.min(1, (next - near) * 3)) + .012 * rough(p, 14, 2);
  }) },
  column: { colour: [.66, .62, .55], patches: turned(96, 52, 3, (t) => .24 - .04 * t + (t < .08 || t > .92 ? .09 : 0) + .05 * Math.exp(-(((t - .12) / .02) ** 2)), (s, y) => (y > .45 && y < 2.6 ? -.028 * Math.abs(Math.sin(Math.PI * 16 * s)) : 0) + .008 * rough([Math.cos(turn * s), y, Math.sin(turn * s)], 8, 3)) },
  obelisk: { colour: [.46, .42, .44], patches: turned(128, 62, 4, (t) => .5 - .22 * t - .27 * Math.max(0, t - .92) / .08, (s, y) => {
    const a = turn * (s + .06 * y), carved = Math.sin(5 * a) * Math.sin(7 * y) + .5 * Math.sin(16 * a + 3 * y);
    return .04 * carved + .012 * rough([Math.cos(turn * s), y, Math.sin(turn * s)], 14, 3);
  }) },
  vase: { colour: [.62, .33, .20], patches: turned(96, 40, .9, (t) => .13 + .2 * Math.sin(Math.PI * Math.min(1, t * 1.15)) ** 1.3 + .05 * t, (s, y) => .014 * Math.sin(turn * 12 * s + 14 * y) + .004 * Math.sin(90 * y)) },
  rock: { colour: [.41, .40, .38], patches: stone(29, 3.1, [.95, .7, .8]) },
  rubble: { colour: [.44, .42, .39], patches: stone(16, 8.7, [.26, .18, .22]) },
};

// Blocks of three by three cells of 4 m with a street between them, two storeys of wall, and a court inside.
let state = 20261224;
const chance = () => { state = (Math.imul(state, 1664525) + 1013904223) >>> 0; return state / 2 ** 32; };
const CELL = 4, BLOCKS = 10, SPAN = BLOCKS * 4 + 1, half = SPAN * CELL / 2, placed = [];
const put = (name, x, y, z, yaw = 0, scale = 1) => placed.push({ mesh: name, at: [x, y, z], yaw, scale });
for (let i = 0; i < SPAN; ++i) for (let j = 0; j < SPAN; ++j) put('slab', (i + .5) * CELL - half, -.1, (j + .5) * CELL - half, Math.floor(4 * chance()) * turn / 4);
for (let bx = 0; bx < BLOCKS; ++bx) for (let bz = 0; bz < BLOCKS; ++bz) {
  const x = (bx * 4 + 2.5) * CELL - half, z = (bz * 4 + 2.5) * CELL - half;
  for (let side = 0; side < 4; ++side) for (let k = -1; k < 2; ++k) for (let floor = 0; floor < 2; ++floor) {
    const a = side * turn / 4, gone = floor && chance() < .25;
    if (!gone) put(!floor && !k && chance() < .6 ? 'arch' : 'wall', x + Math.cos(a) * k * CELL + Math.sin(a) * 6, 1.5 + 3 * floor, z - Math.sin(a) * k * CELL + Math.cos(a) * 6, a);
  }
  put('obelisk', x, 0, z, turn * chance(), .8 + .5 * chance());
  for (const [a, b] of [[-3, -3], [-3, 3], [3, -3], [3, 3]]) put('column', x + a, 0, z + b, turn * chance());
  for (let k = 0; k < 6; ++k) put('vase', x + 9 * chance() - 4.5, 0, z + 9 * chance() - 4.5, turn * chance(), .7 + .6 * chance());
  for (let k = 0; k < 4; ++k) put('rock', x + 9 * chance() - 4.5, .2, z + 9 * chance() - 4.5, turn * chance(), .5 + .7 * chance());
  for (let k = 0; k < 10; ++k) put('rubble', x + 15.4 * chance() - 7.7, .05, z + 15.4 * chance() - 7.7, turn * chance(), .5 + chance());
}

let unique = 0;
const triangles = {};
for (const [name, { patches }] of Object.entries(shapes)) {
  const made = mesh(patches), file = join(folder, `${name}.glb`);
  triangles[name] = made.index.length / 3; unique += triangles[name];
  writeFileSync(file, glb(made, name));
  const start = performance.now();
  const run = spawnSync(process.execPath, ['--max-old-space-size=8192', fileURLToPath(new URL('../../../engine/animation/model.mjs', import.meta.url)), file, join(folder, `${name}.pack`)], { encoding: 'utf8' });
  if (run.status) throw Error(`The model compiler refused ${name}:\n${run.stdout}${run.stderr}`);
  console.log(`${name}: ${triangles[name]} triangles, ${placed.filter((p) => p.mesh === name).length} placed, compiled in ${((performance.now() - start) / 1000).toFixed(1)} s`);
}
const total = placed.reduce((n, p) => n + triangles[p.mesh], 0);
console.log(`${placed.length} objects, ${unique} triangles in ${Object.keys(shapes).length} meshes, ${total} triangles placed`);

// 120 frames each: a walk down a street, a flight over the roofs, and a slow pass along a carved wall.
const FRAMES = 120, street = (k) => (k * 4 + .5) * CELL - half;
const shots = {
  street: (t) => ({ eye: [street(5), 1.7, half - 6 - 18 * t], look: [street(5) + 1.5 * Math.sin(turn * t), 1.9, half - 26 - 18 * t] }),
  roofs: (t) => ({ eye: [half * .6 - 12 * t, 14, half + 4], look: [-half * .3, 0, -half * .2] }),
  close: (t) => ({ eye: [street(5) + .6, 1.6, half - 9 - 6 * t], look: [street(5) + 2.2, 1.5, half - 10.6 - 6 * t] }),
};
const data = {
  size, width: 1920, height: 1080, fps: 60, fov: .9, near: .05, far: 500, sun: unit([.45, .62, .35]), sunlight: [3.4, 3.1, 2.7], sky: [.42, .48, .58], triangles, placed, total,
  materials: Object.fromEntries(Object.entries(shapes).map(([name, { colour }]) => [name, { base: colour, roughness: .85 }])),
  shots: Object.fromEntries(Object.entries(shots).map(([name, at]) => [name, Array.from({ length: FRAMES }, (_, i) => at(i / (FRAMES - 1)))])),
};
writeFileSync(join(folder, 'scene.json'), JSON.stringify(data));
const names = Object.keys(shapes), rows = [[data.width, data.height, data.fps, data.fov, data.near, data.far, ...data.sun, ...data.sunlight, ...data.sky], [names.length], ...names.map((n) => [n]), [placed.length]];
for (const p of placed) rows.push([names.indexOf(p.mesh), ...p.at, p.yaw, p.scale]);
rows.push([Object.keys(shots).length, FRAMES]);
for (const [name, frames] of Object.entries(data.shots)) { rows.push([name]); for (const f of frames) rows.push([...f.eye, ...f.look]); }
writeFileSync(join(folder, 'scene.txt'), rows.map((r) => r.join(' ')).join('\n') + '\n');
