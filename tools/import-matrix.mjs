// SPDX-License-Identifier: MIT
// Synthetic glTF 2.0 import support matrix: generates fixtures with @gltf-transform,
// runs the shared game importer (engine/animation/model.mjs) and viewer report
// (engine/animation/model-report.mjs foreseeLines), verifies decoded SCENE002/SKIN0002
// binary records against known values, and renders/checks docs/import-support.md.
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { Document, NodeIO } from '@gltf-transform/core';
import {
  ALL_EXTENSIONS,
  EXTMeshoptCompression,
  EXTTextureWebP,
  KHRDracoMeshCompression,
  KHRLightsPunctual,
  KHRMaterialsAnisotropy,
  KHRMaterialsClearcoat,
  KHRMaterialsEmissiveStrength,
  KHRMaterialsSheen,
  KHRMaterialsTransmission,
  KHRTextureBasisu,
  KHRTextureTransform,
} from '@gltf-transform/extensions';
import { compressTexture } from '@gltf-transform/functions';
import draco3d from 'draco3dgltf';
import { MeshoptDecoder, MeshoptEncoder } from 'meshoptimizer';
import { PNG } from 'pngjs';
import { LevelError, importLevel, levelFailure, levelReport } from '../engine/animation/level.mjs';
import { importModel } from '../engine/animation/model.mjs';
import {
  failure,
  foresee,
  foreseeLines,
  glbJson,
  NOTES,
  report,
} from '../engine/animation/model-report.mjs';
import { encodeKtx2, ensureBasisEncoder } from '../engine/assets/basis.mjs';
import { LOBE_TAG, LOBE_VERSION, readLobeChunk } from '../engine/assets/lobes.mjs';
import { packGlb } from '../examples/model-viewer/web/pack-glb.mjs';

export const SUPPORT_DOC_PATH = resolve(import.meta.dirname, '../docs/import-support.md');

class NodePngImageDecoder {
  constructor({ data }) {
    this.data = Buffer.from(data);
  }
  async decode() {
    const p = PNG.sync.read(this.data);
    return {
      image: {
        codedWidth: p.width,
        codedHeight: p.height,
        format: 'RGBA',
        allocationSize: () => p.data.byteLength,
        copyTo: (dst) => {
          new Uint8Array(dst.buffer, dst.byteOffset, dst.byteLength).set(p.data);
          return [{ offset: 0, stride: p.width * 4 }];
        },
        close() {},
      },
    };
  }
  close() {}
}

export function deriveGameStatus({ result, error }) {
  if (error) return 'Stopped by name';
  if (result.frozen) return 'Frozen with note';
  if ((result.dropped ?? []).length > 0) return 'Dropped with note';
  if ((result.leftOut ?? []).length > 0) return 'Listed, not drawn';
  return 'Supported';
}

// The status of the same file imported as a level (engine/animation/level.mjs). A level keeps
// lights and cameras, refuses skinned meshes and keeps animated nodes where they stand.
export function deriveLevelStatus({ levelResult, levelError }) {
  if (levelError) return 'Stopped by name';
  if (levelResult.models.some((m) => m.frozen)) return 'Frozen with note';
  if (levelResult.models.some((m) => m.dropped.length > 0)) return 'Dropped with note';
  if (levelResult.leftOut.length > 0) return 'Listed, not drawn';
  if (levelResult.notes.length > 0) return 'Stands still with note';
  return 'Supported';
}

export function deriveBrowserPreviewStatus({ viewerPack, viewerError }) {
  if (viewerError) return 'Stopped by name';
  if (viewerPack.report.status === 'compatible_with_warnings') return 'Preview with warning';
  return 'Supported';
}

export function assertFullReportParity(entryId, { foreseeResult, foreseeText, result, error, gameText }) {
  const viewerRefused = foreseeResult.refused.length > 0;
  assert.equal(
    viewerRefused,
    Boolean(error),
    `${entryId}: viewer foresee refusal (${viewerRefused}) disagrees with game importer (${Boolean(error)})`,
  );
  if (error) {
    assert.ok(foreseeText.length >= 2 && gameText.length >= 2, `${entryId}: expected refusal message and advice`);
    const normalizedGameText = gameText.map((line) => line.replace('could not be', 'cannot be'));
    assert.deepEqual(
      normalizedGameText,
      foreseeText,
      `${entryId}: viewer and game refusal sentences or advice disagree`,
    );
    return;
  }
  assert.deepEqual(
    foreseeResult.clips,
    result.clips,
    `${entryId}: clip list mismatch between viewer foresee and game importer`,
  );
  assert.deepEqual(
    foreseeResult.leftOut,
    result.leftOut,
    `${entryId}: leftOut mismatch between viewer foresee and game importer`,
  );
  const expectedNotes = [...(result.frozen ? ['manyJoints'] : []), ...(result.dropped ?? [])];
  assert.deepEqual(
    foreseeResult.notes,
    expectedNotes,
    `${entryId}: notes/dropped/frozen mismatch between viewer foresee and game importer`,
  );
  for (const key of expectedNotes) {
    const noteText = NOTES[key];
    assert.ok(
      foreseeText.some((line) => line.includes(noteText)),
      `${entryId}: viewer foreseeLines missing note '${key}'`,
    );
    const expectedGamePhrase =
      key === 'manyJoints' ? 'It stands still because its animation could not be used.' : noteText;
    assert.ok(
      gameText.some((line) => line.includes(expectedGamePhrase)),
      `${entryId}: game report missing note '${key}'`,
    );
  }
  for (const feature of result.leftOut) {
    assert.ok(
      foreseeText.some((line) => line.includes(feature)),
      `${entryId}: viewer foreseeLines missing leftOut '${feature}'`,
    );
    assert.ok(
      gameText.some((line) => line.includes(feature)),
      `${entryId}: game report missing leftOut '${feature}'`,
    );
  }
}

// Rows where a level differs from a model. Every other row has the game status.
export const EXPECTED_LEVEL = Object.freeze({
  'morph-targets-animated': 'Dropped with note',
  'skin-six-influences': 'Stopped by name',
  'skin-nine-influences': 'Stopped by name',
  cameras: 'Supported',
  'lights-punctual': 'Supported',
});

export const EXPECTED_BROWSER_PREVIEW = Object.freeze({
  'emissive-texture': 'Preview with warning',
  'emissive-texture-uv-mismatch': 'Preview with warning',
  'texture-transform': 'Supported',
  'texture-transform-mismatch': 'Stopped by name',
  'ktx2-etc1s': 'Supported',
  'ktx2-uastc': 'Supported',
  meshopt: 'Stopped by name',
  draco: 'Stopped by name',
  webp: 'Stopped by name',
  'multi-uv-selected': 'Preview with warning',
  'multi-uv-conflict': 'Stopped by name',
  'sparse-accessor': 'Supported',
  'morph-targets-animated': 'Preview with warning',
  'morph-targets-static': 'Preview with warning',
  'skin-six-influences': 'Preview with warning',
  'skin-nine-influences': 'Preview with warning',
  cameras: 'Preview with warning',
  'lights-punctual': 'Preview with warning',
  'emissive-strength': 'Supported',
  clearcoat: 'Preview with warning',
  'material-lobes': 'Supported',
  'unknown-required-extension': 'Stopped by name',
  'unknown-optional-extension': 'Preview with warning',
});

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
  // The extension table: the LOBE chunk (version 1) sets the material lobes, as the C++ reader
  // does. Other optional chunks are skipped and counted.
  const extensions = [];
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
      } else {
        assert.equal(flags & 1, 0, `Required extension '${tag}' v${chunkVersion} is not supported`);
        ++skippedOptionalExtensions;
      }
    }
  }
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
  if (version >= 2) {
    const extCount = u32();
    for (let i = 0; i < extCount; ++i) {
      pos += 4; // tag
      assert(u32() >= 1, 'Invalid extension chunk version');
      assert.equal(u32() & ~1, 0, 'Unsupported extension chunk flags');
      // Read the length first: `pos += u32()` would add it to the offset before the read.
      const length = u32();
      pos += length;
    }
  }
  const scene = decodeScenePack(bytes, pos);
  return { magic, version, requiredFeatures, toolRevision, bones, bindings, influences, morphs, clips, scene };
}

