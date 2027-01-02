// Pathfinding for a page: raysynapse/navigation/navigation.hpp and crowd.hpp under the same names. ./volume.ts has
// navigation for flying and swimming. Import it from 'raysynapse/navigation'. It works without the renderer and
// downloads its own small module.
import { Desk, type DeskModule } from './desk.js';
import { fail } from './errors.js';
import { components } from './math.js';
import { enums, structs, type AgentSettings, type CrowdSettings, type Doing, type Go, type Is, type LinkSettings, type Picture, type Reach, type Settings, type Stats, type VolumeSettings, type Who, type Why } from './navigation.gen.js';
import { copyOf } from './options.js';
import { show, type DebugTarget } from './sheet.js';
import type { Input, Quat, Vec2, Vec3, Vector3Tuple } from './types.js';
import { Volume, type FlightModule, type NativeVolume, type Owned } from './volume.js';
import { compile, guard, lend, locate, once, start } from './wasm.js';

export { RaySynapseError, type ErrorCode } from './errors.js';
export type { AgentSettings, Body, CrowdSettings, Doing, FlockSettings, FlyerSettings, Go, Is, LinkSettings, Picture, Reach, Room, Settings, Stats, VolumeSettings, VolumeStats, Who, Why } from './navigation.gen.js';
export type { DebugTarget, DebugWords } from './sheet.js';
export { Flock, Flyer, Volume, type Route } from './volume.js';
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
  /** Index below 32 of the surface type, such as mud. {@link Walker.price} defines its cost. @defaultValue 0 */
  readonly kind?: number;
  /** False for geometry that only blocks, such as a statue. @defaultValue true */
  readonly walkable?: boolean;
}
/** Where something is. A copy from `renderer.spawn` is one. */
export interface Place {
  readonly position?: Vec3;
  readonly rotation?: Quat;
}
/** For what is on a platform: the place is in its space, and moves with it. */
export interface PlaceOn extends Place {
  readonly on?: Platform | null;
}
/** The room that an obstacle, a door or a zone takes, around its place: the size of a box, an upright cylinder, or the points of a convex body, three numbers each. */
export type Shape = { readonly box: Vec3 } | { readonly height: number; readonly radius: number } | { readonly hull: Float32Array | readonly number[] };

/** A handle that the map returned. The number stays the same when the same calls build the map again, so a save can store it: `{ type, number, map: map.id }`. */
export interface Handle<Type extends HandleType> { readonly type: Type; readonly number: number; readonly map: number }
export type HandleType = 'ground' | 'obstacle' | 'zone' | 'door' | 'link' | 'platform';
export type Ground = Handle<'ground'>;
export type Obstacle = Handle<'obstacle'>;
export type Zone = Handle<'zone'>;
export type Door = Handle<'door'>;
export type Link = Handle<'link'>;
/** Ground that moves, such as a ship, a train or a lift. See {@link NavigationMap.platform}. */
export type Platform = Handle<'platform'>;

