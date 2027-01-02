// Procedural retro SLR / rangefinder camera hero for examples/model-viewer.
// Uses only Node.js built-ins and stock raysynapse/assets/pack.mjs (MIT).
import { resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const TAU = Math.PI * 2;
const { abs, asin, cos, floor, hypot, log2, max, min, pow, round, sign, sin } = Math;

const IDENTITY = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
const translate = (x, y, z) => [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1];
const clamp = (x, lo, hi) => min(hi, max(lo, x));
const smoothstep = (e0, e1, x) => {
  const t = clamp((x - e0) / (e1 - e0), 0, 1);
  return t * t * (3 - 2 * t);
};

// Deterministic integer hash for procedural textures (cross-platform identical).
function hash2(x, y, seed) {
  let h =
    Math.imul(x | 0, 374761393) ^ Math.imul(y | 0, 668265263) ^ Math.imul(seed | 0, 2147483647);
  h = Math.imul(h ^ (h >>> 13), 1274126177);
  return ((h ^ (h >>> 16)) >>> 0) / 4294967296;
}

function srgbToLinear(u8) {
  const x = u8 / 255;
  return x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4);
}

function linearToSrgb(x) {
  const c = clamp(x, 0, 1);
  const s = c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055;
  return clamp(round(s * 255), 0, 255);
}

function mipChain(base, size, mode) {
  const levels = floor(log2(size)) + 1;
  const mips = [base];
  let w = size;
  let prev = base;
  for (let level = 1; level < levels; ++level) {
    const nw = max(1, w >> 1);
    const next = new Uint8Array(nw * nw * 4);
    for (let y = 0; y < nw; ++y) {
      for (let x = 0; x < nw; ++x) {
        const i00 = (y * 2 * w + x * 2) * 4;
        const i10 = i00 + 4;
        const i01 = i00 + w * 4;
        const i11 = i01 + 4;
        const dst = (y * nw + x) * 4;
        if (mode === 'srgb') {
          for (let c = 0; c < 3; ++c) {
            const avg =
              0.25 *
              (srgbToLinear(prev[i00 + c]) +
                srgbToLinear(prev[i10 + c]) +
                srgbToLinear(prev[i01 + c]) +
                srgbToLinear(prev[i11 + c]));
            next[dst + c] = linearToSrgb(avg);
          }
          next[dst + 3] = round(
            0.25 * (prev[i00 + 3] + prev[i10 + 3] + prev[i01 + 3] + prev[i11 + 3]),
          );
        } else if (mode === 'normal') {
          let nx = 0;
          let ny = 0;
          let nz = 0;
          for (const idx of [i00, i10, i01, i11]) {
            nx += prev[idx] / 127.5 - 1;
            ny += prev[idx + 1] / 127.5 - 1;
            nz += prev[idx + 2] / 127.5 - 1;
          }
          nz = max(0.2, nz);
          const inv = 1 / hypot(nx, ny, nz);
          next[dst] = clamp(round(127.5 * (1 + nx * inv)), 0, 255);
          next[dst + 1] = clamp(round(127.5 * (1 + ny * inv)), 0, 255);
          next[dst + 2] = clamp(round(127.5 * (1 + nz * inv)), 128, 255);
          next[dst + 3] = 255;
        } else {
          for (let c = 0; c < 4; ++c) {
            next[dst + c] = round(
              0.25 * (prev[i00 + c] + prev[i10 + c] + prev[i01 + c] + prev[i11 + c]),
            );
          }
        }
      }
    }
    mips.push(next);
    prev = next;
    w = nw;
  }
  return mips;
}

function buildProceduralTextures() {
  const size = 128;

  // 1. Tileable Worley pebble-grain leatherette (albedo sRGB8, normal rgba8, ORM rgba8).
  const cells = 16;
  const px = new Float32Array(cells * cells);
  const py = new Float32Array(cells * cells);
  const pAmp = new Float32Array(cells * cells);
  for (let cy = 0; cy < cells; ++cy) {
    for (let cx = 0; cx < cells; ++cx) {
      const k = cy * cells + cx;
      px[k] = cx + 0.16 + 0.68 * hash2(cx, cy, 101);
      py[k] = cy + 0.16 + 0.68 * hash2(cx, cy, 203);
      pAmp[k] = 0.84 + 0.16 * hash2(cx, cy, 307);
    }
  }
  const height = new Float32Array(size * size);
  for (let y = 0; y < size; ++y) {
    const gy = ((y + 0.5) / size) * cells;
    const iy = floor(gy);
    for (let x = 0; x < size; ++x) {
      const gx = ((x + 0.5) / size) * cells;
      const ix = floor(gx);
      let d1 = 1e9;
      let d2 = 1e9;
      let amp = 1;
      for (let oy = -1; oy <= 1; ++oy) {
        const cy = (iy + oy + cells) % cells;
        for (let ox = -1; ox <= 1; ++ox) {
          const cx = (ix + ox + cells) % cells;
          const k = cy * cells + cx;
          const dx = px[k] - cx + (ix + ox) - gx;
          const dy = py[k] - cy + (iy + oy) - gy;
          const d = hypot(dx, dy);
          if (d < d1) {
            d2 = d1;
            d1 = d;
            amp = pAmp[k];
          } else if (d < d2) {
            d2 = d;
          }
        }
      }
      const ridge = smoothstep(0.015, 0.24, d2 - d1);
      const dome = ridge * (1 - 0.26 * min(1, d1 * d1));
      const grain = 0.05 * (hash2(x, y, 409) - 0.5);
      height[y * size + x] = clamp(dome * amp + grain, 0, 1);
    }
  }

  const leatherAlbedo = new Uint8Array(size * size * 4);
  const leatherNormal = new Uint8Array(size * size * 4);
  const leatherOrm = new Uint8Array(size * size * 4);
  for (let y = 0; y < size; ++y) {
    const ym = (y + size - 1) % size;
    const yp = (y + 1) % size;
    for (let x = 0; x < size; ++x) {
      const xm = (x + size - 1) % size;
      const xp = (x + 1) % size;
      const h = height[y * size + x];
      const dx = (height[y * size + xp] - height[y * size + xm]) * 2.1;
      const dy = (height[yp * size + x] - height[ym * size + x]) * 2.1;
      const inv = 1 / hypot(-dx, -dy, 1);
      const o = (y * size + x) * 4;
      const tone = 0.64 + 0.36 * h;
      leatherAlbedo[o] = linearToSrgb(tone * 0.94);
      leatherAlbedo[o + 1] = linearToSrgb(tone * 0.97);
      leatherAlbedo[o + 2] = linearToSrgb(tone);
      leatherAlbedo[o + 3] = 255;

      leatherNormal[o] = clamp(round(127.5 * (1 - dx * inv)), 0, 255);
      leatherNormal[o + 1] = clamp(round(127.5 * (1 - dy * inv)), 0, 255);
      leatherNormal[o + 2] = clamp(round(127.5 * (1 + inv)), 128, 255);
      leatherNormal[o + 3] = 255;

      leatherOrm[o] = clamp(round((0.54 + 0.46 * h) * 255), 0, 255);
      leatherOrm[o + 1] = clamp(round((0.96 - 0.28 * h) * 255), 0, 255);
      leatherOrm[o + 2] = 0;
      leatherOrm[o + 3] = 255;
    }
  }

  // 2. Fine horizontal machined brushed metal (normal rgba8, ORM rgba8).
  const brushHeight = new Float32Array(size * size);
  for (let y = 0; y < size; ++y) {
    const rowBase = hash2(0, y, 613) - 0.5;
    const rowWave = 0.25 * sin((TAU * y * 5) / size) + 0.15 * cos((TAU * y * 13) / size);
    for (let x = 0; x < size; ++x) {
      const streak =
        0.58 * rowBase +
        0.22 * (hash2(x >> 2, y, 719) - 0.5) +
        0.1 * (hash2(x, y, 821) - 0.5) +
        0.2 * rowWave;
      brushHeight[y * size + x] = clamp(0.5 + 0.45 * streak, 0, 1);
    }
  }
  const brushedNormal = new Uint8Array(size * size * 4);
  const brushedOrm = new Uint8Array(size * size * 4);
  for (let y = 0; y < size; ++y) {
    const ym = (y + size - 1) % size;
    const yp = (y + 1) % size;
    for (let x = 0; x < size; ++x) {
      const xm = (x + size - 1) % size;
      const xp = (x + 1) % size;
      const h = brushHeight[y * size + x];
      const dx = (brushHeight[y * size + xp] - brushHeight[y * size + xm]) * 0.25;
      const dy = (brushHeight[yp * size + x] - brushHeight[ym * size + x]) * 0.85;
      const inv = 1 / hypot(-dx, -dy, 1);
      const o = (y * size + x) * 4;
      brushedNormal[o] = clamp(round(127.5 * (1 - dx * inv)), 0, 255);
      brushedNormal[o + 1] = clamp(round(127.5 * (1 - dy * inv)), 0, 255);
      brushedNormal[o + 2] = clamp(round(127.5 * (1 + inv)), 128, 255);
      brushedNormal[o + 3] = 255;

      brushedOrm[o] = clamp(round((0.92 + 0.08 * h) * 255), 0, 255);
      brushedOrm[o + 1] = clamp(round((0.84 + 0.16 * h) * 255), 0, 255);
      brushedOrm[o + 2] = 255;
      brushedOrm[o + 3] = 255;
    }
  }

  // 3. Concentric lathe-turned dial cap (normal rgba8, ORM rgba8).
  const turnedNormal = new Uint8Array(size * size * 4);
  const turnedOrm = new Uint8Array(size * size * 4);
  for (let y = 0; y < size; ++y) {
    const v = 0.5 - (y + 0.5) / size;
    for (let x = 0; x < size; ++x) {
      const u = (x + 0.5) / size - 0.5;
      const r = hypot(u, v);
      const slope = r > 1e-4 ? 0.18 * cos(TAU * r * 28) + 0.05 * cos(TAU * r * 9) : 0;
      const nx = r > 1e-4 ? (-u / r) * slope : 0;
      const ny = r > 1e-4 ? (-v / r) * slope : 0;
      const inv = 1 / hypot(nx, ny, 1);
      const groove = 0.5 + 0.5 * sin(TAU * r * 28);
      const o = (y * size + x) * 4;
      turnedNormal[o] = clamp(round(127.5 * (1 + nx * inv)), 0, 255);
      turnedNormal[o + 1] = clamp(round(127.5 * (1 + ny * inv)), 0, 255);
      turnedNormal[o + 2] = clamp(round(127.5 * (1 + inv)), 128, 255);
      turnedNormal[o + 3] = 255;

      turnedOrm[o] = clamp(round((0.93 + 0.07 * groove) * 255), 0, 255);
      turnedOrm[o + 1] = clamp(round((0.82 + 0.18 * groove) * 255), 0, 255);
      turnedOrm[o + 2] = 255;
      turnedOrm[o + 3] = 255;
    }
  }

  return [
    {
      name: 'LeatherAlbedo',
      width: size,
      height: size,
      format: 1,
      mips: mipChain(leatherAlbedo, size, 'srgb'),
    },
    {
      name: 'LeatherNormal',
      width: size,
      height: size,
      format: 0,
      mips: mipChain(leatherNormal, size, 'normal'),
    },
    {
      name: 'LeatherORM',
      width: size,
      height: size,
      format: 0,
      mips: mipChain(leatherOrm, size, 'linear'),
    },
    {
      name: 'BrushedNormal',
      width: size,
      height: size,
      format: 0,
      mips: mipChain(brushedNormal, size, 'normal'),
    },
    {
      name: 'BrushedORM',
      width: size,
      height: size,
      format: 0,
      mips: mipChain(brushedOrm, size, 'linear'),
    },
    {
      name: 'TurnedNormal',
      width: size,
      height: size,
      format: 0,
      mips: mipChain(turnedNormal, size, 'normal'),
    },
    {
      name: 'TurnedORM',
      width: size,
      height: size,
      format: 0,
      mips: mipChain(turnedOrm, size, 'linear'),
    },
  ];
}

// Material indices matched to buildMaterials().
const MAT = {
  LEATHER: 0,
  SILVER: 1,
  TURNED: 2,
  GUNMETAL: 3,
  BAFFLE: 4,
  ORANGE: 5,
  BRASS: 6,
  IVORY: 7,
  COATED_OPTIC: 8,
  GLASS: 9,
};

