// Shapes into models. Everything added to one Build becomes one mesh with one material, so a whole house costs one draw.
import type { Input, Material, Model, Renderer } from 'raysynapse';

export type Three = readonly [number, number, number];
/** One colour, or a function that returns the colour of a point, for example for moss on top or dirt at the bottom. */
export type Paint = Three | ((x: number, y: number, z: number) => Three);
export interface Place { readonly at?: Three; readonly yaw?: number; readonly pitch?: number; readonly roll?: number; readonly scale?: number | Three }

/** Converts a colour such as '#8a6b45' from sRGB to linear, the colour space of the renderer. */
export const hex = (text: string, times = 1): Three => [1, 3, 5].map((at) => (Number.parseInt(text.slice(at, at + 2), 16) / 255) ** 2.2 * times) as unknown as Three;
export const mix = (a: Three, b: Three, share: number): Three => [0, 1, 2].map((i) => a[i]! + (b[i]! - a[i]!) * Math.min(1, Math.max(0, share))) as unknown as Three;
/** Pseudo-random numbers from 0 to 1, the same on every run. */
export const random = (seed: number) => (): number => {
  seed = (seed + 0x6d2b79f5) | 0;
  let t = Math.imul(seed ^ (seed >>> 15), 1 | seed);
  t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
  return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
};
/** Smooth noise in space, about -1 to 1. One bump is about a metre: multiply the point for smaller ones. */
export const bumps = (x: number, y: number, z: number): number =>
  (Math.sin(x * 2.1 + 1.7 * Math.sin(z * 1.3 + y)) + Math.sin(y * 2.3 + 1.9 * Math.sin(x * 1.7 - z)) + Math.sin(z * 1.9 + 1.5 * Math.sin(y * 1.1 + x * 0.7))) / 3;

/** Places on the ground that keep `gap` metres apart, in loose groups. `keep` says where one may stand. */
export function scatter({ count, radius, gap, seed = 1, keep = () => true }: { count: number; radius: number; gap: number; seed?: number; keep?: (x: number, z: number) => boolean }): { x: number; z: number; yaw: number; size: number }[] {
  const next = random(seed), out: { x: number; z: number; yaw: number; size: number }[] = [];
  for (let tries = 0; out.length < count && tries < count * 40; ++tries) {
    const a = next() * Math.PI * 2, r = Math.sqrt(next()) * radius, x = Math.cos(a) * r, z = Math.sin(a) * r, size = 0.7 + next() ** 2 * 0.8;
    if (bumps(x * 0.12 + seed, 0, z * 0.12) < next() - 0.5 || !keep(x, z) || out.some((one) => Math.hypot(one.x - x, one.z - z) < gap * (one.size + size) * 0.5)) continue;
    out.push({ x, z, yaw: next() * Math.PI * 2, size });
  }
  return out;
}

const cross = (a: Three, b: Three): Three => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const less = (a: Three, b: Three): Three => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const unit = (a: Three): Three => { const l = Math.hypot(...a) || 1; return [a[0] / l, a[1] / l, a[2] / l]; };

export class Build {
  readonly #positions: number[] = [];
  readonly #normals: number[] = [];
  readonly #uvs: number[] = [];
  readonly #colours: number[] = [];
  readonly #indices: number[] = [];
  /** Three axes and a place. */
  #frame: readonly [Three, Three, Three, Three] = [[1, 0, 0], [0, 1, 0], [0, 0, 1], [0, 0, 0]];

  /** `tile` is the metres after which a texture repeats. */
  readonly tile: number;
  constructor(tile = 2) { this.tile = tile; }

