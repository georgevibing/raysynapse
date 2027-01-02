// The values of a script as the bytes of raysynapse/save/fields.hpp, and back. C++ writes the same format, which
// raysynapse/save/fields.cpp describes, so either side reads what the other one saved.
import { fail } from './errors.js';

const enum Tag { nothing, no, yes, integer, natural, f32, f64, text, numbers, list, object }
// In the order of Number in raysynapse/save/value.hpp.
const rows = [Uint8Array, Int8Array, Uint16Array, Int16Array, Uint32Array, Int32Array, BigUint64Array, BigInt64Array, Float32Array, Float64Array] as const;
const deepest = 200;

class Writer {
  #bytes = new Uint8Array(1024);
  #view = new DataView(this.#bytes.buffer);
  #size = 5; // The head comes last.
  readonly #names = new Map<string, number>();
  readonly #text = new TextEncoder();

  #room(size: number): number {
    const at = this.#size;
    this.#size += size;
    if (this.#size > this.#bytes.length) {
      if (this.#size > 0xffffffff) fail('budget', 'This is larger than 4 GB. Divide it into parts');
      const larger = new Uint8Array(Math.max(this.#size, this.#bytes.length * 2));
      larger.set(this.#bytes);
      this.#bytes = larger, this.#view = new DataView(larger.buffer);
    }
    return at;
  }
  #byte(value: number): void { const at = this.#room(1); this.#bytes[at] = value; }
  #number(value: number): void { // Seven bits in each byte, the lowest first.
    for (; value > 127; value = Math.floor(value / 128)) this.#byte((value % 128) | 128);
    this.#byte(value);
  }
  #large(value: bigint): void {
    for (; value > 127n; value >>= 7n) this.#byte(Number(value & 127n) | 128);
    this.#byte(Number(value));
  }
  #words(value: string): void {
    const at = this.#room(5 + value.length * 3); // The longest it can be, with its length before it.
    const { written } = this.#text.encodeInto(value, this.#bytes.subarray(at + 5));
    this.#size = at, this.#number(written);
    this.#bytes.copyWithin(this.#size, at + 5, at + 5 + written);
    this.#size += written;
  }
  #within(tag: Tag, content: () => void): void {
    this.#byte(tag);
    const at = this.#room(4);
    content();
    this.#view.setUint32(at, this.#size - at - 4, true);
  }
  #object(members: Iterable<readonly [string, unknown]>, where: string, depth: number): void {
    this.#within(Tag.object, () => {
      const at = this.#room(2); // The version of a C++ type. Room can hold what was there before.
      this.#view.setUint16(at, 0, true);
      for (const [name, value] of members) {
        if (value === undefined) continue;
        let place = this.#names.get(name);
        if (place === undefined) this.#names.set(name, (place = this.#names.size));
        this.#number(place);
        this.value(value, where ? `${where}.${name}` : name, depth + 1);
      }
    });
  }
  #list(items: readonly unknown[], where: string, depth: number): void {
    this.#within(Tag.list, () => {
      this.#number(items.length);
      for (let i = 0; i < items.length; ++i) this.value(items[i] ?? null, `${where}[${i}]`, depth + 1);
    });
  }
  value(value: unknown, where: string, depth = 0): void {
    if (depth > deepest) fail('option', `${where.slice(0, 80)}… is more than ${deepest} levels deep. Does it contain itself? Save numbers or names in place of the objects`);
    switch (typeof value) {
      case 'boolean': return this.#byte(value ? Tag.yes : Tag.no);
      case 'string': return this.#byte(Tag.text), this.#words(value);
      case 'number':
        // Whole numbers go in the order 0, -1, 1, -2, so that small ones are short.
        if (Number.isInteger(value) && Math.abs(value) < 2 ** 52 && !Object.is(value, -0)) return this.#byte(Tag.integer), this.#number(value < 0 ? -2 * value - 1 : 2 * value);
        this.#byte(Tag.f64);
        { const at = this.#room(8); this.#view.setFloat64(at, value, true); }
        return;
      case 'bigint':
        if (value < -(2n ** 63n) || value >= 2n ** 64n) fail('option', `${where || 'The value'} has more than 64 bits`);
        if (value >= 2n ** 63n) return this.#byte(Tag.natural), this.#large(value);
        return this.#byte(Tag.integer), this.#large(value < 0n ? -2n * value - 1n : 2n * value);
      case 'undefined': return this.#byte(Tag.nothing);
      case 'object': break;
      default: fail('option', `${where || 'The value'} is a ${typeof value}, which cannot be saved`);
    }
    if (value === null) return this.#byte(Tag.nothing);
    if (Array.isArray(value)) return this.#list(value, where, depth);
    if (value instanceof ArrayBuffer) value = new Uint8Array(value);
    if (value instanceof Uint8ClampedArray) value = new Uint8Array(value.buffer, value.byteOffset, value.length);
    if (ArrayBuffer.isView(value)) {
      const type = rows.findIndex((row) => value instanceof row);
      if (type < 0) fail('option', `${where || 'The value'} is a ${value.constructor.name}, which cannot be saved`);
      this.#byte(Tag.numbers), this.#byte(type), this.#number((value as Uint8Array).length);
      const at = this.#room(value.byteLength);
      this.#bytes.set(new Uint8Array(value.buffer, value.byteOffset, value.byteLength), at);
      return;
    }
    // What C++ has no type for is an object with one member.
    if (value instanceof Map) return this.#object([['#map', [...value]]], where, depth);
    if (value instanceof Set) return this.#object([['#set', [...value]]], where, depth);
    if (value instanceof Date) return this.#object([['#date', value.getTime()]], where, depth);
    if (value instanceof Promise || value instanceof WeakMap || value instanceof WeakSet) fail('option', `${where || 'The value'} is a ${value.constructor.name}, which cannot be saved`);
    this.#object(Object.entries(value as object), where, depth);
  }
  finish(): Uint8Array {
    this.#view.setUint32(1, this.#size - 5, true);
    this.#bytes[0] = 1;
    this.#number(this.#names.size);
    for (const name of this.#names.keys()) this.#words(name);
    return this.#bytes.subarray(0, this.#size);
  }
}

class Reader {
  readonly #bytes: Uint8Array;
  readonly #view: DataView;
  readonly #text = new TextDecoder();
  readonly #names: string[] = [];
  #at: number;
  constructor(bytes: Uint8Array) {
    this.#bytes = bytes, this.#view = new DataView(bytes.buffer, bytes.byteOffset, bytes.length);
    if (bytes.length < 5 || bytes[0] !== 1) this.#broken();
    this.#at = 5 + this.#view.getUint32(1, true);
    for (let left = this.#number(); left > 0; --left) this.#names.push(this.#words());
    this.#at = 5;
  }
  #broken(): never { return fail('asset', 'The data is damaged or is not a saved value'); }
  #step(size: number): number {
    const at = this.#at;
    if (at + size > this.#bytes.length) this.#broken();
    this.#at += size;
    return at;
  }
  #number(): number {
    let value = 0;
    for (let scale = 1; ; scale *= 128) {
      const byte = this.#bytes[this.#step(1)]!;
      value += (byte & 127) * scale;
      if (byte < 128) return value;
      if (scale > 2 ** 56) this.#broken();
    }
  }
  #large(): bigint {
    let value = 0n;
    for (let shift = 0n; ; shift += 7n) {
      const byte = this.#bytes[this.#step(1)]!;
      value |= BigInt(byte & 127) << shift;
      if (byte < 128) return BigInt.asUintN(64, value);
      if (shift > 56n) this.#broken();
    }
  }
  #words(): string {
    const size = this.#number(), at = this.#step(size);
    if (size < 24) { // Most are short and plain, and the decoder takes longer to start than this.
      let text = '';
      for (let i = at; i < at + size; ++i) {
        const byte = this.#bytes[i]!;
        if (byte > 127) return this.#text.decode(this.#bytes.subarray(at, at + size));
        text += String.fromCharCode(byte);
      }
      return text;
    }
    return this.#text.decode(this.#bytes.subarray(at, at + size));
  }
  value(depth = 0): unknown {
    if (depth > deepest) this.#broken();
    switch (this.#bytes[this.#step(1)] as Tag) {
      case Tag.nothing: return null;
      case Tag.no: return false;
      case Tag.yes: return true;
      case Tag.integer: {
        const at = this.#at, folded = this.#number();
        if (folded < 2 ** 53) return folded % 2 ? -(folded + 1) / 2 : folded / 2;
        this.#at = at;
        const exact = this.#large(), value = exact & 1n ? -((exact + 1n) / 2n) : exact / 2n, small = Number(value);
        return Number.isSafeInteger(small) ? small : value;
      }
      case Tag.natural: return this.#large();
      case Tag.f32: return this.#view.getFloat32(this.#step(4), true);
      case Tag.f64: return this.#view.getFloat64(this.#step(8), true);
      case Tag.text: return this.#words();
      case Tag.numbers: {
        const row = rows[this.#bytes[this.#step(1)]!] ?? this.#broken(), count = this.#number(), at = this.#step(count * row.BYTES_PER_ELEMENT);
        return new row(this.#bytes.slice(at, this.#at).buffer);
      }
      case Tag.list: {
        const end = this.#end(), out: unknown[] = [];
        for (let left = this.#number(); left > 0; --left) out.push(this.value(depth + 1));
        return this.#at === end ? out : this.#broken();
      }
      case Tag.object: {
        const end = this.#end(), out: Record<string, unknown> = {};
        this.#step(2);
        while (this.#at < end) {
          const name = this.#names[this.#number()] ?? this.#broken(), value = this.value(depth + 1);
          // A member of this name would change what the object is.
          if (name === '__proto__') Object.defineProperty(out, name, { value, enumerable: true, configurable: true, writable: true });
          else out[name] = value;
        }
        if (this.#at !== end) this.#broken();
        if (Array.isArray(out['#map'])) return new Map(out['#map'].filter(Array.isArray) as [unknown, unknown][]);
        if (Array.isArray(out['#set'])) return new Set(out['#set']);
        if (typeof out['#date'] === 'number') return new Date(out['#date']);
        return out;
      }
      default: return this.#broken();
    }
  }
  #end(): number {
    const size = this.#view.getUint32(this.#step(4), true);
    if (this.#at + size > this.#bytes.length) this.#broken();
    return this.#at + size;
  }
}

/** `where` names the value in the error for something that cannot be saved. */
export function encode(value: unknown, where = ''): Uint8Array {
  const writer = new Writer();
  writer.value(value, where);
  return writer.finish();
}
export const decode = (bytes: Uint8Array): unknown => new Reader(bytes).value();
