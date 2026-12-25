// Saved games and settings for a page: engine/save/save.hpp under the same names. Import it from
// 'raysynapse/save'. It works without the renderer and downloads its own small module.
import { fail } from './errors.js';
import { decode, encode } from './values.js';
import { compile, guard, lend, locate, once, start, type Runtime } from './wasm.js';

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

interface Owned { delete(): void }
interface NativeParts extends Owned {
  put(name: string, at: number, size: number): void;
  get(name: string): Uint8Array | undefined;
  has(name: string): boolean;
  remove(name: string): boolean;
  names(): string[];
}
interface Answer {
  readonly id: number;
  readonly status: Status;
  readonly message: string;
  readonly loaded?: { readonly entry: RawEntry; readonly parts: NativeParts };
  readonly entries?: readonly RawEntry[];
  readonly file?: Uint8Array;
}
type RawEntry = Omit<Entry, 'more'> & { readonly more: Uint8Array };
/** @internal The methods in native/save.cpp. bindings.test.mjs compares the names. */
export interface NativeSaves {
  describe(title: string, place: string, played: number, quick: boolean, width: number, height: number, pixels: number, more: number, size: number): void;
  save(id: number, slot: string, parts: NativeParts, force: boolean): void;
  autosave(id: number, parts: NativeParts): void;
  load(id: number, slot: string): void;
  list(id: number): void;
  remove(id: number, slot: string): void;
  restore(id: number, slot: string): void;
  removeAll(id: number): void;
  take(id: number, slot: string): void;
  give(id: number, slot: string, at: number, size: number): void;
  update(): Answer[];
  busy(): boolean;
  sinceSave(): number;
  persistent(): boolean;
}
/** @internal The same of the settings. */
export interface NativeSettings {
  get(name: string): Uint8Array | undefined;
  set(name: string, at: number, size: number): void;
  has(name: string): boolean;
  remove(name: string): boolean;
  clear(): void;
  names(): string[];
  write(): boolean;
  json(): string;
  replace(text: string): boolean;
  problems(): string[];
}
interface Module extends Runtime {
  Parts: new () => NativeParts;
  Saves: new (options: object) => NativeSaves & Owned;
  Settings: new (game: string, studio: string, name: string, memory: boolean) => NativeSettings & Owned;
}

const modules = new Map<string, Promise<Module>>();
const what = 'Saving';
async function load(call: string, options: { readonly game: string; readonly assetBase?: string | URL }): Promise<Module> {
  if (typeof document === 'undefined') fail('unsupported', `Saves are kept by a browser. Call ${call} there, not on a server`);
  if (typeof (options as SavesOptions | undefined)?.game !== 'string' || !options.game) fail('option', `${call} takes { game }, the name by which your game finds them again`);
  const url = locate('raysynapse-save.wasm', () => new URL('./raysynapse-save.wasm', import.meta.url), options.assetBase);
  return once(modules, url, async () => {
    const [{ default: create }, code] = await Promise.all([import('./raysynapse-save.js'), compile(url)]);
    return start<Module>(create, code);
  });
}
const forgotten = new FinalizationRegistry<NativeParts>((native) => native.delete());

/**
 * What a save contains, each part under its name. Parts that did not change since the last save are not compressed
 * again, so keep one object as long as the game runs, and give a large world a part for each region.
 */
