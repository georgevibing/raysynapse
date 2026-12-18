import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { dirname, extname, resolve } from 'node:path';
import { inflateSync } from 'node:zlib';

export const SCHEMA_VERSION = 1;
export const ONE_GIB = 1024 * 1024 * 1024;

export const EXIT_CODES = Object.freeze({
  PASS: 0,
  USAGE_ERROR: 2,
  INVALID_INPUT: 3,
  PREFLIGHT_FAILED: 4,
  IMAGE_FAILED: 5,
  TIMING_FAILED: 6,
  MULTIPLE_FAILURES: 7,
});

export const DEFAULT_THRESHOLDS = Object.freeze({
  maxAbsRgb: 2,
  p95AbsRgb: 1,
  minLinearPsnrDb: 45,
  maxTemporalAbsError: 4,
  p95TemporalAbsError: 2,
  minEvidenceAbsRgb: 4,
});

export const DEFAULT_TIMING_BUDGET = Object.freeze({
  gpuP95MaxMs: 16.67,
  gpuP99MaxMs: 20,
  cpuSubmitP95MaxMs: 4,
  cpuSubmitP99MaxMs: 8,
  gpuBytesMax: ONE_GIB,
  minTrials: 3,
  minWarmupFrames: 60,
  minMeasuredFrames: 360,
  requireAlternatingOrder: true,
});

const PNG_SIGNATURE = new Uint8Array([137, 80, 78, 71, 13, 10, 26, 10]);

export const PNG_LIMITS = Object.freeze({
  maxDimension: 16384,
  maxPixels: 33_554_432,
  maxInflatedBytes: 33_554_432 * 4 + 16384,
});

export const MIN_EVIDENCE_DIMENSION = 8;

export const KNOWN_GPU_TIMESTAMP_SOURCES = Object.freeze([
  'd3d12-timestamp-query',
  'vulkan-timestamp-query',
  'vk-timestamp-query',
  'metal-timestamp-query',
  'opengl-timer-query',
  'webgpu-timestamp-query',
  'gpu-timestamp-query',
]);

const KNOWN_GPU_SOURCE_SET = new Set(KNOWN_GPU_TIMESTAMP_SOURCES);
const SHA256_HEX_PATTERN = /^[0-9a-f]{64}$/i;

const CRC32_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let n = 0; n < 256; ++n) {
    let c = n;
    for (let k = 0; k < 8; ++k) c = (c & 1) !== 0 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    table[n] = c >>> 0;
  }
  return table;
})();

function crc32(bytes, start = 0, end = bytes.length) {
  let c = 0xffffffff;
  for (let i = start; i < end; ++i) {
    c = CRC32_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) >>> 0;
}

const SRGB_TO_LINEAR_LUT = (() => {
  const lut = new Float64Array(256);
  for (let i = 0; i < 256; ++i) {
    const c = i / 255;
    lut[i] = c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
  }
  return lut;
})();

const LINEAR_U8_LUT = (() => {
  const lut = new Float64Array(256);
  for (let i = 0; i < 256; ++i) lut[i] = i / 255;
  return lut;
})();

const INFERRED_GPU_PATTERN = /(?:^|[^a-z])(cpu|infer|inferred|estimat|estimated|submit|fallback|synthetic|fake)(?:$|[^a-z])/i;

export class ReviewInputError extends Error {
  constructor(code, message, details = undefined) {
    super(message);
    this.name = 'ReviewInputError';
    this.code = code;
    this.details = details;
  }
}

export function srgbByteToLinear(u8) {
  if (!Number.isInteger(u8) || u8 < 0 || u8 > 255) {
    throw new RangeError(`Expected sRGB byte integer in 0..255, got ${u8}`);
  }
  return SRGB_TO_LINEAR_LUT[u8];
}

export function validateRgbaBuffer(image, label = 'image') {
  if (!image || typeof image !== 'object') {
    throw new ReviewInputError('INVALID_IMAGE', `${label}: expected an image object { width, height, data }`);
  }
  const { width, height, data } = image;
  if (!Number.isSafeInteger(width) || width <= 0 || !Number.isSafeInteger(height) || height <= 0) {
    throw new ReviewInputError(
      'INVALID_IMAGE_SIZE',
      `${label}: width and height must be positive integers, got ${width}x${height}`,
    );
  }
  if (!(data instanceof Uint8Array || data instanceof Uint8ClampedArray)) {
    throw new ReviewInputError('INVALID_IMAGE_DATA', `${label}: data must be a Uint8Array or Uint8ClampedArray`);
  }
  const expectedBytes = width * height * 4;
  if (!Number.isSafeInteger(expectedBytes) || data.length !== expectedBytes) {
    throw new ReviewInputError(
      'INVALID_IMAGE_SIZE',
      `${label}: expected ${expectedBytes} RGBA bytes for ${width}x${height}, got ${data.length}`,
    );
  }
  return { width, height, data };
}

function paethPredictor(a, b, c) {
  const p = a + b - c;
  const pa = Math.abs(p - a);
  const pb = Math.abs(p - b);
  const pc = Math.abs(p - c);
  if (pa <= pb && pa <= pc) return a;
  return pb <= pc ? b : c;
}

export function isPngBytes(bytes) {
  if (!(bytes instanceof Uint8Array) || bytes.length < PNG_SIGNATURE.length) return false;
  for (let i = 0; i < PNG_SIGNATURE.length; ++i) {
    if (bytes[i] !== PNG_SIGNATURE[i]) return false;
  }
  return true;
}

export function decodePngRgba(bytes, label = 'png', options = {}) {
  if (!(bytes instanceof Uint8Array)) {
    throw new ReviewInputError('INVALID_PNG', `${label}: expected Uint8Array bytes`);
  }
  if (!isPngBytes(bytes)) {
    throw new ReviewInputError('INVALID_PNG', `${label}: invalid PNG signature`);
  }
  const maxDimension = options.maxDimension ?? PNG_LIMITS.maxDimension;
  const maxPixels = options.maxPixels ?? PNG_LIMITS.maxPixels;
  const maxInflatedBytes = options.maxInflatedBytes ?? PNG_LIMITS.maxInflatedBytes;

  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  let offset = 8;
  let width = 0;
  let height = 0;
  let bitDepth = 0;
  let colorType = -1;
  let bpp = 0;
  let stride = 0;
  let expectedInflated = 0;
  let sawIhdr = false;
  let sawIend = false;
  const idatChunks = [];

  while (offset < bytes.length) {
    if (offset + 12 > bytes.length) {
      throw new ReviewInputError('INVALID_PNG', `${label}: truncated PNG chunk header`);
    }
    const length = view.getUint32(offset, false);
    if (length > 0x7fffffff || length > bytes.length - offset - 12) {
      throw new ReviewInputError('INVALID_PNG', `${label}: PNG chunk length ${length} exceeds buffer bounds`);
    }
    const type = String.fromCharCode(
      bytes[offset + 4],
      bytes[offset + 5],
      bytes[offset + 6],
      bytes[offset + 7],
    );
    const dataStart = offset + 8;
    const dataEnd = dataStart + length;
    const expectedCrc = view.getUint32(dataEnd, false);
    const actualCrc = crc32(bytes, offset + 4, dataEnd);
    if (actualCrc !== expectedCrc) {
      throw new ReviewInputError('INVALID_PNG', `${label}: PNG chunk ${type} CRC mismatch`);
    }

    if (!sawIhdr) {
      if (type !== 'IHDR' || length !== 13) {
        throw new ReviewInputError('INVALID_PNG', `${label}: first PNG chunk must be 13-byte IHDR`);
      }
      width = view.getUint32(dataStart, false);
      height = view.getUint32(dataStart + 4, false);
      bitDepth = bytes[dataStart + 8];
      colorType = bytes[dataStart + 9];
      const compression = bytes[dataStart + 10];
      const filter = bytes[dataStart + 11];
      const interlace = bytes[dataStart + 12];
      if (width <= 0 || height <= 0) {
        throw new ReviewInputError('INVALID_IMAGE_SIZE', `${label}: invalid PNG dimensions ${width}x${height}`);
      }
      if (width > maxDimension || height > maxDimension) {
        throw new ReviewInputError(
          'INVALID_IMAGE_SIZE',
          `${label}: PNG dimensions ${width}x${height} exceed limit ${maxDimension}x${maxDimension}`,
        );
      }
      if (bitDepth !== 8 || (colorType !== 2 && colorType !== 6)) {
        throw new ReviewInputError(
          'UNSUPPORTED_PNG',
          `${label}: only 8-bit RGB/RGBA PNGs are supported (got depth=${bitDepth}, colorType=${colorType})`,
        );
      }
      if (compression !== 0 || filter !== 0 || interlace !== 0) {
        throw new ReviewInputError(
          'UNSUPPORTED_PNG',
          `${label}: unsupported PNG compression/filter/interlace (${compression}/${filter}/${interlace})`,
        );
      }
      const pixelCount = width * height;
      bpp = colorType === 6 ? 4 : 3;
      stride = width * bpp;
      expectedInflated = height * (stride + 1);
      if (
        !Number.isSafeInteger(pixelCount) ||
        pixelCount > maxPixels ||
        !Number.isSafeInteger(expectedInflated) ||
        expectedInflated > maxInflatedBytes
      ) {
        throw new ReviewInputError(
          'INVALID_IMAGE_SIZE',
          `${label}: PNG output ${width}x${height} exceeds pixel/byte limit`,
        );
      }
      sawIhdr = true;
    } else if (type === 'IHDR') {
      throw new ReviewInputError('INVALID_PNG', `${label}: duplicate IHDR chunk`);
    } else if (type === 'IDAT') {
      idatChunks.push(bytes.subarray(dataStart, dataEnd));
    } else if (type === 'IEND') {
      if (length !== 0) {
        throw new ReviewInputError('INVALID_PNG', `${label}: IEND chunk must be empty`);
      }
      sawIend = true;
      break;
    }
    offset = dataEnd + 4;
  }

  if (!sawIhdr || !sawIend || idatChunks.length === 0) {
    throw new ReviewInputError('INVALID_PNG', `${label}: missing IHDR, IDAT, or IEND chunk`);
  }

  let compressed;
  if (idatChunks.length === 1) {
    compressed = idatChunks[0];
  } else {
    let totalIdat = 0;
    for (const chunk of idatChunks) totalIdat += chunk.length;
    compressed = new Uint8Array(totalIdat);
    let pos = 0;
    for (const chunk of idatChunks) {
      compressed.set(chunk, pos);
      pos += chunk.length;
    }
  }

  let inflated;
  try {
    inflated = inflateSync(compressed, { maxOutputLength: expectedInflated });
  } catch (error) {
    throw new ReviewInputError('INVALID_PNG', `${label}: failed to inflate PNG IDAT (${error.message})`);
  }

  if (inflated.length !== expectedInflated) {
    throw new ReviewInputError(
      'INVALID_PNG',
      `${label}: unexpected inflated PNG size ${inflated.length} (expected ${expectedInflated})`,
    );
  }

  const reconstructed = new Uint8Array(height * stride);
  for (let y = 0; y < height; ++y) {
    const srcRow = y * (stride + 1);
    const filterType = inflated[srcRow];
    const dstRow = y * stride;
    const prevRow = (y - 1) * stride;
    for (let x = 0; x < stride; ++x) {
      const raw = inflated[srcRow + 1 + x];
      const left = x >= bpp ? reconstructed[dstRow + x - bpp] : 0;
      const up = y > 0 ? reconstructed[prevRow + x] : 0;
      const upLeft = y > 0 && x >= bpp ? reconstructed[prevRow + x - bpp] : 0;
      let val;
      if (filterType === 0) val = raw;
      else if (filterType === 1) val = (raw + left) & 0xff;
      else if (filterType === 2) val = (raw + up) & 0xff;
      else if (filterType === 3) val = (raw + ((left + up) >> 1)) & 0xff;
      else if (filterType === 4) val = (raw + paethPredictor(left, up, upLeft)) & 0xff;
      else {
        throw new ReviewInputError('INVALID_PNG', `${label}: unknown PNG scanline filter ${filterType}`);
      }
      reconstructed[dstRow + x] = val;
    }
  }

  if (bpp === 4) {
    return { width, height, data: reconstructed };
  }
  const rgba = new Uint8Array(width * height * 4);
  for (let i = 0, s = 0, d = 0; i < width * height; ++i, s += 3, d += 4) {
    rgba[d] = reconstructed[s];
    rgba[d + 1] = reconstructed[s + 1];
    rgba[d + 2] = reconstructed[s + 2];
    rgba[d + 3] = 255;
  }
  return { width, height, data: rgba };
}

