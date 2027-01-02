# Use it from TypeScript

The `raysynapse` package makes 3D games in the browser from TypeScript or JavaScript. It is the same renderer as in C++, compiled to WebAssembly, with every option typed. Physics, sound, input, pathfinding and saves are parts of it that you add when you need them. You need no C++ and no compiler.

## Use it

```sh
npm install raysynapse
```

```ts
import { checkSupport, createRenderer } from 'raysynapse';

const support = await checkSupport(); // Before anything large downloads.
if (!support.ok) throw new Error([support.title, ...support.steps].join(' '));

const canvas = document.querySelector('canvas')!;
const renderer = await createRenderer({ canvas });
const robot = await renderer.load('/robot.glb');
const hero = renderer.spawn(robot, { play: 'Walk' });

renderer.camera.position = [0, 2, 5];
renderer.camera.target = [0, 1, 0];
renderer.start((seconds) => {
  hero.position.z += seconds; // One metre a second.
});
```

Lengths are in metres, angles in radians and colours in linear light. +Y is up. The picture follows the size of the canvas in CSS. `npx raysynapse new my-game` makes a small game to change, with light, sky, trees, a hero and controls. The [recipes](typescript-recipes.md) answer what games need next, and [Make it look good](look.md) helps with the picture. [The example](../examples/typescript/README.md) shows sound and physics too. [Every type](typescript-api.md) is also in your editor, with its comment and default.

### Load models and place copies

`load` takes the address or the bytes of a `.glb`, `.gltf`, `.vrm`, `.fbx`, `.obj`, `.stl`, `.ply` or `.usdz` file, and finds pictures beside it. [What imports](import-support.md) says what each format keeps. Load a model once and `spawn` it many times.

A pack from the [command line importer](virtual-geometry.md) loads faster and can have millions of triangles. One made with `--stream` reads its detail while you play. Put `town.pages` beside `town.pack`, or give its address as `{ pages }`. The package cannot read `--textures compressed`.

```ts
const crate = renderer.createShape('box', { size: [1, 1, 1], material: { roughness: 0.7 } });
const one = renderer.spawn(crate, { position: [2, 0.5, 0] });
one.rotation.setAxisAngle([0, 1, 0], Math.PI / 4);
one.tint = [1, 0.6, 0.4];
hero.play('Idle', { fade: 0.3 });
robot.material('Shell').roughness = 0.2; // Every copy of the robot shows it.
one.remove();
```

For files that a player drops on the page use `renderer.load(model, { files })`. `createMesh` takes your own vertices. `renderer.pick(event)` gives the object under the pointer and `renderer.project(point)` says where to put an HTML label.

### Change light and effects

Set a field and the next frame has it. An effect that is new appears a moment later, when its shaders are there.

```ts
renderer.lighting.direction = [0.4, 1, 0.2]; // Towards the sun.
renderer.effects.fog.extinction = 0.02;
renderer.effects.ambientOcclusion.enabled = true;
renderer.addLight({ position: [0, 3, 0], intensity: [20, 14, 8], range: 10 });
await renderer.setSky('/dusk.hdr'); // Or .exr.
renderer.setQuality('medium');
```

The options are those of C++, so [the feature guides](features.md) hold here too: `Effects::fog` there is `renderer.effects.fog` here. `low`, `medium` and `high` are the levels of the [C++ starter](../examples/starter/README.md). `'auto'`, the default, picks one for the device. While `renderer.start` draws, it changes the resolution of the scene, down and up, to hold the frame rate. It lowers the level only when that is not enough, and `setQuality('auto')` begins again.

A phone or tablet gets `medium` at most. So do graphics that share the memory of the processor, as in many laptops and Macs. The package does not measure their speed, because it cannot know when your scene is complete. If your game is light, offer `setQuality('high')` in a menu.

The canvas has every pixel of the display, up to 14.7 million. Only the last step of `'auto'` takes 67% of each side. With `pipeline: { temporalScale: 'off' }` the canvas gets smaller instead of the scene.

