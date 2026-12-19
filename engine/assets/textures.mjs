import assert from 'node:assert/strict';
import { PNG } from 'pngjs';
import { encodeUastcMip, ensureBasisEncoder, ensureBasisTranscoder, inspectKtx2Header } from './basis.mjs';

// Must match engine::render::Format in render/texture-format.hpp.
export const FORMAT = Object.freeze({
  rgba8: 0,
  srgb8: 1,
  rgba16f: 2,
  bc7: 3,
  bc7srgb: 4,
  astc4x4: 5,
  astc4x4srgb: 6,
  etc2: 7,
  etc2srgb: 8,
  uastc: 9,
  uastcsrgb: 10,
});

export const FORMAT_NAMES = Object.freeze([
  'rgba8',
  'srgb8',
  'rgba16f',
  'bc7',
  'bc7srgb',
  'astc4x4',
  'astc4x4srgb',
  'etc2',
  'etc2srgb',
  'uastc',
  'uastcsrgb',
]);

export function formatName(format) {
  return FORMAT_NAMES[format] ?? `unknown(${format})`;
}

export function formatByteSize(format, width, height, levels) {
  const block = format >= FORMAT.bc7;
  const bpe = block ? 16 : format === FORMAT.rgba16f ? 8 : 4;
  let total = 0,
    w = width,
    h = height;
  for (let i = 0; i < levels; ++i) {
    total += block ? Math.ceil(w / 4) * Math.ceil(h / 4) * 16 : w * h * bpe;
    w = Math.max(1, w >> 1);
    h = Math.max(1, h >> 1);
  }
  return total;
}

// Compute per-device GPU bytes for a packed texture record.
export function describeTextureCost(record) {
  const { name, width, height, levels, format, storedBytes, sourceFormat = 'unknown' } = record;
  const blockBytes = formatByteSize(FORMAT.bc7, width, height, levels);
  const rgbaBytes = formatByteSize(FORMAT.rgba8, width, height, levels);
  const isUniversal = format === FORMAT.uastc || format === FORMAT.uastcsrgb;
  // On ETC2-only devices universal UASTC textures fall back to uncompressed RGBA8 because 4 bpp ETC2 misses the quality bar.
  const gpuBytes = isUniversal
    ? { bc: blockBytes, astc: blockBytes, etc2: rgbaBytes, uncompressed: rgbaBytes }
    : { bc: storedBytes, astc: storedBytes, etc2: storedBytes, uncompressed: storedBytes };
  return {
    name,
    width,
    height,
    levels,
    sourceFormat,
    storedFormat: formatName(format),
    storedBytes,
    gpuBytes,
  };
}

export function validateTextureMode(mode = 'fast') {
  assert(
    mode === 'fast' || mode === 'compressed',
    `Unknown textures mode "${mode}". Use "fast" or "compressed".`,
  );
  return mode;
}

// Preserves the legacy explicit basisDirectory entry point while also using the
// pinned Basis Universal transcoder automatically when dir is omitted.
export async function transcoder(dir) {
  return ensureBasisTranscoder(dir ? { dir } : {});
}

export async function encoder() {
  return ensureBasisEncoder();
}

export function sourceFormatLabel(source, originalMime) {
  const mime = originalMime ?? source?.getMimeType?.() ?? '';
  if (mime === 'image/ktx2') {
    const info = inspectKtx2Header(source.getImage());
    return info ? `ktx2 (${info.codec})` : 'ktx2';
  }
  if (mime === 'image/png') return 'png';
  if (mime === 'image/jpeg') return 'jpeg';
  if (mime === 'image/webp') return 'webp';
  return mime || 'unknown';
}

function transcodeKtx2ToBc7(basis, image, srgb) {
  const ktx = new basis.KTX2File(image);
  try {
    assert(ktx.isValid() && ktx.startTranscoding(), 'Invalid Basis stream');
    const width = ktx.getWidth(),
      height = ktx.getHeight();
    assert(width % 4 === 0 && height % 4 === 0, 'BC7 base extent must be block-aligned');
    const target = basis.transcoder_texture_format.cTFBC7_RGBA.value;
    const mips = [];
    for (let i = 0; i < ktx.getLevels(); i++) {
      const level = new Uint8Array(ktx.getImageTranscodedSizeInBytes(i, 0, 0, target));
      assert(ktx.transcodeImage(level, i, 0, 0, target, 0, -1, -1), 'Cannot transcode BC7 mip');
      mips.push(level);
    }
    return { width, height, format: srgb ? FORMAT.bc7srgb : FORMAT.bc7, mips };
  } finally {
    ktx.close();
    ktx.delete();
  }
}

