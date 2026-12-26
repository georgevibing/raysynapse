// How `npx raysynapse` finds the renderers of a page. A page never needs it, and it changes no picture.
import type { Renderer } from './renderer.js';

const key = Symbol.for('raysynapse');
const place = globalThis as { [key]?: { readonly renderers: Set<Renderer> } };
/** @internal */
export const register = (renderer: Renderer): void => { (place[key] ??= { renderers: new Set() }).renderers.add(renderer); };
/** @internal */
export const forget = (renderer: Renderer): void => { place[key]?.renderers.delete(renderer); };
