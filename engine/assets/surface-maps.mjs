// Offline conversion of tiled metallic-roughness surfaces to the three scene
// samplers. Build each texture once per semantic use, independent of image aliases.
import assert from 'node:assert/strict';
import { TextureInfo } from '@gltf-transform/core';
import { decodePNG, pngMips, reduce } from './textures.mjs';

function object(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value);
}

function index(value) {
  return Number.isSafeInteger(value) && value >= 0;
}

const samplerModes = Object.entries({
  magFilter: TextureInfo.MagFilter.LINEAR,
  minFilter: TextureInfo.MinFilter.LINEAR_MIPMAP_LINEAR,
  wrapS: TextureInfo.WrapMode.REPEAT,
  wrapT: TextureInfo.WrapMode.REPEAT,
});

// Validate before NodeIO applies defaults or drops unknown extension data.
// Null overrides and oversized vectors must not silently change a material.
export function checkSurfaceSource(json) {
  const transform = 'KHR_texture_transform';
  const used = new Set();
  for (const key of ['extensionsUsed', 'extensionsRequired']) {
    const names = json[key];
    if (names === undefined) continue;
    assert(
      Array.isArray(names) &&
        names.length &&
        new Set(names).size === names.length &&
        names.every(
          (name) =>
            typeof name === 'string' && name && (key === 'extensionsUsed' || used.has(name)),
        ),
      `Invalid surface extension list ${key}`,
    );
    if (key === 'extensionsUsed') for (const name of names) used.add(name);
  }
  const required = new Set(json.extensionsRequired);
  const allowed = new Set([
    'KHR_materials_emissive_strength',
    'KHR_materials_unlit',
    'KHR_materials_clearcoat',
    'KHR_materials_anisotropy',
  ]);
  function checkExtensions(slot, extensions) {
    if (slot?.extensions === undefined) return;
    assert(object(slot.extensions), 'Invalid surface extensions');
    for (const [name, value] of Object.entries(slot.extensions))
      assert(
        extensions.has(name) && used.has(name) && object(value),
        `Unsupported or undeclared surface extension ${name}`,
      );
  }
  // NodeIO represents omitted filter settings as null. Read the original
  // values to distinguish these defaults from explicit invalid settings.
  function checkSampler(id) {
    if (id === undefined) return;
    const sampler = json.samplers?.[id];
    assert(
      index(id) && Array.isArray(json.samplers) && object(sampler),
      'Invalid surface sampler reference',
    );
    checkExtensions(sampler, new Set());
    for (const [key, mode] of samplerModes) {
      assert(
        sampler[key] === undefined || sampler[key] === mode,
        `Sampler ${id}.${key}: surface filtering requires repeat wrap and linear mip filtering`,
      );
    }
  }
  const fallbackSets = new Map();
  for (const [id, material] of (json.materials ?? []).entries()) {
    checkExtensions(material, allowed);
    const pbr = material.pbrMetallicRoughness;
    checkExtensions(pbr, new Set());
    for (const slot of [
      pbr?.baseColorTexture,
      pbr?.metallicRoughnessTexture,
      material.normalTexture,
      material.occlusionTexture,
      material.emissiveTexture,
    ]) {
      if (slot === undefined) continue;
      assert(
        object(slot) &&
          index(slot.index) &&
          Array.isArray(json.textures) &&
          object(json.textures[slot.index]) &&
          (slot.texCoord === undefined || index(slot.texCoord)),
        'Invalid texture info or texCoord',
      );
      const texture = json.textures[slot.index];
      assert(
        index(texture.source) && Array.isArray(json.images) && object(json.images[texture.source]),
        `Invalid surface image reference for texture ${slot.index}`,
      );
      checkSampler(texture.sampler);
      checkExtensions(slot, new Set([transform]));
      const x = slot.extensions?.[transform];
      if (!x) continue;
      checkExtensions(x, new Set());
      assert(
        (x.texCoord === undefined || index(x.texCoord)) &&
          (x.rotation === undefined || Number.isFinite(x.rotation)) &&
          [x.offset, x.scale].every(
            (v) =>
              v === undefined || (Array.isArray(v) && v.length === 2 && v.every(Number.isFinite)),
          ),
        'Invalid KHR_texture_transform parameters',
      );
      if (x.texCoord !== undefined && !required.has(transform)) {
        if (!fallbackSets.has(id)) fallbackSets.set(id, new Set());
        fallbackSets.get(id).add(slot.texCoord ?? 0);
      }
    }
  }
  for (const texture of json.textures ?? []) checkExtensions(texture, new Set());
  for (const mesh of json.meshes ?? [])
    for (const primitive of mesh.primitives ?? []) {
      assert(
        !primitive.extensions?.KHR_materials_variants,
        'Bake material variants into distinct primitives',
      );
      if (primitive.material !== undefined) {
        assert(
          index(primitive.material) && object(json.materials?.[primitive.material]),
          'Invalid surface material reference',
        );
      }
      const attributes = primitive.attributes;
      const count = json.accessors?.[attributes.POSITION]?.count;
      const keys = Object.keys(attributes).filter((key) => key.startsWith('TEXCOORD_'));
      for (let i = 0; i < keys.length; i++) {
        const name = `TEXCOORD_${i}`;
        const key = attributes[name];
        const accessor = json.accessors?.[key];
        assert(
          index(key) &&
            accessor?.type === 'VEC2' &&
            index(count) &&
            count > 0 &&
            accessor.count === count,
          `Missing or invalid ${name}`,
        );
        const { componentType: type, normalized = false } = accessor;
        const quantized =
          required.has('KHR_mesh_quantization') && [5120, 5121, 5122, 5123].includes(type);
        assert(
          typeof normalized === 'boolean' &&
            (quantized ||
              (type === 5126 ? !normalized : normalized && (type === 5121 || type === 5123))),
          `Invalid ${name} encoding`,
        );
      }
      for (const set of fallbackSets.get(primitive.material) ?? [])
        assert(index(attributes[`TEXCOORD_${set}`]), `Missing fallback TEXCOORD_${set}`);
    }
  for (const node of json.nodes ?? [])
    assert(!node.extensions?.EXT_mesh_gpu_instancing, 'Expand glTF GPU instances into nodes');
  // NodeIO can silently reparent a shared child. Validate the selected tree
  // before graph construction so no instances vanish from the compiled draws.
  const pending = [...(json.scenes?.[json.scene ?? 0]?.nodes ?? [])];
  const seen = new Set();
  while (pending.length) {
    const i = pending.pop();
    assert(
      Number.isInteger(i) && i >= 0 && json.nodes?.[i] && !seen.has(i),
      'Invalid glTF hierarchy',
    );
    seen.add(i);
    for (const child of json.nodes[i].children ?? []) pending.push(child);
  }
}