| | `low` | `medium` | `high` |
| --- | --- | --- | --- |
| Size of the scene before it is [scaled up](lighting-motion.md) | 50% of each side | 67% of each side | 100% |
| Sun shadows | One map around the camera | Up to 40 m, and coarse ones far beyond | Up to 80 m, and coarse ones far beyond |
| Contact shadows, bounce light, bloom | No | Yes | Yes |
| Coat, cloth sheen, hair and skin | Simple | Yes | Yes |
| Wet floors that [mirror the scene](reflections.md) | Sky and lamps only | Sky and lamps only | Yes |

What you set yourself stays when the level changes, except for the shadows of the sun and mirrors.

The picture [adapts](exposure.md) to dark and bright places, and from `medium` up light [bounces](indirect-light.md) off walls and floors. `effects.exposure.compensation` makes it brighter or darker, in steps of a camera. For a fixed exposure set `effects.exposure.mode` to `'manual'` and `lighting.exposure`. `pipeline: { diffuseGrid: false }` in `createRenderer` leaves the bounce light out.

### Set the sky and the weather

Ask for both when you create the renderer, with `pipeline: { openSky: true, weather: true }`. Their shaders load only then.

```ts
const { openSky, weather } = renderer.effects;
openSky.tier = 'medium';
renderer.placeSky({ latitude: 47, longitude: 8 }, { year: 2026, month: 6, day: 21, hour: 17.5 }); // Universal time.
renderer.skyFollowsWeather = true; // Rain closes the clouds and takes the hard sun away.
weather.precipitation = 8; // Millimetres an hour. Snow below about one degree.
weather.temperature = 9;
weather.wind = [4, 1];

let clock = 0;
renderer.start((seconds) => {
  weather.seconds = clock += seconds; // Drops and clouds stand still without it.
  renderer.settleGround(seconds); // Streets get wet, dry again and gather snow.
});
console.log(renderer.inspectWeather()); // What does not go together, in plain words.
```

[A sky with weather](open-sky.md) and [Rain, snow and wet ground](rain-and-snow.md) explain the fields. A game from `npx raysynapse new` has seventeen finished skies in `src/skies.ts`: `show(renderer, skies.thunderstorm)` changes to one, and `blend(renderer, skies.fairWeather, skies.thunderstorm, t)` goes there while `t` runs from 0 to 1. `renderer.blendSky` does the same with skies of your own. `object.weathers = false` keeps somebody indoors dry. Keys over time and moving fronts are C++ only. Blend two skies, or change the numbers yourself.

### Follow, blend and film

Set `renderer.camera` yourself. Or offer cameras, and the one with the highest priority has the picture.

```ts
const { cameras } = renderer, follow = cameras.orbit({ distance: 4 });
cameras.walls = 'scene'; // Every object but the player holds the camera back.
cameras.ignore.add(hero);
const face = cameras.look([1, 1.4, 2], [0, 1, 0], { focal: 50, stop: 2 }); // Blurs what is out of focus.
let talking = false, turn: [number, number] = [0, 0]; // The look input of this frame, in radians to the right and up.

renderer.start((seconds) => {
  cameras.offer('follow', follow.update(hero.position, turn, seconds));
  if (talking) cameras.offer('face', face, { priority: 1, enter: 0.6 }); // Glides there and back.
  cameras.step(seconds);
});
```

`cameras.film(shots)` plays shots with keys and `cameras.why` says who has the picture. [Game cameras](game-cameras.md), [film shots](film-shots.md) and [lenses](game-optics.md) work as they do in C++, under the same names.

### Play sound

Sound is a part of its own. It downloads when you make a mixer, and it needs no renderer.

```ts
import { createSounds, groups } from 'raysynapse/sound';

const sounds = await createSounds();
for (const name of ['jump', 'talk', 'calm']) await sounds.load(name, `/sounds/${name}.ogg`);
sounds.duck(groups.music, groups.speech); // Music goes down while somebody speaks.
sounds.music('calm');

addEventListener('keydown', ({ code }) => {
  if (code === 'Space') sounds.play('jump', { at: hero.position }); // From a place in the world.
});
renderer.start((seconds) => {
  sounds.listen(renderer.camera, hero.position);
  sounds.update(seconds);
});
```

