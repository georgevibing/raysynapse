// Every public type of the package except the options, which are in src/options.gen.ts, src/sound.gen.ts, src/input.gen.ts and src/navigation.gen.ts.
// Update it with: node packages/raysynapse/build.mjs --api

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
export { Camera } from './camera.js';
export { Cameras, Film, OrbitCamera, Rail, type Shot, type Walls } from './cameras.js';
export { Quaternion, Vector3 } from './math.js';
export { RaySynapseError, type ErrorCode } from './errors.js';
export { reset } from './options.js';
export type { ImageSource } from './images.js';
export type { SkyGradient, SkyOptions, SkyPixels, SkySource } from './sky.js';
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
import { type AgentSettings, type CrowdSettings, type Doing, type Go, type Is, type LinkSettings, type Reach, type Settings, type Stats, type Who, type Why } from './navigation.gen.js';
import type { Input, Quat, Vec2, Vec3, Vector3Tuple } from './types.js';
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
/** An agent has begun to cross a link in this update. */
export interface Crossing {
    readonly agent: Agent;
    readonly link: Link;
    readonly kind: number;
    readonly from: Vector3Tuple;
    readonly to: Vector3Tuple;
    readonly seconds: number;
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
    get stats(): Stats;
    /** What went wrong while the game played, each once, in words. The console has them too. */
    get problems(): readonly string[];
    /** Its crowds end with it. */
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
     * - `crossing`: on a link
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
    /** Who has begun to cross a link in the last update. */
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
import type { Box, Quat, Vec3, Vector3Tuple } from './types.js';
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
    readonly opacity?: number;
    readonly visible?: boolean;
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
    /** What the importer left out or changed, one line each. */
    readonly notes: readonly string[];
    /** False after {@link unload}. */
    get loaded(): boolean;
    /** A material by name. Change its fields at any time. Every copy of the model shows it. */
    material(name: string): Material;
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
    /** Every triangle of a model that is not animated, nine numbers each, in its own space. For pathfinding, or your physics engine. */
    triangles(): Float32Array;
    /** Move vertices of a model made with `createMesh` or `createShape`. Three numbers each, from vertex `first`. */
    reshape(positions: Float32Array, { normals, first }?: {
        normals?: Float32Array;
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
    /** Which entry of `renderer.effects.outlines` it shows, counted from 1. 0 is none. */
    get outline(): number;
    set outline(value: number);
    /** Opens where it hides one of `renderer.effects.cutaways` from the camera, such as a roof above a hero. Its shadow stays whole. */
    get cutaway(): boolean;
    set cutaway(value: boolean);
    /** From 0 to 1. */
    get opacity(): number;
    set opacity(value: number);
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

// renderer.d.ts
import { Camera } from './camera.js';
import { Cameras } from './cameras.js';
import { RaySynapseError } from './errors.js';
import { Model, SceneObject, type Light, type SpawnOptions } from './objects.js';
import { type BodyShade, type Budget, type Effects, type IndirectSurface, type LightGrid, type Lighting, type LightSettings, type Material, type Output, type Quality, type ReflectionPlane, type Structs, type ViewSettings } from './options.gen.js';
import { type SkyOptions, type SkySource } from './sky.js';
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
    /** Where animated copies are posed. `'gpu'` suits crowds. @defaultValue 'gpu' */
    readonly animation?: 'gpu' | 'cpu';
    /** `'auto'` follows the size of the canvas on the page. With `'manual'` you call `resize`. @defaultValue 'auto' */
    readonly resize?: 'auto' | 'manual';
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
    load(source: string | URL | ArrayBuffer | Uint8Array | Blob, { name, files, pages, signal }?: LoadOptions): Promise<Model>;
    /** Make a model from your own vertices. */
    createMesh(input: MeshInput): Model;
    /** Make a model of a simple shape around the origin, such as `createShape('box', { size: [2, 1, 1] })`. */
    createShape<K extends keyof Shapes>(shape: K, options?: Shapes[K] & {
        readonly name?: string;
        readonly material?: Input<Material>;
    }): Model;
    /** Put a copy of a model in the scene. */
    spawn(model: Model, options?: SpawnOptions): SceneObject;
    /** Every copy in the scene now. */
    get objects(): readonly SceneObject[];
    /** Add a lamp. Change its fields later to move it. */
    addLight(settings: Input<LightSettings>): Light;
    /** Change the sky and the light it gives. The old one stays until the new one is ready. */
    setSky(sky: SkySource, options?: SkyOptions): Promise<void>;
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

// sky.d.ts
import type { Vec3 } from './types.js';
/** Colours of a clear sky, in linear light. */
export interface SkyGradient {
    readonly top?: Vec3;
    readonly horizon?: Vec3;
    readonly ground?: Vec3;
}
/** Linear RGB radiance, three numbers a pixel, twice as wide as high. The first row is straight up. */
export interface SkyPixels {
    readonly width: number;
    readonly height: number;
    readonly data: Float32Array;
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
