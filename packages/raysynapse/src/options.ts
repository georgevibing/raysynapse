// Option structs of the engine as objects. A property reads and writes the field where C++ keeps
// it, so defaults, types and names always come from the headers. See options.gen.ts and sound.gen.ts.
import { fail } from './errors.js';
import { components, unit } from './math.js';
import type { Structs } from './options.gen.js';
import type { Box, Input } from './types.js';
import type { Memory } from './wasm.js';

/** The place of a counter that a list without one has: all of its entries are always there. */
const FULL = 0xffffffff;

/** @internal */
export interface Field { readonly name: string; readonly kind: string; readonly of: string; readonly fixed: boolean; readonly at: number; readonly count: number; readonly max: number }
/** @internal */
export interface Struct { readonly name: string; readonly index: number; readonly size: number; readonly fields: ReadonlyMap<string, Field> }
/** @internal */
export type Enums = Readonly<Record<string, readonly (readonly [name: string, value: number])[]>>;
/** @internal */
export interface Layout extends ReadonlyMap<string, Struct> { readonly enums: Enums }
/** @internal What a view needs of its module. */
export interface Source {
  readonly memory: Memory;
  readonly layout: Layout;
  readString(at: number): string;
  /** The same for a string_view. */
  readView(at: number): string;
  writeString(at: number, value: string): void;
  defaultsOf(index: number): number;
  /** Optional structs use C++ accessors rather than assuming a library-specific layout. */
  readonly optional?: { value(index: number, at: number): number; set(index: number, at: number, present: boolean): number };
  /** For a table where C++ has a number and the page a name, such as that of a material. */
  names?: { numberOf(of: string, name: unknown, path: string): number; nameOf(of: string, number: number): string };
  /** For a table with lists of any length. `resize` fills a list with defaults and returns its first entry. */
  readonly lists?: { clear(index: number, at: number): void; resize(index: number, at: number, count: number): number };
}

interface View { readonly native: Source; readonly struct: Struct; readonly address: () => number; readonly changed: () => void; readonly path: string; readonly children: Map<string, object> }
const views = new WeakMap<object, View>();

/** @internal A row of any generated table. */
export type AnyRow = readonly [name: string, kind: string, of?: string | undefined, readonly?: boolean];

/** @internal Pair the names of a table with where the compiler put the fields. */
export function readLayout(words: Uint32Array, table: readonly (readonly [name: string, fields: readonly AnyRow[]])[], enums: Enums): Layout {
  let i = 0;
  const next = (): number => words[i++] ?? fail('internal', 'The WebAssembly module and the script are from different versions of raysynapse. Install the package again and clear the bundler cache');
  const layout = new Map<string, Struct>();
  table.forEach(([name, rows], index) => {
    const size = next(), fields = new Map<string, Field>();
    for (const [field, kind, of = '', fixed = false] of rows) {
      const at = next(), count = kind === 'list' ? next() : 0, max = kind === 'list' ? next() : 0;
      fields.set(field, { name: field, kind, of, fixed, at, count, max });
    }
    layout.set(name, { name, index, size, fields });
  });
  if (i !== words.length) fail('internal', 'The WebAssembly module and the script are from different versions of raysynapse. Install the package again and clear the bundler cache');
  return Object.assign(layout, { enums });
}

const sizes: Record<string, number> = { vec2: 2, vec3: 3, vec4: 4, quat: 4 };

