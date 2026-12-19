// SPDX-License-Identifier: MIT
// Independent pure-JS software block decoders for BC7, ASTC 4x4 LDR, and ETC2 RGBA8,
// written directly from the Khronos Data Format Specification (Sections 15, 17, 18)
// for texture compression quality and format verification tests.

const clamp8 = (v) => (v < 0 ? 0 : v > 255 ? 255 : v | 0);

// ---------------------------------------------------------------------------
// 1. ETC2 RGBA8 (EAC 4x4 unsigned alpha + ETC2 RGB8) — Khronos DFS Section 15
// ---------------------------------------------------------------------------

const EAC_MODIFIERS = [
  [-3, -6, -9, -15, 2, 5, 8, 14],
  [-3, -7, -10, -13, 2, 6, 9, 12],
  [-2, -5, -8, -13, 1, 4, 7, 12],
  [-2, -4, -6, -13, 1, 3, 5, 12],
  [-3, -6, -8, -12, 2, 5, 7, 11],
  [-3, -7, -9, -11, 2, 6, 8, 10],
  [-4, -7, -8, -11, 3, 6, 7, 10],
  [-3, -5, -8, -11, 2, 4, 7, 10],
  [-2, -6, -8, -10, 1, 5, 7, 9],
  [-2, -5, -8, -10, 1, 4, 7, 9],
  [-2, -4, -8, -10, 1, 3, 7, 9],
  [-2, -5, -7, -10, 1, 4, 6, 9],
  [-3, -4, -7, -10, 2, 3, 6, 9],
  [-1, -2, -3, -10, 0, 1, 2, 9],
  [-4, -6, -8, -9, 3, 5, 7, 8],
  [-3, -5, -7, -9, 2, 4, 6, 8],
];

const ETC_MODIFIERS = [
  [2, 8, -2, -8],
  [5, 17, -5, -17],
  [9, 29, -9, -29],
  [13, 42, -13, -42],
  [18, 60, -18, -60],
  [24, 80, -24, -80],
  [33, 106, -33, -106],
  [47, 183, -47, -183],
];

const ETC2_DISTANCE = [3, 6, 11, 16, 23, 32, 41, 64];
const ETC_INDEX_MAP = [0, 1, 2, 3]; // (msb<<1)|lsb -> modifier index: 00->+small, 01->+large, 10->-small, 11->-large

const ext4 = (v) => (v << 4) | v;
const ext5 = (v) => (v << 3) | (v >> 2);
const ext6 = (v) => (v << 2) | (v >> 4);
const ext7 = (v) => (v << 1) | (v >> 6);
const sign3 = (v) => (v >= 4 ? v - 8 : v);

function decodeEacAlphaBlock(src, off, dst, dstStride, width, height, bx, by) {
  const base = src[off];
  const mult = (src[off + 1] >> 4) & 0xf;
  const table = EAC_MODIFIERS[src[off + 1] & 0xf];
  // 48 bits of 3-bit indices in bytes off+2..off+7 (big-endian)
  const hi = ((src[off + 2] << 16) | (src[off + 3] << 8) | src[off + 4]) >>> 0;
  const lo = ((src[off + 5] << 16) | (src[off + 6] << 8) | src[off + 7]) >>> 0;
  for (let i = 0; i < 16; ++i) {
    const x = i >> 2;
    const y = i & 3;
    const px = bx + x;
    const py = by + y;
    if (px >= width || py >= height) continue;
    const idx = i < 8 ? (hi >>> (21 - 3 * i)) & 7 : (lo >>> (21 - 3 * (i - 8))) & 7;
    dst[(py * dstStride + px) * 4 + 3] = clamp8(base + table[idx] * mult);
  }
}

