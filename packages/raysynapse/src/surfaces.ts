// The surface shaders of a game: the file that `npx raysynapse shaders` writes. See docs/shaders.md.
import { fail, RaySynapseError } from './errors.js';
import { among, nearest } from './options.js';
import type { Packed } from './shaders.js';
import { download } from './wasm.js';

/** One picture that surface shaders read and {@link Renderer.paint} changes. */
export interface PaintedPicture {
  readonly width: number;
  readonly height: number;
  /** Four channels or one, a byte each. @defaultValue 'rgba8' */
  readonly format?: 'rgba8' | 'r8';
}
/** Which pixels of a picture {@link Renderer.paint} changes. (0, 0) lies at texture coordinate (0, 0). */
export interface PaintedPart {
  readonly x?: number;
  readonly y?: number;
  readonly width: number;
  readonly height: number;
  /** Pixels from the start of one row to the next in your array, when it is wider than the part. */
  readonly stride?: number;
}

/** What the file says about each shader. */
interface Surface { readonly name: string; readonly behind: boolean; readonly pictures: number }
/** @internal */
export interface Surfaces extends Packed { readonly id: string; readonly shaders: readonly Surface[] }

const again = 'Run npx raysynapse shaders in the folder of your game';
/** @internal */
export async function fetchSurfaces(source: string | URL): Promise<Surfaces> {
  const url = new URL(source, globalThis.location?.href).href;
  // The newest one, also from a server that lets the browser keep files. An unchanged file does not travel again.
  const response = await download(url, { cache: 'no-cache' }).catch((error: unknown) => fail('network', `The surface shaders did not load. ${error instanceof RaySynapseError ? error.message : String(error)}. ${again}`, error));
  const found = await response.json().catch(() => null) as Surfaces | null;
  if (!found || !Array.isArray(found.shaders) || !Array.isArray(found.files)) return fail('asset', `${url} holds no surface shaders. ${again}, which writes public/shaders.json`);
  return found;
}
/** @internal A file of another version could name lines that are now others. */
export function checkSurfaces({ id }: Surfaces, base: Packed): void {
  if (id !== base.id) fail('asset', `The surface shaders were compiled for another version of raysynapse. ${again} again`);
}

/** @internal Between the name of a shader and its place in Quality::shaders. */
export class SurfaceNames {
  readonly list: string[] = [];
  /** Whether one of them reads what is behind it. */
  behind = false;
  numberOf(_of: string, name: unknown, path: string): number {
    const number = this.list.indexOf(name as string);
    if (number >= 0) return number;
    if (typeof name !== 'string') return fail('option', `${path} takes the name of a surface shader or null, not ${String(name)}`);
    return fail('option', this.list.length ? `${path} asks for the surface shader ${name}, which this game does not have.${nearest(name, this.list)}${among(this.list)}` : `${path} asks for the surface shader ${name}, and this renderer has none. Compile yours with npx raysynapse shaders and give createRenderer({ shaders: './shaders.json' })`);
  }
  // Ground with layers has a shader of the engine, which joins after those of the game.
  nameOf(_of: string, number: number): string { return this.list[number] ?? 'terrain_layers'; }
}
