# raysynapse

Real-time 3D in the browser with WebGPU, for TypeScript and JavaScript. Animated models from glTF, FBX, USD and other files, soft sun shadows, many lamps, reflections, fog, bloom and automatic quality, with every option typed. It is the [RaySynapse](https://raysynapse.com/) renderer, compiled from C++ to WebAssembly.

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

## With an AI agent, or to start quickly

```sh
npx raysynapse new my-game        # A small game to change: light, sky, trees, a hero, a camera and controls
npx raysynapse docs glowing sign  # Guides, recipes and every setting of this version, offline
npx raysynapse shot               # Plays the page without a window, takes pictures and names what is wrong
npx raysynapse shaders            # Compiles your own surface shaders, such as water or a dissolve
npx raysynapse init               # Tells the agents of a project about all this, in its AGENTS.md
```

Agents: read [AGENTS.md](AGENTS.md) first. It is short and has the units, the rules and the way to work.

[Guide](https://raysynapse.com/docs/typescript/) · [Every type](https://raysynapse.com/docs/typescript-api/) · [Example](https://github.com/georgevibing/raysynapse/tree/main/examples/typescript) · [Changelog](https://github.com/georgevibing/raysynapse/blob/main/CHANGELOG.md)

## Good to know

- **WebGPU only.** `checkSupport` tells a player without it what to do. There is no WebGL version.
- **Bundlers.** Vite 8, webpack 5 and Next.js need no settings. In Vite 5 to 7 add `optimizeDeps: { exclude: ['raysynapse'] }`.
- **Size.** A first visit downloads about 0.7 MB, compressed. The first model brings the importer, 0.1 MB more.
- **Sound is optional.** `createSounds` from `raysynapse/sound` plays effects, music and speech with places, echo and mixing. It adds 0.2 MB when you use it.
- **Input is optional.** `createDevices` from `raysynapse/input` turns keyboard, mouse, gamepads and touch into the actions of your game. Players can choose their controls. It adds 0.1 MB when you use it.
- **Saves are optional.** `openSaves` and `openSettings` from `raysynapse/save` keep how far a player came and what they chose. They add 0.1 MB when you use them.
- **Pathfinding is optional.** `createMap` from `raysynapse/navigation` finds the way for hundreds of people at once, around walls, crates and each other. It adds 0.2 MB when you use it.
- **Physics is optional.** `createWorld` from `raysynapse/physics` has bodies, joints, characters that walk and fall, vehicles, water and walls that break. It adds 0.4 MB when you use it.
- **An animation graph is optional.** `createGraph` from `raysynapse/animation` blends clips by speed, tells of footsteps and lets hands and heads reach. It adds 0.1 MB when you use it.
- **Particles are optional.** `createParticles` from `raysynapse/particles` makes rain, smoke, sparks, trails and bullet holes. It adds 0.1 MB when you use it.
- **You bring the rest.** The rules, menus and words of your game are yours.
- **An alpha.** Names can change between versions, and the changelog says what to do.

## Licence

[MIT](https://github.com/georgevibing/raysynapse/blob/main/LICENSE). [NOTICES.md](NOTICES.md) names the libraries inside and `licenses/` holds their texts.
