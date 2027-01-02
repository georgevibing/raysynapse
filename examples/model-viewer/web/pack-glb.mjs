// Bounded browser-native glTF 2.0 binary (.glb) to RaySynapse SCENE001 packer.
// Zero external dependencies, zero network access, matches raysynapse/assets/pack.cpp
// and raysynapse/assets/pack.mjs wire layout.

import {
  buildImportReportFromError,
  checkMaterialAlpha,
  readMaterialFactors,
  checkTextureSampler,
  createCameraError,
  formatCameraOmittedMessage,
  formatImportReportText,
  formatImportSummary,
  inspectGlb,
  readGlbContainer,
  REPORT_LIMITS,
  SUPPORTED_EXTENSIONS as extensionNames,
  validateGltfCamera,
} from './import-report.mjs';
import { extractCamera } from './glb-camera.mjs';
// A byte copy of raysynapse/assets/lobes.mjs. pack-glb.test.mjs keeps them identical.
import { coatSection, gltfLobes, gltfWetting, LOBE_EXTENSIONS, lobeSection, lobeTextures, wettingSection } from './lobes.mjs';
import { TOOL_REVISION } from './tool-revision.mjs';

export { buildImportReportFromError, formatImportReportText, formatImportSummary, inspectGlb };

const SCENE_MAGIC = new Uint8Array([0x53, 0x43, 0x45, 0x4e, 0x45, 0x30, 0x30, 0x32]); // 'SCENE002'
const SCENE_VERSION = 2;
const VIEWER_TOOL_REVISION = TOOL_REVISION;
const FORMAT_RGBA8 = 0;
const FORMAT_SRGB8 = 1;

const MAX_GLB_BYTES = REPORT_LIMITS.maxGlbBytes;
const MAX_NODES = REPORT_LIMITS.maxNodes;
const MAX_DRAWS = REPORT_LIMITS.maxDraws;
const MAX_MATERIALS = REPORT_LIMITS.maxMaterials;
const MAX_TEXTURES = REPORT_LIMITS.maxTextures;
const MAX_VERTICES = REPORT_LIMITS.maxVertices;
const MAX_INDICES = REPORT_LIMITS.maxIndices;
const MAX_DRAWN_INDICES = REPORT_LIMITS.maxDrawnIndices;
const MAX_ACCESSOR_ELEMENTS = 6_000_000;
const MAX_DECODED_GEOMETRY_BYTES = 160 * 1024 * 1024;
const MAX_IMAGE_DIM = REPORT_LIMITS.maxImageDim;
const MAX_IMAGE_PIXELS = REPORT_LIMITS.maxImagePixels;
const MAX_TOTAL_TEXTURE_BYTES = REPORT_LIMITS.maxTotalTextureBytes;
const MAX_PACK_BYTES = REPORT_LIMITS.maxPackBytes;
const MAX_NAME_BYTES = 4096;
const MAX_NODE_DEPTH = REPORT_LIMITS.maxNodeDepth;

const COMPONENT_BYTES = new Map([
  [5120, 1], // BYTE
  [5121, 1], // UNSIGNED_BYTE
  [5122, 2], // SHORT
  [5123, 2], // UNSIGNED_SHORT
  [5125, 4], // UNSIGNED_INT
  [5126, 4], // FLOAT
]);

const TYPE_COMPONENTS = new Map([
  ['SCALAR', 1],
  ['VEC2', 2],
  ['VEC3', 3],
  ['VEC4', 4],
  ['MAT2', 4],
  ['MAT3', 9],
  ['MAT4', 16],
]);

const SUPPORTED_EXTENSIONS = new Set(extensionNames);

const MODE_TRIANGLES = 4;
const MODE_TRIANGLE_STRIP = 5;
const MODE_TRIANGLE_FAN = 6;

const IS_LITTLE_ENDIAN = new Uint8Array(new Uint16Array([1]).buffer)[0] === 1;
const textEncoder = new TextEncoder();

// Precomputed sRGB <-> linear lookup tables matching raysynapse/assets/textures.mjs.
const SRGB_TO_LINEAR = Float32Array.from({ length: 256 }, (_, i) => {
  const x = i / 255;
  return x <= 0.04045 ? x / 12.92 : ((x + 0.055) / 1.055) ** 2.4;
});

const LINEAR_TO_SRGB = Uint8ClampedArray.from({ length: 65536 }, (_, i) => {
  const x = i / 65535;
  return 255 * (x <= 0.0031308 ? x * 12.92 : 1.055 * x ** (1 / 2.4) - 0.055);
});

function isPlainObject(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value);
}

function isNonNegInt(value) {
  return Number.isSafeInteger(value) && value >= 0;
}

function isPosInt(value) {
  return Number.isSafeInteger(value) && value > 0;
}

function isFiniteF32(value) {
  return typeof value === 'number' && Number.isFinite(value) && Number.isFinite(Math.fround(value));
}

function encodeName(raw, fallback) {
  const text = typeof raw === 'string' && raw.length > 0 ? raw : fallback;
  let bytes = textEncoder.encode(text);
  if (bytes.byteLength === 0) bytes = textEncoder.encode(fallback);
  if (bytes.byteLength > MAX_NAME_BYTES) {
    let end = MAX_NAME_BYTES;
    while (end > 0 && (bytes[end] & 0xc0) === 0x80) end--;
    bytes = end > 0 ? bytes.subarray(0, end) : textEncoder.encode(fallback);
  }
  return bytes;
}

function det3x3(m) {
  return (
    m[0] * (m[5] * m[10] - m[6] * m[9]) -
    m[4] * (m[1] * m[10] - m[2] * m[9]) +
    m[8] * (m[1] * m[6] - m[2] * m[5])
  );
}

function isAffineF32(m) {
  if (m.length !== 16) return false;
  if (m[3] !== 0 || m[7] !== 0 || m[11] !== 0 || m[15] !== 1) return false;
  for (let i = 0; i < 16; i++) {
    if (!Number.isFinite(m[i])) return false;
  }
  const det = det3x3(m);
  const detF32 = Math.fround(det);
  return Number.isFinite(detF32) && Math.abs(det) > 1e-12 && Math.abs(detF32) > 1e-12;
}

function mulMat4F32(parent, local) {
  const m = new Float32Array(16);
  for (let i = 0; i < 16; ++i) {
    const r = i % 4;
    const c = i - r;
    m[i] =
      parent[r] * local[c] +
      parent[r + 4] * local[c + 1] +
      parent[r + 8] * local[c + 2] +
      parent[r + 12] * local[c + 3];
  }
  return m;
}

function composeTRS(translation, rotation, scale) {
  const [tx, ty, tz] = translation;
  const [rx, ry, rz, rw] = rotation;
  const [sx, sy, sz] = scale;
  const invLen = 1 / Math.hypot(rx, ry, rz, rw);
  const qx = rx * invLen;
  const qy = ry * invLen;
  const qz = rz * invLen;
  const qw = rw * invLen;

  const x2 = qx + qx;
  const y2 = qy + qy;
  const z2 = qz + qz;
  const xx = qx * x2;
  const xy = qx * y2;
  const xz = qx * z2;
  const yy = qy * y2;
  const yz = qy * z2;
  const zz = qz * z2;
  const wx = qw * x2;
  const wy = qw * y2;
  const wz = qw * z2;

  return new Float32Array([
    (1 - (yy + zz)) * sx,
    (xy + wz) * sx,
    (xz - wy) * sx,
    0,
    (xy - wz) * sy,
    (1 - (xx + zz)) * sy,
    (yz + wx) * sy,
    0,
    (xz + wy) * sz,
    (yz - wx) * sz,
    (1 - (xx + yy)) * sz,
    0,
    tx,
    ty,
    tz,
    1,
  ]);
}

function parseNodeMatrix(node, label) {
  const { matrix, translation, rotation, scale } = node;
  if (matrix !== undefined) {
    if (translation !== undefined || rotation !== undefined || scale !== undefined) {
      throw new Error(`Node "${label}" cannot specify both matrix and TRS properties`);
    }
    if (!Array.isArray(matrix) || matrix.length !== 16 || !matrix.every(isFiniteF32)) {
      throw new Error(`Node "${label}" has invalid matrix`);
    }
    if (matrix[3] !== 0 || matrix[7] !== 0 || matrix[11] !== 0 || matrix[15] !== 1) {
      throw new Error(`Node "${label}" has non-affine matrix`);
    }
    const m = new Float32Array(matrix);
    m[3] = 0;
    m[7] = 0;
    m[11] = 0;
    m[15] = 1;
    if (!isAffineF32(m)) {
      throw new Error(`Node "${label}" has singular or invalid matrix`);
    }
    return m;
  }

  let t = [0, 0, 0];
  if (translation !== undefined) {
    if (
      !Array.isArray(translation) ||
      translation.length !== 3 ||
      !translation.every(isFiniteF32)
    ) {
      throw new Error(`Node "${label}" has invalid translation`);
    }
    t = translation;
  }

  let r = [0, 0, 0, 1];
  if (rotation !== undefined) {
    if (!Array.isArray(rotation) || rotation.length !== 4 || !rotation.every(isFiniteF32)) {
      throw new Error(`Node "${label}" has invalid rotation`);
    }
    const qLen = Math.hypot(rotation[0], rotation[1], rotation[2], rotation[3]);
    if (!Number.isFinite(qLen) || Math.abs(qLen - 1) > 1e-3) {
      throw new Error(`Node "${label}" has non-unit rotation quaternion`);
    }
    r = rotation;
  }

  let s = [1, 1, 1];
  if (scale !== undefined) {
    if (!Array.isArray(scale) || scale.length !== 3 || !scale.every(isFiniteF32)) {
      throw new Error(`Node "${label}" has invalid scale`);
    }
    s = scale;
  }

  const m = composeTRS(t, r, s);
  if (!isAffineF32(m)) {
    throw new Error(`Node "${label}" has singular or invalid transform`);
  }
  return m;
}

function decodeDataUri(uri, allowedMimes) {
  if (typeof uri !== 'string') {
    throw new Error('Invalid URI value');
  }
  if (!uri.startsWith('data:')) {
    throw new Error('External URIs are not allowed in self-contained GLB files');
  }
  const comma = uri.indexOf(',');
  if (comma < 0) {
    throw new Error('Malformed data URI');
  }
  const meta = uri.slice(5, comma);
  if (!meta.endsWith(';base64')) {
    throw new Error('Only base64 data URIs are supported');
  }
  const mime = meta.slice(0, -7).toLowerCase();
  if (allowedMimes && !allowedMimes.has(mime)) {
    throw new Error(`Unsupported data URI MIME type: ${mime || '(empty)'}`);
  }
  const b64 = uri.slice(comma + 1).replace(/\s+/g, '');
  const estimatedBytes = Math.ceil((b64.length * 3) / 4);
  if (estimatedBytes > MAX_GLB_BYTES) {
    throw new Error('Data URI payload exceeds 32 MiB limit');
  }
  if (b64.length % 4 !== 0 || !/^[A-Za-z0-9+/]*={0,2}$/.test(b64)) {
    throw new Error('Invalid base64 payload in data URI');
  }
  const decoded = globalThis.atob(b64);
  const bytes = new Uint8Array(decoded.length);
  for (let i = 0; i < decoded.length; i++) {
    bytes[i] = decoded.charCodeAt(i);
  }
  return { mime, bytes };
}

function validateAssetAndExtensions(json, warn) {
  if (!isPlainObject(json.asset) || typeof json.asset.version !== 'string') {
    throw new Error('Missing or invalid glTF asset metadata');
  }
  const majorMinor = /^(\d+)\.(\d+)$/.exec(json.asset.version);
  if (!majorMinor || Number(majorMinor[1]) !== 2) {
    throw new Error(`Unsupported glTF version "${json.asset.version}"; expected 2.x`);
  }
  if (json.asset.minVersion !== undefined) {
    if (typeof json.asset.minVersion !== 'string') {
      throw new Error('Invalid glTF asset.minVersion');
    }
    const minMatch = /^(\d+)\.(\d+)$/.exec(json.asset.minVersion);
    if (
      !minMatch ||
      Number(minMatch[1]) > 2 ||
      (Number(minMatch[1]) === 2 && Number(minMatch[2]) > 0)
    ) {
      throw new Error(`Unsupported glTF minVersion "${json.asset.minVersion}"`);
    }
  }

  const used = new Set();
  if (json.extensionsUsed !== undefined) {
    if (!Array.isArray(json.extensionsUsed)) {
      throw new Error('Invalid glTF extensionsUsed');
    }
    for (const name of json.extensionsUsed) {
      if (typeof name !== 'string' || !name) {
        throw new Error('Invalid entry in glTF extensionsUsed');
      }
      if (SUPPORTED_EXTENSIONS.has(name)) used.add(name);
      else warn(`Optional glTF extension "${name}" is not supported and will be ignored`);
    }
  }

  const required = new Set();
  if (json.extensionsRequired !== undefined) {
    if (!Array.isArray(json.extensionsRequired)) {
      throw new Error('Invalid glTF extensionsRequired');
    }
    for (const name of json.extensionsRequired) {
      if (typeof name !== 'string' || !name) {
        throw new Error('Invalid entry in glTF extensionsRequired');
      }
      if (!SUPPORTED_EXTENSIONS.has(name)) {
        throw new Error(`Unsupported required glTF extension: ${name}`);
      }
      required.add(name);
    }
  }

  if (Array.isArray(json.animations) && json.animations.length > 0) {
    warn('glTF animations are not supported by static SCENE001; importing rest pose');
  }
  if (Array.isArray(json.skins) && json.skins.length > 0) {
    warn('glTF skinning is not supported by static SCENE001; importing bind pose');
  }

  return { used, required };
}

function resolveBuffers(json, binChunk) {
  const rawBuffers = json.buffers ?? [];
  if (!Array.isArray(rawBuffers)) {
    throw new Error('Invalid glTF buffers array');
  }
  const buffers = [];
  for (let i = 0; i < rawBuffers.length; i++) {
    const buf = rawBuffers[i];
    if (!isPlainObject(buf) || !isPosInt(buf.byteLength) || buf.byteLength > MAX_GLB_BYTES) {
      throw new Error(`Invalid glTF buffer ${i}`);
    }
    if (buf.uri === undefined) {
      if (i !== 0 || binChunk === null) {
        throw new Error(`GLB buffer ${i} is missing binary chunk data`);
      }
      if (buf.byteLength > binChunk.byteLength) {
        throw new Error(
          `GLB buffer 0 declares ${buf.byteLength} bytes but BIN chunk has ${binChunk.byteLength}`,
        );
      }
      buffers.push(binChunk.subarray(0, buf.byteLength));
    } else {
      const { bytes } = decodeDataUri(
        buf.uri,
        new Set(['application/octet-stream', 'application/gltf-buffer', '']),
      );
      if (buf.byteLength > bytes.byteLength) {
        throw new Error(`Buffer ${i} data URI is smaller than declared byteLength`);
      }
      buffers.push(bytes.subarray(0, buf.byteLength));
    }
  }
  return buffers;
}

