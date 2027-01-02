// examples/starter/template/host/web/support.js, copied by build.mjs so that both decide alike.
import type { Level } from './types.js';
export interface Checked { ok: boolean; adapter: GPUAdapter | null; device?: GPUDevice; slow?: boolean; title: string; steps: string[] }
export function check(env: { gpu: GPU | undefined; secure: boolean; agent: string }): Promise<Checked>;
export function computer(navigator: Navigator): { memory?: number | undefined; cores?: number | undefined };
export function suggest(device: { adapter: GPUAdapter | null; memory?: number | undefined; cores?: number | undefined; touch?: boolean | undefined; limit?: Level | null }): { preset: Level; highest: Level; reason: string };
export interface Pacer {
  frame(milliseconds: number, gpuMilliseconds?: number): { step: number; reason: 'slow' | 'room' | 'limited'; ms: number } | null;
  pause(): void;
  resize(steps: readonly number[]): number;
  readonly step: number;
  readonly limited: boolean;
}
export function pacer(options: { steps: readonly number[]; rates?: readonly number[]; step?: number; top?: number | ((step: number) => number); display?: number; warm?: number; often?: number }): Pacer;
export function autoSteps(table: readonly { preset: string; picture: number; rate: number; work: number }[], upscaling?: boolean): { at: number; work: number; rate: number }[];
export function refreshRate(times: readonly number[]): number;
export function renderSize(box: { width: number; height: number; ratio?: number; share?: number; limit?: number; most?: number }): { width: number; height: number };
