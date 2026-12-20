// Bounded local glTF 2.0 (.glb) compatibility inspector and author-fix reporter
// for the RaySynapse model viewer. Zero external dependencies, zero network access,
// zero DOM globals, and zero image pixel decoding.

import { gltfLobes, lobeTextures } from './lobes.mjs';

export const REPORT_SCHEMA_VERSION = 1;

// Material lobes, drawn by the viewer with gpu::Quality::lobes. See lobes.mjs.
const LOBE_EXTENSIONS = Object.freeze({
  KHR_materials_transmission: 'see-through glass',
  KHR_materials_volume: 'glass thickness and tint',
  KHR_materials_ior: 'refraction index',
  KHR_materials_sheen: 'cloth sheen',
  KHR_materials_specular: 'specular strength and tint',
  KHR_materials_anisotropy: 'brushed highlights',
});

export const SUPPORTED_EXTENSIONS = Object.freeze([
  'KHR_materials_emissive_strength',
  'KHR_texture_transform',
  'KHR_mesh_quantization',
  ...Object.keys(LOBE_EXTENSIONS),
  'KHR_texture_basisu',
]);

const SUPPORTED_EXTENSION_SET = new Set(SUPPORTED_EXTENSIONS);

export const REPORT_LIMITS = Object.freeze({
  maxGlbBytes: 32 * 1024 * 1024,
  maxJsonBytes: 16 * 1024 * 1024,
  maxNodes: 65536,
  maxDraws: 65536,
  maxMaterials: 16384,
  maxTextures: 4096,
  maxVertices: 2_000_000,
  maxIndices: 6_000_000,
  maxDrawnIndices: 24_000_000,
  maxImageDim: 4096,
  maxImagePixels: 4096 * 4096,
  maxTotalTextureBytes: 256 * 1024 * 1024,
  maxPackBytes: 384 * 1024 * 1024,
  maxNodeDepth: 512,
  maxScanItems: 16384,
  maxIssuesPerBucket: 32,
  maxFixes: 16,
  maxExtensionsListed: 64,
  maxUvSetsListed: 64,
  maxExamplesPerIssue: 4,
  maxStringLength: 120,
  maxSummaryLines: 12,
  maxSummaryChars: 2000,
  maxTextChars: 8000,
});

const GLB_MAGIC = 0x46546c67; // 'glTF'
const GLB_VERSION = 2;
const CHUNK_JSON = 0x4e4f534a; // 'JSON'
const CHUNK_BIN = 0x004e4942; // 'BIN\0'

const MODE_TRIANGLES = 4;
const MODE_TRIANGLE_STRIP = 5;
const MODE_TRIANGLE_FAN = 6;

const FILTER_LINEAR = 9729;
const FILTER_LINEAR_MIPMAP_LINEAR = 9987;
const WRAP_REPEAT = 10497;
const VALID_MAG_FILTERS = new Set([9728, 9729]);
const VALID_MIN_FILTERS = new Set([9728, 9729, 9984, 9985, 9986, 9987]);
const VALID_WRAPS = new Set([33071, 33648, 10497]);

// Keep the metadata-only batch check and live packing in agreement. Only
// inspect samplers reached by a texture. Never stringify arbitrary input.
const SAMPLER_FIELDS = [
  ['magFilter', VALID_MAG_FILTERS, FILTER_LINEAR],
  ['minFilter', VALID_MIN_FILTERS, FILTER_LINEAR_MIPMAP_LINEAR],
  ['wrapS', VALID_WRAPS, WRAP_REPEAT],
  ['wrapT', VALID_WRAPS, WRAP_REPEAT],
];

export function checkTextureSampler(samplers, index) {
  if (index === undefined) return { approximated: false };
  if (!Array.isArray(samplers) || !isNonNegInt(index) || index >= samplers.length) {
    return { error: 'invalid sampler index' + (isNonNegInt(index) ? ' ' + index : '') };
  }
  const record = samplers[index];
  if (!isPlainObject(record)) return { error: `invalid sampler record ${index}` };
  let approximated = false;
  for (const [field, allowed, supported] of SAMPLER_FIELDS) {
    const value = record[field];
    if (value === undefined) continue;
    if (!allowed.has(value)) return { error: `invalid sampler ${field} at samplers[${index}]` };
    if (value !== supported) approximated = true;
  }
  return { approximated };
}

const utf8Decoder = new TextDecoder('utf-8', { fatal: true });

const PBR_APPROX_EXTENSIONS = new Set([
  'KHR_materials_clearcoat',
  'KHR_materials_iridescence',
  'KHR_materials_dispersion',
  'KHR_materials_pbrSpecularGlossiness',
]);

const FIX_CATALOG = Object.freeze({
  'export-glb': Object.freeze({
    severity: 'rejected',
    category: 'container',
    title: 'Export a self-contained binary .glb file',
    action:
      'Re-export as glTF Binary (.glb) so geometry and textures are embedded in one file (in Blender: File -> Export -> glTF 2.0 -> Format: glTF Binary (.glb)).',
  }),
  'reduce-file-size': Object.freeze({
    severity: 'rejected',
    category: 'budget',
    title: 'Reduce .glb file size to 32 MiB or less',
    action:
      'Downscale large textures (1024-2048 px), use JPEG for opaque color/normal maps, decimate high-poly meshes, and purge unused data blocks before exporting.',
  }),
  'disable-draco': Object.freeze({
    severity: 'rejected',
    category: 'compression',
    title: 'Disable Draco mesh compression',
    action:
      'Turn off KHR_draco_mesh_compression on export (in Blender: glTF 2.0 export -> Data -> Mesh -> uncheck Compression) and re-export an uncompressed .glb.',
  }),
  'disable-meshopt': Object.freeze({
    severity: 'rejected',
    category: 'compression',
    title: 'Disable meshopt buffer compression',
    action:
      'Re-export without EXT_meshopt_compression (for example, omit gltfpack -c/-cc or disable meshopt in your exporter) so buffers are uncompressed.',
  }),
  'convert-textures-png-jpeg': Object.freeze({
    severity: 'rejected',
    category: 'texture',
    title: 'Use embedded PNG or JPEG textures',
    action:
      'Replace KTX2, WebP, or unsupported image formats with embedded 8-bit PNG or JPEG textures (in Blender: glTF 2.0 export -> Data -> Material -> Images: Automatic or JPEG).',
  }),
  'resize-textures': Object.freeze({
    severity: 'rejected',
    category: 'texture',
    title: 'Keep textures within 4096x4096 and 256 MiB total',
    action:
      'Resize images to 4096x4096 or smaller (2048x2048 recommended for web) and share packed ORM textures across materials to stay under the 256 MiB decoded texture budget.',
  }),
  'fix-image-payload': Object.freeze({
    severity: 'rejected',
    category: 'texture',
    title: 'Re-encode corrupt or mismatched image textures',
    action:
      'Re-save affected textures as standard 8-bit PNG or baseline JPEG with matching MIME types and re-export the .glb.',
  }),
  'bake-single-uv': Object.freeze({
    severity: 'rejected',
    category: 'uv',
    title: 'Bake all material maps onto one UV set',
    action:
      'SCENE001 stores one UV set per primitive. In Blender, bake baseColor, normal, metallicRoughness, and occlusion onto one UV map with identical Mapping/KHR_texture_transform values, and ensure meshes have TEXCOORD_0.',
  }),
  'bake-occlusion-uv': Object.freeze({
    severity: 'approximated',
    category: 'uv',
    title: 'Align occlusionTexture with the primary UV set',
    action:
      'Bake ambient occlusion onto the same UV map and texture transform as baseColor/normal/metallicRoughness (or pack AO into the Red channel of the metallicRoughness map) so occlusion is not skipped.',
  }),
  'remove-required-extension': Object.freeze({
    severity: 'rejected',
    category: 'extension',
    title: 'Remove unsupported required glTF extensions',
    action:
      'Disable unsupported extensions in your exporter so they are not listed in extensionsRequired; only KHR_materials_emissive_strength, KHR_texture_transform, and KHR_mesh_quantization are supported.',
  }),
  'bake-rig-pose': Object.freeze({
    severity: 'approximated',
    category: 'rig',
    title: 'Bake animation, skinning, or morphs for a posed preview',
    action:
      'The static viewer currently imports bind/rest pose. To inspect a posed frame, duplicate the mesh in Blender, apply Armature/Shape Keys (Object -> Convert -> Mesh), and export the baked .glb.',
  }),
  'replace-emissive-texture': Object.freeze({
    severity: 'approximated',
    category: 'material',
    title: 'Use emissiveFactor instead of emissiveTexture',
    action:
      'SCENE001 uses uniform emissiveFactor and KHR_materials_emissive_strength. Split glowing regions by material. For a flat, opaque pixel sign, run node examples/model-viewer/light-panel.mjs sign.png sign.glb.',
  }),
  'fix-material-alpha': Object.freeze({
    severity: 'rejected',
    category: 'material',
    title: 'Fix invalid material alpha or doubleSided settings',
    action:
      'Set alphaMode to OPAQUE, MASK, or BLEND, use a finite non-negative alphaCutoff for MASK (default 0.5), set doubleSided to true or false, and re-export the GLB.',
  }),
  'fix-normal-scale': Object.freeze({
    severity: 'rejected',
    category: 'material',
    title: 'Keep normalTexture.scale within [0, 8]',
    action:
      'Set normalTexture.scale to a finite number in [0, 8] (default 1) and re-export the GLB.',
  }),
  'fix-occlusion-strength': Object.freeze({
    severity: 'rejected',
    category: 'material',
    title: 'Keep occlusionTexture.strength within [0, 1]',
    action:
      'Set occlusionTexture.strength to a finite number in [0, 1] (default 1) and re-export the GLB.',
  }),
  'fix-pbr-factors': Object.freeze({
    severity: 'rejected',
    category: 'material',
    title: 'Check the material factors before export',
    action:
      'Use four base colour channels, metallic and roughness in [0, 1]. Use three non-negative emission channels and a non-negative strength. Keep each multiplied channel at or below 65504.',
  }),
  'simplify-pbr-extensions': Object.freeze({
    severity: 'approximated',
    category: 'extension',
    title: 'Approximate advanced material extensions in base PBR',
    action:
      'Clearcoat, iridescence, unlit and similar extensions fall back to standard metallic-roughness PBR. Transmission, volume, IOR, sheen, specular and anisotropy factors draw at Cinematic. Tune Principled BSDF Base Color, Metallic, Roughness, Normal, and Alpha sockets directly.',
  }),
  'realize-gpu-instances': Object.freeze({
    severity: 'approximated',
    category: 'extension',
    title: 'Realize GPU instances into regular scene nodes',
    action:
      'EXT_mesh_gpu_instancing is ignored. In Blender, run Ctrl+A -> Make Instances Real (or export regular node instances referencing a shared mesh) before exporting .glb.',
  }),
  'adjust-sampler-uvs': Object.freeze({
    severity: 'approximated',
    category: 'texture',
    title: 'Keep UVs inside [0, 1] when relying on clamped samplers',
    action:
      'Non-default sampler wrap/filter modes are approximated with REPEAT + trilinear mipmap filtering. Add UV padding or keep UVs within [0, 1] to avoid edge bleed.',
  }),
  'fix-texture-sampler': Object.freeze({
    severity: 'rejected',
    category: 'texture',
    title: 'Fix invalid texture sampler definitions',
    action:
      'Check the sampler index. Use 33071, 33648 or 10497 for wrap, 9728 or 9729 for magnification and 9728, 9729 or 9984-9987 for minification. For default sampling, omit the sampler index and re-export the GLB.',
  }),
  'convert-to-triangles': Object.freeze({
    severity: 'approximated',
    category: 'geometry',
    title: 'Convert points and lines to triangulated meshes',
    action:
      'Points and line primitives are skipped by the raster viewer. Convert curves or wireframes to mesh geometry before export, or remove helper line/point objects.',
  }),
  'ensure-triangle-mesh': Object.freeze({
    severity: 'rejected',
    category: 'geometry',
    title: 'Include at least one triangle mesh in the scene',
    action:
      'Make sure the exported scene contains at least one visible mesh with triangle faces (in Blender: enable Include -> Visible Objects and convert curves/text to meshes).',
  }),
  'fix-scene-transforms': Object.freeze({
    severity: 'rejected',
    category: 'geometry',
    title: 'Fix invalid node hierarchy or singular transforms',
    action:
      'Remove zero-scale or projective transforms (in Blender: Ctrl+A -> All Transforms) and ensure the scene graph is an acyclic tree within depth 512.',
  }),
  'reduce-geometry-budget': Object.freeze({
    severity: 'rejected',
    category: 'budget',
    title: 'Reduce mesh complexity to fit viewer budgets',
    action:
      'Keep the scene within 2M vertices, 6M indices, 8M drawn triangles, 65,536 draws, and 384 MiB packed size by decimating dense meshes and merging materials.',
  }),
  'fix-corrupt-glb': Object.freeze({
    severity: 'rejected',
    category: 'container',
    title: 'Re-export a valid glTF 2.0 binary (.glb)',
    action:
      'The file header, JSON chunk, or binary accessors are malformed or truncated. Re-export cleanly from your authoring tool and verify the file with glTF Validator.',
  }),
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

const MATERIAL_FACTORS = new Map([
  ['factor', ['material factor', 'fix-pbr-factors']],
  ['normal_scale', ['normalTexture.scale', 'fix-normal-scale']],
  ['occlusion_strength', ['occlusionTexture.strength', 'fix-occlusion-strength']],
]);

// Keep the metadata-only check and the values written to SCENE001 in sync.
// As in the pack format, negative normal scale is unsupported.
export function readMaterialFactors(mat, name, warn) {
  function invalid(field, kind = 'factor') {
    throw Object.assign(new Error(`Material "${name}": invalid ${field}`), {
      code: 'material.invalid_' + kind,
    });
  }

  function scalar(value, field, max = 1, kind = 'factor', rejectNegative = false) {
    if (!Number.isFinite(value) || !Number.isFinite(Math.fround(value)) || (rejectNegative && value < 0)) {
      invalid(field, kind);
    }
    if (value >= 0 && value <= max) return value;
    warn(`Material "${name}" ${field} (${value}) was clamped to [0, ${max}]`, kind);
    return Math.max(0, Math.min(max, value));
  }

  const pbr = mat.pbrMetallicRoughness ?? {};
  if (!isPlainObject(pbr)) invalid('pbrMetallicRoughness');
  const rgba = pbr.baseColorFactor ?? [1, 1, 1, 1];
  if (!Array.isArray(rgba) || rgba.length !== 4) invalid('baseColorFactor');
  const base = rgba.map((v, k) => scalar(v, `baseColorFactor[${k}]`));
  const roughness = scalar(pbr.roughnessFactor ?? 1, 'roughnessFactor');
  const metallic = scalar(pbr.metallicFactor ?? 1, 'metallicFactor');

  const ext = mat.extensions?.KHR_materials_emissive_strength;
  if (ext !== undefined && !isPlainObject(ext)) invalid('KHR_materials_emissive_strength');
  const strength = ext?.emissiveStrength === undefined ? 1 : ext.emissiveStrength;
  if (!Number.isFinite(strength) || !Number.isFinite(Math.fround(strength)) || strength < 0)
    invalid('emissiveStrength');
  const rgb = mat.emissiveFactor ?? [0, 0, 0];
  if (!Array.isArray(rgb) || rgb.length !== 3) invalid('emissiveFactor');
  const emissive = rgb.map((v, k) => {
    if (!Number.isFinite(v) || !Number.isFinite(Math.fround(v)) || v < 0) invalid(`emissiveFactor[${k}]`);
    return scalar(v * strength, `emissive[${k}]`, 65504);
  });

  const normal = mat.normalTexture;
  const ao = mat.occlusionTexture;
  if (normal !== undefined && !isPlainObject(normal)) invalid('normalTexture');
  if (ao !== undefined && !isPlainObject(ao)) invalid('occlusionTexture');
  const normalScale = normal?.scale === undefined
    ? 1
    : scalar(normal.scale, 'normalTexture.scale', 8, 'normal_scale', true);
  const occlusionStrength = ao?.strength === undefined
    ? 1
    : scalar(ao.strength, 'occlusionTexture.strength', 1, 'occlusion_strength');
  return { base, emissive, roughness, metallic, normalScale, occlusionStrength };
}

const ALPHA_FIELDS = new Map([
  ['material.invalid_alpha_mode', 'alphaMode'],
  ['material.invalid_alpha_cutoff', 'alphaCutoff'],
  ['material.invalid_double_sided', 'doubleSided flag'],
]);

// Apply the same defaults and validation during metadata inspection and live packing.
export function checkMaterialAlpha(mat, name) {
  const mode = mat.alphaMode ?? 'OPAQUE';
  const cutoff = mode === 'MASK' ? mat.alphaCutoff ?? 0.5 : 0;
  let code;
  if (mode !== 'OPAQUE' && mode !== 'MASK' && mode !== 'BLEND') {
    code = 'material.invalid_alpha_mode';
  } else if (typeof cutoff !== 'number' || !Number.isFinite(Math.fround(cutoff)) || cutoff < 0) {
    code = 'material.invalid_alpha_cutoff';
  } else if (typeof (mat.doubleSided ?? false) !== 'boolean') {
    code = 'material.invalid_double_sided';
  }
  if (!code) return null;
  const detail = `Material "${name}": invalid ${ALPHA_FIELDS.get(code)}`;
  return Object.assign(new Error(detail), { code });
}

function hasOwn(obj, key) {
  return obj !== null && typeof obj === 'object' && Object.prototype.hasOwnProperty.call(obj, key);
}

function sanitizeText(value, maxLen = REPORT_LIMITS.maxStringLength) {
  if (typeof value !== 'string') return '';
  let out = '';
  let prevSpace = false;
  for (let i = 0; i < value.length && out.length <= maxLen + 1; i++) {
    const code = value.charCodeAt(i);
    if (code < 0x20 || code === 0x7f) {
      if (!prevSpace && out.length > 0) {
        out += ' ';
        prevSpace = true;
      }
      continue;
    }
    const ch = value[i];
    if (ch === ' ' || ch === '\t') {
      if (!prevSpace && out.length > 0) {
        out += ' ';
        prevSpace = true;
      }
    } else {
      out += ch;
      prevSpace = false;
    }
  }
  out = out.trim();
  if (out.length > maxLen) {
    return `${out.slice(0, Math.max(1, maxLen - 1)).trimEnd()}…`;
  }
  return out;
}

function formatBytesShort(bytes) {
  if (!Number.isFinite(bytes) || bytes < 0) return '0 B';
  if (bytes < 1024) return `${Math.round(bytes)} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KiB`;
  return `${(bytes / (1024 * 1024)).toFixed(2)} MiB`;
}

function formatCountShort(n) {
  if (!Number.isFinite(n) || n < 0) return '0';
  return Math.round(n).toLocaleString('en-US');
}

function mipChainByteLength(width, height) {
  let w = width;
  let h = height;
  let total = 0;
  for (let step = 0; step < 32; step++) {
    total += w * h * 4;
    if (w === 1 && h === 1) break;
    w = Math.max(1, w >> 1);
    h = Math.max(1, h >> 1);
  }
  return total;
}

function sniffImageHeaderBounded(bytes) {
  if (!(bytes instanceof Uint8Array) || bytes.byteLength < 8) {
    return { kind: 'corrupt', mime: null, width: 0, height: 0 };
  }
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);

  // PNG: 89 50 4E 47 0D 0A 1A 0A
  if (
    bytes[0] === 0x89 &&
    bytes[1] === 0x50 &&
    bytes[2] === 0x4e &&
    bytes[3] === 0x47 &&
    bytes[4] === 0x0d &&
    bytes[5] === 0x0a &&
    bytes[6] === 0x1a &&
    bytes[7] === 0x0a
  ) {
    if (bytes.byteLength < 24) {
      return { kind: 'corrupt', mime: 'image/png', width: 0, height: 0 };
    }
    const ihdrLen = dv.getUint32(8, false);
    const isIhdr =
      bytes[12] === 0x49 && bytes[13] === 0x48 && bytes[14] === 0x44 && bytes[15] === 0x52;
    if (!isIhdr || ihdrLen !== 13) {
      return { kind: 'corrupt', mime: 'image/png', width: 0, height: 0 };
    }
    const width = dv.getUint32(16, false);
    const height = dv.getUint32(20, false);
    return { kind: 'png', mime: 'image/png', width, height };
  }

  // JPEG: FF D8 FF
  if (bytes[0] === 0xff && bytes[1] === 0xd8 && bytes[2] === 0xff) {
    let width = 0;
    let height = 0;
    let pos = 2;
    for (let segs = 0; segs < 256 && pos + 2 <= bytes.byteLength; segs++) {
      if (bytes[pos++] !== 0xff) break;
      while (pos < bytes.byteLength && bytes[pos] === 0xff) pos++;
      if (pos >= bytes.byteLength) break;
      const marker = bytes[pos++];
      if (marker === 0x01 || (marker >= 0xd0 && marker <= 0xd8)) continue;
      if (marker === 0xd9) break;
      if (pos + 2 > bytes.byteLength) break;
      const segLen = dv.getUint16(pos, false);
      if (segLen < 2 || segLen > bytes.byteLength - pos) break;
      if (marker >= 0xc0 && marker <= 0xc2 && segLen >= 8) {
        height = dv.getUint16(pos + 3, false);
        width = dv.getUint16(pos + 5, false);
        return { kind: 'jpeg', mime: 'image/jpeg', width, height };
      }
      pos += segLen;
      if (marker === 0xda) break;
    }
    return { kind: 'corrupt', mime: 'image/jpeg', width, height };
  }

  // KTX2: AB 4B 54 58 20 32 30 BB 0D 0A 1A 0A (80-byte header)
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
      return { kind: 'corrupt', mime: 'image/ktx2', width: 0, height: 0 };
    }
    const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const width = dv.getUint32(20, true);
    const height = dv.getUint32(24, true);
    const levels = Math.max(1, dv.getUint32(40, true));
    const dfdOffset = dv.getUint32(48, true);
    const dfdLength = dv.getUint32(52, true);
    let codec = 'basis';
    if (dfdOffset >= 80 && dfdLength >= 28 && dfdOffset + dfdLength <= bytes.byteLength) {
      const model = dv.getUint8(dfdOffset + 12);
      if (model === 166) codec = 'uastc';
      else if (model === 163) codec = 'etc1s';
    }
    return { kind: 'ktx2', mime: 'image/ktx2', width, height, levels, codec };
  }

  // WebP: RIFF....WEBP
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
    return { kind: 'webp', mime: 'image/webp', width: 0, height: 0 };
  }

  return { kind: 'unknown', mime: null, width: 0, height: 0 };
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

