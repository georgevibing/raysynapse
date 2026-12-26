// Textures made in code: no files, no licences, and they repeat without a seam. They are almost white, because the colour
// comes from what a Build painted and from the base colour of the material.
import type { Model } from 'raysynapse';
import { random } from './build';

export interface Texel { /** Metres. The normal map comes from it. */ readonly height: number; /** 0 to 1, multiplies the colour. */ readonly shade: number | readonly [number, number, number]; readonly roughness: number; readonly metal?: number }
export interface Maps { readonly colour: ImageData; readonly normal: ImageData; readonly surface: ImageData }

const smooth = (t: number): number => t * t * (3 - 2 * t);
export const step = (from: number, to: number, value: number): number => smooth(Math.min(1, Math.max(0, (value - from) / (to - from))));
/** Noise from 0 to 1 that repeats, with `cells` bumps along a side and finer ones in each octave. */
export function noise(size: number, cells: number, seed: number, octaves = 4): Float32Array {
  const out = new Float32Array(size * size);
  let share = 0.5, total = 0;
  for (let octave = 0; octave < octaves && cells <= size; ++octave, cells *= 2, share /= 2) {
    const next = random(seed + octave * 101), grid = Float32Array.from({ length: cells * cells }, next);
    total += share;
    for (let y = 0; y < size; ++y) {
      const v = (y / size) * cells, row = Math.floor(v), down = smooth(v - row), here = row * cells, below = ((row + 1) % cells) * cells;
      for (let x = 0; x < size; ++x) {
        const u = (x / size) * cells, column = Math.floor(u), right = smooth(u - column), beside = (column + 1) % cells;
        const top = grid[here + column]! * (1 - right) + grid[here + beside]! * right, bottom = grid[below + column]! * (1 - right) + grid[below + beside]! * right;
        out[y * size + x]! += share * (top * (1 - down) + bottom * down);
      }
    }
  }
  return out.map((value) => Math.min(1, Math.max(0, (value / total - 0.5) * 1.6 + 0.5)));
}

/** Work out the three pictures of a material. `metres` is the side of the texture in the world: the `tile` of the Build. */
export function bake(size: number, metres: number, texel: (i: number, x: number, y: number) => Texel): Maps {
  const [colour, normal, surface] = [new ImageData(size, size), new ImageData(size, size), new ImageData(size, size)], heights = new Float32Array(size * size), steep = size / metres / 2;
  for (let y = 0; y < size; ++y) for (let x = 0; x < size; ++x) {
    const i = y * size + x, { height, shade, roughness, metal = 0 } = texel(i, x / size, y / size), rgb = typeof shade === 'number' ? [shade, shade, shade] : shade;
    heights[i] = height;
    colour.data.set([...rgb.map((value) => 255 * Math.min(1, Math.max(0, value)) ** (1 / 2.2)), 255], i * 4);
    surface.data.set([255, 255 * roughness, 255 * metal, 255], i * 4);
  }
  for (let y = 0; y < size; ++y) for (let x = 0; x < size; ++x) {
    const at = (dx: number, dy: number) => heights[((y + dy + size) % size) * size + ((x + dx + size) % size)]!, right = (at(-1, 0) - at(1, 0)) * steep, up = (at(0, 1) - at(0, -1)) * steep, long = Math.hypot(right, up, 1);
    normal.data.set([127.5 + (127.5 * right) / long, 127.5 + (127.5 * up) / long, 127.5 + 127.5 / long, 255], (y * size + x) * 4);
  }
  return { colour, normal, surface };
}
/** Put the pictures on a model. Set its roughness to 1 first, because the picture multiplies it. */
export async function dress(model: Model, maps: Maps, material = model.materials[0]!): Promise<Model> {
  model.material(material).roughness = 1;
  await Promise.all([model.setTexture(material, maps.colour), model.setTexture(material, maps.normal, 'normal'), model.setTexture(material, maps.surface, 'surface')]);
  return model;
}

/** Soil, moss and short grass, 3 m a side. */
export const ground = (size = 512): Maps => {
  const big = noise(size, 4, 1), fine = noise(size, 48, 2, 3), grain = noise(size, 128, 3, 2);
  return bake(size, 3, (i) => ({ height: big[i]! * 0.05 + fine[i]! * 0.025 + grain[i]! * 0.008, shade: 0.42 + 0.3 * fine[i]! + 0.28 * big[i]! * grain[i]! * 2, roughness: 0.82 + 0.16 * fine[i]! }));
};
/** Weathered stone or plaster, 2 m a side. */
export const stone = (size = 512): Maps => {
  const big = noise(size, 3, 11, 5), fine = noise(size, 40, 12, 3), cracks = noise(size, 6, 13, 4);
  return bake(size, 2, (i) => { const crack = 1 - step(0, 0.035, Math.abs(cracks[i]! - 0.5)); return { height: big[i]! * 0.03 + fine[i]! * 0.006 - crack * 0.008, shade: (0.62 + 0.38 * big[i]!) * (0.85 + 0.15 * fine[i]!) * (1 - 0.45 * crack), roughness: 0.68 + 0.25 * fine[i]! }; });
};
/** Boards along v, 2 m a side. */
export const wood = (size = 512, boards = 10): Maps => {
  const tone = noise(size, 64, 21, 1), long = noise(size, 4, 22, 3), next = random(23), shades = Array.from({ length: boards }, () => 0.75 + next() * 0.25), shift = Array.from({ length: boards }, () => Math.floor(next() * size));
  return bake(size, 2, (_, u, v) => {
    const at = u * boards, board = Math.floor(at), edge = Math.min(at - board, board + 1 - at), gap = 1 - step(0.01, 0.05, edge), y = (Math.floor(v * size * 0.12) + shift[board]!) % size;
    const grain = tone[y * size + Math.floor(u * size)]! * 0.6 + long[((Math.floor(v * size) + shift[board]!) % size) * size + Math.floor(u * size)]! * 0.4;
    return { height: (1 - gap) * 0.006 + grain * 0.0015, shade: shades[board]! * (0.62 + 0.38 * grain) * (1 - 0.75 * gap), roughness: 0.6 + 0.25 * grain };
  });
};