`load` takes the address or the bytes of a `.wav`, `.ogg` or `.mp3` file. The rest is as in C++, under the same names: [places](sound-space.md), [mixing](sound-mix.md), [limits](sound-voices.md), [echo and walls](sound-rooms.md), [music](music.md) and [variations](sound-feel.md). `groups::music` there is `groups.music` here.

Browsers play nothing before the first click, tap or key press, and the mixer waits for it. `sounds.why('jump')` says why a sound is not heard.

### Hear keys, gamepads and fingers

Name what the player can do and list the controls for it.

```ts
import { createDevices, cross } from 'raysynapse/input';

const devices = await createDevices({ canvas });
const player = devices.actions({
  walk: { type: 'stick', bindings: [cross('KeyW', 'KeyA', 'KeyS', 'KeyD'), 'Pad.leftStick'] },
  look: { type: 'look', bindings: ['Mouse.drag', 'Pad.rightStick', 'Touch.look'] },
  jump: { bindings: ['Space', 'Pad.south'] },
});

renderer.start((seconds) => {
  devices.poll();
  player.update();
  const [right, forward] = player.stick('walk');
  hero.position.x += right * 4 * seconds;
  hero.position.z -= forward * 4 * seconds;
  if (player.pressed('jump')) sounds.play('jump');
});
```

Your editor knows the actions, so `player.pressed('jmp')` is an error there. The rest is as in C++: [sets, steps, prompts and rumble](input.md), [controls that players choose](own-controls.md) and [recordings](input-recordings.md). `Pad::south` there is `'Pad.south'` here.

### Save and keep settings

Any plain values go in: numbers, texts, lists, objects, maps, dates and typed arrays.

```ts
import { openSaves, openSettings, takePicture } from 'raysynapse/save';

const saves = await openSaves({ game: 'Night Harbour', studio: 'Pier Nine', leaving: () => { saves.autosave({ day }); } }); // Never change either name.
let day = 1;

const { ok, message, parts } = await saves.load('slot-1');
if (ok) day = parts.get<number>('day') ?? 1;
else console.log(message);

renderer.render(0); // A canvas forgets its picture after the frame.
await saves.save('slot-1', { day, bag: ['rope', 'lamp'] }, { title: 'The old pier', picture: takePicture(canvas) });

const settings = await openSettings({ game: 'Night Harbour', studio: 'Pier Nine' });
sounds.volume(groups.music, settings.get('music', 0.8));
settings.set('music', 0.5); // Written by itself.
```

The names and answers are those of C++: [slots, lists, autosaves, versions and what can go wrong](saving.md). For a large world keep one `saves.parts()` and `put` only the regions that changed. A save that fails has a `status` and a `message`. It is never an exception.

### Find the way

Give the map triangles, add people and read where they are.

```ts
import { createMap } from 'raysynapse/navigation';

const map = await createMap({ body: { radius: 0.3 } });
map.add({ positions: [-10, 0, -10, -10, 0, 10, 10, 0, 10, -10, 0, -10, 10, 0, 10, 10, 0, -10] }); // Or town.triangles().
map.finish(); // Builds the ground now, while the level loads.

const crowd = map.crowd();
const guard = crowd.add({ at: [-8, 0, 0], speed: 2 });
guard.go([8, 0, 5]);
map.block({ box: [1, 1, 1] }, { position: [0, 0.5, 0] }); // The guard goes around it.

renderer.start((seconds) => {
  map.update();
  crowd.update(seconds);
  hero.position.set(...guard.at);
});
```

The names are those of C++: [doors, links, prices, groups and what can go wrong](navigation.md). `map.find` answers with a promise. `bake` and `load` also work in a worker, so a large level never holds up the page.

Birds and fish use the air or the water of the same map. [Fly and swim](flying.md) has the rest.

```ts
const air = map.volume({ radius: 0.4, rooms: [{ low: [-10, 0, -10], high: [10, 8, 10] }] });
map.finish();
const flock = air.flock(), bird = flock.add({ at: [-8, 3, 0], speed: 6 });
bird.go([8, 2, 5]);

renderer.start((seconds) => {
  map.update();
  flock.update(seconds);
});
```

### Let things fall, collide and break