function buildMaterials() {
  // Factors: [r, g, b, a, emR, emG, emB, roughness, metallic, normalScale, cutoff]
  // Note: Stock raster shader ambient fill scales by (1 - metallic), so satin
  // metals use 0.72-0.82 metallic to preserve luminous bevels in shadow.
  return [
    {
      name: 'CharcoalLeatherette',
      factors: [0.16, 0.175, 0.205, 1, 0, 0, 0, 0.86, 0.04, 0.9, 0],
      maps: [0, 1, 2],
      blend: false,
      both: false,
    },
    {
      name: 'SatinSilver',
      factors: [0.76, 0.79, 0.84, 1, 0, 0, 0, 0.3, 0.78, 0.32, 0],
      maps: [-1, 3, 4],
      blend: false,
      both: false,
    },
    {
      name: 'TurnedSilver',
      factors: [0.8, 0.825, 0.87, 1, 0, 0, 0, 0.26, 0.8, 0.38, 0],
      maps: [-1, 5, 6],
      blend: false,
      both: false,
    },
    {
      name: 'AnodizedGunmetal',
      factors: [0.068, 0.078, 0.098, 1, 0, 0, 0, 0.35, 0.68, 0.24, 0],
      maps: [-1, 3, 4],
      blend: false,
      both: false,
    },
    {
      name: 'MatteBaffle',
      factors: [0.018, 0.02, 0.026, 1, 0, 0, 0, 0.9, 0.04, 1, 0],
      maps: [-1, -1, -1],
      blend: false,
      both: false,
    },
    {
      name: 'WarmOrangeAnodized',
      factors: [0.9, 0.22, 0.024, 1, 0, 0, 0, 0.28, 0.42, 0.16, 0],
      maps: [-1, 3, -1],
      blend: false,
      both: false,
    },
    {
      name: 'BrassContact',
      factors: [0.82, 0.57, 0.19, 1, 0, 0, 0, 0.24, 0.82, 1, 0],
      maps: [-1, -1, -1],
      blend: false,
      both: false,
    },
    {
      name: 'EngravedIvory',
      factors: [0.88, 0.83, 0.72, 1, 0, 0, 0, 0.46, 0.05, 1, 0],
      maps: [-1, -1, -1],
      blend: false,
      both: false,
    },
    {
      name: 'CoatedInnerOptic',
      factors: [0.04, 0.15, 0.32, 1, 0, 0, 0, 0.1, 0.74, 1, 0],
      maps: [-1, -1, -1],
      blend: false,
      both: false,
    },
    {
      name: 'OpticalGlass',
      factors: [0.18, 0.45, 0.74, 1, 0, 0, 0, 0.06, 0.34, 1, 0],
      maps: [-1, -1, -1],
      blend: true,
      both: false,
    },
  ];
}

// Per-draw mesh accumulator producing validated interleaved Float32 vertices & Uint32 indices.
class MeshBuilder {
  constructor(node, material) {
    this.node = node;
    this.material = material;
    this.verts = [];
    this.tris = [];
  }

  get vertexCount() {
    return this.verts.length / 16;
  }

  vertex(px, py, pz, nx, ny, nz, u, v, tx = 0, ty = 0, tz = 0, tw = 1, rgba = [1, 1, 1, 1]) {
    const nLen = hypot(nx, ny, nz);
    const invN = nLen > 1e-8 ? 1 / nLen : 0;
    const x = invN ? nx * invN : 0;
    const y = invN ? ny * invN : 1;
    const z = invN ? nz * invN : 0;
    const d = x * tx + y * ty + z * tz;
    let a = tx - x * d;
    let b = ty - y * d;
    let c = tz - z * d;
    if (a * a + b * b + c * c < 1e-10) {
      if (abs(x) < 0.8) {
        a = 0;
        b = z;
        c = -y;
      } else {
        a = -z;
        b = 0;
        c = x;
      }
    }
    const invT = 1 / hypot(a, b, c);
    const idx = this.verts.length / 16;
    this.verts.push(
      px,
      py,
      pz,
      x,
      y,
      z,
      u,
      v,
      a * invT,
      b * invT,
      c * invT,
      tw < 0 ? -1 : 1,
      clamp(rgba[0], 0, 1),
      clamp(rgba[1], 0, 1),
      clamp(rgba[2], 0, 1),
      clamp(rgba[3], 0, 1),
    );
    return idx;
  }

  tri(a, b, c) {
    const v = this.verts;
    const oa = a * 16;
    const ob = b * 16;
    const oc = c * 16;
    const e1x = v[ob] - v[oa];
    const e1y = v[ob + 1] - v[oa + 1];
    const e1z = v[ob + 2] - v[oa + 2];
    const e2x = v[oc] - v[oa];
    const e2y = v[oc + 1] - v[oa + 1];
    const e2z = v[oc + 2] - v[oa + 2];
    const cx = e1y * e2z - e1z * e2y;
    const cy = e1z * e2x - e1x * e2z;
    const cz = e1x * e2y - e1y * e2x;
    if (cx * cx + cy * cy + cz * cz < 1e-22) return;
    this.tris.push(a, b, c);
  }

  quad(a, b, c, d) {
    this.tri(a, b, c);
    this.tri(a, c, d);
  }

  finalize(vertexOffset, indexOffset) {
    const vertices = new Float32Array(this.verts);
    const indices = Uint32Array.from(this.tris, (i) => i + vertexOffset);
    const lo = [Infinity, Infinity, Infinity];
    const hi = [-Infinity, -Infinity, -Infinity];
    for (let i = 0; i < vertices.length; i += 16) {
      for (let k = 0; k < 3; ++k) {
        const val = vertices[i + k];
        if (val < lo[k]) lo[k] = val;
        if (val > hi[k]) hi[k] = val;
      }
    }
    return {
      vertices,
      indices,
      draw: {
        node: this.node,
        material: this.material,
        first: indexOffset,
        count: indices.length,
        min: lo,
        max: hi,
      },
    };
  }
}

// Right-handed axis maps (all determinant +1) taking local +Z to target axis.
function mapAxis(x, y, z, axis) {
  if (axis === 'y') return [x, z, -y];
  if (axis === 'x') return [z, y, -x];
  if (axis === '-z') return [-x, y, -z];
  if (axis === '-y') return [x, -z, y];
  if (axis === '-x') return [-z, y, x];
  return [x, y, z];
}

// Evaluate knurl wave in [-1, 1] for machined grip flutes.
function knurlWave(theta, knurl) {
  if (!knurl?.depth) return 0;
  const phase = knurl.phase ?? 0;
  const raw = cos(knurl.teeth * theta + phase);
  if (knurl.sharpness) return sign(raw) * pow(abs(raw), knurl.sharpness);
  return raw;
}

// Turned/revolved solid around any cardinal axis with automatic hard/smooth creases and 3D knurling.
// Profile entries: { r, z, hard?, knurl?, rgba?, ao? } ordered so outward normal = T_theta x T_prof.
function addLathe(builder, profile, opts = {}) {
  const {
    cx = 0,
    cy = 0,
    cz = 0,
    axis = 'z',
    segments = 64,
    uRepeat = 4,
    vScale = 4,
    planarCapUv = false,
    capUvScale = 4,
  } = opts;

  const nProf = profile.length;
  const arcV = new Float64Array(nProf);
  for (let j = 1; j < nProf; ++j) {
    arcV[j] = arcV[j - 1] + hypot(profile[j].r - profile[j - 1].r, profile[j].z - profile[j - 1].z);
  }

  // Base unknurled segment normals (nr, nz) in the RZ half-plane.
  const segN = [];
  for (let s = 0; s < nProf - 1; ++s) {
    const dr = profile[s + 1].r - profile[s].r;
    const dz = profile[s + 1].z - profile[s].z;
    const len = hypot(dr, dz);
    segN.push(len > 1e-8 ? [dz / len, -dr / len] : null);
  }

  const ringPos = (j, i) => {
    const theta = (i / segments) * TAU;
    const p = profile[j];
    const r = max(0, p.r + (p.knurl ? p.knurl.depth * knurlWave(theta, p.knurl) : 0));
    return [r * cos(theta), r * sin(theta), p.z];
  };

  for (let s = 0; s < nProf - 1; ++s) {
    const sn = segN[s];
    if (!sn) continue;
    const p0 = profile[s];
    const p1 = profile[s + 1];
    const isCap = abs(sn[0]) < 0.25 && planarCapUv;

    const smoothStart =
      s > 0 &&
      segN[s - 1] &&
      !p0.hard &&
      !p0.knurl &&
      !profile[s - 1].knurl &&
      segN[s - 1][0] * sn[0] + segN[s - 1][1] * sn[1] >= 0.72;
    const smoothEnd =
      s + 1 < nProf - 1 &&
      segN[s + 1] &&
      !p1.hard &&
      !p1.knurl &&
      !profile[s + 2].knurl &&
      sn[0] * segN[s + 1][0] + sn[1] * segN[s + 1][1] >= 0.72;

    const blendRZ = (a, b) => {
      const nr = a[0] + b[0];
      const nz = a[1] + b[1];
      const len = hypot(nr, nz);
      return len > 1e-8 ? [nr / len, nz / len] : sn;
    };
    const n0RZ = smoothStart ? blendRZ(segN[s - 1], sn) : sn;
    const n1RZ = smoothEnd ? blendRZ(sn, segN[s + 1]) : sn;

    const emitRing = (j, nRZ, isEnd) => {
      const p = profile[j];
      const ids = new Int32Array(segments + 1);
      const isPole = p.r <= 1e-7;
      for (let i = 0; i <= segments; ++i) {
        const theta = (i / segments) * TAU;
        const ct = cos(theta);
        const st = sin(theta);
        const [lx, ly, lz] = ringPos(j, i);
        let lnx = nRZ[0] * ct;
        let lny = nRZ[0] * st;
        let lnz = nRZ[1];
        if (isPole) {
          lnx = 0;
          lny = 0;
          lnz = nRZ[1] >= 0 ? 1 : -1;
        } else if (p.knurl || (isEnd ? p0.knurl : p1.knurl)) {
          const iPrev = (i + segments - 1) % segments;
          const iNext = (i + 1) % segments;
          const a = ringPos(j, iPrev);
          const b = ringPos(j, iNext);
          const ttx = b[0] - a[0];
          const tty = b[1] - a[1];
          const other = ringPos(isEnd ? s : s + 1, i);
          const tpx = isEnd ? lx - other[0] : other[0] - lx;
          const tpy = isEnd ? ly - other[1] : other[1] - ly;
          const tpz = isEnd ? lz - other[2] : other[2] - lz;
          const cnx = tty * tpz;
          const cny = -ttx * tpz;
          const cnz = ttx * tpy - tty * tpx;
          const len = hypot(cnx, cny, cnz);
          if (len > 1e-10) {
            lnx = cnx / len;
            lny = cny / len;
            lnz = cnz / len;
          }
        }
        const [wx, wy, wz] = mapAxis(lx, ly, lz, axis);
        const [wnx, wny, wnz] = mapAxis(lnx, lny, lnz, axis);
        const [wtx, wty, wtz] = isCap ? mapAxis(1, 0, 0, axis) : mapAxis(-st, ct, 0, axis);
        const u = isCap ? 0.5 + lx * capUvScale : (i / segments) * uRepeat;
        const v = isCap ? 0.5 - ly * capUvScale : arcV[j] * vScale;
        const kMod = p.knurl ? 0.86 + 0.14 * knurlWave(theta, p.knurl) : 1;
        const ao = (p.ao ?? 1) * kMod;
        const base = p.rgba ?? [1, 1, 1, 1];
        ids[i] = builder.vertex(cx + wx, cy + wy, cz + wz, wnx, wny, wnz, u, v, wtx, wty, wtz, 1, [
          base[0] * ao,
          base[1] * ao,
          base[2] * ao,
          base[3],
        ]);
      }
      return ids;
    };

    const row0 = emitRing(s, n0RZ, false);
    const row1 = emitRing(s + 1, n1RZ, true);
    const pole0 = p0.r <= 1e-7;
    const pole1 = p1.r <= 1e-7;
    for (let i = 0; i < segments; ++i) {
      if (!pole1) builder.tri(row0[i], row1[i + 1], row1[i]);
      if (!pole0) builder.tri(row0[i], row0[i + 1], row1[i + 1]);
    }
  }
}

