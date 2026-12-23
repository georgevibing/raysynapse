// The keyboard, and a camera that flies.
import type { Camera } from 'raysynapse';

export class Keys {
  readonly #down = new Set<string>();
  readonly #pressed = new Set<string>();
  constructor(canvas: HTMLCanvasElement) {
    canvas.focus();
    addEventListener('keydown', ({ code, repeat, ctrlKey, metaKey }) => {
      if (repeat || ctrlKey || metaKey) return;
      this.#down.add(code);
      this.#pressed.add(code);
    });
    addEventListener('keyup', ({ code }) => this.#down.delete(code));
    addEventListener('blur', () => this.#down.clear());
  }
  down(code: string): boolean { return this.#down.has(code); }
  /** True in the first frame after the key went down. */
  pressed(code: string): boolean { return this.#pressed.has(code); }
  axis(less: string, more: string): number { return Number(this.down(more)) - Number(this.down(less)); }
  /** Call this at the end of a frame. */
  next(): void { this.#pressed.clear(); }
}

/** Free flight: drag to look around, WASD to move, Q and E for down and up. */
export class Fly {
  active = false;
  #yaw = 0;
  #pitch = 0;
  constructor(canvas: HTMLCanvasElement) {
    canvas.addEventListener('pointermove', ({ buttons, movementX, movementY }) => {
      if (!this.active || !buttons) return;
      this.#yaw += movementX * 0.004;
      this.#pitch = Math.max(-1.5, Math.min(1.5, this.#pitch - movementY * 0.004));
    });
  }
  toggle(camera: Camera): void {
    this.active = !this.active;
    const [x, y, z] = camera.direction;
    this.#yaw = Math.atan2(x, -z);
    this.#pitch = Math.asin(Math.max(-1, Math.min(1, y)));
  }
  move(camera: Camera, right: number, forward: number, up: number, metres: number): void {
    const [sin, cos, level] = [Math.sin(this.#yaw), Math.cos(this.#yaw), Math.cos(this.#pitch)];
    const ahead = [level * sin, Math.sin(this.#pitch), -level * cos] as const, { x, y, z } = camera.position;
    camera.position = [x + (cos * right + ahead[0] * forward) * metres, y + (ahead[1] * forward + up) * metres, z + (sin * right + ahead[2] * forward) * metres];
    camera.direction = ahead;
  }
}
