// SPDX-License-Identifier: MIT
// Compile a glTF scene laid out in Blender or any glTF tool into one level file. Nodes that
// share a mesh become placements of one model, which the game loads once and draws as copies.
// Lights, cameras and the custom properties of every node are kept. The file is read by
// engine/stage/level.hpp. Games and tools import through this file and print the same report.
//   node engine/animation/level.mjs level.glb out/level.level [--textures fast|compressed] [--stream]
//
// With --stream the detail that streams goes into out/level.level.pages, one file for all models.
// The level file, little-endian. Strings are a uint32 byte length and UTF-8 bytes.
//   char[8] "LEVEL001", uint32 version 1, uint32 requiredFeatures, uint32 headerFlags 0,
//   string toolRevision, string name
//   uint32 models     { string name, uint32 byteLength, byte pack[byteLength] }   SCENE002 packs
//   with feature bit 0 (sharedTextures) only:
//   uint32 textures   { string name, uint32 width, uint32 height, uint32 levels, uint32 format,
//                       uint32 byteLength, byte mips[byteLength] }
//                     then for each model uint32 count { uint32 texture }: the textures of its pack in
//                     order. The pack holds one texel in the place of each.
//   uint32 lights     { string name, uint32 type, float colour[3], float intensity, float range,
//                       float innerCone, float outerCone }   type 0 directional, 1 point, 2 spot
//   uint32 cameras    { string name, uint32 type, float yfov, float aspect, float znear, float zfar,
//                       float xmag, float ymag }             type 0 perspective, 1 orthographic
//   uint32 nodes      { string name, int32 parent, float local[16], float world[16], int32 model,
//                       int32 light, int32 camera, uint32 properties
//                       { string key, uint32 type, value } } type 0 flag (uint32), 1 number
//                       (double), 2 text (string), 3 numbers (uint32 count, double[count])
//   uint32 extensions { char tag[4], uint32 version, uint32 flags, uint32 byteLength, payload }
//                     SHOT holds the cameras that move, see shots.mjs. A reader may skip it.
// Units are those of KHR_lights_punctual and glTF: metres, radians, lux for a directional light
// and candela for point and spot lights. Matrices are column-major. -1 means none.
import { createHash } from 'node:crypto';
import { mkdirSync, mkdtempSync, readFileSync, renameSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { basename, dirname, join } from 'node:path';
import { pathToFileURL } from 'node:url';
import { FORMAT, formatByteSize } from '../assets/formats.mjs';
import { pagesBeside } from '../assets/cluster-pack.mjs';
import { MIPS_TAG, MIPS_VERSION, mipSection, streamImage } from '../assets/mips.mjs';
import { PagesFile } from '../assets/pack.mjs';
import { TOOL_REVISION } from '../assets/tool-revision.mjs';
import { ImportError, NOTES, advise, foresee, pagesLine } from './model-report.mjs';
import { SHOT_TAG, SHOT_VERSION, cameraShots, readShots, shotSection } from './shots.mjs';

export const LEVEL_MAGIC = 'LEVEL001';
export const LEVEL_VERSION = 1;
export const LEVEL_FEATURE = Object.freeze({ none: 0, sharedTextures: 1 << 0, knownMask: 1 << 0 });
export const LEVEL_EXTENSION_FLAG = Object.freeze({ none: 0, required: 1 << 0, knownMask: 1 << 0 });
export const LIGHT_TYPE = Object.freeze({ directional: 0, point: 1, spot: 2 });
export const CAMERA_TYPE = Object.freeze({ perspective: 0, orthographic: 1 });
export const PROPERTY_TYPE = Object.freeze({ flag: 0, number: 1, text: 2, numbers: 3 });
// What the reader accepts. engine/stage/level.hpp holds the same numbers.
export const LEVEL_LIMITS = Object.freeze({
  name: 256, text: 4096, toolRevision: 128, models: 4096, packBytes: 1 << 30, lights: 65536, cameras: 4096,
  textures: 65536, textureBytes: 512 << 20, modelTextures: 4096, nodes: 1 << 20, properties: 256, numbers: 16, localLights: 4096, extensions: 64, extensionBytes: 64 << 20,
});

// A refusal that names what to fix. reason is one of: damaged, extension, skinned, spotCone,
// light, missing, mesh, limit. The starter turns it into an RS-* problem code.
export class LevelError extends ImportError {
  constructor(reason, message, ...steps) {
    super(message, ...steps);
    this.reason = reason;
  }
}

// ---------------------------------------------------------------------------------------------
// The file itself. writeLevel and decodeLevel are exact inverses.

class Writer {
  constructor() {
    this.parts = [];
  }
  bytes(b) {
    this.parts.push(Buffer.from(b.buffer ? new Uint8Array(b.buffer, b.byteOffset, b.byteLength) : b));
  }
  u32(v) {
    const b = Buffer.alloc(4);
    b.writeUInt32LE(v >>> 0);
    this.parts.push(b);
  }
  i32(v) {
    const b = Buffer.alloc(4);
    b.writeInt32LE(v);
    this.parts.push(b);
  }
  f32(v) {
    const b = Buffer.alloc(4);
    b.writeFloatLE(v);
    this.parts.push(b);
  }
  f64(v) {
    const b = Buffer.alloc(8);
    b.writeDoubleLE(v);
    this.parts.push(b);
  }
  string(s, limit, what) {
    const b = Buffer.from(s, 'utf8');
    if (b.length > limit || s.includes('\0')) throw new LevelError('limit', `${what} "${s.slice(0, 40)}" is longer than ${limit} bytes or holds a NUL.`);
    this.u32(b.length);
    this.parts.push(b);
  }
  finish() {
    return Buffer.concat(this.parts);
  }
}

const finite = (x) => typeof x === 'number' && Number.isFinite(x);
const f32 = (x) => Math.fround(x);

// level: { name, models: [{ name, pack, textures }], textures: [...], lights: [...], cameras: [...], nodes: [...],
//          extensions: [] }. Without textures every pack holds its own.
export function writeLevel(level, { toolRevision = TOOL_REVISION, requiredFeatures = 0 } = {}) {
  const L = LEVEL_LIMITS, w = new Writer();
  const need = (ok, message) => {
    if (!ok) throw new LevelError('limit', message);
  };
  w.bytes(Buffer.from(LEVEL_MAGIC, 'ascii'));
  w.u32(LEVEL_VERSION);
  const shared = level.textures ?? [];
  w.u32(shared.length ? requiredFeatures | LEVEL_FEATURE.sharedTextures : requiredFeatures);
  w.u32(0);
  need(toolRevision.length >= 1, 'The tool revision is empty.');
  w.string(toolRevision, L.toolRevision, 'The tool revision');
  w.string(level.name ?? '', L.name, 'The level name');
  need(level.models.length <= L.models, `A level holds at most ${L.models} models.`);
  w.u32(level.models.length);
  for (const model of level.models) {
    w.string(model.name, L.name, 'The model name');
    need(model.pack.length > 0 && model.pack.length <= L.packBytes, `The model ${model.name} is empty or larger than 1 GiB.`);
    w.u32(model.pack.length);
    w.bytes(model.pack);
  }
  if (shared.length) {
    need(shared.length <= L.textures, `A level holds at most ${L.textures} different textures.`);
    w.u32(shared.length);
    for (const t of shared) {
      w.string(t.name, L.text, 'The texture name');
      const bytes = t.mips.reduce((sum, mip) => sum + mip.byteLength, 0);
      need(bytes <= L.textureBytes, `The texture ${t.name} is larger than 512 MiB.`);
      for (const value of [t.width, t.height, t.mips.length, t.format, bytes]) w.u32(value);
      for (const mip of t.mips) w.bytes(mip);
    }
    for (const model of level.models) {
      const used = model.textures ?? [];
      need(used.length <= L.modelTextures && used.every((i) => i >= 0 && i < shared.length), `The model ${model.name} uses a texture the level does not have.`);
      w.u32(used.length);
      for (const i of used) w.u32(i);
    }
  }
  need(level.lights.length <= L.lights, `A level holds at most ${L.lights} lights.`);
  w.u32(level.lights.length);
  for (const light of level.lights) {
    w.string(light.name, L.name, 'The light name');
    w.u32(LIGHT_TYPE[light.type]);
    for (const c of light.colour) w.f32(c);
    w.f32(light.intensity);
    w.f32(light.range ?? 0);
    w.f32(light.inner ?? 0);
    w.f32(light.outer ?? 0);
  }
  need(level.cameras.length <= L.cameras, `A level holds at most ${L.cameras} cameras.`);
  w.u32(level.cameras.length);
  for (const camera of level.cameras) {
    w.string(camera.name, L.name, 'The camera name');
    w.u32(CAMERA_TYPE[camera.type]);
    for (const key of ['yfov', 'aspect', 'znear', 'zfar', 'xmag', 'ymag']) w.f32(camera[key] ?? 0);
  }
  need(level.nodes.length <= L.nodes, `A level holds at most ${L.nodes} nodes.`);
  w.u32(level.nodes.length);
  for (const node of level.nodes) {
    w.string(node.name, L.name, 'The node name');
    w.i32(node.parent);
    for (const x of node.local) w.f32(x);
    for (const x of node.world) w.f32(x);
    w.i32(node.model ?? -1);
    w.i32(node.light ?? -1);
    w.i32(node.camera ?? -1);
    const properties = node.properties ?? [];
    need(properties.length <= L.properties, `The node ${node.name} has more than ${L.properties} custom properties.`);
    w.u32(properties.length);
    for (const p of properties) {
      w.string(p.key, L.name, 'The property name');
      w.u32(PROPERTY_TYPE[p.type]);
      if (p.type === 'flag') w.u32(p.value ? 1 : 0);
      else if (p.type === 'number') w.f64(p.value);
      else if (p.type === 'text') w.string(p.value, L.text, `The text of ${p.key}`);
      else {
        w.u32(p.value.length);
        for (const x of p.value) w.f64(x);
      }
    }
  }
  const extensions = level.extensions ?? [];
  w.u32(extensions.length);
  for (const e of extensions) {
    w.bytes(Buffer.from(e.tag, 'ascii'));
    w.u32(e.version);
    w.u32(e.flags);
    w.u32(e.payload.length);
    w.bytes(e.payload);
  }
  return w.finish();
}

// The JS twin of stage::readLevel, for tools and tests. Refuses what the C++ reader refuses.
export function decodeLevel(input, sourceName = 'level') {
  const buf = Buffer.from(input.buffer ? new Uint8Array(input.buffer, input.byteOffset, input.byteLength) : input);
  const L = LEVEL_LIMITS, rebuild = 'Import the level from its .glb again.';
  let p = 0;
  const fail = (what) => {
    throw new LevelError('damaged', `${sourceName}: ${what}. ${rebuild}`);
  };
  const need = (n) => {
    if (n < 0 || p + n > buf.length) fail('the level file is truncated');
  };
  const u32 = () => (need(4), (p += 4), buf.readUInt32LE(p - 4));
  const i32 = () => (need(4), (p += 4), buf.readInt32LE(p - 4));
  const g32 = () => (need(4), (p += 4), buf.readFloatLE(p - 4));
  const g64 = () => (need(8), (p += 8), buf.readDoubleLE(p - 8));
  const count = (limit, what) => {
    const n = u32();
    if (n > limit) fail(`${what} count ${n} is over ${limit}`);
    return n;
  };
  const str = (limit, what) => {
    const n = count(limit, what);
    need(n);
    const s = buf.toString('utf8', p, p + n);
    p += n;
    if (s.includes('\0')) fail(`${what} holds a NUL`);
    return s;
  };
  need(8);
  const magic = buf.toString('latin1', 0, 8);
  p = 8;
  const m = /^LEVEL(\d{3})$/.exec(magic);
  if (!m) fail('it is not a level file');
  const version = Number(m[1]);
  if (version !== LEVEL_VERSION)
    throw new LevelError('damaged', `${sourceName}: level file v${version} is not supported (reader supports v1..v1). ${rebuild}`);
  if (u32() !== version) fail('the header version does not match its signature');
  const requiredFeatures = u32();
  if (requiredFeatures & ~LEVEL_FEATURE.knownMask)
    throw new LevelError('damaged', `${sourceName}: level file v1 requires unsupported feature bits 0x${(requiredFeatures >>> 0).toString(16).padStart(8, '0')}. ${rebuild}`);
  const headerFlags = u32();
  if (headerFlags) fail(`it has unsupported headerFlags 0x${headerFlags.toString(16).padStart(8, '0')}`);
  const toolRevision = str(L.toolRevision, 'the tool revision');
  if (!toolRevision) fail('the tool revision is empty');
  const level = { magic, version, requiredFeatures, headerFlags, toolRevision, name: str(L.name, 'the level name'), models: [], lights: [], cameras: [], nodes: [], shots: [], skippedOptionalExtensions: 0 };
  for (let i = 0, n = count(L.models, 'model'); i < n; ++i) {
    const name = str(L.name, 'a model name'), length = count(L.packBytes, 'pack byte');
    if (!length) fail(`model ${name} is empty`);
    need(length);
    level.models.push({ name, pack: buf.subarray(p, p + length) });
    p += length;
  }
  if (requiredFeatures & LEVEL_FEATURE.sharedTextures) {
    level.textures = [];
    for (let i = 0, n = count(L.textures, 'texture'); i < n; ++i) {
      const name = str(L.text, 'a texture name'), width = u32(), height = u32(), levels = u32(), format = u32();
      const length = count(L.textureBytes, 'texture byte');
      const known = Object.values(FORMAT).includes(format) && width >= 1 && height >= 1 && width <= 16384 && height <= 16384 &&
        levels >= 1 && levels <= Math.floor(Math.log2(Math.max(width, height))) + 1 && (format < 3 || (width % 4 === 0 && height % 4 === 0));
      if (!known || length !== formatByteSize(format, width, height, levels)) fail(`the texture ${name} has a size, format or byte count a texture cannot have`);
      need(length);
      const mips = [];
      for (let k = 0; k < levels; ++k) {
        const size = formatByteSize(format, Math.max(1, width >> k), Math.max(1, height >> k), 1);
        mips.push(buf.subarray(p, p + size));
        p += size;
      }
      level.textures.push({ name, width, height, format, mips });
    }
    for (const model of level.models)
      model.textures = Array.from({ length: count(L.modelTextures, 'model texture') }, () => {
        const i = u32();
        if (i >= level.textures.length) fail(`the model ${model.name} uses texture ${i}, which the level does not have`);
        return i;
      });
  }
  const types = (table) => Object.fromEntries(Object.entries(table).map(([k, v]) => [v, k]));
  const lightTypes = types(LIGHT_TYPE), cameraTypes = types(CAMERA_TYPE), propertyTypes = types(PROPERTY_TYPE);
  for (let i = 0, n = count(L.lights, 'light'); i < n; ++i) {
    const name = str(L.name, 'a light name'), type = lightTypes[u32()];
    if (!type) fail(`light ${name} has an unknown type`);
    level.lights.push({ name, type, colour: [g32(), g32(), g32()], intensity: g32(), range: g32(), inner: g32(), outer: g32() });
  }
  for (let i = 0, n = count(L.cameras, 'camera'); i < n; ++i) {
    const name = str(L.name, 'a camera name'), type = cameraTypes[u32()];
    if (!type) fail(`camera ${name} has an unknown type`);
    level.cameras.push({ name, type, yfov: g32(), aspect: g32(), znear: g32(), zfar: g32(), xmag: g32(), ymag: g32() });
  }
  for (let i = 0, n = count(L.nodes, 'node'); i < n; ++i) {
    const name = str(L.name, 'a node name'), parent = i32();
    if (parent < -1 || parent >= i) fail(`node ${name} has a parent that does not come before it`);
    const local = Array.from({ length: 16 }, g32), world = Array.from({ length: 16 }, g32);
    const ref = (table, what) => {
      const v = i32();
      if (v < -1 || v >= table.length) fail(`node ${name} uses ${what} ${v}, which the level does not have`);
      return v;
    };
    const node = { name, parent, local, world, model: ref(level.models, 'model'), light: ref(level.lights, 'light'), camera: ref(level.cameras, 'camera'), properties: [] };
    for (let k = 0, m2 = count(L.properties, 'property'); k < m2; ++k) {
      const key = str(L.name, 'a property name'), type = propertyTypes[u32()];
      if (!key) fail(`node ${name} has a property without a name`);
      if (!type) fail(`property ${key} of node ${name} has an unknown type`);
      let value;
      if (type === 'flag') {
        const v = u32();
        if (v > 1) fail(`property ${key} of node ${name} is not 0 or 1`);
        value = v === 1;
      } else if (type === 'number') value = g64();
      else if (type === 'text') value = str(L.text, `the text of ${key}`);
      else {
        const c = count(L.numbers, `numbers of ${key}`);
        if (!c) fail(`property ${key} of node ${name} holds no numbers`);
        value = Array.from({ length: c }, g64);
      }
      node.properties.push({ key, type, value });
    }
    level.nodes.push(node);
  }
  for (let i = 0, n = count(L.extensions, 'extension'); i < n; ++i) {
    need(16);
    const tag = buf.toString('latin1', p, p + 4);
    p += 4;
    if (!/^[\x21-\x7e]{4}$/.test(tag)) fail('an extension tag is invalid');
    const v = u32(), flags = u32(), length = count(L.extensionBytes, 'extension byte');
    if (!v) fail(`extension '${tag}' has invalid chunk version 0`);
    if (flags & ~LEVEL_EXTENSION_FLAG.knownMask) fail(`extension '${tag}' has unsupported extension flags 0x${flags.toString(16).padStart(8, '0')}`);
    need(length);
    if (tag === MIPS_TAG && v === MIPS_VERSION) { // Images that stream. Here they have their last levels.
      (level.extensions ??= []).push({ tag, version: v, flags, payload: buf.subarray(p, p += length) });
      continue;
    }
    const film = tag === SHOT_TAG && v === SHOT_VERSION;
    if (!film && flags & LEVEL_EXTENSION_FLAG.required)
      throw new LevelError('damaged', `${sourceName}: level file v1 requires unsupported extension '${tag}' v${v} (reader supports v1..v1). ${rebuild}`);
    if (film) level.shots = readShots(buf.subarray(p, p + length), level.nodes, level.cameras, fail);
    else ++level.skippedOptionalExtensions;
    p += length;
  }
  if (p !== buf.length) fail('it has bytes after its last section');
  return level;
}

// ---------------------------------------------------------------------------------------------
// From glTF to a level.

const determinant = (m) => m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);

