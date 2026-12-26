// Fire that burns, ground from heights and levels from Blender. The same code as in C++, in docs/volumes.md,
// docs/terrain.md and docs/levels.md.
import type { Film, Shot } from './cameras.js';
import { fail } from './errors.js';
import type { ImageSource } from './images.js';
import { components } from './math.js';
import type { Native } from './native.js';
import { Model, SceneObject, type Light, type Lights } from './objects.js';
import type { Heights, Material, TerrainCost, TerrainSettings, Volume, VolumeMover, VolumeSolid, VolumeSource } from './options.gen.js';
import { assign, makeView, nearest, replace, round, snapshot } from './options.js';
import type { Pose } from './pose.js';
import type { Renderer } from './renderer.js';
import type { Input, Vec3, Vector3Tuple } from './types.js';

const three = (value: Vec3, name: string): [number, number, number] => components(value, 3, name) as [number, number, number];
const triple = (from: Float32Array, at: number): Vector3Tuple => Object.freeze([round(from[at]!), round(from[at + 1]!), round(from[at + 2]!)] as const);

// ---- Fire ----

/** Where the skin of burning solids lets gas out: a small picture that wraps once around each. */
export interface FirePattern {
  readonly width: number;
  readonly height: number;
  /** A byte for each texel, row by row. 0 is shut and 255 is open. */
  readonly texels: Uint8Array;
  /** Metres of a solid after which it repeats. @defaultValue 0.5 */
  readonly length?: number;
}
/** What a fire has besides its settings. */
export interface FireParts {
  /** Where gas comes in, at most eight. */
  readonly sources?: readonly Input<VolumeSource>[];
  /** What stands in the gas and stops it, at most 16. */
  readonly solids?: readonly Input<VolumeSolid>[];
  /** What moves through the gas and pushes it. Set it anew each frame. */
  readonly movers?: readonly Input<VolumeMover>[];
  /** At most four lamps that flicker with the flame. */
  readonly lamps?: readonly Light[];
  readonly pattern?: FirePattern | null;
}
/** What {@link Renderer.addFire} takes. */
export interface FireOptions extends Input<Volume>, FireParts {}
/** Live fire or smoke in a box. Change its fields at any time. */
export type Fire = Volume & { -readonly [K in keyof FireParts]-?: FireParts[K] } & {
  /** Put it out for good, with its smoke. For a slow end set the `strength` of its sources to 0 first. */
  remove(): void;
  readonly alive: boolean;
};

const lists = { sources: ['VolumeSource', 0], solids: ['VolumeSolid', 1], movers: ['VolumeMover', 2] } as const;

