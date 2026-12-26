import { fail } from './errors.js';
import { components, Vector3 } from './math.js';
import type { Native } from './native.js';
import type { Vec3, Vector3Tuple } from './types.js';

const positive = (name: string, value: number): number => (typeof value === 'number' && value > 0 && Number.isFinite(value) ? value : fail('option', `camera.${name} takes a number above zero, not ${String(value)}`));
const unit = (way: readonly number[]): Vector3Tuple => {
  const length = Math.hypot(...way);
  return (length > 0 ? way.map((n) => n / length) : [0, 0, -1]) as unknown as Vector3Tuple;
};

/** @internal A place to look from for `npx raysynapse shot`. The camera of the game stays as it is. */
export interface Look { readonly position: Vector3Tuple; readonly target: Vector3Tuple; readonly up?: Vector3Tuple; readonly fov: number }

/** Where the picture is taken from. Lengths are in metres, +Y is up and the view is right-handed. */
export class Camera {
  // A camera that the game sets by hand has no shot number, and the renderer looks for cuts itself.
  readonly #position = new Vector3('camera.position', 0, 1.6, 5, () => { this.#shot = 0; });
  readonly #target = new Vector3('camera.target', 0, 1, 0, () => { this.#direction = null; this.#shot = 0; });
  readonly #up = new Vector3('camera.up', 0, 1, 0, () => { this.#shot = 0; });
  #direction: readonly number[] | null = null;
  #fov = 0.8;
  #near = 0.05;
  #far = 1000;
  #height = 0;
  #cut = false;
  #shot = 0;
  /** @internal */
  _look: Look | null = null;

  get position(): Vector3 { return this.#position; }
  set position(value: Vec3) { this.#position.set(value); }
  /** The point in the middle of the picture. */
  get target(): Vector3 { return this.#target; }
  set target(value: Vec3) { this.#target.set(value); }
  /** The direction the camera looks in. Set it instead of `target` for a first-person view. */
  get direction(): readonly [number, number, number] {
    const p = this.#position.toArray(), t = this.#target.toArray();
    return Object.freeze(unit(this.#direction ?? t.map((n, i) => n - p[i]!)));
  }
  set direction(value: Vec3) {
    const way = components(value, 3, 'camera.direction');
    if (!(Math.hypot(...way) > 0)) fail('option', 'camera.direction takes a direction that is not zero');
    this.#direction = way;
    this.#shot = 0;
  }
  /** Which way is up in the picture. [0, 1, 0] by default. */
  get up(): Vector3 { return this.#up; }
  set up(value: Vec3) { this.#up.set(value); }
  /** Vertical field of view in radians. @defaultValue 0.8 */
  get fov(): number { return this.#fov; }
  set fov(value: number) { this.#shot = 0; this.#fov = positive('fov', value) < Math.PI ? value : fail('option', 'camera.fov takes an angle in radians below 3.14. Multiply degrees by Math.PI / 180'); }
  /** Nothing closer than this is drawn. @defaultValue 0.05 */
  get near(): number { return this.#near; }
  set near(value: number) { this.#near = positive('near', value); }
  /** Nothing further away than this is drawn. @defaultValue 1000 */
  get far(): number { return this.#far; }
  set far(value: number) { this.#far = positive('far', value); }
  /** Height of the picture in metres for a view without perspective. 0 is a perspective view. */
  get orthographicHeight(): number { return this.#height; }
  set orthographicHeight(value: number) { this.#shot = 0; this.#height = value === 0 ? 0 : positive('orthographicHeight', value); }

  /** Look at a point. The same as setting `target`. */
  lookAt(point: Vec3): this { this.#target.set(point); return this; }
  /** Call this when the view jumps, so the last picture does not smear into the new one. */
  cut(): void { this.#cut = true; }

  /** @internal Write render::Perspective and return whether the view jumped. */
  _write(native: Native, aspect: number): boolean {
    const from = this._look, way = from ? unit(from.target.map((n, i) => n - from.position[i]!)) : this.direction, up = from ? from.up ?? [0, 1, 0] : this.#up.toArray();
    if (!(this.#far > this.#near)) fail('option', `camera.far (${this.#far}) must be larger than camera.near (${this.#near})`);
    const side = Math.hypot(way[1] * up[2] - way[2] * up[1], way[2] * up[0] - way[0] * up[2], way[0] * up[1] - way[1] * up[0]);
    // Straight up or down has no side. Any other axis gives a steady one.
    const steady = side > 1e-4 * Math.hypot(...up) ? up : Math.abs(way[2]) < 0.9 ? [0, 0, -1] : [0, 1, 0];
    native.memory.HEAPF32.set([...(from?.position ?? this.#position.toArray()), ...way, from?.fov ?? this.#fov, aspect, this.#near, this.#far, ...steady, from ? 0 : this.#height], native.run('root', 'camera') >> 2);
    const cut = this.#cut;
    this.#cut = false;
    return cut;
  }
  /** @internal The view of renderer.cameras: eye, forward, up, fov, height without perspective and metres to the subject. */
  _show(view: Float32Array, shot: number): void {
    const [x, y, z, dx, dy, dz, ux, uy, uz, fov, height, far] = view as unknown as [number, number, number, number, number, number, number, number, number, number, number, number];
    this.#position.set(x, y, z);
    this.#target.set(x + dx * far, y + dy * far, z + dz * far);
    this.#up.set(ux, uy, uz);
    this.#fov = fov;
    this.#height = height;
    this.#shot = shot;
  }
  /** @internal */
  get _shot(): number { return this._look ? 0 : this.#shot; }
  /** @internal */
  _focus(reach: number): [number, number, number] {
    const p = this.#position.toArray(), way = this.direction;
    const far = this.#direction ? reach : Math.min(reach, Math.hypot(...this.#target.toArray().map((n, i) => n - p[i]!)));
    return p.map((n, i) => n + way[i]! * far) as [number, number, number];
  }
}