function decodeEtc2RgbBlock(src, off, dst, dstStride, width, height, bx, by) {
  const b0 = src[off],
    b1 = src[off + 1],
    b2 = src[off + 2],
    b3 = src[off + 3];
  const diff = (b3 >> 1) & 1;
  const flip = b3 & 1;

  if (diff) {
    const r5 = b0 >> 3;
    const dr = sign3(b0 & 7);
    const g5 = b1 >> 3;
    const dg = sign3(b1 & 7);
    const b5 = b2 >> 3;
    const db = sign3(b2 & 7);

    if (r5 + dr < 0 || r5 + dr > 31) {
      // T mode
      const r1 = ext4((((b0 >> 3) & 3) << 2) | (b0 & 3));
      const g1 = ext4((b1 >> 4) & 0xf);
      const bl1 = ext4(b1 & 0xf);
      const r2 = ext4((b2 >> 4) & 0xf);
      const g2 = ext4(b2 & 0xf);
      const bl2 = ext4((b3 >> 4) & 0xf);
      const d = ETC2_DISTANCE[(((b3 >> 2) & 3) << 1) | (b3 & 1)];
      const paint = [
        [r1, g1, bl1],
        [clamp8(r2 + d), clamp8(g2 + d), clamp8(bl2 + d)],
        [r2, g2, bl2],
        [clamp8(r2 - d), clamp8(g2 - d), clamp8(bl2 - d)],
      ];
      const msb = (src[off + 4] << 8) | src[off + 5];
      const lsb = (src[off + 6] << 8) | src[off + 7];
      for (let i = 0; i < 16; ++i) {
        const px = bx + (i >> 2);
        const py = by + (i & 3);
        if (px >= width || py >= height) continue;
        const idx = (((msb >> i) & 1) << 1) | ((lsb >> i) & 1);
        const o = (py * dstStride + px) * 4;
        dst[o] = paint[idx][0];
        dst[o + 1] = paint[idx][1];
        dst[o + 2] = paint[idx][2];
      }
      return;
    }

    if (g5 + dg < 0 || g5 + dg > 31) {
      // H mode (Khronos DFS Section 15.1.1)
      const r1 = ext4((b0 >> 3) & 0xf);
      const g1 = ext4(((b0 & 7) << 1) | ((b1 >> 4) & 1));
      const bl1 = ext4((((b1 >> 3) & 1) << 3) | ((b1 & 3) << 1) | ((b2 >> 7) & 1));
      const r2 = ext4((b2 >> 3) & 0xf);
      const g2 = ext4(((b2 & 7) << 1) | ((b3 >> 7) & 1));
      const bl2 = ext4((b3 >> 3) & 0xf);
      const c1Val = (r1 << 16) | (g1 << 8) | bl1;
      const c2Val = (r2 << 16) | (g2 << 8) | bl2;
      const da = (((b3 >> 2) & 1) << 1) | (b3 & 1);
      const d = ETC2_DISTANCE[(da << 1) | (c1Val >= c2Val ? 1 : 0)];
      const paint = [
        [clamp8(r1 + d), clamp8(g1 + d), clamp8(bl1 + d)],
        [clamp8(r1 - d), clamp8(g1 - d), clamp8(bl1 - d)],
        [clamp8(r2 + d), clamp8(g2 + d), clamp8(bl2 + d)],
        [clamp8(r2 - d), clamp8(g2 - d), clamp8(bl2 - d)],
      ];
      const msb = (src[off + 4] << 8) | src[off + 5];
      const lsb = (src[off + 6] << 8) | src[off + 7];
      for (let i = 0; i < 16; ++i) {
        const px = bx + (i >> 2);
        const py = by + (i & 3);
        if (px >= width || py >= height) continue;
        const idx = (((msb >> i) & 1) << 1) | ((lsb >> i) & 1);
        const o = (py * dstStride + px) * 4;
        dst[o] = paint[idx][0];
        dst[o + 1] = paint[idx][1];
        dst[o + 2] = paint[idx][2];
      }
      return;
    }

    if (b5 + db < 0 || b5 + db > 31) {
      // Planar mode (Khronos DFS Section 15.1.1)
      const ro = ext6((b0 >> 1) & 0x3f);
      const go = ext7(((b0 & 1) << 6) | ((b1 >> 1) & 0x3f));
      const bo = ext6(((b1 & 1) << 5) | (b2 & 0x18) | ((b2 & 3) << 1) | ((b3 >> 7) & 1));
      const rh = ext6((((b3 >> 2) & 0x1f) << 1) | (b3 & 1));
      const b4 = src[off + 4],
        b5v = src[off + 5],
        b6 = src[off + 6],
        b7 = src[off + 7];
      const gh = ext7((b4 >> 1) & 0x7f);
      const bh = ext6(((b4 & 1) << 5) | ((b5v >> 3) & 0x1f));
      const rv = ext6(((b5v & 7) << 3) | ((b6 >> 5) & 7));
      const gv = ext7(((b6 & 0x1f) << 2) | ((b7 >> 6) & 3));
      const bv = ext6(b7 & 0x3f);
      for (let y = 0; y < 4; ++y) {
        for (let x = 0; x < 4; ++x) {
          const px = bx + x;
          const py = by + y;
          if (px >= width || py >= height) continue;
          const o = (py * dstStride + px) * 4;
          dst[o] = clamp8((x * (rh - ro) + y * (rv - ro) + 4 * ro + 2) >> 2);
          dst[o + 1] = clamp8((x * (gh - go) + y * (gv - go) + 4 * go + 2) >> 2);
          dst[o + 2] = clamp8((x * (bh - bo) + y * (bv - bo) + 4 * bo + 2) >> 2);
        }
      }
      return;
    }
  }

  // Individual (diff == 0) or Differential (diff == 1)
  let r1, g1, bl1, r2, g2, bl2;
  if (diff) {
    const r5 = b0 >> 3;
    const g5 = b1 >> 3;
    const b5 = b2 >> 3;
    r1 = ext5(r5);
    g1 = ext5(g5);
    bl1 = ext5(b5);
    r2 = ext5(r5 + sign3(b0 & 7));
    g2 = ext5(g5 + sign3(b1 & 7));
    bl2 = ext5(b5 + sign3(b2 & 7));
  } else {
    r1 = ext4(b0 >> 4);
    r2 = ext4(b0 & 0xf);
    g1 = ext4(b1 >> 4);
    g2 = ext4(b1 & 0xf);
    bl1 = ext4(b2 >> 4);
    bl2 = ext4(b2 & 0xf);
  }
  const t1 = ETC_MODIFIERS[(b3 >> 5) & 7];
  const t2 = ETC_MODIFIERS[(b3 >> 2) & 7];
  const msb = (src[off + 4] << 8) | src[off + 5];
  const lsb = (src[off + 6] << 8) | src[off + 7];
  for (let i = 0; i < 16; ++i) {
    const x = i >> 2;
    const y = i & 3;
    const px = bx + x;
    const py = by + y;
    if (px >= width || py >= height) continue;
    const second = flip ? y >= 2 : x >= 2;
    const idx = ETC_INDEX_MAP[(((msb >> i) & 1) << 1) | ((lsb >> i) & 1)];
    const m = (second ? t2 : t1)[idx];
    const o = (py * dstStride + px) * 4;
    dst[o] = clamp8((second ? r2 : r1) + m);
    dst[o + 1] = clamp8((second ? g2 : g1) + m);
    dst[o + 2] = clamp8((second ? bl2 : bl1) + m);
  }
}

export function decodeEtc2RgbaImage(blocks, width, height) {
  const out = new Uint8Array(width * height * 4);
  const bxCount = Math.ceil(width / 4);
  const byCount = Math.ceil(height / 4);
  let off = 0;
  for (let by = 0; by < byCount; ++by) {
    for (let bx = 0; bx < bxCount; ++bx) {
      decodeEacAlphaBlock(blocks, off, out, width, width, height, bx * 4, by * 4);
      decodeEtc2RgbBlock(blocks, off + 8, out, width, width, height, bx * 4, by * 4);
      off += 16;
    }
  }
  return out;
}

// ---------------------------------------------------------------------------
// 2. BC7 (BPTC RGBA UNORM / sRGB) — Khronos DFS Section 17
// ---------------------------------------------------------------------------

const BC7_W2 = [0, 21, 43, 64];
const BC7_W3 = [0, 9, 18, 27, 37, 46, 55, 64];
const BC7_W4 = [0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64];
const BC7_WEIGHTS = { 2: BC7_W2, 3: BC7_W3, 4: BC7_W4 };

const BC7_MODES = [
  // { ns, pb, rb, isb, cb, ab, epb, spb, ib, ib2 }
  { ns: 3, pb: 4, rb: 0, isb: 0, cb: 4, ab: 0, epb: 1, spb: 0, ib: 3, ib2: 0 }, // 0
  { ns: 2, pb: 6, rb: 0, isb: 0, cb: 6, ab: 0, epb: 0, spb: 1, ib: 3, ib2: 0 }, // 1
  { ns: 3, pb: 6, rb: 0, isb: 0, cb: 5, ab: 0, epb: 0, spb: 0, ib: 2, ib2: 0 }, // 2
  { ns: 2, pb: 6, rb: 0, isb: 0, cb: 7, ab: 0, epb: 1, spb: 0, ib: 2, ib2: 0 }, // 3
  { ns: 1, pb: 0, rb: 2, isb: 1, cb: 5, ab: 6, epb: 0, spb: 0, ib: 2, ib2: 3 }, // 4
  { ns: 1, pb: 0, rb: 2, isb: 0, cb: 7, ab: 8, epb: 0, spb: 0, ib: 2, ib2: 2 }, // 5
  { ns: 1, pb: 0, rb: 0, isb: 0, cb: 7, ab: 7, epb: 1, spb: 0, ib: 4, ib2: 0 }, // 6
  { ns: 2, pb: 6, rb: 0, isb: 0, cb: 5, ab: 5, epb: 1, spb: 0, ib: 2, ib2: 0 }, // 7
];