function mapping(info, name) {
  // A loaded document can also be supplied directly, without raw JSON.
  const mag = info.getMagFilter();
  const min = info.getMinFilter();
  assert(
    info.getWrapS() === TextureInfo.WrapMode.REPEAT &&
      info.getWrapT() === TextureInfo.WrapMode.REPEAT &&
      (mag === null || mag === TextureInfo.MagFilter.LINEAR) &&
      (min === null || min === TextureInfo.MinFilter.LINEAR_MIPMAP_LINEAR),
    `${name}: surface filtering requires repeat wrap and linear mip filtering`,
  );
  const x = info.getExtension('KHR_texture_transform');
  const uv = x?.getTexCoord() ?? info.getTexCoord();
  const [u, v] = x?.getOffset() ?? [0, 0];
  const [a, b] = x?.getScale() ?? [1, 1];
  const rotation = x?.getRotation() ?? 0;
  assert(
    Number.isInteger(uv) && uv >= 0 && [u, v, a, b, rotation].every(Number.isFinite),
    `${name}: invalid texture transform`,
  );
  return [uv, u, v, a, b, rotation];
}

// Map all texture slots onto the one packed UV. Do this after dequantisation
// and before tangent generation. Preserve explicitly authored tangent frames.
export function bakeSurfaceUVs(doc, primitives, hasSidecar) {
  const transforms = new Map();
  for (const material of doc.getRoot().listMaterials()) {
    const name = material.getName() || 'Material';
    assert(!material.getEmissiveTexture(), `${name}: bake emissive textures to constant radiance`);
    for (const extension of material.listExtensions()) {
      const type = extension.extensionName;
      if (type === 'KHR_materials_emissive_strength') continue;
      assert(
        hasSidecar &&
          ['KHR_materials_unlit', 'KHR_materials_clearcoat', 'KHR_materials_anisotropy'].includes(
            type,
          ),
        `${name}: bake unsupported extension or supply a compatible sidecar for ${type}`,
      );
      assert(
        !extension.getClearcoatTexture?.() &&
          !extension.getClearcoatNormalTexture?.() &&
          !extension.getClearcoatRoughnessTexture?.() &&
          !extension.getClearcoatRoughnessFactor?.() &&
          !extension.getAnisotropyTexture?.(),
        `${name}: bake coat and anisotropy to supported factors`,
      );
    }
    const slots = [
      material.getBaseColorTextureInfo(),
      material.getNormalTextureInfo(),
      material.getMetallicRoughnessTextureInfo(),
      material.getOcclusionTextureInfo(),
    ].filter(Boolean);
    for (const info of slots) {
      const params = mapping(info, name);
      if (transforms.has(material))
        assert.deepEqual(
          params,
          transforms.get(material),
          `${name}: bake all maps to a common UV set and transform`,
        );
      else transforms.set(material, params);
    }
  }
  for (const prim of primitives) {
    if (!prim.getAttribute('NORMAL')) prim.setAttribute('TANGENT', null);
    const params = transforms.get(prim.getMaterial());
    const mat = prim.getMaterial();
    const colours = prim.getAttribute('COLOR_0');
    if (colours?.getElementSize() === 4 && mat?.getAlphaMode() !== 'BLEND') {
      const rgba = colours.getArray();
      if (mat?.getAlphaMode() === 'MASK' && mat.getAlphaCutoff() > 0 && mat.getBaseColorTexture()) {
        assert(
          rgba.every((a, i) => i % 4 !== 3 || a === 1),
          'Bake vertex alpha into masked base texture for coverage filtering',
        );
      } else if (mat?.getAlphaMode() !== 'MASK' || mat.getAlphaCutoff() === 0) {
        const values = rgba.slice();
        for (let i = 3; i < values.length; i += 4) values[i] = 1;
        prim.setAttribute(
          'COLOR_0',
          doc.createAccessor().setBuffer(colours.getBuffer()).setType('VEC4').setArray(values),
        );
      }
    }
    if (!params) continue;
    const [set, u, v, a, b, angle] = params;
    assert(!mat.getNormalTexture() || (a !== 0 && b !== 0), 'Singular normal texture transform');
    const source = prim.getAttribute(`TEXCOORD_${set}`);
    assert(
      source &&
        source.getElementSize() === 2 &&
        source.getCount() === prim.getAttribute('POSITION').getCount(),
      `Missing or invalid TEXCOORD_${set}`,
    );
    const t = source.getArray();
    assert(t?.every(Number.isFinite), `Non-finite TEXCOORD_${set}`);
    let uv = source;
    if (u !== 0 || v !== 0 || a !== 1 || b !== 1 || angle !== 0) {
      const out = new Float32Array(t.length);
      const c = Math.cos(angle),
        s = Math.sin(angle);
      for (let i = 0; i < t.length; i += 2) {
        out[i] = u + c * a * t[i] - s * b * t[i + 1];
        out[i + 1] = v + s * a * t[i] + c * b * t[i + 1];
      }
      assert(out.every(Number.isFinite), 'Texture transform overflows UV coordinates');
      uv = doc.createAccessor().setBuffer(source.getBuffer()).setType('VEC2').setArray(out);
    }
    prim.setAttribute('TEXCOORD_0', uv);
    for (const key of prim.listSemantics()) {
      if (key.startsWith('TEXCOORD_') && key !== 'TEXCOORD_0') prim.setAttribute(key, null);
    }
  }
}

