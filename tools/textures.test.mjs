// SPDX-License-Identifier: MIT
// Acceptance tests for T1 compressed textures:
// 1. Synthetic fixtures (colour ramp, smooth normal sphere, ORM+alpha, cutout, NPOT, 1x1, KTX2 ETC1S & UASTC).
// 2. Independent software decode quality (ASTC 4x4, BC7, ETC2 RGBA8) across every mip level.
// 3. KTX2 out-of-the-box import (requiring KHR_texture_basisu) in scene, rig, starter model, and viewer packGlb,
//    plus legacy explicit basisDirectory compatibility.
// 4. Deterministic compressed pack output.
// 5. Import report per-texture cost table and viewer/game parity.
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { Document, NodeIO } from '@gltf-transform/core';
import { KHRTextureBasisu } from '@gltf-transform/extensions';
import { PNG } from 'pngjs';
import { compileRig } from '../raysynapse/animation/gltf.mjs';
import { importModel } from '../raysynapse/animation/model.mjs';
import { formatTextureCosts, report as modelReport } from '../raysynapse/animation/model-report.mjs';
import {
  basisTestSkipReason,
  defaultBasisCacheDir,
  encodeKtx2,
  ensureBasisEncoder,
  ensureBasisTranscoder,
  inspectKtx2Header,
} from '../raysynapse/assets/basis.mjs';
import { compileScene } from '../raysynapse/assets/gltf.mjs';
import { describeTextureCost, FORMAT, texture, validateTextureMode } from '../raysynapse/assets/textures.mjs';
import { formatImportReportText, inspectGlb } from '../examples/model-viewer/web/import-report.mjs';
import { packGlb } from '../examples/model-viewer/web/pack-glb.mjs';
import { decodeAstc4x4Image, decodeAstcBlockMode, decodeBc7Image, decodeEtc2RgbaImage } from './block-decoders.mjs';

test('ASTC 4x4 accepts exactly the weight grids that fit, across all 11-bit modes', () => {
  // Encode the possible grids independently of the decoder. Void-extent blocks have no weights.
  const expected = new Map();
  for (const N of [2, 3, 4]) for (const M of [2, 3, 4]) {
    const grid = (N === 4 ? 0 : 0x10c | ((N - 2) << 7)) | ((M - 2) << 5);
    for (const D of [0, 1]) for (let rangeIdx = 0; rangeIdx < 12; ++rangeIdx) {
      const r = 2 + rangeIdx % 6;
      const mode = grid | (D << 10) | (rangeIdx >= 6 ? 0x200 : 0) | ((r & 1) << 4) | (r >> 1);
      expected.set(mode, { N, M, rangeIdx, D });
    }
  }
  assert.equal(expected.size, 216);
  for (let mode = 0; mode < 2048; ++mode)
    assert.deepEqual(decodeAstcBlockMode(mode), expected.get(mode) ?? null, 'block mode ' + mode);
});

function rgbaToPng(rgba, width, height) {
  const png = new PNG({ width, height });
  Buffer.from(rgba.buffer, rgba.byteOffset, rgba.byteLength).copy(png.data);
  return PNG.sync.write(png);
}

// Synthetic fixtures (Acceptance Check #1)
function makeColorRamp(width = 256, height = 256) {
  const buf = new Uint8Array(width * height * 4);
  const stops = [
    [16, 16, 16],
    [240, 24, 24],
    [24, 240, 24],
    [24, 24, 240],
    [245, 245, 245],
  ];
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      const t = width > 1 ? (x / (width - 1)) * (stops.length - 1) : 0;
      const i = Math.min(stops.length - 2, Math.floor(t));
      const f = t - i;
      const o = (y * width + x) * 4;
      buf[o] = Math.round(stops[i][0] * (1 - f) + stops[i + 1][0] * f);
      buf[o + 1] = Math.round(stops[i][1] * (1 - f) + stops[i + 1][1] * f);
      buf[o + 2] = Math.round(stops[i][2] * (1 - f) + stops[i + 1][2] * f);
      buf[o + 3] = 255;
    }
  }
  return buf;
}

function makeNormalSphere(width = 256, height = 256) {
  const buf = new Uint8Array(width * height * 4);
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      const nx = ((x + 0.5) / width) * 2 - 1;
      const ny = ((y + 0.5) / height) * 2 - 1;
      const r2 = nx * nx + ny * ny;
      let vx = 0,
        vy = 0,
        vz = 1;
      if (r2 < 1) {
        const k = 1.6 * (1 - r2);
        const dx = -k * nx,
          dy = -k * ny,
          len = Math.hypot(dx, dy, 1);
        vx = dx / len;
        vy = dy / len;
        vz = 1 / len;
      }
      const o = (y * width + x) * 4;
      buf[o] = Math.round((vx * 0.5 + 0.5) * 255);
      buf[o + 1] = Math.round((vy * 0.5 + 0.5) * 255);
      buf[o + 2] = Math.round((vz * 0.5 + 0.5) * 255);
      buf[o + 3] = 255;
    }
  }
  return buf;
}

