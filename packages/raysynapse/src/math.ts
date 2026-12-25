import { fail } from './errors.js';
import type { Quat, Vec3 } from './types.js';

const list = (value: unknown): value is ArrayLike<number> => Array.isArray(value) || ArrayBuffer.isView(value);

/** Read numbers out of a tuple or an object with x, y, z and w. Throws for anything else. */
export function components(value: unknown, size: number, name: string): number[] {
  const out: number[] = [];
  const source = value as ArrayLike<number> & Record<string, number>;
  if (value && typeof value === 'object' && (!list(value) || value.length === size))
    for (let i = 0; i < size; ++i) out.push((list(value) ? value[i] : source['xyzw'[i]!]) as number);
  if (out.length !== size || !out.every((n) => typeof n === 'number' && Number.isFinite(n)))
    fail('option', `${name} takes ${size} finite numbers, as [${'x, y, z, w'.slice(0, size * 3 - 2)}] or an object with ${[...'xyzw'].slice(0, size).join(', ')}`);
  return out;
}

/** A rotation as four numbers with the length 1. @internal */
export function unit(value: unknown, name: string): [number, number, number, number] {
  const q = components(value, 4, name), length = Math.hypot(...q);
  return length > 1e-6 ? (q.map((n) => n / length) as [number, number, number, number]) : fail('option', `${name} takes a quaternion that is not zero`);
}

/** A point, direction or scale that tells its owner when it changes. */
export class Vector3 {
  readonly #name: string;
  readonly #changed: () => void;
  #x: number;
  #y: number;
  #z: number;
  /** @internal */
  constructor(name: string, x: number, y: number, z: number, changed: () => void) {
    this.#name = name;
    this.#x = x;
    this.#y = y;
    this.#z = z;
    this.#changed = changed;
  }
  get x(): number { return this.#x; }
  get y(): number { return this.#y; }
  get z(): number { return this.#z; }
  set x(value: number) { this.#x = this.#check(value); this.#changed(); }
  set y(value: number) { this.#y = this.#check(value); this.#changed(); }
  set z(value: number) { this.#z = this.#check(value); this.#changed(); }
  set(value: Vec3): this;
  set(x: number, y: number, z: number): this;
  set(x: number | Vec3, y?: number, z?: number): this {
    [this.#x, this.#y, this.#z] = components(typeof x === 'number' ? [x, y, z] : x, 3, this.#name) as [number, number, number];
    this.#changed();
    return this;
  }
  toArray(): [number, number, number] { return [this.#x, this.#y, this.#z]; }
  toJSON(): [number, number, number] { return this.toArray(); }
  *[Symbol.iterator](): IterableIterator<number> { yield* this.toArray(); }
  #check(value: number): number {
    return typeof value === 'number' && Number.isFinite(value) ? value : fail('option', `${this.#name} takes finite numbers`);
  }
}

/** A rotation. Assign a unit quaternion, or use {@link setAxisAngle} and {@link setEuler}. */
export class Quaternion {
  readonly #name: string;
  readonly #changed: () => void;
  #value: [number, number, number, number] = [0, 0, 0, 1];
  /** @internal */
  constructor(name: string, changed: () => void) {
    this.#name = name;
    this.#changed = changed;
  }
  get x(): number { return this.#value[0]; }
  get y(): number { return this.#value[1]; }
  get z(): number { return this.#value[2]; }
  get w(): number { return this.#value[3]; }
  set(value: Quat): this {
    this.#value = unit(value, this.#name);
    this.#changed();
    return this;
  }
  /** Turn by an angle in radians around an axis. */
  setAxisAngle(axis: Vec3, radians: number): this {
    const [x, y, z] = components(axis, 3, 'The axis') as [number, number, number], length = Math.hypot(x, y, z);
    if (!(length > 0) || !Number.isFinite(radians)) fail('option', 'Turn by a finite angle around an axis that is not zero');
    const s = Math.sin(radians / 2) / length;
    return this.set([x * s, y * s, z * s, Math.cos(radians / 2)]);
  }
  /** Angles in radians around x, y and z, applied in that order as in three.js. */
  setEuler(x: number, y: number, z: number): this {
    const [a, b, c] = components([x, y, z], 3, 'setEuler').map((n) => n / 2) as [number, number, number];
    const [sx, sy, sz, cx, cy, cz] = [Math.sin(a), Math.sin(b), Math.sin(c), Math.cos(a), Math.cos(b), Math.cos(c)];
    return this.set([sx * cy * cz + cx * sy * sz, cx * sy * cz - sx * cy * sz, cx * cy * sz + sx * sy * cz, cx * cy * cz - sx * sy * sz]);
  }
  toArray(): [number, number, number, number] { return [...this.#value]; }
  toJSON(): [number, number, number, number] { return this.toArray(); }
  *[Symbol.iterator](): IterableIterator<number> { yield* this.#value; }
}
