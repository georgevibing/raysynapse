// Turn a model into the pack that Stage::load reads, with the importer that C++ games use.
import { importLevel, levelFailure, levelReport } from '../../../raysynapse/animation/level.mjs';
import { importModel } from '../../../raysynapse/animation/model.mjs';
import { failure, report } from '../../../raysynapse/animation/model-report.mjs';
import { setBase } from './codec.js';
import { tangents } from './mikktspace.js';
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

/** Inspect the text of the file. A false negative only costs time: importFile detects it and restarts. */
function wantsTangents(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  if (bytes.length < 20 || view.getUint32(0) !== 0x676c5446) return true; // Not a .glb, so its maps show later.
  return /normalTexture/i.test(new TextDecoder('latin1').decode(bytes.subarray(20, 20 + view.getUint32(12, true))));
}

/** Returns { bytes, notes }, or throws an Error whose message says what to do. With `level` the file becomes a level of many models. */
export async function importFile(bytes, name, { base, address, files: given = [], level = false, animated = false } = {}) {
  setBase(base);
  const input = 'in/' + name.replaceAll('/', ' '), output = 'out/model.pack';
  const read = finder(address, given), run = async () => {
    files.set(input, bytes);
    const options = { read, virtualGeometry: false, animated }; // See clusters.js.
    return level ? importLevel(input, output, { ...options, name }) : importModel(input, output, options);
  };
  tangents.missed = false;
  try {
    if (wantsTangents(bytes)) await tangents.start();
    const result = await run().catch(async (error) => {
      if (!tangents.missed) throw error;
      await tangents.start();
      return run();
    });
    // The lines that every tool prints, without the first one and without texture sizes.
    const lines = level ? levelReport(name, { ...result, textures: [], models: result.models.filter((m) => m.dropped.length), lights: [], cameras: [], shots: [], properties: [] }).filter((line) => !/ placements?\b/.test(line)) : report(name, { ...result, textures: [] }).slice(1);
    const notes = lines.map((line) => line.replace(`${name}: `, ''));
    const pack = files.get(output);
    return { bytes: pack.byteLength === pack.buffer.byteLength ? pack : pack.slice(), notes };
  } catch (error) {
    // The advice below is about the file. This problem is in the page.
    if (/content security policy/i.test(error?.message)) throw Error(`${name} could not be imported. ${error.message}`, { cause: error });
    throw Error((level ? levelFailure : failure)(name, error).join(' '), { cause: error });
  } finally {
    files.clear();
  }
}