const CACHE_BITS = 10;

// Integrate horizontal lengths above the threshold along vertical samples
// in each bilinear patch. Include the seam through the repeat sampler.
function coverage(alpha, w, h, cut, cache) {
  const { keys, areas } = cache;
  // The cut and sample count are fixed within one evaluation. Empty
  // entries use key zero, a patch rejected below for every positive cut.
  keys.fill(0);
  const samples = w * h <= 4096 ? 64 : 8;
  let sum = 0;
  for (let y = 0; y < h; ++y) {
    const next = ((y + 1) % h) * w;
    for (let x = 0; x < w; ++x) {
      const right = (x + 1) % w;
      const a = alpha[y * w + x],
        b = alpha[y * w + right],
        c = alpha[next + x],
        d = alpha[next + right];
      if (Math.min(a, b, c, d) >= cut) {
        sum++;
        continue;
      }
      if (Math.max(a, b, c, d) < cut) continue;
      // Repeated alpha patterns need only one integral. Hash to a bounded
      // slot but compare all four bytes and add in the original order.
      const key = a | (b << 8) | (c << 16) | (d << 24);
      const slot = Math.imul(key, 0x9e3779b1) >>> (32 - CACHE_BITS);
      if (keys[slot] === key) {
        sum += areas[slot];
        continue;
      }
      let partial = 0;
      for (let i = 0; i < samples; ++i) {
        const t = (i + 0.5) / samples;
        const l = a + t * (c - a),
          r = b + t * (d - b);
        if (l >= cut && r >= cut) partial++;
        else if (l >= cut || r >= cut) partial += (Math.max(l, r) - cut) / Math.abs(l - r);
      }
      keys[slot] = key;
      areas[slot] = partial / samples;
      sum += areas[slot];
    }
  }
  return sum / (w * h);
}

