// Loading a WebAssembly module of this package, lending it memory and turning its exceptions into errors.
import { fail, RaySynapseError, type ErrorCode } from './errors.js';

export interface Memory { HEAPU8: Uint8Array; HEAP32: Int32Array; HEAPU32: Uint32Array; HEAPF32: Float32Array; HEAPF64: Float64Array }
/** What each module has of the Emscripten runtime. */
export interface Runtime extends Memory {
  _malloc(bytes: number): number;
  _free(address: number): void;
  getExceptionMessage(error: unknown): [type: string, message: string];
  decrementExceptionRefcount(error: unknown): void;
  stackSave(): number;
  stackRestore(address: number): void;
}

/** Where a file of the package is: next to this script, or under `assetBase`. */
export const locate = (path: string, own: () => URL, base: string | URL | undefined): string => {
  if (base === undefined) return own().href;
  const folder = new URL(base, globalThis.location?.href).href;
  return new URL(path, folder.endsWith('/') ? folder : folder + '/').href;
};

export async function download(url: string, init?: RequestInit): Promise<Response> {
  let response: Response;
  try {
    response = await fetch(url, init);
  } catch (cause) {
    if ((cause as Error)?.name === 'AbortError') throw cause;
    return fail('network', `Cannot download ${url}. Check the connection and that the address allows this page (CORS)`, cause);
  }
  return response.ok ? response : fail('network', `Cannot download ${url}. The server answered ${response.status}`);
}

/** Download a file of this package. A server that does not have it often answers with a page. */
export async function own(url: string): Promise<Response> {
  const response = await download(url);
  if (!response.headers.get('content-type')?.startsWith('text/html')) return response;
  return fail('network', url.includes('/.vite/')
    ? "Vite moved the script of raysynapse away from its other files. Add optimizeDeps: { exclude: ['raysynapse'] } to vite.config and start Vite again"
    : `The server answered with a page instead of ${url}. Serve the dist folder of raysynapse as it is, or name its address with assetBase`);
}

/** Keep a download for the next renderer. A failed one is tried again next time. */
export function once<T>(cache: Map<string, Promise<T>>, key: string, make: () => Promise<T>): Promise<T> {
  let made = cache.get(key);
  if (!made) {
    cache.set(key, (made = make()));
    made.catch(() => cache.delete(key));
  }
  return made;
}

const codes = new Map<string, Promise<WebAssembly.Module>>();
/** Download and compile a module. Every renderer or mixer of the page shares it. */
export const compile = (url: string): Promise<WebAssembly.Module> => once(codes, url, async () => {
  const response = await own(url);
  // Some servers send .wasm files without their type, which streaming refuses.
  return response.headers.get('content-type')?.startsWith('application/wasm') ? WebAssembly.compileStreaming(response) : WebAssembly.compile(await response.arrayBuffer());
});

/** Start compiled code with the script that Emscripten made for it. */
export const start = <T extends Runtime>(create: (options: object) => Promise<unknown>, code: WebAssembly.Module, options: object = {}): Promise<T> => new Promise((done, failed) => {
  create({
    ...options,
    instantiateWasm(imports: WebAssembly.Imports, use: (instance: WebAssembly.Instance, module: WebAssembly.Module) => void) {
      WebAssembly.instantiate(code, imports).then((instance) => use(instance, code), failed);
      return {};
    },
  }).then((made) => done(made as T), failed);
});

/** Copy arrays into a module for the length of one call. An absent array has address 0. */
export function lend<T>(module: Runtime, arrays: readonly (ArrayBufferView | null | undefined)[], use: (...addresses: number[]) => T): T {
  const held: number[] = [];
  try {
    return use(...arrays.map((array) => {
      if (!array) return 0;
      const at = module._malloc(Math.max(1, array.byteLength));
      if (!at) fail('budget', `There is no memory left for ${array.byteLength} bytes`);
      held.push(at);
      module.HEAPU8.set(new Uint8Array(array.buffer, array.byteOffset, array.byteLength), at);
      return at;
    }));
  } finally {
    for (const at of held) module._free(at);
  }
}

/** Run a call into a module. `what` names it in the error for a fault inside. */
export function guard<T>(module: Runtime, what: string, run: () => T, code?: ErrorCode): T {
  const stack = module.stackSave();
  try {
    return run();
  } catch (error) {
    // An exception that leaves the module leaves its stack behind. A frame that fails again and again would fill it.
    module.stackRestore(stack);
    if (error instanceof RaySynapseError) throw error;
    if (error instanceof Error) return fail('internal', `${what} stopped: ${error.message}`, error);
    const [type, message] = module.getExceptionMessage(error);
    module.decrementExceptionRefcount(error);
    if (/bad_alloc/.test(type)) return fail('budget', 'The browser gives this page no more memory');
    // The module gives C++ names in their short form. build.mjs checks that it still holds this one.
    if (type === 'N10raysynapse5stage4FullE') return fail('budget', message);
    return fail(code ?? (/invalid_argument|out_of_range|length_error|domain_error/.test(type) ? 'option' : 'internal'), message || type);
  }
}
