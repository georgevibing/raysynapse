// Independent readers and references for opt-in import checks. No device or generated shaders.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

export function packed(path) {
  const b = readFileSync(path);
  const magic = b.toString('ascii', 0, 8);
  assert(magic === 'SCENE001' || magic === 'SCENE002', `Unexpected pack magic ${magic}`);
  let i = 8;
  const offset = () => {
    i += 4;
    return i - 4;
  };
  const word = () => b.readInt32LE(offset()),
    uword = () => b.readUInt32LE(offset()),
    f = () => b.readFloatLE(offset());
  const name = () => {
    const n = word();
    i += n;
    return b.toString('utf8', i - n, i);
  };
  if (magic === 'SCENE002') {
    assert.equal(uword(), 2);
    uword(); // requiredFeatures
    assert.equal(uword(), 0, 'Unsupported headerFlags');
    const revLen = uword();
    i += revLen;
  }
  const nodes = word(),
    draws = word(),
    count = word(),
    images = word(),
    vertices = word(),
    indices = word();
  for (let n = 0; n < nodes; ++n) {
    name();
    i += 68;
  }
  i += draws * 40;
  const materials = new Map();
  for (let n = 0; n < count; ++n) {
    const key = name();
    const values = Array.from({ length: 11 }, f);
    materials.set(key, { values, slots: [word(), word(), word()], blend: word(), both: word() });
  }
  const mesh = Array.from({ length: Math.min(vertices * 16, 256) }, f);
  i += vertices * 64 + indices * 4 - mesh.length * 4;
  const textures = Array.from({ length: images }, () => {
    const label = name(),
      w = word(),
      h = word(),
      format = word(),
      levels = word();
    assert(format === 0 || format === 1);
    const mips = Array.from({ length: levels }, (_, j) => {
      const bytes = Math.max(1, w >> j) * Math.max(1, h >> j) * 4;
      i += bytes;
      return b.subarray(i - bytes, i);
    });
    return { name: label, w, h, format, mips };
  });
  if (magic === 'SCENE002') {
    const extCount = uword();
    for (let e = 0; e < extCount; ++e) {
      i += 4; // tag
      assert(uword() >= 1, 'Invalid extension chunk version');
      assert.equal(uword(), 0, 'Unsupported extension chunk flags');
      // Read the length first: `i += uword()` would add it to the offset before the read.
      const length = uword();
      i += length;
    }
  }
  assert.equal(i, b.length);
  const image = (material, slot) => textures[materials.get(material).slots[slot]];
  return { materials, mesh, textures, image };
}

// Integrate a regular, nonproduction sample lattice over a periodic tile. Quantized
// bilinear sampling versus tests at texel centres reveals unresolved gaps in a grille.
export function coverage(tex, level, threshold, n = 13) {
  const w = Math.max(1, tex.w >> level),
    h = Math.max(1, tex.h >> level),
    data = tex.mips[level];
  let hits = 0;
  for (let j = 0; j < h; ++j) {
    for (let i = 0; i < w; ++i) {
      const xy = (x, y) => data[4 * ((y % h) * w + (x % w)) + 3] / 255;
      const a = xy(i, j),
        b = xy(i + 1, j),
        c = xy(i, j + 1),
        d = xy(i + 1, j + 1);
      if (Math.min(a, b, c, d) >= threshold) {
        hits += n * n;
        continue;
      }
      if (Math.max(a, b, c, d) < threshold) continue;
      for (let y = 0; y < n; ++y) {
        const t = (y + 0.5) / n;
        const left = a + (c - a) * t,
          right = b + (d - b) * t;
        for (let x = 0; x < n; ++x) hits += left + ((right - left) * (x + 0.5)) / n >= threshold;
      }
    }
  }
  return hits / (n * n * w * h);
}

