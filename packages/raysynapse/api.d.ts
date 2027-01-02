// Every public type of the package except the options, which are in src/options.gen.ts, src/sound.gen.ts, src/input.gen.ts, src/navigation.gen.ts, src/physics.gen.ts, src/animation.gen.ts and src/particles.gen.ts.
// Update it with: node packages/raysynapse/build.mjs --api

// animation.d.ts
import { type Description, type Sample, type State, type Layer } from './animation.gen.js';
import type { Input, Vec2, Vec3, Vector3Tuple } from './types.js';
export { RaySynapseError, type ErrorCode } from './errors.js';
export type { Input, Quat, Vec2, Vec3, Vector3Tuple } from './types.js';
export type { Blend, Condition, Description, Ease, Layer, Limb, Look, Marker, Mask, Parameter, ParameterKind, Sample, State, Test, Transition } from './animation.gen.js';
/** A state of {@link GraphDescription}. In a blend space over one value, `at` may be a single number. */
export interface StateInput extends Omit<Input<State>, 'samples'> {
    readonly samples?: readonly (Omit<Input<Sample>, 'at'> & {
        readonly at: number | Vec2;
    })[];
}
/** A layer of {@link GraphDescription}. */
export interface LayerInput extends Omit<Input<Layer>, 'states'> {
    readonly states: readonly StateInput[];
}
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
interface Owned {
    delete(): void;
}
/** The functions of native/animation.cpp. bindings.test.mjs compares the names. */
export interface NativeMoves extends Owned {
    parameter(name: string): number;
    layer(name: string): number;
    limb(name: string): number;
    look(name: string): number;
    weights(layer: number, state: string, x: number, y: number, count: number): number;
}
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
export declare function createGraph(model: Rigged, description: GraphDescription, { assetBase }?: {
    readonly assetBase?: string | URL;
}): Promise<Graph>;
/** How the characters of one model move. Make it with {@link createGraph}. */
export declare class Graph {
    #private;
    readonly model: Rigged;
    /** Names of its layers. The first one is the base. */
    readonly layers: readonly string[];
    /** One character that moves by this graph. */
    animator(): Animator;
    /** How much of each sample of a blend space shows at a place in it, for a tool or a test. */
    weights(state: string, at: number | Vec2, layer?: string): readonly number[];
}
/** One character and its current state. Make it with {@link Graph.animator}. Each frame: set, {@link update}, {@link solve} and {@link apply}. */
export declare class Animator {
    #private;
    get graph(): Graph;
    /** Switch to another graph for the same model, for example after an edit. Parameters with the same name keep their values, and the pose blends over. */
    bind(graph: Graph, blendSeconds?: number): this;
    /** Set a number or a flag. The value persists until it is changed. */
    set(parameter: string, value: number | boolean): this;
    /** Fire a trigger, such as a jump. It stays pending for a short time until a transition consumes it. */
    trigger(parameter: string): this;
    /** Cancel a pending trigger. */
    reset(trigger: string): this;
    get(parameter: string): number;
    /** Also give events for states that play backward. */
    reverseEvents(on: boolean): this;
    /**
     * Stretch a limb of the graph to a point, such as a foot to a step. The knee or elbow bends towards `pole`. Both are in the space
     * of the character: {@link toLocal} brings a point of the scene there. The goal stays until you change it.
     */
    reach(limb: string, target: Vec3, pole: Vec3, weight?: number): this;
    /** Turn a chain of the graph, such as a neck and a head, towards a point in the space of the character. */
    look(look: string, target: Vec3, weight?: number): this;
    /** Advance by this many seconds: transitions, blends and events. */
    update(seconds: number): this;
    /** Solve limb and look targets. Call it after {@link update} when the graph has any. */
    solve(): this;
    /** Show the pose on a copy of the model in the scene, or give it to a ragdoll. */
    apply(target: {
        pose(joints: Float32Array, weights?: Float32Array): unknown;
    }): this;
    /** Every joint in the space of the one above it: place, rotation and scale, ten numbers each. A copy. */
    get joints(): Float32Array;
    /** One for each morph target. A copy. */
    get weights(): Float32Array;
    /** Markers that the last update passed, in order, for example footsteps or the contact of a hit. */
    get events(): readonly AnimationEvent[];
    /** Markers that the last update passed and left out of {@link events}, because it reports at most five passes over a loop. */
    get droppedEvents(): number;
    /** With `rootMotion` in the graph. Else it stays 0. */
    get rootMotion(): RootMotion;
    /** Name of the state that a layer is in or goes to. Without a name the base. */
    state(layer?: string): string;
    /** How far the state has played, from 0 to 1. */
    phase(layer?: string): number;
    /** Whether the layer blends from one state to another. */
    transitioning(layer?: string): boolean;
}
/** A point of the scene in the space of a character, for {@link Animator.reach} and {@link Animator.look}. */
export declare function toLocal(character: {
    readonly position: Iterable<number>;
    readonly rotation: Iterable<number>;
    readonly scale?: Iterable<number> | number;
}, point: Vec3): Vector3Tuple;

// camera.d.ts
import { Vector3 } from './math.js';
import type { Vec3 } from './types.js';
/** Where the picture is taken from. Lengths are in metres, +Y is up and the view is right-handed. */
export declare class Camera {
    #private;
    get position(): Vector3;
    set position(value: Vec3);
    /** The point in the middle of the picture. */
    get target(): Vector3;
    set target(value: Vec3);
    /** The direction the camera looks in. Set it instead of `target` for a first-person view. */
    get direction(): readonly [number, number, number];
    set direction(value: Vec3);
    /** Which way is up in the picture. [0, 1, 0] by default. */
    get up(): Vector3;
    set up(value: Vec3);
    /** Vertical field of view in radians. @defaultValue 0.8 */
    get fov(): number;
    set fov(value: number);
    /** Nothing closer than this is drawn. @defaultValue 0.05 */
    get near(): number;
    set near(value: number);
    /** Nothing further away than this is drawn. @defaultValue 1000 */
    get far(): number;
    set far(value: number);
    /** Height of the picture in metres for a view without perspective. 0 is a perspective view. */
    get orthographicHeight(): number;
    set orthographicHeight(value: number);
    /** Look at a point. The same as setting `target`. */
    lookAt(point: Vec3): this;
    /** Call this when the view jumps, so the last picture does not smear into the new one. */
    cut(): void;
}

// cameras.d.ts
import type { SceneObject } from './objects.js';
import type { Body, CameraKey, CameraState, Comfort, FilmShot, Lens, Offer, Orbit } from './options.gen.js';
import type { Input, Quat, Vec2, Vec3, Vector3Tuple } from './types.js';
/** Follows a subject and turns around it. Make one with {@link Cameras.orbit} and keep it. */
export declare class OrbitCamera {
    #private;
    /** Change any of them at any time. */
    readonly settings: Orbit;
    /** Radius in metres around the subject that must be visible while `others` are framed. Take it from the bounds of the drawn object. */
    radius: number;
    /**
     * Call once per frame, after the subject has moved. `turn` is the look input of this frame in radians, to the right
     * and up. `others` are further subjects to keep in the picture: the camera makes room for them.
     */
    update(subject: Vec3, turn: Vec2, seconds: number, others?: readonly Input<Body>[]): CameraState;
    /** The subject changed its position discontinuously. The next update jumps there and the picture cuts. */
    teleport(): void;
}
/** One shot of a {@link Film}. */
export interface Shot extends Input<FilmShot> {
    readonly keys: readonly Input<CameraKey>[];
}
/** Plays shots one after another with a cut between them. Make one with {@link Cameras.film}. */
export declare class Film {
    #private;
    /** Seconds from the first picture to the last. */
    readonly length: number;
    /** Seconds since its start. */
    get time(): number;
    /** The number of the shot on screen, from 0. */
    get shot(): number;
    get playing(): boolean;
    /** Start, or go to another moment. */
    play(seconds?: number): void;
    /** Stop the film. The camera of the game takes over. */
    stop(): void;
    /** Call once per frame, also while no film plays. */
    update(seconds: number): void;
    /** True in the one frame that reaches this moment, to trigger an event such as a line of speech. */
    passed(seconds: number): boolean;
    /** The camera at the current time. Offer it while the film plays. */
    get state(): CameraState;
}
/** A smooth path through points, measured in metres. Make one with {@link Cameras.rail}. */
export declare class Rail {
    #private;
    readonly length: number;
    /** The place this many metres from the start. It stops at both ends. */
    at(metres: number): Vector3Tuple;
    /** How far along the rail its nearest place to a point is. */
    nearest(place: Vec3): number;
}
/** Camera collision: the distance along a ray to the first obstacle, or `reach` when there is none. */
export type Walls = (origin: Vector3Tuple, direction: Vector3Tuple, reach: number) => number;
/** Selects the active camera. Each frame offer the cameras that want the view, then call `step` once. The highest priority wins. */
export declare class Cameras {
    #private;
    /** Strength of shake and blur, from 0 to 1. Expose these in the settings of the game. */
    readonly comfort: Comfort;
    /** What blocks a camera: every object except those in `ignore`, or a custom function, for example of a physics engine. */
    walls: 'scene' | Walls | null;
    /** Objects that `walls = 'scene'` ignores. Add the player and what it carries. */
    readonly ignore: Set<SceneObject>;
    /** A camera that follows a subject and turns around it. */
    orbit(settings?: Input<Orbit>): OrbitCamera;
    /** Shots with keys for the camera, its lens and its focus. */
    film(shots: readonly Shot[]): Film;
    /** A path to slide a camera along. */
    rail(points: readonly Vec3[]): Rail;
    /** A camera at `eye` that looks at `target`. */
    look(eye: Vec3, target: Vec3, lens?: Input<Lens>, roll?: number): CameraState;
    /** The same camera beside something that stands or moves, such as a door, a ship or an object of the scene. */
    within(place: {
        readonly position: Vec3;
        readonly rotation: Quat;
    }, state: Input<CameraState>): CameraState;
    /** Offer a camera for this frame. A camera ends when you stop offering it. `enter` and `leave` are seconds to blend, 0 cuts. */
    offer(name: string, state: Input<CameraState>, how?: Input<Offer>): void;
    /** Once a frame, after the last offer. It sets `renderer.camera`, and focus and motion blur when the lens has them. */
    step(seconds: number): void;
    /** Shake the picture. 1 corresponds to an explosion beside the camera and 0.3 to a heavy step. It decays within a second. */
    shake(strength: number): void;
    /** Forget the last picture. The next step cuts. */
    cut(): void;
    /** The camera on screen, also in the middle of a blend. It leaves shaking out, so aim with this one. */
    get shown(): CameraState;
    /** True while this camera has the picture. */
    live(name: string): boolean;
    /** Blend progress: 0 at the start of a blend and 1 when the camera is fully active. */
    get progress(): number;
    /** What the last step did to the picture. */
    get changed(): 'none' | 'first' | 'cut' | 'jump' | 'guess' | 'blend';
    /** Metres that camera collision has moved the camera towards its subject. */
    get pulled(): number;
    /** Distance between the camera and its subject in metres. Use it to fade the subject at close range. */
    get room(): number;
    /** One line about which camera is active and why. */
    get why(): string;
    /** Metres to keep from a wall. @defaultValue 0.15 */
    get margin(): number;
    set margin(value: number);
    /** Seconds to wait before the camera moves back out from a wall. @defaultValue 0.35 */
    get hold(): number;
    set hold(value: number);
    /** Seconds until it is back out. @defaultValue 1.2 */
    get back(): number;
    set back(value: number);
}

// debug.d.ts
import type { Camera } from './camera.js';
import { type DebugDrawStats, type DebugStyle } from './options.gen.js';
import type { DebugTarget, DebugWords } from './sheet.js';
import type { Input, Quat, Vec3, Vec4, Vector3Tuple } from './types.js';
/** How a shape looks, how long it stays and which group it is in. */
export interface DebugOptions extends Omit<Input<DebugStyle>, 'color'> {
    /** Red, green and blue from 0 to 1, and how solid it is. */
    readonly color?: Vec3 | Vec4;
    /** The name of its group, which `show` switches on and off. It is made the first time. */
    readonly channel?: string;
}
/** A group of shapes. */
export interface DebugChannel {
    readonly name: string;
    readonly shown: boolean;
}
/** Where a shape is: its own space in the scene. */
export interface DebugPlace {
    readonly position?: Vec3;
    readonly rotation?: Quat;
    readonly scale?: Vec3 | number;
}
/**
 * Lines, boxes, text and other shapes that visualise game state, such as a path, a hit or the state of a character. A
 * shape stays for one frame, for some `seconds`, or until the next fixed step. A shape with invalid numbers is skipped
 * and counted in {@link stats}. Nothing is loaded or drawn until the first call.
 *
 * ```ts
 * renderer.debug.box([-1, 0, -1], [1, 2, 1], { color: [0.2, 1, 0.4], fill: 0.1, channel: 'triggers' });
 * renderer.debug.text(hero.position, 'attack', { color: [1, 1, 1] });
 * ```
 */
export declare class Debug implements DebugTarget {
    #private;
    line(from: Vec3, to: Vec3, options?: DebugOptions): this;
    /** Through all points, and back to the first one with `closed`. Three numbers a point. */
    lines(points: readonly Vec3[] | Float32Array, closed?: boolean, options?: DebugOptions): this;
    arrow(from: Vec3, to: Vec3, options?: DebugOptions, head?: number): this;
    /** A way through the world and where it met something, as `renderer.raycast` or `world.ray` found it. The rest of it is dim. */
    ray(from: Vec3, way: Vec3, hit?: {
        readonly position?: Vec3;
        readonly at?: Vec3;
        readonly normal?: Vec3;
    } | null, options?: DebugOptions): this;
    cross(centre: Vec3, size?: number, options?: DebugOptions): this;
    /** The X, Y and Z axes of a place in red, green and blue. */
    axes(place: DebugPlace, size?: number, options?: DebugOptions): this;
    /** Lines on a plane, `count` cells to each side of the centre. */
    grid(centre: Vec3, { normal, cell, count }?: {
        readonly normal?: Vec3;
        readonly cell?: number;
        readonly count?: number;
    }, options?: DebugOptions): this;
    triangle(a: Vec3, b: Vec3, c: Vec3, options?: DebugOptions): this;
    /** A flat convex polygon with its corners in order. */
    polygon(corners: readonly Vec3[] | Float32Array, options?: DebugOptions): this;
    box(minimum: Vec3, maximum: Vec3, options?: DebugOptions, place?: DebugPlace): this;
    /** The frustum of a camera, up to `distance` or to its far plane. */
    frustum(camera: Camera, distance?: number, options?: DebugOptions): this;
    /** Part of a circle around `normal`, from the direction `from` on, in radians. */
    arc(centre: Vec3, normal: Vec3, from: Vec3, angle: number, radius: number, options?: DebugOptions): this;
    circle(centre: Vec3, normal: Vec3, radius: number, options?: DebugOptions): this;
    /** A square on a plane, with the way it faces. */
    plane(centre: Vec3, normal: Vec3, size?: number, options?: DebugOptions): this;
    sphere(centre: Vec3, radius: number, options?: DebugOptions): this;
    /** A capsule between the centres `a` and `b` of its two round ends. */
    capsule(a: Vec3, b: Vec3, radius: number, options?: DebugOptions): this;
    /** From the centre of one end to the centre of the other. With `top` it narrows or widens. */
    cylinder(a: Vec3, b: Vec3, radius: number, options?: DebugOptions, top?: number): this;
    cone(tip: Vec3, base: Vec3, radius: number, options?: DebugOptions): this;
    /** Every edge and face of triangles, such as `model.triangles()`. */
    mesh(positions: Float32Array | readonly Vec3[], indices?: Uint32Array | readonly number[] | null, options?: DebugOptions, place?: DebugPlace): this;
    /** Words that face the camera, with their middle at the position. ASCII. `size` is the height of a capital in pixels. */
    text(position: Vec3, words: string, options?: DebugOptions, size?: number): this;
    screenLine(from: readonly [x: number, y: number], to: readonly [x: number, y: number], options?: DebugOptions): this;
    screenBox(low: readonly [x: number, y: number], high: readonly [x: number, y: number], options?: DebugOptions): this;
    screenText(corner: readonly [x: number, y: number], words: string, options?: DebugOptions, size?: number): this;
    /** Wrap each fixed step. Shapes of the previous step are removed, and shapes drawn in `draw` stay until the next step,
     * so they do not flicker in frames without a step. */
    step(draw: () => void): void;
    /** Freezes the current shapes and ignores new ones, for inspection with a free camera. */
    get frozen(): boolean;
    set frozen(value: boolean);
    /** When false, every call returns at once and nothing is drawn. */
    get enabled(): boolean;
    set enabled(value: boolean);
    clear(): void;
    /** Switch a group on or off, also before it has a shape. */
    show(channel: string, shown?: boolean): void;
    shown(channel: string): boolean;
    get channels(): readonly DebugChannel[];
    /** Statistics of the last picture, including skipped shapes. Null before the first picture that could show shapes. */
    get stats(): DebugDrawStats | null;
    get eye(): Vector3Tuple;
    /** Lines, triangles and words that another part collected, such as `world.draw(renderer.debug)`. */
    put(records: Uint8Array, words: readonly DebugWords[], channel?: string): this;
}

// errors.d.ts
/**
 * What went wrong, for code that handles an error.
 * - `unsupported`: this browser or device cannot draw with WebGPU
 * - `option`: a setting has a wrong name, type or value, or two settings cannot be combined
 * - `asset`: a model or picture cannot be read
 * - `budget`: the scene is full. The message names the limit in `createRenderer({ budget })`
 * - `removed`: the object, model or light was removed before this call
 * - `disposed`: the renderer was disposed before this call
 * - `device-lost`: the browser took the graphics device away. Make a new renderer
 * - `network`: a file did not download
 * - `internal`: a fault in the library. Please report it
 */
export type ErrorCode = 'unsupported' | 'option' | 'asset' | 'budget' | 'removed' | 'disposed' | 'device-lost' | 'network' | 'internal';
/** Every error this library throws on purpose. Read `code` to tell them apart. */
export declare class RaySynapseError extends Error {
    readonly code: ErrorCode;
    constructor(code: ErrorCode, message: string, options?: ErrorOptions);
}
export declare const fail: (code: ErrorCode, message: string, cause?: unknown) => never;

// images.d.ts
/** A picture: its address, a file, or anything a canvas can draw. */
export type ImageSource = string | URL | Blob | ImageData | ImageBitmap | HTMLImageElement | HTMLCanvasElement | OffscreenCanvas | HTMLVideoElement;