// Compact encoding of the 64 2-subset BC7 partitions (1 bit per texel, 16-bit integer).
const BC7_PART2_BITS = [
  0xcccc, 0x8888, 0xeeee, 0xecc8, 0xc880, 0xfeec, 0xfec8, 0xec80, 0xc800, 0xffec, 0xfe80, 0xe800, 0xffe8, 0xff00, 0xfff0, 0xf000,
  0xf710, 0x008e, 0x7100, 0x08ce, 0x008c, 0x7310, 0x3100, 0x8cce, 0x088c, 0x3110, 0x6666, 0x366c, 0x17e8, 0x0ff0, 0x718e, 0x399c,
  0xaaaa, 0xf0f0, 0x5a5a, 0x33cc, 0x3c3c, 0x55aa, 0x9696, 0xa55a, 0x73ce, 0x13c8, 0x324c, 0x3bdc, 0x6996, 0xc33c, 0x9966, 0x0660,
  0x0272, 0x04e4, 0x4e40, 0x2720, 0xc936, 0x936c, 0x39c6, 0x639c, 0x9336, 0x9cc6, 0x817e, 0xe718, 0xccf0, 0x0fcc, 0x7744, 0xee22,
];

// 64 3-subset BC7 partitions (2 bits per texel, packed into 32-bit unsigned integer).
const BC7_PART3_BITS = [
  0xaa685050, 0x6a5a5040, 0x5a5a4200, 0x5450a0a8, 0xa5a50000, 0xa0a05050, 0x5555a0a0, 0x5a5a5050,
  0xaa550000, 0xaa555500, 0xaaaa5500, 0x90909090, 0x94949494, 0xa4a4a4a4, 0xa9a59450, 0x2a0a4250,
  0xa5945040, 0x0a425054, 0xa5a5a500, 0x55a0a0a0, 0xa8a85454, 0x6a6a4040, 0xa4a45000, 0x1a1a0500,
  0x0050a4a4, 0xaaa59090, 0x14696914, 0x69691400, 0xa08585a0, 0xaa821414, 0x50a4a450, 0x6a5a0200,
  0xa9a58000, 0x5090a0a8, 0xa8a09050, 0x24242424, 0x00aa5500, 0x24924924, 0x24499224, 0x50a50a50,
  0x500aa550, 0xaaaa4444, 0x66660000, 0xa5a0a5a0, 0x50a050a0, 0x69286928, 0x44aaaa44, 0x66666600,
  0xaa444444, 0x54a854a8, 0x95809580, 0x96969600, 0xa85454a8, 0x80959580, 0xaa141414, 0x96960000,
  0xaaaa1414, 0xa05050a0, 0xa0a5a5a0, 0x96000000, 0x40804080, 0xa9a8a9a8, 0xaaaaaa44, 0x2a4a5254,
];

const BC7_ANCHOR2 = [
  15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
  15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15,
];

const BC7_ANCHOR3_2 = [
  3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3, 3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15,
  8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15, 3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3,
];

const BC7_ANCHOR3_3 = [
  15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8, 15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
  15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8, 15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8,
];

function bc7Subset(ns, part, i) {
  if (ns === 1) return 0;
  if (ns === 2) return (BC7_PART2_BITS[part] >>> i) & 1;
  return (BC7_PART3_BITS[part] >>> (i * 2)) & 3;
}

function bc7IsAnchor(ns, part, i) {
  if (i === 0) return true;
  if (ns === 2) return i === BC7_ANCHOR2[part];
  if (ns === 3) return i === BC7_ANCHOR3_2[part] || i === BC7_ANCHOR3_3[part];
  return false;
}

function unquantizeBc7(val, bits) {
  return ((val << (8 - bits)) | (val >>> (2 * bits - 8))) & 0xff;
}

function decodeBc7Block(src, off, dst, dstStride, width, height, bx, by) {
  let bitPos = 0;
  const readBits = (n) => {
    let v = 0;
    for (let i = 0; i < n; ++i) {
      const byteIdx = bitPos >> 3;
      const bitIdx = bitPos & 7;
      v |= ((src[off + byteIdx] >>> bitIdx) & 1) << i;
      ++bitPos;
    }
    return v;
  };

  let mode = 0;
  while (mode < 8 && readBits(1) === 0) ++mode;
  if (mode >= 8) {
    // Reserved mode: outputs 0,0,0,0 per spec.
    for (let y = 0; y < 4; ++y)
      for (let x = 0; x < 4; ++x)
        if (bx + x < width && by + y < height) {
          const o = ((by + y) * dstStride + (bx + x)) * 4;
          dst[o] = dst[o + 1] = dst[o + 2] = dst[o + 3] = 0;
        }
    return;
  }

  const m = BC7_MODES[mode];
  const part = m.pb ? readBits(m.pb) : 0;
  const rot = m.rb ? readBits(m.rb) : 0;
  const idxSel = m.isb ? readBits(m.isb) : 0;

  const epCount = m.ns * 2;
  const ep = Array.from({ length: epCount }, () => [0, 0, 0, 255]);
  for (let c = 0; c < 3; ++c) for (let i = 0; i < epCount; ++i) ep[i][c] = readBits(m.cb);
  if (m.ab) for (let i = 0; i < epCount; ++i) ep[i][3] = readBits(m.ab);

  if (m.epb) {
    for (let i = 0; i < epCount; ++i) {
      const p = readBits(1);
      for (let c = 0; c < 3; ++c) ep[i][c] = (ep[i][c] << 1) | p;
      if (m.ab) ep[i][3] = (ep[i][3] << 1) | p;
    }
  } else if (m.spb) {
    for (let s = 0; s < m.ns; ++s) {
      const p = readBits(1);
      for (let e = 0; e < 2; ++e) for (let c = 0; c < 3; ++c) ep[s * 2 + e][c] = (ep[s * 2 + e][c] << 1) | p;
    }
  }

  const cBits = m.cb + (m.epb || m.spb ? 1 : 0);
  const aBits = m.ab ? m.ab + (m.epb ? 1 : 0) : 0;
  for (let i = 0; i < epCount; ++i) {
    for (let c = 0; c < 3; ++c) ep[i][c] = unquantizeBc7(ep[i][c], cBits);
    if (m.ab) ep[i][3] = unquantizeBc7(ep[i][3], aBits);
  }

  const idx1 = new Uint8Array(16);
  for (let i = 0; i < 16; ++i) idx1[i] = readBits(bc7IsAnchor(m.ns, part, i) ? m.ib - 1 : m.ib);
  const idx2 = m.ib2 ? new Uint8Array(16) : null;
  if (idx2) for (let i = 0; i < 16; ++i) idx2[i] = readBits(i === 0 ? m.ib2 - 1 : m.ib2);

  const wTab1 = BC7_WEIGHTS[m.ib];
  const wTab2 = m.ib2 ? BC7_WEIGHTS[m.ib2] : null;

  for (let i = 0; i < 16; ++i) {
    const px = bx + (i & 3);
    const py = by + (i >> 2);
    if (px >= width || py >= height) continue;
    const s = bc7Subset(m.ns, part, i);
    const e0 = ep[s * 2];
    const e1 = ep[s * 2 + 1];
    let wc, wa;
    if (!m.ib2) {
      wc = wa = wTab1[idx1[i]];
    } else if (idxSel === 0) {
      wc = wTab1[idx1[i]];
      wa = wTab2[idx2[i]];
    } else {
      wc = wTab2[idx2[i]];
      wa = wTab1[idx1[i]];
    }
    let r = ((64 - wc) * e0[0] + wc * e1[0] + 32) >> 6;
    let g = ((64 - wc) * e0[1] + wc * e1[1] + 32) >> 6;
    let b = ((64 - wc) * e0[2] + wc * e1[2] + 32) >> 6;
    let a = ((64 - wa) * e0[3] + wa * e1[3] + 32) >> 6;
    if (rot === 1) [r, a] = [a, r];
    else if (rot === 2) [g, a] = [a, g];
    else if (rot === 3) [b, a] = [a, b];
    const o = (py * dstStride + px) * 4;
    dst[o] = r;
    dst[o + 1] = g;
    dst[o + 2] = b;
    dst[o + 3] = a;
  }
}

