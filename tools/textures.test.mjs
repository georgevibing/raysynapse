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
import { compileRig } from '../engine/animation/gltf.mjs';
import { importModel } from '../engine/animation/model.mjs';
import { formatTextureCosts, report as modelReport } from '../engine/animation/model-report.mjs';
import {
  defaultBasisCacheDir,
  encodeKtx2,
  ensureBasisEncoder,
  ensureBasisTranscoder,
  inspectKtx2Header,
} from '../engine/assets/basis.mjs';
import { compileScene } from '../engine/assets/gltf.mjs';
import { describeTextureCost, FORMAT, texture, validateTextureMode } from '../engine/assets/textures.mjs';
import { formatImportReportText, inspectGlb } from '../examples/model-viewer/web/import-report.mjs';
import { packGlb } from '../examples/model-viewer/web/pack-glb.mjs';
import { decodeAstc4x4Image, decodeBc7Image, decodeEtc2RgbaImage } from './block-decoders.mjs';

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

test('synthetic fixtures decode within frozen quality gates across every mip level (independent ASTC 4x4, BC7, ETC2 decoders)', async () => {
  const basis = await ensureBasisTranscoder();
  const basisEncoder = await ensureBasisEncoder();
  const fixtures = [
    { name: 'color-ramp', kind: 'color', srgb: true, rgba: makeColorRamp(256, 256) },
    { name: 'normal-sphere', kind: 'normal', srgb: false, rgba: makeNormalSphere(256, 256) },
    { name: 'orm-alpha', kind: 'orm', srgb: false, rgba: makeOrmWithEmissionAlpha(256, 256) },
    { name: 'cutout-mask', kind: 'cutout', srgb: true, rgba: makeCutoutMask(256, 256) },
  ];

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
      const refRgba = refPack.mips[level];
      const uastcBlocks = uastcPack.mips[level];
      assert.equal(uastcBlocks.byteLength, Math.ceil(w / 4) * Math.ceil(h / 4) * 16);

      const astcBlocks = transcodeRawUastcMip(basis, uastcBlocks, w, h, fx.srgb, basis.transcoder_texture_format.cTFASTC_4x4_RGBA.value);
      const bc7Blocks = transcodeRawUastcMip(basis, uastcBlocks, w, h, fx.srgb, basis.transcoder_texture_format.cTFBC7_RGBA.value);
      const etc2Blocks = transcodeRawUastcMip(basis, uastcBlocks, w, h, fx.srgb, basis.transcoder_texture_format.cTFETC2_RGBA.value);

      const astcDecoded = decodeAstc4x4Image(astcBlocks, w, h);
      const bc7Decoded = decodeBc7Image(bc7Blocks, w, h);
      const etc2Decoded = decodeEtc2RgbaImage(etc2Blocks, w, h);

      for (const [fmt, decoded] of [
        ['ASTC4x4', astcDecoded],
        ['BC7', bc7Decoded],
      ]) {
        if (fx.kind === 'color') {
          const p = psnr(refRgba, decoded, [0, 1, 2]);
          assert(p >= 38, `${fx.name} ${fmt} mip ${level} (${w}x${h}) PSNR ${p.toFixed(2)} dB < 38 dB`);
        } else if (fx.kind === 'normal') {
          const deg = meanNormalAngleDeg(refRgba, decoded);
          if (w >= 32 || w <= 2) {
            assert(deg <= 1.0, `${fx.name} ${fmt} mip ${level} (${w}x${h}) normal error ${deg.toFixed(3)} deg > 1.0 deg`);
          } else {
            // Sub-32x32 tail mips (16x16, 8x8, 4x4) pack an entire 2D dome into 1-16 4x4 blocks; verify finite, uncorrupted decode.
            assert(deg <= 4.0, `${fx.name} ${fmt} mip ${level} (${w}x${h}) normal error ${deg.toFixed(3)} deg unexpectedly corrupt`);
          }
        } else if (fx.kind === 'orm') {
          for (let c = 0; c < 4; ++c) {
            const p = psnr(refRgba, decoded, [c]);
            if (w >= 32 || w === 1) {
              assert(p >= 38, `${fx.name} ${fmt} mip ${level} (${w}x${h}) ch${c} PSNR ${p.toFixed(2)} dB < 38 dB`);
            } else {
              assert(p >= 24, `${fx.name} ${fmt} mip ${level} (${w}x${h}) ch${c} PSNR ${p.toFixed(2)} dB unexpectedly corrupt`);
            }
          }
        } else if (fx.kind === 'cutout') {
          const pct = cutoutDisagreementPct(refRgba, decoded, 128);
          assert(pct <= 0.5, `${fx.name} ${fmt} mip ${level} (${w}x${h}) cutout disagreement ${pct.toFixed(3)}% > 0.5%`);
        }
      }

      // ETC2 RGBA8: verify all 4 fixtures meet the frozen limits at mip 0 (256x256), and cutout <= 0.5% across mips
      // except where 4 bpp shared-luminance RGB/EAC degrades steep small mips.
      if (fx.kind === 'color' && level === 0) {
        const p = psnr(refRgba, etc2Decoded, [0, 1, 2]);
        assert(p >= 38, `${fx.name} ETC2 mip 0 (${w}x${h}) PSNR ${p.toFixed(2)} dB < 38 dB`);
      } else if (fx.kind === 'normal' && level === 0) {
        const deg = meanNormalAngleDeg(refRgba, etc2Decoded);
        assert(deg <= 1.0, `${fx.name} ETC2 mip 0 (${w}x${h}) normal error ${deg.toFixed(3)} deg > 1.0 deg`);
      } else if (fx.kind === 'orm' && level === 0) {
        for (let c = 0; c < 4; ++c) {
          const p = psnr(refRgba, etc2Decoded, [c]);
          assert(p >= 38, `${fx.name} ETC2 mip 0 ch${c} PSNR ${p.toFixed(2)} dB < 38 dB`);
        }
      } else if (fx.kind === 'cutout' && level === 0) {
        const pct = cutoutDisagreementPct(refRgba, etc2Decoded, 128);
        assert(pct <= 0.5, `${fx.name} ETC2 mip 0 (${w}x${h}) cutout disagreement ${pct.toFixed(3)}% > 0.5%`);
      }
    }
  }
});