function read(view: View, field: Field): unknown {
  const { native } = view, at = view.address() + field.at, { memory } = native;
  switch (field.kind) {
    case 'bool': case 'flag': return memory.HEAPU8[at] !== 0;
    case 'i32': return memory.HEAP32[at >> 2];
    case 'u32': return memory.HEAPU32[at >> 2];
    case 'u8': return memory.HEAPU8[at];
    case 'u16': return memory.HEAPU8[at]! + memory.HEAPU8[at + 1]! * 256;
    case 'u64': return memory.HEAPU32[at >> 2]! + memory.HEAPU32[(at >> 2) + 1]! * 2 ** 32;
    case 'f32': return round(memory.HEAPF32[at >> 2]!);
    case 'f64': return memory.HEAPF64[at >> 3];
    case 'vec2': case 'vec3': case 'vec4': case 'quat': return Object.freeze(Array.from(memory.HEAPF32.subarray(at >> 2, (at >> 2) + sizes[field.kind]!), round));
    case 'dvec2': return Object.freeze(Array.from(memory.HEAPF64.subarray(at >> 3, (at >> 3) + 2)));
    case 'point': return memory.HEAPU8[at + 12] ? Object.freeze(Array.from(memory.HEAPF32.subarray(at >> 2, (at >> 2) + 3), round)) : null;
    case 'bvec3': return Object.freeze([0, 1, 2].map((i) => memory.HEAPU8[at + i] !== 0));
    case 'id': return native.names!.nameOf(field.of, memory.HEAPU8[at]! + memory.HEAPU8[at + 1]! * 256);
    case 'shader': return memory.HEAP32[at >> 2]! < 0 ? null : native.names!.nameOf(field.of, memory.HEAP32[at >> 2]!);
    case 'maybe': return memory.HEAPU8[at + 2] ? native.names!.nameOf(field.of, memory.HEAPU8[at]! + memory.HEAPU8[at + 1]! * 256) : null;
    case 'layers': {
      const bits = memory.HEAPU32[at >> 2]!;
      return bits === 0xffffffff ? null : Object.freeze(Array.from({ length: 32 }, (_, i) => i).filter((i) => (bits >>> i) & 1).map((i) => native.names!.nameOf(field.of, i)));
    }
    case 'string': return native.readString(at);
    case 'view': return native.readView(at);
    case 'enum': case 'enum8': {
      const value = field.kind === 'enum' ? memory.HEAPU32[at >> 2] : memory.HEAPU8[at];
      return native.layout.enums[field.of]!.find((entry) => entry[1] === value)?.[0] ?? fail('internal', `${view.path}.${field.name} holds the unknown value ${value}`);
    }
    case 'struct': return child(view, field.name, field.of, field.at);
    case 'optional': {
      const address = (): number => native.optional!.value(native.layout.get(field.of)!.index, view.address() + field.at);
      if (!address()) return null;
      return viewOf(native, field.of, () => address() || fail('option', `${view.path}.${field.name} is absent`), `${view.path}.${field.name}`, view.changed);
    }
    default: {
      const count = field.count === FULL ? field.max : memory.HEAPU32[(view.address() + field.count) >> 2]!, size = native.layout.get(field.of)!.size;
      return Object.freeze(Array.from({ length: count }, (_, i) => child(view, `${field.name}[${i}]`, field.of, field.at + i * size)));
    }
  }
}

/** @internal The shortest decimal that is the same 32-bit number, so 0.1 reads back as 0.1. */
export function round(value: number): number {
  for (let digits = 6; digits < 9; ++digits) {
    const short = Number(value.toPrecision(digits));
    if (Math.fround(short) === value) return short;
  }
  return value;
}

