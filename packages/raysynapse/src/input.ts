// Input for a page: the actions of engine/input/input.hpp under the same names. Import it from
// 'raysynapse/input'. It works without the renderer and downloads its own small module.
import { Desk, type DeskModule } from './desk.js';
import { fail } from './errors.js';
import { enums, structs, type ActionType, type Contact, type DeviceInfo, type DeviceKind, type Family, type Key, type MouseControl, type PadControl, type Rumble, type Settings, type Source, type TouchControl } from './input.gen.js';
import { components } from './math.js';
import { copyOf, nearest, numberOf } from './options.js';
import type { Input, Vec2, Vector2Tuple } from './types.js';
import { compile, guard, locate, once, start } from './wasm.js';

export type { ActionType, Contact, DeviceInfo, DeviceKind, Family, Key, MouseControl, PadControl, Rumble, Settings, Source, TouchControl };
export type { PressPoints, StickShape } from './input.gen.js';
export { RaySynapseError, type ErrorCode } from './errors.js';
export type { Input, Vec2, Vec3, Vector2Tuple, Vector3Tuple } from './types.js';

/** @internal The methods of the devices in native/input.cpp. bindings.test.mjs compares the names. */
export interface NativeDevices {
  poll(): void;
  advance(seconds: number): void;
  now(): number;
  events(): number;
  event(index: number): { type: number; time: number; device: number; control: string; value: Vector2Tuple };
  list(): number;
  at(index: number): number;
  info(device: number): number;
  contacts(): number;
  contact(index: number): number;
  connect(kind: number, family: number, name: string): number;
  disconnect(device: number): void;
  post(device: number, control: string, x: number, y: number, at: number): void;
  focusLost(): void;
  capture(on: boolean): void;
  captured(): boolean;
  pointing(): boolean;
  pointer(): Vector2Tuple;
  rumble(device: number): void;
  stopRumble(): void;
  pressed(): number;
  record(on: boolean): void;
  recording(): string;
  play(recording: string): boolean;
  stop(): void;
  playing(): boolean;
  interrupted(): number;
  label(key: string): string;
}
type Ask<Out> = (stepped: boolean, action: number) => Out;
/** @internal The same of one player. */
export interface NativeActions {
  update(): void;
  step(seconds: number): void;
  now(stepped: boolean): number;
  presses: Ask<number>;
  down: Ask<boolean>;
  released: Ask<boolean>;
  cancelled: Ask<boolean>;
  heldFor: Ask<number>;
  longPressed: Ask<boolean>;
  longPress: Ask<number>;
  tapped: Ask<boolean>;
  doubleTapped: Ask<boolean>;
  repeated: Ask<boolean>;
  take(stepped: boolean, action: number, seconds: number): boolean;
  axis: Ask<number>;
  stick: Ask<Vector2Tuple>;
  look: Ask<Vector2Tuple>;
  change(stepped: boolean, action: number, perSecond: number): number;
  navigate: Ask<Vector2Tuple>;
  enable(set: number, only: boolean): void;
  disable(set: number): void;
  enabled(set: number): boolean;
  settings(): number;
  tune(): void;
  toggle(action: number, on: boolean): void;
  toggles(action: number): boolean;
  bindingsOf(action: number): Binding[];
  problems(): string[];
  source(): number;
  prompt(action: number, source: number): { binding: string; text: string; source: number; family: number };
  words(binding: string): string;
  listen(action: number, source: number, slot: number, part: number, seconds: number): void;
  stopListening(): void;
  listening(): number;
  heard(): { action: number; from: string; to: string; before: string; after: string; others: number[] } | null;
  bind(action: number, from: string, to: string, before: string, after: string, share: boolean): boolean;
  rebind(action: number, name: string, bindings: string): void;
  reset(action: number): void;
  without(source: number): number[];
  save(): string;
  load(saved: string): string[];
  rumble(): void;
  own(device: number): void;
  disown(device: number): void;
}
interface Owned { delete(): void }
interface Module extends DeskModule {
  specialHTMLTargets: Record<string, unknown>;
  Devices: new () => NativeDevices & Owned;
  Actions: new (devices: NativeDevices) => NativeActions & Owned;
  clearActions(): void;
  addAction(name: string, type: number, bindings: string, set: number, toggle: boolean): void;
}

