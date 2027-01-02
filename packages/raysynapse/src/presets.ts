// The quality levels of the C++ starter (examples/starter/template/raster.hpp), so that a scene
// looks alike in both. presets.test.mjs compares every number with that file.
import type { Effects, Lighting, Quality } from './options.gen.js';
import type { Input, Level } from './types.js';

export interface Preset {
  /** Pixels along a side of the one sun map, for a level without cascades. */
  readonly shadowMap: number;
  readonly bloom: number;
  readonly cascades: number;
  readonly pageSize: number;
  readonly sunDistance: number;
  readonly sunReach: number;
  readonly contactShadows: boolean;
  readonly reflections: boolean;
  /** Light that bounces off the scene, from probes. */
  readonly bounceLight: boolean;
  readonly history: Quality['temporalHistory'];
}
export const levels: Readonly<Record<Level, Preset>> = {
  low: { shadowMap: 512, bloom: 0, cascades: 0, pageSize: 128, sunDistance: 0, sunReach: 0, contactShadows: false, reflections: false, bounceLight: false, history: 'output' },
  medium: { shadowMap: 1024, bloom: 0.06, cascades: 3, pageSize: 1024, sunDistance: 40, sunReach: 320, contactShadows: true, reflections: false, bounceLight: true, history: 'output' },
  high: { shadowMap: 2048, bloom: 0.06, cascades: 4, pageSize: 1024, sunDistance: 80, sunReach: 320, contactShadows: true, reflections: true, bounceLight: true, history: 'automatic' },
};

/** A level with the resolution at which it draws. */
export interface Step {
  readonly level: Level;
  /** Resolution of the scene relative to the canvas. */
  readonly scale: Quality['temporalScale'];
  /** Resolution of the canvas relative to the display. */
  readonly share: number;
  /** Frames a second that the step should reach, where the display shows as many. */
  readonly rate: number;
  /** Work of the graphics card relative to the first step. */
  readonly work: number;
}
/**
 * The steps of `quality: 'auto'` from the best picture to the cheapest, as `steps` in examples/starter/template/host/resolution.hpp.
 * A level chosen by name draws with its first step.
 */
export const steps: readonly Step[] = [
  { level: 'high', scale: 'native', share: 1, rate: 120, work: 1 },
  { level: 'high', scale: 'percent67', share: 1, rate: 60, work: 0.6 },
  { level: 'medium', scale: 'percent67', share: 1, rate: 60, work: 0.47 },
  { level: 'medium', scale: 'percent50', share: 1, rate: 60, work: 0.35 },
  { level: 'low', scale: 'percent50', share: 1, rate: 60, work: 0.25 },
  { level: 'low', scale: 'percent50', share: 0.67, rate: 60, work: 0.11 },
];
export const firstStep = (level: Level): number => steps.findIndex((step) => step.level === level);
/** The best step that `'auto'` returns to during play. A higher level would change what the player sees. */
export const topOf = (at: number): number => firstStep(steps[at]!.level);
/** Size of the canvas relative to the display. Without a temporal scale the canvas gets smaller instead of the scene. */
export const canvasShare = ({ scale, share }: Step, scales: boolean): number => share * (scales ? 1 : scale === 'percent67' ? 0.67 : scale === 'percent50' ? 0.5 : 1);
/** The steps as autoSteps() of device-support.js reads them. */
export const stepTable = (scales: boolean) => steps.map((step) => ({ preset: step.level, picture: canvasShare(step, scales), rate: step.rate, work: step.work }));
/** Most pixels of a canvas. Its images take 54 bytes a pixel, and a browser has 768 MiB for all views. As `mostPixels` in host/resolution.hpp. */
export const mostPixels = ((768 - 8) * 2 ** 20) / 54;

export const sunMap = levels.low.shadowMap;

/** Pages that `sunReach` takes. WIDE_MAPS in raysynapse/render/shadow-pages.hpp. */
export const wideMaps = 2;

/** What a pipeline reserves so that every level can be chosen without making another one. */
export const reserved: Input<Quality> = {
  shadowResolution: sunMap,
  outputPass: true,
  bloomPyramid: true,
  focusBlur: true,
  contactShadows: true,
  temporalScale: 'native',
  shadowPages: Math.max(...Object.values(levels).map((l) => l.cascades + (l.sunReach ? wideMaps : 0))),
  pageSize: Math.max(...Object.values(levels).map((l) => l.pageSize)),
};

/** Whether the levels may use bounce light: not beside another kind of it, and not when a game leaves it out. */
export const bouncesWith = (pipeline: Input<Quality> | undefined): boolean => pipeline?.diffuseGrid !== false && !pipeline?.indirectSurfaces;

/** The sun and the colour of the sky in host/world.hpp. */
export const daylight: Input<Lighting> = { clear: [0.3, 0.45, 0.7, 1], direction: [0.5, 1, 0.45], radiance: [3.4, 3.1, 2.7] };
/** Effects that are the same at every level. */
export const look: Input<Effects> = {
  extent: 12, bias: 0.01, bounceRadius: 0, samples: 1, environmentScale: 0.6,
  // At every level, unlike the C++ starter, whose low level has a fixed exposure for its own scene. A game with other light would
  // turn dark when 'auto' goes down. It costs about 0.1 ms.
  exposure: { mode: 'automatic', compensation: 1.8 },
  finish: { filmic: true, contrast: 1.05, saturation: 1.1, bloomFilter: 'pyramid' },
};
/** Effects that a level decides, by path. penumbra is the default of the engine. `bounce` is false for a game that has another kind of indirect light. */
export const effectsOf = (level: Level, penumbra: number, bounce = true): readonly (readonly [path: string, value: unknown])[] => {
  const preset = levels[level], bounces = bounce && preset.bounceLight;
  return [
    ['reflections', preset.reflections ? 1 : 0],
    ['disableLobes', level === 'low'],
    ['contactShadows.enabled', preset.contactShadows],
    ['penumbra', preset.cascades ? Math.fround((penumbra * sunMap) / levels.high.shadowMap) : penumbra],
    ['finish.bloom', preset.bloom],
    ['indirect', bounces ? 1 : 0],
    ['diffuseLight', bounces ? 'probes' : 'off'],
  ];
};