function mapAlpha(data, values, table) {
  for (let i = 0; i < data.length / 4; ++i) values[i] = table[data[4 * i + 3]];
}

function ditherAlpha(data, values, w, h, ratio, high, low) {
  for (let i = 0; i < w * h; ++i) {
    const x = i % w,
      y = Math.floor(i / w);
    const rank = (x * 0.7548776662466927 + y * 0.5698402909980532 + 0.5) % 1;
    values[i] = Math.round(data[i * 4 + 3] * (rank < ratio ? high : low));
  }
}

function updateCodes(present, quantized, k) {
  let changed = false;
  for (let i = 0; i < 256; ++i)
    if (present[i]) {
      const value = Math.min(255, Math.round(i * k));
      if (quantized[i] !== value) changed = true;
      quantized[i] = value;
    }
  return changed;
}

function preserveMask(image, cut) {
  if (!(cut > 0 && cut <= 255)) return;
  let w = image.width,
    h = image.height;
  const values = new Uint8ClampedArray(w * h);
  const quantized = new Uint8ClampedArray(256);
  const present = new Uint8Array(256);
  const cache = { keys: new Int32Array(1 << CACHE_BITS), areas: new Float64Array(1 << CACHE_BITS) };
  let target = 0;
  for (const [level, data] of image.mips.entries()) {
    if (!level) {
      for (let i = 0; i < w * h; ++i) values[i] = data[i * 4 + 3];
      target = coverage(values, w, h, cut, cache);
    } else {
      // Evaluate the stored result including saturation and byte rounding. Never
      // feed a corrected result into the next level. Prefer unit scale on ties.
      let best = 1,
        error = Infinity,
        low = 0,
        high = 2,
        k = 1,
        delta = 0;
      present.fill(0);
      for (let i = 3; i < data.length; i += 4) present[data[i]] = 1;
      for (let iter = 0; iter < 24; ++iter) {
        // A whole interval of scale factors often rounds to the same image.
        // Only reintegrate if an alpha code in this mip actually changed.
        const changed = updateCodes(present, quantized, k);
        if (iter === 0 || changed) {
          mapAlpha(data, values, quantized);
          delta = coverage(values, w, h, cut, cache) - target;
        }
        if (Math.abs(delta) < error) {
          best = k;
          error = Math.abs(delta);
        }
        if (error < 0.0001) break;
        if (delta > 0) high = k;
        else {
          low = k;
          if (k === 255) break;
          if (k >= high) high = Math.min(255, k * 2);
        }
        k = iter === 0 && delta < 0 ? high : (low + high) * 0.5;
      }
      // Repeated texel values can straddle a threshold together. If no scalar
      // can hit the target, distribute the one-code step deterministically in
      // texture space. Stop before replacing real slopes with noise.
      if (error > 0.01 && low > 0 && (high - low) * 255 < 1) {
        let lo = 0,
          hi = 1;
        const mixed = values.slice(0, w * h);
        for (let i = 0; i < w * h; ++i) mixed[i] = Math.round(data[i * 4 + 3] * best);
        for (let trial = 0; trial < 9; ++trial) {
          const ratio = (lo + hi) * 0.5;
          ditherAlpha(data, values, w, h, ratio, high, low);
          const delta = coverage(values, w, h, cut, cache) - target;
          if (Math.abs(delta) < error) {
            mixed.set(values.subarray(0, w * h));
            error = Math.abs(delta);
            if (error < 0.0001) break;
          }
          if (delta > 0) hi = ratio;
          else lo = ratio;
        }
        for (let i = 0; i < w * h; ++i) data[i * 4 + 3] = mixed[i];
      } else
        for (let i = 3; i < data.length; i += 4)
          data[i] = Math.round(Math.min(255, data[i] * best));
    }
    w = Math.max(w >> 1, 1);
    h = Math.max(h >> 1, 1);
  }
}

