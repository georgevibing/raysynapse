// The light, the air and the colour of the picture. Choose the look that is nearest to your scene, then change its numbers.
import type { Renderer, RendererOptions, SkyPixels } from 'raysynapse';
import { hex, type Three } from './build';
import { paintSky } from './sky';

export interface Look {
  /** Towards the sun or the moon, and its light. */
  readonly sun: Three; readonly light: Three;
  readonly sky: { readonly top: Three; readonly horizon: Three; readonly ground: Three };
  /** The share of light that the air takes on each metre, and more of it near the ground. */
  readonly air: number; readonly mist?: number;
  /** From 0, a clear sky, to 1, no blue left. */
  readonly clouds?: number;
  /** Steps of brightness, like the exposure dial of a camera: 1.8 is a clear day, 0 a dark night. */
  readonly exposure: number;
  readonly bloom?: number; readonly contrast?: number; readonly saturation?: number;
}

export const looks = {
  afternoon: { sun: [0.62, 0.52, 0.42], light: [4.6, 3.7, 2.6], sky: { top: hex('#2f6ac0'), horizon: hex('#bcd2e6'), ground: hex('#6d6a58') }, clouds: 0.45, air: 0.002, mist: 0.002, exposure: 1.45, contrast: 1.22 },
  golden: { sun: [0.85, 0.2, 0.3], light: [6.4, 3.4, 1.4], sky: { top: hex('#3f6bb0'), horizon: hex('#e8b48c'), ground: hex('#5c4a3c') }, clouds: 0.5, air: 0.003, mist: 0.006, exposure: 1.5, bloom: 0.12, contrast: 1.12 },
  overcast: { sun: [0.2, 1, 0.3], light: [0.5, 0.52, 0.55], sky: { top: hex('#c6ccd2'), horizon: hex('#a4aeb6'), ground: hex('#55574f') }, clouds: 1, air: 0.006, exposure: 1.3, contrast: 1.2, saturation: 1 },
  dusk: { sun: [-0.9, 0.12, -0.4], light: [1, 0.42, 0.2], sky: { top: hex('#12225a'), horizon: hex('#5a5c8c'), ground: hex('#1c1d28') }, clouds: 0.45, air: 0.002, mist: 0.004, exposure: 0.7, bloom: 0.16, contrast: 1.15 },
  night: { sun: [-0.45, 0.6, 0.5], light: [0.18, 0.27, 0.52], sky: { top: hex('#060f30'), horizon: hex('#15264f'), ground: hex('#0a0d18') }, clouds: 0.3, air: 0.001, mist: 0.003, exposure: -0.4, bloom: 0.16, contrast: 1.2 },
  fog: { sun: [0.6, 0.45, -0.5], light: [3.4, 2.9, 2.3], sky: { top: hex('#a9b8c4'), horizon: hex('#d4d8d6'), ground: hex('#6a6c64') }, clouds: 0.8, air: 0.02, mist: 0.03, exposure: 1.4, contrast: 1.2, saturation: 1 },
  snow: { sun: [0.7, 0.4, 0.35], light: [4.4, 3.7, 3], sky: { top: hex('#3c74c4'), horizon: hex('#d6e2ee'), ground: hex('#9aa6b4') }, clouds: 0.3, air: 0.003, exposure: 2.2, saturation: 1 },
  noon: { sun: [0.35, 1, 0.3], light: [5, 4.6, 4.1], sky: { top: hex('#2a66c2'), horizon: hex('#d8d6cc'), ground: hex('#a08a6a') }, clouds: 0.25, air: 0.002, exposure: 1.8, saturation: 1.05, contrast: 1.12 },
} as const satisfies Record<string, Look>;

/** What createRenderer takes for a look. */
export const settings = (look: Look): Omit<RendererOptions, 'canvas' | 'sky'> & { sky: SkyPixels } => ({
  sky: paintSky(look),
  lighting: { direction: look.sun, radiance: look.light },
  effects: {
    fog: { extinction: look.air, layerExtinction: look.mist ?? 0, layerFalloff: 3, anisotropy: 0.6, distance: 120 },
    ambientOcclusion: { enabled: true, radius: 0.8 },
    exposure: { compensation: look.exposure },
    finish: { bloom: look.bloom ?? 0.08, contrast: look.contrast ?? 1.08, saturation: look.saturation ?? 1.1 },
  },
});
/** Change to another look while the game runs, for example at nightfall. */
export async function use(renderer: Renderer, look: Look): Promise<void> {
  const { lighting, effects = {}, sky } = settings(look);
  Object.assign(renderer.lighting, lighting);
  Object.assign(renderer.effects.fog, effects.fog);
  Object.assign(renderer.effects.exposure, effects.exposure);
  Object.assign(renderer.effects.finish, effects.finish);
  await renderer.setSky(sky);
}
