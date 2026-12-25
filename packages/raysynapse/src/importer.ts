// Loading models. The importer is a separate download that starts with the first model file.
import { fail } from './errors.js';
import { download } from './wasm.js';

export interface Imported { readonly bytes: Uint8Array; readonly notes: readonly string[] }
interface Answer extends Imported { readonly id: number; readonly error?: string; readonly ready?: boolean }

let worker: Promise<Worker | null> | null = null, next = 0;
const waiting = new Map<number, (answer: Answer) => void>();

/** Start the worker, or null where the page may not: a script from another site, or a strict policy. */
function start(): Promise<Worker | null> {
  return (worker ??= new Promise((done) => {
    let made: Worker;
    try {
      made = new Worker(new URL('./gltf-worker.js', import.meta.url), { type: 'module' });
    } catch {
      return done(null);
    }
    const slow = setTimeout(() => done(null), 10_000);
    made.onerror = () => {
      clearTimeout(slow);
      done(null);
      for (const [id, answer] of waiting) answer({ id, error: 'The importer stopped. The model may need more memory than the browser gives', bytes: new Uint8Array(), notes: [] });
      waiting.clear();
      worker = null;
    };
    made.onmessage = ({ data }: MessageEvent<Answer>) => {
      if (data.ready) {
        clearTimeout(slow);
        return done(made);
      }
      waiting.get(data.id)?.(data);
      waiting.delete(data.id);
    };
  }));
}

/** @internal */
export const folderOf = (base: string | URL | undefined): string | undefined => (base === undefined ? undefined : new URL(base, location.href).href.replace(/\/?$/, '/'));

/** Turn the bytes of a model file into the pack that the engine loads, or with `level` into a level file. @internal */
export async function importModel(bytes: Uint8Array, name: string, address: string | null, base: string | URL | undefined, files: readonly File[], signal?: AbortSignal, level = false): Promise<Imported> {
  const json = /^(?:\xef\xbb\xbf)?\s*\{/.test(String.fromCharCode(...bytes.subarray(0, 64)));
  const glb = json ? await toGlb(bytes, name, address, files, signal) : bytes;
  const from = { base: folderOf(base), address: address === null ? undefined : new URL(address, location.href).href, files: files.map((file) => [file.name, file] as const), level };
  const helper = await start();
  if (helper) {
    const id = ++next, answer = new Promise<Answer>((done) => waiting.set(id, done));
    // The caller may still use its bytes, so the worker gets a copy.
    const copy = glb.slice();
    helper.postMessage({ id, bytes: copy, name, from }, [copy.buffer]);
    const { error, ...made } = await answer;
    return error === undefined ? made : fail('asset', error);
  }
  const { importFile } = await import('./gltf.js');
  try {
    return await importFile(glb, name, from);
  } catch (error) {
    return fail('asset', (error as Error).message, error);
  }
}

interface Reference { uri?: string; bufferView?: number; mimeType?: string }
interface Json { buffers?: (Reference & { byteLength: number })[]; bufferViews?: { buffer: number; byteOffset?: number; byteLength: number }[]; images?: Reference[] }

/** Join a .gltf file and the files it names into one .glb. */
async function toGlb(bytes: Uint8Array, name: string, address: string | null, files: readonly File[], signal?: AbortSignal): Promise<Uint8Array> {
  let json: Json;
  try {
    json = JSON.parse(new TextDecoder().decode(bytes)) as Json;
  } catch (cause) {
    return fail('asset', `${name} is damaged. Export it again as glTF Binary (.glb)`, cause);
  }
  const { buffers = [], images = [] } = json, views = (json.bufferViews ??= []);
  const read = async (uri: string): Promise<{ data: Uint8Array; type: string }> => {
    const inside = uri.startsWith('data:'), last = inside ? '' : decodeURIComponent(uri).split('/').at(-1)!.toLowerCase();
    const given = files.find((file) => file.name.toLowerCase() === last);
    if (given) return { data: new Uint8Array(await given.arrayBuffer()), type: given.type };
    if (!inside && !address) fail('asset', `${name} needs the file ${uri}. Load it by its address, give the file in the option files, or export glTF Binary (.glb), which holds everything`);
    const response = await download(inside ? uri : new URL(uri, new URL(address!, location.href)).href, signal ? { signal } : {});
    return { data: new Uint8Array(await response.arrayBuffer()), type: response.headers.get('content-type')?.split(';')[0] ?? '' };
  };
  const [bins, pictures] = await Promise.all([
    Promise.all(buffers.map(({ uri }) => (uri === undefined ? fail('asset', `${name} has a buffer without a file`) : read(uri)))),
    Promise.all(images.map(({ uri }) => (uri === undefined ? null : read(uri)))),
  ]);
  const parts: Uint8Array[] = [], starts: number[] = [];
  let size = 0;
  const add = (part: Uint8Array): number => {
    const at = size;
    parts.push(part);
    size += Math.ceil(part.length / 4) * 4;
    return at;
  };
  bins.forEach(({ data }, i) => {
    if (data.length < buffers[i]!.byteLength) fail('asset', `${name} needs ${buffers[i]!.byteLength} bytes from ${buffers[i]!.uri!.slice(0, 80)}, which has ${data.length}`);
    starts.push(add(data));
  });
  for (const view of views) {
    view.byteOffset = (view.byteOffset ?? 0) + (starts[view.buffer] ?? fail('asset', `${name} names a buffer that it does not have`));
    view.buffer = 0;
    for (const extension of Object.values((view as { extensions?: Record<string, { buffer?: number; byteOffset?: number }> }).extensions ?? {}))
      if (extension.buffer !== undefined) {
        extension.byteOffset = (extension.byteOffset ?? 0) + starts[extension.buffer]!;
        extension.buffer = 0;
      }
  }
  pictures.forEach((picture, i) => {
    if (!picture) return;
    const image = images[i]!, at = add(picture.data), [a, b] = picture.data;
    image.bufferView = views.push({ buffer: 0, byteOffset: at, byteLength: picture.data.length }) - 1;
    image.mimeType ??= a === 0x89 ? 'image/png' : a === 0xff ? 'image/jpeg' : a === 0xab ? 'image/ktx2' : a === 0x52 && b === 0x49 ? 'image/webp' : picture.type;
    delete image.uri;
  });
  json.buffers = size ? [{ byteLength: size }] : [];
  const text = new TextEncoder().encode(JSON.stringify(json)), length = Math.ceil(text.length / 4) * 4;
  const out = new Uint8Array(12 + 8 + length + (size ? 8 + size : 0)), words = new DataView(out.buffer);
  [0x46546c67, 2, out.length, length, 0x4e4f534a].forEach((word, i) => words.setUint32(i * 4, word, true));
  out.fill(0x20, 20, 20 + length).set(text, 20);
  if (size) {
    words.setUint32(20 + length, size, true);
    words.setUint32(24 + length, 0x004e4942, true);
    let at = 28 + length;
    for (const part of parts) {
      out.set(part, at);
      at += Math.ceil(part.length / 4) * 4;
    }
  }
  return out;
}
