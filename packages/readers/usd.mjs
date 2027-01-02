// SPDX-License-Identifier: MIT
// USD scenes as { json, bin }, the shape that scene.cpp gives for FBX. Layers, references, payloads,
// inherits and variants are composed first, strongest opinion first. Then prims become glTF nodes.
import { entry, readLayer, unpack } from './usd-layers.mjs';

const INFLUENCES = 8, IDENTITY = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
const join = (folder, file) => {
  const out = [];
  for (const part of (/^(?:\/|[a-z]:)/i.test(file) ? file : `${folder}/${file}`).replaceAll('\\', '/').split('/'))
    if (part === '..' && out.length && out.at(-1) !== '..') out.pop();
    else if (part && part !== '.') out.push(part);
  return out.join('/');
};
const folderOf = (path) => path.slice(0, Math.max(0, path.lastIndexOf('/')));

// Matrices are sixteen numbers as in glTF, column after column.
const times = (a, b) => Array.from({ length: 16 }, (_, i) => a[i % 4] * b[i - (i % 4)] + a[(i % 4) + 4] * b[i - (i % 4) + 1] + a[(i % 4) + 8] * b[i - (i % 4) + 2] + a[(i % 4) + 12] * b[i - (i % 4) + 3]);
const determinant = (m) => m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);
function inverse(m) {
  const d = determinant(m) || 1, [a, b, c, , e, f, g, , h, i, j] = m, [x, y, z] = m.slice(12);
  const r = [f * j - g * i, c * i - b * j, b * g - c * f, 0, g * h - e * j, a * j - c * h, c * e - a * g, 0, e * i - f * h, b * h - a * i, a * f - b * e, 0].map((v) => v / d);
  return [...r, -(r[0] * x + r[4] * y + r[8] * z), -(r[1] * x + r[5] * y + r[9] * z), -(r[2] * x + r[6] * y + r[10] * z), 1];
}
const turn = ([x, y, z, w]) => [1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0, 2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0, 2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0, 0, 0, 0, 1];
const about = (axis, degrees) => [0, 1, 2].map((k) => (k === axis ? Math.sin((degrees * Math.PI) / 360) : 0)).concat(Math.cos((degrees * Math.PI) / 360));
const put = (translation, rotation, scale) => turn(rotation).map((v, i) => (i < 12 ? v * [scale[0], scale[1], scale[2]][i >> 2] : (translation[i - 12] ?? 1)));
function split(m) {
  const scale = [0, 4, 8].map((c) => Math.hypot(m[c], m[c + 1], m[c + 2]) || 1e-9);
  if (determinant(m) < 0) scale[0] *= -1;
  const [a, b, c, d, e, f, g, h, i] = [0, 1, 2, 4, 5, 6, 8, 9, 10].map((at, k) => m[at] / scale[Math.floor(k / 3)]), trace = a + e + i;
  const s = 2 * Math.sqrt(Math.max(0, 1 + (trace > 0 ? trace : a > e && a > i ? a - e - i : e > i ? e - a - i : i - a - e)));
  const q = trace > 0 ? [(f - h) / s, (g - c) / s, (b - d) / s, s / 4] : a > e && a > i ? [s / 4, (d + b) / s, (g + c) / s, (f - h) / s] : e > i ? [(d + b) / s, s / 4, (h + f) / s, (g - c) / s] : [(g + c) / s, (h + f) / s, s / 4, (b - d) / s];
  const size = Math.hypot(...q) || 1;
  return { translation: m.slice(12, 15), rotation: q.map((v) => v / size), scale };
}

// Every file is read once, with the files it names, before anything is composed.
class Files {
  constructor(read, notes) {
    Object.assign(this, { read, notes, layers: new Map(), packed: new Map() });
  }
  async open(path, bytes, folder = folderOf(path)) {
    let name = path;
    if (bytes[0] === 0x50 && bytes[1] === 0x4b) {
      const inside = unpack(bytes);
      name = inside.keys().next().value ?? '';
      if (!/\.usd[ac]?$/i.test(name)) throw Error('Its archive does not start with a scene');
      bytes = inside.get(name);
      folder = path + '/' + folderOf(name);
      for (const [file, data] of inside) this.packed.set(join(path, file), data);
    }
    const layer = { root: parsed(bytes, path), folder, stack: [] };
    this.layers.set(path, layer);
    const wanted = [], look = (node) => {
      for (const { asset } of [...(node.fields.references ?? []), ...(node.fields.payload ?? [])]) if (asset) wanted.push(asset);
      for (const child of node.children.values()) look(child);
      for (const set of node.variants.values()) for (const choice of set.values()) look(choice);
    };
    look(layer.root);
    const under = layer.root.fields.subLayers ?? [];
    for (const asset of [...under, ...wanted]) await this.fetch(join(folder, asset));
    layer.stack = [layer, ...under.flatMap((asset) => this.layers.get(join(folder, asset))?.stack ?? [])];
    return layer;
  }
  async fetch(path) {
    if (this.layers.has(path)) return;
    this.layers.set(path, null); // Layers can reference each other.
    const bytes = this.packed.get(path) ?? (await this.read(path));
    if (bytes) await this.open(path, bytes);
    else this.notes.add(`The file ${path.split('/').at(-1)} is missing. Put it where the scene names it.`);
  }
}

function parsed(bytes, path) {
  try {
    return readLayer(bytes);
  } catch (error) {
    throw Error(`${path.split('/').at(-1)}: ${error instanceof RangeError ? 'It is cut off or damaged' : error.message.replace(/^(?:THREE\.)?USDCParser: /, '').replace(/\.$/, '')}`);
  }
}

const find = (root, path) => path.split('/').filter(Boolean).reduce((node, name) => node?.children.get(name), root);

