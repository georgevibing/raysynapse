// SPDX-License-Identifier: MIT
// Turn a model that is not glTF into a .glb in memory. ../animation/model.mjs imports the result,
// so every format goes through the one importer and gets the same checks.
//   toGlb(bytes, name, read)   { glb, notes }, or null for a file that is glTF already
//   beside(file)               read for a file on this computer
// read(path) gives the bytes of a file next to the model, or null when there is none.
import { existsSync, readFileSync, readdirSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { glbJson, ImportError } from '../animation/model-report.mjs';
import { pictureType, readBmp, readTga } from './pictures.mjs';
import { readVrm } from './vrm.mjs';

export const MODEL_FILES = Object.freeze(['.glb', '.gltf', '.vrm', '.fbx', '.obj', '.stl', '.ply', '.usdz', '.usd', '.usda', '.usdc']);
export const isModel = (name) => MODEL_FILES.includes(name.match(/\.\w+$/)?.[0].toLowerCase());

/** The format of a model by its content, and by its name where the content does not say. */
export function modelKind(bytes, name = '') {
  const head = String.fromCharCode(...bytes.subarray(0, 2048)), named = name.match(/\.(\w+)$/)?.[1].toLowerCase();
  if (head.startsWith('glTF')) return 'glb';
  if (head.startsWith('Kaydara FBX Binary') || /^\s*; FBX/.test(head) || head.includes('FBXHeaderExtension')) return 'fbx';
  if (/^ply\r?\n/.test(head)) return 'ply';
  if (/^(?:\xef\xbb\xbf)?\s*\{/.test(head)) return 'gltf';
  if (head.startsWith('PXR-USDC') || head.startsWith('#usda') || (head.startsWith('PK\x03\x04') && named !== 'zip')) return 'usd';
  if (bytes.length >= 84 && new DataView(bytes.buffer, bytes.byteOffset).getUint32(80, true) * 50 + 84 === bytes.length) return 'stl';
  if (/^\s*solid\b/.test(head) && /\bfacet\b|\bendsolid\b/.test(head)) return 'stl';
  if (/^(?:[ \t]*(?:#[^\n]*)?\r?\n)*[ \t]*(?:mtllib|usemtl|[og]|v[tn]?)[ \t]/.test(head)) return 'obj';
  return MODEL_FILES.includes('.' + named) ? (named.startsWith('usd') ? 'usd' : named) : null;
}

const plain = (path) => path.replaceAll('\\', '/');
const last = (path) => plain(path).split('/').at(-1);
/** Candidate paths of a file that a model names, nearest first. The stored path is often from another computer. */
export function places(files, model) {
  const out = [], stem = last(model).replace(/\.\w+$/, '');
  for (const file of files.map(plain).filter(Boolean)) if (!/^(?:\/|\w+:)/.test(file)) out.push(file.replace(/^(?:\.\/)+/, ''));
  for (const base of new Set(files.map(last).filter(Boolean)))
    out.push(base, `textures/${base}`, `${stem}.fbm/${base}`, `../textures/${base}`);
  return [...new Set(out)];
}

/** Read files next to a model on this computer. Case-insensitive. */
export function beside(model) {
  return async (path) => {
    let at = dirname(model);
    for (const part of path.split('/')) {
      let next = join(at, part);
      if (!existsSync(next)) {
        const names = existsSync(at) ? readdirSync(at) : [], same = names.find((name) => name.toLowerCase() === part.toLowerCase());
        if (!same) return null;
        next = join(at, same);
      }
      at = next;
    }
    try {
      return readFileSync(at);
    } catch {
      return null; // A directory.
    }
  };
}

const padded = (size) => Math.ceil(size / 4) * 4;
/** A GLB from a glTF JSON and its chunks, each a Uint8Array that starts at a multiple of four. */
export function writeGlb(json, parts) {
  const size = parts.reduce((sum, part) => sum + padded(part.length), 0);
  json.buffers = size ? [{ byteLength: size }] : undefined;
  for (const [key, value] of Object.entries(json)) if (Array.isArray(value) && !value.length) delete json[key]; // glTF does not allow empty arrays.
  const text = new TextEncoder().encode(JSON.stringify(json)), length = padded(text.length);
  const out = new Uint8Array(20 + length + (size ? 8 + size : 0)), words = new DataView(out.buffer);
  [0x46546c67, 2, out.length, length, 0x4e4f534a].forEach((word, i) => words.setUint32(i * 4, word, true));
  out.fill(0x20, 20, 20 + length).set(text, 20);
  if (!size) return out;
  words.setUint32(20 + length, size, true);
  words.setUint32(24 + length, 0x004e4942, true);
  let at = 28 + length;
  for (const part of parts) {
    out.set(part, at);
    at += padded(part.length);
  }
  return out;
}

// Images of one model, each stored once.
class Pictures {
  constructor(json, parts, name, read) {
    Object.assign(this, { json, parts, name, read, notes: [], found: [], files: new Map(), size: parts.reduce((sum, part) => sum + padded(part.length), 0) });
    Object.assign(json, { images: [], textures: [], samplers: [] });
  }
  /** Find an image by the names in the model, or take the embedded bytes. */
  async find(files, inside) {
    const label = last(files.find(Boolean) ?? 'a picture');
    let bytes = inside?.length ? inside : null;
    for (const place of bytes ? [] : places(files, this.name)) {
      if (!this.files.has(place)) this.files.set(place, this.read(place));
      if ((bytes = await this.files.get(place))) break;
    }
    if (!bytes) return this.note(`The picture ${label} is missing. Put it in the same folder as the model.`);
    const same = this.found.find((other) => other.source.length === bytes.length && other.source.every((byte, i) => byte === bytes[i]));
    if (same) return same;
    const type = pictureType(bytes, label), picture = { source: bytes, bytes: type === 'image/png' ? pngOnly(bytes) : bytes, type, label };
    try {
      if (picture.type === 'image/x-tga') picture.pixels = readTga(bytes);
      if (picture.type === 'image/bmp') picture.pixels = readBmp(bytes);
    } catch (error) {
      return this.note(`The picture ${label} cannot be read. ${error.message}.`);
    }
    if (!picture.pixels && !['image/png', 'image/jpeg', 'image/webp', 'image/avif', 'image/ktx2'].includes(picture.type))
      return this.note(`The picture ${label} cannot be read. Save it as PNG with the same name and put it in the same folder as the model.`);
    if (picture.pixels) Object.assign(picture, await this.png(picture.pixels));
    this.found.push(picture);
    return picture;
  }
  note(text) {
    if (!this.notes.includes(text)) this.notes.push(text);
    return null;
  }
  async png(pixels) {
    const { PNG } = (await import('pngjs')).default, out = new PNG({ width: pixels.width, height: pixels.height });
    out.data.set(pixels.data);
    return { pixels, bytes: new Uint8Array(PNG.sync.write(out, { deflateLevel: 1 })), type: 'image/png' };
  }
  async pixels(picture) {
    if (picture.pixels) return picture.pixels;
    const { PNG } = (await import('pngjs')).default;
    let { bytes } = picture;
    if (picture.type === 'image/ktx2') throw new ImportError(`The picture ${picture.label} is KTX2, which cannot be combined with other maps.`, 'Save it as PNG.');
    if (picture.type !== 'image/png') {
      const { Document } = await import('@gltf-transform/core'), { compressTexture } = await import('@gltf-transform/functions');
      const texture = new Document().createTexture(picture.label).setImage(bytes).setMimeType(picture.type);
      await compressTexture(texture, { targetFormat: 'png' });
      bytes = texture.getImage();
    }
    const { width, height, data } = PNG.sync.read(Buffer.from(bytes));
    return (picture.pixels = { width, height, data });
  }
  /** Add an image to the file. Returns the glTF texture reference for a material. */
  use(picture, { move, clamp = [false, false] } = {}) {
    const { json } = this;
    if (picture.image === undefined) {
      json.bufferViews.push({ buffer: 0, byteOffset: this.size, byteLength: picture.bytes.length });
      this.parts.push(picture.bytes);
      this.size += padded(picture.bytes.length);
      picture.image = json.images.push({ name: picture.label, mimeType: picture.type, bufferView: json.bufferViews.length - 1 }) - 1;
    }
    const once = (list, item) => {
      const at = list.findIndex((other) => JSON.stringify(other) === JSON.stringify(item));
      return at < 0 ? list.push(item) - 1 : at;
    };
    const extension = { 'image/webp': 'EXT_texture_webp', 'image/avif': 'EXT_texture_avif', 'image/ktx2': 'KHR_texture_basisu' }[picture.type];
    const sampler = once(json.samplers, { wrapS: clamp[0] ? 33071 : 10497, wrapT: clamp[1] ? 33071 : 10497 });
    const index = once(json.textures, extension ? { sampler, extensions: { [this.needs(extension)]: { source: picture.image } } } : { sampler, source: picture.image });
    if (!move) return { index };
    const [a, b, x, c, d, y] = move, rotation = Math.atan2(-c, a);
    return { index, extensions: { [this.needs('KHR_texture_transform')]: { offset: [x, y], rotation, scale: [Math.hypot(a, c), b * Math.sin(rotation) + d * Math.cos(rotation)] } } };
  }
  needs(extension) {
    this.json.extensionsUsed ??= [];
    if (!this.json.extensionsUsed.includes(extension)) this.json.extensionsUsed.push(extension);
    return extension;
  }
}

/** Some tools write data after the end of a PNG, which decoders reject. */
function pngOnly(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  for (let at = 8; at + 12 <= bytes.length; at += 12 + view.getUint32(at)) if (view.getUint32(at + 4) === 0x49454e44) return bytes.subarray(0, at + 12);
  return bytes;
}

// Bilinear resize with repeat addressing.
function resized(image, width, height) {
  if (image.width === width && image.height === height) return image.data;
  const out = new Uint8Array(width * height * 4);
  for (let y = 0; y < height; ++y)
    for (let x = 0; x < width; ++x) {
      const u = ((x + 0.5) / width) * image.width - 0.5, v = ((y + 0.5) / height) * image.height - 0.5, i = Math.floor(u), j = Math.floor(v);
      for (let c = 0; c < 4; ++c) {
        const at = (a, b) => image.data[(((b + image.height) % image.height) * image.width + ((a + image.width) % image.width)) * 4 + c];
        const top = at(i, j) * (i + 1 - u) + at(i + 1, j) * (u - i), low = at(i, j + 1) * (i + 1 - u) + at(i + 1, j + 1) * (u - i);
        out[(y * width + x) * 4 + c] = Math.round(top * (j + 1 - v) + low * (v - j));
      }
    }
  return out;
}
/** Combine several images. fill(out, at, ...sources) writes one pixel. */
function combined(images, fill) {
  const width = Math.max(...images.filter(Boolean).map((image) => image.width)), height = Math.max(...images.filter(Boolean).map((image) => image.height));
  const from = images.map((image) => image && resized(image, width, height)), data = new Uint8Array(width * height * 4);
  for (let at = 0; at < data.length; at += 4) fill(data, at, ...from);
  return { width, height, data };
}
const luma = (data, at) => Math.round(data[at] * 0.2126 + data[at + 1] * 0.7152 + data[at + 2] * 0.0722);
/** One channel of an image: the one that the model names, or the luminance. */
const grey = ({ channel }) => (channel ? (data, at) => data[at + 'rgba'.indexOf(channel)] : luma);

// The materials that scene.cpp and usd.mjs describe, as glTF materials.
async function finish(json, bin, name, read) {
  const { materials, pictures: maps, notes } = json.extras;
  delete json.extras;
  const pictures = new Pictures(json, [bin], name, read), found = [], done = new Map();
  for (const map of maps) found.push(await pictures.find(map.files, map.size ? bin.subarray(map.at, map.at + map.size) : null));
  const once = async (key, make, label = key) => {
    if (!done.has(key)) done.set(key, Object.assign(await pictures.png(await make()), { label }));
    return done.get(key);
  };
  const alike = (a, b) => JSON.stringify([maps[a].move, maps[a].clamp]) === JSON.stringify([maps[b].move, maps[b].clamp]);
  const material = async (m, textured) => {
    const map = (slot) => (textured && m[slot] !== null && found[m[slot]] ? m[slot] : null), title = m.name || 'A material';
    const surface = { metallicFactor: m.metal, roughnessFactor: m.roughness }, out = { name: m.name || undefined, pbrMetallicRoughness: surface };
    // A base colour map replaces the base colour. Many exporters leave a grey there that they ignore.
    const base = map('baseMap');
    let picture = base === null ? null : found[base], alpha = m.opacity || 1; // An opacity of 0 is treated as unset, because exporters write it for an unused value.
    const cut = map('opacityMap');
    if (cut !== null && (base === null || alike(base, cut))) {
      const mask = await pictures.pixels(found[cut]), pixels = picture && (await pictures.pixels(picture));
      // The mask is in the alpha of its image, or in its luminance.
      const { channel } = maps[cut], value = grey(maps[cut]);
      let own = false;
      for (let i = 3; i < mask.data.length && !own && (channel ?? 'a') === 'a'; i += 4) own = mask.data[i] < 250;
      if (own || (channel ? channel !== 'a' : cut !== base && found[cut] !== picture)) {
        const colour = m.base.map((c) => Math.round(255 * (c <= 0.0031308 ? c * 12.92 : 1.055 * Math.min(c, 1) ** (1 / 2.4) - 0.055)));
        picture = await once(`${picture?.label ?? colour} with ${found[cut].label}${m.whiteIsClear ? ' inverted' : ''}${channel ?? ''}`, () => combined([pixels, mask], (data, at, rgb, a) => {
          for (let c = 0; c < 3; ++c) data[at + c] = rgb ? rgb[at + c] : colour[c];
          data[at + 3] = own ? a[at + 3] : m.whiteIsClear ? 255 - value(a, at) : value(a, at);
        }));
        let clear = 0, soft = 0;
        for (let i = 3; i < picture.pixels.data.length; i += 4) {
          const a = picture.pixels.data[i];
          clear += a < 250;
          soft += a > 25 && a < 230;
        }
        if (clear && m.cutoff > 0) Object.assign(out, { alphaMode: 'MASK', alphaCutoff: m.cutoff });
        else if (clear) out.alphaMode = soft * 80 > picture.pixels.data.length ? 'BLEND' : 'MASK'; // Blended when more than 1 in 20 pixels is translucent.
        alpha = 1;
      }
    } else if (cut !== null) pictures.note(`${title}: The opacity map is placed differently from the colour map, so it is left out.`);
    if (alpha < 1) out.alphaMode = 'BLEND';
    if (picture) surface.baseColorTexture = pictures.use(picture, maps[base ?? cut]);
    surface.baseColorFactor = [...(picture ? (m.tint ?? [1, 1, 1]).map((x) => Math.min(Math.max(x, 0), 1)) : m.base), alpha];

    // glTF stores roughness in green and metalness in blue of one image.
    const rough = map('roughnessMap'), gloss = rough === null ? map('glossMap') : null, metal = map('metalMap'), main = rough ?? gloss ?? metal;
    if (main !== null) {
      let packed;
      if (rough !== null && found[rough] === found[metal] && (maps[rough].channel ?? 'g') === 'g' && (maps[metal].channel ?? 'b') === 'b') packed = found[rough];
      else {
        const with_ = metal !== null && alike(main, metal) ? found[metal] : null;
        if (metal !== null && !with_) pictures.note(`${title}: The metal map is placed differently from the roughness map, so it is left out.`);
        const first = rough ?? gloss, value = first === null ? luma : grey(maps[first]), shine = with_ ? grey(maps[metal]) : luma;
        packed = await once(`${first === null ? '' : found[first].label}${gloss === null ? '' : ' inverted'} and ${with_?.label ?? m.metal} ${[maps[first]?.channel, maps[metal]?.channel]}`, async () =>
          combined([first === null ? null : await pictures.pixels(found[first]), with_ && (await pictures.pixels(with_))], (data, at, r, b) => {
            data[at] = data[at + 3] = 255;
            data[at + 1] = r ? (gloss === null ? value(r, at) : 255 - value(r, at)) : 255;
            data[at + 2] = b ? shine(b, at) : 255;
          }), [found[first]?.label, with_?.label].filter(Boolean).join(' and '));
      }
      surface.metallicRoughnessTexture = pictures.use(packed, maps[main]);
      if (rough !== null || gloss !== null) surface.roughnessFactor = 1;
      if (metal !== null) surface.metallicFactor = 1;
    }
    const bumps = map('normalMap');
    if (bumps !== null) {
      // Older files store a height map here. A tangent-space normal map has a mostly blue average.
      const { data } = m.normals ? { data: [] } : await pictures.pixels(found[bumps]);
      let red = 0, blue = 0;
      for (let i = 0; i < data.length; i += 4 * 7) {
        red += data[i];
        blue += data[i + 2];
      }
      if (m.normals || blue > red * 1.2) out.normalTexture = pictures.use(found[bumps], maps[bumps]);
      else pictures.note(`${title}: ${found[bumps].label} is a height map, which is left out. Bake it to a normal map to keep it.`);
    }
    const shade = map('occlusionMap');
    if (shade !== null) {
      // glTF reads occlusion from red.
      const value = grey(maps[shade]), elsewhere = 'gba'.includes(maps[shade].channel ?? 'r');
      out.occlusionTexture = pictures.use(elsewhere ? await once(`${found[shade].label} ${maps[shade].channel}`, async () => combined([await pictures.pixels(found[shade])], (data, at, a) => data.fill(value(a, at), at, at + 3).fill(255, at + 3, at + 4))) : found[shade], maps[shade]);
    }
    const glow = map('glowMap') === null ? m.glow : [m.glowFactor, m.glowFactor, m.glowFactor], strongest = Math.max(1, ...glow);
    if (Math.max(...glow) > 0) {
      out.emissiveFactor = glow.map((x) => x / strongest);
      if (map('glowMap') !== null) out.emissiveTexture = pictures.use(found[m.glowMap], maps[m.glowMap]);
    }
    const extensions = {
      ...(strongest > 1 ? { KHR_materials_emissive_strength: { emissiveStrength: strongest } } : {}),
      ...(m.coat > 0 ? { KHR_materials_clearcoat: { clearcoatFactor: Math.min(m.coat, 1), clearcoatRoughnessFactor: Math.min(Math.max(m.coatRoughness, 0), 1) } } : {}),
      ...(m.unlit ? { KHR_materials_unlit: {} } : {}),
    };
    if (Object.keys(extensions).length) out.extensions = Object.fromEntries(Object.entries(extensions).map(([key, value]) => [pictures.needs(key), value]));
    if (m.twoSided) out.doubleSided = true;
    return out;
  };
  json.materials = [];
  for (const m of materials) json.materials.push(await material(m, true));
  // A mesh without UVs cannot sample textures. It gets a copy of its material without them.
  const bare = new Map();
  for (const primitive of json.meshes.flatMap((mesh) => mesh.primitives)) {
    const index = primitive.material, made = json.materials[index];
    if (index === undefined || primitive.attributes.TEXCOORD_0 !== undefined || !JSON.stringify(made).includes('Texture"')) continue;
    if (!bare.has(index)) {
      pictures.note(`${made.name || 'A material'}: Some of its surfaces have no UV map, so they show its colour without pictures.`);
      bare.set(index, json.materials.push(await material(materials[index], false)) - 1);
    }
    primitive.material = bare.get(index);
  }
  return { glb: writeGlb(json, pictures.parts), notes: [...notes, ...pictures.notes] };
}

const fix = 'Open the model in the program that made it, or in Blender, and export it again.';
async function scene(kind, bytes, name, read) {
  const { readScene, readUsd } = await import('raysynapse-readers'), notes = [], options = {};
  if (kind === 'obj') {
    const files = new Set([...new TextDecoder().decode(bytes).matchAll(/^[ \t]*mtllib[ \t]+(.+?)[ \t\r]*$/gm)].map((match) => match[1]));
    const texts = [];
    for (const file of files) {
      let text = null;
      for (const place of places([file], name)) if ((text = await read(place))) break;
      if (text) texts.push(new TextDecoder().decode(text));
      else notes.push(`The material file ${last(file)} is missing, so its surfaces are plain. Put it in the same folder as the model.`);
    }
    options.materials = new TextEncoder().encode(texts.join('\n'));
    options.linear = texts.some((text) => /^#.*\bBlender\b/m.test(text)); // Blender writes linear colours.
  }
  let made;
  try {
    made = kind === 'usd' ? await readUsd(bytes, { name: last(name), read }) : await readScene(bytes, options);
  } catch (error) {
    if (error.code) throw error;
    throw new ImportError(`${error.message}.`, fix);
  }
  if (!made.json.meshes.length) throw new ImportError(made.json.animations.length ? 'It holds animation and no mesh.' : 'It holds no mesh with triangles.', made.json.animations.length ? 'Export the character and its actions together in one file.' : fix);
  const { glb, notes: more } = await finish(made.json, made.bin, name, read);
  return { glb, notes: [...notes, ...more] };
}

// One mesh from plain arrays.
async function mesh({ positions, normals, uvs, colours, indices, picture }, name, read) {
  const json = { asset: { version: '2.0', generator: 'RaySynapse' }, scene: 0, scenes: [{ nodes: [0] }], nodes: [{ name: last(name).replace(/\.\w+$/, ''), mesh: 0 }], accessors: [], bufferViews: [] };
  const parts = [];
  let size = 0;
  const add = (values, type, width, extra) => {
    const data = new Uint8Array(values.buffer, values.byteOffset, values.byteLength);
    json.bufferViews.push({ buffer: 0, byteOffset: size, byteLength: data.length });
    parts.push(data);
    size += padded(data.length);
    return json.accessors.push({ bufferView: json.bufferViews.length - 1, componentType: values instanceof Float32Array ? 5126 : 5125, count: values.length / width, type, ...extra }) - 1;
  };
  const min = [Infinity, Infinity, Infinity], max = [-Infinity, -Infinity, -Infinity];
  for (let i = 0; i < positions.length; ++i) {
    if (!Number.isFinite(positions[i])) throw new ImportError('It holds positions that are not numbers.', fix);
    min[i % 3] = Math.min(min[i % 3], positions[i]);
    max[i % 3] = Math.max(max[i % 3], positions[i]);
  }
  const attributes = { POSITION: add(positions, 'VEC3', 3, { min, max }), NORMAL: add(normals, 'VEC3', 3) };
  if (uvs) attributes.TEXCOORD_0 = add(uvs, 'VEC2', 2);
  if (colours) attributes.COLOR_0 = add(colours, 'VEC4', 4);
  const pictures = new Pictures(json, parts, name, read), found = picture && uvs ? await pictures.find([picture]) : null;
  const grey = colours || found ? 1 : 0.6;
  json.materials = [{ name: 'Surface', pbrMetallicRoughness: { baseColorFactor: [grey, grey, grey, 1], metallicFactor: 0, roughnessFactor: 0.6, ...(found ? { baseColorTexture: pictures.use(found) } : {}) } }];
  json.meshes = [{ primitives: [{ attributes, material: 0, ...(indices ? { indices: add(indices, 'SCALAR', 1) } : {}) }] }];
  return { glb: writeGlb(json, pictures.parts), notes: pictures.notes };
}

// Normal of a triangle, with twice its area as the length.
const facing = (p, a, b, c) => {
  const [ux, uy, uz, vx, vy, vz] = [0, 1, 2].map((k) => p[b + k] - p[a + k]).concat([0, 1, 2].map((k) => p[c + k] - p[a + k]));
  return [uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx];
};
function normalize(normals) {
  for (let i = 0; i < normals.length; i += 3) {
    const size = Math.hypot(normals[i], normals[i + 1], normals[i + 2]);
    if (size > 0) for (let k = 0; k < 3; ++k) normals[i + k] /= size;
    else normals[i + 1] = 1;
  }
  return normals;
}

function readStl(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength), count = bytes.length >= 84 ? view.getUint32(80, true) : 0;
  let positions;
  if (count && 84 + count * 50 <= bytes.length && !/^\s*solid[^]*\bfacet\b/.test(String.fromCharCode(...bytes.subarray(0, 512)))) {
    positions = new Float32Array(count * 9);
    for (let i = 0; i < count; ++i) for (let k = 0; k < 9; ++k) positions[i * 9 + k] = view.getFloat32(84 + i * 50 + 12 + k * 4, true);
  } else {
    const found = [];
    for (const match of new TextDecoder().decode(bytes).matchAll(/\bvertex\s+(\S+)\s+(\S+)\s+(\S+)/g)) found.push(+match[1], +match[2], +match[3]);
    positions = Float32Array.from(found.slice(0, found.length - (found.length % 9)));
  }
  if (!positions.length) throw new ImportError('It holds no triangles.', fix);
  // Normals are often wrong or zero in these files. The winding gives the facing of a triangle.
  const normals = new Float32Array(positions.length);
  for (let i = 0; i < positions.length; i += 9) {
    const n = facing(positions, i, i + 3, i + 6);
    for (let k = 0; k < 9; ++k) normals[i + k] = n[k % 3];
  }
  return { positions, normals: normalize(normals) };
}

const SIZES = { char: 1, int8: 1, uchar: 1, uint8: 1, short: 2, int16: 2, ushort: 2, uint16: 2, int: 4, int32: 4, uint: 4, uint32: 4, float: 4, float32: 4, double: 8, float64: 8 };
const READS = { char: 'getInt8', int8: 'getInt8', uchar: 'getUint8', uint8: 'getUint8', short: 'getInt16', int16: 'getInt16', ushort: 'getUint16', uint16: 'getUint16', int: 'getInt32', int32: 'getInt32', uint: 'getUint32', uint32: 'getUint32', float: 'getFloat32', float32: 'getFloat32', double: 'getFloat64', float64: 'getFloat64' };
function readPly(bytes) {
  const top = new TextDecoder('latin1').decode(bytes.subarray(0, 65536)), end = top.match(/\bend_header\r?\n/);
  if (!end) throw new ImportError('Its header has no end.', fix);
  const elements = [];
  let format = '', picture = null;
  for (const line of top.slice(0, end.index).split(/\r?\n/)) {
    const [word, ...rest] = line.trim().split(/\s+/);
    if (word === 'format') format = rest[0];
    else if (word === 'comment' && /^TextureFile$/i.test(rest[0])) picture ??= rest.slice(1).join(' ');
    else if (word === 'element') elements.push({ name: rest[0], count: Number(rest[1]), fields: [] });
    else if (word === 'property' && elements.length) elements.at(-1).fields.push(rest[0] === 'list' ? { name: rest[3], length: rest[1], type: rest[2] } : { name: rest[1], type: rest[0] });
  }
  if (elements.some(({ count, fields }) => !Number.isSafeInteger(count) || count < 0 || count > bytes.length || fields.some((field) => !SIZES[field.type] || (field.length && !SIZES[field.length]))))
    throw new ImportError('Its header is damaged.', fix);
  const start = end.index + end[0].length, view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength), little = format !== 'binary_big_endian';
  const words = format === 'ascii' ? new TextDecoder().decode(bytes.subarray(start)).split(/\s+/).filter(Boolean) : null;
  let at = words ? 0 : start;
  const next = (type) => {
    if (words) {
      if (at >= words.length) throw new ImportError('It ends too early.', fix);
      return Number(words[at++]);
    }
    if (at + SIZES[type] > bytes.length) throw new ImportError('It ends too early.', fix);
    const value = view[READS[type]](at, little);
    at += SIZES[type];
    return value;
  };
  const vertex = {}, corners = [], wedges = [];
  let count = 0;
  for (const element of elements) {
    const own = element.name === 'vertex', face = element.name === 'face';
    if (own) {
      count = element.count;
      for (const field of element.fields) if (!field.length) vertex[field.name] = { values: new Float64Array(count), type: field.type };
    }
    for (let i = 0; i < element.count; ++i) {
      let ring = null, uv = null;
      for (const field of element.fields) {
        if (!field.length) {
          const value = next(field.type);
          if (own) vertex[field.name].values[i] = value;
          continue;
        }
        const size = next(field.length), list = [];
        for (let k = 0; k < size; ++k) list.push(next(field.type));
        if (face && /^vert(?:ex|ices)_ind(?:ex|ices)$/.test(field.name)) ring = list;
        if (face && field.name === 'texcoord') uv = list;
      }
      for (let k = 2; ring && k < ring.length; ++k) {
        corners.push(ring[0], ring[k - 1], ring[k]);
        if (uv?.length === ring.length * 2) wedges.push(uv[0], uv[1], uv[k * 2 - 2], uv[k * 2 - 1], uv[k * 2], uv[k * 2 + 1]);
      }
    }
  }
  const pick = (...names) => names.map((name) => vertex[name]);
  if (pick('x', 'y', 'z').includes(undefined)) throw new ImportError('It holds no vertices.', fix);
  if (!corners.length) throw new ImportError('It is a cloud of points without triangles.', 'Make a mesh from the points, for example in MeshLab with Screened Poisson, and export that.');
  if (corners.some((corner) => !(corner >= 0 && corner < count))) throw new ImportError('A triangle names a vertex that is not there.', fix);
  const split = wedges.length === corners.length * 2, order = split ? corners : null, total = order ? order.length : count;
  const gather = (fields, width, change = (x) => x) => {
    const out = new Float32Array(total * width).fill(1);
    fields.forEach((field, k) => {
      if (field) for (let i = 0; i < total; ++i) out[i * width + k] = change(field.values[order ? order[i] : i], field.type, k);
    });
    return out;
  };
  const positions = gather(pick('x', 'y', 'z'), 3), indices = split ? null : Uint32Array.from(corners);
  let normals;
  if (pick('nx', 'ny', 'nz').includes(undefined)) {
    // Smooth normals: the area-weighted mean of the adjacent triangles.
    const shared = new Float64Array(count * 3), points = gatherPoints(pick('x', 'y', 'z'), count);
    for (let i = 0; i < corners.length; i += 3) {
      const n = facing(points, corners[i] * 3, corners[i + 1] * 3, corners[i + 2] * 3);
      for (let j = 0; j < 3; ++j) for (let k = 0; k < 3; ++k) shared[corners[i + j] * 3 + k] += n[k];
    }
    normals = new Float32Array(total * 3);
    for (let i = 0; i < total; ++i) for (let k = 0; k < 3; ++k) normals[i * 3 + k] = shared[(order ? order[i] : i) * 3 + k];
  } else normals = gather(pick('nx', 'ny', 'nz'), 3);
  const flat = [['u', 'v'], ['s', 't'], ['texture_u', 'texture_v']].map((names) => pick(...names)).find((fields) => !fields.includes(undefined));
  const uvs = split ? Float32Array.from(wedges, (x, i) => (i % 2 ? 1 - x : x)) : flat ? gather(flat, 2, (x, _, k) => (k ? 1 - x : x)) : undefined;
  const paint = pick('red', 'green', 'blue').includes(undefined) ? pick('diffuse_red', 'diffuse_green', 'diffuse_blue') : pick('red', 'green', 'blue', 'alpha');
  const most = { uchar: 255, uint8: 255, ushort: 65535, uint16: 65535 };
  const colours = paint.slice(0, 3).includes(undefined) ? undefined : gather(paint, 4, (x, type, k) => {
    const c = x / (most[type] ?? 1);
    return k === 3 ? c : c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
  });
  return { positions, normals: normalize(normals), uvs, colours, indices, picture };
}
function gatherPoints(fields, count) {
  const out = new Float64Array(count * 3);
  for (let i = 0; i < count; ++i) for (let k = 0; k < 3; ++k) out[i * 3 + k] = fields[k].values[i];
  return out;
}

// Key in the extras of a scene and of its joints for the result of readVrm().
export const LIVING = 'raysynapseLiving';
// A VRM avatar is a .glb with extensions. Version 0 faces the opposite direction.
function vrm(bytes) {
  const json = glbJson(bytes);
  if (!json?.extensionsUsed?.some((name) => /^VRM/.test(name))) return null;
  const old = !!json.extensions?.VRM, ours = (name) => !/^VRM/.test(name);
  // Its expressions and springs go to compileRig, which finds the joints by these indices.
  const living = readVrm(json);
  if (living) {
    const mark = (node) => {
      if (json.nodes?.[node]) json.nodes[node].extras = { ...json.nodes[node].extras, [LIVING]: node };
    };
    for (const [, node] of living.face.joints) mark(node);
    for (const { node } of [...living.swing.bodies, ...living.swing.chains.flatMap(({ joints }) => joints)]) mark(node);
    const scene = json.scenes?.[json.scene ?? 0];
    if (scene) scene.extras = { ...scene.extras, [LIVING]: living };
  }
  json.extensionsUsed = json.extensionsUsed.filter(ours);
  if (json.extensionsRequired) json.extensionsRequired = json.extensionsRequired.filter(ours);
  if (old) {
    const shown = json.scenes?.[json.scene ?? 0];
    if (shown?.nodes?.length) shown.nodes = [json.nodes.push({ name: 'VRM', rotation: [0, 1, 0, 0], children: shown.nodes }) - 1];
  }
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength), bin = 20 + view.getUint32(12, true);
  const part = bin + 8 <= bytes.length ? bytes.subarray(bin + 8, bin + 8 + view.getUint32(bin, true)) : null;
  return { glb: writeGlb(json, part ? [part] : []), notes: ['Its toon shading and what its expressions do to materials are left out.'] };
}

export async function toGlb(bytes, name, read) {
  const kind = modelKind(bytes, name);
  if (kind === 'glb') return vrm(bytes);
  if (kind === 'gltf') return null;
  if (kind === 'stl') return mesh(readStl(bytes), name, read);
  if (kind === 'ply') return mesh(readPly(bytes), name, read);
  if (kind === 'fbx' || kind === 'obj' || kind === 'usd') return scene(kind, bytes, name, read);
  throw new ImportError('Its format is not known.', `Use ${MODEL_FILES.slice(0, -1).join(', ')} or ${MODEL_FILES.at(-1)}.`);
}