export function decodeBc7Image(blocks, width, height) {
  const out = new Uint8Array(width * height * 4);
  const bxCount = Math.ceil(width / 4);
  const byCount = Math.ceil(height / 4);
  let off = 0;
  for (let by = 0; by < byCount; ++by) {
    for (let bx = 0; bx < bxCount; ++bx) {
      decodeBc7Block(blocks, off, out, width, width, height, bx * 4, by * 4);
      off += 16;
    }
  }
  return out;
}

// ---------------------------------------------------------------------------
// 3. ASTC 4x4 LDR — Khronos DFS Section 18 (ASTC Specification)
// ---------------------------------------------------------------------------

// BISE encoding tables indexed by range index (0..20): [maxVal, bits, trits, quints]
const ASTC_BISE_TABLE = [
  [1, 1, 0, 0], // 0
  [2, 0, 1, 0], // 1
  [3, 2, 0, 0], // 2
  [4, 0, 0, 1], // 3
  [5, 1, 1, 0], // 4
  [7, 3, 0, 0], // 5
  [9, 1, 0, 1], // 6
  [11, 2, 1, 0], // 7
  [15, 4, 0, 0], // 8
  [19, 2, 0, 1], // 9
  [23, 3, 1, 0], // 10
  [31, 5, 0, 0], // 11
  [39, 3, 0, 1], // 12
  [47, 4, 1, 0], // 13
  [63, 6, 0, 0], // 14
  [79, 4, 0, 1], // 15
  [95, 5, 1, 0], // 16
  [127, 7, 0, 0], // 17
  [159, 5, 0, 1], // 18
  [191, 6, 1, 0], // 19
  [255, 8, 0, 0], // 20
];

function biseBitCount(count, rangeIdx) {
  const [, b, t, q] = ASTC_BISE_TABLE[rangeIdx];
  if (t) return Math.ceil((count * 8) / 5) + count * b;
  if (q) return Math.ceil((count * 7) / 3) + count * b;
  return count * b;
}

function getBits128(block, start, len) {
  let v = 0;
  for (let i = 0; i < len; ++i) {
    const p = start + i;
    if (p < 0 || p >= 128) continue;
    v |= ((block[p >> 3] >>> (p & 7)) & 1) << i;
  }
  return v;
}

function decodeBise(block, startBit, count, rangeIdx) {
  const [, b, hasTrit, hasQuint] = ASTC_BISE_TABLE[rangeIdx];
  const out = new Uint16Array(count);
  let pos = startBit;
  const rd = (n) => {
    const v = getBits128(block, pos, n);
    pos += n;
    return v;
  };
  if (hasTrit) {
    for (let i = 0; i < count; i += 5) {
      const m = [0, 0, 0, 0, 0];
      const t = [0, 0, 0, 0, 0];
      m[0] = rd(b);
      let T = rd(2);
      m[1] = rd(b);
      T |= rd(2) << 2;
      m[2] = rd(b);
      T |= rd(1) << 4;
      m[3] = rd(b);
      T |= rd(2) << 5;
      m[4] = rd(b);
      T |= rd(1) << 7;
      let C;
      if (((T >> 2) & 7) === 7) {
        C = (((T >> 5) & 7) << 2) | (T & 3);
        t[4] = t[3] = 2;
      } else {
        C = T & 0x1f;
        if (((T >> 5) & 3) === 3) {
          t[4] = 2;
          t[3] = (T >> 7) & 1;
        } else {
          t[4] = (T >> 7) & 1;
          t[3] = (T >> 5) & 3;
        }
      }
      if ((C & 3) === 3) {
        t[2] = 2;
        t[1] = (C >> 4) & 1;
        t[0] = (((C >> 3) & 1) << 1) | (((C >> 2) & 1) & ~((C >> 3) & 1));
      } else if (((C >> 2) & 3) === 3) {
        t[2] = 2;
        t[1] = 2;
        t[0] = C & 3;
      } else {
        t[2] = (C >> 4) & 1;
        t[1] = (C >> 2) & 3;
        t[0] = (C & 3) === 3 ? 2 : C & 3;
      }
      for (let k = 0; k < 5 && i + k < count; ++k) out[i + k] = (t[k] << b) | m[k];
    }
  } else if (hasQuint) {
    for (let i = 0; i < count; i += 3) {
      const m = [0, 0, 0];
      m[0] = rd(b);
      let Q = rd(3);
      m[1] = rd(b);
      Q |= rd(2) << 3;
      m[2] = rd(b);
      Q |= rd(2) << 5;
      const [qa, qb, qc] = decodeAstcQuints(Q);
      const q = [qa, qb, qc];
      for (let k = 0; k < 3 && i + k < count; ++k) out[i + k] = (q[k] << b) | m[k];
    }
  } else {
    for (let i = 0; i < count; ++i) out[i] = rd(b);
  }
  return out;
}

