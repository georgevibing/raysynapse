// Check whether two settled Studio images could share one input radiance.
// Requires zero bloom, neutral balance, unit contrast and saturation.
// Matching ranges cannot certify the HDR input, especially at saturated pixels.
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { GATES } from './finish-oracle.mjs';
import { loadRgbaImage, validateRgbaBuffer } from './review.mjs';

const SRGB_LIN_CUT = 0.0031308, SRGB_ENC_CUT = 12.92 * SRGB_LIN_CUT;
const SRGB_POW_CUT = 1.055 * SRGB_LIN_CUT ** (1 / 2.4) - 0.055;
const GAIN_PEAK_P = (Math.sqrt(0.67) - 0.3) / 2;
const clamp01 = (v) => (v < 0 ? 0 : v > 1 ? 1 : v);

function assertRgb8(rgb) {
  if (!Array.isArray(rgb) || rgb.length !== 3) throw new RangeError('neutralRgb must be [r, g, b]');
  for (let i = 0; i < 3; i++) {
    const v = rgb[i];
    if (typeof v !== 'number' || !Number.isInteger(v) || v < 0 || v > 255) throw new RangeError(`neutralRgb[${i}] must be integer in [0, 255]`);
  }
}

const srgbToLinear = (s) => (s <= 0 ? 0 : s >= 1 ? 1 : s <= SRGB_ENC_CUT ? s / 12.92 : ((s + 0.055) / 1.055) ** 2.4);
const linearToSrgb = (m) => {
  const c = clamp01(m);
  return c <= SRGB_LIN_CUT ? 12.92 * c : 1.055 * Math.max(c, 1e-6) ** (1 / 2.4) - 0.055;
};

function shoulderTerms(p) {
  if (!Number.isFinite(p)) return [0, 1];
  const s = 1 / (1 + p), v = p * s, d = v * (v + 0.7 * s) + 0.25 * s * s, n = v + 0.15 * s;
  return [(s * n) / d, (v * n) / d]; // [shoulderGain(p), peakCurve(p)]
}

function highlightFade(p) {
  if (!Number.isFinite(p)) return 0.5;
  const x = Math.max(0, (p - 1) / (p + 5));
  return 0.5 * x * x * (3 - 2 * x);
}

// h(p) = shoulderGain(p) * (1 - highlightFade(p)) is unimodal with unique max at GAIN_PEAK_P < 1.
const chromaGainCurve = (p) => shoulderTerms(p)[0] * (1 - highlightFade(p));
const GAIN_PEAK_H = chromaGainCurve(GAIN_PEAK_P);

export function neutralHdrInterval(neutralRgb) {
  assertRgb8(neutralRgb);
  const min = [0, 0, 0], max = [0, 0, 0];
  for (let i = 0; i < 3; i++) {
    const mLo = srgbToLinear(Math.max(0, neutralRgb[i] - 0.5) / 255);
    const mHi = srgbToLinear(Math.min(255, neutralRgb[i] + 0.5) / 255);
    min[i] = mLo / (1 - mLo);
    max[i] = mHi >= 1 ? Infinity : mHi / (1 - mHi);
  }
  return { min, max };
}

// For each possible peak p, output i is input[i] times chromaGainCurve(p)
// plus the monotone peak response times highlightFade(p). A channel that
// remains the peak over its entire bin needs only the two endpoint values.
export function filmicCodeInterval(neutralRgb) {
  const { min: lo, max: hi } = neutralHdrInterval(neutralRgb);
  const min = [0, 0, 0], max = [0, 0, 0];
  for (let i = 0; i < 3; i++) {
    const j = (i + 1) % 3, k = (i + 2) % 3;
    const qLo = Math.max(lo[j], lo[k]), qHi = Math.max(hi[j], hi[k]);
    let outLo, outHi;
    if (qHi <= lo[i]) outLo = shoulderTerms(lo[i])[1];
    else {
      const a = Math.max(lo[i], qLo);
      outLo = lo[i] * Math.min(chromaGainCurve(a), chromaGainCurve(qHi)) + shoulderTerms(a)[1] * highlightFade(a);
    }
    if (!Number.isFinite(hi[i])) outHi = 1;
    else if (qHi <= hi[i]) outHi = shoulderTerms(hi[i])[1];
    else {
      const a = Math.max(hi[i], qLo);
      const hMax = a <= GAIN_PEAK_P && GAIN_PEAK_P <= qHi ? GAIN_PEAK_H : Math.max(chromaGainCurve(a), chromaGainCurve(qHi));
      const wHi = shoulderTerms(qHi)[1];
      outHi = Math.min(wHi, hi[i] * hMax + wHi * highlightFade(qHi));
    }
    const cLo = clamp01(outLo), cHi = clamp01(outHi), cross = cLo <= SRGB_LIN_CUT && cHi > SRGB_LIN_CUT;
    min[i] = 255 * (cross ? Math.min(linearToSrgb(cLo), SRGB_POW_CUT) : linearToSrgb(cLo));
    max[i] = cHi === 1 ? 255 : 255 * (cross ? Math.max(linearToSrgb(cHi), SRGB_ENC_CUT) : linearToSrgb(cHi));
  }
  return { min, max };
}

// The filmic curve mixes the per-channel response with the peak response.
// The interval contains the continuous output before quantization to bytes.
export function compareTonePair(neutral, filmic) {
  const { width, height, data } = validateRgbaBuffer(neutral, 'neutral');
  validateRgbaBuffer(filmic, 'filmic');
  if (width !== filmic.width || height !== filmic.height) throw new RangeError('Match the two image sizes');
  const limit = GATES.maxSdrCodeError;
  let maxOutsideCodes = 0, rejectedPixels = 0, widePixels = 0, worst = null;
  const cache = new Map();
  for (let i = 0; i < data.length; i += 4) {
    const key = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
    let range = cache.get(key);
    if (!range) {
      range = filmicCodeInterval([data[i], data[i + 1], data[i + 2]]);
      if (cache.size < 131072) cache.set(key, range);
    }
    let distance = 0, span = 0;
    for (let channel = 0; channel < 3; channel++) {
      const value = filmic.data[i + channel];
      const lo = range.min[channel], hi = range.max[channel];
      if (!(0 <= lo && lo <= hi && hi <= 255)) throw new Error('Undefined display bound');
      span = Math.max(span, hi - lo);
      distance = Math.max(distance, lo - value, value - hi);
    }
    if (span > 2 * limit) widePixels++;
    if (distance > limit) rejectedPixels++;
    if (distance > maxOutsideCodes) {
      maxOutsideCodes = distance;
      worst = { x: (i / 4) % width, y: Math.floor(i / 4 / width) };
    }
  }
  return { width, height, limit, rejectedPixels, widePixels, maxOutsideCodes, worst };
}

const isMain =
  import.meta.main ??
  (Boolean(process.argv[1]) &&
    resolve(process.argv[1]) === resolve(fileURLToPath(import.meta.url)));

if (isMain) {
  try {
    if (process.argv.length !== 4) throw Error('Usage: node tone-check.mjs neutral.png filmic.png');
    const result = compareTonePair(loadRgbaImage(process.argv[2]), loadRgbaImage(process.argv[3]));
    console.log(JSON.stringify(result, null, 2));
    if (result.rejectedPixels) process.exitCode = 1;
  } catch (error) {
    console.error(error.message);
    process.exitCode = 2;
  }
}
