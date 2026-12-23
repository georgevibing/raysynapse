// importer/gltf.js, bundled by importer/bundle.mjs.
export interface From { readonly base?: string | undefined; readonly address?: string | undefined; readonly files?: readonly (readonly [name: string, file: Blob])[] }
export function importFile(bytes: Uint8Array, name: string, from?: From): Promise<{ bytes: Uint8Array; notes: string[] }>;