function histogramPercentile(hist, total, p) {
  if (total <= 0) return 0;
  const target = Math.max(1, Math.min(total, Math.ceil(p * total)));
  let acc = 0;
  for (let i = 0; i < hist.length; ++i) {
    acc += hist[i];
    if (acc >= target) return i;
  }
  return hist.length - 1;
}

export function percentile(values, p) {
  if (!Array.isArray(values) || values.length === 0) {
    throw new ReviewInputError('MISSING_SAMPLES', 'Cannot compute percentile of an empty array');
  }
  if (typeof p !== 'number' || !Number.isFinite(p) || p < 0 || p > 1) {
    throw new RangeError(`Percentile p must be in [0, 1], got ${p}`);
  }
  const sorted = values.slice().sort((a, b) => a - b);
  const index = Math.min(sorted.length - 1, Math.max(0, Math.ceil(p * sorted.length) - 1));
  return sorted[index];
}

export function median(values) {
  if (!Array.isArray(values) || values.length === 0) {
    throw new ReviewInputError('MISSING_SAMPLES', 'Cannot compute median of an empty array');
  }
  const sorted = values.slice().sort((a, b) => a - b);
  const mid = sorted.length >> 1;
  return sorted.length % 2 === 1 ? sorted[mid] : (sorted[mid - 1] + sorted[mid]) * 0.5;
}

export function compareRgbaBuffers(reference, candidate, options = {}) {
  const ref = validateRgbaBuffer(reference, 'reference');
  const cand = validateRgbaBuffer(candidate, 'candidate');
  if (ref.width !== cand.width || ref.height !== cand.height) {
    throw new ReviewInputError(
      'IMAGE_SIZE_MISMATCH',
      `Image dimensions differ: reference is ${ref.width}x${ref.height}, candidate is ${cand.width}x${cand.height}`,
    );
  }
  const colorSpace = options.colorSpace ?? 'srgb';
  if (colorSpace !== 'srgb' && colorSpace !== 'linear') {
    throw new ReviewInputError('INVALID_OPTION', `Unsupported colorSpace "${colorSpace}"`);
  }
  const lut = colorSpace === 'linear' ? LINEAR_U8_LUT : SRGB_TO_LINEAR_LUT;

  const { width, height } = ref;
  const pixelCount = width * height;
  const a = ref.data;
  const b = cand.data;
  const hist = new Uint32Array(256);

  let sumAbsRgb = 0;
  let sumSqLinear = 0;
  let maxAbsRgb = 0;
  let maxAbsAlpha = 0;
  let worstIndex = 0;
  let worstMax = -1;
  let worstSum = -1;

  for (let i = 0, o = 0; i < pixelCount; ++i, o += 4) {
    const dr = Math.abs(a[o] - b[o]);
    const dg = Math.abs(a[o + 1] - b[o + 1]);
    const db = Math.abs(a[o + 2] - b[o + 2]);
    const da = Math.abs(a[o + 3] - b[o + 3]);

    const pixelMax = dr >= dg ? (dr >= db ? dr : db) : dg >= db ? dg : db;
    const pixelSum = dr + dg + db;
    hist[pixelMax]++;
    sumAbsRgb += pixelSum;
    if (pixelMax > maxAbsRgb) maxAbsRgb = pixelMax;
    if (da > maxAbsAlpha) maxAbsAlpha = da;

    if (pixelMax > worstMax || (pixelMax === worstMax && pixelSum > worstSum)) {
      worstMax = pixelMax;
      worstSum = pixelSum;
      worstIndex = i;
    }

    const lr = lut[a[o]] - lut[b[o]];
    const lg = lut[a[o + 1]] - lut[b[o + 1]];
    const lb = lut[a[o + 2]] - lut[b[o + 2]];
    sumSqLinear += lr * lr + lg * lg + lb * lb;
  }

  const wo = worstIndex * 4;
  const worstCoordinate = {
    x: worstIndex % width,
    y: Math.floor(worstIndex / width),
    pixelIndex: worstIndex,
    maxAbsRgb: worstMax,
    rgbError: [
      Math.abs(a[wo] - b[wo]),
      Math.abs(a[wo + 1] - b[wo + 1]),
      Math.abs(a[wo + 2] - b[wo + 2]),
    ],
    reference: [a[wo], a[wo + 1], a[wo + 2], a[wo + 3]],
    candidate: [b[wo], b[wo + 1], b[wo + 2], b[wo + 3]],
  };

  const meanAbsRgb = sumAbsRgb / (pixelCount * 3);
  const p95AbsRgb = histogramPercentile(hist, pixelCount, 0.95);
  const linearMse = sumSqLinear / (pixelCount * 3);
  const linearPsnrDb = linearMse === 0 ? Infinity : -10 * Math.log10(linearMse);

  return {
    width,
    height,
    pixelCount,
    identical: maxAbsRgb === 0 && maxAbsAlpha === 0,
    meanAbsRgb,
    p95AbsRgb,
    maxAbsRgb,
    maxAbsAlpha,
    linearMse,
    linearPsnrDb,
    worstCoordinate,
  };
}