// Blender custom properties, as glTF extras, in the four kinds a level keeps. A group of
// properties is kept with dotted names. Returns the kept properties and the names left out.
export function readProperties(extras, prefix = '', depth = 0) {
  const kept = [], skipped = [];
  if (!extras || typeof extras !== 'object' || Array.isArray(extras)) return { kept, skipped };
  for (const [name, value] of Object.entries(extras)) {
    const key = prefix + name;
    if (!name || Buffer.byteLength(key) > LEVEL_LIMITS.name || key.includes('\0')) skipped.push({ key, why: 'its name is empty or too long' });
    else if (typeof value === 'boolean') kept.push({ key, type: 'flag', value });
    else if (finite(value)) kept.push({ key, type: 'number', value });
    else if (typeof value === 'string') {
      if (Buffer.byteLength(value) > LEVEL_LIMITS.text || value.includes('\0')) skipped.push({ key, why: `text holds up to ${LEVEL_LIMITS.text} bytes` });
      else kept.push({ key, type: 'text', value });
    } else if (Array.isArray(value)) {
      if (value.length >= 1 && value.length <= LEVEL_LIMITS.numbers && value.every(finite)) kept.push({ key, type: 'numbers', value: [...value] });
      else skipped.push({ key, why: `a list holds 1 to ${LEVEL_LIMITS.numbers} numbers` });
    } else if (value && typeof value === 'object' && depth < 4) {
      const inner = readProperties(value, key + '.', depth + 1);
      kept.push(...inner.kept);
      skipped.push(...inner.skipped);
    } else skipped.push({ key, why: value === null ? 'it has no value' : 'groups nest at most four deep' });
  }
  if (kept.length > LEVEL_LIMITS.properties) {
    for (const p of kept.splice(LEVEL_LIMITS.properties)) skipped.push({ key: p.key, why: `a node keeps at most ${LEVEL_LIMITS.properties} properties` });
  }
  return { kept, skipped };
}