```ts
import { createWorld, Props } from 'raysynapse/physics';

const world = await createWorld({ materials: [{ name: 'wood', friction: 0.5, density: 600 }] });
const props = new Props(world); // Objects that follow their bodies.
world.add({ box: [40, 1, 40] }, { position: [0, -0.5, 0], motion: 'still' });
const box = props.add(renderer.spawn(crate, { position: [0, 4, 0] }), { material: 'wood' });
const walker = world.character({ position: [2, 0, 0] });

renderer.start((seconds) => {
  walker.move([0, 0, 2]); // Metres a second. It climbs stairs and shoves crates.
  world.update(seconds);
  props.show();
  hero.position = walker.position;
  for (const { type, at, speed } of world.contacts) if (type === 'began' && speed > 1) sounds.play('crash', { at });
});
box.push([0, 0, -200]);
```

It is the whole module of C++ under the same names: [shapes, joints, triggers and questions](physics.md), [characters](walking.md), [ragdolls](ragdolls.md), [vehicles](vehicles.md), [things that break](breaking.md), [water](floating.md) and [saves](physics-saves.md). `Motion::still` there is `'still'` here, and `BodySettings::at` and `turn` are `position` and `rotation`. It also runs in a worker.

### Write your own surface

`npx raysynapse shaders` compiles the `.slang` files in `src/` into `public/shaders.json`. Load them with `createRenderer({ canvas, shaders: './shaders.json' })` and name one on a material:

```ts
const banner = renderer.createShape('box', { material: { shader: 'stripes', parameters: [6, 0, 0, 0] } });
```