function readSlotUvMapping(slot) {
  if (!isPlainObject(slot)) return null;
  let texCoord = isNonNegInt(slot.texCoord) ? slot.texCoord : 0;
  let offset = [0, 0];
  let scale = [1, 1];
  let rotation = 0;
  let hasTransform = false;

  if (isPlainObject(slot.extensions) && isPlainObject(slot.extensions.KHR_texture_transform)) {
    const ext = slot.extensions.KHR_texture_transform;
    hasTransform = true;
    if (isNonNegInt(ext.texCoord)) texCoord = ext.texCoord;
    if (
      Array.isArray(ext.offset) &&
      ext.offset.length === 2 &&
      ext.offset.every((v) => typeof v === 'number' && Number.isFinite(v))
    ) {
      offset = [ext.offset[0], ext.offset[1]];
    }
    if (
      Array.isArray(ext.scale) &&
      ext.scale.length === 2 &&
      ext.scale.every((v) => typeof v === 'number' && Number.isFinite(v))
    ) {
      scale = [ext.scale[0], ext.scale[1]];
    }
    if (typeof ext.rotation === 'number' && Number.isFinite(ext.rotation)) {
      rotation = ext.rotation;
    }
  }

  return { texCoord, offset, scale, rotation, hasTransform };
}

function createReportBuilder(fileName, byteLength) {
  const buckets = {
    supported: new Map(),
    approximated: new Map(),
    rejected: new Map(),
  };
  const usedFeatures = [];
  const usedFeatureSet = new Set();
  const warnings = [];
  const warningSet = new Set();
  const fixesMap = new Map();
  let truncated = false;
  let primaryError = null;

  function markTruncated() {
    truncated = true;
  }

  function addUsedFeature(code) {
    if (usedFeatureSet.has(code)) return;
    if (usedFeatures.length >= REPORT_LIMITS.maxIssuesPerBucket * 3) {
      truncated = true;
      return;
    }
    usedFeatureSet.add(code);
    usedFeatures.push(code);
  }

  function addWarning(message) {
    const clean = sanitizeText(String(message ?? ''), 240);
    if (!clean || warningSet.has(clean)) return;
    if (warnings.length >= REPORT_LIMITS.maxIssuesPerBucket) {
      truncated = true;
      return;
    }
    warningSet.add(clean);
    warnings.push(clean);
  }

  function recordFix(fixId, code, itemStatus = 'approximated') {
    if (!fixId || !hasOwn(FIX_CATALOG, fixId)) return;
    const def = FIX_CATALOG[fixId];
    const severity = itemStatus === 'rejected' ? 'rejected' : 'approximated';
    const existing = fixesMap.get(fixId);
    if (existing) {
      if (severity === 'rejected') existing.severity = 'rejected';
      if (code && !existing.codes.includes(code) && existing.codes.length < 16) {
        existing.codes.push(code);
      }
      return;
    }
    if (fixesMap.size >= REPORT_LIMITS.maxFixes) {
      truncated = true;
      return;
    }
    fixesMap.set(fixId, {
      id: fixId,
      severity,
      category: def.category,
      title: def.title,
      action: def.action,
      codes: code ? [code] : [],
    });
  }

  function addItem(status, { code, category, title, detail, count = 1, example = null, fixId = null }) {
    addUsedFeature(code);
    const map = buckets[status];
    if (!map) return;
    const existing = map.get(code);
    if (existing) {
      existing.count += count;
      if (
        example !== null &&
        example !== undefined &&
        existing.examples.length < REPORT_LIMITS.maxExamplesPerIssue
      ) {
        const cleanEx = sanitizeText(String(example), 80);
        if (cleanEx && !existing.examples.includes(cleanEx)) {
          existing.examples.push(cleanEx);
        }
      }
      if (fixId) {
        if (!existing.fixId) existing.fixId = fixId;
        recordFix(fixId, code, status);
      }
      return;
    }
    if (map.size >= REPORT_LIMITS.maxIssuesPerBucket) {
      truncated = true;
      return;
    }
    const examples = [];
    if (example !== null && example !== undefined) {
      const cleanEx = sanitizeText(String(example), 80);
      if (cleanEx) examples.push(cleanEx);
    }
    map.set(code, {
      code,
      category,
      status,
      title: sanitizeText(title, REPORT_LIMITS.maxStringLength),
      detail: sanitizeText(detail, 260),
      count,
      examples,
      fixId,
    });
    if (fixId) {
      recordFix(fixId, code, status);
    }
  }

  function setPrimaryError(msg) {
    if (!primaryError && msg) {
      primaryError = sanitizeText(String(msg), 260);
    }
  }

  function build(fileInfo, stats, extInfo, packed) {
    const supported = Array.from(buckets.supported.values());
    const approximated = Array.from(buckets.approximated.values());
    const rejected = Array.from(buckets.rejected.values());

    // Order fixes: rejected first, then approximated
    const fixes = Array.from(fixesMap.values()).sort((a, b) => {
      if (a.severity === b.severity) return 0;
      return a.severity === 'rejected' ? -1 : 1;
    });

    if (truncated) addWarning('Report shortened for size. Review the packed model for missing details.');
    let status = 'compatible';
    if (rejected.length > 0 || primaryError) {
      status = 'rejected';
    } else if (approximated.length > 0 || warnings.length > 0) {
      status = 'compatible_with_warnings';
    }

    const ok = status !== 'rejected';
    const badge = status === 'rejected' ? 'Rejected' : status === 'compatible_with_warnings' ? 'Warnings' : 'Ready';
    const toastTone = status === 'rejected' ? 'error' : status === 'compatible_with_warnings' ? 'warn' : 'info';

    let headline;
    if (status === 'rejected') {
      const lead = rejected[0]?.title || primaryError || 'GLB cannot be imported';
      const extra = rejected.length > 1 ? ` (+${rejected.length - 1} more)` : '';
      headline = `Cannot import: ${lead}${extra}.`;
    } else if (status === 'compatible_with_warnings') {
      const count = approximated.length || warnings.length;
      const names = approximated
        .slice(0, 2)
        .map((item) => item.title.toLowerCase())
        .join(', ');
      headline = names
        ? `Compatible with ${count} ${count === 1 ? 'approximation' : 'approximations'} (${names}).`
        : `Compatible with ${count} ${count === 1 ? 'warning' : 'warnings'}.`;
    } else {
      headline = packed
        ? 'Fully compatible with the RaySynapse viewer.'
        : 'No unsupported features found in metadata. Pack the model to validate its data.';
    }

    return {
      schemaVersion: REPORT_SCHEMA_VERSION,
      ok,
      status,
      file: {
        name: fileName ? sanitizeText(fileName, REPORT_LIMITS.maxStringLength) : null,
        byteLength,
        isGlb: fileInfo.isGlb,
        gltfVersion: fileInfo.gltfVersion,
        minVersion: fileInfo.minVersion,
        generator: fileInfo.generator,
      },
      stats,
      extensions: extInfo,
      features: {
        used: usedFeatures,
        supported,
        approximated,
        rejected,
      },
      fixes,
      warnings,
      error: primaryError || (rejected[0]?.detail ?? null),
      summary: {
        badge,
        toastTone,
        headline,
        counts: {
          supported: supported.length,
          approximated: approximated.length,
          rejected: rejected.length,
          fixes: fixes.length,
        },
      },
      truncated,
    };
  }

  return {
    addItem,
    addWarning,
    markTruncated,
    setPrimaryError,
    hasRejected: () => buckets.rejected.size > 0,
    hasCode: (status, code) => Boolean(buckets[status]?.has(code)),
    build,
  };
}

