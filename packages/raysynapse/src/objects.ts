import { fail } from './errors.js';
import { components, Quaternion, Vector3 } from './math.js';
import { among, nearest, makeView, readBox, round } from './options.js';
import { Face, Swing, useFace, type FaceOptions } from './living.js';
import type { LightSettings, Material, SwingPart } from './options.gen.js';
import type { Renderer } from './renderer.js';
import { readImage, type ImageSource } from './images.js';
import { poseOf, rotationOf, times, within, type Pose } from './pose.js';
import type { Box, Input, Quat, Vec3, Vec4, Vector3Tuple, Vector4Tuple } from './types.js';

/** One animation of a model. */
export interface Clip { readonly name: string; readonly seconds: number }
/** How {@link SceneObject.play} starts a clip. */
export interface PlayOptions {
  /** Start again at the end. True by default. */
  readonly loop?: boolean;
  /** Seconds to blend from the clip before. 0.2 by default. */
  readonly fade?: number;
}
/** How {@link Renderer.spawn} places a copy. */
export interface SpawnOptions {
  readonly position?: Vec3;
  readonly rotation?: Quat;
  /** One number, or one for each axis. */
  readonly scale?: Vec3 | number;
  readonly tint?: Vec3;
  readonly glow?: Vec3;
  readonly layers?: number;
  readonly outline?: number;
  readonly cutaway?: boolean;
  readonly weathers?: boolean;
  readonly opacity?: number;
  /** Four numbers for the surface shader of this copy alone. See {@link SceneObject.parameters}. */
  readonly parameters?: Vec4 | null;
  readonly visible?: boolean;
  readonly pickable?: boolean;
  /** Initial clip. */
  readonly play?: string | number;
}
/** The texture slots of a material: colour, normal map, occlusion-roughness-metallic in red, green and blue, or subsurface: scatter in red and thickness in green. */
export type TextureSlot = 'colour' | 'normal' | 'surface' | 'scatter';
const slots: readonly TextureSlot[] = ['colour', 'normal', 'surface', 'scatter'];

