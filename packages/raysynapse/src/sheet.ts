// How a part of the package with a module of its own draws into the picture, to look inside it.
import type { Memory } from './wasm.js';
import type { Vector3Tuple, Vector4Tuple } from './types.js';

/** Words in the scene. */
export interface DebugWords { readonly text: string; readonly position: Vector3Tuple; readonly size: number; readonly color: Vector4Tuple; /** 0 shows through walls, dimmed. 1 is hidden by them. 2 looks the same everywhere. */ readonly depth: number }
/** Where `draw` of a world, a map or a crowd draws. `renderer.debug` is one. */
export interface DebugTarget {
  /** Where the picture is taken from. What is far from there is left out. */
  readonly eye: Vector3Tuple;
  /** Lines and triangles of 48 bytes each, as `DebugRecord` of C++ has them, and words. For one frame, in a group with this name. */
  put(records: Uint8Array, words: readonly DebugWords[], channel?: string): unknown;
}

/** @internal Hand over what native/sheet.hpp holds. */
export function show(to: DebugTarget, module: Memory & { sheetWords(index: number): string }, at: number, channel: string): void {
  const n = module.HEAPF64, first = at >> 3, [from, count, labels] = [n[first]!, n[first + 1]!, n[first + 2]!];
  const words = Array.from({ length: labels }, (_, i): DebugWords => {
    const own = n.subarray(first + 3 + i * 9, first + 12 + i * 9) as unknown as [number, number, number, number, number, number, number, number, number];
    return { position: [own[0], own[1], own[2]], size: own[3], color: [own[4], own[5], own[6], own[7]], depth: own[8], text: module.sheetWords(i) };
  });
  to.put(module.HEAPU8.subarray(from, from + count * 48), words, channel);
}
