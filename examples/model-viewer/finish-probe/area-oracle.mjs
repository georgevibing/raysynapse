// CPU oracle for P1.2 4x MSAA area-coverage bloom diagnostics on the 21x16 viewport.
// Assumptions: zero-based pixel centres (support [-0.5, 20.5] x [-0.5, 15.5]), single
// axis-aligned square emitter inside bounds, achromatic radiance 8 * opacity over
// opaque black at exposure 1, flat typed array [postBloom, perSampleBloom, mask4].
// Coverage comes strictly from the 4-bit sample mask, never inferred from bloom gain.
import { bloomExtract, bloomIndex, bloomWeight, GATES } from '../finish-oracle.mjs';

export const AREA_W = 21, AREA_H = 16, AREA_INTENSITY = 8, AREA_EXPOSURE = 1;
export const AREA_GATES = Object.freeze({
  maxEnergyErrorRatio: GATES.maxBloomEnergyErrorRatio,
  maxCentroidErrorPx: GATES.maxBloomCentroidErrorPx,
  maxMaskResidual: 2e-5,
});

const PIXELS = AREA_W * AREA_H, FIELD_LEN = PIXELS * 3;
const POP4 = Object.freeze([0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4]);

function assertDef(def) {
  if (!def || typeof def !== 'object' || Array.isArray(def)) throw new RangeError('def must be a plain object');
  if (def.id !== undefined && (typeof def.id !== 'string' || !def.id.trim())) throw new RangeError('def.id must be non-empty');
  const { cx, cy, size, opacity } = def;
  for (const [k, v] of [['cx', cx], ['cy', cy], ['size', size], ['opacity', opacity]]) {
    if (typeof v !== 'number' || !Number.isFinite(v)) throw new RangeError(`def.${k} must be finite`);
  }
  if (size <= 0 || opacity < 0 || opacity > 1) throw new RangeError('def.size > 0 and def.opacity in [0, 1] required');
  const h = size / 2;
  if (cx - h < -0.5 || cx + h > AREA_W - 0.5 || cy - h < -0.5 || cy + h > AREA_H - 0.5) {
    throw new RangeError('def square must lie inside [-0.5, 20.5] x [-0.5, 15.5]');
  }
  return { cx, cy, size, opacity };
}

function assertField(field) {
  if (!ArrayBuffer.isView(field) || field instanceof DataView ||
      field instanceof BigInt64Array || field instanceof BigUint64Array) {
    throw new RangeError('field must be a flat numeric typed array');
  }
  if (field.length !== FIELD_LEN) throw new RangeError(`field length must be ${FIELD_LEN} (got ${field.length})`);
}

export function areaCases(dense = false) {
  if (typeof dense !== 'boolean') throw new RangeError('dense must be boolean');
  const raw = [];
  for (const size of [0.375, 1, 2]) for (const opacity of [1, 0.5]) for (let j = 0; j < 32; j++) {
    raw.push({ id: `horiz_s${size}_o${opacity}_p${j}`, cx: 6 + j / 32, cy: 8, size, opacity });
  }
  for (let j = 0; j < 8; j++) for (let i = 0; i < 8; i++) {
    raw.push({ id: `grid_s0.375_o1_x${i}_y${j}`, cx: 6 + i / 8, cy: 8 + j / 8, size: 0.375, opacity: 1 });
  }
  if (!dense) return raw.map((c) => ({ ...c, scale: 1 }));
  return raw.map((c) => {
    const scale = c.size === 2 ? 4 : 8;
    return {
      id: c.id, cx: 10 + (c.cx - 6.5) * scale, cy: 7.5 + (c.cy - 8.5) * scale,
      size: c.size * scale, opacity: c.opacity, scale,
    };
  });
}

export function evaluateArea(def, field) {
  const { cx, cy, size, opacity } = assertDef(def);
  assertField(field);
  const intensity = AREA_INTENSITY * opacity;
  const sampleEx = bloomExtract([intensity, intensity, intensity], AREA_EXPOSURE)[0];
  const expectedCoverage = size * size, targetEnergy = expectedCoverage * sampleEx;

  const postLut = new Float64Array(5), perLut = new Float64Array(5);
  for (let k = 0; k <= 4; k++) {
    const avg = intensity * (k / 4);
    postLut[k] = bloomExtract([avg, avg, avg], AREA_EXPOSURE)[0];
    perLut[k] = sampleEx * (k / 4);
  }

  const postPre = new Float64Array(PIXELS), perPre = new Float64Array(PIXELS);
  let litSamples = 0, postE = 0, postGx = 0, postGy = 0, perE = 0, perGx = 0, perGy = 0;
  for (let y = 0; y < AREA_H; y++) for (let x = 0; x < AREA_W; x++) {
    const idx = y * AREA_W + x, o = idx * 3;
    const r = field[o], g = field[o + 1], mask = field[o + 2];
    if (!Number.isFinite(r) || r < 0 || !Number.isFinite(g) || g < 0) {
      throw new RangeError(`field[${o}..${o + 1}] must be finite and >= 0`);
    }
    if (!Number.isInteger(mask) || mask < 0 || mask > 15) {
      throw new RangeError(`field[${o + 2}] must be an integer mask in [0, 15]`);
    }
    const k = POP4[mask];
    litSamples += k; postPre[idx] = postLut[k]; perPre[idx] = perLut[k];
    postE += r; postGx += x * r; postGy += y * r;
    perE += g; perGx += x * g; perGy += y * g;
  }

  // Reconstruct both bloom channels from actual 4-bit masks with the mirrored 5x5 kernel.
  let maskResidual = 0;
  for (let py = 0; py < AREA_H; py++) for (let px = 0; px < AREA_W; px++) {
    let predPost = 0, predPer = 0;
    for (let dy = -2; dy <= 2; dy++) {
      const wy = bloomWeight(dy), row = bloomIndex(py + dy, AREA_H) * AREA_W;
      for (let dx = -2; dx <= 2; dx++) {
        const w = wy * bloomWeight(dx), src = row + bloomIndex(px + dx, AREA_W);
        predPost += postPre[src] * w; predPer += perPre[src] * w;
      }
    }
    const o = (py * AREA_W + px) * 3;
    maskResidual = Math.max(maskResidual, Math.abs(field[o] - predPost), Math.abs(field[o + 1] - predPer));
  }

  const stat = (energy, gx, gy) => ({
    energy,
    relativeError: targetEnergy > 0 ? Math.abs(energy - targetEnergy) / targetEnergy : null,
    centroidError: energy > 0 ? Math.hypot(gx / energy - cx, gy / energy - cy) : null,
  });
  return {
    coverage: litSamples / 4, expectedCoverage, targetEnergy,
    post: stat(postE, postGx, postGy), perSample: stat(perE, perGx, perGy), maskResidual,
  };
}
