// Animation graphs for characters, with states and blends: raysynapse/animation/graph.hpp under the same names. Import it
// from 'raysynapse/animation'. It downloads its own small module.
import { structs, enums, type Description, type Sample, type State, type Layer } from './animation.gen.js';
import { Desk, type DeskModule } from './desk.js';
import { fail } from './errors.js';
import { components } from './math.js';
import { inverse, turned } from './pose.js';
import type { Input, Vec2, Vec3, Vector3Tuple } from './types.js';
import { compile, guard, lend, locate, once, start } from './wasm.js';

export { RaySynapseError, type ErrorCode } from './errors.js';
export type { Input, Quat, Vec2, Vec3, Vector3Tuple } from './types.js';
export type { Blend, Condition, Description, Ease, Layer, Limb, Look, Marker, Mask, Parameter, ParameterKind, Sample, State, Test, Transition } from './animation.gen.js';

/** A state of {@link GraphDescription}. In a blend space over one value, `at` may be a single number. */
export interface StateInput extends Omit<Input<State>, 'samples'> { readonly samples?: readonly (Omit<Input<Sample>, 'at'> & { readonly at: number | Vec2 })[] }
/** A layer of {@link GraphDescription}. */
export interface LayerInput extends Omit<Input<Layer>, 'states'> { readonly states: readonly StateInput[] }
/** What {@link createGraph} takes. Every name is a clip or a joint of the model, or something from the same description. */
export interface GraphDescription extends Omit<Input<Description>, 'layers'> {
  /** The first one is the base. The first state of each is where it starts. */
  readonly layers: readonly LayerInput[];
}
/** A model of `raysynapse` with joints. */
export interface Rigged {
  readonly name: string;
  skeleton(): Uint8Array;
}
/** A marker that the last update passed. */
export interface AnimationEvent {
  readonly name: string;
  readonly layer: string;
  readonly state: string;
  readonly clip: string;
  /** Weight of the state times the weight of its clip. Ignore events with a low weight. */
  readonly weight: number;
  /** Seconds into the clip. */
  readonly time: number;
  /** When in the update it was, from 0 to 1. */
  readonly at: number;
}
/** Displacement of the clips in the last update, in the space of the character before the update. Translate first, then rotate. */
export interface RootMotion {
  readonly translation: Vector3Tuple;
  /** Radians around +Y. */
  readonly yaw: number;
}

interface Owned { delete(): void }
interface NativeBones extends Owned { readonly bones?: never }
/** The functions of native/animation.cpp. bindings.test.mjs compares the names. */
export interface NativeMoves extends Owned {
  parameter(name: string): number;
  layer(name: string): number;
  limb(name: string): number;
  look(name: string): number;
  weights(layer: number, state: string, x: number, y: number, count: number): number;
}
/** @internal */
export interface NativeActor extends Owned {
  bind(moves: NativeMoves, seconds: number): void;
  set(parameter: number, value: number): void;
  trigger(parameter: number): void;
  reset(parameter: number): void;
  get(parameter: number): number;
  reverse(on: boolean): void;
  reach(limb: number, x: number, y: number, z: number, px: number, py: number, pz: number, weight: number): void;
  look(look: number, x: number, y: number, z: number, weight: number): void;
  update(seconds: number): boolean;
  solve(): void;
  state(): number;
  stateName(layer: number): string;
  events(): AnimationEvent[];
  dropped(): number;
  joints(): number;
  jointCount(): number;
  weights(): number;
  weightCount(): number;
}
interface Module extends DeskModule {
  readonly Bones: new (at: number, size: number) => NativeBones;
  readonly Moves: new (bones: NativeBones) => NativeMoves;
  readonly Actor: new (moves: NativeMoves) => NativeActor;
}

const desks = new Map<string, Promise<Desk<Module>>>(), skeletons = new WeakMap<object, NativeBones>();
// Frees C++ objects whose wrappers were garbage collected.
const forgotten = new FinalizationRegistry<Owned>((own) => own.delete());
const three = (value: Vec3, name: string): [number, number, number] => components(value, 3, name) as [number, number, number];
const share = (weight: number, name: string): number => (typeof weight === 'number' && weight >= 0 && weight <= 1 ? weight : fail('option', `${name} takes a weight from 0 to 1, not ${String(weight)}`));

/**
 * Describe how a character moves: which clips it has, when it goes from one to the next and what plays on top.
 * One graph serves every character of its model.
 *
 * ```ts
 * const moves = await createGraph(robot, {
 *   parameters: [{ name: 'speed' }, { name: 'jump', kind: 'trigger' }],
 *   layers: [{
 *     name: 'body',
 *     states: [{ name: 'move', x: 'speed', samples: [{ clip: 'Idle', at: 0 }, { clip: 'Walk', at: 1.5 }] }, { name: 'jump', clip: 'Jump', loop: false }],
 *     transitions: [{ to: 'jump', when: [{ parameter: 'jump' }], seconds: 0.1 }, { from: 'jump', to: 'move', exitTime: 0.85 }],
 *   }],
 * });
 * const hero = moves.animator();
 * renderer.start((seconds) => hero.set('speed', 1.5).update(seconds).apply(object));
 * ```
 */