function classifyPackError(errorMessage, builder, errorCode = null, example = null) {
  const msg = sanitizeText(String(errorMessage ?? ''), 260);
  if (!msg) return;
  builder.setPrimaryError(msg);

  const rejectOnce = (item) => {
    if (!builder.hasCode('rejected', item.code)) {
      builder.addItem('rejected', item);
    }
  };

  if (errorCode === CAMERA_ERROR_CODE) {
    rejectOnce({
      code: CAMERA_ERROR_CODE,
      category: 'scene',
      title: 'Invalid glTF camera definition',
      detail: msg,
      fixId: 'fix-corrupt-glb',
    });
    return;
  }
  const factor = typeof errorCode === 'string' && errorCode.startsWith('material.invalid_')
    ? MATERIAL_FACTORS.get(errorCode.slice('material.invalid_'.length))
    : null;
  if (factor) {
    const item = {
      code: errorCode,
      category: 'material',
      title: 'Invalid ' + factor[0],
      detail: msg,
      example,
      fixId: factor[1],
    };
    // Each referenced material contributes once. The later pack error repeats
    // the first rejection and has no separate example.
    if (example !== null) builder.addItem('rejected', item);
    else rejectOnce(item);
    return;
  }
  if (ALPHA_FIELDS.has(errorCode)) {
    rejectOnce({
      code: errorCode,
      category: 'material',
      title: 'Invalid material ' + ALPHA_FIELDS.get(errorCode),
      detail: msg,
      fixId: 'fix-material-alpha',
    });
    return;
  }

  if (/KHR_draco_mesh_compression/i.test(msg)) {
    rejectOnce({
      code: 'compression.draco',
      category: 'compression',
      title: 'Draco mesh compression',
      detail: msg,
      fixId: 'disable-draco',
    });
    return;
  }
  if (/EXT_meshopt_compression/i.test(msg)) {
    rejectOnce({
      code: 'compression.meshopt',
      category: 'compression',
      title: 'Meshopt buffer compression',
      detail: msg,
      fixId: 'disable-meshopt',
    });
    return;
  }
  if (/KTX2|KHR_texture_basisu/i.test(msg)) {
    rejectOnce({
      code: 'texture.ktx2',
      category: 'texture',
      title: 'KTX2 texture format',
      detail: msg,
      fixId: 'convert-textures-png-jpeg',
    });
    return;
  }
  if (/WebP|EXT_texture_webp/i.test(msg)) {
    rejectOnce({
      code: 'texture.webp',
      category: 'texture',
      title: 'WebP texture format',
      detail: msg,
      fixId: 'convert-textures-png-jpeg',
    });
    return;
  }
  if (/External URI/i.test(msg)) {
    rejectOnce({
      code: 'container.external_uri',
      category: 'container',
      title: 'External buffer or image URI',
      detail: msg,
      fixId: 'export-glb',
    });
    return;
  }
  if (/one UV set|TEXCOORD_/i.test(msg)) {
    rejectOnce({
      code: 'uv.mismatch_required',
      category: 'uv',
      title: 'Incompatible UV set or transform',
      detail: msg,
      fixId: 'bake-single-uv',
    });
    return;
  }
  if (/exceed maximum allowed|exceeds maximum dimensions|Decoded textures exceed/i.test(msg)) {
    rejectOnce({
      code: 'texture.budget',
      category: 'texture',
      title: 'Texture dimension or memory budget exceeded',
      detail: msg,
      fixId: 'resize-textures',
    });
    return;
  }
  if (/: invalid sampler (?:index|record|magFilter|minFilter|wrapS|wrapT)\b/i.test(msg)) {
    rejectOnce({
      code: 'texture.invalid_sampler',
      category: 'texture',
      title: 'Invalid texture sampler',
      detail: msg,
      fixId: 'fix-texture-sampler',
    });
    return;
  }
  if (/MIME type mismatch|PNG|JPEG|image \d+/i.test(msg)) {
    rejectOnce({
      code: 'texture.invalid',
      category: 'texture',
      title: 'Unsupported or corrupt texture image',
      detail: msg,
      fixId: 'fix-image-payload',
    });
    return;
  }
  if (/32 MiB|maximum size/i.test(msg)) {
    rejectOnce({
      code: 'budget.file_size',
      category: 'budget',
      title: 'File exceeds 32 MiB limit',
      detail: msg,
      fixId: 'reduce-file-size',
    });
    return;
  }
  if (/Unsupported required glTF extension/i.test(msg)) {
    rejectOnce({
      code: 'extension.required_unsupported',
      category: 'extension',
      title: 'Unsupported required extension',
      detail: msg,
      fixId: 'remove-required-extension',
    });
    return;
  }
  if (/no triangle geometry/i.test(msg)) {
    rejectOnce({
      code: 'geometry.no_triangles',
      category: 'geometry',
      title: 'No triangle geometry in scene',
      detail: msg,
      fixId: 'ensure-triangle-mesh',
    });
    return;
  }
  if (/Cycle|multiple parents|depth|singular|non-affine|non-unit|both matrix and TRS/i.test(msg)) {
    rejectOnce({
      code: 'geometry.invalid_transform',
      category: 'geometry',
      title: 'Invalid node hierarchy or transform',
      detail: msg,
      fixId: 'fix-scene-transforms',
    });
    return;
  }
  if (/maximum vertex|maximum index|drawn triangle|maximum draw|maximum node|maximum material|maximum texture|memory budget|memory limit/i.test(msg)) {
    rejectOnce({
      code: 'budget.geometry',
      category: 'budget',
      title: 'Scene exceeds viewer geometry or memory budget',
      detail: msg,
      fixId: 'reduce-geometry-budget',
    });
    return;
  }

  rejectOnce({
    code: 'container.validation_error',
    category: 'container',
    title: 'glTF validation failed',
    detail: msg,
    fixId: 'fix-corrupt-glb',
  });
}

function classifyPackWarning(warningMessage, builder) {
  const msg = sanitizeText(String(warningMessage ?? ''), 240);
  if (!msg) return;
  builder.addWarning(msg);

  if (/Replaced degenerate zero-length vertex normal/i.test(msg)) {
    builder.addItem('approximated', {
      code: 'geometry.degenerate_normals',
      category: 'geometry',
      title: 'Degenerate vertex normals replaced',
      detail: msg,
    });
  } else if (/Clamped out-of-range COLOR_0/i.test(msg)) {
    builder.addItem('approximated', {
      code: 'geometry.clamped_vertex_colors',
      category: 'geometry',
      title: 'Vertex colors clamped to [0, 1]',
      detail: msg,
    });
  } else if (/was clamped to/i.test(msg)) {
    builder.addItem('approximated', {
      code: 'material.clamped_factor',
      category: 'material',
      title: 'Material factor clamped to valid range',
      detail: msg,
    });
  } else if (/Ignoring unknown GLB chunk/i.test(msg)) {
    builder.addItem('approximated', {
      code: 'container.unknown_chunk',
      category: 'container',
      title: 'Unknown GLB chunk ignored',
      detail: msg,
    });
  }
}

function extractBytes(input) {
  // Detached buffers and their views no longer contain readable input.
  try {
    if (input instanceof ArrayBuffer) return new Uint8Array(input);
    if (ArrayBuffer.isView(input)) return new Uint8Array(input.buffer, input.byteOffset, input.byteLength);
  } catch {
    return null;
  }
  return null;
}

function looksLikeJsonText(bytes) {
  const limit = Math.min(bytes.byteLength, 64);
  for (let i = 0; i < limit; i++) {
    const b = bytes[i];
    if (b === 0x20 || b === 0x09 || b === 0x0a || b === 0x0d) continue;
    // UTF-8 BOM
    if (i === 0 && bytes.byteLength >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf) {
      i = 2;
      continue;
    }
    return b === 0x7b; // '{'
  }
  return false;
}

function emptyStats(packStats = null) {
  return {
    scenes: 0,
    nodes: 0,
    meshes: 0,
    primitives: 0,
    materials: packStats?.materials ?? 0,
    textures: 0,
    images: 0,
    animations: 0,
    skins: 0,
    morphTargets: 0,
    uvSets: [],
    vertices: packStats?.vertices ?? null,
    triangles: packStats?.triangles ?? null,
  };
}

function emptyExtensions() {
  return {
    used: [],
    required: [],
    supported: [],
    unsupportedOptional: [],
    unsupportedRequired: [],
  };
}

class ContainerError extends Error {
  constructor(code, message) {
    super(message);
    this.code = code;
  }
}

export const CAMERA_ERROR_CODE = 'scene.invalid_camera';

export function formatCameraOmittedMessage(firstPath) {
  return `The pack omits cameras. The web viewer opens in orbit and can use a supported file camera separately. First camera at ${firstPath}.`;
}

export function createCameraError(message) {
  return Object.assign(new Error(message), { code: CAMERA_ERROR_CODE });
}

const CAMERA_PROJECTION_SPECS = Object.freeze({
  perspective: [
    ['yfov', true, (v) => v > 0],
    ['znear', true, (v) => v > 0],
    ['zfar', false, (v, p) => v > p.znear],
    ['aspectRatio', false, (v) => v > 0],
  ],
  orthographic: [
    ['xmag', true, (v) => v !== 0],
    ['ymag', true, (v) => v !== 0],
    ['znear', true, (v) => v >= 0],
    ['zfar', true, (v, p) => v > p.znear],
  ],
});

// Shared with pack-glb. Validates glTF 2.0 §5.12-§5.14 camera references.
export function validateGltfCamera(rawCameras, cameraIndex, nodeIndex, validatedCameras = null) {
  const refPath = `nodes[${nodeIndex}].camera`;
  const fail = (path, message) => ({ ok: false, path, message });
  if (!isNonNegInt(cameraIndex) || !Array.isArray(rawCameras) || cameraIndex >= rawCameras.length) {
    return fail(refPath, `Invalid camera reference at ${refPath}`);
  }
  if (validatedCameras?.has(cameraIndex)) return { ok: true, path: refPath };
  const camPath = `cameras[${cameraIndex}]`;
  const cam = rawCameras[cameraIndex];
  if (!isPlainObject(cam)) return fail(camPath, `Invalid camera object at ${camPath}`);
  if (typeof cam.type !== 'string' || !hasOwn(CAMERA_PROJECTION_SPECS, cam.type)) {
    const kind = typeof cam.type === 'string' ? ` "${sanitizeText(cam.type, 40)}"` : '';
    return fail(`${camPath}.type`, `Invalid camera type${kind} at ${camPath}.type`);
  }
  const other = cam.type === 'perspective' ? 'orthographic' : 'perspective';
  if (cam[other] !== undefined) {
    return fail(`${camPath}.${other}`, `Camera at ${camPath} must not define ${other}`);
  }
  const proj = cam[cam.type];
  if (!isPlainObject(proj)) {
    return fail(`${camPath}.${cam.type}`, `Missing or invalid ${cam.type} projection at ${camPath}.${cam.type}`);
  }
  for (const [key, required, valid] of CAMERA_PROJECTION_SPECS[cam.type]) {
    const val = proj[key];
    if (val === undefined) {
      if (required) return fail(`${camPath}.${cam.type}.${key}`, `Missing ${key} at ${camPath}.${cam.type}.${key}`);
      continue;
    }
    if (typeof val !== 'number' || !Number.isFinite(val) || !valid(val, proj)) {
      return fail(`${camPath}.${cam.type}.${key}`, `Invalid ${key} at ${camPath}.${cam.type}.${key}`);
    }
  }
  validatedCameras?.add(cameraIndex);
  return { ok: true, path: refPath };
}

