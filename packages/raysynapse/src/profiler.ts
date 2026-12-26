// Where the time of a frame goes: engine/render/profile.hpp under the same names. See docs/profiler.md.
import { fail } from './errors.js';
import type { Native } from './native.js';

/** What {@link Profiler.start} takes. */
export interface ProfilerSettings {
  /** Milliseconds a frame should take. @defaultValue 1000 / 60 */
  readonly target?: number;
  /** A frame this many times the median and the target is a hitch. @defaultValue 2 */
  readonly hitch?: number;
  /** Stop recording soon after a hitch, so {@link Profiler.trace} still has it. @defaultValue false */
  readonly holdOnHitch?: boolean;
  /** Frames kept. @defaultValue 1200 */
  readonly frames?: number;
  /** Zones kept, 32 bytes each. A quarter as many passes of the graphics card. @defaultValue 65536 */
  readonly spans?: number;
}
/** One line of a table: a zone below the zone that holds it. Averages of a frame, in milliseconds. */
export interface ProfileRow {
  readonly name: string;
  /** How many zones hold it. */
  readonly depth: number;
  readonly ms: number;
  /** Without the zones inside it. */
  readonly ownMs: number;
  /** In a single frame. */
  readonly worstMs: number;
  readonly calls: number;
  /** True for time spent waiting. */
  readonly wait?: true;
}
/** A frame that took much longer than those before. */
export interface ProfileHitch {
  readonly frame: number;
  readonly ms: number;
  readonly usualMs: number;
  /** One sentence that names what took longer. */
  readonly why: string;
}
/** What {@link Profiler.report} answers. Times are milliseconds. */
export interface ProfileReport {
  readonly frames: number;
  readonly averageMs: number;
  readonly medianMs: number;
  /** 95 and 99 of 100 frames took less. */
  readonly p95Ms: number;
  readonly p99Ms: number;
  readonly worstMs: number;
  /** Of the page, without waits. */
  readonly cpuMs: number;
  /** Of the graphics card, or null where the browser does not measure it. */
  readonly gpuMs: number | null;
  /** Share of the frames that took more than 1.5 times the target. */
  readonly late: number;
  /** What holds the frame rate back. */
  readonly limit: 'processor' | 'graphics card' | 'processor and graphics card' | 'display' | 'unknown';
  /** Zones that did not fit. */
  readonly lost: number;
  /** What the page did, with your own zones. */
  readonly game: readonly ProfileRow[];
  /** What the graphics card did, one row a pass. */
  readonly graphics: readonly ProfileRow[];
  /** Averages of {@link Profiler.count} and of what the renderer counts, such as `Draws` and `Triangles`. */
  readonly counters: Readonly<Record<string, number>>;
  readonly hitches: readonly ProfileHitch[];
}

const frozen = <T>(value: T): T => {
  if (value && typeof value === 'object') Object.values(value).forEach(frozen), Object.freeze(value);
  return value;
};

/**
 * Records where the time of each frame goes, on the page and on the graphics card. Nothing is measured until {@link start}.
 *
 * ```ts
 * renderer.profiler.start();
 * renderer.start((seconds) => renderer.profiler.measure('Enemies', () => updateEnemies(seconds)));
 * // Some seconds later:
 * console.table(renderer.profiler.report().graphics);
 * ```
 */
export class Profiler {
  readonly #native: Native;
  readonly #names = new Map<string, number>();
  readonly #hidden = (): void => { if (this.running) this.#native.call('profileSkip'); };
  #running = false;
  /** @internal */
  constructor(native: Native) { this.#native = native; }

  /** Record from now on, from nothing. */
  start({ target = 1000 / 60, hitch = 2, holdOnHitch = false, frames = 1200, spans = 65536 }: ProfilerSettings = {}): void {
    for (const [name, value] of Object.entries({ frames, spans })) if (!Number.isInteger(value) || value < 0) fail('option', `profiler.start takes ${name} as a whole number, not ${String(value)}`);
    this.#names.clear();
    this.#native.call('profileStart', target, hitch, holdOnHitch, frames, spans);
    this.#running = true;
    document.addEventListener('visibilitychange', this.#hidden); // A page in the background draws no frames, which is no hitch.
  }
  /** Stop recording. What was recorded stays readable. */
  stop(): void {
    this.#running = false;
    document.removeEventListener('visibilitychange', this.#hidden);
    this.#native.call('profileStop');
  }
  /** False again after {@link stop}, and with `holdOnHitch` soon after a hitch. */
  get running(): boolean { return this.#running && this.#native.call('profileRuns'); }
  /** Run something and time it. Zones inside each other make a tree. Without a recording it only runs. A promise is timed up to its first wait. */
  measure<T>(name: string, run: () => T): T {
    if (!this.#running) return run();
    this.#native.call('profileOpen', this.#name(name));
    try {
      return run();
    } finally {
      this.#native.call('profileClose');
    }
  }
  /** A number of this frame, such as how many enemies are awake. The same name again adds up. At most 32 names. */
  count(name: string, value: number): void { if (this.#running) this.#native.call('profileCount', this.#name(name), value); }
  /** This frame does not count, for example because the game was paused. */
  skip(): void { if (this.#running) this.#native.call('profileSkip'); }

  /** Averages, tables and hitches of the newest frames. 0 takes all that are kept. */
  report(newest = 0): ProfileReport | null {
    const text = this.#native.call('profileText', 0, newest);
    if (!text) return null;
    const { threads: _, ...report } = JSON.parse(text) as ProfileReport & { threads: unknown };
    return frozen(report);
  }
  /** A file for https://ui.perfetto.dev, which shows every zone on a line of time. */
  trace(): string { return this.#native.call('profileText', 1, 0); }
  /** A table with a row for each frame. */
  csv(): string { return this.#native.call('profileText', 2, 0); }

  /** @internal At the start of each frame. */
  _frame(): void { if (this.#running) this.#native.call('profileFrame'); }
  #name(text: string): number {
    let id = this.#names.get(text);
    if (id === undefined) this.#names.set(text, (id = this.#native.call('profileName', String(text))));
    return id;
  }
}

/** One kind of thing in graphics memory. */
export interface MemoryUse {
  readonly name: string;
  readonly kind: string;
  readonly bytes: number;
  /** The most there was at once. */
  readonly peak: number;
  /** How many there are. */
  readonly count: number;
}
/** What {@link Renderer.memory} answers. */
export interface MemoryReport {
  /** False without `trackMemory`. Then there are no names and no sums. */
  readonly tracked: boolean;
  /** Bytes of the renderer in graphics memory, worked out from what it asked for. */
  readonly bytes: number | null;
  readonly peak: number | null;
  /** Bytes that WebAssembly has taken. It never gives any back. */
  readonly program: number;
  /** The largest first. */
  readonly uses: readonly MemoryUse[];
}
/** @internal */
export const readMemory = (text: string): MemoryReport => {
  const { tracked, bytes, peak, program, uses } = JSON.parse(text) as MemoryReport;
  return frozen({ tracked, bytes, peak, program, uses });
};