// index.d.ts
export { createRenderer, Renderer, type Hit, type LoadOptions, type MeshInput, type Projected, type RendererOptions, type RendererStats, type Shapes, type SunShadows } from './renderer.js';
export { checkSupport, type Support } from './support.js';
export { Model, SceneObject, type Clip, type Light, type PlayOptions, type SpawnOptions, type TextureSlot } from './objects.js';
export { Face, mouthShapes, Swing, type ExpressionKeys, type EyeKeys, type FaceOptions, type MouthShape, type ShapeKeys } from './living.js';
export { Level as SceneLevel, Terrain, type Fire, type FireOptions, type FireParts, type FirePattern, type LevelNode, type LevelOptions, type LevelValue, type LevelView, type TerrainHit, type TerrainLayer, type TerrainOptions } from './scenery.js';
export { Camera } from './camera.js';
export { Debug, type DebugChannel, type DebugOptions, type DebugPlace } from './debug.js';
export type { DebugTarget, DebugWords } from './sheet.js';
export type { Pose } from './pose.js';
export { Cameras, Film, OrbitCamera, Rail, type Shot, type Walls } from './cameras.js';
export { Profiler, type MemoryReport, type MemoryUse, type ProfileHitch, type ProfileReport, type ProfileRow, type ProfilerSettings } from './profiler.js';
export { Quaternion, Vector3 } from './math.js';
export { RaySynapseError, type ErrorCode } from './errors.js';
export { reset } from './options.js';
export type { ImageSource } from './images.js';
export type { PaintedPart, PaintedPicture } from './surfaces.js';
export type { SkyGradient, SkyMood, SkyOptions, SkyPixels, SkyPlace, SkySource, SkyTime } from './sky.js';
export type * from './types.js';
export type * from './options.gen.js';

// input.d.ts
import { type ActionType, type Contact, type DeviceInfo, type DeviceKind, type Family, type Key, type MouseControl, type PadControl, type Rumble, type Settings, type Source, type TouchControl } from './input.gen.js';
import type { Input, Vec2, Vector2Tuple } from './types.js';
export type { ActionType, Contact, DeviceInfo, DeviceKind, Family, Key, MouseControl, PadControl, Rumble, Settings, Source, TouchControl };
export type { PressPoints, StickShape } from './input.gen.js';
export { RaySynapseError, type ErrorCode } from './errors.js';
export type { Input, Vec2, Vec3, Vector2Tuple, Vector3Tuple } from './types.js';
/** Every input of a device, by the name it has in saved controls. */
export type Control = Key | MouseControl | PadControl | TouchControl | `Joystick.button${number}` | `Joystick.axis${number}`;
declare const combined: unique symbol;
/** One way to use an action: a control, or what `cross`, `pair` and `chord` make of several. */
export type Binding = Control | (string & {
    readonly [combined]: true;
});
/** Four buttons that act as a stick: `cross('KeyW', 'KeyA', 'KeyS', 'KeyD')`. */
export declare const cross: (up: Control, left: Control, down: Control, right: Control) => Binding;
/** Two buttons that act as an axis. */
export declare const pair: (negative: Control, positive: Control) => Binding;
/** The last one goes down while the others are held: `chord('ControlLeft', 'KeyS')`. */
export declare const chord: (held: Control, ...then: readonly [pressed: Control] | readonly [alsoHeld: Control, pressed: Control]) => Binding;
/** Factor for look input while the camera is zoomed in, so that targets cross the screen at the same rate. Both arguments are fields of view in radians. */
export declare const zoomScale: (now: number, usual: number) => number;
/** An action and its default controls. */
export interface ActionInput {
    /** `button` is for jump and fire, `axis` for a throttle or zoom, `stick` for walking, and `look` turns a camera. @defaultValue 'button' */
    readonly type?: ActionType;
    readonly bindings: readonly Binding[];
    /** Sets are enabled and disabled together. Actions without a set belong to `'game'`, which is enabled from the start. */
    readonly set?: string;
    /** One press starts the action and the next one ends it. Recommended as an accessibility option for every held action. */
    readonly toggle?: boolean;
}
export type ActionList = Readonly<Record<string, ActionInput>>;
type Names<List> = Extract<keyof List, string>;
/** The actions of a list that have one of these types, so a question about another one is an error in the editor. */
export type Of<List extends ActionList, T extends ActionType> = string extends keyof List ? string : {
    [K in Names<List>]: (List[K] extends {
        readonly type: infer Own;
    } ? Own : 'button') extends T ? K : never;
}[Names<List>];
/** The sets of a list. */
export type SetOf<List extends ActionList> = string extends keyof List ? string : 'game' | {
    [K in Names<List>]: List[K] extends {
        readonly set: infer Own extends string;
    } ? Own : never;
}[Names<List>];
/** One device. Compare it with `===`, or use it as a key of a Map. The handle stays invalid after the device was unplugged. */
export type Device = number & {
    readonly device: unique symbol;
};
/** A device that is connected. */
export interface Connected extends DeviceInfo {
    readonly id: Device;
}
/** A raw input event. Actions are usually the better interface. */
export interface Happening {
    /** `focusLost`: the page lost the focus, and every control is released. */
    readonly type: 'control' | 'connected' | 'lost' | 'focusLost';
    /** Seconds on the clock of the devices. */
    readonly time: number;
    readonly device: Device | null;
    readonly control: Control | null;
    /** Buttons, triggers and axes use the first number. Up and right are positive. */
    readonly value: Vector2Tuple;
}
/** What to show for an action. */
export interface Prompt {
    /** Null when the action has none for this source. */
    readonly binding: Binding | null;
    readonly source: Source;
    readonly family: Family;
    /** "Space", "A" or "Cross". Draw your own picture for it where you have one. */
    readonly text: string;
}
/** A new control that a player chose. See {@link Actions.listen}. */
export interface Change<List extends ActionList = any> {
    readonly action: Names<List>;
    /** The replaced control. Null when one is added. */
    readonly from: Control | null;
    readonly to: Control;
    readonly before: Binding | null;
    readonly after: Binding;
    /** Actions of the same set that use the new one already. */
    readonly others: readonly Names<List>[];
}
export interface InputOptions {
    /** The element that receives mouse and touch input. */
    readonly canvas: HTMLElement;
    /** The address of the `dist` folder, when your bundler or server puts `raysynapse-input.wasm` somewhere else. */
    readonly assetBase?: string | URL;
}
/** Opens the keyboard, mouse, gamepad and touch devices of the page. */
export declare function createDevices(options: InputOptions): Promise<Devices>;
/** The devices of a page. One is enough for every player. */
export declare class Devices {
    #private;
    /** The actions of one player. For several players, create one each and assign devices with `own`. */
    actions<const List extends ActionList>(list: List, settings?: Input<Settings>): Actions<List>;
    /** Call it once a frame, before `update` of the players. */
    poll(): void;
    /** Replaces `poll` in tests and replays that supply their own time. */
    advance(seconds: number): void;
    /** Seconds, at the last `poll`. */
    get now(): number;
    /** What happened between the last two calls of `poll`. */
    get events(): readonly Happening[];
    /** What is connected now. The keyboard, the mouse and the screen always are. */
    get list(): readonly Connected[];
    /** Null for one that is gone. */
    find(device: Device | null): Connected | null;
    get keyboard(): Device;
    get mouse(): Device;
    get touch(): Device;
    /** Add a virtual device, for a test or for custom on-screen buttons. */
    connect({ kind, family, name }?: {
        readonly kind?: DeviceKind;
        readonly family?: Family;
        readonly name?: string;
    }): Device;
    disconnect(device: Device): void;
    /** Post input of a virtual device. A button is 1 or 0, and a stick has two numbers. Without a time the event happens now. */
    post(device: Device, control: Control, value: number | Vec2, at?: number): void;
    /** Let go of everything. */
    focusLost(): void;
    /** Capture the mouse for a camera. The browser does so at the next click. Escape or a focus change ends the capture at any time, so show the menu when `captured` turns false. */
    capture(on: boolean): void;
    get captured(): boolean;
    /** Where the pointer is, in pixels from the left and the top of the picture. Null while it is held or elsewhere. */
    get pointer(): Vector2Tuple | null;
    /** The fingers and pens on the picture. */
    get contacts(): readonly Contact[];
    /** Overlapping effects use the strongest one. They stop by themselves and when the page loses the focus. */
    rumble(device: Device, effect: Input<Rumble>): void;
    stopRumble(): void;
    /** The device whose button or key was pressed since the last frame, for example to let a new player join. */
    get pressed(): Device | null;
    /** Record all input as text, for a test, a demo or a bug report. Keys that no action uses are left out. The recording ends by itself when it is longer than `limit` bytes. */
    record(on: boolean, limit?: number): void;
    /** True when the last recording ended at its limit. What was recorded can be played. */
    get recordingFull(): boolean;
    get recording(): string;
    /** Play a recording back. Real devices are ignored until it ends. False when the text is not a recording. */
    play(recording: string): boolean;
    /** End the playback. */
    stop(): void;
    get playing(): boolean;
    /** The real device whose button was pressed during playback. End a demo with `stop`. */
    get interrupted(): Device | null;
    /** The label of this key on the keyboard layout of the player, where the browser reports it. `KeyW` is "Z" in France. */
    label(key: Key): string;
    /** Stop listening to the page. The actions end with it. */
    dispose(): void;
}
/** The actions of one player at one moment. */
export declare class State<List extends ActionList = any> {
    #private;
    /** Pressed since the last update. */
    pressed(action: Of<List, 'button'>): boolean;
    /** Number of presses since the last update. A slow frame can contain two. */
    presses(action: Of<List, 'button'>): number;
    /** Held now, or pressed at any time since the last update. */
    down(action: Of<List, 'button'>): boolean;
    /** Released by the player since the last update. */
    released(action: Of<List, 'button'>): boolean;
    /** Ended without a release by the player: a menu opened or the gamepad was disconnected. */
    cancelled(action: Of<List, 'button'>): boolean;
    /** Seconds that the action has been held, or 0. */
    heldFor(action: Of<List, 'button'>): number;
    /** True once, when it has been held for `settings.hold`. */
    longPressed(action: Of<List, 'button'>): boolean;
    /** From 0 to 1 on the way there, to draw a ring that fills. */
    longPress(action: Of<List, 'button'>): number;
    /** Let go within `settings.tap`. */
    tapped(action: Of<List, 'button'>): boolean;
    /** The second of two taps went down. */
    doubleTapped(action: Of<List, 'button'>): boolean;
    /** On the press and then again and again while it is held. */
    repeated(action: Of<List, 'button'>): boolean;
    /** True once for a press up to `seconds` ago (input buffering). Query it while the character can jump, so that a jump pressed just before landing still counts. */
    take(action: Of<List, 'button'>, seconds?: number): boolean;
    /** From -1 to 1. */
    axis(action: Of<List, 'axis'>): number;
    /** Up to 1 long. Right and up are positive. */
    stick(action: Of<List, 'stick'>): Vector2Tuple;
    /** Radians since the last update. Right and up are positive. */
    look(action: Of<List, 'look'>): Vector2Tuple;
    /** Of an axis since the last update: the notches of a wheel, and `perSecond` for each second at full strength. */
    change(action: Of<List, 'axis'>, perSecond?: number): number;
    /** Steps through a menu from a stick: -1, 0 or 1 to the right and up, repeated while it is held. */
    navigate(action: Of<List, 'stick'>): Vector2Tuple;
    /** Seconds, at the last update. */
    get now(): number;
}
/** The actions of one player. Queries refer to the last `update`. To pass them to a function use `Actions<typeof list>`, or `Actions` for any list. */
export declare class Actions<List extends ActionList = any> extends State<List> {
    #private;
    /** Once a frame, after `devices.poll()`. */
    update(): void;
    /** For a fixed time step: call it for each step and query what it returns. Every press reaches exactly one step, at any frame rate. */
    step(seconds: number): State<List>;
    /** The set enabled last has priority. Lower sets do not see the controls that it uses. With `only` they receive no input, as under a menu. */
    enable(set: SetOf<List>, only?: boolean): void;
    disable(set: SetOf<List>): void;
    enabled(set: SetOf<List>): boolean;
    /** The actions as they are now, with the controls that the player chose. */
    get list(): Readonly<Record<Names<List>, Required<ActionInput>>>;
    /** Settings that the player can change. To change one, write `player.settings = { ...player.settings, invertLookY: true }`. Omitted fields return to their defaults. */
    get settings(): Settings;
    set settings(settings: Input<Settings>);
    /** Whether one press starts an action and the next one ends it. */
    toggle(action: Of<List, 'button'>, on: boolean): void;
    /** Queries of unknown actions or of actions with another type, each reported once. */
    get problems(): readonly string[];
    /** The input source used last. Show prompts for this one. */
    get source(): Source;
    /** What to show for an action: for the device in use, or for the one you name. */
    prompt(action: Names<List>, source?: Source): Prompt;
    /** The words for a control, as in a prompt. */
    text(binding: Binding | null): string;
    /**
     * Let players choose their controls. After this the next key, button or stick that fits is the new one, and
     * nothing else hears it. Escape or the time ends the wait. `slot` counts the controls that the action has for this
     * source, and one more than there are adds one. `part` is the direction of four keys: 0 up, 1 left, 2 down, 3 right.
     */
    listen(action: Names<List>, source: Source, slot?: number, part?: number, seconds?: number): void;
    stopListening(): void;
    /** Seconds that are left. 0 when it is over. */
    get listening(): number;
    /** The control that the player chose, returned once. Check `others`, confirm with the player and call `bind`. */
    heard(): Change<List> | null;
    /** Apply the result of `heard`. Conflicting actions get the control that became free, or with `share` both use the new one. False when the action has changed since. */
    bind(change: Change<List>, share?: boolean): boolean;
    /** Set all controls of an action. */
    bind(action: Names<List>, bindings: readonly Binding[]): boolean;
    /** Restore the defaults of the game: one action, or all controls and toggles. The settings stay. */
    reset(action?: Names<List>): void;
    /** Actions that this source cannot reach. */
    without(source: Source): readonly Names<List>[];
    /** The changed controls and settings as text, for example for `localStorage`. */
    save(): string;
    /** Reset to the defaults of the game and apply these changes. Returns the entries that could not be used. An invalid text changes nothing. */
    load(saved: string): readonly string[];
    /** On the active gamepad, scaled by the rumble setting. */
    rumble(effect: Input<Rumble>): void;
    /** For several players. The first call restricts this one to the devices that it owns. */
    own(device: Device): void;
    disown(device: Device): void;
    /** Remove the player. */
    dispose(): void;
}

// living.d.ts
import type { Blinking, FaceSetup, Gaze } from './options.gen.js';
import type { Input, Vec3, Vector3Tuple } from './types.js';
/** The mouth shapes that speech is made of, in the order of `sounds.mouth(voice)`. */
export declare const mouthShapes: readonly ["sil", "PP", "FF", "TH", "DD", "kk", "CH", "SS", "nn", "RR", "aa", "E", "ih", "oh", "ou"];
export type MouthShape = (typeof mouthShapes)[number];
/** Shape keys of the model and how much of each: `{ mouthSmileLeft: 1, mouthSmileRight: 0.8 }`. */
export type ShapeKeys = Readonly<Record<string, number>>;
/** Shape keys that turn an eye, or only move its lids. */
export interface EyeKeys {
    readonly inward?: ShapeKeys;
    readonly outward?: ShapeKeys;
    readonly up?: ShapeKeys;
    readonly down?: ShapeKeys;
}
/** A custom expression, with the remaining weight of blinks, gaze and speech while it is active. */
export interface ExpressionKeys {
    readonly keys: ShapeKeys;
    readonly blink?: number;
    readonly gaze?: number;
    readonly speech?: number;
}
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
/** The face of one copy: expressions, blinks, gaze and speech over whatever its clips do. Read it from {@link SceneObject.face}. */
export declare class Face {
    #private;
    /** How often it blinks, and how fast. Change it at any time. */
    readonly blinking: Blinking;
    /** How a look is shared between eyes and head, and the amount of eye motion at rest. Change it at any time. */
    readonly gaze: Gaze;
    /** What {@link set} knows: the expressions of the file, then its shape keys. */
    get names(): readonly string[];
    has(name: string): boolean;
    /** Blend an expression or a shape key to this weight, from 0 to 1, within `seconds`. The weight persists. A name without its side, such as `mouthSmile`, moves left and right. */
    set(name: string, amount: number, seconds?: number): this;
    /** All of them back to 0. */
    clear(seconds?: number): this;
    /** The current weight. */
    amount(name: string): number;
    /** Look at a place in the scene. Call it every frame for a moving target. The eyes lead and the head follows. */
    look(at: Vec3): this;
    /** Clear the gaze target. The eyes make small idle movements. */
    lookAhead(): this;
    get looking(): boolean;
    /** Blink now, besides the blinks that come by themselves. */
    blink(): this;
    /** Lip sync: the weight of each of {@link mouthShapes}. Call it every frame with `sounds.mouth(voice)`. The mouth closes when the calls end. */
    mouth(shapes: ArrayLike<number>): this;
    /** Scale of the mouth movement. 1 is the default, lower values mumble and higher values articulate more clearly. */
    get speech(): number;
    set speech(value: number);
}
/** The swinging parts of one copy. Get it from {@link SceneObject.swing}. */
export declare class Swing {
    #private;
    /** How many parts swing. */
    readonly chains: number;
    /** Wind in metres a second along the axes of the scene. Vary it for gusts. */
    get wind(): Vector3Tuple;
    set wind(value: Vec3);
    /** Drag of the air, in 1/s. 0 is no air, and no wind either. 1.6 at first. */
    get air(): number;
    set air(value: number);
    /** Reset all velocities. The parts restart from the animated pose. */
    rest(): void;
}

// math.d.ts
import type { Quat, Vec3 } from './types.js';
/** Read numbers out of a tuple or an object with x, y, z and w. Throws for anything else. */
export declare function components(value: unknown, size: number, name: string): number[];
/** A point, direction or scale that tells its owner when it changes. */
export declare class Vector3 {
    #private;
    get x(): number;
    get y(): number;
    get z(): number;
    set x(value: number);
    set y(value: number);
    set z(value: number);
    set(value: Vec3): this;
    set(x: number, y: number, z: number): this;
    toArray(): [number, number, number];
    toJSON(): [number, number, number];
    [Symbol.iterator](): IterableIterator<number>;
}
/** A rotation. Assign a unit quaternion, or use {@link setAxisAngle} and {@link setEuler}. */
export declare class Quaternion {
    #private;
    get x(): number;
    get y(): number;
    get z(): number;
    get w(): number;
    set(value: Quat): this;
    /** Turn by an angle in radians around an axis. */
    setAxisAngle(axis: Vec3, radians: number): this;
    /** Angles in radians around x, y and z, applied in that order as in three.js. */
    setEuler(x: number, y: number, z: number): this;
    toArray(): [number, number, number, number];
    toJSON(): [number, number, number, number];
    [Symbol.iterator](): IterableIterator<number>;
}

// navigation.d.ts
import { type AgentSettings, type CrowdSettings, type Doing, type Go, type Is, type LinkSettings, type Picture, type Reach, type Settings, type Stats, type VolumeSettings, type Who, type Why } from './navigation.gen.js';
import { type DebugTarget } from './sheet.js';
import type { Input, Quat, Vec2, Vec3, Vector3Tuple } from './types.js';
import { Volume } from './volume.js';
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
export type Shape = {
    readonly box: Vec3;
} | {
    readonly height: number;
    readonly radius: number;
} | {
    readonly hull: Float32Array | readonly number[];
};
/** A handle that the map returned. The number stays the same when the same calls build the map again, so a save can store it: `{ type, number, map: map.id }`. */
export interface Handle<Type extends HandleType> {
    readonly type: Type;
    readonly number: number;
    readonly map: number;
}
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
    readonly refused: readonly {
        readonly x: number;
        readonly z: number;
        readonly why: string;
    }[];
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
/**
 * Make an empty map. Add ground to it, call `finish()` while your level loads and then `update()` in every step of the
 * game. It also works in a worker.
 */