  /** Add shapes at a place, and places inside of places: `build.at({ at: [0, 0, 4], yaw: 1 }, () => build.box([1, 1, 1], red))`. */
  at({ at = [0, 0, 0], yaw = 0, pitch = 0, roll = 0, scale = 1 }: Place, add: () => void): this {
    const old = this.#frame, [cy, sy, cp, sp, cr, sr] = [Math.cos(yaw), Math.sin(yaw), Math.cos(pitch), Math.sin(pitch), Math.cos(roll), Math.sin(roll)], s = typeof scale === 'number' ? [scale, scale, scale] as const : scale;
    const axes: Three[] = [[cy * cr + sy * sp * sr, cp * sr, -sy * cr + cy * sp * sr], [-cy * sr + sy * sp * cr, cp * cr, sy * sr + cy * sp * cr], [sy * cp, -sp, cy * cp]];
    const turned = axes.map((axis, i) => this.#turn([axis[0] * s[i]!, axis[1] * s[i]!, axis[2] * s[i]!]));
    this.#frame = [turned[0]!, turned[1]!, turned[2]!, this.#move(at)];
    add();
    this.#frame = old;
    return this;
  }

  /** A box that stands on the ground at the place, with bevelled edges that catch highlights. */
  box(size: Three, paint: Paint, bevel = Math.min(0.03, Math.min(...size) * 0.2)): this {
    const half: Three = [size[0] / 2, size[1] / 2, size[2] / 2], corner = new Map<string, number>(), key = (face: number, sign: readonly number[]) => `${face}${sign}`;
    const signs = [-1, 1].flatMap((x) => [-1, 1].flatMap((y) => [-1, 1].map((z) => [x, y, z] as const)));
    for (const sign of signs) for (let face = 0; face < 3; ++face) {
      const point = sign.map((s, i) => s * (half[i]! - (i === face ? 0 : bevel))) as unknown as Three, normal = [0, 1, 2].map((i) => (i === face ? sign[i]! : 0)) as unknown as Three;
      const [u, v] = face === 0 ? [point[2], point[1]] : face === 1 ? [point[0], point[2]] : [point[0], point[1]];
      corner.set(key(face, sign), this.#vertex([point[0], point[1] + half[1], point[2]], normal, u / this.tile, -v / this.tile, paint));
    }
    const at = (face: number, x: number, y: number, z: number) => corner.get(key(face, [x, y, z]))!;
    for (let face = 0; face < 3; ++face) for (const s of [-1, 1]) {
      const [b, c] = [(face + 1) % 3, (face + 2) % 3], of = (p: number, q: number) => { const sign = [0, 0, 0]; sign[face] = s; sign[b] = p; sign[c] = q; return at(face, sign[0]!, sign[1]!, sign[2]!); };
      this.#quad(of(-1, -1), of(1, -1), of(1, 1), of(-1, 1), s < 0);
      // The edge between this face and the next one, along the third axis.
      for (const t of [-1, 1]) {
        const edge = (f: number, along: number) => { const sign = [0, 0, 0]; sign[face] = s; sign[b] = t; sign[c] = along; return at(f, sign[0]!, sign[1]!, sign[2]!); };
        this.#quad(edge(face, -1), edge(b, -1), edge(b, 1), edge(face, 1), s * t < 0);
      }
    }
    for (const [x, y, z] of signs) this.#triangle(at(0, x, y, z), at(1, x, y, z), at(2, x, y, z), x * y * z < 0);
    return this;
  }

  /** A surface from a function of u and v, both 0 to 1: ground, water, cloth, sails, leaves. It faces the side from which u goes right and v goes up. */
  sheet(columns: number, rows: number, point: (u: number, v: number) => Three, paint: Paint): this {
    const first = this.#positions.length / 3, e = 1e-3;
    for (let j = 0; j <= rows; ++j) for (let i = 0; i <= columns; ++i) {
      const u = i / columns, v = j / rows, at = point(u, v);
      // Sample u and v only within 0 to 1. At a pole the derivative is zero, so the direction comes from a point beside
      // it.
      const facing = (u: number, v: number) => cross(less(point(Math.min(1, u + e), v), point(Math.max(0, u - e), v)), less(point(u, Math.min(1, v + e)), point(u, Math.max(0, v - e))));
      let normal = facing(u, v);
      for (let k = 1; !(Math.hypot(...normal) > 1e-12) && k < 6; ++k) normal = facing(u + (0.5 - u) * 0.02 * (k - 1), v + (0.5 - v) * 0.02 * k);
      this.#vertex(at, Math.hypot(...normal) > 1e-12 ? unit(normal) : [0, 1, 0], u * columns, v * rows, paint, at);
    }
    for (let j = 0; j < rows; ++j) for (let i = 0; i < columns; ++i) { const a = first + j * (columns + 1) + i; this.#quad(a, a + 1, a + columns + 2, a + columns + 1); }
    return this;
  }

  /** Turn a line around the vertical axis: pots, columns, lamps, domes, trunks. Pairs of radius and height, from the bottom up. */
  lathe(line: readonly (readonly [radius: number, height: number])[], paint: Paint, sides = 24): this {
    const slope = line.slice(1).map(([r, h], i) => { const [r0, h0] = line[i]!; return unit([h - h0, r0 - r, 0]); }), round = Math.max(0.01, ...line.map(([r]) => r)) * Math.PI * 2;
    let along = 0;
    slope.forEach((own, i) => {
      // Smooth normals across small angles and a hard edge at large ones.
      const soft = (other: Three | undefined): Three => (other && own[0] * other[0] + own[1] * other[1] > 0.6 ? unit([own[0] + other[0], own[1] + other[1], 0]) : own);
      const ends = [soft(slope[i - 1]), soft(slope[i + 1])] as const, first = this.#positions.length / 3, [low, high] = [line[i]!, line[i + 1]!], length = Math.hypot(high[0] - low[0], high[1] - low[1]);
      for (const [end, [r, h]] of [low, high].entries()) for (let j = 0; j <= sides; ++j) {
        const a = (j / sides) * Math.PI * 2, [c, s] = [Math.cos(a), Math.sin(a)], n = ends[end]!;
        this.#vertex([c * r, h, -s * r], [c * n[0], n[1], -s * n[0]], (j / sides) * Math.max(1, Math.round(round / this.tile)), -(along + end * length) / this.tile, paint);
      }
      along += length;
      for (let j = 0; j < sides; ++j) { const a = first + j; this.#quad(a, a + 1, a + sides + 2, a + sides + 1); }
    });
    return this;
  }

  /** A round bar along points: branches, cables, rails, pipes. One radius, or one for each point. */
  tube(points: readonly Three[], radius: number | readonly number[], paint: Paint, sides = 8): this {
    const at = (i: number) => (typeof radius === 'number' ? radius : radius[i]!), first = this.#positions.length / 3, ends: Three[][] = [[], []], ways: Three[] = [];
    let side: Three = [1, 0, 0], along = 0;
    points.forEach((point, i) => {
      const way = unit(less(points[Math.min(points.length - 1, i + 1)]!, points[Math.max(0, i - 1)]!));
      if (!i && Math.abs(way[0]) > 0.9) side = [0, 0, 1];
      const up = unit(cross(way, side));
      side = unit(cross(up, way));
      if (!i) ways[0] = [-way[0], -way[1], -way[2]];
      ways[1] = way;
      if (i) along += Math.hypot(...less(point, points[i - 1]!));
      for (let j = 0; j <= sides; ++j) {
        const a = (j / sides) * Math.PI * 2, n = [0, 1, 2].map((k) => side[k]! * Math.cos(a) + up[k]! * Math.sin(a)) as unknown as Three;
        const corner: Three = [point[0] + n[0] * at(i), point[1] + n[1] * at(i), point[2] + n[2] * at(i)];
        this.#vertex(corner, n, j / sides, -along / this.tile, paint);
        if (j < sides && !i) ends[0]!.push(corner);
        if (j < sides && i === points.length - 1) ends[1]!.push(corner);
      }
    });
    for (let i = 0; i + 1 < points.length; ++i) for (let j = 0; j < sides; ++j) { const a = first + i * (sides + 1) + j; this.#quad(a, a + 1, a + sides + 2, a + sides + 1); }
    ends.forEach((ring, end) => {
      const cap = ring.map((corner) => this.#vertex(corner, ways[end]!, 0, 0, paint));
      for (let j = 1; j + 1 < sides; ++j) this.#triangle(cap[0]!, cap[j]!, cap[j + 1]!, end === 0);
    });
    return this;
  }

  /** An uneven ball around the place: stones, bushes, clouds, heaps. `rough` 0 is a ball, 0.3 a stone. */
  blob(radius: number | Three, paint: Paint, { rough = 0.2, seed = 0, detail = 14 } = {}): this {
    const size = typeof radius === 'number' ? [radius, radius, radius] as const : radius;
    return this.sheet(detail * 2, detail, (u, v) => {
      const a = u * Math.PI * 2, b = (v - 0.5) * Math.PI, [x, y, z] = [Math.cos(b) * Math.cos(a), Math.sin(b), -Math.cos(b) * Math.sin(a)], r = 1 + rough * (bumps(x * 1.3 + seed, y * 1.3, z * 1.3 - seed) + 0.4 * bumps(x * 3.1, y * 3.1 + seed, z * 3.1));
      return [x * r * size[0], y * r * size[1], z * r * size[2]];
    }, paint);
  }

  /** Leaves on an uneven ball around the place, for bushes and crowns. They use the normals of the ball, so that the crown is shaded as one volume. */
  leaves(radius: number | Three, count: number, size: number, paint: Paint, seed = 1): this {
    const next = random(seed), r = typeof radius === 'number' ? [radius, radius, radius] as const : radius;
    for (let i = 0; i < count; ++i) {
      const y = 1 - 2 * next(), a = next() * Math.PI * 2, flat = Math.sqrt(1 - y * y), out: Three = [flat * Math.cos(a), y, flat * Math.sin(a)], deep = 1 - 0.35 * next() ** 2 + 0.12 * bumps(out[0] * 3 + seed, out[1] * 3, out[2] * 3);
      const at: Three = [out[0] * r[0] * deep, out[1] * r[1] * deep, out[2] * r[2] * deep], turn: Three = unit([next() - 0.5, next() - 0.5, next() - 0.5]), side = unit(cross(out, turn)), up = unit([out[0] * 0.6 + turn[0], out[1] * 0.6 + turn[1] - 0.3, out[2] * 0.6 + turn[2]]), long = size * (0.7 + next() * 0.6), wide = long * 0.27;
      const corner = (s: number, t: number): Three => [at[0] + side[0] * wide * s + up[0] * long * t, at[1] + side[1] * wide * s + up[1] * long * t, at[2] + side[2] * wide * s + up[2] * long * t];
      this.card([corner(0, 0), corner(1, 0.4), corner(0, 1), corner(-1, 0.4)], out, paint);
    }
    return this;
  }

  /** Four corners with a custom normal, for leaves and grass. Both sides are drawn with that normal. A `doubleSided` material would flip it on the back, and half of the leaves would be black. */
  card(corners: readonly [Three, Three, Three, Three], normal: Three, paint: Paint | readonly [Three, Three, Three, Three]): this {
    const each = Array.isArray(paint) && Array.isArray(paint[0]) ? (paint as unknown as Three[]) : null;
    const [a, b, c, d] = corners.map((corner, i) => this.#vertex(corner, normal, i === 1 || i === 2 ? 1 : 0, i > 1 ? 1 : 0, each ? each[i]! : (paint as Paint)));
    this.#quad(a!, b!, c!, d!), this.#quad(a!, d!, c!, b!);
    return this;
  }

  /** Make the model. Its one material is called 'surface', and its colour multiplies what was painted. */
  model(renderer: Renderer, name: string, material: Input<Material> = { roughness: 0.85 }): Model {
    return renderer.createMesh({ name, material, positions: this.#positions, normals: this.#normals, uvs: this.#uvs, colours: this.#colours, indices: this.#indices });
  }

  #turn([x, y, z]: Three): Three { const [a, b, c] = this.#frame; return [a[0] * x + b[0] * y + c[0] * z, a[1] * x + b[1] * y + c[1] * z, a[2] * x + b[2] * y + c[2] * z]; }
  #move(point: Three): Three { const [x, y, z] = this.#turn(point), o = this.#frame[3]; return [x + o[0], y + o[1], z + o[2]]; }
  #vertex(point: Three, normal: Three, u: number, v: number, paint: Paint, flat?: Three): number {
    const [a, b, c] = this.#frame, at = this.#move(point), long = (axis: Three) => axis[0] ** 2 + axis[1] ** 2 + axis[2] ** 2 || 1;
    // Normals transform with the inverse of the scale.
    const n = unit([0, 1, 2].map((i) => (a[i]! * normal[0]) / long(a) + (b[i]! * normal[1]) / long(b) + (c[i]! * normal[2]) / long(c)) as unknown as Three), colour = typeof paint === 'function' ? paint(...at) : paint;
    this.#positions.push(...at);
    this.#normals.push(...n);
    // A horizontal sheet maps its texture from above, so that neighbours continue without a seam.
    if (flat && Math.abs(n[1]) > 0.5) this.#uvs.push(at[0] / this.tile, at[2] / this.tile);
    else if (flat) this.#uvs.push((Math.abs(n[0]) > Math.abs(n[2]) ? at[2] : at[0]) / this.tile, -at[1] / this.tile);
    else this.#uvs.push(u, v);
    this.#colours.push(...colour.map((value) => Math.min(1, Math.max(0, value))), 1); // Vertex colours are limited to 0 to 1. Use emissive in the material for light sources.
    return this.#positions.length / 3 - 1;
  }
  #triangle(a: number, b: number, c: number, turn = false): void { this.#indices.push(a, turn ? c : b, turn ? b : c); }
  #quad(a: number, b: number, c: number, d: number, turn = false): void { this.#triangle(a, b, c, turn); this.#triangle(a, c, d, turn); }
}