// Shared with pack-glb. Never parse a second copy, including on malformed input.
export function readGlbContainer(input, warn = () => {}) {
  const bytes = extractBytes(input);
  if (!bytes) {
    throw new ContainerError('container.invalid_input', 'Expected an ArrayBuffer containing a GLB file');
  }
  if (bytes.byteLength < 12) {
    throw new ContainerError('container.truncated', 'GLB file is truncated (smaller than 12-byte header)');
  }
  if (bytes.byteLength > REPORT_LIMITS.maxGlbBytes) {
    throw new ContainerError('budget.file_size', `GLB file exceeds maximum size of ${REPORT_LIMITS.maxGlbBytes} bytes (32 MiB)`);
  }

  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const magic = dv.getUint32(0, true);
  if (magic !== GLB_MAGIC) {
    throw new ContainerError('container.bad_magic', 'Invalid GLB magic header');
  }
  const version = dv.getUint32(4, true);
  if (version !== GLB_VERSION) {
    throw new ContainerError('container.unsupported_version', `Unsupported GLB version ${version}; expected version 2`);
  }
  const declaredLength = dv.getUint32(8, true);
  if (declaredLength < 12 || declaredLength !== bytes.byteLength) {
    throw new ContainerError(
      'container.length_mismatch',
      `GLB length mismatch: header declares ${declaredLength} bytes, got ${bytes.byteLength}`,
    );
  }

  let offset = 12;
  if (offset + 8 > bytes.byteLength) {
    throw new ContainerError('container.missing_json', 'GLB is missing the required JSON chunk');
  }
  const jsonLength = dv.getUint32(offset, true);
  const jsonType = dv.getUint32(offset + 4, true);
  offset += 8;

  if (jsonType !== CHUNK_JSON) {
    throw new ContainerError('container.first_chunk_not_json', 'First GLB chunk must be JSON');
  }
  if (jsonLength === 0 || jsonLength > REPORT_LIMITS.maxJsonBytes || jsonLength % 4 !== 0) {
    throw new ContainerError('container.invalid_json_length', 'Invalid GLB JSON chunk length');
  }
  if (jsonLength > bytes.byteLength - offset) {
    throw new ContainerError('container.truncated_json', 'Truncated GLB JSON chunk');
  }

  let jsonText;
  try {
    jsonText = utf8Decoder.decode(bytes.subarray(offset, offset + jsonLength));
  } catch {
    throw new ContainerError('container.invalid_utf8', 'Invalid UTF-8 in GLB JSON chunk');
  }
  offset += jsonLength;

  let json;
  try {
    json = JSON.parse(jsonText);
  } catch {
    throw new ContainerError('container.malformed_json', 'Malformed JSON in GLB JSON chunk');
  }
  if (!isPlainObject(json)) {
    throw new ContainerError('container.invalid_root', 'GLB JSON root must be an object');
  }

  let binChunk = null;
  let unknown = 0;
  while (offset < bytes.byteLength) {
    if (bytes.byteLength - offset < 8) {
      throw new ContainerError('container.truncated_chunk', 'Truncated GLB chunk header');
    }
    const chunkLen = dv.getUint32(offset, true);
    const chunkType = dv.getUint32(offset + 4, true);
    offset += 8;
    if (chunkLen % 4 !== 0 || chunkLen > bytes.byteLength - offset) {
      throw new ContainerError('container.invalid_chunk', 'Truncated or unaligned GLB chunk');
    }
    if (chunkType === CHUNK_JSON) {
      throw new ContainerError('container.duplicate_json', 'Duplicate JSON chunk in GLB');
    }
    if (chunkType === CHUNK_BIN) {
      if (binChunk !== null) {
        throw new ContainerError('container.duplicate_bin', 'Duplicate BIN chunk in GLB');
      }
      binChunk = bytes.subarray(offset, offset + chunkLen);
    } else if (++unknown <= REPORT_LIMITS.maxIssuesPerBucket) {
      warn(`Ignoring unknown GLB chunk type 0x${chunkType.toString(16)}`);
    } else if (unknown === REPORT_LIMITS.maxIssuesPerBucket + 1) {
      warn('Additional unknown GLB chunks omitted');
    }
    offset += chunkLen;
  }

  return { json, binChunk };
}

function parseGlbStatic(bytes, builder, previousError) {
  try {
    if (previousError instanceof ContainerError) throw previousError;
    return readGlbContainer(bytes, (detail) => {
      if (detail.startsWith('Additional')) builder.markTruncated();
      builder.addItem('approximated', {
        code: 'container.unknown_chunk', category: 'container', title: 'Unknown GLB chunk ignored', detail,
      });
    });
  } catch (error) {
    if (!(error instanceof ContainerError)) throw error;
    if (error.code === 'budget.file_size') {
      builder.addItem('rejected', {
        code: error.code, category: 'budget', title: 'File exceeds 32 MiB limit',
        detail: error.message, fixId: 'reduce-file-size',
      });
    } else if (bytes?.length && looksLikeJsonText(bytes)) {
      builder.addItem('rejected', {
        code: 'container.gltf_json', category: 'container', title: 'External .gltf JSON file',
        detail: 'The browser viewer accepts a single self-contained binary .glb file.', fixId: 'export-glb',
      });
    } else {
      builder.addItem('rejected', {
        code: bytes?.length === 0 ? 'container.empty' : error.code, category: 'container',
        title: error.message, detail: error.message, fixId: 'fix-corrupt-glb',
      });
    }
    return null;
  }
}

function classifyUnsupportedExtension(extName, isRequired, builder) {
  // A declaration can describe a mesh outside the chosen scene. Actual compressed
  // primitives and buffer views are checked where they are consumed.
  if (!isRequired && ['KHR_draco_mesh_compression', 'EXT_meshopt_compression'].includes(extName)) {
    builder.addItem('approximated', {
      code: 'compression.optional', category: 'compression', title: 'Optional mesh compression',
      detail: 'The importer requires uncompressed geometry for the active scene.',
      example: extName,
    });
    return;
  }
  const cleanName = sanitizeText(extName, 80);
  if (extName === 'KHR_draco_mesh_compression') {
    builder.addItem('rejected', {
      code: 'compression.draco',
      category: 'compression',
      title: 'Draco mesh compression (KHR_draco_mesh_compression)',
      detail: 'Draco-compressed meshes are not supported by the zero-dependency browser importer.',
      example: cleanName,
      fixId: 'disable-draco',
    });
    return;
  }
  if (extName === 'EXT_meshopt_compression') {
    builder.addItem('rejected', {
      code: 'compression.meshopt',
      category: 'compression',
      title: 'Meshopt buffer compression (EXT_meshopt_compression)',
      detail: 'Meshopt-compressed buffer views are not supported by the browser importer.',
      example: cleanName,
      fixId: 'disable-meshopt',
    });
    return;
  }
  if (extName === 'KHR_texture_basisu') {
    builder.addItem('supported', {
      code: 'texture.ktx2',
      category: 'texture',
      title: 'KTX2 / Basis Universal textures (KHR_texture_basisu)',
      detail: 'Basis ETC1S and UASTC KTX2 textures are transcoded locally.',
      example: cleanName,
    });
    return;
  }
  if (extName === 'EXT_texture_webp') {
    builder.addItem(isRequired ? 'rejected' : 'approximated', {
      code: isRequired ? 'texture.webp' : 'extension.webp_optional',
      category: 'texture',
      title: isRequired ? 'WebP textures (required)' : 'WebP textures (optional)',
      detail: isRequired
        ? 'Required EXT_texture_webp textures are not supported; only embedded PNG and JPEG are supported.'
        : 'Optional EXT_texture_webp is ignored; the importer uses the fallback PNG/JPEG image source if present.',
      example: cleanName,
      fixId: 'convert-textures-png-jpeg',
    });
    return;
  }
  if (extName === 'EXT_mesh_gpu_instancing') {
    builder.addItem(isRequired ? 'rejected' : 'approximated', {
      code: isRequired ? 'extension.gpu_instancing_required' : 'extension.gpu_instancing',
      category: 'extension',
      title: 'GPU mesh instancing (EXT_mesh_gpu_instancing)',
      detail: isRequired
        ? 'Required EXT_mesh_gpu_instancing is not supported.'
        : 'EXT_mesh_gpu_instancing is ignored; instanced copies will not appear.',
      example: cleanName,
      fixId: 'realize-gpu-instances',
    });
    return;
  }

  if (isRequired) {
    builder.addItem('rejected', {
      code: 'extension.required_unsupported',
      category: 'extension',
      title: 'Unsupported required glTF extension',
      detail: `Required extension "${cleanName}" is not supported by SCENE001.`,
      example: cleanName,
      fixId: 'remove-required-extension',
    });
    return;
  }

  if (extName === 'KHR_materials_unlit') {
    builder.addItem('approximated', {
      code: 'extension.unlit',
      category: 'extension',
      title: 'Unlit materials (KHR_materials_unlit)',
      detail: 'KHR_materials_unlit is ignored; materials render with standard lit PBR.',
      example: cleanName,
      fixId: 'simplify-pbr-extensions',
    });
    return;
  }

  if (PBR_APPROX_EXTENSIONS.has(extName)) {
    builder.addItem('approximated', {
      code: 'extension.pbr_advanced',
      category: 'extension',
      title: 'Advanced PBR material extensions',
      detail:
        'Optional PBR extensions (clearcoat, iridescence, dispersion, specular-glossiness) fall back to metallic-roughness PBR.',
      example: cleanName,
      fixId: 'simplify-pbr-extensions',
    });
    return;
  }

  if (extName === 'KHR_lights_punctual') {
    builder.addItem('approximated', {
      code: 'extension.lights_punctual',
      category: 'extension',
      title: 'Punctual scene lights (KHR_lights_punctual)',
      detail: 'glTF scene lights are ignored; the viewer lights the model with its own key light.',
      example: cleanName,
    });
    return;
  }

  builder.addItem('approximated', {
    code: 'extension.optional_unsupported',
    category: 'extension',
    title: 'Unsupported optional glTF extension',
    detail: `Optional extension "${cleanName}" is not supported and will be ignored.`,
    example: cleanName,
  });
}