function validateBufferViews(json, buffers) {
  const rawViews = json.bufferViews ?? [];
  if (!Array.isArray(rawViews)) {
    throw new Error('Invalid glTF bufferViews array');
  }
  const views = [];
  for (let i = 0; i < rawViews.length; i++) {
    const v = rawViews[i];
    if (!isPlainObject(v)) {
      throw new Error(`Invalid glTF bufferView ${i}`);
    }
    if (v.extensions?.EXT_meshopt_compression) {
      throw new Error('EXT_meshopt_compression is not supported by the browser GLB importer');
    }
    const bufferIndex = v.buffer;
    const byteOffset = v.byteOffset ?? 0;
    const byteLength = v.byteLength;
    const byteStride = v.byteStride;
    if (
      !isNonNegInt(bufferIndex) ||
      bufferIndex >= buffers.length ||
      !isNonNegInt(byteOffset) ||
      !isPosInt(byteLength) ||
      byteLength > buffers[bufferIndex].byteLength - byteOffset
    ) {
      throw new Error(`Invalid buffer range in bufferView ${i}`);
    }
    if (
      byteStride !== undefined &&
      (!isPosInt(byteStride) || byteStride < 4 || byteStride > 252 || byteStride % 4 !== 0)
    ) {
      throw new Error(`Invalid byteStride in bufferView ${i}`);
    }
    views.push({
      buffer: bufferIndex,
      byteOffset,
      byteLength,
      byteStride,
      target: v.target,
      bytes: buffers[bufferIndex].subarray(byteOffset, byteOffset + byteLength),
    });
  }
  return views;
}

function validateSpan(views, bufferViewIndex, byteOffset, count, elementSize, compBytes, tight) {
  if (!isNonNegInt(bufferViewIndex) || bufferViewIndex >= views.length) {
    throw new Error(`Invalid bufferView reference ${bufferViewIndex}`);
  }
  const view = views[bufferViewIndex];
  if (
    !isNonNegInt(byteOffset) ||
    byteOffset > view.byteLength ||
    byteOffset % compBytes !== 0 ||
    (view.byteOffset + byteOffset) % compBytes !== 0
  ) {
    throw new Error(`Invalid or unaligned accessor byteOffset in bufferView ${bufferViewIndex}`);
  }
  if (tight && (view.byteStride !== undefined || view.target !== undefined)) {
    throw new Error(
      `Sparse accessor bufferView ${bufferViewIndex} must not define byteStride or target`,
    );
  }
  const stride = view.byteStride ?? elementSize;
  if (stride < elementSize) {
    throw new Error(`Accessor stride ${stride} is smaller than element size ${elementSize}`);
  }
  if (
    elementSize > view.byteLength - byteOffset ||
    count - 1 > Math.floor((view.byteLength - byteOffset - elementSize) / stride)
  ) {
    throw new Error(`Accessor range exceeds bufferView ${bufferViewIndex}`);
  }
  return { view, stride };
}

function validateAccessors(json, views) {
  const rawAccessors = json.accessors ?? [];
  if (!Array.isArray(rawAccessors)) {
    throw new Error('Invalid glTF accessors array');
  }
  const accessors = [];
  for (let i = 0; i < rawAccessors.length; i++) {
    const a = rawAccessors[i];
    if (!isPlainObject(a)) {
      throw new Error(`Invalid glTF accessor ${i}`);
    }
    const compBytes = COMPONENT_BYTES.get(a.componentType);
    const compCount = TYPE_COMPONENTS.get(a.type);
    if (!compBytes || !compCount) {
      throw new Error(`Invalid componentType or type in accessor ${i}`);
    }
    if (!isPosInt(a.count) || a.count > MAX_ACCESSOR_ELEMENTS) {
      throw new Error(`Accessor ${i} count ${a.count} is invalid or exceeds limit`);
    }
    const normalized = a.normalized ?? false;
    if (typeof normalized !== 'boolean') {
      throw new Error(`Invalid normalized flag in accessor ${i}`);
    }
    if (normalized && (a.componentType === 5125 || a.componentType === 5126)) {
      throw new Error(`Accessor ${i} cannot normalize componentType ${a.componentType}`);
    }
    const elementSize = compCount * compBytes;
    const byteOffset = a.byteOffset ?? 0;

    if (a.bufferView !== undefined) {
      validateSpan(views, a.bufferView, byteOffset, a.count, elementSize, compBytes, false);
    } else if (byteOffset !== 0) {
      throw new Error(`Accessor ${i} without bufferView must not set non-zero byteOffset`);
    }

    let sparse = null;
    if (a.sparse !== undefined) {
      if (!isPlainObject(a.sparse)) {
        throw new Error(`Invalid sparse block in accessor ${i}`);
      }
      const { count: sCount, indices: sIdx, values: sVal } = a.sparse;
      if (
        !isPosInt(sCount) ||
        sCount > a.count ||
        !isPlainObject(sIdx) ||
        !isPlainObject(sVal) ||
        (sIdx.componentType !== 5121 && sIdx.componentType !== 5123 && sIdx.componentType !== 5125)
      ) {
        throw new Error(`Invalid sparse accessor metadata in accessor ${i}`);
      }
      const idxWidth = COMPONENT_BYTES.get(sIdx.componentType);
      const idxOffset = sIdx.byteOffset ?? 0;
      const valOffset = sVal.byteOffset ?? 0;
      validateSpan(views, sIdx.bufferView, idxOffset, sCount, idxWidth, idxWidth, true);
      validateSpan(views, sVal.bufferView, valOffset, sCount, elementSize, compBytes, true);
      sparse = {
        count: sCount,
        indices: {
          bufferView: sIdx.bufferView,
          byteOffset: idxOffset,
          componentType: sIdx.componentType,
          width: idxWidth,
        },
        values: {
          bufferView: sVal.bufferView,
          byteOffset: valOffset,
        },
      };
    }

    accessors.push({
      index: i,
      bufferView: a.bufferView,
      byteOffset,
      componentType: a.componentType,
      compBytes,
      type: a.type,
      compCount,
      elementSize,
      count: a.count,
      normalized,
      sparse,
    });
  }
  return accessors;
}

function readComponent(dv, pos, componentType, normalized) {
  switch (componentType) {
    case 5120: {
      const v = dv.getInt8(pos);
      return normalized ? Math.max(v / 127, -1) : v;
    }
    case 5121: {
      const v = dv.getUint8(pos);
      return normalized ? v / 255 : v;
    }
    case 5122: {
      const v = dv.getInt16(pos, true);
      return normalized ? Math.max(v / 32767, -1) : v;
    }
    case 5123: {
      const v = dv.getUint16(pos, true);
      return normalized ? v / 65535 : v;
    }
    case 5125:
      return dv.getUint32(pos, true);
    case 5126:
      return dv.getFloat32(pos, true);
    default:
      throw new Error(`Unsupported componentType ${componentType}`);
  }
}

function createAccessorReader(accessors, views) {
  let decodedBytes = 0;
  const floatCache = new Map();
  const indexCache = new Map();

  function chargeBytes(byteCount) {
    decodedBytes += byteCount;
    if (decodedBytes > MAX_DECODED_GEOMETRY_BYTES) {
      throw new Error('Decoded geometry exceeds browser memory budget');
    }
  }

  function readFloat(accessorIndex) {
    if (floatCache.has(accessorIndex)) return floatCache.get(accessorIndex);
    const acc = accessors[accessorIndex];
    if (!acc) throw new Error(`Invalid accessor index ${accessorIndex}`);
    const totalFloats = acc.count * acc.compCount;
    chargeBytes(totalFloats * 4);
    const out = new Float32Array(totalFloats);

    if (acc.bufferView !== undefined) {
      const view = views[acc.bufferView];
      const dv = new DataView(view.bytes.buffer, view.bytes.byteOffset, view.bytes.byteLength);
      const stride = view.byteStride ?? acc.elementSize;
      for (let i = 0; i < acc.count; i++) {
        const base = acc.byteOffset + i * stride;
        const dst = i * acc.compCount;
        for (let k = 0; k < acc.compCount; k++) {
          const val = readComponent(
            dv,
            base + k * acc.compBytes,
            acc.componentType,
            acc.normalized,
          );
          if (!Number.isFinite(val)) {
            throw new Error(`Non-finite numeric value in accessor ${accessorIndex}`);
          }
          out[dst + k] = val;
        }
      }
    }

    if (acc.sparse) {
      const { count: sCount, indices: sIdx, values: sVal } = acc.sparse;
      const idxView = views[sIdx.bufferView];
      const valView = views[sVal.bufferView];
      const idxDv = new DataView(
        idxView.bytes.buffer,
        idxView.bytes.byteOffset,
        idxView.bytes.byteLength,
      );
      const valDv = new DataView(
        valView.bytes.buffer,
        valView.bytes.byteOffset,
        valView.bytes.byteLength,
      );
      let prev = -1;
      for (let i = 0; i < sCount; i++) {
        const targetIndex = readComponent(
          idxDv,
          sIdx.byteOffset + i * sIdx.width,
          sIdx.componentType,
          false,
        );
        if (targetIndex <= prev || targetIndex >= acc.count) {
          throw new Error(`Invalid sparse index order or range in accessor ${accessorIndex}`);
        }
        prev = targetIndex;
        const srcBase = sVal.byteOffset + i * acc.elementSize;
        const dstBase = targetIndex * acc.compCount;
        for (let k = 0; k < acc.compCount; k++) {
          const val = readComponent(
            valDv,
            srcBase + k * acc.compBytes,
            acc.componentType,
            acc.normalized,
          );
          if (!Number.isFinite(val)) {
            throw new Error(`Non-finite sparse value in accessor ${accessorIndex}`);
          }
          out[dstBase + k] = val;
        }
      }
    }

    floatCache.set(accessorIndex, out);
    return out;
  }

  function readIndices(accessorIndex) {
    if (indexCache.has(accessorIndex)) return indexCache.get(accessorIndex);
    const acc = accessors[accessorIndex];
    if (!acc) throw new Error(`Invalid index accessor ${accessorIndex}`);
    if (
      acc.type !== 'SCALAR' ||
      acc.normalized ||
      (acc.componentType !== 5121 && acc.componentType !== 5123 && acc.componentType !== 5125)
    ) {
      throw new Error(`Invalid index accessor ${accessorIndex} encoding`);
    }
    chargeBytes(acc.count * 4);
    const out = new Uint32Array(acc.count);

    if (acc.bufferView !== undefined) {
      const view = views[acc.bufferView];
      const dv = new DataView(view.bytes.buffer, view.bytes.byteOffset, view.bytes.byteLength);
      const stride = view.byteStride ?? acc.elementSize;
      for (let i = 0; i < acc.count; i++) {
        out[i] = readComponent(dv, acc.byteOffset + i * stride, acc.componentType, false);
      }
    }

    if (acc.sparse) {
      const { count: sCount, indices: sIdx, values: sVal } = acc.sparse;
      const idxView = views[sIdx.bufferView];
      const valView = views[sVal.bufferView];
      const idxDv = new DataView(
        idxView.bytes.buffer,
        idxView.bytes.byteOffset,
        idxView.bytes.byteLength,
      );
      const valDv = new DataView(
        valView.bytes.buffer,
        valView.bytes.byteOffset,
        valView.bytes.byteLength,
      );
      let prev = -1;
      for (let i = 0; i < sCount; i++) {
        const targetIndex = readComponent(
          idxDv,
          sIdx.byteOffset + i * sIdx.width,
          sIdx.componentType,
          false,
        );
        if (targetIndex <= prev || targetIndex >= acc.count) {
          throw new Error(`Invalid sparse index order or range in accessor ${accessorIndex}`);
        }
        prev = targetIndex;
        out[targetIndex] = readComponent(
          valDv,
          sVal.byteOffset + i * acc.elementSize,
          acc.componentType,
          false,
        );
      }
    }

    indexCache.set(accessorIndex, out);
    return out;
  }

  return { readFloat, readIndices };
}