// Decode a KTX2 (Basis ETC1S or UASTC) payload into tightly packed RGBA8 mip levels.
// If the KTX2 only contains level 0, builds the complete mip chain using the same
// linear-light premultiplied/independent reducer as PNG inputs.
export function decodeKtx2ToRgba(basis, image, srgb) {
  const bytes = image instanceof Uint8Array ? image : new Uint8Array(image);
  const ktx = new basis.KTX2File(bytes);
  try {
    assert(ktx.isValid() && ktx.startTranscoding(), 'Invalid KTX2 Basis stream');
    const width = ktx.getWidth(),
      height = ktx.getHeight();
    assert(width > 0 && height > 0 && width <= 16384 && height <= 16384, 'Invalid KTX2 dimensions');
    const target = basis.transcoder_texture_format.cTFRGBA32.value;
    const levels = ktx.getLevels();
    const expectedFull = Math.floor(Math.log2(Math.max(width, height))) + 1;
    const decodeLevel = (i) => {
      const size = ktx.getImageTranscodedSizeInBytes(i, 0, 0, target);
      const out = new Uint8Array(size);
      assert(ktx.transcodeImage(out, i, 0, 0, target, 0, -1, -1), `Cannot transcode KTX2 mip ${i}`);
      return out;
    };
    if (levels === 1 && expectedFull > 1) {
      return pngMips({ width, height, data: decodeLevel(0) }, srgb);
    }
    const mips = [];
    let w = width,
      h = height;
    for (let i = 0; i < levels; ++i) {
      const level = decodeLevel(i);
      const expectedBytes = w * h * 4;
      mips.push(level.byteLength === expectedBytes ? level : level.subarray(0, expectedBytes));
      w = Math.max(1, w >> 1);
      h = Math.max(1, h >> 1);
    }
    return { width, height, format: srgb ? FORMAT.srgb8 : FORMAT.rgba8, mips };
  } finally {
    ktx.close();
    ktx.delete();
  }
}

// Encode an RGBA8/sRGB8 mip chain into universal UASTC 4x4 blocks when base
// dimensions are 4x4 block-aligned. Non-block-aligned textures (including 1x1)
// stay uncompressed so both D3D12 and WebGPU accept them without padding artefacts.
export function compressMipsToUastc(basisEncoder, map, srgb, { flags = 2 } = {}) {
  assert(basisEncoder, 'Basis encoder required for compressed textures');
  const { width, height, mips } = map;
  if (width % 4 !== 0 || height % 4 !== 0) {
    return { ...map, format: srgb ? FORMAT.srgb8 : FORMAT.rgba8 };
  }
  const encodedMips = [];
  let w = width,
    h = height;
  for (const mip of mips) {
    encodedMips.push(encodeUastcMip(basisEncoder, mip, w, h, { srgb, flags }));
    w = Math.max(1, w >> 1);
    h = Math.max(1, h >> 1);
  }
  return {
    ...map,
    width,
    height,
    format: srgb ? FORMAT.uastcsrgb : FORMAT.uastc,
    mips: encodedMips,
  };
}

// Area-average in linear light. Include fractional footprints on odd-sized
// mips, notably the album, ink and lace masters. Only colour images use
// premultiplied alpha. Linear data images have four independent channels.
export function reduce(src, width, height) {
  const w = Math.max(1, width >> 1),
    h = Math.max(1, height >> 1);
  const dst = new Float32Array(w * h * 4);
  if (!(width % 2 || height % 2)) {
    // Keep the generic reducer's Float32 accumulation order bit for bit.
    for (let y = 0, d = 0; y < height; y += 2)
      for (let x = 0; x < width; x += 2) {
        for (let k = 0; k < 4; ++k) {
          const a = 4 * (y * width + x) + k,
            b = a + 4 * width;
          const top = Math.fround(Math.fround(src[a] * 0.25) + src[a + 4] * 0.25);
          dst[d++] = Math.fround(top + src[b] * 0.25) + src[b + 4] * 0.25;
        }
      }
    return dst;
  }
  const dx = width / w,
    dy = height / h;
  for (let y = 0; y < h; y++) {
    const top = y * dy,
      bottom = Math.min(height, (y + 1) * dy);
    for (let x = 0; x < w; x++) {
      const left = x * dx,
        right = Math.min(width, (x + 1) * dx);
      const offset = (y * w + x) * 4;
      for (let j = Math.floor(top); j < bottom; j++) {
        const wy = Math.min(j + 1, bottom) - Math.max(j, top);
        for (let i = Math.floor(left); i < right; i++) {
          const weight = (wy * (Math.min(i + 1, right) - Math.max(i, left))) / (dx * dy);
          const base = (j * width + i) * 4;
          for (let k = 0; k < 4; k++) dst[offset + k] += weight * src[base + k];
        }
      }
    }
  }
  return dst;
}

