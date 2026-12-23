// Turn a .glb into the pack that Stage::load reads, with the importer that C++ games use.
import { importModel } from '../../../engine/animation/model.mjs';
import { failure, report } from '../../../engine/animation/model-report.mjs';
import { setBase } from './codec.js';
import { ready } from './mikktspace.js';
import { files } from './node.js';

/** Returns { bytes, notes }, or throws an Error whose message says what to do. */
export async function importGlb(bytes, name, base) {
  setBase(base);
  await ready;
  const input = 'in/' + name.replaceAll('/', ' '), output = 'out/model.pack';
  files.set(input, bytes);
  try {
    const result = await importModel(input, output);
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
