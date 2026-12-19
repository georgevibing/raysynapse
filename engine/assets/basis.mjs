// SPDX-License-Identifier: MIT
// Pinned Basis Universal v1_50_0_2 Wasm transcoder and UASTC/ETC1S encoder loader
// for offline glTF compilation and tests. Downloads on first use into out/tools/
// (or a caller-supplied cache directory) and verifies every file by SHA-256.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { dirname, join, resolve } from 'node:path';
import { compileFunction } from 'node:vm';

export const BASIS = Object.freeze({
  version: 'v1_50_0_2',
  commit: 'b76a431c6a39c07fe8bb2edf1cbf44781150ed6b',
  baseUrl: 'https://raw.githubusercontent.com/BinomialLLC/basis_universal/b76a431c6a39c07fe8bb2edf1cbf44781150ed6b/',
  files: Object.freeze({
    transcoder: Object.freeze([
      ['webgl/transcoder/build/basis_transcoder.js', 'basis_transcoder.js', '8478b5b6d6b74e7d3082b89f6417321d8d1dc0307f2b30d4484bb11b441696a1'],
      ['webgl/transcoder/build/basis_transcoder.wasm', 'basis_transcoder.wasm', '6cf17dc889352c42e9acf8897107978d127005fe3386c36a0e3845e27967630a'],
      ['LICENSE', 'LICENSE', 'c71d239df91726fc519c6eb72d318ec65820627232b2f796219e87dcf35d0ab4'],
    ]),
    encoder: Object.freeze([
      ['webgl/encoder/build/basis_encoder.js', 'basis_encoder.js', '2c0aa2a648b6fc6006e116074a1dd075d6aaf1adb34d4bfd9818acd79e96537e'],
      ['webgl/encoder/build/basis_encoder.wasm', 'basis_encoder.wasm', 'dea2778b6d1705b4fdf12053e94cda0ac1cc4340a7e06911778a003ba785808a'],
      ['LICENSE', 'LICENSE', 'c71d239df91726fc519c6eb72d318ec65820627232b2f796219e87dcf35d0ab4'],
    ]),
  }),
});

const KTX2_MAGIC = [0xab, 0x4b, 0x54, 0x58, 0x20, 0x32, 0x30, 0xbb, 0x0d, 0x0a, 0x1a, 0x0a];

// Synchronous zero-dependency KTX2 header parser for preflight reports and importer checks.
export function inspectKtx2Header(bytes) {
  const view = ArrayBuffer.isView(bytes)
    ? new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength)
    : new DataView(bytes);
  if (view.byteLength < 80) return null;
  for (let i = 0; i < KTX2_MAGIC.length; ++i)
    if (view.getUint8(i) !== KTX2_MAGIC[i]) return null;
  const vkFormat = view.getUint32(12, true);
  const pixelWidth = view.getUint32(20, true);
  const pixelHeight = view.getUint32(24, true);
  const pixelDepth = view.getUint32(28, true);
  const layerCount = view.getUint32(32, true);
  const faceCount = view.getUint32(36, true);
  const levelCount = Math.max(1, view.getUint32(40, true));
  const supercompressionScheme = view.getUint32(44, true);
  const dfdByteOffset = view.getUint32(48, true);
  const dfdByteLength = view.getUint32(52, true);
  let colorModel = 0;
  let transferFunction = 0;
  if (dfdByteOffset >= 80 && dfdByteLength >= 28 && dfdByteOffset + dfdByteLength <= view.byteLength) {
    // Basic DFD block starts 4 bytes after dfdTotalSize; colorModel is byte 12, transferFunction is byte 14.
    colorModel = view.getUint8(dfdByteOffset + 12);
    transferFunction = view.getUint8(dfdByteOffset + 14);
  }
  const codec = colorModel === 166 ? 'uastc' : colorModel === 163 ? 'etc1s' : vkFormat === 0 ? 'basis' : `vk:${vkFormat}`;
  return {
    vkFormat,
    width: pixelWidth,
    height: pixelHeight,
    depth: pixelDepth,
    layers: layerCount,
    faces: faceCount,
    levels: levelCount,
    supercompressionScheme,
    colorModel,
    transferFunction,
    codec,
    isUastc: colorModel === 166,
    isEtc1s: colorModel === 163,
    isSrgb: transferFunction === 2,
  };
}

const sha256 = (buf) => createHash('sha256').update(buf).digest('hex');

export function defaultBasisCacheDir() {
  if (process.env.RAYSYNAPSE_BASIS_DIR) return resolve(process.env.RAYSYNAPSE_BASIS_DIR);
  return resolve(import.meta.dirname, '../../out/tools/basis-1.50.0.2');
}

async function fetchPinned(dir, list) {
  mkdirSync(dir, { recursive: true });
  for (const [remotePath, localName, expectedHash] of list) {
    const dest = join(dir, localName);
    if (existsSync(dest)) {
      const actual = sha256(readFileSync(dest));
      if (actual === expectedHash) continue;
      throw new Error(`Cached Basis Universal file ${dest} failed SHA-256 verification (got ${actual})`);
    }
    const url = BASIS.baseUrl + remotePath;
    const reply = await fetch(url);
    if (!reply.ok) throw new Error(`Failed to download ${url}: HTTP ${reply.status}`);
    const bytes = Buffer.from(await reply.arrayBuffer());
    const actual = sha256(bytes);
    if (actual !== expectedHash)
      throw new Error(`Downloaded ${localName} failed SHA-256 verification (expected ${expectedHash}, got ${actual})`);
    const part = `${dest}.${process.pid}.tmp`;
    writeFileSync(part, bytes);
    try {
      renameSync(part, dest);
    } catch (error) {
      rmSync(part, { force: true });
      if (!existsSync(dest) || sha256(readFileSync(dest)) !== expectedHash) throw error;
    }
  }
  return dir;
}

