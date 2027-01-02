// SPDX-License-Identifier: MIT
// Plain readers for compiled SCENE00x scene packs and SKIN000x rig packs, for exact value
// assertions in tests. Node built-ins only: the portable golden test imports this without
// installed packages, and the import matrix reuses it.
import assert from 'node:assert/strict';
import { COAT_TAG, COAT_VERSION, LOBE_TAG, LOBE_VERSION, neutralLobes, readCoatChunk, readLobeChunk, readWettingChunk, WETTING_TAG, WETTING_VERSION } from '../raysynapse/assets/lobes.mjs';

// Decode a SCENE002 (or SCENE001) binary pack into plain JS objects for exact value assertions.
export function decodeScenePack(buf, startOffset = 0) {
  const bytes = Buffer.isBuffer(buf) ? buf : Buffer.from(buf);
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  let pos = startOffset;
  const u32 = () => {
    const v = dv.getUint32(pos, true);
    pos += 4;
    return v;
  };
  const i32 = () => {
    const v = dv.getInt32(pos, true);
    pos += 4;
    return v;
  };
  const f32 = () => {
    const v = dv.getFloat32(pos, true);
    pos += 4;
    return v;
  };
  const str = (min = 1) => {
    const len = u32();
    assert(len >= min && len <= 4096, `Invalid string length ${len}`);
    const out = bytes.subarray(pos, pos + len).toString('utf8');
    pos += len;
    return out;
  };

  const magic = bytes.subarray(pos, pos + 8).toString('latin1');
  pos += 8;
  assert(magic === 'SCENE001' || magic === 'SCENE002', `Unexpected scene magic ${magic}`);
  let version = 1,
    requiredFeatures = 0,
    headerFlags = 0,
    toolRevision = '';
  if (magic === 'SCENE002') {
    version = u32();
    requiredFeatures = u32();
    headerFlags = u32();
    toolRevision = str(0);
  }
  const nodeCount = u32(),
    drawCount = u32(),
    materialCount = u32(),
    textureCount = u32(),
    vertexCount = u32(),
    indexCount = u32();

  const nodes = [];
  for (let i = 0; i < nodeCount; ++i) {
    const name = str();
    const parent = i32();
    const local = Array.from({ length: 16 }, f32);
    nodes.push({ name, parent, local });
  }
  const draws = [];
  for (let i = 0; i < drawCount; ++i) {
    draws.push({
      node: u32(),
      material: u32(),
      firstIndex: u32(),
      indexCount: u32(),
      min: [f32(), f32(), f32()],
      max: [f32(), f32(), f32()],
    });
  }
  const materials = [];
  for (let i = 0; i < materialCount; ++i) {
    const name = str();
    const base = [f32(), f32(), f32(), f32()];
    const emissive = [f32(), f32(), f32()];
    const roughness = f32(),
      metallic = f32(),
      normalScale = f32(),
      cutoff = f32();
    const maps = [i32(), i32(), i32()];
    const blend = u32() !== 0,
      doubleSided = u32() !== 0;
    materials.push({
      name,
      base,
      emissive,
      roughness,
      metallic,
      normalScale,
      cutoff,
      maps,
      blend,
      doubleSided,
    });
  }
  const vertices = [];
  for (let i = 0; i < vertexCount; ++i) {
    vertices.push({
      position: [f32(), f32(), f32()],
      normal: [f32(), f32(), f32()],
      uv: [f32(), f32()],
      tangent: [f32(), f32(), f32(), f32()],
      color: [f32(), f32(), f32(), f32()],
    });
  }
  const indices = Array.from({ length: indexCount }, u32);
  const textures = [];
  for (let i = 0; i < textureCount; ++i) {
    const name = str();
    const width = u32(),
      height = u32(),
      format = u32(),
      levels = u32();
    const mips = [];
    let w = width,
      h = height;
    for (let l = 0; l < levels; ++l) {
      const block = format >= 3;
      const len = block
        ? Math.ceil(w / 4) * Math.ceil(h / 4) * 16
        : w * h * (format === 2 ? 8 : 4);
      mips.push(new Uint8Array(bytes.subarray(pos, pos + len)));
      pos += len;
      w = Math.max(1, w >> 1);
      h = Math.max(1, h >> 1);
    }
    textures.push({ name, width, height, format, levels, mips });
  }
  // The extension table: the LOBE and COAT chunks (version 1) set the material lobes and WETS the wetting, as the C++
  // reader does. Other optional chunks are skipped and counted.
  const extensions = [];
  const coats = [];
  let skippedOptionalExtensions = 0;
  if (version >= 2) {
    assert(pos + 4 <= bytes.byteLength, 'Truncated extension count');
    const extCount = u32();
    for (let i = 0; i < extCount; ++i) {
      assert(pos + 16 <= bytes.byteLength, 'Truncated extension chunk header');
      const tag = bytes.subarray(pos, pos + 4).toString('latin1');
      pos += 4;
      const chunkVersion = u32();
      assert(chunkVersion >= 1, 'Invalid extension chunk version');
      const flags = u32();
      assert.equal(flags & ~1, 0, 'Unsupported extension chunk flags');
      const byteLength = u32();
      assert(pos + byteLength <= bytes.byteLength, `Extension '${tag}' is truncated`);
      const payload = bytes.subarray(pos, pos + byteLength);
      pos += byteLength;
      extensions.push({ tag, version: chunkVersion, flags, byteLength });
      if (tag === LOBE_TAG && chunkVersion === LOBE_VERSION) {
        assert(!extensions.slice(0, -1).some((e) => e.tag === LOBE_TAG && e.version === LOBE_VERSION), 'Repeated LOBE chunk');
        for (const { material, lobes } of readLobeChunk(payload, materials.length, textures.length))
          materials[material].lobes = lobes;
      } else if (tag === COAT_TAG && chunkVersion === COAT_VERSION) {
        assert(!extensions.slice(0, -1).some((e) => e.tag === COAT_TAG && e.version === COAT_VERSION), 'Repeated COAT chunk');
        for (const { material, coat } of readCoatChunk(payload, materials.length, textures.length))
          coats.push([material, coat]);
      } else if (tag === WETTING_TAG && chunkVersion === WETTING_VERSION) {
        assert(!extensions.slice(0, -1).some((e) => e.tag === WETTING_TAG && e.version === WETTING_VERSION), 'Repeated WETS chunk');
        for (const { material, wetting } of readWettingChunk(payload, materials.length)) materials[material].wetting = wetting;
      } else {
        assert.equal(flags & 1, 0, `Required extension '${tag}' v${chunkVersion} is not supported`);
        ++skippedOptionalExtensions;
      }
    }
  }
  // After the table: either chunk can come first.
  for (const [material, coat] of coats) materials[material].lobes = { ...(materials[material].lobes ?? neutralLobes()), ...coat };
  assert.equal(pos, bytes.byteLength, 'Unexpected trailing bytes in decoded pack');
  return {
    magic,
    version,
    requiredFeatures,
    headerFlags,
    toolRevision,
    nodes,
    draws,
    materials,
    vertices,
    indices,
    textures,
    extensions,
    skippedOptionalExtensions,
  };
}