function makePng(width, height, paint) {
  const png = new PNG({ width, height });
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      const [r, g, b, a = 255] = paint(x, y, width, height);
      const i = (y * width + x) * 4;
      png.data[i] = r;
      png.data[i + 1] = g;
      png.data[i + 2] = b;
      png.data[i + 3] = a;
    }
  }
  return PNG.sync.write(png);
}

// Create a standard unit quad facing +Z with clean normals, UVs and indices.
function makeQuadDoc(materialName = 'Surface') {
  const doc = new Document();
  const buffer = doc.createBuffer();
  const acc = (type, arr) => doc.createAccessor().setBuffer(buffer).setType(type).setArray(arr);
  const material = doc
    .createMaterial(materialName)
    .setBaseColorFactor([1, 1, 1, 1])
    .setRoughnessFactor(0.6)
    .setMetallicFactor(0.0)
    .setDoubleSided(true);
  const prim = doc
    .createPrimitive()
    .setMaterial(material)
    .setAttribute('POSITION', acc('VEC3', new Float32Array([-0.6, -0.6, 0, 0.6, -0.6, 0, 0.6, 0.6, 0, -0.6, 0.6, 0])))
    .setAttribute('NORMAL', acc('VEC3', new Float32Array([0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1])))
    .setAttribute('TEXCOORD_0', acc('VEC2', new Float32Array([0, 1, 1, 1, 1, 0, 0, 0])))
    .setIndices(acc('SCALAR', new Uint16Array([0, 1, 2, 0, 2, 3])));
  const mesh = doc.createMesh('PanelMesh').addPrimitive(prim);
  const node = doc.createNode('Panel').setMesh(mesh);
  doc.createScene('Scene').addChild(node);
  return { doc, buffer, acc, material, prim, mesh, node };
}

function packGlbFromJsonAndBin(jsonObj, binBytes) {
  const jsonBuf = Buffer.from(JSON.stringify(jsonObj), 'utf8');
  const jsonPad = (4 - (jsonBuf.length % 4)) % 4;
  const jsonChunk = jsonPad ? Buffer.concat([jsonBuf, Buffer.alloc(jsonPad, 0x20)]) : jsonBuf;
  const binRaw = Buffer.from(binBytes);
  const binPad = (4 - (binRaw.length % 4)) % 4;
  const binChunk = binPad ? Buffer.concat([binRaw, Buffer.alloc(binPad, 0)]) : binRaw;
  const total = 12 + 8 + jsonChunk.length + 8 + binChunk.length;
  const out = Buffer.alloc(total);
  out.writeUInt32LE(0x46546c67, 0); // 'glTF'
  out.writeUInt32LE(2, 4);
  out.writeUInt32LE(total, 8);
  out.writeUInt32LE(jsonChunk.length, 12);
  out.writeUInt32LE(0x4e4f534a, 16); // 'JSON'
  jsonChunk.copy(out, 20);
  const binStart = 20 + jsonChunk.length;
  out.writeUInt32LE(binChunk.length, binStart);
  out.writeUInt32LE(0x004e4942, binStart + 4); // 'BIN\0'
  binChunk.copy(out, binStart + 8);
  return out;
}

async function createIO({ draco = false, meshopt = false } = {}) {
  const io = new NodeIO().registerExtensions(ALL_EXTENSIONS);
  await MeshoptDecoder.ready;
  io.registerDependencies({ 'meshopt.decoder': MeshoptDecoder });
  if (meshopt) {
    await MeshoptEncoder.ready;
    io.registerDependencies({ 'meshopt.encoder': MeshoptEncoder });
  }
  if (draco) {
    io.registerDependencies({
      'draco3d.decoder': await draco3d.createDecoderModule(),
      'draco3d.encoder': await draco3d.createEncoderModule(),
    });
  }
  return io;
}