// Exact ASTC quint decoding (Khronos Data Format Spec Section 18.12):
function decodeAstcQuints(Q) {
  let q0, q1, q2, C;
  if (((Q >> 1) & 3) === 3 && ((Q >> 5) & 3) === 0) {
    q0 = 4;
    q1 = 4;
    const q0Bit = Q & 1;
    q2 = (q0Bit << 2) | ((((Q >> 4) & 1) & (1 - q0Bit)) << 1) | (((Q >> 3) & 1) & (1 - q0Bit));
    return [q0, q1, q2];
  }
  if (((Q >> 1) & 3) === 3) {
    q2 = 4;
    C = (((Q >> 3) & 3) << 3) | ((~(Q >> 5) & 3) << 1) | (Q & 1);
  } else {
    q2 = (Q >> 5) & 3;
    C = Q & 0x1f;
  }
  if ((C & 7) === 5) {
    q1 = 4;
    q0 = (C >> 3) & 3;
  } else {
    q1 = (C >> 3) & 3;
    q0 = C & 7;
  }
  return [q0, q1, q2];
}

// Exact Khronos DFS Section 18.14 (Weight Unquantization) for all 12 weight ranges (returns 0..64).
function unquantizeAstcWeight(v, rangeIdx) {
  let w;
  switch (rangeIdx) {
    case 0: return v ? 64 : 0;
    case 1: return v === 0 ? 0 : v === 1 ? 32 : 64;
    case 2: w = (v << 4) | (v << 2) | v; break;
    case 3: return [0, 16, 32, 48, 64][v];
    case 4: { // 0..5 (1 bit + trit): C=50, B=0
      const a = v & 1, D = v >> 1;
      const A = a ? 0x7f : 0;
      const t = ((D * 50) ^ A) & 0x7f;
      w = (A & 0x20) | (t >> 2);
      break;
    }
    case 5: w = (v << 3) | v; break; // 0..7 (3 bits)
    case 6: { // 0..9 (1 bit + quint): C=28, B=0
      const a = v & 1, D = v >> 1;
      const A = a ? 0x7f : 0;
      const t = ((D * 28) ^ A) & 0x7f;
      w = (A & 0x20) | (t >> 2);
      break;
    }
    case 7: { // 0..11 (2 bits + trit): C=23, B={b,0,0,0,b,0,b}
      const a = v & 1, b = (v >> 1) & 1, D = v >> 2;
      const A = a ? 0x7f : 0;
      const B = b ? 0x45 : 0;
      const t = ((D * 23 + B) ^ A) & 0x7f;
      w = (A & 0x20) | (t >> 2);
      break;
    }
    case 8: w = (v << 2) | (v >> 2); break; // 0..15 (4 bits)
    case 9: { // 0..19 (2 bits + quint): C=13, B={b,0,0,0,0,b,0}
      const a = v & 1, b = (v >> 1) & 1, D = v >> 2;
      const A = a ? 0x7f : 0;
      const B = b ? 0x42 : 0;
      const t = ((D * 13 + B) ^ A) & 0x7f;
      w = (A & 0x20) | (t >> 2);
      break;
    }
    case 10: { // 0..23 (3 bits + trit): C=11, B={c,b,0,0,0,c,b}
      const a = v & 1, b = (v >> 1) & 1, c = (v >> 2) & 1, D = v >> 3;
      const A = a ? 0x7f : 0;
      const B = (c << 6) | (b << 5) | (c << 1) | b;
      const t = ((D * 11 + B) ^ A) & 0x7f;
      w = (A & 0x20) | (t >> 2);
      break;
    }
    case 11: w = (v << 1) | (v >> 4); break; // 0..31 (5 bits)
    default: return 0;
  }
  return w > 32 ? w + 1 : w;
}

// Exact Khronos DFS Section 18.16 (Color Unquantization) for ranges 4..20 (maxVal 5..255).
function unquantizeAstcColor(v, rangeIdx) {
  const [, bits, hasTrit, hasQuint] = ASTC_BISE_TABLE[rangeIdx];
  if (!hasTrit && !hasQuint) {
    // Bit replication to 8 bits
    let out = 0;
    for (let shift = 8 - bits; shift > -bits; shift -= bits) {
      out |= shift >= 0 ? v << shift : v >>> -shift;
    }
    return out & 0xff;
  }
  const a = v & 1;
  const A = a ? 0x1ff : 0;
  const D = v >> bits;
  let B = 0,
    C = 0;
  if (hasTrit) {
    if (bits === 1) {
      C = 204;
    } else if (bits === 2) {
      const b = (v >> 1) & 1;
      B = b ? 0x116 : 0; // {b,0,0,0,b,0,1,1,0}
      C = 93;
    } else if (bits === 3) {
      const b = (v >> 1) & 1,
        c = (v >> 2) & 1;
      B = (c << 8) | (b << 7) | (c << 3) | (b << 2) | 3; // {c,b,0,0,0,c,b,1,1}? Wait: let's check exact bit positions!
      // Khronos Table 111 (9-bit B):
      // b=2 (0..11): {b,0,0,0,b,0,1,1,0} = (b<<8)|(b<<4)|6  (Wait: 0x116 = 256+16+6! Correct!)
      // b=3 (0..23): {c,b,0,0,0,c,b,1,0} = (c<<8)|(b<<7)|(c<<3)|(b<<2)|2!
      // b=4 (0..47): {d,c,b,0,0,0,d,c,b} = (d<<8)|(c<<7)|(b<<6)|(d<<2)|(c<<1)|b!
      // b=5 (0..95): {e,d,c,b,0,0,0,e,d} = (e<<8)|(d<<7)|(c<<6)|(b<<5)|(e<<1)|d!
      // b=6 (0..191):{f,e,d,c,b,0,0,0,f} = (f<<8)|(e<<7)|(d<<6)|(c<<5)|(b<<4)|f!
      B = (c << 8) | (b << 7) | (c << 3) | (b << 2) | 2;
      C = 44;
    } else if (bits === 4) {
      const b = (v >> 1) & 1,
        c = (v >> 2) & 1,
        d = (v >> 3) & 1;
      B = (d << 8) | (c << 7) | (b << 6) | (d << 2) | (c << 1) | b;
      C = 22;
    } else if (bits === 5) {
      const b = (v >> 1) & 1,
        c = (v >> 2) & 1,
        d = (v >> 3) & 1,
        e = (v >> 4) & 1;
      B = (e << 8) | (d << 7) | (c << 6) | (b << 5) | (e << 1) | d;
      C = 11;
    } else if (bits === 6) {
      const b = (v >> 1) & 1,
        c = (v >> 2) & 1,
        d = (v >> 3) & 1,
        e = (v >> 4) & 1,
        f = (v >> 5) & 1;
      B = (f << 8) | (e << 7) | (d << 6) | (c << 5) | (b << 4) | f;
      C = 5;
    }
  } else {
    // Quints (Table 111)
    if (bits === 1) {
      C = 113;
    } else if (bits === 2) {
      const b = (v >> 1) & 1;
      B = (b << 8) | (b << 3) | (b << 2); // {b,0,0,0,0,b,b,0,0} = (b<<8)|(b<<3)|(b<<2)
      C = 54;
    } else if (bits === 3) {
      const b = (v >> 1) & 1,
        c = (v >> 2) & 1;
      B = (c << 8) | (b << 7) | (c << 2) | (b << 1) | 1; // {c,b,0,0,0,0,c,b,1}
      C = 26;
    } else if (bits === 4) {
      const b = (v >> 1) & 1,
        c = (v >> 2) & 1,
        d = (v >> 3) & 1;
      B = (d << 8) | (c << 7) | (b << 6) | (d << 1) | c; // {d,c,b,0,0,0,0,d,c}
      C = 13;
    } else if (bits === 5) {
      const b = (v >> 1) & 1,
        c = (v >> 2) & 1,
        d = (v >> 3) & 1,
        e = (v >> 4) & 1;
      B = (e << 8) | (d << 7) | (c << 6) | (b << 5) | e; // {e,d,c,b,0,0,0,0,e}
      C = 6;
    }
  }
  let t = (D * C + B) ^ A;
  t = (A & 0x80) | ((t & 0x1ff) >> 2);
  return t & 0xff;
}

