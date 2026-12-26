// The place: a clearing with a path, trees, stones and lanterns. Replace it with yours.
import type { Light, Model, Renderer, SceneObject } from 'raysynapse';
import { Build, bumps, hex, mix, random, scatter, type Three } from './build';
import { dress, ground, stone, wood } from './textures';

/** The ground at a point, in metres: flat in the middle and rising to hills. */
export const height = (x: number, z: number): number => {
  const far = Math.hypot(x, z);
  return bumps(x * 0.11, 0, z * 0.11) * Math.min(1, far / 25) * 1.6 + Math.max(0, far - 26) ** 1.5 * 0.05;
};
const path = (x: number, z: number): number => Math.abs(x - Math.sin(z * 0.16) * 3.2); // Metres from its middle.

export interface Scene { /** Everything the hero cannot walk through. */ readonly solid: SceneObject[]; readonly lamps: Light[] }

export async function buildScene(renderer: Renderer): Promise<Scene> {
  const solid: SceneObject[] = [], lamps: Light[] = [];
  const put = (model: Model, x: number, z: number, yaw = 0, size: number | Three = 1, sink = 0): SceneObject => {
    const one = renderer.spawn(model, { position: [x, height(x, z) - sink, z], scale: size });
    one.rotation.setAxisAngle([0, 1, 0], yaw);
    return one;
  };

  const grass = hex('#4f6b2a'), dry = hex('#8b8a45'), earth = hex('#7a6850');
  const land = new Build(3).sheet(120, 120, (u, v) => { const x = (u - 0.5) * 120, z = (0.5 - v) * 120; return [x, height(x, z), z]; },
    (x, y, z) => mix(earth, mix(grass, dry, 0.5 + bumps(x * 0.3, y, z * 0.3) * 0.7), (path(x, z) - 0.7 + bumps(x * 1.4, 0, z * 1.4) * 0.35) / 0.8));
  solid.push(renderer.spawn(await dress(land.model(renderer, 'land'), ground())));

  // Blades of grass, merged into squares of the meadow.
  const next = random(5);
  for (let square = 0; square < 25; ++square) {
    const blades = new Build(), left = (square % 5) * 9 - 22.5, front = Math.floor(square / 5) * 9 - 22.5;
    for (let i = 0; i < 2600; ++i) {
      const x = left + next() * 9, z = front + next() * 9, thick = bumps(x * 0.5, 3, z * 0.5) + Math.min(1, path(x, z) - 1.4);
      if (thick < next() * 0.8) continue;
      const a = next() * Math.PI * 2, tall = 0.1 + next() * 0.16 + Math.max(0, thick) * 0.05, wide = 0.008 + next() * 0.008, y = height(x, z), [c, s] = [Math.cos(a) * wide, Math.sin(a) * wide], lean = [(next() - 0.5) * tall, (next() - 0.5) * tall] as const, low = mix(grass, [0, 0, 0], 0.45), high = mix(grass, dry, next() * 0.9);
      blades.card([[x - c, y, z - s], [x + c, y, z + s], [x + lean[0] + c * 0.3, y + tall, z + lean[1] + s * 0.3], [x + lean[0], y + tall, z + lean[1]]], [0, 1, 0], [low, low, high, high]);
    }
    renderer.spawn(blades.model(renderer, `grass ${square}`, { roughness: 0.7, doubleSided: true }), { pickable: false });
  }

  // Two kinds of trees. Each is a trunk that stops the hero and a crown that does not.
  const bark = wood(256, 14);
  for (const kind of [0, 1]) {
    const bend: Three[] = [[0, -0.3, 0], [0.05, 0.9, 0.04], [kind ? 0.3 : -0.12, 2.3, 0.1], [kind ? 0.42 : -0.1, 3.9, -0.1], [kind ? 0.3 : 0.1, 5.2, 0]], crown = new Build(), trunk = new Build(1).tube(bend, [0.24, 0.16, 0.13, 0.09, 0.03], hex('#7a6552'), 10);
    for (const [i, [x, y, z, r]] of ([[0.2, 4.9, 0.1, 1.35], [1.25, 4.1, 0.5, 1], [-1.05, 4.2, -0.5, 1.05], [0.2, 3.9, -1.2, 0.95], [-0.3, 4, 1.15, 0.9], [0.1, 6, 0, 0.85]] as const).entries()) {
      trunk.tube([bend[2]!, [x * 0.55, y - 0.5, z * 0.55], [x, y, z]], [0.07, 0.045, 0.015], hex('#7a6552'), 6);
      crown.at({ at: [x, y, z] }, () => crown.leaves([r, r * 0.8, r], 950, 0.21, (_, high) => mix(hex('#2f4a1c'), kind ? hex('#a9a83c') : hex('#7f9c3a'), (high - 3) / 3.4), i + kind * 10));
    }
    const wooden = await dress(trunk.model(renderer, `trunk ${kind}`), bark), leafy = crown.model(renderer, `crown ${kind}`, { roughness: 0.65, doubleSided: true });
    for (const { x, z, yaw, size } of scatter({ count: 34, radius: 48, gap: 3.6, seed: 3 + kind, keep: (x, z) => Math.hypot(x, z) > 9 && path(x, z) > 2.6 })) {
      solid.push(put(wooden, x, z, yaw, size));
      put(leafy, x, z, yaw, size).pickable = false;
    }
  }

  // Stones, sunk into the ground, with moss on top.
  const rock = stone();
  for (const kind of [0, 1, 2]) {
    const one = await dress(new Build(1.5).blob([0.7, 0.45 + kind * 0.12, 0.55], (_, y) => mix(hex('#8d8a84'), hex('#66703c'), (y - 0.18) * 3), { rough: 0.32, seed: kind * 7 + 2, detail: 18 }).model(renderer, `stone ${kind}`), rock);
    for (const { x, z, yaw, size } of scatter({ count: 16, radius: 30, gap: 2.2, seed: 20 + kind, keep: (x, z) => Math.hypot(x, z) > 4 && path(x, z) > 1.7 })) solid.push(put(one, x, z, yaw, size * (0.5 + kind * 0.35), 0.05 * size));
  }

  // Lanterns along the path. The glass glows by itself, and a lamp lights the ground around it.
  const boards = wood(), post = new Build().box([0.14, 2.3, 0.14], hex('#6b5038'));
  post.at({ at: [0.22, 2.12, 0] }, () => post.box([0.62, 0.08, 0.09], hex('#6b5038')));
  post.at({ at: [0.42, 1.6, 0] }, () => post.lathe([[0.1, 0], [0.12, 0.03], [0.12, 0.05]], hex('#2a2622')).lathe([[0.13, 0.36], [0.13, 0.38], [0.03, 0.47], [0.015, 0.55]], hex('#2a2622')));
  const holder = await dress(post.model(renderer, 'lantern'), boards), glass = new Build().lathe([[0.075, 0], [0.1, 0.09], [0.1, 0.22], [0.08, 0.31]], [1, 1, 1]).model(renderer, 'lantern glass', { base: [1, 0.75, 0.45, 1], emissive: [9, 4.4, 1.4], roughness: 0.4 });
  for (const [z, side] of [[5, 1], [-3, -1], [-11, 1], [-19, -1]] as const) {
    const x = Math.sin(z * 0.16) * 3.2 + side * 1.7, yaw = side > 0 ? Math.PI : 0, at: Three = [x - side * 0.42, height(x, z) + 1.8, z];
    solid.push(put(holder, x, z, yaw));
    renderer.spawn(glass, { position: [at[0], at[1] - 0.15, at[2]] });
    lamps.push(renderer.addLight({ position: at, intensity: [7, 3.8, 1.5], range: 9, radius: 0.09 }));
  }
  return { solid, lamps };
}