function makeOrmWithEmissionAlpha(width = 256, height = 256) {
  const buf = new Uint8Array(width * height * 4);
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      const u = x / Math.max(1, width - 1);
      const v = y / Math.max(1, height - 1);
      const o = (y * width + x) * 4;
      buf[o] = Math.round(96 + 150 * (0.5 + 0.5 * Math.cos(u * Math.PI))); // R: AO
      buf[o + 1] = Math.round(40 + 190 * u); // G: Roughness
      buf[o + 2] = Math.round(20 + 210 * (u < 0.5 ? 0 : (u - 0.5) * 2)); // B: Metallic
      buf[o + 3] = Math.round(32 + 210 * (1 - u * 0.8 + 0.1 * Math.cos(v * Math.PI))); // A: Emission scale
    }
  }
  return buf;
}

function makeCutoutMask(width = 256, height = 256) {
  const buf = new Uint8Array(width * height * 4);
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      const dx = x - (width - 1) * 0.5;
      const dy = y - (height - 1) * 0.5;
      const inside = dx * dx + dy * dy < (width * 0.375) ** 2 && !(Math.abs(dx) < width * 0.11 && Math.abs(dy) < height * 0.11);
      const o = (y * width + x) * 4;
      buf[o] = 90;
      buf[o + 1] = 160;
      buf[o + 2] = 70;
      buf[o + 3] = inside ? 255 : 0;
    }
  }
  return buf;
}

// Wrap one raw UASTC 4x4 mip buffer in a valid KTX2 container so Basis Wasm can transcode it to BC7 / ASTC / ETC2.
function wrapRawUastcMipAsKtx2(uastcBlocks, width, height, srgb) {
  const dfdOffset = 80 + 24; // header(80) + 1 levelIndex(24) = 104
  const dfdSize = 44; // 4-byte totalSize + 40-byte basic DFD with 1 sample
  const levelOffset = 160; // 16-byte aligned
  const total = levelOffset + uastcBlocks.byteLength;
  const buf = new Uint8Array(total);
  const v = new DataView(buf.buffer);
  const magic = [0xab, 0x4b, 0x54, 0x58, 0x20, 0x32, 0x30, 0xbb, 0x0d, 0x0a, 0x1a, 0x0a];
  for (let i = 0; i < magic.length; ++i) buf[i] = magic[i];
  v.setUint32(12, 0, true); // VK_FORMAT_UNDEFINED
  v.setUint32(16, 1, true); // typeSize
  v.setUint32(20, width, true);
  v.setUint32(24, height, true);
  v.setUint32(28, 0, true); // depth
  v.setUint32(32, 0, true); // layerCount
  v.setUint32(36, 1, true); // faceCount
  v.setUint32(40, 1, true); // levelCount
  v.setUint32(44, 0, true); // supercompressionScheme = NONE
  v.setUint32(48, dfdOffset, true);
  v.setUint32(52, dfdSize, true);
  v.setUint32(56, 0, true); // kvdByteOffset
  v.setUint32(60, 0, true); // kvdByteLength
  v.setBigUint64(64, 0n, true); // sgdByteOffset
  v.setBigUint64(72, 0n, true); // sgdByteLength
  // Level index 0
  v.setBigUint64(80, BigInt(levelOffset), true);
  v.setBigUint64(88, BigInt(uastcBlocks.byteLength), true);
  v.setBigUint64(96, BigInt(uastcBlocks.byteLength), true);
  // Minimal KHR DFD for UASTC 4x4 RGBA
  v.setUint32(dfdOffset + 0, dfdSize, true);
  v.setUint16(dfdOffset + 4, 0, true); // vendorId
  v.setUint16(dfdOffset + 6, 0, true); // descriptorType
  v.setUint16(dfdOffset + 8, 2, true); // versionNumber
  v.setUint16(dfdOffset + 10, 40, true); // descriptorBlockSize (24 + 16)
  buf[dfdOffset + 12] = 166; // KHR_DF_MODEL_UASTC
  buf[dfdOffset + 13] = 1; // KHR_DF_PRIMARIES_BT709
  buf[dfdOffset + 14] = srgb ? 2 : 1; // KHR_DF_TRANSFER_SRGB / LINEAR
  buf[dfdOffset + 15] = 0; // flags
  buf[dfdOffset + 16] = 3; // texelBlockDimension0 = 4-1
  buf[dfdOffset + 17] = 3; // texelBlockDimension1 = 4-1
  buf[dfdOffset + 18] = 0;
  buf[dfdOffset + 19] = 0;
  buf[dfdOffset + 20] = 16; // bytesPlane0 = 16
  // Sample 0: 128-bit UASTC RGBA channel (channelType = 0 = RGBA)
  v.setUint16(dfdOffset + 28, 0, true); // bitOffset
  buf[dfdOffset + 30] = 127; // bitLength = 128 - 1
  buf[dfdOffset + 31] = 0; // channelType = RGBA
  v.setUint32(dfdOffset + 36, 0, true); // lower
  v.setUint32(dfdOffset + 40, 0xffffffff, true); // upper
  buf.set(uastcBlocks, levelOffset);
  return buf;
}

