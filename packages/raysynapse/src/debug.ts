// Shapes and words over the scene, for whoever makes the game: engine/render/debug-draw.hpp under the same names.
import type { Camera } from './camera.js';
import { fail } from './errors.js';
import { components } from './math.js';
import type { Native } from './native.js';
import { nearest, snapshot } from './options.js';
import { enums, type DebugDrawStats, type DebugStyle } from './options.gen.js';
import { poseOf } from './pose.js';
import type { DebugTarget, DebugWords } from './sheet.js';
import type { Input, Quat, Vec3, Vec4, Vector3Tuple } from './types.js';

/** How a shape looks, how long it stays and which group it is in. */
export interface DebugOptions extends Omit<Input<DebugStyle>, 'color'> {
  /** Red, green and blue from 0 to 1, and how solid it is. */
  readonly color?: Vec3 | Vec4;
  /** The name of its group, which `show` switches on and off. It is made the first time. */
  readonly channel?: string;
}
/** A group of shapes. */
export interface DebugChannel { readonly name: string; readonly shown: boolean }
/** Where a shape is: its own space in the scene. */
export interface DebugPlace { readonly position?: Vec3; readonly rotation?: Quat; readonly scale?: Vec3 | number }
/** @internal */
export interface DebugHost { readonly native: Native; readonly camera: Camera; readonly aspect: () => number; readonly touch: () => void }

// As native/bridge.cpp counts them.
const kinds = ['line', 'lines', 'arrow', 'ray', 'cross', 'axes', 'grid', 'polygon', 'box', 'frustum', 'arc', 'circle', 'plane', 'sphere', 'capsule', 'cylinder', 'screenLine', 'screenBox'] as const;
const known: Record<keyof DebugOptions, true> = { color: true, width: true, fill: true, depth: true, seconds: true, channel: true }, head = 9;

/**
 * Lines, boxes, words and other shapes that show what the game knows: a path, a hit, the state of a character. A shape stays
 * for one frame, for some `seconds`, or until the next fixed step. A number that cannot be drawn leaves the shape out and
 * counts in {@link stats}. Nothing is loaded or drawn until the first call.
 *
 * ```ts
 * renderer.debug.box([-1, 0, -1], [1, 2, 1], { color: [0.2, 1, 0.4], fill: 0.1, channel: 'triggers' });
 * renderer.debug.text(hero.position, 'attack', { color: [1, 1, 1] });
 * ```
 */
export class Debug implements DebugTarget {
  readonly #host: DebugHost;
  readonly #groups = new Map<string, { id: number; shown: boolean }>([['other', { id: 0, shown: true }]]);
  readonly #plain: readonly number[];
  #enabled = true;
  #frozen = false;
  #used = false;
  #drawn: number | null = null; // Seconds of the frame that showed what is there now.
  /** @internal */
  constructor(host: DebugHost) {
    this.#host = host;
    const style = snapshot(host.native, 'DebugStyle', host.native.call('defaultsOf', host.native.layout.get('DebugStyle')!.index)) as DebugStyle;
    this.#plain = [...style.color, style.width, style.fill, this.#depth(style.depth), style.seconds, 0];
  }