// Bilinear periodic resampling at destination texel centres. The destination
// takes the largest source extent per axis, so reduction happens only in mips.
function lane(source, channel, target, to, w, h) {
  const { width, height, data } = source;
  if (width === w && height === h) {
    for (let i = 0; i < w * h * 4; i += 4) target[i + to] = data[i + channel] / 255;
    return;
  }
  for (let y = 0; y < h; ++y) {
    const v = ((y + 0.5) * height) / h - 0.5,
      j = Math.floor(v),
      t = v - j;
    const top = ((j + height) % height) * width * 4 + channel,
      bottom = ((j + 1) % height) * width * 4 + channel;
    for (let x = 0; x < w; ++x) {
      const u = ((x + 0.5) * width) / w - 0.5,
        i = Math.floor(u),
        s = u - i;
      const l = ((i + width) % width) * 4,
        r = ((i + 1) % width) * 4;
      target[4 * (y * w + x) + to] =
        ((data[top + l] * (1 - s) + data[top + r] * s) * (1 - t) +
          (data[bottom + l] * (1 - s) + data[bottom + r] * s) * t) /
        255;
    }
  }
}

// Keep the arithmetic loops independent of source objects. On matching
// extents, round the normal bytes exactly as a Float32 lane write would.
function unitNormals(base, moments, scale, rough, bytes) {
  for (let i = 0; i < base.length; i += 4) {
    const x = (2 * (bytes ? Math.fround(bytes[i] / 255) : moments[i]) - 1) * scale,
      y = (2 * (bytes ? Math.fround(bytes[i + 1] / 255) : moments[i + 1]) - 1) * scale,
      z = 2 * (bytes ? Math.fround(bytes[i + 2] / 255) : moments[i + 2]) - 1;
    const inv = 1 / Math.sqrt(x * x + y * y + z * z);
    if (!(z > 0 && Number.isFinite(inv)))
      throw Error('Use tangent normals with a positive Z component');
    moments[i] = x * inv;
    moments[i + 1] = y * inv;
    moments[i + 2] = z * inv;
    // The otherwise unused alpha lanes retain the two independent terms of
    // the traceless slope covariance. They survive all area reductions.
    base[i + 3] = (x * x - y * y) * inv * inv;
    moments[i + 3] = 2 * x * y * inv * inv;
    const perceptual = rough * base[i + 1];
    const alpha = perceptual * perceptual;
    base[i + 1] = alpha * alpha;
  }
}

function encodeOrm(base, moments, coarse) {
  const dst = new Uint8ClampedArray(base.length);
  for (let i = 0; i < dst.length; i += 4) {
    let green = base[i + 1];
    if (moments) {
      let spread = 0;
      if (coarse) {
        const q = Math.min(1, moments[i] ** 2 + moments[i + 1] ** 2 + moments[i + 2] ** 2);
        // Reciprocal concentration of the mean normal. Ignore float roundoff
        // for a constant map, then convert GGX alpha squared to perceptual r.
        if (q < 0.999999) {
          const x = moments[i],
            y = moments[i + 1];
          const u = base[i + 3] - x * x + y * y,
            v = moments[i + 3] - 2 * x * y;
          const anisotropy = Math.min(1, (u * u + v * v) / ((1 - q) * (1 - q)));
          // A scalar lobe cannot reproduce a directional scratch. Taper
          // the isotropic widening as the slope population becomes axial.
          // Linear interpolation retains ∫((1−u)²+u²)du = 2/3 of the
          // variance of independent samples per axis, hence 4/9 in 2D.
          spread =
            ((4 / 9) * 2 * (1 - 0.75 * anisotropy) * (1 - q)) /
            (Math.sqrt(Math.max(q, 1e-8)) * (3 - q));
        }
      }
      green = Math.sqrt(Math.sqrt(Math.min(1, green + spread)));
    }
    dst[i] = base[i] * 255;
    dst[i + 1] = green * 255;
    dst[i + 2] = base[i + 2] * 255;
    dst[i + 3] = 255;
  }
  return dst;
}