/** Abilities and costs of this walker. */
export interface Walker extends Input<Who> {
  /** Cost factor per metre on each kind of ground, from kind 0 on. 2 is avoided, and `Infinity` is not entered. Omitted kinds cost 1. */
  readonly price?: readonly number[];
}
/** A place on the ground. */
export interface Spot {
  readonly at: Vector3Tuple;
  /** For the calls that take a spot. Only until the ground there changes or moves. */
  readonly polygon: number;
  readonly kind: number;
  /** Only a crouched body fits here. */
  readonly low: boolean;
  /** The platform below, or null on static ground. */
  readonly on: Platform | null;
}
export interface Corner {
  /** In the world, when the path was given out. */
  readonly at: Vector3Tuple;
  /** From here to the next corner it goes over this link. */
  readonly link: Link | null;
  /** From here to the next corner it jumps. The curve is `top` metres above the higher end. */
  readonly jumps: boolean;
  readonly top: number;
  /** The platform that it is on, and its place there, which stays the same while that moves. {@link NavigationMap.now} says where it is now. */
  readonly on: Platform | null;
  readonly local: Vector3Tuple;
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
  /** Metres on the ground, without links and jumps. */
  readonly length: number;
  /** At `speed` of the walker, with links and jumps. */
  readonly seconds: number;
  /** For `notLoaded`: what has to be loaded for it to go on, and the metres from its end to the goal, roughly. */
  readonly missing: Vector3Tuple | null;
  readonly rest: number;
  /** Polygons that it took. */
  readonly searched: number;
  /** Version of the map, for {@link NavigationMap.fresh}. */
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
/** What {@link NavigationMap.draw} shows, and how. */
export interface PictureOptions extends Input<Picture> {
  /** The group of `renderer.debug` that it is in. @defaultValue 'navigation' */
  readonly channel?: string;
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
  /** `at` is in the space of this platform. Without it, `at` is in the world, and the agent is on whatever is there. */
  readonly on?: Platform | null;
}
export interface GoOptions extends Input<Go> {
  /** The goal is in the space of this platform, and moves with it. So does a goal in the world that is on a platform. */
  readonly on?: Platform | null;
}
export interface LinkOptions extends Input<LinkSettings> {
  /** Ends that are on a platform, in its space. Ways lead over such a link at any time, but an agent crosses it only while its ends are no further apart than `gap`, and waits for that. */
  readonly fromOn?: Platform | null;
  readonly toOn?: Platform | null;
}
/** An agent has begun to cross a link or to jump in this update. */
export interface Crossing {
  readonly agent: Agent;
  /** Null for a jump that the map has found. */
  readonly link: Link | null;
  readonly kind: number;
  readonly from: Vector3Tuple;
  readonly to: Vector3Tuple;
  readonly seconds: number;
  /** The highest point of a jump, in metres above its higher end. */
  readonly top: number;
  /** Its place from 0 at the start to 1: on the curve of a jump, or on the line of a link. */
  along(t: number): Vector3Tuple;
}

/** @internal The methods in native/navigation.cpp. bindings.test.mjs compares the names. */
export interface NativeWays {
  add(points: number, count: number, indices: number, corners: number, kind: number, walkable: boolean, place: number, ...on: On): number;
  block(kind: number, numbers: number, count: number, place: number, on: number, of: number, saved: boolean): number;
  mark(kind: number, numbers: number, count: number, place: number, on: number, of: number, ground: number): number;
  door(kind: number, numbers: number, count: number, place: number, on: number, of: number, keys: number): number;
  link(from: number, fromMap: number, to: number, toMap: number): number;
  platform(place: number): number;
  drive(number: number, of: number, place: number): void;
  pose(...platform: On): number;
  remove(what: number, number: number, of: number): void;
  open(link: boolean, number: number, of: number, open: boolean): void;
  isOpen(number: number, of: number): boolean;
  update(): void;
  finish(): void;
  bake(x: number, z: number, a: number, b: number, ...on: On): Uint8Array;
  load(at: number, size: number, ...on: On): Report;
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
  fresh(polygons: number, count: number, links: number, crossed: number, jumps: number, jumped: number, version: number): boolean;
  reaches(...places: Six): boolean;
  line(x: number, y: number, z: number, polygon: number, ...to: Three): number;
  wall(x: number, y: number, z: number, polygon: number, within: number): number;
  slide(x: number, y: number, z: number, polygon: number, ...to: Three): number;
  random(roll: () => number, near: boolean, x: number, y: number, z: number, within: number): number;
  id(): number;
  draw(): number;
  stats(): number;
  problems(): number;
  problem(index: number): string;
}
/** @internal */
export interface NativeCrowd {
  add(...on: On): number;
  remove(agent: number): void;
  change(agent: number): void;
  go(agents: number, count: number, x: number, y: number, z: number, ...on: On): void;
  follow(agent: number, whom: number, distance: number): void;
  stop(agent: number): void;
  place(agent: number, ...at: Three): void;
  moved(agent: number, ...places: Six): void;
  finish(agent: number): void;
  abort(agent: number, ...at: Three): void;
  look(...from: Three): void;
  update(seconds: number): void;
  waiting(...link: On): number;
  count(): number;
  agents(): number;
  state(agent: number): number;
  crossings(): number;
  draw(x: number, y: number, z: number, distance: number): number;
  save(): Uint8Array;
  restore(at: number, size: number): boolean;
}
type Three = [x: number, y: number, z: number];
type On = [number: number, map: number]; // A handle.
type Four = [x: number, z: number, a: number, b: number];
type Six = [...Three, a: number, b: number, c: number];
interface Module extends DeskModule, FlightModule {
  Ways: new () => NativeWays & Owned;
  Crowd: new (ways: NativeWays) => NativeCrowd & Owned;
  Volume: new (ways: NativeWays) => NativeVolume & Owned;
  prices(at: number, count: number): void;
  sheetWords(index: number): string;
}

const what = 'Pathfinding';
const handles: readonly HandleType[] = ['ground', 'obstacle', 'zone', 'door', 'link', 'platform']; // As native/navigation.cpp counts them.
const on = (handle: Handle<HandleType> | null | undefined): On => (handle ? [handle.number, handle.map] : [0, 0]);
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
  readonly #volumes = new Set<Volume>();
  #ways: (NativeWays & Owned) | null;
  #told = 0; // Number of problems already reported on the console.
  /** For handles that a save kept: `{ type: 'door', number, map: map.id }`. */
  readonly id: number;
  /** @internal */
  constructor(desk: Desk<Module>, settings: Input<Settings>) {
    this.#desk = desk;
    desk.give('Settings', settings, 'createMap');
    this.#ways = guard(desk.module, what, () => new desk.module.Ways());
    this.id = this.#ways.id();
  }