export function compareTemporalStep(refPrev, refNext, candPrev, candNext) {
  const rp = validateRgbaBuffer(refPrev, 'refPrev');
  const rn = validateRgbaBuffer(refNext, 'refNext');
  const cp = validateRgbaBuffer(candPrev, 'candPrev');
  const cn = validateRgbaBuffer(candNext, 'candNext');

  const { width, height } = rp;
  for (const [label, img] of [
    ['refNext', rn],
    ['candPrev', cp],
    ['candNext', cn],
  ]) {
    if (img.width !== width || img.height !== height) {
      throw new ReviewInputError(
        'IMAGE_SIZE_MISMATCH',
        `Temporal step size mismatch: refPrev is ${width}x${height}, ${label} is ${img.width}x${img.height}`,
      );
    }
  }

  const pixelCount = width * height;
  const r0 = rp.data;
  const r1 = rn.data;
  const c0 = cp.data;
  const c1 = cn.data;
  const hist = new Uint32Array(511);

  let sumSigned = 0;
  let sumAbs = 0;
  let sumRefMotion = 0;
  let sumCandMotion = 0;
  let refMotionMaxAbs = 0;
  let candMotionMaxAbs = 0;
  let maxAbsError = 0;
  let worstIndex = 0;
  let worstMax = -1;
  let worstSum = -1;
  let worstSignedError = 0;

  for (let i = 0, o = 0; i < pixelCount; ++i, o += 4) {
    const dRefR = r1[o] - r0[o];
    const dRefG = r1[o + 1] - r0[o + 1];
    const dRefB = r1[o + 2] - r0[o + 2];

    const dCandR = c1[o] - c0[o];
    const dCandG = c1[o + 1] - c0[o + 1];
    const dCandB = c1[o + 2] - c0[o + 2];

    const er = dCandR - dRefR;
    const eg = dCandG - dRefG;
    const eb = dCandB - dRefB;

    const absEr = Math.abs(er);
    const absEg = Math.abs(eg);
    const absEb = Math.abs(eb);

    sumSigned += er + eg + eb;
    sumAbs += absEr + absEg + absEb;

    const aRefR = Math.abs(dRefR);
    const aRefG = Math.abs(dRefG);
    const aRefB = Math.abs(dRefB);
    sumRefMotion += aRefR + aRefG + aRefB;
    const refPixMax = aRefR >= aRefG ? (aRefR >= aRefB ? aRefR : aRefB) : aRefG >= aRefB ? aRefG : aRefB;
    if (refPixMax > refMotionMaxAbs) refMotionMaxAbs = refPixMax;

    const aCandR = Math.abs(dCandR);
    const aCandG = Math.abs(dCandG);
    const aCandB = Math.abs(dCandB);
    sumCandMotion += aCandR + aCandG + aCandB;
    const candPixMax =
      aCandR >= aCandG ? (aCandR >= aCandB ? aCandR : aCandB) : aCandG >= aCandB ? aCandG : aCandB;
    if (candPixMax > candMotionMaxAbs) candMotionMaxAbs = candPixMax;

    const pixelMax = absEr >= absEg ? (absEr >= absEb ? absEr : absEb) : absEg >= absEb ? absEg : absEb;
    const pixelSum = absEr + absEg + absEb;
    hist[pixelMax]++;
    if (pixelMax > maxAbsError) maxAbsError = pixelMax;

    if (pixelMax > worstMax || (pixelMax === worstMax && pixelSum > worstSum)) {
      worstMax = pixelMax;
      worstSum = pixelSum;
      worstIndex = i;
      worstSignedError = absEr >= absEg ? (absEr >= absEb ? er : eb) : absEg >= absEb ? eg : eb;
    }
  }

  const wo = worstIndex * 4;
  const refDelta = [r1[wo] - r0[wo], r1[wo + 1] - r0[wo + 1], r1[wo + 2] - r0[wo + 2]];
  const candDelta = [c1[wo] - c0[wo], c1[wo + 1] - c0[wo + 1], c1[wo + 2] - c0[wo + 2]];
  const signedRgbError = [candDelta[0] - refDelta[0], candDelta[1] - refDelta[1], candDelta[2] - refDelta[2]];

  return {
    width,
    height,
    pixelCount,
    meanSignedError: sumSigned / (pixelCount * 3),
    meanAbsError: sumAbs / (pixelCount * 3),
    p95AbsError: histogramPercentile(hist, pixelCount, 0.95),
    maxAbsError,
    worstSignedError,
    refMotionMeanAbs: sumRefMotion / (pixelCount * 3),
    candMotionMeanAbs: sumCandMotion / (pixelCount * 3),
    refMotionMaxAbs,
    candMotionMaxAbs,
    worstCoordinate: {
      x: worstIndex % width,
      y: Math.floor(worstIndex / width),
      pixelIndex: worstIndex,
      maxAbsError: worstMax,
      worstSignedError,
      signedRgbError,
      refDelta,
      candDelta,
    },
  };
}

export function compareMotionSequence(refFrames, candFrames, options = {}) {
  if (!Array.isArray(refFrames) || !Array.isArray(candFrames)) {
    throw new ReviewInputError('MISSING_SAMPLES', 'Motion sequence requires reference and candidate frame arrays');
  }
  if (refFrames.length < 2) {
    throw new ReviewInputError('MISSING_SAMPLES', `Motion sequence requires at least 2 frames, got ${refFrames.length}`);
  }
  if (refFrames.length !== candFrames.length) {
    throw new ReviewInputError(
      'MISSING_SAMPLES',
      `Motion sequence length mismatch: reference has ${refFrames.length} frames, candidate has ${candFrames.length}`,
    );
  }

  const rejectRepeatedFrames = options.rejectRepeatedFrames !== false;
  const frames = [];
  for (let t = 0; t < refFrames.length; ++t) {
    if (refFrames[t]?.data && candFrames[t]?.data && refFrames[t].data === candFrames[t].data) {
      throw new ReviewInputError('REPEATED_PAIR', `Motion frame ${t} compares the exact same buffer against itself`);
    }
    frames.push(compareRgbaBuffers(refFrames[t], candFrames[t], options));
  }

  const steps = [];
  let maxTemporalAbsError = 0;
  let worstP95TemporalAbsError = 0;
  let worstSignedError = 0;
  let worstStepIndex = 0;
  let meanSignedErrorSum = 0;

  for (let t = 0; t < refFrames.length - 1; ++t) {
    if (rejectRepeatedFrames) {
      if (refFrames[t].data === refFrames[t + 1].data) {
        throw new ReviewInputError(
          'REPEATED_MOTION_FRAME',
          `Reference motion frames ${t} and ${t + 1} reuse the same buffer`,
        );
      }
      if (candFrames[t].data === candFrames[t + 1].data) {
        throw new ReviewInputError(
          'REPEATED_MOTION_FRAME',
          `Candidate motion frames ${t} and ${t + 1} reuse the same buffer`,
        );
      }
    }
    const step = compareTemporalStep(refFrames[t], refFrames[t + 1], candFrames[t], candFrames[t + 1]);
    if (rejectRepeatedFrames && (step.refMotionMaxAbs === 0 || step.candMotionMaxAbs === 0)) {
      throw new ReviewInputError(
        'REPEATED_MOTION_FRAME',
        `Motion step ${t}->${t + 1} has zero RGB movement (refMax=${step.refMotionMaxAbs}, candMax=${step.candMotionMaxAbs})`,
      );
    }
    steps.push({ fromFrame: t, toFrame: t + 1, ...step });
    meanSignedErrorSum += step.meanSignedError;
    if (step.p95AbsError > worstP95TemporalAbsError) worstP95TemporalAbsError = step.p95AbsError;
    if (step.maxAbsError > maxTemporalAbsError) {
      maxTemporalAbsError = step.maxAbsError;
      worstSignedError = step.worstSignedError;
      worstStepIndex = t;
    }
  }

  let maxAbsRgb = 0;
  let worstP95AbsRgb = 0;
  let minLinearPsnrDb = Infinity;
  for (const frame of frames) {
    if (frame.maxAbsRgb > maxAbsRgb) maxAbsRgb = frame.maxAbsRgb;
    if (frame.p95AbsRgb > worstP95AbsRgb) worstP95AbsRgb = frame.p95AbsRgb;
    if (frame.linearPsnrDb < minLinearPsnrDb) minLinearPsnrDb = frame.linearPsnrDb;
  }

  return {
    frameCount: refFrames.length,
    stepCount: steps.length,
    maxAbsRgb,
    worstP95AbsRgb,
    minLinearPsnrDb,
    maxTemporalAbsError,
    worstP95TemporalAbsError,
    meanSignedTemporalError: meanSignedErrorSum / steps.length,
    worstSignedTemporalError: worstSignedError,
    worstStepIndex,
    worstTemporalCoordinate: steps[worstStepIndex].worstCoordinate,
    frames,
    steps,
  };
}

function parseTrialOrder(order) {
  let parts;
  if (Array.isArray(order)) {
    parts = order.map((item) => String(item).trim().toLowerCase()).filter(Boolean);
  } else if (typeof order === 'string') {
    parts = order
      .split('->')
      .map((item) => item.trim().toLowerCase())
      .filter(Boolean);
  } else {
    return null;
  }
  if (parts.length < 2 || new Set(parts).size !== parts.length) {
    return null;
  }
  return parts;
}

function ordersEqual(a, b) {
  if (a.length !== b.length) return false;
  for (let i = 0; i < a.length; ++i) {
    if (a[i] !== b[i]) return false;
  }
  return true;
}

function validateGpuSource(source, label, failInput) {
  if (typeof source !== 'string' || !source.trim()) {
    failInput('MISSING_GPU_SOURCE', `${label}: missing gpuSource timestamp query label`);
    return;
  }
  const normalized = source.trim().toLowerCase();
  if (INFERRED_GPU_PATTERN.test(normalized)) {
    failInput(
      'GPU_INFERRED_FROM_CPU',
      `${label}: refusing non-GPU timing source "${source}"; never infer GPU time from CPU`,
    );
    return;
  }
  if (!KNOWN_GPU_SOURCE_SET.has(normalized)) {
    failInput(
      'INVALID_GPU_SOURCE',
      `${label}: unknown gpuSource "${source}"; expected one of ${KNOWN_GPU_TIMESTAMP_SOURCES.join(', ')}`,
    );
  }
}

function validateSampleArray(samples, minLength, label, { requirePositive = false } = {}) {
  if (!Array.isArray(samples)) {
    return { ok: false, code: 'MISSING_SAMPLES', message: `${label}: missing per-frame sample array` };
  }
  if (samples.length < minLength) {
    return {
      ok: false,
      code: 'MISSING_SAMPLES',
      message: `${label}: expected at least ${minLength} measured frames, got ${samples.length}`,
    };
  }
  for (let i = 0; i < samples.length; ++i) {
    const v = samples[i];
    if (typeof v !== 'number' || !Number.isFinite(v) || (requirePositive ? v <= 0 : v < 0)) {
      return {
        ok: false,
        code: 'INVALID_SAMPLE',
        message: `${label}[${i}]: expected finite ${requirePositive ? 'positive' : 'non-negative'} number, got ${v}`,
      };
    }
  }
  return { ok: true };
}