// Decode a SKIN0002 (or SKIN0001) rig pack + embedded SCENE002 pack.
export function decodeRigPack(buf) {
  const bytes = Buffer.isBuffer(buf) ? buf : Buffer.from(buf);
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  let pos = 0;
  const u32 = () => {
    const v = dv.getUint32(pos, true);
    pos += 4;
    return v;
  };
  const i32 = () => {
    const v = dv.getInt32(pos, true);
    pos += 4;
    return v;
  };
  const f32 = () => {
    const v = dv.getFloat32(pos, true);
    pos += 4;
    return v;
  };
  const str = (min = 1) => {
    const len = u32();
    assert(len >= min && len <= 4096);
    const out = bytes.subarray(pos, pos + len).toString('utf8');
    pos += len;
    return out;
  };

  const magic = bytes.subarray(pos, pos + 8).toString('latin1');
  pos += 8;
  assert(magic === 'SKIN0001' || magic === 'SKIN0002', `Unexpected rig magic ${magic}`);
  let version = 1,
    requiredFeatures = 0,
    toolRevision = '';
  if (magic === 'SKIN0002') {
    version = u32();
    requiredFeatures = u32();
    u32(); // headerFlags
    toolRevision = str(0);
  }
  const boneCount = u32(),
    bindingCount = u32(),
    vertexCount = u32(),
    morphCount = u32(),
    clipCount = u32();
  const bones = [];
  for (let i = 0; i < boneCount; ++i) {
    bones.push({
      name: str(),
      parent: i32(),
      translation: [f32(), f32(), f32()],
      rotation: [f32(), f32(), f32(), f32()],
      scale: [f32(), f32(), f32()],
    });
  }
  const bindings = [];
  for (let i = 0; i < bindingCount; ++i) {
    bindings.push({ bone: u32(), inverseBind: Array.from({ length: 16 }, f32) });
  }
  const influences = [];
  for (let i = 0; i < vertexCount; ++i) {
    const joints = Array.from({ length: 8 }, u32);
    const weights = Array.from({ length: 8 }, f32);
    influences.push({ joints, weights });
  }
  const morphs = [];
  for (let i = 0; i < morphCount; ++i) {
    const name = str();
    const rest = f32();
    const deltaCount = u32();
    const deltas = [];
    for (let d = 0; d < deltaCount; ++d) {
      deltas.push({
        vertex: u32(),
        position: [f32(), f32(), f32()],
        normal: [f32(), f32(), f32()],
        tangent: [f32(), f32(), f32()],
      });
    }
    morphs.push({ name, rest, deltas });
  }
  const clips = [];
  for (let i = 0; i < clipCount; ++i) {
    const name = str();
    const duration = f32();
    const trackCount = u32();
    const tracks = [];
    for (let t = 0; t < trackCount; ++t) {
      const channel = u32(),
        target = u32(),
        interpolation = u32(),
        keys = u32();
      const stride = interpolation === 2 ? 3 : 1;
      const times = Array.from({ length: keys }, f32);
      const values = Array.from({ length: keys * stride * 4 }, f32);
      tracks.push({ channel, target, interpolation, times, values });
    }
    clips.push({ name, duration, tracks });
  }
  const tags = [];
  let living = null;
  const many = (count, each) => Array.from({ length: count }, each);
  // What livingChunk() in raysynapse/animation/pack.mjs wrote.
  const readLiving = (length) => {
    const end = pos + length;
    const expressions = many(u32(), () => ({ name: str(), shapes: many(u32(), () => [str(), f32()]), blink: f32(), gaze: f32(), speech: f32() }));
    const joints = many(u32(), () => [str(), u32()]);
    const gaze = u32() ? many(4, () => [f32(), f32()]) : null;
    const bodies = many(u32(), () => ({ bone: u32(), a: many(3, f32), b: many(3, f32), radius: f32() }));
    const chains = many(u32(), () => {
      const chain = { name: str(0), joints: many(u32(), () => ({ bone: u32(), stiffness: f32(), drag: f32(), gravity: f32(), radius: f32(), limit: f32(), down: many(3, f32) })) };
      Object.assign(chain, { bodies: many(u32(), u32), tip: many(3, f32) });
      const flags = u32();
      return Object.assign(chain, { shaped: !!(flags & 1), anchored: !!(flags & 2) });
    });
    assert.equal(pos, end, 'Invalid notes on the face and loose parts');
    return { expressions, joints, gaze, bodies, chains };
  };
  if (version >= 2) {
    const extCount = u32();
    for (let i = 0; i < extCount; ++i) {
      tags.push(String.fromCharCode(...bytes.subarray(pos, pos + 4)));
      pos += 4;
      assert(u32() >= 1, 'Invalid extension chunk version');
      assert.equal(u32() & ~1, 0, 'Unsupported extension chunk flags');
      // Read the length first: `pos += u32()` would use the offset from before the read.
      const length = u32();
      if (tags.at(-1) === 'LIFE') living = readLiving(length);
      else pos += length;
    }
  }
  const scene = decodeScenePack(bytes, pos);
  return { magic, version, requiredFeatures, toolRevision, bones, bindings, influences, morphs, clips, living, scene };
}
