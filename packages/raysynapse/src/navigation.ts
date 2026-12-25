// Pathfinding for a page: engine/navigation/navigation.hpp and crowd.hpp under the same names. Import it from
// 'raysynapse/navigation'. It works without the renderer and downloads its own small module.
import { Desk, type DeskModule } from './desk.js';
import { fail } from './errors.js';
import { components } from './math.js';
import { enums, structs, type AgentSettings, type CrowdSettings, type Doing, type Go, type Is, type LinkSettings, type Reach, type Settings, type Stats, type Who, type Why } from './navigation.gen.js';
import { copyOf } from './options.js';
import type { Input, Quat, Vec2, Vec3, Vector3Tuple } from './types.js';
import { compile, guard, lend, locate, once, start } from './wasm.js';

export { RaySynapseError, type ErrorCode } from './errors.js';
export type { AgentSettings, Body, CrowdSettings, Doing, Go, Is, LinkSettings, Reach, Settings, Stats, Who, Why } from './navigation.gen.js';
export type { Input, Quat, Vec3, Vector3Tuple } from './types.js';

/** What {@link createMap} takes. */
export interface MapOptions extends Input<Settings> {
  /** The address of the `dist` folder, when your bundler or server puts `raysynapse-navigation.wasm` somewhere else. */
  readonly assetBase?: string | URL;
}
/** Triangles to walk on, such as `{ positions: model.triangles() }`. Seen from above, the corners of ground run anticlockwise. */
export interface Mesh {
  /** Three numbers a point, in metres. */
  readonly positions: Float32Array | readonly number[];
  /** Three corners a triangle. Without them every three points are one. */
  readonly indices?: Uint32Array | Uint16Array | readonly number[] | null;
  /** Your number below 32 for this ground, such as mud. {@link Walker.price} says what it costs. @defaultValue 0 */
  readonly kind?: number;
  /** False for what only stands in the way, such as a statue. @defaultValue true */
  readonly walkable?: boolean;
}
/** Where something is. A copy from `renderer.spawn` is one. */
export interface Place {
  readonly position?: Vec3;
  readonly rotation?: Quat;
}
/** The room that an obstacle, a door or a zone takes, around its place: the size of a box, an upright cylinder, or the points of a convex body, three numbers each. */
export type Shape = { readonly box: Vec3 } | { readonly height: number; readonly radius: number } | { readonly hull: Float32Array | readonly number[] };

/** Something that the map gave out. The number stays the same when the same calls build the map again, so a save can keep it: `{ type, number, map: map.id }`. */
export interface Handle<Type extends HandleType> { readonly type: Type; readonly number: number; readonly map: number }
export type HandleType = 'ground' | 'obstacle' | 'zone' | 'door' | 'link';
export type Ground = Handle<'ground'>;
export type Obstacle = Handle<'obstacle'>;
export type Zone = Handle<'zone'>;
export type Door = Handle<'door'>;
export type Link = Handle<'link'>;