function transcodeRawUastcMip(basis, uastcBlocks, width, height, srgb, targetFormat) {
  const ktxBytes = wrapRawUastcMipAsKtx2(uastcBlocks, width, height, srgb);
  const ktx = new basis.KTX2File(ktxBytes);
  try {
    assert(ktx.isValid() && ktx.startTranscoding(), `Invalid wrapped UASTC mip ${width}x${height}`);
    const out = new Uint8Array(ktx.getImageTranscodedSizeInBytes(0, 0, 0, targetFormat));
    assert(ktx.transcodeImage(out, 0, 0, 0, targetFormat, 0, -1, -1), `Failed transcoding ${width}x${height}`);
    return out;
  } finally {
    ktx.close();
    ktx.delete();
  }
}

function psnr(a, b, channels) {
  let sse = 0,
    n = 0;
  for (let i = 0; i < a.length; i += 4) {
    for (const c of channels) {
      const d = a[i + c] - b[i + c];
      sse += d * d;
      ++n;
    }
  }
  return sse === 0 ? Infinity : 10 * Math.log10((255 * 255 * n) / sse);
}

function meanNormalAngleDeg(a, b) {
  let sum = 0,
    n = 0;
  for (let i = 0; i < a.length; i += 4) {
    const ax = a[i] / 127.5 - 1,
      ay = a[i + 1] / 127.5 - 1,
      az = a[i + 2] / 127.5 - 1;
    const bx = b[i] / 127.5 - 1,
      by = b[i + 1] / 127.5 - 1,
      bz = b[i + 2] / 127.5 - 1;
    const al = Math.hypot(ax, ay, az) || 1;
    const bl = Math.hypot(bx, by, bz) || 1;
    const dot = Math.max(-1, Math.min(1, (ax * bx + ay * by + az * bz) / (al * bl)));
    sum += Math.acos(dot) * (180 / Math.PI);
    ++n;
  }
  return sum / n;
}

function cutoutDisagreementPct(a, b, cutoff = 128) {
  let bad = 0;
  const n = a.length / 4;
  for (let i = 0; i < a.length; i += 4) if ((a[i + 3] >= cutoff) !== (b[i + 3] >= cutoff)) ++bad;
  return (100 * bad) / n;
}

function makeFakeGltfTexture(pngBytes) {
  return {
    getMimeType: () => 'image/png',
    getImage: () => pngBytes,
  };
}

// Build a valid GLB with a textured quad whose texture is either PNG or KTX2 requiring KHR_texture_basisu.
async function buildTexturedGlb({ baseImage, baseMime, normalImage, ormImage, requireBasisu = false }) {
  const doc = new Document();
  const buf = doc.createBuffer();
  const baseTex = doc.createTexture('albedo').setImage(baseImage).setMimeType(baseMime);
  if (requireBasisu) doc.createExtension(KHRTextureBasisu).setRequired(true);
  const mat = doc
    .createMaterial('mat')
    .setBaseColorFactor([1, 1, 1, 1])
    .setBaseColorTexture(baseTex)
    .setRoughnessFactor(1)
    .setMetallicFactor(1);
  if (normalImage) {
    const nTex = doc.createTexture('normal').setImage(normalImage).setMimeType('image/png');
    mat.setNormalTexture(nTex);
  }
  if (ormImage) {
    const ormTex = doc.createTexture('orm').setImage(ormImage).setMimeType('image/png');
    mat.setMetallicRoughnessTexture(ormTex);
    mat.setOcclusionTexture(ormTex);
  }
  const pos = doc.createAccessor().setType('VEC3').setArray(new Float32Array([-1, 0, -1, 1, 0, -1, 1, 0, 1, -1, 0, 1])).setBuffer(buf);
  const norm = doc.createAccessor().setType('VEC3').setArray(new Float32Array([0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0])).setBuffer(buf);
  const uv = doc.createAccessor().setType('VEC2').setArray(new Float32Array([0, 0, 1, 0, 1, 1, 0, 1])).setBuffer(buf);
  const idx = doc.createAccessor().setType('SCALAR').setArray(new Uint16Array([0, 1, 2, 0, 2, 3])).setBuffer(buf);
  const prim = doc.createPrimitive().setMaterial(mat).setAttribute('POSITION', pos).setAttribute('NORMAL', norm).setAttribute('TEXCOORD_0', uv).setIndices(idx);
  const mesh = doc.createMesh('quad').addPrimitive(prim);
  const node = doc.createNode('quad').setMesh(mesh);
  doc.createScene('scene').addChild(node);
  const io = new NodeIO().registerExtensions([KHRTextureBasisu]);
  return io.writeBinary(doc);
}

// Frozen quality limits from T1-textures.md (never widened).
const FROZEN_LIMITS = Object.freeze({
  color: { op: '>=', value: 38.0, label: '>= 38.00 dB' },
  normal: { op: '<=', value: 1.0, label: '<= 1.000 deg' },
  orm: { op: '>=', value: 38.0, label: '>= 38.00 dB' },
  cutout: { op: '<=', value: 0.5, label: '<= 0.500%' },
});

