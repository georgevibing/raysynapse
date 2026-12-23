import { fail } from './errors.js';
import { download } from './native.js';

/** A picture: its address, a file, or anything a canvas can draw. */
export type ImageSource = string | URL | Blob | ImageData | ImageBitmap | HTMLImageElement | HTMLCanvasElement | OffscreenCanvas | HTMLVideoElement;
/** @internal */
export interface Pixels { readonly width: number; readonly height: number; readonly data: Uint8ClampedArray }

/** Read a picture as RGBA bytes. Colour pictures follow their colour profile and the others keep their numbers. @internal */
export async function readImage(source: ImageSource, colour: boolean): Promise<Pixels> {
  if (typeof ImageData !== 'undefined' && source instanceof ImageData) return source;
  let picture = source as Blob | ImageBitmap | HTMLImageElement | HTMLCanvasElement | OffscreenCanvas | HTMLVideoElement;
  const name = typeof source === 'string' || source instanceof URL ? String(source) : 'the picture';
  if (typeof source === 'string' || source instanceof URL) picture = await (await download(String(source))).blob();
  let bitmap: ImageBitmap;
  try {
    if (picture instanceof HTMLImageElement) await picture.decode();
    bitmap = await createImageBitmap(picture as ImageBitmapSource, { premultiplyAlpha: 'none', colorSpaceConversion: colour ? 'default' : 'none' });
  } catch (cause) {
    if (picture instanceof Blob) {
      const { readOther } = await import('./pictures.js'), label = 'name' in picture ? String(picture.name) : name.split(/[?#]/)[0]!;
      const read = readOther(new Uint8Array(await picture.arrayBuffer()), label);
      if (read) return { width: read.width, height: read.height, data: new Uint8ClampedArray(read.data.buffer as ArrayBuffer) };
    }
    return fail('asset', `The browser cannot read ${name}. Use PNG, JPEG, WebP, AVIF or TGA`, cause);
  }
  try {
    const canvas = new OffscreenCanvas(bitmap.width, bitmap.height), context = canvas.getContext('2d', { willReadFrequently: true })!;
    context.globalCompositeOperation = 'copy';
    context.drawImage(bitmap, 0, 0);
    return context.getImageData(0, 0, bitmap.width, bitmap.height);
  } catch (cause) {
    return fail('asset', `The browser does not let this page read ${name}. A picture from another site needs CORS headers`, cause);
  } finally {
    bitmap.close();
  }
}
