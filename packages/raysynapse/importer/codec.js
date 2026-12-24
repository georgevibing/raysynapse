// Decoders for compressed files load when a model needs them.
let folder;
/** Where the package is served, when it is not beside this script. */
export const setBase = (base) => { folder = base; };
const place = (name, own) => (folder ? new URL('codecs/' + name, folder) : own());
export async function fetchCodec(name, own) {
  const url = place(name, own), response = await fetch(url).catch(() => null);
  if (!response?.ok) throw Error(`Cannot download the decoder ${url}`);
  return new Uint8Array(await response.arrayBuffer());
}
/** The same for a decoder that is a script. Each is one file that imports nothing. */
export async function importCodec(name, own) {
  const url = place(name, own).href;
  try {
    return await import(url); // bundle.mjs tells the bundler of a page to leave this one alone.
  } catch (cause) {
    throw Error(`Cannot download the decoder ${url}`, { cause });
  }
}
