// Facial animation and secondary motion of an animated copy. The same calls as in C++, in docs/faces.md and
// docs/swinging-parts.md.
import { fail } from './errors.js';
import { components } from './math.js';
import type { Native } from './native.js';
import { among, assign, makeView, nearest, round } from './options.js';
import type { Blinking, FaceSetup, Gaze, SwingPart } from './options.gen.js';
import type { Input, Vec3, Vector3Tuple } from './types.js';

/** The mouth shapes that speech is made of, in the order of `sounds.mouth(voice)`. */
export const mouthShapes = Object.freeze(['sil', 'PP', 'FF', 'TH', 'DD', 'kk', 'CH', 'SS', 'nn', 'RR', 'aa', 'E', 'ih', 'oh', 'ou'] as const);
export type MouthShape = (typeof mouthShapes)[number];
/** Shape keys of the model and how much of each: `{ mouthSmileLeft: 1, mouthSmileRight: 0.8 }`. */
export type ShapeKeys = Readonly<Record<string, number>>;
/** Shape keys that turn an eye, or only move its lids. */
export interface EyeKeys { readonly inward?: ShapeKeys; readonly outward?: ShapeKeys; readonly up?: ShapeKeys; readonly down?: ShapeKeys }
/** A custom expression, with the remaining weight of blinks, gaze and speech while it is active. */
export interface ExpressionKeys { readonly keys: ShapeKeys; readonly blink?: number; readonly gaze?: number; readonly speech?: number }
/** What {@link SceneObject.setFace} takes. Omitted fields are derived from the names in the model. Left is the character's own left. */
export interface FaceOptions extends Input<FaceSetup> {
  /** Expressions to add or replace, for {@link Face.set}. */
  readonly expressions?: Readonly<Record<string, ShapeKeys | ExpressionKeys>>;
  /** Names of joints. Null is none. */
  readonly head?: string | null;
  readonly neck?: string | null;
  readonly leftEye?: string | null;
  readonly rightEye?: string | null;
  readonly jaw?: string | null;
  /** Shape keys that close the lids of an eye. */
  readonly blinkLeft?: ShapeKeys;
  readonly blinkRight?: ShapeKeys;
  readonly lookLeft?: EyeKeys;
  readonly lookRight?: EyeKeys;
  /** Shape keys for the sounds of speech. */
  readonly mouth?: Readonly<Partial<Record<MouthShape, ShapeKeys>>>;
}
const joints = ['head', 'neck', 'leftEye', 'rightEye', 'jaw'] as const, ways = ['inward', 'outward', 'up', 'down'] as const;
const whole = (value: number, name: string): number => (Number.isFinite(value) ? value : fail('option', `${name} takes a finite number, not ${String(value)}`));

