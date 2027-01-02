// Rain, snow, fire, sparks, trails and marks: raysynapse/render/weather.hpp, fx-runtime.hpp, trail.hpp and fx.hpp under the
// same names. Import it from 'raysynapse/particles'. It downloads its own small module and draws into a renderer.
import { Desk, type DeskModule } from './desk.js';
import { fail } from './errors.js';
import { readImage, type ImageSource } from './images.js';
import { components } from './math.js';
import type { Model, SceneObject } from './objects.js';
import type { Material } from './options.gen.js';
import { assign, viewOf } from './options.js';
import { structs, enums, type Child, type DecalSpec, type EmitterSettings, type FieldSettings, type LifetimeKey, type Look, type PlumeSettings, type Shelter, type TrailSettings, type Trigger } from './particles.gen.js';
import type { MeshInput, Renderer } from './renderer.js';
import type { Input, Vec3, Vec4, Vector3Tuple } from './types.js';
import { compile, guard, lend, locate, once, start } from './wasm.js';

export { RaySynapseError, type ErrorCode } from './errors.js';
export type { Input, Quat, Vec2, Vec3, Vec4, Vector2Tuple, Vector3Tuple, Vector4Tuple } from './types.js';
export type { Atlas, Child, DecalSpec, EmitterSettings, Facing, Fade, FieldSettings, LifetimeKey, Look, ParticleSpec, PlumeKey, PlumeSettings, Shelter, TrailSettings, Trigger } from './particles.gen.js';

/** Options shared by everything that draws. */
export interface DrawOptions {
  /** An image with a transparent background. The default is a soft round dot, or a line with soft edges for a trail. */
  readonly picture?: ImageSource;
  /** Factor of the colour for emissive particles. Values above 1 also bloom. @defaultValue 1 */
  readonly brightness?: number;
}
/** Options shared by everything that draws sprites. */
export interface SpriteOptions extends DrawOptions {
  /** Distance from the camera in metres within which sprites fade out, so that a near one does not cover the picture. @defaultValue 0 */
  readonly nearFade?: number;
  /** Maximum number of sprites drawn at a time. Above it the nearest ones are drawn. */
  readonly capacity?: number;
}
/** What {@link Particles.field} takes. */
export interface FieldOptions extends Input<FieldSettings>, SpriteOptions {
  /** Centre of the box. Null follows the camera. @defaultValue null */
  readonly anchor?: Vec3 | null;
  /** Boxes without particles, at most 64. Cover the whole room and not only its roof. */
  readonly shelters?: readonly Input<Shelter>[];
}
/** What {@link Particles.plume} takes. It needs at least one key. */
export interface PlumeOptions extends Input<PlumeSettings>, SpriteOptions {}
/** Triangles that particles bounce off. */
export interface ColliderOptions {
  /** Restitution: the fraction of the normal speed that is kept, from 0 to 1. @defaultValue 0 */
  readonly restitution?: number;
  /** Friction: the fraction of the tangential speed that each contact removes, from 0 to 1. @defaultValue 0 */
  readonly friction?: number;
}
/** What {@link Particles.effect} takes. */
export interface EffectOptions extends Input<EmitterSettings>, SpriteOptions {
  readonly look?: Input<Look>;
  /** Size and colour over the life of a particle, at most 16 keys. */
  readonly curve?: readonly Input<LifetimeKey>[];
  /** The effect that a particle emits on contact or at the end of its life, then the effect of those particles, at most eight deep. */
  readonly chain?: readonly Input<Child>[];
  /** Number of emitters that can play at a time, at most 1024. @defaultValue 16 */
  readonly emitters?: number;
  /** Capacity of {@link Effect.events} for each sixtieth of a second. Events are recorded only when it is above 0. The default is 0, or 256 with a chain. */
  readonly events?: number;
  /** Maximum number of triangles for {@link Effect.collide}, up to 65536. @defaultValue 0 */
  readonly triangles?: number;
}
/** The shape of an emitter: a point, a line, or the side of a cylinder around one. */
export type Source = Vec3 | { readonly from: Vec3; readonly to: Vec3; readonly radius?: number };
/** Options of {@link Effect.play} besides the place. */
export interface EmitterStart {
  /** Equal seeds give equal particles. @defaultValue 1 */
  readonly seed?: number;
  /** Wind in m/s. Affects particles with `drag`. */
  readonly wind?: Vec3;
  /** @defaultValue true */
  readonly enabled?: boolean;
}
/** A contact or the end of a life in the last update. */
export interface ParticleEvent {
  readonly trigger: Trigger;
  /** The emitter of the particle, or null for {@link Effect.burst}. */
  readonly emitter: Emitter | null;
  /** Depth in the chain: 0 for a particle of the emitter, 1 for the effect that it emits, and so on. */
  readonly depth: number;
  readonly position: Vector3Tuple;
  /** Normal of the surface. Zero at the end of a life. */
  readonly normal: Vector3Tuple;
  /** Velocity in m/s before the bounce. */
  readonly velocity: Vector3Tuple;
  /** Index of the triangle of {@link Effect.collide}, or -1. */
  readonly triangle: number;
}
/** What {@link Particles.trail} takes. */
export interface TrailOptions extends Input<TrailSettings>, DrawOptions {
  /** Number of points it keeps. The oldest is removed first. @defaultValue 256 */
  readonly capacity?: number;
}
/** What {@link Particles.decal} takes. */
export interface DecalOptions extends Input<DecalSpec> {
  /** A place on the surface, such as `hit.position` of a raycast. */
  readonly position: Vec3;
  /** Normal of the surface, such as `hit.normal`. */
  readonly normal: Vec3;
  /** Width, height and depth of the box around it, in metres. Surfaces inside the box receive the mark. @defaultValue [0.5, 0.5, 0.25] */
  readonly size?: Vec3;
  /** Up direction of the picture. @defaultValue [0, 1, 0] */
  readonly up?: Vec3;
  /** Rotation of the picture, in radians. @defaultValue 0 */
  readonly roll?: number;
}

