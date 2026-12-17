// Deterministic optical controls. No fetched data or artist files.
import { mkdirSync } from 'node:fs';
import { join } from 'node:path';
import { Document, NodeIO } from '@gltf-transform/core';
import { PNG } from 'pngjs';

const tau = Math.PI * 2;
const { cos, sin } = Math;
function record(doc) {
  const scene = doc.createScene();
  const buffer = doc.createBuffer();
  const field = (size, values) =>
    doc.createAccessor().setBuffer(buffer).setType(`VEC${size}`).setArray(new Float32Array(values));
  function primitive(material, p, n, uv, indices) {
    const mesh = doc
      .createPrimitive()
      .setMaterial(material)
      .setAttribute('POSITION', field(3, p))
      .setAttribute('NORMAL', field(3, n))
      .setAttribute('TEXCOORD_0', field(2, uv))
      .setIndices(
        doc
          .createAccessor()
          .setBuffer(buffer)
          .setType('SCALAR')
          .setArray(Uint32Array.from(indices)),
      );
    scene.addChild(doc.createNode(material.getName()).setMesh(doc.createMesh().addPrimitive(mesh)));
  }
  function map(name, size, pixel) {
    const data = Buffer.alloc(size * size * 4);
    for (let i = 0; i < size * size; ++i) data.set(pixel(i % size, Math.floor(i / size)), i * 4);
    return doc
      .createTexture(name)
      .setMimeType('image/png')
      .setImage(PNG.sync.write({ width: size, height: size, data }));
  }
  const finish = (name, base, rough, metal) =>
    doc
      .createMaterial(name)
      .setBaseColorFactor([...base, 1])
      .setMetallicFactor(metal)
      .setRoughnessFactor(rough);
  return { primitive, map, finish };
}

function grain(map, size, sigma) {
  let state = 17839;
  const rand = () => {
    state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
    return (state + 1) / 4294967297;
  };
  return map('Isotropic grain', size, () => {
    const r = Math.min(0.99, sigma * Math.sqrt(-2 * Math.log(rand()))),
      a = tau * rand();
    return [r * cos(a), r * sin(a), Math.sqrt(1 - r * r)]
      .map((v) => Math.round(127.5 * (1 + v)))
      .concat(255);
  });
}

function cards() {
  const doc = new Document();
  const { primitive, map, finish } = record(doc);
  const base = map('Opaque metadata', 128, (x, y) =>
    (x + y) % 2 ? [255, 32, 8, 0] : [5, 44, 114, 255],
  );
  const ao = map('Occlusion', 256, (x, y) => [
    Math.round(127 * (1 + cos((x * tau) / 256) * cos((y * tau) / 256))),
    0,
    0,
    255,
  ]);
  const mr = map('Wrong red', 256, () => [0, 240, 30, 255]);
  const normal = grain(map, 512, 0.092);
  const grill = map('Grille', 512, (x, y) => {
    const r = Math.hypot((x % 32) - 15.5, (y % 32) - 15.5);
    return [205, 218, 238, r < 13.25 ? 0 : 255];
  });
  const panels = [
    finish('Opaque', [1, 1, 1], 0.68, 0).setBaseColorTexture(base),
    finish('Pores', [0.78, 0.42, 0.26], 0.21, 1).setNormalTexture(normal),
    finish('Mask', [1, 1, 1], 0.51, 0.52)
      .setBaseColorTexture(grill)
      .setAlphaMode('MASK')
      .setAlphaCutoff(0.57),
    finish('Roughness green', [0.71, 0.85, 0.53], 0.6, 0.63).setMetallicRoughnessTexture(mr),
    finish('Glaze', [0.75, 0.41, 0.13], 0.12, 0.93).setNormalTexture(normal).setNormalScale(0.35),
    finish('Separate occlusion', [0.43, 0.68, 0.78], 0.76, 1)
      .setMetallicRoughnessTexture(mr)
      .setOcclusionTexture(ao)
      .setOcclusionStrength(0.85),
  ];
  for (const [i, m] of panels.entries()) {
    const x = ((i % 3) - 1) * 1.2,
      y = i < 3 ? 0.47 : -0.47;
    const t = i === 2 ? 2 : i === 5 ? 1 : 6;
    primitive(
      m,
      [
        x - 0.56,
        y - 0.435,
        0,
        x + 0.56,
        y - 0.435,
        0,
        x + 0.56,
        y + 0.435,
        0,
        x - 0.56,
        y + 0.435,
        0,
      ],
      Array(4).fill([0, 0, 1]).flat(),
      [0, t, t, t, t, 0, 0, 0],
      [0, 1, 2, 0, 2, 3],
    );
  }
  return doc;
}