// What the JSON alone says is wrong. Throws a LevelError that names the node, light or mesh.
export function checkLevelJson(json, name) {
  const { refused } = foresee(json);
  if (refused.length) {
    const reason = /requires/.test(refused[0]) ? 'extension' : 'mesh';
    throw new LevelError(reason, `${name} cannot be a level. ${refused[0]}.`, advise(refused[0]));
  }
  const nodes = json.nodes ?? [], meshes = json.meshes ?? [], cameras = json.cameras ?? [];
  const lights = json.extensions?.KHR_lights_punctual?.lights ?? [];
  const label = (node, i) => (node.name ? `"${node.name}"` : `node ${i}`);
  for (const [i, node] of nodes.entries()) {
    if (node.mesh !== undefined && !(Number.isInteger(node.mesh) && meshes[node.mesh]))
      throw new LevelError('missing', `${name}: ${label(node, i)} uses mesh ${node.mesh}, which the file does not have.`, 'Export the level again from Blender.');
    if (node.camera !== undefined && !(Number.isInteger(node.camera) && cameras[node.camera]))
      throw new LevelError('missing', `${name}: ${label(node, i)} uses camera ${node.camera}, which the file does not have.`, 'Export the level again from Blender.');
    const light = node.extensions?.KHR_lights_punctual?.light;
    if (light !== undefined && !(Number.isInteger(light) && lights[light]))
      throw new LevelError('missing', `${name}: ${label(node, i)} uses light ${light}, which the file does not have.`, 'Export the level again from Blender.');
    for (const child of node.children ?? [])
      if (!Number.isInteger(child) || !nodes[child])
        throw new LevelError('missing', `${name}: ${label(node, i)} has child ${child}, which the file does not have.`, 'Export the level again from Blender.');
    if (node.mesh !== undefined && node.skin !== undefined)
      throw new LevelError('skinned', `${name}: ${label(node, i)} is a skinned mesh. A level holds scenery, and its placements do not play animation.`,
        'Export the character as its own .glb into models/ and place it from your game, or delete it from the level.');
    if (node.mesh !== undefined && !(meshes[node.mesh].primitives ?? []).length)
      throw new LevelError('mesh', `${name}: ${label(node, i)} uses mesh ${meshes[node.mesh].name ? `"${meshes[node.mesh].name}"` : node.mesh}, which has nothing to draw.`, 'Delete the empty object or give it faces.');
  }
  for (const [i, light] of lights.entries()) {
    const what = `light ${light.name ? `"${light.name}"` : i}`;
    if (!['directional', 'point', 'spot'].includes(light.type))
      throw new LevelError('light', `${name}: ${what} has type "${light.type}". KHR_lights_punctual has directional, point and spot lights.`, 'Export the level again from Blender.');
    const colour = light.color ?? [1, 1, 1], intensity = light.intensity ?? 1;
    if (!(Array.isArray(colour) && colour.length === 3 && colour.every((c) => finite(c) && c >= 0)) || !(finite(intensity) && intensity >= 0 && intensity <= 1e12))
      throw new LevelError('light', `${name}: ${what} needs a colour of three numbers of at least 0 and an intensity from 0 to 1e12.`, 'Set the colour and power of the light in Blender.');
    if (light.range !== undefined && !(finite(light.range) && light.range >= 1e-4))
      throw new LevelError('light', `${name}: ${what} has range ${light.range}. A range is a distance in metres above 0.0001, or left out for no cut.`, 'Set Custom Distance on the light in Blender, or turn it off.');
    if (light.type === 'spot') {
      const inner = light.spot?.innerConeAngle ?? 0, outer = light.spot?.outerConeAngle ?? Math.PI / 4;
      if (!(finite(inner) && finite(outer) && inner >= 0 && inner < outer && outer <= Math.PI / 2 + 1e-7 && Math.cos(inner) > Math.cos(outer)))
        throw new LevelError('spotCone', `${name}: spot ${what.slice(6)} has an inner cone of ${inner} and an outer cone of ${outer} radians. KHR_lights_punctual needs 0 <= inner < outer <= pi/2.`,
          'In Blender set the Spot Size to at most 180 degrees and the Blend above 0.');
    }
  }
  for (const [i, camera] of cameras.entries()) {
    const what = `camera ${camera.name ? `"${camera.name}"` : i}`, p = camera.perspective, o = camera.orthographic;
    const ok = camera.type === 'perspective'
      ? p && finite(p.yfov) && p.yfov > 0 && p.yfov < Math.PI && finite(p.znear) && p.znear > 0 && (p.zfar === undefined || (finite(p.zfar) && p.zfar > p.znear)) && (p.aspectRatio === undefined || (finite(p.aspectRatio) && p.aspectRatio > 0))
      : camera.type === 'orthographic' && o && finite(o.xmag) && o.xmag !== 0 && finite(o.ymag) && o.ymag !== 0 && finite(o.znear) && o.znear >= 0 && finite(o.zfar) && o.zfar > o.znear;
    if (!ok)
      throw new LevelError('missing', `${name}: ${what} has a lens or clip planes a camera cannot use.`, 'Set a focal length and clip distances above 0 on the camera in Blender.');
  }
}

