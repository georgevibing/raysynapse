// SPDX-License-Identifier: MIT
// Texture formats and their sizes in a pack. This file needs no installed package, so a checkout
// without node_modules can read a level.
// Must match raysynapse::render::Format in render/texture-format.hpp.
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
