// @gltf-transform/functions with a compressTexture that decodes with the browser.
import { PNG } from './png.js';

// Name what the engine calls. Everything else stays out of the bundle, and bundle.mjs checks the list.
export { cloneDocument, dequantize, normals, prune, tangents, unweld, weld } from '@gltf-transform/functions';
export async function compressTexture(texture, { targetFormat }) {
  if (targetFormat !== 'png') throw Error('Only PNG is written here');
  let picture;
  try {
    // glTF pictures ignore colour profiles.
    picture = await createImageBitmap(new Blob([texture.getImage()], { type: texture.getMimeType() }), { colorSpaceConversion: 'none', premultiplyAlpha: 'none' });
  } catch {
    throw Error(`The browser cannot read the image ${texture.getName() || texture.getURI()} (${texture.getMimeType()})`);
  }
  const { width, height } = picture, context = new OffscreenCanvas(width, height).getContext('2d', { willReadFrequently: true });
  context.globalCompositeOperation = 'copy';
  context.drawImage(picture, 0, 0);
  picture.close();
  const out = new PNG({ width, height });
  out.data.set(context.getImageData(0, 0, width, height).data);
  texture.setImage(PNG.sync.write(out)).setMimeType('image/png');
}