function analyzeGltfJson(json, binChunk, builder, fileInfo, packStats, textureMode = 'fast') {
  const stats = emptyStats(packStats);
  const extInfo = emptyExtensions();

  // 1. Asset metadata
  if (!isPlainObject(json.asset) || typeof json.asset.version !== 'string') {
    builder.addItem('rejected', {
      code: 'container.missing_asset',
      category: 'container',
      title: 'Missing glTF asset version',
      detail: 'glTF JSON is missing a valid asset.version field.',
      fixId: 'fix-corrupt-glb',
    });
  } else {
    fileInfo.gltfVersion = sanitizeText(json.asset.version, 32);
    if (typeof json.asset.minVersion === 'string') {
      fileInfo.minVersion = sanitizeText(json.asset.minVersion, 32);
    }
    if (typeof json.asset.generator === 'string') {
      fileInfo.generator = sanitizeText(json.asset.generator, REPORT_LIMITS.maxStringLength);
    }
    const majorMinor = /^(\d+)\.(\d+)$/.exec(json.asset.version);
    if (!majorMinor || Number(majorMinor[1]) !== 2) {
      builder.addItem('rejected', {
        code: 'container.unsupported_gltf_version',
        category: 'container',
        title: `Unsupported glTF version ${fileInfo.gltfVersion}`,
        detail: `glTF asset.version "${fileInfo.gltfVersion}" is not supported; expected 2.x.`,
        fixId: 'export-glb',
      });
    } else {
      builder.addItem('supported', {
        code: 'container.glb2',
        category: 'container',
        title: 'Binary glTF 2.0 container',
        detail: 'Self-contained glTF 2.0 binary (.glb).',
      });
    }
    if (json.asset.minVersion !== undefined) {
      const minMatch =
        typeof json.asset.minVersion === 'string' && /^(\d+)\.(\d+)$/.exec(json.asset.minVersion);
      if (
        !minMatch ||
        Number(minMatch[1]) > 2 ||
        (Number(minMatch[1]) === 2 && Number(minMatch[2]) > 0)
      ) {
        builder.addItem('rejected', {
          code: 'container.unsupported_min_version',
          category: 'container',
          title: `Unsupported glTF minVersion`,
          detail: `glTF asset.minVersion "${sanitizeText(String(json.asset.minVersion), 32)}" requires a newer glTF specification.`,
          fixId: 'export-glb',
        });
      }
    }
  }

  // 2. Extensions declared
  const usedSet = new Set();
  const requiredSet = new Set();

  // The display cap is not a validation cap. Scan through the last required
  // declaration, retaining a bounded set of names even for repeated entries.
  for (const [field, names, list, required] of [
    ['extensionsRequired', requiredSet, extInfo.required, true],
    ['extensionsUsed', usedSet, extInfo.used, false],
  ]) {
    const declarations = json[field];
    if (declarations === undefined) continue;
    if (!Array.isArray(declarations)) {
      classifyPackError(`Invalid glTF ${field}`, builder);
      continue;
    }
    for (const name of declarations) {
      if (typeof name !== 'string' || name.length === 0) {
        classifyPackError(`Invalid entry in glTF ${field}`, builder);
        break;
      }
      if (names.has(name)) continue;
      if (names.size >= REPORT_LIMITS.maxExtensionsListed) {
        builder.markTruncated();
        // Only three extensions are supported. By this point a required list
        // has already produced a rejection, and no new names are retained.
        continue;
      }
      names.add(name);
      const short = sanitizeText(name, 80);
      list.push(short);
      if (SUPPORTED_EXTENSION_SET.has(name)) {
        if (!extInfo.supported.includes(name)) extInfo.supported.push(name);
      } else if (required || !requiredSet.has(name)) {
        (required ? extInfo.unsupportedRequired : extInfo.unsupportedOptional).push(short);
        classifyUnsupportedExtension(name, required, builder);
      }
    }
  }

  if (usedSet.has('KHR_mesh_quantization') || requiredSet.has('KHR_mesh_quantization')) {
    builder.addItem('supported', {
      code: 'extension.mesh_quantization',
      category: 'extension',
      title: 'Mesh quantization (KHR_mesh_quantization)',
      detail: 'Quantized vertex attributes are decoded cleanly.',
    });
  }
  if (
    usedSet.has('KHR_materials_emissive_strength') ||
    requiredSet.has('KHR_materials_emissive_strength')
  ) {
    builder.addItem('supported', {
      code: 'extension.emissive_strength',
      category: 'extension',
      title: 'Emissive strength (KHR_materials_emissive_strength)',
      detail: 'Emissive intensity multiplier is applied to emissiveFactor.',
    });
  }
  for (const [name, what] of Object.entries(LOBE_EXTENSIONS)) {
    if (!usedSet.has(name) && !requiredSet.has(name)) continue;
    builder.addItem('supported', {
      code: `extension.${name.slice('KHR_materials_'.length)}`,
      category: 'extension',
      title: `Material lobe (${name})`,
      detail: `The ${what} factors are drawn. Their textures are not; the factor is used instead.`,
    });
  }
  if (usedSet.has('KHR_texture_transform') || requiredSet.has('KHR_texture_transform')) {
    builder.addItem('supported', {
      code: 'extension.texture_transform',
      category: 'extension',
      title: 'Texture UV transform (KHR_texture_transform)',
      detail: 'UV offset, scale, and rotation are baked into vertex UVs when shared across maps.',
    });
  }

  // 3. Animations & Skins (currently bind/rest pose)
  if (Array.isArray(json.animations) && json.animations.length > 0) {
    stats.animations = json.animations.length;
    builder.addItem('approximated', {
      code: 'rig.animations',
      category: 'rig',
      title: 'Animations (imported as rest pose)',
      detail: `${stats.animations} animation ${stats.animations === 1 ? 'clip is' : 'clips are'} not played by static SCENE001; importing rest pose.`,
      count: stats.animations,
      fixId: 'bake-rig-pose',
    });
  }

  if (Array.isArray(json.skins) && json.skins.length > 0) {
    stats.skins = json.skins.length;
    builder.addItem('approximated', {
      code: 'rig.skins',
      category: 'rig',
      title: 'Skeletal skinning (imported as bind pose)',
      detail: `${stats.skins} ${stats.skins === 1 ? 'skin is' : 'skins are'} not evaluated by static SCENE001; importing bind pose.`,
      count: stats.skins,
      fixId: 'bake-rig-pose',
    });
  }

  // 4. Buffers & BufferViews (external URIs, EXT_meshopt_compression)
  const rawBuffers = Array.isArray(json.buffers) ? json.buffers : [];
  const bufScan = Math.min(rawBuffers.length, REPORT_LIMITS.maxScanItems);
  if (rawBuffers.length > REPORT_LIMITS.maxScanItems) builder.markTruncated();
  for (let i = 0; i < bufScan; i++) {
    const b = rawBuffers[i];
    if (!isPlainObject(b)) continue;
    if (typeof b.uri === 'string' && !b.uri.startsWith('data:')) {
      builder.addItem('rejected', {
        code: 'container.external_uri',
        category: 'container',
        title: 'External buffer URI',
        detail: `Buffer ${i} references external URI "${sanitizeText(b.uri, 60)}"; self-contained GLB required.`,
        example: `buffer[${i}]`,
        fixId: 'export-glb',
      });
    }
  }

  const rawViews = Array.isArray(json.bufferViews) ? json.bufferViews : [];
  const viewScan = Math.min(rawViews.length, REPORT_LIMITS.maxScanItems);
  if (rawViews.length > REPORT_LIMITS.maxScanItems) builder.markTruncated();
  for (let i = 0; i < viewScan; i++) {
    const v = rawViews[i];
    if (!isPlainObject(v)) continue;
    if (isPlainObject(v.extensions) && hasOwn(v.extensions, 'EXT_meshopt_compression')) {
      builder.addItem('rejected', {
        code: 'compression.meshopt',
        category: 'compression',
        title: 'Meshopt buffer compression (EXT_meshopt_compression)',
        detail: 'Buffer views compressed with EXT_meshopt_compression are not supported.',
        example: `bufferView[${i}]`,
        fixId: 'disable-meshopt',
      });
    }
  }

  // 4b. Compute active scene reachability so unused/orphaned meshes, materials,
  // and images do not produce false rejections when packGlb would ignore them.
  const rawScenes = Array.isArray(json.scenes) ? json.scenes : [];
  const rawNodes = Array.isArray(json.nodes) ? json.nodes : [];
  const rawMeshes = Array.isArray(json.meshes) ? json.meshes : [];
  const rawMaterials = Array.isArray(json.materials) ? json.materials : [];
  const rawTextures = Array.isArray(json.textures) ? json.textures : [];
  const rawImages = Array.isArray(json.images) ? json.images : [];
  const rawSamplers = Array.isArray(json.samplers) ? json.samplers : [];
  const rawAccessors = Array.isArray(json.accessors) ? json.accessors : [];
  const rejectCamera = (detail, example) => builder.addItem('rejected', {
    code: CAMERA_ERROR_CODE, category: 'scene', title: 'Invalid glTF camera definition',
    detail, example, fixId: 'fix-corrupt-glb',
  });
  const camerasArrayInvalid = json.cameras !== undefined && !Array.isArray(json.cameras);
  const rawCameras = Array.isArray(json.cameras) ? json.cameras : null;
  if (camerasArrayInvalid) rejectCamera('Invalid glTF cameras array at cameras', 'cameras');

  const meshUses = new Map();
  let activeMeshes = null;
  let activeMaterials = null;
  let activeTextures = null;
  let activeImages = null;

  const sceneIndex = json.scene ?? 0;
  let scanComplete = true;
  if (rawScenes.length && (!isNonNegInt(sceneIndex) || !isPlainObject(rawScenes[sceneIndex]))) {
    classifyPackError('Invalid default glTF scene index', builder);
  } else if (rawScenes.length) {
    const rootNodes = Array.isArray(rawScenes[sceneIndex].nodes) ? rawScenes[sceneIndex].nodes : [];
    const visitedNodes = new Set();
    const stack = [];
    let remaining = REPORT_LIMITS.maxScanItems;
    const queueNodes = (indices) => {
      const count = Math.min(remaining, indices.length);
      remaining -= count;
      if (count < indices.length) {
        scanComplete = false;
        builder.markTruncated();
      }
      for (let i = count - 1; i >= 0; --i) {
        const node = indices[i];
        if (!isNonNegInt(node) || node >= rawNodes.length) {
          classifyPackError('Invalid node index in active scene', builder);
          continue;
        }
        stack.push(node);
      }
    };
    queueNodes(rootNodes);
    const meshesSet = new Set();
    let validatedCameras = null;
    let cameraNodeCount = 0;
    let firstCameraPath = null;
    while (stack.length > 0 && visitedNodes.size < REPORT_LIMITS.maxScanItems) {
      const idx = stack.pop();
      if (visitedNodes.has(idx)) continue;
      visitedNodes.add(idx);
      const node = rawNodes[idx];
      if (!isPlainObject(node)) continue;
      if (node.camera !== undefined && !camerasArrayInvalid) {
        validatedCameras ??= new Set();
        const check = validateGltfCamera(rawCameras, node.camera, idx, validatedCameras);
        if (!check.ok) rejectCamera(check.message, check.path);
        else {
          cameraNodeCount++;
          firstCameraPath ??= check.path;
        }
      }
      if (isNonNegInt(node.mesh) && node.mesh < rawMeshes.length) {
        meshesSet.add(node.mesh);
        meshUses.set(node.mesh, (meshUses.get(node.mesh) ?? 0) + 1);
      } else if (node.mesh !== undefined) {
        classifyPackError('Active scene references a missing mesh', builder);
      }
      if (Array.isArray(node.children)) queueNodes(node.children);
    }
    if (stack.length > 0) builder.markTruncated();
    if (cameraNodeCount > 0 && !builder.hasCode('rejected', CAMERA_ERROR_CODE)) {
      builder.addItem('approximated', {
        code: 'scene.cameras_omitted',
        category: 'scene',
        title: 'Cameras separate from the pack',
        detail: formatCameraOmittedMessage(firstCameraPath),
        count: cameraNodeCount,
        example: firstCameraPath,
      });
    }

    activeMeshes = meshesSet;
    activeMaterials = new Set();
    activeTextures = new Set();
    activeImages = new Set();
    for (const mIdx of meshesSet) {
      const mesh = rawMeshes[mIdx];
      if (!isPlainObject(mesh) || !Array.isArray(mesh.primitives)) continue;
      const pLimit = Math.min(mesh.primitives.length, 1024);
      for (let p = 0; p < pLimit; p++) {
        const prim = mesh.primitives[p];
        if (!isPlainObject(prim)) continue;
        const mode = prim.mode ?? MODE_TRIANGLES;
        if (mode !== MODE_TRIANGLES && mode !== MODE_TRIANGLE_STRIP && mode !== MODE_TRIANGLE_FAN) continue;
        if (isNonNegInt(prim.material) && prim.material < rawMaterials.length) {
          activeMaterials.add(prim.material);
        }
      }
    }
    const trackTex = (slot, needsImage = true) => {
      if (slot === undefined) return;
      if (!isPlainObject(slot) || !isNonNegInt(slot.index) || !isPlainObject(rawTextures[slot.index])) {
        classifyPackError('Active material references a missing texture', builder);
        return;
      }
      activeTextures.add(slot.index);
      const tex = rawTextures[slot.index];
      const basisuSource = tex.extensions?.KHR_texture_basisu?.source;
      const chosenImage = isNonNegInt(basisuSource) && basisuSource < rawImages.length
        ? basisuSource
        : tex.source;
      if (needsImage && isNonNegInt(chosenImage) && chosenImage < rawImages.length) {
        activeImages.add(chosenImage);
      }
    };
    for (const matIdx of activeMaterials) {
      const mat = rawMaterials[matIdx];
      if (!isPlainObject(mat)) continue;
      const pbr = isPlainObject(mat.pbrMetallicRoughness) ? mat.pbrMetallicRoughness : null;
      if (pbr) {
        trackTex(pbr.baseColorTexture);
        trackTex(pbr.metallicRoughnessTexture);
      }
      if (isPlainObject(mat.normalTexture)) trackTex(mat.normalTexture);
      const primary = readSlotUvMapping(pbr?.baseColorTexture ?? mat.normalTexture ?? pbr?.metallicRoughnessTexture);
      const ao = readSlotUvMapping(mat.occlusionTexture);
      // The packer drops AO on an incompatible UV set before decoding images.
      if (isPlainObject(mat.occlusionTexture)) {
        trackTex(mat.occlusionTexture, !primary || !ao || sameUvMapping(primary, ao));
      }
    }
  }

  // 5. Images & Samplers
  stats.images = rawImages.length;
  const imgScan = Math.min(rawImages.length, REPORT_LIMITS.maxScanItems);
  if (rawImages.length > REPORT_LIMITS.maxScanItems) builder.markTruncated();

  let pngCount = 0;
  let jpegCount = 0;
  let ktx2Count = 0;
  let estimatedTexBytes = 0;
  const inspectedTextures = [];
  const blockChainBytes = (w, h, levels) => {
    let total = 0, cw = w, ch = h;
    for (let l = 0; l < levels; ++l) {
      total += Math.ceil(cw / 4) * Math.ceil(ch / 4) * 16;
      cw = Math.max(1, cw >> 1);
      ch = Math.max(1, ch >> 1);
    }
    return total;
  };

  for (let i = 0; i < imgScan; i++) {
    if (activeImages && !activeImages.has(i)) continue;
    const img = rawImages[i];
    if (!isPlainObject(img) || (img.uri === undefined) === (img.bufferView === undefined)) {
      classifyPackError(`Image ${i} must specify either a bufferView or a data URI`, builder);
      continue;
    }
    const imgLabel =
      typeof img.name === 'string' && img.name.length > 0
        ? sanitizeText(img.name, 60)
        : `Image${i}`;

    if (typeof img.uri === 'string' && !img.uri.startsWith('data:')) {
      builder.addItem('rejected', {
        code: 'container.external_uri',
        category: 'container',
        title: 'External image URI',
        detail: `Image "${imgLabel}" references external URI; self-contained GLB required.`,
        example: imgLabel,
        fixId: 'export-glb',
      });
      continue;
    }

    const declaredMime = typeof img.mimeType === 'string' ? img.mimeType.toLowerCase() : null;
    if (declaredMime === 'image/webp') {
      builder.addItem('rejected', {
        code: 'texture.webp',
        category: 'texture',
        title: 'WebP texture format',
        detail: `Image "${imgLabel}" uses WebP; only embedded PNG and JPEG are supported.`,
        example: imgLabel,
        fixId: 'convert-textures-png-jpeg',
      });
      continue;
    }

    if (img.bufferView !== undefined && (!isNonNegInt(img.bufferView) || !isPlainObject(rawViews[img.bufferView]))) {
      classifyPackError(`Image ${i} has no valid bufferView`, builder);
      continue;
    }
    if (isNonNegInt(img.bufferView) && img.bufferView < viewScan && binChunk) {
      const bv = rawViews[img.bufferView];
      if (isPlainObject(bv) && bv.buffer === 0 && isPosInt(bv.byteLength)) {
        const off = isNonNegInt(bv.byteOffset) ? bv.byteOffset : 0;
        if (off <= binChunk.byteLength && bv.byteLength <= binChunk.byteLength - off) {
          const slice = binChunk.subarray(off, off + bv.byteLength);
          const sniff = sniffImageHeaderBounded(slice);

          if (sniff.kind === 'webp') {
            builder.addItem('rejected', {
              code: 'texture.webp',
              category: 'texture',
              title: 'WebP texture format',
              detail: `Image "${imgLabel}" payload is WebP; only embedded PNG and JPEG are supported.`,
              example: imgLabel,
              fixId: 'convert-textures-png-jpeg',
            });
          } else if (sniff.kind === 'png' || sniff.kind === 'jpeg' || sniff.kind === 'ktx2') {
            if (declaredMime && declaredMime !== sniff.mime) {
              builder.addItem('rejected', {
                code: 'texture.mime_mismatch',
                category: 'texture',
                title: 'Texture MIME type mismatch',
                detail: `Image "${imgLabel}" declares "${declaredMime}" but payload is ${sniff.mime}.`,
                example: imgLabel,
                fixId: 'fix-image-payload',
              });
            }
            if (
              !isPosInt(sniff.width) ||
              !isPosInt(sniff.height) ||
              sniff.width > REPORT_LIMITS.maxImageDim ||
              sniff.height > REPORT_LIMITS.maxImageDim ||
              sniff.width * sniff.height > REPORT_LIMITS.maxImagePixels
            ) {
              builder.addItem('rejected', {
                code: 'texture.oversized',
                category: 'texture',
                title: 'Texture exceeds 4096x4096 limit',
                detail: `Image "${imgLabel}" is ${sniff.width}x${sniff.height}; maximum allowed is ${REPORT_LIMITS.maxImageDim}x${REPORT_LIMITS.maxImageDim}.`,
                example: `${imgLabel} (${sniff.width}x${sniff.height})`,
                fixId: 'resize-textures',
              });
            } else {
              if (sniff.kind === 'png') pngCount++;
              else if (sniff.kind === 'jpeg') jpegCount++;
              else ktx2Count++;
              const fullLevels = Math.floor(Math.log2(Math.max(sniff.width, sniff.height))) + 1;
              const rgbaBytes = mipChainByteLength(sniff.width, sniff.height);
              estimatedTexBytes += rgbaBytes;
              const aligned = sniff.width % 4 === 0 && sniff.height % 4 === 0;
              const compressedBytes = aligned ? blockChainBytes(sniff.width, sniff.height, fullLevels) : rgbaBytes;
              const compressedMode = textureMode === 'compressed' && aligned;
              inspectedTextures.push({
                name: imgLabel,
                width: sniff.width,
                height: sniff.height,
                levels: fullLevels,
                sourceFormat: sniff.kind === 'ktx2' ? `ktx2 (${sniff.codec})` : sniff.kind,
                storedFormat: compressedMode ? 'uastc/uastcsrgb' : 'rgba8/srgb8',
                storedBytes: compressedMode ? compressedBytes : rgbaBytes,
                gpuBytes: compressedMode
                  ? { bc: compressedBytes, astc: compressedBytes, etc2: rgbaBytes, uncompressed: rgbaBytes }
                  : { bc: rgbaBytes, astc: rgbaBytes, etc2: rgbaBytes, uncompressed: rgbaBytes },
                compressedGpuBytes: compressedBytes,
              });
            }
          } else {
            builder.addItem('rejected', {
              code: sniff.mime === 'image/ktx2' ? 'texture.ktx2' : 'texture.unsupported_or_corrupt',
              category: 'texture',
              title: sniff.mime === 'image/ktx2' ? 'Corrupt KTX2 payload' : 'Unsupported or corrupt image payload',
              detail: sniff.mime === 'image/ktx2'
                ? `Image "${imgLabel}" is a truncated or invalid KTX2 payload.`
                : `Image "${imgLabel}" is not a valid PNG, JPEG, or KTX2 payload.`,
              example: imgLabel,
              fixId: 'fix-image-payload',
            });
          }
        }
      }
    } else if (typeof img.uri === 'string' && img.uri.startsWith('data:')) {
      const lowerUri = img.uri.slice(0, 64).toLowerCase();
      if (lowerUri.startsWith('data:image/png;base64,')) {
        pngCount++;
      } else if (lowerUri.startsWith('data:image/jpeg;base64,')) {
        jpegCount++;
      } else if (lowerUri.includes('image/webp')) {
        builder.addItem('rejected', {
          code: 'texture.webp',
          category: 'texture',
          title: 'WebP texture format',
          detail: `Image "${imgLabel}" uses a WebP data URI; only PNG and JPEG are supported.`,
          example: imgLabel,
          fixId: 'convert-textures-png-jpeg',
        });
      } else if (lowerUri.startsWith('data:image/ktx2;base64,')) {
        ktx2Count++;
      } else {
        builder.addItem('rejected', {
          code: 'texture.unsupported_or_corrupt',
          category: 'texture',
          title: 'Unsupported image data URI',
          detail: `Image "${imgLabel}" uses an unsupported data URI MIME type; only PNG and JPEG are supported.`,
          example: imgLabel,
          fixId: 'convert-textures-png-jpeg',
        });
      }
    }
  }

  if (pngCount > 0 || jpegCount > 0 || ktx2Count > 0) {
    const parts = [];
    if (pngCount > 0) parts.push(`${pngCount} PNG`);
    if (jpegCount > 0) parts.push(`${jpegCount} JPEG`);
    if (ktx2Count > 0) parts.push(`${ktx2Count} KTX2`);
    const totalImages = pngCount + jpegCount + ktx2Count;
    builder.addItem('supported', {
      code: 'texture.embedded_images',
      category: 'texture',
      title: 'Embedded PNG/JPEG/KTX2 textures',
      detail: `${parts.join(', ')} embedded ${totalImages === 1 ? 'image' : 'images'} within 4096x4096.`,
      count: totalImages,
    });
  }

  // Raw source images can be combined into one ORM texture. The real packer's
  // allocation plan is authoritative once available.
  if (!packStats && estimatedTexBytes > REPORT_LIMITS.maxTotalTextureBytes) {
    builder.addItem('rejected', {
      code: 'texture.memory_budget',
      category: 'texture',
      title: 'Decoded texture memory exceeds 256 MiB',
      detail: `Estimated mipmapped texture memory (${formatBytesShort(estimatedTexBytes)}) exceeds the 256 MiB browser budget.`,
      fixId: 'resize-textures',
    });
  }

  // Samplers
  stats.textures = rawTextures.length;
  const texScan = Math.min(rawTextures.length, REPORT_LIMITS.maxScanItems);
  if (rawTextures.length > REPORT_LIMITS.maxScanItems) builder.markTruncated();
  for (let i = 0; i < texScan; i++) {
    if (activeTextures && !activeTextures.has(i)) continue;
    const tex = rawTextures[i];
    if (!isPlainObject(tex)) continue;
    const basisuSource = tex.extensions?.KHR_texture_basisu?.source;
    const resolvedSource = isNonNegInt(basisuSource) && basisuSource < rawImages.length ? basisuSource : tex.source;
    if (!isNonNegInt(resolvedSource) || resolvedSource >= rawImages.length) {
      const extension = ['KHR_texture_basisu', 'EXT_texture_webp'].find(name => hasOwn(tex.extensions, name));
      builder.addItem('rejected', {
        code: extension === 'KHR_texture_basisu' ? 'texture.ktx2'
          : extension === 'EXT_texture_webp' ? 'texture.webp' : 'texture.invalid',
        category: 'texture', title: 'Missing usable texture image source',
        detail: `Texture ${i} has no usable image source. Export an embedded PNG, JPEG, or KTX2.`,
        example: extension, fixId: 'convert-textures-png-jpeg',
      });
    }
    if (isPlainObject(tex.extensions)) {
      for (const ext of Object.keys(tex.extensions)) {
        if (!SUPPORTED_EXTENSION_SET.has(ext) && !requiredSet.has(ext) && !usedSet.has(ext)) {
          classifyUnsupportedExtension(ext, false, builder);
        }
      }
    }
    const check = checkTextureSampler(rawSamplers, tex.sampler);
    if (check.error) {
      classifyPackError(`Texture ${i}: ${check.error}`, builder);
    } else if (check.approximated) {
      builder.addItem('approximated', {
        code: 'texture.sampler_mode',
        category: 'texture',
        title: 'Non-default sampler wrap/filter modes',
        detail:
          'Custom sampler wrap/filter settings are approximated with REPEAT and trilinear mipmap filtering in SCENE001.',
        example: `sampler[${tex.sampler}]`,
        fixId: 'adjust-sampler-uvs',
      });
    }
  }

  // 6. Materials (UV mappings, emissiveTexture, alpha modes, material extensions)
  if (!packStats) stats.materials = activeMaterials ? activeMaterials.size : rawMaterials.length;
  if (stats.materials > REPORT_LIMITS.maxMaterials) {
    builder.addItem('rejected', {
      code: 'budget.materials',
      category: 'budget',
      title: 'Material count exceeds limit',
      detail: `Scene uses ${formatCountShort(stats.materials)} materials; maximum is ${formatCountShort(REPORT_LIMITS.maxMaterials)}.`,
      fixId: 'reduce-geometry-budget',
    });
  }

  // Bound the number of records inspected, not the numerical IDs a model uses.
  const materialIds = activeMaterials ?? rawMaterials.keys();

  const materialUvInfo = new Map(); // matIndex -> { name, uvMapping, hasRequiredMap }
  let hasPbrMaterials = false;
  let hasBlendOrMask = false;

  let inspected = 0;
  for (const i of materialIds) {
    if (++inspected > REPORT_LIMITS.maxScanItems) {
      builder.markTruncated();
      break;
    }
    const mat = rawMaterials[i];
    if (!isPlainObject(mat)) continue;
    hasPbrMaterials = true;
    const matName =
      typeof mat.name === 'string' && mat.name.length > 0
        ? sanitizeText(mat.name, 60)
        : `Material${i}`;

    try {
      readMaterialFactors(mat, matName, (detail, kind) => {
        const [field, fixId] = MATERIAL_FACTORS.get(kind);
        builder.addWarning(detail);
        builder.addItem('approximated', {
          code: 'material.clamped_' + kind,
          category: 'material',
          title: 'Clamped ' + field,
          detail,
          example: matName,
          fixId,
        });
      });
    } catch (error) {
      classifyPackError(error.message, builder, error.code, matName);
    }

    const alphaError = checkMaterialAlpha(mat, matName);
    if (alphaError) {
      classifyPackError(alphaError.message, builder, alphaError.code);
    } else if (mat.alphaMode === 'MASK' || mat.alphaMode === 'BLEND') {
      hasBlendOrMask = true;
    }

    if (mat.emissiveTexture !== undefined) {
      builder.addItem('approximated', {
        code: 'material.emissive_texture',
        category: 'material',
        title: 'Emissive texture map (emissiveTexture)',
        detail:
          'emissiveTexture is not supported by SCENE001; materials fall back to uniform RGB emissiveFactor.',
        example: matName,
        fixId: 'replace-emissive-texture',
      });
    }
    // Lobe maps on the material's UV set and texture transform are drawn, as packGlb does, or
    // on UV0 without a transform when the material has no other map.
    const mapping = (info) => {
      const t = info?.extensions?.KHR_texture_transform;
      return JSON.stringify([t?.texCoord ?? info?.texCoord ?? 0, t?.offset ?? [0, 0], t?.scale ?? [1, 1], t?.rotation ?? 0]);
    };
    const surface = isPlainObject(mat.pbrMetallicRoughness) ? mat.pbrMetallicRoughness : {};
    const shared = [surface.baseColorTexture, mat.normalTexture, surface.metallicRoughnessTexture].find(isPlainObject) ?? {};
    let drawnLobes = null;
    try {
      drawnLobes = gltfLobes(mat.extensions, matName, undefined, (info) => (mapping(info) === mapping(shared) ? 0 : -1));
    } catch {
      drawnLobes = null; // packGlb names the invalid value.
    }
    for (const slot of lobeTextures(mat.extensions, drawnLobes)) {
      builder.addItem('approximated', {
        code: 'material.lobe_texture',
        category: 'material',
        title: 'Material lobe texture',
        detail: `${sanitizeText(slot, 80)} is not drawn; its factor is used across the material.`,
        example: matName,
      });
    }

    if (isPlainObject(mat.extensions)) {
      for (const ext of Object.keys(mat.extensions)) {
        if (ext !== 'KHR_materials_emissive_strength' && !requiredSet.has(ext) && !usedSet.has(ext)) {
          classifyUnsupportedExtension(ext, false, builder);
        }
      }
    }

    const pbr = isPlainObject(mat.pbrMetallicRoughness) ? mat.pbrMetallicRoughness : {};
    const baseUv = readSlotUvMapping(pbr.baseColorTexture);
    const normUv = readSlotUvMapping(mat.normalTexture);
    const mrUv = readSlotUvMapping(pbr.metallicRoughnessTexture);
    const aoUv = readSlotUvMapping(mat.occlusionTexture);

    const requiredMaps = [baseUv, normUv, mrUv].filter(Boolean);
    let primaryUv = null;
    let hasRequiredConflict = false;
    for (const m of requiredMaps) {
      if (!primaryUv) {
        primaryUv = m;
      } else if (!sameUvMapping(primaryUv, m)) {
        hasRequiredConflict = true;
        break;
      }
    }

    if (hasRequiredConflict) {
      builder.addItem('rejected', {
        code: 'uv.mismatch_required',
        category: 'uv',
        title: 'Multiple UV sets or transforms on required material maps',
        detail: `Material "${matName}" uses differing UV sets or KHR_texture_transform across baseColor, normal, and metallicRoughness maps.`,
        example: matName,
        fixId: 'bake-single-uv',
      });
    }

    if (aoUv) {
      if (!primaryUv) {
        primaryUv = aoUv;
      } else if (!sameUvMapping(primaryUv, aoUv)) {
        builder.addItem('approximated', {
          code: 'uv.mismatch_occlusion',
          category: 'uv',
          title: 'occlusionTexture on different UV set/transform (skipped)',
          detail: `Material "${matName}" occlusionTexture uses a different UV set or transform and will be skipped.`,
          example: matName,
          fixId: 'bake-occlusion-uv',
        });
      }
    }

    materialUvInfo.set(i, {
      name: matName,
      uvMapping: primaryUv,
      hasRequiredMap: requiredMaps.length > 0,
    });
  }

  if (hasPbrMaterials) {
    builder.addItem('supported', {
      code: 'material.pbr_metallic_roughness',
      category: 'material',
      title: 'Metallic-roughness PBR materials',
      detail: hasBlendOrMask
        ? 'Metallic-roughness PBR materials including alpha MASK/BLEND modes.'
        : 'Standard metallic-roughness PBR materials.',
      count: stats.materials,
    });
  }

  // 7. Meshes, Primitives, UV sets, Morph targets, Draco, non-triangle modes
  stats.meshes = rawMeshes.length;
  const meshScan = Math.min(rawMeshes.length, REPORT_LIMITS.maxScanItems);
  if (rawMeshes.length > REPORT_LIMITS.maxScanItems) {
    scanComplete = false;
    builder.markTruncated();
  }

  const uvSetIds = new Set();
  let trianglePrimCount = 0;
  let morphTargetTotal = 0;
  let estimatedVertices = 0;
  let estimatedTriangles = 0;
  let estimatedIndices = 0;
  let estimatedDraws = 0;
  let hasSparseAccessor = false;
  let hasVertexColors = false;

  for (let mIdx = 0; mIdx < meshScan; mIdx++) {
    if (activeMeshes && !activeMeshes.has(mIdx)) continue;
    const mesh = rawMeshes[mIdx];
    if (!isPlainObject(mesh) || !Array.isArray(mesh.primitives)) continue;
    const meshName =
      typeof mesh.name === 'string' && mesh.name.length > 0
        ? sanitizeText(mesh.name, 60)
        : `Mesh${mIdx}`;

    const primScan = Math.min(mesh.primitives.length, 1024);
    if (mesh.primitives.length > 1024) {
      scanComplete = false;
      builder.markTruncated();
    }

    for (let pIdx = 0; pIdx < primScan; pIdx++) {
      const prim = mesh.primitives[pIdx];
      if (!isPlainObject(prim)) continue;
      stats.primitives++;

      const mode = prim.mode ?? MODE_TRIANGLES;
      if (mode !== MODE_TRIANGLES && mode !== MODE_TRIANGLE_STRIP && mode !== MODE_TRIANGLE_FAN) {
        builder.addItem('approximated', {
          code: 'geometry.non_triangle_primitives',
          category: 'geometry',
          title: 'Non-triangle primitives skipped',
          detail: `Points and line primitives (mode ${mode}) are skipped by the triangle rasterizer.`,
          example: meshName,
          fixId: 'convert-to-triangles',
        });
        continue;
      }

      if (isPlainObject(prim.extensions)) {
        if (hasOwn(prim.extensions, 'KHR_draco_mesh_compression')) {
          builder.addItem('rejected', {
            code: 'compression.draco',
            category: 'compression',
            title: 'Draco mesh compression (KHR_draco_mesh_compression)',
            detail: `Mesh "${meshName}" primitive ${pIdx} uses KHR_draco_mesh_compression, which is not supported.`,
            example: meshName,
            fixId: 'disable-draco',
          });
        }
        for (const ext of Object.keys(prim.extensions)) {
          if (
            ext !== 'KHR_draco_mesh_compression' &&
            !SUPPORTED_EXTENSION_SET.has(ext) &&
            !requiredSet.has(ext) &&
            !usedSet.has(ext)
          ) {
            classifyUnsupportedExtension(ext, false, builder);
          }
        }
      }

      if (Array.isArray(prim.targets) && prim.targets.length > 0) {
        morphTargetTotal += prim.targets.length;
        builder.addItem('approximated', {
          code: 'rig.morph_targets',
          category: 'rig',
          title: 'Morph targets / shape keys (base mesh only)',
          detail:
            'Morph targets are not evaluated by static SCENE001; importing base geometry.',
          count: prim.targets.length,
          example: meshName,
          fixId: 'bake-rig-pose',
        });
      }

      trianglePrimCount++;
      const uses = meshUses.get(mIdx) ?? 1;
      estimatedDraws += uses;
      const attrs = isPlainObject(prim.attributes) ? prim.attributes : {};
      if (!isNonNegInt(attrs.POSITION) || !isPlainObject(rawAccessors[attrs.POSITION])) {
        classifyPackError('Missing POSITION accessor on triangle primitive', builder);
      }
      if (prim.indices !== undefined && (!isNonNegInt(prim.indices) || !isPlainObject(rawAccessors[prim.indices]))) {
        classifyPackError('Missing indices accessor on triangle primitive', builder);
      }
      let primUvSets = 0;
      for (const key of Object.keys(attrs)) {
        const uvMatch = /^TEXCOORD_(\d+)$/.exec(key);
        if (uvMatch) {
          const set = Number(uvMatch[1]);
          if (isNonNegInt(set) && uvSetIds.size < REPORT_LIMITS.maxUvSetsListed) uvSetIds.add(set);
          else builder.markTruncated();
          primUvSets++;
        }
        if (key === 'COLOR_0') hasVertexColors = true;
        if (key === 'JOINTS_0' || key === 'WEIGHTS_0') {
          if (stats.skins === 0) {
            builder.addItem('approximated', {
              code: 'rig.skin_attributes',
              category: 'rig',
              title: 'Skinning vertex attributes (ignored in static view)',
              detail: 'JOINTS_0/WEIGHTS_0 attributes are ignored in static SCENE001 bind-pose import.',
              example: meshName,
              fixId: 'bake-rig-pose',
            });
          }
        }
      }

      if (primUvSets > 1) {
        builder.addItem('approximated', {
          code: 'uv.extra_uv_sets',
          category: 'uv',
          title: 'Multiple UV sets on mesh (only one kept)',
          detail: `Mesh "${meshName}" defines ${primUvSets} UV sets; SCENE001 stores one UV set per primitive.`,
          example: meshName,
          fixId: 'bake-single-uv',
        });
      }

      // Check missing required UV set for material
      if (isNonNegInt(prim.material) && materialUvInfo.has(prim.material)) {
        const matInfo = materialUvInfo.get(prim.material);
        const neededSet = matInfo.uvMapping ? matInfo.uvMapping.texCoord : 0;
        const neededAttr = `TEXCOORD_${neededSet}`;
        if (!hasOwn(attrs, neededAttr)) {
          if (matInfo.hasRequiredMap) {
            builder.addItem('rejected', {
              code: 'uv.missing_required',
              category: 'uv',
              title: `Missing ${neededAttr} for textured material`,
              detail: `Mesh "${meshName}" uses material "${matInfo.name}" which requires ${neededAttr}.`,
              example: `${meshName} (${matInfo.name})`,
              fixId: 'bake-single-uv',
            });
          } else if (matInfo.uvMapping) {
            builder.addItem('approximated', {
              code: 'uv.missing_occlusion',
              category: 'uv',
              title: `Missing ${neededAttr} for optional occlusionTexture`,
              detail: `Mesh "${meshName}" lacks ${neededAttr} for optional occlusionTexture; defaulting UVs to (0, 0).`,
              example: meshName,
              fixId: 'bake-occlusion-uv',
            });
          }
        }
      }

      // Estimate vertex & triangle counts from accessor metadata
      if (isNonNegInt(attrs.POSITION) && attrs.POSITION < rawAccessors.length) {
        const posAcc = rawAccessors[attrs.POSITION];
        if (isPlainObject(posAcc) && isPosInt(posAcc.count)) {
          if (posAcc.sparse !== undefined) hasSparseAccessor = true;
          const idxCount =
            isNonNegInt(prim.indices) &&
            prim.indices < rawAccessors.length &&
            isPlainObject(rawAccessors[prim.indices]) &&
            isPosInt(rawAccessors[prim.indices].count)
              ? rawAccessors[prim.indices].count
              : posAcc.count;
          const triCount =
            mode === MODE_TRIANGLES
              ? Math.floor(idxCount / 3)
              : idxCount >= 3
                ? idxCount - 2
                : 0;
          estimatedTriangles += triCount * uses;
          estimatedIndices += triCount * 3;
          estimatedVertices += hasOwn(attrs, 'NORMAL') ? posAcc.count : triCount * 3;
        }
      }
    }
  }

  stats.morphTargets = morphTargetTotal;
  stats.uvSets = Array.from(uvSetIds).sort((a, b) => a - b);
  if (stats.vertices === null && estimatedVertices > 0) stats.vertices = estimatedVertices;
  if (stats.triangles === null && estimatedTriangles > 0) stats.triangles = estimatedTriangles;

  if (trianglePrimCount > 0) {
    builder.addItem('supported', {
      code: 'geometry.triangles',
      category: 'geometry',
      title: 'Static triangle meshes',
      detail: `${formatCountShort(trianglePrimCount)} triangle ${trianglePrimCount === 1 ? 'primitive' : 'primitives'}${hasVertexColors ? ' with vertex colors' : ''}${hasSparseAccessor ? ' and sparse accessors' : ''}.`,
      count: trianglePrimCount,
    });
  } else if (scanComplete && !packStats) {
    builder.addItem('rejected', {
      code: 'geometry.no_triangles',
      category: 'geometry',
      title: 'No triangle geometry in scene',
      detail: 'glTF scene contains no triangle primitives to render.',
      fixId: 'ensure-triangle-mesh',
    });
  }

  if (estimatedIndices > REPORT_LIMITS.maxIndices || estimatedDraws > REPORT_LIMITS.maxDraws) {
    builder.addItem('rejected', {
      code: 'budget.indices_or_draws', category: 'budget', title: 'Geometry exceeds draw or index limit',
      detail: `Estimated ${estimatedIndices} stored indices and ${estimatedDraws} draws. Limits are ${REPORT_LIMITS.maxIndices} indices and ${REPORT_LIMITS.maxDraws} draws.`,
      fixId: 'reduce-geometry-budget',
    });
  }
  if (estimatedVertices > REPORT_LIMITS.maxVertices) {
    builder.addItem('rejected', {
      code: 'budget.vertices',
      category: 'budget',
      title: 'Vertex count exceeds 2M limit',
      detail: `Estimated ${formatCountShort(estimatedVertices)} vertices exceeds the ${formatCountShort(REPORT_LIMITS.maxVertices)} vertex budget.`,
      fixId: 'reduce-geometry-budget',
    });
  }
  if (estimatedTriangles * 3 > REPORT_LIMITS.maxDrawnIndices) {
    builder.addItem('rejected', {
      code: 'budget.triangles',
      category: 'budget',
      title: 'Triangle count exceeds 8M drawn limit',
      detail: `Estimated ${formatCountShort(estimatedTriangles)} triangles exceeds the ${formatCountShort(REPORT_LIMITS.maxDrawnIndices / 3)} triangle budget.`,
      fixId: 'reduce-geometry-budget',
    });
  }

  // 8. Scenes & Nodes
  stats.scenes = rawScenes.length;
  stats.nodes = rawNodes.length;

  if (rawScenes.length === 0) {
    builder.addItem('rejected', {
      code: 'geometry.no_scenes',
      category: 'geometry',
      title: 'No scenes in glTF file',
      detail: 'glTF file defines no scenes.',
      fixId: 'ensure-triangle-mesh',
    });
  }

  if (!packStats && rawNodes.length > REPORT_LIMITS.maxNodes) {
    builder.addItem('rejected', {
      code: 'budget.nodes',
      category: 'budget',
      title: 'Node count exceeds 65,536 limit',
      detail: `Scene has ${formatCountShort(rawNodes.length)} nodes; maximum is ${formatCountShort(REPORT_LIMITS.maxNodes)}.`,
      fixId: 'reduce-geometry-budget',
    });
  }

  const nodeScan = Math.min(rawNodes.length, REPORT_LIMITS.maxScanItems);
  if (rawNodes.length > REPORT_LIMITS.maxScanItems) builder.markTruncated();
  for (let i = 0; i < nodeScan; i++) {
    const n = rawNodes[i];
    if (!isPlainObject(n)) continue;
    if (isPlainObject(n.extensions) && hasOwn(n.extensions, 'EXT_mesh_gpu_instancing')) {
      if (!requiredSet.has('EXT_mesh_gpu_instancing') && !usedSet.has('EXT_mesh_gpu_instancing')) {
        classifyUnsupportedExtension('EXT_mesh_gpu_instancing', false, builder);
      }
    }
  }

  return { stats, extInfo, textures: inspectedTextures };
}