// High-resolution convex spherical optical dome facing +Z or -Z.
function addSphericalDome(builder, opts) {
  const {
    cx = 0,
    cy = 0,
    cz = 0,
    axis = 'z',
    radius,
    height,
    rings = 14,
    segments = 64,
    colorFn = () => [1, 1, 1, 1],
  } = opts;
  const rs = (radius * radius + height * height) / (2 * height);
  const zCenter = height - rs;
  const phiMax = asin(clamp(radius / rs, 0, 1));
  const profile = [];
  for (let k = 0; k <= rings; ++k) {
    const t = 1 - k / rings; // Rim (1) -> Apex (0) so outward normal points +Z.
    const phi = phiMax * t;
    const r = k === rings ? 0 : rs * sin(phi);
    const z = zCenter + rs * cos(phi);
    profile.push({ r, z, rgba: colorFn(t) });
  }
  addLathe(builder, profile, { cx, cy, cz, axis, segments, uRepeat: 1, vScale: 1 });
}

// Right-handed solid torus around any cardinal axis.
function addTorus(builder, opts) {
  const {
    cx = 0,
    cy = 0,
    cz = 0,
    axis = 'z',
    majorR,
    minorR,
    majorSegs = 40,
    minorSegs = 16,
    rgba = [1, 1, 1, 1],
  } = opts;
  const grid = [];
  for (let i = 0; i <= majorSegs; ++i) {
    const u = (i / majorSegs) * TAU;
    const cu = cos(u);
    const su = sin(u);
    const ring = new Int32Array(minorSegs + 1);
    for (let j = 0; j <= minorSegs; ++j) {
      const v = (j / minorSegs) * TAU;
      const cv = cos(v);
      const sv = sin(v);
      const rad = majorR + minorR * cv;
      const [wx, wy, wz] = mapAxis(rad * cu, rad * su, minorR * sv, axis);
      const [wnx, wny, wnz] = mapAxis(cv * cu, cv * su, sv, axis);
      const [wtx, wty, wtz] = mapAxis(-su, cu, 0, axis);
      ring[j] = builder.vertex(
        cx + wx,
        cy + wy,
        cz + wz,
        wnx,
        wny,
        wnz,
        (i / majorSegs) * 4,
        j / minorSegs,
        wtx,
        wty,
        wtz,
        1,
        rgba,
      );
    }
    grid.push(ring);
  }
  for (let i = 0; i < majorSegs; ++i) {
    for (let j = 0; j < minorSegs; ++j) {
      builder.quad(grid[i][j], grid[i + 1][j], grid[i + 1][j + 1], grid[i][j + 1]);
    }
  }
}

// Generate closed CCW-from-+Y stadium (rounded-end rectangle) points in XZ around (cx, cz).
function stadiumLoop(cx, cz, halfFlat, r, arcSegs = 16, flatSegs = 8) {
  const pts = [];
  const push = (x, z) => pts.push({ x: cx + x, z: cz + z });
  // Front straight (+Z): -halfFlat -> +halfFlat.
  for (let i = 0; i < flatSegs; ++i) {
    const t = i / flatSegs;
    push(-halfFlat + 2 * halfFlat * t, r);
  }
  // Right semicircle (+X): +pi/2 -> -pi/2.
  for (let i = 0; i < arcSegs; ++i) {
    const phi = Math.PI * 0.5 - (Math.PI * i) / arcSegs;
    push(halfFlat + r * cos(phi), r * sin(phi));
  }
  // Back straight (-Z): +halfFlat -> -halfFlat.
  for (let i = 0; i < flatSegs; ++i) {
    const t = i / flatSegs;
    push(halfFlat - 2 * halfFlat * t, -r);
  }
  // Left semicircle (-X): -pi/2 -> -3pi/2.
  for (let i = 0; i < arcSegs; ++i) {
    const phi = -Math.PI * 0.5 - (Math.PI * i) / arcSegs;
    push(-halfFlat + r * cos(phi), r * sin(phi));
  }
  return pts;
}

// Lofted closed-loop stack along +Y with sharp/smooth vertical bevels and optional caps.
// Each ring: { y, pts: [{x, z}], hard?, ao?, rgba? } ordered CCW viewed from +Y.
function addLoftedY(builder, rings, opts = {}) {
  const {
    capBottom = false,
    capTop = false,
    uvScale = 2.5,
    centerX = 0,
    centerZ = 0,
    smoothSides = true,
  } = opts;
  const count = rings[0].pts.length;
  const ringPerim = new Float64Array(count + 1);
  for (let i = 0; i < count; ++i) {
    const a = rings[0].pts[i];
    const b = rings[0].pts[(i + 1) % count];
    ringPerim[i + 1] = ringPerim[i] + hypot(b.x - a.x, b.z - a.z);
  }
  const vCoord = new Float64Array(rings.length);
  for (let j = 1; j < rings.length; ++j) {
    const a = rings[j - 1].pts[0];
    const b = rings[j].pts[0];
    vCoord[j] = vCoord[j - 1] + hypot(b.x - a.x, rings[j].y - rings[j - 1].y, b.z - a.z);
  }

  for (let s = 0; s < rings.length - 1; ++s) {
    const r0 = rings[s];
    const r1 = rings[s + 1];
    if (smoothSides) {
      const row0 = new Int32Array(count + 1);
      const row1 = new Int32Array(count + 1);
      const emitVert = (ring, rowIdx, i, otherRing, isTop) => {
        const idx = i % count;
        const p = ring.pts[idx];
        const prev = ring.pts[(idx + count - 1) % count];
        const next = ring.pts[(idx + 1) % count];
        const other = otherRing.pts[idx];
        const tlx = next.x - prev.x;
        const tlz = next.z - prev.z;
        const tpx = isTop ? p.x - other.x : other.x - p.x;
        const tpy = isTop ? ring.y - otherRing.y : otherRing.y - ring.y;
        const tpz = isTop ? p.z - other.z : other.z - p.z;
        // Outward normal = T_loop x T_prof.
        const nx = -tlz * tpy;
        const ny = tlz * tpx - tlx * tpz;
        const nz = tlx * tpy;
        const ao = ring.ao ?? 1;
        const col = ring.rgba ?? [1, 1, 1, 1];
        return builder.vertex(
          p.x,
          ring.y,
          p.z,
          nx,
          ny,
          nz,
          ringPerim[i] * uvScale,
          vCoord[rowIdx] * uvScale,
          tlx,
          0,
          tlz,
          1,
          [col[0] * ao, col[1] * ao, col[2] * ao, col[3]],
        );
      };
      for (let i = 0; i <= count; ++i) {
        row0[i] = emitVert(r0, s, i, r1, false);
        row1[i] = emitVert(r1, s + 1, i, r0, true);
      }
      for (let i = 0; i < count; ++i) {
        builder.quad(row0[i], row0[i + 1], row1[i + 1], row1[i]);
      }
    } else {
      // Faceted hard-edged loft (ideal for crisp architectural prism bevels and chamfered boxes).
      for (let i = 0; i < count; ++i) {
        const j = (i + 1) % count;
        const p00 = r0.pts[i];
        const p01 = r0.pts[j];
        const p11 = r1.pts[j];
        const p10 = r1.pts[i];
        const tlx = p01.x - p00.x;
        const tlz = p01.z - p00.z;
        const tpx = p10.x - p00.x;
        const tpy = r1.y - r0.y;
        const tpz = p10.z - p00.z;
        const nx = -tlz * tpy;
        const ny = tlz * tpx - tlx * tpz;
        const nz = tlx * tpy;
        const ao0 = r0.ao ?? 1;
        const ao1 = r1.ao ?? 1;
        const c0 = r0.rgba ?? [1, 1, 1, 1];
        const c1 = r1.rgba ?? [1, 1, 1, 1];
        const v00 = builder.vertex(
          p00.x,
          r0.y,
          p00.z,
          nx,
          ny,
          nz,
          ringPerim[i] * uvScale,
          vCoord[s] * uvScale,
          tlx,
          0,
          tlz,
          1,
          [c0[0] * ao0, c0[1] * ao0, c0[2] * ao0, c0[3]],
        );
        const v01 = builder.vertex(
          p01.x,
          r0.y,
          p01.z,
          nx,
          ny,
          nz,
          ringPerim[i + 1] * uvScale,
          vCoord[s] * uvScale,
          tlx,
          0,
          tlz,
          1,
          [c0[0] * ao0, c0[1] * ao0, c0[2] * ao0, c0[3]],
        );
        const v11 = builder.vertex(
          p11.x,
          r1.y,
          p11.z,
          nx,
          ny,
          nz,
          ringPerim[i + 1] * uvScale,
          vCoord[s + 1] * uvScale,
          tlx,
          0,
          tlz,
          1,
          [c1[0] * ao1, c1[1] * ao1, c1[2] * ao1, c1[3]],
        );
        const v10 = builder.vertex(
          p10.x,
          r1.y,
          p10.z,
          nx,
          ny,
          nz,
          ringPerim[i] * uvScale,
          vCoord[s + 1] * uvScale,
          tlx,
          0,
          tlz,
          1,
          [c1[0] * ao1, c1[1] * ao1, c1[2] * ao1, c1[3]],
        );
        builder.quad(v00, v01, v11, v10);
      }
    }
  }

  const addCap = (ring, up) => {
    const ny = up ? 1 : -1;
    const ao = ring.ao ?? 1;
    const col = ring.rgba ?? [1, 1, 1, 1];
    const rgba = [col[0] * ao, col[1] * ao, col[2] * ao, col[3]];
    const cId = builder.vertex(
      centerX,
      ring.y,
      centerZ,
      0,
      ny,
      0,
      0.5 + centerX * uvScale,
      0.5 + centerZ * uvScale,
      1,
      0,
      0,
      1,
      rgba,
    );
    const rim = ring.pts.map((p) =>
      builder.vertex(
        p.x,
        ring.y,
        p.z,
        0,
        ny,
        0,
        0.5 + p.x * uvScale,
        0.5 + p.z * uvScale,
        1,
        0,
        0,
        1,
        rgba,
      ),
    );
    for (let i = 0; i < count; ++i) {
      const next = (i + 1) % count;
      if (up) builder.tri(cId, rim[i], rim[next]);
      else builder.tri(cId, rim[next], rim[i]);
    }
  };
  if (capBottom) addCap(rings[0], false);
  if (capTop) addCap(rings[rings.length - 1], true);
}

// Helper for chamfered 8-point octagon rectangle in XZ (CCW viewed from +Y).
function chamferRectXZ(cx, cz, hx, hz, c) {
  const b = min(c, hx * 0.45, hz * 0.45);
  return [
    { x: cx - hx + b, z: cz + hz },
    { x: cx + hx - b, z: cz + hz },
    { x: cx + hx, z: cz + hz - b },
    { x: cx + hx, z: cz - hz + b },
    { x: cx + hx - b, z: cz - hz },
    { x: cx - hx + b, z: cz - hz },
    { x: cx - hx, z: cz - hz + b },
    { x: cx - hx, z: cz + hz - b },
  ];
}

// Precision chamfered solid box centered at (cx, cy, cz) with dimensions (sx, sy, sz).
function addBevelBox(builder, cx, cy, cz, sx, sy, sz, bevel, opts = {}) {
  const { ao = 1, rgba = [1, 1, 1, 1], uvScale = 3 } = opts;
  const hx = sx * 0.5;
  const hy = sy * 0.5;
  const hz = sz * 0.5;
  const b = min(bevel, hx * 0.4, hy * 0.4, hz * 0.4);
  const rings = [
    { y: cy - hy, pts: chamferRectXZ(cx, cz, hx - b, hz - b, b * 0.5), ao: ao * 0.9, rgba },
    { y: cy - hy + b, pts: chamferRectXZ(cx, cz, hx, hz, b), ao: ao * 0.96, rgba },
    { y: cy + hy - b, pts: chamferRectXZ(cx, cz, hx, hz, b), ao, rgba },
    { y: cy + hy, pts: chamferRectXZ(cx, cz, hx - b, hz - b, b * 0.5), ao, rgba },
  ];
  addLoftedY(builder, rings, {
    capBottom: true,
    capTop: true,
    uvScale,
    centerX: cx,
    centerZ: cz,
    smoothSides: false,
  });
}

