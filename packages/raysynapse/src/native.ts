// The WebAssembly module: loading it, calling it and turning its exceptions into errors.
import { fail, RaySynapseError, type ErrorCode } from './errors.js';
import { readLayout, type Layout } from './options.js';
import { addresses, spare, unpack, type Group, type Packed } from './shaders.js';

/** The functions of native/bridge.cpp. bindings.test.mjs compares the names. */
export interface NativeRenderer {
  root(name: string): number;
  useBudget(): void;
  clearDraft(name: string): void;
  prepare(canvas: string, width: number, height: number, uncompressed: boolean): void;
  preparing(): number;
  compiling(): number;
  started(): boolean;
  cancel(): void;
  adopt(): void;
  select(cascades: number, distance: number, page: number, scale: number, history: number, reflections: boolean): void;
  setSunCascades(cascades: number, distance: number): void;
  resetHistory(): void;
  missing(reflections: boolean): string;
  setSky(width: number, height: number, pixels: number, turn: number, visible: boolean): void;
  setSkyFile(data: number, bytes: number, name: string, turn: number, visible: boolean): void;
  clearSky(): void;
  drawsSky(): boolean;
  load(data: number, bytes: number, name: string): number;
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
  reshape(model: number, first: number, count: number, positions: number, normals: number): boolean;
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
  opacity(object: number, value: number): boolean;
  show(object: number, visible: boolean): boolean;
  showPart(object: number, part: number, visible: boolean): boolean;
  play(object: number, clip: number, loop: boolean, fade: number): boolean;
  seek(object: number, seconds: number): boolean;
  clip(object: number): number;
  clipTime(object: number): number;
  clipFinished(object: number): boolean;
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
  updateOrbit(orbit: number, teleports: number, others: number, x: number, y: number, z: number, right: number, up: number, seconds: number): number;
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
  diffuseTechnique(): string;
  scatterMode(): string;
  focusBlur(): string;
  diffuseLimited(): boolean;
  diffuseBytes(): number;
  occlusionTraced(): boolean;
  coatMapsLimited(): boolean;
}
interface Functions {
  writeShader(name: string, text: string): void;
  readString(address: number): string;
  writeString(address: number, value: string): void;
  defaultsOf(index: number): number;
  layoutTable(): number;
  layoutSize(): number;
}
export interface Memory { HEAPU8: Uint8Array; HEAP32: Int32Array; HEAPU32: Uint32Array; HEAPF32: Float32Array; HEAPF64: Float64Array }
interface Module extends Functions, Memory {
  Renderer: new (gpuAnimation: boolean) => NativeRenderer & { delete(): void };
  specialHTMLTargets: Record<string, unknown>;
  _malloc(bytes: number): number;
  _free(address: number): void;
  getExceptionMessage(error: unknown): [type: string, message: string];
  decrementExceptionRefcount(error: unknown): void;
}

const wasm = (): URL => new URL('./raysynapse.wasm', import.meta.url);
const codes = new Map<string, Promise<WebAssembly.Module>>();
const packs = new Map<string, Promise<Packed>>();

/** Where a file of the package is: next to this script, or under `assetBase`. */
const locate = (path: string, own: () => URL, base: string | URL | undefined): string => {
  if (base === undefined) return own().href;
  const folder = new URL(base, globalThis.location?.href).href;
  return new URL(path, folder.endsWith('/') ? folder : folder + '/').href;
};

export async function download(url: string, init?: RequestInit): Promise<Response> {
  let response: Response;
  try {
    response = await fetch(url, init);
  } catch (cause) {
    if ((cause as Error)?.name === 'AbortError') throw cause;
    return fail('network', `Cannot download ${url}. Check the connection and that the address allows this page (CORS)`, cause);
  }
  return response.ok ? response : fail('network', `Cannot download ${url}. The server answered ${response.status}`);
}

/** Download a file of this package. A server that does not have it often answers with a page. */
async function own(url: string): Promise<Response> {
  const response = await download(url);
  if (!response.headers.get('content-type')?.startsWith('text/html')) return response;
  return fail('network', url.includes('/.vite/')
    ? "Vite moved the script of raysynapse away from its other files. Add optimizeDeps: { exclude: ['raysynapse'] } to vite.config and start Vite again"
    : `The server answered with a page instead of ${url}. Serve the dist folder of raysynapse as it is, or name its address with assetBase`);
}

/** Keep a download for the next renderer. A failed one is tried again next time. */
function once<T>(cache: Map<string, Promise<T>>, key: string, make: () => Promise<T>): Promise<T> {
  let made = cache.get(key);
  if (!made) {
    cache.set(key, (made = make()));
    made.catch(() => cache.delete(key));
  }
  return made;
}