function summarizeSamples(samples) {
  let sum = 0;
  let min = Infinity;
  let max = -Infinity;
  for (const v of samples) {
    sum += v;
    if (v < min) min = v;
    if (v > max) max = v;
  }
  return {
    count: samples.length,
    minMs: min,
    meanMs: sum / samples.length,
    p50Ms: percentile(samples, 0.5),
    p95Ms: percentile(samples, 0.95),
    p99Ms: percentile(samples, 0.99),
    maxMs: max,
  };
}

export function gradeTiming(timingInput, budgetOverrides = {}) {
  const budget = { ...DEFAULT_TIMING_BUDGET, ...budgetOverrides };
  const failures = [];
  const inputFailures = [];

  const failInput = (code, message) => {
    const entry = { code, message, category: 'input' };
    inputFailures.push(entry);
    failures.push(entry);
  };
  const failBudget = (code, message) => {
    failures.push({ code, message, category: 'budget' });
  };

  if (!timingInput || typeof timingInput !== 'object') {
    failInput('MISSING_TIMING', 'Timing input must be an object containing per-frame trial samples');
    return { ok: false, invalidInput: true, failures, budget, trials: [], summary: null };
  }

  if (timingInput.gpuInferredFromCpu === true) {
    failInput('GPU_INFERRED_FROM_CPU', 'GPU timing cannot be inferred from CPU submission timing');
  }
  const hasTopLevelGpuSource = timingInput.gpuSource !== undefined && timingInput.gpuSource !== null;
  if (hasTopLevelGpuSource) {
    validateGpuSource(timingInput.gpuSource, 'timing', failInput);
  }

  const trials = timingInput.trials;
  if (!Array.isArray(trials) || trials.length < budget.minTrials) {
    failInput(
      'INSUFFICIENT_TRIALS',
      `Expected at least ${budget.minTrials} trials, got ${Array.isArray(trials) ? trials.length : 0}`,
    );
    return { ok: false, invalidInput: true, failures, budget, trials: [], summary: null };
  }

  const gradedTrials = [];
  const pooledGpu = [];
  const pooledCpu = [];
  const seenTrialIds = new Set();
  let baseOrder = null;
  let reversedOrder = null;
  let maxGpuBytes =
    timingInput.gpuBytes !== undefined && timingInput.gpuBytes !== null ? timingInput.gpuBytes : null;

  if (maxGpuBytes !== null && (typeof maxGpuBytes !== 'number' || !Number.isFinite(maxGpuBytes) || maxGpuBytes <= 0)) {
    failInput('INVALID_GPU_BYTES', `gpuBytes must be a finite positive number, got ${maxGpuBytes}`);
  }

  for (let i = 0; i < trials.length; ++i) {
    const trial = trials[i];
    const rawId = trial?.id;
    const id = typeof rawId === 'string' && rawId.trim() ? rawId.trim() : `trial-${i + 1}`;
    if (!trial || typeof trial !== 'object') {
      failInput('INVALID_TRIAL', `${id}: expected trial object`);
      continue;
    }
    if (rawId !== undefined && (typeof rawId !== 'string' || !rawId.trim())) {
      failInput('INVALID_TRIAL_ID', `trial[${i}]: trial id must be a non-empty string`);
    } else if (seenTrialIds.has(id)) {
      failInput('DUPLICATE_TRIAL_ID', `Duplicate trial id "${id}"`);
    }
    seenTrialIds.add(id);

    if (trial.gpuInferredFromCpu === true) {
      failInput('GPU_INFERRED_FROM_CPU', `${id}: GPU timing cannot be inferred from CPU`);
    }
    if (trial.gpuSource !== undefined && trial.gpuSource !== null) {
      validateGpuSource(trial.gpuSource, id, failInput);
    } else if (!hasTopLevelGpuSource) {
      failInput('MISSING_GPU_SOURCE', `${id}: missing gpuSource timestamp query label`);
    }
    if (!Number.isSafeInteger(trial.warmupFrames) || trial.warmupFrames < budget.minWarmupFrames) {
      failInput(
        'UNWARMED_TRIAL',
        `${id}: expected at least ${budget.minWarmupFrames} warmup frames, got ${trial.warmupFrames}`,
      );
    }

    const parsedOrder = parseTrialOrder(trial.order);
    const orderKey = parsedOrder ? parsedOrder.join('->') : '';
    if (budget.requireAlternatingOrder) {
      if (!parsedOrder) {
        failInput(
          'MISSING_TRIAL_ORDER',
          `${id}: trial order must list at least two distinct cohort entries`,
        );
      } else if (baseOrder === null) {
        baseOrder = parsedOrder;
        reversedOrder = parsedOrder.slice().reverse();
      } else {
        const expectedOrder = i % 2 === 0 ? baseOrder : reversedOrder;
        if (!ordersEqual(parsedOrder, expectedOrder)) {
          failInput(
            'NON_ALTERNATING_ORDER',
            `${id}: trial order "${orderKey}" must match fixed alternating cohort "${expectedOrder.join('->')}"`,
          );
        }
      }
    }

    if (trial.gpuMs === undefined || trial.gpuMs === null) {
      failInput('MISSING_GPU_TIMING', `${id}: missing per-frame gpuMs array; never infer GPU from CPU`);
    }
    const gpuCheck =
      trial.gpuMs === undefined || trial.gpuMs === null
        ? { ok: false }
        : validateSampleArray(trial.gpuMs, budget.minMeasuredFrames, `${id}.gpuMs`, { requirePositive: true });
    if (!gpuCheck.ok && gpuCheck.code) failInput(gpuCheck.code, gpuCheck.message);

    const cpuCheck = validateSampleArray(trial.cpuSubmitMs, budget.minMeasuredFrames, `${id}.cpuSubmitMs`);
    if (!cpuCheck.ok) failInput(cpuCheck.code, cpuCheck.message);

    if (gpuCheck.ok && cpuCheck.ok && trial.gpuMs.length !== trial.cpuSubmitMs.length) {
      failInput(
        'SAMPLE_COUNT_MISMATCH',
        `${id}: gpuMs (${trial.gpuMs.length}) and cpuSubmitMs (${trial.cpuSubmitMs.length}) lengths differ`,
      );
    }

    if (trial.gpuBytes !== undefined && trial.gpuBytes !== null) {
      if (typeof trial.gpuBytes !== 'number' || !Number.isFinite(trial.gpuBytes) || trial.gpuBytes <= 0) {
        failInput('INVALID_GPU_BYTES', `${id}: gpuBytes must be a finite positive number`);
      } else {
        maxGpuBytes = maxGpuBytes === null ? trial.gpuBytes : Math.max(maxGpuBytes, trial.gpuBytes);
      }
    }

    if (gpuCheck.ok && cpuCheck.ok) {
      for (const v of trial.gpuMs) pooledGpu.push(v);
      for (const v of trial.cpuSubmitMs) pooledCpu.push(v);
      gradedTrials.push({
        id,
        order: orderKey || null,
        warmupFrames: trial.warmupFrames,
        gpu: summarizeSamples(trial.gpuMs),
        cpuSubmit: summarizeSamples(trial.cpuSubmitMs),
        gpuBytes: trial.gpuBytes ?? timingInput.gpuBytes ?? null,
      });
    }
  }

  if (maxGpuBytes === null) {
    failInput('MISSING_GPU_BYTES', 'Missing gpuBytes measurement');
  }

  if (inputFailures.length > 0) {
    return { ok: false, invalidInput: true, failures, budget, trials: gradedTrials, summary: null };
  }

  const gpuTrialP95s = gradedTrials.map((t) => t.gpu.p95Ms);
  const gpuTrialP99s = gradedTrials.map((t) => t.gpu.p99Ms);
  const cpuTrialP95s = gradedTrials.map((t) => t.cpuSubmit.p95Ms);
  const cpuTrialP99s = gradedTrials.map((t) => t.cpuSubmit.p99Ms);

  const summary = {
    trialCount: gradedTrials.length,
    totalMeasuredFrames: pooledGpu.length,
    gpuBytes: maxGpuBytes,
    gpu: {
      medianP95Ms: median(gpuTrialP95s),
      maxTrialP95Ms: Math.max(...gpuTrialP95s),
      medianP99Ms: median(gpuTrialP99s),
      maxTrialP99Ms: Math.max(...gpuTrialP99s),
      pooledP95Ms: percentile(pooledGpu, 0.95),
      pooledP99Ms: percentile(pooledGpu, 0.99),
    },
    cpuSubmit: {
      medianP95Ms: median(cpuTrialP95s),
      maxTrialP95Ms: Math.max(...cpuTrialP95s),
      medianP99Ms: median(cpuTrialP99s),
      maxTrialP99Ms: Math.max(...cpuTrialP99s),
      pooledP95Ms: percentile(pooledCpu, 0.95),
      pooledP99Ms: percentile(pooledCpu, 0.99),
    },
  };

  if (summary.gpu.maxTrialP95Ms > budget.gpuP95MaxMs || summary.gpu.pooledP95Ms > budget.gpuP95MaxMs) {
    failBudget(
      'GPU_P95_OVER_BUDGET',
      `GPU p95 (max trial ${summary.gpu.maxTrialP95Ms.toFixed(3)} ms, pooled ${summary.gpu.pooledP95Ms.toFixed(3)} ms) exceeds <= ${budget.gpuP95MaxMs} ms`,
    );
  }
  if (summary.gpu.maxTrialP99Ms >= budget.gpuP99MaxMs || summary.gpu.pooledP99Ms >= budget.gpuP99MaxMs) {
    failBudget(
      'GPU_P99_OVER_BUDGET',
      `GPU p99 (max trial ${summary.gpu.maxTrialP99Ms.toFixed(3)} ms, pooled ${summary.gpu.pooledP99Ms.toFixed(3)} ms) violates < ${budget.gpuP99MaxMs} ms`,
    );
  }
  if (
    summary.cpuSubmit.maxTrialP95Ms > budget.cpuSubmitP95MaxMs ||
    summary.cpuSubmit.pooledP95Ms > budget.cpuSubmitP95MaxMs
  ) {
    failBudget(
      'CPU_SUBMIT_P95_OVER_BUDGET',
      `CPU submit p95 (max trial ${summary.cpuSubmit.maxTrialP95Ms.toFixed(3)} ms, pooled ${summary.cpuSubmit.pooledP95Ms.toFixed(3)} ms) exceeds <= ${budget.cpuSubmitP95MaxMs} ms`,
    );
  }
  if (
    summary.cpuSubmit.maxTrialP99Ms > budget.cpuSubmitP99MaxMs ||
    summary.cpuSubmit.pooledP99Ms > budget.cpuSubmitP99MaxMs
  ) {
    failBudget(
      'CPU_SUBMIT_P99_OVER_BUDGET',
      `CPU submit p99 (max trial ${summary.cpuSubmit.maxTrialP99Ms.toFixed(3)} ms, pooled ${summary.cpuSubmit.pooledP99Ms.toFixed(3)} ms) exceeds <= ${budget.cpuSubmitP99MaxMs} ms`,
    );
  }
  if (summary.gpuBytes >= budget.gpuBytesMax) {
    failBudget(
      'GPU_BYTES_OVER_BUDGET',
      `GPU memory ${summary.gpuBytes} bytes violates < ${budget.gpuBytesMax} bytes (1 GiB)`,
    );
  }

  return {
    ok: failures.length === 0,
    invalidInput: false,
    failures,
    budget,
    trials: gradedTrials,
    summary,
  };
}