interface Owned { delete(): void }
/** The functions of native/particles.cpp. bindings.test.mjs compares the names. */
export interface NativeField extends Owned {
  options(): number;
  cover(): void;
  draw(seconds: number, x: number, y: number, z: number, nearFade: number): number;
}
/** @internal */
export interface NativePlume extends Owned {
  options(): number;
  draw(seconds: number, nearFade: number): number;
  glow(): number;
}
/** @internal */
export interface NativeEffect extends Owned {
  change(): void;
  play(sources: number, count: number, seed: number, x: number, y: number, z: number, on: boolean): number;
  emit(x: number, y: number, z: number, count: number, seed: number, wx: number, wy: number, wz: number): number;
  alive(id: number): boolean;
  attach(id: number, sources: number, count: number): void;
  wind(id: number, x: number, y: number, z: number): void;
  enable(id: number, on: boolean): void;
  pause(id: number, on: boolean): void;
  burst(id: number, count: number): number;
  restart(id: number): void;
  stop(id: number, now: boolean): void;
  collide(at: number, triangles: number, restitution: number, friction: number): void;
  advance(seconds: number): void;
  draw(nearFade: number): number;
  happened(): number;
  stats(): number;
}
/** @internal */
export interface NativeTrail extends Owned {
  options(): number;
  push(seconds: number, x: number, y: number, z: number, width: number, r: number, g: number, b: number, a: number, cut: boolean): void;
  clear(): void;
  size(): number;
  draw(seconds: number): number;
}
type Nine = [number, number, number, number, number, number, number, number, number];
interface Module extends DeskModule {
  readonly Field: new (capacity: number) => NativeField;
  readonly Plume: new (capacity: number) => NativePlume;
  readonly Effect: new (capacity: number, emitters: number, events: number, triangles: number) => NativeEffect;
  readonly Trail: new (capacity: number) => NativeTrail;
  look(...camera: Nine): void;
  project(at: number, vertices: number, world: number, ...box: [...Nine, number, number, number, number]): number;
}

