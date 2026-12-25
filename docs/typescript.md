# Use it from TypeScript

The `raysynapse` package draws in the browser from TypeScript or JavaScript. It is the same renderer as in C++, compiled to WebAssembly, with every option typed. You load models, animated ones too, place copies of them, light them and move them. You need no C++ and no compiler.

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

Lengths are in metres, angles in radians and colours in linear light. +Y is up. Give the canvas its size in CSS and the picture follows it. [The example](../examples/typescript/README.md) is a small game with keys, copies, clicks and a flying camera. [Every type](typescript-api.md) is also in your editor, with its comment and default.

### Load models and place copies

`load` takes the address or the bytes of a `.glb`, `.gltf`, `.vrm`, `.fbx`, `.obj`, `.stl`, `.ply` or `.usdz` file. It finds pictures beside the address by itself. [What imports](import-support.md) says what each format keeps. Load a model once and `spawn` it many times.

A pack from the [command line importer](virtual-geometry.md) loads faster and can have millions of triangles. One made with `--stream` reads its detail while you play. Put `town.pages` beside `town.pack`, or give its address as `{ pages }`. Leave out `--textures compressed`, which the package cannot read.

```ts
const crate = renderer.createShape('box', { size: [1, 1, 1], material: { roughness: 0.7 } });
const one = renderer.spawn(crate, { position: [2, 0.5, 0] });
one.rotation.setAxisAngle([0, 1, 0], Math.PI / 4);
one.tint = [1, 0.6, 0.4];
hero.play('Idle', { fade: 0.3 });
robot.material('Shell').roughness = 0.2; // Every copy of the robot shows it.
one.remove();
```

When a player drops files on the page, pass them all: `renderer.load(model, { files })`. `createMesh` takes your own vertices. `renderer.pick(event)` gives the object under the pointer and `renderer.project(point)` says where to put an HTML label.

### Change light and effects

Set a field and the next frame has it. The renderer prepares what an effect needs while it goes on drawing, so an effect that is new appears a moment later.

```ts
renderer.lighting.direction = [0.4, 1, 0.2]; // Towards the sun.
renderer.effects.fog.extinction = 0.02;
renderer.effects.ambientOcclusion.enabled = true;
renderer.addLight({ position: [0, 3, 0], intensity: [20, 14, 8], range: 10 });
await renderer.setSky('/dusk.hdr'); // Or .exr.
renderer.setQuality('medium');
```

The options are those of C++, so [the feature guides](features.md) hold here too: `Effects::fog` there is `renderer.effects.fog` here. `low`, `medium` and `high` are the levels of the [C++ starter](../examples/starter/README.md). `'auto'`, the default, picks one for the device and goes lower when frames take too long.

### Follow, blend and film

`renderer.camera` is yours to set. Or offer cameras and let the one with the highest priority have the picture.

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

Sound is a part of its own. It downloads when you make a mixer, and it works on a page without the renderer too.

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

`load` takes the address or the bytes of a `.wav`, `.ogg` or `.mp3` file, because a page cannot list a folder. Everything else is as in C++, under the same names: [places](sound-space.md), [mixing](sound-mix.md), [limits](sound-voices.md), [echo and walls](sound-rooms.md), [music](music.md) and [variations](sound-feel.md). `groups::music` there is `groups.music` here.

Browsers play nothing before the first click, tap or key press. The mixer waits for it by itself, and `sounds.state.status` is `'blocked'` until then. `sounds.why('jump')` says in one sentence why a sound is not heard.

### Hear keys, gamepads and fingers

Input is one more part of its own. Name what the player can do and list the controls for it.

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

Your editor knows the actions, so `player.pressed('jmp')` is an error there. The rest is as in C++, under the same names: [sets, steps, prompts and rumble](input.md), [controls that players choose](own-controls.md) and [recordings](input-recordings.md). `Pad::south` there is `'Pad.south'` here. Settings are replaced as a whole: `player.settings = { ...player.settings, invertLookY: true }`.

### Save and keep settings

Saves are one more part of their own. Any plain values go in: numbers, texts, lists, objects, maps, dates and typed arrays.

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

The names and answers are those of C++: [slots, lists, autosaves, versions and what can go wrong](saving.md). Each member of the object is a part, and a part that stays the same is not compressed again. For a large world keep one `saves.parts()` and `put` only the regions that changed. Look at `status` when a save is not `ok`. It is never an exception.

### Find the way

Pathfinding is one more part of its own, and it needs no renderer. Give it triangles, add people and read where they are.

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

