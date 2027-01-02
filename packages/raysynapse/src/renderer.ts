import { Camera, type Look } from './camera.js';
import { Cameras } from './cameras.js';
import { Debug } from './debug.js';
import { autoSteps, pacer, refreshRate, renderSize, type Pacer } from './device-support.js';
import { fail, RaySynapseError } from './errors.js';
import { components } from './math.js';
import { Native, preload } from './native.js';
import { readImage, type Pixels } from './images.js';
import { Lights, Model, SceneObject, type Light, type SpawnOptions } from './objects.js';
import { enums, type BodyShade, type Budget, type Effects, type IndirectSurface, type LightGrid, type Lighting, type LightSettings, type Material, type Output, type Quality, type ReflectionPlane, type Structs, type ViewSettings } from './options.gen.js';
import { assign, makeView, replace, snapshot } from './options.js';
import { bouncesWith, canvasShare, daylight, effectsOf, firstStep, levels, look, mostPixels, reserved, steps, stepTable, topOf, wideMaps } from './presets.js';
import { Profiler, readMemory, type MemoryReport } from './profiler.js';
import { forget, register } from './registry.js';
import { draftGround, Fires, Level as SceneLevel, Terrain, type Fire, type FireOptions, type LevelOptions, type TerrainOptions } from './scenery.js';
import { groupsFor } from './shaders.js';
import { fetchSurfaces, type PaintedPart, type PaintedPicture } from './surfaces.js';
import { applySky, type SkyMood, type SkyOptions, type SkyPlace, type SkySource, type SkyTime } from './sky.js';
import { takeDevice, type Started, type Support } from './support.js';
import type { Device, Input, Level, Vec3, Vector2Tuple, Vector3Tuple } from './types.js';
import { download } from './wasm.js';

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
  readonly indirectLight: { readonly technique: string; readonly limited: boolean; readonly bytes: number };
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
  box: { readonly size?: Vec3 };
  plane: { readonly width?: number; readonly height?: number; readonly segments?: number };
  sphere: { readonly radius?: number; readonly segments?: number };
  cylinder: { readonly top?: number; readonly bottom?: number; readonly height?: number; readonly segments?: number };
  cone: { readonly radius?: number; readonly height?: number; readonly segments?: number };
  capsule: { readonly radius?: number; readonly length?: number; readonly segments?: number };
  torus: { readonly radius?: number; readonly tube?: number; readonly segments?: number };
  ring: { readonly inner?: number; readonly outer?: number; readonly segments?: number };
  circle: { readonly radius?: number; readonly segments?: number };
  tetrahedron: { readonly radius?: number; readonly detail?: number };
  octahedron: { readonly radius?: number; readonly detail?: number };
  icosahedron: { readonly radius?: number; readonly detail?: number };
  dodecahedron: { readonly radius?: number; readonly detail?: number };
}
const shapes: { readonly [K in keyof Shapes]: readonly (readonly [field: string, fallback: number])[] } = {
  box: [], plane: [['width', 1], ['height', 1]], sphere: [['radius', 0.5]], cylinder: [['top', 0.5], ['bottom', 0.5], ['height', 1]],
  cone: [['radius', 0.5], ['height', 1]], capsule: [['radius', 0.5], ['length', 1]], torus: [['radius', 0.5], ['tube', 0.2]],
  ring: [['inner', 0.25], ['outer', 0.5]], circle: [['radius', 0.5]],
  tetrahedron: [['radius', 0.5]], octahedron: [['radius', 0.5]], icosahedron: [['radius', 0.5]], dodecahedron: [['radius', 0.5]],
};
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

const owners = new WeakMap<HTMLCanvasElement, { ending: boolean; done: Promise<void> }>();
const wait = (milliseconds: number): Promise<void> => new Promise((go) => setTimeout(go, milliseconds));
const floats = (value: Float32Array | readonly number[] | undefined, name: string, size: number, count?: number): Float32Array | null => {
  if (value === undefined) return null;
  const out = value instanceof Float32Array ? value : Float32Array.from(value);
  if (out.length % size || (count !== undefined && out.length !== count * size)) fail('option', `${name} takes ${size} numbers for each vertex`);
  return out;
};

/** Name the first invalid number of a mesh. */
const strange = (values: Float32Array | null, name: string, size: number, most: number): string | null => {
  const at = values?.findIndex((value) => !(value <= most && value >= (name === 'colours' ? 0 : -most))) ?? -1;
  return at < 0 ? null : `${name} of vertex ${Math.floor(at / size)} has the number ${values![at]}${name === 'colours' ? '. A colour goes from 0 to 1. For something that shines, set emissive in its material' : ''}`;
};