/** One prim with every opinion about it, the strongest first. */
class Prim {
  constructor(files, path, opinions, parent) {
    Object.assign(this, { files, path, parent, name: path.slice(path.lastIndexOf('/') + 1), opinions: [], values: new Map() });
    for (const opinion of opinions) this.gather(opinion, {}, 0);
  }
  gather({ layer, node, map }, chosen, depth) {
    if (depth > 40) return;
    const { files, path } = this, { fields } = node;
    this.opinions.push({ layer, node, map });
    const follow = (stack, target, outer) => {
      const inside = (p) => (p === target || p.startsWith(target + '/') || p.startsWith(target + '.') ? path + p.slice(target.length) : outer(p));
      for (const other of stack) {
        const found = find(other.root, target);
        if (found && !this.opinions.some((opinion) => opinion.node === found)) this.gather({ layer: other, node: found, map: inside }, chosen, depth + 1);
      }
    };
    chosen = { ...fields.variantSelection, ...chosen };
    for (const target of fields.inheritPaths ?? []) follow(layer.stack, target, map);
    for (const [set, choices] of node.variants) {
      const pick = choices.get(chosen[set]);
      const names = [...choices.keys()].filter(Boolean);
      if (names.length > 1) files.notes.add(`It has the ${set} variants ${names.join(', ')}. ${pick ? chosen[set] : 'None'} is used.`);
      if (pick) this.gather({ layer, node: pick, map }, chosen, depth + 1);
    }
    for (const { asset, path: target } of [...(fields.references ?? []), ...(fields.payload ?? [])]) {
      const other = asset ? files.layers.get(join(layer.folder, asset)) : layer;
      const start = target || (other?.root.fields.defaultPrim && '/' + other.root.fields.defaultPrim.replace(/^\//, ''));
      if (start) follow(other.stack, start, asset ? (p) => p : map);
    }
    for (const target of fields.specializes ?? []) follow(layer.stack, target, map);
  }
  field(name) {
    for (const { node } of this.opinions) if (node.fields[name] !== undefined && node.fields[name] !== null) return node.fields[name];
  }
  get type() { return this.field('typeName') ?? ''; }
  get children() {
    if (!this.list) {
      const names = new Set(this.opinions.flatMap(({ node }) => [...node.children.keys()]));
      this.list = [...names].map((name) => new Prim(this.files, `${this.path === '/' ? '' : this.path}/${name}`, this.opinions.filter(({ node }) => node.children.has(name)).map(({ layer, node, map }) => ({ layer, node: node.children.get(name), map })), this))
        .filter((prim) => prim.field('active') !== false && prim.opinions.some(({ node }) => (node.fields.specifier ?? 1) === 0) && !prim.opinions.some(({ node }, i) => i === 0 && node.fields.specifier === 2));
    }
    return this.list;
  }
  names() { return new Set(this.opinions.flatMap(({ node }) => [...node.props.keys()])); }
  /** What is known about a property: { value, samples, targets, links, layer } and its settings. */
  prop(name) {
    return entry(this.values, name, () => {
      const out = {};
      for (const { layer, node, map } of this.opinions) {
        const found = node.props.get(name);
        if (!found) continue;
        if (out.layer === undefined && (found.default !== undefined || found.timeSamples)) Object.assign(out, { layer, value: found.default ?? found.timeSamples?.values[0], samples: found.timeSamples });
        if (found.connectionPaths) out.links ??= found.connectionPaths.map(map);
        if (found.targetPaths) out.targets ??= found.targetPaths.map(map);
        for (const key of ['typeName', 'interpolation', 'elementSize', 'bindMaterialAs']) out[key] ??= found[key];
      }
      return out;
    });
  }
  value(name, fallback) { return this.prop(name).value ?? fallback; }
  /** A relation that also holds for everything below the prim that has it. */
  inherited(name) {
    for (let prim = this; prim; prim = prim.parent) if (prim.prop(name).targets?.length) return prim.prop(name).targets[0];
  }
  /** The nearest material above a prim, unless a stronger binding further up overrides it. */
  material() {
    let path;
    for (let prim = this; prim; prim = prim.parent) {
      const found = ['material:binding:preview', 'material:binding'].map((name) => prim.prop(name)).find(({ targets }) => targets?.length);
      if (found && (!path || found.bindMaterialAs === 'strongerThanDescendants')) path = found.targets[0];
    }
    return path;
  }
  at(path) { return path.split('/').filter(Boolean).reduce((prim, name) => prim?.children.find((child) => child.name === name), this); }
}

// The value of a property at a time code: between two samples, or held outside them.
function valueAt({ value, samples }, time, round = false) {
  if (!samples?.times.length || time === null) return value;
  const { times: at, values } = samples, next = at.findIndex((t) => t >= time);
  if (next < 0) return values.at(-1);
  if (next === 0 || at[next] === time) return values[next];
  const a = values[next - 1], b = values[next], k = (time - at[next - 1]) / (at[next] - at[next - 1]);
  if (typeof a === 'number') return a + (b - a) * k;
  if (!a || !b || a.length !== b.length) return a;
  const out = Float64Array.from(a, (x, i) => x + (b[i] - x) * k);
  if (round) for (let i = 0; i < out.length; i += 4) out.set(between(a.slice(i, i + 4), b.slice(i, i + 4), k), i);
  return out;
}
function between(a, b, k) {
  let dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
  const sign = dot < 0 ? -1 : 1, angle = Math.acos(Math.min(1, dot * sign));
  const [p, q] = angle < 1e-4 ? [1 - k, k] : [Math.sin((1 - k) * angle) / Math.sin(angle), Math.sin(k * angle) / Math.sin(angle)];
  const out = [0, 1, 2, 3].map((i) => a[i] * p + b[i] * q * sign), size = Math.hypot(...out) || 1;
  return out.map((v) => v / size);
}

const OPS = { X: 0, Y: 1, Z: 2 };
/** Where a prim stands in its parent, as a matrix at a time code. null is the time of the defaults. */
function placeAt(prim, time) {
  let out = IDENTITY;
  for (const op of prim.value('xformOpOrder', [])) {
    const name = op.replace(/^!invert!/, ''), [, kind] = name.split(':'), known = prim.prop(name), v = valueAt(known, time, kind === 'orient');
    if (v === undefined || v === null) continue;
    let m = IDENTITY;
    if (kind === 'translate') m = put(v, [0, 0, 0, 1], [1, 1, 1]);
    else if (kind === 'scale') m = put([0, 0, 0], [0, 0, 0, 1], v);
    else if (kind === 'orient') m = turn(v);
    else if (kind === 'transform') m = Array.from(v);
    else if (/^rotate[XYZ]+$/.test(kind)) [...kind.slice(6)].forEach((axis, i) => { m = times(turn(about(OPS[axis], typeof v === 'number' ? v : v[OPS[axis]])), m); });
    out = times(out, op.startsWith('!') ? inverse(m) : m);
  }
  return out;
}
/** The time codes at which a prim is keyed. A wide turn gets intermediate steps, because glTF interpolates along the shorter arc. */
function keysOf(prim) {
  const out = new Set();
  for (const op of prim.value('xformOpOrder', [])) {
    const name = op.replace(/^!invert!/, ''), { samples } = prim.prop(name);
    if (!samples || samples.times.length < 2) continue;
    samples.times.forEach((time, i) => {
      out.add(time);
      if (!i || !name.startsWith('xformOp:rotate')) return;
      const [a, b] = [samples.values[i - 1], samples.values[i]].map((v) => (typeof v === 'number' ? [v] : [...v])), steps = Math.ceil(Math.max(...a.map((x, k) => Math.abs(x - b[k]))) / 60);
      for (let k = 1; k < Math.min(steps, 360); ++k) out.add(samples.times[i - 1] + ((time - samples.times[i - 1]) * k) / steps);
    });
  }
  return out;
}

// Cut a polygon with corners into triangles. Most are convex and make a fan, as in other USD tools.
function triangles(points, ring) {
  if (ring.length === 3) return [0, 1, 2];
  const p = ring.map((i) => [points[i * 3], points[i * 3 + 1], points[i * 3 + 2]]), n = [0, 0, 0];
  p.forEach((a, i) => {
    const b = p[(i + 1) % p.length];
    for (let k = 0; k < 3; ++k) n[k] += (a[(k + 1) % 3] - b[(k + 1) % 3]) * (a[(k + 2) % 3] + b[(k + 2) % 3]);
  });
  const drop = n.map(Math.abs).indexOf(Math.max(...n.map(Math.abs))), [u, v] = [(drop + 1) % 3, (drop + 2) % 3], way = Math.sign(n[drop]) || 1;
  const side = (a, b, c) => way * ((p[b][u] - p[a][u]) * (p[c][v] - p[a][v]) - (p[b][v] - p[a][v]) * (p[c][u] - p[a][u]));
  const left = ring.map((_, i) => i), out = [], fan = left.slice(1, -1);
  if (fan.every((i) => side(0, i, i + 1) > 0)) return fan.flatMap((i) => [0, i, i + 1]);
  while (left.length > 3) {
    let cut = left.findIndex((b, i) => {
      const a = left.at(i - 1), c = left[(i + 1) % left.length];
      return side(a, b, c) > 0 && !left.some((d) => d !== a && d !== b && d !== c && side(a, b, d) >= 0 && side(b, c, d) >= 0 && side(c, a, d) >= 0);
    });
    if (cut < 0) cut = 1; // A ring that crosses itself.
    out.push(left.at(cut - 1), left[cut], left[(cut + 1) % left.length]);
    left.splice(cut, 1);
  }
  return [...out, ...left];
}

// Cubes, spheres and the like as a mesh. Round ones turn a line around their axis.
function shape(prim, type) {
  const number = (name, fallback) => Number(prim.value(name, fallback)), axis = OPS[prim.value('axis', 'Z')] ?? 2;
  const points = [], normals = [], uvs = [], counts = [], indices = [], ring = 32;
  if (type === 'Cube' || type === 'Plane') {
    const size = number('size', 2) / 2, half = type === 'Cube' ? [size, size, size] : [0, 0, 0].map((_, k) => (k === axis ? 0 : number(k === (axis + 1) % 3 ? 'length' : 'width', 2) / 2));
    for (let face = 0; face < (type === 'Cube' ? 6 : 1); ++face) {
      const k = type === 'Cube' ? face >> 1 : axis, way = face & 1 ? -1 : 1;
      for (const [s, t] of [[-1, -1], [1, -1], [1, 1], [-1, 1]]) {
        const p = [0, 0, 0], n = [0, 0, 0];
        p[k] = way * half[k];
        n[k] = way;
        p[(k + 1) % 3] = s * way * half[(k + 1) % 3];
        p[(k + 2) % 3] = t * half[(k + 2) % 3];
        points.push(...p);
        normals.push(...n);
        uvs.push((s + 1) / 2, (t + 1) / 2);
      }
      counts.push(4);
      indices.push(...[0, 1, 2, 3].map((i) => face * 4 + i));
    }
  } else {
    const r = number('radius', type === 'Capsule' ? 0.5 : 1), h = number('height', type === 'Capsule' ? 1 : 2) / 2, arc = (from, to, up) => Array.from({ length: 9 }, (_, i) => from + ((to - from) * i) / 8).map((a) => [r * Math.cos(a), r * Math.sin(a) + up, Math.cos(a), Math.sin(a)]);
    const slope = Math.hypot(r, 2 * h), quarter = Math.PI / 2; // Each line holds how far out, how high, and which way it faces.
    const lines = type === 'Sphere' ? [[...arc(-quarter, 0, 0), ...arc(0, quarter, 0).slice(1)]] : type === 'Capsule' ? [[...arc(-quarter, 0, -h), ...arc(0, quarter, h)]]
      : type === 'Cone' ? [[[0, -h, 0, -1], [r, -h, 0, -1]], [[r, -h, (2 * h) / slope, r / slope], [0, h, (2 * h) / slope, r / slope]]]
      : [[[0, -h, 0, -1], [r, -h, 0, -1]], [[r, -h, 1, 0], [r, h, 1, 0]], [[r, h, 0, 1], [0, h, 0, 1]]];
    for (const line of lines) line.forEach(([out, up, nOut, nUp], row) => {
      for (let i = 0; i <= ring; ++i) {
        const a = (i / ring) * 2 * Math.PI, p = [0, 0, 0], n = [0, 0, 0];
        [p[(axis + 1) % 3], p[(axis + 2) % 3], p[axis]] = [out * Math.cos(a), out * Math.sin(a), up];
        [n[(axis + 1) % 3], n[(axis + 2) % 3], n[axis]] = [nOut * Math.cos(a), nOut * Math.sin(a), nUp];
        const at = points.length / 3;
        points.push(...p);
        normals.push(...n);
        uvs.push(i / ring, row / (line.length - 1));
        if (!row || i === ring) continue;
        counts.push(4);
        indices.push(at - ring - 1, at - ring, at + 1, at);
      }
    });
  }
  const value = (v) => ({ value: v, interpolation: 'vertex' });
  return { points: Float32Array.from(points), counts, indices, normals: value(normals), uv: value(uvs) };
}

export async function readUsd(bytes, { name = 'scene.usdz', read = async () => null } = {}) {
  const notes = new Set(), files = new Files(read, notes), top = await files.open(name.split(/[\\/]/).at(-1), bytes, '');
  const settings = (key, fallback) => top.stack.map(({ root }) => root.fields[key]).find((v) => v !== undefined && v !== null) ?? fallback;
  const stage = new Prim(files, '/', top.stack.map((layer) => ({ layer, node: layer.root, map: (p) => p })), null);
  const nodes = [], meshes = [], skins = [], clips = [], accessors = [], bufferViews = [], materials = [], pictures = [], parts = [], roots = [];
  let size = 0;

  const store = (data) => {
    const chunk = new Uint8Array(data.buffer, data.byteOffset, data.byteLength), at = size;
    parts.push([at, chunk]);
    size += Math.ceil(chunk.length / 4) * 4;
    return at;
  };
  const KINDS = new Map([[Float32Array, 5126], [Uint32Array, 5125], [Uint16Array, 5123]]), WIDE = { SCALAR: 1, VEC2: 2, VEC3: 3, VEC4: 4, MAT4: 16 };
  const accessor = (data, type, bounds) => {
    const out = { bufferView: bufferViews.push({ buffer: 0, byteOffset: store(data), byteLength: data.byteLength }) - 1, componentType: KINDS.get(data.constructor), count: data.length / WIDE[type], type };
    if (bounds) {
      out.min = Array(WIDE[type]).fill(Infinity);
      out.max = Array(WIDE[type]).fill(-Infinity);
      for (let i = 0; i < data.length; ++i) {
        const k = i % WIDE[type];
        if (data[i] < out.min[k]) out.min[k] = data[i];
        if (data[i] > out.max[k]) out.max[k] = data[i];
      }
    }
    return accessors.push(out) - 1;
  };

  // --- Materials ---
  const picture = (prim, output) => {
    const file = ['inputs:file', 'inputs:filename'].map((key) => prim.prop(key)).find(({ value }) => typeof value === 'string' && value);
    if (!file) return null;
    const path = join(file.layer.folder, file.value), inside = files.packed.get(path), wrap = (axis) => /clamp/.test(prim.value(axis ? 'inputs:wrapT' : 'inputs:wrapS', prim.value(axis ? 'inputs:vaddressmode' : 'inputs:uaddressmode', '')));
    let move, reader = null;
    for (const key of ['inputs:st', 'inputs:texcoord']) for (let from = prim.prop(key).links?.[0], left = 8; from && left; --left) {
      const source = stage.at(from.split('.')[0]);
      if (!source) break;
      if (source.value('info:id') === 'UsdTransform2d') {
        const [sx, sy] = source.value('inputs:scale', [1, 1]), [x, y] = source.value('inputs:translation', [0, 0]), angle = (source.value('inputs:rotation', 0) * Math.PI) / 180, c = Math.cos(angle), s = Math.sin(angle);
        // USD's V goes up, glTF's goes down.
        move = [sx * c, sy * s, x - sy * s, -sx * s, sy * c, 1 - sy * c - y];
        if (move.every((v, i) => Math.abs(v - [1, 0, 0, 0, 1, 0][i]) < 1e-6)) move = undefined;
      }
      reader = source.value('inputs:varname', reader);
      const linked = source.prop('inputs:varname').links?.[0];
      if (linked) reader = lookUp(linked) ?? reader;
      from = source.prop('inputs:in').links?.[0];
    }
    const found = { files: [path], clamp: [wrap(0), wrap(1)], ...(move ? { move } : {}), ...(/^[rgba]$/.test(output) ? { channel: output } : {}) }, key = JSON.stringify(found);
    let index = pictures.findIndex((other) => other.key === key);
    if (index < 0) {
      if (inside) Object.assign(found, { at: files.stored?.get(path) ?? store(inside), size: inside.length });
      (files.stored ??= new Map()).set(path, found.at);
      index = pictures.push({ key, found }) - 1;
    }
    return { index, reader, scale: prim.value('inputs:scale') };
  };
  const lookUp = (path) => {
    const [prim, name] = [stage.at(path.split('.')[0]), path.slice(path.indexOf('.') + 1)], prop = prim?.prop(name);
    return prop?.links?.length ? lookUp(prop.links[0]) : prop?.value;
  };
  // Follow a connection through a network until a picture or a value turns up.
  const trace = (prim, name, left = 24) => {
    const prop = prim.prop(name), link = prop.links?.[0];
    if (!link || !left) return prop.value === undefined ? null : { value: prop.value };
    const source = stage.at(link.split('.')[0]), output = link.slice(link.indexOf('.') + 1);
    if (!source) return null;
    if (source.prop(output).links?.length || (source.type !== 'Shader' && !output.startsWith('outputs:'))) return trace(source, output, left - 1);
    const map = picture(source, output.replace(/^outputs:/, ''));
    if (map) return { map };
    for (const input of ['inputs:in', 'inputs:in1', 'inputs:fg', 'inputs:bg', 'inputs:in2']) {
      const found = source.names().has(input) && trace(source, input, left - 1);
      if (found) return found;
    }
    return null;
  };
  const plain = (name, base, opacity = 1) => ({ name, base, baseMap: null, roughness: 0.5, roughnessMap: null, glossMap: null, metal: 0, metalMap: null, normalMap: null, occlusionMap: null, glow: [0, 0, 0], glowMap: null, glowFactor: 1, opacity, opacityMap: null, whiteIsClear: false, normals: true, coat: 0, coatRoughness: 0, unlit: false, twoSided: false });
  const INPUTS = {
    base: ['diffuseColor', 'base_color', 'baseColor'], roughness: ['roughness', 'specular_roughness', 'base_roughness'], metal: ['metallic', 'base_metalness', 'metalness'], normal: ['normal', 'geometry_normal'], occlusion: ['occlusion', 'ambientOcclusion'],
    glow: ['emissiveColor', 'emission_color', 'emissive'], opacity: ['opacity', 'geometry_opacity', 'alpha'], coat: ['clearcoat', 'coat', 'coat_weight'], coatRoughness: ['clearcoatRoughness', 'coat_roughness'],
  };
  const KNOWN = new Set(Object.values(INPUTS).flat().map((name) => 'inputs:' + name)), made = new Map();
  const material = (path, twoSided) => entry(made, path + twoSided, () => {
    const prim = stage.at(path), names = prim ? [...prim.names()] : [];
    // A material can have one surface for each renderer. Tools switch off the ones they do not keep.
    const live = (link, left = 8) => {
      const found = link && stage.at(link.split('.')[0]);
      return !found || !left ? null : found.type === 'Shader' ? ([...found.names()].some((key) => key.startsWith('inputs:')) ? found : null) : live(found.prop(link.slice(link.indexOf('.') + 1)).links?.[0], left - 1);
    };
    const surfaces = names.filter((name) => /^outputs:(?:.*:)?surface$/.test(name)).sort((a, b) => a.length - b.length).map((name) => live(prim.prop(name).links?.[0]));
    const shader = surfaces.find((found) => found && [...found.names()].some((key) => KNOWN.has(key))) ?? null;
    if (!shader && surfaces.some(Boolean)) notes.add(`${prim.name}: Its shader is not known, so its surface is plain. Export it as UsdPreviewSurface.`);
    const out = plain(prim?.name ?? '', [0.18, 0.18, 0.18]), uses = { index: 0, reader: null };
    out.twoSided = twoSided;
    if (shader) {
      const get = (slot) => {
        const name = INPUTS[slot].find((key) => shader.names().has('inputs:' + key)), found = name && trace(shader, 'inputs:' + name);
        if (found?.map) uses.reader ??= found.map.reader;
        return found || {};
      };
      const base = get('base'), rough = get('roughness'), metal = get('metal'), glow = get('glow'), opacity = get('opacity'), grey = (v, fallback) => (typeof v === 'number' ? v : v?.length ? v[0] : fallback);
      if (base.map) Object.assign(out, { baseMap: base.map.index, tint: base.map.scale ? [...base.map.scale].slice(0, 3) : undefined });
      else if (base.value?.length >= 3) out.base = [...base.value].slice(0, 3);
      Object.assign(out, { roughness: grey(rough.value, 0.5), roughnessMap: rough.map?.index ?? null, metal: grey(metal.value, 0), metalMap: metal.map?.index ?? null, normalMap: get('normal').map?.index ?? null, occlusionMap: get('occlusion').map?.index ?? null });
      const strength = shader.names().has('inputs:emission_luminance') ? Math.min(1, grey(shader.value('inputs:emission_luminance'), 0)) : grey(shader.value('inputs:emission'), 1);
      if (glow.map) Object.assign(out, { glowMap: glow.map.index, glowFactor: grey(glow.map.scale, 1) * strength });
      else if (glow.value?.length >= 3) out.glow = [...glow.value].slice(0, 3).map((v) => v * strength);
      // The clear parts of the colour picture itself need no map of their own.
      if (opacity.map) out.opacityMap = opacity.map.index;
      else out.opacity = Math.max(grey(opacity.value, 1), 0.05); // Clear glass keeps a small opacity.
      out.cutoff = grey(shader.value('inputs:opacityThreshold'), 0);
      Object.assign(out, { coat: grey(get('coat').value, 0), coatRoughness: grey(get('coatRoughness').value, 0.01) });
    }
    uses.index = materials.push(out) - 1;
    return uses;
  });
  const bound = (prim, twoSided) => {
    const path = prim.material();
    if (!path && [...prim.names()].some((key) => key.startsWith('material:binding:collection'))) notes.add('Materials that are bound to a collection are left out.');
    return path && stage.at(path) ? material(path, twoSided) : null;
  };

  // --- Skeletons ---
  const skeletons = new Map(), tracks = new Map(); // A clip name -> Map(node -> Map(what -> { times, values })).
  const start = settings('startTimeCode', null), end = settings('endTimeCode', null), rate = settings('timeCodesPerSecond', settings('framesPerSecond', 24));
  const within = (codes) => {
    const list = [...codes].sort((a, b) => a - b), from = start ?? list[0], to = end !== null && end > from ? end : list.at(-1);
    return { from, codes: [...new Set([from, ...list.filter((code) => code > from && code < to), to])] };
  };
  const animate = (clip, node, what, from, codes, values) => {
    const wide = values.length / codes.length;
    if (what === 'rotation') for (let i = 4; i < values.length; i += 4) if (values[i] * values[i - 4] + values[i + 1] * values[i - 3] + values[i + 2] * values[i - 2] + values[i + 3] * values[i - 1] < 0) for (let k = 0; k < 4; ++k) values[i + k] *= -1;
    const moves = values.some((v, i) => Math.abs(v - values[i % wide]) > 1e-6);
    if (moves) entry(entry(tracks, clip, () => new Map()), node, () => new Map()).set(what, { times: Float32Array.from(codes, (code) => (code - from) / rate), values: Float32Array.from(values) });
    return moves;
  };
  function skeleton(path) {
    return entry(skeletons, path, () => {
      const prim = stage.at(path), joints = prim?.value('joints') ?? [];
      if (!joints.length || prim.node === undefined) return null;
      const bind = prim.value('bindTransforms'), rest = prim.value('restTransforms'), at = new Map(joints.map((joint, i) => [joint, i]));
      const parent = joints.map((joint) => {
        for (let up = folderOf(joint); up; up = folderOf(up)) if (at.has(up)) return at.get(up);
        return -1;
      });
      const world = (i) => (bind?.length >= (i + 1) * 16 ? Array.from(bind.slice(i * 16, i * 16 + 16)) : IDENTITY);
      const local = (i) => (rest?.length >= (i + 1) * 16 ? Array.from(rest.slice(i * 16, i * 16 + 16)) : parent[i] < 0 ? world(i) : times(inverse(world(parent[i])), world(i)));
      const first = nodes.length;
      joints.forEach((joint, i) => nodes.push({ name: joint.split('/').at(-1), ...split(local(i)) }));
      parent.forEach((up, i) => ((nodes[up < 0 ? prim.node : first + up].children ??= []).push(first + i)));
      const source = prim.inherited('skel:animationSource'), animation = source && stage.at(source);
      const out = { prim, at, first, count: joints.length, bind: joints.map((_, i) => world(i)), animation };
      if (animation) pose(out, animation, animation.name, true);
      return out;
    });
  }
  function pose(skeleton, animation, clip, main) {
    const joints = animation.value('joints') ?? [], shapes = ['translations', 'rotations', 'scales'].map((name) => animation.prop(name)), codes = new Set(shapes.flatMap(({ samples }) => samples?.times ?? []));
    const { from, codes: all } = codes.size ? within(codes) : { from: 0, codes: [null] };
    shapes.forEach((prop, k) => {
      const what = ['translation', 'rotation', 'scale'][k], wide = k === 1 ? 4 : 3, values = all.map((code) => valueAt(prop, code, k === 1));
      joints.forEach((joint, j) => {
        const node = skeleton.first + skeleton.at.get(joint);
        if (!(node >= skeleton.first) || !values.every((v) => v?.length >= (j + 1) * wide)) return;
        const keys = values.flatMap((v) => Array.from(v.slice(j * wide, (j + 1) * wide)));
        const moves = all.length > 1 && animate(clip, node, what, from, all, keys);
        if (main && !moves) nodes[node][what] = keys.slice(0, wide);
      });
    });
  }

  // --- Meshes ---
  const VARIOUS = { constant: 1, uniform: 1, varying: 1, vertex: 1, faceVarying: 1 };
  function geometry(prim, bake) {
    const type = prim.type, round = type !== 'Mesh', source = round ? shape(prim, type) : null, points = source?.points ?? prim.value('points'), counts = source?.counts ?? prim.value('faceVertexCounts') ?? [], ring = source?.indices ?? prim.value('faceVertexIndices') ?? [];
    if (!points?.length || !ring.length) return null;
    if (prim.prop('points').samples?.times.length > 1) notes.add('Meshes that change shape from frame to frame stand still.');
    const binding = bound(prim, !!prim.value('doubleSided', false)), subsets = prim.children.filter((child) => child.type === 'GeomSubset' && child.value('elementType', 'face') === 'face' && child.prop('material:binding').targets?.length);
    const primvar = (key) => {
      const prop = prim.prop(key);
      return prop.value?.length ? { ...prop, order: prim.value(key + ':indices') } : null;
    };
    const wanted = [binding?.reader, ...subsets.map((subset) => bound(subset, false)?.reader)].find(Boolean);
    const uvNames = [wanted, 'st', 'UVMap', 'map1', 'st0', 'uv'].filter(Boolean).map((key) => 'primvars:' + key).concat([...prim.names()].filter((key) => /^primvars:/.test(key) && !key.endsWith(':indices') && /^(?:texCoord2|float2)/.test(prim.prop(key).typeName ?? '')));
    const uv = source?.uv ?? uvNames.map(primvar).find(Boolean), colour = primvar('primvars:displayColor'), clear = primvar('primvars:displayOpacity'), smooth = prim.value('subdivisionScheme', 'catmullClark') !== 'none';
    // A smooth surface has normals only when it is not subdivided.
    const authored = source?.normals ?? (smooth ? null : primvar('primvars:normals') ?? (prim.value('normals')?.length ? { interpolation: 'vertex', ...prim.prop('normals') } : null));
    if (!round && smooth) notes.add('Smooth surfaces draw their cage. Subdivide them before the export for a rounder shape.');
    const guess = (prop, wide) => {
      if (!prop) return null;
      const many = (prop.order ?? { length: prop.value.length / wide }).length;
      const kind = VARIOUS[prop.interpolation] ? prop.interpolation : many === ring.length ? 'faceVarying' : many * 3 === points.length ? 'vertex' : many === counts.length ? 'uniform' : 'constant';
      return (face, corner, point) => {
        const i = kind === 'constant' ? 0 : kind === 'uniform' ? face : kind === 'faceVarying' ? corner : point;
        return (prop.order ? prop.order[i] : i) * wide;
      };
    };
    const uvAt = guess(uv, 2), normalAt = guess(authored, 3), colourAt = guess(colour, 3), clearAt = guess(clear, 1), painted = colour && !['constant', undefined].includes(colour.interpolation);
    const left = prim.value('orientation') === 'leftHanded', flip = left !== (bake ? determinant(bake) < 0 : false);
    let averaged = null;
    if (!authored && smooth) {
      averaged = new Float32Array(points.length);
      let at = 0;
      for (const count of counts) {
        for (let k = 1; k + 1 < count; ++k) {
          const [a, b, c] = [ring[at], ring[at + k], ring[at + k + 1]].map((i) => i * 3), n = cross(points, a, b, c);
          for (const i of [a, b, c]) for (let m = 0; m < 3; ++m) averaged[i + m] += left ? -n[m] : n[m];
        }
        at += count;
      }
    }
    // Skin: indices and weights for each point, or one set for all of them.
    const jointsAt = primvar('primvars:skel:jointIndices'), weightsAt = primvar('primvars:skel:jointWeights'), bones = jointsAt && weightsAt ? skeleton(prim.inherited('skel:skeleton') ?? '') : null;
    if (jointsAt && !bones) notes.add(`${prim.name}: Its skeleton was not found, so it stands still.`);
    const own = prim.value('skel:joints'), each = jointsAt?.elementSize ?? (jointsAt?.interpolation === 'constant' ? jointsAt.value.length : (jointsAt?.value.length ?? 0) / (points.length / 3));
    const targets = (prim.prop('skel:blendShapeTargets').targets ?? []).map((path) => stage.at(path)), names = prim.value('skel:blendShapes') ?? [];
    const normalMatrix = bake && inverse(bake);

    const wide = 12 + (bones ? INFLUENCES * 2 : 0) + 1, holes = new Set(prim.value('holeIndices') ?? []), groups = new Map(), faceGroup = new Int32Array(counts.length).fill(-1);
    subsets.forEach((subset, i) => { for (const face of subset.value('indices') ?? []) faceGroup[face] = i; });
    const corner = new Float32Array(wide), bits = new Uint32Array(corner.buffer);
    const add = (group, face, at, point, flat, face3) => {
      corner.fill(0);
      let p = [points[point * 3], points[point * 3 + 1], points[point * 3 + 2]], n = flat ?? (averaged ? averaged.subarray(point * 3, point * 3 + 3) : authored.value.slice(normalAt(face, at, point), normalAt(face, at, point) + 3));
      if (bake) {
        p = [0, 1, 2].map((k) => bake[k] * p[0] + bake[k + 4] * p[1] + bake[k + 8] * p[2] + bake[k + 12]);
        n = [0, 1, 2].map((k) => normalMatrix[k * 4] * n[0] + normalMatrix[k * 4 + 1] * n[1] + normalMatrix[k * 4 + 2] * n[2]);
      }
      // Some tools write normals of no length, and thin faces have none of their own.
      if (!(Math.hypot(...n) > 1e-20)) n = cross(points, ...face3);
      if (!(Math.hypot(...n) > 1e-20)) n = [0, 1, 0];
      const long = Math.hypot(...n);
      corner.set(p);
      corner.set([n[0] / long, n[1] / long, n[2] / long], 3);
      if (uvAt) corner.set([uv.value[uvAt(face, at, point)], 1 - uv.value[uvAt(face, at, point) + 1]], 6);
      if (painted) corner.set([...colour.value.slice(colourAt(face, at, point), colourAt(face, at, point) + 3), clear ? clear.value[clearAt(face, at, point)] : 1], 8);
      if (bones) {
        const from = jointsAt.interpolation === 'constant' ? 0 : point * each, list = [];
        for (let k = 0; k < each; ++k) {
          const weight = weightsAt.value[from + k], joint = own ? bones.at.get(own[jointsAt.value[from + k]]) : jointsAt.value[from + k];
          if (weight > 0 && joint >= 0 && joint < bones.count) list.push([joint, weight]);
        }
        list.sort((a, b) => b[1] - a[1]);
        const best = list.slice(0, INFLUENCES), sum = best.reduce((total, [, weight]) => total + weight, 0) || 1;
        if (list.length > INFLUENCES) notes.add(`${prim.name}: Some of its points follow more than ${INFLUENCES} joints. The strongest are kept.`);
        (best.length ? best : [[0, 1]]).forEach(([joint, weight], k) => {
          corner[12 + k] = joint;
          corner[12 + INFLUENCES + k] = best.length ? weight / sum : 1;
        });
      }
      corner[wide - 1] = targets.length ? point : 0; // Shapes move points, so points must stay apart.
      let hash = 2166136261;
      for (let i = 0; i < wide; ++i) hash = Math.imul(hash ^ bits[i], 16777619);
      if (group.count * 2 >= group.table.length) grow(group, wide);
      let slot = (hash ^ (hash >>> 15)) & (group.table.length - 1);
      for (; group.table[slot]; slot = (slot + 1) & (group.table.length - 1)) {
        const other = (group.table[slot] - 1) * wide;
        let same = true;
        for (let i = 0; i < wide && same; ++i) same = group.bits[other + i] === bits[i];
        if (same) return group.indices.push(group.table[slot] - 1);
      }
      if ((group.count + 1) * wide > group.data.length) {
        const more = new Float32Array(group.data.length * 2);
        more.set(group.data);
        group.data = more;
        group.bits = new Uint32Array(more.buffer);
      }
      group.data.set(corner, group.count * wide);
      group.hashes.push(hash);
      group.table[slot] = ++group.count;
      return group.indices.push(group.count - 1);
    };
    let at = 0;
    for (let face = 0; face < counts.length; at += counts[face++]) {
      const count = counts[face];
      if (count < 3 || holes.has(face)) continue;
      const corners = Array.from({ length: count }, (_, k) => ring[at + k]);
      if (corners.some((point) => !(point >= 0 && point * 3 < points.length))) throw Error(`${prim.name} names a point that is not there`);
      const group = entry(groups, faceGroup[face], () => {
        const data = new Float32Array(wide * 256);
        return { count: 0, data, bits: new Uint32Array(data.buffer), table: new Int32Array(1024), hashes: [], indices: [] };
      });
      const cut = triangles(points, corners);
      for (let k = 0; k < cut.length; k += 3) {
        const three = flip ? [cut[k], cut[k + 2], cut[k + 1]] : [cut[k], cut[k + 1], cut[k + 2]];
        const face3 = three.map((i) => corners[i] * 3), flat = authored || averaged ? null : cross(points, ...face3);
        if (flat && bake && determinant(bake) < 0) for (let m = 0; m < 3; ++m) flat[m] *= -1;
        for (const i of three) add(group, face, at + i, corners[i], flat, face3);
      }
    }
    const primitives = [];
    for (const [which, { count, data, indices }] of groups) {
      const column = (from, wide_, Kind = Float32Array) => {
        const out = new Kind(count * wide_);
        for (let i = 0; i < count; ++i) for (let k = 0; k < wide_; ++k) out[i * wide_ + k] = data[i * wide + from + k];
        return out;
      };
      const attributes = { POSITION: accessor(column(0, 3), 'VEC3', true), NORMAL: accessor(column(3, 3), 'VEC3') };
      if (uvAt) attributes.TEXCOORD_0 = accessor(column(6, 2), 'VEC2');
      const look = which < 0 ? binding : bound(subsets[which], !!prim.value('doubleSided', false));
      if (painted && !look) attributes.COLOR_0 = accessor(column(8, 4), 'VEC4');
      if (bones) for (let set = 0; set < Math.ceil(Math.min(INFLUENCES, Math.max(1, each)) / 4); ++set) {
        attributes['JOINTS_' + set] = accessor(column(12 + set * 4, 4, Uint16Array), 'VEC4');
        attributes['WEIGHTS_' + set] = accessor(column(12 + INFLUENCES + set * 4, 4), 'VEC4');
      }
      const point = targets.length ? column(wide - 1, 1) : null;
      const shapes = targets.map((target) => {
        const offsets = target?.value('offsets') ?? [], turns = target?.value('normalOffsets') ?? [], chosen = target?.value('pointIndices'), where = new Map(chosen ? Array.from(chosen, (p, i) => [p, i]) : []);
        const moved = [offsets, turns].map((list) => {
          const out = new Float32Array(count * 3);
          if (list.length) for (let i = 0; i < count; ++i) {
            const from = chosen ? where.get(point[i]) : point[i];
            if (from !== undefined) for (let k = 0; k < 3; ++k) out[i * 3 + k] = list[from * 3 + k];
          }
          return out;
        });
        return { POSITION: accessor(moved[0], 'VEC3', true), ...(turns.length ? { NORMAL: accessor(moved[1], 'VEC3') } : {}) };
      });
      if (targets.some((target) => target && [...target.names()].some((key) => key.startsWith('inbetweens:')))) notes.add('The steps between blend shapes are left out.');
      const shown = look?.index ?? entry(made, `${prim.path} colour`, () => {
        const fallback = plain(prim.name, painted ? [1, 1, 1] : colour ? [...colour.value.slice(0, 3)] : [0.18, 0.18, 0.18], clear && !painted ? clear.value[0] : 1);
        fallback.twoSided = !!prim.value('doubleSided', false);
        return { index: materials.push(fallback) - 1 };
      }).index;
      primitives.push({ attributes, indices: accessor(Uint32Array.from(indices), 'SCALAR'), material: shown, ...(shapes.length ? { targets: shapes } : {}) });
    }
    if (!primitives.length) return null;
    const mesh = { name: prim.name, primitives };
    if (targets.length) Object.assign(mesh, { weights: targets.map(() => 0), extras: { targetNames: targets.map((target, i) => names[i] ?? target?.name ?? `Shape ${i + 1}`) } });
    return { index: meshes.push(mesh) - 1, bones, names, mesh };
  }

  // --- The scene ---
  const hidden = (prim) => prim.value('visibility') === 'invisible' || ['guide', 'proxy'].includes(prim.value('purpose')), SHAPES = /^(?:Mesh|Cube|Sphere|Cylinder|Cone|Capsule|Plane)$/;
  const scenes = settings('metersPerUnit', 0.01), up = settings('upAxis', 'Y') === 'Z' ? about(0, -90) : null, base = put([0, 0, 0], up ?? [0, 0, 0, 1], [scenes, scenes, scenes]), drawn = [];
  let root = null;
  if (scenes !== 1 || up) roots.push((root = nodes.push({ name: 'Scene', ...split(base) }) - 1));
  const under = (parent, node) => (parent === null ? roots : (nodes[parent].children ??= [])).push(node);
  const visit = (prim, parent, world, moving, prototypes = false) => {
    if (hidden(prim) && !(prototypes && prim.value('visibility') !== 'invisible')) return void (prim.value('visibility') === 'invisible' && notes.add('Hidden meshes are left out.'));
    const type = prim.type;
    if (/^(?:Material|Shader|NodeGraph|GeomSubset|SkelAnimation|BlendShape)$/.test(type)) return;
    if (type === 'Camera' || /Light$/.test(type)) return void notes.add('Its lights and cameras are left out.');
    if (/^(?:Points|BasisCurves|NurbsCurves|NurbsPatch|HermiteCurves|TetMesh|Volume|ParticleField.*)$/.test(type)) return void notes.add('Points, curves and volumes are left out.');
    const keys = keysOf(prim), local = placeAt(prim, keys.size ? within(keys).from : null), free = (prim.value('xformOpOrder') ?? []).includes('!resetXformStack!');
    const all = times(free ? base : world, local), node = nodes.push({ name: prim.name, ...split(local) }) - 1;
    prim.node = node;
    under(free ? root : parent, node);
    if (keys.size) {
      const { from, codes } = within(keys), places = codes.map((code) => split(placeAt(prim, code)));
      for (const what of ['translation', 'rotation', 'scale']) animate('', node, what, from, codes, places.flatMap((place) => place[what]));
      moving = true;
    }
    if (type === 'PointInstancer') return instances(prim, node, all, moving);
    if (SHAPES.test(type)) drawn.push({ prim, node, world: all, moving });
    for (const child of prim.children) visit(child, node, all, moving, prototypes);
  };
  function instances(prim, node, world, moving) {
    const which = prim.value('protoIndices') ?? [], positions = prim.value('positions') ?? [], turns = prim.value('orientations'), scales = prim.value('scales'), gone = new Set([...(prim.value('invisibleIds') ?? [])]), ids = prim.value('ids');
    const prototypes = (prim.prop('prototypes').targets ?? []).map((path) => stage.at(path));
    Array.from(which).forEach((k, i) => {
      if (!prototypes[k] || gone.has(ids?.[i] ?? i)) return;
      const local = put(Array.from(positions.slice(i * 3, i * 3 + 3)), turns ? Array.from(turns.slice(i * 4, i * 4 + 4)) : [0, 0, 0, 1], scales ? Array.from(scales.slice(i * 3, i * 3 + 3)) : [1, 1, 1]), place = nodes.push({ name: `${prim.name} ${i}`, ...split(local) }) - 1;
      under(node, place);
      visit(prototypes[k], place, times(world, local), moving, true);
    });
  }
  for (const prim of stage.children) visit(prim, root, base, false);

  const built = new Map();
  for (const { prim, node, world, moving } of drawn) {
    const skinned = prim.names().has('primvars:skel:jointIndices'), size_ = determinant(world);
    if (!skinned && Math.abs(size_) < 1e-18) continue; // Collapsed to zero size, so it is invisible.
    // glTF tools refuse mirrored nodes. A part that never moves is written where it stands instead.
    const bake = !skinned && size_ < 0 && !moving ? world : null, found = bake ? geometry(prim, bake) : entry(built, prim, () => geometry(prim, null));
    if (!found) continue;
    let owner = node;
    if (bake || found.bones) roots.push((owner = nodes.push({ name: prim.name }) - 1)); // A skin follows its joints, and nothing else.
    nodes[owner].mesh = found.index;
    if (!found.bones) {
      if (found.names.length) weights(skeletonAnimation(prim), prim, found, owner);
      continue;
    }
    const placed = Array.from(prim.value('primvars:skel:geomBindTransform') ?? IDENTITY), key = JSON.stringify([found.bones.first, placed]);
    nodes[owner].skin = entry(built, key, () => skins.push({ joints: Array.from({ length: found.bones.count }, (_, i) => found.bones.first + i), inverseBindMatrices: accessor(Float32Array.from(found.bones.bind.flatMap((bind) => times(inverse(bind), placed))), 'MAT4') }) - 1);
    if (found.names.length) weights(found.bones.animation, prim, found, owner);
  }
  function skeletonAnimation(prim) {
    const own = prim.inherited('skel:animationSource'), bones = prim.inherited('skel:skeleton');
    return (own && stage.at(own)) || (bones && stage.at(bones)?.inherited('skel:animationSource') && stage.at(stage.at(bones).inherited('skel:animationSource')));
  }
  function weights(animation, prim, { names, mesh }, node) {
    const order = animation?.value('blendShapes') ?? [], prop = animation?.prop('blendShapeWeights');
    if (!order.length || !prop?.value) return;
    const { from, codes } = prop.samples?.times.length > 1 ? within(new Set(prop.samples.times)) : { from: 0, codes: [null] }, at = Array.from(names, (name) => order.indexOf(name));
    const values = codes.flatMap((code) => {
      const now = valueAt(prop, code);
      return mesh.weights.map((_, i) => now[at[i]] ?? 0);
    });
    mesh.weights = values.slice(0, mesh.weights.length);
    if (codes.length > 1 && values.some((v, i) => v !== values[i % mesh.weights.length])) entry(entry(tracks, animation.name, () => new Map()), node, () => new Map()).set('weights', { times: Float32Array.from(codes, (code) => (code - from) / rate), values: Float32Array.from(values) });
  }

  // Everything on the stage plays at once, so moving parts and the skeleton make one clip.
  const moving = tracks.get('');
  if (moving) {
    tracks.delete('');
    const [first] = tracks.keys(), into = entry(tracks, first ?? settings('defaultPrim', 'Animation'), () => new Map());
    for (const [node, found] of moving) into.set(node, found);
  }
  for (const [name, targets] of tracks) {
    const samplers = [], channels = [], clocks = new Map();
    for (const [node, found] of targets) for (const [path, { times: at, values }] of found) {
      const input = entry(clocks, at.join(), () => accessor(at, 'SCALAR', true));
      channels.push({ sampler: samplers.push({ input, output: accessor(values, path === 'weights' ? 'SCALAR' : path === 'rotation' ? 'VEC4' : 'VEC3') }) - 1, target: { node, path } });
    }
    clips.push({ name, samplers, channels });
  }
  if (!meshes.length) throw Error('It holds no mesh with triangles');

  const bin = new Uint8Array(size);
  for (const [at, chunk] of parts) bin.set(chunk, at);
  return { bin, json: { asset: { version: '2.0', generator: 'RaySynapse' }, scene: 0, scenes: [{ nodes: roots }], nodes, meshes, skins, animations: clips, accessors, bufferViews, extras: { materials, pictures: pictures.map(({ found }) => found), notes: [...notes] } } };
}

function cross(points, a, b, c) {
  const [ux, uy, uz, vx, vy, vz] = [points[b] - points[a], points[b + 1] - points[a + 1], points[b + 2] - points[a + 2], points[c] - points[a], points[c + 1] - points[a + 1], points[c + 2] - points[a + 2]];
  return [uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx];
}
function grow(group) {
  const table = new Int32Array(group.table.length * 4), mask = table.length - 1;
  group.hashes.forEach((hash, i) => {
    let slot = (hash ^ (hash >>> 15)) & mask;
    while (table[slot]) slot = (slot + 1) & mask;
    table[slot] = i + 1;
  });
  group.table = table;
}
