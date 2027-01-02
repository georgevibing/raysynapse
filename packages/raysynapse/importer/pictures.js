// Pictures that a browser does not read by itself. A small file of its own, because most pages never need it.
import { readSky } from 'raysynapse-readers';
import { pictureType, readTga } from '../../../raysynapse/assets/pictures.mjs';
import { setBase } from './codec.js';

/** An OpenEXR sky as { width, height, data }, with three linear numbers a pixel. */
export async function readExr(bytes, base) {
  setBase(base);
  return readSky(bytes);
}
/** A TGA picture as { width, height, data }, or null for another kind. */
export const readOther = (bytes, name) => (pictureType(bytes, name) === 'image/x-tga' ? readTga(bytes) : null);