function sniffAndValidateImage(bytes, declaredMime, index) {
  if (!(bytes instanceof Uint8Array) || bytes.byteLength < 8) {
    throw new Error(`Image ${index} payload is missing or truncated`);
  }
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);

  // PNG magic: 89 50 4E 47 0D 0A 1A 0A
  const isPng =
    bytes[0] === 0x89 &&
    bytes[1] === 0x50 &&
    bytes[2] === 0x4e &&
    bytes[3] === 0x47 &&
    bytes[4] === 0x0d &&
    bytes[5] === 0x0a &&
    bytes[6] === 0x1a &&
    bytes[7] === 0x0a;

  if (isPng) {
    if (declaredMime !== undefined && declaredMime !== 'image/png') {
      throw new Error(
        `Image ${index} MIME type mismatch: declared "${declaredMime}", payload is PNG`,
      );
    }
    let width = 0;
    let height = 0;
    let hasIhdr = false;
    let hasIdat = false;
    for (let pos = 8; pos + 12 <= bytes.byteLength; ) {
      const chunkLen = dv.getUint32(pos, false);
      const t0 = bytes[pos + 4];
      const t1 = bytes[pos + 5];
      const t2 = bytes[pos + 6];
      const t3 = bytes[pos + 7];
      const isIhdr = t0 === 0x49 && t1 === 0x48 && t2 === 0x44 && t3 === 0x52;
      const isIdat = t0 === 0x49 && t1 === 0x44 && t2 === 0x41 && t3 === 0x54;
      const isIend = t0 === 0x49 && t1 === 0x45 && t2 === 0x4e && t3 === 0x44;
      if (isIhdr !== (pos === 8) || (pos === 8 && chunkLen !== 13)) {
        throw new Error(`Invalid PNG header in image ${index}`);
      }
      if (chunkLen > bytes.byteLength - pos - 12) {
        throw new Error(`Truncated PNG chunk in image ${index}`);
      }
      if (isIhdr) {
        width = dv.getUint32(pos + 8, false);
        height = dv.getUint32(pos + 12, false);
        validateImageDimensions(width, height, index);
        hasIhdr = true;
      }
      if (isIdat && chunkLen > 0) {
        hasIdat = true;
      }
      pos += 12 + chunkLen;
      if (isIend) {
        if (!hasIhdr || !hasIdat || chunkLen !== 0) {
          throw new Error(`Incomplete PNG payload in image ${index}`);
        }
        return { mime: 'image/png', width, height };
      }
    }
    throw new Error(`Truncated PNG payload (missing IEND) in image ${index}`);
  }

  // JPEG magic: FF D8 FF
  if (bytes[0] === 0xff && bytes[1] === 0xd8 && bytes[2] === 0xff) {
    if (declaredMime !== undefined && declaredMime !== 'image/jpeg') {
      throw new Error(
        `Image ${index} MIME type mismatch: declared "${declaredMime}", payload is JPEG`,
      );
    }
    let width = 0;
    let height = 0;
    let hasFrame = false;
    for (let pos = 2; pos + 2 <= bytes.byteLength; ) {
      if (bytes[pos++] !== 0xff) break;
      while (pos < bytes.byteLength && bytes[pos] === 0xff) pos++;
      if (pos >= bytes.byteLength) break;
      const marker = bytes[pos++];
      // Standalone markers without length field
      if (marker === 0x01 || (marker >= 0xd0 && marker <= 0xd8)) continue;
      if (marker === 0xd9) break;
      if (pos + 2 > bytes.byteLength) break;
      const segLen = dv.getUint16(pos, false);
      if (segLen < 2 || segLen > bytes.byteLength - pos) break;
      if (marker >= 0xc0 && marker <= 0xc2) {
        if (hasFrame || segLen < 8) {
          throw new Error(`Invalid JPEG frame header in image ${index}`);
        }
        height = dv.getUint16(pos + 3, false);
        width = dv.getUint16(pos + 5, false);
        validateImageDimensions(width, height, index);
        hasFrame = true;
      }
      pos += segLen;
      if (marker === 0xda) {
        if (!hasFrame) break;
        // Require EOI marker (FF D9) after SOS
        for (let k = pos; k + 1 < bytes.byteLength; k++) {
          if (bytes[k] === 0xff && bytes[k + 1] === 0xd9) {
            return { mime: 'image/jpeg', width, height };
          }
        }
        break;
      }
    }
    throw new Error(`Truncated or unsupported JPEG payload in image ${index}`);
  }

  // KTX2 (Basis Universal ETC1S / UASTC)
  if (
    bytes.byteLength >= 12 &&
    bytes[0] === 0xab &&
    bytes[1] === 0x4b &&
    bytes[2] === 0x54 &&
    bytes[3] === 0x58
  ) {
    if (
      bytes.byteLength < 80 ||
      bytes[4] !== 0x20 ||
      bytes[5] !== 0x32 ||
      bytes[6] !== 0x30 ||
      bytes[7] !== 0xbb ||
      bytes[8] !== 0x0d ||
      bytes[9] !== 0x0a ||
      bytes[10] !== 0x1a ||
      bytes[11] !== 0x0a
    ) {
      throw new Error(`Truncated or invalid KTX2 payload in image ${index}`);
    }
    if (declaredMime && declaredMime !== 'image/ktx2') {
      throw new Error(`Image ${index} declares MIME "${declaredMime}" but payload is KTX2`);
    }
    const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const width = dv.getUint32(20, true);
    const height = dv.getUint32(24, true);
    validateImageDimensions(width, height, index);
    const dfdOffset = dv.getUint32(48, true);
    const dfdLength = dv.getUint32(52, true);
    let codec = 'basis';
    if (dfdOffset >= 80 && dfdLength >= 28 && dfdOffset + dfdLength <= bytes.byteLength) {
      const model = dv.getUint8(dfdOffset + 12);
      if (model === 166) codec = 'uastc';
      else if (model === 163) codec = 'etc1s';
    }
    return { mime: 'image/ktx2', width, height, codec };
  }
  if (
    bytes.byteLength >= 12 &&
    bytes[0] === 0x52 &&
    bytes[1] === 0x49 &&
    bytes[2] === 0x46 &&
    bytes[3] === 0x46 &&
    bytes[8] === 0x57 &&
    bytes[9] === 0x45 &&
    bytes[10] === 0x42 &&
    bytes[11] === 0x50
  ) {
    throw new Error(`Image ${index} uses WebP, which is not supported; use embedded PNG or JPEG`);
  }
  throw new Error(
    `Unsupported or corrupt image ${index}; only embedded PNG and JPEG are supported`,
  );
}

function validateImageDimensions(width, height, index) {
  if (
    !isPosInt(width) ||
    !isPosInt(height) ||
    width > MAX_IMAGE_DIM ||
    height > MAX_IMAGE_DIM ||
    width * height > MAX_IMAGE_PIXELS
  ) {
    throw new Error(
      `Image ${index} dimensions ${width}x${height} exceed maximum allowed ${MAX_IMAGE_DIM}x${MAX_IMAGE_DIM}`,
    );
  }
}

function mipChainByteLength(width, height) {
  let w = width;
  let h = height;
  let total = 0;
  for (;;) {
    total += w * h * 4;
    if (w === 1 && h === 1) break;
    w = Math.max(1, w >> 1);
    h = Math.max(1, h >> 1);
  }
  return total;
}

function createCanvas2D(width, height) {
  if (typeof globalThis.OffscreenCanvas === 'function') {
    return new globalThis.OffscreenCanvas(width, height);
  }
  if (typeof globalThis.document?.createElement === 'function') {
    const canvas = globalThis.document.createElement('canvas');
    canvas.width = width;
    canvas.height = height;
    return canvas;
  }
  throw new Error('Browser canvas (OffscreenCanvas or document canvas) is unavailable');
}

async function decodePngViaImageDecoder(imageSpec) {
  const { bytes, width: expectedW, height: expectedH, index } = imageSpec;
  const decoder = new globalThis.ImageDecoder({
    data: bytes,
    type: 'image/png',
    colorSpaceConversion: 'none',
  });
  let image;
  try {
    const decoded = await decoder.decode();
    image = decoded?.image;
    if (!image) {
      throw new Error(`ImageDecoder returned no frame for image ${index}`);
    }
    const w = image.codedWidth ?? image.displayWidth;
    const h = image.codedHeight ?? image.displayHeight;
    validateImageDimensions(w, h, index);
    if (w !== expectedW || h !== expectedH) {
      throw new Error(
        `Image ${index} decoded as ${w}x${h}, contradicting header ${expectedW}x${expectedH}`,
      );
    }
    const fmt = image.format;
    if (fmt !== 'RGBA' && fmt !== 'RGBX' && fmt !== 'BGRA' && fmt !== 'BGRX') {
      return null;
    }
    // Copy using the frame's original native format: passing { format: 'RGBA' }
    // premultiplies alpha in Chromium and destroys RGB channels under alpha === 0.
    const allocBytes = image.allocationSize();
    const minBytes = w * h * 4;
    if (!isPosInt(allocBytes) || allocBytes < minBytes || allocBytes > MAX_IMAGE_PIXELS * 8) {
      throw new Error(`Image ${index} native frame allocation ${allocBytes} is out of bounds`);
    }
    const raw = new Uint8Array(allocBytes);
    const layout = await image.copyTo(raw);
    const plane = layout?.[0];
    if (
      !plane ||
      !isNonNegInt(plane.offset) ||
      !isPosInt(plane.stride) ||
      plane.stride < w * 4 ||
      plane.offset > raw.byteLength ||
      w * 4 > raw.byteLength - plane.offset ||
      (h - 1) * plane.stride > raw.byteLength - plane.offset - w * 4
    ) {
      throw new Error(`Image ${index} returned invalid plane layout from ImageDecoder`);
    }

    const swapRB = fmt === 'BGRA' || fmt === 'BGRX';
    const forceOpaque = fmt === 'RGBX' || fmt === 'BGRX';
    const data = new Uint8Array(w * h * 4);
    for (let y = 0; y < h; y++) {
      const srcRow = plane.offset + y * plane.stride;
      const dstRow = y * w * 4;
      for (let x = 0; x < w; x++) {
        const s = srcRow + x * 4;
        const d = dstRow + x * 4;
        if (swapRB) {
          data[d] = raw[s + 2];
          data[d + 1] = raw[s + 1];
          data[d + 2] = raw[s];
        } else {
          data[d] = raw[s];
          data[d + 1] = raw[s + 1];
          data[d + 2] = raw[s + 2];
        }
        data[d + 3] = forceOpaque ? 255 : raw[s + 3];
      }
    }
    return { width: w, height: h, data };
  } finally {
    image?.close?.();
    decoder.close?.();
  }
}

let cachedBrowserBasisPromise = null;

async function loadDefaultKtx2Decoder() {
  if (!cachedBrowserBasisPromise) {
    cachedBrowserBasisPromise = (async () => {
      // Browser path: load locally staged ./basis_transcoder.js + ./basis_transcoder.wasm
      if (typeof globalThis.document === 'object' && typeof globalThis.window === 'object') {
        if (typeof globalThis.BASIS !== 'function') {
          await new Promise((resolve, reject) => {
            const script = globalThis.document.createElement('script');
            script.src = './basis_transcoder.js';
            script.onload = resolve;
            script.onerror = () => reject(new Error('Failed to load local basis_transcoder.js'));
            globalThis.document.head.appendChild(script);
          });
        }
        const mod = await globalThis.BASIS({
          locateFile: (file) => `./${file}`,
          print: () => {},
          printErr: () => {},
        });
        mod.initializeBasis();
        return mod;
      }
      // Node.js path (tests & offline tools): use the pinned Basis transcoder helper.
      const { ensureBasisTranscoder } = await import('../../../raysynapse/assets/basis.mjs');
      return ensureBasisTranscoder();
    })();
    cachedBrowserBasisPromise.catch(() => {
      cachedBrowserBasisPromise = null;
    });
  }
  return cachedBrowserBasisPromise;
}

async function decodeKtx2Pixels(imageSpec, customDecoder) {
  const { bytes, width: expectedW, height: expectedH, index } = imageSpec;
  if (typeof customDecoder === 'function') {
    const res = await customDecoder(bytes, imageSpec);
    validateImageDimensions(res.width, res.height, index);
    return res;
  }
  const basis = await loadDefaultKtx2Decoder();
  const raw = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  const ktx = new basis.KTX2File(raw);
  try {
    if (!ktx.isValid() || !ktx.startTranscoding()) {
      throw new Error(`Image ${index} contains an invalid KTX2 Basis stream`);
    }
    const w = ktx.getWidth();
    const h = ktx.getHeight();
    validateImageDimensions(w, h, index);
    if (w !== expectedW || h !== expectedH) {
      throw new Error(`Image ${index} decoded as ${w}x${h}, contradicting header ${expectedW}x${expectedH}`);
    }
    const target = basis.transcoder_texture_format.cTFRGBA32.value;
    const levels = ktx.getLevels();
    const mips = [];
    let lw = w,
      lh = h;
    for (let i = 0; i < levels; ++i) {
      const size = ktx.getImageTranscodedSizeInBytes(i, 0, 0, target);
      const rgba = new Uint8Array(size);
      if (!ktx.transcodeImage(rgba, i, 0, 0, target, 0, -1, -1)) {
        throw new Error(`Image ${index} failed KTX2 Basis transcoding at mip ${i}`);
      }
      const expectedBytes = lw * lh * 4;
      mips.push(rgba.byteLength === expectedBytes ? rgba : rgba.subarray(0, expectedBytes));
      lw = Math.max(1, lw >> 1);
      lh = Math.max(1, lh >> 1);
    }
    return { width: w, height: h, data: mips[0], mips: levels > 1 ? mips : undefined };
  } finally {
    ktx.close();
    ktx.delete();
  }
}

async function decodeImagePixels(imageSpec, decodeKtx2) {
  const { bytes, mime, width: expectedW, height: expectedH, index } = imageSpec;
  if (mime === 'image/ktx2') {
    return decodeKtx2Pixels(imageSpec, decodeKtx2);
  }
  if (mime === 'image/png' && typeof globalThis.ImageDecoder === 'function') {
    const decoded = await decodePngViaImageDecoder(imageSpec);
    if (decoded) return decoded;
  }
  // Canvas2D fallback for JPEG and browsers without WebCodecs ImageDecoder.
  // Limitation: Canvas2D premultiplies RGBA internally, so RGB under alpha === 0 is lost.
  if (typeof globalThis.createImageBitmap !== 'function') {
    throw new Error('Browser createImageBitmap API is required to decode embedded textures');
  }
  const blob = new Blob([bytes], { type: mime });
  let bitmap;
  try {
    bitmap = await globalThis.createImageBitmap(blob, {
      colorSpaceConversion: 'none',
      premultiplyAlpha: 'none',
      imageOrientation: 'none',
    });
  } catch (err) {
    if (err instanceof TypeError) {
      bitmap = await globalThis.createImageBitmap(blob);
    } else {
      throw new Error(`Failed to decode image ${index}: ${err?.message ?? err}`);
    }
  }
  try {
    const w = bitmap.width;
    const h = bitmap.height;
    validateImageDimensions(w, h, index);
    if (w !== expectedW || h !== expectedH) {
      throw new Error(
        `Image ${index} decoded as ${w}x${h}, contradicting header ${expectedW}x${expectedH}`,
      );
    }
    const canvas = createCanvas2D(w, h);
    const ctx = canvas.getContext('2d', { willReadFrequently: true });
    if (!ctx) {
      throw new Error(`Unable to create 2D canvas context for image ${index}`);
    }
    ctx.clearRect(0, 0, w, h);
    ctx.drawImage(bitmap, 0, 0);
    const imageData = ctx.getImageData(0, 0, w, h);
    if (!imageData?.data || imageData.data.length !== w * h * 4) {
      throw new Error(`Invalid pixel buffer decoded for image ${index}`);
    }
    const data = new Uint8Array(w * h * 4);
    data.set(imageData.data);
    return { width: w, height: h, data };
  } finally {
    bitmap.close?.();
  }
}