// Each matrix entry defines:
//   id, feature, category, statusLabel, viewerAndGameBehavior, renderable, needsBasis,
//   buildGlb(dir) -> Promise<string glbPath>,
//   verify({ glbPath, outPath, glbBytes, result, error, foreseeResult, foreseeText, gameText })
export const IMPORT_MATRIX = [
  {
    id: 'emissive-texture',
    feature: 'Emissive texture (`emissiveTexture`, shared UV0)',
    status: 'Supported',
    behavior: 'Pattern packed into ORM alpha; linear colour stored in `emissiveFactor`. Both viewer and game note single-colour glow pattern.',
    renderable: true,
    async buildGlb(dir) {
      const { doc, material } = makeQuadDoc('GlowingPanel');
      material.setBaseColorFactor([0.06, 0.06, 0.09, 1]).setRoughnessFactor(0.85).setMetallicFactor(0);
      const glowPng = makePng(64, 64, (x, y) => {
        const border = x >= 6 && x < 58 && y >= 6 && y < 58 && (x < 12 || x >= 52 || y < 12 || y >= 52);
        const cross = (Math.abs(x - 31.5) < 5 && y >= 16 && y < 48) || (Math.abs(y - 31.5) < 5 && x >= 16 && x < 48);
        return border || cross ? [255, 190, 60, 255] : [0, 0, 0, 255];
      });
      const tex = doc.createTexture('GlowPattern').setMimeType('image/png').setImage(glowPng);
      material.setEmissiveTexture(tex).setEmissiveFactor([1, 1, 1]);
      const strength = doc.createExtension(KHRMaterialsEmissiveStrength).createEmissiveStrength().setEmissiveStrength(4);
      material.setExtension('KHR_materials_emissive_strength', strength);
      const file = join(dir, 'emissive-texture.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ outPath, result, foreseeResult, foreseeText, gameText }) {
      assert.equal(result.clips.length, 0);
      assert.deepEqual(result.dropped, []);
      assert.deepEqual(foreseeResult.notes, []);
      assert.ok(foreseeText.some((l) => /glow texture is kept as a pattern in one colour/i.test(l)));
      const pack = decodeScenePack(readFileSync(outPath));
      assert.equal(pack.magic, 'SCENE002');
      const mat = pack.materials[0];
      assert.ok(mat.emissive[0] > 3.5 && mat.emissive[1] > 1.5 && mat.emissive[2] < 0.5, 'Decoded emissive factor mismatch');
      assert.ok(mat.maps[2] >= 0, 'Expected packed ORM texture holding glow alpha');
      const orm = pack.textures[mat.maps[2]];
      assert.equal(orm.width, 64);
      const mip0 = orm.mips[0];
      // Corner (0,0) is dark (alpha=0); center (32,32) is lit cross (alpha=255).
      assert.equal(mip0[3], 0, 'Unlit corner must have alpha 0');
      assert.equal(mip0[(32 * 64 + 32) * 4 + 3], 255, 'Lit cross center must have alpha 255');
      assert.ok(gameText[0].includes('imported, 1 draw'));
    },
  },
  {
    id: 'emissive-texture-uv-mismatch',
    feature: 'Emissive texture (different UV set than base colour)',
    status: 'Dropped with note',
    behavior: 'Emissive map skipped and emission zeroed so glow never bleeds across the whole mesh; both viewer and game print the glow skip note.',
    renderable: false,
    async buildGlb(dir) {
      const { doc, acc, material, prim } = makeQuadDoc('MismatchGlow');
      prim.setAttribute('TEXCOORD_1', acc('VEC2', new Float32Array([0, 1, 1, 1, 1, 0, 0, 0])));
      const baseTex = doc.createTexture('Base').setMimeType('image/png').setImage(makePng(4, 4, () => [180, 180, 180, 255]));
      const glowTex = doc.createTexture('Glow').setMimeType('image/png').setImage(makePng(4, 4, () => [255, 80, 20, 255]));
      material.setBaseColorTexture(baseTex).getBaseColorTextureInfo().setTexCoord(0);
      material.setEmissiveTexture(glowTex).setEmissiveFactor([1, 1, 1]);
      material.getEmissiveTextureInfo().setTexCoord(1);
      const file = join(dir, 'emissive-texture-uv-mismatch.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ outPath, result, foreseeResult, foreseeText, gameText }) {
      assert.ok(result.dropped.includes('glow'));
      assert.ok(foreseeResult.notes.includes('glow'));
      assert.ok(foreseeText.some((l) => l.includes(NOTES.glow)));
      assert.ok(gameText.some((l) => l.includes(NOTES.glow)));
      const pack = decodeScenePack(readFileSync(outPath));
      assert.deepEqual(pack.materials[0].emissive, [0, 0, 0]);
    },
  },
  {
    id: 'texture-transform',
    feature: '`KHR_texture_transform` (shared offset, rotation, scale)',
    status: 'Supported',
    behavior: 'Baked into vertex UV0 during import (matching transform across all material maps).',
    renderable: true,
    async buildGlb(dir) {
      const { doc, material } = makeQuadDoc('Tiled');
      const checker = makePng(64, 64, (x, y) => {
        const right = x >= 32, bottom = y >= 32;
        if (!right && !bottom) return [230, 45, 45, 255]; // red
        if (right && !bottom) return [45, 210, 60, 255]; // green
        if (!right && bottom) return [45, 95, 235, 255]; // blue
        return [240, 215, 45, 255]; // yellow
      });
      const tex = doc.createTexture('Quadrants').setMimeType('image/png').setImage(checker);
      material.setBaseColorTexture(tex);
      const xform = doc
        .createExtension(KHRTextureTransform)
        .createTransform()
        .setOffset([0.25, 0.125])
        .setRotation(Math.PI / 4)
        .setScale([2, 2]);
      material.getBaseColorTextureInfo().setExtension('KHR_texture_transform', xform);
      const file = join(dir, 'texture-transform.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ outPath, result, foreseeResult, viewerPack }) {
      assert.deepEqual(result.dropped, []);
      assert.deepEqual(foreseeResult.refused, []);
      assert.deepEqual(foreseeResult.leftOut, []);
      const pack = decodeScenePack(readFileSync(outPath));
      const vPack = decodeScenePack(Buffer.from(viewerPack.bytes));
      // Original vertex (0, 1) -> u' = cos(45)*2*0 + sin(45)*2*1 + 0.25, v' = -sin(45)*2*0 + cos(45)*2*1 + 0.125
      const s = Math.SQRT2;
      const v0 = pack.vertices.find((v) => Math.abs(v.position[0] + 0.6) < 1e-4 && Math.abs(v.position[1] + 0.6) < 1e-4);
      const vv0 = vPack.vertices.find((v) => Math.abs(v.position[0] + 0.6) < 1e-4 && Math.abs(v.position[1] + 0.6) < 1e-4);
      assert.ok(v0 && vv0, 'Expected bottom-left vertex in both game and viewer packs');
      assert.ok(Math.abs(v0.uv[0] - (s + 0.25)) < 1e-4, `Transformed U mismatch: ${v0.uv[0]}`);
      assert.ok(Math.abs(v0.uv[1] - (s + 0.125)) < 1e-4, `Transformed V mismatch: ${v0.uv[1]}`);
      assert.ok(Math.abs(vv0.uv[0] - v0.uv[0]) < 1e-4 && Math.abs(vv0.uv[1] - v0.uv[1]) < 1e-4,
        `Viewer pack-glb.mjs rotated UV (${vv0.uv}) disagrees with game importer (${v0.uv})`);
    },
  },
  {
    id: 'texture-transform-mismatch',
    feature: '`KHR_texture_transform` (conflicting mappings across slots)',
    status: 'Stopped by name',
    behavior: 'Both viewer and game reject naming the material and conflicting texture mappings.',
    renderable: false,
    expectFailure: true,
    async buildGlb(dir) {
      const { doc, material } = makeQuadDoc('SplitMapping');
      const png = makePng(4, 4, () => [128, 128, 255, 255]);
      const a = doc.createTexture('Base').setMimeType('image/png').setImage(png);
      const n = doc.createTexture('Norm').setMimeType('image/png').setImage(png);
      const ext = doc.createExtension(KHRTextureTransform);
      material.setBaseColorTexture(a).getBaseColorTextureInfo().setExtension('KHR_texture_transform', ext.createTransform().setScale([2, 2]));
      material.setNormalTexture(n).getNormalTextureInfo().setExtension('KHR_texture_transform', ext.createTransform().setScale([4, 4]));
      const file = join(dir, 'texture-transform-mismatch.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ error, foreseeResult, foreseeText, gameText }) {
      assert.ok(error, 'Expected refusal');
      assert.match(error.message, /SplitMapping.*different texture mappings/i);
      assert.match(foreseeResult.refused[0], /SplitMapping.*different texture mappings/i);
      assert.deepEqual(
        gameText.map((l) => l.replace('could not be', 'cannot be')),
        foreseeText,
      );
    },
  },
  {
    id: 'ktx2-etc1s',
    feature: 'KTX2 (`KHR_texture_basisu`, Basis ETC1S, required)',
    status: 'Supported',
    behavior: 'Decoded out of the box via pinned Basis Universal Wasm transcoder without needing a PNG/JPEG fallback.',
    renderable: true,
    needsBasis: true,
    async buildGlb(dir) {
      const { doc, material } = makeQuadDoc('KtxEtc1s');
      const enc = await ensureBasisEncoder();
      const pixels = new Uint8Array(32 * 32 * 4);
      for (let y = 0; y < 32; ++y) {
        for (let x = 0; x < 32; ++x) {
          const o = (y * 32 + x) * 4;
          const stripe = ((x >> 3) + (y >> 3)) & 1;
          pixels[o] = stripe ? 40 : 220;
          pixels[o + 1] = stripe ? 180 : 220;
          pixels[o + 2] = stripe ? 200 : 220;
          pixels[o + 3] = 255;
        }
      }
      const ktx = encodeKtx2(enc, pixels, 32, 32, { uastc: false, srgb: true, mipGen: true });
      doc.createExtension(KHRTextureBasisu).setRequired(true);
      const tex = doc.createTexture('Etc1sAlbedo').setMimeType('image/ktx2').setImage(ktx);
      material.setBaseColorTexture(tex);
      const file = join(dir, 'ktx2-etc1s.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ outPath, result, foreseeResult }) {
      assert.deepEqual(result.dropped, []);
      assert.deepEqual(foreseeResult.refused, []);
      const pack = decodeScenePack(readFileSync(outPath));
      assert.equal(pack.textures.length, 1);
      const tex = pack.textures[0];
      assert.equal(tex.width, 32);
      assert.equal(tex.height, 32);
      assert.equal(tex.format, 1); // srgb8 in fast mode
      // Check decoded stripe colours within lossy ETC1S tolerance.
      const m = tex.mips[0];
      assert.ok(m[0] > 180 && m[1] > 180 && m[2] > 180, 'White tile mismatch');
      const o = (4 * 32 + 12) * 4;
      assert.ok(m[o] < 90 && m[o + 1] > 130 && m[o + 2] > 150, 'Teal tile mismatch');
    },
  },
  {
    id: 'ktx2-uastc',
    feature: 'KTX2 (`KHR_texture_basisu`, Basis UASTC, required)',
    status: 'Supported',
    behavior: 'Decoded out of the box via pinned Basis Universal Wasm transcoder without needing a PNG/JPEG fallback.',
    renderable: true,
    needsBasis: true,
    async buildGlb(dir) {
      const { doc, material } = makeQuadDoc('KtxUastc');
      const enc = await ensureBasisEncoder();
      const pixels = new Uint8Array(32 * 32 * 4);
      for (let y = 0; y < 32; ++y) {
        for (let x = 0; x < 32; ++x) {
          const o = (y * 32 + x) * 4;
          const stripe = ((x >> 3) + (y >> 3)) & 1;
          pixels[o] = stripe ? 235 : 30;
          pixels[o + 1] = stripe ? 145 : 40;
          pixels[o + 2] = stripe ? 30 : 60;
          pixels[o + 3] = 255;
        }
      }
      const ktx = encodeKtx2(enc, pixels, 32, 32, { uastc: true, srgb: true, mipGen: true });
      doc.createExtension(KHRTextureBasisu).setRequired(true);
      const tex = doc.createTexture('UastcAlbedo').setMimeType('image/ktx2').setImage(ktx);
      material.setBaseColorTexture(tex);
      const file = join(dir, 'ktx2-uastc.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ outPath, result, foreseeResult }) {
      assert.deepEqual(result.dropped, []);
      assert.deepEqual(foreseeResult.refused, []);
      const pack = decodeScenePack(readFileSync(outPath));
      assert.equal(pack.textures.length, 1);
      const tex = pack.textures[0];
      assert.equal(tex.width, 32);
      assert.equal(tex.height, 32);
      assert.equal(tex.format, 1);
      const m = tex.mips[0];
      assert.ok(m[0] < 60 && m[1] < 70 && m[2] < 90, 'Dark tile mismatch');
      const o = (4 * 32 + 12) * 4;
      assert.ok(m[o] > 200 && m[o + 1] > 120 && m[o + 2] < 60, 'Amber tile mismatch');
    },
  },
  {
    id: 'meshopt',
    feature: 'Meshopt (`EXT_meshopt_compression`)',
    status: 'Supported',
    behavior: 'Decoded via `meshoptimizer` during import; geometry matches source vertices and indices.',
    renderable: true,
    async buildGlb(dir) {
      const { doc, material } = makeQuadDoc('MeshoptMat');
      material.setBaseColorFactor([0.2, 0.75, 0.45, 1]);
      doc.createExtension(EXTMeshoptCompression).setRequired(true);
      const io = await createIO({ meshopt: true });
      const file = join(dir, 'meshopt.glb');
      await io.write(file, doc);
      assert.ok(glbJson(readFileSync(file)).extensionsRequired?.includes('EXT_meshopt_compression'));
      return file;
    },
    verify({ outPath, result, foreseeResult }) {
      assert.deepEqual(result.dropped, []);
      assert.deepEqual(foreseeResult.refused, []);
      const pack = decodeScenePack(readFileSync(outPath));
      assert.equal(pack.vertices.length, 4);
      assert.equal(pack.indices.length, 6);
      assert.ok(Math.abs(pack.materials[0].base[1] - 0.75) < 1e-5);
    },
  },
  {
    id: 'draco',
    feature: 'Draco (`KHR_draco_mesh_compression`)',
    status: 'Supported',
    behavior: 'Decoded via `draco3dgltf` during import; geometry matches source bounds and face count.',
    renderable: true,
    async buildGlb(dir) {
      const { doc, material } = makeQuadDoc('DracoMat');
      material.setBaseColorFactor([0.3, 0.45, 0.9, 1]);
      doc.createExtension(KHRDracoMeshCompression).setRequired(true);
      const io = await createIO({ draco: true });
      const file = join(dir, 'draco.glb');
      await io.write(file, doc);
      assert.ok(glbJson(readFileSync(file)).extensionsRequired?.includes('KHR_draco_mesh_compression'));
      return file;
    },
    verify({ outPath, result, foreseeResult }) {
      assert.deepEqual(result.dropped, []);
      assert.deepEqual(foreseeResult.refused, []);
      const pack = decodeScenePack(readFileSync(outPath));
      assert.equal(pack.indices.length, 6);
      assert.ok(Math.abs(pack.draws[0].min[0] + 0.6) < 0.01 && Math.abs(pack.draws[0].max[0] - 0.6) < 0.01);
    },
  },
  {
    id: 'webp',
    feature: 'WebP (`EXT_texture_webp`, required)',
    status: 'Supported',
    behavior: 'Decoded during import and written to standard pack mip chains without a PNG/JPEG fallback.',
    renderable: true,
    async buildGlb(dir) {
      const { doc, material } = makeQuadDoc('WebpMat');
      const png = makePng(16, 16, (x, y) => (x < 8 ? [220, 60, 170, 255] : [60, 200, 190, 255]));
      const tex = doc.createTexture('WebpAlbedo').setMimeType('image/png').setImage(png);
      doc.createExtension(EXTTextureWebP).setRequired(true);
      await compressTexture(tex, { targetFormat: 'webp', lossless: true });
      material.setBaseColorTexture(tex);
      const file = join(dir, 'webp.glb');
      await (await createIO()).write(file, doc);
      assert.equal(glbJson(readFileSync(file)).images[0].mimeType, 'image/webp');
      return file;
    },
    verify({ outPath, result, foreseeResult }) {
      assert.deepEqual(result.dropped, []);
      assert.deepEqual(foreseeResult.refused, []);
      const pack = decodeScenePack(readFileSync(outPath));
      const m = pack.textures[0].mips[0];
      const closeRgb = (actual, expected) =>
        actual.every((v, i) => Math.abs(v - expected[i]) <= 6);
      assert.ok(closeRgb([...m.subarray(0, 4)], [220, 60, 170, 255]), `Left WebP pixel mismatch: ${[...m.subarray(0, 4)]}`);
      const right = (4 * 16 + 12) * 4;
      assert.ok(closeRgb([...m.subarray(right, right + 4)], [60, 200, 190, 255]), `Right WebP pixel mismatch: ${[...m.subarray(right, right + 4)]}`);
    },
  },
  {
    id: 'multi-uv-selected',
    feature: 'Multiple UV sets (all material maps on `TEXCOORD_1`, `TEXCOORD_0` unused)',
    status: 'Listed, not drawn',
    behavior: 'Keeps `TEXCOORD_1` as UV0; both viewer and game list `extra UV maps` as not shown so unused sets are never silently dropped.',
    renderable: true,
    async buildGlb(dir) {
      const { doc, acc, material, prim } = makeQuadDoc('SecondUv');
      prim.setAttribute('TEXCOORD_0', acc('VEC2', new Float32Array([0, 0, 0, 0, 0, 0, 0, 0])));
      prim.setAttribute('TEXCOORD_1', acc('VEC2', new Float32Array([0.1, 0.9, 0.9, 0.9, 0.9, 0.1, 0.1, 0.1])));
      const tex = doc.createTexture('SecondMap').setMimeType('image/png').setImage(makePng(8, 8, (x) => (x < 4 ? [240, 200, 50, 255] : [40, 90, 200, 255])));
      material.setBaseColorTexture(tex).getBaseColorTextureInfo().setTexCoord(1);
      const file = join(dir, 'multi-uv-selected.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ outPath, result, foreseeResult, foreseeText, gameText }) {
      assert.deepEqual(result.leftOut, ['extra UV maps']);
      assert.deepEqual(foreseeResult.leftOut, ['extra UV maps']);
      assert.ok(foreseeText.some((l) => l.includes('extra UV maps')));
      assert.ok(gameText.some((l) => l.includes('extra UV maps')));
      const pack = decodeScenePack(readFileSync(outPath));
      const v0 = pack.vertices.find((v) => Math.abs(v.position[0] + 0.6) < 1e-4 && Math.abs(v.position[1] + 0.6) < 1e-4);
      assert.ok(Math.abs(v0.uv[0] - 0.1) < 1e-4 && Math.abs(v0.uv[1] - 0.9) < 1e-4, 'Did not keep TEXCOORD_1');
    },
  },
  {
    id: 'multi-uv-conflict',
    feature: 'Multiple UV sets (base colour on `TEXCOORD_0`, normal on `TEXCOORD_1`)',
    status: 'Stopped by name',
    behavior: 'Both viewer and game reject naming `TEXCOORD_0` and `TEXCOORD_1` and ask to bake to one UV set.',
    renderable: false,
    expectFailure: true,
    async buildGlb(dir) {
      const { doc, acc, material, prim } = makeQuadDoc('ConflictUv');
      prim.setAttribute('TEXCOORD_1', acc('VEC2', new Float32Array([0, 1, 1, 1, 1, 0, 0, 0])));
      const img = makePng(4, 4, () => [128, 128, 255, 255]);
      material.setBaseColorTexture(doc.createTexture('Base').setMimeType('image/png').setImage(img)).getBaseColorTextureInfo().setTexCoord(0);
      material.setNormalTexture(doc.createTexture('Norm').setMimeType('image/png').setImage(img)).getNormalTextureInfo().setTexCoord(1);
      const file = join(dir, 'multi-uv-conflict.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ error, foreseeResult, foreseeText, gameText }) {
      assert.ok(error, 'Expected refusal');
      assert.match(error.message, /TEXCOORD_0.*TEXCOORD_1/);
      assert.match(foreseeResult.refused[0], /TEXCOORD_0.*TEXCOORD_1/);
      assert.deepEqual(
        gameText.map((l) => l.replace('could not be', 'cannot be')),
        foreseeText,
      );
    },
  },
  {
    id: 'sparse-accessor',
    feature: 'Sparse accessors (`accessor.sparse` position override)',
    status: 'Supported',
    behavior: 'Sparse overrides applied during decode; packed vertices match the overridden coordinates.',
    renderable: true,
    async buildGlb(dir) {
      const { doc, material } = makeQuadDoc('SparseMat');
      material.setBaseColorFactor([0.85, 0.55, 0.25, 1]);
      const io = await createIO();
      const jsonDoc = await io.writeJSON(doc);
      // Append sparse index (uint16 [1]) and value (vec3 [1.1, -0.6, 0.25]) to buffer 0.
      const binKey = Object.keys(jsonDoc.resources)[0];
      const orig = Buffer.from(jsonDoc.resources[binKey]);
      const pad = (4 - (orig.length % 4)) % 4;
      const idxBuf = Buffer.alloc(4);
      idxBuf.writeUInt16LE(1, 0);
      const valBuf = Buffer.alloc(12);
      valBuf.writeFloatLE(1.1, 0);
      valBuf.writeFloatLE(-0.6, 4);
      valBuf.writeFloatLE(0.25, 8);
      const merged = Buffer.concat([orig, Buffer.alloc(pad), idxBuf, valBuf]);
      const idxOffset = orig.length + pad;
      const valOffset = idxOffset + 4;
      jsonDoc.resources[binKey] = new Uint8Array(merged);
      jsonDoc.json.buffers[0].byteLength = merged.length;
      const idxView = jsonDoc.json.bufferViews.length;
      jsonDoc.json.bufferViews.push({ buffer: 0, byteOffset: idxOffset, byteLength: 2 });
      const valView = jsonDoc.json.bufferViews.length;
      jsonDoc.json.bufferViews.push({ buffer: 0, byteOffset: valOffset, byteLength: 12 });
      const posIdx = jsonDoc.json.meshes[0].primitives[0].attributes.POSITION;
      jsonDoc.json.accessors[posIdx].max = [1.1, 0.6, 0.25];
      jsonDoc.json.accessors[posIdx].sparse = {
        count: 1,
        indices: { bufferView: idxView, byteOffset: 0, componentType: 5123 },
        values: { bufferView: valView, byteOffset: 0 },
      };
      delete jsonDoc.json.buffers[0].uri;
      const glb = packGlbFromJsonAndBin(jsonDoc.json, merged);
      const file = join(dir, 'sparse-accessor.glb');
      writeFileSync(file, glb);
      return file;
    },
    verify({ outPath, result, foreseeResult }) {
      assert.deepEqual(result.dropped, []);
      assert.deepEqual(foreseeResult.refused, []);
      const pack = decodeScenePack(readFileSync(outPath));
      const moved = pack.vertices.find((v) => Math.abs(v.position[0] - 1.1) < 1e-4 && Math.abs(v.position[2] - 0.25) < 1e-4);
      assert.ok(moved, 'Sparse position override [1.1, -0.6, 0.25] missing in decoded pack');
    },
  },
  {
    id: 'morph-targets-animated',
    feature: 'Morph targets (animated with weight clip)',
    status: 'Supported',
    behavior: 'Compiled to `SKIN0002` rig preserving morph target names, rest weights, sparse deltas and weight tracks.',
    renderable: true,
    async buildGlb(dir) {
      const { doc, acc, material, prim, node } = makeQuadDoc('MorphMat');
      material.setBaseColorFactor([0.2, 0.8, 0.6, 1]);
      const target = doc
        .createPrimitiveTarget('Raise')
        .setAttribute('POSITION', acc('VEC3', new Float32Array([0, 0, 0, 0, 0, 0, 0, 0.4, 0, 0, 0.4, 0])));
      prim.addTarget(target);
      node.setWeights([0]);
      const times = acc('SCALAR', new Float32Array([0, 1]));
      const vals = acc('SCALAR', new Float32Array([0, 1]));
      const sampler = doc.createAnimationSampler().setInput(times).setOutput(vals);
      doc
        .createAnimation('Lift')
        .addSampler(sampler)
        .addChannel(doc.createAnimationChannel().setTargetNode(node).setTargetPath('weights').setSampler(sampler));
      const file = join(dir, 'morph-targets-animated.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ outPath, result, foreseeResult }) {
      assert.deepEqual(result.clips, ['Lift']);
      assert.deepEqual(foreseeResult.clips, ['Lift']);
      const rig = decodeRigPack(readFileSync(outPath));
      assert.equal(rig.magic, 'SKIN0002');
      assert.equal(rig.morphs.length, 1);
      assert.equal(rig.morphs[0].name, 'Raise');
      assert.equal(rig.morphs[0].deltas.length, 2);
      assert.ok(Math.abs(rig.morphs[0].deltas[0].position[1] - 0.4) < 1e-5);
      assert.equal(rig.clips[0].name, 'Lift');
    },
  },
  {
    id: 'morph-targets-static',
    feature: 'Morph targets (static, no animation)',
    status: 'Dropped with note',
    behavior: 'Imports base mesh as `SCENE002`; both viewer and game note that shape keys need animation.',
    renderable: false,
    async buildGlb(dir) {
      const { doc, acc, prim } = makeQuadDoc('StaticMorph');
      prim.addTarget(
        doc
          .createPrimitiveTarget('Stretch')
          .setAttribute('POSITION', acc('VEC3', new Float32Array([0, 0, 0, 0, 0, 0, 0, 0.25, 0, 0, 0.25, 0]))),
      );
      const file = join(dir, 'morph-targets-static.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ outPath, result, foreseeResult, foreseeText, gameText }) {
      assert.ok(result.dropped.includes('shapes'));
      assert.ok(foreseeResult.notes.includes('shapes'));
      assert.ok(foreseeText.some((l) => l.includes(NOTES.shapes)));
      assert.ok(gameText.some((l) => l.includes(NOTES.shapes)));
      assert.equal(decodeScenePack(readFileSync(outPath)).magic, 'SCENE002');
    },
  },
  {
    id: 'skin-six-influences',
    feature: 'Skins with >4 influences (6 influences via `JOINTS_0` + `JOINTS_1`)',
    status: 'Supported',
    behavior: 'Compiled to `SKIN0002` preserving up to 8 sorted, normalized influences per vertex.',
    renderable: true,
    async buildGlb(dir) {
      const { doc, acc, material, prim, node } = makeQuadDoc('SixBone');
      material.setBaseColorFactor([0.85, 0.35, 0.55, 1]);
      const scene = doc.getRoot().listScenes()[0];
      const joints = Array.from({ length: 6 }, (_, i) => doc.createNode(`Bone${i}`));
      scene.addChild(joints[0]);
      for (let i = 1; i < 6; ++i) joints[i - 1].addChild(joints[i]);
      const skin = doc.createSkin('SixSkin');
      for (const j of joints) skin.addJoint(j);
      node.setSkin(skin);
      // 6 non-zero influences per vertex: weights [0.30, 0.25, 0.20, 0.10] + [0.10, 0.05, 0, 0] = 1.00
      const j0 = [], w0 = [], j1 = [], w1 = [];
      for (let v = 0; v < 4; ++v) {
        j0.push(0, 1, 2, 3);
        w0.push(0.3, 0.25, 0.2, 0.1);
        j1.push(4, 5, 0, 0);
        w1.push(0.1, 0.05, 0, 0);
      }
      prim.setAttribute('JOINTS_0', acc('VEC4', new Uint8Array(j0)));
      prim.setAttribute('WEIGHTS_0', acc('VEC4', new Float32Array(w0)));
      prim.setAttribute('JOINTS_1', acc('VEC4', new Uint8Array(j1)));
      prim.setAttribute('WEIGHTS_1', acc('VEC4', new Float32Array(w1)));
      const times = acc('SCALAR', new Float32Array([0, 1]));
      const vals = acc('VEC3', new Float32Array([0, 0, 0, 0, 0.2, 0]));
      const sampler = doc.createAnimationSampler().setInput(times).setOutput(vals);
      doc
        .createAnimation('Sway')
        .addSampler(sampler)
        .addChannel(doc.createAnimationChannel().setTargetNode(joints[0]).setTargetPath('translation').setSampler(sampler));
      const file = join(dir, 'skin-six-influences.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ outPath, result, foreseeResult }) {
      assert.deepEqual(result.clips, ['Sway']);
      assert.deepEqual(foreseeResult.clips, ['Sway']);
      const rig = decodeRigPack(readFileSync(outPath));
      assert.equal(rig.magic, 'SKIN0002');
      assert.equal(rig.bindings.length, 6);
      const inf = rig.influences[0];
      const expectedWeights = [0.3, 0.25, 0.2, 0.1, 0.1, 0.05, 0, 0];
      for (let k = 0; k < 8; ++k) {
        assert.ok(Math.abs(inf.weights[k] - expectedWeights[k]) < 1e-5, `Influence weight ${k} mismatch`);
      }
      // Verify 6 distinct bindings are kept.
      assert.equal(new Set(inf.joints.slice(0, 6)).size, 6);
    },
  },
  {
    id: 'skin-nine-influences',
    feature: 'Skins with >8 influences (`JOINTS_0..2`, animated)',
    status: 'Frozen with note',
    behavior: 'Falls back to rest pose `SCENE002`; both viewer and game name the 8-influence limit.',
    renderable: false,
    async buildGlb(dir) {
      const { doc, acc, prim, node } = makeQuadDoc('NineBone');
      const scene = doc.getRoot().listScenes()[0];
      const joint = doc.createNode('Root');
      scene.addChild(joint);
      node.setSkin(doc.createSkin('NineSkin').addJoint(joint));
      for (let set = 0; set < 3; ++set) {
        prim.setAttribute(`JOINTS_${set}`, acc('VEC4', new Uint8Array(16)));
        prim.setAttribute(`WEIGHTS_${set}`, acc('VEC4', new Float32Array(Array(16).fill(1 / 12))));
      }
      const times = acc('SCALAR', new Float32Array([0, 1]));
      const vals = acc('VEC3', new Float32Array([0, 0, 0, 0, 0.5, 0]));
      const sampler = doc.createAnimationSampler().setInput(times).setOutput(vals);
      doc
        .createAnimation('Move')
        .addSampler(sampler)
        .addChannel(doc.createAnimationChannel().setTargetNode(joint).setTargetPath('translation').setSampler(sampler));
      const file = join(dir, 'skin-nine-influences.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ outPath, result, foreseeResult, foreseeText, gameText }) {
      assert.deepEqual(result.clips, []);
      assert.deepEqual(foreseeResult.clips, []);
      assert.match(result.frozen, /eight influences/i);
      assert.ok(foreseeResult.notes.includes('manyJoints'));
      assert.ok(foreseeText.some((l) => /eight influences/i.test(l)));
      assert.ok(gameText.some((l) => /eight influences/i.test(l)));
      assert.equal(decodeScenePack(readFileSync(outPath)).magic, 'SCENE002');
    },
  },
  {
    id: 'cameras',
    feature: 'Cameras (glTF perspective camera node)',
    status: 'Listed, not drawn',
    behavior: 'Mesh imports cleanly; both viewer and game list `cameras` as not shown in the compiled pack.',
    renderable: false,
    async buildGlb(dir) {
      const { doc } = makeQuadDoc('WithCam');
      const cam = doc.createCamera('Shot').setType('perspective').setYFov(0.8).setZNear(0.1).setZFar(50);
      doc.getRoot().listScenes()[0].addChild(doc.createNode('CamNode').setTranslation([0, 0, 3]).setCamera(cam));
      const file = join(dir, 'cameras.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ result, foreseeResult, foreseeText, gameText }) {
      assert.deepEqual(result.leftOut, ['cameras']);
      assert.deepEqual(foreseeResult.leftOut, ['cameras']);
      assert.ok(foreseeText.some((l) => l.includes('cameras')));
      assert.ok(gameText.some((l) => l.includes('cameras')));
    },
  },
  {
    id: 'lights-punctual',
    feature: '`KHR_lights_punctual`',
    status: 'Listed, not drawn',
    behavior: 'Mesh imports cleanly; both viewer and game list `lights` as not shown.',
    renderable: false,
    async buildGlb(dir) {
      const { doc } = makeQuadDoc('WithLight');
      const light = doc.createExtension(KHRLightsPunctual).createLight('Key').setType('point').setIntensity(10);
      doc.getRoot().listScenes()[0].addChild(doc.createNode('Lamp').setExtension('KHR_lights_punctual', light));
      const file = join(dir, 'lights-punctual.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ result, foreseeResult, foreseeText, gameText }) {
      assert.deepEqual(result.leftOut, ['lights']);
      assert.deepEqual(foreseeResult.leftOut, ['lights']);
      assert.ok(foreseeText.some((l) => l.includes('lights')));
      assert.ok(gameText.some((l) => l.includes('lights')));
    },
  },
  {
    id: 'emissive-strength',
    feature: '`KHR_materials_emissive_strength`',
    status: 'Supported',
    behavior: 'Multiplies `emissiveFactor` into linear HDR radiance stored in the pack.',
    renderable: true,
    async buildGlb(dir) {
      const { doc, material } = makeQuadDoc('BrightLamp');
      material.setBaseColorFactor([0.1, 0.1, 0.1, 1]).setEmissiveFactor([1, 0.25, 0]);
      material.setExtension(
        'KHR_materials_emissive_strength',
        doc.createExtension(KHRMaterialsEmissiveStrength).createEmissiveStrength().setEmissiveStrength(6),
      );
      const file = join(dir, 'emissive-strength.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ outPath, result, foreseeResult }) {
      assert.deepEqual(result.leftOut, []);
      assert.deepEqual(foreseeResult.leftOut, []);
      const pack = decodeScenePack(readFileSync(outPath));
      const e = pack.materials[0].emissive;
      assert.ok(Math.abs(e[0] - 6) < 1e-4 && Math.abs(e[1] - 1.5) < 1e-4 && Math.abs(e[2]) < 1e-4);
    },
  },
  {
    id: 'clearcoat',
    feature: '`KHR_materials_clearcoat`',
    status: 'Listed, not drawn',
    behavior: 'Base PBR imports cleanly; both viewer and game list `clear coat` as not shown (scalar coat is available through material sidecars).',
    renderable: false,
    async buildGlb(dir) {
      const { doc, material } = makeQuadDoc('CoatPanel');
      material.setExtension(
        'KHR_materials_clearcoat',
        doc.createExtension(KHRMaterialsClearcoat).createClearcoat().setClearcoatFactor(0.8),
      );
      const file = join(dir, 'clearcoat.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ result, foreseeResult, foreseeText, gameText }) {
      assert.deepEqual(result.leftOut, ['clear coat']);
      assert.deepEqual(foreseeResult.leftOut, ['clear coat']);
      assert.ok(foreseeText.some((l) => l.includes('clear coat')));
      assert.ok(gameText.some((l) => l.includes('clear coat')));
    },
  },
  {
    id: 'material-lobes',
    feature: '`KHR_materials_transmission`, `KHR_materials_sheen`, `KHR_materials_anisotropy`',
    status: 'Supported',
    behavior: 'Drawn with `Quality::lobes`: both importers write the same optional `LOBE` chunk (version 1) in the `SCENE002` extension table, and a reader without it draws the base material.',
    renderable: true,
    async buildGlb(dir) {
      const { doc, material } = makeQuadDoc('LobesPanel');
      material.setExtension('KHR_materials_transmission', doc.createExtension(KHRMaterialsTransmission).createTransmission().setTransmissionFactor(0.7));
      material.setExtension('KHR_materials_sheen', doc.createExtension(KHRMaterialsSheen).createSheen().setSheenRoughnessFactor(0.4));
      material.setExtension('KHR_materials_anisotropy', doc.createExtension(KHRMaterialsAnisotropy).createAnisotropy().setAnisotropyStrength(0.6));
      const file = join(dir, 'material-lobes.glb');
      await (await createIO()).write(file, doc);
      return file;
    },
    verify({ outPath, result, foreseeResult, viewerPack }) {
      assert.deepEqual(result.leftOut, []);
      assert.deepEqual(foreseeResult.leftOut, []);
      for (const bytes of [readFileSync(outPath), Buffer.from(viewerPack.bytes)]) {
        const pack = decodeScenePack(bytes);
        assert.deepEqual(pack.extensions.map(({ tag, version, flags }) => [tag, version, flags]), [['LOBE', 1, 0]]);
        assert.equal(pack.skippedOptionalExtensions, 0);
        const lobes = pack.materials[0].lobes;
        assert.ok(Math.abs(lobes.transmission - 0.7) < 1e-6 && Math.abs(lobes.sheenRoughness - 0.4) < 1e-6 &&
          Math.abs(lobes.anisotropy - 0.6) < 1e-6, JSON.stringify(lobes));
      }
    },
  },
  {
    id: 'unknown-required-extension',
    feature: 'Unknown required extension (`VENDOR_unknown_required`)',
    status: 'Stopped by name',
    behavior: 'Both viewer and game reject the file naming `VENDOR_unknown_required`.',
    renderable: false,
    expectFailure: true,
    async buildGlb(dir) {
      const { doc } = makeQuadDoc('ReqExt');
      const io = await createIO();
      const jsonDoc = await io.writeJSON(doc);
      const binKey = Object.keys(jsonDoc.resources)[0];
      delete jsonDoc.json.buffers[0].uri;
      jsonDoc.json.extensionsUsed = ['VENDOR_unknown_required'];
      jsonDoc.json.extensionsRequired = ['VENDOR_unknown_required'];
      const file = join(dir, 'unknown-required.glb');
      writeFileSync(file, packGlbFromJsonAndBin(jsonDoc.json, jsonDoc.resources[binKey]));
      return file;
    },
    verify({ error, foreseeResult, foreseeText, gameText }) {
      assert.ok(error, 'Expected refusal');
      assert.match(error.message, /VENDOR_unknown_required/);
      assert.match(foreseeResult.refused[0], /VENDOR_unknown_required/);
      assert.deepEqual(
        gameText.map((l) => l.replace('could not be', 'cannot be')),
        foreseeText,
      );
    },
  },
  {
    id: 'unknown-optional-extension',
    feature: 'Unknown optional extension (`VENDOR_unknown_optional`)',
    status: 'Listed, not drawn',
    behavior: 'Mesh imports cleanly; both viewer and game list `VENDOR_unknown_optional` by name as not shown (never silently dropped).',
    renderable: false,
    async buildGlb(dir) {
      const { doc } = makeQuadDoc('OptExt');
      const io = await createIO();
      const jsonDoc = await io.writeJSON(doc);
      const binKey = Object.keys(jsonDoc.resources)[0];
      delete jsonDoc.json.buffers[0].uri;
      jsonDoc.json.extensionsUsed = ['VENDOR_unknown_optional'];
      const file = join(dir, 'unknown-optional.glb');
      writeFileSync(file, packGlbFromJsonAndBin(jsonDoc.json, jsonDoc.resources[binKey]));
      return file;
    },
    verify({ result, foreseeResult, foreseeText, gameText }) {
      assert.deepEqual(result.leftOut, ['VENDOR_unknown_optional']);
      assert.deepEqual(foreseeResult.leftOut, ['VENDOR_unknown_optional']);
      assert.ok(foreseeText.some((l) => l.includes('VENDOR_unknown_optional')));
      assert.ok(gameText.some((l) => l.includes('VENDOR_unknown_optional')));
    },
  },
];

export function assertPackBytesEqual(entryId, gameBytes, viewerBytes) {
  const a = Buffer.isBuffer(gameBytes) ? gameBytes : Buffer.from(gameBytes);
  const b = Buffer.isBuffer(viewerBytes) ? viewerBytes : Buffer.from(viewerBytes);
  if (a.equals(b)) return;
  const limit = Math.min(a.length, b.length);
  let diffAt = limit;
  for (let i = 0; i < limit; ++i) {
    if (a[i] !== b[i]) {
      diffAt = i;
      break;
    }
  }
  assert.fail(
    `${entryId}: browser viewer pack-glb.mjs (${b.length} B) differs from game importer (${a.length} B) at byte ${diffAt}`,
  );
}

export async function runMatrixEntry(entry, dir) {
  const glbPath = await entry.buildGlb(dir);
  const glbBytes = readFileSync(glbPath);
  const json = glbJson(glbBytes);
  assert.ok(json, `Failed to parse GLB JSON for ${entry.id}`);
  const displayName = `${entry.id}.glb`;
  const foreseeResult = foresee(json);
  const foreseeText = foreseeLines(displayName, json);
  const outPath = join(dir, `${entry.id}.pack`);
  let result = null;
  let error = null;
  try {
    result = await importModel(glbPath, outPath);
  } catch (err) {
    error = err;
  }
  const gameText = error ? failure(displayName, error) : report(displayName, result);
  if (entry.expectFailure) {
    assert.ok(error, `${entry.id}: expected importModel to reject`);
  } else {
    assert.ifError(error);
  }

  // Run the browser model viewer's own drop packer (pack-glb.mjs) on the exact same GLB bytes (I6).
  const ab = glbBytes.buffer.slice(glbBytes.byteOffset, glbBytes.byteOffset + glbBytes.byteLength);
  let viewerPack = null;
  let viewerError = null;
  const prevDecoder = globalThis.ImageDecoder;
  if (typeof globalThis.ImageDecoder !== 'function') globalThis.ImageDecoder = NodePngImageDecoder;
  try {
    viewerPack = await packGlb(ab);
  } catch (err) {
    viewerError = err;
  } finally {
    if (prevDecoder === undefined) delete globalThis.ImageDecoder;
    else globalThis.ImageDecoder = prevDecoder;
  }

  // Derive both statuses from the actual runtime outcomes and verify against the matrix (I5, I6).
  const derivedStatus = deriveGameStatus({ result, error });
  assert.equal(
    derivedStatus,
    entry.status,
    `${entry.id}: derived game status '${derivedStatus}' disagrees with matrix entry '${entry.status}'`,
  );
  const derivedBrowserPreview = deriveBrowserPreviewStatus({ viewerPack, viewerError });
  const expectedBrowserPreview = EXPECTED_BROWSER_PREVIEW[entry.id];
  assert.equal(
    derivedBrowserPreview,
    expectedBrowserPreview,
    `${entry.id}: derived browser viewer status '${derivedBrowserPreview}' disagrees with expected '${expectedBrowserPreview}'`,
  );

  // The same file as a level. Lights and cameras are kept there.
  let levelResult = null;
  let levelError = null;
  try {
    levelResult = await importLevel(glbPath, join(dir, `${entry.id}.level`), { name: displayName });
  } catch (err) {
    levelError = err;
  }
  if (levelError && !(levelError instanceof LevelError)) throw levelError;
  const derivedLevel = deriveLevelStatus({ levelResult, levelError });
  assert.equal(
    derivedLevel,
    EXPECTED_LEVEL[entry.id] ?? derivedStatus,
    `${entry.id}: derived level status '${derivedLevel}' disagrees with expected '${EXPECTED_LEVEL[entry.id] ?? derivedStatus}'`,
  );
  const levelText = levelError ? levelFailure(displayName, levelError) : levelReport(displayName, levelResult);
  if (levelError) assert.match(levelText[0], new RegExp(displayName.replaceAll('.', '\\.')), `${entry.id}: the level refusal names the file`);

  // Full viewer ("In a game") vs game importer report parity (I6).
  assertFullReportParity(entry.id, { foreseeResult, foreseeText, result, error, gameText });

  // For every row marked Supported in both game and browser viewer, assert byte-identical packs (m-new-1).
  if (derivedStatus === 'Supported' && derivedBrowserPreview === 'Supported') {
    assertPackBytesEqual(entry.id, readFileSync(outPath), viewerPack.bytes);
  }

  entry.verify({
    glbPath,
    outPath,
    glbBytes,
    result,
    error,
    foreseeResult,
    foreseeText,
    gameText,
    viewerPack,
    viewerError,
    derivedStatus,
    derivedBrowserPreview,
    levelResult,
    levelError,
    levelText,
    derivedLevel,
  });
  return {
    glbPath,
    outPath,
    glbBytes,
    result,
    error,
    foreseeResult,
    foreseeText,
    gameText,
    viewerPack,
    viewerError,
    derivedStatus,
    derivedBrowserPreview,
    levelResult,
    levelError,
    levelText,
    derivedLevel,
  };
}

export function renderSupportMarkdown(measured = null) {
  const lines = [
    '# glTF 2.0 Import Support Matrix',
    '',
    '<!-- Generated by tools/import-matrix.mjs and verified by tools/import-matrix.test.mjs. Do not edit the table by hand. -->',
    '',
    'Every row below is generated as a real `.glb` fixture using `@gltf-transform`, compiled through the shared game importer ([engine/animation/model.mjs](../engine/animation/model.mjs)), packed through the browser viewer drop packer ([examples/model-viewer/web/pack-glb.mjs](../examples/model-viewer/web/pack-glb.mjs)), checked against the decoded `SCENE002` / `SKIN0002` binary bytes, and verified to produce the same **In a game** report (`foreseeLines` vs `report`/`failure`) in both the browser viewer and the game build. Both status columns are derived directly from running each fixture. Nothing is dropped silently.',
    '',
    'To re-run the matrix without a GPU (runs in `make portable`, `make check` and CI):',
    '',
    '```sh',
    'node --test tools/import-matrix.test.mjs',
    '```',
    '',
    'To regenerate this page after intentionally changing importer support:',
    '',
    '```sh',
    'node tools/import-matrix.mjs --write',
    '```',
    '',
    '## Feature matrix',
    '',
    '| Fixture ID | glTF 2.0 feature | Game status | In a level (`level.mjs`) | Browser viewer drop (`pack-glb.mjs`) | Viewer and game behavior |',
    '| --- | --- | --- | --- | --- | --- |',
  ];
  for (const row of IMPORT_MATRIX) {
    const live = measured?.get(row.id);
    const gameStatus = live?.derivedStatus ?? row.status;
    const browserStatus = live?.derivedBrowserPreview ?? EXPECTED_BROWSER_PREVIEW[row.id];
    const levelStatus = live?.derivedLevel ?? EXPECTED_LEVEL[row.id] ?? row.status;
    lines.push(
      `| \`${row.id}\` | ${row.feature} | **${gameStatus}** | **${levelStatus}** | **${browserStatus}** | ${row.behavior} |`,
    );
  }
  lines.push(
    '',
    '## Notes',
    '',
    '- **Game vs browser viewer drop differences:** The browser viewer prints **In a game** at the top of its **Import report** using `foreseeLines` from `engine/animation/model-report.mjs`, which matches the game importer (`engine/animation/model.mjs`) on every row above (refusals, clips, notes, dropped items and left-out features). Its in-page static drop preview (`pack-glb.mjs`) does not bundle Draco, Meshopt or WebP decoders (refusing `KHR_draco_mesh_compression`, `EXT_meshopt_compression` and `EXT_texture_webp` by name), warns on `emissiveTexture` while drawing the constant `emissiveFactor`, and draws skins/morphs in rest pose. Compile with `node engine/animation/model.mjs` or the starter build to preview and ship those features.',
    '- **In a level:** The same file imported with `node engine/animation/level.mjs` (see [Build a level in Blender](levels.md)). A level keeps `KHR_lights_punctual` lights and cameras, so those rows are supported there. It refuses a skinned mesh by name: export characters as models. An animated node stands where the file puts it and the report names it.',
    '- **KTX2 offline builds:** KTX2 fixtures (`ktx2-etc1s`, `ktx2-uastc`) use the pinned Basis Universal `v1_50_0_2` Wasm transcoder cached under `out/tools/basis-1.50.0.2/` (or `RAYSYNAPSE_BASIS_DIR`). Run `node engine/assets/basis.mjs --fetch` once while online to exercise them locally; default builds and tests never require the network.',
    '- **Material sidecars:** Scalar clear coat (`KHR_materials_clearcoat`), anisotropy (`KHR_materials_anisotropy`) and unlit mode (`KHR_materials_unlit`) are supported through [material sidecars](../engine/materials/README.md#gltf-sidecars) (`engine/materials/from-gltf.mjs`). Full shader lobes for transmission, sheen and anisotropy are tracked in a separate task and remain listed as not drawn in stock model packs.',
    '',
  );
  return lines.join('\n');
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const args = process.argv.slice(2);
  if (args.includes('--write')) {
    const tmp = mkdtempSync(join(tmpdir(), 'rs-matrix-write-'));
    const measured = new Map();
    try {
      for (const entry of IMPORT_MATRIX) {
        const res = await runMatrixEntry(entry, tmp);
        measured.set(entry.id, res);
      }
      writeFileSync(SUPPORT_DOC_PATH, renderSupportMarkdown(measured), 'utf8');
      console.log(`Wrote ${SUPPORT_DOC_PATH} (${measured.size} rows verified live)`);
    } finally {
      rmSync(tmp, { recursive: true, force: true });
    }
  } else if (args[0] === '--emit-fixtures' && args[1]) {
    const outDir = resolve(args[1]);
    mkdirSync(outDir, { recursive: true });
    for (const entry of IMPORT_MATRIX) {
      if (!entry.renderable) continue;
      const res = await runMatrixEntry(entry, outDir);
      console.log(`Emitted ${entry.id}: ${res.outPath}`);
    }
  } else {
    console.error('Usage: node tools/import-matrix.mjs --write | --emit-fixtures <dir>');
    process.exitCode = 2;
  }
}