function isNonEmptyString(value) {
  return typeof value === 'string' && value.trim().length > 0;
}

function isPlainObject(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value);
}

function hashRgbaImage(img) {
  const hash = createHash('sha256');
  hash.update(`${img.width}x${img.height}:`);
  hash.update(img.data);
  return hash.digest('hex');
}

export function evaluatePreflight(preflight, options = {}) {
  const minEvidenceAbsRgb = options.minEvidenceAbsRgb ?? DEFAULT_THRESHOLDS.minEvidenceAbsRgb;
  const minEvidenceWidth = options.minEvidenceWidth ?? MIN_EVIDENCE_DIMENSION;
  const minEvidenceHeight = options.minEvidenceHeight ?? MIN_EVIDENCE_DIMENSION;
  const requireEntryPoints = options.requireEntryPoints !== false;
  const requireTarget = options.requireTarget !== false;
  const requireEvidence = options.requireEvidence !== false;
  const nowMs = options.nowMs ?? Date.now();

  const failures = [];
  const checks = { entryPoints: [], target: null, evidence: {} };

  if (!isPlainObject(preflight)) {
    failures.push({ code: 'MISSING_PREFLIGHT', message: 'Missing preflight metadata and evidence' });
    return { ok: false, failures, checks };
  }

  // 1. Entry points freshness & integrity (real file, hash, revision, mtime)
  const entryPoints = preflight.entryPoints;
  if (requireEntryPoints && (!Array.isArray(entryPoints) || entryPoints.length === 0)) {
    failures.push({ code: 'MISSING_ENTRY_POINT', message: 'Preflight requires at least one entryPoint' });
  } else if (Array.isArray(entryPoints)) {
    for (let i = 0; i < entryPoints.length; ++i) {
      const ep = entryPoints[i];
      const name = ep?.name ?? ep?.path ?? `entryPoint[${i}]`;
      const epFailures = [];
      if (!isPlainObject(ep)) {
        epFailures.push({ code: 'INVALID_ENTRY_POINT', message: `${name}: expected entryPoint object` });
      } else {
        if (ep.stale === true) {
          epFailures.push({ code: 'STALE_ENTRY_POINT', message: `${name}: marked stale` });
        }
        const filePath = ep.resolvedPath ?? ep.path;
        if (!isNonEmptyString(filePath)) {
          epFailures.push({ code: 'MISSING_ENTRY_POINT', message: `${name}: missing entry point file path` });
        }
        if (ep.exists !== true) {
          epFailures.push({ code: 'MISSING_ENTRY_POINT', message: `${name}: entry point file does not exist` });
        }
        if (!isNonEmptyString(ep.actualSha256) || !SHA256_HEX_PATTERN.test(ep.actualSha256)) {
          epFailures.push({ code: 'MISSING_ENTRY_POINT', message: `${name}: missing valid actualSha256 file hash` });
        }
        if (ep.expectedSha256 !== undefined) {
          if (!isNonEmptyString(ep.expectedSha256) || !SHA256_HEX_PATTERN.test(ep.expectedSha256)) {
            epFailures.push({ code: 'INVALID_ENTRY_POINT', message: `${name}: expectedSha256 must be a 64-hex SHA-256` });
          } else if (
            isNonEmptyString(ep.actualSha256) &&
            ep.actualSha256.toLowerCase() !== ep.expectedSha256.toLowerCase()
          ) {
            epFailures.push({
              code: 'STALE_ENTRY_POINT',
              message: `${name}: sha256 mismatch (expected ${ep.expectedSha256}, got ${ep.actualSha256})`,
            });
          }
        }
        if (!isNonEmptyString(ep.expectedRevision) || !isNonEmptyString(ep.actualRevision)) {
          epFailures.push({
            code: 'MISSING_ENTRY_POINT',
            message: `${name}: expectedRevision and actualRevision are required`,
          });
        } else if (ep.actualRevision !== ep.expectedRevision) {
          epFailures.push({
            code: 'STALE_ENTRY_POINT',
            message: `${name}: revision mismatch (expected ${ep.expectedRevision}, got ${ep.actualRevision})`,
          });
        }
        if (typeof ep.mtimeMs !== 'number' || !Number.isFinite(ep.mtimeMs) || ep.mtimeMs <= 0) {
          epFailures.push({ code: 'MISSING_ENTRY_POINT', message: `${name}: missing valid file mtimeMs` });
        } else {
          if (ep.sourceMaxMtimeMs !== undefined) {
            if (typeof ep.sourceMaxMtimeMs !== 'number' || !Number.isFinite(ep.sourceMaxMtimeMs)) {
              epFailures.push({ code: 'INVALID_ENTRY_POINT', message: `${name}: invalid sourceMaxMtimeMs` });
            } else if (ep.mtimeMs < ep.sourceMaxMtimeMs) {
              epFailures.push({
                code: 'STALE_ENTRY_POINT',
                message: `${name}: entry point mtime (${ep.mtimeMs}) is older than source (${ep.sourceMaxMtimeMs})`,
              });
            }
          }
          if (typeof ep.maxAgeMs === 'number' && nowMs - ep.mtimeMs > ep.maxAgeMs) {
            epFailures.push({
              code: 'STALE_ENTRY_POINT',
              message: `${name}: entry point age exceeds maxAgeMs (${ep.maxAgeMs})`,
            });
          }
        }
      }
      checks.entryPoints.push({ name, ok: epFailures.length === 0, failures: epFailures });
      failures.push(...epFailures);
    }
  }

  // 2. Target validation (require concrete hardware adapter, expected, and actual target)
  const target = preflight.target;
  if (requireTarget && !isPlainObject(target)) {
    failures.push({ code: 'MISSING_TARGET', message: 'Preflight requires target metadata' });
  } else if (isPlainObject(target)) {
    const targetFailures = [];
    if (target.stale === true) {
      targetFailures.push({ code: 'STALE_TARGET', message: 'Target is marked stale' });
    }
    const adapterType = isNonEmptyString(target.adapterType) ? target.adapterType.trim().toLowerCase() : '';
    if (!adapterType) {
      targetFailures.push({ code: 'INVALID_TARGET', message: 'Missing target adapterType' });
    } else if (!target.allowSoftwareAdapter && (target.isFallbackAdapter === true || adapterType !== 'hardware')) {
      targetFailures.push({
        code: 'INVALID_TARGET',
        message: `Refusing non-hardware/fallback adapter target "${target.adapterType}" for hardware measurement`,
      });
    }
    if (target.expectedRevision !== undefined && target.actualRevision !== target.expectedRevision) {
      targetFailures.push({
        code: 'STALE_TARGET',
        message: `Target revision mismatch (expected ${target.expectedRevision}, got ${target.actualRevision})`,
      });
    }
    const expected = isPlainObject(target.expected) ? target.expected : null;
    const actual = isPlainObject(target.actual) ? target.actual : null;
    if (!expected || Object.keys(expected).length === 0) {
      targetFailures.push({ code: 'MISSING_TARGET', message: 'Preflight requires non-empty target.expected' });
    }
    if (!actual || Object.keys(actual).length === 0) {
      targetFailures.push({ code: 'MISSING_TARGET', message: 'Preflight requires non-empty target.actual' });
    }
    if (expected && actual) {
      for (const field of ['backend', 'quality']) {
        if (!isNonEmptyString(expected[field])) {
          targetFailures.push({ code: 'INVALID_TARGET', message: `Target expected.${field} must be a non-empty string` });
        }
        if (!isNonEmptyString(actual[field])) {
          targetFailures.push({ code: 'INVALID_TARGET', message: `Target actual.${field} must be a non-empty string` });
        }
      }
      if (
        (actual.width !== undefined && (!Number.isSafeInteger(actual.width) || actual.width <= 0)) ||
        (actual.height !== undefined && (!Number.isSafeInteger(actual.height) || actual.height <= 0))
      ) {
        targetFailures.push({ code: 'INVALID_TARGET', message: 'Target actual width/height must be positive integers' });
      }
      for (const [key, expectedVal] of Object.entries(expected)) {
        if (expectedVal === undefined || expectedVal === null || expectedVal === '') {
          targetFailures.push({ code: 'INVALID_TARGET', message: `Target expected.${key} must not be empty` });
        } else if (actual[key] !== expectedVal) {
          targetFailures.push({
            code: 'TARGET_MISMATCH',
            message: `Target "${key}" mismatch (expected ${JSON.stringify(expectedVal)}, got ${JSON.stringify(actual[key])})`,
          });
        }
      }
    }
    checks.target = { ok: targetFailures.length === 0, failures: targetFailures };
    failures.push(...targetFailures);
  }

  // 3. Camera, tick, and feature-off sensitive frame evidence (distinct, non-trivial captures)
  const evidence = preflight.evidence;
  const requiredProbes = [
    ['camera', 'before', 'after', 'CAMERA_INSENSITIVE'],
    ['tick', 'before', 'after', 'TICK_INSENSITIVE'],
    ['featureOff', 'enabled', 'disabled', 'FEATURE_OFF_INSENSITIVE'],
  ];
  const expectedWidth =
    Number.isSafeInteger(target?.actual?.width) && target.actual.width > 0 ? target.actual.width : null;
  const expectedHeight =
    Number.isSafeInteger(target?.actual?.height) && target.actual.height > 0 ? target.actual.height : null;

  if (requireEvidence && !isPlainObject(evidence)) {
    failures.push({
      code: 'MISSING_EVIDENCE',
      message: 'Preflight requires camera, tick, and featureOff sensitive frame evidence',
    });
  } else if (isPlainObject(evidence)) {
    const seenPairHashes = new Map();
    const seenResponseHashes = new Map();
    const seenResponsePaths = new Map();

    for (const [probeName, keyA, keyB, failCode] of requiredProbes) {
      const probe = evidence[probeName];
      if (!isPlainObject(probe) || !probe[keyA] || !probe[keyB]) {
        const msg = `Missing ${probeName} sensitivity evidence (${keyA}/${keyB})`;
        checks.evidence[probeName] = { ok: false, code: 'MISSING_EVIDENCE', message: msg };
        failures.push({ code: 'MISSING_EVIDENCE', message: msg });
        continue;
      }
      const imgA = probe[keyA];
      const imgB = probe[keyB];
      if (imgA.error || imgB.error) {
        const msg = `${probeName} evidence load failed: ${imgA.error || imgB.error}`;
        checks.evidence[probeName] = { ok: false, code: 'INVALID_EVIDENCE', message: msg };
        failures.push({ code: 'INVALID_EVIDENCE', message: msg });
        continue;
      }
      if (imgA.path && imgB.path && resolve(imgA.path) === resolve(imgB.path)) {
        const msg = `${probeName} evidence compares identical path (${imgA.path})`;
        checks.evidence[probeName] = { ok: false, code: failCode, message: msg };
        failures.push({ code: failCode, message: msg });
        continue;
      }
      if (imgA.data && imgB.data && imgA.data === imgB.data) {
        const msg = `${probeName} evidence reuses the exact same buffer`;
        checks.evidence[probeName] = { ok: false, code: failCode, message: msg };
        failures.push({ code: failCode, message: msg });
        continue;
      }
      let diff;
      try {
        diff = compareRgbaBuffers(imgA, imgB);
      } catch (error) {
        const msg = `${probeName} evidence invalid: ${error.message}`;
        checks.evidence[probeName] = { ok: false, code: 'INVALID_EVIDENCE', message: msg };
        failures.push({ code: 'INVALID_EVIDENCE', message: msg });
        continue;
      }
      if (diff.width < minEvidenceWidth || diff.height < minEvidenceHeight) {
        const msg = `${probeName} evidence ${diff.width}x${diff.height} is below minimum ${minEvidenceWidth}x${minEvidenceHeight}`;
        checks.evidence[probeName] = { ok: false, code: 'INVALID_EVIDENCE', message: msg };
        failures.push({ code: 'INVALID_EVIDENCE', message: msg });
        continue;
      }
      if (
        expectedWidth !== null &&
        expectedHeight !== null &&
        (diff.width !== expectedWidth || diff.height !== expectedHeight)
      ) {
        const msg = `${probeName} evidence ${diff.width}x${diff.height} does not match target ${expectedWidth}x${expectedHeight}`;
        checks.evidence[probeName] = { ok: false, code: 'INVALID_EVIDENCE', message: msg };
        failures.push({ code: 'INVALID_EVIDENCE', message: msg });
        continue;
      }

      const hashA = hashRgbaImage(imgA);
      const hashB = hashRgbaImage(imgB);
      const pairKey = hashA < hashB ? `${hashA}:${hashB}` : `${hashB}:${hashA}`;
      const responsePath = imgB.path ? resolve(imgB.path) : null;
      if (seenPairHashes.has(pairKey)) {
        const msg = `${probeName} evidence repeats the same image pair as ${seenPairHashes.get(pairKey)}`;
        checks.evidence[probeName] = { ok: false, code: 'REPEATED_EVIDENCE', message: msg };
        failures.push({ code: 'REPEATED_EVIDENCE', message: msg });
        continue;
      }
      if (seenResponseHashes.has(hashB)) {
        const msg = `${probeName}.${keyB} repeats the same frame content as ${seenResponseHashes.get(hashB)}`;
        checks.evidence[probeName] = { ok: false, code: 'REPEATED_EVIDENCE', message: msg };
        failures.push({ code: 'REPEATED_EVIDENCE', message: msg });
        continue;
      }
      if (responsePath && seenResponsePaths.has(responsePath)) {
        const msg = `${probeName}.${keyB} reuses the same file path as ${seenResponsePaths.get(responsePath)}`;
        checks.evidence[probeName] = { ok: false, code: 'REPEATED_EVIDENCE', message: msg };
        failures.push({ code: 'REPEATED_EVIDENCE', message: msg });
        continue;
      }
      seenPairHashes.set(pairKey, probeName);
      seenResponseHashes.set(hashB, probeName);
      if (responsePath) seenResponsePaths.set(responsePath, probeName);

      const threshold = probe.minAbsRgb ?? minEvidenceAbsRgb;
      const ok = diff.maxAbsRgb >= threshold;
      checks.evidence[probeName] = {
        ok,
        maxAbsRgb: diff.maxAbsRgb,
        meanAbsRgb: diff.meanAbsRgb,
        minRequiredAbsRgb: threshold,
      };
      if (!ok) {
        failures.push({
          code: failCode,
          message: `${probeName} evidence is insensitive: maxAbsRgb=${diff.maxAbsRgb} < ${threshold}`,
        });
      }
    }
  }

  return { ok: failures.length === 0, failures, checks };
}