const fetchFile = async (source: string | URL | ArrayBuffer | Uint8Array | Blob, name: string | undefined, kind: string, signal?: AbortSignal): Promise<{ address: string | null; title: string; bytes: Uint8Array; magic: string }> => {
  const address = typeof source === 'string' || source instanceof URL ? String(source) : null;
  const title = name ?? (address ? decodeURIComponent(address.split(/[?#]/)[0]!.split('/').at(-1)!) || address : source instanceof Blob && 'name' in source ? String(source.name) : kind);
  let bytes: Uint8Array;
  if (address) bytes = new Uint8Array(await (await download(address, signal ? { signal } : {})).arrayBuffer());
  else bytes = source instanceof Uint8Array ? source : new Uint8Array(source instanceof Blob ? await source.arrayBuffer() : (source as ArrayBuffer));
  const magic = String.fromCharCode(...bytes.subarray(0, 4));
  if (/^\s*</.test(magic)) fail('asset', `${title} is a web page, not a ${kind}. The address may be wrong: the server answered with HTML`);
  return { address, title, bytes, magic };
};

/** Draws one scene into one canvas. Make it with {@link createRenderer}. */
export class Renderer {
  readonly canvas: HTMLCanvasElement;
  /** The camera of the picture. Set it directly, or use `cameras`. */
  readonly camera = new Camera();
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
  /** @internal */
  readonly _inside: {
    readonly native: Native; readonly moved: SceneObject[]; readonly touch: () => void;
    /** `maxTextureDimension2D` of the device. */
    readonly textureLimit: number;
    remove(id: number): void; unload(model: Model, id: number): void; forget(models: readonly Model[]): void;
    /** For cli/page.js: whether something is still on its way to the picture, a place to look from that the game does not know of, frames that
     *  only play, and one level instead of 'auto', so that a busy computer changes no picture. */
    busy(): boolean; begun(): boolean; look(from: Look | null): void; rest(on: boolean): void; steady(level: Level | null): void;
  };

  readonly #native: Native;
  readonly #quality: Quality;
  readonly #objects = new Map<number, SceneObject>();
  readonly #lights: Lights;
  readonly #fires: Fires;
  readonly #onError: (error: RaySynapseError) => void;
  readonly #limit: number;
  readonly #tracked: boolean;
  readonly #base: string | URL | undefined;
  readonly #ending: { ending: boolean; done: Promise<void> };
  readonly #refused = new Set<string>();
  readonly #reported = new Set<string>();
  readonly #penumbra: number;
  /** Whether the quality level allows bounce light. */
  #bounce = true;
  /** Whether the exposure comes from the level and not from the game. */
  #meters = true;
  #rests = false; // Frames play without a picture, and a cut among them waits for the next picture.
  #cutWaits = false;
  #at: number; // Index in `steps`.
  #auto: boolean;
  #pace: Pacer | null = null;
  #upscaling = false;
  #autoSteps: ReturnType<typeof autoSteps> = []; // The entries of `steps` that `#pace` uses.
  readonly #upscaler: Structs['UpscaleState'];
  #pixels = 0; // Of the whole picture on the display, without the share of a step.
  #frames: readonly number[] = []; // Times of animation frames before the first picture, for the rate of the display.
  #sun: SunShadows = {};
  #follows = false;
  #shadeDistance = 0;
  #disposed = false;
  #lost: RaySynapseError | null = null;
  #touched = true;
  #preparing = false;
  #rebuild = false;
  #jobs: (() => void)[] = [];
  #watch: ResizeObserver | null = null;
  #frame = 0;
  #last = 0;
  #callback: ((seconds: number, time: number) => void) | null = null;
  #time = 0;
  #width = 16;
  #height = 16;
  #centre: Vector3Tuple | null = null;
  readonly #pictures: readonly (PaintedPicture & PaintedPart)[];
  #ground = false; // Whether terrain with layers was created.
  #loading = 0; // Number of models, levels and skies that are loading.

  private constructor(options: RendererOptions, started: Started, native: Native, ending: { ending: boolean; done: Promise<void> }) {
    const touch = (): void => { this.#touched = true; };
    this.canvas = options.canvas;
    this.device = started.device as Device;
    this.support = started.support;
    this.#native = native;
    this.#ending = ending;
    this.#base = options.assetBase;
    this.#pictures = [...options.pictures ?? []];
    this.#tracked = options.trackMemory === true;
    this.profiler = new Profiler(native);
    this.#limit = started.device.limits.maxTextureDimension2D;
    this.#onError = options.onError ?? ((error) => console.error(error));
    this._inside = {
      native, moved: [], touch, textureLimit: this.#limit,
      remove: (id) => { native.run('remove', id); this.#objects.delete(id); },
      unload: (model, id) => {
        native.run('unload', id);
        this._inside.forget([model]);
      },
      forget: (models) => { for (const [key, object] of this.#objects) if (models.includes(object.model)) this.#objects.delete(key); },
      begun: () => this.#started,
      busy: () => !this.#started || this.#preparing || this.#loading > 0 || !!this.#missing().length || (this.stats.images?.waiting ?? 0) > 0,
      look: (from) => { this.camera._look = from; this.camera.cut(); },
      rest: (on) => { this.#rests = on; },
      steady: (level) => { if (level || this.#auto) this.setQuality(level ?? this.support.quality); },
    };
    const root = <K extends keyof Structs>(struct: K, name: string): Structs[K] => {
      const at = native.run('root', name);
      return makeView(native, struct, () => (this.#disposed ? fail('disposed', 'This renderer was disposed. Make a new one with createRenderer') : at), name, touch);
    };
    this.#quality = root('Quality', 'quality');
    this.#upscaler = makeView(native, 'UpscaleState', () => native.run('state', 'upscale'), 'UpscaleState');
    this.effects = root('Effects', 'effects');
    this.lighting = root('Lighting', 'lighting');
    this.view = root('ViewSettings', 'view');
    this.output = root('Output', 'output');
    this.lightGrid = root('LightGrid', 'lightGrid');
    this.bodyShade = root('BodyShade', 'bodyShade');
    this.#lights = new Lights(this);
    this.#fires = new Fires(this, this.#lights);
    this.cameras = new Cameras({ native, camera: this.camera, size: () => [this.#width, this.#height], touch, flush: () => this.#flush() });
    this.debug = new Debug({ native, camera: this.camera, aspect: () => this.#width / this.#height, touch });
    this.#penumbra = this.effects.penumbra;
    const asked = options.quality ?? 'auto';
    this.#at = firstStep(asked === 'auto' ? started.support.quality : asked);
    this.#auto = asked === 'auto';
    if (options.budget) {
      assign(makeView(native, 'Budget', () => native.run('root', 'budget'), 'budget'), options.budget);
      native.run('useBudget');
    }
    assign(this.#quality, reserved);
    // Created at once when the quality level uses it. Another level requests it later.
    this.#bounce = bouncesWith(options.pipeline);
    this.#quality.diffuseGrid = this.#bounce && levels[this.#level].bounceLight;
    assign(this.#quality, options.pipeline);
    assign(this.lighting, daylight);
    assign(this.lighting, options.lighting);
    assign(this.effects, look);
    for (const [path, value] of effectsOf(this.#level, this.#penumbra, this.#bounce)) this.#setEffect(path, value);
    if (options.effects) {
      const { finish, exposure, ...rest } = options.effects;
      assign(this.effects, rest);
      // Omitted fields keep their current values.
      if (finish) assign(this.effects.finish, finish);
      if (exposure) assign(this.effects.exposure, exposure);
      this.#meters = exposure?.mode === undefined;
    }
    let settle!: () => void, broke!: (error: unknown) => void;
    this.ready = new Promise<void>((done, failed) => { [settle, broke] = [done, failed]; });
    this.ready.catch(() => {});
    this.#first = { settle, broke };
    void started.device.lost.then((info) => {
      if (this.#disposed) return;
      this.#lost = new RaySynapseError('device-lost', `The graphics device was lost${info.message ? `: ${info.message.replace(/\.+$/, '')}` : ''}. Dispose this renderer and make a new one`);
      this.stop();
      this.#first.broke(this.#lost);
      this.#onError(this.#lost);
    });
    started.device.addEventListener('uncapturederror', (event) => this.#report(new RaySynapseError('internal', `The graphics device refused a command: ${event.error.message}`)));
  }
  #first: { settle: () => void; broke: (error: unknown) => void };

  /** @internal */
  static async _create(options: RendererOptions): Promise<Renderer> {
    const { canvas, signal, assetBase } = options;
    if (typeof document === 'undefined') fail('unsupported', 'RaySynapse draws in a browser. Call createRenderer from code that runs in the page, not on the server');
    if (!(canvas instanceof HTMLCanvasElement)) fail('option', 'createRenderer needs { canvas } with a <canvas> element of the page');
    const known: Record<keyof RendererOptions, true> = { canvas: true, quality: true, sky: true, skyOptions: true, effects: true, lighting: true, budget: true, pipeline: true, shaders: true, pictures: true, animation: true, resize: true, trackMemory: true, assetBase: true, signal: true, onError: true };
    for (const key of Object.keys(options)) if (!Object.hasOwn(known, key)) fail('option', `createRenderer has no option ${key}. It takes ${Object.keys(known).join(', ')}`);
    for (const [name, allowed] of [['quality', ['auto', 'low', 'medium', 'high']], ['animation', ['gpu', 'cpu']], ['resize', ['auto', 'manual']]] as const)
      if (options[name] !== undefined && !(allowed as readonly string[]).includes(options[name]!)) fail('option', `${name} takes ${allowed.map((v) => `'${v}'`).join(', ')}, not '${options[name]}'`);
    signal?.throwIfAborted();
    const surfaces = options.shaders === undefined ? null : fetchSurfaces(options.shaders);
    surfaces?.catch(() => {}); // Loading starts early. Errors are handled at the later await.

    // A canvas has one renderer at a time. Wait until the previous one is disposed.
    const before = owners.get(canvas);
    if (before && !before.ending) fail('option', 'This canvas already has a renderer. Dispose it first, or use another canvas');
    let finished!: () => void;
    const ending = { ending: false, done: new Promise<void>((done) => { finished = done; }) };
    owners.set(canvas, ending);
    const abort = (): void => { ending.ending = true; };
    signal?.addEventListener('abort', abort, { once: true });
    const frames: number[] = [];
    let started: Started | null = null, native: Native | null = null, renderer: Renderer | null = null;
    try {
      await before?.done;
      signal?.throwIfAborted();
      started = await takeDevice();
      signal?.throwIfAborted();
      const tick = (now: number): void => {
        if (ending.ending || (renderer && renderer.#started)) return;
        if (frames.push(now) > 240) frames.shift();
        requestAnimationFrame(tick);
      };
      requestAnimationFrame(tick);
      const draws = options.sky !== null && (options.skyOptions?.visible ?? options.sky !== undefined);
      const level = options.quality === undefined || options.quality === 'auto' ? started.support.quality : options.quality;
      preload(groupsFor({ ...reserved, diffuseGrid: bouncesWith(options.pipeline) && levels[level].bounceLight, ...options.pipeline } as Partial<Quality>, draws), assetBase);
      native = await Native.create(started.device, canvas, options.animation !== 'cpu', assetBase);
      const own = await surfaces, reads = own?.shaders.find((shader) => shader.pictures > (options.pictures?.length ?? 0));
      if (reads) fail('option', `The surface shader ${reads.name} reads hostPicture${reads.pictures - 1}. Give createRenderer({ pictures: [${Array(reads.pictures).fill('{ width: 256, height: 256 }').join(', ')}] })`);
      if (options.pictures?.length && !own) fail('option', 'Only your own surface shaders read pictures. Give createRenderer({ shaders }) too');
      if (own) await native.surfaces(own);
      for (const { width, height, format = 'rgba8' } of options.pictures ?? []) {
        if (!['rgba8', 'r8'].includes(format)) fail('option', `The format of a picture is 'rgba8' or 'r8', not '${String(format)}'`);
        native.run('addPicture', width, height, format === 'r8');
      }
      signal?.throwIfAborted();
      renderer = new Renderer(options, started, native, ending);
      register(renderer);
      renderer.#finished = finished;
      renderer.#frames = frames;
      await applySky(native, options.sky === undefined ? {} : options.sky, { visible: options.sky !== undefined, ...options.skyOptions }, assetBase, signal);
      // Clouds belong to a pipeline, and a second pipeline would recompute them visibly. The first one therefore
      // reserves everything.
      if (renderer.#quality.openSky) renderer.#reserve([...renderer.#missing(), ...(levels[level].reflections ? ['screenReflections'] : [])]);
      await native.shaders(groupsFor(renderer.#quality, native.run('drawsSky'), false, native.names.behind));
      signal?.throwIfAborted();
      if (options.resize !== 'manual') renderer.#follow();
      else renderer.resize(canvas.width, canvas.height);
      await renderer.#make((run) => run());
      signal?.throwIfAborted();
      signal?.removeEventListener('abort', abort);
      signal?.addEventListener('abort', () => void renderer!.dispose(), { once: true });
      void renderer.#prepareFirst();
      return renderer;
    } catch (error) {
      ending.ending = true;
      if (renderer) await renderer.dispose();
      else {
        native?.delete();
        started?.device.destroy();
        finished();
      }
      if (owners.get(canvas) === ending) owners.delete(canvas);
      throw error;
    }
  }
  #finished: () => void = () => {};

  // ---- Content ----

  /**
   * Load a model from its address or bytes: `.glb`, `.gltf`, `.vrm`, `.fbx`, `.obj`, `.stl`, `.ply` or `.usdz`,
   * or a pack made by the command line tools. Load it once and {@link spawn} it many times.
   */
  load(source: string | URL | ArrayBuffer | Uint8Array | Blob, options: LoadOptions = {}): Promise<Model> { return this.#during(() => this.#load(source, options)); }
  async #load(source: string | URL | ArrayBuffer | Uint8Array | Blob, { name, files = [], pages, animated, signal }: LoadOptions): Promise<Model> {
    this.#alive();
    signal?.throwIfAborted();
    const { address, title, magic, ...read } = await fetchFile(source, name, 'model', signal);
    let { bytes } = read, notes: readonly string[] = [];
    if (magic === 'LEVE') fail('asset', `${title} is a level. Load it with renderer.loadLevel`);
    if (magic !== 'SKIN' && magic !== 'SCEN') {
      const { importModel } = await import('./importer.js');
      ({ bytes, notes } = await importModel(bytes, title, address, this.#base, [...files], signal, { animated }));
    }
    signal?.throwIfAborted();
    this.#alive();
    const id = this.#native.lend([bytes], (at) => this.#native.attempt('asset', 'load', at!, bytes.length, title, String(pages ?? address?.replace(/\.pack(?=[?#]|$)/, '.pages') ?? '')));
    this.#touched = true;
    return new Model(this, id, title, notes);
  }
  /** Make a model from vertex data. */
  createMesh(input: MeshInput): Model {
    this.#alive();
    const name = input.name ?? 'mesh', positions = floats(input.positions, 'positions', 3)!, count = positions.length / 3;
    const indices = input.indices === undefined ? null : input.indices instanceof Uint32Array ? input.indices : Uint32Array.from(input.indices);
    this.#draft(input.material);
    const uvs = floats(input.uvs, 'uvs', 2, count), colours = floats(input.colours, 'colours', 4, count);
    let id: number;
    try {
      id = this.#native.lend([positions, floats(input.normals, 'normals', 3, count), uvs, colours, indices],
        (p, n, u, c, i) => this.#native.run('createMesh', name, count, p!, n!, u!, c!, indices?.length ?? 0, i!));
    } catch (error) {
      // The error of the engine does not name the invalid number, so check here.
      const wrong = strange(positions, 'positions', 3, 1e12) ?? strange(uvs, 'uvs', 2, 1e12) ?? strange(colours, 'colours', 4, 1);
      if (wrong) fail('option', `The mesh ${name} cannot be used: ${wrong}`);
      throw error;
    }
    this.#touched = true;
    return new Model(this, id, name);
  }
  /** Make a model of a simple shape around the origin, such as `createShape('box', { size: [2, 1, 1] })`. */
  createShape<K extends keyof Shapes>(shape: K, options: Shapes[K] & { readonly name?: string; readonly material?: Input<Material> } = {}): Model {
    this.#alive();
    const fields = Object.hasOwn(shapes, shape) ? shapes[shape] : fail('option', `No shape is called ${shape}. Use ${Object.keys(shapes).join(', ')}`);
    const given = options as Record<string, unknown>, allowed = [...fields.map(([field]) => field), ...(shape === 'box' ? ['size'] : /hedron$/.test(shape) ? ['detail'] : ['segments']), 'name', 'material'];
    for (const key of Object.keys(given)) if (!allowed.includes(key)) fail('option', `A ${shape} has no setting ${key}. It takes ${allowed.join(', ')}`);
    const number = (field: string, fallback: number): number => {
      const value = given[field] ?? fallback;
      return typeof value === 'number' && Number.isFinite(value) && value >= 0 ? value : fail('option', `The ${field} of a ${shape} takes a number from 0, not ${String(value)}`);
    };
    const [a = 0, b = 0, c = 0] = shape === 'box' ? components(given['size'] ?? [1, 1, 1], 3, 'The size of a box') : fields.map(([field, fallback]) => number(field, fallback));
    this.#draft(options.material);
    const id = this.#native.run('createShape', shape, options.name ?? shape, a, b, c, Math.floor(number(/hedron$/.test(shape) ? 'detail' : 'segments', 0)));
    this.#touched = true;
    return new Model(this, id, options.name ?? shape);
  }
  /** Names of your surface shaders, for `shader` of a material. */
  get shaders(): readonly string[] { return [...this.#native.names.list]; }
  /**
   * Change a picture of `createRenderer({ pictures })`: 0 is `hostPicture0` of your surface shaders. Give the bytes of `part`,
   * or of the whole picture without it. The next frame shows it, and a small part costs little.
   */
  paint(picture: number, pixels: Uint8Array | Uint8ClampedArray, part?: PaintedPart): void {
    this.#alive();
    const whole: PaintedPart = this.#pictures[picture] ?? fail('option', `There is no picture ${String(picture)}. createRenderer({ pictures: [{ width: 256, height: 256 }] }) makes them, and the first is 0`);
    if (!(pixels instanceof Uint8Array || pixels instanceof Uint8ClampedArray)) fail('option', 'paint takes its pixels as a Uint8Array or a Uint8ClampedArray');
    const { x = 0, y = 0, width, height, stride = 0 } = part ?? whole;
    for (const value of [x, y, width, height, stride]) if (!Number.isInteger(value) || value < 0) fail('option', `The part of a picture takes whole numbers from 0, not ${String(value)}`);
    this.#native.lend([pixels], (at) => this.#native.run('paint', picture, x, y, width, height, at!, pixels.length, stride));
  }
  /** Put a copy of a model in the scene. */
  spawn(model: Model, options: SpawnOptions = {}): SceneObject {
    this.#alive();
    if (!(model instanceof Model) || !model._belongs(this)) fail('option', 'spawn takes a model that this renderer loaded');
    const allowed = ['position', 'rotation', 'scale', 'tint', 'glow', 'layers', 'outline', 'cutaway', 'weathers', 'opacity', 'parameters', 'visible', 'pickable', 'play'];
    for (const key of Object.keys(options)) if (!allowed.includes(key)) fail('option', `spawn has no option ${key}. It takes ${allowed.join(', ')}`);
    const id = this.#native.run('spawn', model._id), object = new SceneObject(this, model, id);
    this.#objects.set(id, object);
    try {
      const { play, ...rest } = options;
      Object.assign(object, rest);
      if (play !== undefined) object.play(play, { fade: 0 });
    } catch (error) {
      object.remove();
      throw error;
    }
    return object;
  }
  /** Every copy in the scene now. */
  get objects(): readonly SceneObject[] { return [...this.#objects.values()]; }
  /** Add a lamp. Change its fields later to move it. */
  addLight(settings: Input<LightSettings>): Light {
    this.#alive();
    return this.#lights.add((light) => assign(light, settings));
  }
  /**
   * Add simulated fire or smoke in a box, with `sources` where the gas enters. It flows around `solids`, and its `lamps`
   * flicker with it. Change its fields at any time. At most 16 can burn at once.
   */
  addFire(options: FireOptions): Fire {
    this.#alive();
    return this.#fires.add(options);
  }
  /** Make ground from a grid of heights. With `layers` the promise waits until they can draw. */
  async createTerrain(options: TerrainOptions): Promise<Terrain> {
    this.#alive();
    const { name = 'terrain', columns, rows, metres, codes, weights, material, layers = [], origin = [0, 0, 0], spacing = 1 } = options, native = this.#native, count = columns * rows;
    const known = ['name', 'columns', 'rows', 'metres', 'codes', 'weights', 'material', 'layers', 'origin', 'spacing', 'metresPerCode', 'chunk', 'pixelError', 'chunks', 'tiling'];
    for (const key of Object.keys(options)) if (!known.includes(key)) fail('option', `createTerrain has no option ${key}. It takes ${known.join(', ')}`);
    if (!Number.isInteger(columns) || !Number.isInteger(rows) || columns < 2 || rows < 2) fail('option', 'createTerrain takes columns and rows as whole numbers from 2');
    if (!metres === !codes) fail('option', 'createTerrain takes either metres or codes for its heights');
    if ((metres ?? codes)!.length !== count) fail('option', `createTerrain takes ${count} heights for ${columns} columns and ${rows} rows, not ${(metres ?? codes)!.length}`);
    if (weights && weights.length !== count * 4) fail('option', `createTerrain takes ${count * 4} weights, four bytes for each height, not ${weights.length}`);
    if (layers.length > 4) fail('option', `Terrain has at most four layers, not ${layers.length}`);
    if (layers.length && !weights) fail('option', 'Layers need weights: four bytes for each height, which say how much of each layer lies there');
    if (layers.length && material) fail('option', 'createTerrain takes one material or layers, not both');
    const pictures = await Promise.all(layers.map(({ colour, normalMap, surface }) => Promise.all(([colour, normalMap, surface] as const).map((source, map) => (source === undefined ? null : readImage(source, map === 0, this.#limit))))));
    this.#alive();
    // No await up to makeGround, because the drafts are shared.
    const draft = (): void => {
      native.run('clearLayers');
      layers.forEach(({ tiling = 4, colour: _c, normalMap: _n, surface: _s, ...settings }, i) => {
        this.#draft(settings);
        native.run('addLayer', tiling);
        pictures[i]!.forEach((picture: Pixels | null, map) => { if (picture) native.lend([picture.data], (at) => native.run('layerMap', map, picture.width, picture.height, at!)); });
      });
    };
    if (layers.length && !this.#ground) {
      draft();
      native.run('wantLayers');
      native.run('clearLayers');
      this.#ground = true;
    }
    // Layers need a pipeline with their own shader. Ground drawn before that would have no material.
    while (layers.length && !native.run('layersReady')) {
      await this.ready;
      await this.#remake();
      this.#alive();
    }
    draft();
    this.#draft(material);
    draftGround(native, options);
    const id = native.lend([metres && (metres instanceof Float32Array ? metres : Float32Array.from(metres)), codes, weights], (m, c, w) => native.run('makeGround', name, columns, rows, m!, c!, w!));
    const model = new Model(this, native.run('groundModel', id), name), object = new SceneObject(this, model, native.run('groundObject', id), [0, 0, 0, 0, 0, 0, 1, 1, 1, 1]);
    this.#objects.set(native.run('groundObject', id), object);
    this.#touched = true;
    return new Terrain(this, id, model, object, { columns, rows, spacing, origin: Object.freeze(components(origin, 3, 'origin')) as unknown as Vector3Tuple });
  }
  /**
   * Load a level that was laid out in Blender: its objects, lamps, sun, cameras, film shots and custom
   * properties. Takes a `.glb` with the export settings of docs/levels.md, or a pack made by the command line tools.
   */
  loadLevel(source: string | URL | ArrayBuffer | Uint8Array | Blob, options: LevelOptions = {}): Promise<SceneLevel> { return this.#during(() => this.#loadLevel(source, options)); }
  async #loadLevel(source: string | URL | ArrayBuffer | Uint8Array | Blob, { name, lights = true, sun = true, pages, signal }: LevelOptions): Promise<SceneLevel> {
    this.#alive();
    signal?.throwIfAborted();
    const { address, title, magic, ...read } = await fetchFile(source, name, 'level', signal);
    let { bytes } = read, notes: readonly string[] = [];
    if (magic !== 'LEVE') {
      const { importModel } = await import('./importer.js');
      ({ bytes, notes } = await importModel(bytes, title, address, this.#base, [], signal, { level: true }));
    }
    signal?.throwIfAborted();
    this.#alive();
    const native = this.#native, id = native.lend([bytes], (at) => native.attempt('asset', 'readLevel', at!, bytes.length, title, String(pages ?? address?.replace(/\.pack(?=[?#]|$)/, '.pages') ?? '')));
    try {
      // A few models a frame, to avoid a long frame.
      while (!native.attempt('asset', 'buildLevel', id, 4)) {
        await wait(0);
        signal?.throwIfAborted();
        this.#alive();
      }
      const level = new SceneLevel(this, id, notes, lights, (model, object, place) => {
        const made = new SceneObject(this, model, object, place);
        this.#objects.set(object, made);
        return made;
      }, (at) => this.#lights.add((light) => assign(light, snapshot(native, 'LightSettings', at))));
      if (sun && level.sun) assign(this.lighting, level.sun);
      this.#touched = true;
      return level;
    } catch (error) {
      if (!this.#disposed) native.run('removeLevel', id);
      throw error;
    }
  }
  /** Change the sky and the light it gives. The old one stays until the new one is ready. */
  async setSky(sky: SkySource, options: SkyOptions = {}): Promise<void> {
    this.#alive();
    await this.#during(async () => {
      await applySky(this.#native, sky, options, this.#base);
      await this.#remake();
    });
  }
  /**
   * Put sun, moon and stars of `effects.openSky` where they stand above a place on the earth. Degrees count north and east,
   * the time is universal and not that of a time zone, and `north` is the direction of north in the scene.
   */
  placeSky({ latitude, longitude, north = [0, 0, -1] }: SkyPlace, { year, month, day, hour }: SkyTime): void {
    this.#alive();
    for (const value of [latitude, longitude, year, month, day, hour]) if (!Number.isFinite(value)) fail('option', 'placeSky takes { latitude, longitude } and { year, month, day, hour } as numbers');
    const [x, y, z] = components(north, 3, 'north') as [number, number, number];
    this.#native.run('placeSky', latitude, longitude, x, y, z, year, month, day, hour);
  }
  /** Whether the clouds and the air of `effects.openSky` follow `effects.weather`. Settings changed by the game stay. */
  get skyFollowsWeather(): boolean { return this.#follows; }
  set skyFollowsWeather(value: boolean) {
    if (typeof value !== 'boolean') fail('option', `skyFollowsWeather takes true or false, not ${String(value)}`);
    this.#native.run('followWeather', value);
    this.#follows = value;
  }
  /** Advance wetness, drying, snow cover and melting of `effects.groundWater` by so many seconds of `effects.weather`. A `pace` of 0.1 corresponds to real ground. */
  settleGround(seconds: number, pace = 1): void {
    if (!(seconds >= 0 && pace >= 0)) fail('option', 'settleGround takes seconds and a pace from 0');
    this.#native.run('settleGround', seconds, pace);
  }
  /**
   * Blend `effects.openSky`, `weather` and `groundWater` between two skies. `share` goes from 0, the first one, to 1.
   * Call it in each frame of the transition, with a separate `weatherShare` when clouds should close before it rains.
   * Clocks and `tier` stay as they are, and `skyFollowsWeather` is turned off, since each sky has the clouds of its weather.
   */
  blendSky(from: SkyMood, to: SkyMood, share: number, weatherShare = share): void {
    this.#alive();
    for (const value of [share, weatherShare]) if (!(value >= 0 && value <= 1)) fail('option', 'blendSky takes shares from 0 to 1');
    const { effects } = this, { tier, time, driftX, driftZ } = effects.openSky, { seconds } = effects.weather;
    [from, to].forEach(({ sky = {}, weather = {}, ground = {} }, slot) => {
      effects.openSky = { ...sky, tier, time, driftX, driftZ };
      effects.weather = { ...weather, seconds };
      effects.groundWater = ground;
      this.#native.run('keepSky', slot);
    });
    this.#native.run('blendSky', share, weatherShare);
    this.skyFollowsWeather = false;
  }
  /** Conflicts between `effects.weather` and its sky, as text. Empty when there are none. */
  inspectWeather(): readonly string[] { return this.#native.run('inspectWeather').split('\n').filter(Boolean); }
  /** Flat emissive surfaces that light the room around them. An empty list removes them. */
  async setIndirectSurfaces(surfaces: readonly Input<IndirectSurface>[]): Promise<void> {
    this.#alive();
    this.#list('IndirectSurface', 'surfacesAt', surfaces);
    if (!surfaces.length || this.#quality.indirectSurfaces) return;
    // They replace the bounce light of the quality level.
    if (this.#bounce) [this.#bounce, this.#quality.diffuseGrid, this.effects.diffuseLight] = [false, false, 'off'];
    this.#quality.indirectSurfaces = true;
    await this.#remake();
  }
  /** Glossy flat surfaces that show a sharp mirror image, such as a wet floor. */
  async setReflectionPlanes(planes: readonly Input<ReflectionPlane>[]): Promise<void> {
    this.#alive();
    this.#list('ReflectionPlane', 'planesAt', planes);
    if (planes.length) this.#quality.screenReflections = true;
    await this.#remake();
  }
  /** Reserve memory for this much geometry, so that later loads do not cause a pause. */
  reserve({ vertexBytes = 0, draws = 0 }: { vertexBytes?: number; draws?: number }): void { this.#alive(); this.#native.run('reserve', vertexBytes, draws); }

  // ---- Quality ----

  /** The level that draws now. */
  get quality(): Level { return this.#level; }
  /**
   * Change upscaling between frames. Prepare it with `pipeline: { upscale: { mode: 'off' } }`
   * when creating the renderer. Omitted fields use the C++ defaults. Invalid options leave the
   * current request unchanged. Hardware refusals choose a fallback reported by upscaleState().
   */
  setUpscale(settings: Input<Structs['Upscale']>): void {
    this.#alive();
    const native = this.#native;
    replace(makeView(native, 'Upscale', () => native.run('root', 'upscale'), 'Upscale'), settings);
    native.attempt('option', 'setUpscale');
  }
  /** Owned snapshot of the last completed picture and current request. Never waits for the GPU. */
  upscaleState(): Structs['UpscaleState'] {
    this.#alive();
    return snapshot(this.#native, 'UpscaleState', this.#native.run('state', 'upscale'));
  }
  /** Change the level while the game runs. `'auto'` begins with the level for this device again. */
  setQuality(level: Level | 'auto'): void {
    this.#alive();
    if (level !== 'auto' && !Object.hasOwn(levels, level)) fail('option', `setQuality takes 'auto', 'low', 'medium' or 'high', not '${String(level)}'`);
    this.#auto = level === 'auto';
    this.#useStep(firstStep(level === 'auto' ? this.support.quality : level));
    if (this.#started) this.#keepPace();
  }
  /** Change the distance of the sun shadows. Omitted fields follow the quality level. */
  setSunShadows(settings: SunShadows): void {
    const { distance, cascades, reach } = settings;
    if (distance !== undefined && !(distance > 0 && Number.isFinite(distance))) fail('option', 'The distance of sun shadows takes metres above 0');
    if (cascades !== undefined && !(Number.isInteger(cascades) && cascades >= 1 && cascades <= 4)) fail('option', 'cascades takes a whole number from 1 to 4');
    if (reach !== undefined && !(reach >= 0 && Number.isFinite(reach))) fail('option', 'The reach of sun shadows takes metres from 0');
    this.#sun = { ...settings };
    if (this.#started) this.#select();
  }
  /** Distance from the camera in metres within which characters occlude the ambient light of the ground and of each other. 0 turns it off. */
  get bodyShadeDistance(): number { return this.#shadeDistance; }
  set bodyShadeDistance(value: number) {
    if (!(value >= 0 && Number.isFinite(value))) fail('option', 'bodyShadeDistance takes metres from 0');
    this.#native.run('setShadeDistance', value);
    this.#shadeDistance = value;
  }
  /** Copies smaller than this many pixels on the screen use a simpler level of detail. 0 always draws the full one. */
  get detail(): number { return this.#native.run('detail'); }
  set detail(pixels: number) { this.#native.run('setDetail', pixels >= 0 ? pixels : fail('option', 'detail takes pixels from 0')); }

  // ---- Frames ----

  /**
   * Call `frame` before every picture and draw it. `seconds` is the time since the last one, at
   * most 0.1, and `time` is the sum of them. The first frame waits for {@link ready}.
   */
  start(frame: (seconds: number, time: number) => void = () => {}): void {
    this.#alive();
    this.#callback = frame;
    if (this.#frame) return;
    this.#last = 0;
    this.#frame = requestAnimationFrame(this.#step);
  }
  /** Stop calling the function given to {@link start}. The last picture stays. */
  stop(): void {
    cancelAnimationFrame(this.#frame);
    this.#frame = 0;
    this.#callback = null;
  }
  readonly #step = (now: number): void => {
    this.#frame = requestAnimationFrame(this.#step);
    if (!this.#started) return;
    const passed = this.#last ? now - this.#last : 0, seconds = Math.min(0.1, passed / 1000);
    this.#last = now;
    if (this.#pace && this.#upscaling !== this.#upscales) this.#keepPace();
    const change = passed > 0 && !this.#preparing ? this.#pace?.frame(passed) : null;
    if (change) this.#useStep(this.#autoSteps[change.step]!.at);
    this.#time += seconds;
    this.profiler._frame();
    this.profiler.measure('Game', () => this.#callback?.(seconds, this.#time));
    if (!this.#frame || this.#disposed) return; // The callback stopped or disposed it.
    try {
      this.#draw(seconds, false);
    } catch (error) {
      if (!(error instanceof RaySynapseError)) throw error;
      this.#report(error); // The last good picture stays, and the next frame tries again.
    }
  };
  /** Advance animations by `seconds` and draw one frame. For a custom loop instead of {@link start}. */
  render(seconds = 0): void {
    if (!this.#callback) this.profiler._frame();
    this.#draw(seconds, false);
  }
  #draw(seconds: number, again: boolean): void {
    this.#alive();
    if (!(seconds >= 0 && Number.isFinite(seconds))) fail('option', `render takes seconds from 0, not ${String(seconds)}`);
    if (!this.#started) fail('option', 'The first frame is not ready. Await renderer.ready before render, or use renderer.start');
    const native = this.#native;
    for (const job of this.#jobs.splice(0)) job();
    this.#flush();
    const pose = native.run('advance', seconds);
    if (pose) this.#report(new RaySynapseError('asset', pose));
    const cut = this.camera._write(native, this.#width / this.#height) || this.#cutWaits;
    this.#cutWaits = cut && this.#rests;
    this.#centreShadows();
    this.debug._show(seconds, again);
    const wrong = this.#fires.flush();
    if (wrong) this.#report(new RaySynapseError('option', wrong));
    if (this.#touched) this.#provide();
    // An exposure set by the game has priority over the meter of the level.
    if (this.#meters && this.lighting.exposure !== 1) [this.#meters, this.effects.exposure.mode] = [false, 'manual'];
    if (!this.#rests) native.run('draw', this.#width, this.#height, cut, this.camera._shot);
  }
  /** Set the size of the picture in pixels. Only with `resize: 'manual'`. */
  resize(width: number, height: number): void {
    this.#alive();
    if (![width, height].every((n) => Number.isInteger(n) && n > 0 && n <= this.#limit)) fail('option', `resize takes whole pixels from 1 to ${this.#limit}, not ${width} x ${height}`);
    if (this.canvas.width !== width) this.canvas.width = width;
    if (this.canvas.height !== height) this.canvas.height = height;
    this.#width = width;
    this.#height = height;
    if (!this.#watch) this.#measure(width * height);
  }
  /** Reset the temporal history after a change that should not blend in. For a camera jump use `camera.cut()`. */
  resetHistory(): void { this.#alive(); if (this.#started) this.#native.run('resetHistory'); }

  // ---- Questions ----

  /** The nearest thing under the pointer, or null. Takes a mouse or pointer event. */
  pick(event: { readonly clientX: number; readonly clientY: number }): Hit | null {
    this.#alive();
    const box = this.canvas.getBoundingClientRect(), u = (event.clientX - box.left) / box.width, v = (event.clientY - box.top) / box.height;
    if (!(u >= 0 && u <= 1 && v >= 0 && v <= 1)) return null;
    this.#flush();
    this.camera._write(this.#native, this.#width / this.#height) && this.camera.cut();
    return this.#hit(this.#native.run('pick', u, v));
  }
  /** The nearest thing along a line, or null. */
  raycast(origin: Vec3, direction: Vec3, reach = 1000): Hit | null {
    this.#alive();
    const [x, y, z] = components(origin, 3, 'The origin of a ray') as [number, number, number], way = components(direction, 3, 'The direction of a ray'), length = Math.hypot(...way);
    if (!(length > 0) || !(reach > 0)) fail('option', 'A ray takes a direction that is not zero and a reach above 0');
    this.#flush();
    return this.#hit(this.#native.run('cast', x, y, z, way[0]! / length, way[1]! / length, way[2]! / length, reach));
  }
  /** Position of a scene point on the page, or null when it is behind the camera. */
  project(point: Vec3): Projected | null {
    this.#alive();
    const [x, y, z] = components(point, 3, 'project') as [number, number, number];
    if (this.camera._write(this.#native, this.#width / this.#height)) this.camera.cut();
    const at = this.#native.run('project', x, y, z) >> 2;
    if (!at) return null;
    const [u, v, depth, inside] = this.#native.memory.HEAPF32.subarray(at, at + 4) as unknown as [number, number, number, number];
    return Object.freeze({ x: u * this.canvas.clientWidth, y: v * this.canvas.clientHeight, depth, inside: inside === 1 });
  }
  get stats(): RendererStats {
    this.#alive();
    const native = this.#native;
    const state = <K extends keyof Structs>(struct: K, name: string): Structs[K] | null => {
      const at = this.#started || name === 'stage' ? native.run('state', name) : 0;
      return at ? snapshot(native, struct, at) : null;
    };
    return Object.freeze({
      quality: this.#level, width: this.#width, height: this.#height, memory: native.memory.HEAPU8.byteLength,
      scene: state('StageStats', 'stage')!, lights: state('LightStats', 'lights'), shadows: state('ShadowStats', 'shadows'), bodyShade: state('BodyShadeStats', 'bodyShade'),
      temporal: state('TemporalState', 'temporal'), upscale: this.upscaleState(), reflections: state('ReflectionState', 'reflections'), lightPoints: state('LightPointState', 'lightPoints'),
      outlines: state('OutlineState', 'outlines'), fires: state('VolumeState', 'volumes'), openSky: state('OpenSkyState', 'openSky'), weather: state('WeatherState', 'weather'), geometry: state('GeometryState', 'geometry'), images: state('ImageState', 'images'), culling: state('CullingState', 'culling'), output: state('OutputState', 'output'), exposure: state('ExposureReading', 'exposure'), storage: state('RasterStorage', 'storage'), textures: state('TextureStats', 'textures'), programs: state('ProgramState', 'programs'),
      indirectLight: Object.freeze({ technique: native.run('diffuseTechnique'), limited: native.run('diffuseLimited'), bytes: native.run('diffuseBytes') }),
      scatter: native.run('scatterMode') as RendererStats['scatter'],
      focus: native.run('focusBlur') as RendererStats['focus'],
      contactShadows: native.run('contactShadows') as boolean,
      contactLamps: native.run('contactLamps') as number,
    });
  }

  /** Graphics memory in use, by name with the option `trackMemory`. It sorts a list, so call it about once a second and not in every frame. */
  memory(): MemoryReport | null {
    this.#alive();
    const text = this.#started ? this.#native.run('memory') : '';
    return text ? readMemory(text) : null;
  }

  // ---- End ----

  get disposed(): boolean { return this.#disposed; }
  /** Stop drawing and free the memory and the graphics device. The canvas can have a new renderer afterwards. */
  dispose(): Promise<void> {
    if (this.#disposed) return this.#ending.done;
    this.stop();
    this.profiler.stop();
    this.#disposed = true;
    forget(this);
    this.#ending.ending = true;
    this.#watch?.disconnect();
    this.#jobs = [];
    this.#objects.clear();
    this.#first.broke(new RaySynapseError('disposed', 'This renderer was disposed before its first frame'));
    void (async () => {
      // Frames in flight still read the resources freed here.
      if (!this.#lost) await Promise.race([(this.device as GPUDevice).queue.onSubmittedWorkDone().catch(() => {}), wait(1000)]);
      this.#native.delete();
      (this.device as GPUDevice).destroy();
      if (owners.get(this.canvas) === this.#ending) owners.delete(this.canvas);
      this.#finished();
    })();
    return this.#ending.done;
  }

  // ---- Inside ----

  #started = false;
  async #during<T>(job: () => Promise<T>): Promise<T> {
    ++this.#loading;
    try {
      return await job();
    } finally {
      --this.#loading;
    }
  }
  #alive(): void {
    if (this.#disposed) fail('disposed', 'This renderer was disposed. Make a new one with createRenderer');
    if (this.#lost) throw this.#lost;
  }
  /** Pass each problem that no call can throw to `onError`, once. */
  #report(error: RaySynapseError): void {
    if (this.#disposed || this.#reported.has(error.message)) return;
    if (this.#reported.size > 100) this.#reported.clear();
    this.#reported.add(error.message);
    this.#onError(error);
  }
  #draft(material: Input<Material> | undefined): void {
    this.#native.run('clearDraft', 'surface');
    if (material) assign(makeView(this.#native, 'Material', () => this.#native.run('root', 'draft'), 'material'), material);
  }
  #list(struct: 'IndirectSurface' | 'ReflectionPlane', place: 'surfacesAt' | 'planesAt', items: readonly object[]): void {
    const native = this.#native, { size } = native.layout.get(struct)!, base = native.run(place, items.length);
    items.forEach((item, i) => assign(makeView(native, struct, () => base + i * size, `${struct}[${i}]`), item));
  }
  #flush(): void {
    const { moved } = this._inside, native = this.#native, alive = moved.filter((object) => object.alive);
    moved.length = 0;
    if (!alive.length) return;
    const base = native.run('moves', alive.length), { HEAPF32, HEAPU32, HEAPF64 } = native.memory;
    alive.forEach((object, i) => object._place(HEAPF32, HEAPU32, HEAPF64, base + i * 56));
    native.run('applyMoves', alive.length);
  }
  #hit(at: number): Hit | null {
    if (!at) return null;
    const { HEAPF32: f, HEAPF64, HEAPU32 } = this.#native.memory, object = this.#objects.get(HEAPF64[at >> 3]!), i = at >> 2;
    return object ? Object.freeze({ object, part: HEAPU32[i + 2]!, distance: f[i + 3]!, position: Object.freeze([f[i + 4]!, f[i + 5]!, f[i + 6]!] as const), normal: Object.freeze([f[i + 7]!, f[i + 8]!, f[i + 9]!] as const), uv: Object.freeze([f[i + 10]!, f[i + 11]!] as const) }) : null;
  }
  // A single sun map and the local fog follow the view until the game sets the centre.
  #centreShadows(): void {
    const now = this.effects.center;
    if (this.#centre ? now.some((n, i) => n !== this.#centre![i]) : now.some((n) => n !== 0)) return;
    const touched = this.#touched;
    this.effects.center = this.camera._focus(this.effects.extent / 2);
    this.#centre = this.effects.center;
    this.#touched = touched;
  }

  #setEffect(path: string, value: unknown): void {
    const [first, second] = path.split('.') as [string, string?], target = (second ? (this.effects as unknown as Record<string, unknown>)[first] : this.effects) as Record<string, unknown>;
    target[second ?? first] = value;
  }
  get #level(): Level { return steps[this.#at]!.level; }
  /** True while an upscaler draws, which sets the size of the scene itself. */
  get #upscales(): boolean { return this.#quality.upscale !== null && this.#upscaler.active !== 'off'; }
  #keepPace(): void {
    this.#upscaling = this.#upscales;
    const list = this.#autoSteps = autoSteps(stepTable(this.#quality.temporalScale !== 'off'), this.#upscaling);
    const place = (step: number): number => list.findLastIndex(({ at }) => at <= step);
    this.#pace = this.#auto ? pacer({ steps: list.map(({ work }) => work), rates: list.map(({ rate }) => rate), step: place(this.#at), top: (at) => place(topOf(list[at]!.at)), display: refreshRate(this.#frames), often: 0.05 }) : null;
  }
  #useStep(next: number): void {
    if (next === this.#at) return;
    // Keep fields that the game changed since the last step was applied.
    const old = effectsOf(this.#level, this.#penumbra, this.#bounce);
    effectsOf(steps[next]!.level, this.#penumbra, this.#bounce).forEach(([path, value], i) => {
      const [first, second] = path.split('.') as [string, string?], group = this.effects as unknown as Record<string, unknown>;
      const now = second ? (group[first] as Record<string, unknown>)[second] : group[first], before = old[i]![1];
      if (now === before || (typeof now === 'number' && Math.fround(now) === Math.fround(before as number))) this.#setEffect(path, value);
    });
    this.#at = next;
    if (this.#watch) this.#fit();
    if (this.#started) this.#select();
  }
  #select(): void {
    const preset = levels[this.#level], index = (name: string, value: string): number => enums[name]!.find((entry) => entry[0] === value)![1];
    const pages = this.#quality.shadowPages, cascades = preset.cascades ? Math.min(this.#sun.cascades ?? preset.cascades, Math.max(1, pages)) : 0;
    const distance = cascades ? (this.#sun.distance ?? preset.sunDistance) : 0, wanted = this.#sun.reach ?? preset.sunReach;
    // The far maps need their own atlas pages and at least one cascade.
    const reach = cascades && wanted > distance && cascades + wideMaps <= pages ? wanted : 0;
    this.#native.run('select', cascades, distance, reach, preset.pageSize, index('TemporalScale', steps[this.#at]!.scale), index('TemporalHistory', preset.history), preset.reflections);
    this.#touched = true;
  }

  /** Follow the size of the canvas on the page. */
  #follow(): void {
    const { canvas } = this, box = canvas.getBoundingClientRect();
    this.#fit();
    // A canvas without a CSS size would grow with its pixel size. Fix its current size.
    const after = canvas.getBoundingClientRect();
    if (box.width && (Math.abs(after.width - box.width) > 0.5 || Math.abs(after.height - box.height) > 0.5)) {
      canvas.style.width = `${box.width}px`;
      canvas.style.height = `${box.height}px`;
    }
    this.#watch = new ResizeObserver(() => { if (!this.#disposed && !this.#lost) this.#fit(); });
    this.#watch.observe(canvas);
  }
  // Another size changes what every step costs, so steps that failed may be tried again.
  #measure(pixels: number): void {
    if (Math.abs(pixels - this.#pixels) <= this.#pixels * 0.02) return;
    this.#pixels = pixels;
    this.#pace?.resize(this.#autoSteps.map(({ work }) => work));
  }
  #fit(): void {
    const { width, height } = this.canvas.getBoundingClientRect(), ratio = globalThis.devicePixelRatio;
    this.#measure(width * height * ratio ** 2);
    const share = canvasShare(steps[this.#at]!, this.#quality.temporalScale !== 'off');
    const size = renderSize({ width, height, ratio, share, limit: this.#limit, most: mostPixels });
    if (size.width === this.#width && size.height === this.#height && this.canvas.width === size.width && this.canvas.height === size.height) return;
    this.resize(size.width, size.height);
    // Setting the size clears the canvas. Draw in the same task to avoid an empty frame.
    if (this.#started && this.#frame) this.#jobs.length || this.#redraw();
  }
  #redraw(): void {
    try {
      this.#draw(0, true);
    } catch (error) {
      if (error instanceof RaySynapseError) this.#report(error);
      else throw error;
    }
  }

  async #prepareFirst(): Promise<void> {
    this.#preparing = true;
    try {
      while (this.#native.run('preparing')) {
        await wait(8);
        if (this.#disposed || this.#lost) return;
      }
      this.#native.run('adopt');
      this.#started = true;
      this.#select();
      this.#keepPace();
      this.#first.settle();
    } catch (error) {
      this.#first.broke(error);
      if (!this.#disposed) this.#onError(error as RaySynapseError);
    } finally {
      this.#preparing = false;
    }
  }
  /** Names of the settings that the scene and the effects need and the pipeline did not reserve. */
  #missing(): string[] {
    const names = this.#native.run('missing', levels[this.#level].reflections && this.effects.reflections > 0);
    return names.split(',').filter((name) => name && !this.#refused.has(name));
  }
  #provide(): void {
    this.#touched = false;
    if (this.#preparing || !this.#missing().length) return;
    void this.#remake().catch((error: unknown) => { if (error instanceof RaySynapseError) this.#report(error); else throw error; });
  }
  #reserve(names: readonly string[]): void {
    const quality = this.#quality as unknown as Record<string, unknown>;
    for (const name of names) quality[name] = name === 'fogTile' ? (this.#level === 'high' ? 8 : 16) : name === 'outlineSamples' ? 4 : name === 'volumes' ? Math.min(16, Math.max(4, this.#native.run('firesToReserve'))) : true;
  }
  /** Start a pipeline for the current quality. `when` picks the moment. */
  #make(when: (run: () => void) => void | Promise<void>): Promise<void> {
    return this.#native.withShaders(groupsFor(this.#quality, this.#native.run('drawsSky'), this.#ground, this.#native.names.behind), () => when(() => this.#native.run('prepare', '#raysynapse', this.#width, this.#height, false, this.#tracked)));
  }
  /** Create another pipeline while this one keeps drawing, and switch between two frames. */
  async #remake(): Promise<void> {
    if (this.#preparing) {
      this.#rebuild = true;
      while (this.#preparing && !this.#disposed) await wait(8);
      if (!this.#rebuild) return;
    }
    if (this.#disposed || this.#lost) return;
    this.#preparing = true;
    this.#rebuild = false;
    const wanted = this.#missing(), quality = this.#quality as unknown as Record<string, unknown>, before = new Map(wanted.map((name) => [name, quality[name]]));
    try {
      this.#reserve(wanted);
      await this.#make((run) => this.#between(run));
      while (!this.#disposed && !this.#lost && this.#native.run('preparing')) await wait(8);
      await this.#between(() => { this.#native.run('adopt'); this.#select(); });
    } catch (error) {
      if (this.#disposed) return;
      this.#native.run('cancel');
      for (const [name, value] of before) {
        quality[name] = value;
        this.#refused.add(name);
      }
      throw error;
    } finally {
      this.#preparing = false;
      this.#touched = true;
      this.#pace?.pause();
    }
  }
  /** Run a change right before the next picture, or now when no loop is running. */
  #between(change: () => void): Promise<void> {
    if (this.#disposed || this.#lost) return Promise.reject(this.#lost ?? new RaySynapseError('disposed', 'This renderer was disposed'));
    if (!this.#frame || document.hidden) {
      change();
      return Promise.resolve();
    }
    return new Promise((done, failed) => {
      this.#jobs.push(() => {
        try {
          change();
          done();
        } catch (error) {
          failed(error);
        }
      });
    });
  }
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
export const createRenderer = (options: RendererOptions): Promise<Renderer> => Renderer._create(options);