export async function createGraph(model: Rigged, description: GraphDescription, { assetBase }: { readonly assetBase?: string | URL } = {}): Promise<Graph> {
  const url = locate('raysynapse-animation.wasm', () => new URL('./raysynapse-animation.wasm', import.meta.url), assetBase);
  const desk = await once(desks, url, async () => {
    const [{ default: create }, code] = await Promise.all([import('./raysynapse-animation.js'), compile(url)]);
    return new Desk(await start<Module>(create, code), structs, enums);
  });
  return new Graph(desk, model, description);
}

/** How the characters of one model move. Make it with {@link createGraph}. */
export class Graph {
  readonly model: Rigged;
  /** Names of its layers. The first one is the base. */
  readonly layers: readonly string[];
  /** @internal */
  readonly _desk: Desk<Module>;
  /** @internal */
  readonly _moves: NativeMoves;
  readonly #samples: ReadonlyMap<string, number>;
  /** @internal */
  constructor(desk: Desk<Module>, model: Rigged, description: GraphDescription) {
    this._desk = desk;
    this.model = model;
    const { module } = desk;
    let bones = skeletons.get(model);
    if (!bones) {
      const bytes = model.skeleton();
      bones = guard(module, 'The animation', () => lend(module, [bytes], (at) => new module.Bones(at!, bytes.length)));
      skeletons.set(model, bones), forgotten.register(model, bones);
    }
    const layers = description?.layers;
    if (!layers?.length || !layers.every((layer) => layer?.states?.length)) fail('option', 'createGraph takes a description with at least one layer, and each layer with at least one state');
    desk.give('Description', { ...description, layers: layers.map((layer) => ({ ...layer, states: layer.states.map((state) => (state.samples ? { ...state, samples: state.samples.map((one) => ({ ...one, at: typeof one.at === 'number' ? [one.at, 0] : one.at })) } : state)) })) }, 'graph');
    this._moves = guard(module, 'The animation', () => new module.Moves(bones!));
    forgotten.register(this, this._moves);
    this.layers = Object.freeze(layers.map((layer) => layer.name ?? ''));
    this.#samples = new Map(layers.flatMap((layer, i) => layer.states.map((state) => [`${i} ${state.name ?? ''}`, state.samples?.length ?? 0] as const)));
  }
  /** One character that moves by this graph. */
  animator(): Animator { return new Animator(this); }
  /** How much of each sample of a blend space shows at a place in it, for a tool or a test. */
  weights(state: string, at: number | Vec2, layer = this.layers[0]!): readonly number[] {
    const { module } = this._desk, index = this._layer(layer), count = this.#samples.get(`${index} ${state}`) ?? 0, [x, y] = typeof at === 'number' ? [at, 0] : (components(at, 2, 'weights: at') as [number, number]);
    const from = guard(module, 'The animation', () => this._moves.weights(index, state, x, y, count)) >> 2;
    return Object.freeze(Array.from(module.HEAPF32.subarray(from, from + count)));
  }
  /** @internal */
  _layer(name: string): number { return guard(this._desk.module, 'The animation', () => this._moves.layer(name)); }
}