/** @internal Every fire of a renderer. */
export class Fires {
  readonly #owner: Renderer;
  readonly #lights: Lights;
  readonly #all = new Map<object, { readonly id: number; lamps: readonly Light[]; sent: string }>();
  constructor(owner: Renderer, lights: Lights) { this.#owner = owner; this.#lights = lights; }
  get count(): number { return this.#all.size; }

  add(options: FireOptions): Fire {
    const { native, touch } = this.#owner._inside, id = native.run('makeFire'), parts: Record<string, unknown> = { sources: [], solids: [], movers: [], lamps: [], pattern: null };
    const alive = (): boolean => !this.#owner.disposed && this.#all.has(fire);
    const where = (): number => (alive() ? native.run('fireAt', id) : fail(this.#owner.disposed ? 'disposed' : 'removed', 'This fire was removed from the scene'));
    const part = (name: string, set: (value: unknown) => void): PropertyDescriptor => ({ enumerable: true, get: () => parts[name], set: (value: unknown) => { where(); set(value); parts[name] = value; touch(); } });
    const fire = makeView(native, 'Volume', where, 'fire', touch, {
      ...Object.fromEntries(Object.entries(lists).map(([name, [struct, number]]) => [name, part(name, (value) => {
        if (!Array.isArray(value)) fail('option', `fire.${name} takes a list`);
        const items = value as object[], base = native.run('firePart', id, number, items.length), { size } = native.layout.get(struct)!;
        items.forEach((item, i) => assign(makeView(native, struct, () => base + i * size, `fire.${name}[${i}]`), item));
      })])),
      lamps: part('lamps', (value) => {
        if (!Array.isArray(value) || !value.every((light) => this.#lights.index(light as Light) >= 0)) fail('option', 'fire.lamps takes a list of lights that addLight made');
        const own = this.#all.get(fire)!;
        [own.lamps, own.sent] = [[...value as Light[]], '?'];
        this.#lamps(own);
      }),
      pattern: part('pattern', (value) => {
        const { width, height, texels, length = 0.5 } = (value ?? { width: 0, height: 0, texels: new Uint8Array() }) as FirePattern;
        if (!(texels instanceof Uint8Array) || texels.length !== width * height) fail('option', 'fire.pattern takes texels as a Uint8Array with width times height bytes');
        native.lend([texels], (at) => native.run('firePattern', id, at!, width, height, length));
      }),
      remove: { value: () => { where(); this.#all.delete(fire); native.run('removeFire', id); touch(); } },
      alive: { get: alive },
    }) as Fire;
    const own = { id, lamps: [], sent: '' };
    this.#all.set(fire, own);
    try {
      const rest: Record<string, unknown> = {};
      for (const [name, value] of Object.entries(options)) {
        if (value === undefined) continue;
        if (Object.hasOwn(parts, name)) (fire as unknown as Record<string, unknown>)[name] = value;
        else rest[name] = value;
      }
      assign(fire as Volume, rest);
      const wrong = this.#wrong(own);
      if (wrong) fail('option', wrong);
    } catch (error) {
      this.#all.delete(fire);
      native.run('removeFire', id);
      throw error;
    }
    return fire;
  }
  /** Tell the renderer which lamps follow each fire, and return what is wrong with the first fire that cannot draw. */
  flush(): string {
    let wrong = '';
    for (const own of this.#all.values()) {
      this.#lamps(own);
      wrong ||= this.#wrong(own);
    }
    return wrong;
  }
  #lamps(own: { readonly id: number; lamps: readonly Light[]; sent: string }): void {
    const places = own.lamps.map((light) => this.#lights.index(light)).filter((at) => at >= 0), text = places.join();
    if (text === own.sent) return;
    own.sent = text;
    const { native } = this.#owner._inside;
    native.lend([Uint32Array.from(places)], (at) => native.run('fireLamps', own.id, at!, places.length));
  }
  #wrong({ id }: { readonly id: number }): string { return this.#owner._inside.native.run('checkFire', id, this.#lights.count); }
}

// ---- Ground ----

/** One of up to four materials that the ground is made of. */
export interface TerrainLayer extends Input<Material> {
  /** Metres after which its pictures repeat. @defaultValue 4 */
  readonly tiling?: number;
  /** Its colour. When one layer has a picture of a kind, all of them need one, of the same size. */
  readonly colour?: ImageSource;
  readonly normalMap?: ImageSource;
  /** Occlusion, roughness and metal in red, green and blue. */
  readonly surface?: ImageSource;
}
/** What {@link Renderer.createTerrain} takes. */
export interface TerrainOptions extends Input<Heights>, Input<TerrainSettings> {
  readonly name?: string;
  /** How many heights lie along +x, from 2 to 16385. */
  readonly columns: number;
  /** How many rows of them lie along +z. */
  readonly rows: number;
  /** Heights in metres, row by row. */
  readonly metres?: Float32Array | readonly number[];
  /** Or 16-bit heights, each times `metresPerCode`. */
  readonly codes?: Uint16Array;
  /** How much of each layer lies at a height: four bytes for each, in the order of `layers`. */
  readonly weights?: Uint8Array | Uint8ClampedArray;
  /** One material for all of it. With `layers`, leave it out. */
  readonly material?: Input<Material>;
  /** One to four materials that `weights` blends. The promise then waits until they can draw. */
  readonly layers?: readonly TerrainLayer[];
}
/** Where a line meets the ground. */
export interface TerrainHit {
  /** Metres from the start of the line. */
  readonly distance: number;
  readonly position: Vector3Tuple;
  readonly normal: Vector3Tuple;
}

/** Ground from a grid of heights. It draws near parts finer than far ones. Make it with {@link Renderer.createTerrain}. */
export class Terrain {
  readonly columns: number;
  readonly rows: number;
  /** Metres between two heights. */
  readonly spacing: number;
  /** The place of the first height, at height 0. */
  readonly origin: Vector3Tuple;
  /** The model and its one copy, for `renderer.pick`, `cameras.ignore` and `material`. The copy must not move. */
  readonly model: Model;
  readonly object: SceneObject;
  readonly #owner: Renderer;
  readonly #id: number;
  #removed = false;
  /** @internal */
  constructor(owner: Renderer, id: number, model: Model, object: SceneObject, options: { columns: number; rows: number; spacing: number; origin: Vector3Tuple }) {
    this.#owner = owner;
    this.#id = id;
    this.model = model;
    this.object = object;
    ({ columns: this.columns, rows: this.rows, spacing: this.spacing, origin: this.origin } = options);
  }
  get alive(): boolean { return !this.#removed && !this.#owner.disposed; }

  /** The height at a place in metres, on the surface that is drawn, or null beside the ground. */
  height(x: number, z: number): number | null {
    const at = this.#run('groundHeight', x, z);
    return at ? round(this.#floats()[at >> 2]!) : null;
  }
  /** Which way the ground faces there, or null beside it. */
  normal(x: number, z: number): Vector3Tuple | null {
    const at = this.#run('groundHeight', x, z);
    return at ? triple(this.#floats(), (at >> 2) + 1) : null;
  }
  /** Where a line first meets the ground, or null. */
  raycast(origin: Vec3, direction: Vec3, reach = 1000): TerrainHit | null {
    const way = three(direction, 'The direction of a ray'), length = Math.hypot(...way);
    if (!(length > 0) || !(reach > 0)) fail('option', 'A ray takes a direction that is not zero and a reach above 0');
    const at = this.#run('groundRay', ...three(origin, 'The origin of a ray'), way[0] / length, way[1] / length, way[2] / length, reach) >> 2;
    return at ? Object.freeze({ distance: round(this.#floats()[at]!), position: triple(this.#floats(), at + 1), normal: triple(this.#floats(), at + 4) }) : null;
  }
  /** Every height in metres, row by row. A copy, for `world.shape({ heights })` of `raysynapse/physics`. */
  heights(): Float32Array {
    const at = this.#run('groundHeights') >> 2;
    return this.#floats().slice(at, at + this.columns * this.rows);
  }
  /** Change the heights of a rectangle, for a crater or a trench. Returns what the change cost. */
  edit(column: number, row: number, columns: number, rows: number, metres: Float32Array | readonly number[]): TerrainCost {
    const given = metres instanceof Float32Array ? metres : Float32Array.from(metres);
    if (given.length !== columns * rows) fail('option', `terrain.edit takes ${columns * rows} heights for ${columns} columns and ${rows} rows, not ${given.length}`);
    return this.#change('editGround', column, row, columns, rows, given);
  }
  /** Change how much of each layer lies in a rectangle, four bytes for each height. */
  paint(column: number, row: number, columns: number, rows: number, weights: Uint8Array | Uint8ClampedArray): TerrainCost {
    if (weights.length !== columns * rows * 4) fail('option', `terrain.paint takes ${columns * rows * 4} bytes for ${columns} columns and ${rows} rows, not ${weights.length}`);
    return this.#change('paintGround', column, row, columns, rows, weights);
  }
  /** What the last frame drew of it. */
  get stats(): TerrainCost { return snapshot(this.#owner._inside.native, 'TerrainCost', this.#run('groundCost')); }
  /** Take it out of the scene and free its memory. */
  remove(): void {
    this.#run('removeGround');
    this.#removed = true;
    this.#owner._inside.forget([this.model]);
  }

  #change(call: 'editGround' | 'paintGround', column: number, row: number, columns: number, rows: number, data: ArrayBufferView): TerrainCost {
    if (![column, row, columns, rows].every((n) => Number.isInteger(n) && n >= 0)) fail('option', 'The rectangle of a terrain takes whole numbers from 0: column, row, columns and rows');
    const { native } = this.#owner._inside;
    return snapshot(native, 'TerrainCost', native.lend([data], (at) => this.#run(call, column, row, columns, rows, at!)));
  }
  #floats(): Float32Array { return this.#owner._inside.native.memory.HEAPF32; }
  #run(call: 'groundHeight' | 'groundRay' | 'groundHeights' | 'groundCost' | 'editGround' | 'paintGround' | 'removeGround', ...given: number[]): number {
    if (this.#removed) fail('removed', 'This terrain was removed from the scene');
    return (this.#owner._inside.native.run as (name: string, ...all: number[]) => number).call(this.#owner._inside.native, call, this.#id, ...given);
  }
}

// ---- Levels ----

/** What {@link Renderer.loadLevel} takes. */
export interface LevelOptions {
  /** A name for messages. The file name by default. */
  readonly name?: string;
  /** Make lamps of the point and spot lights of the level. @defaultValue true */
  readonly lights?: boolean;
  /** Let the first sun of the level light the scene. @defaultValue true */
  readonly sun?: boolean;
  /** The address of the `.pages` file of a level that was imported with `--stream`. */
  readonly pages?: string | URL;
  readonly signal?: AbortSignal;
}
/** A custom property of Blender. A group has names with dots, such as `collider.shape`. */
export type LevelValue = boolean | number | string | readonly number[];
/** One object, empty, light or camera of a level. */
export interface LevelNode extends Pose {
  readonly name: string;
  /** Metres and turns in the world, with those of its parents. */
  readonly position: Vector3Tuple;
  readonly scale: Vector3Tuple;
  /** The number of the node above it in {@link Level.nodes}, or null. */
  readonly parent: number | null;
  /** Its custom properties, such as `{ spawn: 'player' }`. */
  readonly properties: Readonly<Record<string, LevelValue>>;
  /** Its copy in the scene, when it has a shape. */
  readonly object: SceneObject | null;
  /** Its lamp, when it is a point or spot light. */
  readonly light: Light | null;
  /** True for a camera. See {@link Level.view}. */
  readonly camera: boolean;
}
/** How a camera of a level looks. `Object.assign(renderer.camera, view)` looks through it. */
export interface LevelView {
  readonly position: Vector3Tuple;
  readonly direction: Vector3Tuple;
  readonly up: Vector3Tuple;
  readonly fov: number;
  readonly near: number;
  readonly far: number;
  readonly orthographicHeight: number;
}

interface NativeNode { name: string; parent: number; place: number[]; object: number; model: number; light: number; camera: number; properties: Record<string, LevelValue> }

/** A level that was laid out in Blender. Load it with {@link Renderer.loadLevel}. */
export class Level {
  readonly name: string;
  /** Everything in it, parents before children. */
  readonly nodes: readonly LevelNode[];
  /** Each shape once, however many copies it has. */
  readonly models: readonly Model[];
  /** Its point and spot lights as lamps of the scene. Empty with `lights: false`. */
  readonly lights: readonly Light[];
  /** Where its first sun stands and its light in lux, for `renderer.lighting`. */
  readonly sun: { readonly direction: Vector3Tuple; readonly radiance: Vector3Tuple } | null;
  /** Names of its cameras, for {@link view}. */
  readonly cameras: readonly string[];
  /** Cameras that move in Blender, as shots for `cameras.film`. */
  readonly shots: readonly (Shot & { readonly name: string })[];
  /** What the importer left out or changed, one line each. */
  readonly notes: readonly string[];
  readonly #owner: Renderer;
  readonly #id: number;
  #removed = false;
  /** @internal */
  constructor(owner: Renderer, id: number, notes: readonly string[], lights: boolean, adopt: (model: Model, id: number, place: readonly number[]) => SceneObject, lamp: (at: number) => Light) {
    const { native } = owner._inside;
    this.#owner = owner;
    this.#id = id;
    this.notes = Object.freeze([...notes]);
    const { name, nodes, models } = native.run('levelNodes', id) as { name: string; nodes: NativeNode[]; models: { id: number; name: string }[] };
    this.name = name;
    this.models = Object.freeze(models.map((model) => new Model(owner, model.id, model.name)));
    const size = native.layout.get('LightSettings')!.size, count = lights ? native.run('levelLightCount', id) : 0;
    this.lights = Object.freeze(Array.from({ length: count }, (_, i) => lamp(native.run('levelLights', id) + i * size)));
    this.nodes = Object.freeze(nodes.map((node) => {
      const [x, y, z, qx, qy, qz, qw, sx, sy, sz] = node.place.map(round) as [number, number, number, number, number, number, number, number, number, number];
      return Object.freeze({
        name: node.name, parent: node.parent < 0 ? null : node.parent, position: Object.freeze([x, y, z] as const), rotation: Object.freeze([qx, qy, qz, qw] as const), scale: Object.freeze([sx, sy, sz] as const),
        properties: Object.freeze(node.properties), object: node.object < 0 ? null : adopt(this.models[node.model]!, node.object, node.place), light: this.lights[node.light] ?? null, camera: node.camera >= 0,
      });
    }));
    this.cameras = Object.freeze(this.nodes.filter((node) => node.camera).map((node) => node.name));
    const sun = native.run('levelSun', id) >> 2, { HEAPF32 } = native.memory;
    this.sun = sun ? Object.freeze({ direction: triple(HEAPF32, sun), radiance: triple(HEAPF32, sun + 3) }) : null;
    const key = native.layout.get('CameraKey')!.size;
    this.shots = Object.freeze((native.run('levelShots', id) as { name: string; keys: number; seconds: number; handheld: number; frame: number }[]).map(({ keys, ...shot }, i) => {
      const first = native.run('levelKeys', id, i);
      return Object.freeze({ ...shot, keys: Object.freeze(Array.from({ length: keys }, (_, k) => snapshot(native, 'CameraKey', first + k * key))) });
    }));
  }
  get alive(): boolean { return !this.#removed && !this.#owner.disposed; }
  /** The first node with this name, or null. */
  find(name: string): LevelNode | null { return this.nodes.find((node) => node.name === name) ?? null; }
  /** Every node with this custom property: `level.having('spawn')`. */
  having(property: string): readonly LevelNode[] { return this.nodes.filter((node) => Object.hasOwn(node.properties, property)); }
  /** The node that a copy in the scene belongs to, for example one that `renderer.pick` found. */
  nodeOf(object: SceneObject): LevelNode | null { return this.nodes.find((node) => node.object === object) ?? null; }
  /** What a camera of the level sees, by name or number. */
  view(camera: string | number): LevelView {
    const { native } = this.#owner._inside, index = typeof camera === 'number' ? camera : this.cameras.indexOf(camera);
    if (!(Number.isInteger(index) && index >= 0 && index < this.cameras.length)) fail('option', this.cameras.length ? `The level has no camera ${camera}.${nearest(String(camera), this.cameras) || ` It has ${this.cameras.join(', ')}`}` : 'The level has no cameras');
    const at = native.run('levelCamera', this._id, index, 1) >> 2, f = native.memory.HEAPF32;
    return Object.freeze({ position: triple(f, at), direction: triple(f, at + 3), fov: round(f[at + 6]!), near: round(f[at + 8]!), far: round(f[at + 9]!), up: triple(f, at + 10), orthographicHeight: round(f[at + 13]!) });
  }
  /** A film of all its shots, or of those named, in that order. */
  film(names?: readonly string[]): Film {
    const shots = names ? names.map((name) => this.shots.find((shot) => shot.name === name) ?? fail('option', `The level has no film shot ${name}. Its camera must move, or have the property seconds`)) : this.shots;
    return this.#owner.cameras.film(shots.map(({ name: _, ...shot }) => shot));
  }
  /** Take it out of the scene, with its lamps and every copy of its models. */
  remove(): void {
    const id = this._id;
    this.#removed = true;
    for (const light of this.lights) if (light.alive) light.remove();
    this.#owner._inside.forget(this.models);
    this.#owner._inside.native.run('removeLevel', id);
  }
  /** @internal */
  get _id(): number { return this.alive ? this.#id : fail(this.#owner.disposed ? 'disposed' : 'removed', `The level ${this.name} was removed from the scene`); }
}

/** @internal Fill the drafts that makeGround reads. */
export function draftGround(native: Native, options: TerrainOptions): void {
  const { origin, spacing, metresPerCode, chunk, pixelError, chunks, tiling } = options, some = (all: Record<string, unknown>): object => Object.fromEntries(Object.entries(all).filter(([, value]) => value !== undefined));
  const heights = native.run('root', 'heights'), settings = native.run('root', 'groundSettings');
  replace(makeView(native, 'Heights', () => heights, 'terrain'), some({ origin, spacing, metresPerCode }));
  replace(makeView(native, 'TerrainSettings', () => settings, 'terrain'), some({ chunk, pixelError, chunks, tiling }));
}