// Import a level. Writes output and returns what it holds and what was left out.
// options are those of importModel (textures, basisDirectory, uncompressedTextures, virtualGeometry, stream,
// fallback) and name, the file name refusals and the report show.
export async function importLevel(input, output, options = {}) {
  mkdirSync(dirname(output), { recursive: true });
  const pages = options.stream ? new PagesFile(pagesBeside(output)) : null;
  try {
    const result = await convertLevel(input, output, pages ? { ...options, pages } : options);
    return pages?.bytes ? { ...result, pages: { file: pagesBeside(output), bytes: pages.bytes } } : result;
  } catch (error) {
    pages?.abandon();
    throw error;
  }
}

async function convertLevel(input, output, options) {
  const { Logger, NodeIO } = await import('@gltf-transform/core');
  const { ALL_EXTENSIONS } = await import('@gltf-transform/extensions');
  const { cloneDocument, prune } = await import('@gltf-transform/functions');
  const { MeshoptDecoder } = await import('meshoptimizer');
  const { importModel } = await import('./model.mjs');
  await MeshoptDecoder.ready;
  const { name: shownName, ...modelOptions } = options;
  const shown = shownName ?? basename(input);
  const io = new NodeIO().setLogger(new Logger(Logger.Verbosity.ERROR)).registerExtensions(ALL_EXTENSIONS)
    .registerDependencies({ 'meshopt.decoder': MeshoptDecoder });
  let json;
  try {
    ({ json } = await io.readAsJSON(input));
  } catch (error) {
    if (error.code === 'ENOENT') throw error;
    throw new LevelError('damaged', `${shown} is damaged or is not a GLB. ${String(error.message).split('\n')[0]}`, 'Export it again as glTF Binary (.glb).');
  }
  checkLevelJson(json, shown);
  if (json.extensionsUsed?.includes('KHR_draco_mesh_compression')) {
    const draco = (await import('draco3dgltf')).default;
    io.registerDependencies({ 'draco3d.decoder': await draco.createDecoderModule() });
  }
  const doc = await io.read(input);
  doc.setLogger(new Logger(Logger.Verbosity.ERROR)); // Pruning each model's copy is not news.
  const root = doc.getRoot(), scene = root.getDefaultScene() ?? root.listScenes()[0];
  const notes = [];
  if (root.listScenes().length > 1) notes.push(`Only the scene "${scene?.getName() || 'Scene'}" is imported. The file has ${root.listScenes().length} scenes.`);
  // What the file asks for that no model shows. A level keeps lights and cameras.
  const leftOut = foresee(json).leftOut.filter((f) => !['lights', 'cameras', 'KHR_animation_pointer'].includes(f));
  const accessors = root.listAccessors();
  const film = cameraShots(json, (accessor, i) => accessors[accessor].getElement(i, []));

  // Nodes in the order of the scene, each parent before its children.
  const order = [], index = new Map();
  const visit = (node, parent) => {
    if (index.has(node)) return;
    index.set(node, order.length);
    order.push({ node, parent });
    for (const child of node.listChildren()) visit(child, index.get(node));
  };
  for (const child of scene?.listChildren() ?? []) visit(child, -1);
  const jsonIndex = new Map(root.listNodes().map((node, i) => [node, i]));

  // One model for each mesh that a node uses, in the order the nodes first use them.
  const meshes = root.listMeshes(), usedMeshes = [];
  for (const { node } of order) if (node.getMesh() && !usedMeshes.includes(node.getMesh())) usedMeshes.push(node.getMesh());
  const names = new Set();
  const unique = (base) => {
    let name = base;
    for (let i = 2; names.has(name); ++i) name = `${base} ${i}`;
    names.add(name);
    return name;
  };
  const animated = new Map();
  for (const animation of root.listAnimations())
    for (const channel of animation.listChannels()) {
      const target = channel.getTargetNode();
      if (target && index.has(target) && !animated.has(target)) animated.set(target, animation.getName() || 'an animation');
    }

  const work = mkdtempSync(join(tmpdir(), 'rs-level-'));
  const models = [];
  // Every different texture once, whatever number of meshes use it. The packs keep one texel for each.
  const textures = [], known = new Map(), textureCache = new Map();
  const lobed = new Set(); // Those that a lobe shows. They do not stream (engine/assets/pack.mjs).
  const share = (texture) => {
    const hash = createHash('sha256').update([texture.width, texture.height, texture.format].join());
    for (const mip of texture.mips) hash.update(mip);
    const key = hash.digest('hex');
    if (!known.has(key)) known.set(key, textures.push(texture) - 1);
    return known.get(key);
  };
  try {
    for (const mesh of usedMeshes) {
      const k = meshes.indexOf(mesh);
      const name = unique(mesh.getName() || `Mesh${k}`);
      const users = order.filter(({ node }) => node.getMesh() === mesh).map(({ node }) => node.getName() || 'a node');
      // A document with only this mesh, standing at the origin, for the model import.
      const copy = cloneDocument(doc), copyRoot = copy.getRoot();
      const kept = copyRoot.listMeshes()[k];
      for (const node of copyRoot.listNodes()) node.dispose();
      for (const animation of copyRoot.listAnimations()) animation.dispose();
      for (const skin of copyRoot.listSkins()) skin.dispose();
      for (const camera of copyRoot.listCameras()) camera.dispose();
      // The copy is written uncompressed for the model import, which compresses again.
      for (const used of copyRoot.listExtensionsUsed())
        if (['KHR_lights_punctual', 'KHR_draco_mesh_compression', 'EXT_meshopt_compression'].includes(used.extensionName)) used.dispose();
      for (const extra of copyRoot.listScenes().slice(1)) extra.dispose();
      const holder = copyRoot.listScenes()[0] ?? copy.createScene();
      copyRoot.setDefaultScene(holder);
      holder.addChild(copy.createNode(name).setMesh(kept));
      await copy.transform(prune({ keepLeaves: false, keepAttributes: true, keepIndices: true, keepSolidTextures: true, keepExtras: true }));
      const file = join(work, `${models.length}.glb`), pack = join(work, `${models.length}.pack`);
      writeFileSync(file, await io.writeBinary(copy));
      let result;
      const used = [];
      const storeTexture = (texture, lobe) => {
        used.push(share(texture));
        if (lobe) lobed.add(used.at(-1));
        return { ...texture, width: 1, height: 1, format: FORMAT.rgba8, mips: [new Uint8Array(4)] };
      };
      try {
        result = await importModel(file, pack, { ...modelOptions, textureCache, storeTexture });
      } catch (error) {
        const reason = String(error.message || error).split('\n')[0];
        throw new LevelError('mesh', `${shown}: the mesh "${name}" of ${users.slice(0, 3).join(', ')}${users.length > 3 ? ' and others' : ''} cannot be imported. ${reason}`, ...(error.steps ?? [advise(reason)]));
      }
      models.push({ name, mesh, pack: readFileSync(pack), textures: used, result, placements: 0, mirrored: 0, users });
      for (const feature of result.leftOut ?? []) if (!leftOut.includes(feature)) leftOut.push(feature);
    }
  } finally {
    rmSync(work, { recursive: true, force: true });
  }

  // Lights and cameras as the file defines them. Nodes refer to them by number.
  const lightJson = json.extensions?.KHR_lights_punctual?.lights ?? [];
  const lights = lightJson.map((light, i) => ({
    name: light.name || `Light${i}`,
    type: light.type,
    colour: light.color ?? [1, 1, 1],
    intensity: light.intensity ?? 1,
    range: light.range ?? 0,
    inner: light.type === 'spot' ? light.spot?.innerConeAngle ?? 0 : 0,
    outer: light.type === 'spot' ? light.spot?.outerConeAngle ?? Math.PI / 4 : 0,
  }));
  const cameras = (json.cameras ?? []).map((camera, i) => camera.type === 'perspective'
    ? { name: camera.name || `Camera${i}`, type: 'perspective', yfov: camera.perspective.yfov, aspect: camera.perspective.aspectRatio ?? 0, znear: camera.perspective.znear, zfar: camera.perspective.zfar ?? 0, xmag: 0, ymag: 0 }
    : { name: camera.name || `Camera${i}`, type: 'orthographic', yfov: 0, aspect: 0, znear: camera.orthographic.znear, zfar: camera.orthographic.zfar, xmag: camera.orthographic.xmag, ymag: camera.orthographic.ymag });

  const skipped = [], stillNodes = [], nodes = [];
  const suns = [];
  let localLights = 0;
  for (const { node, parent } of order) {
    const i = jsonIndex.get(node), raw = json.nodes[i];
    const name = node.getName() || `Node${i}`;
    const world = node.getWorldMatrix(), local = node.getMatrix();
    if (![...world, ...local].every(finite) || Math.abs(determinant(world)) < 1e-30)
      throw new LevelError('damaged', `${shown}: "${name}" has a transform that is not finite or squashes it flat.`, 'In Blender select it, check its scale is not 0 and apply its transforms.');
    const model = node.getMesh() ? models.findIndex((m) => m.mesh === node.getMesh()) : -1;
    if (model >= 0) {
      ++models[model].placements;
      if (determinant(world) < 0) {
        ++models[model].mirrored;
      }
    }
    const light = raw.extensions?.KHR_lights_punctual?.light ?? -1;
    if (light >= 0) {
      if (lights[light].type === 'directional') suns.push(name);
      else ++localLights;
    }
    const { kept, skipped: left } = readProperties(raw.extras);
    for (const s of left) skipped.push(`"${name}": the custom property "${s.key}" is not kept, because ${s.why}.`);
    if (animated.has(node) && !film.serves.has(i)) stillNodes.push(`"${name}" (${animated.get(node)})`);
    nodes.push({ name, parent, local: [...local], world: [...world], model, light, camera: raw.camera ?? -1, properties: kept });
  }
  if (localLights > LEVEL_LIMITS.localLights)
    throw new LevelError('limit', `${shown} has ${localLights} point and spot lights. The renderer takes ${LEVEL_LIMITS.localLights} at a time.`, 'Delete lights, or split the level into parts your game loads in turn.');
  if (suns.length > 1) notes.push(`It has ${suns.length} suns: ${suns.join(', ')}. The renderer draws one sun, so ${suns[0]} lights the level and the others are not shown.`);
  if (stillNodes.length) notes.push(`Animated objects stand where they are in the file: ${stillNodes.join(', ')}. Export moving things as models and animate them from your game.`);

  // A camera outside the imported scene has no place in the level.
  const placeOf = new Map(order.map(({ node }, i) => [jsonIndex.get(node), i]));
  const shots = film.shots.filter((shot) => placeOf.has(shot.node)).map((shot) => ({ ...shot, node: placeOf.get(shot.node) }));
  notes.push(...film.notes);

  const level = { name: scene?.getName() || basename(input).replace(/\.glb$/i, ''), models: models.map(({ name, pack, textures: used }) => ({ name, pack, textures: used })), textures: [...textures], lights, cameras, nodes, extensions: shotSection(shots) };
  const streamed = [];
  if (options.pages)
    for (const [image, whole] of textures.entries()) {
      const cut = lobed.has(image) ? null : streamImage(whole, options.pages);
      if (!cut) continue;
      level.textures[image] = cut.tail;
      streamed.push({ image, ...cut.record });
    }
  const mips = mipSection(streamed);
  if (mips) level.extensions.push({ tag: mips.tag, version: mips.version, flags: mips.flags, payload: mips.bytes });
  const bytes = writeLevel(level);
  options.pages?.finish();
  writeFileSync(output + '.part', bytes);
  renameSync(output + '.part', output);
  return {
    bytes: bytes.length,
    textures: textures.map((t) => ({ name: t.name, width: t.width, height: t.height, format: t.format, bytes: t.mips.reduce((sum, mip) => sum + mip.byteLength, 0) })),
    models: models.map((m) => ({ name: m.name, placements: m.placements, mirrored: m.mirrored, draws: m.result.draws, dropped: m.result.dropped ?? [], frozen: m.result.frozen })),
    lights: nodes.filter((n) => n.light >= 0).map((n) => ({ node: n.name, ...lights[n.light] })),
    cameras: nodes.filter((n) => n.camera >= 0).map((n) => ({ node: n.name, ...cameras[n.camera] })),
    shots: shots.map(({ name, seconds, focus, keys }) => ({ name, seconds: seconds || keys.at(-1).at, stop: keys[0].stop, focus,
      yfov: [keys[0], keys.at(-1)].map((key) => 2 * Math.atan(12 / key.focal)) })),
    properties: nodes.filter((n) => n.properties.length).map((n) => ({ node: n.name, properties: n.properties })),
    nodes: nodes.length, sun: suns[0] ?? null, leftOut, notes, skipped,
  };
}

