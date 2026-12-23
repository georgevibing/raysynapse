// Turn a model into the pack that Stage::load reads, with the importer that C++ games use.
import { importModel } from '../../../engine/animation/model.mjs';
import { failure, report } from '../../../engine/animation/model-report.mjs';
import { setBase } from './codec.js';
import { ready } from './mikktspace.js';
import { files } from './node.js';

/** Find the files that a model names: among the given ones, or next to its address. */
function finder(address, given) {
  const named = new Map(given.map(([name, file]) => [name.split(/[\\/]/).at(-1).toLowerCase(), file])), asked = new Map();
  return async (path) => {
    const file = named.get(path.split('/').at(-1).toLowerCase());
    if (file) return new Uint8Array(await file.arrayBuffer());
    if (!address) return null;
    const url = new URL(path.split('/').map(encodeURIComponent).join('/'), address).href;
    if (!asked.has(url)) asked.set(url, fetch(url).catch(() => null));
    const response = await asked.get(url);
    // Many servers answer with a page when there is no file.
    if (!response?.ok || response.headers.get('content-type')?.startsWith('text/html')) return null;
    return new Uint8Array(await response.clone().arrayBuffer());
  };
}

/** Returns { bytes, notes }, or throws an Error whose message says what to do. */
export async function importFile(bytes, name, { base, address, files: given = [] } = {}) {
  setBase(base);
  await ready;
  const input = 'in/' + name.replaceAll('/', ' '), output = 'out/model.pack';
  files.set(input, bytes);
  try {
    const result = await importModel(input, output, { read: finder(address, given) });
    // The lines that every tool prints, without the first one and without texture sizes.
    const notes = report(name, { ...result, textures: [] }).slice(1).map((line) => line.replace(`${name}: `, ''));
    const pack = files.get(output);
    return { bytes: pack.byteLength === pack.buffer.byteLength ? pack : pack.slice(), notes };
  } catch (error) {
    // The advice below is about the file. This problem is in the page.
    if (/content security policy/i.test(error?.message)) throw Error(`${name} could not be imported. ${error.message}`, { cause: error });
    throw Error(failure(name, error).join(' '), { cause: error });
  } finally {
    files.clear();
  }
}
