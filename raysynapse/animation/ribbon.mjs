// Build the same moving strip as the GLB regression without exporter dependencies.
// The bottom row and centre hinge stay fixed while the top moves and lengthens.
import assert from 'node:assert/strict';
import { writeRig } from './pack.mjs';
import { neutralLobes } from '../assets/lobes.mjs';

// With a second path, also write the strip with two textures and a sheen material whose sheen
// colour and direction maps use them, for the actor import's lobe map rebase. With a third, the strip with notes on a face
// and on a swinging part.
const args = process.argv.slice(2);
let toolRevision;
const at = args.indexOf('--tool-revision');
if (at >= 0) {
  toolRevision = args[at + 1];
  args.splice(at, 2);
}
assert(
  args.length >= 1 && args.length <= 3 && (at < 0 || toolRevision !== undefined),
  'Usage: node ribbon.mjs output.rig [lobed.rig [living.rig]] [--tool-revision <rev>]',
);
const corners = [-0.65, 0, 0.65].flatMap((y) => [-0.27, 0.27].map((x) => [x, y, 0.3]));
const vertices = new Float32Array(
  corners.flatMap((p) => [...p, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1, 1, 1, 1]),
);
const skin = new Uint32Array(16 * 6);
const weights = new Float32Array(skin.buffer);
for (let i = 0; i < 6; i++) {
  skin[i * 16] = Number(i >= 4);
  weights[i * 16 + 8] = 1;
}
const deltas = new Uint32Array(2 * 10);
const offsets = new Float32Array(deltas.buffer);
for (let i = 0; i < 2; i++) {
  deltas[i * 10] = 4 + i;
  offsets[i * 10 + 2] = 0.12;
}
const rig = {
  bones: [
    { name: 'base', parent: -1 },
    { name: 'tip', parent: 0 },
  ],
  bindings: [{ bone: 0 }, { bone: 1 }],
  influences: [skin],
  morphs: [{ name: 'stretch', chunks: [deltas] }],
  clips: [
    {
      name: 'bend',
      duration: 2,
      tracks: [
        {
          channel: 0,
          target: 1,
          interpolation: 1,
          times: [0, 1, 2],
          values: [0, 0, 0, 0, 0.84, 0, 0, 0, 0, 0, 0, 0],
        },
        {
          channel: 3,
          target: 0,
          interpolation: 1,
          times: [0, 1, 2],
          values: [0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0],
        },
      ],
    },
  ],
};
const mesh = {
  draws: [
    { node: 0, material: 0, first: 0, count: 12, min: [-0.27, -0.65, 0.3], max: [0.27, 0.65, 0.3] },
  ],
  materials: [
    {
      name: 'Green',
      factors: [0.015, 1, 0.025, 1, 0, 0, 0, 0.72, 0, 1, 0],
      maps: [-1, -1, -1],
      both: true,
    },
  ],
  vertices: [vertices],
  indices: [new Uint32Array([0, 1, 2, 2, 1, 3, 2, 3, 4, 4, 3, 5])],
};
const options = toolRevision !== undefined ? { name: 'Ribbon', toolRevision } : { name: 'Ribbon' };
writeRig(args[0], rig, mesh, options);
if (args[1]) {
  const texel = (name, format, rgba) => ({ name, width: 1, height: 1, format, mips: [new Uint8Array(rgba)] });
  const lobes = { ...neutralLobes(), sheenColour: [1, 1, 1], sheenColourMap: 0, anisotropyMap: 1 };
  writeRig(args[1], rig, {
    ...mesh,
    materials: [{ ...mesh.materials[0], name: 'Velvet', maps: [0, -1, -1], lobes }],
    textures: [texel('sheen', 1, [255, 200, 150, 255]), texel('direction', 0, [255, 128, 255, 255])],
  }, options);
}
if (args[2]) {
  // The same with notes on a face and on a loose part.
  const living = {
    face: {
      expressions: [{ name: 'happy', shapes: [['stretch', 0.5]], blink: 0, gaze: 1, speech: 0.25 }],
      joints: [['head', 1]],
      gaze: [[1, 0.5], [1.5, 0.75], [0.5, 0.25], [0.5, 0.125]],
    },
    swing: {
      bodies: [{ bone: 0, a: [0, 0, 0], b: [0, 0.5, 0], radius: 0.25 }],
      chains: [{ name: 'tip', joints: [{ bone: 1, stiffness: 2, drag: 0.5, gravity: 0.25, radius: 0.125, limit: 1.5, down: [0, 0, -1] }], bodies: [0], tip: [0, 0.5, 0], anchored: true }],
    },
  };
  writeRig(args[2], { ...rig, living }, mesh, options);
}