function astcHash52(p) {
  p = p >>> 0;
  p ^= p >>> 15;
  p = (p - (p << 17)) >>> 0;
  p = (p + (p << 7)) >>> 0;
  p = (p + (p << 4)) >>> 0;
  p ^= p >>> 5;
  p = (p + (p << 16)) >>> 0;
  p ^= p >>> 7;
  p ^= p >>> 3;
  p ^= p << 6;
  p ^= p >>> 17;
  return p >>> 0;
}

function astcSelectPartition(seed, x, y, partCount) {
  if (partCount <= 1) return 0;
  // Small block (4x4 has 16 < 31 texels): shift x, y left by 1
  x <<= 1;
  y <<= 1;
  seed += (partCount - 1) * 1024;
  const rnum = astcHash52(seed);
  let seed1 = rnum & 0xf;
  let seed2 = (rnum >>> 4) & 0xf;
  let seed3 = (rnum >>> 8) & 0xf;
  let seed4 = (rnum >>> 12) & 0xf;
  let seed5 = (rnum >>> 16) & 0xf;
  let seed6 = (rnum >>> 20) & 0xf;
  let seed7 = (rnum >>> 24) & 0xf;
  let seed8 = (rnum >>> 28) & 0xf;
  let seed9 = (rnum >>> 18) & 0xf;
  let seed10 = (rnum >>> 22) & 0xf;
  let seed11 = (rnum >>> 26) & 0xf;
  let seed12 = (((rnum >>> 30) | (rnum << 2)) >>> 0) & 0xf;

  seed1 *= seed1;
  seed2 *= seed2;
  seed3 *= seed3;
  seed4 *= seed4;
  seed5 *= seed5;
  seed6 *= seed6;
  seed7 *= seed7;
  seed8 *= seed8;
  seed9 *= seed9;
  seed10 *= seed10;
  seed11 *= seed11;
  seed12 *= seed12;

  let sh1, sh2;
  if (seed & 1) {
    sh1 = seed & 2 ? 4 : 5;
    sh2 = partCount === 3 ? 6 : 5;
  } else {
    sh1 = partCount === 3 ? 6 : 5;
    sh2 = seed & 2 ? 4 : 5;
  }
  const sh3 = seed & 0x10 ? sh1 : sh2;

  seed1 >>= sh1;
  seed2 >>= sh2;
  seed3 >>= sh1;
  seed4 >>= sh2;
  seed5 >>= sh1;
  seed6 >>= sh2;
  seed7 >>= sh1;
  seed8 >>= sh2;
  seed9 >>= sh3;
  seed10 >>= sh3;
  seed11 >>= sh3;
  seed12 >>= sh3;

  let a = (seed1 * x + seed2 * y + (rnum >>> 14)) & 0x3f;
  let b = (seed3 * x + seed4 * y + (rnum >>> 10)) & 0x3f;
  let c = (seed5 * x + seed6 * y + (rnum >>> 6)) & 0x3f;
  let d = (seed7 * x + seed8 * y + (rnum >>> 2)) & 0x3f;

  if (partCount < 4) d = 0;
  if (partCount < 3) c = 0;
  if (a >= b && a >= c && a >= d) return 0;
  if (b >= c && b >= d) return 1;
  if (c >= d) return 2;
  return 3;
}

function bitTransferSigned(a, b) {
  b >>= 1;
  b |= a & 0x80;
  a >>= 1;
  a &= 0x3f;
  if (a & 0x20) a -= 0x40;
  return [a, b];
}

function blueContract(r, g, b, a) {
  return [(r + b) >> 1, (g + b) >> 1, b, a];
}

