// A calibrated colour pair for hardware tests. No external files or Node packages.
import assert from 'node:assert/strict';
import { writePack } from './pack.mjs';

assert(
  process.argv.length === 3 || (process.argv.length === 5 && process.argv[3] === '--tool-revision'),
  'Usage: node studio.mjs output.pack [--tool-revision <rev>]',
);
const toolRevision = process.argv.length === 5 ? process.argv[4] : undefined;
const corners = [
  [-0.5, -0.6, 0, 1],
  [0.5, -0.6, 1, 1],
  [0.5, 0.6, 1, 0],
  [-0.5, 0.6, 0, 0],
];
const vertices = new Float32Array(
  corners.flatMap(([x, y, u, v]) => [x, y, 0, 0, 0, 1, u, v, 1, 0, 0, -1, 1, 1, 1, 1]),
);
const pigments = [
  [1, 0.025, 0.01],
  [0.01, 0.025, 1],
];
const image = new Uint8Array(4 * 4 * 4).fill(255);
// Keep both centres bright, with an inset darker stripe on the left of each card.
for (let row = 0; row < 4; ++row) image.fill(128, row * 16, row * 16 + 3);

writePack(process.argv[2], {
  nodes: [-0.65, 0.65].map((x, i) => ({
    name: `Card${i}`,
    parent: -1,
    matrix: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, 0, 0, 1],
  })),
  draws: pigments.map((_, i) => ({
    node: i,
    material: i,
    first: 0,
    count: 6,
    min: [-0.5, -0.6, 0],
    max: [0.5, 0.6, 0],
  })),
  materials: pigments.map((colour, i) => ({
    name: `Pigment${i}`,
    factors: [...colour, 1, 0, 0, 0, 0.7, 0, 1, 0],
    maps: [0, -1, -1],
    blend: false,
    both: true,
  })),
  vertices: [vertices],
  indices: [new Uint32Array([0, 1, 2, 0, 2, 3])],
  textures: [{ name: 'Ink', width: 4, height: 4, format: 1, mips: [image] }],
}, toolRevision !== undefined ? { toolRevision } : {});