function maps({ mr, ao, strength, normal, scale, rough }) {
  const packed = mr && decodePNG(mr);
  const occ = ao === mr ? packed : ao && decodePNG(ao);
  const width = Math.max(packed?.width ?? 1, occ?.width ?? 1, normal?.width ?? 1);
  const height = Math.max(packed?.height ?? 1, occ?.height ?? 1, normal?.height ?? 1);
  assert(width * height <= 4096 * 4096, 'Surface working set exceeds 16 megapixels');
  let base = new Float32Array(width * height * 4).fill(1);
  if (packed) {
    lane(packed, 1, base, 1, width, height);
    lane(packed, 2, base, 2, width, height);
  }
  if (occ) {
    lane(occ, 0, base, 0, width, height);
    for (let i = 0; i < base.length; i += 4) base[i] = 1 - strength * (1 - base[i]);
  }
  let moments;
  if (normal) {
    moments = new Float32Array(base.length);
    const direct = normal.width === width && normal.height === height;
    if (!direct) for (let i = 0; i < 3; i++) lane(normal, i, moments, i, width, height);
    unitNormals(base, moments, scale, rough, direct ? normal.data : undefined);
  }
  const mips = [];
  for (let w = width, h = height; ; w = Math.max(1, w >> 1), h = Math.max(1, h >> 1)) {
    mips.push(encodeOrm(base, moments, mips.length > 0));
    if (w === 1 && h === 1) break;
    base = reduce(base, w, h);
    if (moments) moments = reduce(moments, w, h);
  }
  return { width, height, format: 0, mips };
}

export function surfaceImages(sources, materials, records) {
  const cache = new Map(),
    names = new Set(),
    textures = [];
  // An ORM usually follows its normal map. Share the decode without keeping
  // a scene's worth of source-sized images in the heap.
  let lastNormal, pixels;
  function normals(source) {
    if (!source) return;
    if (source !== lastNormal) {
      pixels = decodePNG(source);
      lastNormal = source;
    }
    return pixels;
  }
  function append(key, label, encode) {
    const id = JSON.stringify(key);
    if (cache.has(id)) return cache.get(id);
    let name = label;
    for (let n = 2; names.has(name); ++n) name = `${label}~${n}`;
    names.add(name);
    const index = textures.length;
    textures.push({ getName: () => name, encode: () => ({ name, ...encode() }) });
    cache.set(id, index);
    return index;
  }
  for (const [index, record] of records.entries()) {
    const material = materials[index];
    const label = (i) => sources[i].getName() || `Texture${i}`;
    const [color, normal, metal] = record.maps;
    const ao = sources.indexOf(material.getOcclusionTexture());
    assert(!material.getOcclusionTexture() || ao >= 0, 'Missing source occlusion map');
    assert(
      record.maps.length === 3 &&
        record.maps.every((i) => Number.isInteger(i) && i >= -1 && i < sources.length),
      `${record.name}: invalid source map`,
    );
    const f = record.factors,
      rough = f[7],
      scale = f[9],
      strength = material.getOcclusionStrength();
    assert(
      [...f.slice(0, 4), rough, f[8], strength].every(
        (x) => Number.isFinite(x) && x >= 0 && x <= 1,
      ) &&
        f.slice(4, 7).every((x) => Number.isFinite(x) && x >= 0 && x <= 65504) &&
        Number.isFinite(scale) &&
        scale >= 0 &&
        scale <= 8 &&
        Number.isFinite(f[10]) &&
        f[10] >= 0 &&
        f[10] <= 1,
      `${record.name}: invalid surface factors`,
    );
    const opaque = !record.blend && f[10] === 0;
    const cut = !record.blend && f[3] > 0 ? (255 * f[10]) / f[3] : 0;
    if (opaque) f[3] = 1;
    const baseId =
      color < 0
        ? -1
        : append(['color', color, opaque, cut], label(color), () => {
            const result = pngMips(decodePNG(sources[color]), true, opaque);
            preserveMask(result, cut);
            return result;
          });
    const normalId =
      normal < 0
        ? -1
        : append(['normal', normal], label(normal), () => pngMips(normals(sources[normal]), false));
    const norm = scale > 0 ? normal : -1;
    const ormId =
      metal < 0 && ao < 0 && norm < 0
        ? -1
        : append(
            ['orm', metal, ao, strength, norm, norm < 0 ? 0 : scale, norm < 0 ? 0 : rough],
            metal >= 0 ? label(metal) : ao >= 0 ? label(ao) : `${label(norm)}-orm`,
            () =>
              maps({
                mr: sources[metal],
                ao: sources[ao],
                strength,
                normal: normals(sources[norm]),
                scale,
                rough,
              }),
          );
    if (norm >= 0) f[7] = 1;
    record.maps = [baseId, normalId, ormId];
  }
  return textures;
}