/** What this walker may do and likes. */
export interface Walker extends Input<Who> {
  /** Of a metre on each kind of ground, from kind 0 on. 2 is avoided, and `Infinity` is not entered. What the list leaves out costs 1. */
  readonly price?: readonly number[];
}
/** A place on the ground. */
export interface Spot {
  readonly at: Vector3Tuple;
  /** For the calls that take a spot. Only until the ground there changes. */
  readonly polygon: number;
  readonly kind: number;
}
export interface Corner {
  readonly at: Vector3Tuple;
  /** From here to the next corner it goes over this link. */
  readonly link: Link | null;
}
export interface Path {
  /**
   * - `complete`: it reaches the goal
   * - `ends`: there is no way, or no ground at the goal. The path goes to the nearest place that can be reached
   * - `notLoaded`: the way leads over ground that is not loaded, as far as the map knows. The path goes to the last place before it. Ask again later
   * - `none`: there is no ground at the start
   */
  readonly is: Is;
  /** From the start to the end. */
  readonly corners: readonly Corner[];
  /** Metres on the ground, without links. */
  readonly length: number;
  /** At `speed` of the walker, with links. */
  readonly seconds: number;
  /** For `notLoaded`: what has to be loaded for it to go on, and the metres from its end to the goal, roughly. */
  readonly missing: Vector3Tuple | null;
  readonly rest: number;
  /** Polygons that it took. */
  readonly searched: number;
  /** For {@link NavigationMap.fresh}. */
  readonly version: number;
  readonly polygons: Uint32Array;
}
export interface Hit {
  readonly wall: boolean;
  /** Where the wall is, or the end of the line. */
  readonly at: Vector3Tuple;
  /** Of the wall, away from it. */
  readonly normal: Vector3Tuple;
  readonly distance: number;
}
/** A part of the world from above. A tile belongs to the part that its middle is in, so parts that touch share none. Let the outer ones reach a few metres beyond the world. */
export interface Area {
  /** x and z. */
  readonly low: Vec2;
  readonly high: Vec2;
}
/** How reading baked ground went. */
export interface Report {
  readonly ok: boolean;
  readonly tiles: number;
  /** Tiles that were not taken, and why. */
  readonly refused: readonly { readonly x: number; readonly z: number; readonly why: string }[];
  /** When nothing could be read. */
  readonly why: string;
}
export interface AgentOptions extends Input<AgentSettings> {
  /** Its `speed` is that of the agent. */
  readonly who?: Omit<Walker, 'speed'>;
}
/** An agent has begun to cross a link in this update. */
export interface Crossing {
  readonly agent: Agent;
  readonly link: Link;
  readonly kind: number;
  readonly from: Vector3Tuple;
  readonly to: Vector3Tuple;
  readonly seconds: number;
}

/** @internal The methods in native/navigation.cpp. bindings.test.mjs compares the names. */
export interface NativeWays {
  add(points: number, count: number, indices: number, corners: number, kind: number, walkable: boolean, place: number): number;
  block(kind: number, numbers: number, count: number, place: number, saved: boolean): number;
  mark(kind: number, numbers: number, count: number, place: number, ground: number): number;
  door(kind: number, numbers: number, count: number, place: number, keys: number): number;
  link(): number;
  remove(what: number, number: number, of: number): void;
  open(link: boolean, number: number, of: number, open: boolean): void;
  isOpen(number: number, of: number): boolean;
  update(): void;
  finish(): void;
  bake(...area: Four): Uint8Array;
  load(at: number, size: number): Report;
  stream(at: number, size: number): Report;
  unload(...area: Four): void;
  loaded(x: number, y: number, z: number, side: number): boolean;
  bakeOverview(side: number): Uint8Array;
  loadOverview(at: number, size: number): Report;
  save(): Uint8Array;
  restore(at: number, size: number): boolean;
  nearest(...at: Three): number;
  path(...places: Six): number;
  find(...places: Six): number;
  take(ticket: number): number;
  fresh(polygons: number, count: number, links: number, crossed: number, version: number): boolean;
  reaches(...places: Six): boolean;
  line(x: number, y: number, z: number, polygon: number, ...to: Three): number;
  wall(x: number, y: number, z: number, polygon: number, within: number): number;
  slide(x: number, y: number, z: number, polygon: number, ...to: Three): number;
  random(roll: () => number, near: boolean, x: number, y: number, z: number, within: number): number;
  id(): number;
  stats(): number;
  problems(): number;
  problem(index: number): string;
}
/** @internal */
export interface NativeCrowd {
  add(): number;
  remove(agent: number): void;
  change(agent: number): void;
  go(agents: number, count: number, ...goal: Three): void;
  follow(agent: number, whom: number, distance: number): void;
  stop(agent: number): void;
  place(agent: number, ...at: Three): void;
  moved(agent: number, ...places: Six): void;
  finish(agent: number): void;
  abort(agent: number, ...at: Three): void;
  look(...from: Three): void;
  update(seconds: number): void;
  count(): number;
  agents(): number;
  state(agent: number): number;
  crossings(): number;
  save(): Uint8Array;
  restore(at: number, size: number): boolean;
}
type Three = [x: number, y: number, z: number];
type Four = [x: number, z: number, a: number, b: number];
type Six = [...Three, a: number, b: number, c: number];
interface Owned { delete(): void }
interface Module extends DeskModule {
  Ways: new () => NativeWays & Owned;
  Crowd: new (ways: NativeWays) => NativeCrowd & Owned;
  prices(at: number, count: number): void;
}