const round = (x, digits = 3) => Number(x.toPrecision(digits));
const degrees = (radians) => `${round((radians * 180) / Math.PI)}°`;
const valueText = (p) => (p.type === 'text' ? JSON.stringify(p.value) : p.type === 'numbers' ? `[${p.value.map((x) => round(x, 4)).join(', ')}]` : String(p.type === 'number' ? round(p.value, 6) : p.value));

// What every tool prints after a level import. name is the path shown to the developer.
export function levelReport(name, result) {
  const placements = result.models.reduce((sum, m) => sum + m.placements, 0);
  const lines = [`${name} imported as a level: ${result.models.length} ${result.models.length === 1 ? 'model' : 'models'}, ${placements} placements, ${result.lights.length} lights, ${result.cameras.length} cameras`];
  for (const m of result.models) {
    lines.push(`${name}: ${m.name}: ${m.placements} ${m.placements === 1 ? 'placement' : 'placements'}${m.mirrored ? ` (${m.mirrored} mirrored)` : ''}, ${m.draws} ${m.draws === 1 ? 'draw' : 'draws'} each`);
    for (const note of m.dropped) lines.push(`${name}: ${m.name}: ${note === 'shapes' ? 'Its shape keys were skipped. A level does not move them.' : NOTES[note] ?? note}`);
  }
  if (result.textures?.length) {
    const size = result.textures.reduce((sum, t) => sum + t.bytes, 0) / 2 ** 20;
    lines.push(`${name}: ${result.textures.length} ${result.textures.length === 1 ? 'texture' : 'textures'}, ${size < 10 ? size.toFixed(1) : Math.round(size)} MiB`);
  }
  if (result.pages) lines.push(`${name}: ${pagesLine(result.pages)}`);
  for (const l of result.lights) {
    const unit = l.type === 'directional' ? 'lux' : 'cd';
    const shape = l.type === 'spot' ? `, cone ${degrees(l.inner)} to ${degrees(l.outer)}` : '';
    const reach = l.type === 'directional' ? '' : l.range ? `, range ${round(l.range)} m` : ', no range';
    lines.push(`${name}: light "${l.node}": ${l.type === 'directional' ? 'sun' : l.type} ${round(l.intensity, 4)} ${unit}${shape}${reach}`);
  }
  for (const c of result.cameras)
    lines.push(`${name}: camera "${c.node}": ${c.type === 'perspective' ? `${degrees(c.yfov)} high` : `orthographic ${round(c.xmag * 2)} by ${round(c.ymag * 2)} m`}, ${round(c.znear)} to ${c.zfar ? `${round(c.zfar)} m` : 'no far plane'}`);
  for (const s of result.shots) {
    const [from, to] = s.yfov.map(degrees), sharp = typeof s.focus === 'string' ? ` on "${s.focus}"` : s.focus ? ` at ${round(s.focus)} m` : '';
    lines.push(`${name}: shot "${s.name}": ${s.seconds.toFixed(1)} s, ${from === to ? from : `${from} to ${to}`} high${s.stop ? `, f/${round(s.stop)}` : ''}${sharp && `, sharp${sharp}`}`);
  }
  for (const p of result.properties) lines.push(`${name}: "${p.node}": ${p.properties.map((x) => `${x.key} = ${valueText(x)}`).join(', ')}`);
  if (result.leftOut.length) lines.push(`${name}: It also asks for ${result.leftOut.join(', ')}. ${result.leftOut.length === 1 ? 'That is' : 'Those are'} not shown.`);
  for (const note of result.notes) lines.push(`${name}: ${note}`);
  for (const line of result.skipped) lines.push(`${name}: ${line}`);
  return lines;
}