/** Everything a player can press, move or touch, by the name it has in saved controls. */
export type Control = Key | MouseControl | PadControl | TouchControl | `Joystick.button${number}` | `Joystick.axis${number}`;
declare const combined: unique symbol;
/** One way to use an action: a control, or what `cross`, `pair` and `chord` make of several. */
export type Binding = Control | (string & { readonly [combined]: true });
/** Four buttons that act as a stick: `cross('KeyW', 'KeyA', 'KeyS', 'KeyD')`. */
export const cross = (up: Control, left: Control, down: Control, right: Control): Binding => [up, left, down, right].join('/') as Binding;
/** Two buttons that act as an axis. */
export const pair = (negative: Control, positive: Control): Binding => `${negative}/${positive}` as Binding;
/** The last one goes down while the others are held: `chord('ControlLeft', 'KeyS')`. */
export const chord = (held: Control, ...then: readonly [pressed: Control] | readonly [alsoHeld: Control, pressed: Control]): Binding => [held, ...then].join('+') as Binding;
/** Multiply a turn by this while the camera is zoomed in, and a thing on the screen passes at the same pace. Both are fields of view in radians. */
export const zoomScale = (now: number, usual: number): number => Math.tan(now / 2) / Math.tan(usual / 2);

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
export type Of<List extends ActionList, T extends ActionType> = string extends keyof List ? string
  : { [K in Names<List>]: (List[K] extends { readonly type: infer Own } ? Own : 'button') extends T ? K : never }[Names<List>];
/** The sets of a list. */
export type SetOf<List extends ActionList> = string extends keyof List ? string
  : 'game' | { [K in Names<List>]: List[K] extends { readonly set: infer Own extends string } ? Own : never }[Names<List>];

/** One device. Compare it with `===`, or use it as a key of a Map. It stays invalid after the device was unplugged. */
export type Device = number & { readonly device: unique symbol };
/** A device that is connected. */
export interface Connected extends DeviceInfo { readonly id: Device }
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

const desks = new Map<string, Promise<Desk<Module>>>();
const none = -1 as Device;
const known = (device: number): Device | null => (device < 0 ? null : device as Device);
const finite = (value: number, name: string): number => (Number.isFinite(value) ? value : fail('option', `${name} takes a finite number, not ${String(value)}`));

/** Listen to the keyboard, the mouse, gamepads and fingers. */
export async function createDevices(options: InputOptions): Promise<Devices> {
  if (typeof document === 'undefined') fail('unsupported', 'Input comes from a browser. Call createDevices there, not on a server');
  const { canvas, assetBase } = options ?? {};
  if (!(canvas instanceof HTMLElement)) fail('option', 'createDevices takes { canvas }, the element that shows the game');
  const url = locate('raysynapse-input.wasm', () => new URL('./raysynapse-input.wasm', import.meta.url), assetBase);
  const desk = await once(desks, url, async () => {
    const [{ default: create }, code] = await Promise.all([import('./raysynapse-input.js'), compile(url)]);
    return new Desk(await start<Module>(create, code), structs, enums);
  });
  return new Devices(desk, canvas!);
}

/** The devices of a page. One is enough for every player. */
export class Devices {
  readonly #desk: Desk<Module>;
  readonly #players = new Set<Actions<any>>();
  #native: (NativeDevices & Owned) | null;
  /** @internal */
  constructor(desk: Desk<Module>, canvas: HTMLElement) {
    this.#desk = desk;
    const { module } = desk;
    module.specialHTMLTargets['#raysynapse-input'] = canvas;
    this.#native = guard(module, 'The input', () => new module.Devices());
    delete module.specialHTMLTargets['#raysynapse-input'];
  }

