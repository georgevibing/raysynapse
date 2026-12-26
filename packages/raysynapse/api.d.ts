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
/** A marker that the last update went past. */
export interface AnimationEvent {
    readonly name: string;
    readonly layer: string;
    readonly state: string;
    readonly clip: string;
    /** How much of the state shows, times that of the clip in it. Leave out steps with little weight. */
    readonly weight: number;
    /** Seconds into the clip. */
    readonly time: number;
    /** When in the update it was, from 0 to 1. */
    readonly at: number;
}
/** How far the clips would have carried the character in the last update, as seen from where it stood. Move first, then turn. */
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
/** One character and what it does now. Make it with {@link Graph.animator}. Each frame: set, {@link update}, {@link solve} and {@link apply}. */
export declare class Animator {
    #private;
    get graph(): Graph;
    /** Go on by another graph for the same model, for example after an edit. What has the same name keeps its value, and the pose blends over. */
    bind(graph: Graph, blendSeconds?: number): this;
    /** Set a number or a flag. It stays until you change it. */
    set(parameter: string, value: number | boolean): this;
    /** Ask for something once, such as a jump. It waits a moment for a transition that tests it. */
    trigger(parameter: string): this;
    /** Take a trigger back that nothing has answered yet. */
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
    /** Go on by this many seconds: transitions, blends and events. */
    update(seconds: number): this;
    /** Bend the limbs and turn the looks. After {@link update}, when the graph has any. */
    solve(): this;
    /** Show the pose on a copy of the model in the scene, or give it to a ragdoll. */
    apply(target: {
        pose(joints: Float32Array, weights?: Float32Array): unknown;
    }): this;
    /** Every joint in the space of the one above it: place, rotation and scale, ten numbers each. A copy. */
    get joints(): Float32Array;
    /** One for each morph target. A copy. */
    get weights(): Float32Array;
    /** Markers that the last update went past, in order: footsteps, the moment a sword hits. */
    get events(): readonly AnimationEvent[];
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
    /** Once a frame, after the subject has moved. `turn` is the look input of this frame in radians, to the right and up.
     * `others` belong in the picture too: the camera makes room for them. */
    update(subject: Vec3, turn: Vec2, seconds: number, others?: readonly Input<Body>[]): CameraState;
    /** The subject is somewhere else at once. The next update jumps there and the picture cuts. */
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
    /** Skip the rest. The camera of the game takes over. */
    stop(): void;
    /** Once a frame, also while nothing plays. */
    update(seconds: number): void;
    /** True in the one frame that reaches this moment. Start a line of speech or a door with it. */
    passed(seconds: number): boolean;
    /** The camera of this moment. Offer it while the film plays. */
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
/** How far a ray gets until something blocks the view: the distance to the hit, or `reach` when the way is free. */
export type Walls = (origin: Vector3Tuple, direction: Vector3Tuple, reach: number) => number;
/** One owner of the view. Each frame offer the cameras that want the picture, then call `step` once. The highest priority wins. */
export declare class Cameras {
    #private;
    /** How much the picture may shake and blur, from 0 to 1. Put these in the settings of your game. */
    readonly comfort: Comfort;
    /** What keeps a camera out: every object but those in `ignore`, or a function of your own, for example of a physics engine. */
    walls: 'scene' | Walls | null;
    /** Objects that `walls = 'scene'` leaves out. Add the player and what it carries. */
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
    /** Shake the picture. 1 is an explosion beside the camera and 0.3 a heavy step. It dies away within a second. */
    shake(strength: number): void;
    /** Forget the last picture. The next step cuts. */
    cut(): void;
    /** The camera on screen, also in the middle of a blend. It leaves shaking out, so aim with this one. */
    get shown(): CameraState;
    /** True while this camera has the picture. */
    live(name: string): boolean;
    /** From 0 at the start of a blend to 1 when the camera has the view for itself. */
    get progress(): number;
    /** What the last step did to the picture. */
    get changed(): 'none' | 'first' | 'cut' | 'jump' | 'guess' | 'blend';
    /** Metres that a wall has moved the camera towards its subject. */
    get pulled(): number;
    /** Metres between the camera and its subject. Fade the subject when little is left. */
    get room(): number;
    /** One line about who has the picture and why. */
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
 * Lines, boxes, words and other shapes that show what the game knows: a path, a hit, the state of a character. A shape stays
 * for one frame, for some `seconds`, or until the next fixed step. A number that cannot be drawn leaves the shape out and
 * counts in {@link stats}. Nothing is loaded or drawn until the first call.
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
    /** X, Y and Z of a place in red, green and blue. */
    axes(place: DebugPlace, size?: number, options?: DebugOptions): this;
    /** Lines on a plane, `count` cells to each side of the centre. */
    grid(centre: Vec3, { normal, cell, count }?: {
        readonly normal?: Vec3;
        readonly cell?: number;
        readonly count?: number;
    }, options?: DebugOptions): this;
    triangle(a: Vec3, b: Vec3, c: Vec3, options?: DebugOptions): this;
    /** Flat, with the corners in order and no dents. */
    polygon(corners: readonly Vec3[] | Float32Array, options?: DebugOptions): this;
    box(minimum: Vec3, maximum: Vec3, options?: DebugOptions, place?: DebugPlace): this;
    /** What a camera sees, as far as `distance` or to its end. */
    frustum(camera: Camera, distance?: number, options?: DebugOptions): this;
    /** Part of a circle around `normal`, from the direction `from` on, in radians. */
    arc(centre: Vec3, normal: Vec3, from: Vec3, angle: number, radius: number, options?: DebugOptions): this;
    circle(centre: Vec3, normal: Vec3, radius: number, options?: DebugOptions): this;
    /** A square on a plane, with the way it faces. */
    plane(centre: Vec3, normal: Vec3, size?: number, options?: DebugOptions): this;
    sphere(centre: Vec3, radius: number, options?: DebugOptions): this;
    /** Round at both ends, whose centres are `a` and `b`. */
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
    /** Around each fixed step. What the last step drew goes, and what `draw` draws stays until the next one. So nothing blinks when a frame has no step. */
    step(draw: () => void): void;
    /** Keeps the shapes as they are and takes no new ones, to fly around them. */
    get frozen(): boolean;
    set frozen(value: boolean);
    /** Off, every call returns at once and nothing is drawn. */
    get enabled(): boolean;
    set enabled(value: boolean);
    clear(): void;
    /** Switch a group on or off, also before it has a shape. */
    show(channel: string, shown?: boolean): void;
    shown(channel: string): boolean;
    get channels(): readonly DebugChannel[];
    /** Of the last picture, and what was left out. Null before the first picture that could show shapes. */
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
/** Everything a player can press, move or touch, by the name it has in saved controls. */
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
/** Multiply a turn by this while the camera is zoomed in, and a thing on the screen passes at the same pace. Both are fields of view in radians. */
export declare const zoomScale: (now: number, usual: number) => number;
/** What a player can do, and with what at first. */
export interface ActionInput {
    /** `button` is for jump and fire, `axis` for a throttle or zoom, `stick` for walking, and `look` turns a camera. @defaultValue 'button' */
    readonly type?: ActionType;
    readonly bindings: readonly Binding[];
    /** Sets can be turned on and off together. The one of actions that name none is `'game'`, and it is on from the start. */
    readonly set?: string;
    /** One press starts it and the next one ends it. Offer this for everything that is held. */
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
/** One device. Compare it with `===`, or use it as a key of a Map. It stays invalid after the device was unplugged. */
export type Device = number & {
    readonly device: unique symbol;
};
/** A device that is connected. */
export interface Connected extends DeviceInfo {
    readonly id: Device;
}
/** Something that happened. Actions answer most questions better. */
export interface Happening {
    /** `focusLost` means that the player looks at another window, and everything is let go. */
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
    /** Which control gave way. Null when one is added. */
    readonly from: Control | null;
    readonly to: Control;
    readonly before: Binding | null;
    readonly after: Binding;
    /** Actions of the same set that use the new one already. */
    readonly others: readonly Names<List>[];
}
export interface InputOptions {
    /** The picture of the game, which gets the mouse and the fingers. */
    readonly canvas: HTMLElement;
    /** The address of the `dist` folder, when your bundler or server puts `raysynapse-input.wasm` somewhere else. */
    readonly assetBase?: string | URL;
}
/** Listen to the keyboard, the mouse, gamepads and fingers. */
export declare function createDevices(options: InputOptions): Promise<Devices>;
/** The devices of a page. One is enough for every player. */
export declare class Devices {
    #private;
    /** The actions of one player. For several, make one each and share the devices out with `own`. */
    actions<const List extends ActionList>(list: List, settings?: Input<Settings>): Actions<List>;
    /** Call it once a frame, before `update` of the players. */
    poll(): void;
    /** In place of `poll`, for tests and replays that bring their own time. */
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
    /** Add a device of your own, for a test or for buttons that your page draws in its own way. */
    connect({ kind, family, name }?: {
        readonly kind?: DeviceKind;
        readonly family?: Family;
        readonly name?: string;
    }): Device;
    disconnect(device: Device): void;
    /** Say what a device does. A button is 1 or 0, and a stick has two numbers. Without a time it happened now. */
    post(device: Device, control: Control, value: number | Vec2, at?: number): void;
    /** Let go of everything. */
    focusLost(): void;
    /** Hold the mouse for a camera that turns with it. The browser does so at the next click. Escape or another window ends it at any time, so show your menu when `captured` turns false. */
    capture(on: boolean): void;
    get captured(): boolean;
    /** Where the pointer is, in pixels from the left and the top of the picture. Null while it is held or elsewhere. */
    get pointer(): Vector2Tuple | null;
    /** The fingers and pens on the picture. */
    get contacts(): readonly Contact[];
    /** Effects add up to the strongest. They stop by themselves, and when the player looks at another window. */
    rumble(device: Device, effect: Input<Rumble>): void;
    stopRumble(): void;
    /** The device whose button or key went down since the last frame. Let a new player join with it. */
    get pressed(): Device | null;
    /** Write down all that happens, as text: for a test, a demo or a report of a mistake. Keys that no action uses are left out. */
    record(on: boolean): void;
    get recording(): string;
    /** Play a recording back. The real devices are not heard until it ends. False when the text is none. */
    play(recording: string): boolean;
    /** End it. */
    stop(): void;
    get playing(): boolean;
    /** The real device whose button went down while a recording plays. End a demo with `stop`. */
    get interrupted(): Device | null;
    /** What the player's own keyboard shows on this key, as far as the browser tells. `KeyW` is "Z" in France. */
    label(key: Key): string;
    /** Stop listening to the page. The actions end with it. */
    dispose(): void;
}
/** The actions of one player at one moment. */
export declare class State<List extends ActionList = any> {
    #private;
    /** It went down since the last update. */
    pressed(action: Of<List, 'button'>): boolean;
    /** How often. A slow frame can hold two. */
    presses(action: Of<List, 'button'>): number;
    /** It is held, or was for a moment since the last update. */
    down(action: Of<List, 'button'>): boolean;
    /** The player let go. */
    released(action: Of<List, 'button'>): boolean;
    /** It ended without the player: a menu opened or the gamepad is gone. */
    cancelled(action: Of<List, 'button'>): boolean;
    /** Seconds. 0 when it is up. */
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
    /** True once for a press up to `seconds` ago. Ask while the character can jump, and a jump that was pressed just before landing still counts. */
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
/** The actions of one player. The questions are answered for the last `update`. For a function of your own write `Actions<typeof list>`, or `Actions` for any list. */
export declare class Actions<List extends ActionList = any> extends State<List> {
    #private;
    /** Once a frame, after `devices.poll()`. */
    update(): void;
    /** For a game that moves in steps of the same length: call it for each step and ask what it returns. Every press reaches exactly one step, at any frame rate. */
    step(seconds: number): State<List>;
    /** A set that is turned on later is asked first. What it uses, the sets below it do not see. With `only` they see nothing at all, as under a menu. */
    enable(set: SetOf<List>, only?: boolean): void;
    disable(set: SetOf<List>): void;
    enabled(set: SetOf<List>): boolean;
    /** The actions as they are now, with the controls that the player chose. */
    get list(): Readonly<Record<Names<List>, Required<ActionInput>>>;
    /** What the player can tune. To change one, write `player.settings = { ...player.settings, invertLookY: true }`. What you leave out goes back to its default. */
    get settings(): Settings;
    set settings(settings: Input<Settings>);
    /** Whether one press starts an action and the next one ends it. */
    toggle(action: Of<List, 'button'>, on: boolean): void;
    /** Questions about actions that are not there or of another type, each once. */
    get problems(): readonly string[];
    /** What the player used last. Show the buttons of this one. */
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
    /** The control that the player chose, once. Look at `others`, ask the player and call `bind`. */
    heard(): Change<List> | null;
    /** Take what `heard` gave. The others get the control that became free, or with `share` both use the new one. False when the action has changed since. */
    bind(change: Change<List>, share?: boolean): boolean;
    /** Set all controls of an action. */
    bind(action: Names<List>, bindings: readonly Binding[]): boolean;
    /** Go back to what the game made: one action, or all controls and toggles. The settings stay. */
    reset(action?: Names<List>): void;
    /** Actions that this source cannot reach. */
    without(source: Source): readonly Names<List>[];
    /** The player's changes and settings as text, for example for `localStorage`. */
    save(): string;
    /** Start from what the game made and take these changes. Returns what could not be used. When the text is no saved controls, nothing changes. */
    load(saved: string): readonly string[];
    /** On the gamepad that the player uses, as strong as the settings allow. */
    rumble(effect: Input<Rumble>): void;
    /** For several players. The first call limits this one to the devices that it owns. */
    own(device: Device): void;
    disown(device: Device): void;
    /** For a player who leaves. */
    dispose(): void;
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
/** Something that the map gave out. The number stays the same when the same calls build the map again, so a save can keep it: `{ type, number, map: map.id }`. */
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
/** What this walker may do and likes. */
export interface Walker extends Input<Who> {
    /** Of a metre on each kind of ground, from kind 0 on. 2 is avoided, and `Infinity` is not entered. What the list leaves out costs 1. */
    readonly price?: readonly number[];
}
/** A place on the ground. */
export interface Spot {
    readonly at: Vector3Tuple;
    /** For the calls that take a spot. Only until the ground there changes or moves. */
    readonly polygon: number;
    readonly kind: number;
    /** One has to crouch there. */
    readonly low: boolean;
    /** Null on ground that stays. */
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
    /** Put triangles into the ground. They are copied. With a place that has a `scale`, such as a copy from `renderer.spawn`, they are scaled too. */
    add(mesh: Mesh, place?: PlaceOn & {
        readonly scale?: Vec3 | number;
    }): Ground;
    /** Take ground, an obstacle, a zone, a door, a link or a platform with all that is on it away again. */
    remove(handle: Handle<HandleType>): void;
    /** Once in every step of the game: new ground, obstacles and the answers of `find` appear here and nowhere else. */
    update(): void;
    /** Build everything that waits, now. For loading. */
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
    /** False if ground that the map knows of is missing around this place. */
    loaded(point: Vec3, side?: number): boolean;
    /** Regions of about `side` metres and the ways between them, for {@link loadOverview}. Make it while the whole world is there. */
    bakeOverview(side?: number, who?: Walker): Uint8Array;
    /** With it the map knows of ground that is not loaded, and paths over it say `notLoaded`. Without it, it knows only what it had once. */
    loadOverview(baked: Uint8Array | ArrayBuffer): Report;
    /** Nobody walks there, and in the room of a body around it. With `saved` false it is left out of `save`, for what the game puts there again by itself after a load. */
    block(shape: Shape, place?: PlaceOn, saved?: boolean): Obstacle;
    /** Make the ground there another kind, such as mud. */
    mark(shape: Shape, kind: number, place?: PlaceOn): Zone;
    /** A door is shut at first. `keys` are bits: whoever has one of them in {@link Who.keys} goes through anyway. */
    door(shape: Shape, place?: PlaceOn, keys?: number): Door;
    /** A way that is no ground: a jump, a ladder, a lift. */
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
    /** The same for later: it waits its turn in `update`, where `searched` of the map's settings says how much is done in one step. */
    find(from: Vec3, to: Vec3, who?: Walker, reach?: Input<Reach>): Promise<Path>;
    /** False when something on the way of a path has changed since. */
    fresh(path: Path, who?: Walker): boolean;
    /** Whether there is a way. Much cheaper than the path. */
    reaches(from: Vec3, to: Vec3, who?: Walker, reach?: Input<Reach>): boolean;
    /** Straight on over the ground, up to the first wall. */
    line(from: Spot, to: Vec3, who?: Walker): Hit;
    /** The nearest wall. */
    wall(at: Spot, within: number, who?: Walker): Hit;
    /** Move over the ground as far as walls allow, and along them. */
    slide(from: Spot, to: Vec3, who?: Walker): Spot;
    /** Some place, and everywhere is equally likely. Null when there is no ground. */
    random(roll?: () => number, who?: Walker): Spot | null;
    /** Some place that it can get to from here, no further away than so many metres. For who wanders about or patrols. Null without ground at `from`. */
    randomNear(from: Vec3, within: number, roll?: () => number, who?: Walker): Spot | null;
    /** Many who walk at once. */
    crowd(settings?: Input<CrowdSettings>): Crowd;
    /** Its air or water, for those who fly or swim. `finish` and `update` build it from what `add` brings, and keep it as the map is. */
    volume(settings: Input<VolumeSettings>): Volume;
    /** The ground and its edges, doors, links and obstacles as lines, for `renderer.debug`. What waits to be built is red. Call it once a frame. */
    draw(to: DebugTarget, options?: PictureOptions): void;
    get stats(): Stats;
    /** What went wrong while the game played, each once, in words. The console has them too. */
    get problems(): readonly string[];
    /** Its crowds and volumes end with it. */
    dispose(): void;
}
/** One who walks. Its places are those of the last `crowd.update`. */
export declare class Agent {
    #private;
    /** Stays the same in a save. See {@link Crowd.agent}. */
    readonly number: number;
    /** For your own data. The library never reads it, and a save does not keep it. */
    userData: unknown;
    /** False when it was removed, or a save without it was restored. */
    get alive(): boolean;
    /** On the ground. */
    get at(): Vector3Tuple;
    /** As it really moved, for its animation. */
    get velocity(): Vector3Tuple;
    /** As it wants to move, for a body that the game moves. */
    get wanted(): Vector3Tuple;
    get facing(): Vector3Tuple;
    /** The number that you gave it. */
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
    /** Seconds without getting on, for example in a queue. */
    get held(): number;
    /** The platform that it moves with, or null. `velocity` is as seen from there. */
    get on(): Platform | null;
    /** It is under a low ceiling, or will be in a moment. For the crouch of a body or an animation. */
    get crouched(): boolean;
    /** Give it everything anew but its place. */
    change(options: AgentOptions): void;
    /** Walk there. */
    go(goal: Vec3, how?: GoOptions): void;
    follow(whom: Agent, distance?: number): void;
    stop(): void;
    /** Put it there without walking. */
    place(at: Vec3): void;
    /** Where an agent with `driven` really is. */
    moved(at: Vec3, velocity: Vec3): void;
    /** It is at the other end of its link. For agents without `crosses`. */
    finish(): void;
    /** It fell off its link, or turned back. */
    abort(at: Vec3): void;
    remove(): void;
}
/** Many who walk at once: each to its own goal, around each other, through doors and over links. Make it with {@link NavigationMap.crowd}. */
export declare class Crowd {
    #private;
    /** Add somebody. `who.body` says which body of the map it has, and its radius cannot be more than that one's. */
    add(options: AgentOptions): Agent;
    /** Send many together: each to its own place around the goal, at the pace of the slowest. */
    go(agents: readonly Agent[], goal: Vec3, how?: GoOptions): void;
    /** Once in every step of the game, after `map.update()`. */
    update(seconds: number): void;
    /** Who is near to this place, such as the camera, is moved with most care. */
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
    /** Who has begun to cross a link or to jump in the last update. */
    get crossings(): readonly Crossing[];
    /** How many stand in front of a link, on both sides. Then a lift can come. */
    waiting(link: Link): number;
    /** Agents, goals and places, but not the map. */
    save(): Uint8Array;
    /** False if the bytes are damaged, and then nothing changes. The agents that were there before and are in the save stay the same objects. */
    restore(saved: Uint8Array): boolean;
    dispose(): void;
}

// objects.d.ts
import { Quaternion, Vector3 } from './math.js';
import type { LightSettings, Material } from './options.gen.js';
import { type ImageSource } from './images.js';
import { type Pose } from './pose.js';
import type { Box, Quat, Vec3, Vec4, Vector3Tuple, Vector4Tuple } from './types.js';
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
    /** Clip to start with. */
    readonly play?: string | number;
}
/** Which picture of a material: its colour, its normal map, occlusion, roughness and metal in red, green and blue, or what light does below its skin: scatter in red and thickness in green. */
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
     * Let light through the thin parts of a material that scatters light, such as the ears of a face. Set
     * `lobes.scatter` first. `most` is the thickest that counts, in metres, and `size` the pixels of the map.
     * Takes about a second, so call it while the scene loads. Its texture coordinates must not overlap.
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
    /** The box around the model. An animated one is measured in a clip, at a time in seconds: its first clip by default. */
    bounds(clip?: string | number, seconds?: number): Box | null;
    /** Use the clips of another model with the same joints. Scale changes how far they travel. */
    shareClips(library: Model, scale?: number): void;
    /** Prepare the soft shade that `renderer.bodyShadeDistance` draws around characters. False when the model has no limbs. */
    fitBodyShade(most?: number): boolean;
    /** Every triangle of a model that is not animated, nine numbers each, in its own space. For `map.add` of `raysynapse/navigation` and for `raysynapse/physics`. */
    triangles(): Float32Array;
    /** The joints, clips and limbs of an animated model as bytes, for a ragdoll of `raysynapse/physics` or an animator of `raysynapse/animation`. Those ask for it by themselves. */
    skeleton(): Uint8Array;
    /** Move vertices of a model made with `createMesh` or `createShape`. Three numbers each, from vertex `first`. What is left out stays as it was made. */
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
    /** For your own data. The library never reads it. */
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
    /** Move without a trail, for example to a new level. Motion blur and image history start again. */
    teleport(position?: Vec3): this;
    /** Multiplies the colour, in linear light. */
    get tint(): Vector3Tuple;
    set tint(value: Vec3);
    /** Light that it gives off, in linear light. */
    get glow(): Vector3Tuple;
    set glow(value: Vec3);
    /** Light layers it is in, one bit for each of 16. A light reaches it when their `layers` share a bit. 1 by default, the first layer. */
    get layers(): number;
    set layers(value: number);
    /** Whether `renderer.pick` and `renderer.raycast` can find it. Set it to false for the player, to ask what stands behind them. */
    get pickable(): boolean;
    set pickable(value: boolean);
    /** Which entry of `renderer.effects.outlines` it shows, counted from 1. 0 is none. */
    get outline(): number;
    set outline(value: number);
    /** Opens where it hides one of `renderer.effects.cutaways` from the camera, such as a roof above a hero. Its shadow stays whole. */
    get cutaway(): boolean;
    set cutaway(value: boolean);
    /** Whether rain wets it and snow lies on it with `renderer.effects.weather`. Roofs keep them off by themselves. Set false for somebody indoors and for water. */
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
    /** Take it out of the scene. Using it afterwards throws an error with the code `removed`. */
    remove(): void;
}
/** A lamp. A light with `outer` above 0 is a spot light, and `direction` is where it points. */
export type Light = LightSettings & {
    /** Switch it off for good. */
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
/** What everything that draws takes. */
export interface DrawOptions {
    /** A picture with a clear ground. Without one it is a soft round dot, and for a trail a line with soft edges. */
    readonly picture?: ImageSource;
    /** Times the colour, for what glows. Above 1 it also blooms. @defaultValue 1 */
    readonly brightness?: number;
}
/** What everything that draws sprites takes. */
export interface SpriteOptions extends DrawOptions {
    /** Metres from the eye in which sprites fade out, so that none fills the picture. @defaultValue 0 */
    readonly nearFade?: number;
    /** The most that draw at a time. With more the nearest ones draw. */
    readonly capacity?: number;
}
/** What {@link Particles.field} takes. */
export interface FieldOptions extends Input<FieldSettings>, SpriteOptions {
    /** The middle of the box that they fill. Null follows the camera. @defaultValue null */
    readonly anchor?: Vec3 | null;
    /** Boxes that stay dry, at most 64. Cover the whole room and not only its roof. */
    readonly shelters?: readonly Input<Shelter>[];
}
/** What {@link Particles.plume} takes. It needs at least one key. */
export interface PlumeOptions extends Input<PlumeSettings>, SpriteOptions {
}
/** Triangles that particles bounce off. */
export interface ColliderOptions {
    /** How much of the speed towards the surface comes back, from 0 to 1. @defaultValue 0 */
    readonly restitution?: number;
    /** How much of the speed along it is lost with each touch, from 0 to 1. @defaultValue 0 */
    readonly friction?: number;
}
/** What {@link Particles.effect} takes. */
export interface EffectOptions extends Input<EmitterSettings>, SpriteOptions {
    readonly look?: Input<Look>;
    /** How size and colour change over a life, at most 16 keys. */
    readonly curve?: readonly Input<LifetimeKey>[];
    /** What a particle leaves when it touches something or dies, then what those leave, at most eight deep. */
    readonly chain?: readonly Input<Child>[];
    /** How many emitters play at a time, at most 1024. @defaultValue 16 */
    readonly emitters?: number;
    /** How many touches and deaths {@link Effect.events} can hold for each sixtieth of a second. Above 0 it notes them. By default 0, or 256 with a chain. */
    readonly events?: number;
    /** The most triangles that {@link Effect.collide} takes, up to 65536. @defaultValue 0 */
    readonly triangles?: number;
}
/** Where particles come out: a point, a line, or the side of a cylinder around one. */
export type Source = Vec3 | {
    readonly from: Vec3;
    readonly to: Vec3;
    readonly radius?: number;
};
/** What {@link Effect.play} takes besides the place. */
export interface EmitterStart {
    /** The same one gives the same particles. @defaultValue 1 */
    readonly seed?: number;
    /** In m/s. It counts for particles with `drag`. */
    readonly wind?: Vec3;
    /** @defaultValue true */
    readonly enabled?: boolean;
}
/** A touch or a death in the last update. */
export interface ParticleEvent {
    readonly trigger: Trigger;
    /** The one it came from, or null for {@link Effect.burst}. */
    readonly emitter: Emitter | null;
    /** 0 for a particle of the emitter, 1 for what those leave, and so on. */
    readonly depth: number;
    readonly position: Vector3Tuple;
    /** Of the surface. Zero for a death. */
    readonly normal: Vector3Tuple;
    /** In m/s, before it bounced. */
    readonly velocity: Vector3Tuple;
    /** Which triangle of {@link Effect.collide}, or -1. */
    readonly triangle: number;
}
/** What {@link Particles.trail} takes. */
export interface TrailOptions extends Input<TrailSettings>, DrawOptions {
    /** Points it keeps. The oldest goes first. @defaultValue 256 */
    readonly capacity?: number;
}
/** What {@link Particles.decal} takes. */
export interface DecalOptions extends Input<DecalSpec> {
    /** A place on the surface, such as `hit.position` of a raycast. */
    readonly position: Vec3;
    /** Away from the surface, such as `hit.normal`. */
    readonly normal: Vec3;
    /** Width, height and depth of the box around it, in metres. What lies in the box takes the mark. @defaultValue [0.5, 0.5, 0.25] */
    readonly size?: Vec3;
    /** Which way is up in the picture. @defaultValue [0, 1, 0] */
    readonly up?: Vec3;
    /** Turns the picture, in radians. @defaultValue 0 */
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
    /** Stop all of them where they are. */
    paused: boolean;
    /** Seconds that {@link update} has counted. Fields and plumes depend on nothing else, so setting it goes back and forth. Clear trails first. */
    get time(): number;
    set time(value: number);
    /** Everything that draws. */
    get all(): readonly Drawn[];
    /** Rain, snow, dust or pollen: particles that fill a box around the camera or a place, and stay where they are when it moves. */
    field({ picture, brightness, nearFade, capacity, anchor, shelters, ...settings }: FieldOptions): Promise<Field>;
    /** Flames, embers, smoke or steam that rise from a disc. */
    plume({ picture, brightness, nearFade, capacity, ...settings }: PlumeOptions): Promise<Plume>;
    /** Particles that fly on their own, bounce and leave others: sparks, debris, splashes. Play it in as many places as you like. */
    effect({ picture, brightness, capacity, ...settings }: EffectOptions): Promise<Effect>;
    /** A ribbon behind something that moves. */
    trail({ picture, brightness, capacity, ...settings }?: TrailOptions): Promise<Trail>;
    /**
     * The part of a surface that a mark covers, such as a bullet hole or a poster, as a mesh in the scene:
     * `renderer.spawn(renderer.createMesh({ ...particles.decal(wall, { position, normal }), material: { blend: true } }))`.
     * `on` is a copy that does not move, or triangles in the scene with nine numbers each. Null when the box touches nothing.
     */
    decal(on: SceneObject | Float32Array, { position, normal, size, up, roll, ...spec }: DecalOptions): MeshInput | null;
    /** Move everything on and draw it for the camera of the renderer. Call it once a frame, after the camera moved. */
    update(seconds: number): void;
    /** Remove all of them. */
    clear(): void;
}
/** What fields, plumes, effects and trails have in common. */
export declare abstract class Drawn {
    #private;
    /** False after {@link remove}, or when the renderer is gone. */
    get alive(): boolean;
    /** Hidden ones cost nothing to draw. An effect goes on with its flight. */
    get visible(): boolean;
    set visible(value: boolean);
    /** Times the colour. */
    get brightness(): number;
    set brightness(value: number);
    /** Sprites, or pieces of a trail, that the last update drew. */
    get drawn(): number;
    /** Sprites that had no room in the last update. Raise `capacity` when it is above 0. */
    get dropped(): number;
    /** Take it out of the scene. */
    remove(): void;
}
/** Rain, snow or dust. Make it with {@link Particles.field}. */
export declare class Field extends Drawn {
    #private;
    /** Change them at any time. Raise and lower `density` for more and less: the particles that stay keep their places. */
    readonly settings: FieldSettings;
    /** The middle of the box. Null follows the camera. */
    anchor: Vec3 | null;
    nearFade: number;
    /** Boxes that stay dry, at most 64, in place of those before. */
    shelter(boxes: readonly Input<Shelter>[]): void;
}
/** Flames, embers, smoke or steam. Make it with {@link Particles.plume}. */
export declare class Plume extends Drawn {
    #private;
    /** Change them at any time. Moving `origin` moves all of its particles. */
    readonly settings: PlumeSettings;
    nearFade: number;
    /** Where the light of the last update is, and how much of it from 0 to 1. For a lamp that flickers with the flame. */
    get glow(): {
        readonly position: Vector3Tuple;
        readonly intensity: number;
    };
}
/** Sparks, debris or splashes. Make it with {@link Particles.effect}, then {@link play} it or let it {@link burst}. */
export declare class Effect extends Drawn {
    #private;
    nearFade: number;
    /** Let particles come out of a point, a line or a cylinder, or of up to 16 of them in turn. */
    play(at: Source | readonly Source[], { seed, wind, enabled }?: EmitterStart): Emitter;
    /** Let some out at once at a place. Returns how many had room. Without an emitter they leave nothing behind. */
    burst(at: Vec3, count: number, { seed, wind }?: Omit<EmitterStart, 'enabled'>): number;
    /** Triangles in the scene that its particles bounce off, nine numbers each, in place of those before. Set `triangles` of the effect first. */
    collide(triangles: Float32Array, { restitution, friction }?: ColliderOptions): void;
    /** Touches and deaths of the last update, in order. Set `events` of the effect first. */
    get events(): readonly ParticleEvent[];
    /** How many fly now, how many emitters play, how many had no room since the start, and its memory in bytes. */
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
    /** False when it was stopped and its last particle is gone. */
    get alive(): boolean;
    /** New particles come out there. Those that fly go on. */
    move(at: Source | readonly Source[]): void;
    /** In m/s. It counts for particles with `drag`. */
    get wind(): Vector3Tuple;
    set wind(value: Vec3);
    /** Whether new ones come out. */
    get enabled(): boolean;
    set enabled(value: boolean);
    /** Holds its particles in the air. */
    get paused(): boolean;
    set paused(value: boolean);
    /** Let some out at once. Returns how many had room. */
    burst(count: number): number;
    /** Begin again as it was played, without its particles. */
    restart(): void;
    /** No new ones. Those that fly finish their lives, or go at once with `now`. */
    stop({ now }?: {
        readonly now?: boolean;
    }): void;
}
/** A ribbon behind something that moves. Make it with {@link Particles.trail}. */
export declare class Trail extends Drawn {
    #private;
    /** Change them at any time. */
    readonly settings: TrailSettings;
    /** Add the next point, once a frame. `width` is in metres. With `cut` nothing joins it to the point before, for a jump. */
    push(position: Vec3, { width, color, cut }?: {
        readonly width?: number;
        readonly color?: Vec4;
        readonly cut?: boolean;
    }): void;
    /** Forget every point. */
    clear(): void;
    /** Points it has now. */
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
/** What something is made of. The name `default` is what a body has that says nothing. */
export interface MaterialOptions extends Input<Material> {
    readonly name: string;
    /** The number that a save of the world keeps, from 1 to 4095. Without one it is the place in the list, so new ones go to the end. */
    readonly id?: number;
}
/** A group of bodies. Two layers pass through each other when either one ignores the other. The name `default` is that of a body that says nothing. */
export interface LayerOptions extends Input<Layer> {
    readonly name: string;
    readonly ignores?: readonly string[];
    /** The number that a save of the world keeps, from 1 to 31. Without one it is the place in the list, so new ones go to the end. */
    readonly id?: number;
}
/** What {@link createWorld} takes. */
export interface WorldOptions extends Input<Settings> {
    readonly materials?: readonly MaterialOptions[];
    readonly layers?: readonly LayerOptions[];
    /** The address of the `dist` folder, when your bundler or server puts `raysynapse-physics.wasm` somewhere else. */
    readonly assetBase?: string | URL;
}
/** Where something is. A copy from `renderer.spawn` is one. */
export interface Place {
    readonly position?: Vec3;
    readonly rotation?: Quat;
}
/** Three numbers a point, such as `model.triangles()`. */
export type Points = Float32Array | readonly number[];
/** What every shape can have. */
export interface ShapeOptions {
    /** What it is made of. Without one it is what the body says. */
    readonly material?: string;
    /** Balls, capsules and cylinders keep their round sides, so they take only scales that do. */
    readonly scale?: Vec3 | number;
    /** Where its middle is in the body, and how it is turned there. */
    readonly position?: Vec3;
    readonly rotation?: Quat;
    /** Where the centre of its weight is. Low for a ship, in the head for a hammer. */
    readonly balance?: Vec3;
}
/**
 * What a body is made of, in metres. Make one that many bodies share, or that takes work, once with {@link World.shape}.
 * - `{ box: [width, height, depth] }`. One of more than 500 metres is ground: a mesh, which stands and never falls
 * - `{ ball: radius }`
 * - `{ capsule: { height, radius } }`: upright, with its round ends in `height`
 * - `{ height, radius }`: an upright cylinder
 * - `{ hull: points }`: the tightest wrapping without dents. For models that fall
 * - `{ mesh: points }`: exactly these triangles, three points each or with `indices`, anticlockwise from the front. For levels. It stands, or the game moves it, but it never falls
 * - `{ heights, columns, rows, spacing }`: ground from a grid of heights, along x and then along z. The first one is at x and z 0. NaN is a hole
 * - `{ parts: [...] }`: several shapes as one, each with its `position` and `rotation`. A table is a box on four boxes
 * - `{ shape }`: one that is there, with other options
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
/** How a body begins. */
export interface BodyOptions extends Input<BodySettings>, Place {
}
/** What a question asks. By default everything but triggers. */
export interface Question extends Input<Filter> {
    /** The one who asks. */
    readonly ignore?: Body | null;
}
/** What a ray or a sweep met. */
export interface Hit {
    readonly body: Body;
    /** The number that you gave the body. */
    readonly tag: number;
    /** Along the way, in metres. */
    readonly distance: number;
    readonly at: Vector3Tuple;
    /** Of the surface, facing the one who asks. */
    readonly normal: Vector3Tuple;
    readonly material: string;
    /** Of a shape with `parts`, in the order of its list. */
    readonly part: number;
}
/** Two bodies touched. */
export interface Contact {
    /**
     * - `began`: they touch since the last update
     * - `hit`: they touched before and came together faster than 1 metre a second, as the other edge of a crate that lands
     * - `ended`: they came apart. Only the bodies and tags count then
     */
    readonly type: 'began' | 'hit' | 'ended';
    readonly a: Body;
    readonly b: Body;
    readonly tagA: number;
    readonly tagB: number;
    readonly materialA: string;
    readonly materialB: string;
    readonly at: Vector3Tuple;
    /** The way from a to b. */
    readonly normal: Vector3Tuple;
    /** How fast they came together, in metres a second. */
    readonly speed: number;
    /** How fast one moved along the other. */
    readonly slide: number;
    /** How hard, in newton seconds: 10 kg that stop from 3 m/s make 30. */
    readonly impulse: number;
}
/** Somebody went into a trigger, or left it. */
export interface Visit {
    readonly trigger: Body;
    readonly body: Body;
    readonly entered: boolean;
}
/** A body that moved since the last update, and where it is now. */
export interface Moved extends Pose {
    readonly body: Body;
    /** `place` put it there, so nothing should blur or slide on the way. */
    readonly placed: boolean;
}
/**
 * The joints by name.
 * - `weld`: stiff
 * - `pin`: turns freely around a point
 * - `hinge`: a door, a wheel, a lever
 * - `slider`: a drawer, a lift, a piston
 * - `rope`: holds two points at a distance
 * - `limb`: a shoulder, a neck
 */
export interface Joints {
    weld: Record<never, never>;
    pin: Pin;
    hinge: Hinge;
    slider: Slider;
    rope: Rope;
    limb: Limb;
}
/** What a character stands on. */
export interface Ground {
    readonly body: Body;
    readonly at: Vector3Tuple;
    readonly normal: Vector3Tuple;
    readonly material: string; /** Too steep to stand on. */
    readonly steep: boolean;
}
/** A wheel of a vehicle as it is now. */
export interface WheelState extends Pose {
    /** Something is below it. */
    readonly touches: boolean;
    /** There. */
    readonly at: Vector3Tuple;
    readonly normal: Vector3Tuple;
    readonly ground: Body | null;
    /** Of the ground, for sound and dust. */
    readonly material: string;
    /** How much it spins or locks: 0 rolls, 1 slides. Tracks have none. */
    readonly slip: number;
    /** Radians between where it points and where it goes. */
    readonly slide: number;
    /** Newtons it carries. */
    readonly load: number;
    /** Radians a second. */
    readonly spin: number;
}
/** One piece of a thing that breaks, at its place in the thing. */
export interface Piece extends Place {
    readonly shape: ShapeInput;
    /** Fixed to the world. When none is, a thing that stands is held where it touches what stands. */
    readonly held?: boolean;
}
/** Two pieces that hold each other. */
export interface Bond {
    readonly a: number;
    readonly b: number; /** In the thing. */
    readonly at: Vector3Tuple; /** A factor. */
    readonly strength: number;
}
/** Something broke since the last update. */
export interface Broke {
    readonly thing: Thing;
    /** Of its body. */
    readonly tag: number;
    /** Of its body, not of the shapes of its pieces. */
    readonly material: string;
    readonly at: Vector3Tuple;
    /** The blow in newton seconds. 0 when it broke under its own weight. */
    readonly impulse: number;
    /** That came loose. */
    readonly pieces: number;
    /** It was whole until now. */
    readonly first: boolean;
}
/** Somebody who walks. */
export interface CharacterOptions extends Input<CharacterSettings> {
    /** Of the feet. */
    readonly position?: Vec3;
}
export interface WaterOptions extends Input<WaterSettings> {
    /** How far the surface is above the top at this place and time. Draw the same waves at {@link Water.seconds}. It runs often in each step and must give the same answer for the same question. */
    readonly waves?: (x: number, z: number, seconds: number) => number;
}
/** A body went through the surface since the last update. */
export interface Splash {
    readonly body: Body;
    readonly tag: number;
    readonly at: Vector3Tuple; /** Metres a second towards the surface. */
    readonly speed: number; /** Or it came out. */
    readonly entered: boolean;
}
/** What {@link World.draw} shows, and how. */
export interface PictureOptions extends Input<Picture> {
    /** In white, with what it is and what it does in words. */
    readonly chosen?: Body | null;
    /** The group of `renderer.debug` that it is in. @defaultValue 'physics' */
    readonly channel?: string;
}
/** What this module reads and writes of an object in the scene. A copy from `renderer.spawn` is one. */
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
    /** The body of its character. The limbs pass through it. */
    readonly owner?: Body | null;
    /** From {@link World.ragdollParts}, when you changed them. */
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
    /** Meshes and heights are surfaces without an inside. They stand, or the game moves them, but they never fall. */
    get solid(): boolean;
    /** Cubic metres. 0 for a surface. */
    get volume(): number;
    /** Of a mesh or of heights, or 0. */
    get triangles(): number;
    /** The box around it, from the origin of the body. */
    get minimum(): Vector3Tuple;
    get maximum(): Vector3Tuple;
    /** Balls, capsules and cylinders keep their round sides, so they take only scales that do. */
    scaled(scale: Vec3 | number): Shape;
    moved(by: Place): Shape;
    /** With the centre of its weight there. Low for a ship, in the head for a hammer. */
    balanced(centre: Vec3): Shape;
    /** Free it now. Bodies that have it keep it. Without this it goes when your code no longer holds it. */
    dispose(): void;
}
/** Something in the world: it falls, stands, or goes where the game says. Make it with {@link World.add}. */
export declare class Body {
    #private;
    /** Stays the same in a save. See {@link World.body}. */
    readonly key: number;
    /** For your own data. The library never reads it, and a save does not keep it. */
    userData: unknown;
    /** False after it was removed. Then its calls return false and do nothing. A load can bring it back. */
    get alive(): boolean;
    /** Where to draw it, between the last two steps. */
    get position(): Vector3Tuple;
    get rotation(): Vector4Tuple;
    /** Where it was in the last step. */
    get exact(): Pose;
    /** Metres a second. */
    get velocity(): Vector3Tuple;
    set velocity(value: Vec3);
    /** Radians a second around each axis. */
    get spin(): Vector3Tuple;
    set spin(value: Vec3);
    /** Of a point of it, given in the world. */
    velocityAt(point: Vec3): Vector3Tuple;
    /** Of its mass, in the world. */
    get centre(): Vector3Tuple;
    /** Kilograms. 0 for a body that does not fall. */
    get mass(): number;
    /** The number that you gave it. */
    get tag(): number;
    /** False while it rests. */
    get awake(): boolean;
    get motion(): Motion;
    set motion(value: Motion);
    /** Null when it is gone. */
    get shape(): Shape | null;
    set shape(value: ShapeInput);
    /** Put it there at once. It hits nothing on the way. What the place leaves out stays. */
    place(place: Place): boolean;
    /** Move a driven body there within the next step. It pushes what is in the way and carries who stands on it. */
    drive(place: Place): boolean;
    /** Newton seconds, at once: a kick, an explosion. On its centre, or on a point in the world. */
    push(impulse: Vec3, at?: Vec3): boolean;
    /** Newtons, during the next step. Call it before each one: wind, a rocket. */
    force(newtons: Vec3, at?: Vec3): boolean;
    /** Newton metres, during the next step. */
    torque(newtonMetres: Vec3): boolean;
    /** Factor of the gravity for it. 0 floats. */
    gravity(factor: number): boolean;
    layer(name: string): boolean;
    material(name: string): boolean;
    /** The speed of its surface, for conveyor belts. */
    belt(velocity: Vec3): boolean;
    wake(): boolean;
    sleep(): boolean;
    /** Pass through another body, or no longer: a grenade and the one who throws it. Each `true` needs a `false`. A joint does it by itself. */
    ignore(other: Body, on?: boolean): boolean;
    /** Who is in this trigger now. */
    inside(): Body[];
    /** Who touches it now. */
    touching(): Body[];
    /** Take it out of the world, with its joints. What lay on it wakes up. */
    remove(): boolean;
}
/** Two bodies that hang together, or one that hangs on the world. Make it with {@link World.join}. */
export declare class Joint {
    #private;
    /** Stays the same in a save. See {@link World.joint}. */
    readonly key: number;
    /** For your own data. The library never reads it, and a save does not keep it. */
    userData: unknown;
    /** False after it broke or was removed. */
    get alive(): boolean;
    /** The number that you gave it. */
    get tag(): number;
    /** Of a hinge in radians, of a slider in metres, from where it was made. */
    get value(): number;
    /** Turn a hinge or move a slider with this speed, with at most this torque or force. 0 of it lets go. */
    motor(speed: number, most: number): boolean;
    /** Go to a value and stay there, as a spring does. For a limb it is a rotation of `b` as `a` sees it. With `most` 0 it lets go. */
    aim(value: number | Quat, most: number, spring?: Input<Spring>): boolean;
    remove(): boolean;
}
/** All that moves in a world and how, at one moment. Make it with {@link World.save}. */
export declare class Save {
    #private;
    /** For a file. The same bytes as a C++ game writes. Shapes are not in them. */
    bytes(): Uint8Array;
}
/**
 * Bodies that fall, roll, stack and hit each other. Metres, kilograms, seconds and radians, with y up. The world moves in
 * steps of one length, whatever the frame rate is, and places to draw are in between. Make it with {@link createWorld}.
 */
export declare class World {
    #private;
    /** Seconds of one step. */
    readonly tick: number;
    /** A shape to use for many bodies, or to look at. Hulls and meshes take some time to make. */
    shape(shape: ShapeInput): Shape;
    add(shape: ShapeInput, options?: BodyOptions): Body;
    /** Many at once, for a part of a level. Faster than one by one, and questions stay fast afterwards. When one is wrong or there is no room, none is added. */
    addAll(bodies: readonly (BodyOptions & {
        readonly shape: ShapeInput;
    })[]): Body[];
    /** Returns how many of them were there. */
    removeAll(bodies: readonly Body[]): number;
    /** All of them. After a load, their tags say who is who. */
    get bodies(): Body[];
    /** By the key that a save of yours kept. */
    body(key: number): Body;
    joint(key: number): Joint;
    /** All in this box. */
    wake(minimum: Vec3, maximum: Vec3): void;
    /**
     * Push everything within `radius` away. In the middle it gives `impulse` newton seconds to each square metre that faces
     * it, so a pebble does not fly faster than a crate for being small. Returns how many bodies it moved.
     */
    blast(at: Vec3, radius: number, impulse: number, question?: Question): number;
    get gravity(): Vector3Tuple;
    set gravity(value: Vec3);
    /**
     * Move everything there is by so much, at once and without a trace. Places get less exact with the distance from 0, so a
     * very large world calls this now and then to have the player near it. Whole metres stay exact. Your camera, lamps and
     * other places have to move by the same.
     */
    shift(by: Vec3): void;
    /** Where 0 of the beginning is now: the sum of all shifts. */
    get origin(): Vector3Tuple;
    /**
     * Once a frame. Takes as many steps as fit in, keeps the rest for the next time, and returns how many it took. `each` is
     * called with the length of the step before every one, for what must act in all of them: forces, a character.
     */
    update(seconds: number, each?: (tick: number) => void): number;
    /** One step, for a game that counts the time itself. */
    step(): void;
    /** Since the world began. */
    get steps(): number;
    /** Between two updates. After a load, the world goes on exactly as it did after the save when the game does the same. */
    save(): Save;
    /**
     * Bodies and joints that were made since go, and those that are gone are back. Characters, vehicles and ragdolls belong to
     * the game: one that is gone stays away, and new characters have to go first. Bytes from a file have no shapes. For a body
     * that this world lacks, `shape` gives the one for its tag. False for a damaged save or a missing shape. Then the world
     * stays as it is, and {@link problems} says why.
     */
    load(save: Save | Uint8Array, shape?: (tag: number) => ShapeInput | null | undefined): boolean;
    /** For pictures that follow. See {@link Props}. */
    get moved(): readonly Moved[];
    /** For sound and damage. */
    get contacts(): readonly Contact[];
    /** Who went into a trigger or left it. */
    get visits(): readonly Visit[];
    /** Joints that broke. */
    get broken(): readonly Joint[];
    /** The first thing on the way from `from`, or null. The way has the length. */
    ray(from: Vec3, way: Vec3, question?: Question): Hit | null;
    /** All, the nearest first. */
    through(from: Vec3, way: Vec3, question?: Question): Hit[];
    /** The first thing that a shape meets on its way, for thick bullets and to see if something fits. */
    sweep(shape: ShapeInput, from: Place, way: Vec3, question?: Question): Hit | null;
    /** Who is in this room. */
    overlap(shape: ShapeInput, place?: Place, question?: Question): Body[];
    /**
     * Let two bodies hang together. Without `b`, `a` hangs on the world. Places and directions are in the world, at the moment
     * when the joint is made. Null when a body is gone.
     */
    join<Kind extends keyof Joints>(a: Body, b: Body | null, kind: Kind, joint?: Input<Joints[Kind]>, settings?: Input<JointSettings>): Joint | null;
    /** Somebody who walks: up stairs, along slopes, on lifts and under low ceilings. */
    character({ position, ...settings }?: CharacterOptions): Character;
    /**
     * Let a moving body roll on wheels, with an engine, gears and brakes. Its front is +z of the body, up is +y and its left is
     * +x, as in a glTF file. The body goes on being yours.
     */
    vehicle(body: Body, options: Input<VehicleSettings>): Vehicle;
    /**
     * The pieces of a thing that breaks, and what holds them together: pieces that lie against each other, with at most `gap`
     * metres between them, or bonds of yours. Make it once for all copies of the thing.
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
    /** Things that break: walls, windows, vases, crates. At most so many pieces lie around. Then the oldest go. */
    breakables(most?: number): Breakables;
    /** Water that carries what is lighter than itself, takes it along and slows it down. It has no picture: draw a surface of yours. */
    water({ waves, ...settings }?: WaterOptions): Water;
    /** The limbs that a ragdoll of this model has, from its joints and clips. Change what you like and give them to {@link ragdoll}. Takes a few milliseconds. */
    ragdollParts(model: Animated['model']): RagdollPart[];
    /** A character that plays its clips, flinches when it is hit, falls when it must and gets up again. Give it an animated copy from `renderer.spawn`. */
    ragdoll(object: Animated, { owner, parts, ...settings }?: RagdollOptions): Ragdoll;
    /** Keep contacts, and what was asked, for a drawing. Off by default. */
    watch(contacts: boolean, questions?: boolean): void;
    /** Shapes, contacts, joints and questions as lines and faces, for `renderer.debug`. Call it once a frame, after `update`. Contacts and questions need {@link watch}. */
    draw(to: DebugTarget, options?: PictureOptions): void;
    get stats(): Stats;
    /** What went wrong while the game played, each once, in words. The console has them too. */
    get problems(): readonly string[];
    /** Its characters, vehicles and all others end with it. */
    dispose(): void;
}
/** Something with a life of its own in the module, that ends with its world or before. */
declare abstract class Child {
    #private;
    /** Take it out of the world. */
    dispose(): void;
}
/**
 * Somebody who walks. Say what it wants, and the world moves it in each of its steps. It keeps what it wants until it is
 * told something else. Make it with {@link World.character}.
 */
export declare class Character extends Child {
    #private;
    /** Metres a second along the ground. Up and down count while it flies. */
    move(velocity: Vec3): void;
    /** Metres high. Counts once, as soon as it can. */
    jump(height?: number): void;
    /** End the way up. Call it when the button is let go, and a short press jumps less high. */
    cut(): void;
    /** It stands up again as soon as there is room. */
    crouch(on: boolean): void;
    /** Without gravity: ladders, water, a free look around. */
    fly(on: boolean): void;
    /** Newton seconds: a blast, a blow. Upwards it leaves the ground. */
    push(impulse: Vec3): void;
    /** Put its feet there, at once. */
    place(feet: Vec3): void;
    /** Other speeds, strength and times. The size stays. What you leave out stays too. */
    change(options: Input<CharacterSettings>): void;
    /** Its feet, to draw. Glides between steps and over stairs. */
    get position(): Vector3Tuple;
    /** Its feet in the last step. */
    get exact(): Vector3Tuple;
    /** How it really moved, with the lift it stands on. */
    get velocity(): Vector3Tuple;
    /** The same without the lift. For the animation. */
    get walking(): Vector3Tuple;
    get grounded(): boolean;
    /** Seconds since it left the ground. */
    get airborne(): number;
    /** In the last update. */
    get jumped(): boolean;
    /** How fast it hit the ground in the last update, or 0. */
    get landed(): number;
    /** Radians that the ground turned it in the last update. Add them to its heading. */
    get turned(): number;
    get crouched(): boolean;
    get height(): number;
    /** Stands for it in the world: rays and triggers find it. Give it to {@link Question.ignore}. */
    get body(): Body;
    /** What it stands on, or null in the air. */
    get ground(): Ground | null;
    /** Its shape, what it stands on and where it goes, for `renderer.debug`. */
    draw(to: DebugTarget, options?: PictureOptions): void;
}
/** A wheel and its mirror image on the other side, for the `wheels` of {@link World.vehicle}. */
export declare const axle: (left: Input<Wheel>) => [Input<Wheel>, Input<Wheel>];
/** A car, truck, motorcycle, tank or trailer. Make it with {@link World.vehicle}. */
export declare class Vehicle extends Child {
    #private;
    readonly body: Body;
    /**
     * What the driver does. It stays until you say something else. `throttle` and `steer` go from -1 to 1, and 1 steers to the
     * right. Backwards it brakes first, and then reverses. The others go from 0 to 1.
     */
    drive(throttle: number, steer: number, brake?: number, handbrake?: number): void;
    /** 1 is the first gear, 0 idles and -1 is reverse. From then on you shift, until `null` gives the gearbox back. */
    shift(gear: number | null): void;
    /** Put it on its wheels where it is. */
    right(): void;
    /** At any time, with the same number of wheels. What you leave out stays. */
    change(options: Input<VehicleSettings>): void;
    /** Metres a second, forwards. */
    get speed(): number;
    /** Of the engine in a minute, for its sound. */
    get turns(): number;
    get gear(): number;
    /** What the engine gets, after help. */
    get throttle(): number;
    /** At least one wheel touches. */
    get grounded(): boolean;
    /** Lies on its side or roof and hardly moves. */
    get toppled(): boolean;
    /** In the order of the settings. The place is for the picture, in the world. The axis of the wheel is x. */
    get wheels(): WheelState[];
    /** Its wheels with their springs, grip and load, for `renderer.debug`. */
    draw(to: DebugTarget, options?: PictureOptions): void;
}
/** The pieces of a thing and what holds them together. Make it with {@link World.cracks}, once for all copies of the thing. */
export declare class Cracks {
    #private;
    /** How many. */
    readonly pieces: number;
    get bonds(): Bond[];
    /** All pieces as one. */
    get whole(): Shape;
}
/** One thing that can break. Make it with {@link Breakables.add}. */
export declare class Thing {
    #private;
    /** For your own data. The library never reads it, and a save does not keep it. */
    userData: unknown;
    /** False when it was removed, or all its pieces are gone. */
    get alive(): boolean;
    get whole(): boolean;
    /** The body of a piece. Many pieces share one while they hang together. Null when the piece is gone. */
    body(piece?: number): Body | null;
    /** Where to draw a piece. */
    place(piece: number): Pose;
    /** 1, and down to 0 while the piece goes. */
    size(piece: number): number;
    /** With all pieces. */
    remove(): boolean;
}
/** All that can break in a world. Make it with {@link World.breakables}. */
export declare class Breakables extends Child {
    #private;
    /** `motion: 'still'` for a wall, `'moving'` for a vase. The mass is that of all pieces together. */
    add(cracks: Cracks, how?: Input<BreakSettings>, options?: BodyOptions): Thing;
    /** Once a frame, after `world.update`. Breaks what was hit. */
    update(seconds: number): void;
    /** In place of `body.push` for a bullet. It pushes what cannot break too. */
    hit(body: Body, impulse: Vec3, at: Vec3): boolean;
    /** In place of `world.blast` for a bomb. */
    blast(at: Vec3, radius: number, impulse: number, question?: Question): number;
    /** What broke since the last update, for sound and dust. */
    get broke(): readonly Broke[];
    /** The thing that a body is of, and the pieces that move together as this body. Null for a body of something else. */
    part(body: Body): {
        readonly thing: Thing;
        readonly pieces: readonly number[];
    } | null;
    /** Bodies that broke off. */
    get loose(): number;
    /** What broke, beside {@link World.save}. Load both together. */
    save(): Uint8Array;
    /** In place of `world.load`. In a new session use the same cracks as then first, in the same order: {@link know} is enough for those that no thing uses yet. */
    load(world: Save | Uint8Array, own: Uint8Array, shape?: (tag: number) => ShapeInput | null | undefined): boolean;
    know(cracks: Cracks): void;
    /** The bonds of each thing and how near they are to breaking, for `renderer.debug`. */
    draw(to: DebugTarget, options?: PictureOptions): void;
}
/** Water that carries, takes along and slows down. Make it with {@link World.water}. */
export declare class Water extends Child {
    /** Of the surface: a tide, a lock, a cellar that fills up. */
    level(height: number): void;
    flow(velocity: Vec3): void;
    /** Its height above or below this place, with the waves. */
    surface(at: Vec3): number;
    /** How many metres `at` is under water. 0 or less in the air and beside the water. */
    depth(at: Vec3): number;
    /** The time for the waves in the picture of now. */
    get seconds(): number;
    /** Since the last update. */
    get splashes(): Splash[];
    /** Who is in it now, also when it sleeps. */
    inside(): Body[];
    /** Its surface and what it does with each body, for `renderer.debug`. */
    draw(to: DebugTarget, options?: PictureOptions): void;
}
/**
 * A character that plays its clips, falls when it must and gets up again. Once a frame, after `world.update`: `place`, `update`,
 * `show`. Play its clips here and not on the copy in the scene. Make it with {@link World.ragdoll}.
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
    /** Show joints that something else worked out, such as an `Animator`, in place of a clip. Before {@link update}. */
    pose(joints: Float32Array, weights?: Float32Array): void;
    /** Where the character stands. Counts while it plays its clips. */
    place(place: Place): void;
    /**
     * It lets go and falls, with the speed it has. `muscles` from 0 to 1 is how hard it still tries to follow its clips: 0 is out
     * cold, 0.3 falls with its arms up, 1 is stiff. They tire within `seconds`, and then it lies still.
     */
    limp(muscles?: number, seconds?: number): void;
    /** A blow on one limb. A limp one gets the push. Another flinches and finds back within `seconds`, while it goes on standing. False when the body is none of its limbs. */
    hit(body: Body, impulse: Vec3, at: Vec3, seconds?: number): boolean;
    /** Push all of it: a car, a blast. */
    push(impulse: Vec3): void;
    /** Back to its clips, which should already play the one that gets up from the floor. The character stands where this says. Place yours there. */
    rise(seconds?: number): Pose;
    update(seconds: number): void;
    /** Move the copy in the scene and its joints. */
    show(): void;
    /** `playing` as the clips say, `limp` as the world says, or `rising` on the way back. */
    get state(): RagdollState;
    get muscles(): number;
    /** It lies still, for half a second at least. */
    get rested(): boolean;
    /** Which side is up, to choose the clip: 1 on its back, -1 on its front, near 0 on its side. */
    get faceUp(): number;
    get position(): Vector3Tuple;
    get rotation(): Vector4Tuple;
    /** Name of the clip that plays, or null. */
    get clip(): string | null;
    /** Seconds into the clip. */
    get time(): number;
    /** True when a clip without a loop has reached its end. */
    get finished(): boolean;
    /** Of its limbs, in the order of {@link World.ragdollParts}. */
    get bodies(): Body[];
    /** Which limb a ray hit, or -1. */
    part(body: Body): number;
    /** Its bodies and joints are in the save of the world. This is the rest. */
    save(): Uint8Array;
    /** After `world.load`, into a ragdoll of the same model. False for a damaged one, or when the world was not loaded with it. */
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
     * A body where the object is now, with the shape of its model: a hull for what moves and all triangles for what stands. The
     * shape is made for the first copy of a model and used again for the next. Give a shape of yours in the space of the model,
     * and it takes the scale of the object.
     */
    add(object: Drawn, options?: Omit<BodyOptions, keyof Place>): Body;
    add(object: Drawn, shape: ShapeInput, options?: Omit<BodyOptions, keyof Place>): Body;
    /** Let an object follow a body from where the two are now. A body can have several. */
    follow(object: Drawn, body: Body): void;
    /** Take away the body and the objects that follow it. */
    remove(body: Body): boolean;
    /** The objects of a body, to colour or hide them. */
    objects(body: Body): Drawn[];
    /** Once a frame, after `world.update`. It costs time only for bodies that moved. */
    show(): void;
}
/** The pieces of a thing that breaks, from objects that stand where they belong. `origin` is where the thing is. */
export declare const piecesOf: (objects: readonly Drawn[], origin?: Place) => Piece[];
/** The pictures of what breaks. Call `show()` once a frame, after `breakables.update`. */
export declare class Shards {
    #private;
    constructor(things: Breakables);
    /**
     * One object for each piece, in the order of the cracks, where they are now. With `whole`, that object is shown until the
     * thing breaks and the pieces wait unseen.
     */
    add(thing: Thing, pieces: readonly Drawn[], whole?: Drawn | null): void;
    /** Take away the thing and its objects. */
    remove(thing: Thing): boolean;
    show(): void;
}
/** What {@link LevelBodies} reads of a level. One from `renderer.loadLevel` is one. */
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
/** What a node of a level is for the physics when its custom properties say nothing. */
export interface LevelRules {
    /** The shape of a model. @defaultValue 'mesh' */
    readonly collider?: 'mesh' | 'hull' | 'box' | 'cylinder' | 'none';
    readonly layer?: string;
    /** The body of node n has the tag `firstTag + n`. @defaultValue 0 */
    readonly firstTag?: number;
    /** For the nodes that break. */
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
    /** Of a node, by its number or name. Null when it has none, or when it breaks. */
    body(node: number | string): Body | null;
    /** Of a node that breaks. */
    thing(node: number | string): Thing | null;
    /** Let the objects of the level that move follow their bodies, and those of what breaks its pieces. */
    follow(props: Props, shards?: Shards): void;
    /** Take them out of the world. The pictures stay. */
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
    /** A number of this frame, such as how many enemies are awake. The same name again adds up. At most 32 names. */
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
    /** `'auto'` picks a level for the device and lowers it when frames take too long. @defaultValue 'auto' */
    readonly quality?: Level | 'auto';
    /** The sky and the light it gives. By default a clear day lights the scene in front of the plain colour `lighting.clear`. */
    readonly sky?: SkySource;
    readonly skyOptions?: SkyOptions;
    readonly effects?: Input<Effects>;
    readonly lighting?: Input<Lighting>;
    /** How much the scene may hold. See `Budget`. */
    readonly budget?: Input<Budget>;
    /** Settings that are fixed when the pipeline is made. You rarely need them: effects reserve what they use by themselves. */
    readonly pipeline?: Input<Quality>;
    /** Address of the file with your own surface shaders, which `npx raysynapse shaders` writes, such as `'./shaders.json'`. A material names one in `shader`. */
    readonly shaders?: string | URL;
    /** At most two pictures that your surface shaders read as `hostPicture0` and `hostPicture1`. {@link Renderer.paint} changes them while the game runs. */
    readonly pictures?: readonly PaintedPicture[];
    /** Where animated copies are posed. `'gpu'` suits crowds. @defaultValue 'gpu' */
    readonly animation?: 'gpu' | 'cpu';
    /** `'auto'` follows the size of the canvas on the page. With `'manual'` you call `resize`. @defaultValue 'auto' */
    readonly resize?: 'auto' | 'manual';
    /** Keep a list of what lies in graphics memory, by name, for {@link Renderer.memory}. For development. @defaultValue false */
    readonly trackMemory?: boolean;
    /** Folder that serves `raysynapse.wasm`, `shaders/` and `codecs/`, for example on a CDN. Beside the script by default. */
    readonly assetBase?: string | URL;
    /** Stop creating the renderer, or dispose it later. */
    readonly signal?: AbortSignal;
    /** Called for an error outside your own calls, such as a lost device. `console.error` by default. */
    readonly onError?: (error: RaySynapseError) => void;
}
/** Where a ray meets the scene. */
export interface Hit {
    readonly object: SceneObject;
    /** Which part of the model, for {@link SceneObject.showPart}. */
    readonly part: number;
    /** Metres from the start of the ray. */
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
/** What the renderer does now. A copy that does not change later. */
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
    readonly reflections: Structs['ReflectionState'] | null;
    readonly lightPoints: Structs['LightPointState'] | null;
    readonly outlines: Structs['OutlineState'] | null;
    /** What the fires of `addFire` cost, and which technique draws them. */
    readonly fires: Structs['VolumeState'] | null;
    /** Which sky of `effects.openSky` draws, and the light that it gives. */
    readonly openSky: Structs['OpenSkyState'] | null;
    /** What followed from `effects.weather`, and why drops do not draw. */
    readonly weather: Structs['WeatherState'] | null;
    /** What `virtualGeometry` does for packs imported with it. */
    readonly geometry: Structs['GeometryState'] | null;
    /** The images of packs made with `--stream`. */
    readonly images: Structs['ImageState'] | null;
    /** What `occlusionCulling` leaves out. */
    readonly culling: Structs['CullingState'] | null;
    readonly output: Structs['OutputState'] | null;
    /** The last measured brightness, with automatic exposure. */
    readonly exposure: Structs['ExposureReading'] | null;
    readonly storage: Structs['RasterStorage'] | null;
    readonly textures: Structs['TextureStats'] | null;
    /** The indirect light that draws, which can be a simpler one than you asked for. */
    readonly indirectLight: {
        readonly technique: string;
        readonly limited: boolean;
        readonly bytes: number;
    };
    /** How light under skin, wax and marble draws: `'none'` in view, a softer `'edge'` of the shadow, or a `'blur'`. */
    readonly scatter: 'none' | 'edge' | 'blur';
    /** What blurs the parts out of focus: `'none'` while everything is sharp, else soft layers or a simpler `'compact'` filter. */
    readonly focus: 'none' | 'compact' | 'layered';
    /** Whether `contactShadows` draw. False where the shadow map alone does. */
    readonly contactShadows: boolean;
    /** How many lamps have them, at most `ContactShadows.lamps`. */
    readonly contactLamps: number;
}
/** A mesh from your own numbers. Triangles face the viewer when their corners run anticlockwise. */
export interface MeshInput {
    readonly name?: string;
    /** Three numbers a vertex, in metres. */
    readonly positions: Float32Array | readonly number[];
    /** Three corners a triangle. Without them every three vertices are one. */
    readonly indices?: Uint32Array | Uint16Array | readonly number[];
    /** Three numbers a vertex. Worked out by default, when every vertex is part of a triangle and no triangle is flat. */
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
     * The other files of a model that somebody chose or dropped, such as its pictures. Give the whole
     * list. A model with an address finds the files next to it by itself.
     */
    readonly files?: Iterable<File>;
    /**
     * The address of the `.pages` file of a pack that was imported with `--stream`. A pack with an
     * address finds the file next to it by itself.
     */
    readonly pages?: string | URL;
    readonly signal?: AbortSignal;
}
/** Settings of the sun shadows that follow the camera. The quality level decides the rest. */
export interface SunShadows {
    /** Metres from the camera to the last detailed shadow, and the last of anything that moves. */
    readonly distance?: number;
    /** Metres around the camera with coarse shadows of what stands still. 0 ends them at `distance`. */
    readonly reach?: number;
    /** One to four steps of detail. */
    readonly cascades?: number;
}
/** Draws one scene into one canvas. Make it with {@link createRenderer}. */
export declare class Renderer {
    #private;
    readonly canvas: HTMLCanvasElement;
    /** Where the picture is taken from. Set it yourself, or let `cameras` do it. */
    readonly camera: Camera;
    /** Cameras that follow, blend, cut and stay out of walls, and film shots. */
    readonly cameras: Cameras;
    /** The sun and the colour behind the scene. `direction` points towards the sun. It starts as a clear day. */
    readonly lighting: Lighting;
    /** Everything that can change from one frame to the next: fog, bloom, exposure, reflections and more. */
    readonly effects: Effects;
    /** How a view is sampled over time. */
    readonly view: ViewSettings;
    /** HDR output and the brightness of white. */
    readonly output: Output;
    /** How lamps are sorted for drawing. */
    readonly lightGrid: LightGrid;
    /** Lines, boxes, words and other shapes for whoever makes the game. */
    readonly debug: Debug;
    /** Where the time of a frame goes. */
    readonly profiler: Profiler;
    /** The soft shade around characters. It draws when `bodyShadeDistance` is above 0. */
    readonly bodyShade: BodyShade;
    /** What {@link checkSupport} found for this device. */
    readonly support: Support;
    /** The graphics device, for example to share it with your own WebGPU code. */
    readonly device: Device;
    /** Settles when the first frame can be drawn. `start` waits for it by itself. */
    readonly ready: Promise<void>;
    private constructor();
    /**
     * Load a model from its address or bytes: `.glb`, `.gltf`, `.vrm`, `.fbx`, `.obj`, `.stl`, `.ply` or `.usdz`,
     * or a pack made by the command line tools. Load it once and {@link spawn} it many times.
     */
    load(source: string | URL | ArrayBuffer | Uint8Array | Blob, options?: LoadOptions): Promise<Model>;
    /** Make a model from your own vertices. */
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
     * Add fire or smoke that burns in a box, with `sources` where the gas comes in. It moves around
     * `solids`, and its `lamps` flicker with it. Change its fields at any time. At most 16 burn at once.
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
    /** Whether the clouds and the air of `effects.openSky` follow `effects.weather`. Settings that you changed yourself stay. */
    get skyFollowsWeather(): boolean;
    set skyFollowsWeather(value: boolean);
    /** Let `effects.groundWater` get wet, dry, gather snow and melt it as `effects.weather` does in so many seconds. A `pace` of 0.1 is as slow as real ground. */
    settleGround(seconds: number, pace?: number): void;
    /**
     * Put `effects.openSky`, `weather` and `groundWater` between two skies. `share` goes from 0, the first one, to 1. Call it in
     * each frame of the change, with a `weatherShare` of its own when clouds should close before it rains. Clocks and `tier` stay
     * as they are, and `skyFollowsWeather` goes off, since each sky brings the clouds of its weather.
     */
    blendSky(from: SkyMood, to: SkyMood, share: number, weatherShare?: number): void;
    /** What in `effects.weather` and its sky does not go together, in plain words. An empty list is good. */
    inspectWeather(): readonly string[];
    /** Flat, bright surfaces that light the room around them. An empty list switches them off. */
    setIndirectSurfaces(surfaces: readonly Input<IndirectSurface>[]): Promise<void>;
    /** Glossy flat surfaces that show a sharp mirror image, such as a wet floor. */
    setReflectionPlanes(planes: readonly Input<ReflectionPlane>[]): Promise<void>;
    /** Make room for this much geometry now, so that later loads do not pause the game. */
    reserve({ vertexBytes, draws }: {
        vertexBytes?: number;
        draws?: number;
    }): void;
    /** The level that draws now. */
    get quality(): Level;
    /** Change the level while the game runs. `'auto'` starts from the level for this device again. */
    setQuality(level: Level | 'auto'): void;
    /** Change how far sun shadows reach. A field that is left out follows the quality level. */
    setSunShadows(settings: SunShadows): void;
    /** Metres from the camera within which characters shade the ground and each other softly. 0 switches it off. */
    get bodyShadeDistance(): number;
    set bodyShadeDistance(value: number);
    /** Copies smaller than this many pixels on the screen use a simpler shape. 0 always draws the full one. */
    get detail(): number;
    set detail(pixels: number);
    /**
     * Call `frame` before every picture and draw it. `seconds` is the time since the last one, at
     * most 0.1, and `time` is the sum of them. The first frame waits for {@link ready}.
     */
    start(frame?: (seconds: number, time: number) => void): void;
    /** Stop calling the function given to {@link start}. The last picture stays. */
    stop(): void;
    /** Advance animations by `seconds` and draw one frame. Only for a loop of your own instead of {@link start}. */
    render(seconds?: number): void;
    /** Set the size of the picture in pixels. Only with `resize: 'manual'`. */
    resize(width: number, height: number): void;
    /** Forget earlier frames after a change that should not blend in. For a camera jump use `camera.cut()`. */
    resetHistory(): void;
    /** The nearest thing under the pointer, or null. Takes a mouse or pointer event. */
    pick(event: {
        readonly clientX: number;
        readonly clientY: number;
    }): Hit | null;
    /** The nearest thing along a line, or null. */
    raycast(origin: Vec3, direction: Vec3, reach?: number): Hit | null;
    /** Where a point of the scene is on the page, or null when it is behind the camera. */
    project(point: Vec3): Projected | null;
    get stats(): RendererStats;
    /** What lies in graphics memory, by name with the option `trackMemory`. It sorts a list, so ask once a second and not in every frame. */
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
 * How something went.
 * - `good`
 * - `recovered`: the newest copy of the save is damaged, and the one before it was loaded. Tell the player
 * - `missing`: nothing is saved there
 * - `damaged`: and no older copy is left
 * - `newer`: a newer version of the game made it. It is not overwritten either
 * - `changed`: another tab saved in the slot in the meantime. Ask the player, and save with `force`
 * - `replaced`: not written, because a newer save for the same slot came before its turn
 * - `noSpace`: what the browser gives to a site is full
 * - `unavailable`: the browser refuses. In a private window that is normal
 */
export type Status = 'good' | 'recovered' | 'missing' | 'damaged' | 'newer' | 'changed' | 'replaced' | 'noSpace' | 'unavailable';
export interface Result {
    /** True for `good` and `recovered`. */
    readonly ok: boolean;
    readonly status: Status;
    /** One sentence for a log, or for a player when nothing better is there. Empty when good. */
    readonly message: string;
}
/** A small picture for the list. See {@link takePicture}. */
export interface Picture {
    readonly width: number;
    readonly height: number;
    /** Red, green, blue and alpha of each pixel, from the top left. */
    readonly pixels: Uint8Array | Uint8ClampedArray;
}
/** What a list of saves shows. Reading it does not read the save. */
export interface Facts {
    readonly title?: string;
    readonly place?: string;
    /** Seconds. */
    readonly played?: number;
    /** @defaultValue 'manual' */
    readonly kind?: 'manual' | 'quick';
    readonly picture?: Picture | null;
    /** Anything else. */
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
    /** In the browser's storage. */
    readonly bytes: number;
}
export interface Loaded extends Result {
    /** Null when nothing was loaded. */
    readonly entry: Entry | null;
    /** Empty when nothing was loaded. */
    readonly parts: Parts;
}
export interface SavesOptions {
    /** Saves are found by it, so never change it. */
    readonly game: string;
    /** Your name, so that two games with one name on the same site stay apart. Do not change it either. */
    readonly studio?: string;
    /** Keeps nothing after the page closes, for a test or a demo. @defaultValue false */
    readonly memory?: boolean;
    /** Raise it when older versions of the game can no longer read what this one saves. @defaultValue 1 */
    readonly version?: number;
    /** How many are kept in turn. @defaultValue 3 */
    readonly autosaves?: number;
    /** Keeps the save before each one, in case that is damaged. Takes twice the space. @defaultValue true */
    readonly backup?: boolean;
    /** Ask the browser to keep the saves, after the first one by hand. Firefox asks the player. @defaultValue true */
    readonly persist?: boolean;
    /** The page is hidden or closes, which may be the last moment. Save now, with one call that needs no `await`. */
    readonly leaving?: () => void;
    /** The address of the `dist` folder, when your bundler or server puts `raysynapse-save.wasm` somewhere else. */
    readonly assetBase?: string | URL;
}
export interface SettingsOptions {
    /** They are found by it, so never change it. */
    readonly game: string;
    /** Your name. Do not change it either. */
    readonly studio?: string;
    /** Another name has other settings. Small letters, digits, `-` and `_`. @defaultValue 'settings' */
    readonly name?: string;
    /** Reads and writes nothing, for a test. @defaultValue false */
    readonly memory?: boolean;
    /** The address of the `dist` folder, when your bundler or server puts `raysynapse-save.wasm` somewhere else. */
    readonly assetBase?: string | URL;
}
/**
 * What a save contains, each part under its name. Parts that did not change since the last save are not compressed
 * again, so keep one object as long as the game runs, and give a large world a part for each region.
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
    /** Empty ones to fill. */
    parts(): Parts;
    /**
     * Save `parts`, or an object whose members become the parts. The values are copied before this returns, and the game
     * never waits. A slot is a name of up to 64 small letters, digits, `-` and `_`. What the player calls the save is `title`.
     * The promise tells how it went and is never rejected for a full or closed storage: look at `ok`.
     */
    save(slot: string, parts: Parts | Readonly<Record<string, unknown>>, facts?: Facts, { force }?: {
        readonly force?: boolean;
    }): Promise<Result>;
    /** Into `auto-1`, `auto-2` and so on, over the oldest. Never over a save by hand. */
    autosave(parts: Parts | Readonly<Record<string, unknown>>, facts?: Omit<Facts, 'kind'>): Promise<Result>;
    load(slot: string): Promise<Loaded>;
    /** Every save, the newest first. Empty when the storage is closed, which `status` says. */
    list(): Promise<Result & {
        readonly entries: readonly Entry[];
    }>;
    /** `restore` brings it back, until something else is saved there. */
    remove(slot: string): Promise<Result>;
    restore(slot: string): Promise<Result>;
    /** Everything of this game, also what `restore` would bring back. */
    removeAll(): Promise<Result>;
    /** One save as one file, for a backup or another device. Give it to {@link offerFile}. */
    take(slot: string): Promise<Result & {
        readonly file: Uint8Array | null;
    }>;
    /** Put such a file into a slot. It is checked first. */
    give(slot: string, file: Uint8Array | ArrayBuffer): Promise<Result>;
    /** Something is being written. Show it. */
    get busy(): boolean;
    /** Seconds since the last good save, or since the start. */
    get sinceSave(): number;
    /** True when the browser promised to keep the saves also when it needs space. */
    get persistent(): boolean;
    /** What has begun is still written. */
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
/** A setting that starts with `0.8` can be any number later. */
export type Kept<T extends Setting> = T extends boolean ? boolean : T extends number ? number : T extends string ? string : T;
/** What a player chose, kept from one visit to the next. Open it with {@link openSettings}. */
export declare class Settings {
    #private;
    /** `otherwise` when the player chose nothing, or when what is kept is of another type. */
    get<T extends Setting>(name: string, otherwise: T): Kept<T>;
    /** Written by itself, right after the function that calls this. */
    set(name: string, value: Setting): void;
    has(name: string): boolean;
    /** Back to what the game starts with. */
    remove(name: string): boolean;
    clear(): void;
    get names(): readonly string[];
    /** Now. False when the browser refuses. */
    write(): boolean;
    /** All of them as text. */
    get json(): string;
    /** Take over all of them from such a text. False for anything else, and then nothing changes. */
    replace(json: string): boolean;
    /** What was wrong with the stored text, in sentences. */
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
 * A small picture of the canvas for `Facts.picture`. Call it right after drawing, because a canvas forgets its
 * picture then: `renderer.render(0); const picture = takePicture(renderer.canvas);`. It cuts the sides, or the top and
 * the bottom, so that nothing is squeezed. Null when the canvas has no size yet.
 */
export declare function takePicture(canvas: HTMLCanvasElement | OffscreenCanvas, width?: number, height?: number): Picture | null;
/** Download bytes as a file, such as one of {@link Saves.take}. */
export declare function offerFile(name: string, file: Uint8Array): void;
/** Let the player choose a file. Null when they choose none. Call it right after a click, or the browser refuses. */
export declare const askForFile: () => Promise<Uint8Array | null>;

// scenery.d.ts
import type { Film, Shot } from './cameras.js';
import type { ImageSource } from './images.js';
import { Model, SceneObject, type Light } from './objects.js';
import type { Heights, Material, TerrainCost, TerrainSettings, Volume, VolumeMover, VolumeSolid, VolumeSource } from './options.gen.js';
import type { Pose } from './pose.js';
import type { Input, Vec3, Vector3Tuple } from './types.js';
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
export interface FireOptions extends Input<Volume>, FireParts {
}
/** Live fire or smoke in a box. Change its fields at any time. */
export type Fire = Volume & {
    -readonly [K in keyof FireParts]-?: FireParts[K];
} & {
    /** Put it out for good, with its smoke. For a slow end set the `strength` of its sources to 0 first. */
    remove(): void;
    readonly alive: boolean;
};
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
export declare class Terrain {
    #private;
    readonly columns: number;
    readonly rows: number;
    /** Metres between two heights. */
    readonly spacing: number;
    /** The place of the first height, at height 0. */
    readonly origin: Vector3Tuple;
    /** The model and its one copy, for `renderer.pick`, `cameras.ignore` and `material`. The copy must not move. */
    readonly model: Model;
    readonly object: SceneObject;
    get alive(): boolean;
    /** The height at a place in metres, on the surface that is drawn, or null beside the ground. */
    height(x: number, z: number): number | null;
    /** Which way the ground faces there, or null beside it. */
    normal(x: number, z: number): Vector3Tuple | null;
    /** Where a line first meets the ground, or null. */
    raycast(origin: Vec3, direction: Vec3, reach?: number): TerrainHit | null;
    /** Every height in metres, row by row. A copy, for `world.shape({ heights })` of `raysynapse/physics`. */
    heights(): Float32Array;
    /** Change the heights of a rectangle, for a crater or a trench. Returns what the change cost. */
    edit(column: number, row: number, columns: number, rows: number, metres: Float32Array | readonly number[]): TerrainCost;
    /** Change how much of each layer lies in a rectangle, four bytes for each height. */
    paint(column: number, row: number, columns: number, rows: number, weights: Uint8Array | Uint8ClampedArray): TerrainCost;
    /** What the last frame drew of it. */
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
/** A level that was laid out in Blender. Load it with {@link Renderer.loadLevel}. */
export declare class Level {
    #private;
    readonly name: string;
    /** Everything in it, parents before children. */
    readonly nodes: readonly LevelNode[];
    /** Each shape once, however many copies it has. */
    readonly models: readonly Model[];
    /** Its point and spot lights as lamps of the scene. Empty with `lights: false`. */
    readonly lights: readonly Light[];
    /** Where its first sun stands and its light in lux, for `renderer.lighting`. */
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
    /** What the importer left out or changed, one line each. */
    readonly notes: readonly string[];
    get alive(): boolean;
    /** The first node with this name, or null. */
    find(name: string): LevelNode | null;
    /** Every node with this custom property: `level.having('spawn')`. */
    having(property: string): readonly LevelNode[];
    /** The node that a copy in the scene belongs to, for example one that `renderer.pick` found. */
    nodeOf(object: SceneObject): LevelNode | null;
    /** What a camera of the level sees, by name or number. */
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
/** Where the player hears from. `renderer.camera` is one. */
export interface Ear {
    readonly position: Vec3;
    readonly direction: Vec3;
    readonly up: Vec3;
}
/** Say what stands between a sound and the listener, for example with a ray of your physics engine. */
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
 * Loads, plays and mixes sounds. Play them by the name you load them with. A sound that cannot play is
 * skipped, and `problems` and the console say why. A call for a voice that ended returns false.
 */
export declare class Sounds {
    #private;
    /** Once a frame, with the seconds since the last. Sends what changed and hears what ended. */
    update(seconds: number): void;
    /** Download or take a sound and give it a name. A name that is in use gets the new samples, and copies that play go on with the old ones. */
    load(name: string, source: SoundSource): Promise<Info>;
    /** Forget a sound. Its copies stop. */
    unload(name: string): boolean;
    info(name: string): Info;
    /** Nothing is being read any more. */
    get ready(): boolean;
    /** Play a sound. Returns null when a limit or a mistake kept it from starting. */
    play(name: string, options?: Input<Play>): Voice | null;
    /** Sounds that are never quite the same. `step1`, `step2` and `step3` need no more than `play('step')`. This changes pitch and volume a little too, and with `files` it makes a new name. */
    vary(name: string, how?: Input<Vary>): boolean;
    /** Start a sound that follows a value, then tell it the value every frame. The voice moves, fades and stops as one. */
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
    /** Cut tones above so many hertz: 800 is behind a wall, 24000 is nothing. */
    treble(target: Voice | Group | null, hertz: number, seconds?: number): boolean;
    /** Give a voice a place, or a new one. Call it every frame for something that moves. */
    move(voice: Voice | null, at: Vec3, facing?: Vec3): boolean;
    /** Also true while it is paused, delayed or loading. */
    playing(voice: Voice | null): boolean;
    /** Play this music, and fade over from what plays now. Call it as often as you like: the same piece goes on. */
    music(piece: string | Input<Music>, how?: Input<Change>): void;
    stopMusic(how?: Input<Change>): void;
    /** Turn a layer of the music up or down, for example with the danger the player is in. False: there is no such layer. */
    layer(index: number, volume: number, seconds?: number): boolean;
    /** Beats of the music since the first one, for lights and steps that follow it. 0 without a tempo. */
    get beat(): number;
    /** A group of your own, for example `group('engines')`. The same name gives the same group. */
    group(name: string, parent?: Group): Group;
    /** Turn `group` down while `under` is heard: `duck(groups.music, groups.speech)`. Call it once. */
    duck(group: Group, under: Group, how?: Input<Duck>): boolean;
    /** Keep the peaks of a group below a level, however much plays in it: `hold(guns, decibels(-6))`. A crowd of its sounds then no longer presses music and speech down. 1 ends it. */
    hold(group: Group, level: number): boolean;
    /** Save a mix, then `blend` it in and out. Several can be in use at once. The volumes the player chose stay. */
    save(mix: string, parts: readonly Input<Part>[]): boolean;
    /** 0 takes a saved mix out again. */
    blend(mix: string, amount?: number, seconds?: number): boolean;
    /** Play every file of a group as if it was recorded at this loudness, in LUFS. It counts for sounds that start from now on. 0 ends it. */
    level(group: Group, lufs: number): void;
    /** Start `state.loudness` again. */
    measure(): void;
    /** Limit the copies of one sound or of a whole group. */
    limit(target: string | Group, limit: Input<Limit>): void;
    /** Of what starts in the group from now on. */
    priority(group: Group, priority: Priority): void;
    /** Where the player hears from: `renderer.camera`, or a place of your own. Call it every frame, before `update`. Distances are measured from `body`, for example the character of a game seen from behind. */
    listen(from: Ear | Input<Listener>, body?: Vec3 | null): void;
    /** For the settings of the game. */
    headphones(choice: Headphones): void;
    /** The echo where the listener is. Zones blend, and where they overlap the last one counts. The list replaces the one before. Only sounds with a place echo. */
    rooms(zones: readonly Input<Zone>[], outside?: Input<Room>): void;
    /** Muffle what is behind walls. The query is asked during `play` and `update`. What it throws comes out of the next `update`. Null ends it. */
    walls(query: Walls | null, how?: Input<Muffle>): void;
    /** Open the speakers again. For a button in the settings: some phones lose the sound of a page without telling it. */
    restart(): void;
    /** Whether sound comes out and why not, how many copies play, how loud it is and what the music does. */
    get state(): State;
    /** Everything that went wrong, each once, oldest first. */
    get problems(): readonly Problem[];
    /** For a debug view: every copy that plays, the loudest first, and why some of them are not heard. */
    voices(): readonly Heard[];
    /** One sentence: why this sound is not heard, or how loud it is. */
    why(name: string): string;
    /** All of this as text, for tools and agents. */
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
    /** Pixels from the start of one row to the next in your array, when it is wider than the part. */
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
    -readonly [K in keyof T]?: T[K] extends Vector2Tuple ? Vec2 : T[K] extends Vector3Tuple ? Vec3 : T[K] extends Vector4Tuple ? Vec4 : T[K] extends Vector3Tuple | null ? Vec3 | null : T[K] extends readonly (infer Item)[] ? readonly Input<Item>[] : T[K] extends object ? Input<T[K]> : T[K];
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
