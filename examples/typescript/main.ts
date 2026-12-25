// A small game in TypeScript. Change this file first.
import { checkSupport, createRenderer, RaySynapseError, type SceneObject } from 'raysynapse';
import { createDevices } from 'raysynapse/input';
import { createWorld, Props, type Body } from 'raysynapse/physics';
import { createSounds } from 'raysynapse/sound';
import { controls, Fly } from './controls';

const canvas = document.querySelector('canvas')!, message = document.querySelector<HTMLElement>('#message')!;
const say = (title: string, steps: readonly string[] = []): void => {
  message.replaceChildren(...[title, ...steps].map((line, i) => Object.assign(document.createElement(i ? 'p' : 'h1'), { textContent: line })));
  message.hidden = false;
};

async function play(): Promise<void> {
  const renderer = await createRenderer({ canvas, onError: (error) => say('The picture stopped', [error.message, 'Reload the page to play on.']) });

  // What is solid. Crates fall, and the robot shoves them.
  const world = await createWorld(), props = new Props(world), walker = world.character({ height: 1.6, radius: 0.35 });
  for (const [x, z] of [[0, 15.5], [0, -15.5], [15.5, 0], [-15.5, 0]] as const) world.add({ box: x ? [1, 9, 32] : [32, 9, 1] }, { position: [x, 4, z], motion: 'still' }); // Nobody falls off the edge.

  // The ground and some crates, made here from shapes.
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

  // An animated character from a glTF file.
  const robot = await renderer.load('robot.glb');
  const hero = renderer.spawn(robot, { play: 'Idle' }), copies: SceneObject[] = [];
  const fly = new Fly();
  let heading = 0.5;

  // Keyboard, mouse, gamepads and fingers, as the actions of controls.ts.
  canvas.focus();
  const devices = await createDevices({ canvas }), player = devices.actions(controls);

  // Sounds come from where things stand. The browser lets them play after the first click or key.
  const sounds = await createSounds();
  await Promise.all(['motor', 'copy', 'look'].map((name) => sounds.load(name, `sounds/${name}.wav`)));
  const motor = sounds.drive([{ file: 'motor', volume: { points: [[0, 0], [4, 0.35]] }, pitch: { points: [[0, 0.7], [4, 1.1]] } }], 0, { at: hero.position });

  // One camera follows the robot, and one shows its face while E is down. Crates hold them back.
  const { cameras } = renderer, follow = cameras.orbit({ distance: 4.4, pitch: -0.28, recentre: 1 });
  cameras.walls = 'scene';
  cameras.ignore.add(hero);

  renderer.start((seconds) => {
    devices.poll();
    player.update();
    if (player.pressed('low')) renderer.setQuality('low');
    if (player.pressed('medium')) renderer.setQuality('medium');
    if (player.pressed('high')) renderer.setQuality('high');
    if (player.pressed('fog')) renderer.effects.fog.extinction = renderer.effects.fog.extinction ? 0 : 0.04;
    if (player.pressed('fly')) {
      fly.toggle(renderer.camera);
      if (fly.active) player.enable('flight');
      else player.disable('flight');
      cameras.cut();
    }
    if (player.pressed('copy')) {
      const { x, y, z } = hero.position;
      copies.push(renderer.spawn(robot, { position: [x - Math.sin(heading) * 1.2, y, z - Math.cos(heading) * 1.2], rotation: hero.rotation, tint: [0.5, 0.75, 1], play: 'Idle' }));
      cameras.ignore.add(copies.at(-1)!); // Only crates hold the camera back.
      sounds.play('copy', { at: copies.at(-1)!.position });
      if (copies.length > 8) copies.shift()!.remove();
    }
    if (player.pressed('throw')) {
      const { x, y, z } = hero.position, [aside, ahead] = [Math.sin(heading), Math.cos(heading)], thrown = renderer.spawn(ball, { position: [x + aside * 0.6, y + 1.3, z + ahead * 0.6] });
      cameras.ignore.add(thrown);
      balls.push(props.add(thrown, { ball: 0.15 }, { mass: 6 }));
      balls.at(-1)!.push([aside * 70, 12, ahead * 70]);
      if (balls.length > 12) props.remove(balls.shift()!);
    }

    const flying = fly.active, turn = player.look('look'), way = player.stick('walk'), [right, forward] = way;
    const speed = flying ? 0 : 4 * Math.hypot(right, forward), walking = speed > 0; // A stick can also walk slowly.
    let step: readonly [number, number, number] = [0, 0, 0];
    if (walking) {
      // Forward is where the camera looks.
      const { yaw } = follow.settings, x = right * Math.cos(yaw) + forward * Math.sin(yaw), z = right * Math.sin(yaw) - forward * Math.cos(yaw);
      const aside = Math.atan2(x, z) - heading;
      heading += Math.atan2(Math.sin(aside), Math.cos(aside)) * Math.min(1, 10 * seconds);
      step = [x * 4, 0, z * 4];
      hero.rotation.setAxisAngle([0, 1, 0], heading);
    }
    walker.move(step);
    world.update(seconds);
    props.show();
    hero.position = walker.position;
    for (const { type, speed: hard, at } of world.contacts) if (type === 'began' && hard > 2) sounds.play('look', { at, volume: Math.min(1, hard / 12) });

    const clip = walking ? 'Walk' : 'Idle';
    if (hero.clip !== clip) hero.play(clip);

    if (flying) fly.move(renderer.camera, turn, way, player.axis('rise'), (player.down('hurry') ? 15 : 5) * seconds);
    else {
      const { x, y, z } = hero.position;
      cameras.offer('follow', follow.update([x, y + 1, z], turn, seconds), { enter: 0.6 });
      if (player.down('face')) {
        const eye = [x + Math.sin(heading) * 2.4 + 0.5, 1.6, z + Math.cos(heading) * 2.4] as const;
        cameras.offer('face', { ...cameras.look(eye, [x, 1.35, z], { focal: 45, stop: 2 }), walls: true }, { priority: 1, enter: 0.8 });
      }
      cameras.step(seconds);
    }
    sounds.drive(motor, speed, 0.12);
    sounds.move(motor, hero.position);
    sounds.listen(renderer.camera, flying ? null : hero.position);
    sounds.update(seconds);
  });

  // Click a robot or a crate to light it up. A press that moved was a look around.
  let from: readonly [number, number] = [0, 0];
  canvas.addEventListener('pointerdown', ({ clientX, clientY }) => { from = [clientX, clientY]; });
  canvas.addEventListener('click', (event) => {
    const hit = Math.hypot(event.clientX - from[0], event.clientY - from[1]) > 4 ? null : renderer.pick(event);
    if (!hit || hit.object.model === ground) return;
    hit.object.glow = hit.object.glow[0] ? [0, 0, 0] : [0.25, 0.12, 0.02];
    sounds.play('look', { at: hit.object.position, volume: 0.5 });
  });
}

// Tell players without WebGPU what they can do before anything large downloads.
const support = await checkSupport();
if (support.ok) await play().catch((error: unknown) => say('The game could not start', [error instanceof RaySynapseError ? error.message : String(error)]));
else say(support.title, support.steps);