function write(view: View, field: Field, value: unknown): void {
  const { native } = view, { memory } = native, name = `${view.path}.${field.name}`;
  if (field.fixed) fail('option', `${name} cannot be changed`);
  const at = view.address() + field.at;
  const number = (): number => (typeof value === 'number' && !Number.isNaN(value) ? value : fail('option', `${name} takes a number, not ${show(value)}`));
  const whole = (low: number, high: number): number => {
    const n = number();
    return Number.isInteger(n) && n >= low && n <= high ? n : fail('option', `${name} takes a whole number from ${low} to ${high}, not ${n}`);
  };
  switch (field.kind) {
    case 'bool': case 'flag':
      if (typeof value !== 'boolean') fail('option', `${name} takes true or false, not ${show(value)}`);
      memory.HEAPU8[at] = value ? 1 : 0;
      if (field.kind === 'flag') memory.HEAPU8[at + 1] = 1; // The caller decided, so the engine does not derive it.
      break;
    case 'i32': memory.HEAP32[at >> 2] = whole(-(2 ** 31), 2 ** 31 - 1); break;
    case 'u8': memory.HEAPU8[at] = whole(0, 255); break;
    case 'u32': memory.HEAPU32[at >> 2] = whole(0, 2 ** 32 - 1); break;
    case 'u64': {
      const n = whole(0, Number.MAX_SAFE_INTEGER);
      memory.HEAPU32[at >> 2] = n % 2 ** 32;
      memory.HEAPU32[(at >> 2) + 1] = Math.floor(n / 2 ** 32);
      break;
    }
    case 'f32': memory.HEAPF32[at >> 2] = number(); break;
    case 'f64': memory.HEAPF64[at >> 3] = number(); break;
    case 'vec2': case 'vec3': case 'vec4': memory.HEAPF32.set(components(value, sizes[field.kind]!, name), at >> 2); break;
    case 'dvec2': memory.HEAPF64.set(components(value, 2, name), at >> 3); break;
    case 'quat': memory.HEAPF32.set(unit(value, name), at >> 2); break;
    case 'bvec3':
      if (!Array.isArray(value) || value.length !== 3 || !value.every((one) => typeof one === 'boolean')) fail('option', `${name} takes three times true or false, for x, y and z`);
      memory.HEAPU8.set((value as boolean[]).map(Number), at);
      break;
    case 'id': case 'maybe': { // 16 bits, and std::optional<> has its mark behind them.
      const id = value === null && field.kind === 'maybe' ? null : native.names!.numberOf(field.of, value, name);
      memory.HEAPU8.set([(id ?? 0) & 255, (id ?? 0) >> 8, ...(field.kind === 'maybe' ? [id === null ? 0 : 1] : [])], at);
      break;
    }
    case 'shader': memory.HEAP32[at >> 2] = value === null ? -1 : native.names!.numberOf(field.of, value, name); break;
    case 'layers': // One bit each.
      if (value !== null && !Array.isArray(value)) fail('option', `${name} takes a list of names, or null for all`);
      memory.HEAPU32[at >> 2] = value === null ? 0xffffffff : (value as unknown[]).reduce<number>((bits, one) => bits | (1 << native.names!.numberOf(field.of, one, name)), 0);
      break;
    case 'point': // std::optional<glm::vec3>. bridge.cpp proves where its mark is.
      if (value !== null) memory.HEAPF32.set(components(value, 3, name), at >> 2);
      memory.HEAPU8[at + 12] = value === null ? 0 : 1;
      break;
    case 'string':
      if (typeof value !== 'string') fail('option', `${name} takes text, not ${show(value)}`);
      native.writeString(at, value as string);
      break;
    case 'enum': memory.HEAPU32[at >> 2] = numberOf(native, field.of, value, name); break;
    case 'enum8': memory.HEAPU8[at] = numberOf(native, field.of, value, name); break;
    case 'struct': replace(child(view, field.name, field.of, field.at), value); break;
    case 'optional': {
      if (value !== null && (typeof value !== 'object' || Array.isArray(value))) fail('option', `${name} takes an object or null, not ${show(value)}`);
      // Copy a view before resetting its backing optional.
      const input = value === null ? null : { ...(value as object) };
      const atValue = native.optional!.set(native.layout.get(field.of)!.index, at, input !== null);
      if (input !== null) assign(viewOf(native, field.of, () => atValue, name), input);
      break;
    }
    case 'vector': fill(native, field.of, at, value, name); break;
    default: {
      if (!Array.isArray(value)) fail('option', `${name} takes a list`);
      const items = value as unknown[], size = native.layout.get(field.of)!.size;
      if (items.length > field.max) fail('option', `${name} holds at most ${field.max} entries, not ${items.length}`);
      items.forEach((item, i) => replace(child(view, `${field.name}[${i}]`, field.of, field.at + i * size), item));
      if (field.count !== FULL) memory.HEAPU32[(view.address() + field.count) >> 2] = items.length;
      else for (let i = items.length; i < field.max; ++i) replace(child(view, `${field.name}[${i}]`, field.of, field.at + i * size), {});
    }
  }
  view.changed();
}

