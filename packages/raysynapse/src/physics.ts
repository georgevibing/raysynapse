// Physics for a page: raysynapse/physics under the same names. Import it from 'raysynapse/physics'. It works without the
// renderer and downloads its own module.
import { Desk, type DeskModule } from './desk.js';
import { fail } from './errors.js';
import { components } from './math.js';
import { copyOf, nearest } from './options.js';
import {
  enums, structs, type BodySettings, type BreakSettings, type CharacterSettings, type Filter, type Hinge, type JointSettings, type Layer, type Limb, type Material, type Motion, type Picture, type Pin,
  type RagdollPart, type RagdollSettings, type RagdollState, type Rope, type Settings, type Slider, type Spring, type Stats, type VehicleSettings, type WaterSettings, type Wheel,
} from './physics.gen.js';
import { inverse, poseOf, within, type Pose } from './pose.js';
import { show, type DebugTarget } from './sheet.js';
import type { Input, Quat, Vec3, Vector3Tuple, Vector4Tuple } from './types.js';
import { compile, guard, lend, locate, once, start } from './wasm.js';

export { RaySynapseError, type ErrorCode } from './errors.js';
export type * from './physics.gen.js';
export type { Pose } from './pose.js';
export type { DebugTarget, DebugWords } from './sheet.js';
export type { Input, Quat, Vec3, Vector3Tuple, Vector4Tuple } from './types.js';

/** A surface material. Bodies without a material use the one named `default`. */
export interface MaterialOptions extends Input<Material> {
  readonly name: string;
  /** The number stored in a save of the world, from 1 to 4095. The default is the position in the list, so append new materials. */
  readonly id?: number;
}
/** A group of bodies. Two layers pass through each other when either one ignores the other. Bodies without a layer use the one named `default`. */
export interface LayerOptions extends Input<Layer> {
  readonly name: string;
  readonly ignores?: readonly string[];
  /** The number stored in a save of the world, from 1 to 31. The default is the position in the list, so append new layers. */
  readonly id?: number;
}
/** What {@link createWorld} takes. */
export interface WorldOptions extends Input<Settings> {
  readonly materials?: readonly MaterialOptions[];
  readonly layers?: readonly LayerOptions[];
  /** The address of the `dist` folder, when your bundler or server puts `raysynapse-physics.wasm` somewhere else. */
  readonly assetBase?: string | URL;
}
/** Position, rotation and scale. A copy from `renderer.spawn` is one. */
export interface Place {
  readonly position?: Vec3;
  readonly rotation?: Quat;
}

/** Three numbers a point, such as `model.triangles()`. */
export type Points = Float32Array | readonly number[];
/** Options of every shape. */
export interface ShapeOptions {
  /** The material. Defaults to that of the body. */
  readonly material?: string;
  /** Balls, capsules and cylinders accept only scales that keep their round sides. */
  readonly scale?: Vec3 | number;
  /** Position and rotation of the shape in the body. */
  readonly position?: Vec3;
  readonly rotation?: Quat;
  /** The centre of mass, for example low in a ship or in the head of a hammer. */
  readonly balance?: Vec3;
}
/**
 * The shape of a body, in metres. Create a shape once with {@link World.shape} when many bodies share it or when it is costly.
 * - `{ box: [width, height, depth] }`. A box of more than 500 metres becomes a mesh, which is static and never falls
 * - `{ ball: radius }`
 * - `{ capsule: { height, radius } }`: upright, with its round ends in `height`
 * - `{ height, radius }`: an upright cylinder
 * - `{ hull: points }`: the convex hull of the points. For models that fall
 * - `{ mesh: points }`: exactly these triangles, three points each or with `indices`, anticlockwise from the front. For levels. It is static or moved by the game, and never falls
 * - `{ heights, columns, rows, spacing }`: ground from a grid of heights, along x and then along z. The first one is at x and z 0. NaN is a hole
 * - `{ parts: [...] }`: several shapes as one, each with its `position` and `rotation`. A table is a box on four boxes
 * - `{ shape }`: an existing shape with other options
 */
export type ShapeInput = Shape | (ShapeOptions & (
  | { readonly box: Vec3 }
  | { readonly ball: number }
  | { readonly capsule: { readonly height: number; readonly radius: number } }
  | { readonly height: number; readonly radius: number }
  | { readonly hull: Points }
  | {
    readonly mesh: Points;
    readonly indices?: Uint32Array | Uint16Array | readonly number[] | null;
    /** One name for each triangle, or a few names and in `of` which of them each triangle has. */
    readonly materials?: readonly string[];
    readonly of?: ArrayLike<number>;
  }
  | {
    readonly heights: Points; readonly columns: number; readonly rows: number; readonly spacing: number;
    /** One name for each square between the heights, or a few names and in `of` which of them each square has. */
    readonly materials?: readonly string[];
    readonly of?: ArrayLike<number>;
  }
  | { readonly parts: readonly ShapeInput[] }
  | { readonly shape: Shape }));

/** Initial state of a body. */
export interface BodyOptions extends Input<BodySettings>, Place {}
/** Filters of a query. By default it finds everything except triggers. */
export interface Question extends Input<Filter> {
  /** A body to leave out, such as the one that casts the ray. */
  readonly ignore?: Body | null;
}
/** A hit of a ray or a sweep. */
export interface Hit {
  readonly body: Body;
  /** The tag of the body. */
  readonly tag: number;
  /** Distance along the ray, in metres. */
  readonly distance: number;
  readonly at: Vector3Tuple;
  /** Normal of the surface, towards the origin of the ray. */
  readonly normal: Vector3Tuple;
  readonly material: string;
  /** Index in the list of a shape with `parts`. */
  readonly part: number;
}
/** Contact between two bodies. */
export interface Contact {
  /**
   * - `began`: the contact started since the last update
   * - `hit`: bodies already in contact came together faster than 1 metre a second, as when another edge of a crate lands
   * - `ended`: the contact ended. Only the bodies and tags are valid then
   */
  readonly type: 'began' | 'hit' | 'ended';
  readonly a: Body;
  readonly b: Body;
  readonly tagA: number;
  readonly tagB: number;
  readonly materialA: string;
  readonly materialB: string;
  readonly at: Vector3Tuple;
  /** Unit normal from a to b. */
  readonly normal: Vector3Tuple;
  /** Closing speed along the normal, in metres a second. */
  readonly speed: number;
  /** Tangential speed between the two surfaces. */
  readonly slide: number;
  /** Impulse in newton seconds: 10 kg that stop from 3 m/s give 30. */
  readonly impulse: number;
}
/** A body entered or left a trigger. */
export interface Visit { readonly trigger: Body; readonly body: Body; readonly entered: boolean }
/** A body that moved since the last update, and where it is now. */
export interface Moved extends Pose {
  readonly body: Body;
  /** Set by `place`. Motion blur and interpolation have to skip this move. */
  readonly placed: boolean;
}
/**
 * The joints by name.
 * - `weld`: rigid
 * - `pin`: rotates freely around a point
 * - `hinge`: one rotation axis, for doors, wheels and levers
 * - `slider`: one translation axis, for drawers, lifts and pistons
 * - `rope`: limits the distance between two points
 * - `limb`: limited swing and twist, for shoulders and necks
 */
export interface Joints { weld: Record<never, never>; pin: Pin; hinge: Hinge; slider: Slider; rope: Rope; limb: Limb }

/** The surface below a character. */
export interface Ground { readonly body: Body; readonly at: Vector3Tuple; readonly normal: Vector3Tuple; readonly material: string; /** Too steep to stand on. */ readonly steep: boolean }
/** Current state of a vehicle wheel. */
export interface WheelState extends Pose {
  /** True while the wheel has contact with the ground. */
  readonly touches: boolean;
  /** Point of contact. */
  readonly at: Vector3Tuple;
  readonly normal: Vector3Tuple;
  readonly ground: Body | null;
  /** Material of the ground, for sound and dust. */
  readonly material: string;
  /** Longitudinal slip: 0 rolls, 1 slides. Tracks have none. */
  readonly slip: number;
  /** Slip angle in radians, between the heading of the wheel and its motion. */
  readonly slide: number;
  /** Load in newtons. */
  readonly load: number;
  /** Rotation speed in radians a second. */
  readonly spin: number;
}
/** A piece of a breakable thing, at its place in the thing. */
export interface Piece extends Place {
  readonly shape: ShapeInput;
  /** Fixed to the world. When no piece is, a static thing is held where it touches static bodies. */
  readonly held?: boolean;
}
/** A bond between two pieces. */
export interface Bond { readonly a: number; readonly b: number; /** In the thing. */ readonly at: Vector3Tuple; /** A factor. */ readonly strength: number }
/** A break since the last update. */
export interface Broke {
  readonly thing: Thing;
  /** The tag of its body. */
  readonly tag: number;
  /** The material of its body, not of the shapes of its pieces. */
  readonly material: string;
  readonly at: Vector3Tuple;
  /** Impulse in newton seconds. 0 when it broke under its own weight. */
  readonly impulse: number;
  /** Number of pieces that came loose. */
  readonly pieces: number;
  /** True for the first break of the thing. */
  readonly first: boolean;
}
/** Options of {@link World.character}. */
export interface CharacterOptions extends Input<CharacterSettings> {
  /** Position of the feet. */
  readonly position?: Vec3;
}
export interface WaterOptions extends Input<WaterSettings> {
  /** Height of the surface above the top at this place and time. Draw the same waves at {@link Water.seconds}. It is called often in each step and must be deterministic. */
  readonly waves?: (x: number, z: number, seconds: number) => number;
}
/** A body crossed the surface since the last update. */
export interface Splash { readonly body: Body; readonly tag: number; readonly at: Vector3Tuple; /** Metres a second towards the surface. */ readonly speed: number; /** Or it came out. */ readonly entered: boolean }

/** Options of {@link World.draw}. */
export interface PictureOptions extends Input<Picture> {
  /** A body to draw in white, with its type and state as text. */
  readonly chosen?: Body | null;
  /** The group in `renderer.debug`. @defaultValue 'physics' */
  readonly channel?: string;
}

/** The properties of a scene object that this module reads and writes. A copy from `renderer.spawn` is one. */
export interface Drawn {
  readonly model: { triangles(): Float32Array };
  position: Vec3;
  rotation: Quat;
  scale: Vec3 | number;
  visible: boolean;
  readonly alive: boolean;
  teleport(): unknown;
  remove(): void;
}
/** The same for a character with joints and clips. */
export interface Animated {
  readonly model: { readonly name: string; readonly clips: readonly { readonly name: string }[]; skeleton(): Uint8Array };
  position: Vec3;
  rotation: Quat;
  scale: Vec3 | number;
  pose(joints: Float32Array, weights?: Float32Array): unknown;
}
export interface RagdollOptions extends Input<RagdollSettings> {
  /** The body of its character. The limbs do not collide with it. */
  readonly owner?: Body | null;
  /** Changed limbs from {@link World.ragdollParts}. */
  readonly parts?: readonly Input<RagdollPart>[];
}

