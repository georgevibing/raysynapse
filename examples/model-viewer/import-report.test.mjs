import assert from 'node:assert/strict';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { describe, test } from 'node:test';
import { deflateSync, inflateSync } from 'node:zlib';
import { formatTextureCosts } from '../../raysynapse/animation/model-report.mjs';
import { importModel } from '../../raysynapse/animation/model.mjs';
import { basisTestSkipReason, encodeKtx2, ensureBasisEncoder } from '../../raysynapse/assets/basis.mjs';
import {
  buildImportReportFromError,
  formatImportReportText,
  formatImportSummary,
  inspectGlb,
  REPORT_LIMITS,
  REPORT_SCHEMA_VERSION,
  SUPPORTED_EXTENSIONS,
  validateGltfCamera,
} from './web/import-report.mjs';
import { packGlb } from './web/pack-glb.mjs';

const CRC_TABLE = new Uint32Array(256);
for (let n = 0; n < 256; n++) {
  let c = n;
  for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  CRC_TABLE[n] = c >>> 0;
}

function crc32(bytes) {
  let c = 0xffffffff;
  for (let i = 0; i < bytes.length; i++) c = CRC_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

function pngChunk(type, data) {
  const out = new Uint8Array(12 + data.length);
  const dv = new DataView(out.buffer);
  dv.setUint32(0, data.length, false);
  for (let i = 0; i < 4; i++) out[4 + i] = type.charCodeAt(i);
  out.set(data, 8);
  dv.setUint32(8 + data.length, crc32(out.subarray(4, 8 + data.length)), false);
  return out;
}

function makePng(width, height, rgba) {
  assert.equal(rgba.length, width * height * 4);
  const sig = new Uint8Array([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);
  const ihdr = new Uint8Array(13);
  const ihdrDv = new DataView(ihdr.buffer);
  ihdrDv.setUint32(0, width, false);
  ihdrDv.setUint32(4, height, false);
  ihdr[8] = 8;
  ihdr[9] = 6;
  const raw = new Uint8Array(height * (1 + width * 4));
  for (let y = 0; y < height; y++) {
    raw[y * (1 + width * 4)] = 0;
    raw.set(rgba.subarray(y * width * 4, (y + 1) * width * 4), y * (1 + width * 4) + 1);
  }
  const idat = new Uint8Array(deflateSync(raw));
  const chunks = [
    sig,
    pngChunk('IHDR', ihdr),
    pngChunk('IDAT', idat),
    pngChunk('IEND', new Uint8Array(0)),
  ];
  const total = chunks.reduce((s, c) => s + c.length, 0);
  const out = new Uint8Array(total);
  let off = 0;
  for (const c of chunks) {
    out.set(c, off);
    off += c.length;
  }
  return out;
}

function decodeTestPng(bytes) {
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const width = dv.getUint32(16, false);
  const height = dv.getUint32(20, false);
  const idatParts = [];
  for (let pos = 8; pos + 12 <= bytes.length; ) {
    const len = dv.getUint32(pos, false);
    const type = String.fromCharCode(
      bytes[pos + 4],
      bytes[pos + 5],
      bytes[pos + 6],
      bytes[pos + 7],
    );
    if (type === 'IDAT') idatParts.push(bytes.subarray(pos + 8, pos + 8 + len));
    pos += 12 + len;
    if (type === 'IEND') break;
  }
  const raw = inflateSync(Buffer.concat(idatParts));
  const rgba = new Uint8ClampedArray(width * height * 4);
  const rowBytes = width * 4;
  for (let y = 0; y < height; y++) {
    rgba.set(raw.subarray(y * (1 + rowBytes) + 1, (y + 1) * (1 + rowBytes)), y * rowBytes);
  }
  return { width, height, data: rgba };
}

async function withMockBrowserImageEnv(fn) {
  const prevBitmap = globalThis.createImageBitmap;
  const prevOffscreen = globalThis.OffscreenCanvas;
  const prevImageDecoder = globalThis.ImageDecoder;
  let decodeCalls = 0;

  globalThis.ImageDecoder = undefined;
  globalThis.createImageBitmap = async (blob) => {
    decodeCalls++;
    const raw = new Uint8Array(await blob.arrayBuffer());
    const decoded = decodeTestPng(raw);
    return {
      width: decoded.width,
      height: decoded.height,
      _data: decoded.data,
      close() {},
    };
  };
  globalThis.OffscreenCanvas = class MockOffscreenCanvas {
    constructor(width, height) {
      this.width = width;
      this.height = height;
      this._stored = new Uint8ClampedArray(width * height * 4);
    }
    getContext() {
      return {
        clearRect: () => {
          this._stored = new Uint8ClampedArray(this.width * this.height * 4);
        },
        drawImage: (bitmap) => {
          this._stored = new Uint8ClampedArray(bitmap._data);
        },
        getImageData: (_x, _y, w, h) => ({ width: w, height: h, data: this._stored }),
      };
    }
  };

  try {
    return await fn({ getDecodeCalls: () => decodeCalls });
  } finally {
    globalThis.createImageBitmap = prevBitmap;
    globalThis.OffscreenCanvas = prevOffscreen;
    globalThis.ImageDecoder = prevImageDecoder;
  }
}

class BinaryBuilder {
  constructor() {
    this.chunks = [];
    this.byteLength = 0;
  }
  align(n = 4) {
    const pad = (n - (this.byteLength % n)) % n;
    if (pad > 0) {
      this.chunks.push(new Uint8Array(pad));
      this.byteLength += pad;
    }
  }
  append(view) {
    this.align(4);
    const bytes =
      view instanceof Uint8Array
        ? view
        : new Uint8Array(view.buffer, view.byteOffset, view.byteLength);
    const offset = this.byteLength;
    this.chunks.push(bytes);
    this.byteLength += bytes.byteLength;
    return { byteOffset: offset, byteLength: bytes.byteLength };
  }
  finish() {
    const out = new Uint8Array(this.byteLength);
    let off = 0;
    for (const c of this.chunks) {
      out.set(c, off);
      off += c.byteLength;
    }
    return out;
  }
}

function buildGlb(json, binBytes = null) {
  const jsonRaw = new TextEncoder().encode(JSON.stringify(json));
  const jsonPad = (4 - (jsonRaw.byteLength % 4)) % 4;
  const jsonChunkLen = jsonRaw.byteLength + jsonPad;
  const binPad = binBytes ? (4 - (binBytes.byteLength % 4)) % 4 : 0;
  const binChunkLen = binBytes ? binBytes.byteLength + binPad : 0;
  const totalLen = 12 + 8 + jsonChunkLen + (binBytes ? 8 + binChunkLen : 0);

  const out = new Uint8Array(totalLen);
  const dv = new DataView(out.buffer);
  dv.setUint32(0, 0x46546c67, true);
  dv.setUint32(4, 2, true);
  dv.setUint32(8, totalLen, true);

  let pos = 12;
  dv.setUint32(pos, jsonChunkLen, true);
  dv.setUint32(pos + 4, 0x4e4f534a, true);
  pos += 8;
  out.set(jsonRaw, pos);
  out.fill(0x20, pos + jsonRaw.byteLength, pos + jsonChunkLen);
  pos += jsonChunkLen;

  if (binBytes) {
    dv.setUint32(pos, binChunkLen, true);
    dv.setUint32(pos + 4, 0x004e4942, true);
    pos += 8;
    out.set(binBytes, pos);
  }
  return out.buffer;
}

function makeSimpleTriangleGlb(extraJson = {}) {
  const bin = new BinaryBuilder();
  const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
  const norm = bin.append(new Float32Array([0, 0, 1, 0, 0, 1, 0, 0, 1]));
  const uv = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
  const idx = bin.append(new Uint16Array([0, 1, 2]));
  const buf = bin.finish();

  const json = {
    asset: { version: '2.0', generator: 'Blender 4.2 glTF-IO' },
    scene: 0,
    scenes: [{ nodes: [0] }],
    nodes: [{ name: 'TriNode', mesh: 0 }],
    materials: [
      {
        name: 'Clay',
        pbrMetallicRoughness: { baseColorFactor: [0.8, 0.4, 0.2, 1], roughnessFactor: 0.6 },
      },
    ],
    meshes: [
      {
        name: 'TriMesh',
        primitives: [
          {
            attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 },
            indices: 3,
            material: 0,
          },
        ],
      },
    ],
    buffers: [{ byteLength: buf.byteLength }],
    bufferViews: [
      { buffer: 0, ...pos },
      { buffer: 0, ...norm },
      { buffer: 0, ...uv },
      { buffer: 0, ...idx },
    ],
    accessors: [
      { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
      { bufferView: 1, componentType: 5126, count: 3, type: 'VEC3' },
      { bufferView: 2, componentType: 5126, count: 3, type: 'VEC2' },
      { bufferView: 3, componentType: 5123, count: 3, type: 'SCALAR' },
    ],
    ...extraJson,
  };
  return buildGlb(json, buf);
}

describe('import-report: compatible valid GLBs', () => {
  test('reports a clean static GLB as compatible and attaches report to packGlb without altering packed bytes', async () => {
    const glb = makeSimpleTriangleGlb();
    const staticReport = inspectGlb(glb, { fileName: 'clay.glb' });

    assert.equal(staticReport.schemaVersion, REPORT_SCHEMA_VERSION);
    assert.equal(staticReport.ok, true);
    assert.equal(staticReport.status, 'compatible');
    assert.equal(staticReport.summary.badge, 'Ready');
    assert.equal(staticReport.summary.toastTone, 'info');
    assert.equal(staticReport.file.name, 'clay.glb');
    assert.equal(staticReport.file.gltfVersion, '2.0');
    assert.equal(staticReport.file.generator, 'Blender 4.2 glTF-IO');
    assert.equal(staticReport.features.rejected.length, 0);
    assert.equal(staticReport.features.approximated.length, 0);
    assert.equal(staticReport.fixes.length, 0);
    assert.equal(staticReport.truncated, false);
    assert(staticReport.features.supported.some((item) => item.code === 'geometry.triangles'));
    assert(
      staticReport.features.supported.some(
        (item) => item.code === 'material.pbr_metallic_roughness',
      ),
    );

    const packedA = await packGlb(glb);
    const packedB = await packGlb(glb, { fileName: 'clay.glb' });
    assert.equal(Buffer.compare(Buffer.from(packedA.bytes), Buffer.from(packedB.bytes)), 0);
    assert.deepEqual(packedB.warnings, []);
    assert.deepEqual(packedB.stats, { vertices: 3, triangles: 1, materials: 1 });
    assert.equal(packedB.report.ok, true);
    assert.equal(packedB.report.status, 'compatible');
    assert.equal(packedB.report.stats.vertices, 3);
    assert.equal(packedB.report.stats.triangles, 1);

    const summary = formatImportSummary(packedB.report);
    assert.equal(summary.ok, true);
    assert.equal(summary.badge, 'Ready');
    assert.equal(summary.topFix, null);
    assert(summary.headline.includes('Fully compatible'));

    const text = formatImportReportText(packedB.report);
    assert(text.includes('Status: Ready'));
    assert(text.includes('clay.glb'));
    assert(text.includes('Supported'));
  });

  test('reports all three supported extensions and embedded PNG textures cleanly', async () => {
    const bin = new BinaryBuilder();
    const pos = bin.append(new Int16Array([0, 0, 0, 1000, 0, 0, 0, 1000, 0]));
    const uv = bin.append(new Uint16Array([0, 0, 65535, 0, 0, 65535]));
    const png = makePng(2, 2, new Uint8Array(16).fill(200));
    const img = bin.append(png);
    const buf = bin.finish();

    const makeGlb = (override) => buildGlb(
      {
        asset: { version: '2.0' },
        extensionsUsed: [...SUPPORTED_EXTENSIONS],
        extensionsRequired: ['KHR_mesh_quantization'],
        scenes: [{ nodes: [0] }],
        nodes: [{ name: 'Quantized', mesh: 0 }],
        images: [{ name: 'BasePng', bufferView: 2, mimeType: 'image/png' }],
        textures: [{ source: 0 }],
        materials: [
          {
            name: 'EmissiveMetal',
            pbrMetallicRoughness: {
              baseColorTexture: {
                index: 0,
                extensions: { KHR_texture_transform: { scale: [2, 2], texCoord: override } },
              },
            },
            emissiveFactor: [1, 0.5, 0],
            extensions: { KHR_materials_emissive_strength: { emissiveStrength: 3 } },
          },
        ],
        meshes: [{ primitives: [{ attributes: { POSITION: 0, TEXCOORD_0: 1, ...(override ? { TEXCOORD_1: 1 } : {}) }, material: 0 }] }],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...pos },
          { buffer: 0, ...uv },
          { buffer: 0, ...img },
        ],
        accessors: [
          { bufferView: 0, componentType: 5122, count: 3, type: 'VEC3' },
          { bufferView: 1, componentType: 5123, count: 3, type: 'VEC2', normalized: true },
        ],
      },
      buf,
    );

    await withMockBrowserImageEnv(async () => {
      const res = await packGlb(makeGlb(), { fileName: 'quantized.glb' });
      assert.equal(res.report.ok, true);
      assert.equal(res.report.status, 'compatible');
      assert.deepEqual(
        [...res.report.extensions.supported].sort(),
        [...SUPPORTED_EXTENSIONS].sort(),
      );
      assert.equal(res.report.extensions.unsupportedOptional.length, 0);
      assert.equal(res.report.extensions.unsupportedRequired.length, 0);
      assert(res.report.features.supported.some((i) => i.code === 'texture.embedded_images'));

      const extra = await packGlb(makeGlb(1));
      assert(extra.report.features.approximated.some((i) => i.code === 'uv.extra_uv_sets'));
      assert(extra.warnings.some((w) => w.includes('keeps TEXCOORD_1')));
      assert.deepEqual(extra.bytes, res.bytes);
    });
  });

  test('ignores unreferenced materials and images so unused Blender data blocks do not cause false rejections', async () => {
    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const uv = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
    const ktx2Fake = bin.append(new Uint8Array([0xab, 0x4b, 0x54, 0x58, 0x20, 0x32, 0x30, 0xbb, 0, 0, 0, 0]));
    const buf = bin.finish();

    const glb = buildGlb(
      {
        asset: { version: '2.0' },
        scenes: [{ nodes: [0] }],
        nodes: [{ mesh: 0 }],
        images: [{ name: 'UnusedKtx2', bufferView: 2, mimeType: 'image/ktx2' }],
        textures: [{ source: 0 }],
        materials: [
          { name: 'ActiveMat', pbrMetallicRoughness: { baseColorFactor: [1, 1, 1, 1] } },
          {
            name: 'UnusedBadUvMat',
            pbrMetallicRoughness: { baseColorTexture: { index: 0, texCoord: 0 } },
            normalTexture: { index: 0, texCoord: 1 },
          },
        ],
        meshes: [{ primitives: [{ attributes: { POSITION: 0, TEXCOORD_0: 1 }, material: 0 }] }],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...pos },
          { buffer: 0, ...uv },
          { buffer: 0, ...ktx2Fake },
        ],
        accessors: [
          { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
          { bufferView: 1, componentType: 5126, count: 3, type: 'VEC2' },
        ],
      },
      buf,
    );

    const res = await packGlb(glb);
    assert.equal(res.report.ok, true);
    assert.equal(res.report.status, 'compatible');
    assert.equal(res.report.features.rejected.length, 0);
  });
});