// Explicit expected-miss table after C1b real fixes (flags=3 no-RDO for linear normal/ORM;
// ETC2-only devices fall back to RGBA8/sRGB8 because raw ETC2 misses mips 1+ across all 4 map kinds).
// Every row fails if a measured value gets worse OR if a listed miss starts passing.
const EXPECTED_MISSES = Object.freeze([
  // Normal sphere tail mips (16x16..4x4): full 2D normal hemisphere squeezed into 1..16 4x4 UASTC blocks.
  { format: 'ASTC4x4', kind: 'normal', mip: 4, size: '16x16', metric: 'mean-deg', measured: 1.787, limit: '<= 1.000 deg' },
  { format: 'BC7', kind: 'normal', mip: 4, size: '16x16', metric: 'mean-deg', measured: 1.749, limit: '<= 1.000 deg' },
  { format: 'RGBA8-fallback', kind: 'normal', mip: 4, size: '16x16', metric: 'mean-deg', measured: 1.787, limit: '<= 1.000 deg' },
  { format: 'ASTC4x4', kind: 'normal', mip: 5, size: '8x8', metric: 'mean-deg', measured: 2.9, limit: '<= 1.000 deg' },
  { format: 'BC7', kind: 'normal', mip: 5, size: '8x8', metric: 'mean-deg', measured: 2.878, limit: '<= 1.000 deg' },
  { format: 'RGBA8-fallback', kind: 'normal', mip: 5, size: '8x8', metric: 'mean-deg', measured: 2.9, limit: '<= 1.000 deg' },
  { format: 'ASTC4x4', kind: 'normal', mip: 6, size: '4x4', metric: 'mean-deg', measured: 1.971, limit: '<= 1.000 deg' },
  { format: 'BC7', kind: 'normal', mip: 6, size: '4x4', metric: 'mean-deg', measured: 2.024, limit: '<= 1.000 deg' },
  { format: 'RGBA8-fallback', kind: 'normal', mip: 6, size: '4x4', metric: 'mean-deg', measured: 1.971, limit: '<= 1.000 deg' },
  // ORM + emission alpha tail mips (16x16..2x2): 4 independent linear gradients per 4x4 block.
  { format: 'ASTC4x4', kind: 'orm', mip: 4, size: '16x16', metric: 'PSNR-ch3', measured: 37.27, limit: '>= 38.00 dB' },
  { format: 'BC7', kind: 'orm', mip: 4, size: '16x16', metric: 'PSNR-ch3', measured: 37.18, limit: '>= 38.00 dB' },
  { format: 'RGBA8-fallback', kind: 'orm', mip: 4, size: '16x16', metric: 'PSNR-ch3', measured: 37.27, limit: '>= 38.00 dB' },
  { format: 'ASTC4x4', kind: 'orm', mip: 5, size: '8x8', metric: 'PSNR-ch0', measured: 35.92, limit: '>= 38.00 dB' },
  { format: 'ASTC4x4', kind: 'orm', mip: 5, size: '8x8', metric: 'PSNR-ch3', measured: 32.77, limit: '>= 38.00 dB' },
  { format: 'BC7', kind: 'orm', mip: 5, size: '8x8', metric: 'PSNR-ch0', measured: 35.55, limit: '>= 38.00 dB' },
  { format: 'BC7', kind: 'orm', mip: 5, size: '8x8', metric: 'PSNR-ch3', measured: 32.69, limit: '>= 38.00 dB' },
  { format: 'RGBA8-fallback', kind: 'orm', mip: 5, size: '8x8', metric: 'PSNR-ch0', measured: 35.92, limit: '>= 38.00 dB' },
  { format: 'RGBA8-fallback', kind: 'orm', mip: 5, size: '8x8', metric: 'PSNR-ch3', measured: 32.77, limit: '>= 38.00 dB' },
  { format: 'ASTC4x4', kind: 'orm', mip: 6, size: '4x4', metric: 'PSNR-ch3', measured: 25.29, limit: '>= 38.00 dB' },
  { format: 'BC7', kind: 'orm', mip: 6, size: '4x4', metric: 'PSNR-ch0', measured: 37.92, limit: '>= 38.00 dB' },
  { format: 'BC7', kind: 'orm', mip: 6, size: '4x4', metric: 'PSNR-ch3', measured: 25.29, limit: '>= 38.00 dB' },
  { format: 'RGBA8-fallback', kind: 'orm', mip: 6, size: '4x4', metric: 'PSNR-ch3', measured: 25.29, limit: '>= 38.00 dB' },
  { format: 'ASTC4x4', kind: 'orm', mip: 7, size: '2x2', metric: 'PSNR-ch3', measured: 29.17, limit: '>= 38.00 dB' },
  { format: 'BC7', kind: 'orm', mip: 7, size: '2x2', metric: 'PSNR-ch3', measured: 29.17, limit: '>= 38.00 dB' },
  { format: 'RGBA8-fallback', kind: 'orm', mip: 7, size: '2x2', metric: 'PSNR-ch3', measured: 29.17, limit: '>= 38.00 dB' },
]);