type Three = [x: number, y: number, z: number];
type Six = [...Three, a: number, b: number, c: number];
interface Owned { delete(): void }
/** @internal The methods in native/physics.cpp. bindings.test.mjs compares the names. */
export interface NativeForm extends Owned {
  solid(): boolean;
  volume(): number;
  triangles(): number;
  room(): number;
  scaled(...by: Three): NativeForm;
  moved(place: number): NativeForm;
  balanced(...centre: Three): NativeForm;
}
/** @internal */
export interface NativeSpace extends Owned {
  add(form: NativeForm, place: number): number;
  queue(first: boolean, form: NativeForm, place: number): void;
  addQueued(): number;
  remove(body: number): boolean;
  removeAll(bodies: number, count: number): number;
  alive(body: number): boolean;
  where(body: number, exact: boolean): number;
  state(body: number): number;
  velocityAt(body: number, ...at: Three): number;
  shape(body: number): NativeForm;
  place(body: number, place: number): boolean;
  drive(body: number, place: number): boolean;
  push(body: number, x: number, y: number, z: number, there: boolean, ...at: Three): boolean;
  force(body: number, x: number, y: number, z: number, there: boolean, ...at: Three): boolean;
  torque(body: number, ...by: Three): boolean;
  velocity(body: number, ...value: Three): boolean;
  spin(body: number, ...value: Three): boolean;
  belt(body: number, ...value: Three): boolean;
  weight(body: number, factor: number): boolean;
  layer(body: number, id: number): boolean;
  material(body: number, id: number): boolean;
  motion(body: number, motion: number): boolean;
  reshape(body: number, form: NativeForm): boolean;
  wake(body: number): boolean;
  sleep(body: number): boolean;
  ignore(a: number, b: number, on: boolean): boolean;
  wakeAll(...box: Six): void;
  blast(x: number, y: number, z: number, radius: number, impulse: number, ignored: number): number;
  setGravity(...value: Three): void;
  gravity(): number;
  shift(...by: Three): void;
  origin(): number;
  update(seconds: number, each: ((tick: number) => void) | null): number;
  step(): void;
  tick(): number;
  steps(): number;
  save(): NativeSaved;
  load(save: NativeSaved, shape: ((tag: number) => NativeForm | null) | null): boolean;
  bodies(): number;
  moved(): number;
  contacts(): number;
  visits(): number;
  broken(): number;
  near(body: number, inside: boolean): number;
  ray(x: number, y: number, z: number, a: number, b: number, c: number, ignored: number): number;
  through(x: number, y: number, z: number, a: number, b: number, c: number, ignored: number): number;
  sweep(form: NativeForm, from: number, a: number, b: number, c: number, ignored: number): number;
  overlap(form: NativeForm, place: number, ignored: number): number;
  join(kind: number, a: number, b: number): number;
  part(joint: number): boolean;
  joined(joint: number): boolean;
  jointTag(joint: number): number;
  value(joint: number): number;
  motor(joint: number, speed: number, most: number): boolean;
  aim(joint: number, value: number, most: number): boolean;
  hold(joint: number, x: number, y: number, z: number, w: number, most: number): boolean;
  watch(contacts: boolean, questions: boolean): void;
  draw(chosen: number): number;
  stats(): number;
  problems(): number;
  problem(index: number): string;
}
/** @internal */
export interface NativeWalker extends Owned {
  move(...velocity: Three): void;
  jump(height: number): void;
  cut(): void;
  crouch(on: boolean): void;
  fly(on: boolean): void;
  push(...impulse: Three): void;
  place(...feet: Three): void;
  change(): void;
  state(): number;
  draw(): number;
}
/** @internal */
export interface NativeCar extends Owned {
  drive(throttle: number, steer: number, brake: number, handbrake: number): void;
  shift(gear: number): void;
  automatic(): void;
  right(): void;
  change(): void;
  state(): number;
  wheels(): number;
  draw(): number;
}
/** @internal */
export interface NativeCrack extends Owned {
  pieces(): number;
  bonds(): number;
  whole(): NativeForm;
}
/** @internal */
export interface NativeFragile extends Owned {
  add(cracks: NativeCrack, place: number): number;
  remove(thing: number): boolean;
  update(seconds: number): void;
  hit(body: number, ...blow: Six): boolean;
  blast(x: number, y: number, z: number, radius: number, impulse: number, ignored: number): number;
  broke(): number;
  alive(thing: number): boolean;
  whole(thing: number): boolean;
  body(thing: number, piece: number): number;
  where(thing: number, piece: number): number;
  part(body: number): number;
  loose(): number;
  save(): Uint8Array;
  load(save: NativeSaved, at: number, size: number, shape: ((tag: number) => NativeForm | null) | null): boolean;
  know(cracks: NativeCrack): void;
  draw(): number;
}
/** @internal */
export interface NativePool extends Owned {
  level(height: number): void;
  flow(...velocity: Three): void;
  surface(...at: Three): number;
  depth(...at: Three): number;
  seconds(): number;
  splashes(): number;
  inside(): number;
  draw(): number;
}
/** @internal */
export interface NativeBones extends Owned {
  bones(): number;
  morphs(): number;
  parts(): number;
}
/** @internal */
export interface NativeDoll extends Owned {
  play(clip: number, loop: boolean, fade: number): boolean;
  seek(seconds: number): boolean;
  pose(joints: number, count: number, weights: number, morphs: number): boolean;
  place(place: number): void;
  limp(muscles: number, seconds: number): void;
  hit(body: number, x: number, y: number, z: number, a: number, b: number, c: number, seconds: number): boolean;
  push(...impulse: Three): void;
  rise(seconds: number): number;
  update(seconds: number): void;
  state(): number;
  locals(): number;
  weights(): number;
  bodies(): number;
  part(body: number): number;
  save(): Uint8Array;
  load(at: number, size: number): boolean;
}
interface NativeSaved extends Owned { bytes(): Uint8Array }
interface Module extends DeskModule {
  Space: new (materials: number, layers: number, ignores: number) => NativeSpace;
  Walker: new (space: NativeSpace, ...feet: Three) => NativeWalker;
  Car: new (space: NativeSpace, body: number) => NativeCar;
  Crack: new (forms: readonly NativeForm[], places: number, held: number, gap: number, bonds: number, count: number) => NativeCrack;
  Fragile: new (space: NativeSpace, most: number) => NativeFragile;
  Pool: new (space: NativeSpace, waves: ((x: number, z: number, seconds: number) => number) | null) => NativePool;
  Bones: new (at: number, size: number) => NativeBones;
  Doll: new (space: NativeSpace, bones: NativeBones, place: number, owner: number) => NativeDoll;
  simple(kind: number, a: number, b: number, c: number, material: number): NativeForm;
  hull(points: number, count: number, material: number): NativeForm;
  mesh(points: number, count: number, indices: number, corners: number, materials: number, faces: number): NativeForm;
  heights(samples: number, columns: number, rows: number, spacing: number, materials: number, squares: number): NativeForm;
  compound(forms: readonly NativeForm[], places: number): NativeForm;
  saved(at: number, size: number): NativeSaved;
  partAt(index: number): number;
  sheetWords(index: number): string;
}

const what = 'Physics', joints: readonly (keyof Joints)[] = ['weld', 'pin', 'hinge', 'slider', 'rope', 'limb']; // As native/physics.cpp counts them.
const none: Three = [0, 0, 0], upright: Vector4Tuple = [0, 0, 0, 1];
const three = (value: Vec3, name: string): Three => components(value, 3, name) as Three;
const number = (value: number, name: string): number => (typeof value === 'number' && !Number.isNaN(value) ? value : fail('option', `${name} takes a number, not ${String(value)}`));
const points = (value: Points, name: string): Float32Array => {
  const out = value instanceof Float32Array ? value : Float32Array.from(value ?? []);
  return out.length % 3 || !out.length ? fail('option', `${name} takes three numbers for each point, and got ${out.length}`) : out;
};
const scaleOf = (scale: Vec3 | number | undefined, name: string): Three => (scale === undefined ? [1, 1, 1] : typeof scale === 'number' ? [scale, scale, scale] : three(scale, `${name}.scale`));
/** Struct Placed of native/rows.hpp. */
const placed = ({ position, rotation }: Pose, scale: Vector3Tuple = [1, 1, 1]): Float32Array => Float32Array.of(...position, ...rotation, ...scale);
const placeOf = (place: Place | undefined, name: string): Float32Array => placed(poseOf(place, name));

/** Frees objects of the module after the script has dropped them. */
const forgotten = new FinalizationRegistry<Owned>((own) => own.delete());
const desks = new Map<string, Promise<Desk<Module>>>();

/**
 * Make an empty world. Add bodies to it and call `update(seconds)` once a frame. It also works in a worker.
 *
 * Wrong settings throw where they are given and say what to change. Nothing throws while the game plays: a call on a body
 * that is gone returns false and does nothing.
 */
export async function createWorld(options: WorldOptions = {}): Promise<World> {
  if (typeof document === 'undefined' && !('WorkerGlobalScope' in globalThis)) fail('unsupported', 'Physics runs in a browser. Call createWorld there, not on a server');
  const { assetBase, ...settings } = options, url = locate('raysynapse-physics.wasm', () => new URL('./raysynapse-physics.wasm', import.meta.url), assetBase);
  const desk = await once(desks, url, async () => {
    const [{ default: create }, code] = await Promise.all([import('./raysynapse-physics.js'), compile(url)]);
    return new Desk(await start<Module>(create, code), structs, enums);
  });
  return new World(desk, settings);
}