export declare function createMap(options?: MapOptions): Promise<NavigationMap>;
/** Where somebody can walk, and the way there. Metres, seconds and radians, with y up. Make it with {@link createMap}. */
export declare class NavigationMap {
    #private;
    /** For handles that a save kept: `{ type: 'door', number, map: map.id }`. */
    readonly id: number;
    /** Add triangles to the ground. They are copied. With a place that has a `scale`, such as a copy from `renderer.spawn`, they are scaled too. */
    add(mesh: Mesh, place?: PlaceOn & {
        readonly scale?: Vec3 | number;
    }): Ground;
    /** Remove ground, an obstacle, a zone, a door, a link or a platform with everything on it. */
    remove(handle: Handle<HandleType>): void;
    /** Call once in every step of the game. New ground, obstacles and the results of `find` take effect only here. */
    update(): void;
    /** Build everything that is pending now. For loading. */
    finish(): void;
    /** The finished ground as bytes for {@link load}, so that a page does not have to build it. With an area, only that part. With a platform, what is on that. */
    bake(area?: Area | null, platform?: Platform | null): Uint8Array;
    /** At once, and beside what is there. */
    load(baked: Uint8Array | ArrayBuffer, platform?: Platform | null): Report;
    /**
     * Ground that moves, such as a ship, a train or a lift. It has its own space, whose origin is at the place. What is put
     * `on` it is given in that space. Questions are in the world, and find it where it is now. Moving costs nothing.
     */
    platform(place?: Place): Platform;
    /** In every step in which it moves, before `update`. */
    drive(platform: Platform, place: Place): void;
    /** Where it is. */
    pose(platform: Platform): {
        readonly position: Vector3Tuple;
        readonly rotation: readonly [x: number, y: number, z: number, w: number];
    };
    /** Where the corner of a path is now, when its platform has moved. */
    now(corner: Corner): Vector3Tuple;
    /** The same, but a few tiles in every `update`, for a world that is loaded while the game plays. Damaged tiles are in {@link problems}. */
    stream(baked: Uint8Array | ArrayBuffer): Report;
    /** Take out what was loaded there, a few tiles in every `update`. Obstacles, doors and links there wait for its return. Without an area it is everything. */
    unload(area?: Area): void;
    /** False if ground that the map knows of is not loaded around this place. */
    loaded(point: Vec3, side?: number): boolean;
    /** Regions of about `side` metres and the ways between them, for {@link loadOverview}. Make it while the whole world is there. */
    bakeOverview(side?: number, who?: Walker): Uint8Array;
    /** Lets the map know about ground that is not loaded, so that paths over it report `notLoaded`. Without it, only ground that was loaded before is known. */
    loadOverview(baked: Uint8Array | ArrayBuffer): Report;
    /** Exclude the shape and the radius of a body around it. With `saved` false it is left out of `save`, for obstacles that the game recreates after a load. */
    block(shape: Shape, place?: PlaceOn, saved?: boolean): Obstacle;
    /** Make the ground there another kind, such as mud. */
    mark(shape: Shape, kind: number, place?: PlaceOn): Zone;
    /** A door is shut at first. `keys` are bits: whoever has one of them in {@link Who.keys} goes through anyway. */
    door(shape: Shape, place?: PlaceOn, keys?: number): Door;
    /** A connection without ground: a jump, a ladder, a lift. */
    link({ fromOn, toOn, ...settings }: LinkOptions): Link;
    /** Open or shut a door or a link. It counts at once. */
    open(handle: Door | Link, open: boolean): void;
    isOpen(door: Door): boolean;
    /** Obstacles, zones, doors and links with their numbers, for a saved game. The ground itself comes from the level. */
    save(): Uint8Array;
    /** False if the bytes are damaged, and then nothing changes. */
    restore(saved: Uint8Array): boolean;
    /** The ground next to a point, or null. */
    nearest(point: Vec3, reach?: Input<Reach>, who?: Walker): Spot | null;
    /** The best way, now. */
    path(from: Vec3, to: Vec3, who?: Walker, reach?: Input<Reach>): Path;
    /** The same as a queued request: it is processed in `update`, where the setting `searched` of the map limits the work of one step. */
    find(from: Vec3, to: Vec3, who?: Walker, reach?: Input<Reach>): Promise<Path>;
    /** False when something on the way of a path has changed since. */
    fresh(path: Path, who?: Walker): boolean;
    /** Whether there is a way. Much cheaper than the path. */
    reaches(from: Vec3, to: Vec3, who?: Walker, reach?: Input<Reach>): boolean;
    /** Straight line over the ground, up to the first wall. */
    line(from: Spot, to: Vec3, who?: Walker): Hit;
    /** The nearest wall. */
    wall(at: Spot, within: number, who?: Walker): Hit;
    /** Move over the ground as far as walls allow, and along them. */
    slide(from: Spot, to: Vec3, who?: Walker): Spot;
    /** A uniformly distributed random place. Null when there is no ground. */
    random(roll?: () => number, who?: Walker): Spot | null;
    /** A random place that is reachable from here within so many metres, for wandering or patrols. Null without ground at `from`. */
    randomNear(from: Vec3, within: number, roll?: () => number, who?: Walker): Spot | null;
    /** A group of agents that avoid each other. */
    crowd(settings?: Input<CrowdSettings>): Crowd;
    /** Its air or water, for agents that fly or swim. `finish` and `update` build it from what `add` brings, and keep it in step with the map. */
    volume(settings: Input<VolumeSettings>): Volume;
    /** The ground and its edges, doors, links and obstacles as lines, for `renderer.debug`. What waits to be built is red. Call it once a frame. */
    draw(to: DebugTarget, options?: PictureOptions): void;
    get stats(): Stats;
    /** Runtime problems, each reported once. The console shows them too. */
    get problems(): readonly string[];
    /** Disposes its crowds and volumes too. */
    dispose(): void;
}
/** One agent of a crowd. Its places are those of the last `crowd.update`. */
export declare class Agent {
    #private;
    /** Stays the same in a save. See {@link Crowd.agent}. */
    readonly number: number;
    /** Custom data. The library never reads it, and a save does not keep it. */
    userData: unknown;
    /** False when it was removed, or a save without it was restored. */
    get alive(): boolean;
    /** On the ground. */
    get at(): Vector3Tuple;
    /** Actual velocity, for the animation. */
    get velocity(): Vector3Tuple;
    /** Desired velocity, for a body that the game moves. */
    get wanted(): Vector3Tuple;
    get facing(): Vector3Tuple;
    /** The number that the game assigned. */
    get tag(): number;
    /**
     * - `standing`: it has no goal
     * - `going`
     * - `waiting`: for room on a link
     * - `crossing`: on a link, or in the air
     * - `arrived`: when it is pushed away afterwards it walks back by itself, and has still arrived
     * - `stopped`: it cannot get any nearer, and `why` says why
     */
    get doing(): Doing;
    /**
     * - `unreachable`: there is no way to the goal, or no ground there. It goes to the nearest place
     * - `noGround`: under the agent
     * - `notLoaded`: the way goes on over ground that is not loaded. It waits there, and goes on by itself when the ground has come
     */
    get why(): Why;
    /** Metres to the goal. */
    get left(): number;
    /** Seconds without progress, for example in a queue. */
    get held(): number;
    /** The platform that it moves with, or null. `velocity` is as seen from there. */
    get on(): Platform | null;
    /** It is under a low ceiling, or will be in a moment. For the crouch of a body or an animation. */
    get crouched(): boolean;
    /** Replace every option except the position. */
    change(options: AgentOptions): void;
    /** Set a goal. */
    go(goal: Vec3, how?: GoOptions): void;
    follow(whom: Agent, distance?: number): void;
    stop(): void;
    /** Set its position without walking. */
    place(at: Vec3): void;
    /** Report the actual position of an agent with `driven`. */
    moved(at: Vec3, velocity: Vec3): void;
    /** It is at the other end of its link. For agents without `crosses`. */
    finish(): void;
    /** Report that it left its link early, for example after a fall. */
    abort(at: Vec3): void;
    remove(): void;
}
/** Many agents, each with its own goal, that avoid each other and use doors and links. Make it with {@link NavigationMap.crowd}. */
export declare class Crowd {
    #private;
    /** Add an agent. `who.body` selects the body of the map, whose radius is the maximum for the agent. */
    add(options: AgentOptions): Agent;
    /** Send a group: each agent to its own place around the goal, at the pace of the slowest. */
    go(agents: readonly Agent[], goal: Vec3, how?: GoOptions): void;
    /** Once in every step of the game, after `map.update()`. */
    update(seconds: number): void;
    /** The viewpoint, such as the camera. Agents near it get the most accurate avoidance. */
    look(from: Vec3): void;
    /** In the order of `add`. */
    get agents(): readonly Agent[];
    /** By the number that a save kept. */
    agent(number: number): Agent | null;
    /** Bodies, their ways and where they go as lines, for `renderer.debug`. Call it once a frame. `distance` is in metres from the eye. */
    draw(to: DebugTarget, { distance, channel }?: {
        readonly distance?: number;
        readonly channel?: string;
    }): void;
    /** Agents that began to cross a link or to jump in the last update. */
    get crossings(): readonly Crossing[];
    /** Number of agents that wait for a link, on both sides, for example to call a lift. */
    waiting(link: Link): number;
    /** Agents, goals and places, but not the map. */
    save(): Uint8Array;
    /** False if the bytes are damaged, and then nothing changes. The agents that were there before and are in the save stay the same objects. */
    restore(saved: Uint8Array): boolean;
    dispose(): void;
}

// objects.d.ts
import { Quaternion, Vector3 } from './math.js';
import { Face, Swing, type FaceOptions } from './living.js';
import type { LightSettings, Material, SwingPart } from './options.gen.js';
import { type ImageSource } from './images.js';
import { type Pose } from './pose.js';
import type { Box, Input, Quat, Vec3, Vec4, Vector3Tuple, Vector4Tuple } from './types.js';
/** One animation of a model. */
export interface Clip {
    readonly name: string;
    readonly seconds: number;
}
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
/** A loaded model. Every copy made with {@link Renderer.spawn} shares its shape, materials and clips. */
export declare class Model {
    #private;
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
    /** False after {@link unload}. */
    get loaded(): boolean;
    /** A material by name, or the first one. Change its fields at any time. Every copy of the model shows it. A shape or mesh of yours has one, `surface`. */
    material(name?: string): Material;
    /** Give a material another picture. The promise settles when the picture is in place. */
    setTexture(material: string, image: ImageSource, slot?: TextureSlot): Promise<void>;
    /**
     * Bake a thickness map for transmission through thin parts of a scattering material, such as the ears of a face. Set
     * `lobes.scatter` first. `most` is the largest thickness that counts, in metres, and `size` the pixels of the map. Takes
     * about a second, so call it while the scene loads. Its texture coordinates must not overlap.
     */
    bakeThickness(material: string, { most, size }?: {
        most?: number;
        size?: number;
    }): void;
    /**
     * Fit the clear cornea of an eye to the model. Set `lobes.iris` and `lobes.irisCentre` of the material
     * first. Reads the shape where the texture coordinates lie in the iris and sets `lobes.corneaShape`,
     * and `lobes.irisDepth` where the iris would stick out.
     */
    fitCornea(material: string): void;
    /** The bounding box of the model. An animated one is measured in a clip, at a time in seconds: its first clip by default. */
    bounds(clip?: string | number, seconds?: number): Box | null;
    /** Use the clips of another model with the same joints. Scale changes how far they travel. */
    shareClips(library: Model, scale?: number): void;
    /** Prepare the character occlusion that `renderer.bodyShadeDistance` draws. False when the model has no limbs. */
    fitBodyShade(most?: number): boolean;
    /** Every triangle of a model that is not animated, nine numbers each, in its own space. For `map.add` of `raysynapse/navigation` and for `raysynapse/physics`. */
    triangles(): Float32Array;
    /** The joints, clips and limbs of an animated model as bytes, for a ragdoll of `raysynapse/physics` or an animator of `raysynapse/animation`. Those ask for it by themselves. */
    skeleton(): Uint8Array;
    /** Move vertices of a model made with `createMesh` or `createShape`. Three numbers each, from vertex `first`. Omitted attributes return to the values that the model was made with. */
    reshape(positions: Float32Array, { normals, uvs, colours, first }?: {
        normals?: Float32Array;
        uvs?: Float32Array;
        colours?: Float32Array;
        first?: number;
    }): void;
    /** Free the model and remove every copy of it. */
    unload(): void;
}
/** One copy of a model in the scene. */
export declare class SceneObject {
    #private;
    readonly model: Model;
    /** Custom data. The library never reads it. */
    userData: unknown;
    /** False after {@link remove}, or when its model was unloaded. */
    get alive(): boolean;
    /** Where it is, in metres. Assign `[x, y, z]`, or change `position.x`. */
    get position(): Vector3;
    set position(value: Vec3);
    /** Its rotation as a unit quaternion. `rotation.setAxisAngle([0, 1, 0], radians)` turns it around. */
    get rotation(): Quaternion;
    set rotation(value: Quat);
    get scale(): Vector3;
    set scale(value: Vec3 | number);
    /** Move without motion vectors, for example to a new level. Motion blur and temporal history restart. */
    teleport(position?: Vec3): this;
    /** Multiplies the colour, in linear light. */
    get tint(): Vector3Tuple;
    set tint(value: Vec3);
    /** Emitted light, in linear units. */
    get glow(): Vector3Tuple;
    set glow(value: Vec3);
    /** Light layers it is in, one bit for each of 16. A light reaches it when their `layers` share a bit. 1 by default, the first layer. */
    get layers(): number;
    set layers(value: number);
    /** Whether `renderer.pick` and `renderer.raycast` can hit it. Set it to false for the player, to query what is behind it. */
    get pickable(): boolean;
    set pickable(value: boolean);
    /** Which entry of `renderer.effects.outlines` it shows, counted from 1. 0 is none. */
    get outline(): number;
    set outline(value: number);
    /** Cuts the object open where it hides one of `renderer.effects.cutaways` from the camera, such as a roof above a character. Its shadow is unchanged. */
    get cutaway(): boolean;
    set cutaway(value: boolean);
    /** Whether rain wets it and snow settles on it with `renderer.effects.weather`. Objects below a roof are sheltered automatically. Set false for characters indoors and for water. */
    get weathers(): boolean;
    set weathers(value: boolean);
    /** From 0 to 1. */
    get opacity(): number;
    set opacity(value: number);
    /** The four numbers that your surface shader reads, for this copy alone, such as how far it has dissolved. Null, as at the start, takes `parameters` of the material. */
    get parameters(): Vector4Tuple | null;
    set parameters(value: Vec4 | null);
    get visible(): boolean;
    set visible(value: boolean);
    /** Show or hide one part, by the number that a {@link Hit} gives. */
    showPart(part: number, visible: boolean): void;
    /** Play a clip by name or number. */
    play(clip: string | number, { loop, fade }?: PlayOptions): this;
    /** Jump to a time in the clip, in seconds. */
    seek(seconds: number): this;
    /** Name of the clip that plays, or null. */
    get clip(): string | null;
    /** Seconds into the clip. */
    get time(): number;
    /** True when a clip without a loop has reached its end. */
    get finished(): boolean;
    /**
     * Show joints that something else worked out, until the next `play` or `seek`: ten numbers a joint, for its place, its
     * rotation as x, y, z and w, and its scale, each in the space of the joint above it. `weights` has one for each morph target.
     */
    pose(joints: Float32Array, weights?: Float32Array): this;
    /** Where a joint is in the scene, as the last picture shows it. For a sword in a hand or a light on a helmet. `offset` is a place in the space of the joint. */
    joint(name: string, offset?: {
        readonly position?: Vec3;
        readonly rotation?: Quat;
    }): Pose;
    /**
     * Its face: `hero.face.set('happy', 0.7)`, `hero.face.look(camera.position)`. The first access sets it up from the names
     * in the model and enables automatic blinking. A model without shape keys can still turn its eyes and head.
     */
    get face(): Face;
    /** Define the parts of the face that the names in the model do not. Call it once, before {@link face} is used. */
    setFace(options: FaceOptions): Face;
    /**
     * Let hair, ears, a tail or a strap swing behind the body and stay out of it: `hero.swing([{ joint: 'hair.1' }])`. Name the
     * joint where each part starts. Without a list it is what the model file says, as VRM avatars do. An empty list stops it.
     */
    swing(parts?: readonly Input<SwingPart>[]): Swing;
    /** Take it out of the scene. Using it afterwards throws an error with the code `removed`. */
    remove(): void;
}
/** A lamp. A light with `outer` above 0 is a spot light, and `direction` is where it points. */
export type Light = LightSettings & {
    /** Remove the light. */
    remove(): void;
    readonly alive: boolean;
};

// options.d.ts
/** Put every field of an options struct back to the default of the engine, for example `reset(renderer.effects.fog)`. */
export declare function reset(target: object): void;

