// SPDX-License-Identifier: MIT
// One USD file as a tree. Both encodings give the same shape:
//   { fields, props: Map(name -> fields), children: Map(name -> tree), variants: Map(set -> Map(choice -> tree)) }
// Arrays of vectors are flat. Quaternions are x, y, z, w and matrices are as glTF stores them.
import { USDCParser } from './three/USDCParser.js';

export const tree = () => ({ fields: {}, props: new Map(), children: new Map(), variants: new Map() });
export const entry = (map, key, make) => map.get(key) ?? map.set(key, make()).get(key);

// The parser of three.js, with the values that a scene of several files needs.
class Crate extends USDCParser {
  _readScalarValue(type) {
    const { reader } = this, text = () => this.tokens[this.strings[reader.readUint32()]] ?? '';
    const items = (read) => {
      const flags = reader.readUint8(), list = () => Array.from({ length: reader.readUint64() }, read);
      const [plain, added, first, last] = [2, 4, 32, 64].map((bit) => (flags & bit ? list() : []));
      const out = [...first, ...plain, ...added, ...last];
      return out.length || flags & 1 ? out : null; // Only an explicitly empty list overrides weaker ones.
    };
    const arc = (version) => () => {
      const asset = text(), path = this.paths[reader.readUint32()] ?? '';
      if (version >= 8) reader.position += 16; // Skips the layer offset in time, which is not read.
      return { asset, path };
    };
    const payload = arc(this.version.major * 100 + this.version.minor);
    if (type === 32) return items(() => this.tokens[reader.readUint32()] ?? '');
    if (type === 33) return items(text);
    if (type === 34) return items(() => this.paths[reader.readUint32()] ?? '');
    if (type === 35) return items(() => {
      const reference = arc(8)();
      if (reader.readUint64()) throw Error('A reference with custom data cannot be read');
      return reference;
    });
    if (type === 47) return [payload()];
    if (type === 55) return items(payload);
    if ((type >= 36 && type <= 39) || type === 13 || type === 14 || type > 48) return null; // Not needed for scenes, and the parser would warn.
    return super._readScalarValue(type);
  }
  _readInlinedValue(rep) {
    const value = super._readInlinedValue(rep);
    return rep.typeEnum === 7 ? this._halfToFloat(value) : value; // Half numbers arrive as their bits.
  }
  _readArrayValue(rep) {
    const type = rep.typeEnum, start = this.reader.position, plain = rep.isCompressed ? null : {
      1: [1, 'readUint8', Uint8Array], 10: [1, 'readUint32', Uint32Array], 12: [1, 'readUint32', Uint32Array], // bool, string and asset
      16: [4, 'readFloat64', Float64Array], 19: [2, 'readFloat64', Float64Array], 21: [2, 'half', Float32Array], 22: [2, 'readInt32', Int32Array],
      23: [3, 'readFloat64', Float64Array], 26: [3, 'readInt32', Int32Array], 27: [4, 'readFloat64', Float64Array], 29: [4, 'half', Float32Array],
    }[type];
    if (!plain) return super._readArrayValue(rep);
    this.reader.position = start;
    const count = this.version.major === 0 && this.version.minor < 7 ? this.reader.readUint32() : this.reader.readUint64(), [size, read, Kind] = plain;
    if (count * size > this.buffer.byteLength) throw Error('An array is longer than the file');
    const out = Kind.from({ length: count * size }, () => (read === 'half' ? this._readHalf() : this.reader[read]()));
    return type === 10 ? Array.from(out, (i) => this.tokens[this.strings[i]] ?? '') : type === 12 ? Array.from(out, (i) => this.tokens[i] ?? '') : out;
  }
}

/** Find or make the place of a path such as /A/B{look=red}C.points. */
function place(root, path) {
  let at = root;
  for (const [, name, set, choice, prop] of path.matchAll(/\/?([^/{}.[\]]+)|\{([^=}]*)=([^}]*)\}|\.(.+)$/g)) {
    if (prop !== undefined) return prop.includes('[') ? null : entry(at.props, prop, () => ({}));
    at = name !== undefined ? entry(at.children, name, tree) : entry(entry(at.variants, set, () => new Map()), choice, tree);
  }
  return at.fields;
}

function readCrate(bytes) {
  // Not bytes.slice(), which gives no copy for a Buffer of Node.
  const root = tree(), { specsByPath } = new Crate().parseData(new Uint8Array(bytes).buffer);
  for (const [path, { fields }] of Object.entries(specsByPath)) {
    const into = place(root, path === '/' ? '' : path);
    if (into) Object.assign(into, fields);
  }
  return root;
}