/** The numbers of materials or layers by name. */
class Names {
  readonly ids = new Map<string, number>();
  readonly #texts = new Map<number, string>();
  readonly #kind: string;
  constructor(kind: string, most: number, list: readonly { readonly name: string; readonly id?: number }[]) {
    this.#kind = kind;
    list.forEach(({ name, id = name === 'default' ? 0 : list[0]!.name === 'default' ? list.findIndex((one) => one.name === name) : list.findIndex((one) => one.name === name) + 1 }) => {
      if (typeof name !== 'string' || !name) fail('option', `Every ${kind} of createWorld needs a name`);
      if (!Number.isInteger(id) || id < (name === 'default' ? 0 : 1) || id > most) fail('option', `The ${kind} ${name} needs an id from 1 to ${most}, not ${id}`);
      if (this.ids.has(name) || this.#texts.has(id)) fail('option', this.ids.has(name) ? `createWorld has two of the ${kind} ${name}` : `The ${kind}s ${this.#texts.get(id)} and ${name} have the same id ${id}`);
      this.ids.set(name, id), this.#texts.set(id, name);
    });
    if (!this.ids.has('default')) this.ids.set('default', 0), this.#texts.set(0, 'default');
  }
  number(name: unknown, path: string): number {
    return this.ids.get(name as string) ?? fail('option', `${path} names the ${this.#kind} ${String(name)}, which createWorld was not given.${typeof name === 'string' ? nearest(name, this.ids.keys()) : ''}`);
  }
  name(id: number): string { return this.#texts.get(id) ?? 'default'; }
}

/** What the objects of a world need of it. */
interface Inside {
  readonly desk: Desk<Module>;
  readonly world: World;
  /** One call into the module. */
  run<T>(call: (space: NativeSpace) => T): T;
  lend<T>(arrays: readonly (ArrayBufferView | null)[], call: (space: NativeSpace, ...at: number[]) => T): T;
  give(struct: string, input: unknown, path: string): void;
  giveList(of: string, items: unknown, path: string): void;
  /** Rows of doubles that a call answered with. */
  row(at: number, count: number): Float64Array;
  rows<T>(at: number, columns: number, read: (n: Float64Array) => T): T[];
  body(key: number): Body;
  joint(key: number): Joint;
  material(id: number): string;
  layer(name: string, path: string): number;
  materialId(name: string, path: string): number;
  form<T>(shape: ShapeInput, path: string, use: (form: NativeForm) => T): T;
  forms<T>(shapes: readonly ShapeInput[], path: string, use: (forms: readonly NativeForm[]) => T): T;
  wrap(form: NativeForm): Shape;
  /** For a load: a function that gives the module a shape for a tag. */
  shapes<T>(shape: ((tag: number) => ShapeInput | null | undefined) | undefined, use: (ask: ((tag: number) => NativeForm | null) | null) => T): T;
  ask(question: Question | undefined, path: string): number;
  /** Draw with a call that asks for given<Picture>(). */
  draw(to: DebugTarget, options: PictureOptions | undefined, call: (space: NativeSpace, chosen: number) => number): void;
  changed(): void;
  ended(child: { dispose(): void }): void;
}
const triple = (n: Float64Array, at: number): Vector3Tuple => [n[at]!, n[at + 1]!, n[at + 2]!];
const quadruple = (n: Float64Array, at: number): Vector4Tuple => [n[at]!, n[at + 1]!, n[at + 2]!, n[at + 3]!];

/** A shape that is ready to use. Many bodies can share it. Make it with {@link World.shape}. */
export class Shape {
  readonly #inside: Inside;
  #form: NativeForm | null;
  /** @internal */
  constructor(inside: Inside, form: NativeForm) {
    this.#inside = inside, this.#form = form;
    forgotten.register(this, form, this);
  }
  /** Meshes and heights are surfaces without a volume. They are static or moved by the game, and never fall. */
  get solid(): boolean { return this._form.solid(); }
  /** Volume in cubic metres. 0 for a surface. */
  get volume(): number { return this._form.volume(); }
  /** Number of triangles of a mesh or of heights, or 0. */
  get triangles(): number { return this._form.triangles(); }
  /** Bounding box, relative to the origin of the body. */
  get minimum(): Vector3Tuple { return triple(this.#inside.row(this._form.room(), 6), 0); }
  get maximum(): Vector3Tuple { return triple(this.#inside.row(this._form.room(), 6), 3); }
  /** Balls, capsules and cylinders accept only scales that keep their round sides. */
  scaled(scale: Vec3 | number): Shape { return this.#inside.run(() => this.#inside.wrap(this._form.scaled(...scaleOf(scale, 'scaled')))); }
  moved(by: Place): Shape { return this.#inside.lend([placeOf(by, 'moved')], (_, at) => this.#inside.wrap(this._form.moved(at!))); }
  /** Returns the shape with this centre of mass, for example low in a ship or in the head of a hammer. */
  balanced(centre: Vec3): Shape { return this.#inside.run(() => this.#inside.wrap(this._form.balanced(...three(centre, 'balanced')))); }
  /** Free it now. Bodies that use it keep it. Otherwise it is freed after garbage collection. */
  dispose(): void {
    if (this.#form) forgotten.unregister(this), this.#form.delete();
    this.#form = null;
  }
  /** @internal */
  get _form(): NativeForm { return this.#form ?? fail('disposed', 'This shape was disposed. Make another one with world.shape()'); }
}

/** A dynamic, static or driven body in the world. Make it with {@link World.add}. */
export class Body {
  readonly #inside: Inside;
  /** Stays the same in a save. See {@link World.body}. */
  readonly key: number;
  /** Custom data. The library never reads it, and a save does not keep it. */
  userData: unknown;
  /** @internal */
  constructor(inside: Inside, key: number) { this.#inside = inside, this.key = key; }
  /** False after it was removed. Then its calls return false and do nothing. A load can bring it back. */
  get alive(): boolean { return this.#inside.run((space) => space.alive(this.key)); }

  /** Interpolated position for drawing, between the last two steps. */
  get position(): Vector3Tuple { return this.#where(false).position; }
  get rotation(): Vector4Tuple { return this.#where(false).rotation; }
  /** Position in the last step. */
  get exact(): Pose { return this.#where(true); }
  /** Velocity in metres a second. */
  get velocity(): Vector3Tuple { return triple(this.#facts(), 4); }
  set velocity(value: Vec3) { const at = three(value, 'velocity'); this.#inside.run((space) => space.velocity(this.key, ...at)); }
  /** Angular velocity in radians a second around each axis. */
  get spin(): Vector3Tuple { return triple(this.#facts(), 7); }
  set spin(value: Vec3) { const at = three(value, 'spin'); this.#inside.run((space) => space.spin(this.key, ...at)); }
  /** Velocity at a point of the body, given in world space. */
  velocityAt(point: Vec3): Vector3Tuple { const at = three(point, 'velocityAt'); return triple(this.#inside.row(this.#inside.run((space) => space.velocityAt(this.key, ...at)), 3), 0); }
  /** Centre of mass in world space. */
  get centre(): Vector3Tuple { return triple(this.#facts(), 10); }
  /** Mass in kilograms. 0 for a body that does not fall. */
  get mass(): number { return this.#facts()[1]!; }
  /** The tag of the body. */
  get tag(): number { return this.#facts()[2]!; }
  /** False while it sleeps. */
  get awake(): boolean { return this.#facts()[3] !== 0; }
  get motion(): Motion { return enums['Motion']![this.#facts()[0]!]![0] as Motion; }
  set motion(value: Motion) {
    const all = enums['Motion']!, found = all.find(([name]) => name === value) ?? fail('option', `motion takes ${all.map(([name]) => `'${name}'`).join(', ')}, not '${String(value)}'`);
    this.#inside.run((space) => space.motion(this.key, found[1]));
  }
  /** Null when it is gone. */
  get shape(): Shape | null { return this.alive ? this.#inside.run((space) => this.#inside.wrap(space.shape(this.key))) : null; }
  set shape(value: ShapeInput) { this.#inside.form(value, 'shape', (form) => this.#inside.run((space) => space.reshape(this.key, form))); }

  /** Move it there without a sweep: nothing on the way is hit. Omitted values stay. */
  place(place: Place): boolean { return this.#inside.lend([this.#to(place, 'place')], (space, at) => space.place(this.key, at!)); }
  /** Move a driven body there within the next step. It pushes bodies in the way and carries those that stand on it. */
  drive(place: Place): boolean { return this.#inside.lend([this.#to(place, 'drive')], (space, at) => space.drive(this.key, at!)); }
  /** Impulse in newton seconds, applied at the centre of mass or at a point in the world. For kicks and explosions. */
  push(impulse: Vec3, at?: Vec3): boolean { return this.#act('push', impulse, at); }
  /** Force in newtons during the next step. Call it before each step, for example for wind or a rocket. */
  force(newtons: Vec3, at?: Vec3): boolean { return this.#act('force', newtons, at); }
  /** Torque in newton metres, during the next step. */
  torque(newtonMetres: Vec3): boolean { const by = three(newtonMetres, 'torque'); return this.#inside.run((space) => space.torque(this.key, ...by)); }
  /** Gravity factor of this body. 0 floats. */
  gravity(factor: number): boolean { return this.#inside.run((space) => space.weight(this.key, number(factor, 'gravity'))); }
  layer(name: string): boolean { return this.#inside.run((space) => space.layer(this.key, this.#inside.layer(name, 'layer'))); }
  material(name: string): boolean { return this.#inside.run((space) => space.material(this.key, this.#inside.materialId(name, 'material'))); }
  /** The speed of its surface, for conveyor belts. */
  belt(velocity: Vec3): boolean { const by = three(velocity, 'belt'); return this.#inside.run((space) => space.belt(this.key, ...by)); }
  wake(): boolean { return this.#inside.run((space) => space.wake(this.key)); }
  sleep(): boolean { return this.#inside.run((space) => space.sleep(this.key)); }
  /** Disable or enable collision with another body, such as a grenade and its thrower. Each `true` needs a `false`. A joint does it by itself. */
  ignore(other: Body, on = true): boolean { return this.#inside.run((space) => space.ignore(this.key, other.key, on)); }
  /** Bodies inside this trigger. */
  inside(): Body[] { return this.#near(true); }
  /** Bodies in contact with it. */
  touching(): Body[] { return this.#near(false); }
  /** Remove it from the world, with its joints. Bodies that rested on it wake up. */
  remove(): boolean { return this.#inside.run((space) => space.remove(this.key)); }

  #act(name: 'push' | 'force', by: Vec3, at: Vec3 | undefined): boolean {
    const way = three(by, name), there = at === undefined ? none : three(at, `${name}: at`);
    return this.#inside.run((space) => space[name](this.key, ...way, at !== undefined, ...there));
  }
  #to(place: Place, name: string): Float32Array {
    if (place.position !== undefined && place.rotation !== undefined) return placeOf(place, name);
    const now = this.#where(true);
    return placeOf({ position: place.position ?? now.position, rotation: place.rotation ?? now.rotation }, name);
  }
  #where(exact: boolean): Pose {
    const n = this.#inside.row(this.#inside.run((space) => space.where(this.key, exact)), 7);
    return { position: triple(n, 0), rotation: quadruple(n, 3) };
  }
  #facts(): Float64Array { return this.#inside.row(this.#inside.run((space) => space.state(this.key)), 13); }
  #near(inside: boolean): Body[] { return this.#inside.rows(this.#inside.run((space) => space.near(this.key, inside)), 1, (n) => this.#inside.body(n[0]!)); }
}

/** Connects two bodies, or one body to the world. Make it with {@link World.join}. */
export class Joint {
  readonly #inside: Inside;
  /** Stays the same in a save. See {@link World.joint}. */
  readonly key: number;
  /** Custom data. The library never reads it, and a save does not keep it. */
  userData: unknown;
  /** @internal */
  constructor(inside: Inside, key: number) { this.#inside = inside, this.key = key; }
  /** False after it broke or was removed. */
  get alive(): boolean { return this.#inside.run((space) => space.joined(this.key)); }
  /** The tag of the joint. */
  get tag(): number { return this.#inside.run((space) => space.jointTag(this.key)); }
  /** Current value from the initial pose: radians for a hinge, metres for a slider. */
  get value(): number { return this.#inside.run((space) => space.value(this.key)); }
  /** Drive a hinge or a slider at this speed, with at most this torque or force. 0 of it turns the motor off. */
  motor(speed: number, most: number): boolean { return this.#inside.run((space) => space.motor(this.key, number(speed, 'motor: speed'), number(most, 'motor: most'))); }
  /** Drive to a value and hold it, as a spring does. For a limb it is a rotation of `b` relative to `a`. With `most` 0 the motor is off. */
  aim(value: number | Quat, most: number, spring?: Input<Spring>): boolean {
    this.#inside.give('Spring', { speed: typeof value === 'number' ? 2 : 4, damping: 1, ...spring }, 'aim: spring');
    if (typeof value === 'number') return this.#inside.run((space) => space.aim(this.key, value, number(most, 'aim: most')));
    const [x, y, z, w] = poseOf({ rotation: value }, 'aim').rotation;
    return this.#inside.run((space) => space.hold(this.key, x, y, z, w, number(most, 'aim: most')));
  }
  remove(): boolean { return this.#inside.run((space) => space.part(this.key)); }
}

/** The complete simulation state of a world at one moment. Make it with {@link World.save}. */
export class Save {
  readonly #save: NativeSaved;
  /** @internal */
  constructor(save: NativeSaved) {
    this.#save = save;
    forgotten.register(this, save);
  }
  /** For a file. The same bytes as a C++ game writes. Shapes are not in them. */
  bytes(): Uint8Array { return this.#save.bytes(); }
  /** @internal */
  get _save(): NativeSaved { return this.#save; }
}

/**
 * A rigid body simulation. Metres, kilograms, seconds and radians, with y up. It advances in fixed steps at any frame
 * rate, and positions for drawing are interpolated between steps. Make it with {@link createWorld}.
 */
export class World {
  readonly #desk: Desk<Module>;
  readonly #inside: Inside;
  readonly #materials: Names;
  readonly #layers: Names;
  readonly #bodies = new Map<number, Body | WeakRef<Body>>();
  readonly #joints = new Map<number, WeakRef<Joint>>();
  readonly #children = new Set<{ dispose(): void }>();
  readonly #names = {
    numberOf: (of: string, name: unknown, path: string) => (of === 'material' ? this.#materials : this.#layers).number(name, path),
    nameOf: (of: string, id: number) => (of === 'material' ? this.#materials : this.#layers).name(id),
  };
  #space: NativeSpace | null;
  #events: { moved?: readonly Moved[]; contacts?: readonly Contact[]; visits?: readonly Visit[]; broken?: readonly Joint[] } = {};
  #told = 0; // Problems already reported on the console.
  /** Length of one step in seconds. */
  readonly tick: number;
  /** @internal */
  constructor(desk: Desk<Module>, { materials = [], layers = [], ...settings }: Omit<WorldOptions, 'assetBase'>) {
    this.#desk = desk;
    this.#materials = new Names('material', 4095, materials), this.#layers = new Names('layer', 31, layers);
    const named = layers.some((layer) => layer.name === 'default') ? layers : [{ name: 'default' }, ...layers];
    const through = named.map(({ name, ignores = [] }: LayerOptions) => ignores.reduce((bits, other) => bits | (1 << this.#layers.number(other, `The layer ${name}`)), 0));
    this.#space = null;
    this.#inside = this.#open();
    this.#inside.give('Settings', settings, 'createWorld');
    this.#inside.giveList('Material', materials.map(({ id: _, ...one }) => one), 'createWorld.materials');
    this.#inside.giveList('Layer', named.map(({ name }) => ({ name })), 'createWorld.layers');
    const ids = (names: Names, list: readonly { readonly name: string }[]): Uint32Array => Uint32Array.from(list, ({ name }) => names.ids.get(name)!);
    this.#space = guard(desk.module, what, () => lend(desk.module, [ids(this.#materials, materials), ids(this.#layers, named), Uint32Array.from(through)], (a, b, c) => new desk.module.Space(a!, b!, c!)));
    this.tick = this.#space.tick();
  }

  // ---- Bodies ----
  /** Create a shape, to share between bodies or to inspect. Hulls and meshes take some time to build. */
  shape(shape: ShapeInput): Shape { return shape instanceof Shape ? shape : this.#inside.run(() => this.#inside.wrap(this.#form(shape, 'shape'))); }
  add(shape: ShapeInput, options?: BodyOptions): Body {
    return this.#inside.form(shape, 'add', (form) => this.#body(this.#inside.lend([this.#give(options)], (space, at) => space.add(form, at!))));
  }
  /** Add many bodies at once, for example for a part of a level. Faster than one by one, and queries stay fast. When one is invalid or there is no room, none is added. */
  addAll(bodies: readonly (BodyOptions & { readonly shape: ShapeInput })[]): Body[] {
    if (!bodies.length) return [];
    return this.#inside.forms(bodies.map((one) => one.shape), 'addAll', (forms) => {
      bodies.forEach(({ shape: _, ...options }, i) => {
        let place: Float32Array;
        try { place = this.#give(options, 'addAll'); } catch { place = this.#give(options, `addAll[${i}]`); } // Repeats the check to throw with the index in the message.
        this.#inside.lend([place], (space, at) => space.queue(i === 0, forms[i]!, at!));
      });
      return this.#keys(this.#inside.run((space) => space.addQueued()));
    });
  }
  /** Returns the number of bodies removed. */
  removeAll(bodies: readonly Body[]): number { return this.#inside.lend([Float64Array.from(bodies, (body) => body.key)], (space, at) => space.removeAll(at!, bodies.length)); }
  /** All bodies. After a load, identify them by their tags. */
  get bodies(): Body[] { return this.#keys(this.#inside.run((space) => space.bodies())); }
  /** Look a body up by its key from a save. */
  body(key: number): Body { return this.#body(key); }
  joint(key: number): Joint { return this.#joint(key); }

  /** Wake all bodies in this box. */
  wake(minimum: Vec3, maximum: Vec3): void { const box = [...three(minimum, 'wake: minimum'), ...three(maximum, 'wake: maximum')] as unknown as Six; this.#inside.run((space) => space.wakeAll(...box)); }
  /**
   * Radial impulse on every body within `radius`. At the centre it is `impulse` newton seconds for each square metre
   * that faces it, so small bodies are not thrown faster than large ones. Returns the number of bodies moved.
   */
  blast(at: Vec3, radius: number, impulse: number, question?: Question): number {
    const where = three(at, 'blast'), ignored = this.#inside.ask(question, 'blast');
    return this.#inside.run((space) => space.blast(...where, number(radius, 'blast: radius'), number(impulse, 'blast: impulse'), ignored));
  }
  get gravity(): Vector3Tuple { return triple(this.#inside.row(this.#inside.run((space) => space.gravity()), 3), 0); }
  set gravity(value: Vec3) { const by = three(value, 'gravity'); this.#inside.run((space) => space.setGravity(...by)); }
  /**
   * Add `by` to all positions in the world, without contacts or a change of velocity. Positions lose precision with the
   * distance from 0, so a very large world shifts from time to time to keep the player near it. Whole metres stay
   * exact. The camera, lights and other positions of the game have to move by the same amount.
   */
  shift(by: Vec3): void { const way = three(by, 'shift'); this.#inside.run((space) => space.shift(...way)); }
  /** Current position of the initial origin: the sum of all shifts. */
  get origin(): Vector3Tuple { return triple(this.#inside.row(this.#inside.run((space) => space.origin()), 3), 0); }

  // ---- Time ----
  /**
   * Call once a frame. Runs the fixed steps that are due, carries the remainder over and returns the number of steps.
   * `each` is called before every step with its length, for work that has to run in all of them, such as forces or a
   * character.
   */
  update(seconds: number, each?: (tick: number) => void): number {
    let failed: { readonly error: unknown } | undefined; // An error of `each`. Later calls are skipped, and it is thrown after the steps.
    const count = this.#inside.run((space) => space.update(seconds, each ? (tick) => {
      if (!failed) try { each(tick); } catch (error) { failed = { error }; }
    } : null));
    this.#inside.changed();
    if (failed) throw failed.error;
    return count;
  }
  /** Run one step, for a game with its own clock. */
  step(): void { this.#inside.run((space) => space.step()), this.#inside.changed(); }
  /** Number of steps since the world was created. */
  get steps(): number { return this.#inside.run((space) => space.steps()); }

  // ---- Save and go back ----
  /** Call it between two updates. After a load, the simulation continues exactly as after the save, given the same calls. */
  save(): Save { return this.#inside.run((space) => new Save(space.save())); }
  /**
   * Restore a save. Bodies and joints created since are removed, and removed ones return. Characters, vehicles and
   * ragdolls belong to the game: removed ones are not restored, and new characters have to be removed first. Bytes from
   * a file contain no shapes, so `shape` supplies the shape for the tag of a body that this world lacks. Returns false
   * for a damaged save or a missing shape. The world is then unchanged and {@link problems} has the reason.
   */
  load(save: Save | Uint8Array, shape?: (tag: number) => ShapeInput | null | undefined): boolean {
    const done = this.#inside.shapes(shape, (ask) => this.#saved(save, (saved) => this.#inside.run((space) => space.load(saved, ask))));
    this.#inside.changed();
    return done;
  }

  // ---- What happened since the last update ----
  /** Bodies that moved, for updating their models. See {@link Props}. */
  get moved(): readonly Moved[] { return (this.#events.moved ??= this.#list((space) => space.moved(), 9, (n) => ({ body: this.#body(n[0]!), position: triple(n, 1), rotation: quadruple(n, 4), placed: n[8] !== 0 }))); }
  /** Contacts, for sound and damage. */
  get contacts(): readonly Contact[] {
    return (this.#events.contacts ??= this.#list((space) => space.contacts(), 16, (n) => ({
      type: (['began', 'hit', 'ended'] as const)[n[0]!]!, a: this.#body(n[1]!), b: this.#body(n[2]!), tagA: n[3]!, tagB: n[4]!, materialA: this.#materials.name(n[5]!), materialB: this.#materials.name(n[6]!),
      at: triple(n, 7), normal: triple(n, 10), speed: n[13]!, slide: n[14]!, impulse: n[15]!,
    })));
  }
  /** Bodies that entered or left a trigger. */
  get visits(): readonly Visit[] { return (this.#events.visits ??= this.#list((space) => space.visits(), 3, (n) => ({ trigger: this.#body(n[0]!), body: this.#body(n[1]!), entered: n[2] !== 0 }))); }
  /** Joints that broke. */
  get broken(): readonly Joint[] { return (this.#events.broken ??= this.#list((space) => space.broken(), 1, (n) => this.#joint(n[0]!))); }

  // ---- Questions ----
  /** The first hit from `from`, or null. The length of the direction is the length of the ray. */
  ray(from: Vec3, way: Vec3, question?: Question): Hit | null {
    const line = [...three(from, 'ray: from'), ...three(way, 'ray: way')] as unknown as Six, ignored = this.#inside.ask(question, 'ray');
    return this.#hit(this.#inside.run((space) => space.ray(...line, ignored)));
  }
  /** All hits, the nearest first. */
  through(from: Vec3, way: Vec3, question?: Question): Hit[] {
    const line = [...three(from, 'through: from'), ...three(way, 'through: way')] as unknown as Six, ignored = this.#inside.ask(question, 'through');
    return this.#inside.rows(this.#inside.run((space) => space.through(...line, ignored)), 11, (n) => this.#met(n));
  }
  /** The first hit of a moving shape, for thick projectiles and for clearance tests. */
  sweep(shape: ShapeInput, from: Place, way: Vec3, question?: Question): Hit | null {
    const by = three(way, 'sweep: way');
    return this.#inside.form(shape, 'sweep', (form) => {
      const ignored = this.#inside.ask(question, 'sweep');
      return this.#hit(this.#inside.lend([placeOf(from, 'sweep: from')], (space, at) => space.sweep(form, at!, ...by, ignored)));
    });
  }
  /** Bodies that overlap this shape. */
  overlap(shape: ShapeInput, place?: Place, question?: Question): Body[] {
    return this.#inside.form(shape, 'overlap', (form) => {
      const ignored = this.#inside.ask(question, 'overlap');
      return this.#keys(this.#inside.lend([placeOf(place, 'overlap')], (space, at) => space.overlap(form, at!, ignored)));
    });
  }

  // ---- What moves in it ----
  /**
   * Connect two bodies. Without `b`, `a` is connected to the world. Positions and directions are in world space at the
   * time of the call. Null when a body was removed.
   */
  join<Kind extends keyof Joints>(a: Body, b: Body | null, kind: Kind, joint?: Input<Joints[Kind]>, settings?: Input<JointSettings>): Joint | null {
    const index = joints.indexOf(kind);
    if (index < 0) fail('option', `join takes ${joints.map((one) => `'${one}'`).join(', ')}, not '${String(kind)}'`);
    if (!a.alive || (b && !b.alive)) return null;
    this.#inside.give('JointSettings', settings, 'join: settings');
    if (index) this.#inside.give(kind[0]!.toUpperCase() + kind.slice(1), joint, `join: ${kind}`);
    const key = this.#inside.run((space) => space.join(index, a.key, b?.key ?? 0));
    return key ? this.#joint(key) : null;
  }
  /** Character controller with stairs, slopes, moving platforms and crouching. */
  character({ position, ...settings }: CharacterOptions = {}): Character {
    const feet = three(position ?? none, 'character: position');
    this.#inside.give('CharacterSettings', settings, 'character');
    return this.#child(new Character(this.#inside, this.#inside.run((space) => new this.#desk.module.Walker(space, ...feet)), settings));
  }
  /**
   * Add wheels, an engine, gears and brakes to a moving body. +z of the body is the front, +y is up and +x is left, as
   * in a glTF file. The game keeps ownership of the body.
   */
  vehicle(body: Body, options: Input<VehicleSettings>): Vehicle {
    this.#inside.give('VehicleSettings', options, 'vehicle');
    return this.#child(new Vehicle(this.#inside, this.#inside.run((space) => new this.#desk.module.Car(space, body.key)), body, options));
  }
  /**
   * The pieces of a breakable thing and their bonds: between pieces at most `gap` metres apart, or those in `bonds`.
   * Create it once for all copies of the thing.
   */
  cracks(pieces: readonly Piece[], { gap = 0.01, bonds }: { readonly gap?: number; readonly bonds?: readonly { readonly a: number; readonly b: number; readonly at?: Vec3; readonly strength?: number }[] } = {}): Cracks {
    const places = new Float32Array(pieces.length * 10), held = Uint32Array.from(pieces, (piece) => (piece.held ? 1 : 0));
    pieces.forEach((piece, i) => places.set(placeOf(piece, `cracks[${i}]`), i * 10));
    const own = bonds && Float64Array.from(bonds.flatMap(({ a, b, at = none, strength = 1 }, i) => [a, b, ...three(at, `cracks: bonds[${i}].at`), strength]));
    return this.#inside.forms(pieces.map((piece) => piece.shape), 'cracks', (forms) => this.#inside.lend([places, held, own ?? null], (_, at, fixed, joined) => new Cracks(this.#inside, new this.#desk.module.Crack(forms, at!, fixed!, gap, joined!, bonds?.length ?? 0))));
  }
  /** Breakable things such as walls, windows and crates. Above the maximum number of loose pieces, the oldest are removed. */
  breakables(most = 500): Breakables { return this.#child(new Breakables(this.#inside, this.#inside.run((space) => new this.#desk.module.Fragile(space, most)))); }
  /** A body of water with buoyancy, drag and a current. It is not drawn, so render a surface for it. */
  water({ waves, ...settings }: WaterOptions = {}): Water {
    this.#inside.give('WaterSettings', settings, 'water');
    return this.#child(new Water(this.#inside, this.#inside.run((space) => new this.#desk.module.Pool(space, waves ?? null))));
  }
  /** The default limbs of a ragdoll for this model, from its joints and clips. Edit them and pass them to {@link ragdoll}. Takes a few milliseconds. */
  ragdollParts(model: Animated['model']): RagdollPart[] {
    const count = this.#inside.run(() => this.#bones(model).parts());
    this.#desk.names = this.#names;
    return Array.from({ length: count }, (_, i) => copyOf(this.#desk, 'RagdollPart', this.#desk.module.partAt(i)) as RagdollPart);
  }
  /** An animated character that can flinch, fall as a ragdoll and get up again. It takes an animated copy from `renderer.spawn`. */
  ragdoll(object: Animated, { owner, parts, ...settings }: RagdollOptions = {}): Ragdoll {
    const bones = this.#bones(object.model);
    if (parts) this.#inside.giveList('RagdollPart', parts, 'ragdoll: parts');
    else this.#inside.run(() => bones.parts());
    this.#inside.give('RagdollSettings', settings, 'ragdoll');
    const at = placed(poseOf(object, 'ragdoll'), scaleOf(object.scale, 'ragdoll'));
    return this.#child(new Ragdoll(this.#inside, this.#inside.lend([at], (space, place) => new this.#desk.module.Doll(space, bones, place!, owner?.key ?? 0)), object, bones.bones() * 10, bones.morphs()));
  }

  // ---- Look inside ----
  /** Record contacts and queries for {@link draw}. Off by default. */
  watch(contacts: boolean, questions = false): void { this.#inside.run((space) => space.watch(contacts, questions)); }
  /** Draw shapes, contacts, joints and queries with `renderer.debug`. Call it once a frame, after `update`. Contacts and queries need {@link watch}. */
  draw(to: DebugTarget, options?: PictureOptions): void { this.#inside.draw(to, options, (space, chosen) => space.draw(chosen)); }
  get stats(): Stats { return copyOf(this.#desk, 'Stats', this.#inside.run((space) => space.stats())) as Stats; }
  /** Runtime problems, each reported once. The console shows them too. */
  get problems(): readonly string[] { return this.#inside.run((space) => Array.from({ length: space.problems() }, (_, i) => space.problem(i))); }
  /** Dispose the world with its characters, vehicles and other parts. */
  dispose(): void {
    for (const child of [...this.#children]) child.dispose();
    this.#space?.delete();
    this.#space = null;
    this.#bodies.clear(), this.#joints.clear(), this.#events = {};
  }

  #open(): Inside {
    const desk = this.#desk, { module } = desk;
    const alive = (): NativeSpace => this.#space ?? fail('disposed', 'This world was disposed. Make another one with createWorld');
    const forms = <T>(shapes: readonly ShapeInput[], path: string, use: (forms: readonly NativeForm[]) => T): T => {
      const own: NativeForm[] = [];
      try {
        return use(shapes.map((shape, i) => {
          if (shape instanceof Shape) return shape._form;
          const made = this.#form(shape, shapes.length > 1 ? `${path}[${i}]` : path);
          own.push(made);
          return made;
        }));
      } finally {
        for (const form of own) form.delete();
      }
    };
    const inside: Inside = {
      desk, world: this, forms,
      run: (call) => { const space = alive(); return guard(module, what, () => call(space)); },
      lend: (arrays, call) => inside.run((space) => lend(module, arrays, (...at) => call(space, ...at))),
      give: (struct, input, path) => { desk.names = this.#names, desk.give(struct, input, path); },
      giveList: (of, items, path) => { desk.names = this.#names, desk.giveList(of, items, path); },
      row: (at, count) => desk.memory.HEAPF64.subarray(at >> 3, (at >> 3) + count),
      rows: (at, columns, read) => {
        const n = desk.memory.HEAPF64, first = (at >> 3) + 1, count = n[first - 1]!, all = n.slice(first, first + count * columns); // Reading a row can call the module again and invalidate the view.
        return Array.from({ length: count }, (_, i) => read(all.subarray(i * columns, (i + 1) * columns)));
      },
      body: (key) => this.#body(key), joint: (key) => this.#joint(key),
      material: (id) => this.#materials.name(id),
      layer: (name, path) => this.#layers.number(name, path), materialId: (name, path) => this.#materials.number(name, path),
      form: (shape, path, use) => forms([shape], path, ([form]) => use(form!)),
      wrap: (form) => new Shape(inside, form),
      shapes: (shape, use) => {
        const own: NativeForm[] = [];
        let failed: { readonly error: unknown } | undefined;
        try {
          return use(shape ? (tag) => {
            try {
              const one = failed ? null : shape(tag);
              if (!one) return null;
              if (one instanceof Shape) return one._form;
              own.push(this.#form(one, `load: the shape for ${tag}`));
              return own.at(-1)!;
            } catch (error) {
              failed = { error };
              return null;
            }
          } : null);
        } finally {
          for (const form of own) form.delete();
          if (failed) throw failed.error;
        }
      },
      ask: (question, path) => {
        const { ignore, ...rest } = question ?? {};
        inside.give('Filter', rest, path);
        return ignore?.key ?? 0;
      },
      draw: (to, { chosen, channel = 'physics', ...picture } = {}, call) => {
        inside.give('Picture', { eye: to.eye, ...picture }, 'draw');
        inside.run((space) => show(to, module, call(space, chosen?.key ?? 0), channel));
      },
      changed: () => {
        this.#events = {};
        this.#tell();
        if (this.#bodies.size > 2 * this.#kept + 1024) this.#sweep();
      },
      ended: (child) => this.#children.delete(child),
    };
    return inside;
  }
  #kept = 0; // Number of live bodies at the last sweep.
  /** Handles of removed bodies are weak. A body restored by a load gets the same object again. */
  #sweep(): void {
    this.#kept = 0;
    for (const [key, one] of this.#bodies) {
      if (one instanceof WeakRef) { if (!one.deref()) this.#bodies.delete(key); }
      else if (one.alive) ++this.#kept;
      else this.#bodies.set(key, new WeakRef(one));
    }
    for (const [key, one] of this.#joints) if (!one.deref()) this.#joints.delete(key);
  }
  #body(key: number): Body {
    const known = this.#bodies.get(key), found = known instanceof WeakRef ? known.deref() : known;
    if (found && found === known) return found;
    const body = found ?? new Body(this.#inside, key);
    this.#bodies.set(key, body);
    return body;
  }
  #joint(key: number): Joint {
    let joint = this.#joints.get(key)?.deref();
    if (!joint) this.#joints.set(key, new WeakRef((joint = new Joint(this.#inside, key))));
    return joint;
  }
  #child<T extends { dispose(): void }>(child: T): T { this.#children.add(child); return child; }
  #keys(at: number): Body[] { return this.#inside.rows(at, 1, (n) => this.#body(n[0]!)); }
  #list<T>(call: (space: NativeSpace) => number, columns: number, read: (n: Float64Array) => T): readonly T[] { return Object.freeze(this.#inside.rows(this.#inside.run(call), columns, read)); }
  #hit(at: number): Hit | null { return at ? this.#met(this.#inside.row(at, 11).slice()) : null; }
  #met(n: Float64Array): Hit { return { body: this.#body(n[0]!), tag: n[1]!, distance: n[2]!, at: triple(n, 3), normal: triple(n, 6), material: this.#materials.name(n[9]!), part: n[10]! }; }
  #saved<T>(save: Save | Uint8Array, use: (saved: NativeSaved) => T): T {
    if (save instanceof Save) return use(save._save);
    const made = this.#inside.lend([save], (_, at) => this.#desk.module.saved(at!, save.length));
    try { return use(made); } finally { made.delete(); }
  }
  /** @internal For {@link Breakables.load}. */
  _load<T>(save: Save | Uint8Array, use: (saved: NativeSaved) => T): T { return this.#saved(save, use); }
  /** @internal The options of a body, and its place. */
  _give(options: BodyOptions | undefined, path: string): Float32Array { return this.#give(options, path); }
  #give(options: BodyOptions | undefined, path = 'add'): Float32Array {
    const { position, rotation, ...settings } = options ?? {};
    this.#inside.give('BodySettings', settings, path);
    return placeOf({ ...(position !== undefined && { position }), ...(rotation !== undefined && { rotation }) }, path);
  }
  #tell(): void {
    const all = this.#inside.run((space) => space.problems());
    for (; this.#told < all; ++this.#told) console.warn('raysynapse/physics:', this.#inside.run((space) => space.problem(this.#told)));
  }
  readonly #skeletons = new WeakMap<object, NativeBones>();
  #bones(model: Animated['model']): NativeBones {
    let bones = this.#skeletons.get(model);
    if (!bones) {
      const bytes = model.skeleton();
      bones = this.#inside.lend([bytes], (_, at) => new this.#desk.module.Bones(at!, bytes.length));
      this.#skeletons.set(model, bones), forgotten.register(model, bones);
    }
    return bones;
  }
  #form(input: Exclude<ShapeInput, Shape>, path: string): NativeForm {
    if (!input || typeof input !== 'object') return fail('option', `${path} takes a shape, such as { box: [1, 1, 1] }, not ${String(input)}`);
    const { module } = this.#desk, { material, scale, position, rotation, balance } = input;
    const made = material === undefined ? -1 : this.#materials.number(material, path), size = (value: number, name: string): number => number(value, `${path}: ${name}`);
    const each = (names: readonly string[] | undefined, of: ArrayLike<number> | undefined): Uint32Array | null => {
      if (!names) return null;
      const ids = names.map((name) => this.#materials.number(name, `${path}: materials`));
      return of ? Uint32Array.from(of, (i) => ids[i] ?? fail('option', `${path}: of has the number ${i}, and there are ${ids.length} materials`)) : Uint32Array.from(ids);
    };
    const begin = (): NativeForm => {
      if ('box' in input) return module.simple(0, ...three(input.box, `${path}: box`), made);
      if ('ball' in input) return module.simple(1, size(input.ball, 'ball'), 0, 0, made);
      if ('capsule' in input) return module.simple(2, size(input.capsule.height, 'capsule.height'), size(input.capsule.radius, 'capsule.radius'), 0, made);
      if ('hull' in input) { const all = points(input.hull, `${path}: hull`); return lend(module, [all], (from) => module.hull(from!, all.length / 3, made)); }
      if ('mesh' in input) {
        const all = points(input.mesh, `${path}: mesh`), order = !input.indices ? null : input.indices instanceof Uint32Array ? input.indices : Uint32Array.from(input.indices), faces = (order ?? all).length / (order ? 3 : 9);
        const own = each(input.materials, input.of) ?? (made < 0 ? null : new Uint32Array(faces).fill(made));
        return lend(module, [all, order, own], (from, indices, ids) => module.mesh(from!, all.length / 3, indices!, order?.length ?? 0, ids!, own?.length ?? 0));
      }
      if ('heights' in input) {
        const { heights, columns, rows, spacing } = input, all = heights instanceof Float32Array ? heights : Float32Array.from(heights);
        if (all.length !== columns * rows) return fail('option', `${path}: heights has ${all.length} numbers, and ${columns} columns with ${rows} rows need ${columns * rows}`);
        const own = each(input.materials, input.of) ?? (made < 0 ? null : new Uint32Array((columns - 1) * (rows - 1)).fill(made));
        return lend(module, [all, own], (from, ids) => module.heights(from!, columns, rows, spacing, ids!, own?.length ?? 0));
      }
      if ('parts' in input) return this.#inside.forms(input.parts, `${path}: parts`, (forms) => lend(module, [Float32Array.from(input.parts.flatMap(() => [...placed({ position: none, rotation: upright })]))], (places) => module.compound(forms, places!)));
      if ('shape' in input) return input.shape instanceof Shape ? input.shape._form.scaled(1, 1, 1) : fail('option', `${path}: shape takes what world.shape made. Give other shapes by themselves, such as { box: [1, 1, 1] }`);
      if ('height' in input) return module.simple(3, size(input.height, 'height'), size(input.radius, 'radius'), 0, made);
      return fail('option', `${path} takes a shape with one of box, ball, capsule, height and radius, hull, mesh, heights, parts or shape, and got ${Object.keys(input).join(', ') || 'nothing'}`);
    };
    return guard(module, what, () => {
      let form = begin();
      const then = (next: (form: NativeForm) => NativeForm): void => { const old = form; try { form = next(old); } finally { if (form !== old) old.delete(); } };
      try {
        if (scale !== undefined) then((old) => old.scaled(...scaleOf(scale, path)));
        if (position !== undefined || rotation !== undefined) then((old) => lend(module, [placeOf(input as Place, path)], (place) => old.moved(place!)));
        if (balance !== undefined) then((old) => old.balanced(...three(balance, `${path}: balance`)));
        return form;
      } catch (error) {
        form.delete();
        throw error;
      }
    });
  }
}

/** A part of the world with its own object in the module. It ends with the world or earlier. */
abstract class Child {
  /** @internal */
  readonly _inside: Inside;
  /** @internal What it is in the module. Only a type, so that the public types need no name for it. */
  declare readonly _own: Owned;
  #own: Owned | null;
  /** @internal */
  constructor(inside: Inside, own: Owned) { this._inside = inside, this.#own = own; }
  /** @internal */
  _run<T>(call: (own: this['_own']) => T): T {
    const own = this.#own ?? fail('disposed', 'This was disposed, by itself or with its world');
    return this._inside.run(() => call(own));
  }
  /** @internal */
  _row(call: (own: this['_own']) => number, count: number): Float64Array { return this._inside.row(this._run(call), count); }
  /** @internal */
  _list<T>(call: (own: this['_own']) => number, columns: number, read: (n: Float64Array) => T): T[] { return this._inside.rows(this._run(call), columns, read); }
  /** @internal */
  _draw(to: DebugTarget, options: PictureOptions | undefined, call: (own: this['_own']) => number): void { this._inside.draw(to, options, () => this._run(call)); }
  /** Take it out of the world. */
  dispose(): void {
    this.#own?.delete();
    this.#own = null;
    this._inside.ended(this);
  }
}

/**
 * A character controller. Movement input persists until it is changed and is applied in each step of the world. Make it
 * with {@link World.character}.
 */
export class Character extends Child {
  /** @internal */
  declare readonly _own: NativeWalker;
  #options: Input<CharacterSettings>;
  /** @internal */
  constructor(inside: Inside, own: NativeWalker, options: Input<CharacterSettings>) { super(inside, own), this.#options = options; }

  /** Velocity in metres a second along the ground. The vertical part applies while it flies. */
  move(velocity: Vec3): void { const by = three(velocity, 'move'); this._run((own) => own.move(...by)); }
  /** Jump to this height in metres. Applied once, as soon as a jump is possible. */
  jump(height = 1.1): void { this._run((own) => own.jump(number(height, 'jump'))); }
  /** End the ascent early. Call it when the button is released, so that a short press gives a lower jump. */
  cut(): void { this._run((own) => own.cut()); }
  /** It stands up again as soon as there is room. */
  crouch(on: boolean): void { this._run((own) => own.crouch(on)); }
  /** Turn gravity off, for ladders, water and free flight. */
  fly(on: boolean): void { this._run((own) => own.fly(on)); }
  /** Impulse in newton seconds. An upward impulse lifts it off the ground. */
  push(impulse: Vec3): void { const by = three(impulse, 'push'); this._run((own) => own.push(...by)); }
  /** Move its feet there without a sweep. */
  place(feet: Vec3): void { const at = three(feet, 'place'); this._run((own) => own.place(...at)); }
  /** Change speeds, strength and times. The size is fixed. Omitted values stay. */
  change(options: Input<CharacterSettings>): void {
    this._inside.give('CharacterSettings', { ...this.#options, ...options }, 'change');
    this._run((own) => own.change());
    this.#options = { ...this.#options, ...options };
  }

  /** Position of the feet for drawing, smoothed between steps and over stairs. */
  get position(): Vector3Tuple { return triple(this.#state(), 0); }
  /** Position of the feet in the last step. */
  get exact(): Vector3Tuple { return triple(this.#state(), 3); }
  /** Actual velocity, including that of a moving platform. */
  get velocity(): Vector3Tuple { return triple(this.#state(), 6); }
  /** Actual velocity relative to the platform, for the animation. */
  get walking(): Vector3Tuple { return triple(this.#state(), 9); }
  get grounded(): boolean { return this.#state()[12] !== 0; }
  /** Seconds since it left the ground. */
  get airborne(): number { return this.#state()[13]!; }
  /** True when a jump started in the last update. */
  get jumped(): boolean { return this.#state()[14] !== 0; }
  /** Speed of the impact when it landed in the last update, or 0. */
  get landed(): number { return this.#state()[15]!; }
  /** Rotation by the platform in the last update, in radians. Add it to the heading. */
  get turned(): number { return this.#state()[16]!; }
  get crouched(): boolean { return this.#state()[17] !== 0; }
  get height(): number { return this.#state()[18]!; }
  /** The body that rays and triggers find. Pass it to {@link Question.ignore}. */
  get body(): Body { return this._inside.body(this.#state()[19]!); }
  /** The surface below it, or null in the air. */
  get ground(): Ground | null {
    const n = this.#state();
    return n[20] ? { at: triple(n, 21), normal: triple(n, 24), material: this._inside.material(n[27]!), steep: n[28] !== 0, body: this._inside.body(n[20]) } : null;
  }
  /** Draw its shape, ground and motion with `renderer.debug`. */
  draw(to: DebugTarget, options?: PictureOptions): void { this._draw(to, options, (own) => own.draw()); }
  #state(): Float64Array { return this._row((own) => own.state(), 29); }
}

/** A wheel and its mirror image on the other side, for the `wheels` of {@link World.vehicle}. */
export const axle = (left: Input<Wheel>): [Input<Wheel>, Input<Wheel>] => {
  const [x, y, z] = left.at === undefined ? none : three(left.at, 'axle: at');
  return [left, { ...left, at: [-x, y, z] }];
};

/** A car, truck, motorcycle, tank or trailer. Make it with {@link World.vehicle}. */
export class Vehicle extends Child {
  /** @internal */
  declare readonly _own: NativeCar;
  readonly body: Body;
  #options: Input<VehicleSettings>;
  /** @internal */
  constructor(inside: Inside, own: NativeCar, body: Body, options: Input<VehicleSettings>) { super(inside, own), this.body = body, this.#options = options; }

  /**
   * Driver input. It persists until the next call. `throttle` and `steer` go from -1 to 1, and 1 steers to the right.
   * Negative throttle brakes first and then reverses. The others go from 0 to 1.
   */
  drive(throttle: number, steer: number, brake = 0, handbrake = 0): void { this._run((own) => own.drive(number(throttle, 'drive: throttle'), number(steer, 'drive: steer'), number(brake, 'drive: brake'), number(handbrake, 'drive: handbrake'))); }
  /** Select a gear: 1 is the first, 0 neutral and -1 reverse. The gearbox stays manual until `null`. */
  shift(gear: number | null): void { this._run((own) => (gear === null ? own.automatic() : own.shift(number(gear, 'shift')))); }
  /** Turn it upright at its current place. */
  right(): void { this._run((own) => own.right()); }
  /** Change settings at any time, with the same number of wheels. Omitted values stay. */
  change(options: Input<VehicleSettings>): void {
    this._inside.give('VehicleSettings', { ...this.#options, ...options }, 'change');
    this._run((own) => own.change());
    this.#options = { ...this.#options, ...options };
  }

  /** Forward speed in metres a second. */
  get speed(): number { return this.#state()[0]!; }
  /** Engine speed in revolutions per minute, for its sound. */
  get turns(): number { return this.#state()[1]!; }
  get gear(): number { return this.#state()[2]!; }
  /** The throttle after driver assistance. */
  get throttle(): number { return this.#state()[3]!; }
  /** True when at least one wheel touches the ground. */
  get grounded(): boolean { return this.#state()[4] !== 0; }
  /** True when it lies on its side or roof and hardly moves. */
  get toppled(): boolean { return this.#state()[5] !== 0; }
  /** State of each wheel, in the order of the settings. The pose is in world space for drawing, with x as the axis of the wheel. */
  get wheels(): WheelState[] {
    return this._list((own) => own.wheels(), 20, (n) => ({
      position: triple(n, 0), rotation: quadruple(n, 3), touches: n[7] !== 0, at: triple(n, 8), normal: triple(n, 11), ground: n[14] ? this._inside.body(n[14]) : null, material: this._inside.material(n[15]!),
      slip: n[16]!, slide: n[17]!, load: n[18]!, spin: n[19]!,
    }));
  }
  /** Its wheels with their springs, grip and load, for `renderer.debug`. */
  draw(to: DebugTarget, options?: PictureOptions): void { this._draw(to, options, (own) => own.draw()); }
  #state(): Float64Array { return this._row((own) => own.state(), 6); }
}

/** The pieces of a thing and their bonds. Make it with {@link World.cracks}, once for all copies of the thing. */
export class Cracks {
  readonly #inside: Inside;
  readonly #own: NativeCrack;
  /** Number of pieces. */
  readonly pieces: number;
  /** @internal */
  constructor(inside: Inside, own: NativeCrack) {
    this.#inside = inside, this.#own = own, this.pieces = own.pieces();
    forgotten.register(this, own);
  }
  get bonds(): Bond[] { return this.#inside.rows(this.#own.bonds(), 6, (n) => ({ a: n[0]!, b: n[1]!, at: triple(n, 2), strength: n[5]! })); }
  /** The shape of all pieces together. */
  get whole(): Shape { return this.#inside.wrap(this.#own.whole()); }
  /** @internal */
  get _own(): NativeCrack { return this.#own; }
}

/** A breakable thing. Make it with {@link Breakables.add}. */
export class Thing {
  readonly #owner: Breakables;
  /** @internal */
  readonly _key: number;
  /** Custom data. The library never reads it, and a save does not keep it. */
  userData: unknown;
  /** @internal */
  constructor(owner: Breakables, key: number) { this.#owner = owner, this._key = key; }
  /** False when it was removed or all its pieces are gone. */
  get alive(): boolean { return this.#owner._run((own) => own.alive(this._key)); }
  get whole(): boolean { return this.#owner._run((own) => own.whole(this._key)); }
  /** The body of a piece. Connected pieces share one body. Null when the piece is gone. */
  body(piece = 0): Body | null { const key = this.#owner._run((own) => own.body(this._key, piece)); return key ? this.#owner._inside.body(key) : null; }
  /** Interpolated pose of a piece for drawing. */
  place(piece: number): Pose { const n = this.#owner._row((own) => own.where(this._key, piece), 8); return { position: triple(n, 0), rotation: quadruple(n, 3) }; }
  /** Scale of a piece: 1, and down to 0 while it disappears. */
  size(piece: number): number { return this.#owner._row((own) => own.where(this._key, piece), 8)[7]!; }
  /** Remove the thing with all its pieces. */
  remove(): boolean { return this.#owner._run((own) => own.remove(this._key)); }
}

/** The breakable things of a world. Make it with {@link World.breakables}. */
export class Breakables extends Child {
  /** @internal */
  declare readonly _own: NativeFragile;
  readonly #things = new Map<number, WeakRef<Thing>>();
  #broke: Broke[] | null = null;
  /** `motion: 'still'` for a wall, `'moving'` for a vase. The mass is the total of all pieces. */
  add(cracks: Cracks, how?: Input<BreakSettings>, options?: BodyOptions): Thing {
    this._inside.give('BreakSettings', how, 'add: how');
    const place = this._inside.world._give(options, 'add');
    return this.#thing(this._run((own) => lend(this._inside.desk.module, [place], (at) => own.add(cracks._own, at!))));
  }
  /** Call once a frame, after `world.update`. Applies the damage of the hits. */
  update(seconds: number): void { this._run((own) => own.update(seconds)), this.#broke = null; }
  /** Use it instead of `body.push` for a projectile. It also pushes bodies that cannot break. */
  hit(body: Body, impulse: Vec3, at: Vec3): boolean { const blow = [...three(impulse, 'hit: impulse'), ...three(at, 'hit: at')] as unknown as Six; return this._run((own) => own.hit(body.key, ...blow)); }
  /** Use it instead of `world.blast` for an explosion. */
  blast(at: Vec3, radius: number, impulse: number, question?: Question): number {
    const where = three(at, 'blast'), ignored = this._inside.ask(question, 'blast');
    return this._run((own) => own.blast(...where, number(radius, 'blast: radius'), number(impulse, 'blast: impulse'), ignored));
  }
  /** Breaks since the last update, for sound and dust. */
  get broke(): readonly Broke[] {
    return (this.#broke ??= this._list((own) => own.broke(), 9, (n) => ({ thing: this.#thing(n[0]!), tag: n[1]!, material: this._inside.material(n[2]!), at: triple(n, 3), impulse: n[6]!, pieces: n[7]!, first: n[8] !== 0 })));
  }
  /** The thing of a body and the pieces that move with it. Null for other bodies. */
  part(body: Body): { readonly thing: Thing; readonly pieces: readonly number[] } | null {
    const at = this._run((own) => own.part(body.key)), [key, count] = this._inside.row(at, 2) as unknown as [number, number];
    return key ? { thing: this.#thing(key), pieces: [...this._inside.row(at + 16, count)] } : null;
  }
  /** Number of loose bodies. */
  get loose(): number { return this._run((own) => own.loose()); }
  /** State of the breaks, in addition to {@link World.save}. Load both together. */
  save(): Uint8Array { return this._run((own) => own.save()); }
  /** Use it instead of `world.load`. In a new session create the same cracks in the same order. {@link know} registers those that no thing uses yet. */
  load(world: Save | Uint8Array, own: Uint8Array, shape?: (tag: number) => ShapeInput | null | undefined): boolean {
    const inside = this._inside;
    const done = inside.shapes(shape, (ask) => inside.world._load(world, (saved) => this._run((things) => lend(inside.desk.module, [own], (at) => things.load(saved, at!, own.length, ask)))));
    inside.changed(), this.#broke = null, ++this._loads;
    return done;
  }
  know(cracks: Cracks): void { this._run((own) => own.know(cracks._own)); }
  /** Draw the bonds of each thing and their load with `renderer.debug`. */
  draw(to: DebugTarget, options?: PictureOptions): void { this._draw(to, options, (own) => own.draw()); }
  /** @internal */
  _loads = 0;
  /** @internal The thing with this body, without its pieces. */
  _of(body: Body): Thing | null { return this.part(body)?.thing ?? null; }
  #thing(key: number): Thing {
    let thing = this.#things.get(key)?.deref();
    if (!thing) this.#things.set(key, new WeakRef((thing = new Thing(this, key))));
    return thing;
  }
}

/** A body of water with buoyancy, drag and a current. Make it with {@link World.water}. */
export class Water extends Child {
  /** @internal */
  declare readonly _own: NativePool;
  /** Set the height of the surface, for tides, locks or flooding. */
  level(height: number): void { this._run((own) => own.level(number(height, 'level'))); }
  flow(velocity: Vec3): void { const by = three(velocity, 'flow'); this._run((own) => own.flow(...by)); }
  /** Height of the surface above or below this place, with the waves. */
  surface(at: Vec3): number { const where = three(at, 'surface'); return this._run((own) => own.surface(...where)); }
  /** Depth of `at` below the surface in metres. 0 or less in the air and beside the water. */
  depth(at: Vec3): number { const where = three(at, 'depth'); return this._run((own) => own.depth(...where)); }
  /** Interpolated time of the waves, for drawing. */
  get seconds(): number { return this._run((own) => own.seconds()); }
  /** Bodies that crossed the surface since the last update. */
  get splashes(): Splash[] { return this._list((own) => own.splashes(), 7, (n) => ({ body: this._inside.body(n[0]!), tag: n[1]!, at: triple(n, 2), speed: n[5]!, entered: n[6] !== 0 })); }
  /** Bodies in the water, including sleeping ones. */
  inside(): Body[] { return this._list((own) => own.inside(), 1, (n) => this._inside.body(n[0]!)); }
  /** Draw the surface and the forces on each body with `renderer.debug`. */
  draw(to: DebugTarget, options?: PictureOptions): void { this._draw(to, options, (own) => own.draw()); }
}

/**
 * An animated character that can fall as a ragdoll and get up again. Call `place`, `update` and `show` once a frame,
 * after `world.update`. Play its clips here and not on the copy in the scene. Make it with {@link World.ragdoll}.
 */
export class Ragdoll extends Child {
  /** @internal */
  declare readonly _own: NativeDoll;
  readonly #object: Animated;
  readonly #joints: number;
  readonly #morphs: number;
  readonly #scale: Vector3Tuple;
  /** @internal */
  constructor(inside: Inside, own: NativeDoll, object: Animated, joints: number, morphs: number) {
    super(inside, own);
    this.#object = object, this.#joints = joints, this.#morphs = morphs, this.#scale = scaleOf(object.scale, 'ragdoll');
  }
  /** Play a clip of the model by name or number. */
  play(clip: string | number, { loop = true, fade = 0.2 }: { readonly loop?: boolean; readonly fade?: number } = {}): this {
    const { name, clips } = this.#object.model, index = typeof clip === 'number' ? clip : clips.findIndex((one) => one.name === clip);
    if (!Number.isInteger(index) || !clips[index]) fail('option', clips.length ? `${name} has no clip ${clip}. It has ${clips.map((one) => one.name).join(', ')}` : `${name} has no clips`);
    this._run((own) => own.play(index, loop, number(fade, 'play: fade')));
    return this;
  }
  /** Jump to a time in the clip, in seconds. */
  seek(seconds: number): boolean { return this._run((own) => own.seek(seconds)); }
  /** Use joints from another source, such as an `Animator`, instead of a clip. Call it before {@link update}. */
  pose(joints: Float32Array, weights?: Float32Array): void {
    if (!this._run((own) => lend(this._inside.desk.module, [joints, weights], (at, more) => own.pose(at!, joints.length, more!, weights?.length ?? 0)))) fail('option', `pose takes ${this.#joints} numbers for the joints of ${this.#object.model.name}${this.#morphs ? ` and ${this.#morphs} weights` : ''}, not ${joints.length}${weights ? ` and ${weights.length}` : ''}`);
  }
  /** Position of the character. Used while it plays its clips. */
  place(place: Place): void { const at = placed(poseOf(place, 'place'), this.#scale); this._run((own) => lend(this._inside.desk.module, [at], (from) => own.place(from!))); }
  /**
   * Switch to the ragdoll, which keeps its current velocity. `muscles` from 0 to 1 is the strength of the joints that
   * follow the clips: 0 is unconscious, 0.3 falls with raised arms and 1 is stiff. It fades to 0 within `seconds`.
   */
  limp(muscles = 0, seconds = 2): void { this._run((own) => own.limp(number(muscles, 'limp: muscles'), number(seconds, 'limp: seconds'))); }
  /** A hit on one limb. A ragdoll receives the impulse. Otherwise the character flinches and recovers within `seconds`. False when the body is none of its limbs. */
  hit(body: Body, impulse: Vec3, at: Vec3, seconds = 0.5): boolean { const blow = [...three(impulse, 'hit: impulse'), ...three(at, 'hit: at')] as unknown as Six; return this._run((own) => own.hit(body.key, ...blow, seconds)); }
  /** An impulse on the whole body, such as from a car or a blast. */
  push(impulse: Vec3): void { const by = three(impulse, 'push'); this._run((own) => own.push(...by)); }
  /** Blend from the ragdoll back to the clips within `seconds`. The clip for getting up should already play. Returns the pose of the character, so place the character of the game there. */
  rise(seconds = 0.4): Pose { const n = this._row((own) => own.rise(number(seconds, 'rise')), 7); return { position: triple(n, 0), rotation: quadruple(n, 3) }; }
  update(seconds: number): void { this._run((own) => own.update(seconds)); }
  /** Write the pose to the copy in the scene and its joints. */
  show(): void {
    const heap = this._inside.desk.memory.HEAPF32, at = this._run((own) => own.locals()) >> 2, more = this._run((own) => own.weights()) >> 2, n = this.#state();
    this.#object.pose(heap.subarray(at, at + this.#joints), this.#morphs ? heap.subarray(more, more + this.#morphs) : undefined);
    this.#object.position = triple(n, 4), this.#object.rotation = quadruple(n, 7);
  }

  /** `playing` follows the clips, `limp` follows the simulation, `rising` blends back to the clips. */
  get state(): RagdollState { return enums['RagdollState']![this.#state()[0]!]![0] as RagdollState; }
  get muscles(): number { return this.#state()[1]!; }
  /** True when it has not moved for at least half a second. */
  get rested(): boolean { return this.#state()[2] !== 0; }
  /** Orientation, to choose the clip for getting up: 1 on its back, -1 on its front, near 0 on its side. */
  get faceUp(): number { return this.#state()[3]!; }
  get position(): Vector3Tuple { return triple(this.#state(), 4); }
  get rotation(): Vector4Tuple { return quadruple(this.#state(), 7); }
  /** Name of the clip that plays, or null. */
  get clip(): string | null { return this.#object.model.clips[this.#state()[12]!]?.name ?? null; }
  /** Seconds into the clip. */
  get time(): number { return this.#state()[13]!; }
  /** True when a clip without a loop has reached its end. */
  get finished(): boolean { return this.#state()[14] !== 0; }
  /** The bodies of its limbs, in the order of {@link World.ragdollParts}. */
  get bodies(): Body[] { return this._list((own) => own.bodies(), 1, (n) => this._inside.body(n[0]!)); }
  /** The index of the limb with this body, for example from a ray hit, or -1. */
  part(body: Body): number { return this._run((own) => own.part(body.key)); }
  /** State that is not in the save of the world, which has its bodies and joints. */
  save(): Uint8Array { return this._run((own) => own.save()); }
  /** Call it after `world.load`, for a ragdoll of the same model. False for a damaged save, or when the world does not contain its bodies. */
  load(saved: Uint8Array): boolean { return this._run((own) => lend(this._inside.desk.module, [saved], (at) => own.load(at!, saved.length))); }
  #state(): Float64Array { return this._row((own) => own.state(), 15); }
}

interface Follower { readonly body: Body; readonly object: Drawn; readonly offset: Pose | null }
const put = (object: Drawn, { position, rotation }: Pose, jump: boolean): void => {
  object.position = position, object.rotation = rotation;
  if (jump) object.teleport();
};

/**
 * Objects of the scene that follow bodies. Make one for a world and call `show()` once a frame after `world.update`.
 *
 * ```ts
 * const props = new Props(world);
 * props.add(renderer.spawn(crate, { position: [0, 4, 0] }), { mass: 20 });
 * renderer.start((seconds) => { world.update(seconds); props.show(); });
 * ```
 */
export class Props {
  readonly #world: World;
  readonly #all = new Map<Body, Follower[]>();
  readonly #shapes = new WeakMap<object, { falls?: Shape; stands?: Shape }>();
  constructor(world: World) { this.#world = world; }

  /**
   * Add a body at the pose of the object, with the shape of its model: a convex hull when it moves and all triangles
   * when it is static. The shape is shared between the copies of a model. A custom shape is in the space of the model
   * and is scaled with the object.
   */
  add(object: Drawn, options?: Omit<BodyOptions, keyof Place>): Body;
  add(object: Drawn, shape: ShapeInput, options?: Omit<BodyOptions, keyof Place>): Body;
  add(object: Drawn, second?: ShapeInput | Omit<BodyOptions, keyof Place>, third?: Omit<BodyOptions, keyof Place>): Body {
    const given = second instanceof Shape || (second && ['box', 'ball', 'capsule', 'height', 'hull', 'mesh', 'heights', 'parts', 'shape'].some((key) => key in second));
    const options = (given ? third : second as Omit<BodyOptions, keyof Place> | undefined) ?? {};
    let shape = given ? this.#world.shape(second as ShapeInput) : this.#shapeOf(object.model, options.motion !== 'still');
    const scale = scaleOf(object.scale, 'Props.add');
    if (scale.some((one) => one !== 1)) shape = shape.scaled(scale);
    const { position, rotation } = poseOf(object, 'Props.add'), body = this.#world.add(shape, { ...options, position, rotation });
    this.#follow({ body, object, offset: null });
    return body;
  }
  /** Attach an object to a body with the current offset between them. A body can have several. */
  follow(object: Drawn, body: Body): void { this.#follow({ body, object, offset: within(inverse(body), poseOf(object, 'Props.follow')) }); }
  /** Remove the body and the objects that follow it. */
  remove(body: Body): boolean {
    for (const { object } of this.#all.get(body) ?? []) if (object.alive) object.remove();
    this.#all.delete(body);
    return body.remove();
  }
  /** The objects of a body, for example to colour or hide them. */
  objects(body: Body): Drawn[] { return (this.#all.get(body) ?? []).map((one) => one.object); }
  /** Once a frame, after `world.update`. It costs time only for bodies that moved. */
  show(): void {
    for (const moved of this.#world.moved) {
      const all = this.#all.get(moved.body);
      if (!all) continue;
      const left = all.filter(({ object }) => object.alive);
      for (const { object, offset } of left) put(object, offset ? within(moved, offset) : moved, moved.placed);
      if (left.length < all.length) if (left.length) this.#all.set(moved.body, left); else this.#all.delete(moved.body);
    }
    if (this.#all.size > 2 * this.#kept + 256) {
      for (const body of this.#all.keys()) if (!body.alive) this.#all.delete(body);
      this.#kept = this.#all.size;
    }
  }
  #kept = 0;
  #follow(one: Follower): void { this.#all.set(one.body, [...(this.#all.get(one.body) ?? []), one]); }
  #shapeOf(model: Drawn['model'], falls: boolean): Shape {
    let known = this.#shapes.get(model);
    if (!known) this.#shapes.set(model, (known = {}));
    return falls ? (known.falls ??= this.#world.shape({ hull: model.triangles() })) : (known.stands ??= this.#world.shape({ mesh: model.triangles() }));
  }
}

/** The pieces of a breakable thing, from objects at their places in the thing. `origin` is the origin of the thing. */
export const piecesOf = (objects: readonly Drawn[], origin?: Place): Piece[] => {
  const back = inverse(poseOf(origin, 'piecesOf: origin'));
  return objects.map((object) => ({ shape: { hull: object.model.triangles(), scale: scaleOf(object.scale, 'piecesOf') }, ...within(back, poseOf(object, 'piecesOf')) }));
};

interface Shown { readonly pieces: readonly Drawn[]; readonly stands: readonly Pose[]; readonly scales: readonly Vector3Tuple[]; readonly whole: Drawn | null; readonly stand: Pose; open: boolean }

/** Draws broken things. Call `show()` once a frame, after `breakables.update`. */
export class Shards {
  readonly #things: Breakables;
  readonly #all = new Map<Thing, Shown>();
  #seen: number;
  constructor(things: Breakables) { this.#things = things, this.#seen = things._loads; }
  /**
   * Add one object for each piece, in the order of the cracks. With `whole`, that object is shown until the thing
   * breaks, and the pieces are hidden.
   */
  add(thing: Thing, pieces: readonly Drawn[], whole: Drawn | null = null): void {
    const first = thing.body();
    if (!pieces.length || (thing.whole && first && this.#things.part(first)?.pieces.length !== pieces.length)) fail('option', 'Shards.add needs a thing, and one object for each of its pieces');
    const one: Shown = {
      pieces, whole, open: false, scales: pieces.map((object) => scaleOf(object.scale, 'Shards.add')),
      stands: pieces.map((object, i) => within(inverse(thing.place(i)), poseOf(object, 'Shards.add'))), stand: whole ? within(inverse(thing.place(0)), poseOf(whole, 'Shards.add')) : poseOf({}, ''),
    };
    this.#open(one, !whole || !thing.whole);
    this.#all.set(thing, one);
  }
  /** Remove the thing and its objects. */
  remove(thing: Thing): boolean {
    const one = this.#all.get(thing);
    for (const object of one ? [...one.pieces, ...(one.whole ? [one.whole] : [])] : []) if (object.alive) object.remove();
    this.#all.delete(thing);
    return thing.remove();
  }
  show(): void {
    const loaded = this.#seen !== this.#things._loads;
    this.#seen = this.#things._loads;
    for (const [thing, one] of this.#all) {
      const whole = thing.whole;
      if (loaded || (!one.open && !whole)) {
        this.#open(one, !one.whole || !whole);
        this.#put(thing, one, loaded);
      }
      if (!whole) one.pieces.forEach((object, i) => { if (object.alive && object.visible && thing.size(i) < 1) this.#piece(thing, one, i, false); }); // Pieces that are disappearing.
    }
    for (const { body, placed: jump } of this.#things._inside.world.moved) {
      const part = this.#things.part(body), one = part && this.#all.get(part.thing);
      if (!one) continue;
      if (one.open) for (const piece of part.pieces) this.#piece(part.thing, one, piece, jump);
      else this.#put(part.thing, one, jump);
    }
  }
  #open(one: Shown, now: boolean): void {
    one.open = now;
    if (one.whole?.alive) one.whole.visible = !now;
    for (const object of one.pieces) if (object.alive) object.visible = now;
  }
  #put(thing: Thing, one: Shown, jump: boolean): void {
    if (one.open) one.pieces.forEach((_, i) => this.#piece(thing, one, i, jump));
    else if (one.whole?.alive) put(one.whole, within(thing.place(0), one.stand), jump);
  }
  #piece(thing: Thing, one: Shown, i: number, jump: boolean): void {
    const object = one.pieces[i]!, size = thing.size(i);
    if (!object.alive) return;
    if (!(size > 0)) { object.visible = false; return; }
    const [x, y, z] = one.scales[i]!;
    put(object, within(thing.place(i), one.stands[i]!), jump);
    object.scale = [x * size, y * size, z * size];
  }
}

/** The properties of a level that {@link LevelBodies} reads. The result of `renderer.loadLevel` is one. */
export interface LevelLike {
  readonly nodes: readonly {
    readonly name: string; readonly position: Vec3; readonly rotation: Quat; readonly scale: Vec3; readonly parent: number | null;
    readonly properties: Readonly<Record<string, unknown>>; readonly object: Drawn | null;
  }[];
}
/** Defaults for the nodes of a level without custom properties. */
export interface LevelRules {
  /** The shape of a model. @defaultValue 'mesh' */
  readonly collider?: 'mesh' | 'hull' | 'box' | 'cylinder' | 'none';
  readonly layer?: string;
  /** The body of node n has the tag `firstTag + n`. @defaultValue 0 */
  readonly firstTag?: number;
  /** Receives the nodes that break. */
  readonly things?: Breakables;
}
interface Broken { readonly node: number; readonly options: BodyOptions; readonly how: Input<BreakSettings>; readonly pieces: number[] }

/**
 * The bodies of a level, by the custom properties of Blender: `collider` (`mesh`, `hull`, `box`, `cylinder` or `none`), `mass`, `driven`,
 * `trigger`, `material`, `layer`, and for what breaks `breaks`, `shatters`, `carries`, `life`, `rubble` and `held`.
 *
 * ```ts
 * const solid = new LevelBodies(world, await renderer.loadLevel('yard.glb'));
 * solid.follow(props);
 * ```
 */
export class LevelBodies {
  readonly #level: LevelLike;
  readonly #world: World;
  readonly #bodies = new Map<number, Body>();
  readonly #things = new Map<number, { readonly thing: Thing; readonly pieces: readonly number[] }>();
  constructor(world: World, level: LevelLike, { collider = 'mesh', layer, firstTag = 0, things }: LevelRules = {}) {
    this.#level = level, this.#world = world;
    const { nodes } = level, shapes = new Map<object, Map<string, Shape>>(), single: (BodyOptions & { readonly shape: Shape; readonly node: number })[] = [], broken = new Map<number, Broken>();
    const wrong = (at: number, text: string): never => fail('option', `The node ${nodes[at]!.name} ${text}`);
    const on = (at: number, key: string): boolean => { const value = nodes[at]!.properties[key]; return value !== undefined && value !== false && value !== 0 && value !== '' && value !== 'false'; };
    const text = (at: number, key: string): string | undefined => { const value = nodes[at]!.properties[key]; return typeof value === 'string' && value ? value : undefined; };
    const above = (at: number, key: string, needed = false): number => {
      const value = nodes[at]!.properties[key];
      if (value === undefined && !needed) return 0;
      return typeof value === 'number' && value >= 0 && (value > 0 || !needed) ? value : wrong(at, `takes a number ${needed ? 'above' : 'from'} 0 for ${key}, not ${String(value)}`);
    };
    // The breakable node: the node itself or its nearest ancestor.
    const breaks = (at: number | null): number | null => (at === null || nodes[at]!.properties['breaks'] !== undefined ? at : breaks(nodes[at]!.parent));
    const options = (at: number): BodyOptions => {
      const { position, rotation } = nodes[at]!, own = text(at, 'layer') ?? layer, material = text(at, 'material');
      return { position, rotation, tag: firstTag + at, ...(own !== undefined && { layer: own }), ...(material !== undefined && { material }) };
    };
    const shapeOf = (at: number, kind: 'mesh' | 'hull' | 'box' | 'cylinder'): Shape => {
      const { object, scale } = nodes[at]!, model: object = object?.model ?? this;
      let known = shapes.get(model);
      if (!known) shapes.set(model, (known = new Map()));
      let made = known.get(kind);
      if (!made) known.set(kind, (made = world.shape(object ? kind === 'box' || kind === 'cylinder' ? around(object.model.triangles(), kind) : kind === 'hull' ? { hull: object.model.triangles() } : { mesh: object.model.triangles() } : { box: [2, 2, 2] })));
      return made.scaled(scale);
    };
    nodes.forEach(({ object, properties }, at) => {
      const whole = breaks(at);
      if (whole === at) {
        if (!things) wrong(at, 'breaks. Give LevelBodies the things that world.breakables() made');
        const mass = above(at, 'mass'), rubble = text(at, 'rubble');
        broken.set(at, { node: at, pieces: [], options: { ...options(at), motion: properties['mass'] === undefined ? 'still' : 'moving', mass }, how: { strength: above(at, 'breaks', true), shatters: on(at, 'shatters'), carries: above(at, 'carries'), life: above(at, 'life'), ...(rubble !== undefined && { rubble }) } });
        return;
      }
      if (whole !== null) return void (object && (broken.get(whole) ?? wrong(at, 'comes before the one that it is a piece of')).pieces.push(at));
      const says = text(at, 'collider'), falls = properties['mass'] !== undefined, trigger = on(at, 'trigger');
      if (says !== undefined && !['mesh', 'hull', 'box', 'cylinder', 'none'].includes(says)) wrong(at, `has the collider ${says}. It can be mesh, hull, box, cylinder or none`);
      const kind = (says ?? (falls || trigger ? 'hull' : object ? collider : 'none')) as 'mesh' | 'hull' | 'box' | 'cylinder' | 'none', oval = Math.abs(Math.abs(three(nodes[at]!.scale, 'scale')[0]) - Math.abs(three(nodes[at]!.scale, 'scale')[2])) > 1e-3; // Unequal scales: a hull replaces the cylinder.
      if (kind === 'none') return;
      if (kind === 'mesh' && falls && object) wrong(at, 'has a mass and the collider mesh. A body that falls needs hull, box or cylinder');
      single.push({ ...options(at), node: at, shape: shapeOf(at, !object ? 'box' : kind === 'cylinder' && oval ? 'hull' : kind), motion: falls ? 'moving' : on(at, 'driven') ? 'driven' : 'still', ...(falls && { mass: above(at, 'mass', true) }), trigger });
    });
    world.addAll(single.map(({ node: _, ...one }) => one)).forEach((body, i) => this.#bodies.set(single[i]!.node, body));
    const same: { readonly key: string; readonly models: readonly object[]; readonly cracks: Cracks }[] = []; // Equal breakable nodes share their cracks.
    for (const { node, pieces, options: how, how: breaking } of broken.values()) {
      if (!pieces.length) wrong(node, 'breaks and has no pieces. Make them its children');
      const back = inverse(poseOf(nodes[node]!, 'LevelBodies')), all = pieces.map((at): Piece => ({ shape: shapeOf(at, 'hull'), ...within(back, poseOf(nodes[at]!, 'LevelBodies')), held: on(at, 'held') }));
      const models = pieces.map((at) => nodes[at]!.object!.model), key = JSON.stringify(all.map(({ position, rotation, held }, i) => [[...(position as Vector3Tuple), ...(rotation as Vector4Tuple), ...(nodes[pieces[i]!]!.scale as Vector3Tuple)].map((n) => Math.round(n * 1e4)), held]));
      let cracks = same.find((one) => one.key === key && one.models.every((model, i) => model === models[i]))?.cracks;
      if (!cracks) same.push({ key, models, cracks: (cracks = world.cracks(all)) });
      this.#things.set(node, { thing: things!.add(cracks, breaking, how), pieces });
    }
  }
  /** The body of a node, by its number or name. Null when it has none, or when it breaks. */
  body(node: number | string): Body | null { return this.#bodies.get(this.#at(node)) ?? null; }
  /** The breakable thing of a node. */
  thing(node: number | string): Thing | null { return this.#things.get(this.#at(node))?.thing ?? null; }
  /** Attach the moving objects of the level to their bodies, and the pieces of the breakable things. */
  follow(props: Props, shards?: Shards): void {
    const { nodes } = this.#level;
    for (const [at, body] of this.#bodies) if (nodes[at]!.object && body.motion !== 'still') props.follow(nodes[at]!.object!, body);
    if (shards) for (const [at, { thing, pieces }] of this.#things) shards.add(thing, pieces.map((piece) => nodes[piece]!.object!), nodes[at]!.object);
  }
  /** Remove the bodies from the world. The objects stay. */
  remove(): void {
    for (const { thing } of this.#things.values()) thing.remove();
    this.#world.removeAll([...this.#bodies.values()]);
    this.#things.clear(), this.#bodies.clear();
  }
  #at(node: number | string): number {
    const at = typeof node === 'number' ? node : this.#level.nodes.findIndex((one) => one.name === node);
    return this.#level.nodes[at] ? at : fail('option', `The level has no node ${node}`);
  }
}
/** The bounding box or upright bounding cylinder of triangles. */
const around = (points: Float32Array, kind: 'box' | 'cylinder'): ShapeInput => {
  const low = [Infinity, Infinity, Infinity], high = [-Infinity, -Infinity, -Infinity];
  points.forEach((n, i) => { low[i % 3] = Math.min(low[i % 3]!, n), high[i % 3] = Math.max(high[i % 3]!, n); });
  const size = low.map((n, i) => Math.max(high[i]! - n, 0.001)) as unknown as Vector3Tuple, position = low.map((n, i) => (n + high[i]!) / 2) as unknown as Vector3Tuple;
  if (kind === 'box') return { box: size, position };
  let radius = 0;
  for (let i = 0; i < points.length; i += 3) radius = Math.max(radius, Math.hypot(points[i]! - position[0], points[i + 2]! - position[2]));
  return { height: size[1], radius, position };
};