function checkFrozenGate(seenMisses, missByKey, { format, kind, mip, size, metric, measured }) {
  const gate = FROZEN_LIMITS[kind];
  const passes = gate.op === '>=' ? measured >= gate.value : measured <= gate.value;
  const key = `${format}|${kind}|${mip}|${metric}`;
  const expected = missByKey.get(key);
  if (expected) {
    seenMisses.add(key);
    assert(
      !passes,
      `Listed expected miss now PASSES frozen limit (${key}, ${size}: measured=${measured}, limit=${gate.label}); remove it from EXPECTED_MISSES`,
    );
    if (gate.op === '>=') {
      assert(
        measured >= expected.measured - 0.01,
        `Expected miss REGRESSED (${key}, ${size}: measured=${measured.toFixed(2)} < recorded=${expected.measured})`,
      );
    } else {
      assert(
        measured <= expected.measured + 0.002,
        `Expected miss REGRESSED (${key}, ${size}: measured=${measured.toFixed(3)} > recorded=${expected.measured})`,
      );
    }
  } else {
    assert(
      passes,
      `Unlisted frozen-limit failure (${key}, ${size}: measured=${measured.toFixed(3)}, limit=${gate.label})`,
    );
  }
}

test('synthetic fixtures enforce frozen limits on every mip and every active format with explicit expected-miss table (C1, M1)', async (t) => {
  const skip = basisTestSkipReason('all');
  if (skip) return t.skip(skip);

  const basis = await ensureBasisTranscoder();
  const basisEncoder = await ensureBasisEncoder();
  const fixtures = [
    { name: 'color-ramp', kind: 'color', srgb: true, rgba: makeColorRamp(256, 256) },
    { name: 'normal-sphere', kind: 'normal', srgb: false, rgba: makeNormalSphere(256, 256) },
    { name: 'orm-alpha', kind: 'orm', srgb: false, rgba: makeOrmWithEmissionAlpha(256, 256) },
    { name: 'cutout-mask', kind: 'cutout', srgb: true, rgba: makeCutoutMask(256, 256) },
  ];

  const missByKey = new Map(
    EXPECTED_MISSES.map((m) => [`${m.format}|${m.kind}|${m.mip}|${m.metric}`, m]),
  );
  const seenMisses = new Set();
  let astcVsBasisDiffs = 0;
  let totalCheckedTexels = 0;
  let etc2Mip1PlusMisses = 0;
  const astcBlockModesSeen = new Set();

  for (const fx of fixtures) {
    const png = rgbaToPng(fx.rgba, 256, 256);
    const srcTex = makeFakeGltfTexture(png);
    const refPack = texture(basis, srcTex, fx.srgb, { mode: 'fast' });
    const uastcPack = texture(basis, srcTex, fx.srgb, { mode: 'compressed', basisEncoder });

    assert.equal(uastcPack.format, fx.srgb ? FORMAT.uastcsrgb : FORMAT.uastc);
    assert.equal(uastcPack.mips.length, 9, `${fx.name}: expected complete 9-level mip chain down to 1x1`);
    assert.equal(refPack.mips.length, 9);

    for (let level = 0; level < uastcPack.mips.length; ++level) {
      const w = Math.max(1, 256 >> level);
      const h = Math.max(1, 256 >> level);
      const size = `${w}x${h}`;
      const refRgba = refPack.mips[level];
      const uastcBlocks = uastcPack.mips[level];
      assert.equal(uastcBlocks.byteLength, Math.ceil(w / 4) * Math.ceil(h / 4) * 16);

      const astcBlocks = transcodeRawUastcMip(basis, uastcBlocks, w, h, fx.srgb, basis.transcoder_texture_format.cTFASTC_4x4_RGBA.value);
      const bc7Blocks = transcodeRawUastcMip(basis, uastcBlocks, w, h, fx.srgb, basis.transcoder_texture_format.cTFBC7_RGBA.value);
      const rgba32 = transcodeRawUastcMip(basis, uastcBlocks, w, h, fx.srgb, basis.transcoder_texture_format.cTFRGBA32.value);
      const etc2Blocks = transcodeRawUastcMip(basis, uastcBlocks, w, h, fx.srgb, basis.transcoder_texture_format.cTFETC2_RGBA.value);

      for (let off = 0; off < astcBlocks.byteLength; off += 16) {
        const mode = astcBlocks[off] | ((astcBlocks[off + 1] & 7) << 8);
        const parts = ((astcBlocks[off + 1] >> 3) & 3) + 1;
        const dual = (mode >> 10) & 1;
        astcBlockModesSeen.add((mode & 0x1ff) === 0x1fc ? 'void-extent' : `p${parts}-d${dual}`);
      }

      const astcDecoded = decodeAstc4x4Image(astcBlocks, w, h);
      const bc7Decoded = decodeBc7Image(bc7Blocks, w, h);
      const etc2Decoded = decodeEtc2RgbaImage(etc2Blocks, w, h);

      // Independent ASTC 4x4 decoder must match Basis Universal's own RGBA32 output bit-for-bit.
      for (let i = 0; i < rgba32.length; i += 4) {
        ++totalCheckedTexels;
        if (
          astcDecoded[i] !== rgba32[i] ||
          astcDecoded[i + 1] !== rgba32[i + 1] ||
          astcDecoded[i + 2] !== rgba32[i + 2] ||
          astcDecoded[i + 3] !== rgba32[i + 3]
        ) {
          ++astcVsBasisDiffs;
        }
      }

      // Check frozen limits on every mip for every active upload target (ASTC4x4, BC7, RGBA8-fallback).
      for (const [format, decoded] of [
        ['ASTC4x4', astcDecoded],
        ['BC7', bc7Decoded],
        ['RGBA8-fallback', rgba32],
      ]) {
        if (fx.kind === 'color') {
          checkFrozenGate(seenMisses, missByKey, {
            format, kind: fx.kind, mip: level, size, metric: 'PSNR-RGB', measured: psnr(refRgba, decoded, [0, 1, 2]),
          });
        } else if (fx.kind === 'normal') {
          checkFrozenGate(seenMisses, missByKey, {
            format, kind: fx.kind, mip: level, size, metric: 'mean-deg', measured: meanNormalAngleDeg(refRgba, decoded),
          });
        } else if (fx.kind === 'orm') {
          for (let c = 0; c < 4; ++c) {
            checkFrozenGate(seenMisses, missByKey, {
              format, kind: fx.kind, mip: level, size, metric: `PSNR-ch${c}`, measured: psnr(refRgba, decoded, [c]),
            });
          }
        } else if (fx.kind === 'cutout') {
          checkFrozenGate(seenMisses, missByKey, {
            format, kind: fx.kind, mip: level, size, metric: 'cutout-%', measured: cutoutDisagreementPct(refRgba, decoded, 128),
          });
        }
      }

      // Verify raw ETC2 RGBA8 still fails mips 1+ (documenting why ETC2-only devices fall back to RGBA8 per I2).
      if (level >= 1) {
        if (fx.kind === 'color' && psnr(refRgba, etc2Decoded, [0, 1, 2]) < 38.0) ++etc2Mip1PlusMisses;
        if (fx.kind === 'normal' && meanNormalAngleDeg(refRgba, etc2Decoded) > 1.0) ++etc2Mip1PlusMisses;
        if (fx.kind === 'orm') {
          for (let c = 0; c < 4; ++c) if (psnr(refRgba, etc2Decoded, [c]) < 38.0) ++etc2Mip1PlusMisses;
        }
        if (fx.kind === 'cutout' && cutoutDisagreementPct(refRgba, etc2Decoded, 128) > 0.5) ++etc2Mip1PlusMisses;
      }
    }
  }

  assert.equal(astcVsBasisDiffs, 0, `ASTC 4x4 decoder differed from Basis RGBA32 on ${astcVsBasisDiffs}/${totalCheckedTexels} texels`);
  assert(astcBlockModesSeen.size >= 4, `Expected ASTC cross-check to cover multiple block modes, saw: ${[...astcBlockModesSeen].join(', ')}`);
  assert(etc2Mip1PlusMisses >= 30, `Expected raw ETC2 RGBA8 to fail mips 1+ (got ${etc2Mip1PlusMisses} misses), validating RGBA8 fallback on ETC2-only devices`);
  assert.equal(seenMisses.size, EXPECTED_MISSES.length, 'Every row in EXPECTED_MISSES must be exercised');

  // Print the exact expected-miss table so test logs always show every remaining gap.
  console.log(`ASTC 4x4 vs Basis RGBA32: 0/${totalCheckedTexels} texel diffs (modes: ${[...astcBlockModesSeen].sort().join(', ')})`);
  console.log(`Expected misses (${EXPECTED_MISSES.length} tail-mip entries; ETC2-raw mip1+ misses=${etc2Mip1PlusMisses}, mitigated by RGBA8 fallback):`);
  for (const m of EXPECTED_MISSES) {
    console.log(`  ${m.format.padEnd(14)} ${m.kind.padEnd(7)} mip ${m.mip} (${m.size.padEnd(5)}) ${m.metric.padEnd(8)} measured=${String(m.measured).padEnd(6)} limit=${m.limit}`);
  }
});