const desks = new Map<string, Promise<Desk<Module>>>();
const three = (value: Vec3, name: string): [number, number, number] => components(value, 3, name) as [number, number, number];
const number = (value: unknown, name: string, low: number, high: number): number => (typeof value === 'number' && value >= low && value <= high ? value : fail('option', `${name} takes a number from ${low} to ${high}, not ${String(value)}`));
const whole = (value: unknown, name: string, low: number, high: number): number => (Number.isInteger(number(value, name, low, high)) ? (value as number) : fail('option', `${name} takes a whole number, not ${String(value)}`));
const seedOf = (value: number): number => whole(value, 'seed', 0, 0xffffffff);
const run = <T>(desk: Desk<Module>, call: () => T): T => guard(desk.module, 'The particles', call);
const sourcesOf = (at: Source | readonly Source[]): Float32Array => {
  const isPlace = (one: unknown): boolean => !Array.isArray(one) || typeof one[0] === 'number';
  const all = (isPlace(at) ? [at] : at) as readonly Source[];
  return Float32Array.from(all.flatMap((one, i) => {
    const line = one as { from: Vec3; to: Vec3; radius?: number };
    if (one && typeof one === 'object' && 'from' in one) return [...three(line.from, `sources[${i}].from`), ...three(line.to, `sources[${i}].to`), line.radius ?? 0];
    const place = three(one as Vec3, `sources[${i}]`);
    return [...place, ...place, 0];
  }));
};

/** A round dot, or a line whose long sides are soft, with 64 pixels a side. */
function soft(line: boolean): ImageData {
  const out = new ImageData(64, 64);
  for (let y = 0; y < 64; ++y)
    for (let x = 0; x < 64; ++x) {
      const u = line ? 0 : (x - 31.5) / 32, v = (y - 31.5) / 32, near = Math.max(0, 1 - Math.hypot(u, v));
      out.data.set([255, 255, 255, Math.round(255 * near * near * (3 - 2 * near))], (y * 64 + x) * 4);
    }
  return out;
}

/** Start the particles of a renderer. The module downloads once, and every renderer of the page shares it. */
export async function createParticles(renderer: Renderer, { assetBase }: { readonly assetBase?: string | URL } = {}): Promise<Particles> {
  if (!renderer || typeof renderer.createMesh !== 'function') fail('option', 'createParticles takes the renderer that shows them');
  const url = locate('raysynapse-particles.wasm', () => new URL('./raysynapse-particles.wasm', import.meta.url), assetBase);
  const desk = await once(desks, url, async () => {
    const [{ default: create }, code] = await Promise.all([import('./raysynapse-particles.js'), compile(url)]);
    return new Desk(await start<Module>(create, code), structs, enums);
  });
  return new Particles(desk, renderer);
}

