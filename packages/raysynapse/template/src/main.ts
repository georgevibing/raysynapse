import { checkSupport, createRenderer, RaySynapseError } from 'raysynapse';
import { createDevices } from 'raysynapse/input';
import { createWorld, Props } from 'raysynapse/physics';
import { controls, Fly } from './controls';
import { looks, settings, use } from './look';
import { buildScene, height } from './scene';

const canvas = document.querySelector('canvas')!, message = document.querySelector<HTMLElement>('#message')!;
const say = (...lines: string[]): void => { message.replaceChildren(...lines.map((line, i) => Object.assign(document.createElement(i ? 'p' : 'h1'), { textContent: line }))); };

async function play(): Promise<void> {
  const renderer = await createRenderer({ canvas, ...settings(looks.afternoon), onError: (error) => say('A graphics error occurred', error.message) });
  const [scene, robot, world, devices] = await Promise.all([buildScene(renderer), renderer.load('robot.glb'), createWorld(), createDevices({ canvas })]);
  const player = devices.actions(controls), hero = renderer.spawn(robot, { play: 'Idle' });

  // Solid objects of the scene become static colliders with their own shape.
  const props = new Props(world), walker = world.character({ position: [0, height(0, 9) + 0.1, 9], height: 1.6, radius: 0.35 });
  for (const object of scene.solid) props.add(object, { motion: 'still' });

  const { cameras } = renderer, follow = cameras.orbit({ distance: 4.6, pitch: -0.16, recentre: 1.5 });
  cameras.walls = 'scene';
  cameras.ignore.add(hero);
  const fly = new Fly();
  let heading = Math.PI, night = false, flying = false;

  renderer.start((seconds) => {
    devices.poll();
    player.update();
    if (player.pressed('fly')) (flying = !flying) ? fly.start(renderer.camera) : cameras.cut();
    if (flying) return fly.move(renderer.camera, player.look('look'), player.stick('walk'), player.axis('rise'), (player.down('run') ? 24 : 8) * seconds);
    const [right, forward] = player.stick('walk'), pace = player.down('run') ? 6 : 3.2, moving = Math.hypot(right, forward);
    // Forward is where the camera looks.
    const { yaw } = follow.settings, x = right * Math.cos(yaw) + forward * Math.sin(yaw), z = right * Math.sin(yaw) - forward * Math.cos(yaw);
    if (moving > 0.05) {
      const turn = Math.atan2(x, z) - heading;
      heading += Math.atan2(Math.sin(turn), Math.cos(turn)) * Math.min(1, 10 * seconds);
    }
    if (player.pressed('jump')) walker.jump(1.1);
    if (player.pressed('night')) void use(renderer, (night = !night) ? looks.night : looks.afternoon);
    walker.move([x * pace, 0, z * pace]);
    world.update(seconds);

    hero.position = walker.position;
    hero.rotation.setAxisAngle([0, 1, 0], heading);
    const clip = moving > 0.05 ? 'Walk' : 'Idle';
    if (hero.clip !== clip) hero.play(clip);
    const { x: hx, y: hy, z: hz } = hero.position;
    cameras.offer('follow', follow.update([hx, hy + 1.2, hz], player.look('look'), seconds));
    cameras.step(seconds);
  });
  await renderer.ready;
  // The clouds of an open sky need some frames after the first picture. Keep the loading screen for them, at most two
  // seconds.
  const until = performance.now() + 2000;
  for (let covered = true; covered;) {
    await new Promise(requestAnimationFrame);
    const now = renderer.stats.openSky, waits = !now || now.tier === 'off' || now.cloudsComing;
    covered = renderer.effects.openSky.tier !== 'off' && waits && performance.now() < until;
    document.body.classList.toggle('loading', covered);
  }
  say();
}

const support = await checkSupport();
if (support.ok) await play().catch((error: unknown) => { say('The game could not start', error instanceof RaySynapseError ? error.message : String(error)); throw error; });
else say(support.title, ...support.steps);
