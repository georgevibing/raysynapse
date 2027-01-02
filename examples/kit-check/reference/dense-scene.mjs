// Make the scene of the dense comparison: a generated stone town that every renderer draws the same way.
//   node dense-scene.mjs <new folder> [town | scan | grove | painted | open] [--stream] [--night]
// `town` has more than a hundred times the triangles of Meridian. `scan` has the same objects in the same
// places with twenty times finer meshes. `grove` has trees, bushes and grass on the same streets, with every
// leaf and blade a mesh that moves in the wind. `painted` is the town with four kinds of every mesh, one for each
// district, and three compressed images of 2048 texels for each kind. `open` is the ground with 400 vases, where
// nothing hides anything. With --stream the packs leave their detail in .pages files. With --night the sun is
// gone and six lamps light the street. A pack that is in the folder already is kept.
// Writes one <mesh>.glb and <mesh>.pack for each shape, scene.json for
// the other renderers and scene.txt for kit-check, with the placements, the light and every camera pose.
import { spawn } from 'node:child_process';
import { existsSync, mkdirSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { dress, paint } from './mesh.mjs';

const stream = process.argv.includes('--stream'), night = process.argv.includes('--night'), [, , to, size = 'town'] = process.argv.filter((a) => !a.startsWith('--'));
if (!to || !['town', 'scan', 'grove', 'painted', 'open'].includes(size)) throw Error('Usage: node dense-scene.mjs <new folder> [town | scan | grove | painted | open] [--stream] [--night]');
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
  const json = {
    asset: { version: '2.0' }, buffers: [{ byteLength: offset }], bufferViews: views, scenes: [{ nodes: [0] }], scene: 0, nodes: [{ mesh: 0, name }],
    materials: [{ name, pbrMetallicRoughness: { baseColorFactor: [...shapes[name].colour, 1], metallicFactor: 0, roughnessFactor: .85 }, doubleSided: !!shapes[name].thin }],
    meshes: [{ name, primitives: [{ attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 0 }] }],
    accessors: [{ bufferView: 0, componentType: 5126, count: position.length / 3, type: 'VEC3', min: low, max: high },
                { bufferView: 1, componentType: 5126, count: position.length / 3, type: 'VEC3' }, { bufferView: 2, componentType: 5126, count: uv.length / 2, type: 'VEC2' },
                { bufferView: 3, componentType: 5125, count: index.length, type: 'SCALAR' }],
  };
  if (size === 'painted') dress(json, parts, paint(2048, Object.keys(shapes).indexOf(name), shapes[name].colour));
  offset = json.buffers[0].byteLength;
  let text = JSON.stringify(json);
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
const stones = {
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

let state = 20261224;
const chance = () => { state = (Math.imul(state, 1664525) + 1013904223) >>> 0; return state / 2 ** 32; };
// A limb along a path, `radius` thick over its length. Its ends are open: one is inside what it grows from.
const limb = (across, down, path, radius, relief = () => 0) => [across, down, (s, t) => {
  const from = path(t - 1e-3), way = unit(path(t + 1e-3).map((x, k) => x - from[k])), a = unit(cross(way, Math.abs(way[1]) > .9 ? [1, 0, 0] : [0, 1, 0])), b = cross(way, a);
  const r = radius(t) + relief(s, t), c = Math.cos(turn * s) * r, d = Math.sin(turn * s) * r;
  return path(t).map((x, k) => x + a[k] * c + b[k] * d);
}];
// A leaf or a blade of grass from its foot: folded along the middle and bent by `bend` of its length.
const leaf = (across, down, foot, way, long, wide, bend, tip) => {
  const side = unit(cross(way, [chance() - .5, chance() + .2, chance() - .5])), up = cross(side, way);
  return [across, down, (s, t) => {
    const w = wide * tip(t), u = 2 * s - 1, lift = .35 * w * Math.abs(u) - bend * long * t * t;
    return foot.map((x, k) => x + way[k] * long * t + side[k] * w * u + up[k] * lift);
  }];
};
const oval = (t) => Math.max(.12, Math.sin(Math.PI * Math.min(1, .06 + .94 * t ** .8))), blade = (t) => Math.max(.08, 1 - t * t);
function plants() {
  const wood = [limb(48, 90, (t) => [.25 * Math.sin(3 * t), 8.2 * t, .2 * Math.sin(4 * t + 1) - .17], (t) => .24 * (1 - t) ** .8 + .02 + .12 * Math.exp(-t * 40),
                     (s, t) => .03 * (1 - t) * (Math.abs(Math.sin(Math.PI * 14 * s + 5 * t)) - .5))], leaves = [];
  for (let i = 0; i < 46; ++i) {
    const h = .26 + .72 * (i + .5) / 46, a = 2.39996 * i, long = 3.4 * (1.05 - h) ** .7 * (.8 + .4 * chance()), rise = .25 + .5 * h, foot = [.25 * Math.sin(3 * h), 8.2 * h, .2 * Math.sin(4 * h + 1) - .17];
    const bough = (t) => [foot[0] + Math.cos(a) * long * t, foot[1] + long * (rise * t - .18 * t * t), foot[2] + Math.sin(a) * long * t];
    wood.push(limb(10, 14, bough, (t) => .055 * (1 - .8 * t)));
    for (let k = 0; k < 6; ++k) {
      const from = .3 + .7 * (k + chance()) / 6, start = bough(from), b = a + (k % 2 ? 1 : -1) * (.5 + .7 * chance()), length = .55 + .4 * chance(), lift = .5 * chance() - .1;
      const twig = (t) => [start[0] + Math.cos(b) * length * t, start[1] + length * (lift * t - .15 * t * t), start[2] + Math.sin(b) * length * t];
      wood.push(limb(5, 5, twig, (t) => .012 * (1 - .7 * t)));
      for (let n = 0; n < 18; ++n) {
        const c = turn * chance(), e = 1.4 * chance() - .7;
        leaves.push(leaf(2, 3, twig(.1 + .9 * (n + chance()) / 18), unit([Math.cos(c) * Math.cos(e), Math.sin(e), Math.sin(c) * Math.cos(e)]), .13 + .07 * chance(), .045 + .02 * chance(), .3 * chance(), oval));
      }
    }
  }
  const bush = [], grass = [];
  for (let i = 0; i < 1300; ++i) {
    const c = turn * chance(), y = chance(), r = Math.sqrt(Math.max(0, 1 - (2 * y - 1) ** 2)) * (.72 + .28 * chance()), way = unit([Math.cos(c) * r + chance() - .5, y - .2 + .5 * chance(), Math.sin(c) * r + chance() - .5]);
    bush.push(leaf(2, 3, [.75 * r * Math.cos(c), 1.15 * y, .75 * r * Math.sin(c)], way, .1 + .06 * chance(), .035 + .02 * chance(), .3 * chance(), oval));
  }
  for (let i = 0; i < 90; ++i) {
    const c = turn * chance(), r = .3 * Math.sqrt(chance()), e = turn * chance();
    grass.push(leaf(2, 5, [r * Math.cos(c), 0, r * Math.sin(c)], unit([.35 * Math.cos(e), 1, .35 * Math.sin(e)]), .22 + .25 * chance(), .006 + .005 * chance(), .2 + .5 * chance(), blade));
  }
  // `wind` is how far the top leans, how high it is, how far a leaf shakes, and how fast. See ../sway.slang.
  return {
    soil: { colour: [.20, .16, .11], patches: box([2, .1, 2], [[4, 12], [52, 52], [12, 4]], (p, k) => (k !== 1 || p[1] < 0 ? 0 : .05 * rough(p, 2.5, 5))) },
    trunk: { colour: [.23, .18, .14], patches: wood, wind: [.22, 9, 0, 1.3] },
    crown: { colour: [.13, .26, .06], patches: leaves, thin: true, wind: [.22, 9, .02, 1.3] },
    bush: { colour: [.16, .29, .09], patches: bush, thin: true, wind: [.05, 1.2, .012, 1.9] },
    grass: { colour: [.24, .36, .10], patches: grass, thin: true, wind: [.07, .45, .004, 2.3] },
    rock: stones.rock, rubble: stones.rubble,
  };
}
const KINDS = [[1, 1, 1], [1.2, .9, .75], [.75, .9, 1.15], [.9, 1.1, .8]];
const shapes = size === 'grove' ? plants() : size === 'open' ? { slab: stones.slab, vase: stones.vase } : size !== 'painted' ? stones : Object.fromEntries(Object.entries(stones).flatMap(([name, shape]) =>
  KINDS.map((tint, kind) => [name + kind, { ...shape, colour: shape.colour.map((c, k) => c * tint[k]) }])));

// Blocks of three by three cells of 4 m with a street between them, two storeys of wall, and a court inside.
state = 20261224;
const CELL = 4, BLOCKS = 10, SPAN = BLOCKS * 4 + 1, half = SPAN * CELL / 2, placed = [];
const district = (x, z) => (size === 'painted' ? (Math.floor((x + half) / 40) + 2 * Math.floor((z + half) / 40)) % 4 : '');
const put = (name, x, y, z, yaw = 0, scale = 1) => placed.push({ mesh: name + district(x, z), at: [x, y, z], yaw, scale });
for (let i = 0; i < SPAN; ++i) for (let j = 0; j < SPAN; ++j) put(size === 'grove' ? 'soil' : 'slab', (i + .5) * CELL - half, -.1, (j + .5) * CELL - half, Math.floor(4 * chance()) * turn / 4);
if (size === 'open') for (let i = 0; i < 400; ++i) put('vase', 8 * (i % 20) - 76, 0, 8 * Math.floor(i / 20) - 76);
else for (let bx = 0; bx < BLOCKS; ++bx) for (let bz = 0; bz < BLOCKS; ++bz) {
  const x = (bx * 4 + 2.5) * CELL - half, z = (bz * 4 + 2.5) * CELL - half;
  if (size === 'grove') { // Four trees with what grows between them.
    for (const [a, b] of [[-3, -3], [-3, 3], [3, -3], [3, 3]]) {
      const at = [x + a + 3 * chance() - 1.5, 0, z + b + 3 * chance() - 1.5], yaw = turn * chance(), scale = .8 + .4 * chance();
      put('trunk', ...at, yaw, scale); put('crown', ...at, yaw, scale);
    }
    for (let k = 0; k < 9; ++k) put('bush', x + 11.6 * chance() - 5.8, 0, z + 11.6 * chance() - 5.8, turn * chance(), .7 + .7 * chance());
    for (let k = 0; k < 70; ++k) put('grass', x + 14.4 * chance() - 7.2, 0, z + 14.4 * chance() - 7.2, turn * chance(), .7 + .8 * chance());
    for (let k = 0; k < 2; ++k) put('rock', x + 9 * chance() - 4.5, .1, z + 9 * chance() - 4.5, turn * chance(), .4 + .4 * chance());
    for (let k = 0; k < 6; ++k) put('rubble', x + 15.4 * chance() - 7.7, .05, z + 15.4 * chance() - 7.7, turn * chance(), .5 + chance());
    continue;
  }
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
const waiting = Object.entries(shapes), compile = async ([name, { patches }]) => {
  const made = mesh(patches), file = join(folder, `${name}.glb`);
  triangles[name] = made.index.length / 3; unique += triangles[name];
  if (existsSync(join(folder, `${name}.pack`))) return;
  writeFileSync(file, glb(made, name));
  const start = performance.now();
  const run = spawn(process.execPath, ['--max-old-space-size=8192', fileURLToPath(new URL('../../../raysynapse/animation/model.mjs', import.meta.url)), file, join(folder, `${name}.pack`), ...(stream ? ['--stream'] : []), ...(size === 'painted' ? ['--textures', 'compressed'] : [])]);
  let said = '';
  for (const from of [run.stdout, run.stderr]) from.on('data', (text) => { said += text; });
  if (await new Promise((done) => run.on('close', done))) throw Error(`The model compiler refused ${name}:\n${said}`);
  console.log(`${name}: ${triangles[name]} triangles, ${placed.filter((p) => p.mesh === name).length} placed, compiled in ${((performance.now() - start) / 1000).toFixed(1)} s`);
};
// The meshes of the scan need much memory each, so one at a time.
await Promise.all(Array.from({ length: size === 'painted' ? 6 : 1 }, async () => { while (waiting.length) await compile(waiting.shift()); }));
const total = placed.reduce((n, p) => n + triangles[p.mesh], 0);
console.log(`${placed.length} objects, ${unique} triangles in ${Object.keys(shapes).length} meshes, ${total} triangles placed`);

// 120 frames each: a walk down a street, a flight over the roofs, and a slow pass along a carved wall.
const FRAMES = 120, street = (k) => (k * 4 + .5) * CELL - half;
const shots = {
  street: (t) => ({ eye: [street(5), 1.7, half - 6 - 18 * t], look: [street(5) + 1.5 * Math.sin(turn * t), 1.9, half - 26 - 18 * t] }),
  roofs: (t) => ({ eye: [half * .6 - 12 * t, 14, half + 4], look: [-half * .3, 0, -half * .2] }),
  close: (t) => ({ eye: [street(5) + .6, 1.6, half - 9 - 6 * t], look: [street(5) + 2.2, 1.5, half - 10.6 - 6 * t] }),
};
// Place, light in candela and range. Two hang beside a wall that they graze, two stand behind an arch and shine through
// it, one lights a crossing and one lies low among the stones.
const lamps = !night ? [] : [
  [1.5, 2.7, 70.3, 6, 4.4, 2.6, 12], [-1.5, 2.5, 63, 5, 3.9, 2.6, 12], [4.4, 2.1, 72.3, 9, 6.6, 3.9, 14], [-4.5, 2, 56, 9, 6.6, 3.9, 14],
  [0, 4.6, 64, 7, 6.4, 5.6, 14], [-.9, .45, 67.2, 1.6, 1.1, .6, 6],
];
const data = {
  size, width: 1920, height: 1080, fps: 60, fov: .9, near: .05, far: 500, sun: unit([.45, .62, .35]), sunlight: night ? [0, 0, 0] : [3.4, 3.1, 2.7], sky: night ? [.02, .025, .034] : [.42, .48, .58], lamps, triangles, placed, total,
  materials: Object.fromEntries(Object.entries(shapes).map(([name, { colour, thin = false, wind = null }]) => [name, { base: colour, roughness: .85, thin, wind }])),
  shots: Object.fromEntries(Object.entries(shots).map(([name, at]) => [name, Array.from({ length: FRAMES }, (_, i) => at(i / (FRAMES - 1)))])),
};
writeFileSync(join(folder, 'scene.json'), JSON.stringify(data));
const names = Object.keys(shapes), rows = [[data.width, data.height, data.fps, data.fov, data.near, data.far, ...data.sun, ...data.sunlight, ...data.sky], [names.length], ...names.map((n) => [n]), [placed.length]];
for (const p of placed) rows.push([names.indexOf(p.mesh), ...p.at, p.yaw, p.scale]);
rows.push([Object.keys(shots).length, FRAMES]);
for (const [name, frames] of Object.entries(data.shots)) { rows.push([name]); for (const f of frames) rows.push([...f.eye, ...f.look]); }
const moving = names.filter((n) => shapes[n].wind);
rows.push([moving.length], ...moving.map((n) => [names.indexOf(n), ...shapes[n].wind]));
rows.push([lamps.length], ...lamps);
writeFileSync(join(folder, 'scene.txt'), rows.map((r) => r.join(' ')).join('\n') + '\n');