const NUMBER = /[-+]?(?:inf|nan|(?:\d+\.?\d*|\.\d+)(?:e[-+]?\d+)?)/gi;
const number = (text) => (/inf/i.test(text) ? (text[0] === '-' ? -Infinity : Infinity) : Number(text));

// The text form. The grammar is small: words, strings, assets, paths, tuples, lists and dictionaries.
class Text {
  constructor(text) {
    this.text = text;
    this.at = 0;
  }
  fail() {
    throw Error(`Line ${this.text.slice(0, this.at).split('\n').length} cannot be read`);
  }
  space() {
    const gap = /(?:[\s;,]|#.*)*/y;
    gap.lastIndex = this.at;
    gap.test(this.text);
    this.at = gap.lastIndex;
  }
  peek(what) {
    this.space();
    return this.text.startsWith(what, this.at);
  }
  skip(what) {
    if (!this.peek(what)) return false;
    this.at += what.length;
    return true;
  }
  need(what) {
    if (!this.skip(what)) this.fail();
  }
  match(pattern) {
    this.space();
    pattern.lastIndex = this.at;
    const found = pattern.exec(this.text);
    if (found) this.at = pattern.lastIndex;
    return found?.[0];
  }
  word() {
    return this.match(/[\w:!.\-|\u0080-\uffff]+(?:\[\])?/y) ?? this.fail();
  }
  until(mark) {
    const from = this.at, end = this.text.indexOf(mark, from);
    if (end < 0) this.fail();
    this.at = end + mark.length;
    return this.text.slice(from, end);
  }
  string() {
    this.space();
    for (const mark of ['"""', "'''"]) if (this.skip(mark)) return this.until(mark);
    const mark = this.text[this.at], found = this.match(mark === '"' ? /"(?:[^"\\\n]|\\.)*"/y : /'(?:[^'\\\n]|\\.)*'/y) ?? this.fail();
    return found.slice(1, -1).replace(/\\(.)/g, (_, c) => ({ n: '\n', t: '\t' }[c] ?? c));
  }
  /** One value. A list of numbers or of tuples of numbers becomes one flat array. */
  value() {
    this.space();
    const c = this.text[this.at];
    if (c === '"' || c === "'") return this.string();
    if (c === '<') return this.skip('<') && this.until('>');
    if (c === '@') {
      const mark = this.skip('@@@') ? '@@@' : (this.skip('@'), '@'), asset = this.until(mark), path = this.text[this.at] === '<' || this.peek('<') ? this.value() : '';
      if (this.peek('(')) this.metadata();
      return { asset, path };
    }
    if (c === '[' || c === '(') {
      const close = c === '[' ? ']' : ')', from = ++this.at, end = this.text.indexOf(close, from);
      const inside = end < 0 ? this.fail() : this.text.slice(from, end);
      if (c === '[' ? !/["'@<[{a-df-hj-mo-z_]/i.test(inside.replace(/inf|nan/gi, '')) : !/["'@<([{]/.test(inside)) {
        this.at = end + 1;
        return Float64Array.from(inside.match(NUMBER) ?? [], number);
      }
      const list = [];
      while (!this.skip(close)) list.push(this.value());
      return list.length && list.every((item) => item instanceof Float64Array) ? Float64Array.from(list.flatMap((item) => [...item])) : list;
    }
    if (c === '{') return this.dictionary();
    const word = this.word();
    return /^[-+]?(?:\d|\.\d|inf|nan)/i.test(word) ? number(word) : word === 'None' ? null : word === 'true' ? true : word === 'false' ? false : word;
  }
  dictionary() {
    const out = {};
    this.need('{');
    while (!this.skip('}')) {
      let key = this.peek('"') || this.peek("'") ? this.string() : this.word();
      while (!this.peek('=')) key = this.peek('"') || this.peek("'") ? this.string() : this.word();
      this.need('=');
      out[key] = this.value();
    }
    return out;
  }
  samples(kind) {
    const times = [], values = [];
    this.need('{');
    while (!this.skip('}')) {
      times.push(number(this.match(NUMBER_HERE) ?? this.fail()));
      this.need(':');
      values.push(turned(this.value(), kind));
    }
    return { times, values };
  }
  metadata() {
    const out = {};
    this.need('(');
    while (!this.skip(')')) {
      if (this.peek('"') || this.peek("'")) {
        this.string(); // A comment.
        continue;
      }
      let key = this.word();
      const change = /^(?:prepend|append|add|delete|reorder)$/.test(key) ? key : null;
      if (change) key = this.word();
      this.need('=');
      const value = this.value();
      if (change === 'delete' || change === 'reorder') continue;
      out[key] = change && Array.isArray(out[key]) ? [...out[key], ...[value].flat()] : value;
    }
    const arcs = (value) => (value === null || value === undefined ? undefined : [value].flat().map((arc) => (typeof arc === 'string' ? { asset: '', path: arc } : arc)));
    const { references, payload, inherits, specializes, variants, subLayers, ...rest } = out;
    for (const [name, value] of Object.entries({ references: arcs(references), payload: arcs(payload), inheritPaths: inherits && [inherits].flat(), specializes: specializes && [specializes].flat(), variantSelection: variants, subLayers: subLayers && [subLayers].flat().map(({ asset }) => asset) }))
      if (value) rest[name] = value;
    return rest;
  }
  body(into) {
    while (!this.at_end()) {
      if (this.peek('}')) return;
      let word = this.word(), change = null;
      if (/^(?:def|over|class)$/.test(word)) {
        const type = this.peek('"') || this.peek("'") ? undefined : this.word(), child = entry(into.children, this.string(), tree);
        Object.assign(child.fields, { specifier: { def: 0, over: 1, class: 2 }[word], ...(type ? { typeName: type } : {}), ...(this.peek('(') ? this.metadata() : {}) });
        this.need('{');
        this.body(child);
        this.need('}');
        continue;
      }
      if (word === 'variantSet') {
        const set = entry(into.variants, this.string(), () => new Map());
        this.need('=');
        this.need('{');
        while (!this.skip('}')) {
          const choice = entry(set, this.string(), tree);
          if (this.peek('(')) Object.assign(choice.fields, this.metadata());
          this.need('{');
          this.body(choice);
          this.need('}');
        }
        continue;
      }
      if (word === 'reorder') {
        this.word();
        this.need('=');
        this.value();
        continue;
      }
      while (/^(?:prepend|append|add|delete|custom|uniform|varying|config)$/.test(word)) {
        if (/^(?:prepend|append|add|delete)$/.test(word)) change = word;
        word = this.word();
      }
      const [, name, part] = this.word().match(/^(.*?)(?:\.(timeSamples|connect|spline|default))?$/), prop = entry(into.props, name, () => ({}));
      if (word !== 'rel') prop.typeName ??= word;
      if (this.skip('=')) {
        if (word === 'rel' || part === 'connect') {
          const targets = [this.value()].flat().filter(Boolean);
          if (change !== 'delete') prop[word === 'rel' ? 'targetPaths' : 'connectionPaths'] = targets;
        } else if (part === 'timeSamples') prop.timeSamples = this.samples(word);
        else if (part === 'spline') this.until('}');
        else prop.default = turned(this.value(), word);
      }
      if (this.peek('(')) Object.assign(prop, this.metadata());
    }
  }
  at_end() {
    this.space();
    return this.at >= this.text.length;
  }
}
const NUMBER_HERE = new RegExp(NUMBER.source, 'iy');
// Text writes the real part of a quaternion first. An asset is only its path here.
function turned(value, kind) {
  if (/^quat/.test(kind) && value) for (let i = 0; i + 3 < value.length; i += 4) value.set([value[i + 1], value[i + 2], value[i + 3], value[i]], i);
  if (/^asset/.test(kind) && value) return Array.isArray(value) ? value.map((item) => item.asset) : value.asset;
  return value;
}

export function readLayer(bytes) {
  const start = new TextDecoder('latin1').decode(bytes.subarray(0, 8));
  if (start === 'PXR-USDC') return readCrate(bytes);
  if (!start.startsWith('#usda')) throw Error('It is not a USD file');
  const text = new Text(new TextDecoder().decode(bytes)), root = tree();
  if (text.peek('(')) Object.assign(root.fields, text.metadata());
  text.body(root);
  if (!text.at_end()) text.fail();
  return root;
}

/** The files of a .usdz, which is a ZIP without compression. The first one is the scene. */
export function unpack(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength), files = new Map();
  let end = bytes.length - 22;
  while (end >= 0 && view.getUint32(end, true) !== 0x06054b50) --end;
  if (end < 0) throw Error('Its archive is cut off');
  for (let at = view.getUint32(end + 16, true), left = view.getUint16(end + 10, true); left > 0; --left) {
    const [name, extra, comment] = [28, 30, 32].map((offset) => view.getUint16(at + offset, true)), local = view.getUint32(at + 42, true), size = view.getUint32(at + 24, true);
    const path = new TextDecoder().decode(bytes.subarray(at + 46, at + 46 + name));
    if (view.getUint16(at + 10, true)) throw Error('Its archive is compressed, which USDZ does not allow');
    const from = local + 30 + view.getUint16(local + 26, true) + view.getUint16(local + 28, true);
    if (from + size > bytes.length) throw Error('Its archive is cut off');
    if (!path.endsWith('/')) files.set(path, bytes.subarray(from, from + size));
    at += 46 + name + extra + comment;
  }
  return files;
}
