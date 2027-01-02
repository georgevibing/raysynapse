// The actions of the game with their default controls, and a free-flight camera.
import type { Camera } from 'raysynapse';
import { cross, pair, type ActionList } from 'raysynapse/input';

/**
 * Maps each action to keys, mouse, gamepad and touch controls. main.ts reads an action by its name and its type: a
 * button with pressed() or down(), and the others with stick(), look() or axis(). The default type is a button.
 */
export const controls = {
  // 'Touch.stick' reads the element with data-input="Touch.stick" in index.html.
  walk: { type: 'stick', bindings: [cross('KeyW', 'KeyA', 'KeyS', 'KeyD'), 'Pad.leftStick', 'Touch.stick'] },
  look: { type: 'look', bindings: ['Mouse.drag', 'Pad.rightStick', 'Touch.look'] },
  face: { bindings: ['KeyE', 'Pad.north'] },
  copy: { bindings: ['Space', 'Pad.south'] },
  throw: { bindings: ['KeyT', 'Pad.rightBumper'] },
  fog: { bindings: ['KeyF', 'Pad.west'] },
  low: { bindings: ['Digit1'] },
  medium: { bindings: ['Digit2'] },
  high: { bindings: ['Digit3'] },
  fly: { bindings: ['Backquote', 'Pad.select'] },
  // Actions of the set 'flight', which main.ts enables during free flight. The set enabled last has priority, so E
  // changes the height there and does not trigger `face`.
  rise: { type: 'axis', bindings: [pair('KeyQ', 'KeyE'), pair('Pad.leftTrigger', 'Pad.rightTrigger')], set: 'flight' },
  hurry: { bindings: ['ShiftLeft', 'Pad.leftStickPress'], set: 'flight' },
} as const satisfies ActionList;

/** A free-flight camera for inspecting the scene. Angles are in radians. */
export class Fly {
  active = false;
  #yaw = 0;
  #pitch = 0;
  /** Start or end free flight. It starts from the current direction of the camera. */
  toggle(camera: Camera): void {
    this.active = !this.active;
    const [x, y, z] = camera.direction;
    this.#yaw = Math.atan2(x, -z);
    this.#pitch = Math.asin(Math.max(-1, Math.min(1, y)));
  }
  /** Rotate by the look input and move by `metres` along the view direction, sideways and along +Y. */
  move(camera: Camera, [turn, tilt]: readonly [number, number], [right, forward]: readonly [number, number], up: number, metres: number): void {
    this.#yaw += turn;
    this.#pitch = Math.max(-1.5, Math.min(1.5, this.#pitch + tilt));
    const [sin, cos, level] = [Math.sin(this.#yaw), Math.cos(this.#yaw), Math.cos(this.#pitch)];
    const ahead = [level * sin, Math.sin(this.#pitch), -level * cos] as const, { x, y, z } = camera.position;
    camera.position = [x + (cos * right + ahead[0] * forward) * metres, y + (ahead[1] * forward + up) * metres, z + (sin * right + ahead[2] * forward) * metres];
    camera.direction = ahead;
  }
}