/** The particles of one renderer. Make it with {@link createParticles} and call {@link update} once a frame, after the camera moved. */
export class Particles {
  /** Freeze all of them. */
  paused = false;
  readonly #desk: Desk<Module>;
  readonly #renderer: Renderer;
  readonly #all = new Set<Drawn>();
  #time = 0;
  /** @internal */
  constructor(desk: Desk<Module>, renderer: Renderer) { this.#desk = desk; this.#renderer = renderer; }
  /** Seconds that {@link update} has counted. Fields and plumes depend only on this time, so it can be set forwards and backwards. Clear trails first. */
  get time(): number { return this.#time; }
  set time(value: number) { this.#time = number(value, 'time', 0, 1e9); }
  /** All fields, plumes, effects and trails. */
  get all(): readonly Drawn[] { return [...this.#all]; }

  /** Rain, snow, dust or pollen: particles that fill a box around the camera or a place, and keep their world positions when the box moves. */
  async field({ picture, brightness, nearFade, capacity, anchor, shelters, ...settings }: FieldOptions): Promise<Field> {
    return this.#add((base) => new Field(base, this.#desk, settings, { nearFade, anchor, shelters }), capacity ?? settings.count ?? 0, 'The capacity of a field, or its count,', { picture, brightness });
  }
  /** Flames, embers, smoke or steam that rise from a disc. */
  async plume({ picture, brightness, nearFade, capacity, ...settings }: PlumeOptions): Promise<Plume> {
    return this.#add((base) => new Plume(base, this.#desk, settings, nearFade), capacity ?? settings.count ?? 0, 'The capacity of a plume, or its count,', { picture, brightness });
  }
  /** Simulated particles that bounce and emit other effects: sparks, debris, splashes. One effect can play in many places. */
  async effect({ picture, brightness, capacity = 1024, ...settings }: EffectOptions): Promise<Effect> {
    return this.#add((base) => new Effect(base, this.#desk, settings, capacity), capacity, 'The capacity of an effect', { picture, brightness });
  }
  /** A ribbon behind a moving object. */
  async trail({ picture, brightness, capacity = 256, ...settings }: TrailOptions = {}): Promise<Trail> {
    return this.#add((base) => new Trail(base, this.#desk, settings, capacity, () => this.#time), whole(capacity, 'The capacity of a trail', 2, 65536) - 1, 'The capacity of a trail', { picture, brightness }, true);
  }
  /**
   * The part of a surface that a mark covers, such as a bullet hole or a poster, as a mesh in the scene:
   * `renderer.spawn(renderer.createMesh({ ...particles.decal(wall, { position, normal }), material: { blend: true } }))`.
   * `on` is a copy that does not move, or triangles in the scene with nine numbers each. Null when the box touches nothing.
   */
  decal(on: SceneObject | Float32Array, { position, normal, size = [0.5, 0.5, 0.25], up = [0, 1, 0], roll = 0, ...spec }: DecalOptions): MeshInput | null {
    const { module } = this.#desk, own = on instanceof Float32Array, triangles = own ? on : on.model.triangles();
    const box = [...three(position, 'decal: position'), ...three(normal, 'decal: normal'), ...three(size, 'decal: size')] as Nine, top = three(up, 'decal: up');
    const world = new Float32Array([1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]);
    if (!own) {
      const [x, y, z, w] = on.rotation.toArray(), s = on.scale.toArray();
      world.set([(1 - 2 * (y * y + z * z)) * s[0], 2 * (x * y + z * w) * s[0], 2 * (x * z - y * w) * s[0], 0, 2 * (x * y - z * w) * s[1], (1 - 2 * (x * x + z * z)) * s[1], 2 * (y * z + x * w) * s[1], 0, 2 * (x * z + y * w) * s[2], 2 * (y * z - x * w) * s[2], (1 - 2 * (x * x + y * y)) * s[2], 0, ...on.position.toArray(), 1]);
    }
    this.#desk.give('DecalSpec', spec, 'decal');
    const at = run(this.#desk, () => lend(module, [triangles, world], (from, to) => module.project(from!, triangles.length / 3, to!, ...box, ...top, number(roll, 'decal: roll', -1e6, 1e6)))) >> 3;
    const [count, indices, , vertices, p, n, u, c] = module.HEAPF64.subarray(at, at + 8) as unknown as Eight;
    const part = (from: number, size: number): Float32Array => module.HEAPF32.slice(from >> 2, (from >> 2) + vertices * size);
    return count ? { name: 'decal', positions: part(p, 3), normals: part(n, 3), uvs: part(u, 2), colours: part(c, 4), indices: module.HEAPU32.slice(indices >> 2, (indices >> 2) + count) } : null;
  }

  /** Advance all of them and draw them for the camera of the renderer. Call it once a frame, after the camera moved. */
  update(seconds: number): void {
    number(seconds, 'update', 0, 1e6);
    const { camera } = this.#renderer, eye = camera.position.toArray(), step = this.paused ? 0 : seconds;
    this.#time += step;
    run(this.#desk, () => this.#desk.module.look(...eye, ...camera.direction, ...camera.up.toArray()));
    for (const one of this.#all) one._update(this.#time, step, eye);
  }
  /** Remove all of them. */
  clear(): void { for (const one of [...this.#all]) one.remove(); }

  async #add<T extends Drawn>(make: (base: Base) => T, quads: number, name: string, { picture, brightness = 1 }: { readonly picture: ImageSource | undefined; readonly brightness: number | undefined }, line = false): Promise<T> {
    whole(quads, name, 1, 262144);
    number(brightness, 'brightness', 0, 65504);
    const renderer = this.#renderer, count = quads * 4, image = picture === undefined ? soft(line) : await readImage(picture, true, renderer._inside.textureLimit);
    const normals = new Float32Array(count * 3).map((_, i) => (i % 3 === 2 ? 1 : 0)), indices = new Uint32Array(quads * 6).map((_, i) => Math.floor(i / 6) * 4 + [0, 1, 2, 0, 2, 3][i % 6]!);
    const model = renderer.createMesh({ name: 'particles', positions: new Float32Array(count * 3), normals, uvs: new Float32Array(count * 2), colours: new Float32Array(count * 4), indices, material: { unlit: true, blend: true, doubleSided: true } });
    try {
      await model.setTexture(model.materials[0]!, image instanceof ImageData ? image : new ImageData(image.data as Uint8ClampedArray<ArrayBuffer>, image.width, image.height));
      const out = make({ quads, model, object: renderer.spawn(model, { visible: false, pickable: false }), gone: (one) => this.#all.delete(one) });
      out.brightness = brightness;
      this.#all.add(out);
      return out;
    } catch (error) {
      if (model.loaded) model.unload();
      throw error;
    }
  }
}
type Eight = [number, number, number, number, number, number, number, number];

/** @internal The access of fields, plumes, effects and trails to {@link Particles}. */
export interface Base { readonly quads: number; readonly model: Model; readonly object: SceneObject; readonly gone: (one: Drawn) => boolean }

/** Common base of fields, plumes, effects and trails. */
export abstract class Drawn {
  /** @internal */
  readonly _desk: Desk<Module>;
  readonly #base: Base;
  readonly #own: Owned;
  #visible = true;
  #drawn = 0;
  #dropped = 0;
  /** @internal */
  constructor(base: Base, desk: Desk<Module>, own: Owned) { this.#base = base; this._desk = desk; this.#own = own; }
  get #material(): Material { return this.#base.model.material(this.#base.model.materials[0]!); }
  /** False after {@link remove}, or when the renderer is gone. */
  get alive(): boolean { return this.#base.model.loaded; }
  /** Hidden ones have no draw cost. An effect continues its simulation. */
  get visible(): boolean { return this.#visible; }
  set visible(value: boolean) { this.#visible = value; if (!value && this.alive) this.#base.object.visible = false; }
  /** Factor of the colour. */
  get brightness(): number { return this.#material.base[0]; }
  set brightness(value: number) { number(value, 'brightness', 0, 65504); this.#material.base = [value, value, value, 1]; }
  /** Sprites, or segments of a trail, that the last update drew. */
  get drawn(): number { return this.#drawn; }
  /** Sprites above the capacity in the last update. Raise `capacity` when it is above 0. */
  get dropped(): number { return this.#dropped; }
  /** Take it out of the scene. */
  remove(): void {
    if (!this.#base.gone(this)) return;
    if (this.#base.model.loaded) this.#base.model.unload();
    this.#own.delete();
  }
  /** @internal */
  _update(time: number, seconds: number, eye: Vector3Tuple): void {
    if (!this.alive) return void this.remove();
    this._step(seconds);
    if (!this.#visible) return;
    const { module } = this._desk, at = run(this._desk, () => this._draw(time, eye)) >> 3;
    const [drawn, dropped, , vertices, p, n, u, c] = module.HEAPF64.subarray(at, at + 8) as unknown as Eight, { model, object } = this.#base;
    const part = (from: number, size: number): Float32Array => module.HEAPF32.subarray(from >> 2, (from >> 2) + vertices * size);
    this.#drawn = drawn, this.#dropped = dropped;
    if (vertices) model.reshape(part(p, 3), { normals: part(n, 3), uvs: part(u, 2), colours: part(c, 4) });
    if (object.visible !== drawn > 0) object.visible = drawn > 0;
  }
  /** @internal */
  protected _step(_seconds: number): void {}
  /** @internal */
  protected abstract _draw(time: number, eye: Vector3Tuple): number;
}

/** @internal Assigns the settings of an object in the memory of C++. */
const settingsOf = <T extends object>(desk: Desk<Module>, struct: string, at: number, given: Input<T>, path: string): T => assign(viewOf(desk, struct, () => at, path) as T, given);
const fitting = <T extends Owned>(own: T, use: (own: T) => void): T => {
  try {
    use(own);
  } catch (error) {
    own.delete();
    throw error;
  }
  return own;
};

/** Rain, snow or dust. Make it with {@link Particles.field}. */
export class Field extends Drawn {
  /** Change the settings at any time. Increase or decrease `density` gradually: the remaining particles keep their places. */
  readonly settings: FieldSettings;
  /** Centre of the box. Null follows the camera. */
  anchor: Vec3 | null;
  nearFade: number;
  readonly #own: NativeField;
  /** @internal */
  constructor(base: Base, desk: Desk<Module>, settings: Input<FieldSettings>, { nearFade = 0, anchor = null, shelters = [] }: { readonly nearFade: number | undefined; readonly anchor: Vec3 | null | undefined; readonly shelters: readonly Input<Shelter>[] | undefined }) {
    let view!: FieldSettings;
    const own = fitting(new desk.module.Field(base.quads), (one) => { view = settingsOf<FieldSettings>(desk, 'FieldSettings', one.options(), settings, 'field'); run(desk, () => one.draw(0, 0, 0, 0, number(nearFade, 'nearFade', 0, 10000))); });
    super(base, desk, own);
    this.#own = own, this.settings = view, this.nearFade = nearFade, this.anchor = anchor;
    if (shelters.length) this.shelter(shelters);
  }
  /** Boxes without particles, at most 64. Replaces the previous list. */
  shelter(boxes: readonly Input<Shelter>[]): void {
    this._desk.giveList('Shelter', boxes, 'shelters');
    this.#own.cover();
  }
  /** @internal */
  protected _draw(time: number, eye: Vector3Tuple): number { return this.#own.draw(time, ...(this.anchor ? three(this.anchor, 'anchor') : eye), this.nearFade); }
}

/** Flames, embers, smoke or steam. Make it with {@link Particles.plume}. */
export class Plume extends Drawn {
  /** Change the settings at any time. Moving `origin` moves all of its particles. */
  readonly settings: PlumeSettings;
  nearFade: number;
  readonly #own: NativePlume;
  /** @internal */
  constructor(base: Base, desk: Desk<Module>, settings: Input<PlumeSettings>, nearFade = 0) {
    let view!: PlumeSettings;
    const own = fitting(new desk.module.Plume(base.quads), (one) => { view = settingsOf<PlumeSettings>(desk, 'PlumeSettings', one.options(), settings, 'plume'); run(desk, () => one.draw(0, number(nearFade, 'nearFade', 0, 10000))); });
    super(base, desk, own);
    this.#own = own, this.settings = view, this.nearFade = nearFade;
  }
  /** Position and strength from 0 to 1 of the light in the last update, for a lamp that flickers with the flame. */
  get glow(): { readonly position: Vector3Tuple; readonly intensity: number } {
    const at = run(this._desk, () => this.#own.glow()) >> 3, [x, y, z, intensity] = this._desk.module.HEAPF64.subarray(at, at + 4) as unknown as [number, number, number, number];
    return Object.freeze({ position: Object.freeze([x, y, z] as const), intensity });
  }
  /** @internal */
  protected _draw(time: number): number { return this.#own.draw(time, this.nearFade); }
}

/** Sparks, debris or splashes. Make it with {@link Particles.effect}, then start it with {@link play} or {@link burst}. */
export class Effect extends Drawn {
  nearFade: number;
  readonly #own: NativeEffect;
  readonly #emitters = new Map<number, Emitter>();
  readonly #triangles: number;
  #events: readonly ParticleEvent[] | null = null;
  /** @internal */
  constructor(base: Base, desk: Desk<Module>, { look, curve = [], chain = [], nearFade = 0, emitters = 16, events = chain.length ? 256 : 0, triangles = 0, ...recipe }: Omit<EffectOptions, keyof DrawOptions | 'capacity'>, capacity: number) {
    desk.give('EmitterSettings', recipe, 'effect'), desk.give('Look', look, 'effect.look');
    desk.giveList('LifetimeKey', curve, 'effect.curve'), desk.giveList('Child', chain, 'effect.chain');
    // Play it once, so that invalid settings are reported at creation and not during the game.
    const own = run(desk, () => fitting(new desk.module.Effect(capacity, whole(emitters, 'emitters', 1, 1024), whole(events, 'events', 0, 1 << 20), whole(triangles, 'triangles', 0, 65536)), (one) => {
      one.stop(lend(desk.module, [new Float32Array(7)], (at) => one.play(at!, 1, 1, 0, 0, 0, false)), true);
      one.draw(number(nearFade, 'nearFade', 0, 10000));
    }));
    super(base, desk, own);
    this.#own = own, this.nearFade = nearFade, this.#triangles = triangles;
  }
  /** Emit from a point, a line or a cylinder, or from up to 16 of them in turn. */
  play(at: Source | readonly Source[], { seed = 1, wind = [0, 0, 0], enabled = true }: EmitterStart = {}): Emitter {
    const sources = sourcesOf(at), air = three(wind, 'wind');
    this.#sweep();
    const id = this._run((own) => lend(this._desk.module, [sources], (from) => own.play(from!, sources.length / 7, seedOf(seed), ...air, enabled))), emitter = new Emitter(this, id, { wind: air, enabled });
    this.#emitters.set(id, emitter);
    return emitter;
  }
  /** Emit particles at once at a place. Returns the number that had room. Without an emitter their chain does not play. */
  burst(at: Vec3, count: number, { seed = 1, wind = [0, 0, 0] }: Omit<EmitterStart, 'enabled'> = {}): number {
    const place = three(at, 'burst'), air = three(wind, 'wind');
    return this._run((own) => own.emit(...place, whole(count, 'burst', 1, 1 << 20), seedOf(seed), ...air));
  }
  /** Triangles in the scene that its particles bounce off, nine numbers each. Replaces the previous ones. Set `triangles` of the effect first. */
  collide(triangles: Float32Array, { restitution = 0, friction = 0 }: ColliderOptions = {}): void {
    if (!(triangles instanceof Float32Array) || triangles.length % 9) fail('option', 'collide takes a Float32Array with nine numbers a triangle');
    if (triangles.length / 9 > this.#triangles) fail('option', `collide got ${triangles.length / 9} triangles, and the effect has room for ${this.#triangles}. Set triangles when you make it`);
    this._run((own) => lend(this._desk.module, [triangles], (at) => own.collide(at!, triangles.length / 9, restitution, friction)));
  }
  /** Contacts and ends of life in the last update, in order. Set `events` of the effect first. */
  get events(): readonly ParticleEvent[] {
    if (this.#events) return this.#events;
    const at = this._run((own) => own.happened()) >> 3, all = this._desk.module.HEAPF64, count = all[at]!, triple = (from: number): Vector3Tuple => Object.freeze([all[from]!, all[from + 1]!, all[from + 2]!] as const);
    return (this.#events = Object.freeze(Array.from({ length: count }, (_, i) => {
      const n = at + 1 + i * 14;
      return Object.freeze({ trigger: all[n] ? 'impact' as const : 'death' as const, emitter: this.#emitters.get(all[n + 1]!) ?? null, depth: all[n + 2]!, triangle: all[n + 3]!, position: triple(n + 5), normal: triple(n + 8), velocity: triple(n + 11) });
    })));
  }
  /** Live particles, playing emitters, particles dropped for lack of room since the start, and memory in bytes. */
  get stats(): { readonly live: number; readonly emitters: number; readonly dropped: number; readonly bytes: number } {
    const at = this._run((own) => own.stats()) >> 3, [live, emitters, dropped, bytes] = this._desk.module.HEAPF64.subarray(at, at + 4) as unknown as [number, number, number, number];
    return Object.freeze({ live, emitters, dropped, bytes });
  }
  /** @internal */
  _run<T>(call: (own: NativeEffect) => T): T { return this.alive ? run(this._desk, () => call(this.#own)) : fail('removed', 'This effect was removed'); }
  #sweep(): void { for (const id of this.#emitters.keys()) if (!this.#own.alive(id)) this.#emitters.delete(id); }
  /** @internal */
  protected override _step(seconds: number): void { this.#events = null; run(this._desk, () => this.#own.advance(seconds)); }
  /** @internal */
  protected _draw(): number { return this.#own.draw(this.nearFade); }
}

/** One place where an effect plays. Make it with {@link Effect.play}. */
export class Emitter {
  readonly #effect: Effect;
  readonly #id: number;
  readonly #state: { wind: Vector3Tuple; enabled: boolean; paused: boolean };
  readonly #start: { readonly wind: Vector3Tuple; readonly enabled: boolean };
  /** @internal */
  constructor(effect: Effect, id: number, state: { readonly wind: Vector3Tuple; readonly enabled: boolean }) { this.#effect = effect; this.#id = id; this.#start = state; this.#state = { ...state, paused: false }; }
  /** False when it was stopped and its last particle has ended. */
  get alive(): boolean { return this.#effect.alive && this.#effect._run((own) => own.alive(this.#id)); }
  /** Move the emitter. Live particles are not moved. */
  move(at: Source | readonly Source[]): void { const sources = sourcesOf(at); this.#run((own) => lend(this.#effect._desk.module, [sources], (from) => own.attach(this.#id, from!, sources.length / 7))); }
  /** Wind in m/s. Affects particles with `drag`. */
  get wind(): Vector3Tuple { return this.#state.wind; }
  set wind(value: Vec3) { const air = three(value, 'wind'); this.#run((own) => own.wind(this.#id, ...air)); this.#state.wind = Object.freeze(air); }
  /** Whether it emits new particles. */
  get enabled(): boolean { return this.#state.enabled; }
  set enabled(value: boolean) { this.#run((own) => own.enable(this.#id, value)); this.#state.enabled = value; }
  /** Freezes its particles. */
  get paused(): boolean { return this.#state.paused; }
  set paused(value: boolean) { this.#run((own) => own.pause(this.#id, value)); this.#state.paused = value; }
  /** Emit particles at once. Returns the number that had room. */
  burst(count: number): number { return this.#run((own) => own.burst(this.#id, whole(count, 'burst', 1, 1 << 20))); }
  /** Restart with the initial settings and without its particles. */
  restart(): void { this.#run((own) => own.restart(this.#id)); Object.assign(this.#state, this.#start, { paused: false }); }
  /** Stop emitting. Live particles finish their lives, or are removed at once with `now`. */
  stop({ now = false }: { readonly now?: boolean } = {}): void { if (this.alive) this.#run((own) => own.stop(this.#id, now)); this.#state.enabled = false; }
  #run<T>(call: (own: NativeEffect) => T): T { return this.#effect._run(call); }
}

/** A ribbon behind a moving object. Make it with {@link Particles.trail}. */
export class Trail extends Drawn {
  /** Change them at any time. */
  readonly settings: TrailSettings;
  readonly #own: NativeTrail;
  readonly #time: () => number;
  /** @internal */
  constructor(base: Base, desk: Desk<Module>, settings: Input<TrailSettings>, capacity: number, time: () => number) {
    let view!: TrailSettings;
    const own = fitting(new desk.module.Trail(capacity), (one) => { view = settingsOf<TrailSettings>(desk, 'TrailSettings', one.options(), settings, 'trail'); run(desk, () => one.draw(0)); });
    super(base, desk, own);
    this.#own = own, this.settings = view, this.#time = time;
  }
  /** Add the next point, once a frame. `width` is in metres. With `cut` it is not connected to the previous point, for a teleport. */
  push(position: Vec3, { width = 1, color = [1, 1, 1, 1], cut = false }: { readonly width?: number; readonly color?: Vec4; readonly cut?: boolean } = {}): void {
    const at = three(position, 'push'), paint = components(color, 4, 'push: color') as [number, number, number, number];
    if (!this.alive) fail('removed', 'This trail was removed');
    run(this._desk, () => this.#own.push(this.#time(), ...at, width, ...paint, cut));
  }
  /** Remove every point. */
  clear(): void { if (this.alive) this.#own.clear(); }
  /** Current number of points. */
  get length(): number { return this.alive ? this.#own.size() : 0; }
  /** @internal */
  protected _draw(time: number): number { return this.#own.draw(time); }
}