const compile = (base?: string | URL): Promise<WebAssembly.Module> => {
  const url = locate('raysynapse.wasm', wasm, base);
  return once(codes, url, async () => {
    const response = await own(url);
    // Some servers send .wasm files without their type, which streaming refuses.
    return response.headers.get('content-type')?.startsWith('application/wasm') ? WebAssembly.compileStreaming(response) : WebAssembly.compile(await response.arrayBuffer());
  });
};
export const fetchGroup = (group: Group, base?: string | URL): Promise<Packed> => {
  const url = locate(`shaders/${group}.json`, addresses[group], base);
  return once(packs, url, async () => (await own(url)).json() as Promise<Packed>);
};
/** Start the downloads that a renderer needs, without waiting for them. */
export function preload(groups: readonly Group[], base?: string | URL): void {
  for (const started of [compile(base), ...groups.map((group) => fetchGroup(group, base))]) started.catch(() => {});
}

export class Native {
  readonly memory: Memory;
  readonly layout: Layout;
  readonly #module: Module;
  readonly #base: string | URL | undefined;
  readonly #written = new Set<Group>();
  #renderer: (NativeRenderer & { delete(): void }) | null = null;

  private constructor(module: Module, base: string | URL | undefined) {
    this.memory = this.#module = module;
    this.#base = base;
    const at = this.call('layoutTable') >> 2;
    this.layout = readLayout(module.HEAPU32.slice(at, at + this.call('layoutSize')));
  }

  static async create(device: GPUDevice, canvas: HTMLCanvasElement, gpuAnimation: boolean, base?: string | URL): Promise<Native> {
    // The script of the module loads with the first renderer, so importing the package costs little.
    const [{ default: createModule }, code] = await Promise.all([import('./raysynapse.js'), compile(base)]);
    const module = await new Promise<Module>((done, failed) => {
      createModule({
        preinitializedWebGPUDevice: device,
        instantiateWasm(imports: WebAssembly.Imports, use: (instance: WebAssembly.Instance, module: WebAssembly.Module) => void) {
          WebAssembly.instantiate(code, imports).then((instance) => use(instance, code), failed);
          return {};
        },
      }).then((made) => done(made as Module), failed);
    });
    const native = new Native(module, base);
    module.specialHTMLTargets['#raysynapse'] = canvas;
    native.#renderer = native.#guard(() => new module.Renderer(gpuAnimation));
    return native;
  }

  /** Give the module the programs of these groups. Each is written once. */
  async shaders(groups: readonly Group[]): Promise<void> {
    const missing = groups.filter((group) => !this.#written.has(group));
    const [base, ...rest] = await Promise.all([fetchGroup('base', this.#base), ...missing.map((group) => fetchGroup(group, this.#base))]);
    missing.forEach((group, i) => {
      if (this.#written.has(group) || !this.#renderer) return;
      for (const [name, text] of unpack(rest[i]!, base)) this.call('writeShader', name, text);
      this.#written.add(group);
    });
  }

  /** Make a pipeline, with the programs of these groups at hand. The engine names one that it misses, and then the spare groups load too. */
  async withShaders(groups: readonly Group[], make: () => void | Promise<void>): Promise<void> {
    await this.shaders(groups);
    try {
      await make();
    } catch (error) {
      if (!(error instanceof RaySynapseError) || !error.message.startsWith('Missing shader') || spare.every((group) => this.#written.has(group))) throw error;
      await this.shaders(spare);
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

  /** Copy arrays into the module for the length of one call. An absent array has address 0. */
  lend<T>(arrays: readonly (ArrayBufferView | null | undefined)[], use: (...addresses: number[]) => T): T {
    const held: number[] = [];
    try {
      return use(...arrays.map((array) => {
        if (!array) return 0;
        const at = this.#module._malloc(Math.max(1, array.byteLength));
        if (!at) fail('budget', `There is no memory left for ${array.byteLength} bytes`);
        held.push(at);
        this.memory.HEAPU8.set(new Uint8Array(array.buffer, array.byteOffset, array.byteLength), at);
        return at;
      }));
    } finally {
      for (const at of held) this.#module._free(at);
    }
  }

  delete(): void {
    this.#renderer?.delete();
    this.#renderer = null;
    delete this.#module.specialHTMLTargets['#raysynapse'];
  }

  #guard<T>(run: () => T, code?: ErrorCode): T {
    try {
      return run();
    } catch (error) {
      if (error instanceof RaySynapseError) throw error;
      if (error instanceof Error) return fail('internal', `The renderer stopped: ${error.message}`, error);
      const [type, message] = this.#module.getExceptionMessage(error);
      this.#module.decrementExceptionRefcount(error);
      if (/bad_alloc/.test(type)) return fail('budget', 'The browser gives this page no more memory');
      // The module gives C++ names in their short form. build.mjs checks that it still holds this one.
      if (type === 'N6engine5stage4FullE') return fail('budget', message);
      return fail(code ?? (/invalid_argument|out_of_range|length_error|domain_error/.test(type) ? 'option' : 'internal'), message || type);
    }
  }
}
