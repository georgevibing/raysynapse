// Option structs of the engine as objects. A property reads and writes the field where C++ keeps
// it, so defaults, types and names always come from the headers. See options.gen.ts.
import { fail } from './errors.js';
import { components } from './math.js';
import type { Native } from './native.js';
import { enums, structs, type FieldRow, type Structs } from './options.gen.js';
import type { Box, Input } from './types.js';

/** The place of a counter that a list without one has: all of its entries are always there. */
const FULL = 0xffffffff;

/** @internal */
export interface Field { readonly name: string; readonly kind: string; readonly of: string; readonly fixed: boolean; readonly at: number; readonly count: number; readonly max: number }
/** @internal */
export interface Struct { readonly name: string; readonly index: number; readonly size: number; readonly fields: ReadonlyMap<string, Field> }
/** @internal */
export type Layout = ReadonlyMap<string, Struct>;

interface View { readonly native: Native; readonly struct: Struct; readonly address: () => number; readonly changed: () => void; readonly path: string; readonly children: Map<string, object> }
const views = new WeakMap<object, View>();

/** @internal Pair the names in options.gen.ts with where the compiler put the fields. */
export function readLayout(words: Uint32Array): Layout {
  let i = 0;
  const next = (): number => words[i++] ?? fail('internal', 'The WebAssembly module and the script are from different versions of raysynapse. Install the package again and clear the bundler cache');
  const layout = new Map<string, Struct>();
  structs.forEach(([name, rows], index) => {
    const size = next(), fields = new Map<string, Field>();
    for (const [field, kind, of = '', fixed = false] of rows as readonly FieldRow[]) {
      const at = next(), count = kind === 'list' ? next() : 0, max = kind === 'list' ? next() : 0;
      fields.set(field, { name: field, kind, of, fixed, at, count, max });
    }
    layout.set(name, { name, index, size, fields });
  });
  if (i !== words.length) fail('internal', 'The WebAssembly module and the script are from different versions of raysynapse. Install the package again and clear the bundler cache');
  return layout;
}

const sizes: Record<string, number> = { vec2: 2, vec3: 3, vec4: 4 };

function read(view: View, field: Field): unknown {
  const { native } = view, at = view.address() + field.at, { memory } = native;
  switch (field.kind) {
    case 'bool': case 'flag': return memory.HEAPU8[at] !== 0;
    case 'i32': return memory.HEAP32[at >> 2];
    case 'u32': return memory.HEAPU32[at >> 2];
    case 'u64': return memory.HEAPU32[at >> 2]! + memory.HEAPU32[(at >> 2) + 1]! * 2 ** 32;
    case 'f32': return round(memory.HEAPF32[at >> 2]!);
    case 'f64': return memory.HEAPF64[at >> 3];
    case 'vec2': case 'vec3': case 'vec4': return Object.freeze(Array.from(memory.HEAPF32.subarray(at >> 2, (at >> 2) + sizes[field.kind]!), round));
    case 'point': return memory.HEAPU8[at + 12] ? Object.freeze(Array.from(memory.HEAPF32.subarray(at >> 2, (at >> 2) + 3), round)) : null;
    case 'string': return native.call('readString', at);
    case 'enum': {
      const value = memory.HEAPU32[at >> 2];
      return enums[field.of]!.find((entry) => entry[1] === value)?.[0] ?? fail('internal', `${view.path}.${field.name} holds the unknown value ${value}`);
    }
    case 'struct': return child(view, field.name, field.of, field.at);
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
    case 'point': // std::optional<glm::vec3>. bridge.cpp proves where its mark is.
      if (value !== null) memory.HEAPF32.set(components(value, 3, name), at >> 2);
      memory.HEAPU8[at + 12] = value === null ? 0 : 1;
      break;
    case 'string':
      if (typeof value !== 'string') fail('option', `${name} takes text, not ${show(value)}`);
      native.call('writeString', at, value as string);
      break;
    case 'enum': {
      const entry = enums[field.of]!.find((e) => e[0] === value);
      memory.HEAPU32[at >> 2] = entry ? entry[1] : fail('option', `${name} takes ${enums[field.of]!.map((e) => `'${e[0]}'`).join(', ')}, not ${show(value)}`);
      break;
    }
    case 'struct': replace(child(view, field.name, field.of, field.at), value); break;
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

const show = (value: unknown): string => (typeof value === 'string' ? `'${value}'` : Array.isArray(value) ? 'a list' : value === null || typeof value !== 'object' ? String(value) : 'an object');

const child = (view: View, key: string, of: string, offset: number): object => {
  let made = view.children.get(key);
  if (!made) view.children.set(key, (made = makeView(view.native, of as keyof Structs, () => view.address() + offset, `${view.path}.${key}`, view.changed)));
  return made;
};

const descriptors = new WeakMap<Struct, PropertyDescriptorMap>();

/** @internal An object whose properties are the fields of the struct at `address`. */
export function makeView<K extends keyof Structs>(native: Native, name: K, address: () => number, path: string, changed: () => void = () => {}, extra: PropertyDescriptorMap = {}): Structs[K] {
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
  return Object.preventExtensions(object) as Structs[K];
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

/** @internal Write the given fields and leave the others. Throws for a field that does not exist. */
export function assign<T extends object>(target: T, input: Input<T> | undefined): T {
  if (input === undefined) return target;
  const view = views.get(target)!;
  if (input === null || typeof input !== 'object') return fail('option', `${view.path} takes an object, not ${show(input)}`);
  for (const [key, value] of Object.entries(input)) {
    const field = view.struct.fields.get(key);
    if (!field) fail('option', `${view.path} has no setting ${key}.${nearest(key, view.struct.fields.keys())}`);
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
  const view = views.get(target)!;
  const base = view.native.call('defaultsOf', view.struct.index) as number;
  const source = makeView(view.native, view.struct.name as keyof Structs, () => base, view.path);
  for (const field of view.struct.fields.values()) {
    if (field.fixed) continue;
    if (field.kind === 'struct') reset(child(view, field.name, field.of, field.at));
    else if (field.kind === 'flag') view.native.memory.HEAPU8.fill(0, view.address() + field.at, view.address() + field.at + 2);
    else write(view, field, read(views.get(source)!, field));
  }
}

/** @internal A plain copy of a struct, for results that must not change later. */
export function snapshot<K extends keyof Structs>(native: Native, name: K, address: number): Structs[K] {
  const view = views.get(makeView(native, name, () => address, name))!, out: Record<string, unknown> = {};
  for (const field of view.struct.fields.values()) out[field.name] = field.kind === 'struct' ? snapshot(native, field.of as keyof Structs, address + field.at) : read(view, field);
  return Object.freeze(out) as unknown as Structs[K];
}

/** @internal */
export function readBox(native: Native, address: number): Box | null {
  if (!address) return null;
  const n = Array.from(native.memory.HEAPF32.subarray(address >> 2, (address >> 2) + 6), round) as number[];
  return Object.freeze({ min: Object.freeze([n[0]!, n[1]!, n[2]!] as const), max: Object.freeze([n[3]!, n[4]!, n[5]!] as const) });
}