describe('import-report: approximated features and actionable author fixes', () => {
  test('reports animations, skins, morph targets, emissiveTexture, optional extensions, samplers, AO UV mismatch and non-triangle primitives', async () => {
    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const uv0 = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
    const uv1 = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
    const png = makePng(2, 2, new Uint8Array(16).fill(255));
    const img = bin.append(png);
    const buf = bin.finish();

    const glb = buildGlb(
      {
        asset: { version: '2.0' },
        extensionsUsed: [
          'KHR_materials_unlit',
          'KHR_materials_iridescence',
          'EXT_mesh_gpu_instancing',
          'KHR_lights_punctual',
        ],
        animations: [{ name: 'Walk', channels: [], samplers: [] }],
        skins: [{ name: 'Armature', joints: [0] }],
        scenes: [{ nodes: [0] }],
        nodes: [{ name: 'RiggedHero', mesh: 0, skin: 0 }],
        samplers: [{ wrapS: 33071, wrapT: 33071, magFilter: 9728 }],
        images: [{ name: 'Tex', bufferView: 3, mimeType: 'image/png' }],
        textures: [{ source: 0, sampler: 0 }],
        materials: [
          {
            name: 'HeroMat',
            pbrMetallicRoughness: { baseColorTexture: { index: 0, texCoord: 0 } },
            occlusionTexture: { index: 0, texCoord: 1 },
            emissiveTexture: { index: 0 },
            extensions: { KHR_materials_unlit: {}, KHR_materials_iridescence: { iridescenceFactor: 1 } },
          },
        ],
        meshes: [
          {
            name: 'HeroMesh',
            primitives: [
              { mode: 1, attributes: { POSITION: 0 } }, // LINES -> skipped
              {
                mode: 4,
                attributes: { POSITION: 0, TEXCOORD_0: 1, TEXCOORD_1: 2 },
                material: 0,
                targets: [{ POSITION: 0 }],
              },
            ],
          },
        ],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...pos },
          { buffer: 0, ...uv0 },
          { buffer: 0, ...uv1 },
          { buffer: 0, ...img },
        ],
        accessors: [
          { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
          { bufferView: 1, componentType: 5126, count: 3, type: 'VEC2' },
          { bufferView: 2, componentType: 5126, count: 3, type: 'VEC2' },
        ],
      },
      buf,
    );

    await withMockBrowserImageEnv(async () => {
      const res = await packGlb(glb, { fileName: 'hero.glb' });
      const { report } = res;
      assert.equal(report.ok, true);
      assert.equal(report.status, 'compatible_with_warnings');
      assert.equal(report.summary.badge, 'Warnings');
      assert.equal(report.summary.toastTone, 'warn');
      assert.equal(report.stats.animations, 1);
      assert.equal(report.stats.skins, 1);
      assert.equal(report.stats.morphTargets, 1);
      assert.deepEqual(report.stats.uvSets, [0, 1]);

      const approxCodes = new Set(report.features.approximated.map((i) => i.code));
      assert(approxCodes.has('rig.animations'));
      assert(approxCodes.has('rig.skins'));
      assert(approxCodes.has('rig.morph_targets'));
      assert(approxCodes.has('material.emissive_texture'));
      assert(approxCodes.has('extension.unlit'));
      assert(approxCodes.has('extension.pbr_advanced'));
      assert(approxCodes.has('extension.gpu_instancing'));
      assert(approxCodes.has('extension.lights_punctual'));
      assert(approxCodes.has('texture.sampler_mode'));
      assert(approxCodes.has('uv.mismatch_occlusion'));
      assert(approxCodes.has('uv.extra_uv_sets'));
      assert(res.warnings.some((w) => w.includes('keeps TEXCOORD_0')));
      assert(approxCodes.has('geometry.non_triangle_primitives'));

      const fixIds = new Set(report.fixes.map((f) => f.id));
      assert(fixIds.has('bake-rig-pose'));
      assert(fixIds.has('replace-emissive-texture'));
      assert(fixIds.has('simplify-pbr-extensions'));
      assert(fixIds.has('realize-gpu-instances'));
      assert(fixIds.has('adjust-sampler-uvs'));
      assert(fixIds.has('bake-occlusion-uv'));
      assert(fixIds.has('convert-to-triangles'));

      // All fixes for an approximated-only file should have severity 'approximated'
      assert(report.fixes.every((f) => f.severity === 'approximated'));

      const summary = formatImportSummary(report);
      assert.equal(summary.ok, true);
      assert.equal(summary.badge, 'Warnings');
      assert.equal(summary.toastTone, 'warn');
      assert(summary.topFix && summary.topFix.length > 0);
    });
  });
});