/**
 * Inspects a local glTF 2.0 binary (.glb) buffer and produces a bounded,
 * machine-readable compatibility report with actionable author fixes.
 * Never throws and never decodes image pixels.
 *
 * @param {ArrayBuffer|ArrayBufferView|null|undefined} input
 * @param {object} [options]
 * @param {string} [options.fileName]
 * @param {number} [options.fileBytes]
 * @param {string[]} [options.packWarnings]
 * @param {Error|string|null} [options.packError]
 * @param {{vertices:number, triangles:number, materials:number}|null} [options.packStats]
 * @param {{json:object, binChunk:Uint8Array|null}|null} [options.parsedGlb]
 * @returns {object} ImportReport
 */
export function inspectGlb(input, options = {}) {
  const opts = isPlainObject(options) ? options : {};
  const fileName = typeof opts.fileName === 'string' ? opts.fileName : null;
  const bytes = extractBytes(input);
  const byteLength = Number.isFinite(opts.fileBytes) && opts.fileBytes >= 0
    ? Math.floor(opts.fileBytes)
    : bytes
      ? bytes.byteLength
      : 0;

  const builder = createReportBuilder(fileName, byteLength);
  const fileInfo = {
    isGlb: false,
    gltfVersion: null,
    minVersion: null,
    generator: null,
  };

  let stats = emptyStats(opts.packStats ?? null);
  let extInfo = emptyExtensions();
  let inspectedTextures = [];

  try {
    let parsed = null;
    if (isPlainObject(opts.parsedGlb) && isPlainObject(opts.parsedGlb.json)) {
      parsed = {
        json: opts.parsedGlb.json,
        binChunk: opts.parsedGlb.binChunk instanceof Uint8Array ? opts.parsedGlb.binChunk : null,
      };
      fileInfo.isGlb = true;
    } else {
      parsed = parseGlbStatic(bytes, builder, opts.packError);
      if (parsed) fileInfo.isGlb = true;
    }

    if (parsed) {
      const analyzed = analyzeGltfJson(
        parsed.json,
        parsed.binChunk,
        builder,
        fileInfo,
        opts.packStats ?? null,
        opts.textures === 'compressed' ? 'compressed' : 'fast',
      );
      stats = analyzed.stats;
      extInfo = analyzed.extInfo;
      inspectedTextures = analyzed.textures ?? [];
    }

    if (Array.isArray(opts.packWarnings)) {
      const warnScan = Math.min(opts.packWarnings.length, REPORT_LIMITS.maxIssuesPerBucket * 2);
      if (opts.packWarnings.length > warnScan) builder.markTruncated();
      for (let i = 0; i < warnScan; i++) {
        classifyPackWarning(opts.packWarnings[i], builder);
      }
    }

    if (opts.packError instanceof ContainerError) builder.setPrimaryError(opts.packError.message);
    else if (opts.packError) {
      const errMsg = opts.packError instanceof Error
        ? opts.packError.message
        : typeof opts.packError === 'string' ? opts.packError : 'Import failed';
      const errCode = typeof opts.packError === 'object' && opts.packError !== null ? opts.packError.code : null;
      classifyPackError(errMsg, builder, errCode);
    }
  } catch (internalErr) {
    const msg = internalErr instanceof Error ? internalErr.message : String(internalErr);
    classifyPackError(msg || 'Unexpected error while inspecting GLB', builder);
  }

  const built = builder.build(fileInfo, stats, extInfo, Boolean(opts.packStats));
  const textureMode = opts.textures === 'compressed' ? 'compressed' : 'fast';
  const textures = Array.isArray(opts.packTextures) ? opts.packTextures : inspectedTextures;
  const textureTotals = {
    count: textures.length,
    storedBytes: 0,
    gpuBytes: { bc: 0, astc: 0, etc2: 0, uncompressed: 0 },
    packagedBytes: 0,
  };
  for (const t of textures) {
    textureTotals.storedBytes += t.storedBytes ?? 0;
    textureTotals.gpuBytes.bc += t.gpuBytes?.bc ?? t.storedBytes ?? 0;
    textureTotals.gpuBytes.astc += t.gpuBytes?.astc ?? t.storedBytes ?? 0;
    textureTotals.gpuBytes.etc2 += t.gpuBytes?.etc2 ?? t.storedBytes ?? 0;
    textureTotals.gpuBytes.uncompressed += t.gpuBytes?.uncompressed ?? t.storedBytes ?? 0;
    textureTotals.packagedBytes += t.compressedGpuBytes ?? t.gpuBytes?.bc ?? t.storedBytes ?? 0;
  }
  built.textureMode = textureMode;
  built.textures = textures;
  built.textureTotals = textureTotals;
  return built;
}

