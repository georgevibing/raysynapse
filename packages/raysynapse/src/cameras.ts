// Cameras that follow, blend and cut, and film shots. The same code as in C++, in docs/game-cameras.md.
import type { Camera } from './camera.js';
import { fail } from './errors.js';
import { components } from './math.js';
import type { Native } from './native.js';
import type { SceneObject } from './objects.js';
import type { Body, CameraKey, CameraState, Comfort, FilmShot, Lens, Offer, Orbit } from './options.gen.js';
import { assign, makeView, replace, round, snapshot } from './options.js';
import type { Input, Quat, Vec2, Vec3, Vector3Tuple } from './types.js';

const point = (value: Vec3, name: string): [number, number, number] => components(value, 3, name) as [number, number, number];
const time = (seconds: number): number => (typeof seconds === 'number' && seconds >= 0 && Number.isFinite(seconds) ? seconds : fail('option', `Cameras take seconds from 0, not ${String(seconds)}`));

/** Follows a subject and turns around it. Make one with {@link Cameras.orbit} and keep it. */
export class OrbitCamera {
  /** Change any of them at any time. */
  readonly settings: Orbit;
  /** Radius in metres around the subject that must be visible while `others` are framed. Take it from the bounds of the drawn object. */
  radius = 1;
  readonly #native: Native;
  readonly #id: number;
  #teleports = 0;
  /** @internal */
  constructor(native: Native, settings: Input<Orbit> | undefined) {
    this.#native = native;
    const id = this.#id = native.run('makeOrbit');
    this.settings = assign(makeView(native, 'Orbit', () => native.run('orbitAt', id), 'orbit'), settings);
  }
  /**
   * Call once per frame, after the subject has moved. `turn` is the look input of this frame in radians, to the right
   * and up. `others` are further subjects to keep in the picture: the camera makes room for them.
   */
  update(subject: Vec3, turn: Vec2, seconds: number, others: readonly Input<Body>[] = []): CameraState {
    const native = this.#native, bodies = others.length ? native.run('bodiesAt', others.length) : 0, size = native.layout.get('Body')!.size;
    others.forEach((body, i) => replace(makeView(native, 'Body', () => bodies + i * size, `others[${i}]`), body));
    const [right, up] = components(turn, 2, 'turn') as [number, number];
    if (!(this.radius >= 0 && Number.isFinite(this.radius))) fail('option', `radius of an orbit camera takes metres from 0, not ${String(this.radius)}`);
    return snapshot(native, 'CameraState', native.run('updateOrbit', this.#id, this.#teleports, others.length, ...point(subject, 'subject'), this.radius, right, up, time(seconds)));
  }
  /** The subject changed its position discontinuously. The next update jumps there and the picture cuts. */
  teleport(): void { ++this.#teleports; }
}

/** One shot of a {@link Film}. */
export interface Shot extends Input<FilmShot> { readonly keys: readonly Input<CameraKey>[] }

/** Plays shots one after another with a cut between them. Make one with {@link Cameras.film}. */
export class Film {
  /** Seconds from the first picture to the last. */
  readonly length: number;
  readonly #native: Native;
  readonly #id: number;
  /** @internal */
  constructor(native: Native, shots: readonly Shot[]) {
    this.#native = native;
    if (!Array.isArray(shots) || !shots.length) fail('option', 'A film takes a list of shots, each with keys');
    const id = this.#id = native.run('makeFilm', shots.length), size = native.layout.get('CameraKey')!.size;
    shots.forEach(({ keys, ...rest }, i) => {
      if (!Array.isArray(keys) || !keys.length) fail('option', `shots[${i}].keys takes a list with at least one key`);
      const at = native.run('filmShot', id, i, keys.length), first = native.run('filmKeys', id, i);
      assign(makeView(native, 'FilmShot', () => at, `shots[${i}]`), rest);
      keys.forEach((key, k) => assign(makeView(native, 'CameraKey', () => first + k * size, `shots[${i}].keys[${k}]`), key));
    });
    this.length = round(native.run('finishFilm', id));
  }
  /** Seconds since its start. */
  get time(): number { return round(this.#native.run('filmTime', this.#id)); }
  /** The number of the shot on screen, from 0. */
  get shot(): number { return this.#native.run('filmShown', this.#id); }
  get playing(): boolean { return this.#native.run('filmPlays', this.#id); }
  /** Start, or go to another moment. */
  play(seconds = 0): void { this.#native.run('playFilm', this.#id, time(seconds)); }
  /** Stop the film. The camera of the game takes over. */
  stop(): void { this.#native.run('stopFilm', this.#id); }
  /** Call once per frame, also while no film plays. */
  update(seconds: number): void { this.#native.run('updateFilm', this.#id, time(seconds)); }
  /** True in the one frame that reaches this moment, to trigger an event such as a line of speech. */
  passed(seconds: number): boolean { return this.#native.run('filmPassed', this.#id, seconds); }
  /** The camera at the current time. Offer it while the film plays. */
  get state(): CameraState { return snapshot(this.#native, 'CameraState', this.#native.run('filmState', this.#id)); }
}

/** A smooth path through points, measured in metres. Make one with {@link Cameras.rail}. */
export class Rail {
  readonly length: number;
  readonly #native: Native;
  readonly #id: number;
  /** @internal */
  constructor(native: Native, points: readonly Vec3[]) {
    this.#native = native;
    this.#id = native.lend([Float32Array.from(points.flatMap((p, i) => point(p, `points[${i}]`)))], (at) => native.run('makeRail', at!, points.length));
    this.length = round(native.run('railLength', this.#id));
  }
  /** The place this many metres from the start. It stops at both ends. */
  at(metres: number): Vector3Tuple {
    const at = this.#native.run('railAt', this.#id, metres) >> 2;
    return Object.freeze(Array.from(this.#native.memory.HEAPF32.subarray(at, at + 3), round)) as unknown as Vector3Tuple;
  }
  /** How far along the rail its nearest place to a point is. */
  nearest(place: Vec3): number { return round(this.#native.run('railNearest', this.#id, ...point(place, 'nearest'))); }
}

/** Camera collision: the distance along a ray to the first obstacle, or `reach` when there is none. */
export type Walls = (origin: Vector3Tuple, direction: Vector3Tuple, reach: number) => number;

/** Selects the active camera. Each frame offer the cameras that want the view, then call `step` once. The highest priority wins. */
export class Cameras {
  /** Strength of shake and blur, from 0 to 1. Expose these in the settings of the game. */
  readonly comfort: Comfort;
  /** What blocks a camera: every object except those in `ignore`, or a custom function, for example of a physics engine. */
  walls: 'scene' | Walls | null = null;
  /** Objects that `walls = 'scene'` ignores. Add the player and what it carries. */
  readonly ignore = new Set<SceneObject>();
  readonly #inside: CameraHost;
  readonly #names = new Map<string, number>();
  readonly #state: CameraState;
  readonly #offer: Offer;
  readonly #room: number;
  #asks: Walls | 'scene' | null = null;
  #broke: unknown = null;
  /** @internal */
  constructor(inside: CameraHost) {
    this.#inside = inside;
    const { native } = inside, at = (name: string): number => native.run('root', name);
    this.comfort = makeView(native, 'Comfort', () => at('comfort'), 'comfort');
    this.#state = makeView(native, 'CameraState', () => at('cameraState'), 'camera');
    this.#offer = makeView(native, 'Offer', () => at('offer'), 'offer');
    this.#room = at('cameraRoom');
  }

  /** A camera that follows a subject and turns around it. */
  orbit(settings?: Input<Orbit>): OrbitCamera { return new OrbitCamera(this.#inside.native, settings); }
  /** Shots with keys for the camera, its lens and its focus. */
  film(shots: readonly Shot[]): Film { return new Film(this.#inside.native, shots); }
  /** A path to slide a camera along. */
  rail(points: readonly Vec3[]): Rail { return new Rail(this.#inside.native, points); }
  /** A camera at `eye` that looks at `target`. */
  look(eye: Vec3, target: Vec3, lens?: Input<Lens>, roll = 0): CameraState {
    const { native } = this.#inside, at = native.run('lookAt', ...point(eye, 'eye'), ...point(target, 'target'), roll);
    assign(this.#state.lens, lens);
    return snapshot(native, 'CameraState', at);
  }
  /** The same camera beside something that stands or moves, such as a door, a ship or an object of the scene. */
  within(place: { readonly position: Vec3; readonly rotation: Quat }, state: Input<CameraState>): CameraState {
    const { native } = this.#inside, turn = components(place.rotation, 4, 'rotation') as [number, number, number, number];
    replace(this.#state, state);
    return snapshot(native, 'CameraState', native.run('withinPlace', ...point(place.position, 'position'), ...turn));
  }

  /** Offer a camera for this frame. A camera ends when you stop offering it. `enter` and `leave` are seconds to blend, 0 cuts. */
  offer(name: string, state: Input<CameraState>, how: Input<Offer> = {}): void {
    const { native } = this.#inside;
    let id = this.#names.get(name);
    if (id === undefined) this.#names.set(name, (id = native.run('nameCamera', String(name))));
    replace(this.#state, state);
    replace(this.#offer, how);
    native.run('offerCamera', id);
  }
  /** Once a frame, after the last offer. It sets `renderer.camera`, and focus and motion blur when the lens has them. */
  step(seconds: number): void {
    const { native, camera, size, touch, flush } = this.#inside;
    if (this.walls === 'scene') {
      flush();
      for (const object of this.ignore) if (!object.alive) this.ignore.delete(object);
      native.lend([Float64Array.from(this.ignore, (object) => object._id)], (at) => native.run('ignoreWalls', at!, this.ignore.size));
    }
    if (this.walls !== this.#asks) native.run('setWalls', this.walls === 'scene', typeof this.walls === 'function' ? this.#ask : null);
    this.#asks = this.walls;
    const at = native.run('stepCameras', time(seconds), ...size(), camera.near, camera.far);
    const broke = this.#broke;
    this.#broke = null;
    if (broke) throw broke;
    if (!at) return; // No camera was offered yet.
    const { HEAPF32, HEAPF64, HEAPU32 } = native.memory;
    camera._show(HEAPF32.subarray((at >> 2) + 2, (at >> 2) + 14), HEAPF64[at >> 3]!);
    if (HEAPU32[(at >> 2) + 14]) touch();
  }
  readonly #ask = (x: number, y: number, z: number, dx: number, dy: number, dz: number, reach: number): number => {
    try {
      const far = (this.walls as Walls)([x, y, z], [dx, dy, dz], reach);
      return far >= 0 ? Math.min(far, reach) : fail('option', `cameras.walls returns metres from 0, not ${String(far)}`);
    } catch (error) { // An exception must not unwind through the WebAssembly call. step() rethrows it afterwards.
      this.#broke ??= error;
      return reach;
    }
  };

  /** Shake the picture. 1 corresponds to an explosion beside the camera and 0.3 to a heavy step. It decays within a second. */
  shake(strength: number): void { this.#inside.native.run('shakeCamera', strength); }
  /** Forget the last picture. The next step cuts. */
  cut(): void { this.#inside.native.run('cutCameras'); }
  /** The camera on screen, also in the middle of a blend. It leaves shaking out, so aim with this one. */
  get shown(): CameraState { return snapshot(this.#inside.native, 'CameraState', this.#inside.native.run('shownCamera')); }
  /** True while this camera has the picture. */
  live(name: string): boolean { const id = this.#names.get(name); return id !== undefined && this.#inside.native.run('cameraLives', id); }
  /** Blend progress: 0 at the start of a blend and 1 when the camera is fully active. */
  get progress(): number { return round(this.#inside.native.run('cameraProgress')); }
  /** What the last step did to the picture. */
  get changed(): 'none' | 'first' | 'cut' | 'jump' | 'guess' | 'blend' { return (['none', 'first', 'cut', 'jump', 'guess', 'blend'] as const)[this.#inside.native.run('cameraChange')]!; }
  /** Metres that camera collision has moved the camera towards its subject. */
  get pulled(): number { return round(this.#inside.native.run('cameraPulled')); }
  /** Distance between the camera and its subject in metres. Use it to fade the subject at close range. */
  get room(): number { return round(this.#inside.native.run('cameraDistance')); }
  /** One line about which camera is active and why. */
  get why(): string { return this.#inside.native.run('whyCamera'); }

  /** Metres to keep from a wall. @defaultValue 0.15 */
  get margin(): number { return this.#get(0); }
  set margin(value: number) { this.#set(0, 'margin', value); }
  /** Seconds to wait before the camera moves back out from a wall. @defaultValue 0.35 */
  get hold(): number { return this.#get(1); }
  set hold(value: number) { this.#set(1, 'hold', value); }
  /** Seconds until it is back out. @defaultValue 1.2 */
  get back(): number { return this.#get(2); }
  set back(value: number) { this.#set(2, 'back', value); }
  #get(i: number): number { return round(this.#inside.native.memory.HEAPF32[(this.#room >> 2) + i]!); }
  #set(i: number, name: string, value: number): void {
    this.#inside.native.memory.HEAPF32[(this.#room >> 2) + i] = value >= 0 && Number.isFinite(value) ? value : fail('option', `cameras.${name} takes a number from 0, not ${String(value)}`);
  }
}

/** @internal What the cameras need from their renderer. */
export interface CameraHost { readonly native: Native; readonly camera: Camera; readonly size: () => [number, number]; readonly touch: () => void; readonly flush: () => void }