export class Parts {
  readonly #module: Module;
  /** @internal */
  readonly native: NativeParts;
  /** @internal */
  constructor(module: Module, native = new module.Parts()) {
    this.#module = module, this.native = native;
    forgotten.register(this, native);
  }
  /**
   * Copies the value now: numbers, texts, arrays, plain objects, Map, Set, Date, ArrayBuffer and typed arrays, in each
   * other as you like. An object of a class comes back as a plain one with the same members. A function is an error.
   */
  put(name: string, value: unknown): this {
    const bytes = encode(value, name);
    lend(this.#module, [bytes], (at) => guard(this.#module, what, () => this.native.put(name, at!, bytes.length)));
    return this;
  }
  /** Undefined when there is no such part. */
  get<T = unknown>(name: string): T | undefined {
    const bytes = this.native.get(name);
    return bytes && decode(bytes) as T;
  }
  has(name: string): boolean { return this.native.has(name); }
  remove(name: string): boolean { return this.native.remove(name); }
  get names(): readonly string[] { return this.native.names(); }
}

/** @internal */
const result = ({ status, message }: Answer): Result => ({ ok: status === 'good' || status === 'recovered', status, message });
const shown = ({ more, ...entry }: RawEntry): Entry => ({ ...entry, more: decode(more) });

/** The saves of one game. Make it once with {@link openSaves}. */
export class Saves {
  readonly #module: Module;
  #native: (NativeSaves & Owned) | null;
  readonly #waiting = new Map<number, { readonly done: (answer: Answer) => void; readonly failed: (error: unknown) => void }>();
  #last = 0;
  #pumping = false;
  #own: Parts | null = null; // Of the saves that came as plain objects, so that what stays the same is not compressed again.

  /** @internal */
  constructor(module: Module, { game, studio = '', memory = false, version = 1, autosaves = 3, backup = true, persist = true, leaving }: SavesOptions) {
    this.#module = module;
    const away = (): void => {
      try {
        leaving?.();
      } catch (error) {
        reportError(error); // It must not stop the save that has already begun.
      }
    };
    this.#native = guard(module, what, () => new module.Saves({ game, studio, memory, version, autosaves, backup, persist, leaving: away }));
  }