// Solid oriented box centered at (cx, cy, cz), optional rotations (rx, ry, rz) in radians.
function addBox(builder, cx, cy, cz, sx, sy, sz, opts = {}) {
  const { rx = 0, ry = 0, rz = 0, rgba = [1, 1, 1, 1], uvScale = 2 } = opts;
  const hx = sx * 0.5;
  const hy = sy * 0.5;
  const hz = sz * 0.5;
  const cxR = cos(rx);
  const sxR = sin(rx);
  const cyR = cos(ry);
  const syR = sin(ry);
  const czR = cos(rz);
  const szR = sin(rz);

  const xform = (x, y, z) => {
    // Rz * Ry * Rx (pure proper rotation, det = +1).
    const y1 = y * cxR - z * sxR;
    const z1 = y * sxR + z * cxR;
    const x2 = x * cyR + z1 * syR;
    const z2 = -x * syR + z1 * cyR;
    return [x2 * czR - y1 * szR, x2 * szR + y1 * czR, z2];
  };

  const faces = [
    {
      n: [0, 0, 1],
      t: [1, 0, 0],
      pts: [
        [-hx, -hy, hz],
        [hx, -hy, hz],
        [hx, hy, hz],
        [-hx, hy, hz],
      ],
      u: sx,
      v: sy,
    },
    {
      n: [0, 0, -1],
      t: [-1, 0, 0],
      pts: [
        [hx, -hy, -hz],
        [-hx, -hy, -hz],
        [-hx, hy, -hz],
        [hx, hy, -hz],
      ],
      u: sx,
      v: sy,
    },
    {
      n: [1, 0, 0],
      t: [0, 0, -1],
      pts: [
        [hx, -hy, hz],
        [hx, -hy, -hz],
        [hx, hy, -hz],
        [hx, hy, hz],
      ],
      u: sz,
      v: sy,
    },
    {
      n: [-1, 0, 0],
      t: [0, 0, 1],
      pts: [
        [-hx, -hy, -hz],
        [-hx, -hy, hz],
        [-hx, hy, hz],
        [-hx, hy, -hz],
      ],
      u: sz,
      v: sy,
    },
    {
      n: [0, 1, 0],
      t: [1, 0, 0],
      pts: [
        [-hx, hy, hz],
        [hx, hy, hz],
        [hx, hy, -hz],
        [-hx, hy, -hz],
      ],
      u: sx,
      v: sz,
    },
    {
      n: [0, -1, 0],
      t: [1, 0, 0],
      pts: [
        [-hx, -hy, -hz],
        [hx, -hy, -hz],
        [hx, -hy, hz],
        [-hx, -hy, hz],
      ],
      u: sx,
      v: sz,
    },
  ];
  const uvs = [
    [0, 0],
    [1, 0],
    [1, 1],
    [0, 1],
  ];
  for (const f of faces) {
    const [nx, ny, nz] = xform(...f.n);
    const [tx, ty, tz] = xform(...f.t);
    const ids = f.pts.map((p, k) => {
      const [px, py, pz] = xform(...p);
      return builder.vertex(
        cx + px,
        cy + py,
        cz + pz,
        nx,
        ny,
        nz,
        uvs[k][0] * f.u * uvScale,
        uvs[k][1] * f.v * uvScale,
        tx,
        ty,
        tz,
        1,
        rgba,
      );
    });
    builder.quad(ids[0], ids[1], ids[2], ids[3]);
  }
}

// Single quad pane facing +Z or -Z (used for recessed glass windows and optical backings).
function addPane(builder, cx, cy, cz, w, h, facingZ = 1, rgba = [1, 1, 1, 1]) {
  const hx = w * 0.5;
  const hy = h * 0.5;
  const pts =
    facingZ >= 0
      ? [
          [cx - hx, cy - hy, cz, 0, 0],
          [cx + hx, cy - hy, cz, 1, 0],
          [cx + hx, cy + hy, cz, 1, 1],
          [cx - hx, cy + hy, cz, 0, 1],
        ]
      : [
          [cx + hx, cy - hy, cz, 0, 0],
          [cx - hx, cy - hy, cz, 1, 0],
          [cx - hx, cy + hy, cz, 1, 1],
          [cx + hx, cy + hy, cz, 0, 1],
        ];
  const tx = facingZ >= 0 ? 1 : -1;
  const ids = pts.map(([x, y, z, u, v]) =>
    builder.vertex(x, y, z, 0, 0, facingZ >= 0 ? 1 : -1, u, v, tx, 0, 0, 1, rgba),
  );
  builder.quad(ids[0], ids[1], ids[2], ids[3]);
}

// Bevelled rectangular aperture frame (viewfinder bezel, rangefinder bezel, rear screen frame).
function addBevelFrame(builder, opts) {
  const {
    cx,
    cy,
    zBase,
    outerW,
    outerH,
    innerW,
    innerH,
    depth,
    bevel,
    facingZ = 1,
    rgba = [1, 1, 1, 1],
  } = opts;
  const b = min(bevel, (outerW - innerW) * 0.22, (outerH - innerH) * 0.22, depth * 0.45);
  // 6 profile stations from outer-back around front bevel to inner-back (all outward normals).
  const stations = [
    { hw: outerW * 0.5, hh: outerH * 0.5, z: 0, ao: 0.88 },
    { hw: outerW * 0.5, hh: outerH * 0.5, z: depth - b, ao: 0.96 },
    { hw: outerW * 0.5 - b, hh: outerH * 0.5 - b, z: depth, ao: 1 },
    { hw: innerW * 0.5 + b, hh: innerH * 0.5 + b, z: depth, ao: 1 },
    { hw: innerW * 0.5, hh: innerH * 0.5, z: depth - b, ao: 0.85 },
    { hw: innerW * 0.5, hh: innerH * 0.5, z: 0, ao: 0.7 },
  ];
  const corners = (hw, hh) => [
    [-hw, -hh],
    [hw, -hh],
    [hw, hh],
    [-hw, hh],
  ];
  const mapPt = (lx, ly, lz) =>
    facingZ >= 0 ? [cx + lx, cy + ly, zBase + lz] : [cx - lx, cy + ly, zBase - lz];
  const mapDir = (dx, dy, dz) => (facingZ >= 0 ? [dx, dy, dz] : [-dx, dy, -dz]);

  for (let s = 0; s < stations.length - 1; ++s) {
    const a = stations[s];
    const bSt = stations[s + 1];
    const c0 = corners(a.hw, a.hh);
    const c1 = corners(bSt.hw, bSt.hh);
    for (let i = 0; i < 4; ++i) {
      const j = (i + 1) % 4;
      const p00 = [c0[i][0], c0[i][1], a.z];
      const p01 = [c0[j][0], c0[j][1], a.z];
      const p11 = [c1[j][0], c1[j][1], bSt.z];
      const p10 = [c1[i][0], c1[i][1], bSt.z];
      const tlx = p01[0] - p00[0];
      const tly = p01[1] - p00[1];
      const tpx = p10[0] - p00[0];
      const tpy = p10[1] - p00[1];
      const tpz = p10[2] - p00[2];
      // Outward normal = T_loop x T_prof.
      const lnx = tly * tpz;
      const lny = -tlx * tpz;
      const lnz = tlx * tpy - tly * tpx;
      const [nx, ny, nz] = mapDir(lnx, lny, lnz);
      const [tx, ty, tz] = mapDir(tlx, tly, 0);
      const emit = (pt, u, v, ao) => {
        const [wx, wy, wz] = mapPt(pt[0], pt[1], pt[2]);
        return builder.vertex(wx, wy, wz, nx, ny, nz, u, v, tx, ty, tz, 1, [
          rgba[0] * ao,
          rgba[1] * ao,
          rgba[2] * ao,
          rgba[3],
        ]);
      };
      const v00 = emit(p00, 0, s * 0.2, a.ao);
      const v01 = emit(p01, 1, s * 0.2, a.ao);
      const v11 = emit(p11, 1, (s + 1) * 0.2, bSt.ao);
      const v10 = emit(p10, 0, (s + 1) * 0.2, bSt.ao);
      builder.quad(v00, v01, v11, v10);
    }
  }
}

// 7-blade mechanical iris diaphragm inside the lens barrel.
function addIrisBlades(builder, cx, cy, cz, rInner, rOuter, blades = 7) {
  for (let i = 0; i < blades; ++i) {
    const a0 = (i / blades) * TAU;
    const a1 = ((i + 1.18) / blades) * TAU;
    const z = cz + i * 0.0012;
    const shade = i % 2 === 0 ? 0.85 : 0.72;
    const rgba = [shade, shade * 1.02, shade * 1.06, 1];
    const p = [
      [cx + rInner * cos(a0), cy + rInner * sin(a0), z],
      [cx + rOuter * cos(a0 - 0.14), cy + rOuter * sin(a0 - 0.14), z],
      [cx + rOuter * cos(a1), cy + rOuter * sin(a1), z],
      [cx + rInner * cos(a1), cy + rInner * sin(a1), z],
    ];
    // Outward normal faces +Z; verify (p1 - p0) x (p2 - p0) -> +Z.
    const ids = p.map(([x, y, pz], k) =>
      builder.vertex(x, y, pz, 0, 0, 1, k & 1, k >> 1, 1, 0, 0, 1, rgba),
    );
    builder.quad(ids[0], ids[1], ids[2], ids[3]);
  }
}