export function loadRgbaImage(spec, baseDir = process.cwd(), label = 'image') {
  if (!spec) {
    throw new ReviewInputError('MISSING_IMAGE', `${label}: missing image specification`);
  }
  if (spec.data instanceof Uint8Array || spec.data instanceof Uint8ClampedArray) {
    const valid = validateRgbaBuffer(spec, label);
    return { ...valid, path: spec.path ? resolve(baseDir, spec.path) : undefined };
  }
  const rawPath = typeof spec === 'string' ? spec : spec.path;
  if (typeof rawPath !== 'string' || !rawPath.trim()) {
    throw new ReviewInputError('INVALID_IMAGE', `${label}: expected path string or { path, width, height }`);
  }
  const absPath = resolve(baseDir, rawPath);
  if (!existsSync(absPath)) {
    throw new ReviewInputError('MISSING_FILE', `${label}: file not found: ${absPath}`);
  }
  const bytes = readFileSync(absPath);
  const explicitFormat = typeof spec === 'object' ? spec.format : undefined;
  const format =
    explicitFormat ?? (extname(absPath).toLowerCase() === '.png' || isPngBytes(bytes) ? 'png' : 'rgba');

  if (format === 'png') {
    const decoded = decodePngRgba(bytes, label);
    return { ...decoded, path: absPath };
  }
  if (format === 'rgba') {
    const width = typeof spec === 'object' ? spec.width : undefined;
    const height = typeof spec === 'object' ? spec.height : undefined;
    const valid = validateRgbaBuffer({ width, height, data: bytes }, label);
    return { ...valid, path: absPath };
  }
  throw new ReviewInputError('INVALID_IMAGE', `${label}: unsupported image format "${format}"`);
}