/**
 * Convenience helper for UI catch blocks: produces a bounded ImportReport
 * combining static GLB inspection with the runtime error thrown by packGlb().
 *
 * @param {ArrayBuffer|ArrayBufferView|null|undefined} input
 * @param {Error|string} error
 * @param {object} [options]
 * @returns {object} ImportReport
 */
export function buildImportReportFromError(input, error, options = {}) {
  const opts = isPlainObject(options) ? options : {};
  return inspectGlb(input, { ...opts, packError: error });
}

/**
 * Formats a short, bounded UI-ready summary object from an ImportReport.
 *
 * @param {object} report
 * @param {object} [options]
 * @param {number} [options.maxLines]
 * @param {number} [options.maxFixes]
 * @returns {{
 *   status: 'compatible'|'compatible_with_warnings'|'rejected',
 *   ok: boolean,
 *   badge: 'Ready'|'Warnings'|'Rejected',
 *   toastTone: 'info'|'warn'|'error',
 *   headline: string,
 *   counts: {supported:number, approximated:number, rejected:number, fixes:number},
 *   lines: string[],
 *   topFix: string|null,
 *   text: string,
 * }}
 */
export function formatImportSummary(report, options = {}) {
  if (!isPlainObject(report) || !isPlainObject(report.features) || !isPlainObject(report.summary)) {
    const fallback = 'No compatibility report available.';
    return {
      status: 'rejected',
      ok: false,
      badge: 'Rejected',
      toastTone: 'error',
      headline: fallback,
      counts: { supported: 0, approximated: 0, rejected: 1, fixes: 0 },
      lines: [fallback],
      topFix: null,
      text: fallback,
    };
  }

  const opts = isPlainObject(options) ? options : {};
  const maxLines = Math.max(
    1,
    Math.min(
      REPORT_LIMITS.maxSummaryLines,
      isPosInt(opts.maxLines) ? opts.maxLines : 6,
    ),
  );
  const maxFixes = Math.max(
    0,
    Math.min(REPORT_LIMITS.maxFixes, isNonNegInt(opts.maxFixes) ? opts.maxFixes : 2),
  );

  const lines = [];
  const pushLine = (line) => {
    if (lines.length >= maxLines) return;
    const clean = sanitizeText(line, 220);
    if (clean) lines.push(clean);
  };

  pushLine(report.summary.headline);

  const rejected = Array.isArray(report.features.rejected) ? report.features.rejected : [];
  const approximated = Array.isArray(report.features.approximated)
    ? report.features.approximated
    : [];
  const fixes = Array.isArray(report.fixes) ? report.fixes : [];

  for (const item of rejected) {
    if (lines.length >= maxLines) break;
    pushLine(`Rejected: ${item.title} — ${item.detail}`);
  }
  for (const item of approximated) {
    if (lines.length >= maxLines) break;
    pushLine(`Approximated: ${item.title} — ${item.detail}`);
  }

  let fixesAdded = 0;
  for (const fix of fixes) {
    if (fixesAdded >= maxFixes || lines.length >= maxLines) break;
    pushLine(`Fix: ${fix.action}`);
    fixesAdded++;
  }

  let text = lines.join('\n');
  if (text.length > REPORT_LIMITS.maxSummaryChars) {
    text = `${text.slice(0, REPORT_LIMITS.maxSummaryChars - 1).trimEnd()}…`;
  }

  const topFix = fixes.length > 0 ? sanitizeText(fixes[0].action, 240) : null;

  return {
    status: report.status,
    ok: Boolean(report.ok),
    badge: report.summary.badge,
    toastTone: report.summary.toastTone,
    headline: report.summary.headline,
    counts: { ...report.summary.counts },
    lines,
    topFix,
    text,
  };
}