// Assemble the complete machined retro SLR / rangefinder camera scene.
export function buildCameraScene() {
  const nodes = [
    { name: 'CameraRoot', parent: -1, matrix: IDENTITY },
    { name: 'BodyChassis', parent: 0, matrix: IDENTITY },
    { name: 'LensAssembly', parent: 0, matrix: translate(0, -0.045, 0) },
    { name: 'TopControls', parent: 0, matrix: IDENTITY },
    { name: 'ViewfinderAndRear', parent: 0, matrix: IDENTITY },
    { name: 'FrontLensGlass', parent: 2, matrix: IDENTITY },
    { name: 'ViewfinderGlass', parent: 4, matrix: IDENTITY },
    { name: 'RearOpticGlass', parent: 4, matrix: IDENTITY },
  ];

  const builders = new Map();
  const group = (node, material) => {
    const key = `${node}:${material}`;
    let b = builders.get(key);
    if (!b) {
      b = new MeshBuilder(node, material);
      builders.set(key, b);
    }
    return b;
  };
  // Transparent glass panes stay separate draws so DrawQueue sorts each window back-to-front.
  const separateDraws = [];
  const isolated = (node, material) => {
    const b = new MeshBuilder(node, material);
    separateDraws.push(b);
    return b;
  };

  // Shared body stadium coordinates (1 unit = 10 cm, front faces +Z, Y up).
  const zBody = -0.15;
  const halfFlat = 0.505;
  const endR = 0.185;
  const zFront = zBody + endR; // +0.035
  const zBack = zBody - endR; // -0.335

  // -------------------------------------------------------------------------
  // 1. BODY CHASSIS: baseplate, seam grooves, charcoal leatherette, top deck, prism, hot shoe, lugs
  // -------------------------------------------------------------------------
  const bodySilver = group(1, MAT.SILVER);
  const bodyLeather = group(1, MAT.LEATHER);
  const bodyGunmetal = group(1, MAT.GUNMETAL);
  const bodyBaffle = group(1, MAT.BAFFLE);
  const bodyOrange = group(1, MAT.ORANGE);
  const bodyBrass = group(1, MAT.BRASS);

  // Satin silver bevelled bottom baseplate (y = -0.365 .. -0.274).
  addLoftedY(
    bodySilver,
    [
      { y: -0.365, pts: stadiumLoop(0, zBody, halfFlat - 0.008, endR - 0.018), ao: 0.88 },
      { y: -0.351, pts: stadiumLoop(0, zBody, halfFlat, endR - 0.004), ao: 0.96 },
      { y: -0.344, pts: stadiumLoop(0, zBody, halfFlat, endR), ao: 1 },
      { y: -0.278, pts: stadiumLoop(0, zBody, halfFlat, endR), ao: 0.98 },
      { y: -0.274, pts: stadiumLoop(0, zBody, halfFlat, endR - 0.005), ao: 0.82 },
    ],
    { capBottom: true, capTop: true, uvScale: 2.2, centerX: 0, centerZ: zBody },
  );

  // Dark recessed shadow seams between silver plates and leatherette wrap.
  addLoftedY(
    bodyBaffle,
    [
      { y: -0.278, pts: stadiumLoop(0, zBody, halfFlat, endR - 0.004, 14, 6) },
      { y: -0.266, pts: stadiumLoop(0, zBody, halfFlat, endR - 0.004, 14, 6) },
    ],
    { uvScale: 2 },
  );
  addLoftedY(
    bodyBaffle,
    [
      { y: 0.172, pts: stadiumLoop(0, zBody, halfFlat, endR - 0.004, 14, 6) },
      { y: 0.184, pts: stadiumLoop(0, zBody, halfFlat, endR - 0.004, 14, 6) },
    ],
    { uvScale: 2 },
  );

  // Charcoal pebble-grain leatherette main wrap (y = -0.270 .. +0.176).
  addLoftedY(
    bodyLeather,
    [
      { y: -0.27, pts: stadiumLoop(0, zBody, halfFlat, endR - 0.002), ao: 0.78 },
      { y: -0.262, pts: stadiumLoop(0, zBody, halfFlat, endR + 0.005), ao: 0.94 },
      { y: -0.045, pts: stadiumLoop(0, zBody, halfFlat, endR + 0.005), ao: 1 },
      { y: 0.168, pts: stadiumLoop(0, zBody, halfFlat, endR + 0.005), ao: 0.96 },
      { y: 0.176, pts: stadiumLoop(0, zBody, halfFlat, endR - 0.002), ao: 0.8 },
    ],
    { capBottom: true, capTop: true, uvScale: 3.4, centerX: 0, centerZ: zBody },
  );

  // Ergonomic sculpted front grip contour on operator's right (-X side, facing +Z).
  const gripLoop = (rx, rz) => {
    const pts = [];
    const segs = 16;
    for (let i = 0; i < segs; ++i) {
      // Half-ellipse bulging toward +Z, flat-seated into the front body at z = zFront - 0.008.
      const a = Math.PI - (Math.PI * i) / (segs - 1);
      pts.push({ x: -0.5 + rx * cos(a), z: zFront - 0.006 + rz * sin(a) });
    }
    return pts;
  };
  addLoftedY(
    bodyLeather,
    [
      { y: -0.248, pts: gripLoop(0.088, 0.022), ao: 0.82 },
      { y: -0.222, pts: gripLoop(0.105, 0.048), ao: 0.94 },
      { y: -0.06, pts: gripLoop(0.112, 0.058), ao: 1 },
      { y: 0.125, pts: gripLoop(0.104, 0.048), ao: 0.96 },
      { y: 0.152, pts: gripLoop(0.085, 0.022), ao: 0.84 },
    ],
    { capBottom: true, capTop: true, uvScale: 3.6, centerX: -0.5, centerZ: zFront + 0.002 },
  );
  // Subtle machined satin silver inlay bar bordering the grip contour.
  addBevelBox(bodySilver, -0.398, -0.048, zFront + 0.009, 0.014, 0.34, 0.012, 0.003);

  // Satin silver bevelled top housing (y = +0.180 .. +0.365).
  addLoftedY(
    bodySilver,
    [
      { y: 0.18, pts: stadiumLoop(0, zBody, halfFlat, endR - 0.003), ao: 0.85 },
      { y: 0.187, pts: stadiumLoop(0, zBody, halfFlat, endR + 0.002), ao: 0.97 },
      { y: 0.322, pts: stadiumLoop(0, zBody, halfFlat, endR + 0.002), ao: 1 },
      { y: 0.333, pts: stadiumLoop(0, zBody, halfFlat - 0.002, endR - 0.004), ao: 1 },
      { y: 0.361, pts: stadiumLoop(0, zBody, halfFlat - 0.012, endR - 0.029), ao: 1 },
      { y: 0.365, pts: stadiumLoop(0, zBody, halfFlat - 0.016, endR - 0.034), ao: 1 },
    ],
    { capBottom: true, capTop: true, uvScale: 2.2, centerX: 0, centerZ: zBody },
  );

  // Sculpted central bevelled SLR prism housing over the optical axis.
  const prismRing = (hx, zF, zB, ch) => {
    const b = min(ch, hx * 0.35);
    return [
      { x: -hx + b, z: zF },
      { x: hx - b, z: zF },
      { x: hx, z: zF - b },
      { x: hx, z: zB + b },
      { x: hx - b, z: zB },
      { x: -hx + b, z: zB },
      { x: -hx, z: zB + b },
      { x: -hx, z: zF - b },
    ];
  };
  addLoftedY(
    bodySilver,
    [
      { y: 0.356, pts: prismRing(0.205, 0.004, -0.302, 0.022), ao: 0.9 },
      { y: 0.37, pts: prismRing(0.202, 0.002, -0.301, 0.022), ao: 0.98 },
      { y: 0.408, pts: prismRing(0.184, -0.006, -0.298, 0.02), ao: 1 },
      { y: 0.456, pts: prismRing(0.136, -0.036, -0.288, 0.018), ao: 1 },
      { y: 0.472, pts: prismRing(0.118, -0.052, -0.278, 0.016), ao: 1 },
    ],
    {
      capBottom: false,
      capTop: true,
      uvScale: 2.4,
      centerX: 0,
      centerZ: -0.165,
      smoothSides: false,
    },
  );
  // Subtle recessed dark nameplate trim & micro warm-orange accent bar on front prism brow.
  addBox(bodyGunmetal, 0, 0.422, -0.012, 0.16, 0.024, 0.014, { rx: -0.56 });
  addBox(bodyOrange, 0, 0.4265, -0.0048, 0.056, 0.007, 0.006, { rx: -0.56 });

  // Precision accessory hot shoe mounted on prism plateau (y = 0.472 .. 0.502).
  addBevelBox(bodyGunmetal, 0, 0.477, -0.165, 0.168, 0.012, 0.162, 0.003);
  addBevelBox(bodySilver, -0.072, 0.489, -0.165, 0.024, 0.022, 0.156, 0.003);
  addBevelBox(bodySilver, 0.072, 0.489, -0.165, 0.024, 0.022, 0.156, 0.003);
  addBevelBox(bodySilver, -0.056, 0.498, -0.165, 0.036, 0.008, 0.156, 0.002);
  addBevelBox(bodySilver, 0.056, 0.498, -0.165, 0.036, 0.008, 0.156, 0.002);
  addBevelBox(bodySilver, 0, 0.489, -0.095, 0.136, 0.018, 0.018, 0.003);
  addLathe(
    bodyBrass,
    [
      { r: 0, z: 0.482 },
      { r: 0.018, z: 0.482, hard: true },
      { r: 0.018, z: 0.487, hard: true },
      { r: 0.014, z: 0.49 },
      { r: 0, z: 0.49 },
    ],
    { cx: 0, cy: 0, cz: -0.165, axis: 'y', segments: 24 },
  );

  // Machined strap eyelets on both curved flanks (x = +-0.690).
  for (const sgn of [-1, 1]) {
    const axis = sgn > 0 ? 'x' : '-x';
    addLathe(
      bodySilver,
      [
        { r: 0.044, z: 0 },
        { r: 0.044, z: 0.014, hard: true },
        { r: 0.036, z: 0.022, hard: true },
        { r: 0.022, z: 0.024 },
        { r: 0.022, z: 0.042 },
        { r: 0.014, z: 0.046 },
        { r: 0, z: 0.046 },
      ],
      { cx: sgn * 0.684, cy: 0.244, cz: zBody, axis, segments: 24 },
    );
    addTorus(bodySilver, {
      cx: sgn * 0.728,
      cy: 0.244,
      cz: zBody,
      axis: 'z',
      majorR: 0.03,
      minorR: 0.0085,
      majorSegs: 28,
      minorSegs: 12,
    });
  }

  // -------------------------------------------------------------------------
  // 2. HERO LENS ASSEMBLY (node 2, translated to y = -0.045, protruding along +Z)
  // -------------------------------------------------------------------------
  const lensSilver = group(2, MAT.SILVER);
  const lensGunmetal = group(2, MAT.GUNMETAL);
  const lensBaffle = group(2, MAT.BAFFLE);
  const lensOrange = group(2, MAT.ORANGE);
  const lensIvory = group(2, MAT.IVORY);
  const lensInnerOptic = group(2, MAT.COATED_OPTIC);

  // Machined stainless-silver bayonet mount flange (z = 0.018 .. 0.074).
  addLathe(
    lensSilver,
    [
      { r: 0.28, z: 0.018, ao: 0.82 },
      { r: 0.314, z: 0.018, hard: true, ao: 0.88 },
      { r: 0.314, z: 0.056, hard: true, ao: 1 },
      { r: 0.305, z: 0.068, hard: true, ao: 1 },
      { r: 0.292, z: 0.074, hard: true, ao: 0.95 },
      { r: 0.272, z: 0.074, ao: 0.85 },
    ],
    { segments: 72, uRepeat: 6, vScale: 4 },
  );

  // Lens release button seated beside mount on +X side.
  addLathe(
    lensGunmetal,
    [
      { r: 0.046, z: 0.032, ao: 0.8 },
      { r: 0.046, z: 0.048, hard: true },
      { r: 0.038, z: 0.052, hard: true },
      { r: 0.028, z: 0.052 },
    ],
    { cx: 0.342, cy: -0.005, segments: 24 },
  );
  addLathe(
    lensSilver,
    [
      { r: 0.029, z: 0.046 },
      { r: 0.029, z: 0.064, hard: true },
      { r: 0.024, z: 0.07 },
      { r: 0, z: 0.072 },
    ],
    { cx: 0.342, cy: -0.005, segments: 24 },
  );
  // Warm orange lens alignment index stud on mount collar.
  addLathe(
    lensOrange,
    [
      { r: 0.013, z: 0.054 },
      { r: 0.013, z: 0.072, hard: true },
      { r: 0.009, z: 0.076 },
      { r: 0, z: 0.077 },
    ],
    { cx: -0.128, cy: 0.272, segments: 18 },
  );

  // Aperture control ring with crisp 56-tooth 3D axial knurling (z = 0.072 .. 0.172).
  const apertureKnurl = { depth: 0.0055, teeth: 56, sharpness: 0.72 };
  addLathe(
    lensGunmetal,
    [
      { r: 0.276, z: 0.072, ao: 0.85 },
      { r: 0.285, z: 0.078, hard: true, ao: 0.96 },
      { r: 0.286, z: 0.088, hard: true, ao: 0.98 },
      { r: 0.287, z: 0.094, knurl: apertureKnurl, ao: 1 },
      { r: 0.287, z: 0.152, knurl: apertureKnurl, ao: 1 },
      { r: 0.286, z: 0.158, hard: true, ao: 0.98 },
      { r: 0.283, z: 0.17, hard: true, ao: 0.95 },
      { r: 0.272, z: 0.173, ao: 0.82 },
    ],
    { segments: 224, uRepeat: 6, vScale: 5 },
  );

  // Satin silver machined index collar between aperture & DOF scale (z = 0.172 .. 0.194).
  addLathe(
    lensSilver,
    [
      { r: 0.274, z: 0.172, ao: 0.85 },
      { r: 0.283, z: 0.176, hard: true, ao: 1 },
      { r: 0.283, z: 0.19, hard: true, ao: 1 },
      { r: 0.274, z: 0.194, ao: 0.85 },
    ],
    { segments: 72, uRepeat: 6, vScale: 4 },
  );

  // Depth-of-field barrel (z = 0.193 .. 0.258) + signature warm orange anodized accent ring.
  addLathe(
    lensGunmetal,
    [
      { r: 0.276, z: 0.193, ao: 0.86 },
      { r: 0.278, z: 0.2, hard: true, ao: 0.98 },
      { r: 0.278, z: 0.256, hard: true, ao: 1 },
      { r: 0.272, z: 0.26, ao: 0.85 },
    ],
    { segments: 72, uRepeat: 6, vScale: 4 },
  );
  addLathe(
    lensOrange,
    [
      { r: 0.276, z: 0.2, ao: 0.88 },
      { r: 0.284, z: 0.203, hard: true, ao: 1 },
      { r: 0.284, z: 0.213, hard: true, ao: 1 },
      { r: 0.276, z: 0.216, ao: 0.88 },
    ],
    { segments: 72, uRepeat: 6, vScale: 4 },
  );

  // Main knurled focus ring (z = 0.258 .. 0.442) with 72-tooth precision flutes & silver edge trim.
  addLathe(
    lensSilver,
    [
      { r: 0.274, z: 0.258, ao: 0.86 },
      { r: 0.29, z: 0.263, hard: true, ao: 1 },
      { r: 0.29, z: 0.272, hard: true, ao: 1 },
      { r: 0.282, z: 0.276, ao: 0.9 },
    ],
    { segments: 72, uRepeat: 6, vScale: 4 },
  );
  const focusKnurl = { depth: 0.0068, teeth: 72, sharpness: 0.68 };
  addLathe(
    lensGunmetal,
    [
      { r: 0.284, z: 0.272, ao: 0.88 },
      { r: 0.294, z: 0.278, hard: true, ao: 0.98 },
      { r: 0.296, z: 0.286, knurl: focusKnurl, ao: 1 },
      { r: 0.296, z: 0.416, knurl: focusKnurl, ao: 1 },
      { r: 0.294, z: 0.424, hard: true, ao: 0.98 },
      { r: 0.284, z: 0.43, ao: 0.88 },
    ],
    { segments: 288, uRepeat: 8, vScale: 5 },
  );
  addLathe(
    lensSilver,
    [
      { r: 0.28, z: 0.428, ao: 0.88 },
      { r: 0.292, z: 0.432, hard: true, ao: 1 },
      { r: 0.292, z: 0.441, hard: true, ao: 1 },
      { r: 0.282, z: 0.445, ao: 0.9 },
    ],
    { segments: 72, uRepeat: 6, vScale: 4 },
  );
  // Tactile rangefinder focus tab on underside of focus ring.
  addBevelBox(lensGunmetal, 0, -0.308, 0.352, 0.088, 0.036, 0.044, 0.008);

  // Front barrel hood collar, satin silver beauty ring, and deep stepped matte optical baffle.
  addLathe(
    lensGunmetal,
    [
      { r: 0.284, z: 0.443, ao: 0.9 },
      { r: 0.289, z: 0.449, hard: true, ao: 1 },
      { r: 0.284, z: 0.532, hard: true, ao: 1 },
      { r: 0.272, z: 0.536, ao: 0.9 },
    ],
    { segments: 72, uRepeat: 6, vScale: 4 },
  );
  addLathe(
    lensSilver,
    [
      { r: 0.274, z: 0.531, ao: 0.92 },
      { r: 0.284, z: 0.535, hard: true, ao: 1 },
      { r: 0.281, z: 0.558, hard: true, ao: 1 },
      { r: 0.271, z: 0.564, hard: true, ao: 1 },
      { r: 0.262, z: 0.562, hard: true, ao: 0.94 },
      { r: 0.254, z: 0.548, ao: 0.8 },
    ],
    { segments: 72, uRepeat: 6, vScale: 4 },
  );
  // Deep stepped anti-reflection inner baffle descending from front lip to inner optics.
  addLathe(
    lensBaffle,
    [
      { r: 0.258, z: 0.554, ao: 0.85 },
      { r: 0.252, z: 0.534, hard: true, ao: 0.78 },
      { r: 0.244, z: 0.53, hard: true, ao: 0.72 },
      { r: 0.244, z: 0.506, hard: true, ao: 0.68 },
      { r: 0.234, z: 0.498, hard: true, ao: 0.65 },
      { r: 0.234, z: 0.44, hard: true, ao: 0.6 },
      { r: 0.214, z: 0.422, hard: true, ao: 0.58 },
      { r: 0.214, z: 0.37, hard: true, ao: 0.54 },
      { r: 0.174, z: 0.342, hard: true, ao: 0.5 },
      { r: 0.174, z: 0.286, hard: true, ao: 0.45 },
      { r: 0, z: 0.286, ao: 0.4 },
    ],
    { segments: 64, uRepeat: 4, vScale: 4 },
  );

  // Inner machined retaining ring + 7-blade aperture iris + coated sapphire inner meniscus optic.
  addLathe(
    lensGunmetal,
    [
      { r: 0.228, z: 0.415, ao: 0.8 },
      { r: 0.228, z: 0.432, hard: true, ao: 0.95 },
      { r: 0.204, z: 0.432, hard: true, ao: 0.9 },
      { r: 0.194, z: 0.412, ao: 0.72 },
    ],
    { segments: 56, uRepeat: 4, vScale: 4 },
  );
  addLathe(
    lensSilver,
    [
      { r: 0.218, z: 0.431 },
      { r: 0.218, z: 0.436, hard: true },
      { r: 0.208, z: 0.436, hard: true },
      { r: 0.208, z: 0.431 },
    ],
    { segments: 56 },
  );
  addIrisBlades(lensGunmetal, 0, 0, 0.296, 0.088, 0.168, 7);
  addSphericalDome(lensInnerOptic, {
    cx: 0,
    cy: 0,
    cz: 0.326,
    axis: 'z',
    radius: 0.172,
    height: 0.04,
    rings: 12,
    segments: 56,
    colorFn: (t) => [0.34 + 0.22 * t, 0.56 + 0.42 * t, 0.88 + 0.12 * t, 1],
  });

  // Outer layered curved front glass dome (separate blended draw for clean optical sorting).
  addSphericalDome(isolated(5, MAT.GLASS), {
    cx: 0,
    cy: 0,
    cz: 0.442,
    axis: 'z',
    radius: 0.232,
    height: 0.068,
    rings: 16,
    segments: 64,
    colorFn: (t) => [0.76 + 0.2 * t, 0.91 + 0.08 * t, 1, 0.22 + 0.26 * t * t],
  });

  // Small crisp 3D engraved indices along the upper arc of the lens barrel (DOF, aperture, focus).
  const addBarrelTick = (target, angleDeg, radius, zCenter, w, lenZ, heightR = 0.0045) => {
    const a = (angleDeg * Math.PI) / 180;
    const r = radius + heightR * 0.5;
    addBox(target, r * cos(a), r * sin(a), zCenter, heightR, w, lenZ, { rz: a });
  };
  // Central warm-orange index marker at 12 o'clock on DOF barrel & silver collar.
  addBarrelTick(lensOrange, 90, 0.278, 0.238, 0.011, 0.032, 0.0055);
  addBarrelTick(lensOrange, 90, 0.283, 0.183, 0.009, 0.014, 0.0045);
  // Symmetrical ivory DOF ticks around top arc.
  for (const deg of [52, 62, 72, 81, 99, 108, 118, 128]) {
    const major = abs(deg - 90) === 18 || abs(deg - 90) === 38;
    addBarrelTick(lensIvory, deg, 0.278, 0.238, major ? 0.007 : 0.0045, major ? 0.028 : 0.018);
  }
  // Engraved aperture index marks on silver collar.
  for (const deg of [45, 60, 75, 105, 120, 135]) {
    addBarrelTick(lensGunmetal, deg, 0.283, 0.183, 0.0055, 0.011, 0.0035);
  }
  // Focus distance scale index ticks on front collar.
  for (const deg of [40, 55, 70, 80, 90, 100, 110, 125, 140]) {
    const target = deg === 90 ? lensOrange : lensIvory;
    addBarrelTick(target, deg, 0.286, 0.458, deg === 90 ? 0.009 : 0.005, 0.022, 0.004);
  }

  // -------------------------------------------------------------------------
  // 3. TOP CONTROLS: shutter dial, orange shutter button, advance lever, rewind crank, mode dial
  // -------------------------------------------------------------------------
  const ctrlSilver = group(3, MAT.SILVER);
  const ctrlTurned = group(3, MAT.TURNED);
  const ctrlGunmetal = group(3, MAT.GUNMETAL);
  const ctrlBaffle = group(3, MAT.BAFFLE);
  const ctrlOrange = group(3, MAT.ORANGE);
  const ctrlIvory = group(3, MAT.IVORY);

  // Shutter speed dial (operator's right shoulder: x = -0.34, z = -0.155).
  const sdKnurl = { depth: 0.0048, teeth: 44, sharpness: 0.72 };
  addLathe(
    ctrlGunmetal,
    [
      { r: 0.088, z: 0.358, ao: 0.8 },
      { r: 0.098, z: 0.365, hard: true, ao: 0.92 },
      { r: 0.101, z: 0.374, knurl: sdKnurl, ao: 1 },
      { r: 0.101, z: 0.432, knurl: sdKnurl, ao: 1 },
      { r: 0.098, z: 0.44, hard: true, ao: 0.98 },
      { r: 0.089, z: 0.446, hard: true, ao: 0.96 },
      { r: 0.082, z: 0.446, ao: 0.9 },
    ],
    { cx: -0.34, cy: 0, cz: -0.155, axis: 'y', segments: 176, uRepeat: 5, vScale: 5 },
  );
  addLathe(
    ctrlTurned,
    [
      { r: 0.085, z: 0.443, ao: 0.92 },
      { r: 0.085, z: 0.449, hard: true, ao: 1 },
      { r: 0.08, z: 0.452, hard: true, ao: 1 },
      { r: 0, z: 0.452, ao: 1 },
    ],
    {
      cx: -0.34,
      cy: 0,
      cz: -0.155,
      axis: 'y',
      segments: 48,
      planarCapUv: true,
      capUvScale: 5.2,
    },
  );
  // Engraved radial speed ticks on shutter dial top cap + warm orange index pointer on deck.
  for (let i = 0; i < 12; ++i) {
    const a = (i / 12) * TAU;
    const isRef = i === 3; // Points toward front (+Z in XZ).
    const rMid = isRef ? 0.064 : 0.067;
    const len = isRef ? 0.024 : 0.017;
    addBox(
      isRef ? ctrlOrange : ctrlIvory,
      -0.34 + rMid * cos(a),
      0.454,
      -0.155 + rMid * sin(a),
      len,
      0.0035,
      isRef ? 0.0075 : 0.0045,
      { ry: -a },
    );
  }
  addBox(ctrlOrange, -0.34, 0.368, -0.044, 0.009, 0.005, 0.018);

  // Iconic warm orange concave soft-release shutter button with machined silver collar.
  const sbKnurl = { depth: 0.0026, teeth: 28, sharpness: 0.75 };
  addLathe(
    ctrlSilver,
    [
      { r: 0.058, z: 0.358, ao: 0.84 },
      { r: 0.058, z: 0.376, hard: true, ao: 0.96 },
      { r: 0.051, z: 0.381, hard: true, ao: 1 },
      { r: 0.051, z: 0.386, knurl: sbKnurl, ao: 1 },
      { r: 0.051, z: 0.405, knurl: sbKnurl, ao: 1 },
      { r: 0.048, z: 0.412, hard: true, ao: 0.98 },
      { r: 0.036, z: 0.414, ao: 0.85 },
    ],
    { cx: -0.535, cy: 0, cz: -0.06, axis: 'y', segments: 112, uRepeat: 4, vScale: 5 },
  );
  addLathe(
    ctrlOrange,
    [
      { r: 0.038, z: 0.408, ao: 0.88 },
      { r: 0.045, z: 0.416, hard: true, ao: 0.98 },
      { r: 0.045, z: 0.436, hard: true, ao: 1 },
      { r: 0.04, z: 0.443, hard: true, ao: 1 },
      { r: 0.022, z: 0.439, ao: 0.96 },
      { r: 0.01, z: 0.437, hard: true, ao: 0.9 },
    ],
    { cx: -0.535, cy: 0, cz: -0.06, axis: 'y', segments: 48, uRepeat: 4, vScale: 4 },
  );
  addLathe(
    ctrlBaffle,
    [
      { r: 0.011, z: 0.439 },
      { r: 0.011, z: 0.428, hard: true },
      { r: 0, z: 0.428 },
    ],
    { cx: -0.535, cy: 0, cz: -0.06, axis: 'y', segments: 20 },
  );

  // Film advance lever & coaxial winding boss (x = -0.535, z = -0.195).
  addLathe(
    ctrlTurned,
    [
      { r: 0.062, z: 0.358, ao: 0.84 },
      { r: 0.062, z: 0.376, hard: true, ao: 0.98 },
      { r: 0.056, z: 0.382, hard: true, ao: 1 },
      { r: 0.056, z: 0.418, hard: true, ao: 1 },
      { r: 0.05, z: 0.424, hard: true, ao: 1 },
      { r: 0, z: 0.424, ao: 1 },
    ],
    { cx: -0.535, cy: 0, cz: -0.195, axis: 'y', segments: 44, planarCapUv: true, capUvScale: 7 },
  );
  // Swept silver advance arm extending cleanly behind the right shoulder + black ergonomic tip.
  addBox(ctrlSilver, -0.562, 0.398, -0.275, 0.042, 0.018, 0.165, { ry: 0.24 });
  addBox(ctrlGunmetal, -0.542, 0.399, -0.358, 0.112, 0.024, 0.044, { ry: -0.22 });
  addBox(ctrlOrange, -0.588, 0.411, -0.352, 0.014, 0.004, 0.022, { ry: -0.22 });

  // Miniature frame counter window (x = -0.445, z = -0.062).
  addLathe(
    ctrlSilver,
    [
      { r: 0.026, z: 0.361 },
      { r: 0.026, z: 0.372, hard: true },
      { r: 0.021, z: 0.375, hard: true },
      { r: 0.019, z: 0.37, hard: true },
      { r: 0.019, z: 0.364 },
    ],
    { cx: -0.445, cy: 0, cz: -0.062, axis: 'y', segments: 28 },
  );
  addLathe(
    ctrlBaffle,
    [
      { r: 0.02, z: 0.366 },
      { r: 0, z: 0.366 },
    ],
    { cx: -0.445, cy: 0, cz: -0.062, axis: 'y', segments: 20 },
  );
  addBox(ctrlOrange, -0.445, 0.369, -0.062, 0.005, 0.003, 0.016, { ry: 0.5 });

  // Rewind crank assembly on opposite shoulder (+X: x = +0.47, z = -0.155).
  const rwKnurl = { depth: 0.0044, teeth: 48, sharpness: 0.72 };
  addLathe(
    ctrlSilver,
    [
      { r: 0.112, z: 0.358, ao: 0.84 },
      { r: 0.112, z: 0.374, hard: true, ao: 0.96 },
      { r: 0.104, z: 0.381, hard: true, ao: 1 },
      { r: 0.104, z: 0.388, knurl: rwKnurl, ao: 1 },
      { r: 0.104, z: 0.43, knurl: rwKnurl, ao: 1 },
      { r: 0.1, z: 0.438, hard: true, ao: 1 },
      { r: 0.09, z: 0.444, hard: true, ao: 0.98 },
      { r: 0.084, z: 0.436, hard: true, ao: 0.86 },
      { r: 0.072, z: 0.436, ao: 0.85 },
    ],
    { cx: 0.47, cy: 0, cz: -0.155, axis: 'y', segments: 192, uRepeat: 5, vScale: 5 },
  );
  addLathe(
    ctrlTurned,
    [
      { r: 0.082, z: 0.435, ao: 0.92 },
      { r: 0.082, z: 0.441, hard: true, ao: 1 },
      { r: 0, z: 0.441, ao: 1 },
    ],
    { cx: 0.47, cy: 0, cz: -0.155, axis: 'y', segments: 44, planarCapUv: true, capUvScale: 5.5 },
  );
  // Folding rewind crank arm & swivel tip knob.
  addBox(ctrlSilver, 0.49, 0.447, -0.155, 0.115, 0.014, 0.028, { ry: -0.32 });
  addLathe(
    ctrlSilver,
    [
      { r: 0.02, z: 0.446 },
      { r: 0.023, z: 0.452, hard: true },
      { r: 0.023, z: 0.474, hard: true },
      { r: 0.018, z: 0.48 },
      { r: 0, z: 0.48 },
    ],
    { cx: 0.542, cy: 0, cz: -0.138, axis: 'y', segments: 24 },
  );
  addLathe(
    ctrlOrange,
    [
      { r: 0.021, z: 0.459 },
      { r: 0.024, z: 0.459, hard: true },
      { r: 0.024, z: 0.466, hard: true },
      { r: 0.021, z: 0.466 },
    ],
    { cx: 0.542, cy: 0, cz: -0.138, axis: 'y', segments: 24 },
  );

  // Secondary exposure/ISO mode dial (+X rear deck: x = +0.295, z = -0.225).
  const modeKnurl = { depth: 0.0032, teeth: 32, sharpness: 0.72 };
  addLathe(
    ctrlGunmetal,
    [
      { r: 0.052, z: 0.358, ao: 0.84 },
      { r: 0.056, z: 0.368, knurl: modeKnurl, ao: 1 },
      { r: 0.056, z: 0.41, knurl: modeKnurl, ao: 1 },
      { r: 0.052, z: 0.416, hard: true, ao: 0.98 },
      { r: 0.044, z: 0.419, hard: true, ao: 0.96 },
    ],
    { cx: 0.295, cy: 0, cz: -0.225, axis: 'y', segments: 128, uRepeat: 4, vScale: 5 },
  );
  addLathe(
    ctrlTurned,
    [
      { r: 0.045, z: 0.417 },
      { r: 0.045, z: 0.422, hard: true },
      { r: 0, z: 0.422 },
    ],
    { cx: 0.295, cy: 0, cz: -0.225, axis: 'y', segments: 32, planarCapUv: true, capUvScale: 9 },
  );
  for (let i = 0; i < 8; ++i) {
    const a = (i / 8) * TAU;
    const isRef = i === 2;
    addBox(
      isRef ? ctrlOrange : ctrlIvory,
      0.295 + 0.033 * cos(a),
      0.424,
      -0.225 + 0.033 * sin(a),
      0.011,
      0.003,
      isRef ? 0.006 : 0.004,
      { ry: -a },
    );
  }

  // Front mechanical self-timer / preview lever (+X front leatherette: x = +0.46, y = -0.03).
  addLathe(
    ctrlSilver,
    [
      { r: 0.038, z: zFront },
      { r: 0.038, z: zFront + 0.022, hard: true },
      { r: 0.032, z: zFront + 0.028, hard: true },
      { r: 0, z: zFront + 0.028 },
    ],
    { cx: 0.46, cy: -0.035, segments: 28 },
  );
  addBevelBox(ctrlSilver, 0.46, 0.032, zFront + 0.022, 0.024, 0.135, 0.014, 0.004);
  addBevelBox(ctrlGunmetal, 0.46, 0.105, zFront + 0.027, 0.03, 0.04, 0.022, 0.005);
  addBox(ctrlOrange, 0.46, 0.105, zFront + 0.039, 0.012, 0.006, 0.004);

  // Front sub-command knurled wheel (-X under top deck shoulder: x = -0.495, y = +0.105).
  const frontWheelKnurl = { depth: 0.0035, teeth: 32, sharpness: 0.72 };
  addLathe(
    ctrlGunmetal,
    [
      { r: 0, z: 0.088, ao: 0.8 },
      { r: 0.068, z: 0.088, hard: true, ao: 0.85 },
      { r: 0.072, z: 0.094, knurl: frontWheelKnurl, ao: 1 },
      { r: 0.072, z: 0.118, knurl: frontWheelKnurl, ao: 1 },
      { r: 0.068, z: 0.124, hard: true, ao: 0.85 },
      { r: 0, z: 0.124, ao: 0.8 },
    ],
    { cx: -0.495, cy: 0, cz: zFront - 0.042, axis: 'y', segments: 128, uRepeat: 4, vScale: 4 },
  );

  // -------------------------------------------------------------------------
  // 4. VIEWFINDER, REAR CONTROLS, DISPLAY PANEL, HINGE & UNDERSIDE BASEPLATE
  // -------------------------------------------------------------------------
  const vfSilver = group(4, MAT.SILVER);
  const vfTurned = group(4, MAT.TURNED);
  const vfGunmetal = group(4, MAT.GUNMETAL);
  const vfBaffle = group(4, MAT.BAFFLE);
  const vfOrange = group(4, MAT.ORANGE);
  const vfIvory = group(4, MAT.IVORY);
  const vfInnerOptic = group(4, MAT.COATED_OPTIC);

  // Front main optical viewfinder window (+X satin silver upper deck: x = +0.395, y = +0.256).
  addBevelFrame(vfSilver, {
    cx: 0.395,
    cy: 0.256,
    zBase: zFront,
    outerW: 0.194,
    outerH: 0.11,
    innerW: 0.156,
    innerH: 0.076,
    depth: 0.02,
    bevel: 0.006,
    facingZ: 1,
  });
  addPane(vfBaffle, 0.395, 0.256, zFront + 0.005, 0.158, 0.078, 1);
  // Internal brightline frame lines visible through viewfinder glass.
  addBevelFrame(vfIvory, {
    cx: 0.395,
    cy: 0.256,
    zBase: zFront + 0.006,
    outerW: 0.122,
    outerH: 0.056,
    innerW: 0.112,
    innerH: 0.046,
    depth: 0.003,
    bevel: 0.0005,
    facingZ: 1,
  });
  addPane(
    isolated(6, MAT.GLASS),
    0.395,
    0.256,
    zFront + 0.015,
    0.156,
    0.076,
    1,
    [0.78, 0.92, 1, 0.36],
  );

  // Auxiliary rangefinder / brightline illuminator window (x = +0.236, y = +0.256).
  addBevelFrame(vfSilver, {
    cx: 0.236,
    cy: 0.256,
    zBase: zFront,
    outerW: 0.074,
    outerH: 0.08,
    innerW: 0.05,
    innerH: 0.056,
    depth: 0.018,
    bevel: 0.005,
    facingZ: 1,
  });
  addPane(vfBaffle, 0.236, 0.256, zFront + 0.005, 0.052, 0.058, 1);
  addSphericalDome(vfInnerOptic, {
    cx: 0.236,
    cy: 0.256,
    cz: zFront + 0.006,
    axis: 'z',
    radius: 0.018,
    height: 0.005,
    rings: 6,
    segments: 24,
    colorFn: (t) => [0.4 + 0.2 * t, 0.72 + 0.25 * t, 0.95, 1],
  });
  addPane(
    isolated(6, MAT.GLASS),
    0.236,
    0.256,
    zFront + 0.014,
    0.05,
    0.056,
    1,
    [0.8, 0.93, 1, 0.38],
  );

  // Tiny warm-orange self-timer / meter jewel indicator beside viewfinder.
  addLathe(
    vfSilver,
    [
      { r: 0.018, z: zFront },
      { r: 0.018, z: zFront + 0.012, hard: true },
      { r: 0.013, z: zFront + 0.014, hard: true },
      { r: 0.013, z: zFront + 0.008 },
    ],
    { cx: 0.534, cy: 0.256, segments: 20 },
  );
  addSphericalDome(vfOrange, {
    cx: 0.534,
    cy: 0.256,
    cz: zFront + 0.009,
    axis: 'z',
    radius: 0.012,
    height: 0.006,
    rings: 6,
    segments: 20,
  });

  // Rear optical viewfinder eyepiece & cushioned rubber eyecup (x = 0, y = +0.355, facing -Z).
  addLathe(
    vfSilver,
    [
      { r: 0.088, z: 0.015 },
      { r: 0.088, z: 0.036, hard: true },
      { r: 0.08, z: 0.044, hard: true },
      { r: 0.068, z: 0.044 },
    ],
    { cx: 0, cy: 0.355, cz: zBack + 0.015, axis: '-z', segments: 44 },
  );
  addTorus(vfBaffle, {
    cx: 0,
    cy: 0.355,
    cz: zBack - 0.036,
    axis: 'z',
    majorR: 0.066,
    minorR: 0.022,
    majorSegs: 40,
    minorSegs: 16,
  });
  addLathe(
    vfBaffle,
    [
      { r: 0.06, z: 0.032 },
      { r: 0.056, z: 0.01, hard: true },
      { r: 0, z: 0.01 },
    ],
    { cx: 0, cy: 0.355, cz: zBack + 0.01, axis: '-z', segments: 32 },
  );
  addSphericalDome(vfInnerOptic, {
    cx: 0,
    cy: 0.355,
    cz: zBack - 0.016,
    axis: '-z',
    radius: 0.046,
    height: 0.009,
    rings: 8,
    segments: 32,
    colorFn: (t) => [0.35 + 0.2 * t, 0.58 + 0.36 * t, 0.92, 1],
  });
  addSphericalDome(isolated(7, MAT.GLASS), {
    cx: 0,
    cy: 0.355,
    cz: zBack - 0.032,
    axis: '-z',
    radius: 0.05,
    height: 0.011,
    rings: 8,
    segments: 36,
    colorFn: (t) => [0.76 + 0.2 * t, 0.9 + 0.08 * t, 1, 0.26 + 0.22 * t * t],
  });

  // Rear sculpted ergonomic thumb rest & rear command dial (-X rear shoulder).
  addBevelBox(vfGunmetal, -0.455, 0.256, zBack - 0.016, 0.17, 0.052, 0.038, 0.008);
  for (let i = 0; i < 4; ++i) {
    addBox(vfBaffle, -0.455, 0.242 + i * 0.009, zBack - 0.035, 0.13, 0.0035, 0.004);
  }
  const rearDialKnurl = { depth: 0.003, teeth: 28, sharpness: 0.72 };
  addLathe(
    vfGunmetal,
    [
      { r: 0.044, z: 0 },
      { r: 0.048, z: 0.008, knurl: rearDialKnurl },
      { r: 0.048, z: 0.026, knurl: rearDialKnurl },
      { r: 0.044, z: 0.032, hard: true },
      { r: 0.032, z: 0.034 },
    ],
    { cx: -0.265, cy: 0.264, cz: zBack + 0.004, axis: '-z', segments: 112 },
  );
  addLathe(
    vfTurned,
    [
      { r: 0.033, z: 0.032 },
      { r: 0.033, z: 0.036, hard: true },
      { r: 0, z: 0.036 },
    ],
    {
      cx: -0.265,
      cy: 0.264,
      cz: zBack + 0.004,
      axis: '-z',
      segments: 28,
      planarCapUv: true,
      capUvScale: 12,
    },
  );

  // Rear recessed framing display / film-memo panel (x = +0.06, y = -0.048, facing -Z).
  addBevelFrame(vfGunmetal, {
    cx: 0.06,
    cy: -0.048,
    zBase: zBack - 0.002,
    outerW: 0.58,
    outerH: 0.34,
    innerW: 0.514,
    innerH: 0.274,
    depth: 0.022,
    bevel: 0.006,
    facingZ: -1,
  });
  addPane(vfBaffle, 0.06, -0.048, zBack - 0.009, 0.516, 0.276, -1);
  // Subtle satin-silver recessed inner framing line.
  addBevelFrame(vfSilver, {
    cx: 0.06,
    cy: -0.048,
    zBase: zBack - 0.01,
    outerW: 0.486,
    outerH: 0.246,
    innerW: 0.478,
    innerH: 0.238,
    depth: 0.003,
    bevel: 0.0005,
    facingZ: -1,
  });
  addPane(
    isolated(7, MAT.GLASS),
    0.06,
    -0.048,
    zBack - 0.018,
    0.514,
    0.274,
    -1,
    [0.72, 0.86, 0.98, 0.3],
  );

  // Rear D-pad control wheel + tactile buttons on rear right (-X).
  addLathe(
    vfSilver,
    [
      { r: 0.08, z: 0 },
      { r: 0.08, z: 0.012, hard: true },
      { r: 0.072, z: 0.016, hard: true },
      { r: 0.066, z: 0.012 },
    ],
    { cx: -0.395, cy: -0.048, cz: zBack - 0.002, axis: '-z', segments: 44 },
  );
  addLathe(
    vfGunmetal,
    [
      { r: 0.068, z: 0.008 },
      { r: 0.068, z: 0.021, hard: true },
      { r: 0.036, z: 0.021, hard: true },
      { r: 0.032, z: 0.015 },
    ],
    { cx: -0.395, cy: -0.048, cz: zBack - 0.002, axis: '-z', segments: 40 },
  );
  addLathe(
    vfOrange,
    [
      { r: 0.031, z: 0.014 },
      { r: 0.031, z: 0.021, hard: true },
      { r: 0.025, z: 0.021, hard: true },
      { r: 0.025, z: 0.014 },
    ],
    { cx: -0.395, cy: -0.048, cz: zBack - 0.002, axis: '-z', segments: 32 },
  );
  addLathe(
    vfGunmetal,
    [
      { r: 0.024, z: 0.014 },
      { r: 0.024, z: 0.024, hard: true },
      { r: 0.018, z: 0.026 },
      { r: 0, z: 0.024 },
    ],
    { cx: -0.395, cy: -0.048, cz: zBack - 0.002, axis: '-z', segments: 28 },
  );
  // Four cardinal micro-indices on D-pad ring.
  for (let i = 0; i < 4; ++i) {
    const a = (i * Math.PI) / 2;
    addBox(
      vfIvory,
      -0.395 + 0.052 * cos(a),
      -0.048 + 0.052 * sin(a),
      zBack - 0.025,
      0.007,
      0.007,
      0.003,
    );
  }
  // Three rear tactile buttons (with one warm orange accent indicator dot).
  const rearButtons = [
    [-0.43, 0.095, false],
    [-0.34, 0.095, true],
    [-0.395, -0.178, false],
  ];
  for (const [bx, by, isAccent] of rearButtons) {
    addLathe(
      vfSilver,
      [
        { r: 0.026, z: 0 },
        { r: 0.026, z: 0.01, hard: true },
        { r: 0.022, z: 0.012, hard: true },
        { r: 0.018, z: 0.01 },
      ],
      { cx: bx, cy: by, cz: zBack - 0.002, axis: '-z', segments: 24 },
    );
    addLathe(
      isAccent ? vfOrange : vfGunmetal,
      [
        { r: 0.019, z: 0.008 },
        { r: 0.019, z: 0.018, hard: true },
        { r: 0.014, z: 0.02 },
        { r: 0, z: 0.019 },
      ],
      { cx: bx, cy: by, cz: zBack - 0.002, axis: '-z', segments: 22 },
    );
  }

  // Rear film door vertical machined hinge knuckles (+X rear flank: x = +0.455).
  addLathe(
    vfSilver,
    [
      { r: 0, z: -0.195 },
      { r: 0.014, z: -0.195, hard: true },
      { r: 0.014, z: 0.115, hard: true },
      { r: 0, z: 0.115 },
    ],
    { cx: 0.455, cy: 0, cz: zBack - 0.014, axis: 'y', segments: 20 },
  );
  for (const hy of [-0.135, -0.04, 0.055]) {
    addLathe(
      vfSilver,
      [
        { r: 0.014, z: hy - 0.032 },
        { r: 0.022, z: hy - 0.03, hard: true },
        { r: 0.022, z: hy + 0.03, hard: true },
        { r: 0.014, z: hy + 0.032 },
      ],
      { cx: 0.455, cy: 0, cz: zBack - 0.014, axis: 'y', segments: 24 },
    );
  }

  // -------------------------------------------------------------------------
  // 5. UNDERSIDE BASEPLATE DETAILS (y = -0.365 facing -Y): tripod socket, battery cap, latch, feet
  // -------------------------------------------------------------------------
  // Central 1/4"-20 stainless tripod socket boss with concentric thread rings.
  addLathe(
    vfSilver,
    [
      { r: 0.078, z: 0 },
      { r: 0.078, z: 0.006, hard: true },
      { r: 0.072, z: 0.01, hard: true },
      { r: 0.044, z: 0.01, hard: true },
      { r: 0.044, z: 0.002 },
    ],
    { cx: 0, cy: -0.362, cz: zBody, axis: '-y', segments: 40 },
  );
  addLathe(
    vfBaffle,
    [
      { r: 0.046, z: 0.004 },
      { r: 0, z: 0.004 },
    ],
    { cx: 0, cy: -0.362, cz: zBody, axis: '-y', segments: 32 },
  );
  for (const tr of [0.034, 0.024, 0.014]) {
    addTorus(vfSilver, {
      cx: 0,
      cy: -0.367,
      cz: zBody,
      axis: 'y',
      majorR: tr,
      minorR: 0.0024,
      majorSegs: 28,
      minorSegs: 8,
    });
  }

  // Battery compartment cap with coin slot (-X underside: x = -0.36).
  addLathe(
    vfTurned,
    [
      { r: 0.092, z: 0 },
      { r: 0.092, z: 0.006, hard: true },
      { r: 0.086, z: 0.01, hard: true },
      { r: 0, z: 0.01 },
    ],
    {
      cx: -0.36,
      cy: -0.362,
      cz: zBody,
      axis: '-y',
      segments: 44,
      planarCapUv: true,
      capUvScale: 5,
    },
  );
  addBox(vfBaffle, -0.36, -0.373, zBody, 0.125, 0.005, 0.014, { ry: 0.35 });

  // Classic mechanical baseplate twist lock latch (+X underside: x = +0.36).
  addLathe(
    vfSilver,
    [
      { r: 0.086, z: 0 },
      { r: 0.086, z: 0.007, hard: true },
      { r: 0.08, z: 0.01, hard: true },
      { r: 0, z: 0.01 },
    ],
    { cx: 0.36, cy: -0.362, cz: zBody, axis: '-y', segments: 40 },
  );
  addBevelBox(vfSilver, 0.36, -0.376, zBody, 0.112, 0.012, 0.024, 0.003);
  addLathe(
    vfOrange,
    [
      { r: 0.01, z: 0 },
      { r: 0.01, z: 0.006, hard: true },
      { r: 0, z: 0.008 },
    ],
    { cx: 0.36, cy: -0.368, cz: zBody + 0.06, axis: '-y', segments: 16 },
  );

  // Four low-profile chamfered rubber contact feet supporting the baseplate.
  for (const fx of [-0.51, 0.51]) {
    for (const fz of [zBody - 0.105, zBody + 0.105]) {
      addLathe(
        vfBaffle,
        [
          { r: 0.036, z: 0 },
          { r: 0.036, z: 0.014, hard: true },
          { r: 0.03, z: 0.02, hard: true },
          { r: 0, z: 0.02 },
        ],
        { cx: fx, cy: -0.362, cz: fz, axis: '-y', segments: 24 },
      );
    }
  }

  // -------------------------------------------------------------------------
  // PACK FINALIZATION
  // -------------------------------------------------------------------------
  const allBuilders = [...builders.values(), ...separateDraws];
  const draws = [];
  const vertices = [];
  const indices = [];
  let vertexOffset = 0;
  let indexOffset = 0;
  for (const b of allBuilders) {
    if (b.tris.length === 0) continue;
    const part = b.finalize(vertexOffset, indexOffset);
    draws.push(part.draw);
    vertices.push(part.vertices);
    indices.push(part.indices);
    vertexOffset += part.vertices.length / 16;
    indexOffset += part.indices.length;
  }

  return {
    nodes,
    draws,
    materials: buildMaterials(),
    vertices,
    indices,
    textures: buildProceduralTextures(),
  };
}