// The files and the settings of a command line, for this tool and the starter's.
export function levelArguments(args) {
  const files = [];
  let textures = 'fast', virtualGeometry = 'auto', stream = false;
  for (let i = 0; i < args.length; ++i) {
    if (args[i] === '--textures') textures = args[++i];
    else if (args[i].startsWith('--textures=')) textures = args[i].slice('--textures='.length);
    else if (args[i] === '--virtual-geometry') virtualGeometry = true;
    else if (args[i] === '--no-virtual-geometry') virtualGeometry = false;
    else if (args[i] === '--stream') stream = true;
    else files.push(args[i]);
  }
  return { files, textures, virtualGeometry, stream };
}

export function levelFailure(name, error) {
  if (error instanceof ImportError) return [`${name} was not imported. ${error.message}`, ...error.steps];
  const reason = String(error.message || error).split('\n')[0];
  return [`${name} could not be imported. ${reason}`, advise(reason)];
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const { files: [input, output, ...extra], ...settings } = levelArguments(process.argv.slice(2));
  if (!input || !output || extra.length) {
    console.error('Usage: node engine/animation/level.mjs level.glb out/level.level [--textures fast|compressed] [--virtual-geometry|--no-virtual-geometry] [--stream]');
    process.exit(2);
  }
  try {
    const result = await importLevel(input, output, settings);
    for (const line of levelReport(input, result)) console.log(line);
    console.log(`Wrote ${output}`);
  } catch (error) {
    console.error('\n' + levelFailure(input, error).join('\n') + '\n');
    process.exitCode = 1;
  }
}