/**
 * Formats a concise, bounded plain-text compatibility report suitable for
 * an inspector panel, clipboard copy, or issue report.
 *
 * @param {object} report
 * @param {object} [options]
 * @param {boolean} [options.includeSupported]
 * @returns {string}
 */
export function formatImportReportText(report, options = {}) {
  if (!isPlainObject(report) || !isPlainObject(report.features) || !isPlainObject(report.summary)) {
    return 'No compatibility report available.';
  }
  const includeSupported = options?.includeSupported !== false;
  const out = [];

  const label = report.file?.name ? `${report.file.name} (${formatBytesShort(report.file.byteLength)})` : formatBytesShort(report.file?.byteLength ?? 0);
  out.push(`Status: ${report.summary.badge} — ${report.summary.headline}`);
  out.push(`File: ${label}${report.file?.gltfVersion ? ` · glTF ${report.file.gltfVersion}` : ''}${report.file?.generator ? ` · ${report.file.generator}` : ''}`);

  if (report.stats) {
    const parts = [];
    if (report.stats.triangles !== null) parts.push(`${formatCountShort(report.stats.triangles)} tris`);
    if (report.stats.vertices !== null) parts.push(`${formatCountShort(report.stats.vertices)} verts`);
    if (report.stats.materials > 0) parts.push(`${formatCountShort(report.stats.materials)} mats`);
    if (report.stats.images > 0) parts.push(`${formatCountShort(report.stats.images)} images`);
    if (report.stats.uvSets?.length > 0) parts.push(`UV sets: ${report.stats.uvSets.join(', ')}`);
    if (parts.length > 0) out.push(`Scene: ${parts.join(' · ')}`);
  }

  const formatBucket = (heading, items) => {
    if (!Array.isArray(items) || items.length === 0) return;
    out.push('');
    out.push(`${heading} (${items.length}):`);
    for (const item of items) {
      const detail = String(item.detail ?? '').replace(/\.$/, '');
      const examples = Array.isArray(item.examples)
        ? item.examples.filter((path) => !detail.endsWith(' at ' + path))
        : [];
      const ex = examples.length ? ` [${examples.join(', ')}]` : '';
      out.push(`- ${item.title}: ${item.detail}${ex}`);
    }
  };

  formatBucket('Rejected', report.features.rejected);
  formatBucket('Approximated', report.features.approximated);
  if (includeSupported) {
    formatBucket('Supported', report.features.supported);
  }

  if (Array.isArray(report.fixes) && report.fixes.length > 0) {
    out.push('');
    out.push(`Author fixes (${report.fixes.length}):`);
    for (const fix of report.fixes) {
      out.push(`- ${fix.title}: ${fix.action}`);
    }
  }

  if (Array.isArray(report.textures) && report.textures.length > 0) {
    const fmtBytes = (b) => {
      if (!Number.isFinite(b) || b < 0) return '0 B';
      if (b < 1024) return `${Math.round(b)} B`;
      if (b < 1024 * 1024) return `${(b / 1024).toFixed(1)} KiB`;
      return `${(b / (1024 * 1024)).toFixed(2)} MiB`;
    };
    const totals = report.textureTotals ?? {
      count: report.textures.length,
      storedBytes: report.textures.reduce((s, t) => s + (t.storedBytes ?? 0), 0),
      gpuBytes: {
        bc: report.textures.reduce((s, t) => s + (t.gpuBytes?.bc ?? t.storedBytes ?? 0), 0),
        astc: report.textures.reduce((s, t) => s + (t.gpuBytes?.astc ?? t.storedBytes ?? 0), 0),
        etc2: report.textures.reduce((s, t) => s + (t.gpuBytes?.etc2 ?? t.storedBytes ?? 0), 0),
        uncompressed: report.textures.reduce((s, t) => s + (t.gpuBytes?.uncompressed ?? t.storedBytes ?? 0), 0),
      },
    };
    out.push('');
    out.push(`Textures (${totals.count}):`);
    for (const t of report.textures) {
      const dim = t.width && t.height ? ` (${t.width}x${t.height}${t.levels ? `, ${t.levels} mips` : ''})` : '';
      const stored = Array.isArray(t.storedFormats) ? t.storedFormats.join('/') : (t.storedFormat ?? 'unknown');
      out.push(
        `  ${t.name || 'Texture'}${dim}: source=${t.sourceFormat ?? 'unknown'}, stored=${stored} (${fmtBytes(t.storedBytes)}), ` +
          `GPU BC=${fmtBytes(t.gpuBytes?.bc ?? t.storedBytes)}, ASTC=${fmtBytes(t.gpuBytes?.astc ?? t.storedBytes)}, ` +
          `uncompressed=${fmtBytes(t.gpuBytes?.uncompressed ?? t.storedBytes)}`,
      );
    }
    out.push(
      `  Total: stored=${fmtBytes(totals.storedBytes)}, GPU BC=${fmtBytes(totals.gpuBytes.bc)}, ` +
        `ASTC=${fmtBytes(totals.gpuBytes.astc)}, uncompressed=${fmtBytes(totals.gpuBytes.uncompressed)}`,
    );
    if (report.textureMode !== 'compressed' && totals.packagedBytes && totals.packagedBytes < totals.storedBytes) {
      out.push(
        `  Packaged (--textures compressed): stored=${fmtBytes(totals.packagedBytes)}, ` +
          `GPU BC=${fmtBytes(totals.packagedBytes)}, ASTC=${fmtBytes(totals.packagedBytes)}, ` +
          `uncompressed=${fmtBytes(totals.gpuBytes.uncompressed)}`,
      );
    }
  }

  if (report.truncated) {
    out.push('');
    out.push('Note: Report output was bounded for safety on a large or complex file.');
  }

  let text = out.join('\n');
  if (text.length > REPORT_LIMITS.maxTextChars) {
    text = `${text.slice(0, REPORT_LIMITS.maxTextChars - 1).trimEnd()}…`;
  }
  return text;
}