  /** The actions of one player. For several, make one each and share the devices out with `own`. */
  actions<const List extends ActionList>(list: List, settings?: Input<Settings>): Actions<List> {
    const player: Actions<List> = new Actions(this.#desk, this.#own(), list, settings, () => this.#players.delete(player));
    this.#players.add(player);
    return player;
  }

  /** Call it once a frame, before `update` of the players. */
  poll(): void { this.#run('poll'); }
  /** In place of `poll`, for tests and replays that bring their own time. */
  advance(seconds: number): void { this.#run('advance', finite(seconds, 'advance')); }
  /** Seconds, at the last `poll`. */
  get now(): number { return this.#run('now'); }
  /** What happened between the last two calls of `poll`. */
  get events(): readonly Happening[] {
    return Array.from({ length: this.#run('events') }, (_, i) => {
      const { type, time, device, control, value } = this.#run('event', i);
      return { type: (['control', 'connected', 'lost', 'focusLost'] as const)[type]!, time, device: known(device), control: (control || null) as Control | null, value };
    });
  }

  /** What is connected now. The keyboard, the mouse and the screen always are. */
  get list(): readonly Connected[] { return Array.from({ length: this.#run('list') }, (_, i) => this.find(this.#run('at', i) as Device)!); }
  /** Null for one that is gone. */
  find(device: Device | null): Connected | null {
    const at = this.#run('info', device ?? none);
    return at ? Object.freeze({ ...copyOf(this.#desk, 'DeviceInfo', at), id: device }) as Connected : null;
  }
  get keyboard(): Device { return this.#run('at', 0) as Device; }
  get mouse(): Device { return this.#run('at', 1) as Device; }
  get touch(): Device { return this.#run('at', 2) as Device; }

  /** Add a device of your own, for a test or for buttons that your page draws in its own way. */
  connect({ kind = 'pad', family = 'generic', name = '' }: { readonly kind?: DeviceKind; readonly family?: Family; readonly name?: string } = {}): Device {
    return this.#run('connect', numberOf(this.#desk, 'DeviceKind', kind, 'connect.kind'), numberOf(this.#desk, 'Family', family, 'connect.family'), name) as Device;
  }
  disconnect(device: Device): void { this.#run('disconnect', device); }
  /** Say what a device does. A button is 1 or 0, and a stick has two numbers. Without a time it happened now. */
  post(device: Device, control: Control, value: number | Vec2, at?: number): void {
    const [x, y] = typeof value === 'number' ? [finite(value, 'post'), 0] : components(value, 2, 'post') as [number, number];
    this.#run('post', device, control, x, y, at ?? -1);
  }
  /** Let go of everything. */
  focusLost(): void { this.#run('focusLost'); }

  /** Hold the mouse for a camera that turns with it. The browser does so at the next click. Escape or another window ends it at any time, so show your menu when `captured` turns false. */
  capture(on: boolean): void { this.#run('capture', on); }
  get captured(): boolean { return this.#run('captured'); }
  /** Where the pointer is, in pixels from the left and the top of the picture. Null while it is held or elsewhere. */
  get pointer(): Vector2Tuple | null { return this.#run('pointing') ? this.#run('pointer') : null; }
  /** The fingers and pens on the picture. */
  get contacts(): readonly Contact[] { return Array.from({ length: this.#run('contacts') }, (_, i) => copyOf(this.#desk, 'Contact', this.#run('contact', i)) as Contact); }

  /** Effects add up to the strongest. They stop by themselves, and when the player looks at another window. */
  rumble(device: Device, effect: Input<Rumble>): void {
    this.#desk.give('Rumble', effect, 'rumble');
    this.#run('rumble', device);
  }
  stopRumble(): void { this.#run('stopRumble'); }

  /** The device whose button or key went down since the last frame. Let a new player join with it. */
  get pressed(): Device | null { return known(this.#run('pressed')); }

  /** Write down all that happens, as text: for a test, a demo or a report of a mistake. Keys that no action uses are left out. */
  record(on: boolean): void { this.#run('record', on); }
  get recording(): string { return this.#run('recording'); }
  /** Play a recording back. The real devices are not heard until it ends. False when the text is none. */
  play(recording: string): boolean { return this.#run('play', recording); }
  /** End it. */
  stop(): void { this.#run('stop'); }
  get playing(): boolean { return this.#run('playing'); }
  /** The real device whose button went down while a recording plays. End a demo with `stop`. */
  get interrupted(): Device | null { return known(this.#run('interrupted')); }

  /** What the player's own keyboard shows on this key, as far as the browser tells. `KeyW` is "Z" in France. */
  label(key: Key): string { return this.#run('label', key); }

  /** Stop listening to the page. The actions end with it. */
  dispose(): void {
    for (const player of [...this.#players]) player.dispose();
    this.#native?.delete();
    this.#native = null;
  }

  #own(): NativeDevices { return this.#native ?? fail('disposed', 'These devices were disposed. Make new ones with createDevices'); }
  #run<K extends keyof NativeDevices>(name: K, ...values: Parameters<NativeDevices[K]>): ReturnType<NativeDevices[K]> {
    const native = this.#own();
    return guard(this.#desk.module, 'The input', () => (native[name] as (...all: unknown[]) => ReturnType<NativeDevices[K]>)(...values));
  }
}

/** @internal What both kinds of State share. */
interface Player { native: (NativeActions & Owned) | null; readonly module: Module; readonly names: readonly string[]; readonly numbers: ReadonlyMap<string, number>; readonly strange: string[] }
const call = <K extends keyof NativeActions>(player: Player, name: K, ...values: Parameters<NativeActions[K]>): ReturnType<NativeActions[K]> => {
  const native = player.native ?? fail('disposed', 'These actions were disposed. Make new ones with devices.actions');
  return guard(player.module, 'The input', () => (native[name] as (...all: unknown[]) => ReturnType<NativeActions[K]>)(...values));
};
/** The number of an action, or null after saying once that there is none. */
const numberOfAction = (player: Player, action: string): number | null => {
  const number = player.numbers.get(action);
  if (number !== undefined) return number;
  const problem = `There is no action "${action}".${nearest(action, player.names)}`;
  if (!player.strange.includes(problem)) {
    player.strange.push(problem);
    console.warn('Input: ' + problem);
  }
  return null;
};
type Question = { [K in keyof NativeActions]: NativeActions[K] extends Ask<unknown> ? K : never }[keyof NativeActions];
const zero: Vector2Tuple = Object.freeze([0, 0] as const);

/** The actions of one player at one moment. */
export class State<List extends ActionList = any> {
  readonly #player: Player;
  readonly #stepped: boolean;
  /** @internal */
  constructor(player: Player, stepped: boolean) {
    this.#player = player;
    this.#stepped = stepped;
  }

  /** It went down since the last update. */
  pressed(action: Of<List, 'button'>): boolean { return this.presses(action) > 0; }
  /** How often. A slow frame can hold two. */
  presses(action: Of<List, 'button'>): number { return this.#ask('presses', action, 0); }
  /** It is held, or was for a moment since the last update. */
  down(action: Of<List, 'button'>): boolean { return this.#ask('down', action, false); }
  /** The player let go. */
  released(action: Of<List, 'button'>): boolean { return this.#ask('released', action, false); }
  /** It ended without the player: a menu opened or the gamepad is gone. */
  cancelled(action: Of<List, 'button'>): boolean { return this.#ask('cancelled', action, false); }
  /** Seconds. 0 when it is up. */
  heldFor(action: Of<List, 'button'>): number { return this.#ask('heldFor', action, 0); }
  /** True once, when it has been held for `settings.hold`. */
  longPressed(action: Of<List, 'button'>): boolean { return this.#ask('longPressed', action, false); }
  /** From 0 to 1 on the way there, to draw a ring that fills. */
  longPress(action: Of<List, 'button'>): number { return this.#ask('longPress', action, 0); }
  /** Let go within `settings.tap`. */
  tapped(action: Of<List, 'button'>): boolean { return this.#ask('tapped', action, false); }
  /** The second of two taps went down. */
  doubleTapped(action: Of<List, 'button'>): boolean { return this.#ask('doubleTapped', action, false); }
  /** On the press and then again and again while it is held. */
  repeated(action: Of<List, 'button'>): boolean { return this.#ask('repeated', action, false); }
  /** True once for a press up to `seconds` ago. Ask while the character can jump, and a jump that was pressed just before landing still counts. */
  take(action: Of<List, 'button'>, seconds = 0.1): boolean {
    const number = numberOfAction(this.#player, action);
    return number !== null && call(this.#player, 'take', this.#stepped, number, finite(seconds, 'take'));
  }

  /** From -1 to 1. */
  axis(action: Of<List, 'axis'>): number { return this.#ask('axis', action, 0); }
  /** Up to 1 long. Right and up are positive. */
  stick(action: Of<List, 'stick'>): Vector2Tuple { return this.#ask('stick', action, zero); }
  /** Radians since the last update. Right and up are positive. */
  look(action: Of<List, 'look'>): Vector2Tuple { return this.#ask('look', action, zero); }
  /** Of an axis since the last update: the notches of a wheel, and `perSecond` for each second at full strength. */
  change(action: Of<List, 'axis'>, perSecond = 5): number {
    const number = numberOfAction(this.#player, action);
    return number === null ? 0 : call(this.#player, 'change', this.#stepped, number, finite(perSecond, 'change'));
  }
  /** Steps through a menu from a stick: -1, 0 or 1 to the right and up, repeated while it is held. */
  navigate(action: Of<List, 'stick'>): Vector2Tuple { return this.#ask('navigate', action, zero); }

  /** Seconds, at the last update. */
  get now(): number { return call(this.#player, 'now', this.#stepped); }

  #ask<K extends Question>(question: K, action: string, nothing: ReturnType<NativeActions[K]>): ReturnType<NativeActions[K]> {
    const number = numberOfAction(this.#player, action);
    return number === null ? nothing : call(this.#player, question, ...[this.#stepped, number] as unknown as Parameters<NativeActions[K]>);
  }
}

/** The actions of one player. The questions are answered for the last `update`. For a function of your own write `Actions<typeof list>`, or `Actions` for any list. */
export class Actions<List extends ActionList = any> extends State<List> {
  readonly #desk: Desk<Module>;
  readonly #player: Player;
  readonly #list: List;
  readonly #sets: readonly string[];
  readonly #steps: State<List>;
  readonly #gone: () => void;
  /** @internal */
  constructor(desk: Desk<Module>, devices: NativeDevices, list: List, settings: Input<Settings> | undefined, gone: () => void) {
    if (typeof list !== 'object' || list === null) fail('option', 'actions takes an object with one entry for each action');
    const { module } = desk, names = Object.keys(list), sets = ['game'];
    module.clearActions();
    for (const name of names) {
      const { type = 'button', bindings, set = 'game', toggle = false } = list[name]!;
      if (!Array.isArray(bindings) || !bindings.every((binding) => typeof binding === 'string')) fail('option', `The action "${name}" needs bindings, a list of names such as 'Space' or 'Pad.south'`);
      if (!sets.includes(set)) sets.push(set);
      guard(module, 'The input', () => module.addAction(name, numberOf(desk, 'ActionType', type, `${name}.type`), bindings.join('\n'), sets.indexOf(set), toggle));
    }
    desk.give('Settings', settings, 'settings');
    const player: Player = { native: guard(module, 'The input', () => new module.Actions(devices)), module, names, numbers: new Map(names.map((name, i) => [name, i])), strange: [] };
    super(player, false);
    this.#desk = desk;
    this.#player = player;
    this.#list = list;
    this.#sets = sets;
    this.#steps = new State(player, true);
    this.#gone = gone;
  }

  /** Once a frame, after `devices.poll()`. */
  update(): void { this.#run('update'); }
  /** For a game that moves in steps of the same length: call it for each step and ask what it returns. Every press reaches exactly one step, at any frame rate. */
  step(seconds: number): State<List> {
    this.#run('step', finite(seconds, 'step'));
    return this.#steps;
  }

  /** A set that is turned on later is asked first. What it uses, the sets below it do not see. With `only` they see nothing at all, as under a menu. */
  enable(set: SetOf<List>, only = false): void { this.#run('enable', this.#set(set), only); }
  disable(set: SetOf<List>): void { this.#run('disable', this.#set(set)); }
  enabled(set: SetOf<List>): boolean { return this.#run('enabled', this.#set(set)); }

  /** The actions as they are now, with the controls that the player chose. */
  get list(): Readonly<Record<Names<List>, Required<ActionInput>>> {
    return Object.fromEntries(this.#player.names.map((name, i) => {
      const { type = 'button', set = 'game' } = this.#list[name]!;
      return [name, { type, bindings: this.#run('bindingsOf', i), set, toggle: this.#run('toggles', i) }];
    })) as unknown as Record<Names<List>, Required<ActionInput>>;
  }
  /** What the player can tune. To change one, write `player.settings = { ...player.settings, invertLookY: true }`. What you leave out goes back to its default. */
  get settings(): Settings { return copyOf(this.#desk, 'Settings', this.#run('settings')) as Settings; }
  set settings(settings: Input<Settings>) {
    this.#desk.give('Settings', settings, 'settings');
    this.#run('tune');
  }
  /** Whether one press starts an action and the next one ends it. */
  toggle(action: Of<List, 'button'>, on: boolean): void { this.#with(action, (number) => this.#run('toggle', number, on)); }
  /** Questions about actions that are not there or of another type, each once. */
  get problems(): readonly string[] { return [...this.#player.strange, ...this.#run('problems')]; }

  /** What the player used last. Show the buttons of this one. */
  get source(): Source { return this.#name('Source', this.#run('source')) as Source; }
  /** What to show for an action: for the device in use, or for the one you name. */
  prompt(action: Names<List>, source?: Source): Prompt {
    const from = source === undefined ? -1 : numberOf(this.#desk, 'Source', source, 'prompt');
    const out = this.#with(action, (number) => this.#run('prompt', number, from)) ?? { binding: '', text: '', source: Math.max(from, 0), family: 0 };
    return { binding: (out.binding || null) as Binding | null, source: this.#name('Source', out.source) as Source, family: this.#name('Family', out.family) as Family, text: out.text };
  }
  /** The words for a control, as in a prompt. */
  text(binding: Binding | null): string { return binding ? this.#run('words', binding) : ''; }

  /**
   * Let players choose their controls. After this the next key, button or stick that fits is the new one, and
   * nothing else hears it. Escape or the time ends the wait. `slot` counts the controls that the action has for this
   * source, and one more than there are adds one. `part` is the direction of four keys: 0 up, 1 left, 2 down, 3 right.
   */
  listen(action: Names<List>, source: Source, slot = 0, part = 0, seconds = 8): void {
    this.#with(action, (number) => this.#run('listen', number, numberOf(this.#desk, 'Source', source, 'listen'), slot, part, finite(seconds, 'listen')));
  }
  stopListening(): void { this.#run('stopListening'); }
  /** Seconds that are left. 0 when it is over. */
  get listening(): number { return this.#run('listening'); }
  /** The control that the player chose, once. Look at `others`, ask the player and call `bind`. */
  heard(): Change<List> | null {
    const change = this.#run('heard');
    if (!change) return null;
    const { action, from, to, before, after, others } = change, name = (number: number) => this.#player.names[number] as Names<List>;
    return { action: name(action), from: (from || null) as Control | null, to: to as Control, before: (before || null) as Binding | null, after: after as Binding, others: others.map(name) };
  }
  /** Take what `heard` gave. The others get the control that became free, or with `share` both use the new one. False when the action has changed since. */
  bind(change: Change<List>, share?: boolean): boolean;
  /** Set all controls of an action. */
  bind(action: Names<List>, bindings: readonly Binding[]): boolean;
  bind(what: Change<List> | Names<List>, how: boolean | readonly Binding[] = false): boolean {
    if (typeof what === 'object') {
      const { action, from, to, before, after } = what;
      return this.#with(action, (number) => this.#run('bind', number, from ?? '', to, before ?? '', after, how === true)) ?? false;
    }
    if (!Array.isArray(how)) fail('option', `bind takes a list of controls for "${what}"`);
    return this.#with(what, (number) => (this.#run('rebind', number, what, (how as readonly Binding[]).join('\n')), true)) ?? false;
  }
  /** Go back to what the game made: one action, or all controls and toggles. The settings stay. */
  reset(action?: Names<List>): void {
    if (action === undefined) this.#run('reset', -1);
    else this.#with(action, (number) => this.#run('reset', number));
  }
  /** Actions that this source cannot reach. */
  without(source: Source): readonly Names<List>[] { return this.#run('without', numberOf(this.#desk, 'Source', source, 'without')).map((number) => this.#player.names[number] as Names<List>); }

  /** The player's changes and settings as text, for example for `localStorage`. */
  save(): string { return this.#run('save'); }
  /** Start from what the game made and take these changes. Returns what could not be used. When the text is no saved controls, nothing changes. */
  load(saved: string): readonly string[] { return this.#run('load', saved); }

  /** On the gamepad that the player uses, as strong as the settings allow. */
  rumble(effect: Input<Rumble>): void {
    this.#desk.give('Rumble', effect, 'rumble');
    this.#run('rumble');
  }

  /** For several players. The first call limits this one to the devices that it owns. */
  own(device: Device): void { this.#run('own', device); }
  disown(device: Device): void { this.#run('disown', device); }

  /** For a player who leaves. */
  dispose(): void {
    this.#player.native?.delete();
    this.#player.native = null;
    this.#gone();
  }

  #run<K extends keyof NativeActions>(name: K, ...values: Parameters<NativeActions[K]>): ReturnType<NativeActions[K]> { return call(this.#player, name, ...values); }
  #with<T>(action: string, run: (number: number) => T): T | null {
    const number = numberOfAction(this.#player, action);
    return number === null ? null : run(number);
  }
  #set(set: string): number {
    const number = this.#sets.indexOf(set);
    return number < 0 ? fail('option', `There is no set "${set}".${nearest(set, this.#sets)}`) : number;
  }
  #name(of: string, value: number): string { return this.#desk.layout.enums[of]!.find((entry) => entry[1] === value)![0]; }
}