The names are those of C++: [doors, links, prices, groups and what can go wrong](navigation.md). `map.find` answers with a promise, and `map.randomNear` gives a place that somebody can reach. `map.platform()` makes ground that moves, and `{ on: ship }` puts something on it. `bake` and `load` also work in a worker, so a large level never holds up the page.

### Help players without WebGPU

`checkSupport` downloads nothing large and never throws in a browser. Show `support.title` and `support.steps`, which say what the player can do. There is no WebGL version.

### Set up your bundler

Vite 8, webpack 5 and Next.js need no settings. In Vite 5 to 7 add one line for the development server:

```js
// vite.config.js
export default { optimizeDeps: { exclude: ['raysynapse'] } };
```

Importing the package on a server is safe. Call `createRenderer` in the browser only, for example in `useEffect`, and pass an `AbortSignal` that you abort on the way out. A page without a bundler can import `dist/index.js` from the package folder. To serve the `.wasm` files, `shaders/` and `codecs/` from another address, name it in `assetBase`.

With a content security policy allow `'wasm-unsafe-eval'` for scripts, and `blob:` as well for sound. Models with KTX2 pictures need `'unsafe-eval'` as well. With `assetBase`, allow its address for scripts too, because the decoders for USD, Draco and KTX2 are scripts.

### Build the package yourself

In a checkout with [Emscripten 7.0.5, Slang, CMake and Ninja](build.md), run `make setup` once, then

```sh
make npm            # Writes out/npm/raysynapse-0.1.0-alpha.9-npm.tgz
./dev typescript    # Builds and plays the example with it
```

and in your project `npm install ../raysynapse/out/npm/raysynapse-0.1.0-alpha.9-npm.tgz`.

## Cost

A first visit downloads about 0.5 MB, compressed: the module, its script and the shaders of the chosen level. The first model brings the importer, 0.1 MB more. Some files need a decoder, which downloads with the first of them: 0.02 MB for USD, 0.06 MB for Draco, 0.12 MB for FBX or OBJ, 0.2 MB for KTX2 pictures and 0.05 MB for an OpenEXR sky. Effects download their shaders when you first use them. Sound is 0.2 MB, input 0.1 MB and saves 0.1 MB, and nothing for a page that does not import them. A browser without WebGPU downloads 32 kB. For comparison, the WebGPU build of three.js is about 0.2 MB.

A frame takes the same processor time as in the C++ player. Moving 1,000 separate objects takes about 4 ms of it on a MacBook Air, drawing included, much like three.js. Models import in a worker, so the picture goes on moving. A large one with many pictures takes a second or more, and one with five pictures of 4096 pixels about three. Without a worker, that import stops the picture for most of that time. This happens when a page imports the package's script from another site, or when its policy forbids workers. [Measurements](progress.md#use-the-renderer-from-typescript).

Every renderer has its own memory. Call `dispose()` when its page closes. Two on one page share their downloads.

## Limits

- **Browser only.** For a Windows game with Direct3D 12 use C++. A game in TypeScript does not become one.
- **No surface shaders of your own.** They need the Slang compiler, so write them in the [C++ starter](shaders.md).
- **No physics.** Add the library you like, such as Rapier.
- **Lights and cameras in a model are left out.** `model.notes` says what a file lost.
- **WebGPU only.** Without it `checkSupport` explains what to do and nothing draws.
- **An alpha.** Names can change between versions. The [changelog](../CHANGELOG.md) says what to do.

## When it fails

Every error is a `RaySynapseError` with a `code` and a sentence that says what to change.

| `code` | What happened | What to do |
|---|---|---|
| `unsupported` | No WebGPU, or no adapter for it | Call `checkSupport` first and show its steps |
| `option` | A name, type or number that the renderer does not take, or a camera offered twice in a frame | The message names it |
| `asset` | A model or picture that cannot be read | Export it again as the message says |
| `budget` | The scene is full | Unload something, or raise `budget` in `createRenderer` |
| `removed` | A copy, model or lamp that is gone | Check `alive` or `loaded` before you use it |
| `disposed` | The renderer was disposed | Make a new one. The same canvas works |
| `device-lost` | The browser took the graphics device away | Dispose the renderer and make a new one |
| `network` | A file did not arrive | Check its address. In Vite 5 to 7 [exclude the package](#set-up-your-bundler) |
| `internal` | A fault in the renderer | [Report it](https://github.com/georgevibing/raysynapse/issues) with the message |

Errors outside your own calls, such as a lost device, go to `onError`. An effect that the device cannot draw is reported there once, and the rest goes on drawing.

A sound that cannot play and a question about an action that is not there throw nothing, so the game goes on. `sounds.problems`, `player.problems` and the console name them once.
