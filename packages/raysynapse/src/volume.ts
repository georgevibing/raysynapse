// Ways through air and water for a page: raysynapse/navigation/volume.hpp and flock.hpp under the same names. They are part
// of 'raysynapse/navigation'.
import type { Desk, DeskModule } from './desk.js';
import { fail } from './errors.js';
import { components } from './math.js';
import { enums, type Doing, type FlockSettings, type FlyerSettings, type Go, type Is, type VolumeStats, type Why } from './navigation.gen.js';
import type { Area, GoOptions, Hit, Report } from './navigation.js';
import { copyOf } from './options.js';
import { show, type DebugTarget } from './sheet.js';
import type { Input, Vec3, Vector3Tuple } from './types.js';
import { guard, lend } from './wasm.js';

/** A way through a {@link Volume}. */
export interface Route {
  /**
   * - `complete`: it reaches the goal
   * - `ends`: there is no way, or no free place at the goal. The route goes to the nearest place that can be reached
   * - `notLoaded`: cubes that are not loaded are in the way
   * - `none`: there is no free place at the start
   */
  readonly is: Is;
  /** From the start to the end, with a straight and free line from each to the next. */
  readonly corners: readonly Vector3Tuple[];
  readonly length: number;
  /** Places that it took. */
  readonly searched: number;
}

/** @internal The methods in native/navigation.cpp. bindings.test.mjs compares the names. */
export interface NativeVolume {
  path(...places: SixWithin): number;
  find(...places: SixWithin): number;
  take(ticket: number): number;
  fresh(corners: number, count: number): boolean;
  reaches(...places: SixWithin): boolean;
  nearest(...at: ThreeWithin): number;
  line(...places: Six): number;
  slide(...places: Six): number;
  random(roll: () => number, ...from: ThreeWithin): number;
  bake(...area: Four): Uint8Array;
  load(at: number, size: number): Report;
  stream(at: number, size: number): Report;
  unload(...area: Four): void;
  draw(x: number, y: number, z: number, distance: number): number;
  stats(): number;
}
/** @internal */
export interface NativeFlock {
  add(): number;
  remove(flyer: number): void;
  change(flyer: number): void;
  go(flyers: number, count: number, x: number, y: number, z: number, on: number, map: number): void;
  follow(flyer: number, whom: number, distance: number): void;
  stop(flyer: number): void;
  place(flyer: number, ...at: Three): void;
  moved(flyer: number, ...places: Six): void;
  update(seconds: number): void;
  count(): number;
  flyers(): number;
  state(flyer: number): number;
  draw(x: number, y: number, z: number, distance: number): number;
  save(): Uint8Array;
  restore(at: number, size: number): boolean;
}
/** @internal */
export interface Owned { delete(): void }
/** @internal */
export interface FlightModule extends DeskModule {
  Flock: new (volume: NativeVolume) => NativeFlock & Owned;
  sheetWords(index: number): string;
}
type Three = [x: number, y: number, z: number];
type Six = [...Three, a: number, b: number, c: number];
type ThreeWithin = [...Three, within: number];
type SixWithin = [...Six, within: number];
type Four = [x: number, z: number, a: number, b: number];

const what = 'Pathfinding';
const three = (value: Vec3, name: string): Three => components(value, 3, name) as Three;
const four = (area: Area | undefined, name: string): Four => !area ? [-Infinity, -Infinity, Infinity, Infinity] : [...components(area.low, 2, `${name}.low`), ...components(area.high, 2, `${name}.high`)] as unknown as Four;

/**
 * The air or the water of a map, for one size of body. It reads the ground, obstacles and doors of its map and changes
 * with them. Water is a room whose top is its surface. Make it with {@link NavigationMap.volume}.
 */