const linear = Float32Array.from({ length: 256 }, (_, i) => {
  const x = i / 255;
  return x <= 0.04045 ? x / 12.92 : ((x + 0.055) / 1.055) ** 2.4;
});
const encoded = Uint8ClampedArray.from({ length: 65536 }, (_, i) => {
  const x = i / 65535;
  return 255 * (x <= 0.0031308 ? x * 12.92 : 1.055 * x ** (1 / 2.4) - 0.055);
});

export function decodePNG(source) {
  const bytes = source.getImage();
  assert.equal(source.getMimeType(), 'image/png', 'Use PNG sources for surface filtering');
  return PNG.sync.read(Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength));
}

export function texture(basis, source, srgb, options = {}) {
  const { mode = 'fast', basisEncoder, legacyBc7 = false, originalMime } = options;
  const sourceFormat = sourceFormatLabel(source, originalMime);
  const bytes = source.getImage();
  if (source.getMimeType() === 'image/ktx2') {
    assert(basis, 'Basis transcoder is required for KTX2 inputs');
    if (legacyBc7) {
      return { ...transcodeKtx2ToBc7(basis, bytes, srgb), sourceFormat };
    }
    const decoded = decodeKtx2ToRgba(basis, bytes, srgb);
    if (mode === 'compressed') {
      return { ...compressMipsToUastc(basisEncoder, decoded, srgb), sourceFormat };
    }
    return { ...decoded, sourceFormat };
  }
  const map = pngMips(decodePNG(source), srgb);
  if (mode === 'compressed') {
    return { ...compressMipsToUastc(basisEncoder, map, srgb), sourceFormat };
  }
  return { ...map, sourceFormat };
}

export function pngMips({ width, height, data }, srgb, opaque = false) {
  if (opaque) for (let i = 3; i < data.length; i += 4) data[i] = 255;
  const mips = [data];
  let src = new Float32Array(data.length);
  for (let i = 0; i < data.length; i += 4) {
    const a = data[i + 3] / 255;
    for (let c = 0; c < 3; c++) src[i + c] = srgb ? a * linear[data[i + c]] : data[i + c] / 255;
    src[i + 3] = a;
  }
  for (
    let w = width, h = height;
    w > 1 || h > 1;
    w = Math.max(1, w >> 1), h = Math.max(1, h >> 1)
  ) {
    src = reduce(src, w, h);
    const dst = new Uint8ClampedArray(src.length);
    for (let i = 0; i < src.length; i += 4) {
      const a = src[i + 3];
      for (let c = 0; c < 3; c++) {
        if (srgb) {
          const x = a ? Math.min(1, src[i + c] / a) : 0;
          dst[i + c] = encoded[Math.round(x * 65535)];
        } else {
          dst[i + c] = src[i + c] * 255;
        }
      }
      dst[i + 3] = a * 255;
    }
    mips.push(dst);
  }
  return { width, height, format: srgb ? FORMAT.srgb8 : FORMAT.rgba8, mips };
}

export function radiance({ width, height, pixels }, mipmap = true) {
  const mips = [new Float16Array(pixels)];
  if (mipmap) {
    let src = pixels;
    for (
      let w = width, h = height;
      w > 1 || h > 1;
      w = Math.max(1, w >> 1), h = Math.max(1, h >> 1)
    ) {
      src = reduce(src, w, h);
      mips.push(new Float16Array(src));
    }
  }
  return { width, height, format: FORMAT.rgba16f, mips };
}
