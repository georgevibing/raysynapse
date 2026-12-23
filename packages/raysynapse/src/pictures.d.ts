// importer/pictures.js, bundled by importer/bundle.mjs.
export function readExr(bytes: Uint8Array, base?: string): Promise<{ width: number; height: number; data: Float32Array }>;
export function readOther(bytes: Uint8Array, name: string): { width: number; height: number; data: Uint8Array } | null;
