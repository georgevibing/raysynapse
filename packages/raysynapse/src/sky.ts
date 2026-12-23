import { fail } from './errors.js';
import { components } from './math.js';
import { download, type Native } from './native.js';
import type { Vec3 } from './types.js';

/** Colours of a clear sky, in linear light. */
export interface SkyGradient { readonly top?: Vec3; readonly horizon?: Vec3; readonly ground?: Vec3 }
/** Linear RGB radiance, three numbers a pixel, twice as wide as high. The first row is straight up. */
export interface SkyPixels { readonly width: number; readonly height: number; readonly data: Float32Array }
/** How a sky is used. */
export interface SkyOptions {
  /** Draw it behind the scene. False keeps only its light and shows `lighting.clear`. True by default. */
  readonly visible?: boolean;
  /** Turn it around the vertical axis, in radians. */
  readonly rotation?: number;
}
/** The address of a Radiance `.hdr` picture, its bytes, pixels, a gradient, or null for none. */
export type SkySource = string | URL | ArrayBuffer | SkyPixels | SkyGradient | null;

// The sky of the C++ starter.
const clear = { top: [0.16, 0.3, 0.62], horizon: [0.75, 0.85, 1], ground: [0.2, 0.2, 0.19] } as const;

/** @internal */
export function gradient(colours: SkyGradient): SkyPixels {
  for (const key of Object.keys(colours)) if (!(key in clear)) fail('option', `A sky has no setting ${key}. Use top, horizon and ground, or width, height and data`);
  const [top, horizon, ground] = (['top', 'horizon', 'ground'] as const).map((name) => components(colours[name] ?? clear[name], 3, `The sky colour ${name}`)) as [number[], number[], number[]];
  const width = 64, height = 32, data = new Float32Array(width * height * 3);
  for (let y = 0; y < height; ++y) {
    const up = Math.cos(((y + 0.5) / height) * Math.PI), high = Math.sqrt(Math.max(up, 0));
    const t = Math.min(1, Math.max(0, (up + 0.08) / 0.14)), edge = t * t * (3 - 2 * t);
    const row = [0, 1, 2].map((i) => ground[i]! + (horizon[i]! + (top[i]! - horizon[i]!) * high - ground[i]!) * edge);
    for (let x = 0; x < width; ++x) data.set(row, (y * width + x) * 3);
  }
  return { width, height, data };
}

/** @internal */
export async function applySky(native: Native, source: SkySource, { visible = true, rotation = 0 }: SkyOptions, signal?: AbortSignal): Promise<void> {
  if (!Number.isFinite(rotation)) fail('option', 'The rotation of a sky takes a finite angle in radians');
  if (source === null) return native.run('clearSky');
  if (typeof source === 'string' || source instanceof URL || source instanceof ArrayBuffer) {
    const name = source instanceof ArrayBuffer ? 'sky.hdr' : String(source);
    const bytes = new Uint8Array(source instanceof ArrayBuffer ? source : await (await download(name, signal ? { signal } : {})).arrayBuffer());
    return native.lend([bytes], (at) => native.attempt('asset', 'setSkyFile', at!, bytes.length, name.split(/[\\/]/).at(-1) || name, rotation, visible));
  }
  const { width, height, data } = 'data' in source ? source : gradient(source);
  if (!(data instanceof Float32Array) || !(width > 0 && height > 0) || data.length !== width * height * 3) fail('option', 'A sky of pixels needs width, height and a Float32Array with three numbers a pixel');
  native.lend([data], (at) => native.run('setSky', width, height, at!, rotation, visible));
}