function decodeAstcEndpoints(cem, v, off) {
  let e0, e1;
  switch (cem) {
    case 0: { // LDR Luminance, direct
      const l0 = v[off], l1 = v[off + 1];
      return [[l0, l0, l0, 255], [l1, l1, l1, 255]];
    }
    case 1: { // LDR Luminance, base+offset
      const l0 = (v[off] >> 2) | (v[off + 1] & 0xc0);
      const l1 = Math.min(255, l0 + (v[off + 1] & 0x3f));
      return [[l0, l0, l0, 255], [l1, l1, l1, 255]];
    }
    case 4: { // LDR Luminance+Alpha, direct
      const l0 = v[off], l1 = v[off + 1], a0 = v[off + 2], a1 = v[off + 3];
      return [[l0, l0, l0, a0], [l1, l1, l1, a1]];
    }
    case 5: { // LDR Luminance+Alpha, base+offset
      const [dl, l0] = bitTransferSigned(v[off + 1], v[off]);
      const [da, a0] = bitTransferSigned(v[off + 3], v[off + 2]);
      return [
        [clamp8(l0), clamp8(l0), clamp8(l0), clamp8(a0)],
        [clamp8(l0 + dl), clamp8(l0 + dl), clamp8(l0 + dl), clamp8(a0 + da)],
      ];
    }
    case 6: { // LDR RGB, base+scale
      const r = v[off], g = v[off + 1], b = v[off + 2], s = v[off + 3];
      return [[(r * s) >> 8, (g * s) >> 8, (b * s) >> 8, 255], [r, g, b, 255]];
    }
    case 8: { // LDR RGB, direct
      const s0 = v[off] + v[off + 2] + v[off + 4];
      const s1 = v[off + 1] + v[off + 3] + v[off + 5];
      if (s1 >= s0) {
        return [[v[off], v[off + 2], v[off + 4], 255], [v[off + 1], v[off + 3], v[off + 5], 255]];
      }
      return [
        blueContract(v[off + 1], v[off + 3], v[off + 5], 255),
        blueContract(v[off], v[off + 2], v[off + 4], 255),
      ];
    }
    case 9: { // LDR RGB, base+offset
      const [dr, r0] = bitTransferSigned(v[off + 1], v[off]);
      const [dg, g0] = bitTransferSigned(v[off + 3], v[off + 2]);
      const [db, b0] = bitTransferSigned(v[off + 5], v[off + 4]);
      if (dr + dg + db >= 0) {
        e0 = [clamp8(r0), clamp8(g0), clamp8(b0), 255];
        e1 = [clamp8(r0 + dr), clamp8(g0 + dg), clamp8(b0 + db), 255];
      } else {
        e0 = blueContract(r0 + dr, g0 + dg, b0 + db, 255).map(clamp8);
        e1 = blueContract(r0, g0, b0, 255).map(clamp8);
      }
      return [e0, e1];
    }
    case 10: { // LDR RGB base+scale plus two A
      const r = v[off], g = v[off + 1], b = v[off + 2], s = v[off + 3], a0 = v[off + 4], a1 = v[off + 5];
      return [[(r * s) >> 8, (g * s) >> 8, (b * s) >> 8, a0], [r, g, b, a1]];
    }
    case 12: { // LDR RGBA, direct
      const s0 = v[off] + v[off + 2] + v[off + 4];
      const s1 = v[off + 1] + v[off + 3] + v[off + 5];
      if (s1 >= s0) {
        return [[v[off], v[off + 2], v[off + 4], v[off + 6]], [v[off + 1], v[off + 3], v[off + 5], v[off + 7]]];
      }
      return [
        blueContract(v[off + 1], v[off + 3], v[off + 5], v[off + 7]),
        blueContract(v[off], v[off + 2], v[off + 4], v[off + 6]),
      ];
    }
    case 13: { // LDR RGBA, base+offset
      const [dr, r0] = bitTransferSigned(v[off + 1], v[off]);
      const [dg, g0] = bitTransferSigned(v[off + 3], v[off + 2]);
      const [db, b0] = bitTransferSigned(v[off + 5], v[off + 4]);
      const [da, a0] = bitTransferSigned(v[off + 7], v[off + 6]);
      if (dr + dg + db >= 0) {
        e0 = [clamp8(r0), clamp8(g0), clamp8(b0), clamp8(a0)];
        e1 = [clamp8(r0 + dr), clamp8(g0 + dg), clamp8(b0 + db), clamp8(a0 + da)];
      } else {
        e0 = blueContract(r0 + dr, g0 + dg, b0 + db, a0 + da).map(clamp8);
        e1 = blueContract(r0, g0, b0, a0).map(clamp8);
      }
      return [e0, e1];
    }
    default:
      throw new Error(`Unsupported ASTC HDR/reserved CEM ${cem}`);
  }
}

function decodeAstcBlockMode(mode) {
  let N, M, R, H, D;
  const r0 = mode & 3;
  if (r0 === 0) {
    // Table 95 rows with bits [1:0] == 00
    const b87 = (mode >> 7) & 3;
    D = (mode >> 10) & 1;
    H = (mode >> 9) & 1;
    R = ((mode >> 2) & 1) | (((mode >> 3) & 1) << 1) | (((mode >> 4) & 1) << 2);
    // Wait: let's check Table 95 exact bit positions for bits [1:0] == 00!
    // Row 1: D H 0 0 A A R0 R2 R1 0 0 -> N=12, M=A+2
    // Row 2: D H 0 1 A A R0 R2 R1 0 0 -> N=A+2, M=12
    // Row 3: D H 1 1 0 0 R0 R2 R1 0 0 -> N=6, M=10
    // Row 4: D H 1 1 0 1 R0 R2 R1 0 0 -> N=10, M=6
    // Row 5: B B 1 0 A A R0 R2 R1 0 0 -> D=0, H=0, N=A+6, M=B+6
    // All of these have N or M >= 6, which exceeds 4x4 block size!
    return null;
  }
  const b32 = (mode >> 2) & 3;
  R = ((mode >> 4) & 1) | ((mode & 3) << 1);
  D = (mode >> 10) & 1;
  H = (mode >> 9) & 1;
  const A = (mode >> 5) & 3;
  const B = (mode >> 7) & 3;
  if (b32 === 0) {
    N = B + 4;
    M = A + 2;
  } else if (b32 === 1) {
    N = B + 8;
    M = A + 2;
  } else if (b32 === 2) {
    N = A + 2;
    M = B + 8;
  } else {
    // b32 === 3
    if ((mode >> 8) & 1) {
      N = ((mode >> 7) & 1) + 2;
      M = A + 2;
    } else {
      N = A + 2;
      M = ((mode >> 7) & 1) + 6;
    }
  }
  const rangeIdx = (H ? 6 : 0) + (R - 2);
  if (R < 2 || N > 4 || M > 4 || rangeIdx < 0 || rangeIdx > 11) return null;
  return { N, M, rangeIdx, D };
}