/** @internal The number of an enum value. */
export function numberOf(native: Source, of: string, value: unknown, name: string): number {
  const all = native.layout.enums[of]!, entry = all.find((e) => e[0] === value);
  return entry ? entry[1] : fail('option', `${name} takes ${all.map((e) => `'${e[0]}'`).join(', ')}, not ${show(value)}`);
}

/** @internal Make the std::vector at `at` as long as `value` and write its entries. */
export function fill(native: Source, of: string, at: number, value: unknown, name: string): void {
  if (!Array.isArray(value)) fail('option', `${name} takes a list, not ${show(value)}`);
  const items = value as unknown[], struct = native.layout.get(of);
  const first = native.lists!.resize(struct?.index ?? { string: -1, vec2: -2, f32: -3 }[of]!, at, items.length);
  items.forEach((item, i) => {
    const path = `${name}[${i}]`;
    if (struct) replace(viewOf(native, of, () => first + i * struct.size, path), item);
    else if (of === 'vec2') native.memory.HEAPF32.set(components(item, 2, path), (first >> 2) + i * 2);
    else if (of === 'f32') native.memory.HEAPF32[(first >> 2) + i] = typeof item === 'number' && Number.isFinite(item) ? item : fail('option', `${path} takes a number, not ${show(item)}`);
    else native.writeString(first + i * 12, typeof item === 'string' ? item : fail('option', `${path} takes text, not ${show(item)}`)); // sound.cpp proves that a string has 12 bytes.
  });
}

const show = (value: unknown): string => (typeof value === 'string' ? `'${value}'` : Array.isArray(value) ? 'a list' : value === null || typeof value !== 'object' ? String(value) : 'an object');

const child = (view: View, key: string, of: string, offset: number): object => {
  let made = view.children.get(key);
  if (!made) view.children.set(key, (made = viewOf(view.native, of, () => view.address() + offset, `${view.path}.${key}`, view.changed)));
  return made;
};

const descriptors = new WeakMap<Struct, PropertyDescriptorMap>();

/** @internal An object whose properties are the fields of the struct at `address`. */
export const makeView = <K extends keyof Structs>(native: Source, name: K, address: () => number, path: string, changed?: () => void, extra?: PropertyDescriptorMap): Structs[K] =>
  viewOf(native, name, address, path, changed, extra) as Structs[K];

/** @internal The same for a struct of any table. */
export function viewOf(native: Source, name: string, address: () => number, path: string, changed: () => void = () => {}, extra: PropertyDescriptorMap = {}): object {
  const struct = native.layout.get(name) ?? fail('internal', `No struct is called ${name}`);
  let properties = descriptors.get(struct);
  if (!properties) {
    properties = {};
    for (const field of struct.fields.values())
      properties[field.name] = {
        enumerable: true,
        get(this: object) { return read(views.get(this)!, field); },
        set(this: object, value: unknown) { write(views.get(this)!, field, value); },
      };
    descriptors.set(struct, properties);
  }
  const object = Object.defineProperties(Object.defineProperties({}, properties), extra);
  views.set(object, { native, struct, address, changed, path, children: new Map() });
  return Object.preventExtensions(object) as object;
}

/** @internal A hint for a name with a typing error, or nothing. */
export const nearest = (name: string, names: Iterable<string>): string => {
  const distance = (a: string, b: string): number => {
    let row = Array.from({ length: b.length + 1 }, (_, i) => i);
    for (let i = 1; i <= a.length; ++i) row = row.reduce<number[]>((next, up, j) => [...next, j === 0 ? i : Math.min(up + 1, next[j - 1]! + 1, row[j - 1]! + (a[i - 1] === b[j - 1] ? 0 : 1))], []);
    return row[b.length]!;
  };
  const [best] = [...names].map((other) => [distance(name.toLowerCase(), other.toLowerCase()), other] as const).sort((a, b) => a[0] - b[0]);
  return best && best[0] <= Math.max(2, name.length / 3) ? ` Did you mean ${best[1]}?` : '';
};

