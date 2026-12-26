// examples/starter/template/host/web/support.js, copied by build.mjs so that both decide alike.
import type { Level } from './types.js';
export interface Checked { ok: boolean; adapter: GPUAdapter | null; device?: GPUDevice; slow?: boolean; title: string; steps: string[] }
export function check(env: { gpu: GPU | undefined; secure: boolean; agent: string }): Promise<Checked>;
export function computer(navigator: Navigator): { memory?: number | undefined; cores?: number | undefined };
export function suggest(device: { adapter: GPUAdapter | null; agent?: string; memory?: number | undefined; cores?: number | undefined; touch?: boolean | undefined }): { preset: Level; reason: string };
export function tuner(preset: Level): { frame(milliseconds: number): { preset: Level; median: number; late: number } | null; stop(): void; readonly done: boolean };
export function renderSize(box: { width: number; height: number; ratio?: number; tier?: Level; limit?: number }): { width: number; height: number };