The [shader guide](shaders.md#use-it-in-typescript) has the functions to write, water that sees its ground, moving surfaces and [pictures that you paint](painted-pictures.md).

### Load a level and make ground

A `.glb` from Blender comes with its places, lamps, cameras and custom properties. `LevelBodies` makes it solid by [the same properties](physics.md#make-a-level-solid) as in C++.

```ts
import { LevelBodies } from 'raysynapse/physics';

const level = await renderer.loadLevel('/yard.glb');
const solid = new LevelBodies(world, level);
solid.follow(props);
const [start] = level.having('spawn'); // Every object with this custom property.
if (start) walker.place(start.position);
if (level.cameras.length) Object.assign(renderer.camera, level.view(0));

const metres = Float32Array.from({ length: 129 * 129 }, (_, i) => Math.sin(i / 20));
const ground = await renderer.createTerrain({ columns: 129, rows: 129, metres, origin: [-64, 0, -64] });
world.add({ heights: ground.heights(), columns: 129, rows: 129, spacing: ground.spacing }, { position: ground.origin, motion: 'still' });
```

`ground.height(x, z)` says how high it is, `edit` digs, and `layers` with `weights` paint grass, rock and paths. [Levels](levels.md) and [terrain](terrain.md) say the rest.

### Blend clips and reach for things

`play` goes from clip to clip. For a character that blends by its speed and puts its hand on a door, describe a graph:

```ts
import { createGraph, toLocal } from 'raysynapse/animation';

const moves = await createGraph(robot, {
  parameters: [{ name: 'speed' }, { name: 'wave', kind: 'trigger' }],
  layers: [{
    name: 'body',
    states: [{ name: 'move', x: 'speed', samples: [{ clip: 'Idle', at: 0 }, { clip: 'Walk', at: 1.5 }] }, { name: 'wave', clip: 'Wave', loop: false }],
    transitions: [{ to: 'wave', when: [{ parameter: 'wave' }], seconds: 0.1 }, { from: 'wave', to: 'move', exitTime: 0.9 }],
  }],
  limbs: [{ name: 'hand', upper: 'UpperArm.L', middle: 'Forearm.L', end: 'Hand.L' }],
  markers: [{ clip: 'Walk', time: 0.3, name: 'step' }],
});
const mover = moves.animator(); // One for each copy.

renderer.start((seconds) => {
  mover.set('speed', 1.2).reach('hand', toLocal(hero, [1, 1.2, 0]), [0, 1, -1]);
  mover.update(seconds).solve().apply(hero);
  for (const { name } of mover.events) sounds.play(name, { at: hero.position });
});
```

The names are those of [the animation graph](animation-graph.md). `hero.joint('Hand.L')` says where a joint is, for a lamp or a sword in the hand, and `hero.pose(joints)` shows a pose of yours.

### Make characters look, speak and swing

The face, the voice and the hair go over whatever clip the body plays.

```ts
const guide = renderer.spawn(await renderer.load('/guide.vrm'));
guide.play('Idle');
const mind = guide.face, hair = guide.swing(); // A .vrm brings its own settings for hair and clothes.
const voice = sounds.play('hello', { at: guide.position, group: groups.speech });
mind.set('happy', 0.7);                        // Takes a quarter of a second. It blinks by itself.
renderer.start((seconds) => {
  mind.look(renderer.camera.position).mouth(sounds.mouth(voice)); // Eyes first, then the head. The lips follow the sound.
  hair.wind = [1, 0, 0.3];
  sounds.update(seconds);
});
```

A `.glb` with the ARKit shape keys works at once too. For its ponytail give the first joint: `guide.swing([{ joint: 'hair.1', radius: 0.02 }])`. More in [faces](faces.md), [speech](speech.md) and [swinging parts](swinging-parts.md).

### Add fire, rain and sparks

```ts
import { createParticles } from 'raysynapse/particles';

const lamp = renderer.addLight({ position: [0, 0.6, 0], intensity: [4, 1.6, 0.4], range: 8 });
renderer.addFire({ sources: [{ a: [-0.2, 0.2, 0], b: [0.2, 0.2, 0], radius: 0.1 }], lamps: [lamp] }); // Real flames, simulated.

const particles = await createParticles(renderer);
await particles.field({ count: 4000, velocity: [0, -9, 0], facing: 'streak', size: [0.01, 0.05] }); // Rain around the camera.
const sparks = await particles.effect({ particle: { acceleration: [0, -9.8, 0], velocityMin: [-1, 1, -1], velocityMax: [1, 3, 1] }, brightness: 8 });
sparks.burst([0, 1, 0], 40);
const ribbon = await particles.trail({ lifetime: 0.5 });

renderer.start((seconds) => {
  ribbon.push(hero.position, { width: 0.1 });
  particles.update(seconds); // After the camera moved.
});
```

`particles.plume` makes smoke and embers, and `particles.decal` cuts a bullet hole or a poster out of the surface it lies on. The settings are those of [fire](volumes.md), [weather](weather.md), [particle effects](fx-runtime.md) and [trails](trails.md).

### See what happens while you work

```ts
renderer.profiler.start();
renderer.start((seconds) => {
  renderer.profiler.measure('Physics', () => world.update(seconds));
  world.draw(renderer.debug); // Every collider, joint and contact.
  map.draw(renderer.debug), crowd.draw(renderer.debug);
  renderer.debug.sphere([0, 1, 0], 0.5).text([0, 2, 0], 'Boss', { color: [1, 0.2, 0.1] });
});
setTimeout(() => {
  const report = renderer.profiler.report();
  if (report) console.table(report.graphics); // Every pass of the graphics card.
}, 5000);
renderer.effects.finish.layer = 'roughness'; // One part of the picture alone. 'finished' goes back.
```

[Debug shapes](debug-draw.md), [the profiler](profiler.md) and [picture layers](picture-layers.md) work as in C++. `renderer.profiler.trace()` is a file for Perfetto. Set `trackMemory` in `createRenderer`, and `renderer.memory()` lists [what fills the memory](memory.md).

### Help players without WebGPU

`checkSupport` downloads nothing large. Show `support.title` and `support.steps`, which say what the player can do.

### Look at it without a window

```sh
npx raysynapse shot start hold:w:2 walked top   # Plays the page, takes three pictures and says what is wrong
npx raysynapse docs wet street                  # Searches the guides and settings of your version, offline
npx raysynapse model robot.glb                  # Size, clips, joints and materials, with a picture
```

`shot` starts the page of the folder you are in, or an address. Time moves only with its steps, so each run is the same. It finds errors, things that float or sink and pictures without contrast. [Agents](agents.md) work with it, and so can your tests: the exit code is not 0 when something failed.

### Set up your bundler

Vite 8, webpack 5 and Next.js need no settings. In Vite 5 to 7 add one line for the development server:

```js
// vite.config.js
export default { optimizeDeps: { exclude: ['raysynapse'] } };
```

Importing the package on a server is safe. Call `createRenderer` in the browser only, for example in `useEffect`, and abort its `AbortSignal` on the way out. A page without a bundler can import `dist/index.js`. To serve the `.wasm` files, `shaders/` and `codecs/` from another address, name it in `assetBase`.

With a content security policy allow `'wasm-unsafe-eval'` for scripts, `blob:` for sound, `'unsafe-eval'` for KTX2 pictures and the address of `assetBase`.

### Build the package yourself

In a checkout with [Emscripten 7.0.5, Slang, CMake and Ninja](build.md), run `make setup` once, then

```sh
make npm            # Writes out/npm/raysynapse-0.1.0-alpha.14-npm.tgz
./dev typescript    # Builds and plays the example with it
```

and in your project `npm install ../raysynapse/out/npm/raysynapse-0.1.0-alpha.14-npm.tgz`.

## Cost

A first visit downloads about 0.8 MB, compressed: the module, its script and the shaders of the chosen level. Bounce light is 0.05 to 0.1 MB of it and takes about 85 MB of graphics memory. The first model brings the importer, 0.1 MB more. Some files need a decoder, which downloads with the first of them: 0.02 MB for USD, 0.06 MB for Draco, 0.12 MB for FBX or OBJ, 0.2 MB for KTX2 pictures and 0.05 MB for an OpenEXR sky. Physics is 0.4 MB, sound 0.2 MB, pathfinding 0.2 MB, and input, saves, the animation graph and particles are 0.1 MB each. A page that does not import them downloads nothing of them. A browser without WebGPU downloads 32 kB.

A frame takes the same processor time as in the C++ player. Moving 1,000 separate objects takes about 4 ms of it on a MacBook Air, drawing included. Models import in a worker, so the picture goes on moving. A large one with many pictures takes one to three seconds. The picture stops for that time when a page imports the package's script from another site, or when its policy forbids workers. [Measurements](progress.md#use-the-renderer-from-typescript).

Every renderer has its own memory. Call `dispose()` when its page closes. Two on one page share their downloads.

## Limits

- **Browser only.** For a Windows game with Direct3D 12 use C++. A game in TypeScript does not become one.
- **Not everything of C++ is here.** Missing are [baked light](baked-light.md), [local reflections](local-probes.md), [streamed worlds](streaming.md), passes of your own, the sky seen from altitude and a second view in one renderer. Put words and menus over the canvas with HTML.
- **Lights and cameras in a model are left out.** `model.notes` says what a file lost.
- **WebGPU only.** Without it `checkSupport` explains what to do and nothing draws.
- **An alpha.** Names can change between versions. The [changelog](../CHANGELOG.md) says what to do.

## When it fails

Every error is a `RaySynapseError` with a `code` and a sentence that says what to change.

| `code` | What happened | What to do |
|---|---|---|
| `unsupported` | No WebGPU, or no adapter for it | Call `checkSupport` first and show its steps |
| `option` | A name, type or number that the renderer does not take, or a camera offered twice in a frame | The message names it |
| `asset` | A model or picture that cannot be read, or a picture larger than the device allows | Export it again as the message says |
| `budget` | The scene is full | Unload something, or raise `budget` in `createRenderer` |
| `removed` | A copy, model or lamp that is gone | Check `alive` or `loaded` before you use it |
| `disposed` | The renderer was disposed | Make a new one. The same canvas works |
| `device-lost` | The browser took the graphics device away | Dispose the renderer and make a new one |
| `network` | A file did not arrive | Check its address. In Vite 5 to 7 [exclude the package](#set-up-your-bundler) |
| `internal` | A fault in the renderer | [Report it](https://github.com/georgevibing/raysynapse/issues) with the message |

Errors outside your own calls, such as a lost device, go to `onError`. So does an effect that the device cannot draw, once.

A sound that cannot play and a question about an action that is not there throw nothing, so the game goes on. `sounds.problems`, `player.problems` and the console name them once.