// Concentric feed marks for the machined finish comparison. The cap uses one
// UV unit per 4/3 metre. Tangent +X points right and bitangent +Y points up.
function turned(map) {
  const size = 1536;
  return map('Facing', size, (x, y) => {
    const u = (x + 0.5) / size - 0.5,
      v = 0.5 - (y + 0.5) / size;
    const r = Math.hypot(u, v);
    const a = Math.atan2(v, u);
    const phase = tau * r * 532 + a;
    const band = tau * r * 38;
    const wobble = 0.26 * sin(3 * a + band * 0.05) + 0.4 * sin(band);
    const slope =
      0.058 * sin(phase + wobble) + 0.008 * sin(band) + 0.005 * sin(band * 2.7 + 0.2 * sin(a * 7));
    const dx = (u * slope) / r,
      dy = (v * slope) / r;
    const gain = 127.5 / Math.sqrt(1 + slope * slope);
    return [
      Math.round(127.5 + gain * dx),
      Math.round(127.5 + gain * dy),
      Math.round(127.5 + gain),
      255,
    ];
  });
}

function dial(machined = false) {
  const doc = new Document();
  const { primitive, map, finish } = record(doc);
  const black = finish('Oxide', [0.022, 0.028, 0.031], 0.42, 0.78);
  const brass = finish('Knurl', [0.75, 0.41, 0.125], 0.255, 0.95);
  const steel = finish('Steel', [0.56, 0.6, 0.63], 0.23, 1);
  const ivory = finish('Marks', [0.84, 0.77, 0.56], 0.55, 0.01);
  const vermilion = finish('Index', [0.82, 0.066, 0.007], 0.42, 0.07);
  // One flat local plane per printed inlay. All marks use the same material.
  function scale(m, parts) {
    const p = [],
      n = [],
      uv = [],
      ix = [];
    for (const [a, inner, outer, w, z] of parts) {
      const k = p.length / 3;
      for (const [u, v] of [
        [0, 0],
        [1, 0],
        [1, 1],
        [0, 1],
      ]) {
        const r = u ? outer : inner,
          d = (v - 0.5) * w;
        p.push(r * cos(a) - d * sin(a), r * sin(a) + d * cos(a), z);
        n.push(0, 0, 1);
        uv.push(u, v);
      }
      ix.push(k, k + 1, k + 2, k, k + 2, k + 3);
    }
    primitive(m, p, n, uv, ix);
  }
  // Turned profiles travel outwards then down. Derivatives include the grip ridges.
  function turn(m, profile, segments = 192) {
    const p = [],
      n = [],
      uv = [],
      ix = [];
    for (const [j, [radius, z, depth = 0, phase = 0]] of profile.entries()) {
      for (let i = 0; i <= segments; ++i) {
        const a = (i / segments) * tau,
          r = radius + depth * cos(72 * a) * cos(phase);
        p.push(r * cos(a), r * sin(a), z);
        uv.push(0.5 + 0.75 * r * cos(a), 0.5 - 0.75 * r * sin(a));
        const k = p.length / 3 - 1;
        if (i > 0 && j > 0) {
          const l = k - segments - 1;
          if (profile[j - 1][0] > 0) ix.push(l - 1, k - 1, l);
          if (radius > 0) ix.push(l, k - 1, k);
        }
      }
    }
    for (let j = 0; j < profile.length; ++j) {
      for (let i = 0; i <= segments; ++i) {
        const t = i % segments;
        const axis = (row, col) => 3 * (row * (segments + 1) + ((col + segments) % segments));
        const lower = axis(Math.max(0, j - 1), t),
          upper = axis(Math.min(profile.length - 1, j + 1), t);
        const dx = p[upper] - p[lower],
          dy = p[upper + 1] - p[lower + 1],
          dz = p[upper + 2] - p[lower + 2];
        const last = axis(j, t - 1),
          next = axis(j, t + 1);
        const tx = p[next] - p[last],
          ty = p[next + 1] - p[last + 1];
        const normal = [-dz * ty, dz * tx, dx * ty - dy * tx];
        const norm = Math.hypot(...normal);
        n.push(...(norm ? normal.map((v) => v / norm) : [0, 0, j ? -1 : 1]));
      }
    }
    primitive(m, p, n, uv, ix);
  }
  turn(black, [
    [0, 0],
    [0.828, 0],
    [0.839, -0.003],
    [0.847, -0.009],
    [0.852, -0.021],
    [0.852, -0.087],
    [0.846, -0.099],
    [0.832, -0.104],
    [0, -0.104],
  ]);
  turn(steel, [
    [0.785, -0.001],
    [0.792, 0.002],
    [0.798, 0.006],
    [0.818, 0.006],
    [0.822, 0.004],
    [0.827, -0.002],
  ]);
  const ticks = Array.from({ length: 101 }, (_, i) => [
    tau * (0.25 + (i - 50) / 120),
    i % 10 === 0 ? 0.655 : i % 5 === 0 ? 0.683 : 0.713,
    0.765,
    i % 10 === 0 ? 0.016 : 0.006,
    0.0002,
  ]);
  scale(ivory, ticks);
  const grip = Array.from({ length: 49 }, (_, i) => [
    0.602,
    0.235 - (0.183 * i) / 48,
    0.007 * Math.sin((Math.PI * i) / 48) ** 0.22,
    (8 * Math.PI * i) / 48,
  ]);
  turn(
    brass,
    [
      [0.533, 0.23],
      [0.535, 0.247],
      [0.542, 0.258],
      [0.549, 0.261],
      [0.581, 0.261],
      [0.591, 0.258],
      [0.599, 0.249],
      ...grip,
      [0.599, 0.041],
      [0.589, 0.033],
      [0.566, 0.03],
      [0.566, 0.001],
      [0.563, -0.002],
    ],
    576,
  );
  const plate = finish('Turned satin', [0.71, 0.74, 0.76], 0.215, 0.98).setNormalTexture(
    machined ? turned(map) : grain(map, 512, 0.081),
  );
  const grooves = Array.from({ length: 128 }, (_, i) => [
    0.012 + (0.504 * i) / 127,
    0.253 - 0.00042 * (i % 2),
  ]);
  turn(plate, [
    [0, 0.253],
    ...grooves,
    [0.522, 0.253],
    [0.531, 0.248],
    [0.538, 0.24],
    [0.539, 0.229],
  ]);
  scale(vermilion, [[1.17, 0.423, 0.509, 0.026, 0.25315]]);
  return doc;
}

export async function makeControls(dir, machined = false) {
  mkdirSync(dir, { recursive: true });
  const io = new NodeIO();
  if (machined) return io.write(join(dir, 'turned.glb'), dial(true));
  await io.write(join(dir, 'panels.glb'), cards());
  await io.write(join(dir, 'dial.glb'), dial());
}
if (import.meta.main) await makeControls(process.argv[2], process.argv[3] === '--turned');
