// Sound for a page: the mixer of raysynapse/sound/sound.hpp under the same names. Import it from
// 'raysynapse/sound'. It works without the renderer and downloads its own small module.
import { fail } from './errors.js';
import { components } from './math.js';
import { choices, enums, groups, structs, type Barrier, type Change, type Config, type Duck, type Falloff, type Group, type Headphones, type Heard, type Info, type Limit, type Listener, type Loop, type Muffle, type Music, type Part, type Play, type Priority, type Problem, type Room, type State, type Vary, type Voice, type Zone } from './sound.gen.js';
import { Desk, type DeskModule } from './desk.js';
import { copyOf, numberOf } from './options.js';
import type { Input, Vec3, Vector3Tuple } from './types.js';
import { compile, download, guard, lend, locate, once, start } from './wasm.js';

export { groups };
export type { Barrier, Change, Config, Duck, Falloff, Group, Headphones, Heard, Info, Limit, Listener, Loop, Muffle, Music, Part, Play, Priority, Problem, Room, State, Vary, Voice, Zone };
export type { Cone, Curve, Layer, LimitStop, SoundStage, SoundStatus, Space, When } from './sound.gen.js';
export { RaySynapseError, type ErrorCode } from './errors.js';
export type { Input, Vec2, Vec3, Vector2Tuple, Vector3Tuple } from './types.js';

type Six = readonly [x: number, y: number, z: number, dx: number, dy: number, dz: number];
/** @internal The methods of native/sound.cpp. bindings.test.mjs compares the names. */
export interface NativeSounds {
  update(seconds: number): void;
  load(name: string, data: number, bytes: number): void;
  unload(name: string): boolean;
  info(name: string): number;
  ready(): boolean;
  play(name: string): Voice;
  drive(value: number): Voice;
  follow(voice: Voice, value: number, seconds: number): boolean;
  vary(name: string): boolean;
  stop(voice: Voice, fade: number): boolean;
  pause(voice: Voice): boolean;
  resume(voice: Voice): boolean;
  volume(voice: Voice, volume: number, seconds: number): boolean;
  pitch(voice: Voice, pitch: number, seconds: number): boolean;
  treble(voice: Voice, hertz: number, seconds: number): boolean;
  move(voice: Voice, ...at: Vector3Tuple): boolean;
  turn(voice: Voice, ...at: Six): boolean;
  playing(voice: Voice): boolean;
  group(name: string, parent: Group): Group;
  stopGroup(group: Group, fade: number): void;
  pauseGroup(group: Group): void;
  resumeGroup(group: Group): void;
  setVolume(group: Group, volume: number, seconds: number): void;
  volumeOf(group: Group): number;
  trebleGroup(group: Group, hertz: number, seconds: number): void;
  duck(group: Group, under: Group): boolean;
  hold(group: Group, level: number): boolean;
  save(mix: string): boolean;
  blend(mix: string, amount: number, seconds: number): boolean;
  level(group: Group, lufs: number): void;
  measure(): void;
  limit(name: string): void;
  limitGroup(group: Group): void;
  priority(group: Group, priority: number): void;
  music(): void;
  stopMusic(): void;
  layer(index: number, volume: number, seconds: number): boolean;
  beat(): number;
  mouth(voice: Voice): number;
  listen(): void;
  headphones(choice: number): void;
  rooms(): void;
  walls(answer: ((...places: Six) => void) | null): void;
  restart(): void;
  state(): number;
  problems(): number;
  problem(index: number): number;
  voices(): number;
  heard(index: number): number;
  why(name: string): string;
  json(): string;
}
interface Module extends DeskModule {
  Sounds: new () => NativeSounds & { delete(): void };
  choice(index: number): number;
}
const makeDesk = (module: Module): Desk<Module> => {
  const functions = Object.entries(choices).flatMap(([of, names]) => names.map((name) => [of, name] as const)).map(([of, name], i) => [of, name, module.choice(i)] as const);
  return new Desk(module, structs, { ...enums, ...Object.fromEntries(Object.keys(choices).map((of) => [of, functions.filter(([own]) => own === of).map(([, name, value]) => [name, value] as const)])) });
};