  /** Add triangles to the ground. They are copied. With a place that has a `scale`, such as a copy from `renderer.spawn`, they are scaled too. */
  add(mesh: Mesh, place?: PlaceOn & { readonly scale?: Vec3 | number }): Ground {
    const { positions, indices, kind = 0, walkable = true } = mesh, points = floats(positions, 'add: positions');
    const order = !indices ? null : indices instanceof Uint32Array ? indices : Uint32Array.from(indices);
    return this.#handle('ground', this.#lend([points, order, placeOf(place, 'add', true)], (ways, at, corners, where) => ways.add(at!, points.length / 3, corners!, order?.length ?? 0, kind, walkable, where!, ...on(place?.on))));
  }
  /** Remove ground, an obstacle, a zone, a door, a link or a platform with everything on it. */
  remove(handle: Handle<HandleType>): void { this.#run((ways) => ways.remove(handles.indexOf(handle.type), handle.number, handle.map)); }
  /** Call once in every step of the game. New ground, obstacles and the results of `find` take effect only here. */
  update(): void {
    this.#run((ways) => ways.update());
    for (const [ticket, { done }] of this.#waiting) {
      const at = this.#run((ways) => ways.take(ticket));
      if (at) this.#waiting.delete(ticket), done(this.#path(at));
    }
    for (const volume of this.#volumes) volume._answer();
    this.#tell();
  }
  /** Build everything that is pending now. For loading. */
  finish(): void { this.#run((ways) => ways.finish()), this.#tell(); }
  /** The finished ground as bytes for {@link load}, so that a page does not have to build it. With an area, only that part. With a platform, what is on that. */
  bake(area?: Area | null, platform?: Platform | null): Uint8Array { return this.#run((ways) => ways.bake(...four(area ?? undefined, 'bake'), ...on(platform))); }
  /** At once, and beside what is there. */
  load(baked: Uint8Array | ArrayBuffer, platform?: Platform | null): Report {
    const bytes = bytesOf(baked);
    return this.#lend([bytes], (ways, at) => ways.load(at!, bytes.length, ...on(platform)));
  }

  /**
   * Ground that moves, such as a ship, a train or a lift. It has its own space, whose origin is at the place. What is put
   * `on` it is given in that space. Questions are in the world, and find it where it is now. Moving costs nothing.
   */
  platform(place?: Place): Platform { return this.#handle('platform', this.#lend([placeOf(place, 'platform')], (ways, at) => ways.platform(at!))); }
  /** In every step in which it moves, before `update`. */
  drive(platform: Platform, place: Place): void { this.#lend([placeOf(place, 'drive')], (ways, at) => ways.drive(...on(platform), at!)); }
  /** Where it is. */
  pose(platform: Platform): { readonly position: Vector3Tuple; readonly rotation: readonly [x: number, y: number, z: number, w: number] } {
    const at = this.#run((ways) => ways.pose(...on(platform))) >> 3, [x, y, z, a, b, c, w] = this.#desk.memory.HEAPF64.subarray(at, at + 7) as unknown as [...Six, number];
    return { position: [x, y, z], rotation: [a, b, c, w] };
  }
  /** Where the corner of a path is now, when its platform has moved. */
  now(corner: Corner): Vector3Tuple {
    if (!corner.on) return [...corner.at];
    const { position: [x, y, z], rotation: [a, b, c, w] } = this.pose(corner.on), [i, j, k] = corner.local;
    const u = 2 * (b * k - c * j), v = 2 * (c * i - a * k), t = 2 * (a * j - b * i);
    return [x + i + w * u + b * t - c * v, y + j + w * v + c * u - a * t, z + k + w * t + a * v - b * u];
  }

  /** The same, but a few tiles in every `update`, for a world that is loaded while the game plays. Damaged tiles are in {@link problems}. */
  stream(baked: Uint8Array | ArrayBuffer): Report { return this.#read('stream', baked); }
  /** Take out what was loaded there, a few tiles in every `update`. Obstacles, doors and links there wait for its return. Without an area it is everything. */
  unload(area?: Area): void { this.#run((ways) => ways.unload(...four(area, 'unload'))); }
  /** False if ground that the map knows of is not loaded around this place. */
  loaded(point: Vec3, side = 1): boolean { return this.#run((ways) => ways.loaded(...three(point, 'loaded'), side)); }
  /** Regions of about `side` metres and the ways between them, for {@link loadOverview}. Make it while the whole world is there. */
  bakeOverview(side = 100, who?: Walker): Uint8Array { return this.#ask(who, undefined, (ways) => ways.bakeOverview(side)); }
  /** Lets the map know about ground that is not loaded, so that paths over it report `notLoaded`. Without it, only ground that was loaded before is known. */
  loadOverview(baked: Uint8Array | ArrayBuffer): Report { return this.#read('loadOverview', baked); }

  /** Exclude the shape and the radius of a body around it. With `saved` false it is left out of `save`, for obstacles that the game recreates after a load. */
  block(shape: Shape, place?: PlaceOn, saved = true): Obstacle { return this.#handle('obstacle', this.#shape('block', shape, place, (ways, kind, at, count, where) => ways.block(kind, at, count, where, ...on(place?.on), saved))); }
  /** Make the ground there another kind, such as mud. */
  mark(shape: Shape, kind: number, place?: PlaceOn): Zone { return this.#handle('zone', this.#shape('mark', shape, place, (ways, form, at, count, where) => ways.mark(form, at, count, where, ...on(place?.on), kind))); }
  /** A door is shut at first. `keys` are bits: whoever has one of them in {@link Who.keys} goes through anyway. */
  door(shape: Shape, place?: PlaceOn, keys = 0): Door { return this.#handle('door', this.#shape('door', shape, place, (ways, kind, at, count, where) => ways.door(kind, at, count, where, ...on(place?.on), keys))); }
  /** A connection without ground: a jump, a ladder, a lift. */
  link({ fromOn, toOn, ...settings }: LinkOptions): Link { return this.#run((ways) => (this.#desk.give('LinkSettings', settings, 'link'), this.#handle('link', ways.link(...on(fromOn), ...on(toOn))))); }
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
  /** The same as a queued request: it is processed in `update`, where the setting `searched` of the map limits the work of one step. */
  find(from: Vec3, to: Vec3, who?: Walker, reach?: Input<Reach>): Promise<Path> {
    const ticket = this.#ask(who, reach, (ways) => ways.find(...three(from, 'find: from'), ...three(to, 'find: to')));
    return new Promise((done, failed) => this.#waiting.set(ticket, { done, failed }));
  }
  /** False when something on the way of a path has changed since. */
  fresh(path: Path, who?: Walker): boolean {
    const links = Uint32Array.from(path.corners.flatMap(({ link }) => (link ? [link.number] : [])));
    const jumps = Float32Array.from(path.corners.flatMap(({ jumps, local, on }, i) => (jumps ? [...local, ...path.corners[i + 1]!.local, on?.number ?? 0] : [])));
    return this.#ask(who, undefined, () => this.#lend([path.polygons, links, jumps], (ways, polygons, crossed, over) => ways.fresh(polygons!, path.polygons.length, crossed!, links.length, over!, jumps.length / 7, path.version)));
  }
  /** Whether there is a way. Much cheaper than the path. */
  reaches(from: Vec3, to: Vec3, who?: Walker, reach?: Input<Reach>): boolean { return this.#ask(who, reach, (ways) => ways.reaches(...three(from, 'reaches: from'), ...three(to, 'reaches: to'))); }
  /** Straight line over the ground, up to the first wall. */
  line(from: Spot, to: Vec3, who?: Walker): Hit { return this.#ask(who, undefined, (ways) => this.#hit(ways.line(...three(from.at, 'line: from'), from.polygon, ...three(to, 'line: to')))); }
  /** The nearest wall. */
  wall(at: Spot, within: number, who?: Walker): Hit { return this.#ask(who, undefined, (ways) => this.#hit(ways.wall(...three(at.at, 'wall: at'), at.polygon, within))); }
  /** Move over the ground as far as walls allow, and along them. */
  slide(from: Spot, to: Vec3, who?: Walker): Spot { return this.#ask(who, undefined, (ways) => this.#spot(ways.slide(...three(from.at, 'slide: from'), from.polygon, ...three(to, 'slide: to')))!); }
  /** A uniformly distributed random place. Null when there is no ground. */
  random(roll: () => number = Math.random, who?: Walker): Spot | null { return this.#ask(who, undefined, (ways) => this.#spot(ways.random(roll, false, 0, 0, 0, 0))); }
  /** A random place that is reachable from here within so many metres, for wandering or patrols. Null without ground at `from`. */
  randomNear(from: Vec3, within: number, roll: () => number = Math.random, who?: Walker): Spot | null { return this.#ask(who, undefined, (ways) => this.#spot(ways.random(roll, true, ...three(from, 'randomNear: from'), within))); }

  /** A group of agents that avoid each other. */
  crowd(settings?: Input<CrowdSettings>): Crowd {
    return this.#run((ways) => {
      this.#desk.give('CrowdSettings', settings, 'crowd');
      const made = new Crowd(this.#desk, this, new this.#desk.module.Crowd(ways), (crowd) => this.#crowds.delete(crowd));
      this.#crowds.add(made);
      return made;
    });
  }

  /** Its air or water, for agents that fly or swim. `finish` and `update` build it from what `add` brings, and keep it in step with the map. */
  volume(settings: Input<VolumeSettings>): Volume {
    return this.#run((ways) => {
      this.#desk.give('VolumeSettings', settings, 'volume');
      const made = new Volume(this.#desk, new this.#desk.module.Volume(ways), (volume) => this.#volumes.delete(volume));
      this.#volumes.add(made);
      return made;
    });
  }

  /** The ground and its edges, doors, links and obstacles as lines, for `renderer.debug`. What waits to be built is red. Call it once a frame. */
  draw(to: DebugTarget, options: PictureOptions = {}): void {
    const { channel = 'navigation', ...picture } = options;
    this.#desk.give('Picture', { eye: to.eye, ...picture }, 'draw');
    show(to, this.#desk.module, this.#run((ways) => ways.draw()), channel);
  }
  get stats(): Stats { return copyOf(this.#desk, 'Stats', this.#run((ways) => ways.stats())) as Stats; }
  /** Runtime problems, each reported once. The console shows them too. */
  get problems(): readonly string[] { return this.#run((ways) => Array.from({ length: ways.problems() }, (_, i) => ways.problem(i))); }
  /** Disposes its crowds and volumes too. */
  dispose(): void {
    for (const crowd of this.#crowds) crowd.dispose();
    for (const volume of this.#volumes) volume.dispose();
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
  #read(name: 'stream' | 'loadOverview', baked: Uint8Array | ArrayBuffer): Report {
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
  #on(number: number): Platform | null { return number ? this.#handle('platform', number) : null; }
  #tell(): void {
    const all = this.#run((ways) => ways.problems());
    for (; this.#told < all; ++this.#told) console.warn('raysynapse/navigation:', this.#run((ways) => ways.problem(this.#told)));
  }
  #spot(at: number): Spot | null {
    if (!at) return null;
    const [x, y, z, polygon, kind, platform, low] = this.#desk.memory.HEAPF64.subarray(at >> 3, (at >> 3) + 7) as unknown as [...Three, number, number, number, number];
    return { at: [x, y, z], polygon, kind, low: low !== 0, on: this.#on(platform) };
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
      corners: Array.from({ length: corners }, (_, c): Corner => {
        const [x, y, z, link, platform, a, b, d, jumps, top] = n.subarray(first + c * 10, first + c * 10 + 10) as unknown as [...Three, number, number, ...Three, number, number];
        return { at: [x, y, z], link: link ? this.#handle('link', link) : null, on: this.#on(platform), local: [a, b, d], jumps: jumps !== 0, top };
      }),
      polygons: Uint32Array.from(n.subarray(first + corners * 10, first + corners * 10 + n[i + 6]!)),
    };
  }
}

const columns = 20; // Values of an agent, as native/navigation.cpp writes them.
interface Owner {
  readonly run: <T>(run: (own: NativeCrowd) => T, changed?: Agent | 'all') => T;
  readonly give: (options: AgentOptions, name: string) => void;
  readonly map: number;
  readonly go: (agents: readonly Agent[], goal: Vec3, how: GoOptions | undefined) => void;
  /** The numbers of all agents. */
  readonly rows: () => Float64Array;
}

/** One agent of a crowd. Its places are those of the last `crowd.update`. */
export class Agent {
  readonly #owner: Owner;
  /** Stays the same in a save. See {@link Crowd.agent}. */
  readonly number: number;
  /** Custom data. The library never reads it, and a save does not keep it. */
  userData: unknown;
  /** @internal */
  _row = -1;
  /** @internal */
  constructor(owner: Owner, number: number) { this.#owner = owner, this.number = number; }
  /** False when it was removed, or a save without it was restored. */
  get alive(): boolean { return this.#owner.rows() && this._row >= 0; }

  /** On the ground. */
  get at(): Vector3Tuple { return this.#three(2); }
  /** Actual velocity, for the animation. */
  get velocity(): Vector3Tuple { return this.#three(5); }
  /** Desired velocity, for a body that the game moves. */
  get wanted(): Vector3Tuple { return this.#three(8); }
  get facing(): Vector3Tuple { return this.#three(11); }
  /** The number that the game assigned. */
  get tag(): number { return this.#one(1); }
  /**
   * - `standing`: it has no goal
   * - `going`
   * - `waiting`: for room on a link
   * - `crossing`: on a link, or in the air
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
  /** Seconds without progress, for example in a queue. */
  get held(): number { return this.#one(17); }
  /** The platform that it moves with, or null. `velocity` is as seen from there. */
  get on(): Platform | null {
    const number = this.#one(18);
    return number ? { type: 'platform', number, map: this.#owner.map } : null;
  }

  /** It is under a low ceiling, or will be in a moment. For the crouch of a body or an animation. */
  get crouched(): boolean { return this.#one(19) !== 0; }

  /** Replace every option except the position. */
  change(options: AgentOptions): void { this.#run((own) => (this.#owner.give(options, 'change'), own.change(this.number))); }
  /** Set a goal. */
  go(goal: Vec3, how?: GoOptions): void { this.#owner.go([this], goal, how); }
  follow(whom: Agent, distance = 1.5): void { this.#run((own) => own.follow(this.number, whom.number, distance)); }
  stop(): void { this.#run((own) => own.stop(this.number)); }
  /** Set its position without walking. */
  place(at: Vec3): void { this.#run((own) => own.place(this.number, ...three(at, 'place'))); }
  /** Report the actual position of an agent with `driven`. */
  moved(at: Vec3, velocity: Vec3): void { this.#run((own) => own.moved(this.number, ...three(at, 'moved: at'), ...three(velocity, 'moved: velocity'))); }
  /** It is at the other end of its link. For agents without `crosses`. */
  finish(): void { this.#run((own) => own.finish(this.number)); }
  /** Report that it left its link early, for example after a fall. */
  abort(at: Vec3): void { this.#run((own) => own.abort(this.number, ...three(at, 'abort'))); }
  remove(): void { this.#owner.run((own) => own.remove(this.number), 'all'); }

  #run(run: (own: NativeCrowd) => void): void { this.#owner.run(run, this); }
  #one(column: number): number {
    const rows = this.#owner.rows();
    return this._row < 0 ? fail('removed', 'This agent is no longer in the crowd') : rows[this._row * columns + column]!;
  }
  #three(column: number): Vector3Tuple { return [this.#one(column), this.#one(column + 1), this.#one(column + 2)]; }
}

/** Many agents, each with its own goal, that avoid each other and use doors and links. Make it with {@link NavigationMap.crowd}. */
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
      map: map.id,
      run: (run, changed) => {
        const crowd = this.#alive(), out = guard(desk.module, what, () => run(crowd));
        if (changed === 'all') this.#old = true;
        else if (changed && !this.#old && changed._row >= 0) this.#rows.set(this.#read(crowd.state(changed.number), 1), changed._row * columns);
        return out;
      },
      give: ({ who, on: _, ...rest }, name) => {
        map._who(who);
        desk.give('AgentSettings', rest, name);
      },
      go: (agents, goal, how) => this.#owner.run((crowd) => {
        const { on: platform, ...rest } = how ?? {};
        desk.give('Go', rest, 'go: how');
        lend(desk.module, [Uint32Array.from(agents, (agent) => agent.number)], (at) => crowd.go(at!, agents.length, ...three(goal, 'go'), ...on(platform)));
      }, agents.length === 1 ? agents[0] : 'all'),
      rows: () => (this.#old ? this.#sync() : this.#rows),
    };
  }

  /** Add an agent. `who.body` selects the body of the map, whose radius is the maximum for the agent. */
  add(options: AgentOptions): Agent {
    const number = this.#owner.run((own) => (this.#owner.give(options, 'add'), own.add(...on(options.on))), 'all'), agent = new Agent(this.#owner, number);
    this.#known.set(number, agent);
    return agent;
  }
  /** Send a group: each agent to its own place around the goal, at the pace of the slowest. */
  go(agents: readonly Agent[], goal: Vec3, how?: GoOptions): void { if (agents.length) this.#owner.go(agents, goal, how); }
  /** Once in every step of the game, after `map.update()`. */
  update(seconds: number): void { this.#owner.run((own) => own.update(seconds), 'all'); }
  /** The viewpoint, such as the camera. Agents near it get the most accurate avoidance. */
  look(from: Vec3): void { this.#owner.run((own) => own.look(...three(from, 'look'))); }
  /** In the order of `add`. */
  get agents(): readonly Agent[] { return this.#owner.rows() && this.#list; }
  /** By the number that a save kept. */
  agent(number: number): Agent | null { return this.agents.find((agent) => agent.number === number) ?? null; }
  /** Bodies, their ways and where they go as lines, for `renderer.debug`. Call it once a frame. `distance` is in metres from the eye. */
  draw(to: DebugTarget, { distance = 40, channel = 'crowd' }: { readonly distance?: number; readonly channel?: string } = {}): void {
    show(to, this.#desk.module, this.#owner.run((own) => own.draw(...to.eye, distance)), channel);
  }
  /** Agents that began to cross a link or to jump in the last update. */
  get crossings(): readonly Crossing[] {
    const at = this.#owner.run((own) => own.crossings()) >> 3, n = this.#desk.memory.HEAPF64.slice(at, at + 1 + this.#desk.memory.HEAPF64[at]! * 12);
    const agents = new Map(this.agents.map((agent) => [agent.number, agent]));
    return Array.from({ length: n[0]! }, (_, i) => {
      const [agent, link, kind, seconds, x, y, z, a, b, c, jumps, top] = n.subarray(1 + i * 12, 13 + i * 12) as unknown as [number, number, number, number, ...Six, number, number];
      const along = (t: number): Vector3Tuple => {
        const up = Math.max(y, b) + top - y, rise = 2 * (up + Math.sqrt(Math.max(up * (up - b + y), 0)));
        return [x + (a - x) * t, y + (jumps ? (rise - (rise - b + y) * t) * t : (b - y) * t), z + (c - z) * t];
      };
      return { agent: agents.get(agent)!, link: link ? { type: 'link', number: link, map: this.#map } : null, kind, seconds, from: [x, y, z], to: [a, b, c], top, along } satisfies Crossing;
    });
  }
  /** Number of agents that wait for a link, on both sides, for example to call a lift. */
  waiting(link: Link): number { return this.#owner.run((own) => own.waiting(...on(link))); }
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