export class Volume {
  readonly #desk: Desk<FlightModule>;
  readonly #ended: (volume: Volume) => void;
  readonly #waiting = new Map<number, { readonly done: (route: Route) => void; readonly failed: (error: unknown) => void }>();
  readonly #flocks = new Set<Flock>();
  #own: (NativeVolume & Owned) | null;
  /** @internal */
  constructor(desk: Desk<FlightModule>, own: NativeVolume & Owned, ended: (volume: Volume) => void) { this.#desk = desk, this.#own = own, this.#ended = ended; }

  /** The best way, now. `within` is how far from a point its free place may be, in metres. */
  path(from: Vec3, to: Vec3, within = 2): Route { return this.#route(this.#run((own) => own.path(...three(from, 'path: from'), ...three(to, 'path: to'), within))); }
  /** The same for later: it waits its turn in `map.update`, where `searched` of the volume's settings says how much is done in one step. */
  find(from: Vec3, to: Vec3, within = 2): Promise<Route> {
    const ticket = this.#run((own) => own.find(...three(from, 'find: from'), ...three(to, 'find: to'), within));
    return new Promise((done, failed) => this.#waiting.set(ticket, { done, failed }));
  }
  /** False when something is in its way now. */
  fresh(route: Route): boolean { return this.#run((own) => lend(this.#desk.module, [Float32Array.from(route.corners.flat())], (at) => own.fresh(at!, route.corners.length))); }
  /** Whether there is a way. Much cheaper than the route. */
  reaches(from: Vec3, to: Vec3, within = 2): boolean { return this.#run((own) => own.reaches(...three(from, 'reaches: from'), ...three(to, 'reaches: to'), within)); }
  /** The nearest free place, or null. */
  nearest(point: Vec3, within = 2): Vector3Tuple | null { return this.#point(this.#run((own) => own.nearest(...three(point, 'nearest'), within))); }
  /** Straight on, for the whole body. */
  line(from: Vec3, to: Vec3): Hit {
    const at = this.#run((own) => own.line(...three(from, 'line: from'), ...three(to, 'line: to'))) >> 3, n = this.#desk.memory.HEAPF64.subarray(at, at + 8);
    return { wall: n[0] !== 0, distance: n[1]!, at: [n[2]!, n[3]!, n[4]!], normal: [n[5]!, n[6]!, n[7]!] };
  }
  /** As far as walls allow, and along them. */
  slide(from: Vec3, to: Vec3): Vector3Tuple { return this.#point(this.#run((own) => own.slide(...three(from, 'slide: from'), ...three(to, 'slide: to'))))!; }
  /** Some place that can be reached from here, no further away than so many metres. Null without free air or water at `from`. */
  random(from: Vec3, within: number, roll: () => number = Math.random): Vector3Tuple | null { return this.#point(this.#run((own) => own.random(roll, ...three(from, 'random: from'), within))); }

  /** What is built, as bytes for {@link load}, so that a page does not have to build it. With an area, only that part. */
  bake(area?: Area): Uint8Array { return this.#run((own) => own.bake(...four(area, 'bake'))); }
  /** At once, and beside what is there. */
  load(baked: Uint8Array | ArrayBuffer): Report { return this.#read('load', baked); }
  /** The same, but a few cubes in every `map.update`. */
  stream(baked: Uint8Array | ArrayBuffer): Report { return this.#read('stream', baked); }
  /** Take out what was loaded there. Without an area it is everything. */
  unload(area?: Area): void { this.#run((own) => own.unload(...four(area, 'unload'))); }

  /** Many who fly or swim at once. */
  flock(settings?: Input<FlockSettings>): Flock {
    return this.#run((own) => {
      this.#desk.give('FlockSettings', settings, 'flock');
      const made = new Flock(this.#desk, new this.#desk.module.Flock(own), (flock) => this.#flocks.delete(flock));
      this.#flocks.add(made);
      return made;
    });
  }
  /** The edges of what is in the way for the middle of a body, as lines for `renderer.debug`. Call it once a frame. */
  draw(to: DebugTarget, { distance = 15, channel = 'volume' }: { readonly distance?: number; readonly channel?: string } = {}): void {
    show(to, this.#desk.module, this.#run((own) => own.draw(...to.eye, distance)), channel);
  }
  get stats(): VolumeStats { return copyOf(this.#desk, 'VolumeStats', this.#run((own) => own.stats())) as VolumeStats; }
  /** Its flocks end with it. */
  dispose(): void {
    for (const flock of this.#flocks) flock.dispose();
    this.#own?.delete();
    this.#own = null;
    this.#ended(this);
    for (const { failed } of this.#waiting.values()) try { this.#alive(); } catch (error) { failed(error); }
    this.#waiting.clear();
  }

  /** @internal After every step of the map. */
  _answer(): void {
    for (const [ticket, { done }] of this.#waiting) {
      const at = this.#run((own) => own.take(ticket));
      if (at) this.#waiting.delete(ticket), done(this.#route(at));
    }
  }
  #alive(): NativeVolume { return this.#own ?? fail('disposed', 'This volume was disposed. Make another one with map.volume()'); }
  #run<T>(run: (own: NativeVolume) => T): T {
    const own = this.#alive();
    return guard(this.#desk.module, what, () => run(own));
  }
  #read(name: 'load' | 'stream', baked: Uint8Array | ArrayBuffer): Report {
    const bytes = baked instanceof ArrayBuffer ? new Uint8Array(baked) : baked;
    return this.#run((own) => lend(this.#desk.module, [bytes], (at) => own[name](at!, bytes.length)));
  }
  #point(at: number): Vector3Tuple | null { return at ? ([...this.#desk.memory.HEAPF64.subarray(at >> 3, (at >> 3) + 3)] as unknown as Vector3Tuple) : null; }
  #route(at: number): Route {
    const n = this.#desk.memory.HEAPF64, i = at >> 3;
    return {
      is: enums['Is']![n[i]!]![0] as Is, length: n[i + 1]!, searched: n[i + 2]!,
      corners: Array.from({ length: n[i + 3]! }, (_, c): Vector3Tuple => [n[i + 4 + c * 3]!, n[i + 5 + c * 3]!, n[i + 6 + c * 3]!]),
    };
  }
}

const columns = 18; // Of a flyer, as native/navigation.cpp writes them.
interface Owner {
  readonly run: <T>(run: (own: NativeFlock) => T, changed?: Flyer | 'all') => T;
  readonly give: (options: Input<FlyerSettings>, name: string) => void;
  readonly go: (flyers: readonly Flyer[], goal: Vec3, how: GoOptions | undefined) => void;
  readonly rows: () => Float64Array;
}

/** One who flies or swims. Its places are those of the last `flock.update`. */
export class Flyer {
  readonly #owner: Owner;
  /** Stays the same in a save. See {@link Flock.flyer}. */
  readonly number: number;
  /** For your own data. The library never reads it, and a save does not keep it. */
  userData: unknown;
  /** @internal */
  _row = -1;
  /** @internal */
  constructor(owner: Owner, number: number) { this.#owner = owner, this.number = number; }
  /** False when it was removed, or a save without it was restored. */
  get alive(): boolean { return this.#owner.rows() && this._row >= 0; }

  /** The middle of its body. */
  get at(): Vector3Tuple { return this.#three(2); }
  /** As it really moved, for its animation. */
  get velocity(): Vector3Tuple { return this.#three(5); }
  /** As it wants to move, for a body that the game moves. */
  get wanted(): Vector3Tuple { return this.#three(8); }
  /** Also up and down. */
  get facing(): Vector3Tuple { return this.#three(11); }
  /** The number that you gave it. */
  get tag(): number { return this.#one(1); }
  /** `standing` without a goal, `going`, `arrived`, or `stopped` when it cannot get any nearer. `why` says why. */
  get doing(): Doing { return enums['Doing']![this.#one(14)]![0] as Doing; }
  /** `unreachable`, `notLoaded`, or `noGround` in a place without free air or water. */
  get why(): Why { return enums['Why']![this.#one(15)]![0] as Why; }
  /** Metres to the goal. */
  get left(): number { return this.#one(16); }
  /** Seconds without getting on. */
  get held(): number { return this.#one(17); }

  /** Give it everything anew but its place. */
  change(options: Input<FlyerSettings>): void { this.#run((own) => (this.#owner.give(options, 'change'), own.change(this.number))); }
  /** Fly there. As often as you like, also in every step. */
  go(goal: Vec3, how?: GoOptions): void { this.#owner.go([this], goal, how); }
  follow(whom: Flyer, distance = 1.5): void { this.#run((own) => own.follow(this.number, whom.number, distance)); }
  stop(): void { this.#run((own) => own.stop(this.number)); }
  /** Put it there without flying. */
  place(at: Vec3): void { this.#run((own) => own.place(this.number, ...three(at, 'place'))); }
  /** Where a flyer with `driven` really is. */
  moved(at: Vec3, velocity: Vec3): void { this.#run((own) => own.moved(this.number, ...three(at, 'moved: at'), ...three(velocity, 'moved: velocity'))); }
  remove(): void { this.#owner.run((own) => own.remove(this.number), 'all'); }

  #run(run: (own: NativeFlock) => void): void { this.#owner.run(run, this); }
  #one(column: number): number {
    const rows = this.#owner.rows();
    return this._row < 0 ? fail('removed', 'This flyer is no longer in the flock') : rows[this._row * columns + column]!;
  }
  #three(column: number): Vector3Tuple { return [this.#one(column), this.#one(column + 1), this.#one(column + 2)]; }
}

/** Many who fly or swim at once: each to its own goal, in smooth curves and around each other. All of them can hover. Make it with {@link Volume.flock}. */
export class Flock {
  readonly #desk: Desk<FlightModule>;
  readonly #owner: Owner;
  readonly #known = new Map<number, Flyer>();
  readonly #ended: (flock: Flock) => void;
  #own: (NativeFlock & Owned) | null;
  #rows = new Float64Array(0);
  #list: readonly Flyer[] = [];
  #old = true; // The rows are from before the last change.
  /** @internal */
  constructor(desk: Desk<FlightModule>, own: NativeFlock & Owned, ended: (flock: Flock) => void) {
    this.#desk = desk, this.#own = own, this.#ended = ended;
    this.#owner = {
      run: (run, changed) => {
        const flock = this.#alive(), out = guard(desk.module, what, () => run(flock));
        if (changed === 'all') this.#old = true;
        else if (changed && !this.#old && changed._row >= 0) this.#rows.set(this.#read(flock.state(changed.number), 1), changed._row * columns);
        return out;
      },
      give: (options, name) => desk.give('FlyerSettings', options, name),
      go: (flyers, goal, how) => this.#owner.run((flock) => {
        const { on, ...rest } = how ?? {};
        desk.give('Go', rest as Input<Go>, 'go: how');
        lend(desk.module, [Uint32Array.from(flyers, (flyer) => flyer.number)], (at) => flock.go(at!, flyers.length, ...three(goal, 'go'), on?.number ?? 0, on?.map ?? 0));
      }, flyers.length === 1 ? flyers[0] : 'all'),
      rows: () => (this.#old ? this.#sync() : this.#rows),
    };
  }

  /** Add somebody. Its radius cannot be more than that of the volume. */
  add(options: Input<FlyerSettings>): Flyer {
    const number = this.#owner.run((own) => (this.#owner.give(options, 'add'), own.add()), 'all'), flyer = new Flyer(this.#owner, number);
    this.#known.set(number, flyer);
    return flyer;
  }
  /** Send many together: each to its own place around the goal, at the pace of the slowest. */
  go(flyers: readonly Flyer[], goal: Vec3, how?: GoOptions): void { if (flyers.length) this.#owner.go(flyers, goal, how); }
  /** Once in every step of the game, after `map.update()`. */
  update(seconds: number): void { this.#owner.run((own) => own.update(seconds), 'all'); }
  /** In the order of `add`. */
  get flyers(): readonly Flyer[] { return this.#owner.rows() && this.#list; }
  /** By the number that a save kept. */
  flyer(number: number): Flyer | null { return this.flyers.find((flyer) => flyer.number === number) ?? null; }
  /** Bodies, ways and velocities as lines, for `renderer.debug`. Call it once a frame. */
  draw(to: DebugTarget, { distance = 60, channel = 'flock' }: { readonly distance?: number; readonly channel?: string } = {}): void {
    show(to, this.#desk.module, this.#owner.run((own) => own.draw(...to.eye, distance)), channel);
  }
  /** Flyers, goals and places, but not the volume. */
  save(): Uint8Array { return this.#owner.run((own) => own.save()); }
  /** False if the bytes are damaged, and then nothing changes. The flyers that were there before and are in the save stay the same objects. */
  restore(saved: Uint8Array): boolean { return this.#owner.run((own) => lend(this.#desk.module, [saved], (at) => own.restore(at!, saved.length)), 'all'); }
  dispose(): void {
    this.#own?.delete();
    this.#own = null;
    this.#ended(this);
  }

  #alive(): NativeFlock { return this.#own ?? fail('disposed', 'This flock was disposed. Make another one with volume.flock()'); }
  #read(at: number, count: number): Float64Array { return this.#desk.memory.HEAPF64.subarray(at >> 3, (at >> 3) + count * columns); }
  #sync(): Float64Array {
    const own = this.#alive(), count = own.count();
    this.#rows = this.#read(own.flyers(), count).slice();
    this.#old = false;
    for (const flyer of this.#known.values()) flyer._row = -1;
    this.#list = Array.from({ length: count }, (_, row) => {
      const number = this.#rows[row * columns]!;
      let flyer = this.#known.get(number);
      if (!flyer) this.#known.set(number, (flyer = new Flyer(this.#owner, number)));
      flyer._row = row;
      return flyer;
    });
    for (const [number, flyer] of this.#known) if (flyer._row < 0) this.#known.delete(number);
    return this.#rows;
  }
}
