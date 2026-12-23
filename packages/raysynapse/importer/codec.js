// Decoders for compressed files load when a model needs them.
let folder;
/** Where the package is served, when it is not beside this script. */
export const setBase = (base) => { folder = base; };
export async function fetchCodec(name, own) {
  const url = folder ? new URL('codecs/' + name, folder) : own(), response = await fetch(url).catch(() => null);
  if (!response?.ok) throw Error(`Cannot download the decoder ${url}`);
  return new Uint8Array(await response.arrayBuffer());
}
