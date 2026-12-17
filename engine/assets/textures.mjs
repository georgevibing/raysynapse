import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join } from 'node:path';
import { compileFunction } from 'node:vm';
import { PNG } from 'pngjs';

// Must match engine::render::Format in render/scene.hpp.
const FORMAT = { rgba8: 0, srgb8: 1, rgba16f: 2, bc7: 3, bc7srgb: 4 };

export async function transcoder(dir) {
  // The checked-in Basis glue targets CommonJS, but this workspace uses ESM.
  const path = join(dir, 'basis_transcoder.js');
  const factory = compileFunction(
    `${readFileSync(path, 'utf8')}\nreturn BASIS;`,
    ['require', '__dirname'],
    { filename: path },
  );
  const basis = await factory(createRequire(import.meta.url), dir)();
  basis.initializeBasis();
  return basis;
}

function bc7(basis, image, srgb) {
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

export function texture(basis, source, srgb) {
  const bytes = source.getImage();
  if (source.getMimeType() === 'image/ktx2') {
    assert(basis, 'Provide a Basis transcoder directory for KTX2 inputs');
    return bc7(basis, bytes, srgb);
  }
  return pngMips(decodePNG(source), srgb);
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