/** @internal The valid names, for the message about an unknown one. */
export const among = (names: Iterable<string>, verb = 'has'): string => {
  const all = [...names];
  return all.length ? ` It ${verb} ${all.slice(0, 24).join(', ')}${all.length > 24 ? ` and ${all.length - 24} more` : ''}` : '';
};

/** @internal Write the given fields and leave the others. Throws for a field that does not exist. */
export function assign<T extends object>(target: T, input: Input<T> | undefined): T {
  if (input === undefined) return target;
  const view = views.get(target)!;
  if (input === null || typeof input !== 'object') return fail('option', `${view.path} takes an object, not ${show(input)}`);
  for (const [key, value] of Object.entries(input)) {
    const field = view.struct.fields.get(key);
    if (!field) fail('option', `${view.path} has no setting ${key}.${nearest(key, view.struct.fields.keys()) || among(view.struct.fields.keys(), 'takes')}`);
    else if (value !== undefined) write(view, field, value);
  }
  return target;
}

/** @internal Write the given fields and put the others back to the defaults of the engine, as an assignment does. */
export function replace(target: object, input: unknown): void {
  const view = views.get(target)!;
  if (input === target) return;
  if (input === null || typeof input !== 'object') fail('option', `${view.path} takes an object, not ${show(input)}`);
  const given = { ...(input as object) }; // Another view may lie in the memory that is written next.
  reset(target);
  assign(target, given);
}

/** Put every field of an options struct back to the default of the engine, for example `reset(renderer.effects.fog)`. */
export function reset(target: object): void {
  const view = views.get(target)!, { native, struct } = view;
  if (native.lists) return native.lists.clear(struct.index, view.address());
  const base = native.defaultsOf(struct.index), source = viewOf(native, struct.name, () => base, view.path);
  for (const field of view.struct.fields.values()) {
    if (field.fixed) continue;
    if (field.kind === 'struct') reset(child(view, field.name, field.of, field.at));
    else if (field.kind === 'flag') view.native.memory.HEAPU8.fill(0, view.address() + field.at, view.address() + field.at + 2);
    else write(view, field, read(views.get(source)!, field));
  }
}

/** @internal A plain copy of a struct, for results that must not change later. */
export const snapshot = <K extends keyof Structs>(native: Source, name: K, address: number): Structs[K] => copyOf(native, name, address) as Structs[K];

/** @internal The same for a struct of any table. */
export function copyOf(native: Source, name: string, address: number): object {
  const view = views.get(viewOf(native, name, () => address, name))!, out: Record<string, unknown> = {};
  for (const field of view.struct.fields.values()) {
    const at = address + field.at;
    if (field.kind === 'struct') out[field.name] = copyOf(native, field.of, at);
    else if (field.kind === 'optional') {
      const value = native.optional!.value(native.layout.get(field.of)!.index, at);
      out[field.name] = value ? copyOf(native, field.of, value) : null;
    } else if (field.kind === 'list') {
      const count = field.count === FULL ? field.max : native.memory.HEAPU32[(address + field.count) >> 2]!, size = native.layout.get(field.of)!.size;
      out[field.name] = Object.freeze(Array.from({ length: count }, (_, i) => copyOf(native, field.of, at + i * size)));
    } else out[field.name] = read(view, field);
  }
  return Object.freeze(out);
}

/** @internal */
export function readBox(native: Source, address: number): Box | null {
  if (!address) return null;
  const n = Array.from(native.memory.HEAPF32.subarray(address >> 2, (address >> 2) + 6), round) as number[];
  return Object.freeze({ min: Object.freeze([n[0]!, n[1]!, n[2]!] as const), max: Object.freeze([n[3]!, n[4]!, n[5]!] as const) });
}