/** The face of one copy: expressions, blinks, gaze and speech over whatever its clips do. Read it from {@link SceneObject.face}. */
export class Face {
  /** How often it blinks, and how fast. Change it at any time. */
  readonly blinking: Blinking;
  /** How a look is shared between eyes and head, and the amount of eye motion at rest. Change it at any time. */
  readonly gaze: Gaze;
  readonly #native: Native;
  readonly #id: () => number;
  /** @internal */
  constructor(native: Native, id: () => number) {
    this.#native = native;
    this.#id = id;
    this.blinking = makeView(native, 'Blinking', () => native.run('faceBlinking', id()), 'blinking');
    this.gaze = makeView(native, 'Gaze', () => native.run('faceGaze', id()), 'gaze');
  }
  /** What {@link set} knows: the expressions of the file, then its shape keys. */
  get names(): readonly string[] { return Object.freeze(this.#native.run('faceNames', this.#id())); }
  has(name: string): boolean { return this.#native.run('faceHas', this.#id(), name); }
  /** Blend an expression or a shape key to this weight, from 0 to 1, within `seconds`. The weight persists. A name without its side, such as `mouthSmile`, moves left and right. */
  set(name: string, amount: number, seconds = 0.25): this {
    if (!this.has(name)) fail('option', `This face has no expression or shape key ${name}.${nearest(name, this.names) || among(this.names)}`);
    this.#native.run('faceSet', this.#id(), name, whole(amount, 'set'), whole(seconds, 'set'));
    return this;
  }
  /** All of them back to 0. */
  clear(seconds = 0.25): this { this.#native.run('faceClear', this.#id(), whole(seconds, 'clear')); return this; }
  /** The current weight. */
  amount(name: string): number { return round(this.#native.run('faceAmount', this.#id(), name)); }
  /** Look at a place in the scene. Call it every frame for a moving target. The eyes lead and the head follows. */
  look(at: Vec3): this { this.#native.run('faceLook', this.#id(), ...(components(at, 3, 'look') as [number, number, number])); return this; }
  /** Clear the gaze target. The eyes make small idle movements. */
  lookAhead(): this { this.#native.run('faceAhead', this.#id()); return this; }
  get looking(): boolean { return this.#native.run('faceLooks', this.#id()); }
  /** Blink now, besides the blinks that come by themselves. */
  blink(): this { this.#native.run('faceBlink', this.#id()); return this; }
  /** Lip sync: the weight of each of {@link mouthShapes}. Call it every frame with `sounds.mouth(voice)`. The mouth closes when the calls end. */
  mouth(shapes: ArrayLike<number>): this {
    if (shapes.length !== mouthShapes.length) fail('option', `mouth takes ${mouthShapes.length} numbers, one for each of mouthShapes, not ${shapes.length}`);
    this.#native.memory.HEAPF32.set(shapes, this.#native.run('faceMouth') >> 2);
    this.#native.run('faceSpeak', this.#id());
    return this;
  }
  /** Scale of the mouth movement. 1 is the default, lower values mumble and higher values articulate more clearly. */
  get speech(): number { return round(this.#native.run('faceSpeech', this.#id())); }
  set speech(value: number) { this.#native.run('setFaceSpeech', this.#id(), whole(value, 'speech')); }
}

/** @internal Every part of a face that the names of a model do not define. */
export function useFace(native: Native, id: number, name: string, bones: readonly string[], options: FaceOptions): void {
  const { expressions = {}, head, neck, leftEye, rightEye, jaw, blinkLeft, blinkRight, lookLeft, lookRight, mouth = {}, ...plain } = options;
  const at = native.run('draftFace', id);
  assign(makeView(native, 'FaceSetup', () => at, 'setFace'), plain);
  const keys = (all: ShapeKeys, path: string): void => {
    for (const [key, weight] of Object.entries(all)) native.run('faceKey', key, whole(weight, `${path}.${key}`));
  };
  const list = (index: number, all: ShapeKeys | undefined, path: string): void => {
    if (!all) return;
    native.run('faceKeys', index);
    keys(all, path);
  };
  for (const [own, given] of Object.entries(expressions)) {
    const nested = typeof given.keys === 'object', about = (nested ? given : { keys: given }) as ExpressionKeys;
    native.run('faceExpression', own, whole(about.blink ?? 1, `${own}.blink`), whole(about.gaze ?? 1, `${own}.gaze`), whole(about.speech ?? 1, `${own}.speech`));
    keys(about.keys, own);
  }
  [head, neck, leftEye, rightEye, jaw].forEach((joint, i) => {
    if (joint === undefined) return;
    if (joint !== null && !bones.includes(joint)) fail('option', `${joints[i]} names ${joint}, but ${name} has no such joint.${nearest(joint, bones) || among(bones)}`);
    native.run('faceJoint', id, i, joint ?? '');
  });
  list(0, blinkLeft, 'blinkLeft');
  list(1, blinkRight, 'blinkRight');
  ways.forEach((way, i) => { list(2 + i, lookLeft?.[way], `lookLeft.${way}`); list(6 + i, lookRight?.[way], `lookRight.${way}`); });
  for (const shape of Object.keys(mouth)) {
    const index = mouthShapes.indexOf(shape as MouthShape);
    if (index < 0) fail('option', `mouth has no shape ${shape}. It has ${mouthShapes.join(', ')}`);
    list(10 + index, mouth[shape as MouthShape], `mouth.${shape}`);
  }
  native.run('useFace', id);
}

/** The swinging parts of one copy. Get it from {@link SceneObject.swing}. */
export class Swing {
  /** How many parts swing. */
  readonly chains: number;
  readonly #native: Native;
  readonly #id: () => number;
  /** @internal */
  constructor(native: Native, id: () => number, parts: readonly Input<SwingPart>[] | undefined) {
    this.#native = native;
    this.#id = id;
    if (parts !== undefined) {
      if (!Array.isArray(parts)) fail('option', "swing takes a list such as [{ joint: 'hair.1' }]");
      const at = native.run('swingAt', parts.length), size = native.layout.get('SwingPart')!.size;
      parts.forEach((part, i) => assign(makeView(native, 'SwingPart', () => at + i * size, `parts[${i}]`), part));
    }
    this.chains = native.run('swing', id(), parts !== undefined);
  }
  /** Wind in metres a second along the axes of the scene. Vary it for gusts. */
  get wind(): Vector3Tuple {
    const at = this.#native.run('swingWind', this.#id()) >> 2;
    return Object.freeze(Array.from(this.#native.memory.HEAPF32.subarray(at, at + 3), round)) as unknown as Vector3Tuple;
  }
  set wind(value: Vec3) { this.#native.run('setSwingWind', this.#id(), ...(components(value, 3, 'wind') as [number, number, number])); }
  /** Drag of the air, in 1/s. 0 is no air, and no wind either. 1.6 at first. */
  get air(): number { return round(this.#native.run('swingAir', this.#id())); }
  set air(value: number) { this.#native.run('setSwingAir', this.#id(), whole(value, 'air')); }
  /** Reset all velocities. The parts restart from the animated pose. */
  rest(): void { this.#native.run('swingRest', this.#id()); }
}
