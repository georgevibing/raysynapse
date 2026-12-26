// What the player can do. Keyboard, mouse, gamepads and fingers all arrive as these actions.
import type { Camera } from 'raysynapse';
import { cross, pair, type ActionList } from 'raysynapse/input';

export const controls = {
  walk: { type: 'stick', bindings: [cross('KeyW', 'KeyA', 'KeyS', 'KeyD'), 'Pad.leftStick', 'Touch.stick'] },
  look: { type: 'look', bindings: ['Mouse.drag', 'Pad.rightStick', 'Touch.look'] },
  run: { bindings: ['ShiftLeft', 'Pad.leftTrigger'] },
  jump: { bindings: ['Space', 'Pad.south', 'Touch.tap'] },
  night: { bindings: ['KeyN', 'Pad.north'] },
  fly: { bindings: ['Backquote'] },
  rise: { type: 'axis', bindings: [pair('KeyQ', 'KeyE')] },
} as const satisfies ActionList;

/** A camera without a body, to look around while you make the game: WASD, Q and E for down and up, and a drag. */
export class Fly {
  #yaw = 0;
  #pitch = 0;
  start({ direction: [x, y, z] }: Camera): void { [this.#yaw, this.#pitch] = [Math.atan2(x, -z), Math.asin(Math.max(-1, Math.min(1, y)))]; }
  move(camera: Camera, [turn, tilt]: readonly [number, number], [right, forward]: readonly [number, number], up: number, metres: number): void {
    this.#yaw += turn;
    this.#pitch = Math.max(-1.5, Math.min(1.5, this.#pitch + tilt));
    const [sin, cos, flat] = [Math.sin(this.#yaw), Math.cos(this.#yaw), Math.cos(this.#pitch)], { x, y, z } = camera.position;
    const ahead = [flat * sin, Math.sin(this.#pitch), -flat * cos] as const;
    camera.position = [x + (cos * right + ahead[0] * forward) * metres, y + (ahead[1] * forward + up) * metres, z + (sin * right + ahead[2] * forward) * metres];
    camera.direction = ahead;
  }
}