const desks = new Map<string, Promise<Desk<Module>>>();

/** What {@link createSounds} takes: the options of the mixer, and where its module is. */
export interface SoundOptions extends Input<Config> {
  /** The address of the `dist` folder, when your bundler or server puts `raysynapse-sound.wasm` somewhere else. */
  readonly assetBase?: string | URL;
}
/** The position and orientation of the listener. `renderer.camera` is one. */
export interface Ear { readonly position: Vec3; readonly direction: Vec3; readonly up: Vec3 }
/** Returns the occlusion between a sound and the listener, for example from a ray of the physics engine. */
export type Walls = (sound: Vector3Tuple, listener: Vector3Tuple) => Input<Barrier>;
/** An address, or the bytes of a .wav, .ogg or .mp3 file. */
export type SoundSource = string | URL | Blob | ArrayBuffer | ArrayBufferView;

/** Volumes are factors: 1 is as recorded and 0 is silent. `decibels(-6)` is 0.5. */
export const decibels = (value: number): number => 10 ** (value / 20);

/**
 * Make a mixer. Browsers let a page sound after the first click, tap or key press, and the mixer waits
 * for it by itself. `sounds.state.status` says so.
 */
export async function createSounds(options: SoundOptions = {}): Promise<Sounds> {
  if (typeof document === 'undefined') fail('unsupported', 'Sound plays in a browser. Call createSounds there, not on a server');
  const { assetBase, ...config } = options, url = locate('raysynapse-sound.wasm', () => new URL('./raysynapse-sound.wasm', import.meta.url), assetBase);
  const desk = await once(desks, url, async () => {
    const [{ default: create }, code] = await Promise.all([import('./raysynapse-sound.js'), compile(url)]);
    return makeDesk(await start<Module>(create, code));
  });
  return new Sounds(desk, config);
}

const isGroup = (target: object): target is Group => 'index' in target;
const isVoice = (target: unknown): target is Voice => typeof target === 'object' && target !== null && 'slot' in target;

/**
 * Loads, plays and mixes sounds. Play them by the name given to `load`. A sound that cannot play is skipped, and the
 * reason is in `problems` and on the console. A call for a voice that ended returns false.
 */
export class Sounds {
  readonly #desk: Desk<Module>;
  #mixer: (NativeSounds & { delete(): void }) | null;
  #query: Walls | null = null;
  #broke: unknown = null;
  /** @internal */
  constructor(desk: Desk<Module>, config: Input<Config>) {
    this.#desk = desk;
    desk.give('Config', config, 'sound');
    this.#mixer = guard(desk.module, 'The mixer', () => new desk.module.Sounds());
  }

  /** Call once a frame, with the seconds since the last call. Sends changes to the mixer and reads the voices that ended. */
  update(seconds: number): void {
    this.#run('update', this.#number(seconds, 'update'));
    const broke = this.#broke;
    this.#broke = null;
    if (broke) throw broke;
  }

