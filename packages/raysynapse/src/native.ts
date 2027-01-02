// The WebAssembly module of the renderer: loading it with its shaders and calling it.
import { fail, RaySynapseError, type ErrorCode } from './errors.js';
import { enums, structs } from './options.gen.js';
import { readLayout, type Layout, type Source } from './options.js';
import { addresses, spare, unpack, type Group, type Packed } from './shaders.js';
import { checkSurfaces, SurfaceNames, type Surfaces } from './surfaces.js';
import { compile, guard, lend, locate, once, own, start, type Memory, type Runtime } from './wasm.js';

/** The functions of native/bridge.cpp. bindings.test.mjs compares the names. */
export interface NativeRenderer {
  root(name: string): number;
  useBudget(): void;
  clearDraft(name: string): void;
  prepare(canvas: string, width: number, height: number, uncompressed: boolean, trackMemory: boolean): void;
  preparing(): number;
  compiling(): number;
  started(): boolean;
  cancel(): void;
  adopt(): void;
  select(cascades: number, distance: number, reach: number, page: number, scale: number, history: number, reflections: boolean): void;
  setSunCascades(cascades: number, distance: number): void;
  resetHistory(): void;
  setUpscale(): void;
  missing(reflections: boolean): string;
  firesToReserve(): number;
  placeSky(latitude: number, longitude: number, x: number, y: number, z: number, year: number, month: number, day: number, hour: number): void;
  followWeather(on: boolean): void;
  settleGround(seconds: number, pace: number): void;
  inspectWeather(): string;
  keepSky(slot: number): void;
  blendSky(sky: number, weather: number): void;
  setSky(width: number, height: number, pixels: number, turn: number, visible: boolean): void;
  setSkyFile(data: number, bytes: number, name: string, turn: number, visible: boolean): void;
  clearSky(): void;
  drawsSky(): boolean;
  addShader(name: string): void;
  addPicture(width: number, height: number, single: boolean): void;
  paint(picture: number, x: number, y: number, width: number, height: number, pixels: number, bytes: number, stride: number): void;
  load(data: number, bytes: number, name: string, pages: string): number;
  createMesh(name: string, vertices: number, positions: number, normals: number, uvs: number, colours: number, indices: number, index: number): number;
  createShape(shape: string, name: string, a: number, b: number, c: number, segments: number): number;
  unload(model: number): boolean;
  reserve(vertexBytes: number, draws: number): void;
  materialNames(model: number): string[];
  materialAt(model: number, index: number): number;
  clipNames(model: number): string[];
  duration(model: number, clip: number): number;
  animated(model: number): boolean;
  shareClips(model: number, library: number, scale: number): boolean;
  fitBodyShade(model: number, most: number): boolean;
  bakeThickness(model: number, material: string, most: number, size: number): boolean;
  fitCornea(model: number, material: string): boolean;
  triangles(model: number): Float32Array | null;
  reshape(model: number, first: number, count: number, positions: number, normals: number, uvs: number, colours: number): boolean;
  setTexture(model: number, material: string, map: number, width: number, height: number, pixels: number): boolean;
  bounds(model: number, clip: number, seconds: number): number;
  spawn(model: number): number;
  remove(object: number): boolean;
  alive(object: number): boolean;
  loaded(model: number): boolean;
  moves(count: number): number;
  applyMoves(count: number): void;
  tint(object: number, r: number, g: number, b: number): boolean;
  glow(object: number, r: number, g: number, b: number): boolean;
  layers(object: number, mask: number): boolean;
  outline(object: number, number: number): boolean;
  cutaway(object: number, opens: boolean): boolean;
  weathers(object: number, takes: boolean): boolean;
  opacity(object: number, value: number): boolean;
  parameters(object: number, own: boolean, x: number, y: number, z: number, w: number): boolean;
  pickable(object: number, on: boolean): void;
  show(object: number, visible: boolean): boolean;
  showPart(object: number, part: number, visible: boolean): boolean;
  play(object: number, clip: number, loop: boolean, fade: number): boolean;
  seek(object: number, seconds: number): boolean;
  clip(object: number): number;
  clipTime(object: number): number;
  clipFinished(object: number): boolean;
  jointNames(model: number): string[];
  skeleton(model: number): Uint8Array | null;
  pose(object: number, joints: number, count: number, weights: number, morphs: number): boolean;
  joint(object: number, index: number): number;
  faceNames(object: number): string[];
  faceSet(object: number, name: string, amount: number, seconds: number): void;
  faceClear(object: number, seconds: number): void;
  faceAmount(object: number, name: string): number;
  faceHas(object: number, name: string): boolean;
  faceLook(object: number, x: number, y: number, z: number): void;
  faceAhead(object: number): void;
  faceLooks(object: number): boolean;
  faceBlink(object: number): void;
  faceMouth(): number;
  faceSpeak(object: number): void;
  faceBlinking(object: number): number;
  faceGaze(object: number): number;
  faceSpeech(object: number): number;
  setFaceSpeech(object: number, amount: number): void;
  draftFace(object: number): number;
  faceExpression(name: string, blink: number, gaze: number, speech: number): void;
  faceKeys(list: number): void;
  faceKey(shape: string, weight: number): void;
  faceJoint(object: number, which: number, name: string): void;
  useFace(object: number): void;
  swingAt(count: number): number;
  swing(object: number, parts: boolean): number;
  swingWind(object: number): number;
  setSwingWind(object: number, x: number, y: number, z: number): void;
  swingAir(object: number): number;
  setSwingAir(object: number, perSecond: number): void;
  swingRest(object: number): void;
  debugAt(count: number): number;
  debugShape(kind: number, count: number, channel: number): void;
  debugMesh(points: number, count: number, indices: number, corners: number, channel: number): void;
  debugText(words: string, screen: boolean, channel: number): void;
  debugPut(records: number, count: number, channel: number): void;
  debugFrame(seconds: number): void;
  debugStep(begins: boolean): void;
  debugSet(on: boolean, frozen: boolean): void;
  debugClear(): void;
  debugChannel(name: string): number;
  debugShow(channel: number, shown: boolean): boolean;
  makeFire(): number;
  fireAt(fire: number): number;
  firePart(fire: number, part: number, count: number): number;
  firePattern(fire: number, texels: number, width: number, height: number, length: number): void;
  fireLamps(fire: number, lamps: number, count: number): void;
  removeFire(fire: number): void;
  checkFire(fire: number, lights: number): string;
  clearLayers(): void;
  addLayer(tiling: number): void;
  layerMap(map: number, width: number, height: number, pixels: number): void;
  wantLayers(): void;
  layersReady(): boolean;
  makeGround(name: string, columns: number, rows: number, metres: number, codes: number, weights: number): number;
  groundModel(ground: number): number;
  groundObject(ground: number): number;
  editGround(ground: number, column: number, row: number, columns: number, rows: number, metres: number): number;
  paintGround(ground: number, column: number, row: number, columns: number, rows: number, weights: number): number;
  groundHeight(ground: number, x: number, z: number): number;
  groundRay(ground: number, x: number, y: number, z: number, dx: number, dy: number, dz: number, reach: number): number;
  groundCost(ground: number): number;
  groundHeights(ground: number): number;
  removeGround(ground: number): void;
  readLevel(data: number, bytes: number, name: string, pages: string): number;
  buildLevel(level: number, models: number): boolean;
  levelNodes(level: number): object;
  levelShots(level: number): object[];
  levelLights(level: number): number;
  levelLightCount(level: number): number;
  levelSun(level: number): number;
  levelCamera(level: number, camera: number, aspect: number): number;
  levelKeys(level: number, shot: number): number;
  clearLevel(level: number): void;
  removeLevel(level: number): void;
  detail(): number;
  setDetail(pixels: number): void;
  lightsAt(count: number): number;
  changeLights(): void;
  setShadeDistance(metres: number): void;
  surfacesAt(count: number): number;
  planesAt(count: number): number;
  advance(seconds: number): string;
  draw(width: number, height: number, cut: boolean, shot: number): void;
  pick(u: number, v: number): number;
  cast(x: number, y: number, z: number, dx: number, dy: number, dz: number, reach: number): number;
  project(x: number, y: number, z: number): number;
  makeOrbit(): number;
  orbitAt(orbit: number): number;
  bodiesAt(count: number): number;
  updateOrbit(orbit: number, teleports: number, others: number, x: number, y: number, z: number, radius: number, right: number, up: number, seconds: number): number;
  makeFilm(shots: number): number;
  filmShot(film: number, shot: number, keys: number): number;
  filmKeys(film: number, shot: number): number;
  finishFilm(film: number): number;
  filmTime(film: number): number;
  filmShown(film: number): number;
  filmPlays(film: number): boolean;
  playFilm(film: number, seconds: number): void;
  stopFilm(film: number): void;
  updateFilm(film: number, seconds: number): void;
  filmPassed(film: number, seconds: number): boolean;
  filmState(film: number): number;
  makeRail(points: number, count: number): number;
  railLength(rail: number): number;
  railAt(rail: number, metres: number): number;
  railNearest(rail: number, x: number, y: number, z: number): number;
  lookAt(x: number, y: number, z: number, tx: number, ty: number, tz: number, roll: number): number;
  withinPlace(x: number, y: number, z: number, qx: number, qy: number, qz: number, qw: number): number;
  nameCamera(name: string): number;
  offerCamera(camera: number): void;
  ignoreWalls(objects: number, count: number): void;
  setWalls(scene: boolean, ask: ((x: number, y: number, z: number, dx: number, dy: number, dz: number, reach: number) => number) | null): void;
  stepCameras(seconds: number, width: number, height: number, near: number, far: number): number;
  shakeCamera(strength: number): void;
  cutCameras(): void;
  shownCamera(): number;
  cameraLives(camera: number): boolean;
  cameraProgress(): number;
  cameraChange(): number;
  cameraPulled(): number;
  cameraDistance(): number;
  whyCamera(): string;
  state(name: string): number;
  memory(): string;
  diffuseTechnique(): string;
  scatterMode(): string;
  focusBlur(): string;
  diffuseLimited(): boolean;
  diffuseBytes(): number;
  occlusionTraced(): boolean;
  contactShadows(): boolean;
  contactLamps(): number;
  coatMapsLimited(): boolean;
}
interface Functions {
  writeShader(name: string, text: string): void;
  readString(address: number): string;
  readView(address: number): string;
  writeString(address: number, value: string): void;
  defaultsOf(index: number): number;
  optionalValue(index: number, at: number): number;
  optionalSet(index: number, at: number, present: boolean): number;
  layoutTable(): number;
  layoutSize(): number;
  profileStart(target: number, hitch: number, hold: boolean, frames: number, spans: number): void;
  profileStop(): void;
  profileRuns(): boolean;
  profileFrame(): void;
  profileSkip(): void;
  profileName(text: string): number;
  profileOpen(name: number): void;
  profileClose(): void;
  profileCount(name: number, value: number): void;
  profileText(kind: number, newest: number): string;
}
interface Module extends Functions, Runtime {
  Renderer: new (gpuAnimation: boolean) => NativeRenderer & { delete(): void };
  specialHTMLTargets: Record<string, unknown>;
  raysynapseUpscaleGroups?: Map<string, { state: number; error: string }>;
}