// particles.d.ts
import { type ImageSource } from './images.js';
import type { SceneObject } from './objects.js';
import { type Child, type DecalSpec, type EmitterSettings, type FieldSettings, type LifetimeKey, type Look, type PlumeSettings, type Shelter, type TrailSettings, type Trigger } from './particles.gen.js';
import type { MeshInput, Renderer } from './renderer.js';
import type { Input, Vec3, Vec4, Vector3Tuple } from './types.js';
export { RaySynapseError, type ErrorCode } from './errors.js';
export type { Input, Quat, Vec2, Vec3, Vec4, Vector2Tuple, Vector3Tuple, Vector4Tuple } from './types.js';
export type { Atlas, Child, DecalSpec, EmitterSettings, Facing, Fade, FieldSettings, LifetimeKey, Look, ParticleSpec, PlumeKey, PlumeSettings, Shelter, TrailSettings, Trigger } from './particles.gen.js';
/** Options shared by everything that draws. */
export interface DrawOptions {
    /** An image with a transparent background. The default is a soft round dot, or a line with soft edges for a trail. */
    readonly picture?: ImageSource;
    /** Factor of the colour for emissive particles. Values above 1 also bloom. @defaultValue 1 */
    readonly brightness?: number;
}
/** Options shared by everything that draws sprites. */
export interface SpriteOptions extends DrawOptions {
    /** Distance from the camera in metres within which sprites fade out, so that a near one does not cover the picture. @defaultValue 0 */
    readonly nearFade?: number;
    /** Maximum number of sprites drawn at a time. Above it the nearest ones are drawn. */
    readonly capacity?: number;
}
/** What {@link Particles.field} takes. */
export interface FieldOptions extends Input<FieldSettings>, SpriteOptions {
    /** Centre of the box. Null follows the camera. @defaultValue null */
    readonly anchor?: Vec3 | null;
    /** Boxes without particles, at most 64. Cover the whole room and not only its roof. */
    readonly shelters?: readonly Input<Shelter>[];
}
/** What {@link Particles.plume} takes. It needs at least one key. */
export interface PlumeOptions extends Input<PlumeSettings>, SpriteOptions {
}
/** Triangles that particles bounce off. */
export interface ColliderOptions {
    /** Restitution: the fraction of the normal speed that is kept, from 0 to 1. @defaultValue 0 */
    readonly restitution?: number;
    /** Friction: the fraction of the tangential speed that each contact removes, from 0 to 1. @defaultValue 0 */
    readonly friction?: number;
}
/** What {@link Particles.effect} takes. */
export interface EffectOptions extends Input<EmitterSettings>, SpriteOptions {
    readonly look?: Input<Look>;
    /** Size and colour over the life of a particle, at most 16 keys. */
    readonly curve?: readonly Input<LifetimeKey>[];
    /** The effect that a particle emits on contact or at the end of its life, then the effect of those particles, at most eight deep. */
    readonly chain?: readonly Input<Child>[];
    /** Number of emitters that can play at a time, at most 1024. @defaultValue 16 */
    readonly emitters?: number;
    /** Capacity of {@link Effect.events} for each sixtieth of a second. Events are recorded only when it is above 0. The default is 0, or 256 with a chain. */
    readonly events?: number;
    /** Maximum number of triangles for {@link Effect.collide}, up to 65536. @defaultValue 0 */
    readonly triangles?: number;
}
/** The shape of an emitter: a point, a line, or the side of a cylinder around one. */
export type Source = Vec3 | {
    readonly from: Vec3;
    readonly to: Vec3;
    readonly radius?: number;
};
/** Options of {@link Effect.play} besides the place. */
export interface EmitterStart {
    /** Equal seeds give equal particles. @defaultValue 1 */
    readonly seed?: number;
    /** Wind in m/s. Affects particles with `drag`. */
    readonly wind?: Vec3;
    /** @defaultValue true */
    readonly enabled?: boolean;
}
/** A contact or the end of a life in the last update. */
export interface ParticleEvent {
    readonly trigger: Trigger;
    /** The emitter of the particle, or null for {@link Effect.burst}. */
    readonly emitter: Emitter | null;
    /** Depth in the chain: 0 for a particle of the emitter, 1 for the effect that it emits, and so on. */
    readonly depth: number;
    readonly position: Vector3Tuple;
    /** Normal of the surface. Zero at the end of a life. */
    readonly normal: Vector3Tuple;
    /** Velocity in m/s before the bounce. */
    readonly velocity: Vector3Tuple;
    /** Index of the triangle of {@link Effect.collide}, or -1. */
    readonly triangle: number;
}
/** What {@link Particles.trail} takes. */
export interface TrailOptions extends Input<TrailSettings>, DrawOptions {
    /** Number of points it keeps. The oldest is removed first. @defaultValue 256 */
    readonly capacity?: number;
}
/** What {@link Particles.decal} takes. */
export interface DecalOptions extends Input<DecalSpec> {
    /** A place on the surface, such as `hit.position` of a raycast. */
    readonly position: Vec3;
    /** Normal of the surface, such as `hit.normal`. */
    readonly normal: Vec3;
    /** Width, height and depth of the box around it, in metres. Surfaces inside the box receive the mark. @defaultValue [0.5, 0.5, 0.25] */
    readonly size?: Vec3;
    /** Up direction of the picture. @defaultValue [0, 1, 0] */
    readonly up?: Vec3;
    /** Rotation of the picture, in radians. @defaultValue 0 */
    readonly roll?: number;
}
interface Owned {
    delete(): void;
}
/** The functions of native/particles.cpp. bindings.test.mjs compares the names. */
export interface NativeField extends Owned {
    options(): number;
    cover(): void;
    draw(seconds: number, x: number, y: number, z: number, nearFade: number): number;
}
/** Start the particles of a renderer. The module downloads once, and every renderer of the page shares it. */
export declare function createParticles(renderer: Renderer, { assetBase }?: {
    readonly assetBase?: string | URL;
}): Promise<Particles>;
/** The particles of one renderer. Make it with {@link createParticles} and call {@link update} once a frame, after the camera moved. */
export declare class Particles {
    #private;
    /** Freeze all of them. */
    paused: boolean;
    /** Seconds that {@link update} has counted. Fields and plumes depend only on this time, so it can be set forwards and backwards. Clear trails first. */
    get time(): number;
    set time(value: number);
    /** All fields, plumes, effects and trails. */
    get all(): readonly Drawn[];
    /** Rain, snow, dust or pollen: particles that fill a box around the camera or a place, and keep their world positions when the box moves. */
    field({ picture, brightness, nearFade, capacity, anchor, shelters, ...settings }: FieldOptions): Promise<Field>;
    /** Flames, embers, smoke or steam that rise from a disc. */
    plume({ picture, brightness, nearFade, capacity, ...settings }: PlumeOptions): Promise<Plume>;
    /** Simulated particles that bounce and emit other effects: sparks, debris, splashes. One effect can play in many places. */
    effect({ picture, brightness, capacity, ...settings }: EffectOptions): Promise<Effect>;
    /** A ribbon behind a moving object. */
    trail({ picture, brightness, capacity, ...settings }?: TrailOptions): Promise<Trail>;
    /**
     * The part of a surface that a mark covers, such as a bullet hole or a poster, as a mesh in the scene:
     * `renderer.spawn(renderer.createMesh({ ...particles.decal(wall, { position, normal }), material: { blend: true } }))`.
     * `on` is a copy that does not move, or triangles in the scene with nine numbers each. Null when the box touches nothing.
     */
    decal(on: SceneObject | Float32Array, { position, normal, size, up, roll, ...spec }: DecalOptions): MeshInput | null;
    /** Advance all of them and draw them for the camera of the renderer. Call it once a frame, after the camera moved. */
    update(seconds: number): void;
    /** Remove all of them. */
    clear(): void;
}
/** Common base of fields, plumes, effects and trails. */
export declare abstract class Drawn {
    #private;
    /** False after {@link remove}, or when the renderer is gone. */
    get alive(): boolean;
    /** Hidden ones have no draw cost. An effect continues its simulation. */
    get visible(): boolean;
    set visible(value: boolean);
    /** Factor of the colour. */
    get brightness(): number;
    set brightness(value: number);
    /** Sprites, or segments of a trail, that the last update drew. */
    get drawn(): number;
    /** Sprites above the capacity in the last update. Raise `capacity` when it is above 0. */
    get dropped(): number;
    /** Take it out of the scene. */
    remove(): void;
}
/** Rain, snow or dust. Make it with {@link Particles.field}. */
export declare class Field extends Drawn {
    #private;
    /** Change the settings at any time. Increase or decrease `density` gradually: the remaining particles keep their places. */
    readonly settings: FieldSettings;
    /** Centre of the box. Null follows the camera. */
    anchor: Vec3 | null;
    nearFade: number;
    /** Boxes without particles, at most 64. Replaces the previous list. */
    shelter(boxes: readonly Input<Shelter>[]): void;
}
/** Flames, embers, smoke or steam. Make it with {@link Particles.plume}. */
export declare class Plume extends Drawn {
    #private;
    /** Change the settings at any time. Moving `origin` moves all of its particles. */
    readonly settings: PlumeSettings;
    nearFade: number;
    /** Position and strength from 0 to 1 of the light in the last update, for a lamp that flickers with the flame. */
    get glow(): {
        readonly position: Vector3Tuple;
        readonly intensity: number;
    };
}
/** Sparks, debris or splashes. Make it with {@link Particles.effect}, then start it with {@link play} or {@link burst}. */
export declare class Effect extends Drawn {
    #private;
    nearFade: number;
    /** Emit from a point, a line or a cylinder, or from up to 16 of them in turn. */
    play(at: Source | readonly Source[], { seed, wind, enabled }?: EmitterStart): Emitter;
    /** Emit particles at once at a place. Returns the number that had room. Without an emitter their chain does not play. */
    burst(at: Vec3, count: number, { seed, wind }?: Omit<EmitterStart, 'enabled'>): number;
    /** Triangles in the scene that its particles bounce off, nine numbers each. Replaces the previous ones. Set `triangles` of the effect first. */
    collide(triangles: Float32Array, { restitution, friction }?: ColliderOptions): void;
    /** Contacts and ends of life in the last update, in order. Set `events` of the effect first. */
    get events(): readonly ParticleEvent[];
    /** Live particles, playing emitters, particles dropped for lack of room since the start, and memory in bytes. */
    get stats(): {
        readonly live: number;
        readonly emitters: number;
        readonly dropped: number;
        readonly bytes: number;
    };
}
/** One place where an effect plays. Make it with {@link Effect.play}. */
export declare class Emitter {
    #private;
    /** False when it was stopped and its last particle has ended. */
    get alive(): boolean;
    /** Move the emitter. Live particles are not moved. */
    move(at: Source | readonly Source[]): void;
    /** Wind in m/s. Affects particles with `drag`. */
    get wind(): Vector3Tuple;
    set wind(value: Vec3);
    /** Whether it emits new particles. */
    get enabled(): boolean;
    set enabled(value: boolean);
    /** Freezes its particles. */
    get paused(): boolean;
    set paused(value: boolean);
    /** Emit particles at once. Returns the number that had room. */
    burst(count: number): number;
    /** Restart with the initial settings and without its particles. */
    restart(): void;
    /** Stop emitting. Live particles finish their lives, or are removed at once with `now`. */
    stop({ now }?: {
        readonly now?: boolean;
    }): void;
}
/** A ribbon behind a moving object. Make it with {@link Particles.trail}. */
export declare class Trail extends Drawn {
    #private;
    /** Change them at any time. */
    readonly settings: TrailSettings;
    /** Add the next point, once a frame. `width` is in metres. With `cut` it is not connected to the previous point, for a teleport. */
    push(position: Vec3, { width, color, cut }?: {
        readonly width?: number;
        readonly color?: Vec4;
        readonly cut?: boolean;
    }): void;
    /** Remove every point. */
    clear(): void;
    /** Current number of points. */
    get length(): number;
}