function decodeAstc4x4Block(src, off, dst, dstStride, width, height, bx, by) {
  const block = src.subarray(off, off + 16);
  const mode = block[0] | ((block[1] & 7) << 8);

  // Check void-extent block: bits [8:0] == 0b111111100
  if ((mode & 0x1ff) === 0x1fc) {
    const r = block[9]; // high byte of uint16 UNORM16 -> UNORM8 (LDR void extent repeats byte)
    const g = block[11];
    const b = block[13];
    const a = block[15];
    for (let y = 0; y < 4; ++y)
      for (let x = 0; x < 4; ++x)
        if (bx + x < width && by + y < height) {
          const o = ((by + y) * dstStride + (bx + x)) * 4;
          dst[o] = r;
          dst[o + 1] = g;
          dst[o + 2] = b;
          dst[o + 3] = a;
        }
    return;
  }

  const bm = decodeAstcBlockMode(mode);
  if (!bm) throw new Error(`Invalid ASTC 4x4 block mode 0x${mode.toString(16)}`);

  const partCount = getBits128(block, 11, 2) + 1;
  let bitPos = 13;
  let partSeed = 0;
  let cems = new Uint8Array(partCount);
  let extraCemBits = 0;
  let extraCemBase = 0;

  // Weight bits live at the top of the 128-bit block, stored bit-reversed!
  const weightCount = bm.N * bm.M * (bm.D ? 2 : 1);
  const weightBits = biseBitCount(weightCount, bm.rangeIdx);

  // Dual-plane channel selector sits right below the weight bits (2 bits).
  const ccsStart = 128 - weightBits - (bm.D ? 2 : 0);
  const ccs = bm.D ? getBits128(block, ccsStart, 2) : -1;

  if (partCount === 1) {
    cems[0] = getBits128(block, bitPos, 4);
    bitPos += 4;
  } else {
    partSeed = getBits128(block, bitPos, 10);
    bitPos += 10;
    const cemField = getBits128(block, bitPos, 6);
    bitPos += 6;
    if ((cemField & 3) === 0) {
      const shared = cemField >> 2;
      for (let p = 0; p < partCount; ++p) cems[p] = shared;
    } else {
      const baseClass = (cemField & 3) - 1;
      extraCemBits = 3 * partCount - 4;
      extraCemBase = ccsStart - extraCemBits;
      const combined = (cemField >> 2) | (getBits128(block, extraCemBase, extraCemBits) << 4);
      const classOff = new Uint8Array(partCount);
      for (let p = 0; p < partCount; ++p) classOff[p] = (combined >> p) & 1;
      for (let p = 0; p < partCount; ++p) {
        const sub = (combined >> (partCount + 2 * p)) & 3;
        cems[p] = ((baseClass + classOff[p]) << 2) | sub;
      }
    }
  }

  let totalColorInts = 0;
  for (let p = 0; p < partCount; ++p) totalColorInts += ((cems[p] >> 2) + 1) * 2;
  const colorEndBit = extraCemBits ? extraCemBase : ccsStart;
  const colorAvailBits = colorEndBit - bitPos;

  // Pick largest BISE range whose encoded bit count fits in colorAvailBits (max rangeIdx = 20 -> 255).
  let colorRange = 20;
  while (colorRange > 0 && biseBitCount(totalColorInts, colorRange) > colorAvailBits) --colorRange;
  const colorRaw = decodeBise(block, bitPos, totalColorInts, colorRange);
  const colorUnq = new Uint8Array(totalColorInts);
  for (let i = 0; i < totalColorInts; ++i) colorUnq[i] = unquantizeAstcColor(colorRaw[i], colorRange);

  const endpoints = [];
  let cOff = 0;
  for (let p = 0; p < partCount; ++p) {
    endpoints.push(decodeAstcEndpoints(cems[p], colorUnq, cOff));
    cOff += ((cems[p] >> 2) + 1) * 2;
  }

  // Reverse the 128 bits to read weight BISE from bit 127 downwards as bit 0 upwards.
  const rev = new Uint8Array(16);
  for (let i = 0; i < weightBits; ++i) {
    const srcBit = 127 - i;
    if ((block[srcBit >> 3] >>> (srcBit & 7)) & 1) rev[i >> 3] |= 1 << (i & 7);
  }
  const wRaw = decodeBise(rev, 0, weightCount, bm.rangeIdx);
  const wGrid = new Uint8Array(weightCount);
  for (let i = 0; i < weightCount; ++i) wGrid[i] = unquantizeAstcWeight(wRaw[i], bm.rangeIdx);

  // Bilinear weight infill from (N, M) to (4, 4) (exact Khronos Section 18.15).
  const stride = bm.D ? 2 : 1;
  const getGridW = (gx, gy, plane) => wGrid[(gy * bm.N + gx) * stride + plane];
  const sampleWeight = (x, y, plane) => {
    if (bm.N === 4 && bm.M === 4) return getGridW(x, y, plane);
    const Ds = Math.floor((1024 + 2) / 3); // 342
    const cs = Ds * x;
    const ct = Ds * y;
    const gs = (cs * (bm.N - 1) + 32) >> 6;
    const gt = (ct * (bm.M - 1) + 32) >> 6;
    const js = gs >> 4;
    const fs = gs & 0xf;
    const jt = gt >> 4;
    const ft = gt & 0xf;
    const w11 = (fs * ft + 8) >> 4;
    const w10 = ft - w11;
    const w01 = fs - w11;
    const w00 = 16 - fs - ft + w11;
    const v00 = getGridW(js, jt, plane);
    const v01 = js + 1 < bm.N ? getGridW(js + 1, jt, plane) : 0;
    const v10 = jt + 1 < bm.M ? getGridW(js, jt + 1, plane) : 0;
    const v11 = js + 1 < bm.N && jt + 1 < bm.M ? getGridW(js + 1, jt + 1, plane) : 0;
    return (v00 * w00 + v01 * w01 + v10 * w10 + v11 * w11 + 8) >> 4;
  };

  for (let y = 0; y < 4; ++y) {
    for (let x = 0; x < 4; ++x) {
      const px = bx + x;
      const py = by + y;
      if (px >= width || py >= height) continue;
      const p = astcSelectPartition(partSeed, x, y, partCount);
      const [e0, e1] = endpoints[p];
      const w0 = sampleWeight(x, y, 0);
      const w1 = bm.D ? sampleWeight(x, y, 1) : w0;
      const o = (py * dstStride + px) * 4;
      for (let c = 0; c < 4; ++c) {
        const w = bm.D && c === ccs ? w1 : w0;
        dst[o + c] = ((64 - w) * e0[c] + w * e1[c] + 32) >> 6;
      }
    }
  }
}

export function decodeAstc4x4Image(blocks, width, height) {
  const out = new Uint8Array(width * height * 4);
  const bxCount = Math.ceil(width / 4);
  const byCount = Math.ceil(height / 4);
  let off = 0;
  for (let by = 0; by < byCount; ++by) {
    for (let bx = 0; bx < bxCount; ++bx) {
      decodeAstc4x4Block(blocks, off, out, width, width, height, bx * 4, by * 4);
      off += 16;
    }
  }
  return out;
}