// Area-average mip reduction matching raysynapse/assets/textures.mjs.
function reduceMip(src, width, height) {
  const w = Math.max(1, width >> 1);
  const h = Math.max(1, height >> 1);
  const dst = new Float32Array(w * h * 4);
  if (!(width % 2 || height % 2)) {
    for (let y = 0, d = 0; y < height; y += 2) {
      for (let x = 0; x < width; x += 2) {
        for (let k = 0; k < 4; ++k) {
          const a = 4 * (y * width + x) + k;
          const b = a + 4 * width;
          const top = Math.fround(Math.fround(src[a] * 0.25) + src[a + 4] * 0.25);
          dst[d++] = Math.fround(top + src[b] * 0.25) + src[b + 4] * 0.25;
        }
      }
    }
    return dst;
  }
  const dx = width / w;
  const dy = height / h;
  for (let y = 0; y < h; y++) {
    const top = y * dy;
    const bottom = Math.min(height, (y + 1) * dy);
    for (let x = 0; x < w; x++) {
      const left = x * dx;
      const right = Math.min(width, (x + 1) * dx);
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

function buildMipChain(width, height, basePixels, srgb, opaque = false) {
  const base = new Uint8Array(basePixels);
  if (opaque) {
    for (let i = 3; i < base.length; i += 4) base[i] = 255;
  }
  const mips = [base];
  if (width === 1 && height === 1) {
    return { width, height, format: srgb ? FORMAT_SRGB8 : FORMAT_RGBA8, mips };
  }
  let src = new Float32Array(base.length);
  for (let i = 0; i < base.length; i += 4) {
    const a = base[i + 3] / 255;
    for (let c = 0; c < 3; c++) {
      src[i + c] = srgb ? a * SRGB_TO_LINEAR[base[i + c]] : base[i + c] / 255;
    }
    src[i + 3] = a;
  }
  for (
    let w = width, h = height;
    w > 1 || h > 1;
    w = Math.max(1, w >> 1), h = Math.max(1, h >> 1)
  ) {
    src = reduceMip(src, w, h);
    const dst = new Uint8ClampedArray(src.length);
    for (let i = 0; i < src.length; i += 4) {
      const a = src[i + 3];
      for (let c = 0; c < 3; c++) {
        if (srgb) {
          const x = a > 0 ? Math.min(1, src[i + c] / a) : 0;
          dst[i + c] = LINEAR_TO_SRGB[Math.round(x * 65535)];
        } else {
          dst[i + c] = src[i + c] * 255;
        }
      }
      dst[i + 3] = a * 255;
    }
    mips.push(new Uint8Array(dst.buffer, dst.byteOffset, dst.byteLength));
  }
  return { width, height, format: srgb ? FORMAT_SRGB8 : FORMAT_RGBA8, mips };
}

function sampleChannelInto(source, srcChannel, dstBytes, dstChannel, w, h, scale = 1, bias = 0) {
  const { width, height, data } = source;
  if (width === w && height === h) {
    for (let i = 0; i < w * h * 4; i += 4) {
      const v = data[i + srcChannel] / 255;
      dstBytes[i + dstChannel] = Math.max(0, Math.min(255, Math.round((bias + scale * v) * 255)));
    }
    return;
  }
  for (let y = 0; y < h; ++y) {
    const v = ((y + 0.5) * height) / h - 0.5;
    const j = Math.floor(v);
    const t = v - j;
    const top = (((j % height) + height) % height) * width * 4 + srcChannel;
    const bottom = ((((j + 1) % height) + height) % height) * width * 4 + srcChannel;
    for (let x = 0; x < w; ++x) {
      const u = ((x + 0.5) * width) / w - 0.5;
      const i = Math.floor(u);
      const s = u - i;
      const l = (((i % width) + width) % width) * 4;
      const r = ((((i + 1) % width) + width) % width) * 4;
      const sampled =
        ((data[top + l] * (1 - s) + data[top + r] * s) * (1 - t) +
          (data[bottom + l] * (1 - s) + data[bottom + r] * s) * t) /
        255;
      dstBytes[4 * (y * w + x) + dstChannel] = Math.max(
        0,
        Math.min(255, Math.round((bias + scale * sampled) * 255)),
      );
    }
  }
}

function packOrmBasePixels(mrPixels, aoPixels, occlusionStrength) {
  const width = Math.max(mrPixels?.width ?? 1, aoPixels?.width ?? 1);
  const height = Math.max(mrPixels?.height ?? 1, aoPixels?.height ?? 1);
  if (width > MAX_IMAGE_DIM || height > MAX_IMAGE_DIM || width * height > MAX_IMAGE_PIXELS) {
    throw new Error(`Combined ORM texture ${width}x${height} exceeds maximum dimensions`);
  }
  const out = new Uint8Array(width * height * 4);
  out.fill(255);
  if (aoPixels) {
    // R = 1 - strength * (1 - ao) = (1 - strength) + strength * ao
    sampleChannelInto(aoPixels, 0, out, 0, width, height, occlusionStrength, 1 - occlusionStrength);
  }
  if (mrPixels) {
    sampleChannelInto(mrPixels, 1, out, 1, width, height);
    sampleChannelInto(mrPixels, 2, out, 2, width, height);
  }
  return { width, height, data: out };
}

function resolveImageSpecs(json, views) {
  const rawImages = json.images ?? [];
  if (!Array.isArray(rawImages)) {
    throw new Error('Invalid glTF images array');
  }
  const specs = new Array(rawImages.length).fill(null);

  return function getImageSpec(imageIndex) {
    if (!isNonNegInt(imageIndex) || imageIndex >= rawImages.length) {
      throw new Error(`Invalid glTF image index ${imageIndex}`);
    }
    if (specs[imageIndex]) return specs[imageIndex];
    const img = rawImages[imageIndex];
    if (!isPlainObject(img)) {
      throw new Error(`Invalid glTF image entry ${imageIndex}`);
    }
    let bytes;
    let declaredMime = img.mimeType;
    if (img.bufferView !== undefined) {
      if (img.uri !== undefined) {
        throw new Error(`Image ${imageIndex} specifies both bufferView and uri`);
      }
      if (!isNonNegInt(img.bufferView) || img.bufferView >= views.length) {
        throw new Error(`Image ${imageIndex} has invalid bufferView ${img.bufferView}`);
      }
      const view = views[img.bufferView];
      if (view.byteStride !== undefined) {
        throw new Error(`Image ${imageIndex} bufferView must not define byteStride`);
      }
      if (declaredMime !== undefined && typeof declaredMime !== 'string') {
        throw new Error(`Image ${imageIndex} has invalid mimeType`);
      }
      bytes = view.bytes;
    } else if (img.uri !== undefined) {
      const decoded = decodeDataUri(img.uri, new Set(['image/png', 'image/jpeg', 'image/ktx2']));
      if (declaredMime !== undefined && declaredMime !== decoded.mime) {
        throw new Error(`Image ${imageIndex} mimeType conflicts with data URI`);
      }
      declaredMime = decoded.mime;
      bytes = decoded.bytes;
    } else {
      throw new Error(`Image ${imageIndex} has neither bufferView nor data URI`);
    }

    const info = sniffAndValidateImage(bytes, declaredMime, imageIndex);
    const spec = {
      index: imageIndex,
      name: typeof img.name === 'string' && img.name.length > 0 ? img.name : `Texture${imageIndex}`,
      mime: info.mime,
      codec: info.codec ?? null,
      width: info.width,
      height: info.height,
      bytes,
    };
    specs[imageIndex] = spec;
    return spec;
  };
}

function parseTextureBinding(json, slot, label, warn) {
  if (slot === undefined) return null;
  if (!isPlainObject(slot) || !isNonNegInt(slot.index)) {
    throw new Error(`${label}: invalid texture info`);
  }
  const textures = json.textures;
  if (!Array.isArray(textures) || slot.index >= textures.length) {
    throw new Error(`${label}: invalid texture index ${slot.index}`);
  }
  const tex = textures[slot.index];
  if (!isPlainObject(tex)) {
    throw new Error(`${label}: invalid texture record ${slot.index}`);
  }
  if (tex.extensions) {
    for (const ext of Object.keys(tex.extensions)) {
      if (!SUPPORTED_EXTENSIONS.has(ext)) {
        warn(`${label}: texture extension "${ext}" is not supported`);
      }
    }
  }
  const basisuSource = tex.extensions?.KHR_texture_basisu?.source;
  const imageIndex = isNonNegInt(basisuSource) ? basisuSource : tex.source;
  if (!isNonNegInt(imageIndex)) {
    throw new Error(`${label}: texture ${slot.index} has no valid image source`);
  }

  const check = checkTextureSampler(json.samplers, tex.sampler);
  if (check.error) throw new Error(`${label}: ${check.error}`);
  if (check.approximated) {
    warn('Non-default sampler wrap/filter modes are approximated with repeat + trilinear filtering in SCENE001');
  }

  let texCoord = slot.texCoord ?? 0;
  if (!isNonNegInt(texCoord)) {
    throw new Error(`${label}: invalid texCoord ${texCoord}`);
  }
  let offset = [0, 0];
  let scale = [1, 1];
  let rotation = 0;

  if (slot.extensions !== undefined) {
    if (!isPlainObject(slot.extensions)) {
      throw new Error(`${label}: invalid texture info extensions`);
    }
    for (const [extName, extVal] of Object.entries(slot.extensions)) {
      if (extName === 'KHR_texture_transform') {
        if (!isPlainObject(extVal)) {
          throw new Error(`${label}: invalid KHR_texture_transform`);
        }
        if (extVal.texCoord !== undefined) {
          if (!isNonNegInt(extVal.texCoord)) {
            throw new Error(`${label}: invalid KHR_texture_transform.texCoord`);
          }
          texCoord = extVal.texCoord;
        }
        if (extVal.offset !== undefined) {
          if (
            !Array.isArray(extVal.offset) ||
            extVal.offset.length !== 2 ||
            !extVal.offset.every(isFiniteF32)
          ) {
            throw new Error(`${label}: invalid KHR_texture_transform.offset`);
          }
          offset = [extVal.offset[0], extVal.offset[1]];
        }
        if (extVal.scale !== undefined) {
          if (
            !Array.isArray(extVal.scale) ||
            extVal.scale.length !== 2 ||
            !extVal.scale.every(isFiniteF32)
          ) {
            throw new Error(`${label}: invalid KHR_texture_transform.scale`);
          }
          scale = [extVal.scale[0], extVal.scale[1]];
        }
        if (extVal.rotation !== undefined) {
          if (!isFiniteF32(extVal.rotation)) {
            throw new Error(`${label}: invalid KHR_texture_transform.rotation`);
          }
          rotation = extVal.rotation;
        }
      } else {
        warn(`${label}: texture extension "${extName}" is not supported`);
      }
    }
  }

  return {
    imageIndex,
    texCoord,
    offset,
    scale,
    rotation,
  };
}

function sameUvMapping(a, b) {
  return (
    a.texCoord === b.texCoord &&
    a.offset[0] === b.offset[0] &&
    a.offset[1] === b.offset[1] &&
    a.scale[0] === b.scale[0] &&
    a.scale[1] === b.scale[1] &&
    a.rotation === b.rotation
  );
}

function parseMaterial(json, matIndex, warn) {
  if (matIndex === -1) {
    return {
      name: 'Default',
      factors: [1, 1, 1, 1, 0, 0, 0, 1, 1, 1, 0],
      blend: false,
      both: false,
      opaque: true,
      baseBinding: null,
      normalBinding: null,
      mrBinding: null,
      aoBinding: null,
      occlusionStrength: 1,
      uvMapping: null,
      hasRequiredMap: false,
    };
  }
  const rawMaterials = json.materials;
  if (!Array.isArray(rawMaterials) || matIndex >= rawMaterials.length) {
    throw new Error(`Invalid material index ${matIndex}`);
  }
  const mat = rawMaterials[matIndex];
  if (!isPlainObject(mat)) {
    throw new Error(`Invalid material record ${matIndex}`);
  }
  const name =
    typeof mat.name === 'string' && mat.name.length > 0 ? mat.name : `Material${matIndex}`;

  if (mat.extensions !== undefined) {
    if (!isPlainObject(mat.extensions)) {
      throw new Error(`Material "${name}": invalid extensions object`);
    }
    for (const ext of Object.keys(mat.extensions)) {
      if (ext !== 'KHR_materials_emissive_strength' && !LOBE_EXTENSIONS.includes(ext)) {
        warn(
          `Material "${name}" uses unsupported extension "${ext}"; falling back to standard PBR`,
        );
      }
    }
  }

  const { base, emissive, roughness, metallic, normalScale, occlusionStrength } =
    readMaterialFactors(mat, name, warn);
  const pbr = mat.pbrMetallicRoughness ?? {};
  if (mat.emissiveTexture !== undefined) {
    warn(`Material "${name}" uses emissiveTexture, which is not supported by SCENE001`);
  }

  const alphaError = checkMaterialAlpha(mat, name);
  if (alphaError) throw alphaError;
  const alphaMode = mat.alphaMode ?? 'OPAQUE';
  const cutoff = alphaMode === 'MASK' ? mat.alphaCutoff ?? 0.5 : 0;
  const blend = alphaMode === 'BLEND';
  const opaque = alphaMode === 'OPAQUE';
  if (opaque) base[3] = 1;
  const both = mat.doubleSided ?? false;

  const baseBinding = parseTextureBinding(json, pbr.baseColorTexture, `${name}.baseColor`, warn);
  const normalBinding = parseTextureBinding(json, mat.normalTexture, `${name}.normal`, warn);
  const mrBinding = parseTextureBinding(
    json,
    pbr.metallicRoughnessTexture,
    `${name}.metallicRoughness`,
    warn,
  );
  let aoBinding = parseTextureBinding(json, mat.occlusionTexture, `${name}.occlusion`, warn);

  const requiredBindings = [baseBinding, normalBinding, mrBinding].filter(Boolean);
  let uvMapping = null;
  for (const b of requiredBindings) {
    if (!uvMapping) {
      uvMapping = b;
    } else if (!sameUvMapping(uvMapping, b)) {
      throw new Error(
        `Material "${name}" uses different UV sets or texture transforms across baseColor, normal, and metallicRoughness maps; SCENE001 supports one UV set — bake all material maps into one UV set`,
      );
    }
  }
  let hasRequiredMap = requiredBindings.length > 0;
  if (aoBinding) {
    if (!uvMapping) {
      uvMapping = aoBinding;
    } else if (!sameUvMapping(uvMapping, aoBinding)) {
      warn(
        `Material "${name}" occlusionTexture uses a different UV set or texture transform; ignoring optional occlusionTexture — bake all maps into one UV set`,
      );
      aoBinding = null;
    }
  }

  // Transmission, volume, ior, sheen, specular, anisotropy and clear coat, and their maps when they use the
  // material's UV set and texture transform, or UV0 without a transform when the material has
  // no other map. Others are listed.
  const lobeBindings = {};
  const plain = { texCoord: 0, offset: [0, 0], scale: [1, 1], rotation: 0 };
  const lobes = gltfLobes(mat.extensions, name, undefined, (info, map) => {
    const binding = parseTextureBinding(json, info, `${name}.${map.slot}`, warn);
    if (!sameUvMapping(uvMapping ?? plain, binding)) return -1;
    uvMapping ??= binding;
    lobeBindings[map.field] = { binding, srgb: map.kind === 'srgb' };
    hasRequiredMap = true;
    return 0; // The pack texture replaces it in packGlb.
  });
  for (const slot of lobeTextures(mat.extensions, lobes))
    warn(`Material "${name}" uses ${slot}, which is not drawn; its factor is used`);
  return {
    name,
    factors: [...base, ...emissive, roughness, metallic, normalScale, cutoff],
    blend,
    both,
    wetting: gltfWetting(mat.extras, name),
    lobes,
    lobeBindings,
    opaque,
    baseBinding,
    normalBinding,
    mrBinding,
    aoBinding,
    occlusionStrength,
    uvMapping,
    hasRequiredMap,
  };
}

function validateAndTraverseScene(json, warn) {
  if (json.cameras !== undefined && !Array.isArray(json.cameras)) {
    throw createCameraError('Invalid glTF cameras array at cameras');
  }
  const rawCameras = Array.isArray(json.cameras) ? json.cameras : null;
  const rawNodes = json.nodes ?? [];
  if (!Array.isArray(rawNodes)) {
    throw new Error('Invalid glTF nodes array');
  }
  const nodeCount = rawNodes.length;
  const parentOf = new Int32Array(nodeCount).fill(-1);

  for (let i = 0; i < nodeCount; i++) {
    const node = rawNodes[i];
    if (!isPlainObject(node)) {
      throw new Error(`Invalid glTF node ${i}`);
    }
    if (node.extensions?.EXT_mesh_gpu_instancing) {
      warn(`Node ${i} uses EXT_mesh_gpu_instancing, which is not supported`);
    }
    if (node.children !== undefined) {
      if (!Array.isArray(node.children)) {
        throw new Error(`Invalid children array on node ${i}`);
      }
      for (const child of node.children) {
        if (!isNonNegInt(child) || child >= nodeCount) {
          throw new Error(`Invalid child node index ${child} on node ${i}`);
        }
        if (child === i) {
          throw new Error(`Cycle detected in glTF node hierarchy at node ${i}`);
        }
        if (parentOf[child] !== -1) {
          throw new Error(`Node ${child} has multiple parents in glTF hierarchy`);
        }
        parentOf[child] = i;
      }
    }
  }

  // Detect closed cycles across the entire node table (0 = unvisited, 1 = visiting, 2 = done)
  const state = new Uint8Array(nodeCount);
  for (let i = 0; i < nodeCount; i++) {
    if (state[i] !== 0) continue;
    let cur = i;
    const trail = [];
    while (cur !== -1 && state[cur] === 0) {
      state[cur] = 1;
      trail.push(cur);
      if (trail.length > MAX_NODE_DEPTH) {
        throw new Error(`glTF node hierarchy exceeds maximum depth of ${MAX_NODE_DEPTH}`);
      }
      cur = parentOf[cur];
    }
    if (cur !== -1 && state[cur] === 1) {
      throw new Error(`Cycle detected in glTF node hierarchy involving node ${cur}`);
    }
    for (const id of trail) state[id] = 2;
  }

  const scenes = json.scenes;
  if (!Array.isArray(scenes) || scenes.length === 0) {
    throw new Error('glTF file contains no scenes');
  }
  const sceneIndex = json.scene ?? 0;
  if (!isNonNegInt(sceneIndex) || sceneIndex >= scenes.length) {
    throw new Error(`Invalid default glTF scene index ${sceneIndex}`);
  }
  const sceneObj = scenes[sceneIndex];
  if (!isPlainObject(sceneObj)) {
    throw new Error(`Invalid glTF scene ${sceneIndex}`);
  }
  const rootNodes = sceneObj.nodes ?? [];
  if (!Array.isArray(rootNodes)) {
    throw new Error(`Invalid root node list in glTF scene ${sceneIndex}`);
  }

  const seenRoots = new Set();
  for (const r of rootNodes) {
    if (!isNonNegInt(r) || r >= nodeCount) {
      throw new Error(`Invalid scene root node index ${r}`);
    }
    if (seenRoots.has(r) || parentOf[r] !== -1) {
      throw new Error(`Scene root node ${r} is duplicated or already has a parent`);
    }
    seenRoots.add(r);
  }

  // Iterative preorder traversal guarantees parents precede children
  const ordered = [];
  const stack = [];
  let validatedCameras = null;
  let firstCameraPath = null;
  for (let i = rootNodes.length - 1; i >= 0; i--) {
    stack.push([rootNodes[i], -1, 0]);
  }
  while (stack.length > 0) {
    const [gltfIndex, parentOutIndex, depth] = stack.pop();
    if (depth > MAX_NODE_DEPTH) {
      throw new Error(`glTF node hierarchy exceeds maximum depth of ${MAX_NODE_DEPTH}`);
    }
    const raw = rawNodes[gltfIndex];
    if (raw.camera !== undefined) {
      validatedCameras ??= new Set();
      const check = validateGltfCamera(rawCameras, raw.camera, gltfIndex, validatedCameras);
      if (!check.ok) throw createCameraError(check.message);
      firstCameraPath ??= check.path;
    }
    const outIndex = ordered.length;
    if (outIndex >= MAX_NODES) {
      throw new Error(`Scene exceeds maximum node count of ${MAX_NODES}`);
    }
    const name = typeof raw.name === 'string' && raw.name.length > 0 ? raw.name : `Node${outIndex}`;
    const local = parseNodeMatrix(raw, name);
    const world = parentOutIndex < 0 ? local : mulMat4F32(ordered[parentOutIndex].world, local);
    if (!isAffineF32(world)) {
      throw new Error(`Node "${name}" produces a singular or non-finite world transform`);
    }
    ordered.push({
      gltfIndex,
      outIndex,
      parent: parentOutIndex,
      name,
      local,
      world,
      mesh: raw.mesh,
    });
    const children = raw.children ?? [];
    for (let i = children.length - 1; i >= 0; i--) {
      stack.push([children[i], outIndex, depth + 1]);
    }
  }

  if (firstCameraPath) warn(formatCameraOmittedMessage(firstCameraPath));

  return ordered;
}

function fallbackTangent(nx, ny, nz) {
  let ax;
  let ay;
  let az;
  if (Math.abs(nx) < 0.8) {
    ax = 0;
    ay = nz;
    az = -ny;
  } else {
    ax = -nz;
    ay = 0;
    az = nx;
  }
  const inv = 1 / Math.hypot(ax, ay, az);
  return [ax * inv, ay * inv, az * inv];
}

function writeOrthonormalFrame(dst, offset, rawNx, rawNy, rawNz, rawTx, rawTy, rawTz, tw) {
  let nx = rawNx;
  let ny = rawNy;
  let nz = rawNz;
  const nLen = Math.hypot(nx, ny, nz);
  if (!(nLen > 1e-12)) {
    nx = 0;
    ny = 0;
    nz = 1;
  } else {
    nx /= nLen;
    ny /= nLen;
    nz /= nLen;
  }
  dst[offset + 3] = nx;
  dst[offset + 4] = ny;
  dst[offset + 5] = nz;

  let tx = rawTx;
  let ty = rawTy;
  let tz = rawTz;
  const tLen = Math.hypot(tx, ty, tz);
  if (tLen > 1e-20) {
    tx /= tLen;
    ty /= tLen;
    tz /= tLen;
  } else {
    tx = 0;
    ty = 0;
    tz = 0;
  }

  const dot = nx * tx + ny * ty + nz * tz;
  let ax = tx - nx * dot;
  let ay = ty - ny * dot;
  let az = tz - nz * dot;
  let hand = tw < 0 ? -1 : 1;
  const sq = ax * ax + ay * ay + az * az;
  if (!(sq > 1e-10)) {
    [ax, ay, az] = fallbackTangent(nx, ny, nz);
    hand = 1;
  } else {
    const inv = 1 / Math.sqrt(sq);
    ax *= inv;
    ay *= inv;
    az *= inv;
  }
  dst[offset + 8] = ax;
  dst[offset + 9] = ay;
  dst[offset + 10] = az;
  dst[offset + 11] = hand;
}

function validateAttributeEncoding(acc, kind, hasQuantization) {
  const { type, componentType: c, normalized: norm } = acc;
  switch (kind) {
    case 'POSITION':
      if (type !== 'VEC3') throw new Error('POSITION attribute must be VEC3');
      if (c === 5126 && !norm) return;
      if (hasQuantization && (c === 5120 || c === 5121 || c === 5122 || c === 5123)) return;
      throw new Error(`Unsupported POSITION componentType ${c}`);
    case 'NORMAL':
      if (type !== 'VEC3') throw new Error('NORMAL attribute must be VEC3');
      if (c === 5126 && !norm) return;
      if (hasQuantization && (c === 5120 || c === 5122) && norm) return;
      throw new Error(`Unsupported NORMAL componentType ${c}`);
    case 'TANGENT':
      if (type !== 'VEC4') throw new Error('TANGENT attribute must be VEC4');
      if (c === 5126 && !norm) return;
      if (hasQuantization && (c === 5120 || c === 5122) && norm) return;
      throw new Error(`Unsupported TANGENT componentType ${c}`);
    case 'TEXCOORD':
      if (type !== 'VEC2') throw new Error('TEXCOORD attribute must be VEC2');
      if (c === 5126 && !norm) return;
      if ((c === 5121 || c === 5123) && norm) return;
      if (hasQuantization && (c === 5120 || c === 5121 || c === 5122 || c === 5123)) return;
      throw new Error(`Unsupported TEXCOORD componentType ${c}`);
    case 'COLOR':
      if (type !== 'VEC3' && type !== 'VEC4') {
        throw new Error('COLOR_0 attribute must be VEC3 or VEC4');
      }
      if ((c === 5126 && !norm) || ((c === 5121 || c === 5123) && norm)) return;
      throw new Error(`Unsupported COLOR_0 componentType ${c}`);
    default:
      throw new Error(`Unknown attribute kind ${kind}`);
  }
}

function triangulateIndices(rawIndices, mode) {
  if (mode === MODE_TRIANGLES) {
    if (rawIndices.length < 3 || rawIndices.length % 3 !== 0) {
      throw new Error(`Triangle primitive has invalid index count ${rawIndices.length}`);
    }
    return rawIndices;
  }
  if (rawIndices.length < 3) {
    throw new Error(`Primitive mode ${mode} requires at least 3 indices`);
  }
  const triCount = rawIndices.length - 2;
  if (triCount * 3 > MAX_INDICES) {
    throw new Error('Triangulated primitive exceeds maximum index count');
  }
  const out = new Uint32Array(triCount * 3);
  if (mode === MODE_TRIANGLE_STRIP) {
    for (let k = 0; k < triCount; k++) {
      if ((k & 1) === 0) {
        out[k * 3] = rawIndices[k];
        out[k * 3 + 1] = rawIndices[k + 1];
        out[k * 3 + 2] = rawIndices[k + 2];
      } else {
        out[k * 3] = rawIndices[k];
        out[k * 3 + 1] = rawIndices[k + 2];
        out[k * 3 + 2] = rawIndices[k + 1];
      }
    }
    return out;
  }
  if (mode === MODE_TRIANGLE_FAN) {
    for (let k = 0; k < triCount; k++) {
      out[k * 3] = rawIndices[0];
      out[k * 3 + 1] = rawIndices[k + 1];
      out[k * 3 + 2] = rawIndices[k + 2];
    }
    return out;
  }
  throw new Error(`Unsupported primitive mode ${mode}`);
}

// UV derivatives follow increasing V (image down), while glTF tangent-space
// green points up the image. Match the offline glTF-Transform conversion.
// Keep the default +1 for a degenerate frame and never convert authored W.
function generatedHandedness(dotB) {
  return dotB > 0 ? -1 : 1;
}

// A shared vertex can sit on opposite sides of a mirrored UV seam. Keep
// its first orientation on the original index. Only the other side needs
// another vertex. Positions, normals and UVs still come from the source.
function splitTangentSeams(uvs, indices, output, vertexCount, remaining) {
  const orientations = new Int32Array(vertexCount);
  let count = 0;
  for (let t = 0; t < indices.length; t += 3) {
    const a = indices[t] * 2;
    const b = indices[t + 1] * 2;
    const c = indices[t + 2] * 2;
    const det =
      (uvs[b] - uvs[a]) * (uvs[c + 1] - uvs[a + 1]) -
      (uvs[c] - uvs[a]) * (uvs[b + 1] - uvs[a + 1]);
    if (Math.abs(det) <= 1e-20) continue;
    const sign = Math.sign(det);
    for (let corner = t; corner < t + 3; corner++) {
      const vi = indices[corner];
      const first = orientations[vi];
      if (!first) {
        orientations[vi] = sign;
      } else if (Math.sign(first) !== sign) {
        // Magnitude 1 means unsplit. Larger magnitudes encode the copy's
        // offset in the appended range, plus 2.
        if (Math.abs(first) === 1) {
          if (vertexCount + count >= remaining) {
            throw new Error(`Scene exceeds maximum vertex limit of ${MAX_VERTICES}`);
          }
          orientations[vi] = first * (2 + count++);
        }
        output[corner] = vertexCount + Math.abs(orientations[vi]) - 2;
      }
    }
  }
  if (!count) return null;
  const source = new Uint32Array(count);
  for (let i = 0; i < vertexCount; i++) {
    const offset = Math.abs(orientations[i]) - 2;
    if (offset >= 0) source[offset] = i;
  }
  return source;
}

function buildPrimitiveGeometry({
  primitive,
  material,
  accessors,
  reader,
  hasQuantization,
  mirrored,
  remainingVertices,
  remainingIndices,
  remainingDrawnIndices,
  warn,
}) {
  if (primitive.extensions?.KHR_draco_mesh_compression) {
    throw new Error('KHR_draco_mesh_compression is not supported by the browser GLB importer');
  }
  if (primitive.extensions) {
    for (const ext of Object.keys(primitive.extensions)) {
      warn(`Primitive extension "${ext}" is not supported and will be ignored`);
    }
  }
  if (Array.isArray(primitive.targets) && primitive.targets.length > 0) {
    warn('Morph targets are not supported by static SCENE001; importing base geometry');
  }

  const mode = primitive.mode ?? MODE_TRIANGLES;
  if (mode !== MODE_TRIANGLES && mode !== MODE_TRIANGLE_STRIP && mode !== MODE_TRIANGLE_FAN) {
    warn(`Skipping non-triangle primitive (mode ${mode})`);
    return null;
  }

  const attrs = primitive.attributes;
  if (!isPlainObject(attrs) || !isNonNegInt(attrs.POSITION)) {
    throw new Error('Mesh primitive is missing POSITION attribute');
  }
  const posAcc = accessors[attrs.POSITION];
  if (!posAcc) throw new Error('Invalid POSITION accessor index');
  validateAttributeEncoding(posAcc, 'POSITION', hasQuantization);
  const srcVertexCount = posAcc.count;

  // Check count consistency across all declared attributes on this primitive
  for (const [semantic, accIdx] of Object.entries(attrs)) {
    if (!isNonNegInt(accIdx) || accIdx >= accessors.length) {
      throw new Error(`Invalid accessor index for attribute ${semantic}`);
    }
    if (accessors[accIdx].count !== srcVertexCount) {
      throw new Error(`Attribute ${semantic} count does not match POSITION count`);
    }
  }

  // Preflight indexed/expanded counts and remaining global budgets before any
  // accessor decoding or vertex/tangent buffer allocation.
  let rawIndexCount = srcVertexCount;
  if (primitive.indices !== undefined) {
    if (!isNonNegInt(primitive.indices)) {
      throw new Error('Invalid primitive indices accessor reference');
    }
    const idxAcc = accessors[primitive.indices];
    if (!idxAcc) throw new Error(`Invalid index accessor ${primitive.indices}`);
    if (
      idxAcc.type !== 'SCALAR' ||
      idxAcc.normalized ||
      (idxAcc.componentType !== 5121 &&
        idxAcc.componentType !== 5123 &&
        idxAcc.componentType !== 5125)
    ) {
      throw new Error(`Invalid index accessor ${primitive.indices} encoding`);
    }
    rawIndexCount = idxAcc.count;
  }

  let expectedIndexCount;
  if (mode === MODE_TRIANGLES) {
    if (rawIndexCount < 3 || rawIndexCount % 3 !== 0) {
      throw new Error(`Triangle primitive has invalid index count ${rawIndexCount}`);
    }
    expectedIndexCount = rawIndexCount;
  } else {
    if (rawIndexCount < 3) {
      throw new Error(`Primitive mode ${mode} requires at least 3 indices`);
    }
    expectedIndexCount = (rawIndexCount - 2) * 3;
  }

  if (expectedIndexCount > remainingIndices) {
    throw new Error(`Scene exceeds maximum index limit of ${MAX_INDICES}`);
  }
  if (expectedIndexCount > remainingDrawnIndices) {
    throw new Error(`Scene exceeds maximum drawn triangle budget (${MAX_DRAWN_INDICES / 3})`);
  }

  const hasNormals = attrs.NORMAL !== undefined;
  const expectedVertexCount = hasNormals ? srcVertexCount : expectedIndexCount;
  if (expectedVertexCount > remainingVertices) {
    throw new Error(`Scene exceeds maximum vertex limit of ${MAX_VERTICES}`);
  }

  // Validate encodings of remaining referenced attributes before decoding buffers
  const uvSet = material.uvMapping ? material.uvMapping.texCoord : 0;
  const uvAttrName = `TEXCOORD_${uvSet}`;
  if (Object.keys(attrs).some((key) => /^TEXCOORD_[0-9]+$/.test(key) && key !== uvAttrName)) {
    const chosen = attrs[uvAttrName] === undefined ? 'no UVs' : uvAttrName;
    warn(`Only one UV set is supported. This primitive keeps ${chosen} and drops other UV sets.`);
  }
  if (attrs[uvAttrName] !== undefined) {
    validateAttributeEncoding(accessors[attrs[uvAttrName]], 'TEXCOORD', hasQuantization);
  } else if (material.hasRequiredMap) {
    throw new Error(
      `Primitive with material "${material.name}" is missing ${uvAttrName} required by its material maps; SCENE001 supports one UV set — bake all material maps into one UV set`,
    );
  }
  if (attrs.COLOR_0 !== undefined) {
    validateAttributeEncoding(accessors[attrs.COLOR_0], 'COLOR', hasQuantization);
  }
  if (hasNormals) {
    validateAttributeEncoding(accessors[attrs.NORMAL], 'NORMAL', hasQuantization);
    if (attrs.TANGENT !== undefined) {
      validateAttributeEncoding(accessors[attrs.TANGENT], 'TANGENT', hasQuantization);
    }
  }

  let rawIndices;
  if (primitive.indices !== undefined) {
    rawIndices = reader.readIndices(primitive.indices);
    for (let i = 0; i < rawIndices.length; i++) {
      if (rawIndices[i] >= srcVertexCount || rawIndices[i] === 0xffffffff) {
        throw new Error(
          `Vertex index ${rawIndices[i]} is outside primitive vertex count ${srcVertexCount}`,
        );
      }
    }
  } else {
    rawIndices = new Uint32Array(srcVertexCount);
    for (let i = 0; i < srcVertexCount; i++) rawIndices[i] = i;
  }

  const triIndices = triangulateIndices(rawIndices, mode);
  const positions = reader.readFloat(attrs.POSITION);

  // UV selection and optional KHR_texture_transform
  let uvs = null;
  if (attrs[uvAttrName] !== undefined) {
    const rawUvs = reader.readFloat(attrs[uvAttrName]);
    const mapping = material.uvMapping;
    if (
      mapping &&
      (mapping.offset[0] !== 0 ||
        mapping.offset[1] !== 0 ||
        mapping.scale[0] !== 1 ||
        mapping.scale[1] !== 1 ||
        mapping.rotation !== 0)
    ) {
      const [ou, ov] = mapping.offset;
      const [su, sv] = mapping.scale;
      const c = Math.cos(mapping.rotation);
      const s = Math.sin(mapping.rotation);
      const transformed = new Float32Array(rawUvs.length);
      for (let i = 0; i < rawUvs.length; i += 2) {
        const u = ou + c * su * rawUvs[i] + s * sv * rawUvs[i + 1];
        const v = ov - s * su * rawUvs[i] + c * sv * rawUvs[i + 1];
        if (!isFiniteF32(u) || !isFiniteF32(v)) {
          throw new Error('KHR_texture_transform produced non-finite UV coordinates');
        }
        transformed[i] = u;
        transformed[i + 1] = v;
      }
      uvs = transformed;
    } else {
      uvs = rawUvs;
    }
  } else if (material.uvMapping) {
    warn(
      `Primitive with material "${material.name}" is missing ${uvAttrName} for optional occlusionTexture; defaulting UVs to (0, 0)`,
    );
  }

  // Vertex colors
  let colors = null;
  let colorStride = 0;
  if (attrs.COLOR_0 !== undefined) {
    const colAcc = accessors[attrs.COLOR_0];
    colors = reader.readFloat(attrs.COLOR_0);
    colorStride = colAcc.compCount;
  }

  // Normals and tangents
  let normals = null;
  let tangents = null;
  if (hasNormals) {
    normals = reader.readFloat(attrs.NORMAL);
    if (attrs.TANGENT !== undefined) {
      tangents = reader.readFloat(attrs.TANGENT);
    }
  }

  let outVertices;
  let outIndices;
  let clampedColor = false;

  if (!hasNormals) {
    // Missing NORMAL: generate flat per-triangle normals (glTF 2.0 section 3.7.2.1)
    const outVertexCount = triIndices.length;
    outVertices = new Float32Array(outVertexCount * 16);
    outIndices = new Uint32Array(outVertexCount);

    for (let t = 0; t < triIndices.length; t += 3) {
      const i0 = triIndices[t];
      const i1 = triIndices[t + 1];
      const i2 = triIndices[t + 2];

      const p0x = positions[i0 * 3];
      const p0y = positions[i0 * 3 + 1];
      const p0z = positions[i0 * 3 + 2];
      const p1x = positions[i1 * 3];
      const p1y = positions[i1 * 3 + 1];
      const p1z = positions[i1 * 3 + 2];
      const p2x = positions[i2 * 3];
      const p2y = positions[i2 * 3 + 1];
      const p2z = positions[i2 * 3 + 2];

      const e1x = p1x - p0x;
      const e1y = p1y - p0y;
      const e1z = p1z - p0z;
      const e2x = p2x - p0x;
      const e2y = p2y - p0y;
      const e2z = p2z - p0z;

      let nx = e1y * e2z - e1z * e2y;
      let ny = e1z * e2x - e1x * e2z;
      let nz = e1x * e2y - e1y * e2x;
      const nLen = Math.hypot(nx, ny, nz);
      if (nLen > 1e-12) {
        nx /= nLen;
        ny /= nLen;
        nz /= nLen;
      } else {
        nx = 0;
        ny = 0;
        nz = 1;
      }

      let tx = 0;
      let ty = 0;
      let tz = 0;
      let tw = 1;
      if (uvs) {
        const du1 = uvs[i1 * 2] - uvs[i0 * 2];
        const dv1 = uvs[i1 * 2 + 1] - uvs[i0 * 2 + 1];
        const du2 = uvs[i2 * 2] - uvs[i0 * 2];
        const dv2 = uvs[i2 * 2 + 1] - uvs[i0 * 2 + 1];
        const det = du1 * dv2 - du2 * dv1;
        if (Math.abs(det) > 1e-12) {
          const invDet = 1 / det;
          tx = (e1x * dv2 - e2x * dv1) * invDet;
          ty = (e1y * dv2 - e2y * dv1) * invDet;
          tz = (e1z * dv2 - e2z * dv1) * invDet;
          const bx = (e2x * du1 - e1x * du2) * invDet;
          const by = (e2y * du1 - e1y * du2) * invDet;
          const bz = (e2z * du1 - e1z * du2) * invDet;
          const cx = ny * tz - nz * ty;
          const cy = nz * tx - nx * tz;
          const cz = nx * ty - ny * tx;
          tw = generatedHandedness(cx * bx + cy * by + cz * bz);
        }
      }

      const cornerOrder = mirrored ? [i0, i2, i1] : [i0, i1, i2];
      const fnx = mirrored ? -nx || 0 : nx;
      const ftx = mirrored ? -tx || 0 : tx;
      const ftw = mirrored ? -tw : tw;

      for (let c = 0; c < 3; c++) {
        const srcIdx = cornerOrder[c];
        const dstVert = t + c;
        const dstOff = dstVert * 16;
        outIndices[dstVert] = dstVert;

        outVertices[dstOff] = mirrored ? -positions[srcIdx * 3] || 0 : positions[srcIdx * 3];
        outVertices[dstOff + 1] = positions[srcIdx * 3 + 1];
        outVertices[dstOff + 2] = positions[srcIdx * 3 + 2];

        writeOrthonormalFrame(outVertices, dstOff, fnx, ny, nz, ftx, ty, tz, ftw);

        if (uvs) {
          outVertices[dstOff + 6] = uvs[srcIdx * 2];
          outVertices[dstOff + 7] = uvs[srcIdx * 2 + 1];
        }

        for (let k = 0; k < 4; k++) {
          let cv = colors && k < colorStride ? colors[srcIdx * colorStride + k] : 1;
          if (k === 3 && material.opaque) cv = 1;
          if (cv < 0 || cv > 1) {
            clampedColor = true;
            cv = Math.max(0, Math.min(1, cv));
          }
          outVertices[dstOff + 12 + k] = cv;
        }
      }
    }
  } else {
    outIndices = new Uint32Array(triIndices);
    const seamSources =
      !tangents && uvs && material.normalBinding &&
      (primitive.indices !== undefined || mode !== MODE_TRIANGLES)
        ? splitTangentSeams(uvs, triIndices, outIndices, srcVertexCount, remainingVertices)
        : null;
    const vertexCount = srcVertexCount + (seamSources?.length ?? 0);
    outVertices = new Float32Array(vertexCount * 16);

    // Prepare fallback face normals only if any authored normal is degenerate
    let faceNormals = null;
    for (let i = 0; i < srcVertexCount; i++) {
      const len = Math.hypot(normals[i * 3], normals[i * 3 + 1], normals[i * 3 + 2]);
      if (!(len > 1e-7)) {
        faceNormals = new Float32Array(srcVertexCount * 3);
        for (let t = 0; t < triIndices.length; t += 3) {
          const i0 = triIndices[t];
          const i1 = triIndices[t + 1];
          const i2 = triIndices[t + 2];
          const e1x = positions[i1 * 3] - positions[i0 * 3];
          const e1y = positions[i1 * 3 + 1] - positions[i0 * 3 + 1];
          const e1z = positions[i1 * 3 + 2] - positions[i0 * 3 + 2];
          const e2x = positions[i2 * 3] - positions[i0 * 3];
          const e2y = positions[i2 * 3 + 1] - positions[i0 * 3 + 1];
          const e2z = positions[i2 * 3 + 2] - positions[i0 * 3 + 2];
          const fnx = e1y * e2z - e1z * e2y;
          const fny = e1z * e2x - e1x * e2z;
          const fnz = e1x * e2y - e1y * e2x;
          for (const vi of [i0, i1, i2]) {
            faceNormals[vi * 3] += fnx;
            faceNormals[vi * 3 + 1] += fny;
            faceNormals[vi * 3 + 2] += fnz;
          }
        }
        warn('Replaced degenerate zero-length vertex normal with geometric fallback');
        break;
      }
    }

    // Generate UV-aligned tangents if TANGENT is not authored
    let genTan = null;
    let genBitan = null;
    if (!tangents && uvs) {
      genTan = new Float32Array(vertexCount * 3);
      genBitan = new Float32Array(vertexCount * 3);
      for (let t = 0; t < triIndices.length; t += 3) {
        const i0 = triIndices[t];
        const i1 = triIndices[t + 1];
        const i2 = triIndices[t + 2];
        const e1x = positions[i1 * 3] - positions[i0 * 3];
        const e1y = positions[i1 * 3 + 1] - positions[i0 * 3 + 1];
        const e1z = positions[i1 * 3 + 2] - positions[i0 * 3 + 2];
        const e2x = positions[i2 * 3] - positions[i0 * 3];
        const e2y = positions[i2 * 3 + 1] - positions[i0 * 3 + 1];
        const e2z = positions[i2 * 3 + 2] - positions[i0 * 3 + 2];
        const area2 = Math.hypot(
          e1y * e2z - e1z * e2y,
          e1z * e2x - e1x * e2z,
          e1x * e2y - e1y * e2x,
        );
        if (!(area2 > 1e-24)) continue;
        const du1 = uvs[i1 * 2] - uvs[i0 * 2];
        const dv1 = uvs[i1 * 2 + 1] - uvs[i0 * 2 + 1];
        const du2 = uvs[i2 * 2] - uvs[i0 * 2];
        const dv2 = uvs[i2 * 2 + 1] - uvs[i0 * 2 + 1];
        const det = du1 * dv2 - du2 * dv1;
        if (!(Math.abs(det) > 1e-20)) continue;
        const invDet = 1 / det;
        let tx = (e1x * dv2 - e2x * dv1) * invDet;
        let ty = (e1y * dv2 - e2y * dv1) * invDet;
        let tz = (e1z * dv2 - e2z * dv1) * invDet;
        let bx = (e2x * du1 - e1x * du2) * invDet;
        let by = (e2y * du1 - e1y * du2) * invDet;
        let bz = (e2z * du1 - e1z * du2) * invDet;
        const tLen = Math.hypot(tx, ty, tz);
        const bLen = Math.hypot(bx, by, bz);
        if (tLen > 1e-20 && bLen > 1e-20) {
          tx = (tx / tLen) * area2;
          ty = (ty / tLen) * area2;
          tz = (tz / tLen) * area2;
          bx = (bx / bLen) * area2;
          by = (by / bLen) * area2;
          bz = (bz / bLen) * area2;
          for (let k = t; k < t + 3; k++) {
            const vi = outIndices[k];
            genTan[vi * 3] += tx;
            genTan[vi * 3 + 1] += ty;
            genTan[vi * 3 + 2] += tz;
            genBitan[vi * 3] += bx;
            genBitan[vi * 3 + 1] += by;
            genBitan[vi * 3 + 2] += bz;
          }
        }
      }
    }

    // Reverse winding after accumulating in source order.
    if (mirrored) {
      for (let t = 0; t < outIndices.length; t += 3) {
        const second = outIndices[t + 1];
        outIndices[t + 1] = outIndices[t + 2];
        outIndices[t + 2] = second;
      }
    }

    for (let dst = 0; dst < vertexCount; dst++) {
      const i = dst < srcVertexCount ? dst : seamSources[dst - srcVertexCount];
      const dstOff = dst * 16;
      outVertices[dstOff] = mirrored ? -positions[i * 3] || 0 : positions[i * 3];
      outVertices[dstOff + 1] = positions[i * 3 + 1];
      outVertices[dstOff + 2] = positions[i * 3 + 2];

      let nx = normals[i * 3];
      let ny = normals[i * 3 + 1];
      let nz = normals[i * 3 + 2];
      if (!(Math.hypot(nx, ny, nz) > 1e-7) && faceNormals) {
        nx = faceNormals[i * 3];
        ny = faceNormals[i * 3 + 1];
        nz = faceNormals[i * 3 + 2];
      }

      let tx = 0;
      let ty = 0;
      let tz = 0;
      let tw = 1;
      if (tangents) {
        tx = tangents[i * 4];
        ty = tangents[i * 4 + 1];
        tz = tangents[i * 4 + 2];
        tw = tangents[i * 4 + 3] < 0 ? -1 : 1;
      } else if (genTan) {
        tx = genTan[dst * 3];
        ty = genTan[dst * 3 + 1];
        tz = genTan[dst * 3 + 2];
        const nLen = Math.hypot(nx, ny, nz);
        const unx = nLen > 1e-12 ? nx / nLen : 0;
        const uny = nLen > 1e-12 ? ny / nLen : 0;
        const unz = nLen > 1e-12 ? nz / nLen : 1;
        const cx = uny * tz - unz * ty;
        const cy = unz * tx - unx * tz;
        const cz = unx * ty - uny * tx;
        const dotB = cx * genBitan[dst * 3] + cy * genBitan[dst * 3 + 1] + cz * genBitan[dst * 3 + 2];
        tw = generatedHandedness(dotB);
      }

      if (mirrored) {
        nx = -nx || 0;
        tx = -tx || 0;
        tw = -tw;
      }
      writeOrthonormalFrame(outVertices, dstOff, nx, ny, nz, tx, ty, tz, tw);

      if (uvs) {
        outVertices[dstOff + 6] = uvs[i * 2];
        outVertices[dstOff + 7] = uvs[i * 2 + 1];
      }

      for (let k = 0; k < 4; k++) {
        let cv = colors && k < colorStride ? colors[i * colorStride + k] : 1;
        if (k === 3 && material.opaque) cv = 1;
        if (cv < 0 || cv > 1) {
          clampedColor = true;
          cv = Math.max(0, Math.min(1, cv));
        }
        outVertices[dstOff + 12 + k] = cv;
      }
    }
  }

  if (clampedColor) {
    warn('Clamped out-of-range COLOR_0 values to [0, 1]');
  }

  // Compute local bounds directly from emitted Float32 positions referenced by indices
  let minX = Infinity;
  let minY = Infinity;
  let minZ = Infinity;
  let maxX = -Infinity;
  let maxY = -Infinity;
  let maxZ = -Infinity;
  for (let i = 0; i < outIndices.length; i++) {
    const off = outIndices[i] * 16;
    const x = outVertices[off];
    const y = outVertices[off + 1];
    const z = outVertices[off + 2];
    if (x < minX) minX = x;
    if (y < minY) minY = y;
    if (z < minZ) minZ = z;
    if (x > maxX) maxX = x;
    if (y > maxY) maxY = y;
    if (z > maxZ) maxZ = z;
  }

  return {
    vertices: outVertices,
    indices: outIndices,
    min: [minX, minY, minZ],
    max: [maxX, maxY, maxZ],
  };
}

function serializeScene001({
  nodes,
  draws,
  materials,
  verticesChunks,
  indicesChunks,
  vertexCount,
  indexCount,
  textures,
}) {
  const encodedNodeNames = nodes.map((n, i) => encodeName(n.name, `Node${i}`));
  const encodedMatNames = materials.map((m, i) => encodeName(m.name, `Material${i}`));
  const encodedTexNames = textures.map((t, i) => encodeName(t.name, `Texture${i}`));
  const encodedToolRev = textEncoder.encode(VIEWER_TOOL_REVISION);

  // 8-byte magic + 16-byte v2 header (version, requiredFeatures, headerFlags, revLen) + rev + 6 counts + 4-byte extCount
  let totalBytes = 8 + 16 + encodedToolRev.byteLength + 24 + 4;
  for (const name of encodedNodeNames) totalBytes += 4 + name.byteLength + 4 + 64;
  totalBytes += draws.length * 40;
  for (const name of encodedMatNames) totalBytes += 4 + name.byteLength + 11 * 4 + 5 * 4;
  totalBytes += vertexCount * 64;
  totalBytes += indexCount * 4;
  // The optional LOBE, COAT and WETS chunks of the extension table, as in raysynapse/assets/pack.mjs.
  const chunks = [lobeSection(materials), coatSection(materials), wettingSection(materials)].filter(Boolean);
  for (const chunk of chunks) totalBytes += 16 + chunk.bytes.byteLength;
  for (let i = 0; i < textures.length; i++) {
    const tex = textures[i];
    totalBytes += 4 + encodedTexNames[i].byteLength + 16;
    for (const mip of tex.mips) totalBytes += mip.byteLength;
  }

  if (totalBytes > MAX_PACK_BYTES) {
    throw new Error(`Packed SCENE001 size (${totalBytes} bytes) exceeds browser memory limit`);
  }

  const out = new Uint8Array(totalBytes);
  const dv = new DataView(out.buffer);
  let pos = 0;

  function writeBytes(src) {
    out.set(src, pos);
    pos += src.byteLength;
  }
  function writeI32(v) {
    dv.setInt32(pos, v, true);
    pos += 4;
  }
  function writeU32(v) {
    dv.setUint32(pos, v, true);
    pos += 4;
  }
  function writeF32(v) {
    dv.setFloat32(pos, v, true);
    pos += 4;
  }
  function writeName(encoded) {
    writeI32(encoded.byteLength);
    writeBytes(encoded);
  }
  function writeF32Array(arr) {
    if (IS_LITTLE_ENDIAN && arr instanceof Float32Array) {
      writeBytes(new Uint8Array(arr.buffer, arr.byteOffset, arr.byteLength));
    } else {
      for (let i = 0; i < arr.length; i++) writeF32(arr[i]);
    }
  }
  function writeU32Array(arr) {
    if (IS_LITTLE_ENDIAN && arr instanceof Uint32Array) {
      writeBytes(new Uint8Array(arr.buffer, arr.byteOffset, arr.byteLength));
    } else {
      for (let i = 0; i < arr.length; i++) writeU32(arr[i]);
    }
  }

  // Header (SCENE002 v2)
  writeBytes(SCENE_MAGIC);
  writeU32(SCENE_VERSION);
  writeU32(0); // requiredFeatures (viewer packs RGBA8/sRGB8 only)
  writeU32(0); // headerFlags
  writeU32(encodedToolRev.byteLength);
  writeBytes(encodedToolRev);
  writeU32(nodes.length);
  writeU32(draws.length);
  writeU32(materials.length);
  writeU32(textures.length);
  writeU32(vertexCount);
  writeU32(indexCount);

  for (let i = 0; i < nodes.length; i++) {
    writeName(encodedNodeNames[i]);
    writeI32(nodes[i].parent);
    writeF32Array(nodes[i].local);
  }

  for (const d of draws) {
    writeU32(d.node);
    writeU32(d.material);
    writeU32(d.first);
    writeU32(d.count);
    writeF32(d.min[0]);
    writeF32(d.min[1]);
    writeF32(d.min[2]);
    writeF32(d.max[0]);
    writeF32(d.max[1]);
    writeF32(d.max[2]);
  }

  for (let i = 0; i < materials.length; i++) {
    const m = materials[i];
    writeName(encodedMatNames[i]);
    for (let k = 0; k < 11; k++) writeF32(m.factors[k]);
    writeI32(m.maps[0]);
    writeI32(m.maps[1]);
    writeI32(m.maps[2]);
    writeI32(m.blend ? 1 : 0);
    writeI32(m.both ? 1 : 0);
  }

  for (const chunk of verticesChunks) writeF32Array(chunk);

  for (const chunk of indicesChunks) writeU32Array(chunk);

  for (let i = 0; i < textures.length; i++) {
    const t = textures[i];
    writeName(encodedTexNames[i]);
    writeU32(t.width);
    writeU32(t.height);
    writeU32(t.format);
    writeU32(t.mips.length);
    for (const mip of t.mips) writeBytes(mip);
  }
  // Extension table: the optional chunks of materials with lobes, a clear coat or a statement about water (lobes.mjs).
  writeU32(chunks.length); // extensionCount
  for (const chunk of chunks) {
    for (let i = 0; i < 4; ++i) out[pos++] = chunk.tag.charCodeAt(i);
    writeU32(chunk.version);
    writeU32(chunk.flags);
    writeU32(chunk.bytes.byteLength);
    writeBytes(chunk.bytes);
  }

  if (pos !== totalBytes) {
    throw new Error('Internal serialization size mismatch');
  }
  return out;
}

export async function packGlb(arrayBuffer, options = {}) {
  const warnings = [];
  const warningSet = new Set();
  // The metadata pass records factor diagnostics directly. Keep their raw
  // messages in the public list without counting them again as generic warnings.
  const packWarnings = [];
  const warn = (message, factorCode) => {
    const limit = REPORT_LIMITS.maxIssuesPerBucket * 2;
    if (warnings.length >= limit) return;
    const text = message.length > 240 ? message.slice(0, 237) + '...' : message;
    if (!warningSet.has(text)) {
      warningSet.add(text);
      const entry = warnings.length === limit - 1 ? 'Additional import warnings omitted' : text;
      warnings.push(entry);
      if (!factorCode || entry !== text) packWarnings.push(entry);
    }
  };

  let parsedGlb = null;
  try {
    parsedGlb = readGlbContainer(arrayBuffer, warn);
    const reportMode = options?.textures === 'compressed' ? 'compressed' : 'fast';
    const packed = await packParsedGlb(parsedGlb, warn, options?.camera === true, options?.decodeKtx2, reportMode);
    const report = inspectGlb(arrayBuffer, {
      fileName: options?.fileName,
      textures: reportMode,
      packWarnings,
      packStats: packed.stats,
      packTextures: packed.textures,
      parsedGlb,
    });
    return { ...packed, warnings, report };
  } catch (err) {
    if (err && typeof err === 'object') {
      err.report = buildImportReportFromError(arrayBuffer, err, {
        fileName: options?.fileName,
        packWarnings,
        parsedGlb,
      });
    }
    throw err;
  }
}

async function packParsedGlb({ json, binChunk }, warn, includeCamera, decodeKtx2, reportMode = 'fast') {
  const { used, required } = validateAssetAndExtensions(json, warn);
  const hasQuantization = used.has('KHR_mesh_quantization') || required.has('KHR_mesh_quantization');

  const buffers = resolveBuffers(json, binChunk);
  const views = validateBufferViews(json, buffers);
  const accessors = validateAccessors(json, views);
  const reader = createAccessorReader(accessors, views);
  const getImageSpec = resolveImageSpecs(json, views);

  const orderedNodes = validateAndTraverseScene(json, warn);
  const rawMeshes = json.meshes ?? [];
  if (!Array.isArray(rawMeshes)) {
    throw new Error('Invalid glTF meshes array');
  }

  // Material lookup & deduplication (only referenced materials are emitted)
  const materialIndexMap = new Map(); // gltfMatIndex (-1 for default) -> outMaterialIndex
  const outMaterials = [];

  function getOrAddMaterial(gltfMatIndex) {
    const key = gltfMatIndex === undefined ? -1 : gltfMatIndex;
    if (key !== -1 && !isNonNegInt(key)) {
      throw new Error(`Invalid primitive material index ${key}`);
    }
    if (materialIndexMap.has(key)) return materialIndexMap.get(key);
    if (outMaterials.length >= MAX_MATERIALS) {
      throw new Error(`Scene exceeds maximum material count of ${MAX_MATERIALS}`);
    }
    const parsed = parseMaterial(json, key, warn);
    const outIdx = outMaterials.length;
    outMaterials.push(parsed);
    materialIndexMap.set(key, outIdx);
    return outIdx;
  }

  const outNodes = orderedNodes.map((n) => ({
    name: n.name,
    parent: n.parent,
    local: n.local,
    world: n.world,
  }));
  const draws = [];
  const verticesChunks = [];
  const indicesChunks = [];
  const primitiveCache = new Map();
  let vertexCount = 0;
  let indexCount = 0;
  let totalDrawnIndices = 0;

  for (const node of orderedNodes) {
    if (node.mesh === undefined) continue;
    if (!isNonNegInt(node.mesh) || node.mesh >= rawMeshes.length) {
      throw new Error(`Node "${node.name}" references invalid mesh index ${node.mesh}`);
    }
    const mesh = rawMeshes[node.mesh];
    if (!isPlainObject(mesh) || !Array.isArray(mesh.primitives)) {
      throw new Error(`Invalid glTF mesh ${node.mesh}`);
    }

    const mirrored = det3x3(node.world) < 0;
    let drawNodeIndex = node.outIndex;
    let unmirrorCreated = false;

    for (let primIdx = 0; primIdx < mesh.primitives.length; primIdx++) {
      const prim = mesh.primitives[primIdx];
      if (!isPlainObject(prim)) {
        throw new Error(`Invalid primitive ${primIdx} in mesh ${node.mesh}`);
      }
      const mode = prim.mode ?? MODE_TRIANGLES;
      if (mode !== MODE_TRIANGLES && mode !== MODE_TRIANGLE_STRIP && mode !== MODE_TRIANGLE_FAN) {
        warn(`Skipping non-triangle primitive (mode ${mode})`);
        continue;
      }

      if (mirrored && !unmirrorCreated) {
        if (outNodes.length >= MAX_NODES) {
          throw new Error(`Scene exceeds maximum node count of ${MAX_NODES}`);
        }
        const reflect = new Float32Array([-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]);
        const unmirrorWorld = mulMat4F32(node.world, reflect);
        if (!isAffineF32(unmirrorWorld) || det3x3(unmirrorWorld) <= 0) {
          throw new Error(`Failed to unmirror transform on node "${node.name}"`);
        }
        drawNodeIndex = outNodes.length;
        outNodes.push({
          name: `${node.name}~unmirror`,
          parent: node.outIndex,
          local: reflect,
          world: unmirrorWorld,
        });
        unmirrorCreated = true;
      }

      if (draws.length >= MAX_DRAWS) {
        throw new Error(`Scene exceeds maximum draw count of ${MAX_DRAWS}`);
      }

      const outMatIndex = getOrAddMaterial(prim.material);
      const cacheKey = `${node.mesh}:${primIdx}:${mirrored ? 1 : 0}`;
      let cached = primitiveCache.get(cacheKey);
      if (!cached) {
        const built = buildPrimitiveGeometry({
          primitive: prim,
          material: outMaterials[outMatIndex],
          accessors,
          reader,
          hasQuantization,
          mirrored,
          remainingVertices: MAX_VERTICES - vertexCount,
          remainingIndices: MAX_INDICES - indexCount,
          remainingDrawnIndices: MAX_DRAWN_INDICES - totalDrawnIndices,
          warn,
        });
        if (!built) continue;
        const vLen = built.vertices.length / 16;
        const iLen = built.indices.length;
        if (vertexCount + vLen > MAX_VERTICES) {
          throw new Error(`Scene exceeds maximum vertex limit of ${MAX_VERTICES}`);
        }
        if (indexCount + iLen > MAX_INDICES) {
          throw new Error(`Scene exceeds maximum index limit of ${MAX_INDICES}`);
        }
        // Offset local primitive indices to global scene vertex range
        const globalIndices = new Uint32Array(iLen);
        for (let k = 0; k < iLen; k++) {
          globalIndices[k] = vertexCount + built.indices[k];
        }
        cached = {
          material: outMatIndex,
          first: indexCount,
          count: iLen,
          min: built.min,
          max: built.max,
        };
        verticesChunks.push(built.vertices);
        indicesChunks.push(globalIndices);
        vertexCount += vLen;
        indexCount += iLen;
        primitiveCache.set(cacheKey, cached);
      }

      totalDrawnIndices += cached.count;
      if (totalDrawnIndices > MAX_DRAWN_INDICES) {
        throw new Error(`Scene exceeds maximum drawn triangle budget (${MAX_DRAWN_INDICES / 3})`);
      }
      draws.push({
        node: drawNodeIndex,
        material: cached.material,
        first: cached.first,
        count: cached.count,
        min: cached.min,
        max: cached.max,
      });
    }
  }

  if (draws.length === 0 || vertexCount === 0 || indexCount === 0) {
    throw new Error('glTF scene contains no triangle geometry');
  }

  // Plan and reserve all texture and pack bytes BEFORE decoding any pixels.
  let plannedPackBytes = 32 + draws.length * 40 + vertexCount * 64 + indexCount * 4;
  for (let i = 0; i < outNodes.length; i++) {
    plannedPackBytes += 4 + encodeName(outNodes[i].name, `Node${i}`).byteLength + 4 + 64;
  }
  for (let i = 0; i < outMaterials.length; i++) {
    plannedPackBytes +=
      4 + encodeName(outMaterials[i].name, `Material${i}`).byteLength + 11 * 4 + 5 * 4;
  }
  if (plannedPackBytes > MAX_PACK_BYTES) {
    throw new Error(
      `Packed SCENE001 size (${plannedPackBytes} bytes) exceeds browser memory limit`,
    );
  }

  const texturePlanMap = new Map();
  const texturePlans = [];
  const usedTexNames = new Set();
  const sourceRefCount = new Map();
  let plannedTextureBytes = 0;

  function allocUniqueTexName(base) {
    let candidate = base;
    for (let n = 2; usedTexNames.has(candidate); n++) {
      candidate = `${base}~${n}`;
    }
    usedTexNames.add(candidate);
    return candidate;
  }

  function addSourceRef(imgIdx) {
    sourceRefCount.set(imgIdx, (sourceRefCount.get(imgIdx) ?? 0) + 1);
  }

  function scheduleTexture(key, baseName, width, height, plan) {
    if (texturePlanMap.has(key)) return texturePlanMap.get(key);
    if (texturePlans.length >= MAX_TEXTURES) {
      throw new Error(`Scene exceeds maximum texture count of ${MAX_TEXTURES}`);
    }
    if (width > MAX_IMAGE_DIM || height > MAX_IMAGE_DIM || width * height > MAX_IMAGE_PIXELS) {
      throw new Error(`Texture "${baseName}" (${width}x${height}) exceeds maximum dimensions`);
    }
    const mipBytes = mipChainByteLength(width, height);
    if (plannedTextureBytes + mipBytes > MAX_TOTAL_TEXTURE_BYTES) {
      throw new Error('Decoded textures exceed browser memory budget');
    }
    const id = texturePlans.length;
    const texName = allocUniqueTexName(baseName);
    const recordBytes = 4 + encodeName(texName, `Texture${id}`).byteLength + 16 + mipBytes;
    if (plannedPackBytes + recordBytes > MAX_PACK_BYTES) {
      throw new Error(
        `Packed SCENE001 size (${plannedPackBytes + recordBytes} bytes) exceeds browser memory limit`,
      );
    }
    plannedTextureBytes += mipBytes;
    plannedPackBytes += recordBytes;
    texturePlans.push({ ...plan, name: texName, width, height });
    texturePlanMap.set(key, id);
    return id;
  }

  const finalMaterials = [];
  for (const mat of outMaterials) {
    let albedoId = -1;
    let normalId = -1;
    let ormId = -1;

    if (mat.baseBinding) {
      const spec = getImageSpec(mat.baseBinding.imageIndex);
      const key = `albedo:${spec.index}:${mat.opaque ? 1 : 0}`;
      const existing = texturePlanMap.has(key);
      albedoId = scheduleTexture(key, spec.name, spec.width, spec.height, {
        kind: 'albedo',
        spec,
        opaque: mat.opaque,
      });
      if (!existing) addSourceRef(spec.index);
    }

    if (mat.normalBinding) {
      const spec = getImageSpec(mat.normalBinding.imageIndex);
      const key = `normal:${spec.index}`;
      const existing = texturePlanMap.has(key);
      normalId = scheduleTexture(key, spec.name, spec.width, spec.height, {
        kind: 'normal',
        spec,
      });
      if (!existing) addSourceRef(spec.index);
    }

    if (mat.mrBinding || mat.aoBinding) {
      const mrSpec = mat.mrBinding ? getImageSpec(mat.mrBinding.imageIndex) : null;
      const aoSpec = mat.aoBinding ? getImageSpec(mat.aoBinding.imageIndex) : null;
      const w = Math.max(mrSpec?.width ?? 1, aoSpec?.width ?? 1);
      const h = Math.max(mrSpec?.height ?? 1, aoSpec?.height ?? 1);
      const strengthKey = aoSpec ? Math.round(mat.occlusionStrength * 1e6) : 1_000_000;
      const key = `orm:${mrSpec ? mrSpec.index : -1}:${aoSpec ? aoSpec.index : -1}:${strengthKey}`;
      const existing = texturePlanMap.has(key);
      const ormLabel = mrSpec ? mrSpec.name : aoSpec.name;
      ormId = scheduleTexture(key, ormLabel, w, h, {
        kind: 'orm',
        mrSpec,
        aoSpec,
        occlusionStrength: mat.occlusionStrength,
      });
      if (!existing) {
        if (mrSpec) addSourceRef(mrSpec.index);
        if (aoSpec && aoSpec.index !== mrSpec?.index) addSourceRef(aoSpec.index);
      }
    }

    let lobes = mat.lobes;
    if (lobes) {
      lobes = { ...lobes };
      for (const [field, { binding, srgb }] of Object.entries(mat.lobeBindings ?? {})) {
        const spec = getImageSpec(binding.imageIndex);
        const key = `lobe:${srgb ? 1 : 0}:${spec.index}`;
        const existing = texturePlanMap.has(key);
        lobes[field] = scheduleTexture(key, spec.name, spec.width, spec.height, { kind: 'lobe', spec, srgb });
        if (!existing) addSourceRef(spec.index);
      }
    }
    finalMaterials.push({
      name: mat.name,
      factors: mat.factors,
      maps: [albedoId, normalId, ormId],
      blend: mat.blend,
      both: mat.both,
      ...(mat.wetting ? { wetting: mat.wetting } : {}),
      ...(lobes ? { lobes } : {}),
    });
  }

  // Decode each referenced source image at most once and release when refcount reaches zero.
  const decodedCache = new Map();
  async function acquirePixels(spec) {
    if (!decodedCache.has(spec.index)) {
      decodedCache.set(spec.index, await decodeImagePixels(spec, decodeKtx2));
    }
    return decodedCache.get(spec.index);
  }
  function releasePixels(imgIndex) {
    const remaining = (sourceRefCount.get(imgIndex) ?? 0) - 1;
    if (remaining <= 0) {
      sourceRefCount.delete(imgIndex);
      decodedCache.delete(imgIndex);
    } else {
      sourceRefCount.set(imgIndex, remaining);
    }
  }

  const outTextures = [];
  const textureCosts = [];
  const sourceLabel = (spec) =>
    !spec ? 'generated'
      : spec.mime === 'image/ktx2' ? `ktx2 (${spec.codec || 'basis'})`
      : spec.mime === 'image/jpeg' ? 'jpeg'
      : 'png';
  const blockChainBytes = (width, height, levels) => {
    let total = 0, w = width, h = height;
    for (let i = 0; i < levels; ++i) {
      total += Math.ceil(w / 4) * Math.ceil(h / 4) * 16;
      w = Math.max(1, w >> 1);
      h = Math.max(1, h >> 1);
    }
    return total;
  };
  const recordCost = (name, tex, srcFmt) => {
    const rgbaBytes = tex.mips.reduce((sum, m) => sum + m.byteLength, 0);
    const srgb = tex.format === FORMAT_SRGB8;
    const aligned = tex.width % 4 === 0 && tex.height % 4 === 0;
    const blockBytes = aligned ? blockChainBytes(tex.width, tex.height, tex.mips.length) : rgbaBytes;
    const compressed = reportMode === 'compressed' && aligned;
    textureCosts.push({
      name,
      width: tex.width,
      height: tex.height,
      levels: tex.mips.length,
      sourceFormat: srcFmt,
      storedFormat: compressed ? (srgb ? 'uastcsrgb' : 'uastc') : (srgb ? 'srgb8' : 'rgba8'),
      storedBytes: compressed ? blockBytes : rgbaBytes,
      gpuBytes: compressed
        ? { bc: blockBytes, astc: blockBytes, etc2: rgbaBytes, uncompressed: rgbaBytes }
        : { bc: rgbaBytes, astc: rgbaBytes, etc2: rgbaBytes, uncompressed: rgbaBytes },
      compressedGpuBytes: blockBytes,
    });
  };
  const useAuthoredOrBuildMips = (pixels, srgb, opaque) => {
    const expectedFull = Math.floor(Math.log2(Math.max(pixels.width, pixels.height))) + 1;
    if (Array.isArray(pixels.mips) && pixels.mips.length === expectedFull) {
      const mips = pixels.mips.map((level) => {
        const copy = new Uint8Array(level);
        if (opaque) for (let i = 3; i < copy.length; i += 4) copy[i] = 255;
        return copy;
      });
      return { width: pixels.width, height: pixels.height, format: srgb ? FORMAT_SRGB8 : FORMAT_RGBA8, mips };
    }
    return buildMipChain(pixels.width, pixels.height, pixels.data, srgb, opaque);
  };
  for (const plan of texturePlans) {
    if (plan.kind === 'albedo') {
      const pixels = await acquirePixels(plan.spec);
      const tex = useAuthoredOrBuildMips(pixels, true, plan.opaque);
      releasePixels(plan.spec.index);
      outTextures.push({ name: plan.name, ...tex });
      recordCost(plan.name, tex, sourceLabel(plan.spec));
    } else if (plan.kind === 'lobe') {
      const pixels = await acquirePixels(plan.spec);
      const tex = useAuthoredOrBuildMips(pixels, plan.srgb, false);
      releasePixels(plan.spec.index);
      outTextures.push({ name: plan.name, ...tex });
      recordCost(plan.name, tex, sourceLabel(plan.spec));
    } else if (plan.kind === 'normal') {
      const pixels = await acquirePixels(plan.spec);
      const tex = useAuthoredOrBuildMips(pixels, false, false);
      releasePixels(plan.spec.index);
      outTextures.push({ name: plan.name, ...tex });
      recordCost(plan.name, tex, sourceLabel(plan.spec));
    } else if (plan.kind === 'orm') {
      const mrPixels = plan.mrSpec ? await acquirePixels(plan.mrSpec) : null;
      const aoPixels = plan.aoSpec
        ? plan.aoSpec.index === plan.mrSpec?.index
          ? mrPixels
          : await acquirePixels(plan.aoSpec)
        : null;
      const packed = packOrmBasePixels(mrPixels, aoPixels, plan.occlusionStrength);
      const tex = buildMipChain(packed.width, packed.height, packed.data, false, false);
      if (plan.mrSpec) releasePixels(plan.mrSpec.index);
      if (plan.aoSpec && plan.aoSpec.index !== plan.mrSpec?.index) releasePixels(plan.aoSpec.index);
      outTextures.push({ name: plan.name, ...tex });
      recordCost(plan.name, tex, sourceLabel(plan.mrSpec ?? plan.aoSpec));
    }
  }

  const bytes = serializeScene001({
    nodes: outNodes,
    draws,
    materials: finalMaterials,
    verticesChunks,
    indicesChunks,
    vertexCount,
    indexCount,
    textures: outTextures,
  });

  const stats = {
    vertices: vertexCount,
    triangles: totalDrawnIndices / 3,
    materials: finalMaterials.length,
  };
  // Only the host can choose to apply this view. SCENE001 keeps its own ABI
  // and the import report still describes the default orbit framing.
  if (includeCamera) return { bytes, stats, textures: textureCosts, ...extractCamera(json, orderedNodes) };
  return { bytes, stats, textures: textureCosts };
}
