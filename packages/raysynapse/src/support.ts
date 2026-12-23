import { check, suggest, type Checked } from './device-support.js';
import { fail } from './errors.js';
import type { Level } from './types.js';

/** What {@link checkSupport} found. */
export interface Support {
  /** True when {@link createRenderer} can draw here. */
  readonly ok: boolean;
  /** True for a graphics adapter in software. It draws correctly but slowly. */
  readonly slow: boolean;
  /** One sentence for the player when `ok` is false. */
  readonly title: string;
  /** What the player can do about it, in the order to try. */
  readonly steps: readonly string[];
  /** The quality level that suits this device, and why. `quality: 'auto'` starts with it. */
  readonly quality: Level;
  readonly reason: string;
}
/** @internal */
export interface Started { device: GPUDevice; adapter: GPUAdapter; support: Support }

let spare: Started | null = null;

async function open(): Promise<{ support: Support; started: Started | null }> {
  if (typeof navigator === 'undefined') return fail('unsupported', 'RaySynapse draws in a browser. Call it from code that runs in the page, not on the server');
  const agent = navigator.userAgent;
  const found: Checked = await check({ gpu: navigator.gpu, secure: globalThis.isSecureContext, agent });
  const { preset, reason } = suggest({ adapter: found.adapter, agent, memory: (navigator as { deviceMemory?: number }).deviceMemory, cores: navigator.hardwareConcurrency, touch: globalThis.matchMedia?.('(pointer: coarse)').matches });
  const support = Object.freeze({ ok: found.ok, slow: found.slow === true, title: found.title, steps: Object.freeze([...found.steps]), quality: preset, reason });
  return { support, started: found.ok ? { device: found.device!, adapter: found.adapter!, support } : null };
}

/**
 * Find out whether this browser and device can draw, before anything large downloads. It never
 * throws in a browser. When `ok` is false, show `title` and `steps` to the player.
 */
export async function checkSupport(): Promise<Support> {
  if (spare) return spare.support;
  const { support, started } = await open();
  if (started && !spare) keep(started);
  else started?.device.destroy();
  return support;
}

// The next renderer takes the device that the check made.
function keep(started: Started): void {
  spare = started;
  void started.device.lost.then(() => { if (spare === started) spare = null; });
}

/** @internal */
export async function takeDevice(): Promise<Started> {
  const ready = spare;
  spare = null;
  if (ready) return ready;
  const { support, started } = await open();
  return started ?? fail('unsupported', [support.title, ...support.steps].join(' '));
}