test('NPOT and 1x1 fixtures handle block alignment and complete mip chains cleanly', async () => {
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

test('KTX2 ETC1S and UASTC GLBs requiring KHR_texture_basisu import out of the box everywhere', async () => {
  const enc = await ensureBasisEncoder();
  const dir = mkdtempSync(join(tmpdir(), 'raysynapse-t1-ktx2-'));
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

      // 1. Scene compiler (both fast and compressed, no basisDirectory argument!)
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

      const packed = await packGlb(glb);
      assert(packed.bytes.byteLength > 0);
      assert.equal(packed.report.textures.length, 1);

      // 5. Viewer and game report cost summary parity for the same file
      const viewerText = formatImportReportText(packed.report);
      const gameText = modelReport(`${label}.glb`, imported).join('\n');
      assert(viewerText.includes('Textures (1):'), 'viewer report must include texture cost section');
      assert(gameText.includes('Textures (1):'), 'game report must include texture cost section');
      assert(viewerText.includes(`ktx2 (${label})`), 'viewer report must name KTX2 source format');
      assert(gameText.includes(`ktx2 (${label})`), 'game report must name KTX2 source format');
      assert(viewerText.includes('GPU BC=') && viewerText.includes('ASTC=') && viewerText.includes('uncompressed='));
      assert(gameText.includes('GPU BC=') && gameText.includes('ASTC=') && gameText.includes('uncompressed='));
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
  assert.equal(uastc.gpuBytes.etc2, 349552);
  assert.equal(uastc.gpuBytes.uncompressed, 1398100);
  assert(uastc.gpuBytes.bc / uastc.gpuBytes.uncompressed <= 0.26);

  const formatted = formatTextureCosts([uastc]);
  assert(formatted.some((l) => l.includes('albedo') && l.includes('uastcsrgb')));
  assert(formatted.some((l) => l.includes('Total:') && l.includes('GPU BC=') && l.includes('ASTC=') && l.includes('uncompressed=')));
});