// physics.d.ts
import { type BodySettings, type BreakSettings, type CharacterSettings, type Filter, type Hinge, type JointSettings, type Layer, type Limb, type Material, type Motion, type Picture, type Pin, type RagdollPart, type RagdollSettings, type RagdollState, type Rope, type Settings, type Slider, type Spring, type Stats, type VehicleSettings, type WaterSettings, type Wheel } from './physics.gen.js';
import { type Pose } from './pose.js';
import { type DebugTarget } from './sheet.js';
import type { Input, Quat, Vec3, Vector3Tuple, Vector4Tuple } from './types.js';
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
export type ShapeInput = Shape | (ShapeOptions & ({
    readonly box: Vec3;
} | {
    readonly ball: number;
} | {
    readonly capsule: {
        readonly height: number;
        readonly radius: number;
    };
} | {
    readonly height: number;
    readonly radius: number;
} | {
    readonly hull: Points;
} | {
    readonly mesh: Points;
    readonly indices?: Uint32Array | Uint16Array | readonly number[] | null;
    /** One name for each triangle, or a few names and in `of` which of them each triangle has. */
    readonly materials?: readonly string[];
    readonly of?: ArrayLike<number>;
} | {
    readonly heights: Points;
    readonly columns: number;
    readonly rows: number;
    readonly spacing: number;
    /** One name for each square between the heights, or a few names and in `of` which of them each square has. */
    readonly materials?: readonly string[];
    readonly of?: ArrayLike<number>;
} | {
    readonly parts: readonly ShapeInput[];
} | {
    readonly shape: Shape;
}));
/** Initial state of a body. */
export interface BodyOptions extends Input<BodySettings>, Place {
}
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
export interface Visit {
    readonly trigger: Body;
    readonly body: Body;
    readonly entered: boolean;
}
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
export interface Joints {
    weld: Record<never, never>;
    pin: Pin;
    hinge: Hinge;
    slider: Slider;
    rope: Rope;
    limb: Limb;
}
/** The surface below a character. */
export interface Ground {
    readonly body: Body;
    readonly at: Vector3Tuple;
    readonly normal: Vector3Tuple;
    readonly material: string; /** Too steep to stand on. */
    readonly steep: boolean;
}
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
export interface Bond {
    readonly a: number;
    readonly b: number; /** In the thing. */
    readonly at: Vector3Tuple; /** A factor. */
    readonly strength: number;
}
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
export interface Splash {
    readonly body: Body;
    readonly tag: number;
    readonly at: Vector3Tuple; /** Metres a second towards the surface. */
    readonly speed: number; /** Or it came out. */
    readonly entered: boolean;
}
/** Options of {@link World.draw}. */
export interface PictureOptions extends Input<Picture> {
    /** A body to draw in white, with its type and state as text. */
    readonly chosen?: Body | null;
    /** The group in `renderer.debug`. @defaultValue 'physics' */
    readonly channel?: string;
}
/** The properties of a scene object that this module reads and writes. A copy from `renderer.spawn` is one. */
export interface Drawn {
    readonly model: {
        triangles(): Float32Array;
    };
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
    readonly model: {
        readonly name: string;
        readonly clips: readonly {
            readonly name: string;
        }[];
        skeleton(): Uint8Array;
    };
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
/**
 * Make an empty world. Add bodies to it and call `update(seconds)` once a frame. It also works in a worker.
 *
 * Wrong settings throw where they are given and say what to change. Nothing throws while the game plays: a call on a body
 * that is gone returns false and does nothing.
 */
export declare function createWorld(options?: WorldOptions): Promise<World>;
/** A shape that is ready to use. Many bodies can share it. Make it with {@link World.shape}. */
export declare class Shape {
    #private;
    /** Meshes and heights are surfaces without a volume. They are static or moved by the game, and never fall. */
    get solid(): boolean;
    /** Volume in cubic metres. 0 for a surface. */
    get volume(): number;
    /** Number of triangles of a mesh or of heights, or 0. */
    get triangles(): number;
    /** Bounding box, relative to the origin of the body. */
    get minimum(): Vector3Tuple;
    get maximum(): Vector3Tuple;
    /** Balls, capsules and cylinders accept only scales that keep their round sides. */
    scaled(scale: Vec3 | number): Shape;
    moved(by: Place): Shape;
    /** Returns the shape with this centre of mass, for example low in a ship or in the head of a hammer. */
    balanced(centre: Vec3): Shape;
    /** Free it now. Bodies that use it keep it. Otherwise it is freed after garbage collection. */
    dispose(): void;
}
/** A dynamic, static or driven body in the world. Make it with {@link World.add}. */
export declare class Body {
    #private;
    /** Stays the same in a save. See {@link World.body}. */
    readonly key: number;
    /** Custom data. The library never reads it, and a save does not keep it. */
    userData: unknown;
    /** False after it was removed. Then its calls return false and do nothing. A load can bring it back. */
    get alive(): boolean;
    /** Interpolated position for drawing, between the last two steps. */
    get position(): Vector3Tuple;
    get rotation(): Vector4Tuple;
    /** Position in the last step. */
    get exact(): Pose;
    /** Velocity in metres a second. */
    get velocity(): Vector3Tuple;
    set velocity(value: Vec3);
    /** Angular velocity in radians a second around each axis. */
    get spin(): Vector3Tuple;
    set spin(value: Vec3);
    /** Velocity at a point of the body, given in world space. */
    velocityAt(point: Vec3): Vector3Tuple;
    /** Centre of mass in world space. */
    get centre(): Vector3Tuple;
    /** Mass in kilograms. 0 for a body that does not fall. */
    get mass(): number;
    /** The tag of the body. */
    get tag(): number;
    /** False while it sleeps. */
    get awake(): boolean;
    get motion(): Motion;
    set motion(value: Motion);
    /** Null when it is gone. */
    get shape(): Shape | null;
    set shape(value: ShapeInput);
    /** Move it there without a sweep: nothing on the way is hit. Omitted values stay. */
    place(place: Place): boolean;
    /** Move a driven body there within the next step. It pushes bodies in the way and carries those that stand on it. */
    drive(place: Place): boolean;
    /** Impulse in newton seconds, applied at the centre of mass or at a point in the world. For kicks and explosions. */
    push(impulse: Vec3, at?: Vec3): boolean;
    /** Force in newtons during the next step. Call it before each step, for example for wind or a rocket. */
    force(newtons: Vec3, at?: Vec3): boolean;
    /** Torque in newton metres, during the next step. */
    torque(newtonMetres: Vec3): boolean;
    /** Gravity factor of this body. 0 floats. */
    gravity(factor: number): boolean;
    layer(name: string): boolean;
    material(name: string): boolean;
    /** The speed of its surface, for conveyor belts. */
    belt(velocity: Vec3): boolean;
    wake(): boolean;
    sleep(): boolean;
    /** Disable or enable collision with another body, such as a grenade and its thrower. Each `true` needs a `false`. A joint does it by itself. */
    ignore(other: Body, on?: boolean): boolean;
    /** Bodies inside this trigger. */
    inside(): Body[];
    /** Bodies in contact with it. */
    touching(): Body[];
    /** Remove it from the world, with its joints. Bodies that rested on it wake up. */
    remove(): boolean;
}
/** Connects two bodies, or one body to the world. Make it with {@link World.join}. */
export declare class Joint {
    #private;
    /** Stays the same in a save. See {@link World.joint}. */
    readonly key: number;
    /** Custom data. The library never reads it, and a save does not keep it. */
    userData: unknown;
    /** False after it broke or was removed. */
    get alive(): boolean;
    /** The tag of the joint. */
    get tag(): number;
    /** Current value from the initial pose: radians for a hinge, metres for a slider. */
    get value(): number;
    /** Drive a hinge or a slider at this speed, with at most this torque or force. 0 of it turns the motor off. */
    motor(speed: number, most: number): boolean;
    /** Drive to a value and hold it, as a spring does. For a limb it is a rotation of `b` relative to `a`. With `most` 0 the motor is off. */
    aim(value: number | Quat, most: number, spring?: Input<Spring>): boolean;
    remove(): boolean;
}
/** The complete simulation state of a world at one moment. Make it with {@link World.save}. */
export declare class Save {
    #private;
    /** For a file. The same bytes as a C++ game writes. Shapes are not in them. */
    bytes(): Uint8Array;
}
/**
 * A rigid body simulation. Metres, kilograms, seconds and radians, with y up. It advances in fixed steps at any frame
 * rate, and positions for drawing are interpolated between steps. Make it with {@link createWorld}.
 */
export declare class World {
    #private;
    /** Length of one step in seconds. */
    readonly tick: number;
    /** Create a shape, to share between bodies or to inspect. Hulls and meshes take some time to build. */
    shape(shape: ShapeInput): Shape;
    add(shape: ShapeInput, options?: BodyOptions): Body;
    /** Add many bodies at once, for example for a part of a level. Faster than one by one, and queries stay fast. When one is invalid or there is no room, none is added. */
    addAll(bodies: readonly (BodyOptions & {
        readonly shape: ShapeInput;
    })[]): Body[];
    /** Returns the number of bodies removed. */
    removeAll(bodies: readonly Body[]): number;
    /** All bodies. After a load, identify them by their tags. */
    get bodies(): Body[];
    /** Look a body up by its key from a save. */
    body(key: number): Body;
    joint(key: number): Joint;
    /** Wake all bodies in this box. */
    wake(minimum: Vec3, maximum: Vec3): void;
    /**
     * Radial impulse on every body within `radius`. At the centre it is `impulse` newton seconds for each square metre
     * that faces it, so small bodies are not thrown faster than large ones. Returns the number of bodies moved.
     */
    blast(at: Vec3, radius: number, impulse: number, question?: Question): number;
    get gravity(): Vector3Tuple;
    set gravity(value: Vec3);
    /**
     * Add `by` to all positions in the world, without contacts or a change of velocity. Positions lose precision with the
     * distance from 0, so a very large world shifts from time to time to keep the player near it. Whole metres stay
     * exact. The camera, lights and other positions of the game have to move by the same amount.
     */
    shift(by: Vec3): void;
    /** Current position of the initial origin: the sum of all shifts. */
    get origin(): Vector3Tuple;
    /**
     * Call once a frame. Runs the fixed steps that are due, carries the remainder over and returns the number of steps.
     * `each` is called before every step with its length, for work that has to run in all of them, such as forces or a
     * character.
     */
    update(seconds: number, each?: (tick: number) => void): number;
    /** Run one step, for a game with its own clock. */
    step(): void;
    /** Number of steps since the world was created. */
    get steps(): number;
    /** Call it between two updates. After a load, the simulation continues exactly as after the save, given the same calls. */
    save(): Save;
    /**
     * Restore a save. Bodies and joints created since are removed, and removed ones return. Characters, vehicles and
     * ragdolls belong to the game: removed ones are not restored, and new characters have to be removed first. Bytes from
     * a file contain no shapes, so `shape` supplies the shape for the tag of a body that this world lacks. Returns false
     * for a damaged save or a missing shape. The world is then unchanged and {@link problems} has the reason.
     */
    load(save: Save | Uint8Array, shape?: (tag: number) => ShapeInput | null | undefined): boolean;
    /** Bodies that moved, for updating their models. See {@link Props}. */
    get moved(): readonly Moved[];
    /** Contacts, for sound and damage. */
    get contacts(): readonly Contact[];
    /** Bodies that entered or left a trigger. */
    get visits(): readonly Visit[];
    /** Joints that broke. */
    get broken(): readonly Joint[];
    /** The first hit from `from`, or null. The length of the direction is the length of the ray. */
    ray(from: Vec3, way: Vec3, question?: Question): Hit | null;
    /** All hits, the nearest first. */
    through(from: Vec3, way: Vec3, question?: Question): Hit[];
    /** The first hit of a moving shape, for thick projectiles and for clearance tests. */
    sweep(shape: ShapeInput, from: Place, way: Vec3, question?: Question): Hit | null;
    /** Bodies that overlap this shape. */
    overlap(shape: ShapeInput, place?: Place, question?: Question): Body[];
    /**
     * Connect two bodies. Without `b`, `a` is connected to the world. Positions and directions are in world space at the
     * time of the call. Null when a body was removed.
     */
    join<Kind extends keyof Joints>(a: Body, b: Body | null, kind: Kind, joint?: Input<Joints[Kind]>, settings?: Input<JointSettings>): Joint | null;
    /** Character controller with stairs, slopes, moving platforms and crouching. */
    character({ position, ...settings }?: CharacterOptions): Character;
    /**
     * Add wheels, an engine, gears and brakes to a moving body. +z of the body is the front, +y is up and +x is left, as
     * in a glTF file. The game keeps ownership of the body.
     */
    vehicle(body: Body, options: Input<VehicleSettings>): Vehicle;
    /**
     * The pieces of a breakable thing and their bonds: between pieces at most `gap` metres apart, or those in `bonds`.
     * Create it once for all copies of the thing.
     */
    cracks(pieces: readonly Piece[], { gap, bonds }?: {
        readonly gap?: number;
        readonly bonds?: readonly {
            readonly a: number;
            readonly b: number;
            readonly at?: Vec3;
            readonly strength?: number;
        }[];
    }): Cracks;
    /** Breakable things such as walls, windows and crates. Above the maximum number of loose pieces, the oldest are removed. */
    breakables(most?: number): Breakables;
    /** A body of water with buoyancy, drag and a current. It is not drawn, so render a surface for it. */
    water({ waves, ...settings }?: WaterOptions): Water;
    /** The default limbs of a ragdoll for this model, from its joints and clips. Edit them and pass them to {@link ragdoll}. Takes a few milliseconds. */
    ragdollParts(model: Animated['model']): RagdollPart[];
    /** An animated character that can flinch, fall as a ragdoll and get up again. It takes an animated copy from `renderer.spawn`. */
    ragdoll(object: Animated, { owner, parts, ...settings }?: RagdollOptions): Ragdoll;
    /** Record contacts and queries for {@link draw}. Off by default. */
    watch(contacts: boolean, questions?: boolean): void;
    /** Draw shapes, contacts, joints and queries with `renderer.debug`. Call it once a frame, after `update`. Contacts and queries need {@link watch}. */
    draw(to: DebugTarget, options?: PictureOptions): void;
    get stats(): Stats;
    /** Runtime problems, each reported once. The console shows them too. */
    get problems(): readonly string[];
    /** Dispose the world with its characters, vehicles and other parts. */
    dispose(): void;
}
/** A part of the world with its own object in the module. It ends with the world or earlier. */
declare abstract class Child {
    #private;
    /** Take it out of the world. */
    dispose(): void;
}
/**
 * A character controller. Movement input persists until it is changed and is applied in each step of the world. Make it
 * with {@link World.character}.
 */
export declare class Character extends Child {
    #private;
    /** Velocity in metres a second along the ground. The vertical part applies while it flies. */
    move(velocity: Vec3): void;
    /** Jump to this height in metres. Applied once, as soon as a jump is possible. */
    jump(height?: number): void;
    /** End the ascent early. Call it when the button is released, so that a short press gives a lower jump. */
    cut(): void;
    /** It stands up again as soon as there is room. */
    crouch(on: boolean): void;
    /** Turn gravity off, for ladders, water and free flight. */
    fly(on: boolean): void;
    /** Impulse in newton seconds. An upward impulse lifts it off the ground. */
    push(impulse: Vec3): void;
    /** Move its feet there without a sweep. */
    place(feet: Vec3): void;
    /** Change speeds, strength and times. The size is fixed. Omitted values stay. */
    change(options: Input<CharacterSettings>): void;
    /** Position of the feet for drawing, smoothed between steps and over stairs. */
    get position(): Vector3Tuple;
    /** Position of the feet in the last step. */
    get exact(): Vector3Tuple;
    /** Actual velocity, including that of a moving platform. */
    get velocity(): Vector3Tuple;
    /** Actual velocity relative to the platform, for the animation. */
    get walking(): Vector3Tuple;
    get grounded(): boolean;
    /** Seconds since it left the ground. */
    get airborne(): number;
    /** True when a jump started in the last update. */
    get jumped(): boolean;
    /** Speed of the impact when it landed in the last update, or 0. */
    get landed(): number;
    /** Rotation by the platform in the last update, in radians. Add it to the heading. */
    get turned(): number;
    get crouched(): boolean;
    get height(): number;
    /** The body that rays and triggers find. Pass it to {@link Question.ignore}. */
    get body(): Body;
    /** The surface below it, or null in the air. */
    get ground(): Ground | null;
    /** Draw its shape, ground and motion with `renderer.debug`. */
    draw(to: DebugTarget, options?: PictureOptions): void;
}
/** A wheel and its mirror image on the other side, for the `wheels` of {@link World.vehicle}. */
export declare const axle: (left: Input<Wheel>) => [Input<Wheel>, Input<Wheel>];
/** A car, truck, motorcycle, tank or trailer. Make it with {@link World.vehicle}. */
export declare class Vehicle extends Child {
    #private;
    readonly body: Body;
    /**
     * Driver input. It persists until the next call. `throttle` and `steer` go from -1 to 1, and 1 steers to the right.
     * Negative throttle brakes first and then reverses. The others go from 0 to 1.
     */
    drive(throttle: number, steer: number, brake?: number, handbrake?: number): void;
    /** Select a gear: 1 is the first, 0 neutral and -1 reverse. The gearbox stays manual until `null`. */
    shift(gear: number | null): void;
    /** Turn it upright at its current place. */
    right(): void;
    /** Change settings at any time, with the same number of wheels. Omitted values stay. */
    change(options: Input<VehicleSettings>): void;
    /** Forward speed in metres a second. */
    get speed(): number;
    /** Engine speed in revolutions per minute, for its sound. */
    get turns(): number;
    get gear(): number;
    /** The throttle after driver assistance. */
    get throttle(): number;
    /** True when at least one wheel touches the ground. */
    get grounded(): boolean;
    /** True when it lies on its side or roof and hardly moves. */
    get toppled(): boolean;
    /** State of each wheel, in the order of the settings. The pose is in world space for drawing, with x as the axis of the wheel. */
    get wheels(): WheelState[];
    /** Its wheels with their springs, grip and load, for `renderer.debug`. */
    draw(to: DebugTarget, options?: PictureOptions): void;
}
/** The pieces of a thing and their bonds. Make it with {@link World.cracks}, once for all copies of the thing. */
export declare class Cracks {
    #private;
    /** Number of pieces. */
    readonly pieces: number;
    get bonds(): Bond[];
    /** The shape of all pieces together. */
    get whole(): Shape;
}
/** A breakable thing. Make it with {@link Breakables.add}. */
export declare class Thing {
    #private;
    /** Custom data. The library never reads it, and a save does not keep it. */
    userData: unknown;
    /** False when it was removed or all its pieces are gone. */
    get alive(): boolean;
    get whole(): boolean;
    /** The body of a piece. Connected pieces share one body. Null when the piece is gone. */
    body(piece?: number): Body | null;
    /** Interpolated pose of a piece for drawing. */
    place(piece: number): Pose;
    /** Scale of a piece: 1, and down to 0 while it disappears. */
    size(piece: number): number;
    /** Remove the thing with all its pieces. */
    remove(): boolean;
}
/** The breakable things of a world. Make it with {@link World.breakables}. */
export declare class Breakables extends Child {
    #private;
    /** `motion: 'still'` for a wall, `'moving'` for a vase. The mass is the total of all pieces. */
    add(cracks: Cracks, how?: Input<BreakSettings>, options?: BodyOptions): Thing;
    /** Call once a frame, after `world.update`. Applies the damage of the hits. */
    update(seconds: number): void;
    /** Use it instead of `body.push` for a projectile. It also pushes bodies that cannot break. */
    hit(body: Body, impulse: Vec3, at: Vec3): boolean;
    /** Use it instead of `world.blast` for an explosion. */
    blast(at: Vec3, radius: number, impulse: number, question?: Question): number;
    /** Breaks since the last update, for sound and dust. */
    get broke(): readonly Broke[];
    /** The thing of a body and the pieces that move with it. Null for other bodies. */
    part(body: Body): {
        readonly thing: Thing;
        readonly pieces: readonly number[];
    } | null;
    /** Number of loose bodies. */
    get loose(): number;
    /** State of the breaks, in addition to {@link World.save}. Load both together. */
    save(): Uint8Array;
    /** Use it instead of `world.load`. In a new session create the same cracks in the same order. {@link know} registers those that no thing uses yet. */
    load(world: Save | Uint8Array, own: Uint8Array, shape?: (tag: number) => ShapeInput | null | undefined): boolean;
    know(cracks: Cracks): void;
    /** Draw the bonds of each thing and their load with `renderer.debug`. */
    draw(to: DebugTarget, options?: PictureOptions): void;
}
/** A body of water with buoyancy, drag and a current. Make it with {@link World.water}. */
export declare class Water extends Child {
    /** Set the height of the surface, for tides, locks or flooding. */
    level(height: number): void;
    flow(velocity: Vec3): void;
    /** Height of the surface above or below this place, with the waves. */
    surface(at: Vec3): number;
    /** Depth of `at` below the surface in metres. 0 or less in the air and beside the water. */
    depth(at: Vec3): number;
    /** Interpolated time of the waves, for drawing. */
    get seconds(): number;
    /** Bodies that crossed the surface since the last update. */
    get splashes(): Splash[];
    /** Bodies in the water, including sleeping ones. */
    inside(): Body[];
    /** Draw the surface and the forces on each body with `renderer.debug`. */
    draw(to: DebugTarget, options?: PictureOptions): void;
}
/**
 * An animated character that can fall as a ragdoll and get up again. Call `place`, `update` and `show` once a frame,
 * after `world.update`. Play its clips here and not on the copy in the scene. Make it with {@link World.ragdoll}.
 */
export declare class Ragdoll extends Child {
    #private;
    /** Play a clip of the model by name or number. */
    play(clip: string | number, { loop, fade }?: {
        readonly loop?: boolean;
        readonly fade?: number;
    }): this;
    /** Jump to a time in the clip, in seconds. */
    seek(seconds: number): boolean;
    /** Use joints from another source, such as an `Animator`, instead of a clip. Call it before {@link update}. */
    pose(joints: Float32Array, weights?: Float32Array): void;
    /** Position of the character. Used while it plays its clips. */
    place(place: Place): void;
    /**
     * Switch to the ragdoll, which keeps its current velocity. `muscles` from 0 to 1 is the strength of the joints that
     * follow the clips: 0 is unconscious, 0.3 falls with raised arms and 1 is stiff. It fades to 0 within `seconds`.
     */
    limp(muscles?: number, seconds?: number): void;
    /** A hit on one limb. A ragdoll receives the impulse. Otherwise the character flinches and recovers within `seconds`. False when the body is none of its limbs. */
    hit(body: Body, impulse: Vec3, at: Vec3, seconds?: number): boolean;
    /** An impulse on the whole body, such as from a car or a blast. */
    push(impulse: Vec3): void;
    /** Blend from the ragdoll back to the clips within `seconds`. The clip for getting up should already play. Returns the pose of the character, so place the character of the game there. */
    rise(seconds?: number): Pose;
    update(seconds: number): void;
    /** Write the pose to the copy in the scene and its joints. */
    show(): void;
    /** `playing` follows the clips, `limp` follows the simulation, `rising` blends back to the clips. */
    get state(): RagdollState;
    get muscles(): number;
    /** True when it has not moved for at least half a second. */
    get rested(): boolean;
    /** Orientation, to choose the clip for getting up: 1 on its back, -1 on its front, near 0 on its side. */
    get faceUp(): number;
    get position(): Vector3Tuple;
    get rotation(): Vector4Tuple;
    /** Name of the clip that plays, or null. */
    get clip(): string | null;
    /** Seconds into the clip. */
    get time(): number;
    /** True when a clip without a loop has reached its end. */
    get finished(): boolean;
    /** The bodies of its limbs, in the order of {@link World.ragdollParts}. */
    get bodies(): Body[];
    /** The index of the limb with this body, for example from a ray hit, or -1. */
    part(body: Body): number;
    /** State that is not in the save of the world, which has its bodies and joints. */
    save(): Uint8Array;
    /** Call it after `world.load`, for a ragdoll of the same model. False for a damaged save, or when the world does not contain its bodies. */
    load(saved: Uint8Array): boolean;
}
/**
 * Objects of the scene that follow bodies. Make one for a world and call `show()` once a frame after `world.update`.
 *
 * ```ts
 * const props = new Props(world);
 * props.add(renderer.spawn(crate, { position: [0, 4, 0] }), { mass: 20 });
 * renderer.start((seconds) => { world.update(seconds); props.show(); });
 * ```
 */
export declare class Props {
    #private;
    constructor(world: World);
    /**
     * Add a body at the pose of the object, with the shape of its model: a convex hull when it moves and all triangles
     * when it is static. The shape is shared between the copies of a model. A custom shape is in the space of the model
     * and is scaled with the object.
     */
    add(object: Drawn, options?: Omit<BodyOptions, keyof Place>): Body;
    add(object: Drawn, shape: ShapeInput, options?: Omit<BodyOptions, keyof Place>): Body;
    /** Attach an object to a body with the current offset between them. A body can have several. */
    follow(object: Drawn, body: Body): void;
    /** Remove the body and the objects that follow it. */
    remove(body: Body): boolean;
    /** The objects of a body, for example to colour or hide them. */
    objects(body: Body): Drawn[];
    /** Once a frame, after `world.update`. It costs time only for bodies that moved. */
    show(): void;
}
/** The pieces of a breakable thing, from objects at their places in the thing. `origin` is the origin of the thing. */
export declare const piecesOf: (objects: readonly Drawn[], origin?: Place) => Piece[];
/** Draws broken things. Call `show()` once a frame, after `breakables.update`. */
export declare class Shards {
    #private;
    constructor(things: Breakables);
    /**
     * Add one object for each piece, in the order of the cracks. With `whole`, that object is shown until the thing
     * breaks, and the pieces are hidden.
     */
    add(thing: Thing, pieces: readonly Drawn[], whole?: Drawn | null): void;
    /** Remove the thing and its objects. */
    remove(thing: Thing): boolean;
    show(): void;
}
/** The properties of a level that {@link LevelBodies} reads. The result of `renderer.loadLevel` is one. */
export interface LevelLike {
    readonly nodes: readonly {
        readonly name: string;
        readonly position: Vec3;
        readonly rotation: Quat;
        readonly scale: Vec3;
        readonly parent: number | null;
        readonly properties: Readonly<Record<string, unknown>>;
        readonly object: Drawn | null;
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
/**
 * The bodies of a level, by the custom properties of Blender: `collider` (`mesh`, `hull`, `box`, `cylinder` or `none`), `mass`, `driven`,
 * `trigger`, `material`, `layer`, and for what breaks `breaks`, `shatters`, `carries`, `life`, `rubble` and `held`.
 *
 * ```ts
 * const solid = new LevelBodies(world, await renderer.loadLevel('yard.glb'));
 * solid.follow(props);
 * ```
 */
export declare class LevelBodies {
    #private;
    constructor(world: World, level: LevelLike, { collider, layer, firstTag, things }?: LevelRules);
    /** The body of a node, by its number or name. Null when it has none, or when it breaks. */
    body(node: number | string): Body | null;
    /** The breakable thing of a node. */
    thing(node: number | string): Thing | null;
    /** Attach the moving objects of the level to their bodies, and the pieces of the breakable things. */
    follow(props: Props, shards?: Shards): void;
    /** Remove the bodies from the world. The objects stay. */
    remove(): void;
}

// pose.d.ts
import type { Vector3Tuple, Vector4Tuple } from './types.js';
/** Where something is and how it is turned. */
export interface Pose {
    readonly position: Vector3Tuple;
    readonly rotation: Vector4Tuple;
}

// profiler.d.ts
/** What {@link Profiler.start} takes. */
export interface ProfilerSettings {
    /** Milliseconds a frame should take. @defaultValue 1000 / 60 */
    readonly target?: number;
    /** A frame this many times the median and the target is a hitch. @defaultValue 2 */
    readonly hitch?: number;
    /** Stop recording soon after a hitch, so {@link Profiler.trace} still has it. @defaultValue false */
    readonly holdOnHitch?: boolean;
    /** Frames kept. @defaultValue 1200 */
    readonly frames?: number;
    /** Zones kept, 32 bytes each. A quarter as many passes of the graphics card. @defaultValue 65536 */
    readonly spans?: number;
}
/** One line of a table: a zone below the zone that holds it. Averages of a frame, in milliseconds. */
export interface ProfileRow {
    readonly name: string;
    /** How many zones hold it. */
    readonly depth: number;
    readonly ms: number;
    /** Without the zones inside it. */
    readonly ownMs: number;
    /** In a single frame. */
    readonly worstMs: number;
    readonly calls: number;
    /** True for time spent waiting. */
    readonly wait?: true;
}
/** A frame that took much longer than those before. */
export interface ProfileHitch {
    readonly frame: number;
    readonly ms: number;
    readonly usualMs: number;
    /** One sentence that names what took longer. */
    readonly why: string;
}
/** What {@link Profiler.report} answers. Times are milliseconds. */
export interface ProfileReport {
    readonly frames: number;
    readonly averageMs: number;
    readonly medianMs: number;
    /** 95 and 99 of 100 frames took less. */
    readonly p95Ms: number;
    readonly p99Ms: number;
    readonly worstMs: number;
    /** Of the page, without waits. */
    readonly cpuMs: number;
    /** Of the graphics card, or null where the browser does not measure it. */
    readonly gpuMs: number | null;
    /** Share of the frames that took more than 1.5 times the target. */
    readonly late: number;
    /** What holds the frame rate back. */
    readonly limit: 'processor' | 'graphics card' | 'processor and graphics card' | 'display' | 'unknown';
    /** Zones that did not fit. */
    readonly lost: number;
    /** What the page did, with your own zones. */
    readonly game: readonly ProfileRow[];
    /** What the graphics card did, one row a pass. */
    readonly graphics: readonly ProfileRow[];
    /** Averages of {@link Profiler.count} and of what the renderer counts, such as `Draws` and `Triangles`. */
    readonly counters: Readonly<Record<string, number>>;
    readonly hitches: readonly ProfileHitch[];
}
/**
 * Records where the time of each frame goes, on the page and on the graphics card. Nothing is measured until {@link start}.
 *
 * ```ts
 * renderer.profiler.start();
 * renderer.start((seconds) => renderer.profiler.measure('Enemies', () => updateEnemies(seconds)));
 * // Some seconds later:
 * console.table(renderer.profiler.report().graphics);
 * ```
 */
export declare class Profiler {
    #private;
    /** Record from now on, from nothing. */
    start({ target, hitch, holdOnHitch, frames, spans }?: ProfilerSettings): void;
    /** Stop recording. What was recorded stays readable. */
    stop(): void;
    /** False again after {@link stop}, and with `holdOnHitch` soon after a hitch. */
    get running(): boolean;
    /** Run something and time it. Zones inside each other make a tree. Without a recording it only runs. A promise is timed up to its first wait. */
    measure<T>(name: string, run: () => T): T;
    /** A number of this frame, such as how many enemies are awake. The same name again adds up. */
    count(name: string, value: number): void;
    /** This frame does not count, for example because the game was paused. */
    skip(): void;
    /** Averages, tables and hitches of the newest frames. 0 takes all that are kept. */
    report(newest?: number): ProfileReport | null;
    /** A file for https://ui.perfetto.dev, which shows every zone on a line of time. */
    trace(): string;
    /** A table with a row for each frame. */
    csv(): string;
}
/** One kind of thing in graphics memory. */
export interface MemoryUse {
    readonly name: string;
    readonly kind: string;
    readonly bytes: number;
    /** The most there was at once. */
    readonly peak: number;
    /** How many there are. */
    readonly count: number;
}
/** What {@link Renderer.memory} answers. */
export interface MemoryReport {
    /** False without `trackMemory`. Then there are no names and no sums. */
    readonly tracked: boolean;
    /** Bytes of the renderer in graphics memory, worked out from what it asked for. */
    readonly bytes: number | null;
    readonly peak: number | null;
    /** Bytes that WebAssembly has taken. It never gives any back. */
    readonly program: number;
    /** The largest first. */
    readonly uses: readonly MemoryUse[];
}

// renderer.d.ts
import { Camera } from './camera.js';
import { Cameras } from './cameras.js';
import { Debug } from './debug.js';
import { RaySynapseError } from './errors.js';
import { Model, SceneObject, type Light, type SpawnOptions } from './objects.js';
import { type BodyShade, type Budget, type Effects, type IndirectSurface, type LightGrid, type Lighting, type LightSettings, type Material, type Output, type Quality, type ReflectionPlane, type Structs, type ViewSettings } from './options.gen.js';
import { Profiler, type MemoryReport } from './profiler.js';
import { Level as SceneLevel, Terrain, type Fire, type FireOptions, type LevelOptions, type TerrainOptions } from './scenery.js';
import { type PaintedPart, type PaintedPicture } from './surfaces.js';
import { type SkyMood, type SkyOptions, type SkyPlace, type SkySource, type SkyTime } from './sky.js';
import { type Support } from './support.js';
import type { Device, Input, Level, Vec3, Vector2Tuple, Vector3Tuple } from './types.js';
/** What {@link createRenderer} takes. Only `canvas` is required. */
export interface RendererOptions {
    readonly canvas: HTMLCanvasElement;
    /** `'auto'` picks a level for the device. While `start` draws, it changes the resolution of the scene to hold the frame rate, and lowers the level only when that is not enough. @defaultValue 'auto' */
    readonly quality?: Level | 'auto';
    /** The sky and its light. By default a clear day lights the scene in front of the plain colour `lighting.clear`. */
    readonly sky?: SkySource;
    readonly skyOptions?: SkyOptions;
    readonly effects?: Input<Effects>;
    readonly lighting?: Input<Lighting>;
    /** Capacity of the scene. See `Budget`. */
    readonly budget?: Input<Budget>;
    /** Settings that are fixed when the pipeline is created. Rarely needed: effects reserve their resources automatically. */
    readonly pipeline?: Input<Quality>;
    /** Address of the file with your own surface shaders, which `npx raysynapse shaders` writes, such as `'./shaders.json'`. A material names one in `shader`. */
    readonly shaders?: string | URL;
    /** At most two pictures that your surface shaders read as `hostPicture0` and `hostPicture1`. {@link Renderer.paint} changes them while the game runs. */
    readonly pictures?: readonly PaintedPicture[];
    /** Where animated copies are skinned. `'gpu'` suits crowds. @defaultValue 'gpu' */
    readonly animation?: 'gpu' | 'cpu';
    /** `'auto'` follows the size of the canvas on the page. With `'manual'` you call `resize`. @defaultValue 'auto' */
    readonly resize?: 'auto' | 'manual';
    /** Track graphics memory by name for {@link Renderer.memory}. For development. @defaultValue false */
    readonly trackMemory?: boolean;
    /** Folder that serves `raysynapse.wasm`, `shaders/` and `codecs/`, for example on a CDN. Beside the script by default. */
    readonly assetBase?: string | URL;
    /** Cancels the creation, or disposes the renderer later. */
    readonly signal?: AbortSignal;
    /** Receives errors outside direct calls, such as a lost device. `console.error` by default. */
    readonly onError?: (error: RaySynapseError) => void;
}
/** Intersection of a ray with the scene. */
export interface Hit {
    readonly object: SceneObject;
    /** Which part of the model, for {@link SceneObject.showPart}. */
    readonly part: number;
    /** Distance along the ray, in metres. */
    readonly distance: number;
    readonly position: Vector3Tuple;
    readonly normal: Vector3Tuple;
    readonly uv: Vector2Tuple;
}
/** A point of the scene on the page, for a label in HTML. */
export interface Projected {
    /** CSS pixels from the left and top edge of the canvas. */
    readonly x: number;
    readonly y: number;
    /** 0 at `camera.near` and 1 at `camera.far`. */
    readonly depth: number;
    /** False when the point is outside the picture. */
    readonly inside: boolean;
}
/** A snapshot of the renderer state. */
export interface RendererStats {
    readonly quality: Level;
    readonly width: number;
    readonly height: number;
    /** Bytes of memory that the WebAssembly module holds. */
    readonly memory: number;
    readonly scene: Structs['StageStats'];
    readonly lights: Structs['LightStats'] | null;
    readonly shadows: Structs['ShadowStats'] | null;
    readonly bodyShade: Structs['BodyShadeStats'] | null;
    readonly temporal: Structs['TemporalState'] | null;
    /** Requested and active upscaling, including the support of every technique before the first frame. */
    readonly upscale: Structs['UpscaleState'];
    readonly reflections: Structs['ReflectionState'] | null;
    readonly lightPoints: Structs['LightPointState'] | null;
    readonly outlines: Structs['OutlineState'] | null;
    /** Cost of the fires of `addFire`, and the active technique. */
    readonly fires: Structs['VolumeState'] | null;
    /** The active technique of `effects.openSky`, and the light that it gives. */
    readonly openSky: Structs['OpenSkyState'] | null;
    /** Derived state of `effects.weather`, and the reason when drops are not drawn. */
    readonly weather: Structs['WeatherState'] | null;
    /** State of `virtualGeometry` for packs imported with it. */
    readonly geometry: Structs['GeometryState'] | null;
    /** State of streamed images, for packs made with `--stream`. */
    readonly images: Structs['ImageState'] | null;
    /** Statistics of `occlusionCulling`. */
    readonly culling: Structs['CullingState'] | null;
    readonly output: Structs['OutputState'] | null;
    /** The last measured brightness, with automatic exposure. */
    readonly exposure: Structs['ExposureReading'] | null;
    readonly storage: Structs['RasterStorage'] | null;
    readonly textures: Structs['TextureStats'] | null;
    /** Whether the graphics driver rejected a shader, and the active fallback. */
    readonly programs: Structs['ProgramState'] | null;
    /** The active technique for indirect light, which can be a simpler one than requested. */
    readonly indirectLight: {
        readonly technique: string;
        readonly limited: boolean;
        readonly bytes: number;
    };
    /** The active subsurface scattering: `'none'` in view, a softer shadow `'edge'`, or a `'blur'`. */
    readonly scatter: 'none' | 'edge' | 'blur';
    /** The active depth of field: `'none'` while everything is sharp, soft layers, or a simpler `'compact'` filter. */
    readonly focus: 'none' | 'compact' | 'layered';
    /** Whether `contactShadows` are drawn. False when only the shadow map is used. */
    readonly contactShadows: boolean;
    /** Number of lamps with contact shadows, at most `ContactShadows.lamps`. */
    readonly contactLamps: number;
}
/** A mesh from vertex data. The front side of a triangle has its corners anticlockwise. */
export interface MeshInput {
    readonly name?: string;
    /** Three numbers a vertex, in metres. */
    readonly positions: Float32Array | readonly number[];
    /** Three corners a triangle. Without them every three vertices are one. */
    readonly indices?: Uint32Array | Uint16Array | readonly number[];
    /** Three numbers a vertex. Computed by default, when every vertex is part of a triangle and no triangle is degenerate. */
    readonly normals?: Float32Array | readonly number[];
    /** Two numbers a vertex. */
    readonly uvs?: Float32Array | readonly number[];
    /** Four numbers a vertex, linear RGBA. */
    readonly colours?: Float32Array | readonly number[];
    readonly material?: Input<Material>;
}
/** Sizes of the shapes that {@link Renderer.createShape} makes, in metres. */
export interface Shapes {
    box: {
        readonly size?: Vec3;
    };
    plane: {
        readonly width?: number;
        readonly height?: number;
        readonly segments?: number;
    };
    sphere: {
        readonly radius?: number;
        readonly segments?: number;
    };
    cylinder: {
        readonly top?: number;
        readonly bottom?: number;
        readonly height?: number;
        readonly segments?: number;
    };
    cone: {
        readonly radius?: number;
        readonly height?: number;
        readonly segments?: number;
    };
    capsule: {
        readonly radius?: number;
        readonly length?: number;
        readonly segments?: number;
    };
    torus: {
        readonly radius?: number;
        readonly tube?: number;
        readonly segments?: number;
    };
    ring: {
        readonly inner?: number;
        readonly outer?: number;
        readonly segments?: number;
    };
    circle: {
        readonly radius?: number;
        readonly segments?: number;
    };
    tetrahedron: {
        readonly radius?: number;
        readonly detail?: number;
    };
    octahedron: {
        readonly radius?: number;
        readonly detail?: number;
    };
    icosahedron: {
        readonly radius?: number;
        readonly detail?: number;
    };
    dodecahedron: {
        readonly radius?: number;
        readonly detail?: number;
    };
}
/** How {@link Renderer.load} reads a file. */
export interface LoadOptions {
    /** A name for messages and `model.name`. The file name by default. */
    readonly name?: string;
    /**
     * The companion files of a model that the player chose or dropped, such as its textures. Give the whole list. A model
     * with an address finds the files next to it automatically.
     */
    readonly files?: Iterable<File>;
    /**
     * The address of the `.pages` file of a pack that was imported with `--stream`. A pack with an
     * address finds the file next to it by itself.
     */
    readonly pages?: string | URL;
    /**
     * Keep the skeleton of a model without clips, for `face`, `swing` and custom poses. VRM avatars and models with shape
     * keys on a skeleton always keep it.
     */
    readonly animated?: boolean;
    readonly signal?: AbortSignal;
}
/** Settings of the sun shadows that follow the camera. Omitted fields come from the quality level. */
export interface SunShadows {
    /** Distance from the camera to the end of the detailed shadows, and of all shadows of moving objects, in metres. */
    readonly distance?: number;
    /** Radius around the camera with coarse shadows of static objects, in metres. 0 ends all shadows at `distance`. */
    readonly reach?: number;
    /** Number of cascades, from one to four. */
    readonly cascades?: number;
}
/** Draws one scene into one canvas. Make it with {@link createRenderer}. */
export declare class Renderer {
    #private;
    readonly canvas: HTMLCanvasElement;
    /** The camera of the picture. Set it directly, or use `cameras`. */
    readonly camera: Camera;
    /** Camera control: follow, blend, cut, collision and film shots. */
    readonly cameras: Cameras;
    /** The sun and the colour behind the scene. `direction` points towards the sun. It starts as a clear day. */
    readonly lighting: Lighting;
    /** Settings that can change every frame: fog, bloom, exposure, reflections and more. */
    readonly effects: Effects;
    /** Temporal sampling of the view. */
    readonly view: ViewSettings;
    /** HDR output and the luminance of white. */
    readonly output: Output;
    /** Settings of the light grid, which culls the lamps. */
    readonly lightGrid: LightGrid;
    /** Debug drawing of lines, boxes, text and other shapes. */
    readonly debug: Debug;
    /** Timings of the parts of a frame. */
    readonly profiler: Profiler;
    /** Ambient occlusion of characters. Drawn when `bodyShadeDistance` is above 0. */
    readonly bodyShade: BodyShade;
    /** What {@link checkSupport} found for this device. */
    readonly support: Support;
    /** The graphics device, for example to share it with your own WebGPU code. */
    readonly device: Device;
    /** Resolves when the first frame can be drawn. `start` waits for it. */
    readonly ready: Promise<void>;
    private constructor();
    /**
     * Load a model from its address or bytes: `.glb`, `.gltf`, `.vrm`, `.fbx`, `.obj`, `.stl`, `.ply` or `.usdz`,
     * or a pack made by the command line tools. Load it once and {@link spawn} it many times.
     */
    load(source: string | URL | ArrayBuffer | Uint8Array | Blob, options?: LoadOptions): Promise<Model>;
    /** Make a model from vertex data. */
    createMesh(input: MeshInput): Model;
    /** Make a model of a simple shape around the origin, such as `createShape('box', { size: [2, 1, 1] })`. */
    createShape<K extends keyof Shapes>(shape: K, options?: Shapes[K] & {
        readonly name?: string;
        readonly material?: Input<Material>;
    }): Model;
    /** Names of your surface shaders, for `shader` of a material. */
    get shaders(): readonly string[];
    /**
     * Change a picture of `createRenderer({ pictures })`: 0 is `hostPicture0` of your surface shaders. Give the bytes of `part`,
     * or of the whole picture without it. The next frame shows it, and a small part costs little.
     */
    paint(picture: number, pixels: Uint8Array | Uint8ClampedArray, part?: PaintedPart): void;
    /** Put a copy of a model in the scene. */
    spawn(model: Model, options?: SpawnOptions): SceneObject;
    /** Every copy in the scene now. */
    get objects(): readonly SceneObject[];
    /** Add a lamp. Change its fields later to move it. */
    addLight(settings: Input<LightSettings>): Light;
    /**
     * Add simulated fire or smoke in a box, with `sources` where the gas enters. It flows around `solids`, and its `lamps`
     * flicker with it. Change its fields at any time. At most 16 can burn at once.
     */
    addFire(options: FireOptions): Fire;
    /** Make ground from a grid of heights. With `layers` the promise waits until they can draw. */
    createTerrain(options: TerrainOptions): Promise<Terrain>;
    /**
     * Load a level that was laid out in Blender: its objects, lamps, sun, cameras, film shots and custom
     * properties. Takes a `.glb` with the export settings of docs/levels.md, or a pack made by the command line tools.
     */
    loadLevel(source: string | URL | ArrayBuffer | Uint8Array | Blob, options?: LevelOptions): Promise<SceneLevel>;
    /** Change the sky and the light it gives. The old one stays until the new one is ready. */
    setSky(sky: SkySource, options?: SkyOptions): Promise<void>;
    /**
     * Put sun, moon and stars of `effects.openSky` where they stand above a place on the earth. Degrees count north and east,
     * the time is universal and not that of a time zone, and `north` is the direction of north in the scene.
     */
    placeSky({ latitude, longitude, north }: SkyPlace, { year, month, day, hour }: SkyTime): void;
    /** Whether the clouds and the air of `effects.openSky` follow `effects.weather`. Settings changed by the game stay. */
    get skyFollowsWeather(): boolean;
    set skyFollowsWeather(value: boolean);
    /** Advance wetness, drying, snow cover and melting of `effects.groundWater` by so many seconds of `effects.weather`. A `pace` of 0.1 corresponds to real ground. */
    settleGround(seconds: number, pace?: number): void;
    /**
     * Blend `effects.openSky`, `weather` and `groundWater` between two skies. `share` goes from 0, the first one, to 1.
     * Call it in each frame of the transition, with a separate `weatherShare` when clouds should close before it rains.
     * Clocks and `tier` stay as they are, and `skyFollowsWeather` is turned off, since each sky has the clouds of its weather.
     */
    blendSky(from: SkyMood, to: SkyMood, share: number, weatherShare?: number): void;
    /** Conflicts between `effects.weather` and its sky, as text. Empty when there are none. */
    inspectWeather(): readonly string[];
    /** Flat emissive surfaces that light the room around them. An empty list removes them. */
    setIndirectSurfaces(surfaces: readonly Input<IndirectSurface>[]): Promise<void>;
    /** Glossy flat surfaces that show a sharp mirror image, such as a wet floor. */
    setReflectionPlanes(planes: readonly Input<ReflectionPlane>[]): Promise<void>;
    /** Reserve memory for this much geometry, so that later loads do not cause a pause. */
    reserve({ vertexBytes, draws }: {
        vertexBytes?: number;
        draws?: number;
    }): void;
    /** The level that draws now. */
    get quality(): Level;
    /**
     * Change upscaling between frames. Prepare it with `pipeline: { upscale: { mode: 'off' } }`
     * when creating the renderer. Omitted fields use the C++ defaults. Invalid options leave the
     * current request unchanged. Hardware refusals choose a fallback reported by upscaleState().
     */
    setUpscale(settings: Input<Structs['Upscale']>): void;
    /** Owned snapshot of the last completed picture and current request. Never waits for the GPU. */
    upscaleState(): Structs['UpscaleState'];
    /** Change the level while the game runs. `'auto'` begins with the level for this device again. */
    setQuality(level: Level | 'auto'): void;
    /** Change the distance of the sun shadows. Omitted fields follow the quality level. */
    setSunShadows(settings: SunShadows): void;
    /** Distance from the camera in metres within which characters occlude the ambient light of the ground and of each other. 0 turns it off. */
    get bodyShadeDistance(): number;
    set bodyShadeDistance(value: number);
    /** Copies smaller than this many pixels on the screen use a simpler level of detail. 0 always draws the full one. */
    get detail(): number;
    set detail(pixels: number);
    /**
     * Call `frame` before every picture and draw it. `seconds` is the time since the last one, at
     * most 0.1, and `time` is the sum of them. The first frame waits for {@link ready}.
     */
    start(frame?: (seconds: number, time: number) => void): void;
    /** Stop calling the function given to {@link start}. The last picture stays. */
    stop(): void;
    /** Advance animations by `seconds` and draw one frame. For a custom loop instead of {@link start}. */
    render(seconds?: number): void;
    /** Set the size of the picture in pixels. Only with `resize: 'manual'`. */
    resize(width: number, height: number): void;
    /** Reset the temporal history after a change that should not blend in. For a camera jump use `camera.cut()`. */
    resetHistory(): void;
    /** The nearest thing under the pointer, or null. Takes a mouse or pointer event. */
    pick(event: {
        readonly clientX: number;
        readonly clientY: number;
    }): Hit | null;
    /** The nearest thing along a line, or null. */
    raycast(origin: Vec3, direction: Vec3, reach?: number): Hit | null;
    /** Position of a scene point on the page, or null when it is behind the camera. */
    project(point: Vec3): Projected | null;
    get stats(): RendererStats;
    /** Graphics memory in use, by name with the option `trackMemory`. It sorts a list, so call it about once a second and not in every frame. */
    memory(): MemoryReport | null;
    get disposed(): boolean;
    /** Stop drawing and free the memory and the graphics device. The canvas can have a new renderer afterwards. */
    dispose(): Promise<void>;
}
/**
 * Make a renderer for a canvas. The promise settles when models can be loaded, and drawing starts
 * a moment later: {@link Renderer.start} waits for it.
 *
 * ```ts
 * const renderer = await createRenderer({ canvas });
 * const robot = await renderer.load('/robot.glb');
 * const hero = renderer.spawn(robot, { play: 'Walk' });
 * renderer.start((seconds) => { hero.position.z += seconds; });
 * ```
 */
export declare const createRenderer: (options: RendererOptions) => Promise<Renderer>;

// save.d.ts
export { RaySynapseError, type ErrorCode } from './errors.js';
/**
 * The result of an operation.
 * - `good`
 * - `recovered`: the newest copy of the save is damaged, and the one before it was loaded. Tell the player
 * - `missing`: the slot is empty
 * - `damaged`: the save is damaged and there is no older copy
 * - `newer`: written by a newer version of the game. It is not overwritten
 * - `changed`: another tab saved in the slot in the meantime. Ask the player, and save with `force`
 * - `replaced`: not written, because a newer save for the same slot was requested before this one started
 * - `noSpace`: the storage quota of the site is used up
 * - `unavailable`: the browser denies storage, as in some private windows
 */
export type Status = 'good' | 'recovered' | 'missing' | 'damaged' | 'newer' | 'changed' | 'replaced' | 'noSpace' | 'unavailable';
export interface Result {
    /** True for `good` and `recovered`. */
    readonly ok: boolean;
    readonly status: Status;
    /** One sentence for a log or as a fallback message for the player. Empty when good. */
    readonly message: string;
}
/** A thumbnail for the list. See {@link takePicture}. */
export interface Picture {
    readonly width: number;
    readonly height: number;
    /** Red, green, blue and alpha of each pixel, from the top left. */
    readonly pixels: Uint8Array | Uint8ClampedArray;
}
/** Details for a list of saves. They are read without the save itself. */
export interface Facts {
    readonly title?: string;
    readonly place?: string;
    /** Play time in seconds. */
    readonly played?: number;
    /** @defaultValue 'manual' */
    readonly kind?: 'manual' | 'quick';
    readonly picture?: Picture | null;
    /** Custom data. */
    readonly more?: unknown;
}
/** One save in the list. */
export interface Entry {
    readonly slot: string;
    readonly status: Status;
    readonly title: string;
    readonly place: string;
    readonly played: number;
    readonly kind: 'manual' | 'automatic' | 'quick';
    readonly picture: Picture | null;
    readonly more: unknown;
    /** Milliseconds since 1970, as `Date.now()` gives them. */
    readonly at: number;
    /** `version` of the game that made it. */
    readonly version: number;
    /** Size in the storage of the browser. */
    readonly bytes: number;
}
export interface Loaded extends Result {
    /** Null when nothing was loaded. */
    readonly entry: Entry | null;
    /** Empty when nothing was loaded. */
    readonly parts: Parts;
}
export interface SavesOptions {
    /** Identifies the saves. Do not change it after the release. */
    readonly game: string;
    /** The name of the studio, which separates games with the same name on one site. Do not change it after the release. */
    readonly studio?: string;
    /** Nothing is kept after the page closes, for a test or a demo. @defaultValue false */
    readonly memory?: boolean;
    /** Increase it when older versions of the game can no longer read new saves. @defaultValue 1 */
    readonly version?: number;
    /** Number of rotating automatic saves. @defaultValue 3 */
    readonly autosaves?: number;
    /** Keeps the previous save of each slot as a backup. Needs twice the space. @defaultValue true */
    readonly backup?: boolean;
    /** Request persistent storage after the first manual save. Firefox asks the player. @defaultValue true */
    readonly persist?: boolean;
    /** Called when the page is hidden or closes, which can be the last opportunity. Save with one call that needs no `await`. */
    readonly leaving?: () => void;
    /** The address of the `dist` folder, when your bundler or server puts `raysynapse-save.wasm` somewhere else. */
    readonly assetBase?: string | URL;
}
export interface SettingsOptions {
    /** Identifies the settings. Do not change it after the release. */
    readonly game: string;
    /** The name of the studio. Do not change it after the release. */
    readonly studio?: string;
    /** Another name has separate settings. Small letters, digits, `-` and `_`. @defaultValue 'settings' */
    readonly name?: string;
    /** Reads and writes nothing, for a test. @defaultValue false */
    readonly memory?: boolean;
    /** The address of the `dist` folder, when your bundler or server puts `raysynapse-save.wasm` somewhere else. */
    readonly assetBase?: string | URL;
}
/**
 * The contents of a save, each part under its name. Parts that did not change since the last save are not compressed
 * again, so keep one object for the whole game, and split a large world into one part for each region.
 */
export declare class Parts {
    #private;
    /**
     * Copies the value now: numbers, texts, arrays, plain objects, Map, Set, Date, ArrayBuffer and typed arrays, in each
     * other as you like. An object of a class comes back as a plain one with the same members. A function is an error.
     */
    put(name: string, value: unknown): this;
    /** Undefined when there is no such part. */
    get<T = unknown>(name: string): T | undefined;
    has(name: string): boolean;
    remove(name: string): boolean;
    get names(): readonly string[];
}
/** The saves of one game. Make it once with {@link openSaves}. */
export declare class Saves {
    #private;
    /** Create empty parts. */
    parts(): Parts;
    /**
     * Save `parts`, or an object whose members become the parts. The values are copied before this returns, and the write
     * is asynchronous. A slot is a name of up to 64 small letters, digits, `-` and `_`. `title` is the name for the player.
     * The promise resolves with the result and is not rejected for a full or closed storage: check `ok`.
     */
    save(slot: string, parts: Parts | Readonly<Record<string, unknown>>, facts?: Facts, { force }?: {
        readonly force?: boolean;
    }): Promise<Result>;
    /** Save into `auto-1`, `auto-2` and so on, replacing the oldest. Manual saves are never replaced. */
    autosave(parts: Parts | Readonly<Record<string, unknown>>, facts?: Omit<Facts, 'kind'>): Promise<Result>;
    load(slot: string): Promise<Loaded>;
    /** Every save, the newest first. Empty when the storage is closed, which `status` says. */
    list(): Promise<Result & {
        readonly entries: readonly Entry[];
    }>;
    /** Delete a save. `restore` brings it back until the slot is used again. */
    remove(slot: string): Promise<Result>;
    restore(slot: string): Promise<Result>;
    /** Delete all saves of this game, including those that `restore` would bring back. */
    removeAll(): Promise<Result>;
    /** One save as one file, for a backup or another device. Give it to {@link offerFile}. */
    take(slot: string): Promise<Result & {
        readonly file: Uint8Array | null;
    }>;
    /** Import such a file into a slot. It is validated first. */
    give(slot: string, file: Uint8Array | ArrayBuffer): Promise<Result>;
    /** True while a save is being written. Show an indicator. */
    get busy(): boolean;
    /** Seconds since the last good save, or since the start. */
    get sinceSave(): number;
    /** True when the browser granted persistent storage. */
    get persistent(): boolean;
    /** Close the saves. Pending writes are completed. */
    dispose(): void;
}
/**
 * Open the saves of your game. One call at the start is enough.
 *
 * ```ts
 * const saves = await openSaves({ game: 'Night Harbour', studio: 'Pier Nine' });
 * await saves.save('slot-1', { player, world }, { title: 'The old pier' });
 * const { ok, message, parts } = await saves.load('slot-1');
 * if (ok) player = parts.get('player');
 * ```
 */
export declare function openSaves(options: SavesOptions): Promise<Saves>;
/** What a setting can be: what JSON holds. */
export type Setting = null | boolean | number | string | readonly Setting[] | {
    readonly [name: string]: Setting;
};
/** The type for a default value: one that starts with `0.8` can be any number later. */
export type Kept<T extends Setting> = T extends boolean ? boolean : T extends number ? number : T extends string ? string : T;
/** Preferences of the player that persist between visits. Open them with {@link openSettings}. */
export declare class Settings {
    #private;
    /** Returns `otherwise` when there is no stored value, or when it has another type. */
    get<T extends Setting>(name: string, otherwise: T): Kept<T>;
    /** Change a value. It is written automatically as soon as the calling code has finished. */
    set(name: string, value: Setting): void;
    has(name: string): boolean;
    /** Reset to the defaults of the game. */
    remove(name: string): boolean;
    clear(): void;
    get names(): readonly string[];
    /** Write now. False when the browser denies storage. */
    write(): boolean;
    /** All settings as text. */
    get json(): string;
    /** Replace all settings from such a text. False for an invalid text, which changes nothing. */
    replace(json: string): boolean;
    /** Problems of the stored text, in sentences. */
    get problems(): readonly string[];
    dispose(): void;
}
/**
 * Open the settings of your game. Everything is read here, so `get` never waits.
 *
 * ```ts
 * const settings = await openSettings({ game: 'Night Harbour', studio: 'Pier Nine' });
 * let volume = settings.get('volume', 0.8);
 * settings.set('volume', 0.5);
 * ```
 */
export declare function openSettings(options: SettingsOptions): Promise<Settings>;
/**
 * A thumbnail of the canvas for `Facts.picture`. Call it right after drawing, because a canvas does not keep its
 * content: `renderer.render(0); const picture = takePicture(renderer.canvas);`. It is cropped to the aspect ratio of
 * the thumbnail. Null when the canvas has no size yet.
 */
export declare function takePicture(canvas: HTMLCanvasElement | OffscreenCanvas, width?: number, height?: number): Picture | null;
/** Download bytes as a file, such as one of {@link Saves.take}. */
export declare function offerFile(name: string, file: Uint8Array): void;
/** Let the player choose a file. Null when the dialog is cancelled. Browsers allow it only right after a user gesture. */
export declare const askForFile: () => Promise<Uint8Array | null>;

// scenery.d.ts
import type { Film, Shot } from './cameras.js';
import type { ImageSource } from './images.js';
import { Model, SceneObject, type Light } from './objects.js';
import type { Heights, Material, TerrainCost, TerrainSettings, Volume, VolumeMover, VolumeSolid, VolumeSource } from './options.gen.js';
import type { Pose } from './pose.js';
import type { Input, Vec3, Vector3Tuple } from './types.js';
/** Gas emission over the surface of burning solids: a small picture that wraps once around each. */
export interface FirePattern {
    readonly width: number;
    readonly height: number;
    /** One byte for each texel, row by row. 0 is closed and 255 is open. */
    readonly texels: Uint8Array;
    /** Metres along a solid after which it repeats. @defaultValue 0.5 */
    readonly length?: number;
}
/** What a fire has besides its settings. */
export interface FireParts {
    /** Gas sources, at most eight. */
    readonly sources?: readonly Input<VolumeSource>[];
    /** Solid obstacles in the gas, at most 16. */
    readonly solids?: readonly Input<VolumeSolid>[];
    /** Moving bodies that push the gas. Set them in each frame. */
    readonly movers?: readonly Input<VolumeMover>[];
    /** Lamps that flicker with the flame, at most four. */
    readonly lamps?: readonly Light[];
    readonly pattern?: FirePattern | null;
}
/** What {@link Renderer.addFire} takes. */
export interface FireOptions extends Input<Volume>, FireParts {
}
/** Live fire or smoke in a box. Change its fields at any time. */
export type Fire = Volume & {
    -readonly [K in keyof FireParts]-?: FireParts[K];
} & {
    /** Remove the fire and its smoke. To let it fade out, set the `strength` of its sources to 0 first. */
    remove(): void;
    readonly alive: boolean;
};
/** One of up to four materials that the ground is made of. */
export interface TerrainLayer extends Input<Material> {
    /** Metres after which its pictures repeat. @defaultValue 4 */
    readonly tiling?: number;
    /** Its colour. When one layer has a picture of a kind, all layers need one of the same size. */
    readonly colour?: ImageSource;
    readonly normalMap?: ImageSource;
    /** Occlusion, roughness and metal in red, green and blue. */
    readonly surface?: ImageSource;
}
/** What {@link Renderer.createTerrain} takes. */
export interface TerrainOptions extends Input<Heights>, Input<TerrainSettings> {
    readonly name?: string;
    /** Number of heights along +x, from 2 to 16385. */
    readonly columns: number;
    /** Number of rows along +z. */
    readonly rows: number;
    /** Heights in metres, row by row. */
    readonly metres?: Float32Array | readonly number[];
    /** Or 16-bit heights, each times `metresPerCode`. */
    readonly codes?: Uint16Array;
    /** Weight of each layer at a height: four bytes for each, in the order of `layers`. */
    readonly weights?: Uint8Array | Uint8ClampedArray;
    /** One material for the whole terrain. Omit it with `layers`. */
    readonly material?: Input<Material>;
    /** One to four materials that `weights` blends. The promise then waits until they can draw. */
    readonly layers?: readonly TerrainLayer[];
}
/** Intersection of a ray with the ground. */
export interface TerrainHit {
    /** Distance along the ray, in metres. */
    readonly distance: number;
    readonly position: Vector3Tuple;
    readonly normal: Vector3Tuple;
}
/** Terrain from a grid of heights, with level of detail by distance. Make it with {@link Renderer.createTerrain}. */
export declare class Terrain {
    #private;
    readonly columns: number;
    readonly rows: number;
    /** Spacing of the heights in metres. */
    readonly spacing: number;
    /** Position of the first height, at height 0. */
    readonly origin: Vector3Tuple;
    /** The model and its single copy, for `renderer.pick`, `cameras.ignore` and `material`. The copy must not move. */
    readonly model: Model;
    readonly object: SceneObject;
    get alive(): boolean;
    /** Height of the drawn surface at a place in metres, or null outside the terrain. */
    height(x: number, z: number): number | null;
    /** Normal of the surface, or null outside the terrain. */
    normal(x: number, z: number): Vector3Tuple | null;
    /** First intersection of a ray with the ground, or null. */
    raycast(origin: Vec3, direction: Vec3, reach?: number): TerrainHit | null;
    /** Every height in metres, row by row. A copy, for `world.shape({ heights })` of `raysynapse/physics`. */
    heights(): Float32Array;
    /** Change the heights of a rectangle, for a crater or a trench. Returns the cost of the change. */
    edit(column: number, row: number, columns: number, rows: number, metres: Float32Array | readonly number[]): TerrainCost;
    /** Change the layer weights in a rectangle, four bytes for each height. */
    paint(column: number, row: number, columns: number, rows: number, weights: Uint8Array | Uint8ClampedArray): TerrainCost;
    /** Statistics of the last frame. */
    get stats(): TerrainCost;
    /** Take it out of the scene and free its memory. */
    remove(): void;
}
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
    /** Pose in world space, in metres. */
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
/** The view of a camera of a level. Apply it with `Object.assign(renderer.camera, view)`. */
export interface LevelView {
    readonly position: Vector3Tuple;
    readonly direction: Vector3Tuple;
    readonly up: Vector3Tuple;
    readonly fov: number;
    readonly near: number;
    readonly far: number;
    readonly orthographicHeight: number;
}
/** A level that was laid out in Blender. Load it with {@link Renderer.loadLevel}. */
export declare class Level {
    #private;
    readonly name: string;
    /** Everything in it, parents before children. */
    readonly nodes: readonly LevelNode[];
    /** Each shape once, regardless of the number of copies. */
    readonly models: readonly Model[];
    /** Its point and spot lights as lamps of the scene. Empty with `lights: false`. */
    readonly lights: readonly Light[];
    /** Direction of its first sun and its light in lux, for `renderer.lighting`. */
    readonly sun: {
        readonly direction: Vector3Tuple;
        readonly radiance: Vector3Tuple;
    } | null;
    /** Names of its cameras, for {@link view}. */
    readonly cameras: readonly string[];
    /** Cameras that move in Blender, as shots for `cameras.film`. */
    readonly shots: readonly (Shot & {
        readonly name: string;
    })[];
    /** Content that the importer skipped or changed, one line each. */
    readonly notes: readonly string[];
    get alive(): boolean;
    /** The first node with this name, or null. */
    find(name: string): LevelNode | null;
    /** Every node with this custom property: `level.having('spawn')`. */
    having(property: string): readonly LevelNode[];
    /** The node of a copy in the scene, for example one from `renderer.pick`. */
    nodeOf(object: SceneObject): LevelNode | null;
    /** The view of a camera of the level, by name or number. */
    view(camera: string | number): LevelView;
    /** A film of all its shots, or of those named, in that order. */
    film(names?: readonly string[]): Film;
    /** Take it out of the scene, with its lamps and every copy of its models. */
    remove(): void;
}

// sheet.d.ts
import type { Vector3Tuple, Vector4Tuple } from './types.js';
/** Words in the scene. */
export interface DebugWords {
    readonly text: string;
    readonly position: Vector3Tuple;
    readonly size: number;
    readonly color: Vector4Tuple; /** 0 shows through walls, dimmed. 1 is hidden by them. 2 looks the same everywhere. */
    readonly depth: number;
}
/** Where `draw` of a world, a map or a crowd draws. `renderer.debug` is one. */
export interface DebugTarget {
    /** Where the picture is taken from. What is far from there is left out. */
    readonly eye: Vector3Tuple;
    /** Lines and triangles of 48 bytes each, as `DebugRecord` of C++ has them, and words. For one frame, in a group with this name. */
    put(records: Uint8Array, words: readonly DebugWords[], channel?: string): unknown;
}

// sky.d.ts
import type { GroundWater, OpenSky, Weather } from './options.gen.js';
import type { Input, Vec3 } from './types.js';
/** Colours of a clear sky, in linear light. */
export interface SkyGradient {
    readonly top?: Vec3;
    readonly horizon?: Vec3;
    readonly ground?: Vec3;
}
/** Linear RGB radiance, three numbers a pixel, twice as wide as high. The first row is straight up. The middle column is the view along -Z, and +X lies to the right of it. */
export interface SkyPixels {
    readonly width: number;
    readonly height: number;
    readonly data: Float32Array;
}
/** A place on the earth for {@link Renderer.placeSky}. */
export interface SkyPlace {
    /** Degrees, north is positive. */
    readonly latitude: number;
    /** Degrees, east is positive. */
    readonly longitude: number;
    /** Horizontal direction of north in the scene, -Z by default. */
    readonly north?: Vec3;
}
/** Universal time, not that of a time zone. An `hour` of 25.5 is half past one on the next day. */
export interface SkyTime {
    readonly year: number;
    readonly month: number;
    readonly day: number;
    readonly hour: number;
}
/** A sky with its weather for {@link Renderer.blendSky}. What you leave out has its default. */
export interface SkyMood {
    readonly sky?: Input<OpenSky>;
    readonly weather?: Input<Weather>;
    /** Of ground that has had this weather for a while. */
    readonly ground?: Input<GroundWater>;
}
/** How a sky is used. */
export interface SkyOptions {
    /** Draw it behind the scene. False keeps only its light and shows `lighting.clear`. True by default. */
    readonly visible?: boolean;
    /** Turn it around the vertical axis, in radians. */
    readonly rotation?: number;
}
/** The address of a Radiance `.hdr` or OpenEXR `.exr` picture, its bytes, a file, pixels, a gradient, or null for none. */
export type SkySource = string | URL | ArrayBuffer | Blob | SkyPixels | SkyGradient | null;

// sound.d.ts
import { groups, type Barrier, type Change, type Config, type Duck, type Falloff, type Group, type Headphones, type Heard, type Info, type Limit, type Listener, type Loop, type Muffle, type Music, type Part, type Play, type Priority, type Problem, type Room, type State, type Vary, type Voice, type Zone } from './sound.gen.js';
import type { Input, Vec3, Vector3Tuple } from './types.js';
export { groups };
export type { Barrier, Change, Config, Duck, Falloff, Group, Headphones, Heard, Info, Limit, Listener, Loop, Muffle, Music, Part, Play, Priority, Problem, Room, State, Vary, Voice, Zone };
export type { Cone, Curve, Layer, LimitStop, SoundStage, SoundStatus, Space, When } from './sound.gen.js';
export { RaySynapseError, type ErrorCode } from './errors.js';
export type { Input, Vec2, Vec3, Vector2Tuple, Vector3Tuple } from './types.js';
/** What {@link createSounds} takes: the options of the mixer, and where its module is. */
export interface SoundOptions extends Input<Config> {
    /** The address of the `dist` folder, when your bundler or server puts `raysynapse-sound.wasm` somewhere else. */
    readonly assetBase?: string | URL;
}
/** The position and orientation of the listener. `renderer.camera` is one. */
export interface Ear {
    readonly position: Vec3;
    readonly direction: Vec3;
    readonly up: Vec3;
}
/** Returns the occlusion between a sound and the listener, for example from a ray of the physics engine. */
export type Walls = (sound: Vector3Tuple, listener: Vector3Tuple) => Input<Barrier>;
/** An address, or the bytes of a .wav, .ogg or .mp3 file. */
export type SoundSource = string | URL | Blob | ArrayBuffer | ArrayBufferView;
/** Volumes are factors: 1 is as recorded and 0 is silent. `decibels(-6)` is 0.5. */
export declare const decibels: (value: number) => number;
/**
 * Make a mixer. Browsers let a page sound after the first click, tap or key press, and the mixer waits
 * for it by itself. `sounds.state.status` says so.
 */
export declare function createSounds(options?: SoundOptions): Promise<Sounds>;
/**
 * Loads, plays and mixes sounds. Play them by the name given to `load`. A sound that cannot play is skipped, and the
 * reason is in `problems` and on the console. A call for a voice that ended returns false.
 */
export declare class Sounds {
    #private;
    /** Call once a frame, with the seconds since the last call. Sends changes to the mixer and reads the voices that ended. */
    update(seconds: number): void;
    /** Download or decode a sound and give it a name. A name in use gets the new samples, and playing voices keep the old ones. */
    load(name: string, source: SoundSource): Promise<Info>;
    /** Unload a sound. Its voices stop. */
    unload(name: string): boolean;
    info(name: string): Info;
    /** True when no sound is loading. */
    get ready(): boolean;
    /** Play a sound. Returns null when a voice limit or an error prevents it. */
    play(name: string, options?: Input<Play>): Voice | null;
    /** Random variations of a sound. `step1`, `step2` and `step3` need only `play('step')`. This also varies pitch and volume slightly, and with `files` it defines a new name. */
    vary(name: string, how?: Input<Vary>): boolean;
    /** Start a sound that is controlled by a value, and set the value every frame. The voice moves, fades and stops as one. */
    drive(sound: readonly Input<Loop>[], value: number, options?: Input<Play>): Voice | null;
    drive(voice: Voice | null, value: number, seconds?: number): boolean;
    stop(target: Voice | Group | null, fade?: number): boolean;
    /** A group is paused with everything below it. */
    pause(target: Voice | Group | null): boolean;
    resume(target: Voice | Group | null): boolean;
    /** Set the volume of a voice or a group, or read that of a group. */
    volume(group: Group): number;
    volume(target: Voice | Group | null, volume: number, seconds?: number): boolean;
    pitch(voice: Voice | null, pitch: number, seconds?: number): boolean;
    /** Low-pass filter with a cutoff in hertz: 800 sounds like behind a wall, 24000 has no effect. */
    treble(target: Voice | Group | null, hertz: number, seconds?: number): boolean;
    /** Give a voice a position. Call it every frame for a moving source. */
    move(voice: Voice | null, at: Vec3, facing?: Vec3): boolean;
    /**
     * Lip sync for a voice at its current playback position: the weights of 15 mouth shapes, for `hero.face.mouth(...)`
     * every frame. They are computed from the audio alone, for any language. Play speech in `groups.speech`, so that it
     * is analysed in time. In silence the first number is 1.
     */
    mouth(voice: Voice | null): Float32Array;
    /** Also true while it is paused, delayed or loading. */
    playing(voice: Voice | null): boolean;
    /** Play this music, with a crossfade from the current piece. Repeated calls with the same piece have no effect. */
    music(piece: string | Input<Music>, how?: Input<Change>): void;
    stopMusic(how?: Input<Change>): void;
    /** Set the volume of a layer of the music, for example with the danger around the player. False when there is no such layer. */
    layer(index: number, volume: number, seconds?: number): boolean;
    /** Beats of the music since the first one, to synchronise lights and steps. 0 without a tempo. */
    get beat(): number;
    /** A custom group, for example `group('engines')`. The same name gives the same group. */
    group(name: string, parent?: Group): Group;
    /** Lower `group` while `under` is audible: `duck(groups.music, groups.speech)`. Call it once. */
    duck(group: Group, under: Group, how?: Input<Duck>): boolean;
    /** Limit the peaks of a group to a level: `hold(guns, decibels(-6))`. Many voices of the group then do not trigger the limiter for music and speech. 1 ends it. */
    hold(group: Group, level: number): boolean;
    /** Save a mix, then `blend` it in and out. Several can be active at once. The volumes set by the player stay. */
    save(mix: string, parts: readonly Input<Part>[]): boolean;
    /** 0 removes a saved mix again. */
    blend(mix: string, amount?: number, seconds?: number): boolean;
    /** Normalise every file of a group to this loudness, in LUFS. It applies to sounds that start from now on. 0 ends it. */
    level(group: Group, lufs: number): void;
    /** Reset `state.loudness`. */
    measure(): void;
    /** Limit the number of voices of one sound or of a whole group. */
    limit(target: string | Group, limit: Input<Limit>): void;
    /** Priority of the sounds of the group that start from now on. */
    priority(group: Group, priority: Priority): void;
    /** The listener: `renderer.camera`, or a custom place. Call it every frame, before `update`. Distances are measured from `body`, for example the character in a third-person game. */
    listen(from: Ear | Input<Listener>, body?: Vec3 | null): void;
    /** Spatial rendering for headphones, for the settings of the game. */
    headphones(choice: Headphones): void;
    /** Reverberation at the listener. Zones blend, and where they overlap the last one has priority. Replaces the previous list. Applies only to sounds with a position. */
    rooms(zones: readonly Input<Zone>[], outside?: Input<Room>): void;
    /** Occlusion of sounds behind walls. The query is called during `play` and `update`. An error in it is thrown by the next `update`. Null ends it. */
    walls(query: Walls | null, how?: Input<Muffle>): void;
    /** Reopen the audio output, for a button in the settings. Some phones stop the audio of a page without an event. */
    restart(): void;
    /** Output state with the reason for silence, number of voices, loudness and state of the music. */
    get state(): State;
    /** All problems, each reported once, oldest first. */
    get problems(): readonly Problem[];
    /** For a debug view: every voice, the loudest first, with the reason when it is inaudible. */
    voices(): readonly Heard[];
    /** One sentence: the reason why this sound is inaudible, or its loudness. */
    why(name: string): string;
    /** The complete state as text, for tools and agents. */
    json(): string;
    /** Stop everything and give the memory back. */
    dispose(): void;
}

// support.d.ts
import type { Level } from './types.js';
/** What {@link checkSupport} found. */
export interface Support {
    /** True when {@link createRenderer} can draw here. */
    readonly ok: boolean;
    /** True for a graphics adapter in software. It draws correctly but slowly. */
    readonly slow: boolean;
    /** One sentence for the player when `ok` is false. */
    readonly title: string;
    /** What the player can do about it, in the order to try. */
    readonly steps: readonly string[];
    /** The quality level that suits this device, and why. `quality: 'auto'` starts with it. */
    readonly quality: Level;
    readonly reason: string;
}
/**
 * Find out whether this browser and device can draw, before anything large downloads. It never
 * throws in a browser. When `ok` is false, show `title` and `steps` to the player.
 */
export declare function checkSupport(): Promise<Support>;

// surfaces.d.ts
/** One picture that surface shaders read and {@link Renderer.paint} changes. */
export interface PaintedPicture {
    readonly width: number;
    readonly height: number;
    /** Four channels or one, a byte each. @defaultValue 'rgba8' */
    readonly format?: 'rgba8' | 'r8';
}
/** Which pixels of a picture {@link Renderer.paint} changes. (0, 0) lies at texture coordinate (0, 0). */
export interface PaintedPart {
    readonly x?: number;
    readonly y?: number;
    readonly width: number;
    readonly height: number;
    /** Row stride of the array in pixels, when it is wider than the part. */
    readonly stride?: number;
}

// types.d.ts
export type Vector2Tuple = readonly [x: number, y: number];
export type Vector3Tuple = readonly [x: number, y: number, z: number];
export type Vector4Tuple = readonly [x: number, y: number, z: number, w: number];
/** Two numbers, or an object with x and y. */
export type Vec2 = Vector2Tuple | {
    readonly x: number;
    readonly y: number;
};
/** Three numbers, or an object with x, y and z, such as a position of this library or of another one. */
export type Vec3 = Vector3Tuple | {
    readonly x: number;
    readonly y: number;
    readonly z: number;
};
/** Four numbers, or an object with x, y, z and w. */
export type Vec4 = Vector4Tuple | {
    readonly x: number;
    readonly y: number;
    readonly z: number;
    readonly w: number;
};
/** A rotation as a unit quaternion. */
export type Quat = Vec4;
/** Some fields of an options struct. A field that is left out keeps its default. */
export type Input<T> = {
    -readonly [K in keyof T]?: T[K] extends Vector2Tuple ? Vec2 : T[K] extends Vector3Tuple ? Vec3 : T[K] extends Vector4Tuple ? Vec4 : T[K] extends Vector3Tuple | null ? Vec3 | null : T[K] extends readonly (infer Item)[] ? readonly Input<Item>[] : NonNullable<T[K]> extends object ? Input<NonNullable<T[K]>> | Extract<T[K], null> : T[K];
};
/** A quality level, from the fastest to the best looking. */
export type Level = 'low' | 'medium' | 'high';
/** Two corners of a box. */
export interface Box {
    readonly min: Vector3Tuple;
    readonly max: Vector3Tuple;
}
/** `GPUDevice`, where TypeScript knows it: from version 6, or with `@webgpu/types`. */
export type Device = typeof globalThis extends {
    GPUDevice: {
        prototype: infer Known;
    };
} ? Known : unknown;

// volume.d.ts
import { type Doing, type FlockSettings, type FlyerSettings, type Is, type VolumeStats, type Why } from './navigation.gen.js';
import type { Area, GoOptions, Hit, Report } from './navigation.js';
import { type DebugTarget } from './sheet.js';
import type { Input, Vec3, Vector3Tuple } from './types.js';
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
/**
 * The air or the water of a map, for one size of body. It reads the ground, obstacles and doors of its map and changes
 * with them. Water is a room whose top is its surface. Make it with {@link NavigationMap.volume}.
 */
export declare class Volume {
    #private;
    /** The best way, now. `within` is how far from a point its free place may be, in metres. */
    path(from: Vec3, to: Vec3, within?: number): Route;
    /** The same for later: it waits its turn in `map.update`, where `searched` of the volume's settings says how much is done in one step. */
    find(from: Vec3, to: Vec3, within?: number): Promise<Route>;
    /** False when something is in its way now. */
    fresh(route: Route): boolean;
    /** Whether there is a way. Much cheaper than the route. */
    reaches(from: Vec3, to: Vec3, within?: number): boolean;
    /** The nearest free place, or null. */
    nearest(point: Vec3, within?: number): Vector3Tuple | null;
    /** Straight on, for the whole body. */
    line(from: Vec3, to: Vec3): Hit;
    /** As far as walls allow, and along them. */
    slide(from: Vec3, to: Vec3): Vector3Tuple;
    /** Some place that can be reached from here, no further away than so many metres. Null without free air or water at `from`. */
    random(from: Vec3, within: number, roll?: () => number): Vector3Tuple | null;
    /** What is built, as bytes for {@link load}, so that a page does not have to build it. With an area, only that part. */
    bake(area?: Area): Uint8Array;
    /** At once, and beside what is there. */
    load(baked: Uint8Array | ArrayBuffer): Report;
    /** The same, but a few cubes in every `map.update`. */
    stream(baked: Uint8Array | ArrayBuffer): Report;
    /** Take out what was loaded there. Without an area it is everything. */
    unload(area?: Area): void;
    /** Many who fly or swim at once. */
    flock(settings?: Input<FlockSettings>): Flock;
    /** The edges of what is in the way for the middle of a body, as lines for `renderer.debug`. Call it once a frame. */
    draw(to: DebugTarget, { distance, channel }?: {
        readonly distance?: number;
        readonly channel?: string;
    }): void;
    get stats(): VolumeStats;
    /** Its flocks end with it. */
    dispose(): void;
}
/** One who flies or swims. Its places are those of the last `flock.update`. */
export declare class Flyer {
    #private;
    /** Stays the same in a save. See {@link Flock.flyer}. */
    readonly number: number;
    /** For your own data. The library never reads it, and a save does not keep it. */
    userData: unknown;
    /** False when it was removed, or a save without it was restored. */
    get alive(): boolean;
    /** The middle of its body. */
    get at(): Vector3Tuple;
    /** As it really moved, for its animation. */
    get velocity(): Vector3Tuple;
    /** As it wants to move, for a body that the game moves. */
    get wanted(): Vector3Tuple;
    /** Also up and down. */
    get facing(): Vector3Tuple;
    /** The number that you gave it. */
    get tag(): number;
    /** `standing` without a goal, `going`, `arrived`, or `stopped` when it cannot get any nearer. `why` says why. */
    get doing(): Doing;
    /** `unreachable`, `notLoaded`, or `noGround` in a place without free air or water. */
    get why(): Why;
    /** Metres to the goal. */
    get left(): number;
    /** Seconds without getting on. */
    get held(): number;
    /** Give it everything anew but its place. */
    change(options: Input<FlyerSettings>): void;
    /** Fly there. As often as you like, also in every step. */
    go(goal: Vec3, how?: GoOptions): void;
    follow(whom: Flyer, distance?: number): void;
    stop(): void;
    /** Put it there without flying. */
    place(at: Vec3): void;
    /** Where a flyer with `driven` really is. */
    moved(at: Vec3, velocity: Vec3): void;
    remove(): void;
}
/** Many who fly or swim at once: each to its own goal, in smooth curves and around each other. All of them can hover. Make it with {@link Volume.flock}. */
export declare class Flock {
    #private;
    /** Add somebody. Its radius cannot be more than that of the volume. */
    add(options: Input<FlyerSettings>): Flyer;
    /** Send many together: each to its own place around the goal, at the pace of the slowest. */
    go(flyers: readonly Flyer[], goal: Vec3, how?: GoOptions): void;
    /** Once in every step of the game, after `map.update()`. */
    update(seconds: number): void;
    /** In the order of `add`. */
    get flyers(): readonly Flyer[];
    /** By the number that a save kept. */
    flyer(number: number): Flyer | null;
    /** Bodies, ways and velocities as lines, for `renderer.debug`. Call it once a frame. */
    draw(to: DebugTarget, { distance, channel }?: {
        readonly distance?: number;
        readonly channel?: string;
    }): void;
    /** Flyers, goals and places, but not the volume. */
    save(): Uint8Array;
    /** False if the bytes are damaged, and then nothing changes. The flyers that were there before and are in the save stay the same objects. */
    restore(saved: Uint8Array): boolean;
    dispose(): void;
}
