// A painted sky: the colours of a look, the glow around the sun, and clouds that it lights. It also lights the scene.
import type { SkyPixels } from 'raysynapse';
import { mix, type Three } from './build';
import type { Look } from './look';
import { noise, step } from './textures';

const N = 256;
/** Read noise between its points. It repeats. */
const read = (map: Float32Array, u: number, v: number): number => {
  const x = (u - Math.floor(u)) * N, y = (v - Math.floor(v)) * N, i = Math.floor(x), j = Math.floor(y), a = x - i, b = y - j, at = (p: number, q: number) => map[(q % N) * N + (p % N)]!;
  return (at(i, j) * (1 - a) + at(i + 1, j) * a) * (1 - b) + (at(i, j + 1) * (1 - a) + at(i + 1, j + 1) * a) * b;
};
let heaps: Float32Array | null = null, wisps: Float32Array | null = null;

export function paintSky({ sky, sun, light, clouds = 0 }: Look, width = 1024): SkyPixels {
  heaps ??= noise(N, 4, 31, 6);
  wisps ??= noise(N, 8, 32, 5);
  const height = width / 2, data = new Float32Array(width * height * 3), long = Math.hypot(...sun), to = sun.map((value) => value / long) as unknown as Three;
  const strong = Math.max(...light), glow = light.map((value) => value * 0.22) as unknown as Three, low = 1 - Math.min(1, to[1] * 2.2);
  for (let y = 0; y < height; ++y) {
    const polar = ((y + 0.5) / height) * Math.PI, up = Math.cos(polar), out = Math.sin(polar), over = Math.max(0, up);
    for (let x = 0; x < width; ++x) {
      const a = ((x + 0.5) / width) * Math.PI * 2 - Math.PI, dx = Math.sin(a) * out, dz = -Math.cos(a) * out, near = Math.max(0, dx * to[0] + up * to[1] + dz * to[2]);
      let colour = mix(sky.horizon, sky.top, 1 - Math.exp(-over * 3.2));
      // A low sun colours the horizon on its side.
      const halo = near ** 6 * 0.25 * (0.4 + low) + near ** 40 * 0.5 + near ** 900 * 6;
      colour = [colour[0] + glow[0] * halo, colour[1] + glow[1] * halo, colour[2] + glow[2] * halo];
      if (clouds > 0 && up > 0.01) {
        const far = 0.16 / (up + 0.12), u = dx * far, v = dz * far, bend = read(wisps, u * 0.7, v * 0.7) * 0.08, shape = read(heaps, u + bend, v - bend), edge = 0.86 - clouds * 0.62;
        const cover = step(edge, edge + 0.2, shape + (read(wisps, u * 3, v * 3) - 0.5) * 0.16) * step(0.01, 0.14, up);
        // Thin parts let the sun through, and the side away from it is grey.
        const behind = step(edge, edge + 0.3, read(heaps, u + bend + to[0] * 0.012, v - bend + to[2] * 0.012)), lit = (1 - behind * 0.6) * (0.55 + 0.45 * near ** 3), base = mix(sky.horizon, sky.top, 0.35);
        const cloud: Three = [0, 1, 2].map((k) => base[k]! * (0.75 - behind * 0.2) + light[k]! * 0.17 * lit * (1 - clouds * 0.4)) as unknown as Three;
        colour = mix(colour, cloud, cover * 0.95);
      }
      // Stars, where it is dark enough for them.
      if (strong < 0.45 && up > 0.05) { const star = Math.sin(x * 127.1 + y * 311.7) * 43758.5453; if (star - Math.floor(star) > 0.9993) colour = mix(colour, [0.6, 0.65, 0.8], up); }
      data.set(mix(sky.ground, colour, step(-0.06, 0.004, up)), (y * width + x) * 3);
    }
  }
  return { width, height, data };
}