const loadedModules = new Map();

async function loadModule(dir, scriptName) {
  const path = resolve(dir, scriptName);
  if (loadedModules.has(path)) return loadedModules.get(path);
  const promise = (async () => {
    const source = readFileSync(path, 'utf8');
    const factory = compileFunction(`${source}\nreturn BASIS;`, ['require', '__dirname'], { filename: path });
    const mod = await factory(createRequire(import.meta.url), dirname(path))({
      print: () => {},
      printErr: () => {},
    });
    mod.initializeBasis();
    return mod;
  })();
  loadedModules.set(path, promise);
  try {
    return await promise;
  } catch (error) {
    loadedModules.delete(path);
    throw error;
  }
}

export async function ensureBasisTranscoder({ dir, cacheDir } = {}) {
  const targetDir = dir ? resolve(dir) : await fetchPinned(cacheDir ?? defaultBasisCacheDir(), BASIS.files.transcoder);
  return loadModule(targetDir, 'basis_transcoder.js');
}

export async function ensureBasisEncoder({ cacheDir } = {}) {
  const targetDir = await fetchPinned(cacheDir ?? defaultBasisCacheDir(), BASIS.files.encoder);
  return loadModule(targetDir, 'basis_encoder.js');
}

// Encode one RGBA8 mip level into raw UASTC 4x4 LDR blocks (16 bytes per 4x4 block).
// Deterministic for identical inputs and options.
export function encodeUastcMip(encoder, rgba, width, height, { srgb = false, flags = 2 } = {}) {
  assert(rgba.byteLength === width * height * 4, 'Expected tightly packed RGBA8 mip pixels');
  const raw = rgba instanceof Uint8Array && rgba.byteOffset === 0 && rgba.byteLength === rgba.buffer.byteLength
    ? rgba
    : new Uint8Array(rgba.buffer, rgba.byteOffset, rgba.byteLength);
  const enc = new encoder.BasisEncoder();
  try {
    enc.setCreateKTX2File(true);
    enc.setKTX2UASTCSupercompression(false);
    enc.setKTX2SRGBTransferFunc(Boolean(srgb));
    enc.setUASTC(true);
    enc.setPackUASTCFlags(flags);
    enc.setPerceptual(Boolean(srgb));
    enc.setMipGen(false);
    enc.setYFlip(false);
    enc.setCheckForAlpha(true);
    enc.setForceAlpha(false);
    enc.setSliceSourceImage(0, raw, width, height, false);
    const blockBytes = Math.ceil(width / 4) * Math.ceil(height / 4) * 16;
    const out = new Uint8Array(Math.max(4096, blockBytes + 4096));
    const written = enc.encode(out);
    assert(written > 0, `UASTC encoding failed for ${width}x${height} mip`);
    const view = new DataView(out.buffer, out.byteOffset, written);
    // KTX2 header is 80 bytes; level index 0 has uint64 byteOffset, uint64 byteLength.
    const offset = Number(view.getBigUint64(80, true));
    const byteLength = Number(view.getBigUint64(88, true));
    assert.equal(byteLength, blockBytes, 'Unexpected UASTC block byte length');
    return new Uint8Array(out.slice(offset, offset + byteLength));
  } finally {
    enc.delete();
  }
}

// Create a valid KTX2 buffer (Basis ETC1S or UASTC) from RGBA8 pixels, for tests and fixtures.
export function encodeKtx2(
  encoder,
  rgba,
  width,
  height,
  { uastc = true, srgb = false, supercompress = true, flags = 2, quality = 192, mipGen = true } = {},
) {
  assert(rgba.byteLength === width * height * 4, 'Expected tightly packed RGBA8 pixels');
  const raw = rgba instanceof Uint8Array && rgba.byteOffset === 0 && rgba.byteLength === rgba.buffer.byteLength
    ? rgba
    : new Uint8Array(rgba.buffer, rgba.byteOffset, rgba.byteLength);
  const enc = new encoder.BasisEncoder();
  try {
    enc.setCreateKTX2File(true);
    enc.setKTX2UASTCSupercompression(Boolean(uastc && supercompress));
    enc.setKTX2SRGBTransferFunc(Boolean(srgb));
    enc.setUASTC(Boolean(uastc));
    if (uastc) enc.setPackUASTCFlags(flags);
    else enc.setQualityLevel(quality);
    enc.setPerceptual(Boolean(srgb));
    enc.setMipGen(Boolean(mipGen));
    enc.setMipSRGB(Boolean(srgb));
    enc.setYFlip(false);
    enc.setCheckForAlpha(true);
    enc.setForceAlpha(false);
    enc.setSliceSourceImage(0, raw, width, height, false);
    const out = new Uint8Array(Math.max(65536, width * height * 4 * 2));
    const written = enc.encode(out);
    assert(written > 0, `KTX2 encoding failed for ${width}x${height}`);
    return new Uint8Array(out.slice(0, written));
  } finally {
    enc.delete();
  }
}