function hydratePreflightFromDisk(preflight, baseDir) {
  if (!preflight || typeof preflight !== 'object') return preflight;
  const out = { ...preflight };

  if (Array.isArray(preflight.entryPoints)) {
    out.entryPoints = preflight.entryPoints.map((ep) => {
      if (!isPlainObject(ep) || !isNonEmptyString(ep.path)) return ep;
      const absPath = resolve(baseDir, ep.path);
      let exists = false;
      let mtimeMs;
      let actualSha256;
      if (existsSync(absPath)) {
        const st = statSync(absPath);
        if (st.isFile()) {
          exists = true;
          mtimeMs = st.mtimeMs;
          actualSha256 = createHash('sha256').update(readFileSync(absPath)).digest('hex');
        }
      }
      const hydrated = { ...ep, resolvedPath: absPath, exists, mtimeMs, actualSha256 };
      if (Array.isArray(ep.sourcePaths) && ep.sourcePaths.length > 0) {
        let maxMtime = -Infinity;
        for (const src of ep.sourcePaths) {
          if (!isNonEmptyString(src)) {
            throw new ReviewInputError('INVALID_ENTRY_POINT', 'Entry point sourcePath must be a non-empty string');
          }
          const srcAbs = resolve(baseDir, src);
          if (!existsSync(srcAbs) || !statSync(srcAbs).isFile()) {
            throw new ReviewInputError('MISSING_FILE', `Entry point source path not found: ${srcAbs}`);
          }
          const m = statSync(srcAbs).mtimeMs;
          if (m > maxMtime) maxMtime = m;
        }
        if (Number.isFinite(maxMtime)) hydrated.sourceMaxMtimeMs = maxMtime;
      }
      return hydrated;
    });
  }

  if (preflight.evidence && typeof preflight.evidence === 'object') {
    const ev = {};
    for (const [probeName, keyA, keyB] of [
      ['camera', 'before', 'after'],
      ['tick', 'before', 'after'],
      ['featureOff', 'enabled', 'disabled'],
    ]) {
      const probe = preflight.evidence[probeName];
      if (!probe || typeof probe !== 'object') continue;
      ev[probeName] = { ...probe };
      if (probe[keyA]) {
        try {
          ev[probeName][keyA] = loadRgbaImage(probe[keyA], baseDir, `evidence.${probeName}.${keyA}`);
        } catch (error) {
          ev[probeName][keyA] = { error: error.message };
        }
      }
      if (probe[keyB]) {
        try {
          ev[probeName][keyB] = loadRgbaImage(probe[keyB], baseDir, `evidence.${probeName}.${keyB}`);
        } catch (error) {
          ev[probeName][keyB] = { error: error.message };
        }
      }
    }
    out.evidence = ev;
  }

  return out;
}

export function runReview(manifest, options = {}) {
  const baseDir = options.baseDir ?? process.cwd();
  const thresholds = { ...DEFAULT_THRESHOLDS, ...(manifest?.thresholds ?? {}), ...(options.thresholds ?? {}) };
  const timingBudget = { ...DEFAULT_TIMING_BUDGET, ...(manifest?.timingBudget ?? {}), ...(options.timingBudget ?? {}) };

  if (!manifest || typeof manifest !== 'object') {
    return {
      schemaVersion: SCHEMA_VERSION,
      ok: false,
      accepted: false,
      stage: 'input',
      exitCode: EXIT_CODES.INVALID_INPUT,
      failures: [{ code: 'INVALID_MANIFEST', message: 'Manifest must be a JSON object' }],
      preflight: null,
      images: [],
      motion: [],
      timing: null,
    };
  }

  // Stage 1: Fail early on preflight before accepting any measured results.
  let preflightResult = null;
  if (options.skipPreflight !== true) {
    let hydrated;
    try {
      hydrated = hydratePreflightFromDisk(manifest.preflight, baseDir);
    } catch (error) {
      return {
        schemaVersion: SCHEMA_VERSION,
        ok: false,
        accepted: false,
        stage: 'preflight',
        exitCode: error instanceof ReviewInputError ? EXIT_CODES.INVALID_INPUT : EXIT_CODES.PREFLIGHT_FAILED,
        failures: [{ code: error.code ?? 'PREFLIGHT_ERROR', message: error.message }],
        preflight: null,
        images: [],
        motion: [],
        timing: null,
      };
    }
    preflightResult = evaluatePreflight(hydrated, {
      minEvidenceAbsRgb: thresholds.minEvidenceAbsRgb,
      requireEntryPoints: options.requireEntryPoints,
      requireTarget: options.requireTarget,
      requireEvidence: options.requireEvidence,
      nowMs: options.nowMs,
    });
    if (!preflightResult.ok) {
      return {
        schemaVersion: SCHEMA_VERSION,
        ok: false,
        accepted: false,
        stage: 'preflight',
        exitCode: EXIT_CODES.PREFLIGHT_FAILED,
        failures: preflightResult.failures,
        preflight: preflightResult,
        images: [],
        motion: [],
        timing: null,
      };
    }
  }

  const failures = [];
  let hasInputError = false;
  let hasImageFailure = false;
  let hasTimingFailure = false;

  // Stage 2: Image pairs
  const imageReports = [];
  const seenImageIds = new Set();
  const seenImagePairs = new Set();
  const imageSpecs = Array.isArray(manifest.images) ? manifest.images : [];

  for (let i = 0; i < imageSpecs.length; ++i) {
    const pair = imageSpecs[i];
    const id = pair?.id ?? `pair-${i + 1}`;
    if (seenImageIds.has(id)) {
      hasInputError = true;
      failures.push({ code: 'REPEATED_PAIR', message: `Duplicate image pair id "${id}"` });
      continue;
    }
    seenImageIds.add(id);

    try {
      const refImg = loadRgbaImage(pair?.reference, baseDir, `${id}.reference`);
      const candImg = loadRgbaImage(pair?.candidate, baseDir, `${id}.candidate`);

      if (refImg.path && candImg.path) {
        if (refImg.path === candImg.path) {
          throw new ReviewInputError('REPEATED_PAIR', `${id}: reference and candidate point to the same file`);
        }
        const pairKey = `${refImg.path}\0${candImg.path}`;
        if (seenImagePairs.has(pairKey)) {
          throw new ReviewInputError('REPEATED_PAIR', `${id}: repeated reference/candidate pair`);
        }
        seenImagePairs.add(pairKey);
      } else if (refImg.data === candImg.data) {
        throw new ReviewInputError('REPEATED_PAIR', `${id}: reference and candidate reuse the same buffer`);
      }

      const metrics = compareRgbaBuffers(refImg, candImg, { colorSpace: pair?.colorSpace ?? manifest.colorSpace });
      const pairThresholds = { ...thresholds, ...(pair?.thresholds ?? {}) };
      const pairFailures = [];
      if (metrics.maxAbsRgb > pairThresholds.maxAbsRgb) {
        pairFailures.push({
          code: 'IMAGE_MAX_ERROR_EXCEEDED',
          message: `${id}: maxAbsRgb ${metrics.maxAbsRgb} > ${pairThresholds.maxAbsRgb} at (${metrics.worstCoordinate.x}, ${metrics.worstCoordinate.y})`,
        });
      }
      if (metrics.p95AbsRgb > pairThresholds.p95AbsRgb) {
        pairFailures.push({
          code: 'IMAGE_P95_ERROR_EXCEEDED',
          message: `${id}: p95AbsRgb ${metrics.p95AbsRgb} > ${pairThresholds.p95AbsRgb}`,
        });
      }
      if (metrics.linearPsnrDb < pairThresholds.minLinearPsnrDb) {
        pairFailures.push({
          code: 'IMAGE_PSNR_BELOW_THRESHOLD',
          message: `${id}: linearPsnrDb ${metrics.linearPsnrDb.toFixed(2)} dB < ${pairThresholds.minLinearPsnrDb} dB`,
        });
      }
      if (pairFailures.length > 0) {
        hasImageFailure = true;
        failures.push(...pairFailures);
      }
      imageReports.push({ id, ok: pairFailures.length === 0, metrics, failures: pairFailures });
    } catch (error) {
      hasInputError = true;
      const failure = { code: error.code ?? 'INVALID_IMAGE', message: error.message };
      failures.push(failure);
      imageReports.push({ id, ok: false, metrics: null, failures: [failure] });
    }
  }

  // Stage 3: Motion sequences (signed temporal difference error across a movement)
  const motionReports = [];
  const seenMotionIds = new Set();
  const motionSpecs = Array.isArray(manifest.motion) ? manifest.motion : [];

  for (let i = 0; i < motionSpecs.length; ++i) {
    const seq = motionSpecs[i];
    const id = seq?.id ?? `motion-${i + 1}`;
    if (seenMotionIds.has(id)) {
      hasInputError = true;
      failures.push({ code: 'REPEATED_PAIR', message: `Duplicate motion sequence id "${id}"` });
      continue;
    }
    seenMotionIds.add(id);

    try {
      if (!Array.isArray(seq?.reference) || !Array.isArray(seq?.candidate)) {
        throw new ReviewInputError('MISSING_SAMPLES', `${id}: motion sequence requires reference and candidate arrays`);
      }
      const refFrames = seq.reference.map((f, idx) => loadRgbaImage(f, baseDir, `${id}.reference[${idx}]`));
      const candFrames = seq.candidate.map((f, idx) => loadRgbaImage(f, baseDir, `${id}.candidate[${idx}]`));
      for (let t = 0; t < Math.min(refFrames.length, candFrames.length); ++t) {
        if (refFrames[t].path && candFrames[t].path && refFrames[t].path === candFrames[t].path) {
          throw new ReviewInputError('REPEATED_PAIR', `${id}[${t}]: reference and candidate point to the same file`);
        }
        if (t > 0 && refFrames[t].path && refFrames[t - 1].path && refFrames[t].path === refFrames[t - 1].path) {
          throw new ReviewInputError('REPEATED_MOTION_FRAME', `${id}: reference frame ${t} repeats frame ${t - 1}`);
        }
        if (t > 0 && candFrames[t].path && candFrames[t - 1].path && candFrames[t].path === candFrames[t - 1].path) {
          throw new ReviewInputError('REPEATED_MOTION_FRAME', `${id}: candidate frame ${t} repeats frame ${t - 1}`);
        }
      }

      const metrics = compareMotionSequence(refFrames, candFrames, {
        colorSpace: seq?.colorSpace ?? manifest.colorSpace,
        rejectRepeatedFrames: seq?.rejectRepeatedFrames !== false,
      });
      const seqThresholds = { ...thresholds, ...(seq?.thresholds ?? {}) };
      const seqFailures = [];
      if (metrics.maxAbsRgb > seqThresholds.maxAbsRgb) {
        seqFailures.push({
          code: 'MOTION_IMAGE_MAX_ERROR_EXCEEDED',
          message: `${id}: maxAbsRgb ${metrics.maxAbsRgb} > ${seqThresholds.maxAbsRgb}`,
        });
      }
      if (metrics.worstP95AbsRgb > seqThresholds.p95AbsRgb) {
        seqFailures.push({
          code: 'MOTION_IMAGE_P95_ERROR_EXCEEDED',
          message: `${id}: worstP95AbsRgb ${metrics.worstP95AbsRgb} > ${seqThresholds.p95AbsRgb}`,
        });
      }
      if (metrics.minLinearPsnrDb < seqThresholds.minLinearPsnrDb) {
        seqFailures.push({
          code: 'MOTION_PSNR_BELOW_THRESHOLD',
          message: `${id}: minLinearPsnrDb ${metrics.minLinearPsnrDb.toFixed(2)} dB < ${seqThresholds.minLinearPsnrDb} dB`,
        });
      }
      if (metrics.maxTemporalAbsError > seqThresholds.maxTemporalAbsError) {
        seqFailures.push({
          code: 'TEMPORAL_MAX_ERROR_EXCEEDED',
          message: `${id}: maxTemporalAbsError ${metrics.maxTemporalAbsError} (signed ${metrics.worstSignedTemporalError}) > ${seqThresholds.maxTemporalAbsError}`,
        });
      }
      if (metrics.worstP95TemporalAbsError > seqThresholds.p95TemporalAbsError) {
        seqFailures.push({
          code: 'TEMPORAL_P95_ERROR_EXCEEDED',
          message: `${id}: p95TemporalAbsError ${metrics.worstP95TemporalAbsError} > ${seqThresholds.p95TemporalAbsError}`,
        });
      }
      if (seqFailures.length > 0) {
        hasImageFailure = true;
        failures.push(...seqFailures);
      }
      motionReports.push({ id, ok: seqFailures.length === 0, metrics, failures: seqFailures });
    } catch (error) {
      hasInputError = true;
      const failure = { code: error.code ?? 'INVALID_MOTION', message: error.message };
      failures.push(failure);
      motionReports.push({ id, ok: false, metrics: null, failures: [failure] });
    }
  }

  // Stage 4: Timing grading
  let timingReport = null;
  if (manifest.timing !== undefined && manifest.timing !== null) {
    timingReport = gradeTiming(manifest.timing, timingBudget);
    if (!timingReport.ok) {
      if (timingReport.invalidInput) hasInputError = true;
      else hasTimingFailure = true;
      failures.push(...timingReport.failures);
    }
  }

  if (imageSpecs.length === 0 && motionSpecs.length === 0 && !timingReport) {
    hasInputError = true;
    failures.push({ code: 'MISSING_SAMPLES', message: 'Manifest contains no images, motion sequences, or timing data' });
  }

  let exitCode = EXIT_CODES.PASS;
  let stage = 'complete';
  if (hasInputError) {
    exitCode = EXIT_CODES.INVALID_INPUT;
    stage = 'input';
  } else if (hasImageFailure && hasTimingFailure) {
    exitCode = EXIT_CODES.MULTIPLE_FAILURES;
    stage = 'review';
  } else if (hasImageFailure) {
    exitCode = EXIT_CODES.IMAGE_FAILED;
    stage = 'images';
  } else if (hasTimingFailure) {
    exitCode = EXIT_CODES.TIMING_FAILED;
    stage = 'timing';
  }

  return {
    schemaVersion: SCHEMA_VERSION,
    ok: exitCode === EXIT_CODES.PASS,
    accepted: exitCode === EXIT_CODES.PASS,
    stage,
    exitCode,
    failures,
    preflight: preflightResult,
    images: imageReports,
    motion: motionReports,
    timing: timingReport,
  };
}