// Normal-incidence unit-Fresnel reflection at a range of light angles. Integrate
// all authored normals, including the scale and the shader's 0.072 roughness floor.
export function profile(scene, id, level, steps = 80) {
  const [normal, surface] = [scene.image(id, 1)?.mips[level], scene.image(id, 2)?.mips[level]];
  const factors = scene.materials.get(id).values;
  const data = new Float64Array(steps);
  const count = normal.length / 4;
  const light = Array.from({ length: steps }, (_, i) => {
    const a = ((i + 0.5) * (Math.PI / 2)) / steps;
    return [Math.sin(a), Math.cos(a), Math.sin(a / 2), Math.cos(a / 2)];
  });
  for (let i = 0; i < normal.length; i += 4) {
    const x = (normal[i] * 2 - 255) * factors[9];
    const y = (normal[i + 1] * 2 - 255) * factors[9];
    const z = normal[i + 2] * 2 - 255;
    const r = Math.hypot(x, y, z),
      nx = x / r,
      nv = z / r;
    const alpha2 = Math.max(0.072, (surface ? surface[i + 1] / 255 : 1) * factors[7]) ** 4;
    const visV = Math.sqrt(nv * nv * (1 - alpha2) + alpha2);
    for (let k = 0; k < steps; ++k) {
      const [lx, lz, hx, hz] = light[k];
      const nl = nx * lx + nv * lz,
        nh = nx * hx + nv * hz;
      if (nl <= 0 || nh <= 0) continue;
      const visL = Math.sqrt(nl * nl * (1 - alpha2) + alpha2);
      const D = alpha2 / (Math.PI * (1 + nh * nh * (alpha2 - 1)) ** 2);
      data[k] += (D * nl * 0.5) / (nv * visL + nl * visV);
    }
  }
  return data.map((v) => v / count);
}

// A second independent reference samples uniformly across the reconstructed
// continuous normal field. One stratified sample per texel, constant roughness.
export function bilinearProfile(scene, id) {
  const { w, h, mips } = scene.image(id, 1);
  const src = mips[0],
    out = new Float32Array(src.length);
  assert(!scene.image(id, 2), 'Expected constant roughness in reference surface');
  let state = 4573;
  const phase = () => {
    state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
    return (state + 0.5) / 4294967296;
  };
  for (let y = 0; y < h; ++y)
    for (let x = 0; x < w; ++x) {
      const u = phase(),
        v = phase(),
        row = y * w * 4,
        nxt = ((y + 1) % h) * w * 4;
      const a = 4 * x,
        b = 4 * ((x + 1) % w);
      for (let i = 0; i < 3; i++)
        out[row + a + i] =
          (1 - v) * ((1 - u) * src[row + a + i] + u * src[row + b + i]) +
          v * ((1 - u) * src[nxt + a + i] + u * src[nxt + b + i]);
    }
  return profile({ ...scene, image: (_, slot) => (slot === 1 ? { mips: [out] } : null) }, id, 0);
}

export function compareProfile(values, ref) {
  let error = 0,
    energy = 0,
    total = 0;
  for (let i = 0; i < ref.length; ++i) {
    const theta = ((i + 0.5) * Math.PI) / 2 / ref.length;
    const weight = (Math.sin(theta) * 2 * Math.PI * Math.PI) / 2 / ref.length;
    error += Math.abs(values[i] - ref[i]) * weight;
    total += weight * ref[i];
    energy += weight * values[i];
  }
  return {
    error: error / total,
    energy,
    referenceEnergy: total,
    peak: Math.max(...values),
    referencePeak: Math.max(...ref),
  };
}

if (import.meta.main) {
  const s = packed(process.argv[2]);
  console.log('Opaque last', s.image('Opaque', 0).mips.at(-1));
  console.log('No occlusion', s.image('Roughness green', 2).mips[0].subarray(0, 4));
  console.log('Separate AO', s.image('Separate occlusion', 2).mips[0].subarray(0, 4));
  console.log(
    'grille',
    s.image('Mask', 0).mips.map((_, i) => coverage(s.image('Mask', 0), i, 0.57)),
  );
  for (const name of ['Pores', 'Glaze']) {
    const ref = profile(s, name, 0);
    for (const level of [1, 2, 3, 7, 9])
      console.log(name, level, compareProfile(profile(s, name, level), ref));
  }
}
