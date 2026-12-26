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
  readonly scale: Quality['temporalScale'];
  readonly history: Quality['temporalHistory'];
}
export const levels: Readonly<Record<Level, Preset>> = {
  low: { shadowMap: 512, bloom: 0, cascades: 0, pageSize: 128, sunDistance: 0, sunReach: 0, contactShadows: false, reflections: false, bounceLight: false, scale: 'off', history: 'automatic' },
  medium: { shadowMap: 1024, bloom: 0.15, cascades: 3, pageSize: 1024, sunDistance: 40, sunReach: 320, contactShadows: true, reflections: false, bounceLight: true, scale: 'native', history: 'output' },
  high: { shadowMap: 2048, bloom: 0.15, cascades: 4, pageSize: 1024, sunDistance: 80, sunReach: 320, contactShadows: true, reflections: true, bounceLight: true, scale: 'native', history: 'automatic' },
};
/** Bloom of the pyramid filter at every level that has bloom. */
export const pyramidBloom = 0.06;
export const sunMap = levels.low.shadowMap;

/** Pages that `sunReach` takes. WIDE_MAPS in engine/render/shadow-pages.hpp. */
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
    ['finish.bloom', preset.bloom > 0 ? pyramidBloom : 0],
    ['indirect', bounces ? 1 : 0],
    ['diffuseLight', bounces ? 'probes' : 'off'],
  ];
};
