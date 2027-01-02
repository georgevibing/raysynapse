// A small game with the raysynapse package: rendering, physics, input, positional sound and cameras.
// Units are metres, kilograms, seconds and radians. +Y is up.
import { checkSupport, createRenderer, RaySynapseError, type SceneObject } from 'raysynapse';
import { createDevices } from 'raysynapse/input';
import { createWorld, Props, type Body } from 'raysynapse/physics';
import { createSounds } from 'raysynapse/sound';
import { controls, Fly } from './controls';

const canvas = document.querySelector('canvas')!, message = document.querySelector<HTMLElement>('#message')!;
// Shows a heading and paragraphs over the canvas, for errors and for browsers without WebGPU.
const say = (title: string, steps: readonly string[] = []): void => {
  message.replaceChildren(...[title, ...steps].map((line, i) => Object.assign(document.createElement(i ? 'p' : 'h1'), { textContent: line })));
  message.hidden = false;
};

async function play(): Promise<void> {
  // onError receives errors that occur outside a call to the renderer, such as a lost GPU device.
  const renderer = await createRenderer({ canvas, onError: (error) => say('A graphics error occurred', [error.message, 'Reload the page to continue.']) });

  // The physics world. Props copies the poses of rigid bodies to scene objects, and the character controller is a
  // capsule that is moved by a velocity.
  const world = await createWorld(), props = new Props(world), walker = world.character({ height: 1.6, radius: 0.35 });
  // Static bodies without a visible model along the four edges, so that characters cannot leave the area.
  for (const [x, z] of [[0, 15.5], [0, -15.5], [15.5, 0], [-15.5, 0]] as const) world.add({ box: x ? [1, 9, 32] : [32, 9, 1] }, { position: [x, 4, z], motion: 'still' });

  // Models from built-in shapes. props.add() derives the collision shape from the model: all triangles for a static
  // body and a convex hull for a dynamic one.
  const ground = renderer.createShape('box', { size: [30, 0.2, 30], material: { base: [0.42, 0.42, 0.4, 1], roughness: 0.9 } });
  props.add(renderer.spawn(ground, { position: [0, -0.1, 0] }), { motion: 'still' });
  const crate = renderer.createShape('box', { size: [1, 1, 1], material: { base: [0.55, 0.36, 0.2, 1], roughness: 0.75 } });
  for (const [x, y, z, turn] of [[-3, 0.5, -2.5, 0.2], [-4.2, 0.5, -2.2, 0.9], [3.4, 0.5, -3, 0.5], [2.2, 0.5, -6, 0], [2.2, 1.5, -6, 0.1], [2.2, 2.5, -6, 0]] as const) {
    const one = renderer.spawn(crate, { position: [x, y, z] });
    one.rotation.setAxisAngle([0, 1, 0], turn);
    props.add(one, { mass: 25 });
  }
  const ball = renderer.createShape('sphere', { radius: 0.15, material: { base: [0.9, 0.3, 0.1, 1], roughness: 0.5 } }), balls: Body[] = [];
  renderer.addLight({ position: [-3.4, 2.6, -1], intensity: [22, 15, 8], range: 9 });

  // A glTF model with animation clips. Each spawn() adds a copy of the model to the scene.
  const robot = await renderer.load('robot.glb');
  const hero = renderer.spawn(robot, { play: 'Idle' }), copies: SceneObject[] = [];
  const fly = new Fly();
  let heading = 0.5;

  // Input devices. actions() maps the keyboard, mouse, gamepads and touch to the named actions of controls.ts.
  canvas.focus();
  const devices = await createDevices({ canvas }), player = devices.actions(controls);

  // Positional sound. Browsers allow audio only after the first user gesture (click, tap or key), and the mixer waits
  // for it.
  const sounds = await createSounds();
  await Promise.all(['motor', 'copy', 'look'].map((name) => sounds.load(name, `sounds/${name}.wav`)));
  // A loop controlled by a value, here the walking speed in m/s. Each point is [speed, volume] or [speed, pitch].
  const motor = sounds.drive([{ file: 'motor', volume: { points: [[0, 0], [4, 0.35]] }, pitch: { points: [[0, 0.7], [4, 1.1]] } }], 0, { at: hero.position });

  // An orbit camera that turns behind the walking character after one second without look input. With walls = 'scene',
  // every object except those in `ignore` blocks the camera.
  const { cameras } = renderer, follow = cameras.orbit({ distance: 4.4, pitch: -0.28, recentre: 1 });
  cameras.walls = 'scene';
  cameras.ignore.add(hero);

  // Runs before each picture. `seconds` is the time since the last one.
  renderer.start((seconds) => {
    devices.poll();
    player.update();
    if (player.pressed('low')) renderer.setQuality('low');
    if (player.pressed('medium')) renderer.setQuality('medium');
    if (player.pressed('high')) renderer.setQuality('high');
    if (player.pressed('fog')) renderer.effects.fog.extinction = renderer.effects.fog.extinction ? 0 : 0.04; // 1/m. 0 turns fog off.
    if (player.pressed('fly')) {
      fly.toggle(renderer.camera);
      if (fly.active) player.enable('flight');
      else player.disable('flight');
      cameras.cut();
    }
    if (player.pressed('copy')) {
      const { x, y, z } = hero.position;
      copies.push(renderer.spawn(robot, { position: [x - Math.sin(heading) * 1.2, y, z - Math.cos(heading) * 1.2], rotation: hero.rotation, tint: [0.5, 0.75, 1], play: 'Idle' }));
      cameras.ignore.add(copies.at(-1)!);
      sounds.play('copy', { at: copies.at(-1)!.position });
      if (copies.length > 8) copies.shift()!.remove();
    }
    if (player.pressed('throw')) {
      const { x, y, z } = hero.position, [aside, ahead] = [Math.sin(heading), Math.cos(heading)], thrown = renderer.spawn(ball, { position: [x + aside * 0.6, y + 1.3, z + ahead * 0.6] });
      cameras.ignore.add(thrown);
      balls.push(props.add(thrown, { ball: 0.15 }, { mass: 6 }));
      balls.at(-1)!.push([aside * 70, 12, ahead * 70]); // An impulse in N·s.
      if (balls.length > 12) props.remove(balls.shift()!);
    }

    const flying = fly.active, turn = player.look('look'), way = player.stick('walk'), [right, forward] = way;
    const speed = flying ? 0 : 4 * Math.hypot(right, forward), walking = speed > 0; // m/s, in proportion to the deflection of an analogue stick.
    let step: readonly [number, number, number] = [0, 0, 0];
    if (walking) {
      // Movement is relative to the camera: rotate the stick vector by the yaw of the camera, then turn the character
      // towards the result along the shorter arc.
      const { yaw } = follow.settings, x = right * Math.cos(yaw) + forward * Math.sin(yaw), z = right * Math.sin(yaw) - forward * Math.cos(yaw);
      const aside = Math.atan2(x, z) - heading;
      heading += Math.atan2(Math.sin(aside), Math.cos(aside)) * Math.min(1, 10 * seconds);
      step = [x * 4, 0, z * 4];
      hero.rotation.setAxisAngle([0, 1, 0], heading);
    }
    // Set the velocity, advance the simulation, then copy the new poses to the scene.
    walker.move(step);
    world.update(seconds);
    props.show();
    hero.position = walker.position;
    // A sound for each new contact with a closing speed above 2 m/s.
    for (const { type, speed: hard, at } of world.contacts) if (type === 'began' && hard > 2) sounds.play('look', { at, volume: Math.min(1, hard / 12) });

    const clip = walking ? 'Walk' : 'Idle';
    if (hero.clip !== clip) hero.play(clip);

    if (flying) fly.move(renderer.camera, turn, way, player.axis('rise'), (player.down('hurry') ? 15 : 5) * seconds);
    else {
      // Each frame offers the cameras that want the view. The highest priority wins, and `enter` is the blend time in
      // seconds. The second camera is a 45 mm lens at f/2 in front of the face.
      const { x, y, z } = hero.position;
      cameras.offer('follow', follow.update([x, y + 1, z], turn, seconds), { enter: 0.6 });
      if (player.down('face')) {
        const eye = [x + Math.sin(heading) * 2.4 + 0.5, 1.6, z + Math.cos(heading) * 2.4] as const;
        cameras.offer('face', { ...cameras.look(eye, [x, 1.35, z], { focal: 45, stop: 2 }), walls: true }, { priority: 1, enter: 0.8 });
      }
      cameras.step(seconds);
    }
    // The listener is at the camera, but distances are measured from the character. update() comes last.
    sounds.drive(motor, speed, 0.12);
    sounds.move(motor, hero.position);
    sounds.listen(renderer.camera, flying ? null : hero.position);
    sounds.update(seconds);
  });

  // A click toggles the glow of the nearest object under the pointer, except the ground. A pointer that moved more than
  // 4 CSS pixels between press and release turned the camera instead.
  let from: readonly [number, number] = [0, 0];
  canvas.addEventListener('pointerdown', ({ clientX, clientY }) => { from = [clientX, clientY]; });
  canvas.addEventListener('click', (event) => {
    const hit = Math.hypot(event.clientX - from[0], event.clientY - from[1]) > 4 ? null : renderer.pick(event);
    if (!hit || hit.object.model === ground) return;
    hit.object.glow = hit.object.glow[0] ? [0, 0, 0] : [0.25, 0.12, 0.02];
    sounds.play('look', { at: hit.object.position, volume: 0.5 });
  });
}

// Check for WebGPU before the WebAssembly modules and the assets download. Without it, show the player what to do.
const support = await checkSupport();
if (support.ok) await play().catch((error: unknown) => say('The game could not start', [error instanceof RaySynapseError ? error.message : String(error)]));
else say(support.title, support.steps);
