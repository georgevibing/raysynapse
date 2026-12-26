// What the player can do. Keyboard, mouse, gamepads and fingers all arrive as these actions.
import { cross, type ActionList } from 'raysynapse/input';

export const controls = {
  walk: { type: 'stick', bindings: [cross('KeyW', 'KeyA', 'KeyS', 'KeyD'), 'Pad.leftStick', 'Touch.stick'] },
  look: { type: 'look', bindings: ['Mouse.drag', 'Pad.rightStick', 'Touch.look'] },
  run: { bindings: ['ShiftLeft', 'Pad.leftTrigger'] },
  jump: { bindings: ['Space', 'Pad.south', 'Touch.tap'] },
  night: { bindings: ['KeyN', 'Pad.north'] },
} as const satisfies ActionList;