  // ---- Lines and marks ----
  line(from: Vec3, to: Vec3, options?: DebugOptions): this { return this.#shape('line', options, [...this.#point(from), ...this.#point(to)]); }
  /** Through all points, and back to the first one with `closed`. Three numbers a point. */
  lines(points: readonly Vec3[] | Float32Array, closed = false, options?: DebugOptions): this { return this.#shape('lines', options, [closed ? 1 : 0], this.#points(points)); }
  arrow(from: Vec3, to: Vec3, options?: DebugOptions, head = 0.2): this { return this.#shape('arrow', options, [...this.#point(from), ...this.#point(to), head]); }
  /** A way through the world and where it met something, as `renderer.raycast` or `world.ray` found it. The rest of it is dim. */
  ray(from: Vec3, way: Vec3, hit?: { readonly position?: Vec3; readonly at?: Vec3; readonly normal?: Vec3 } | null, options?: DebugOptions): this {
    const at = hit?.position ?? hit?.at;
    return this.#shape('ray', options, [...this.#point(from), ...this.#point(way), at ? 1 : 0, ...this.#point(at ?? [0, 0, 0]), ...this.#point(hit?.normal ?? [0, 0, 0])]);
  }
  cross(centre: Vec3, size = 0.2, options?: DebugOptions): this { return this.#shape('cross', options, [...this.#point(centre), size]); }
  /** X, Y and Z of a place in red, green and blue. */
  axes(place: DebugPlace, size = 1, options?: DebugOptions): this { return this.#shape('axes', options, [...this.#place(place), size]); }
  /** Lines on a plane, `count` cells to each side of the centre. */
  grid(centre: Vec3, { normal = [0, 1, 0], cell = 1, count = 10 }: { readonly normal?: Vec3; readonly cell?: number; readonly count?: number } = {}, options?: DebugOptions): this { return this.#shape('grid', options, [...this.#point(centre), ...this.#point(normal), cell, count]); }

  // ---- Shapes, with faces where `fill` is above zero ----
  triangle(a: Vec3, b: Vec3, c: Vec3, options?: DebugOptions): this { return this.polygon([a, b, c], options); }
  /** Flat, with the corners in order and no dents. */
  polygon(corners: readonly Vec3[] | Float32Array, options?: DebugOptions): this { return this.#shape('polygon', options, [0], this.#points(corners)); }
  box(minimum: Vec3, maximum: Vec3, options?: DebugOptions, place: DebugPlace = {}): this { return this.#shape('box', options, [...this.#point(minimum), ...this.#point(maximum), ...this.#place(place)]); }
  /** What a camera sees, as far as `distance` or to its end. */
  frustum(camera: Camera, distance = 0, options?: DebugOptions): this {
    return this.#shape('frustum', options, [...camera.position.toArray(), ...camera.direction, camera.fov, this.#host.aspect(), camera.near, camera.far, ...camera.up.toArray(), camera.orthographicHeight, distance]);
  }
  /** Part of a circle around `normal`, from the direction `from` on, in radians. */
  arc(centre: Vec3, normal: Vec3, from: Vec3, angle: number, radius: number, options?: DebugOptions): this { return this.#shape('arc', options, [...this.#point(centre), ...this.#point(normal), ...this.#point(from), angle, radius]); }
  circle(centre: Vec3, normal: Vec3, radius: number, options?: DebugOptions): this { return this.#shape('circle', options, [...this.#point(centre), ...this.#point(normal), radius]); }
  /** A square on a plane, with the way it faces. */
  plane(centre: Vec3, normal: Vec3, size = 1, options?: DebugOptions): this { return this.#shape('plane', options, [...this.#point(centre), ...this.#point(normal), size]); }
  sphere(centre: Vec3, radius: number, options?: DebugOptions): this { return this.#shape('sphere', options, [...this.#point(centre), radius]); }
  /** Round at both ends, whose centres are `a` and `b`. */
  capsule(a: Vec3, b: Vec3, radius: number, options?: DebugOptions): this { return this.#shape('capsule', options, [...this.#point(a), ...this.#point(b), radius]); }
  /** From the centre of one end to the centre of the other. With `top` it narrows or widens. */
  cylinder(a: Vec3, b: Vec3, radius: number, options?: DebugOptions, top = radius): this { return this.#shape('cylinder', options, [...this.#point(a), ...this.#point(b), radius, top]); }
  cone(tip: Vec3, base: Vec3, radius: number, options?: DebugOptions): this { return this.cylinder(base, tip, radius, options, 0); }
  /** Every edge and face of triangles, such as `model.triangles()`. */
  mesh(positions: Float32Array | readonly Vec3[], indices?: Uint32Array | readonly number[] | null, options?: DebugOptions, place: DebugPlace = {}): this {
    const channel = this.#write(options, this.#place(place));
    if (channel === null) return this;
    const points = this.#points(positions), order = indices ? (indices instanceof Uint32Array ? indices : Uint32Array.from(indices)) : Uint32Array.from({ length: points.length / 3 }, (_, i) => i);
    this.#host.native.lend([points, order], (from, corners) => this.#host.native.run('debugMesh', from!, points.length / 3, corners!, order.length, channel));
    return this;
  }
  /** Words that face the camera, with their middle at the position. ASCII. `size` is the height of a capital in pixels. */
  text(position: Vec3, words: string, options?: DebugOptions, size = 12): this { return this.#text(this.#point(position), words, options, size, false); }

  // ---- On the screen, in pixels of the picture from its upper left corner, for one frame ----
  screenLine(from: readonly [x: number, y: number], to: readonly [x: number, y: number], options?: DebugOptions): this { return this.#shape('screenLine', options, [...from, 0, ...to, 0]); }
  screenBox(low: readonly [x: number, y: number], high: readonly [x: number, y: number], options?: DebugOptions): this { return this.#shape('screenBox', options, [...low, 0, ...high, 0]); }
  screenText(corner: readonly [x: number, y: number], words: string, options?: DebugOptions, size = 12): this { return this.#text([...corner, 0], words, options, size, true); }

  // ---- Time and groups ----
  /** Around each fixed step. What the last step drew goes, and what `draw` draws stays until the next one. So nothing blinks when a frame has no step. */
  step(draw: () => void): void {
    this.#begin();
    this.#host.native.run('debugStep', true);
    try { draw(); } finally { this.#host.native.run('debugStep', false); }
  }
  /** Keeps the shapes as they are and takes no new ones, to fly around them. */
  get frozen(): boolean { return this.#frozen; }
  set frozen(value: boolean) { this.#begin(), this.#host.native.run('debugSet', this.#enabled, value), this.#frozen = value; }
  /** Off, every call returns at once and nothing is drawn. */
  get enabled(): boolean { return this.#enabled; }
  set enabled(value: boolean) { this.#host.native.run('debugSet', value, this.#frozen), this.#enabled = value; }
  clear(): void { this.#host.native.run('debugClear'); }
  /** Switch a group on or off, also before it has a shape. */
  show(channel: string, shown = true): void {
    const group = this.#group(channel);
    this.#host.native.run('debugShow', group.id, shown), group.shown = shown;
  }
  shown(channel: string): boolean { return this.#groups.get(channel)?.shown ?? true; }
  get channels(): readonly DebugChannel[] { return [...this.#groups].map(([name, { shown }]) => ({ name, shown })); }
  /** Of the last picture, and what was left out. Null before the first picture that could show shapes. */
  get stats(): DebugDrawStats | null {
    const { native } = this.#host, at = this.#used && native.run('started') ? native.run('state', 'debug') : 0;
    return at ? snapshot(native, 'DebugDrawStats', at) : null;
  }

  get eye(): Vector3Tuple { return this.#host.camera.position.toArray(); }
  /** Lines, triangles and words that another part collected, such as `world.draw(renderer.debug)`. */
  put(records: Uint8Array, words: readonly DebugWords[], channel = 'other'): this {
    const { native } = this.#host, group = this.#group(channel);
    this.#begin();
    if (records.length) native.lend([records], (at) => native.run('debugPut', at!, records.length / 48, group.id));
    for (const { text, position, size, color, depth } of words) {
      native.memory.HEAPF32.set([...color, this.#plain[4]!, 0, depth, 0, 0, ...position, size], native.run('debugAt', head + 4) >> 2);
      native.run('debugText', text, false, group.id);
    }
    return this;
  }

  /** @internal The renderer is about to draw what is there. `again` shows the same once more, after a change of the size. */
  _show(seconds: number, again: boolean): void {
    if (!this.#used) return;
    if (!again) this.#begin();
    this.#drawn = seconds;
  }
  // What was drawn for the last picture goes with the first shape for the next one.
  #begin(): void {
    if (!this.#used) this.#used = true, this.#host.touch();
    if (this.#drawn !== null) this.#host.native.run('debugFrame', this.#drawn);
    this.#drawn = null;
  }
  #depth(value: unknown): number {
    const all = enums['DebugDepth']!;
    return all.find(([name]) => name === value)?.[1] ?? fail('option', `depth takes ${all.map(([name]) => `'${name}'`).join(', ')}, not '${String(value)}'`);
  }
  #group(name: string): { id: number; shown: boolean } {
    let group = this.#groups.get(name);
    if (!group) {
      const id = this.#host.native.run('debugChannel', name);
      if (!id) fail('budget', `The channel ${name} is one too many. renderer.debug has room for ${this.#groups.size}`);
      this.#groups.set(name, (group = { id, shown: true }));
    }
    return group;
  }
  #point(value: Vec3): number[] { return Array.isArray(value) && value.length === 3 ? (value as number[]) : components(value, 3, 'A point of renderer.debug'); }
  #points(value: readonly Vec3[] | Float32Array): Float32Array { return value instanceof Float32Array ? value : Float32Array.from(value.flatMap((point) => this.#point(point))); }
  #place(place: DebugPlace): number[] {
    const { position, rotation } = poseOf(place, 'place'), { scale = 1 } = place;
    return [...position, ...rotation, ...(typeof scale === 'number' ? [scale, scale, scale] : this.#point(scale))];
  }
  /** The style and the numbers of a shape. Returns its group, or null when it is not shown. */
  #write(options: DebugOptions = {}, numbers: readonly number[], points?: Float32Array): number | null {
    for (const key in options) if (!Object.hasOwn(known, key)) fail('option', `A shape of renderer.debug has no option ${key}.${nearest(key, Object.keys(known))}`);
    if (!this.#enabled) return null;
    const { color, width, fill, depth, seconds, channel } = options, group = channel === undefined ? this.#groups.get('other')! : this.#group(channel), plain = this.#plain;
    if (!group.shown) return null;
    this.#begin();
    const rgba = color === undefined ? plain.slice(0, 4) : 'length' in color ? (color.length === 3 ? [...color, 1] : [...color]) : components(color, 'w' in color ? 4 : 3, 'color');
    if (rgba.length < 4) rgba.push(1);
    if (rgba.length !== 4) fail('option', `color takes three or four numbers, not ${rgba.length}`);
    const to = this.#host.native.run('debugAt', head + numbers.length + (points?.length ?? 0)) >> 2, heap = this.#host.native.memory.HEAPF32;
    heap.set([...rgba, width ?? plain[4]!, fill ?? plain[5]!, depth === undefined ? plain[6]! : this.#depth(depth), seconds ?? plain[7]!, 0, ...numbers], to);
    if (points) heap.set(points, to + head + numbers.length);
    return group.id;
  }
  #shape(kind: (typeof kinds)[number], options: DebugOptions | undefined, numbers: readonly number[], points?: Float32Array): this {
    const channel = this.#write(options, numbers, points);
    if (channel !== null) this.#host.native.run('debugShape', kinds.indexOf(kind), numbers.length + (points?.length ?? 0), channel);
    return this;
  }
  #text(at: readonly number[], words: string, options: DebugOptions | undefined, size: number, screen: boolean): this {
    const channel = this.#write(options, [...at, size]);
    if (channel !== null) this.#host.native.run('debugText', String(words), screen, channel);
    return this;
  }
}