/** One character and its current state. Make it with {@link Graph.animator}. Each frame: set, {@link update}, {@link solve} and {@link apply}. */
export class Animator {
  #graph: Graph;
  readonly #own: NativeActor;
  readonly #ids = new Map<string, number>();
  #events: readonly AnimationEvent[] | null = null;
  /** @internal */
  constructor(graph: Graph) {
    this.#graph = graph;
    this.#own = guard(graph._desk.module, 'The animation', () => new graph._desk.module.Actor(graph._moves));
    forgotten.register(this, this.#own);
  }
  get graph(): Graph { return this.#graph; }
  /** Switch to another graph for the same model, for example after an edit. Parameters with the same name keep their values, and the pose blends over. */
  bind(graph: Graph, blendSeconds = 0.2): this {
    if (!(graph instanceof Graph) || graph.model !== this.#graph.model) fail('option', 'bind takes a graph for the same model');
    this.#run((own) => own.bind(graph._moves, blendSeconds));
    this.#graph = graph, this.#ids.clear();
    return this;
  }

  /** Set a number or a flag. The value persists until it is changed. */
  set(parameter: string, value: number | boolean): this { this.#run((own) => own.set(this.#id('parameter', parameter), Number(value))); return this; }
  /** Fire a trigger, such as a jump. It stays pending for a short time until a transition consumes it. */
  trigger(parameter: string): this { this.#run((own) => own.trigger(this.#id('parameter', parameter))); return this; }
  /** Cancel a pending trigger. */
  reset(trigger: string): this { this.#run((own) => own.reset(this.#id('parameter', trigger))); return this; }
  get(parameter: string): number { return this.#run((own) => own.get(this.#id('parameter', parameter))); }
  /** Also give events for states that play backward. */
  reverseEvents(on: boolean): this { this.#own.reverse(on); return this; }
  /**
   * Stretch a limb of the graph to a point, such as a foot to a step. The knee or elbow bends towards `pole`. Both are in the space
   * of the character: {@link toLocal} brings a point of the scene there. The goal stays until you change it.
   */
  reach(limb: string, target: Vec3, pole: Vec3, weight = 1): this {
    const to = three(target, 'reach: target'), bend = three(pole, 'reach: pole');
    this.#run((own) => own.reach(this.#id('limb', limb), ...to, ...bend, share(weight, 'reach')));
    return this;
  }
  /** Turn a chain of the graph, such as a neck and a head, towards a point in the space of the character. */
  look(look: string, target: Vec3, weight = 1): this {
    const to = three(target, 'look: target');
    this.#run((own) => own.look(this.#id('look', look), ...to, share(weight, 'look')));
    return this;
  }

  /** Advance by this many seconds: transitions, blends and events. */
  update(seconds: number): this {
    this.#events = null;
    if (!this.#run((own) => own.update(seconds))) fail('option', `update takes seconds from 0, not ${String(seconds)}`);
    return this;
  }
  /** Solve limb and look targets. Call it after {@link update} when the graph has any. */
  solve(): this { this.#run((own) => own.solve()); return this; }
  /** Show the pose on a copy of the model in the scene, or give it to a ragdoll. */
  apply(target: { pose(joints: Float32Array, weights?: Float32Array): unknown }): this {
    const { weights } = this;
    target.pose(this.joints, weights.length ? weights : undefined);
    return this;
  }

  /** Every joint in the space of the one above it: place, rotation and scale, ten numbers each. A copy. */
  get joints(): Float32Array { return this.#floats(this.#own.joints(), this.#own.jointCount() * 10); }
  /** One for each morph target. A copy. */
  get weights(): Float32Array { return this.#floats(this.#own.weights(), this.#own.weightCount()); }
  /** Markers that the last update passed, in order, for example footsteps or the contact of a hit. */
  get events(): readonly AnimationEvent[] {
    return (this.#events ??= this.#row(0) ? Object.freeze(this.#own.events().map((one) => Object.freeze({ ...one, layer: this.#graph.layers[one.layer as unknown as number]! }))) : Object.freeze([]));
  }
  /** Markers that the last update passed and left out of {@link events}, because it reports at most five passes over a loop. */
  get droppedEvents(): number { return this.#own.dropped(); }
  /** With `rootMotion` in the graph. Else it stays 0. */
  get rootMotion(): RootMotion { return Object.freeze({ translation: Object.freeze([this.#row(1), this.#row(2), this.#row(3)] as const), yaw: this.#row(4) }); }
  /** Name of the state that a layer is in or goes to. Without a name the base. */
  state(layer?: string): string { return this.#run((own) => own.stateName(this.#layer(layer))); }
  /** How far the state has played, from 0 to 1. */
  phase(layer?: string): number { return this.#row(6 + 3 * this.#layer(layer)); }
  /** Whether the layer blends from one state to another. */
  transitioning(layer?: string): boolean { return this.#row(7 + 3 * this.#layer(layer)) !== 0; }

  #run<T>(call: (own: NativeActor) => T): T { return guard(this.#graph._desk.module, 'The animation', () => call(this.#own)); }
  #row(index: number): number { return this.#graph._desk.module.HEAPF64[(this.#own.state() >> 3) + index]!; }
  #floats(at: number, count: number): Float32Array { return this.#graph._desk.module.HEAPF32.slice(at >> 2, (at >> 2) + count); }
  #layer(name: string | undefined): number { return name === undefined ? 0 : this.#id('layer', name); }
  #id(kind: 'parameter' | 'layer' | 'limb' | 'look', name: string): number {
    const key = `${kind} ${name}`;
    let id = this.#ids.get(key);
    if (id === undefined) this.#ids.set(key, (id = guard(this.#graph._desk.module, 'The animation', () => this.#graph._moves[kind](name))));
    return id;
  }
}

/** A point of the scene in the space of a character, for {@link Animator.reach} and {@link Animator.look}. */
export function toLocal(character: { readonly position: Iterable<number>; readonly rotation: Iterable<number>; readonly scale?: Iterable<number> | number }, point: Vec3): Vector3Tuple {
  const back = inverse({ position: [...character.position] as unknown as Vector3Tuple, rotation: [...character.rotation] as unknown as readonly [number, number, number, number] });
  const [x, y, z] = turned(back.rotation, three(point, 'toLocal') as unknown as Vector3Tuple), [a, b, c] = back.position, { scale = 1 } = character, [sx, sy, sz] = typeof scale === 'number' ? [scale, scale, scale] : ([...scale] as [number, number, number]);
  return Object.freeze([(x + a) / sx, (y + b) / sy, (z + c) / sz] as const);
}