export function resolvePackModuleUrl(envRoot = process.env.RAYSYNAPSE_ROOT) {
  const root = envRoot?.trim();
  if (root) return pathToFileURL(resolve(root, 'raysynapse/assets/pack.mjs')).href;
  return new URL('../../raysynapse/assets/pack.mjs', import.meta.url).href;
}

async function loadWritePack(envRoot = process.env.RAYSYNAPSE_ROOT) {
  const url = resolvePackModuleUrl(envRoot);
  try {
    const mod = await import(url);
    if (typeof mod.writePack !== 'function') {
      throw new Error(`Missing writePack export in ${url}`);
    }
    return mod.writePack;
  } catch (err) {
    const hint = envRoot?.trim()
      ? `Check RAYSYNAPSE_ROOT=${envRoot}`
      : 'Run from a RaySynapse checkout or set RAYSYNAPSE_ROOT';
    throw new Error(`Cannot load raysynapse/assets/pack.mjs from ${url} (${hint}): ${err.message}`, {
      cause: err,
    });
  }
}

export async function writeCameraPack(outputPath, { raysynapseRoot } = {}) {
  const writePack = await loadWritePack(raysynapseRoot);
  const scene = buildCameraScene();
  const { vertexCount, indexCount } = writePack(outputPath, scene);
  return {
    vertexCount,
    indexCount,
    nodeCount: scene.nodes.length,
    drawCount: scene.draws.length,
    materialCount: scene.materials.length,
    textureCount: scene.textures.length,
  };
}

const isMain =
  import.meta.main ??
  (Boolean(process.argv[1]) &&
    resolve(process.argv[1]) === resolve(fileURLToPath(import.meta.url)));

if (isMain) {
  const args = process.argv.slice(2);
  if (args.length === 1 && (args[0] === '--help' || args[0] === '-h')) {
    process.stdout.write(
      'Usage: node model.mjs <output.pack>\n' +
        'Set RAYSYNAPSE_ROOT to locate raysynapse/assets/pack.mjs outside a RaySynapse checkout.\n',
    );
    process.exit(0);
  }
  if (args.length !== 1 || !args[0] || args[0].startsWith('-')) {
    process.stderr.write(
      `Invalid arguments: ${args.join(' ') || '(none)'}\nUsage: node model.mjs <output.pack>\n`,
    );
    process.exit(1);
  }
  try {
    await writeCameraPack(args[0]);
  } catch (err) {
    process.stderr.write(`${err.message}\n`);
    process.exit(1);
  }
}