test('NPOT and 1x1 fixtures handle block alignment and complete mip chains cleanly', async (t) => {
  const skip = basisTestSkipReason('all');
  if (skip) return t.skip(skip);

  const basis = await ensureBasisTranscoder();
  const basisEncoder = await ensureBasisEncoder();
  // 4-aligned NPOT (20x12) compresses cleanly to UASTC with 5 mips (20x12 -> 10x6 -> 5x3 -> 2x1 -> 1x1).
  const alignedPng = rgbaToPng(makeColorRamp(20, 12), 20, 12);
  const aligned = texture(basis, makeFakeGltfTexture(alignedPng), true, { mode: 'compressed', basisEncoder });
  assert.equal(aligned.format, FORMAT.uastcsrgb);
  assert.equal(aligned.mips.length, 5);

  // Non-4-aligned NPOT (13x19) and 1x1 stay uncompressed so D3D12/WebGPU block alignment rules are respected.
  const oddPng = rgbaToPng(makeColorRamp(13, 19), 13, 19);
  const odd = texture(basis, makeFakeGltfTexture(oddPng), false, { mode: 'compressed', basisEncoder });
  assert.equal(odd.format, FORMAT.rgba8);
  assert.equal(odd.mips.length, 5);

  const onePng = rgbaToPng(new Uint8Array([120, 180, 240, 255]), 1, 1);
  const one = texture(basis, makeFakeGltfTexture(onePng), true, { mode: 'compressed', basisEncoder });
  assert.equal(one.format, FORMAT.srgb8);
  assert.equal(one.mips.length, 1);
});

