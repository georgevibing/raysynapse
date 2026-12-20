// SPDX-License-Identifier: MIT
// The small level every new starter project ships, template/levels/yard.glb. It is built here
// from boxes, as a Blender export would hold it: one mesh for each kind of object, shared by
// every copy (Blender's linked duplicates), sun, lamp and spot lights in KHR_lights_punctual
// units, two cameras and custom properties, among them the player's start.
//   node examples/starter/yard.mjs [out.glb]        default template/levels/yard.glb
// The file is checked in so a new project builds without this script. starter.test.mjs checks
// that this script still writes the same bytes. Replace the level with your own export.
import { writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { Document, NodeIO } from '@gltf-transform/core';
import { KHRLightsPunctual } from '@gltf-transform/extensions';

const turn = (radians, axis = [0, 1, 0]) => {
  const s = Math.sin(radians / 2);
  return [axis[0] * s, axis[1] * s, axis[2] * s, Math.cos(radians / 2)];
};

const multiply = ([ax, ay, az, aw], [bx, by, bz, bw]) =>
  [aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx, aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz];
// A rotation whose -Z axis points along way and whose +Y stays up, as Blender aims a camera,
// light or empty. Rounded so the file does not depend on the last bit of Math.atan2.
const round = (q) => q.map((x) => Math.round(x * 1e7) / 1e7);
const aim = ([x, y, z]) => round(multiply(turn(Math.atan2(-x, -z)), turn(Math.atan2(y, Math.hypot(x, z)), [1, 0, 0])));

// A box from corner low to corner high, with flat normals, as triangles.
function box(low, high) {
  const [x0, y0, z0] = low, [x1, y1, z1] = high;
  const faces = [
    [[0, 0, 1], [[x0, y0, z1], [x1, y0, z1], [x1, y1, z1], [x0, y1, z1]]],
    [[0, 0, -1], [[x1, y0, z0], [x0, y0, z0], [x0, y1, z0], [x1, y1, z0]]],
    [[1, 0, 0], [[x1, y0, z1], [x1, y0, z0], [x1, y1, z0], [x1, y1, z1]]],
    [[-1, 0, 0], [[x0, y0, z0], [x0, y0, z1], [x0, y1, z1], [x0, y1, z0]]],
    [[0, 1, 0], [[x0, y1, z1], [x1, y1, z1], [x1, y1, z0], [x0, y1, z0]]],
    [[0, -1, 0], [[x0, y0, z0], [x1, y0, z0], [x1, y0, z1], [x0, y0, z1]]],
  ];
  const position = [], normal = [], uv = [], index = [];
  for (const [n, corners] of faces) {
    const first = position.length / 3;
    for (const [i, c] of corners.entries()) {
      position.push(...c);
      normal.push(...n);
      uv.push(i === 1 || i === 2 ? 1 : 0, i >= 2 ? 1 : 0);
    }
    index.push(first, first + 1, first + 2, first, first + 2, first + 3);
  }
  return { position, normal, uv, index };
}
const join3 = (...parts) => {
  const out = { position: [], normal: [], uv: [], index: [] };
  for (const part of parts) {
    const base = out.position.length / 3;
    out.position.push(...part.position);
    out.normal.push(...part.normal);
    out.uv.push(...part.uv);
    out.index.push(...part.index.map((i) => i + base));
  }
  return out;
};

export function buildYard() {
  const doc = new Document();
  doc.getRoot().getAsset().generator = 'RaySynapse starter yard.mjs';
  const buffer = doc.createBuffer();
  const scene = doc.createScene('Yard');
  doc.getRoot().setDefaultScene(scene);
  const accessor = (type, array) => doc.createAccessor().setType(type).setArray(array).setBuffer(buffer);
  // One material each, so every copy of a model is one draw.
  const mesh = (name, geometry, { colour, roughness = 0.85, metallic = 0, glow }) => {
    const material = doc.createMaterial(name).setBaseColorFactor([...colour, 1]).setRoughnessFactor(roughness).setMetallicFactor(metallic);
    if (glow) material.setEmissiveFactor(glow);
    return doc.createMesh(name).addPrimitive(doc.createPrimitive().setMaterial(material)
      .setAttribute('POSITION', accessor('VEC3', new Float32Array(geometry.position)))
      .setAttribute('NORMAL', accessor('VEC3', new Float32Array(geometry.normal)))
      .setAttribute('TEXCOORD_0', accessor('VEC2', new Float32Array(geometry.uv)))
      .setIndices(accessor('SCALAR', new Uint16Array(geometry.index))));
  };
  const ground = mesh('Paving', box([-14, -0.1, -14], [14, 0, 14]), { colour: [0.33, 0.32, 0.3], roughness: 0.92 });
  const crate = mesh('Crate', box([-0.4, 0, -0.4], [0.4, 0.8, 0.4]), { colour: [0.55, 0.36, 0.2], roughness: 0.8 });
  const wall = mesh('Wall', box([-2, 0, -0.2], [2, 1.2, 0.2]), { colour: [0.62, 0.6, 0.56], roughness: 0.9 });
  const post = mesh('Post', join3(box([-0.08, 0, -0.08], [0.08, 2.4, 0.08]), box([-0.18, 2.4, -0.18], [0.18, 2.48, 0.18])), { colour: [0.12, 0.12, 0.13], roughness: 0.5, metallic: 1 });
  const bulb = mesh('Bulb', box([-0.1, -0.16, -0.1], [0.1, 0, 0.1]), { colour: [1, 0.9, 0.7], roughness: 0.4, glow: [4, 3, 1.8] });

  const lights = doc.createExtension(KHRLightsPunctual);
  const node = (name, parent = scene) => {
    const n = doc.createNode(name);
    parent.addChild(n);
    return n;
  };
  node('Ground').setMesh(ground).setExtras({ collider: 'box' });
  // Crates, one stretched.
  const crates = [[-3, -3, 0.3], [-2.2, -3.4, 1.1], [3.5, -2, 0.7], [4.2, -2.8, 0.2], [-5, 2, 0.9], [5.5, 3, 0.4], [0.8, -6, 1.3]];
  for (const [i, [x, z, a]] of crates.entries())
    node(`Crate.${String(i).padStart(3, '0')}`).setMesh(crate).setTranslation([x, 0, z]).setRotation(round(turn(a))).setExtras({ collider: 'box', pushable: i % 2 === 0 });
  node('Crate.long').setMesh(crate).setTranslation([-0.6, 0, -4.2]).setRotation(round(turn(-0.2))).setScale([2.5, 0.6, 1]).setExtras({ collider: 'box' });
  // A wall along the back with a gate gap in the middle.
  for (const [i, x] of [-8, -4, 4, 8].entries()) node(`Wall.${String(i).padStart(3, '0')}`).setMesh(wall).setTranslation([x, 0, -9]).setExtras({ collider: 'box' });
  // Four lamp posts. Each holds its bulb and its light, so moving a post in Blender moves both.
  for (const [i, [x, z]] of [[-6, -6], [6, -6], [-6, 5], [6, 5]].entries()) {
    const at = node(`Lamp.${String(i).padStart(3, '0')}`).setMesh(post).setTranslation([x, 0, z]).setExtras({ collider: 'cylinder' });
    node(`Bulb.${String(i).padStart(3, '0')}`, at).setMesh(bulb).setTranslation([0, 2.4, 0]);
    const light = lights.createLight(`Lamp light ${i}`).setType('point').setColor([1, 0.78, 0.5]).setIntensity(14).setRange(9);
    node(`Lamp light.${String(i).padStart(3, '0')}`, at).setTranslation([0, 2.2, 0]).setExtension('KHR_lights_punctual', light);
  }
  // The sun, in lux, and a spot that lights the gate, in candela.
  const sun = lights.createLight('Sun').setType('directional').setColor([1, 0.91, 0.8]).setIntensity(3.4);
  node('Sun').setRotation(aim([-0.5, -1, -0.45])).setExtension('KHR_lights_punctual', sun); // Shines down; toward the sun is +Z.
  const spot = lights.createLight('Gate spot').setType('spot').setColor([0.75, 0.85, 1]).setIntensity(60).setRange(12)
    .setInnerConeAngle(0.25).setOuterConeAngle(0.45);
  node('Gate spot').setTranslation([0, 4.5, -6]).setRotation(aim([0, -4.5, -3])).setExtension('KHR_lights_punctual', spot);
  // Two cameras: C cycles through them in the game.
  const lens = (name, yfov) => doc.createCamera(name).setType('perspective').setYFov(yfov).setZNear(0.1).setZFar(120);
  node('Overview').setTranslation([9, 9, 11]).setRotation(aim([-9, -8.5, -12])).setCamera(lens('Overview', 0.9));
  node('Gate view').setTranslation([0, 1.7, -13]).setRotation(aim([0, -0.6, 10])).setCamera(lens('Gate view', 0.8));
  // Where the player starts, facing the gate, and a trigger the game can read.
  node('Spawn').setTranslation([0, 0, 3]).setRotation(round(turn(0.5))).setExtras({ spawn: 'player' });
  node('Gate').setTranslation([0, 0, -9]).setExtras({ trigger: 'gate', radius: 1.5 });
  return doc;
}

export async function writeYard(file) {
  const bytes = await new NodeIO().registerExtensions([KHRLightsPunctual]).writeBinary(buildYard());
  writeFileSync(file, bytes);
  return bytes;
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const out = process.argv[2] ?? join(import.meta.dirname, 'template/levels/yard.glb');
  const bytes = await writeYard(out);
  console.log(`Wrote ${out} (${bytes.length} bytes)`);
}