describe('import-report: rejected failure fixtures and author fixes', () => {
  test('rejects Draco and meshopt compression with actionable fixes and attaches err.report on packGlb', async () => {
    // Draco in primitive.extensions (even without extensionsRequired)
    const dracoGlb = makeSimpleTriangleGlb({
      extensionsUsed: ['KHR_draco_mesh_compression'],
      meshes: [
        {
          name: 'CompressedMesh',
          primitives: [
            {
              attributes: { POSITION: 0 },
              extensions: { KHR_draco_mesh_compression: { bufferView: 0, attributes: {} } },
            },
          ],
        },
      ],
    });
    const dracoReport = inspectGlb(dracoGlb, { fileName: 'draco.glb' });
    assert.equal(dracoReport.ok, false);
    assert.equal(dracoReport.status, 'rejected');
    assert(dracoReport.features.rejected.some((i) => i.code === 'compression.draco'));
    assert(dracoReport.fixes.some((f) => f.id === 'disable-draco' && f.severity === 'rejected'));

    await assert.rejects(packGlb(dracoGlb, { fileName: 'draco.glb' }), (err) => {
      assert(/KHR_draco_mesh_compression/.test(err.message));
      assert.equal(err.report.ok, false);
      assert(err.report.fixes.some((f) => f.id === 'disable-draco'));
      return true;
    });

    // Meshopt in bufferView.extensions
    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const buf = bin.finish();
    const meshoptGlb = buildGlb(
      {
        asset: { version: '2.0' },
        extensionsUsed: ['EXT_meshopt_compression'],
        scenes: [{ nodes: [0] }],
        nodes: [{ mesh: 0 }],
        meshes: [{ primitives: [{ attributes: { POSITION: 0 } }] }],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          {
            buffer: 0,
            ...pos,
            extensions: { EXT_meshopt_compression: { buffer: 0, byteLength: pos.byteLength } },
          },
        ],
        accessors: [{ bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' }],
      },
      buf,
    );
    const meshoptReport = inspectGlb(meshoptGlb);
    assert.equal(meshoptReport.ok, false);
    assert(meshoptReport.features.rejected.some((i) => i.code === 'compression.meshopt'));
    assert(meshoptReport.fixes.some((f) => f.id === 'disable-meshopt'));

    await assert.rejects(packGlb(meshoptGlb), (err) => {
      assert(/EXT_meshopt_compression/.test(err.message));
      assert.equal(err.report.ok, false);
      assert(err.report.fixes.some((f) => f.id === 'disable-meshopt'));
      return true;
    });
  });

  test('rejects KTX2, WebP, and oversized PNG textures statically without decoding pixels', async () => {
    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const uv = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
    const ktx2Bytes = bin.append(
      new Uint8Array([0xab, 0x4b, 0x54, 0x58, 0x20, 0x32, 0x30, 0xbb, 0x0d, 0x0a, 0x1a, 0x0a]),
    );
    const webpBytes = bin.append(
      new Uint8Array([0x52, 0x49, 0x46, 0x46, 0x10, 0, 0, 0, 0x57, 0x45, 0x42, 0x50]),
    );
    const fakeIh = new Uint8Array(13);
    const dv = new DataView(fakeIh.buffer);
    dv.setUint32(0, 8192, false);
    dv.setUint32(4, 8192, false);
    fakeIh[8] = 8;
    fakeIh[9] = 6;
    const hugePng = bin.append(
      Buffer.concat([
        Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
        pngChunk('IHDR', fakeIh),
        pngChunk('IDAT', new Uint8Array([1])),
        pngChunk('IEND', new Uint8Array(0)),
      ]),
    );
    const buf = bin.finish();

    const makeTexGlb = (bvIndex, mimeType) =>
      buildGlb(
        {
          asset: { version: '2.0' },
          scenes: [{ nodes: [0] }],
          nodes: [{ mesh: 0 }],
          images: [{ name: 'BadTex', bufferView: bvIndex, ...(mimeType ? { mimeType } : {}) }],
          textures: [{ source: 0 }],
          materials: [{ name: 'Mat', pbrMetallicRoughness: { baseColorTexture: { index: 0 } } }],
          meshes: [{ primitives: [{ attributes: { POSITION: 0, TEXCOORD_0: 1 }, material: 0 }] }],
          buffers: [{ byteLength: buf.byteLength }],
          bufferViews: [
            { buffer: 0, ...pos },
            { buffer: 0, ...uv },
            { buffer: 0, ...ktx2Bytes },
            { buffer: 0, ...webpBytes },
            { buffer: 0, ...hugePng },
          ],
          accessors: [
            { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
            { bufferView: 1, componentType: 5126, count: 3, type: 'VEC2' },
          ],
        },
        buf,
      );

    await withMockBrowserImageEnv(async ({ getDecodeCalls }) => {
      // Truncated 12-byte KTX2 header is still rejected statically as corrupt.
      const ktxReport = inspectGlb(makeTexGlb(2, null));
      assert.equal(ktxReport.ok, false);
      assert(ktxReport.features.rejected.some((i) => i.code === 'texture.ktx2'));
      assert(ktxReport.fixes.some((f) => f.id === 'fix-image-payload'));

      const webpReport = inspectGlb(makeTexGlb(3, null));
      assert.equal(webpReport.ok, false);
      assert(webpReport.features.rejected.some((i) => i.code === 'texture.webp'));
      assert(webpReport.fixes.some((f) => f.id === 'convert-textures-png-jpeg'));

      const hugeReport = inspectGlb(makeTexGlb(4, 'image/png'));
      assert.equal(hugeReport.ok, false);
      assert(hugeReport.features.rejected.some((i) => i.code === 'texture.oversized'));
      assert(hugeReport.fixes.some((f) => f.id === 'resize-textures'));

      assert.equal(getDecodeCalls(), 0);
    });
  });

  test('rejects required UV set mismatches and missing required TEXCOORD with bake-single-uv fix', async () => {
    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const uv = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
    const png = makePng(2, 2, new Uint8Array(16).fill(255));
    const img = bin.append(png);
    const buf = bin.finish();

    const mismatchGlb = buildGlb(
      {
        asset: { version: '2.0' },
        scenes: [{ nodes: [0] }],
        nodes: [{ mesh: 0 }],
        images: [{ bufferView: 2, mimeType: 'image/png' }],
        textures: [{ source: 0 }],
        materials: [
          {
            name: 'SplitUvMat',
            pbrMetallicRoughness: { baseColorTexture: { index: 0, texCoord: 0 } },
            normalTexture: { index: 0, texCoord: 1 },
          },
        ],
        meshes: [
          {
            primitives: [{ attributes: { POSITION: 0, TEXCOORD_0: 1 }, material: 0 }],
          },
        ],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...pos },
          { buffer: 0, ...uv },
          { buffer: 0, ...img },
        ],
        accessors: [
          { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
          { bufferView: 1, componentType: 5126, count: 3, type: 'VEC2' },
        ],
      },
      buf,
    );

    const rep = inspectGlb(mismatchGlb);
    assert.equal(rep.ok, false);
    assert(rep.features.rejected.some((i) => i.code === 'uv.mismatch_required'));
    assert(rep.fixes.some((f) => f.id === 'bake-single-uv' && f.severity === 'rejected'));

    const missingUvGlb = buildGlb(
      {
        asset: { version: '2.0' },
        scenes: [{ nodes: [0] }],
        nodes: [{ mesh: 0 }],
        images: [{ bufferView: 2, mimeType: 'image/png' }],
        textures: [{ source: 0 }],
        materials: [
          { name: 'TexturedMat', pbrMetallicRoughness: { baseColorTexture: { index: 0 } } },
        ],
        meshes: [{ primitives: [{ attributes: { POSITION: 0 }, material: 0 }] }],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [
          { buffer: 0, ...pos },
          { buffer: 0, ...uv },
          { buffer: 0, ...img },
        ],
        accessors: [{ bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' }],
      },
      buf,
    );
    const missingRep = inspectGlb(missingUvGlb);
    assert.equal(missingRep.ok, false);
    assert(missingRep.features.rejected.some((i) => i.code === 'uv.missing_required'));
    assert(missingRep.fixes.some((f) => f.id === 'bake-single-uv'));
  });

  test('rejects external .gltf JSON, external URIs, unsupported required extensions, and runtime packGlb failures', async () => {
    const gltfJsonBytes = new TextEncoder().encode('{"asset":{"version":"2.0"}}');
    const gltfRep = inspectGlb(gltfJsonBytes, { fileName: 'scene.gltf' });
    assert.equal(gltfRep.ok, false);
    assert(gltfRep.features.rejected.some((i) => i.code === 'container.gltf_json'));
    assert(gltfRep.fixes.some((f) => f.id === 'export-glb'));

    const extReqGlb = makeSimpleTriangleGlb({
      extensionsUsed: ['VENDOR_custom_shader'],
      extensionsRequired: ['VENDOR_custom_shader'],
    });
    const extReqRep = inspectGlb(extReqGlb);
    assert.equal(extReqRep.ok, false);
    assert(extReqRep.features.rejected.some((i) => i.code === 'extension.required_unsupported'));
    assert(extReqRep.fixes.some((f) => f.id === 'remove-required-extension'));

    // Runtime failure inside binary payload (NaN vertex position) caught by packGlb
    const bin = new BinaryBuilder();
    const nanPos = bin.append(new Float32Array([0, Number.NaN, 0, 1, 0, 0, 0, 1, 0]));
    const buf = bin.finish();
    const nanGlb = buildGlb(
      {
        asset: { version: '2.0' },
        scenes: [{ nodes: [0] }],
        nodes: [{ mesh: 0 }],
        meshes: [{ primitives: [{ attributes: { POSITION: 0 } }] }],
        buffers: [{ byteLength: buf.byteLength }],
        bufferViews: [{ buffer: 0, ...nanPos }],
        accessors: [{ bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' }],
      },
      buf,
    );
    await assert.rejects(packGlb(nanGlb, { fileName: 'nan.glb' }), (err) => {
      assert(/Non-finite/i.test(err.message));
      assert.equal(err.report.ok, false);
      assert.equal(err.report.status, 'rejected');
      assert(err.report.fixes.length > 0);
      return true;
    });

    // Helper buildImportReportFromError standalone
    const fromErr = buildImportReportFromError(
      nanGlb,
      new Error('Node "Root" has singular or invalid transform'),
      { fileName: 'bad-xform.glb' },
    );
    assert.equal(fromErr.ok, false);
    assert(fromErr.features.rejected.some((i) => i.code === 'geometry.invalid_transform'));
    assert(fromErr.fixes.some((f) => f.id === 'fix-scene-transforms'));
  });
});

describe('import-report: bounded and safe on malicious or adversarial inputs', () => {
  test('never throws on null, wrong types, empty, truncated, oversized, or corrupt JSON inputs', () => {
    const hostile = [
      [null, { fileName: 'null.glb' }],
      [undefined, {}],
      ['not-a-buffer', {}],
      [new ArrayBuffer(0), { fileName: 'empty.glb' }],
      [new ArrayBuffer(8), { fileName: 'short.glb' }],
      [new Uint8Array([0x00, 0x01, 0x02, 0x03, 0, 0, 0, 0, 0, 0, 0, 0]), {}],
      [new Uint8Array(REPORT_LIMITS.maxGlbBytes + 1), { fileName: 'huge.glb' }],
    ];

    for (const [input, opts] of hostile) {
      const report = inspectGlb(input, opts);
      assert.equal(report.schemaVersion, REPORT_SCHEMA_VERSION);
      assert.equal(report.ok, false);
      assert.equal(report.status, 'rejected');
      assert.equal(report.summary.badge, 'Rejected');
      assert(report.fixes.length >= 1);
      const summary = formatImportSummary(report);
      assert.equal(summary.ok, false);
      assert(summary.text.length <= REPORT_LIMITS.maxSummaryChars);
      const text = formatImportReportText(report);
      assert(text.length <= REPORT_LIMITS.maxTextChars);
    }

    // Formatting helpers handle null/invalid reports safely
    const badSummary = formatImportSummary(null);
    assert.equal(badSummary.ok, false);
    assert.equal(badSummary.badge, 'Rejected');
    assert.equal(formatImportReportText(null), 'No compatibility report available.');
  });

  test('bounds extension floods, sanitizes control characters and huge names, and resists prototype keys', () => {
    const hugeName = `${'\x00\x07Evil\n\tName'}${'A'.repeat(4000)}`;
    const manyExts = Array.from({ length: 200 }, (_, i) => `VENDOR_ext_${i}`);
    manyExts.unshift('__proto__', 'constructor', 'toString');

    const glb = makeSimpleTriangleGlb({
      extensionsUsed: manyExts,
      materials: [
        {
          name: hugeName,
          pbrMetallicRoughness: { baseColorFactor: [1, 1, 1, 1] },
          emissiveTexture: { index: 0 },
          extensions: { __proto__: {}, constructor: {} },
        },
      ],
    });

    const report = inspectGlb(glb, { fileName: hugeName });
    assert.equal(report.truncated, true);
    assert(report.file.name.length <= REPORT_LIMITS.maxStringLength);
    assert(!/[\x00-\x1f\x7f]/.test(report.file.name));
    assert(report.extensions.used.length <= REPORT_LIMITS.maxExtensionsListed);
    assert(report.features.approximated.length <= REPORT_LIMITS.maxIssuesPerBucket);
    assert(report.fixes.length <= REPORT_LIMITS.maxFixes);

    const summary = formatImportSummary(report, { maxLines: 5, maxFixes: 2 });
    assert(summary.lines.length <= 5);
    assert(summary.text.length <= REPORT_LIMITS.maxSummaryChars);

    const text = formatImportReportText(report);
    assert(text.length <= REPORT_LIMITS.maxTextChars);
    assert(text.includes('bounded for safety'));
    // Confirm Object.prototype was not polluted
    assert.equal(({}).polluted, undefined);
  });
});

describe('import-report: parity with the real packer', () => {
  test('never parses the JSON twice, including malformed chunks', async (ctx) => {
    const valid = makeSimpleTriangleGlb();
    const bad = valid.slice(0);
    new Uint8Array(bad)[20] = 'x'.charCodeAt(0);
    const tracker = ctx.mock.method(JSON, 'parse');
    await packGlb(valid);
    assert.equal(tracker.mock.callCount(), 1);
    await assert.rejects(packGlb(bad), err => {
      assert.equal(err.report.features.rejected[0].code, 'container.malformed_json');
      return true;
    });
    assert.equal(tracker.mock.callCount(), 2);
  });

  test('rejects detached inputs without replacing the validation error', async () => {
    const data = makeSimpleTriangleGlb();
    const view = new Uint8Array(data);
    structuredClone(data, { transfer: [data] });
    for (const input of [data, view]) {
      assert.equal(inspectGlb(input).status, 'rejected');
      await assert.rejects(packGlb(input), err => err.report?.status === 'rejected');
    }
  });

  test('validates required names beyond the display limit and rejects malformed declarations', async () => {
    const repeated = Array(REPORT_LIMITS.maxExtensionsListed).fill('KHR_mesh_quantization');
    for (const extra of [
      { extensionsRequired: [...repeated, 'VENDOR_required'] },
      { extensionsRequired: [...repeated, null] },
      { extensionsRequired: 'KHR_texture_transform' },
      { extensionsUsed: [17] },
    ]) {
      const file = makeSimpleTriangleGlb(extra);
      const report = inspectGlb(file);
      assert.equal(report.status, 'rejected');
      assert(report.extensions.required.length <= REPORT_LIMITS.maxExtensionsListed);
      await assert.rejects(packGlb(file), err => err.report?.ok === false);
    }
  });

  test('distinguishes unsupported compressed textures from a valid uncompressed fallback', async () => {
    const png = makePng(1, 1, new Uint8Array([0, 100, 200, 255]));
    const extra = {
      extensionsUsed: ['EXT_texture_webp'],
      images: [{ uri: 'data:image/png;base64,' + Buffer.from(png).toString('base64') }, { mimeType: 'image/webp' }],
      textures: [{ extensions: { EXT_texture_webp: { source: 1 } } }],
      materials: [{ pbrMetallicRoughness: { baseColorTexture: { index: 0 } } }],
    };
    const noFallback = makeSimpleTriangleGlb(extra);
    assert(inspectGlb(noFallback).features.rejected.some(i => i.code === 'texture.webp'));
    await assert.rejects(packGlb(noFallback), err =>
      err.report?.fixes?.some(f => f.id === 'convert-textures-png-jpeg'));
    extra.textures[0].source = 0;
    const fallback = makeSimpleTriangleGlb(extra);
    assert.equal(inspectGlb(fallback).status, 'compatible_with_warnings');
    await withMockBrowserImageEnv(async () => {
      const {report} = await packGlb(fallback);
      assert.equal(report.status, 'compatible_with_warnings');
    });
  });

  test('reports only reachable triangles and ignores unused optional compression declarations', async () => {
    for (const badScene of [{ scenes:[{nodes:[]}] }, { scene:9 }, { nodes: [{ mesh:5 }] }]) {
      const file = makeSimpleTriangleGlb(badScene);
      assert.equal(inspectGlb(file).ok, false);
      await assert.rejects(packGlb(file), err => err.report?.ok === false);
    }
    const active = { attributes: {POSITION:0}, material: 0 };
    const file = makeSimpleTriangleGlb({
      extensionsUsed: ['KHR_draco_mesh_compression'],
      meshes: [{primitives:[active, {mode:1, material:1}]},
        {primitives:[{extensions:{KHR_draco_mesh_compression:{}}}]}],
      materials: [{}, {normalTexture:{index:0}}],
      textures: [{source:0}], images: [{mimeType:'image/webp'}],
    });
    assert.equal(inspectGlb(file).status, 'compatible_with_warnings');
    assert.equal((await packGlb(file)).report.status, 'compatible_with_warnings');
  });

  test('bounds warnings and reported UV sets without losing an omitted-feature notice', async () => {
    const attrs = {POSITION:0};
    for (let i=0; i<128; ++i) attrs['TEXCOORD_'+i] = 2;
    const glb = makeSimpleTriangleGlb({
      meshes: [{primitives:[{attributes:attrs}]}],
      extensionsUsed: Array.from({length:256}, (_,i) => 'VENDOR_' + i),
    });
    const result = await packGlb(glb);
    assert.equal(result.report.truncated, true);
    assert(result.report.stats.uvSets.length <= 64);
    assert(result.warnings.length <= REPORT_LIMITS.maxIssuesPerBucket * 2);
    assert.equal(result.report.status, 'compatible_with_warnings');
  });

  test('counts drawn triangles per instance but stores the indexed mesh once', async () => {
    const file = makeSimpleTriangleGlb({
      scenes: [{nodes:[0,1]}], nodes:[{mesh:0}, {mesh:0,translation:[2,0,0]}],
    });
    const report = inspectGlb(file);
    const {stats} = await packGlb(file);
    assert.equal(report.stats.vertices, 3);
    assert.equal(report.stats.vertices, stats.vertices);
    assert.equal(report.stats.triangles, 2);
    assert.equal(report.stats.triangles, stats.triangles);
  });

  test('skips the ignored AO image when its UV set differs from visible maps', async () => {
    const png = makePng(1,1,new Uint8Array([0,127,255,255]));
    const file = makeSimpleTriangleGlb({
      images:[{uri:'data:image/png;base64,' + Buffer.from(png).toString('base64')},
        {uri:'data:image/webp;base64,AAAA'}],
      textures:[{source:0}, {source:1}],
      materials:[{pbrMetallicRoughness:{baseColorTexture:{index:0}},
        occlusionTexture:{index:1,texCoord:1}}],
    });
    assert.equal(inspectGlb(file).status, 'compatible_with_warnings');
    await withMockBrowserImageEnv(async () => {
      assert.equal((await packGlb(file)).report.status, 'compatible_with_warnings');
    });
  });

  test('rejects active textures with invalid sampler index, record, or wrap/filter while preserving unused and valid non-default samplers', async () => {
    const pngUri = 'data:image/png;base64,' + Buffer.from(makePng(1, 1, new Uint8Array([255, 255, 255, 255]))).toString('base64');
    const makeTexGlb = (samplers, textures, matTex = 0) =>
      makeSimpleTriangleGlb({
        ...(samplers !== undefined ? { samplers } : {}),
        images: [{ uri: pngUri }],
        textures,
        materials: [matTex === null ? {} : { pbrMetallicRoughness: { baseColorTexture: { index: matTex } } }],
      });

    const invalidCases = [
      makeTexGlb([{}], [{ source: 0, sampler: 99 }]),
      makeTexGlb(undefined, [{ source: 0, sampler: 0 }]),
      makeTexGlb([null], [{ source: 0, sampler: 0 }]),
      makeTexGlb([[]], [{ source: 0, sampler: 0 }]),
      makeTexGlb([{ wrapS: 12345 }], [{ source: 0, sampler: 0 }]),
      makeTexGlb([{ wrapT: 0 }], [{ source: 0, sampler: 0 }]),
      makeTexGlb([{ magFilter: 9987 }], [{ source: 0, sampler: 0 }]),
      makeTexGlb([{ minFilter: 12345 }], [{ source: 0, sampler: 0 }]),
    ];
    for (const glb of invalidCases) {
      const rep = inspectGlb(glb);
      assert.equal(rep.ok, false);
      assert.equal(rep.status, 'rejected');
      assert(rep.features.rejected.some((i) => i.code === 'texture.invalid_sampler'));
      assert(!rep.features.approximated.some((i) => i.code === 'texture.sampler_mode'));
      assert(rep.fixes.some((f) => f.id === 'fix-texture-sampler' && f.severity === 'rejected'));
      await assert.rejects(packGlb(glb), (err) =>
        err.report?.ok === false &&
        err.report.features.rejected.length === 1 &&
        err.report.features.rejected[0].code === 'texture.invalid_sampler' &&
        err.report.fixes.some((f) => f.id === 'fix-texture-sampler'),
      );
    }

    // Unused textures with invalid samplers stay compatible
    const unusedBad = makeTexGlb(
      [null, { wrapS: 12345 }],
      [{ source: 0, sampler: 99 }, { source: 0, sampler: 0 }, { source: 0, sampler: 1 }],
      null,
    );
    assert.equal(inspectGlb(unusedBad).status, 'compatible');
    assert.equal((await packGlb(unusedBad)).report.status, 'compatible');

    // Valid non-default sampler still warns as approximated
    const nonDefault = makeTexGlb([{ wrapS: 33071, magFilter: 9728 }], [{ source: 0, sampler: 0 }]);
    const nonDefaultRep = inspectGlb(nonDefault);
    assert.equal(nonDefaultRep.status, 'compatible_with_warnings');
    assert(nonDefaultRep.features.approximated.some((i) => i.code === 'texture.sampler_mode'));
    assert(nonDefaultRep.fixes.some((f) => f.id === 'adjust-sampler-uvs'));
    await withMockBrowserImageEnv(async () => {
      assert.equal((await packGlb(nonDefault)).report.status, 'compatible_with_warnings');
    });
  });
});

const makeCameraGlb = (cameras, camNodes = [{ name: 'Cam', camera: 0 }]) =>
  makeSimpleTriangleGlb({
    scenes: [{ nodes: [0, ...camNodes.map((_, i) => i + 1)] }],
    nodes: [{ name: 'TriNode', mesh: 0 }, ...camNodes],
    ...(cameras !== undefined ? { cameras } : {}),
  });

describe('import-report: glTF 2.0 core cameras', () => {
  test('warns once on valid perspective/orthographic cameras, preserves pack bytes, and respects active scene', async () => {
    const base = await packGlb(makeSimpleTriangleGlb({
      scenes: [{ nodes: [0, 1] }],
      nodes: [{ name: 'TriNode', mesh: 0 }, { name: 'Cam' }],
    }));
    assert.deepEqual(base.warnings, []);
    assert.equal(base.report.status, 'compatible');

    const validCams = [
      { type: 'perspective', perspective: { yfov: Math.PI / 4, aspectRatio: 16 / 9, znear: 0.1, zfar: 100 } },
      { type: 'perspective', perspective: { yfov: Math.PI / 3, znear: 0.05 } }, // infinite-far
      { type: 'perspective', perspective: { yfov: 3.5, znear: 0.1, zfar: 10 } }, // SHOULD < pi
      { type: 'orthographic', orthographic: { xmag: 2.5, ymag: 1.5, znear: 0, zfar: 50 } },
      { type: 'orthographic', orthographic: { xmag: -2.5, ymag: -1.5, znear: 0.25, zfar: 20 } }, // SHOULD > 0
    ];
    const expectedMsg = 'The pack omits cameras. The web viewer opens in orbit and can use a supported file camera separately. First camera at nodes[1].camera.';
    for (const cam of validCams) {
      const glb = makeCameraGlb([cam]);
      const rep = inspectGlb(glb);
      assert.equal(rep.status, 'compatible_with_warnings');
      const items = rep.features.approximated.filter((i) => i.code === 'scene.cameras_omitted');
      assert.equal(items.length, 1);
      assert.equal(items[0].detail, expectedMsg);
      assert.equal(formatImportReportText(rep).split('nodes[1].camera').length, 2);
      assert.deepEqual(items[0].examples, ['nodes[1].camera']);
      const packed = await packGlb(glb);
      assert.equal(Buffer.compare(Buffer.from(packed.bytes), Buffer.from(base.bytes)), 0);
      assert.deepEqual(packed.warnings, [expectedMsg]);
    }

    // Multiple camera nodes warn once; repeated camera index validated once
    const multi = makeCameraGlb(
      [validCams[1], validCams[3]],
      [{ name: 'A', camera: 0 }, { name: 'B', camera: 0 }, { name: 'C', camera: 1 }],
    );
    const multiPacked = await packGlb(multi);
    assert.deepEqual(multiPacked.warnings, [expectedMsg]);
    assert.equal(multiPacked.report.features.approximated.find((i) => i.code === 'scene.cameras_omitted').count, 3);
    let reads = 0;
    const seen = new Set();
    const tracked = [{ get type() { reads++; return 'perspective'; }, perspective: { yfov: 0.8, znear: 0.1 } }];
    assert.equal(validateGltfCamera(tracked, 0, 1, seen).ok, true);
    const firstReads = reads;
    assert.equal(validateGltfCamera(tracked, 0, 2, seen).ok, true);
    assert.equal(reads, firstReads);

    // No-camera regression and inactive-scene / unreferenced cameras ignored
    const noCam = await packGlb(makeSimpleTriangleGlb());
    assert.equal(noCam.report.status, 'compatible');
    const inactive = makeSimpleTriangleGlb({
      scene: 0, scenes: [{ nodes: [0] }, { nodes: [1] }],
      nodes: [{ name: 'TriNode', mesh: 0 }, { name: 'Off', camera: 1 }],
      cameras: [validCams[1], { type: 'invalid_in_inactive_scene' }],
    });
    assert.equal(inspectGlb(inactive).status, 'compatible');
    const inactivePacked = await packGlb(inactive);
    assert.deepEqual(inactivePacked.warnings, []);
    assert.equal(Buffer.compare(Buffer.from(inactivePacked.bytes), Buffer.from(noCam.bytes)), 0);
  });

  test('rejects invalid camera containers, indices, objects, types, fields, and non-finite bounds without misclassifying names', async () => {
    const pOk = { yfov: 0.8, znear: 0.1 };
    const oOk = { xmag: 1, ymag: 1, znear: 0, zfar: 10 };
    const badGlbs = [
      makeSimpleTriangleGlb({ cameras: {} }),
      makeCameraGlb(undefined),
      makeCameraGlb([], [{ camera: 0 }]),
      ...[-1, 0.5, '0', null, { toString: 42 }].map((camera) => makeCameraGlb([{ type: 'perspective', perspective: pOk }], [{ camera }])),
      ...[null, [], { perspective: pOk }, { type: 'fisheye', perspective: pOk }, { type: 'toString' }, { type: { toString: 42 } },
        { type: 'perspective' }, { type: 'orthographic' },
        { type: 'perspective', perspective: pOk, orthographic: oOk },
        { type: 'orthographic', orthographic: oOk, perspective: pOk },
        { type: 'perspective', perspective: { znear: 0.1 } }, { type: 'perspective', perspective: { yfov: 0.8 } },
        { type: 'perspective', perspective: { yfov: 0, znear: 0.1 } }, { type: 'perspective', perspective: { yfov: 0.8, znear: 0 } },
        { type: 'perspective', perspective: { yfov: 0.8, znear: 1, zfar: 1 } }, { type: 'perspective', perspective: { yfov: 0.8, znear: 0.1, aspectRatio: 0 } },
        { type: 'orthographic', orthographic: { ymag: 1, znear: 0, zfar: 10 } }, { type: 'orthographic', orthographic: { xmag: 1, znear: 0, zfar: 10 } },
        { type: 'orthographic', orthographic: { xmag: 1, ymag: 1, zfar: 10 } }, { type: 'orthographic', orthographic: { xmag: 1, ymag: 1, znear: 0 } },
        { type: 'orthographic', orthographic: { xmag: 0, ymag: 1, znear: 0, zfar: 10 } }, { type: 'orthographic', orthographic: { xmag: 1, ymag: 0, znear: 0, zfar: 10 } },
        { type: 'orthographic', orthographic: { xmag: 1, ymag: 1, znear: -0.1, zfar: 10 } }, { type: 'orthographic', orthographic: { xmag: 1, ymag: 1, znear: 5, zfar: 5 } },
      ].map((cam) => makeCameraGlb([cam])),
      makeCameraGlb([{ type: 'perspective', perspective: pOk }, { type: 'orthographic', orthographic: { xmag: 1, ymag: 1, znear: 1, zfar: 1 } }], [{ camera: 0 }, { camera: 1 }]),
    ];

    for (const glb of badGlbs) {
      const rep = inspectGlb(glb);
      assert.equal(rep.ok, false);
      assert(rep.features.rejected.some((i) => i.code === 'scene.invalid_camera'));
      assert(!rep.features.approximated.some((i) => i.code === 'scene.cameras_omitted'));
      await assert.rejects(packGlb(glb), (err) =>
        err.report?.ok === false &&
        err.report.features.rejected.some((i) => i.code === 'scene.invalid_camera') &&
        !err.report.features.approximated.some((i) => i.code === 'scene.cameras_omitted'),
      );
    }

    // Non-finite numbers (NaN / Infinity) and untrusted property names in unrelated errors
    assert.equal(validateGltfCamera([{ type: 'perspective', perspective: { yfov: Number.NaN, znear: 0.1 } }], 0, 1).ok, false);
    assert.equal(validateGltfCamera([{ type: 'orthographic', orthographic: { xmag: 1, ymag: Infinity, znear: 0, zfar: 10 } }], 0, 1).ok, false);
    const spoofed = buildImportReportFromError(makeSimpleTriangleGlb(), new Error('Material "cameras[0] camera type": invalid alphaMode'));
    assert(!spoofed.features.rejected.some((i) => i.code === 'scene.invalid_camera'));
  });
});

describe('import-report: material alphaMode, alphaCutoff, and doubleSided parity', () => {
  const makeMatGlb = (mat) => makeSimpleTriangleGlb({ materials: [mat] });

  test('rejects active materials with invalid alphaMode, invalid MASK alphaCutoff, or malformed doubleSided in parity with packGlb', async () => {
    const cases = [
      ...['CUTOUT', 'opaque', '', 1, false, {}, []].map((alphaMode) => [
        { name: 'Foliage_PNG', alphaMode },
        'material.invalid_alpha_mode',
      ]),
      ...[-0.01, 1e39, '0.5', true, {}, []].map((alphaCutoff) => [
        { name: 'Cutout_PNG', alphaMode: 'MASK', alphaCutoff },
        'material.invalid_alpha_cutoff',
      ]),
      ...['true', 'false', 1, 0, {}, []].map((doubleSided) => [
        { name: 'Leaf_PNG', doubleSided },
        'material.invalid_double_sided',
      ]),
    ];

    for (const [mat, expectedCode] of cases) {
      const glb = makeMatGlb(mat);
      const rep = inspectGlb(glb);
      assert.equal(rep.ok, false);
      assert.equal(rep.status, 'rejected');
      assert.equal(rep.features.rejected.length, 1);
      assert.equal(rep.features.rejected[0].code, expectedCode);
      assert(rep.fixes.some((f) => f.id === 'fix-material-alpha' && f.severity === 'rejected'));
      await assert.rejects(
        packGlb(glb),
        (err) =>
          err.report?.ok === false &&
          err.report.features.rejected.length === 1 &&
          err.report.features.rejected[0].code === expectedCode &&
          err.report.fixes.some((f) => f.id === 'fix-material-alpha'),
      );
    }

    // Hostile non-string alphaMode never throws in inspectGlb
    const hostile = makeMatGlb({ name: 'Hostile', alphaMode: { toString: 42 } });
    const hostileRep = inspectGlb(hostile);
    assert.equal(hostileRep.ok, false);
    assert(hostileRep.features.rejected.some((i) => i.code === 'material.invalid_alpha_mode'));
    assert(hostileRep.fixes.some((f) => f.id === 'fix-material-alpha'));
    await assert.rejects(packGlb(hostile), (err) => err.code === 'material.invalid_alpha_mode' && err.report?.features.rejected.length === 1);
  });

  test('preserves valid alpha modes, legal non-negative MASK cutoffs including > 1, ignores non-MASK alphaCutoff, and skips unused materials', async () => {
    const validMats = [
      { alphaMode: 'OPAQUE', doubleSided: false },
      { alphaMode: 'OPAQUE', alphaCutoff: -1 },
      { alphaCutoff: 'ignored-when-opaque' },
      { alphaMode: 'BLEND', alphaCutoff: -0.5, doubleSided: true },
      { alphaMode: 'MASK', doubleSided: true },
      { alphaMode: 'MASK', alphaCutoff: 0 },
      { alphaMode: 'MASK', alphaCutoff: 0.5 },
      { alphaMode: 'MASK', alphaCutoff: 1 },
      { alphaMode: 'MASK', alphaCutoff: 1.5, doubleSided: true },
      { alphaMode: null, alphaCutoff: null, doubleSided: null },
    ];
    for (const mat of validMats) {
      const glb = makeMatGlb(mat);
      assert.equal(inspectGlb(glb).status, 'compatible');
      assert.equal((await packGlb(glb)).report.status, 'compatible');
    }

    // Unused materials (unreferenced and in inactive scene) are skipped
    const unusedGlb = makeSimpleTriangleGlb({
      scene: 0,
      scenes: [{ nodes: [0] }, { nodes: [1] }],
      nodes: [{ name: 'Active', mesh: 0 }, { name: 'Inactive', mesh: 1 }],
      materials: [
        { name: 'Good', alphaMode: 'MASK', alphaCutoff: 0.5, doubleSided: true },
        { name: 'UnusedBadMode', alphaMode: 'CUTOUT', doubleSided: 'yes' },
        { name: 'InactiveBadCutoff', alphaMode: 'MASK', alphaCutoff: -1 },
      ],
      meshes: [
        { primitives: [{ attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 0 }] },
        { primitives: [{ attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 2 }] },
      ],
    });
    assert.equal(inspectGlb(unusedGlb).status, 'compatible');
    assert.equal((await packGlb(unusedGlb)).report.status, 'compatible');
  });
});

describe('import-report: normalTexture.scale and occlusionTexture.strength parity', () => {
  const pngUri =
    'data:image/png;base64,' +
    Buffer.from(makePng(1, 1, new Uint8Array([128, 128, 255, 255]))).toString('base64');

  const makeSlotGlb = (materials, extra = {}) =>
    makeSimpleTriangleGlb({
      images: [{ uri: pngUri }],
      textures: [{ source: 0 }],
      materials,
      ...extra,
    });

  test('rejects active materials with invalid normalTexture.scale or occlusionTexture.strength before decoding and without duplicates after packing', async () => {
    const cases = [
      ...[-0.01, -1, 1e39, null, '1', true, {}, [], { toString: 42 }].map((scale) => [
        { name: 'Brick_PNG', normalTexture: { index: 0, scale } },
        'material.invalid_normal_scale',
        'fix-normal-scale',
      ]),
      ...[1e39, -1e39, null, '0.5', true, {}, [], { toString: 42 }].map((strength) => [
        { name: 'Plaster_PNG', occlusionTexture: { index: 0, strength } },
        'material.invalid_occlusion_strength',
        'fix-occlusion-strength',
      ]),
      [
        { name: 'L'.repeat(300), normalTexture: { index: 0, scale: -2 } },
        'material.invalid_normal_scale',
        'fix-normal-scale',
      ],
      [
        { name: 'O'.repeat(300), occlusionTexture: { index: 0, strength: null } },
        'material.invalid_occlusion_strength',
        'fix-occlusion-strength',
      ],
    ];

    await withMockBrowserImageEnv(async ({ getDecodeCalls }) => {
      for (const [mat, expectedCode, expectedFix] of cases) {
        const glb = makeSlotGlb([mat]);
        const rep = inspectGlb(glb);
        assert.equal(rep.schemaVersion, REPORT_SCHEMA_VERSION);
        assert.equal(rep.ok, false);
        assert.equal(rep.status, 'rejected');
        assert.equal(rep.features.rejected.length, 1);
        assert.equal(rep.features.rejected[0].code, expectedCode);
        assert.equal(rep.features.rejected[0].count, 1);
        assert.equal(rep.features.rejected[0].examples.length, 1);
        assert(rep.features.rejected[0].detail.includes(rep.features.rejected[0].examples[0]));
        assert.deepEqual(
          rep.fixes.map((f) => [f.id, f.severity]),
          [[expectedFix, 'rejected']],
        );

        await assert.rejects(
          packGlb(glb),
          (err) =>
            err.report?.ok === false &&
            err.report.status === 'rejected' &&
            err.report.features.rejected.length === 1 &&
            err.report.features.rejected[0].code === expectedCode &&
            err.report.fixes.length === 1 &&
            err.report.fixes[0].id === expectedFix &&
            err.report.fixes[0].severity === 'rejected',
        );
      }
      assert.equal(getDecodeCalls(), 0);
    });

    // Non-finite JS numbers (NaN / Infinity) via parsedGlb
    const baseParsed = {
      asset: { version: '2.0' },
      scenes: [{ nodes: [0] }],
      nodes: [{ mesh: 0 }],
      images: [{ uri: pngUri }],
      textures: [{ source: 0 }],
      meshes: [{ primitives: [{ attributes: { POSITION: 0, TEXCOORD_0: 1 }, material: 0 }] }],
      accessors: [
        { count: 3, componentType: 5126, type: 'VEC3' },
        { count: 3, componentType: 5126, type: 'VEC2' },
      ],
    };
    for (const bad of [Number.NaN, Infinity, -Infinity]) {
      const normRep = inspectGlb(null, {
        parsedGlb: { json: { ...baseParsed, materials: [{ name: 'NaNNorm', normalTexture: { index: 0, scale: bad } }] }, binChunk: null },
      });
      assert.equal(normRep.status, 'rejected');
      assert(normRep.features.rejected.some((i) => i.code === 'material.invalid_normal_scale'));
      const occRep = inspectGlb(null, {
        parsedGlb: { json: { ...baseParsed, materials: [{ name: 'NaNOcc', occlusionTexture: { index: 0, strength: bad } }] }, binChunk: null },
      });
      assert.equal(occRep.status, 'rejected');
      assert(occRep.features.rejected.some((i) => i.code === 'material.invalid_occlusion_strength'));
    }
  });

  test('warns before decoding on clamped normalTexture.scale (> 8) and occlusionTexture.strength (< 0 or > 1) and avoids duplicates after packing', async () => {
    const cases = [
      [{ name: 'DeepBump', normalTexture: { index: 0, scale: 8.01 } }, 'material.clamped_normal_scale', 'fix-normal-scale'],
      [{ name: 'HugeBump', normalTexture: { index: 0, scale: 12 } }, 'material.clamped_normal_scale', 'fix-normal-scale'],
      [{ name: 'NegAO', occlusionTexture: { index: 0, strength: -0.01 } }, 'material.clamped_occlusion_strength', 'fix-occlusion-strength'],
      [{ name: 'NegAOFull', occlusionTexture: { index: 0, strength: -1 } }, 'material.clamped_occlusion_strength', 'fix-occlusion-strength'],
      [{ name: 'OverAO', occlusionTexture: { index: 0, strength: 1.01 } }, 'material.clamped_occlusion_strength', 'fix-occlusion-strength'],
      [{ name: 'OverAOHigh', occlusionTexture: { index: 0, strength: 2.5 } }, 'material.clamped_occlusion_strength', 'fix-occlusion-strength'],
    ];

    await withMockBrowserImageEnv(async ({ getDecodeCalls }) => {
      for (const [mat, expectedCode, expectedFix] of cases) {
        const glb = makeSlotGlb([mat]);
        const before = getDecodeCalls();
        const rep = inspectGlb(glb);
        assert.equal(getDecodeCalls(), before);
        assert.equal(rep.ok, true);
        assert.equal(rep.status, 'compatible_with_warnings');
        assert.equal(rep.summary.badge, 'Warnings');
        assert.equal(rep.features.approximated.length, 1);
        assert.equal(rep.features.approximated[0].code, expectedCode);
        assert.equal(rep.features.approximated[0].count, 1);
        assert.deepEqual(rep.features.approximated[0].examples, [mat.name]);
        assert(rep.features.approximated[0].detail.includes(mat.name));
        assert.deepEqual(
          rep.fixes.map((f) => [f.id, f.severity]),
          [[expectedFix, 'approximated']],
        );

        const packed = await packGlb(glb);
        assert.equal(packed.report.ok, true);
        assert.equal(packed.report.status, 'compatible_with_warnings');
        assert.equal(packed.report.features.approximated.length, 1);
        assert.equal(packed.report.features.approximated[0].code, expectedCode);
        assert.equal(packed.report.features.approximated[0].count, 1);
        assert(!packed.report.features.approximated.some((i) => i.code === 'material.clamped_factor'));
        assert.deepEqual(
          packed.report.fixes.map((f) => [f.id, f.severity]),
          [[expectedFix, 'approximated']],
        );
      }

      // Multiple affected materials aggregate cleanly, respect example cap, and coexist with other clamped factors
      const mats = Array.from({ length: 6 }, (_, i) => ({
        name: `Bump${i}`,
        pbrMetallicRoughness: i === 0 ? { roughnessFactor: 2 } : undefined,
        normalTexture: { index: 0, scale: 9 + i },
      }));
      const multiGlb = makeSlotGlb(mats, {
        meshes: [
          {
            primitives: mats.map((_, i) => ({
              attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 },
              indices: 3,
              material: i,
            })),
          },
        ],
      });
      const multiPacked = await packGlb(multiGlb);
      const normalItem = multiPacked.report.features.approximated.find(
        (i) => i.code === 'material.clamped_normal_scale',
      );
      const factorItem = multiPacked.report.features.approximated.find(
        (i) => i.code === 'material.clamped_factor',
      );
      assert.equal(normalItem.count, 6);
      assert.equal(normalItem.examples.length, REPORT_LIMITS.maxExamplesPerIssue);
      assert.equal(factorItem.count, 1);
      assert.equal(
        multiPacked.report.fixes.filter((f) => f.id === 'fix-normal-scale').length,
        1,
      );
    });
  });

  test('preserves defaults, zero, thresholds, unused texture slots, and unused materials', async () => {
    const validMats = [
      { name: 'NoSlots', pbrMetallicRoughness: { baseColorFactor: [1, 1, 1, 1] } },
      { name: 'DefaultNormal', normalTexture: { index: 0 } },
      { name: 'ZeroNormal', normalTexture: { index: 0, scale: 0 } },
      { name: 'MaxNormal', normalTexture: { index: 0, scale: 8 } },
      { name: 'DefaultAO', occlusionTexture: { index: 0 } },
      { name: 'ZeroAO', occlusionTexture: { index: 0, strength: 0 } },
      { name: 'MaxAO', occlusionTexture: { index: 0, strength: 1 } },
      { name: 'BothExact', normalTexture: { index: 0, scale: 1 }, occlusionTexture: { index: 0, strength: 0.5 } },
    ];

    await withMockBrowserImageEnv(async () => {
      for (const mat of validMats) {
        const glb = makeSlotGlb([mat]);
        const rep = inspectGlb(glb);
        assert.equal(rep.status, 'compatible');
        assert.equal(rep.summary.badge, 'Ready');
        assert.equal(rep.fixes.length, 0);
        const packed = await packGlb(glb);
        assert.equal(packed.report.status, 'compatible');
        assert.deepEqual(packed.warnings, []);
      }

      // Unused materials (unreferenced, inactive scene, and non-triangle primitive only) are skipped
      const unusedGlb = makeSlotGlb(
        [
          { name: 'ActiveGood', normalTexture: { index: 0, scale: 1 }, occlusionTexture: { index: 0, strength: 1 } },
          { name: 'UnrefBad', normalTexture: { index: 0, scale: -5 }, occlusionTexture: { index: 0, strength: 'bad' } },
          { name: 'InactiveClamped', normalTexture: { index: 0, scale: 20 }, occlusionTexture: { index: 0, strength: -0.5 } },
          { name: 'LinesOnlyBad', normalTexture: { index: 0, scale: -1 }, occlusionTexture: { index: 0, strength: 3 } },
        ],
        {
          scene: 0,
          scenes: [{ nodes: [0] }, { nodes: [1] }],
          nodes: [{ name: 'Active', mesh: 0 }, { name: 'Inactive', mesh: 1 }],
          meshes: [
            {
              primitives: [
                { attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 0 },
                { mode: 1, attributes: { POSITION: 0 }, material: 3 },
              ],
            },
            {
              primitives: [
                { attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 2 },
              ],
            },
          ],
        },
      );
      const unusedRep = inspectGlb(unusedGlb);
      assert.equal(unusedRep.ok, true);
      assert.equal(unusedRep.features.rejected.length, 0);
      assert(!unusedRep.features.approximated.some((i) => i.code.includes('normal_scale') || i.code.includes('occlusion_strength')));
      const unusedPacked = await packGlb(unusedGlb);
      assert.equal(unusedPacked.report.ok, true);
      assert(!unusedPacked.report.features.approximated.some((i) => i.code.includes('normal_scale') || i.code.includes('occlusion_strength')));
    });
  });
});


describe('import-report: PBR factors before and after packing', () => {
  const mesh = mat => makeSimpleTriangleGlb({ materials: [{ name: 'Metal_PNG', ...mat }] });
  test('rejects broken colour, emissive and surface values with a material fix', async () => {
    for (const mat of [
      { pbrMetallicRoughness: { baseColorFactor: [1, 0, 0] } },
      { pbrMetallicRoughness: { metallicFactor: '1' } },
      { pbrMetallicRoughness: { roughnessFactor: 1e39 } },
      { emissiveFactor: [1, -0.5, 0] },
      { extensions: { KHR_materials_emissive_strength: { emissiveStrength: -1 } } },
      { normalTexture: false },
    ]) {
      const file = mesh(mat);
      const report = inspectGlb(file);
      assert.equal(report.status, 'rejected');
      assert.equal(report.features.rejected[0].code, 'material.invalid_factor');
      assert.equal(report.fixes[0].id, 'fix-pbr-factors');
      await assert.rejects(packGlb(file), err => {
        assert.deepEqual(err.report.features.rejected, report.features.rejected);
        return true;
      });
    }
  });

  test('counts each bad active material and checks late indices before packing', async () => {
    const primitive = material => ({
      attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 },
      indices: 3,
      material,
    });
    const materials = ['bronze', 'stone'].map(name => ({
      name, pbrMetallicRoughness: { metallicFactor: 'bad' },
    }));
    const broken = makeSimpleTriangleGlb({
      materials, meshes: [{ primitives: [primitive(0), primitive(1)] }],
    });
    const issue = inspectGlb(broken).features.rejected[0];
    assert.equal(issue.count, 2);
    assert.deepEqual(issue.examples, ['bronze', 'stone']);
    await assert.rejects(packGlb(broken), error => error.report.features.rejected[0].count === 2);

    const index = REPORT_LIMITS.maxScanItems;
    const library = Array(index).fill({});
    library.push({ name: 'last', pbrMetallicRoughness: { metallicFactor: 9 } });
    const late = makeSimpleTriangleGlb({ materials: library, meshes: [{ primitives: [primitive(index)] }] });
    for (const r of [inspectGlb(late), (await packGlb(late)).report]) {
      assert.equal(r.status, 'compatible_with_warnings');
      assert.deepEqual(r.features.approximated[0].examples, ['last']);
    }
  });

  test('counts clamped channels once and keeps endpoints', async () => {
    for (const [material, count] of [
      [{ pbrMetallicRoughness: { baseColorFactor: [1, -1, 0, 2], metallicFactor: 2 } }, 3],
      [{ emissiveFactor: [1, 1, 1], extensions: { KHR_materials_emissive_strength: { emissiveStrength: 70000 } } }, 3],
      [{ pbrMetallicRoughness: { roughnessFactor: 0, metallicFactor: 1 }, emissiveFactor: [0, 1, 65504] }, 0],
    ]) {
      const file = mesh(material);
      const before = inspectGlb(file);
      const packed = await packGlb(file);
      assert.deepEqual(packed.report.features.approximated, before.features.approximated);
      assert.equal(before.features.approximated.find(f => f.code === 'material.clamped_factor')?.count ?? 0, count);
      assert.equal(packed.warnings.length, count);
    }
  });
});

describe('import-report: KTX2 support, multi-mip preservation, and viewer/game cost parity', () => {
  function extractTextureBlock(text) {
    const lines = text.split('\n');
    const start = lines.findIndex((l) => /^Textures \(\d+\):$/.test(l));
    assert(start >= 0, 'Expected Textures (N): section in viewer report');
    const block = [lines[start]];
    for (let i = start + 1; i < lines.length; ++i) {
      if (lines[i].startsWith('  Total:')) {
        block.push(lines[i]);
        break;
      }
      block.push(lines[i]);
    }
    return block;
  }

  function makeKtx2TriangleGlb(ktxBytes, imageName = 'albedo') {
    const bin = new BinaryBuilder();
    const pos = bin.append(new Float32Array([0, 0, 0, 1, 0, 0, 0, 1, 0]));
    const norm = bin.append(new Float32Array([0, 0, 1, 0, 0, 1, 0, 0, 1]));
    const uv = bin.append(new Float32Array([0, 0, 1, 0, 0, 1]));
    const idx = bin.append(new Uint16Array([0, 1, 2]));
    const img = bin.append(ktxBytes);
    const buf = bin.finish();

    const json = {
      asset: { version: '2.0', generator: 't1-test' },
      extensionsUsed: ['KHR_texture_basisu'],
      extensionsRequired: ['KHR_texture_basisu'],
      scene: 0,
      scenes: [{ nodes: [0] }],
      nodes: [{ name: 'TriNode', mesh: 0 }],
      images: [{ name: imageName, bufferView: 4, mimeType: 'image/ktx2' }],
      textures: [{ extensions: { KHR_texture_basisu: { source: 0 } } }],
      materials: [
        {
          name: 'Clay',
          pbrMetallicRoughness: {
            baseColorFactor: [1, 1, 1, 1],
            baseColorTexture: { index: 0 },
            roughnessFactor: 0.6,
            metallicFactor: 0.0,
          },
        },
      ],
      meshes: [
        {
          name: 'TriMesh',
          primitives: [
            { attributes: { POSITION: 0, NORMAL: 1, TEXCOORD_0: 2 }, indices: 3, material: 0 },
          ],
        },
      ],
      buffers: [{ byteLength: buf.byteLength }],
      bufferViews: [
        { buffer: 0, ...pos },
        { buffer: 0, ...norm },
        { buffer: 0, ...uv },
        { buffer: 0, ...idx },
        { buffer: 0, ...img },
      ],
      accessors: [
        { bufferView: 0, componentType: 5126, count: 3, type: 'VEC3' },
        { bufferView: 1, componentType: 5126, count: 3, type: 'VEC3' },
        { bufferView: 2, componentType: 5126, count: 3, type: 'VEC2' },
        { bufferView: 3, componentType: 5123, count: 3, type: 'SCALAR' },
      ],
    };
    return buildGlb(json, buf);
  }

  test('accepts KHR_texture_basisu KTX2 GLB, decodes exact dimensions and reports packaged cost', async (t) => {
    const skip = basisTestSkipReason('all');
    if (skip) return t.skip(skip);
    const enc = await ensureBasisEncoder();
    const pixels = new Uint8Array(16 * 16 * 4);
    for (let i = 0; i < pixels.length; i += 4) {
      pixels[i] = 180;
      pixels[i + 1] = 90;
      pixels[i + 2] = 40;
      pixels[i + 3] = 255;
    }
    const ktxBytes = encodeKtx2(enc, pixels, 16, 16, { uastc: true, srgb: true, mipGen: true });
    const glb = makeKtx2TriangleGlb(ktxBytes, 'albedo');

    const pre = inspectGlb(glb);
    assert.equal(pre.status, 'compatible');
    assert.equal(pre.textures.length, 1);
    assert.equal(pre.textures[0].width, 16);
    assert.equal(pre.textures[0].height, 16);
    assert.equal(pre.textures[0].levels, 5);
    assert.equal(pre.textures[0].sourceFormat, 'ktx2 (uastc)');
    assert.equal(pre.textures[0].storedBytes, 1364); // 16x16 full RGBA8 mip chain
    assert.equal(pre.textures[0].compressedGpuBytes, 368); // 16x16 full 4x4-block chain (256+64+16+16+16)

    const packedFast = await packGlb(glb, { textures: 'fast' });
    assert.equal(packedFast.report.status, 'compatible');
    assert.equal(packedFast.report.textures.length, 1);
    assert.equal(packedFast.report.textures[0].storedBytes, 1364);
    assert.match(formatImportReportText(packedFast.report), /Packaged \(--textures compressed\): stored=368 B, GPU BC=368 B, ASTC=368 B, uncompressed=1\.3 KiB/);

    // Exact line-by-line parity between browser viewer and game model importer in both fast and compressed modes.
    const dir = mkdtempSync(join(tmpdir(), 'raysynapse-viewer-parity-'));
    try {
      const glbPath = join(dir, 'ktx2.glb');
      writeFileSync(glbPath, new Uint8Array(glb));
      for (const mode of ['fast', 'compressed']) {
        const viewerPacked = await packGlb(glb, { textures: mode });
        const gameImported = await importModel(glbPath, join(dir, `game-${mode}.pack`), { textures: mode });
        const viewerLines = extractTextureBlock(formatImportReportText(viewerPacked.report));
        const gameLines = formatTextureCosts(gameImported.textures);
        assert.deepEqual(viewerLines, gameLines, `Viewer and game texture cost lines must match exactly in ${mode} mode`);
      }
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  test('preserves authored KTX2 mip levels instead of regenerating from mip 0 (M6)', async () => {
    // Use custom decodeKtx2 returning distinct authored colours per mip level (mip0=red, mip1=green, mip2=blue)
    // and verify the packed SCENE001 payload keeps the authored mip1/mip2 bytes verbatim.
    const ktxStub = new Uint8Array(160);
    const dv = new DataView(ktxStub.buffer);
    const magic = [0xab, 0x4b, 0x54, 0x58, 0x20, 0x32, 0x30, 0xbb, 0x0d, 0x0a, 0x1a, 0x0a];
    magic.forEach((b, i) => { ktxStub[i] = b; });
    dv.setUint32(20, 4, true); // width = 4
    dv.setUint32(24, 4, true); // height = 4
    dv.setUint32(40, 3, true); // levelCount = 3 (4x4, 2x2, 1x1)
    dv.setUint32(48, 104, true); // dfdOffset
    dv.setUint32(52, 44, true); // dfdSize
    ktxStub[104 + 12] = 166; // KHR_DF_MODEL_UASTC

    const fill = (n, r, g, b) => {
      const a = new Uint8Array(n * 4);
      for (let i = 0; i < a.length; i += 4) { a[i] = r; a[i + 1] = g; a[i + 2] = b; a[i + 3] = 255; }
      return a;
    };
    const mip0 = fill(16, 250, 10, 10);
    const mip1 = fill(4, 10, 240, 10);
    const mip2 = fill(1, 10, 10, 250);
    const glb = makeKtx2TriangleGlb(ktxStub, 'authored');

    const packed = await packGlb(glb, {
      decodeKtx2: async () => ({ width: 4, height: 4, data: mip0, mips: [mip0, mip1, mip2] }),
    });
    // SCENE002 stores the raw texture mip bytes (mip0: 64B, mip1: 16B, mip2: 4B) right before the 4-byte extensionCount.
    const texEnd = packed.bytes.byteLength - 4;
    const tail = packed.bytes.subarray(texEnd - (64 + 16 + 4), texEnd);
    assert.deepEqual(tail.subarray(0, 64), mip0, 'mip 0 should match authored red');
    assert.deepEqual(tail.subarray(64, 80), mip1, 'mip 1 should preserve authored green (not regenerated red)');
    assert.deepEqual(tail.subarray(80, 84), mip2, 'mip 2 should preserve authored blue (not regenerated red)');
  });
});