const module = (base?: string | URL): Promise<WebAssembly.Module> => compile(locate('raysynapse.wasm', () => new URL('./raysynapse.wasm', import.meta.url), base));
const packs = new Map<string, Promise<Packed>>();

export const fetchGroup = (group: Group, base?: string | URL): Promise<Packed> => {
  const url = locate(`shaders/${group}.json`, addresses[group], base);
  return once(packs, url, async () => (await own(url)).json() as Promise<Packed>);
};
/** Start the downloads that a renderer needs, without waiting for them. */
export function preload(groups: readonly Group[], base?: string | URL): void {
  for (const started of [module(base), ...groups.map((group) => fetchGroup(group, base))]) started.catch(() => {});
}

export class Native implements Source {
  readonly memory: Memory;
  readonly layout: Layout;
  readonly names = new SurfaceNames();
  readonly optional = {
    value: (index: number, at: number): number => this.call('optionalValue', index, at),
    set: (index: number, at: number, present: boolean): number => this.call('optionalSet', index, at, present),
  };
  readonly #module: Module;
  readonly #base: string | URL | undefined;
  readonly #written = new Set<Group>();
  readonly #air = new Set<string>(); // Programs from an air group. Another source must not replace them.
  #renderer: (NativeRenderer & { delete(): void }) | null = null;