/** A loaded model. Every copy made with {@link Renderer.spawn} shares its shape, materials and clips. */
export class Model {
  /** The name given to `load`, or the file name. */
  readonly name: string;
  readonly clips: readonly Clip[];
  /** Names of the materials, for {@link material}. */
  readonly materials: readonly string[];
  /** True when copies of the model can move their joints. */
  readonly animated: boolean;
  /** Names of the joints of an animated model, for {@link SceneObject.joint}. */
  readonly joints: readonly string[];
  /** What the importer left out or changed, one line each. */
  readonly notes: readonly string[];
  readonly #owner: Renderer;
  readonly #id: number;
  readonly #views = new Map<number, Material>();
  /** @internal */
  constructor(owner: Renderer, id: number, name: string, notes: readonly string[] = []) {
    const { native } = owner._inside;
    this.#owner = owner;
    this.#id = id;
    this.name = name;
    this.notes = Object.freeze([...notes]);
    this.materials = Object.freeze(native.run('materialNames', id));
    this.clips = Object.freeze(native.run('clipNames', id).map((clip, i) => Object.freeze({ name: clip, seconds: round(native.run('duration', id, i)) })));
    this.animated = native.run('animated', id);
    this.joints = Object.freeze(native.run('jointNames', id));
  }
  /** False after {@link unload}. */
  get loaded(): boolean { return !this.#owner.disposed && this.#owner._inside.native.run('loaded', this.#id); }

  /** A material by name, or the first one. Change its fields at any time. Every copy of the model shows it. A shape or mesh of yours has one, `surface`. */
  material(name: string = this.materials[0] ?? ''): Material {
    const index = this.materials.indexOf(name);
    if (index < 0) return fail('option', `${this.name} has no material ${name}.${nearest(name, this.materials) || among(this.materials)}`);
    const { native, touch } = this.#owner._inside;
    let view = this.#views.get(index);
    if (!view) this.#views.set(index, (view = makeView(native, 'Material', () => native.run('materialAt', this._id, index) || this.#gone(), `material ${name}`, touch)));
    return view;
  }
  /** Give a material another picture. The promise settles when the picture is in place. */
  async setTexture(material: string, image: ImageSource, slot: TextureSlot = 'colour'): Promise<void> {
    this.material(material);
    const map = slots.indexOf(slot);
    if (map < 0) fail('option', `setTexture takes ${slots.map((s) => `'${s}'`).join(', ')}, not '${slot}'`);
    const { width, height, data } = await readImage(image, slot === 'colour', this.#owner._inside.textureLimit);
    const { native, touch } = this.#owner._inside;
    native.lend([data], (at) => native.run('setTexture', this._id, material, map, width, height, at!));
    touch();
  }
  /**
   * Bake a thickness map for transmission through thin parts of a scattering material, such as the ears of a face. Set
   * `lobes.scatter` first. `most` is the largest thickness that counts, in metres, and `size` the pixels of the map. Takes
   * about a second, so call it while the scene loads. Its texture coordinates must not overlap.
   */
  bakeThickness(material: string, { most = 0, size = 256 }: { most?: number; size?: number } = {}): void {
    this.material(material);
    const { native, touch } = this.#owner._inside;
    native.run('bakeThickness', this._id, material, most, size);
    touch();
  }
  /**
   * Fit the clear cornea of an eye to the model. Set `lobes.iris` and `lobes.irisCentre` of the material
   * first. Reads the shape where the texture coordinates lie in the iris and sets `lobes.corneaShape`,
   * and `lobes.irisDepth` where the iris would stick out.
   */
  fitCornea(material: string): void {
    this.material(material);
    const { native, touch } = this.#owner._inside;
    if (!native.run('fitCornea', this._id, material)) fail('option', `${this.name} has no triangles with the material ${material}`);
    touch();
  }
  /** The bounding box of the model. An animated one is measured in a clip, at a time in seconds: its first clip by default. */
  bounds(clip?: string | number, seconds = 0): Box | null {
    const { native } = this.#owner._inside;
    return readBox(native, native.run('bounds', this._id, clip === undefined ? (this.animated && this.clips.length ? 0 : -1) : this._clip(clip), seconds));
  }
  /** Use the clips of another model with the same joints. Scale changes how far they travel. */
  shareClips(library: Model, scale = 1): void {
    if (!this.#owner._inside.native.run('shareClips', this._id, library._id, scale)) fail('option', `${library.name} has no clips that fit the joints of ${this.name}`);
    (this as { clips: readonly Clip[] }).clips = library.clips;
  }
  /** Prepare the character occlusion that `renderer.bodyShadeDistance` draws. False when the model has no limbs. */
  fitBodyShade(most = 16): boolean { return this.#owner._inside.native.run('fitBodyShade', this._id, most); }
  /** Every triangle of a model that is not animated, nine numbers each, in its own space. For `map.add` of `raysynapse/navigation` and for `raysynapse/physics`. */
  triangles(): Float32Array { return this.#owner._inside.native.run('triangles', this._id) ?? fail('option', `${this.name} is animated. Its triangles have no fixed place`); }
  /** The joints, clips and limbs of an animated model as bytes, for a ragdoll of `raysynapse/physics` or an animator of `raysynapse/animation`. Those ask for it by themselves. */
  skeleton(): Uint8Array { return this.#owner._inside.native.run('skeleton', this._id) ?? fail('option', `${this.name} has no joints`); }
  /** Move vertices of a model made with `createMesh` or `createShape`. Three numbers each, from vertex `first`. Omitted attributes return to the values that the model was made with. */
  reshape(positions: Float32Array, { normals, uvs, colours, first = 0 }: { normals?: Float32Array; uvs?: Float32Array; colours?: Float32Array; first?: number } = {}): void {
    const count = positions.length / 3;
    if (!Number.isInteger(count) || (normals && normals.length !== count * 3) || (uvs && uvs.length !== count * 2) || (colours && colours.length !== count * 4)) fail('option', 'reshape takes three numbers for each vertex, and for as many vertices three a normal, two a texture coordinate and four a colour');
    const { native } = this.#owner._inside;
    native.lend([positions, normals, uvs, colours], (...at) => native.run('reshape', this._id, first, count, ...(at as [number, number, number, number])));
  }
  /** Free the model and remove every copy of it. */
  unload(): void { this.#owner._inside.unload(this, this._id); }

  /** @internal */
  get _id(): number { return this.loaded ? this.#id : this.#gone(); }
  /** @internal */
  _belongs(owner: Renderer): boolean { return owner === this.#owner; }
  /** @internal */
  _clip(clip: string | number): number {
    const index = typeof clip === 'number' ? clip : this.clips.findIndex((c) => c.name === clip);
    if (Number.isInteger(index) && index >= 0 && index < this.clips.length) return index;
    return fail('option', this.clips.length ? `${this.name} has no clip ${clip}. It has ${this.clips.map((c) => c.name).join(', ')}` : `${this.name} has no clips`);
  }
  #gone(): never { return fail(this.#owner.disposed ? 'disposed' : 'removed', `The model ${this.name} was unloaded`); }
}

/** One copy of a model in the scene. */
export class SceneObject {
  readonly model: Model;
  /** Custom data. The library never reads it. */
  userData: unknown;
  readonly #owner: Renderer;
  readonly #id: number;
  readonly #position: Vector3;
  readonly #rotation: Quaternion;
  readonly #scale: Vector3;
  #tint: Vector3Tuple = Object.freeze([1, 1, 1] as const);
  #glow: Vector3Tuple = Object.freeze([0, 0, 0] as const);
  #layers = 1;
  #outline = 0;
  #cutaway = false;
  #weathers = true;
  #opacity = 1;
  #parameters: Vector4Tuple | null = null;
  #visible = true;
  #pickable = true;
  #face: Face | null = null;
  #swing: Swing | null = null;
  #jump = true;
  #waiting = false;
  /** @internal */
  constructor(owner: Renderer, model: Model, id: number, place?: readonly number[]) {
    const moved = (): void => {
      if (this.#waiting) return;
      void this._id;
      this.#waiting = true;
      this.#owner._inside.moved.push(this);
    };
    this.#owner = owner;
    this.model = model;
    this.#id = id;
    this.#position = new Vector3('position', 0, 0, 0, moved);
    this.#rotation = new Quaternion('rotation', moved);
    this.#scale = new Vector3('scale', 1, 1, 1, moved);
    if (!place) return;
    this.#waiting = true; // It is there already.
    this.#position.set(place.slice(0, 3) as unknown as Vec3);
    this.#rotation.set(place.slice(3, 7) as unknown as Quat);
    this.#scale.set(place.slice(7) as unknown as Vec3);
    this.#waiting = this.#jump = false;
  }
  /** False after {@link remove}, or when its model was unloaded. */
  get alive(): boolean { return !this.#owner.disposed && this.#owner._inside.native.run('alive', this.#id); }

  /** Where it is, in metres. Assign `[x, y, z]`, or change `position.x`. */
  get position(): Vector3 { return this.#position; }
  set position(value: Vec3) { this.#position.set(value); }
  /** Its rotation as a unit quaternion. `rotation.setAxisAngle([0, 1, 0], radians)` turns it around. */
  get rotation(): Quaternion { return this.#rotation; }
  set rotation(value: Quat) { this.#rotation.set(value); }
  get scale(): Vector3 { return this.#scale; }
  set scale(value: Vec3 | number) { this.#scale.set(typeof value === 'number' ? [value, value, value] : value); }
  /** Move without motion vectors, for example to a new level. Motion blur and temporal history restart. */
  teleport(position?: Vec3): this {
    if (position) this.#position.set(position);
    else this.#position.set(this.#position.toArray());
    this.#jump = true;
    return this;
  }

  /** Multiplies the colour, in linear light. */
  get tint(): Vector3Tuple { return this.#tint; }
  set tint(value: Vec3) {
    const [r, g, b] = components(value, 3, 'tint') as [number, number, number];
    this.#owner._inside.native.run('tint', this._id, r, g, b);
    this.#tint = Object.freeze([r, g, b] as const);
  }
  /** Emitted light, in linear units. */
  get glow(): Vector3Tuple { return this.#glow; }
  set glow(value: Vec3) {
    const [r, g, b] = components(value, 3, 'glow') as [number, number, number];
    this.#owner._inside.native.run('glow', this._id, r, g, b);
    this.#glow = Object.freeze([r, g, b] as const);
  }
  /** Light layers it is in, one bit for each of 16. A light reaches it when their `layers` share a bit. 1 by default, the first layer. */
  get layers(): number { return this.#layers; }
  set layers(value: number) {
    if (!(Number.isInteger(value) && value >= 0 && value <= 0xffff)) fail('option', `layers takes a whole number from 0 to 65535, one bit a layer, not ${String(value)}`);
    this.#owner._inside.native.run('layers', this._id, value);
    this.#layers = value;
  }
  /** Whether `renderer.pick` and `renderer.raycast` can hit it. Set it to false for the player, to query what is behind it. */
  get pickable(): boolean { return this.#pickable; }
  set pickable(value: boolean) { this.#owner._inside.native.run('pickable', this._id, value); this.#pickable = value; }
  /** Which entry of `renderer.effects.outlines` it shows, counted from 1. 0 is none. */
  get outline(): number { return this.#outline; }
  set outline(value: number) {
    if (!(Number.isInteger(value) && value >= 0 && value <= 7)) fail('option', `outline takes a whole number from 0 to 7, not ${String(value)}`);
    this.#owner._inside.native.run('outline', this._id, value);
    this.#outline = value;
  }
  /** Cuts the object open where it hides one of `renderer.effects.cutaways` from the camera, such as a roof above a character. Its shadow is unchanged. */
  get cutaway(): boolean { return this.#cutaway; }
  set cutaway(value: boolean) {
    if (typeof value !== 'boolean') fail('option', `cutaway takes true or false, not ${String(value)}`);
    this.#owner._inside.native.run('cutaway', this._id, value);
    this.#cutaway = value;
  }
  /** Whether rain wets it and snow settles on it with `renderer.effects.weather`. Objects below a roof are sheltered automatically. Set false for characters indoors and for water. */
  get weathers(): boolean { return this.#weathers; }
  set weathers(value: boolean) {
    if (typeof value !== 'boolean') fail('option', `weathers takes true or false, not ${String(value)}`);
    this.#owner._inside.native.run('weathers', this._id, value);
    this.#weathers = value;
  }
  /** From 0 to 1. */
  get opacity(): number { return this.#opacity; }
  set opacity(value: number) {
    if (!(value >= 0 && value <= 1)) fail('option', `opacity takes a number from 0 to 1, not ${String(value)}`);
    this.#owner._inside.native.run('opacity', this._id, value);
    this.#opacity = value;
  }
  /** The four numbers that your surface shader reads, for this copy alone, such as how far it has dissolved. Null, as at the start, takes `parameters` of the material. */
  get parameters(): Vector4Tuple | null { return this.#parameters; }
  set parameters(value: Vec4 | null) {
    const [x, y, z, w] = value === null ? [0, 0, 0, 0] : components(value, 4, 'parameters') as [number, number, number, number];
    this.#owner._inside.native.run('parameters', this._id, value !== null, x, y, z, w);
    this.#parameters = value === null ? null : Object.freeze([x, y, z, w] as const);
  }
  get visible(): boolean { return this.#visible; }
  set visible(value: boolean) {
    this.#owner._inside.native.run('show', this._id, value);
    this.#visible = value;
  }
  /** Show or hide one part, by the number that a {@link Hit} gives. */
  showPart(part: number, visible: boolean): void {
    if (!this.#owner._inside.native.run('showPart', this._id, part, visible)) fail('option', `${this.model.name} has no part ${part}`);
  }

  /** Play a clip by name or number. */
  play(clip: string | number, { loop = true, fade = 0.2 }: PlayOptions = {}): this {
    const id = this._id, index = this.model._clip(clip);
    if (!(fade >= 0 && Number.isFinite(fade))) fail('option', `fade takes seconds from 0, not ${String(fade)}`);
    this.#owner._inside.native.run('play', id, index, loop, fade);
    return this;
  }
  /** Jump to a time in the clip, in seconds. */
  seek(seconds: number): this {
    if (!this.#owner._inside.native.run('seek', this._id, seconds)) fail('option', `${this.model.name} cannot go to ${String(seconds)} seconds. Play a clip first and give a finite time`);
    return this;
  }
  /** Name of the clip that plays, or null. */
  get clip(): string | null { return this.model.clips[this.#owner._inside.native.run('clip', this._id)]?.name ?? null; }
  /** Seconds into the clip. */
  get time(): number { return this.#owner._inside.native.run('clipTime', this._id); }
  /** True when a clip without a loop has reached its end. */
  get finished(): boolean { return this.#owner._inside.native.run('clipFinished', this._id); }

  /**
   * Show joints that something else worked out, until the next `play` or `seek`: ten numbers a joint, for its place, its
   * rotation as x, y, z and w, and its scale, each in the space of the joint above it. `weights` has one for each morph target.
   */
  pose(joints: Float32Array, weights?: Float32Array): this {
    const { native } = this.#owner._inside, id = this._id;
    if (!native.lend([joints, weights], (at, more) => native.run('pose', id, at!, joints.length / 10, more!, weights?.length ?? 0))) fail('option', this.model.animated ? `pose takes ten finite numbers for each of the ${this.model.joints.length} joints of ${this.model.name}, with rotations of length 1, not ${joints.length}` : `${this.model.name} has no joints`);
    return this;
  }
  /** Where a joint is in the scene, as the last picture shows it. For a sword in a hand or a light on a helmet. `offset` is a place in the space of the joint. */
  joint(name: string, offset?: { readonly position?: Vec3; readonly rotation?: Quat }): Pose {
    const { native } = this.#owner._inside, index = this.model.joints.indexOf(name);
    if (index < 0) return fail('option', this.model.joints.length ? `${this.model.name} has no joint ${name}.${nearest(name, this.model.joints) || among(this.model.joints)}` : `${this.model.name} has no joints`);
    const at = native.run('joint', this._id, index) >> 2, m = native.memory.HEAPF32.subarray(at, at + 16), own = poseOf(offset, 'offset');
    const [sx, sy, sz] = this.#scale.toArray(), [x, y, z] = own.position, point = [0, 1, 2].map((row) => m[row]! * x + m[row + 4]! * y + m[row + 8]! * z + m[row + 12]!) as [number, number, number];
    const place = { position: this.#position.toArray(), rotation: this.#rotation.toArray() };
    return within(place, { position: [point[0] * sx, point[1] * sy, point[2] * sz], rotation: times(rotationOf(m), own.rotation) });
  }

  /**
   * Its face: `hero.face.set('happy', 0.7)`, `hero.face.look(camera.position)`. The first access sets it up from the names
   * in the model and enables automatic blinking. A model without shape keys can still turn its eyes and head.
   */
  get face(): Face {
    if (!this.#face) this.#jointed('a face'), this.#face = new Face(this.#owner._inside.native, () => this._id);
    return this.#face;
  }
  /** Define the parts of the face that the names in the model do not. Call it once, before {@link face} is used. */
  setFace(options: FaceOptions): Face {
    this.#jointed('a face');
    useFace(this.#owner._inside.native, this._id, this.model.name, this.model.joints, options);
    return this.face;
  }
  /**
   * Let hair, ears, a tail or a strap swing behind the body and stay out of it: `hero.swing([{ joint: 'hair.1' }])`. Name the
   * joint where each part starts. Without a list it is what the model file says, as VRM avatars do. An empty list stops it.
   */
  swing(parts?: readonly Input<SwingPart>[]): Swing {
    this.#jointed('parts that swing');
    if (parts || !this.#swing) this.#swing = new Swing(this.#owner._inside.native, () => this._id, parts);
    return this.#swing;
  }
  #jointed(what: string): void { if (!this.model.animated) fail('option', `${this.model.name} has no joints, so it cannot have ${what}`); }

  /** Take it out of the scene. Using it afterwards throws an error with the code `removed`. */
  remove(): void { this.#owner._inside.remove(this._id); }

  /** @internal */
  get _id(): number {
    if (this.alive) return this.#id;
    return fail(this.#owner.disposed ? 'disposed' : 'removed', `This copy of ${this.model.name} was removed from the scene`);
  }
  /** @internal Write struct Move of native/bridge.cpp. */
  _place(floats: Float32Array, words: Uint32Array, doubles: Float64Array, at: number): void {
    doubles[at >> 3] = this.#id;
    words[(at >> 2) + 2] = this.#jump ? 1 : 0;
    const p = this.#position, q = this.#rotation, s = this.#scale, to = (at >> 2) + 3;
    floats[to] = p.x; floats[to + 1] = p.y; floats[to + 2] = p.z;
    floats[to + 3] = q.x; floats[to + 4] = q.y; floats[to + 5] = q.z; floats[to + 6] = q.w;
    floats[to + 7] = s.x; floats[to + 8] = s.y; floats[to + 9] = s.z;
    this.#jump = this.#waiting = false;
  }
}

/** A lamp. A light with `outer` above 0 is a spot light, and `direction` is where it points. */
export type Light = LightSettings & {
  /** Remove the light. */
  remove(): void;
  readonly alive: boolean;
};

/** @internal Every lamp of a renderer, side by side in C++ memory. */
export class Lights {
  readonly #owner: Renderer;
  #all: object[] = [];
  #base = 0;
  constructor(owner: Renderer) { this.#owner = owner; }
  get count(): number { return this.#all.length; }
  /** Its place in the list, or -1. */
  index(light: object): number { return this.#all.indexOf(light); }
  add(set: (light: LightSettings) => void): Light {
    const { native } = this.#owner._inside, size = native.layout.get('LightSettings')!.size;
    this.#base = native.run('lightsAt', this.#all.length + 1);
    const where = (): number => {
      const index = this.#all.indexOf(light);
      return index < 0 || this.#owner.disposed ? fail(this.#owner.disposed ? 'disposed' : 'removed', 'This light was removed from the scene') : this.#base + index * size;
    };
    const light = makeView(native, 'LightSettings', where, 'light', () => native.run('changeLights'), {
      remove: { value: () => { where(); this.#remove(light, size); } },
      alive: { get: () => !this.#owner.disposed && this.#all.includes(light) },
    }) as Light;
    this.#all.push(light);
    try {
      native.memory.HEAPU8.copyWithin(where(), native.call('defaultsOf', native.layout.get('LightSettings')!.index), native.call('defaultsOf', native.layout.get('LightSettings')!.index) + size);
      set(light);
    } catch (error) {
      this.#remove(light, size);
      throw error;
    }
    return light;
  }
  #remove(light: object, size: number): void {
    const { native } = this.#owner._inside, index = this.#all.indexOf(light), last = this.#all.length - 1;
    // The others stay in order, so the result does not change.
    native.memory.HEAPU8.copyWithin(this.#base + index * size, this.#base + (index + 1) * size, this.#base + (last + 1) * size);
    this.#all.splice(index, 1);
    this.#base = native.run('lightsAt', last);
  }
}