const what = 'Pathfinding';
const handles: readonly HandleType[] = ['ground', 'obstacle', 'zone', 'door', 'link']; // As native/navigation.cpp counts them.
const four = (area: Area | undefined, name: string): Four => !area ? [-Infinity, -Infinity, Infinity, Infinity] : [...components(area.low, 2, `${name}.low`), ...components(area.high, 2, `${name}.high`)] as unknown as Four;
const bytesOf = (value: Uint8Array | ArrayBuffer): Uint8Array => (value instanceof ArrayBuffer ? new Uint8Array(value) : value);
const three = (value: Vec3, name: string): Three => components(value, 3, name) as Three;
const floats = (value: Float32Array | readonly number[], name: string): Float32Array => {
  const out = value instanceof Float32Array ? value : Float32Array.from(value ?? []);
  return out.length % 3 || !out.length ? fail('option', `${name} takes three numbers for each point, and got ${out.length}`) : out;
};
function placeOf(place: Place | undefined, name: string, scaled = false): Float32Array {
  const { position = [0, 0, 0], rotation = [0, 0, 0, 1] } = place ?? {}, scale = (scaled && (place as { scale?: Vec3 | number } | undefined)?.scale) || 1;
  return Float32Array.of(...components(position, 3, `${name}.position`), ...components(rotation, 4, `${name}.rotation`), ...(typeof scale === 'number' ? [scale, scale, scale] : components(scale, 3, `${name}.scale`)));
}
function shapeOf(shape: Shape, name: string): [kind: number, numbers: Float32Array] {
  if ('box' in shape) return [0, Float32Array.from(components(shape.box, 3, `${name}.box`))];
  if ('hull' in shape) return [2, floats(shape.hull, `${name}.hull`)];
  return [1, Float32Array.of(shape.height, shape.radius)];
}

const desks = new Map<string, Promise<Desk<Module>>>();

/**
 * Make an empty map. Add ground to it, call `finish()` while your level loads and then `update()` in every step of the
 * game. It also works in a worker.
 */
export async function createMap(options: MapOptions = {}): Promise<NavigationMap> {
  if (typeof document === 'undefined' && !('WorkerGlobalScope' in globalThis)) fail('unsupported', 'Pathfinding runs in a browser. Call createMap there, not on a server');
  const { assetBase, ...settings } = options, url = locate('raysynapse-navigation.wasm', () => new URL('./raysynapse-navigation.wasm', import.meta.url), assetBase);
  const desk = await once(desks, url, async () => {
    const [{ default: create }, code] = await Promise.all([import('./raysynapse-navigation.js'), compile(url)]);
    return new Desk(await start<Module>(create, code), structs, enums);
  });
  return new NavigationMap(desk, settings);
}

/** Where somebody can walk, and the way there. Metres, seconds and radians, with y up. Make it with {@link createMap}. */
export class NavigationMap {
  readonly #desk: Desk<Module>;
  readonly #waiting = new Map<number, { readonly done: (path: Path) => void; readonly failed: (error: unknown) => void }>();
  readonly #crowds = new Set<Crowd>();
  #ways: (NativeWays & Owned) | null;
  #told = 0; // Problems that the console has seen.
  /** For handles that a save kept: `{ type: 'door', number, map: map.id }`. */
  readonly id: number;
  /** @internal */
  constructor(desk: Desk<Module>, settings: Input<Settings>) {
    this.#desk = desk;
    desk.give('Settings', settings, 'createMap');
    this.#ways = guard(desk.module, what, () => new desk.module.Ways());
    this.id = this.#ways.id();
  }