  /** Empty ones to fill. */
  parts(): Parts { return new Parts(this.#module); }

  /**
   * Save `parts`, or an object whose members become the parts. The values are copied before this returns, and the game
   * never waits. A slot is a name of up to 64 small letters, digits, `-` and `_`. What the player calls the save is `title`.
   * The promise tells how it went and is never rejected for a full or closed storage: look at `ok`.
   */
  save(slot: string, parts: Parts | Readonly<Record<string, unknown>>, facts: Facts = {}, { force = false }: { readonly force?: boolean } = {}): Promise<Result> {
    const { native } = this.#parts(parts);
    return this.#ask((own, id) => { this.#describe(own, facts); own.save(id, slot, native, force); }).then(result);
  }
  /** Into `auto-1`, `auto-2` and so on, over the oldest. Never over a save by hand. */
  autosave(parts: Parts | Readonly<Record<string, unknown>>, facts: Omit<Facts, 'kind'> = {}): Promise<Result> {
    const { native } = this.#parts(parts);
    return this.#ask((own, id) => { this.#describe(own, facts); own.autosave(id, native); }).then(result);
  }
  async load(slot: string): Promise<Loaded> {
    const answer = await this.#ask((own, id) => own.load(id, slot)), { loaded } = answer;
    return { ...result(answer), entry: loaded ? shown(loaded.entry) : null, parts: new Parts(this.#module, loaded?.parts) };
  }
  /** Every save, the newest first. Empty when the storage is closed, which `status` says. */
  async list(): Promise<Result & { readonly entries: readonly Entry[] }> {
    const answer = await this.#ask((own, id) => own.list(id));
    return { ...result(answer), entries: (answer.entries ?? []).map(shown) };
  }
  /** `restore` brings it back, until something else is saved there. */
  remove(slot: string): Promise<Result> { return this.#ask((own, id) => own.remove(id, slot)).then(result); }
  restore(slot: string): Promise<Result> { return this.#ask((own, id) => own.restore(id, slot)).then(result); }
  /** Everything of this game, also what `restore` would bring back. */
  removeAll(): Promise<Result> { return this.#ask((own, id) => own.removeAll(id)).then(result); }

  /** One save as one file, for a backup or another device. Give it to {@link offerFile}. */
  async take(slot: string): Promise<Result & { readonly file: Uint8Array | null }> {
    const answer = await this.#ask((own, id) => own.take(id, slot)), how = result(answer);
    return { ...how, file: how.ok ? answer.file ?? null : null };
  }
  /** Put such a file into a slot. It is checked first. */
  give(slot: string, file: Uint8Array | ArrayBuffer): Promise<Result> {
    const bytes = file instanceof ArrayBuffer ? new Uint8Array(file) : file;
    return this.#ask((own, id) => lend(this.#module, [bytes], (at) => own.give(id, slot, at!, bytes.length))).then(result);
  }

  /** Something is being written. Show it. */
  get busy(): boolean { return this.#alive().busy(); }
  /** Seconds since the last good save, or since the start. */
  get sinceSave(): number { return this.#alive().sinceSave(); }
  /** True when the browser promised to keep the saves also when it needs space. */
  get persistent(): boolean { return this.#alive().persistent(); }

  /** What has begun is still written. */
  dispose(): void {
    this.#native?.delete();
    this.#native = null;
    for (const { failed } of this.#waiting.values()) try { this.#alive(); } catch (error) { failed(error); }
    this.#waiting.clear();
  }

  #alive(): NativeSaves { return this.#native ?? fail('disposed', 'These saves were disposed. Open them again with openSaves'); }
  #parts(from: Parts | Readonly<Record<string, unknown>>): Parts {
    if (from instanceof Parts) return from;
    const own = (this.#own ??= this.parts()), members = Object.entries(from).filter(([, value]) => value !== undefined);
    for (const [name, value] of members) own.put(name, value);
    for (const name of own.names) if (!members.some(([kept]) => kept === name)) own.remove(name);
    return own;
  }
  #describe(own: NativeSaves, { title = '', place = '', played = 0, kind = 'manual', picture, more }: Facts): void {
    if (picture && !(picture.width > 0 && picture.height > 0 && picture.pixels.length === picture.width * picture.height * 4))
      fail('option', `picture has ${picture.pixels.length} bytes, not width × height × 4`);
    const extra = more === undefined ? null : encode(more, 'more');
    lend(this.#module, [picture?.pixels, extra], (pixels, at) =>
      own.describe(title, place, played, kind === 'quick', picture?.width ?? 0, picture?.height ?? 0, pixels!, at!, extra?.length ?? 0));
  }
  // The call reaches the module before this returns. While the page closes that is all the time there is.
  #ask(run: (own: NativeSaves, id: number) => void): Promise<Answer> {
    const own = this.#alive(), id = ++this.#last;
    const answer = new Promise<Answer>((done, failed) => this.#waiting.set(id, { done, failed }));
    try {
      guard(this.#module, what, () => run(own, id));
    } catch (error) {
      this.#waiting.delete(id);
      throw error;
    }
    if (!this.#pumping) this.#pumping = true, this.#later();
    return answer;
  }
  // A small step in each frame, as in C++. A hidden page has no frames, so a timer runs too.
  #later(): void {
    let done = false;
    const step = (): void => {
      if (done) return;
      done = true, clearTimeout(timer), cancelAnimationFrame(frame);
      this.#step();
    };
    const timer = setTimeout(step, 50), frame = requestAnimationFrame(step);
  }
  #step(): void {
    const own = this.#native;
    if (!own) return;
    let answers: Answer[] = [];
    try {
      answers = guard(this.#module, what, () => own.update());
    } catch (error) {
      for (const { failed } of this.#waiting.values()) failed(error);
      this.#waiting.clear();
    }
    for (const answer of answers) {
      this.#waiting.get(answer.id)?.done(answer);
      this.#waiting.delete(answer.id);
    }
    if (this.#waiting.size || own.busy()) this.#later();
    else this.#pumping = false;
  }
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
export async function openSaves(options: SavesOptions): Promise<Saves> { return new Saves(await load('openSaves', options), options); }

/** What a setting can be: what JSON holds. */
export type Setting = null | boolean | number | string | readonly Setting[] | { readonly [name: string]: Setting };

/** A setting that starts with `0.8` can be any number later. */
export type Kept<T extends Setting> = T extends boolean ? boolean : T extends number ? number : T extends string ? string : T;

/** What a player chose, kept from one visit to the next. Open it with {@link openSettings}. */
export class Settings {
  readonly #module: Module;
  #native: (NativeSettings & Owned) | null;
  #soon = false;
  /** @internal */
  constructor(module: Module, { game, studio = '', name = 'settings', memory = false }: SettingsOptions) {
    this.#module = module;
    this.#native = guard(module, what, () => new module.Settings(game, studio, name, memory));
  }

  /** `otherwise` when the player chose nothing, or when what is kept is of another type. */
  get<T extends Setting>(name: string, otherwise: T): Kept<T> {
    const bytes = this.#alive().get(name), kept = bytes && decode(bytes), kind = (value: unknown): string => value === null ? 'null' : Array.isArray(value) ? 'list' : typeof value;
    return (bytes && (otherwise === null || kind(kept) === kind(otherwise)) ? kept : otherwise) as Kept<T>;
  }
  /** Written by itself, right after the function that calls this. */
  set(name: string, value: Setting): void {
    const own = this.#alive(), bytes = encode(value, name);
    lend(this.#module, [bytes], (at) => guard(this.#module, what, () => own.set(name, at!, bytes.length)));
    this.#write();
  }
  has(name: string): boolean { return this.#alive().has(name); }
  /** Back to what the game starts with. */
  remove(name: string): boolean {
    const gone = this.#alive().remove(name);
    this.#write();
    return gone;
  }
  clear(): void {
    this.#alive().clear();
    this.#write();
  }
  get names(): readonly string[] { return this.#alive().names(); }
  /** Now. False when the browser refuses. */
  write(): boolean { return this.#alive().write(); }
  /** All of them as text. */
  get json(): string { return this.#alive().json(); }
  /** Take over all of them from such a text. False for anything else, and then nothing changes. */
  replace(json: string): boolean {
    const good = this.#alive().replace(json);
    if (good) this.#write();
    return good;
  }
  /** What was wrong with the stored text, in sentences. */
  get problems(): readonly string[] { return this.#alive().problems(); }
  dispose(): void { // Writes what is new.
    this.#native?.delete();
    this.#native = null;
  }

  #alive(): NativeSettings { return this.#native ?? fail('disposed', 'These settings were disposed. Open them again with openSettings'); }
  #write(): void {
    if (this.#soon) return;
    this.#soon = true;
    queueMicrotask(() => {
      this.#soon = false;
      this.#native?.write();
    });
  }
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
export async function openSettings(options: SettingsOptions): Promise<Settings> { return new Settings(await load('openSettings', options), options); }

/**
 * A small picture of the canvas for `Facts.picture`. Call it right after drawing, because a canvas forgets its
 * picture then: `renderer.render(0); const picture = takePicture(renderer.canvas);`. It cuts the sides, or the top and
 * the bottom, so that nothing is squeezed. Null when the canvas has no size yet.
 */
export function takePicture(canvas: HTMLCanvasElement | OffscreenCanvas, width = 320, height = 180): Picture | null {
  if (!canvas.width || !canvas.height) return null;
  const context = new OffscreenCanvas(width, height).getContext('2d', { willReadFrequently: true });
  if (!context) return null;
  const scale = Math.max(width / canvas.width, height / canvas.height), w = canvas.width * scale, h = canvas.height * scale;
  context.imageSmoothingQuality = 'high';
  context.drawImage(canvas, (width - w) / 2, (height - h) / 2, w, h);
  return { width, height, pixels: context.getImageData(0, 0, width, height).data };
}

/** Download bytes as a file, such as one of {@link Saves.take}. */
export function offerFile(name: string, file: Uint8Array): void {
  const link = document.createElement('a'), url = URL.createObjectURL(new Blob([file.slice()]));
  link.href = url, link.download = name;
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 60_000); // The download reads it a little later.
}
/** Let the player choose a file. Null when they choose none. Call it right after a click, or the browser refuses. */
export const askForFile = (): Promise<Uint8Array | null> => new Promise((done, failed) => {
  const input = document.createElement('input');
  input.type = 'file';
  input.addEventListener('change', () => { input.files?.[0] ? input.files[0].arrayBuffer().then((bytes) => done(new Uint8Array(bytes)), failed) : done(null); });
  input.addEventListener('cancel', () => done(null));
  input.click();
});
