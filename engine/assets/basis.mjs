// SPDX-License-Identifier: MIT
// Pinned Basis Universal v1_50_0_2 Wasm transcoder and UASTC/ETC1S encoder loader
// for offline glTF compilation and tests. Downloads on first use into out/tools/
// (or a caller-supplied cache directory) and verifies every file by SHA-256.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { dirname, join, resolve } from 'node:path';
import { pathToFileURL } from 'node:url';
import { compileFunction } from 'node:vm';

export const BASIS = Object.freeze({
  version: 'v1_50_0_2',
  commit: 'b76a431c6a39c07fe8bb2edf1cbf44781150ed6b',
  // The same files from two servers. The hashes below decide, not the address.
  addresses: Object.freeze([
    'https://raw.githubusercontent.com/BinomialLLC/basis_universal/b76a431c6a39c07fe8bb2edf1cbf44781150ed6b/',
    'https://cdn.jsdelivr.net/gh/BinomialLLC/basis_universal@b76a431c6a39c07fe8bb2edf1cbf44781150ed6b/',
  ]),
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
    cpp: Object.freeze([
      ['LICENSE', 'LICENSE', 'c71d239df91726fc519c6eb72d318ec65820627232b2f796219e87dcf35d0ab4'],
      ['transcoder/basisu.h', 'transcoder/basisu.h', '0311f200fa1c425ddf1e6e86caf0046cf28f9802d5ab6034a73ee7863bffbd42'],
      ['transcoder/basisu_astc_hdr_core.h', 'transcoder/basisu_astc_hdr_core.h', 'ec31bcf53d56804d43c434b81a81beb15204c437e9447c9fa29d5834ea01d795'],
      ['transcoder/basisu_astc_helpers.h', 'transcoder/basisu_astc_helpers.h', '4a11d2065286221db2216b89facf70a2c012e2da280ad7e1df8f9ce31f6a4f01'],
      ['transcoder/basisu_containers.h', 'transcoder/basisu_containers.h', 'c75d5121309edd787459dd12802f0cc7869a04a27060d97fd20c91ff20d15ead'],
      ['transcoder/basisu_containers_impl.h', 'transcoder/basisu_containers_impl.h', 'e3a1d12fb7e9ed76fd162cac6adaac2a6c7b0b6dd4236e7cb0fe957c5660d2ca'],
      ['transcoder/basisu_file_headers.h', 'transcoder/basisu_file_headers.h', 'dd580a30d3a5acffdcc8da699415c2d7b7c3b9e84cb3f41225e3904d7940db0e'],
      ['transcoder/basisu_transcoder.cpp', 'transcoder/basisu_transcoder.cpp', '25f3c0549f80b3b3c5002ec6be2385139b6e80b153bc29a979d4ed2d6fc082fd'],
      ['transcoder/basisu_transcoder.h', 'transcoder/basisu_transcoder.h', '211d88019398154db054c0a3348b450b941547f3dc2add5687a0f93850578746'],
      ['transcoder/basisu_transcoder_internal.h', 'transcoder/basisu_transcoder_internal.h', '2c425e649a383c80dc79f9988fc3720231642609e68a96f60dcd43a0e96ab401'],
      ['transcoder/basisu_transcoder_tables_astc.inc', 'transcoder/basisu_transcoder_tables_astc.inc', '7dd41c648d3ed8e7d511eb4af865669c4dd50b8ecead62a68fca471138c46e1a'],
      ['transcoder/basisu_transcoder_tables_astc_0_255.inc', 'transcoder/basisu_transcoder_tables_astc_0_255.inc', 'f41acb498be64349c48600e965664f4bec1161781169e3ec3411827c490ef4f8'],
      ['transcoder/basisu_transcoder_tables_bc7_m5_alpha.inc', 'transcoder/basisu_transcoder_tables_bc7_m5_alpha.inc', '4d713b839594f429d95f329d60f8ad495e932619111b5dfddffb688e3634b495'],
      ['transcoder/basisu_transcoder_tables_bc7_m5_color.inc', 'transcoder/basisu_transcoder_tables_bc7_m5_color.inc', 'e6f63d3ebce0ac84d801ec54614b6a4eeda3be3e994f3abbfc732377cfe5a531'],
      ['transcoder/basisu_transcoder_uastc.h', 'transcoder/basisu_transcoder_uastc.h', '9f8fa061e1f6e9ae1169b091b6040271a1baf1f426557e3635d73cc408ead81d'],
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

function fileListFor(kind) {
  if (kind === 'all') return [...BASIS.files.transcoder, ...BASIS.files.encoder, ...BASIS.files.cpp];
  const list = BASIS.files[kind];
  assert(list, `Unknown Basis file set "${kind}"`);
  return list;
}

// Synchronous zero-network check: true iff every pinned file for `kind` exists in cache and matches SHA-256.
export function hasCachedBasis(kind = 'transcoder', options = {}) {
  const { dir, cacheDir } = typeof options === 'string' ? { cacheDir: options } : (options ?? {});
  const target = dir ? resolve(dir) : resolve(cacheDir ?? defaultBasisCacheDir());
  if (dir) {
    return existsSync(join(target, 'basis_transcoder.js')) && existsSync(join(target, 'basis_transcoder.wasm'));
  }
  for (const [, localName, expectedHash] of fileListFor(kind)) {
    const dest = join(target, localName);
    if (!existsSync(dest)) return false;
    if (sha256(readFileSync(dest)) !== expectedHash) return false;
  }
  return true;
}

async function fetchPinned(dir, list, { offline = process.env.RAYSYNAPSE_OFFLINE === '1' } = {}) {
  mkdirSync(dir, { recursive: true });
  for (const [remotePath, localName, expectedHash] of list) {
    const dest = join(dir, localName);
    if (existsSync(dest)) {
      const actual = sha256(readFileSync(dest));
      if (actual === expectedHash) continue;
      throw new Error(`Cached Basis Universal file ${dest} failed SHA-256 verification (got ${actual})`);
    }
    if (offline) {
      throw new Error(
        `Basis Universal file ${localName} is not cached in ${dir} (offline mode). ` +
        `Run "node engine/assets/basis.mjs --fetch" when online to populate the cache.`,
      );
    }
    mkdirSync(dirname(dest), { recursive: true });
    let reply, url, lost;
    try {
      // A server is busy at times. The other one has the same file, and a moment later both may answer.
      for (const wait of [2, 6, 20, 0]) {
        for (const address of BASIS.addresses) {
          url = address + remotePath, reply = undefined;
          reply = await fetch(url).catch((error) => { lost = error; });
          if (reply?.ok) break;
        }
        if (reply?.ok || !wait) break;
        await new Promise((resume) => setTimeout(resume, wait * 1000));
      }
      if (!reply) throw lost;
    } catch (error) {
      throw new Error(
        `Cannot download Basis Universal file ${localName} into ${dir} (${error?.cause?.code ?? error?.message ?? error}). ` +
        `Pre-fetch while online with: node engine/assets/basis.mjs --fetch`,
        { cause: error },
      );
    }
    if (!reply.ok) {
      throw new Error(
        `Failed to download Basis Universal file ${localName} into ${dir} (HTTP ${reply.status} from ${url}). ` +
        `Pre-fetch while online with: node engine/assets/basis.mjs --fetch`,
      );
    }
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

export async function ensureBasisTranscoder({ dir, cacheDir, offline } = {}) {
  const targetDir = dir
    ? resolve(dir)
    : await fetchPinned(cacheDir ?? defaultBasisCacheDir(), BASIS.files.transcoder, { offline });
  return loadModule(targetDir, 'basis_transcoder.js');
}

export async function ensureBasisEncoder({ cacheDir, offline } = {}) {
  const targetDir = await fetchPinned(cacheDir ?? defaultBasisCacheDir(), BASIS.files.encoder, { offline });
  return loadModule(targetDir, 'basis_encoder.js');
}

export async function ensureBasisCpp({ cacheDir, offline } = {}) {
  return fetchPinned(cacheDir ?? defaultBasisCacheDir(), BASIS.files.cpp, { offline });
}

export async function fetchAllBasis({ cacheDir, offline } = {}) {
  return fetchPinned(cacheDir ?? defaultBasisCacheDir(), fileListFor('all'), { offline });
}

// Encode one RGBA8 mip level into raw UASTC 4x4 LDR blocks (16 bytes per 4x4 block).
// Uses level 3 (cPackUASTCLevelSlower, no RDO) for linear normal/ORM maps and level 2 for sRGB colour.
// Deterministic for identical inputs and options.
export const encodeUastcMip = (encoder, rgba, width, height, options) => encodeMip(encoder, rgba, width, height, options).blocks;

// The same universal blocks, and the BC7 blocks that they become on a desktop graphics card.
export function encodeMipTwice(encoder, rgba, width, height, options) {
  const { blocks, file } = encodeMip(encoder, rgba, width, height, options), ktx = new encoder.KTX2File(file);
  try {
    assert(ktx.isValid() && ktx.startTranscoding(), 'Invalid Basis stream');
    const target = encoder.transcoder_texture_format.cTFBC7_RGBA.value, bc7 = new Uint8Array(ktx.getImageTranscodedSizeInBytes(0, 0, 0, target));
    assert(bc7.length === blocks.length && ktx.transcodeImage(bc7, 0, 0, 0, target, 0, -1, -1), 'Cannot transcode BC7 mip');
    return { blocks, bc7 };
  } finally {
    ktx.close();
    ktx.delete();
  }
}

function encodeMip(encoder, rgba, width, height, { srgb = false, flags } = {}) {
  const level = flags ?? (srgb ? 2 : 3);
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
    enc.setPackUASTCFlags(level);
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
    return { blocks: new Uint8Array(out.slice(offset, offset + byteLength)), file: out.slice(0, written) };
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

// Helper for tests: return null when the requested Basis cache is present, or a skip reason when
// absent outside CI. Under CI (process.env.CI), throws instead of skipping so CI never hides gaps.
export function basisTestSkipReason(kind = 'all', cacheDir) {
  if (hasCachedBasis(kind, cacheDir ? { cacheDir } : {})) return null;
  const dir = cacheDir ? resolve(cacheDir) : defaultBasisCacheDir();
  const reason = `Basis Universal cache (${kind}) is absent in ${dir}; pre-fetch with: node engine/assets/basis.mjs --fetch`;
  if (process.env.CI)
    throw new Error(`${reason} (CI refuses to skip Basis tests)`);
  return reason;
}

if (process.argv[1] && pathToFileURL(resolve(process.argv[1])).href === import.meta.url) {
  const args = process.argv.slice(2);
  if (args.includes('--fetch')) {
    const idx = args.indexOf('--fetch');
    const dirArg = args[idx + 1] && !args[idx + 1].startsWith('-') ? args[idx + 1] : undefined;
    const outDir = await fetchAllBasis({ cacheDir: dirArg });
    console.log(`Fetched Basis Universal ${BASIS.version} (Wasm + C++ transcoder) into ${outDir}`);
  } else if (args.includes('--check')) {
    const dir = defaultBasisCacheDir();
    const ok = hasCachedBasis('all', dir);
    console.log(ok ? `Basis cache ready: ${dir}` : `Basis cache incomplete: ${dir}`);
    process.exitCode = ok ? 0 : 1;
  } else {
    console.log('Usage: node engine/assets/basis.mjs --fetch [cacheDir] | --check');
  }
}