  private constructor(module: Module, base: string | URL | undefined) {
    this.memory = this.#module = module;
    this.#base = base;
    const at = this.call('layoutTable') >> 2;
    this.layout = readLayout(module.HEAPU32.slice(at, at + this.call('layoutSize')), structs, enums);
  }

  static async create(device: GPUDevice, canvas: HTMLCanvasElement, gpuAnimation: boolean, base?: string | URL): Promise<Native> {
    // The script of the module loads with the first renderer, so that the import of the package stays small.
    const [{ default: create }, code] = await Promise.all([import('./raysynapse.js'), module(base)]);
    const made = await start<Module>(create, code, { preinitializedWebGPUDevice: device });
    const native = new Native(made, base);
    made.specialHTMLTargets['#raysynapse'] = canvas;
    native.#renderer = native.#guard(() => new made.Renderer(gpuAnimation));
    return native;
  }

  /** Give the module the programs of these groups. Each is written once. */
  async shaders(groups: readonly Group[]): Promise<void> {
    const missing = groups.filter((group) => !this.#written.has(group));
    const optional = (group: Group): boolean => group === 'upscaling' || group.startsWith('upscale-');
    let failed = this.#module.raysynapseUpscaleGroups?.get('/shaders/upscaling')?.state === -1;
    const refused = (error: unknown, group: Group): null => {
      failed = true;
      (this.#module.raysynapseUpscaleGroups ??= new Map()).set('/shaders/upscaling', { state: -1, error: error instanceof Error ? error.message : String(error) });
      this.#written.add(group);
      return null;
    };
    const base = await fetchGroup('base', this.#base);
    const rest = await Promise.all(missing.map(async (group) => {
      try {
        const pack = await fetchGroup(group, this.#base);
        if (pack.parent && (!group.startsWith('upscale-') || pack.parent !== group.slice('upscale-'.length) || !(pack.parent in addresses)))
          fail('internal', `Shader group ${group} has an invalid shared camera group`);
        const parent = pack.parent ? await fetchGroup(pack.parent, this.#base) : undefined;
        return { pack, parent };
      } catch (error) { if (optional(group)) return refused(error, group); throw error; }
    }));
    missing.forEach((group, i) => {
      const loaded = rest[i];
      if (this.#written.has(group) || !this.#renderer || !loaded) return;
      const air = group.startsWith('air-') || group.startsWith('upscale-air-');
      try {
        for (const [file, text] of unpack(loaded.pack, base, loaded.parent)) {
          const name = optional(group) ? `upscaling/${file}` : file;
          if (air) this.#air.add(name);
          else if (this.#air.has(name)) continue;
          this.call('writeShader', name, text);
        }
      } catch (error) { if (optional(group)) { refused(error, group); return; } throw error; }
      this.#written.add(group);
    });
    // Publish readiness only after the core and every selected biased camera were installed.
    // A failed optional group never prevents ordinary programs from drawing the fallback.
    if (!failed && this.#module.raysynapseUpscaleGroups?.get('/shaders/upscaling')?.state !== -1 && missing.some(optional))
      (this.#module.raysynapseUpscaleGroups ??= new Map()).set('/shaders/upscaling', { state: 1, error: '' });
  }

  /** Give the module the surface shaders of the game. Once, before the first pipeline. */
  async surfaces(pack: Surfaces): Promise<void> {
    const base = await fetchGroup('base', this.#base);
    checkSurfaces(pack, base);
    for (const [name, text] of unpack(pack, base)) this.call('writeShader', name, text);
    for (const { name, behind } of pack.shaders) {
      this.run('addShader', name);
      this.names.list.push(name);
      this.names.behind ||= behind;
    }
  }

  /** Create a pipeline with the programs of these groups loaded. When the engine reports a missing one, the spare groups are loaded too. */
  async withShaders(groups: readonly Group[], make: () => void | Promise<void>): Promise<void> {
    await this.shaders(groups);
    try {
      await make();
    } catch (error) {
      if (!(error instanceof RaySynapseError) || !error.message.startsWith('Missing shader') || spare.every((group) => this.#written.has(group))) throw error;
      const extra = this.#written.has('upscaling') ? [...spare, ...spare.map((group) => `upscale-${group}` as Group).filter((group) => group in addresses)] : spare;
      await this.shaders(extra);
      await make();
    }
  }

  call<K extends keyof Functions>(name: K, ...values: Parameters<Functions[K]>): ReturnType<Functions[K]> {
    return this.#guard(() => (this.#module[name] as (...all: unknown[]) => ReturnType<Functions[K]>)(...values));
  }
  run<K extends keyof NativeRenderer>(name: K, ...values: Parameters<NativeRenderer[K]>): ReturnType<NativeRenderer[K]> {
    return this.attempt(undefined, name, ...values);
  }
  /** Like run, with the code of an error that the input of the caller caused. */
  attempt<K extends keyof NativeRenderer>(code: ErrorCode | undefined, name: K, ...values: Parameters<NativeRenderer[K]>): ReturnType<NativeRenderer[K]> {
    const renderer = this.#renderer ?? fail('disposed', 'This renderer was disposed. Make a new one with createRenderer');
    return this.#guard(() => (renderer[name] as (...all: unknown[]) => ReturnType<NativeRenderer[K]>)(...values), code);
  }

  readString(at: number): string { return this.call('readString', at); }
  readView(at: number): string { return this.call('readView', at); }
  writeString(at: number, value: string): void { this.call('writeString', at, value); }
  defaultsOf(index: number): number { return this.call('defaultsOf', index); }

  /** Copy arrays into the module for the length of one call. An absent array has address 0. */
  lend<T>(arrays: readonly (ArrayBufferView | null | undefined)[], use: (...addresses: number[]) => T): T { return lend(this.#module, arrays, use); }

  delete(): void {
    this.#renderer?.delete();
    this.#renderer = null;
    delete this.#module.specialHTMLTargets['#raysynapse'];
  }

  #guard<T>(run: () => T, code?: ErrorCode): T { return guard(this.#module, 'The renderer', run, code); }
}