  /** Put triangles into the ground. They are copied. With a place that has a `scale`, such as a copy from `renderer.spawn`, they are scaled too. */
  add(mesh: Mesh, place?: Place & { readonly scale?: Vec3 | number }): Ground {
    const { positions, indices, kind = 0, walkable = true } = mesh, points = floats(positions, 'add: positions');
    const order = !indices ? null : indices instanceof Uint32Array ? indices : Uint32Array.from(indices);
    return this.#handle('ground', this.#lend([points, order, placeOf(place, 'add', true)], (ways, at, corners, where) => ways.add(at!, points.length / 3, corners!, order?.length ?? 0, kind, walkable, where!)));
  }
  /** Take ground, an obstacle, a zone, a door or a link away again. */
  remove(handle: Handle<HandleType>): void { this.#run((ways) => ways.remove(handles.indexOf(handle.type), handle.number, handle.map)); }
  /** Once in every step of the game: new ground, obstacles and the answers of `find` appear here and nowhere else. */
  update(): void {
    this.#run((ways) => ways.update());
    for (const [ticket, { done }] of this.#waiting) {
      const at = this.#run((ways) => ways.take(ticket));
      if (at) this.#waiting.delete(ticket), done(this.#path(at));
    }
    this.#tell();
  }
  /** Build everything that waits, now. For loading. */
  finish(): void { this.#run((ways) => ways.finish()), this.#tell(); }
  /** The finished ground as bytes for {@link load}, so that a page does not have to build it. With an area, only that part. */
  bake(area?: Area): Uint8Array { return this.#run((ways) => ways.bake(...four(area, 'bake'))); }
  /** At once, and beside what is there. */
  load(baked: Uint8Array | ArrayBuffer): Report { return this.#read('load', baked); }

  /** The same, but a few tiles in every `update`, for a world that is loaded while the game plays. Damaged tiles are in {@link problems}. */
  stream(baked: Uint8Array | ArrayBuffer): Report { return this.#read('stream', baked); }
  /** Take out what was loaded there, a few tiles in every `update`. Obstacles, doors and links there wait for its return. Without an area it is everything. */
  unload(area?: Area): void { this.#run((ways) => ways.unload(...four(area, 'unload'))); }
  /** False if ground that the map knows of is missing around this place. */
  loaded(point: Vec3, side = 1): boolean { return this.#run((ways) => ways.loaded(...three(point, 'loaded'), side)); }
  /** Regions of about `side` metres and the ways between them, for {@link loadOverview}. Make it while the whole world is there. */
  bakeOverview(side = 100, who?: Walker): Uint8Array { return this.#ask(who, undefined, (ways) => ways.bakeOverview(side)); }
  /** With it the map knows of ground that is not loaded, and paths over it say `notLoaded`. Without it, it knows only what it had once. */
  loadOverview(baked: Uint8Array | ArrayBuffer): Report { return this.#read('loadOverview', baked); }

  /** Nobody walks there, and in the room of a body around it. With `saved` false it is left out of `save`, for what the game puts there again by itself after a load. */
  block(shape: Shape, place?: Place, saved = true): Obstacle { return this.#handle('obstacle', this.#shape('block', shape, place, (ways, kind, at, count, where) => ways.block(kind, at, count, where, saved))); }
  /** Make the ground there another kind, such as mud. */
  mark(shape: Shape, kind: number, place?: Place): Zone { return this.#handle('zone', this.#shape('mark', shape, place, (ways, form, at, count, where) => ways.mark(form, at, count, where, kind))); }
  /** A door is shut at first. `keys` are bits: whoever has one of them in {@link Who.keys} goes through anyway. */
  door(shape: Shape, place?: Place, keys = 0): Door { return this.#handle('door', this.#shape('door', shape, place, (ways, kind, at, count, where) => ways.door(kind, at, count, where, keys))); }
  /** A way that is no ground: a jump, a ladder, a lift. */
  link(settings: Input<LinkSettings>): Link { return this.#run((ways) => (this.#desk.give('LinkSettings', settings, 'link'), this.#handle('link', ways.link()))); }
  /** Open or shut a door or a link. It counts at once. */
  open(handle: Door | Link, open: boolean): void { this.#run((ways) => ways.open(handle.type === 'link', handle.number, handle.map, open)); }
  isOpen(door: Door): boolean { return this.#run((ways) => ways.isOpen(door.number, door.map)); }

  /** Obstacles, zones, doors and links with their numbers, for a saved game. The ground itself comes from the level. */
  save(): Uint8Array { return this.#run((ways) => ways.save()); }
  /** False if the bytes are damaged, and then nothing changes. */
  restore(saved: Uint8Array): boolean { return this.#lend([saved], (ways, at) => ways.restore(at!, saved.length)); }

  /** The ground next to a point, or null. */
  nearest(point: Vec3, reach?: Input<Reach>, who?: Walker): Spot | null { return this.#ask(who, reach, (ways) => this.#spot(ways.nearest(...three(point, 'nearest')))); }
  /** The best way, now. */
  path(from: Vec3, to: Vec3, who?: Walker, reach?: Input<Reach>): Path { return this.#ask(who, reach, (ways) => this.#path(ways.path(...three(from, 'path: from'), ...three(to, 'path: to')))); }
  /** The same for later: it waits its turn in `update`, where `searched` of the map's settings says how much is done in one step. */
  find(from: Vec3, to: Vec3, who?: Walker, reach?: Input<Reach>): Promise<Path> {
    const ticket = this.#ask(who, reach, (ways) => ways.find(...three(from, 'find: from'), ...three(to, 'find: to')));
    return new Promise((done, failed) => this.#waiting.set(ticket, { done, failed }));
  }
  /** False when something on the way of a path has changed since. */
  fresh(path: Path, who?: Walker): boolean {
    const links = Uint32Array.from(path.corners.flatMap(({ link }) => (link ? [link.number] : [])));
    return this.#ask(who, undefined, () => this.#lend([path.polygons, links], (ways, polygons, crossed) => ways.fresh(polygons!, path.polygons.length, crossed!, links.length, path.version)));
  }
  /** Whether there is a way. Much cheaper than the path. */
  reaches(from: Vec3, to: Vec3, who?: Walker, reach?: Input<Reach>): boolean { return this.#ask(who, reach, (ways) => ways.reaches(...three(from, 'reaches: from'), ...three(to, 'reaches: to'))); }
  /** Straight on over the ground, up to the first wall. */
  line(from: Spot, to: Vec3, who?: Walker): Hit { return this.#ask(who, undefined, (ways) => this.#hit(ways.line(...three(from.at, 'line: from'), from.polygon, ...three(to, 'line: to')))); }
  /** The nearest wall. */
  wall(at: Spot, within: number, who?: Walker): Hit { return this.#ask(who, undefined, (ways) => this.#hit(ways.wall(...three(at.at, 'wall: at'), at.polygon, within))); }
  /** Move over the ground as far as walls allow, and along them. */
  slide(from: Spot, to: Vec3, who?: Walker): Spot { return this.#ask(who, undefined, (ways) => this.#spot(ways.slide(...three(from.at, 'slide: from'), from.polygon, ...three(to, 'slide: to')))!); }
  /** Some place, and everywhere is equally likely. Null when there is no ground. */
  random(roll: () => number = Math.random, who?: Walker): Spot | null { return this.#ask(who, undefined, (ways) => this.#spot(ways.random(roll, false, 0, 0, 0, 0))); }
  /** Some place that it can get to from here, no further away than so many metres. For who wanders about or patrols. Null without ground at `from`. */
  randomNear(from: Vec3, within: number, roll: () => number = Math.random, who?: Walker): Spot | null { return this.#ask(who, undefined, (ways) => this.#spot(ways.random(roll, true, ...three(from, 'randomNear: from'), within))); }

  /** Many who walk at once. */
  crowd(settings?: Input<CrowdSettings>): Crowd {
    return this.#run((ways) => {
      this.#desk.give('CrowdSettings', settings, 'crowd');
      const made = new Crowd(this.#desk, this, new this.#desk.module.Crowd(ways), (crowd) => this.#crowds.delete(crowd));
      this.#crowds.add(made);
      return made;
    });
  }

  get stats(): Stats { return copyOf(this.#desk, 'Stats', this.#run((ways) => ways.stats())) as Stats; }
  /** What went wrong while the game played, each once, in words. The console has them too. */
  get problems(): readonly string[] { return this.#run((ways) => Array.from({ length: ways.problems() }, (_, i) => ways.problem(i))); }
  /** Its crowds end with it. */
  dispose(): void {
    for (const crowd of this.#crowds) crowd.dispose();
    this.#ways?.delete();
    this.#ways = null;
    for (const { failed } of this.#waiting.values()) try { this.#alive(); } catch (error) { failed(error); }
    this.#waiting.clear();
  }

  /** @internal */
  _who(who: Walker | undefined): void {
    const { price, ...rest } = who ?? {};
    this.#desk.give('Who', rest, 'who');
    if (!price) return;
    if (price.length > 32 || !price.every((one) => typeof one === 'number' && one >= 0)) fail('option', 'who.price takes up to 32 numbers of 0 or more, one for each kind of ground');
    lend(this.#desk.module, [Float32Array.from(price)], (at) => this.#desk.module.prices(at!, price.length));
  }
  #alive(): NativeWays { return this.#ways ?? fail('disposed', 'This map was disposed. Make another one with createMap'); }
  #run<T>(run: (ways: NativeWays) => T): T {
    const ways = this.#alive();
    return guard(this.#desk.module, what, () => run(ways));
  }
  #read(name: 'load' | 'stream' | 'loadOverview', baked: Uint8Array | ArrayBuffer): Report {
    const bytes = bytesOf(baked);
    return this.#lend([bytes], (ways, at) => ways[name](at!, bytes.length));
  }
  #lend<T>(arrays: readonly (ArrayBufferView | null)[], run: (ways: NativeWays, ...at: number[]) => T): T { return this.#run((ways) => lend(this.#desk.module, arrays, (...at) => run(ways, ...at))); }
  #ask<T>(who: Walker | undefined, reach: Input<Reach> | undefined, run: (ways: NativeWays) => T): T {
    return this.#run((ways) => {
      this._who(who);
      this.#desk.give('Reach', reach, 'reach');
      return run(ways);
    });
  }
  #shape(name: string, shape: Shape, place: Place | undefined, run: (ways: NativeWays, kind: number, at: number, count: number, where: number) => number): number {
    const [kind, numbers] = shapeOf(shape, name);
    return this.#lend([numbers, placeOf(place, name)], (ways, at, where) => run(ways, kind, at!, numbers.length, where!));
  }
  #handle<Type extends HandleType>(type: Type, number: number): Handle<Type> { return Object.freeze({ type, number, map: this.id }); }
  #tell(): void {
    const all = this.#run((ways) => ways.problems());
    for (; this.#told < all; ++this.#told) console.warn('raysynapse/navigation:', this.#run((ways) => ways.problem(this.#told)));
  }
  #spot(at: number): Spot | null {
    if (!at) return null;
    const [x, y, z, polygon, kind] = this.#desk.memory.HEAPF64.subarray(at >> 3, (at >> 3) + 5) as unknown as [...Three, number, number];
    return { at: [x, y, z], polygon, kind };
  }
  #hit(at: number): Hit {
    const n = this.#desk.memory.HEAPF64.subarray(at >> 3, (at >> 3) + 8);
    return { wall: n[0] !== 0, distance: n[1]!, at: [n[2]!, n[3]!, n[4]!], normal: [n[5]!, n[6]!, n[7]!] };
  }
  #path(at: number): Path {
    const n = this.#desk.memory.HEAPF64, i = at >> 3, corners = n[i + 5]!, first = i + 11, is = enums['Is']![n[i]!]![0] as Is;
    return {
      is, length: n[i + 1]!, seconds: n[i + 2]!, searched: n[i + 3]!, version: n[i + 4]!,
      rest: n[i + 7]!, missing: is === 'notLoaded' ? [n[i + 8]!, n[i + 9]!, n[i + 10]!] : null,
      corners: Array.from({ length: corners }, (_, c) => ({ at: [n[first + c * 4]!, n[first + c * 4 + 1]!, n[first + c * 4 + 2]!] as const, link: n[first + c * 4 + 3] ? this.#handle('link', n[first + c * 4 + 3]!) : null })),
      polygons: Uint32Array.from(n.subarray(first + corners * 4, first + corners * 4 + n[i + 6]!)),
    };
  }
}

const columns = 18; // Of an agent, as native/navigation.cpp writes them.
interface Owner {
  readonly run: <T>(run: (own: NativeCrowd) => T, changed?: Agent | 'all') => T;
  readonly give: (options: AgentOptions, name: string) => void;
  readonly go: (agents: readonly Agent[], goal: Vec3, how: Input<Go> | undefined) => void;
  /** The numbers of all agents. */
  readonly rows: () => Float64Array;
}

/** One who walks. Its places are those of the last `crowd.update`. */
export class Agent {
  readonly #owner: Owner;
  /** Stays the same in a save. See {@link Crowd.agent}. */
  readonly number: number;
  /** For your own data. The library never reads it, and a save does not keep it. */
  userData: unknown;
  /** @internal */
  _row = -1;
  /** @internal */
  constructor(owner: Owner, number: number) { this.#owner = owner, this.number = number; }
  /** False when it was removed, or a save without it was restored. */
  get alive(): boolean { return this.#owner.rows() && this._row >= 0; }

  /** On the ground. */
  get at(): Vector3Tuple { return this.#three(2); }
  /** As it really moved, for its animation. */
  get velocity(): Vector3Tuple { return this.#three(5); }
  /** As it wants to move, for a body that the game moves. */
  get wanted(): Vector3Tuple { return this.#three(8); }
  get facing(): Vector3Tuple { return this.#three(11); }
  /** The number that you gave it. */
  get tag(): number { return this.#one(1); }
  /**
   * - `standing`: it has no goal
   * - `going`
   * - `waiting`: for room on a link
   * - `crossing`: on a link
   * - `arrived`: when it is pushed away afterwards it walks back by itself, and has still arrived
   * - `stopped`: it cannot get any nearer, and `why` says why
   */
  get doing(): Doing { return enums['Doing']![this.#one(14)]![0] as Doing; }
  /**
   * - `unreachable`: there is no way to the goal, or no ground there. It goes to the nearest place
   * - `noGround`: under the agent
   * - `notLoaded`: the way goes on over ground that is not loaded. It waits there, and goes on by itself when the ground has come
   */
  get why(): Why { return enums['Why']![this.#one(15)]![0] as Why; }
  /** Metres to the goal. */
  get left(): number { return this.#one(16); }
  /** Seconds without getting on, for example in a queue. */
  get held(): number { return this.#one(17); }

  /** Give it everything anew but its place. */
  change(options: AgentOptions): void { this.#run((own) => (this.#owner.give(options, 'change'), own.change(this.number))); }
  /** Walk there. */
  go(goal: Vec3, how?: Input<Go>): void { this.#owner.go([this], goal, how); }
  follow(whom: Agent, distance = 1.5): void { this.#run((own) => own.follow(this.number, whom.number, distance)); }
  stop(): void { this.#run((own) => own.stop(this.number)); }
  /** Put it there without walking. */
  place(at: Vec3): void { this.#run((own) => own.place(this.number, ...three(at, 'place'))); }
  /** Where an agent with `driven` really is. */
  moved(at: Vec3, velocity: Vec3): void { this.#run((own) => own.moved(this.number, ...three(at, 'moved: at'), ...three(velocity, 'moved: velocity'))); }
  /** It is at the other end of its link. For agents without `crosses`. */
  finish(): void { this.#run((own) => own.finish(this.number)); }
  /** It fell off its link, or turned back. */
  abort(at: Vec3): void { this.#run((own) => own.abort(this.number, ...three(at, 'abort'))); }
  remove(): void { this.#owner.run((own) => own.remove(this.number), 'all'); }

  #run(run: (own: NativeCrowd) => void): void { this.#owner.run(run, this); }
  #one(column: number): number {
    const rows = this.#owner.rows();
    return this._row < 0 ? fail('removed', 'This agent is no longer in the crowd') : rows[this._row * columns + column]!;
  }
  #three(column: number): Vector3Tuple { return [this.#one(column), this.#one(column + 1), this.#one(column + 2)]; }
}

/** Many who walk at once: each to its own goal, around each other, through doors and over links. Make it with {@link NavigationMap.crowd}. */
export class Crowd {
  readonly #desk: Desk<Module>;
  readonly #owner: Owner;
  readonly #known = new Map<number, Agent>();
  readonly #ended: (crowd: Crowd) => void;
  readonly #map: number;
  #own: (NativeCrowd & Owned) | null;
  #rows = new Float64Array(0);
  #list: readonly Agent[] = [];
  #old = true; // The rows are from before the last change.
  /** @internal */
  constructor(desk: Desk<Module>, map: NavigationMap, own: NativeCrowd & Owned, ended: (crowd: Crowd) => void) {
    this.#desk = desk, this.#own = own, this.#ended = ended, this.#map = map.id;
    this.#owner = {
      run: (run, changed) => {
        const crowd = this.#alive(), out = guard(desk.module, what, () => run(crowd));
        if (changed === 'all') this.#old = true;
        else if (changed && !this.#old && changed._row >= 0) this.#rows.set(this.#read(crowd.state(changed.number), 1), changed._row * columns);
        return out;
      },
      give: ({ who, ...rest }, name) => {
        map._who(who);
        desk.give('AgentSettings', rest, name);
      },
      go: (agents, goal, how) => this.#owner.run((crowd) => {
        desk.give('Go', how, 'go: how');
        lend(desk.module, [Uint32Array.from(agents, (agent) => agent.number)], (at) => crowd.go(at!, agents.length, ...three(goal, 'go')));
      }, agents.length === 1 ? agents[0] : 'all'),
      rows: () => (this.#old ? this.#sync() : this.#rows),
    };
  }

  /** Add somebody. The radius cannot be more than that of the map: make a second map for larger bodies. */
  add(options: AgentOptions): Agent {
    const number = this.#owner.run((own) => (this.#owner.give(options, 'add'), own.add()), 'all'), agent = new Agent(this.#owner, number);
    this.#known.set(number, agent);
    return agent;
  }
  /** Send many together: each to its own place around the goal, at the pace of the slowest. */
  go(agents: readonly Agent[], goal: Vec3, how?: Input<Go>): void { if (agents.length) this.#owner.go(agents, goal, how); }
  /** Once in every step of the game, after `map.update()`. */
  update(seconds: number): void { this.#owner.run((own) => own.update(seconds), 'all'); }
  /** Who is near to this place, such as the camera, is moved with most care. */
  look(from: Vec3): void { this.#owner.run((own) => own.look(...three(from, 'look'))); }
  /** In the order of `add`. */
  get agents(): readonly Agent[] { return this.#owner.rows() && this.#list; }
  /** By the number that a save kept. */
  agent(number: number): Agent | null { return this.agents.find((agent) => agent.number === number) ?? null; }
  /** Who has begun to cross a link in the last update. */
  get crossings(): readonly Crossing[] {
    const at = this.#owner.run((own) => own.crossings()) >> 3, n = this.#desk.memory.HEAPF64.slice(at, at + 1 + this.#desk.memory.HEAPF64[at]! * 10);
    const agents = new Map(this.agents.map((agent) => [agent.number, agent]));
    return Array.from({ length: n[0]! }, (_, i) => {
      const [agent, link, kind, seconds, x, y, z, a, b, c] = n.subarray(1 + i * 10, 11 + i * 10) as unknown as [number, number, number, number, ...Six];
      return { agent: agents.get(agent)!, link: { type: 'link', number: link, map: this.#map }, kind, seconds, from: [x, y, z], to: [a, b, c] } satisfies Crossing;
    });
  }
  /** Agents, goals and places, but not the map. */
  save(): Uint8Array { return this.#owner.run((own) => own.save()); }
  /** False if the bytes are damaged, and then nothing changes. The agents that were there before and are in the save stay the same objects. */
  restore(saved: Uint8Array): boolean { return this.#owner.run((own) => lend(this.#desk.module, [saved], (at) => own.restore(at!, saved.length)), 'all'); }
  dispose(): void {
    this.#own?.delete();
    this.#own = null;
    this.#ended(this);
  }

  #alive(): NativeCrowd { return this.#own ?? fail('disposed', 'This crowd was disposed. Make another one with map.crowd()'); }
  #read(at: number, count: number): Float64Array { return this.#desk.memory.HEAPF64.subarray(at >> 3, (at >> 3) + count * columns); }
  #sync(): Float64Array {
    const own = this.#alive(), count = own.count();
    this.#rows = this.#read(own.agents(), count).slice();
    this.#old = false;
    for (const agent of this.#known.values()) agent._row = -1;
    this.#list = Array.from({ length: count }, (_, row) => {
      const number = this.#rows[row * columns]!;
      let agent = this.#known.get(number);
      if (!agent) this.#known.set(number, (agent = new Agent(this.#owner, number)));
      agent._row = row;
      return agent;
    });
    for (const [number, agent] of this.#known) if (agent._row < 0) this.#known.delete(number);
    return this.#rows;
  }
}