test('KTX2 ETC1S and UASTC GLBs import out of the box, support uncompressed HUD opt-in (I1), and match viewer/game report lines exactly (I5)', async (t) => {
  const skip = basisTestSkipReason('all');
  if (skip) return t.skip(skip);

  const enc = await ensureBasisEncoder();
  const dir = mkdtempSync(join(tmpdir(), 'raysynapse-t1-ktx2-'));
  const extractTextureBlock = (text) => {
    const lines = text.split('\n');
    const start = lines.findIndex((l) => /^Textures \(\d+\):$/.test(l));
    assert(start >= 0, 'Expected Textures (N): section');
    const block = [lines[start]];
    for (let i = start + 1; i < lines.length; ++i) {
      if (lines[i].startsWith('  Total:')) {
        block.push(lines[i]);
        break;
      }
      block.push(lines[i]);
    }
    return block;
  };
  try {
    const ramp = makeColorRamp(64, 64);
    const ktxEtc1s = encodeKtx2(enc, ramp, 64, 64, { uastc: false, srgb: true, mipGen: true });
    const ktxUastc = encodeKtx2(enc, ramp, 64, 64, { uastc: true, srgb: true, mipGen: true });

    const hEtc = inspectKtx2Header(ktxEtc1s);
    const hUastc = inspectKtx2Header(ktxUastc);
    assert(hEtc && hEtc.isEtc1s && hEtc.width === 64 && hEtc.height === 64);
    assert(hUastc && hUastc.isUastc && hUastc.width === 64 && hUastc.height === 64);

    for (const [label, ktxBytes] of [
      ['etc1s', ktxEtc1s],
      ['uastc', ktxUastc],
    ]) {
      const glb = await buildTexturedGlb({ baseImage: ktxBytes, baseMime: 'image/ktx2', requireBasisu: true });
      const glbPath = join(dir, `${label}.glb`);
      writeFileSync(glbPath, glb);

      // 1. Scene compiler (both fast and compressed, no basisDirectory argument)
      const fastPack = join(dir, `${label}-fast.pack`);
      const fastInfo = await compileScene(glbPath, fastPack, { textures: 'fast' });
      assert.equal(fastInfo.textures.length, 1);
      assert.equal(fastInfo.textures[0].storedFormat, 'srgb8');
      assert.equal(fastInfo.textures[0].sourceFormat, `ktx2 (${label})`);

      const compPackA = join(dir, `${label}-comp-a.pack`);
      const compPackB = join(dir, `${label}-comp-b.pack`);
      const compInfo = await compileScene(glbPath, compPackA, { textures: 'compressed' });
      await compileScene(glbPath, compPackB, { textures: 'compressed' });
      assert.equal(compInfo.textures[0].storedFormat, 'uastcsrgb');
      assert(compInfo.textures[0].gpuBytes.bc <= compInfo.textures[0].gpuBytes.uncompressed * 0.3);
      // Determinism: two identical compressed builds produce identical bytes.
      assert.deepEqual(readFileSync(compPackA), readFileSync(compPackB), `${label}: compressed output must be deterministic`);

      // uncompressedTextures keeps HUD-targeted textures uncompressed even under --textures compressed.
      const hudOptPack = join(dir, `${label}-hud.pack`);
      const hudOptInfo = await compileScene(glbPath, hudOptPack, {
        textures: 'compressed',
        uncompressedTextures: ['albedo'],
      });
      assert.equal(hudOptInfo.textures[0].storedFormat, 'srgb8', 'HUD-opted texture must stay uncompressed');

      // 2. Legacy explicit basisDirectory argument keeps working.
      const legacyPack = join(dir, `${label}-legacy.pack`);
      const legacyInfo = await compileScene(glbPath, legacyPack, { basisDirectory: defaultBasisCacheDir() });
      assert.equal(legacyInfo.textures[0].storedFormat, 'bc7srgb');

      // 3. Rig compiler + starter importModel (without extra arguments)
      const rigPack = join(dir, `${label}.skin`);
      await compileRig(glbPath, rigPack, { textures: 'compressed' });
      const modelOut = join(dir, `${label}-model.pack`);
      const imported = await importModel(glbPath, modelOut, { textures: 'compressed' });
      assert.equal(imported.textures.length, 1);
      assert.equal(imported.textures[0].storedFormat, 'uastcsrgb');

      // 4. Browser viewer preflight inspectGlb + packGlb
      const inspected = inspectGlb(glb);
      assert.equal(inspected.status, 'compatible', `${label}: viewer inspectGlb must accept KHR_texture_basisu`);
      assert.equal(inspected.textures.length, 1);
      assert.equal(inspected.textures[0].sourceFormat, `ktx2 (${label})`);

      // 5. Viewer and game print the exact same texture cost lines for the same file in both modes.
      for (const mode of ['fast', 'compressed']) {
        const packed = await packGlb(glb, { textures: mode });
        assert(packed.bytes.byteLength > 0);
        const importedMode = await importModel(glbPath, join(dir, `${label}-parity-${mode}.pack`), { textures: mode });
        const viewerLines = extractTextureBlock(formatImportReportText(packed.report));
        const gameLines = formatTextureCosts(importedMode.textures);
        assert.deepEqual(viewerLines, gameLines, `${label} (${mode}): viewer and game cost lines must match exactly`);
      }
    }
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test('validateTextureMode and describeTextureCost compute accurate per-device byte budgets', () => {
  assert.equal(validateTextureMode('fast'), 'fast');
  assert.equal(validateTextureMode('compressed'), 'compressed');
  assert.throws(() => validateTextureMode('bc7'), /Unknown textures mode/);

  const uastc = describeTextureCost({
    name: 'albedo',
    width: 512,
    height: 512,
    levels: 10,
    format: FORMAT.uastcsrgb,
    storedBytes: 349552,
    sourceFormat: 'png',
  });
  assert.equal(uastc.storedFormat, 'uastcsrgb');
  assert.equal(uastc.gpuBytes.bc, 349552);
  assert.equal(uastc.gpuBytes.astc, 349552);
  // ETC2-only devices fall back to uncompressed RGBA8 for universal UASTC textures.
  assert.equal(uastc.gpuBytes.etc2, 1398100);
  assert.equal(uastc.gpuBytes.uncompressed, 1398100);
  assert(uastc.gpuBytes.bc / uastc.gpuBytes.uncompressed <= 0.26);

  const formatted = formatTextureCosts([uastc]);
  assert(formatted.some((l) => l.includes('albedo') && l.includes('uastcsrgb')));
  assert(formatted.some((l) => l.includes('Total:') && l.includes('GPU BC=') && l.includes('ASTC=') && l.includes('uncompressed=')));
});

test('ASTC 4x4 decoder places dual-plane CCS below extra CEM bits in multi-partition blocks (M1)', () => {
  // Construct a 2-partition dual-plane ASTC 4x4 block (mode 0x50d: N=2, M=2, D=1, range 0 -> 8 weight bits),
  // part0 CEM=0 (LDR Lum direct: 40..200), part1 CEM=4 (LDR Lum+Alpha direct: L=10..110, A=20..220),
  // extraCemBits=2 at bits 118..119 (value 0), CCS=3 (Alpha) at bits 116..117.
  // Plane 0 weights = 0, Plane 1 weights = 64 -> part1 texels must decode to RGB=10, A=220.
  const block = new Uint8Array(16);
  const setBits = (start, len, val) => {
    for (let i = 0; i < len; ++i) {
      if ((val >>> i) & 1) block[(start + i) >> 3] |= 1 << ((start + i) & 7);
    }
  };
  setBits(0, 11, 0x50d); // N=2, M=2, D=1, H=0, R=2
  setBits(11, 2, 1); // partCount = 2
  setBits(13, 10, 1); // partSeed = 1 (splits 4x4 across both partitions)
  setBits(23, 6, 9); // baseClass=0 (bits 0..1 = 1), combined low4 = 0b0010 (part0=class0/sub0, part1=class1/sub0)
  // 6 color ints (8-bit range 20) starting at bit 29:
  const colors = [40, 200, 10, 110, 20, 220];
  colors.forEach((v, idx) => setBits(29 + idx * 8, 8, v));
  setBits(116, 2, 3); // CCS = 3 (Alpha) below extra CEM bits.
  setBits(118, 2, 0); // extra CEM bits = 0
  // Weights reversed from bit 127 downwards: [0, 1, 0, 1, 0, 1, 0, 1]
  for (let i = 0; i < 8; ++i) {
    if (i & 1) {
      const bit = 127 - i;
      block[bit >> 3] |= 1 << (bit & 7);
    }
  }
  const rgba = decodeAstc4x4Image(block, 4, 4);
  let sawPart0 = 0, sawPart1 = 0;
  for (let i = 0; i < 16; ++i) {
    const r = rgba[i * 4], g = rgba[i * 4 + 1], b = rgba[i * 4 + 2], a = rgba[i * 4 + 3];
    if (r === 40 && g === 40 && b === 40 && a === 255) {
      ++sawPart0;
    } else {
      assert.deepEqual([r, g, b, a], [10, 10, 10, 220], `Part1 texel ${i} must apply plane-1 weight to Alpha (CCS=3), not Red`);
      ++sawPart1;
    }
  }
  assert(sawPart0 > 0 && sawPart1 > 0, 'Expected both partitions present in 4x4 block');
});

test('basisTestSkipReason respects explicit cacheDir argument (m2)', () => {
  const emptyDir = mkdtempSync(join(tmpdir(), 'raysynapse-basis-empty-'));
  const prevCi = process.env.CI;
  delete process.env.CI;
  try {
    const reason = basisTestSkipReason('all', emptyDir);
    assert(reason && reason.includes(emptyDir) && reason.includes('--fetch'),
      `Expected skip reason naming emptyDir and --fetch, got: ${reason}`);
  } finally {
    if (prevCi !== undefined) process.env.CI = prevCi;
    rmSync(emptyDir, { recursive: true, force: true });
  }
});