const USAGE = `Usage:
  node examples/model-viewer/review.mjs <manifest.json> [--out <report.json>] [--compact]
  node examples/model-viewer/review.mjs review <manifest.json> [--out <report.json>] [--compact]
  node examples/model-viewer/review.mjs compare <ref> <cand> [--width W --height H] [--max-err N] [--p95-err N] [--min-psnr DB] [--compact]
  node examples/model-viewer/review.mjs timing <timing.json> [--out <report.json>] [--compact]

Exit codes:
  0  Pass
  2  CLI usage error
  3  Invalid input, size mismatch, repeated pair, or missing/inferred samples
  4  Preflight failed (stale entry point, stale/mismatched target, or insensitive evidence)
  5  Image or temporal comparison failed
  6  Timing or GPU memory budget failed
  7  Both image and timing checks failed`;

function readJsonFile(filePath, label) {
  const abs = resolve(filePath);
  if (!existsSync(abs)) {
    throw new ReviewInputError('MISSING_FILE', `${label}: file not found: ${abs}`);
  }
  try {
    return { data: JSON.parse(readFileSync(abs, 'utf8')), absPath: abs };
  } catch (error) {
    throw new ReviewInputError('INVALID_JSON', `${label}: failed to parse JSON (${error.message})`);
  }
}

function parseNumberFlag(argv, i, flag) {
  if (i + 1 >= argv.length) throw new Error(`Missing value for ${flag}`);
  const val = Number(argv[i + 1]);
  if (!Number.isFinite(val)) throw new Error(`Invalid numeric value for ${flag}: ${argv[i + 1]}`);
  return val;
}

export function runCli(argv) {
  if (argv.length === 0 || argv.includes('--help') || argv.includes('-h')) {
    console.log(USAGE);
    return EXIT_CODES.PASS;
  }

  const first = argv[0];
  let mode = 'review';
  let args = argv;
  if (first === 'review' || first === 'compare' || first === 'timing') {
    mode = first;
    args = argv.slice(1);
  }

  let outPath = null;
  let compact = false;
  const numericFlags = {
    '--width': undefined,
    '--height': undefined,
    '--max-err': DEFAULT_THRESHOLDS.maxAbsRgb,
    '--p95-err': DEFAULT_THRESHOLDS.p95AbsRgb,
    '--min-psnr': DEFAULT_THRESHOLDS.minLinearPsnrDb,
  };
  const positional = [];

  for (let i = 0; i < args.length; ++i) {
    const arg = args[i];
    if (arg === '--compact') {
      compact = true;
    } else if (arg === '--out') {
      if (i + 1 >= args.length) {
        console.error(`Missing value for --out\n\n${USAGE}`);
        return EXIT_CODES.USAGE_ERROR;
      }
      outPath = args[++i];
    } else if (Object.hasOwn(numericFlags, arg)) {
      try {
        numericFlags[arg] = parseNumberFlag(args, i, arg);
        i++;
      } catch (error) {
        console.error(`${error.message}\n\n${USAGE}`);
        return EXIT_CODES.USAGE_ERROR;
      }
    } else if (arg.startsWith('-')) {
      console.error(`Unknown option "${arg}"\n\n${USAGE}`);
      return EXIT_CODES.USAGE_ERROR;
    } else {
      positional.push(arg);
    }
  }
  const width = numericFlags['--width'];
  const height = numericFlags['--height'];
  const maxErr = numericFlags['--max-err'];
  const p95Err = numericFlags['--p95-err'];
  const minPsnr = numericFlags['--min-psnr'];

  let report;
  try {
    if (mode === 'review') {
      if (positional.length !== 1) {
        console.error(`Expected <manifest.json>\n\n${USAGE}`);
        return EXIT_CODES.USAGE_ERROR;
      }
      const { data, absPath } = readJsonFile(positional[0], 'manifest');
      report = runReview(data, { baseDir: dirname(absPath) });
    } else if (mode === 'timing') {
      if (positional.length !== 1) {
        console.error(`Expected <timing.json>\n\n${USAGE}`);
        return EXIT_CODES.USAGE_ERROR;
      }
      const { data } = readJsonFile(positional[0], 'timing');
      const timing = gradeTiming(data.timing ?? data, data.timingBudget ?? {});
      const exitCode = timing.ok
        ? EXIT_CODES.PASS
        : timing.invalidInput
          ? EXIT_CODES.INVALID_INPUT
          : EXIT_CODES.TIMING_FAILED;
      report = {
        schemaVersion: SCHEMA_VERSION,
        ok: timing.ok,
        accepted: timing.ok,
        stage: timing.ok ? 'complete' : timing.invalidInput ? 'input' : 'timing',
        exitCode,
        failures: timing.failures,
        timing,
      };
    } else {
      if (positional.length !== 2) {
        console.error(`Expected <ref> <cand>\n\n${USAGE}`);
        return EXIT_CODES.USAGE_ERROR;
      }
      const hasSize = width !== undefined || height !== undefined;
      const refSpec = hasSize ? { path: positional[0], width, height } : { path: positional[0] };
      const candSpec = hasSize ? { path: positional[1], width, height } : { path: positional[1] };
      report = runReview(
        {
          images: [{ id: 'compare', reference: refSpec, candidate: candSpec }],
          thresholds: { maxAbsRgb: maxErr, p95AbsRgb: p95Err, minLinearPsnrDb: minPsnr },
        },
        { skipPreflight: true },
      );
    }
  } catch (error) {
    report = {
      schemaVersion: SCHEMA_VERSION,
      ok: false,
      accepted: false,
      stage: 'input',
      exitCode: EXIT_CODES.INVALID_INPUT,
      failures: [{ code: error.code ?? 'INVALID_INPUT', message: error.message }],
    };
  }

  const json = JSON.stringify(report, null, compact ? 0 : 2);
  if (outPath) {
    const resolvedOut = resolve(outPath);
    mkdirSync(dirname(resolvedOut), { recursive: true });
    writeFileSync(resolvedOut, `${json}\n`, 'utf8');
  }
  console.log(json);
  return report.exitCode;
}

if (import.meta.main) {
  process.exitCode = runCli(process.argv.slice(2));
}
