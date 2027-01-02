// SPDX-License-Identifier: MIT
// Make the city blocks the level streams: a pavement and a few buildings on a 12 m lot, each
// block with its own facade image. No input files. The same numbers always give the same blocks.
//   node blocks.mjs <output folder> <count> [--textures fast|compressed]
import assert from 'node:assert/strict';
import { join } from 'node:path';
import { writePack } from '../../raysynapse/assets/pack.mjs';
import { compressMipsToUastc, encoder, FORMAT, validateTextureMode } from '../../raysynapse/assets/textures.mjs';

const args = process.argv.slice(2);
let textureMode = 'fast';
const positional = [];
for (let i = 0; i < args.length; ++i) {
  if (args[i] === '--textures') textureMode = validateTextureMode(args[++i]);
  else if (args[i].startsWith('--textures=')) textureMode = validateTextureMode(args[i].slice('--textures='.length));
  else positional.push(args[i]);
}
const [folder, wanted] = positional;
const count = Number(wanted);
assert(folder && count > 0, 'Usage: node blocks.mjs <output folder> <count> [--textures fast|compressed]');
const basisEncoder = textureMode === 'compressed' ? await encoder() : null;
const LOT = 12, STREET = 2.5, SIDE = 512;

function random(seed) {
  let state = seed >>> 0;
  return () => ((state = (Math.imul(state, 1664525) + 1013904223) >>> 0) / 4294967296);
}

// Rows of lit and dark windows on a wall colour, with every smaller level averaged from it.
function facade(next) {
  const wall = [150 + next() * 80, 130 + next() * 70, 120 + next() * 70];
  const levels = [];
  let side = SIDE, image = new Uint8Array(side * side * 4);
  const cells = 8, lit = Array.from({ length: cells * cells }, () => next() < 0.35);
  for (let y = 0; y < side; ++y)
    for (let x = 0; x < side; ++x) {
      const cx = (x * cells) / side, cy = (y * cells) / side;
      const glass = cx % 1 > 0.2 && cx % 1 < 0.8 && cy % 1 > 0.25 && cy % 1 < 0.85;
      const on = lit[Math.floor(cy) * cells + Math.floor(cx)];
      const colour = glass ? (on ? [255, 226, 150] : [40, 52, 70]) : wall;
      image.set([...colour, 255], (y * side + x) * 4);
    }
  for (;;) {
    levels.push(image);
    if (side === 1) break;
    const half = side / 2, smaller = new Uint8Array(half * half * 4);
    for (let y = 0; y < half; ++y)
      for (let x = 0; x < half; ++x)
        for (let c = 0; c < 4; ++c) {
          const at = (yy, xx) => image[((2 * y + yy) * side + 2 * x + xx) * 4 + c];
          smaller[(y * half + x) * 4 + c] = (at(0, 0) + at(0, 1) + at(1, 0) + at(1, 1) + 2) >> 2;
        }
    side = half;
    image = smaller;
  }
  return levels;
}

// A box from (x0, 0, z0) to (x1, h, z1). Walls take the facade, the top a plain material.
function box(mesh, x0, z0, x1, h, z1, tile) {
  const faces = [
    [[x0, 0, z1], [x1, 0, z1], [x1, h, z1], [x0, h, z1], [0, 0, 1], [1, 0, 0], x1 - x0],
    [[x1, 0, z0], [x0, 0, z0], [x0, h, z0], [x1, h, z0], [0, 0, -1], [-1, 0, 0], x1 - x0],
    [[x1, 0, z1], [x1, 0, z0], [x1, h, z0], [x1, h, z1], [1, 0, 0], [0, 0, -1], z1 - z0],
    [[x0, 0, z0], [x0, 0, z1], [x0, h, z1], [x0, h, z0], [-1, 0, 0], [0, 0, 1], z1 - z0],
  ];
  const quad = (into, corners, normal, tangent, u, v) => {
    const first = into.vertices.length / 16;
    corners.forEach((p, i) => into.vertices.push(...p, ...normal, i === 1 || i === 2 ? u : 0, i >= 2 ? 0 : v, ...tangent, 1, 1, 1, 1, 1));
    into.indices.push(first, first + 1, first + 2, first, first + 2, first + 3);
  };
  for (const [a, b, c, d, normal, tangent, width] of faces) quad(mesh.walls, [a, b, c, d], normal, tangent, width / tile, h / tile);
  quad(mesh.tops, [[x0, h, z1], [x1, h, z1], [x1, h, z0], [x0, h, z0]], [0, 1, 0], [1, 0, 0], 1, 1);
}

for (let index = 0; index < count; ++index) {
  const next = random(index * 7919 + 17);
  const mesh = { walls: { vertices: [], indices: [] }, tops: { vertices: [], indices: [] } };
  box(mesh, STREET, STREET, LOT - STREET, 0.15, LOT - STREET, 4); // Pavement.
  const inner = LOT - 2 * STREET - 1, split = 0.35 + next() * 0.3;
  const lots = next() < 0.5
    ? [[0, 0, split, 1], [split, 0, 1, 0.5], [split, 0.5, 1, 1]]
    : [[0, 0, 1, split], [0, split, 0.5, 1], [0.5, split, 1, 1]];
  for (const [u0, v0, u1, v1] of lots) {
    const gap = 0.25, base = STREET + 0.5;
    box(mesh, base + u0 * inner + gap, base + v0 * inner + gap, base + u1 * inner - gap, 4 + Math.floor(next() * 5) * 3,
      base + v1 * inner - gap, 3);
  }
  const vertices = new Float32Array([...mesh.walls.vertices, ...mesh.tops.vertices]);
  const shift = mesh.walls.vertices.length / 16;
  const indices = new Uint32Array([...mesh.walls.indices, ...mesh.tops.indices.map((i) => i + shift)]);
  const bounds = (first, total) => {
    const min = [Infinity, Infinity, Infinity], max = [-Infinity, -Infinity, -Infinity];
    for (let i = first; i < first + total; ++i)
      for (let c = 0; c < 3; ++c) {
        const value = vertices[indices[i] * 16 + c];
        min[c] = Math.min(min[c], value);
        max[c] = Math.max(max[c], value);
      }
    return { min, max };
  };
  const roof = [0.22 + next() * 0.1, 0.22 + next() * 0.1, 0.25 + next() * 0.1];
  const rawMips = facade(next);
  const packedTexture =
    textureMode === 'compressed'
      ? compressMipsToUastc(basisEncoder, { width: SIDE, height: SIDE, mips: rawMips }, true)
      : { width: SIDE, height: SIDE, format: FORMAT.srgb8, mips: rawMips };
  writePack(join(folder, `block-${index}.pack`), {
    nodes: [{ name: `Block${index}`, parent: -1, matrix: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1] }],
    draws: [
      { node: 0, material: 0, first: 0, count: mesh.walls.indices.length, ...bounds(0, mesh.walls.indices.length) },
      { node: 0, material: 1, first: mesh.walls.indices.length, count: mesh.tops.indices.length,
        ...bounds(mesh.walls.indices.length, mesh.tops.indices.length) },
    ],
    materials: [
      { name: 'Facade', factors: [1, 1, 1, 1, 0, 0, 0, 0.75, 0, 1, 0], maps: [0, -1, -1], blend: false, both: false },
      { name: 'Roof', factors: [...roof, 1, 0, 0, 0, 0.9, 0, 1, 0], maps: [-1, -1, -1], blend: false, both: false },
    ],
    vertices: [vertices],
    indices: [indices],
    textures: [{ name: `Facade${index}`, ...packedTexture }],
  });
}
