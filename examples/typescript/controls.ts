// What the player can do, and a camera that flies.
import type { Camera } from 'raysynapse';
import { cross, pair, type ActionList } from 'raysynapse/input';

/** Add an action here and main.ts can ask for it. A gamepad and fingers need no code of their own. */
export const controls = {
  walk: { type: 'stick', bindings: [cross('KeyW', 'KeyA', 'KeyS', 'KeyD'), 'Pad.leftStick'] },
  look: { type: 'look', bindings: ['Mouse.drag', 'Pad.rightStick', 'Touch.look'] },
  face: { bindings: ['KeyE', 'Pad.north'] },
  copy: { bindings: ['Space', 'Pad.south'] },
  throw: { bindings: ['KeyT', 'Pad.rightBumper'] },
  fog: { bindings: ['KeyF', 'Pad.west'] },
  low: { bindings: ['Digit1'] },
  medium: { bindings: ['Digit2'] },
  high: { bindings: ['Digit3'] },
  fly: { bindings: ['Backquote', 'Pad.select'] },
  // These are on while the camera flies, and take E and Q for themselves.
  rise: { type: 'axis', bindings: [pair('KeyQ', 'KeyE'), pair('Pad.leftTrigger', 'Pad.rightTrigger')], set: 'flight' },
  hurry: { bindings: ['ShiftLeft', 'Pad.leftStickPress'], set: 'flight' },
} as const satisfies ActionList;

/** Free flight. */
export class Fly {
  active = false;
  #yaw = 0;
  #pitch = 0;
  toggle(camera: Camera): void {
    this.active = !this.active;
    const [x, y, z] = camera.direction;
    this.#yaw = Math.atan2(x, -z);
    this.#pitch = Math.asin(Math.max(-1, Math.min(1, y)));
  }
  move(camera: Camera, [turn, tilt]: readonly [number, number], [right, forward]: readonly [number, number], up: number, metres: number): void {
    this.#yaw += turn;
    this.#pitch = Math.max(-1.5, Math.min(1.5, this.#pitch + tilt));
    const [sin, cos, level] = [Math.sin(this.#yaw), Math.cos(this.#yaw), Math.cos(this.#pitch)];
    const ahead = [level * sin, Math.sin(this.#pitch), -level * cos] as const, { x, y, z } = camera.position;
    camera.position = [x + (cos * right + ahead[0] * forward) * metres, y + (ahead[1] * forward + up) * metres, z + (sin * right + ahead[2] * forward) * metres];
    camera.direction = ahead;
  }
}