  /** Download or decode a sound and give it a name. A name in use gets the new samples, and playing voices keep the old ones. */
  async load(name: string, source: SoundSource): Promise<Info> {
    let data: ArrayBuffer | ArrayBufferView;
    if (source instanceof ArrayBuffer || ArrayBuffer.isView(source)) data = source;
    else if (source instanceof Blob) data = await source.arrayBuffer();
    else {
      const response = await download(String(source));
      if (response.headers.get('content-type')?.startsWith('text/html')) fail('network', `The server answered with a page instead of the sound ${String(source)}. Check the address`);
      data = await response.arrayBuffer();
    }
    const bytes = data instanceof ArrayBuffer ? new Uint8Array(data) : data;
    lend(this.#desk.module, [bytes], (at) => this.#run('load', name, at!, bytes.byteLength));
    return this.info(name);
  }
  /** Unload a sound. Its voices stop. */
  unload(name: string): boolean { return this.#run('unload', name); }
  info(name: string): Info { return this.#copy('Info', this.#run('info', name)); }
  /** True when no sound is loading. */
  get ready(): boolean { return this.#run('ready'); }

  /** Play a sound. Returns null when a voice limit or an error prevents it. */
  play(name: string, options?: Input<Play>): Voice | null {
    this.#desk.give('Play', options, 'play');
    return this.#started(this.#run('play', name));
  }
  /** Random variations of a sound. `step1`, `step2` and `step3` need only `play('step')`. This also varies pitch and volume slightly, and with `files` it defines a new name. */
  vary(name: string, how?: Input<Vary>): boolean {
    this.#desk.give('Vary', how, 'vary');
    return this.#run('vary', name);
  }
  /** Start a sound that is controlled by a value, and set the value every frame. The voice moves, fades and stops as one. */
  drive(sound: readonly Input<Loop>[], value: number, options?: Input<Play>): Voice | null;
  drive(voice: Voice | null, value: number, seconds?: number): boolean;
  drive(what: readonly Input<Loop>[] | Voice | null, value: number, more?: Input<Play> | number): Voice | null | boolean {
    this.#number(value, 'drive');
    if (!Array.isArray(what)) return this.#voice(what as Voice | null, 'drive', (voice) => this.#run('follow', voice, value, more as number ?? 0.05));
    this.#desk.giveList('Loop', what, 'drive');
    this.#desk.give('Play', more, 'play');
    return this.#started(this.#run('drive', value));
  }
  stop(target: Voice | Group | null, fade = 0.02): boolean { return this.#either(target, 'stop', (voice) => this.#run('stop', voice, fade), (group) => this.#run('stopGroup', group, fade)); }
  /** A group is paused with everything below it. */
  pause(target: Voice | Group | null): boolean { return this.#either(target, 'pause', (voice) => this.#run('pause', voice), (group) => this.#run('pauseGroup', group)); }
  resume(target: Voice | Group | null): boolean { return this.#either(target, 'resume', (voice) => this.#run('resume', voice), (group) => this.#run('resumeGroup', group)); }
  /** Set the volume of a voice or a group, or read that of a group. */
  volume(group: Group): number;
  volume(target: Voice | Group | null, volume: number, seconds?: number): boolean;
  volume(target: Voice | Group | null, volume?: number, seconds = 0.02): number | boolean {
    if (volume === undefined) return this.#run('volumeOf', target as Group);
    this.#number(volume, 'volume');
    return this.#either(target, 'volume', (voice) => this.#run('volume', voice, volume, seconds), (group) => this.#run('setVolume', group, volume, seconds));
  }
  pitch(voice: Voice | null, pitch: number, seconds = 0.02): boolean { return this.#voice(voice, 'pitch', (own) => this.#run('pitch', own, this.#number(pitch, 'pitch'), seconds)); }
  /** Low-pass filter with a cutoff in hertz: 800 sounds like behind a wall, 24000 has no effect. */
  treble(target: Voice | Group | null, hertz: number, seconds = 0.05): boolean {
    this.#number(hertz, 'treble');
    return this.#either(target, 'treble', (voice) => this.#run('treble', voice, hertz, seconds), (group) => this.#run('trebleGroup', group, hertz, seconds));
  }
  /** Give a voice a position. Call it every frame for a moving source. */
  move(voice: Voice | null, at: Vec3, facing?: Vec3): boolean {
    const [x, y, z] = components(at, 3, 'move at') as [number, number, number];
    if (facing === undefined) return this.#voice(voice, 'move', (own) => this.#run('move', own, x, y, z));
    const [dx, dy, dz] = components(facing, 3, 'move facing') as [number, number, number];
    return this.#voice(voice, 'move', (own) => this.#run('turn', own, x, y, z, dx, dy, dz));
  }
  /**
   * Lip sync for a voice at its current playback position: the weights of 15 mouth shapes, for `hero.face.mouth(...)`
   * every frame. They are computed from the audio alone, for any language. Play speech in `groups.speech`, so that it
   * is analysed in time. In silence the first number is 1.
   */
  mouth(voice: Voice | null): Float32Array {
    if (voice !== null && !isVoice(voice)) fail('option', 'mouth takes what play() returned');
    if (voice === null) return Float32Array.from({ length: 15 }, (_, i) => Number(i === 0));
    const at = this.#run('mouth', voice) >> 2;
    return this.#desk.module.HEAPF32.slice(at, at + 15);
  }
  /** Also true while it is paused, delayed or loading. */
  playing(voice: Voice | null): boolean { return this.#voice(voice, 'playing', (own) => this.#run('playing', own)); }

  /** Play this music, with a crossfade from the current piece. Repeated calls with the same piece have no effect. */
  music(piece: string | Input<Music>, how?: Input<Change>): void {
    this.#desk.give('Music', typeof piece === 'string' ? { layers: [{ file: piece }] } : piece, 'music');
    this.#desk.give('Change', how, 'change');
    this.#run('music');
  }
  stopMusic(how: Input<Change> = { when: 'now', fade: 2 }): void {
    this.#desk.give('Change', how, 'change');
    this.#run('stopMusic');
  }
  /** Set the volume of a layer of the music, for example with the danger around the player. False when there is no such layer. */
  layer(index: number, volume: number, seconds = 0.5): boolean { return this.#run('layer', index, this.#number(volume, 'layer'), seconds); }
  /** Beats of the music since the first one, to synchronise lights and steps. 0 without a tempo. */
  get beat(): number { return this.#run('beat'); }

  /** A custom group, for example `group('engines')`. The same name gives the same group. */
  group(name: string, parent: Group = groups.effects): Group { return Object.freeze(this.#run('group', name, parent)); }
  /** Lower `group` while `under` is audible: `duck(groups.music, groups.speech)`. Call it once. */
  duck(group: Group, under: Group, how?: Input<Duck>): boolean {
    this.#desk.give('Duck', how, 'duck');
    return this.#run('duck', group, under);
  }
  /** Limit the peaks of a group to a level: `hold(guns, decibels(-6))`. Many voices of the group then do not trigger the limiter for music and speech. 1 ends it. */
  hold(group: Group, level: number): boolean { return this.#run('hold', group, this.#number(level, 'hold')); }
  /** Save a mix, then `blend` it in and out. Several can be active at once. The volumes set by the player stay. */
  save(mix: string, parts: readonly Input<Part>[]): boolean {
    this.#desk.giveList('Part', parts, 'save');
    return this.#run('save', mix);
  }
  /** 0 removes a saved mix again. */
  blend(mix: string, amount = 1, seconds = 0.5): boolean { return this.#run('blend', mix, this.#number(amount, 'blend'), seconds); }
  /** Normalise every file of a group to this loudness, in LUFS. It applies to sounds that start from now on. 0 ends it. */
  level(group: Group, lufs: number): void { this.#run('level', group, this.#number(lufs, 'level')); }
  /** Reset `state.loudness`. */
  measure(): void { this.#run('measure'); }

  /** Limit the number of voices of one sound or of a whole group. */
  limit(target: string | Group, limit: Input<Limit>): void {
    this.#desk.give('Limit', limit, 'limit');
    if (typeof target === 'string') this.#run('limit', target);
    else this.#run('limitGroup', target);
  }
  /** Priority of the sounds of the group that start from now on. */
  priority(group: Group, priority: Priority): void { this.#run('priority', group, numberOf(this.#desk, 'Priority', priority, 'priority')); }

  /** The listener: `renderer.camera`, or a custom place. Call it every frame, before `update`. Distances are measured from `body`, for example the character in a third-person game. */
  listen(from: Ear | Input<Listener>, body?: Vec3 | null): void {
    // A camera cut changes this number, and sounds then do not glide.
    const { position, direction, up, _shot: shot = 0 } = from as Ear & { _shot?: number };
    this.#desk.give('Listener', { ...(direction ? { position, forward: direction, up, shot } : from), ...(body !== undefined && { body }) }, 'listener');
    this.#run('listen');
  }
  /** Spatial rendering for headphones, for the settings of the game. */
  headphones(choice: Headphones): void { this.#run('headphones', numberOf(this.#desk, 'Headphones', choice, 'headphones')); }

  /** Reverberation at the listener. Zones blend, and where they overlap the last one has priority. Replaces the previous list. Applies only to sounds with a position. */
  rooms(zones: readonly Input<Zone>[], outside: Input<Room> = { volume: 0 }): void {
    this.#desk.giveList('Zone', zones, 'rooms');
    this.#desk.give('Room', outside, 'outside');
    this.#run('rooms');
  }
  /** Occlusion of sounds behind walls. The query is called during `play` and `update`. An error in it is thrown by the next `update`. Null ends it. */
  walls(query: Walls | null, how?: Input<Muffle>): void {
    if (query !== null && typeof query !== 'function') fail('option', 'walls takes a function, or null to end it');
    this.#query = query;
    this.#desk.give('Muffle', how, 'muffle');
    this.#run('walls', query && this.#ask);
  }
  readonly #ask = (x: number, y: number, z: number, lx: number, ly: number, lz: number): void => {
    let barrier: Input<Barrier> = {};
    try {
      barrier = this.#query!([x, y, z], [lx, ly, lz]);
      this.#desk.give('Barrier', barrier, 'walls');
    } catch (error) { // An exception would terminate the WebAssembly call.
      this.#broke ??= error;
      this.#desk.give('Barrier', {}, 'walls');
    }
  };

  /** Reopen the audio output, for a button in the settings. Some phones stop the audio of a page without an event. */
  restart(): void { this.#run('restart'); }

  /** Output state with the reason for silence, number of voices, loudness and state of the music. */
  get state(): State { return this.#copy('State', this.#run('state')); }
  /** All problems, each reported once, oldest first. */
  get problems(): readonly Problem[] { return Array.from({ length: this.#run('problems') }, (_, i) => this.#copy<Problem>('Problem', this.#run('problem', i))); }
  /** For a debug view: every voice, the loudest first, with the reason when it is inaudible. */
  voices(): readonly Heard[] { return Array.from({ length: this.#run('voices') }, (_, i) => this.#copy<Heard>('Heard', this.#run('heard', i))); }
  /** One sentence: the reason why this sound is inaudible, or its loudness. */
  why(name: string): string { return this.#run('why', name); }
  /** The complete state as text, for tools and agents. */
  json(): string { return this.#run('json'); }

  /** Stop everything and give the memory back. */
  dispose(): void {
    this.#mixer?.delete();
    this.#mixer = null;
  }

  #run<K extends keyof NativeSounds>(name: K, ...values: Parameters<NativeSounds[K]>): ReturnType<NativeSounds[K]> {
    const mixer = this.#mixer ?? fail('disposed', 'This mixer was disposed. Make a new one with createSounds');
    return guard(this.#desk.module, 'The mixer', () => (mixer[name] as (...all: unknown[]) => ReturnType<NativeSounds[K]>)(...values));
  }
  #copy<T>(struct: string, at: number): T { return copyOf(this.#desk, struct, at) as T; }
  #started(voice: Voice): Voice | null { return voice.slot === 0xffffffff ? null : Object.freeze(voice); }
  #number(value: number, name: string): number { return Number.isFinite(value) ? value : fail('option', `${name} takes a finite number, not ${String(value)}`); }
  #voice(target: Voice | null, name: string, call: (voice: Voice) => boolean): boolean {
    if (target === null) return false;
    return isVoice(target) ? call(target) : fail('option', `${name} takes what play() or drive() returned`);
  }
  #either(target: Voice | Group | null, name: string, voice: (voice: Voice) => boolean, group: (group: Group) => void): boolean {
    if (typeof target === 'object' && target !== null && isGroup(target)) return group(target), true;
    if (target !== null && !isVoice(target)) fail('option', `${name} takes what play() returned, or a group`);
    return this.#voice(target as Voice | null, name, voice);
  }
}
