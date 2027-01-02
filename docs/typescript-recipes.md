# TypeScript recipes

Short answers to what games in the browser need most, each one played by a test. Every recipe has the `canvas` and the `renderer` of [the first steps](typescript.md#use-it). Lengths are in metres, colours in linear light and +Y is up. In your project `npx raysynapse docs <words>` finds them too.

## Make shapes and textures in code

`npx raysynapse new` gives a project two files for this, `src/build.ts` and `src/textures.ts`. In a project of your own copy them from `node_modules/raysynapse/template/src/`.

A `Build` collects parts, each with its own colour, and makes one model of them. That is one draw however many parts it has. `dress` puts a repeating texture on it.

```ts
import { Build, hex, mix } from './build';
import { dress, stone, wood } from './textures';

const hut = new Build();
hut.box([4, 2.4, 3], hex('#b9ab94')); // Stands on the ground, around the middle.
for (const side of [-1, 1]) hut.at({ at: [0, 2.85, side * 0.88], pitch: side * 0.62 }, () => hut.box([4.5, 0.12, 2.3], (x) => mix(hex('#6b3a2a'), hex('#8a4c34'), Math.sin(x * 9))));
hut.at({ at: [1.2, 2.6, 0] }, () => hut.lathe([[0.3, 0], [0.26, 1.6], [0.34, 1.65], [0.34, 1.8]], hex('#77706a'), 12));
renderer.spawn(await dress(hut.model(renderer, 'hut'), stone()), { position: [0, 0, -4] });

const fence = new Build();
for (let i = 0; i < 6; ++i) fence.at({ at: [i * 1.2 - 3, 0, 0], roll: Math.sin(i * 7) * 0.05 }, () => fence.box([0.1, 1, 0.1], hex('#8a6a48')));
for (const y of [0.4, 0.8]) fence.tube([[-3, y, 0], [0, y - 0.04, 0.02], [3, y, 0]], 0.035, hex('#8a6a48'));
renderer.spawn(await dress(fence.model(renderer, 'fence'), wood()), { position: [0, 0, 1] });
```

Every call, so that you need not read the files:

| `src/build.ts` | What it makes |
| --- | --- |
| `new Build(tile = 2)` | An empty collection. Its textures repeat after `tile` metres |
| `.box([w, h, d], paint, bevel?)` | A box that stands on its place, with soft edges |
| `.lathe([[radius, height], …], paint, sides = 24)` | A line turned around the vertical axis: pots, columns, domes, cones |
| `.tube([[x, y, z], …], radius, paint, sides = 8)` | A bar along points. One radius, or one for each point |
| `.blob(radius, paint, { rough = 0.2, seed = 0, detail = 14 })` | A stone, a bush, a cloud, a body. The radius is one number or three |
| `.leaves(radius, count, size, paint, seed = 1)` | A crown of single leaves. Leave `doubleSided` off, both sides are there already |
| `.sheet(columns, rows, (u, v) => [x, y, z], paint)` | Any surface: ground, water, cloth, sails |
| `.card([a, b, c, d], normal, paint)` | One flat piece with four corners and the light of `normal` on both sides |
| `.at({ at, yaw, pitch, roll, scale }, () => …)` | Everything made inside stands there. Can be nested |
| `.model(renderer, name, material?)` | The finished model, for `spawn` |
| `hex('#b9ab94', times = 1)`, `mix(a, b, share)` | Linear colours |
| `random(seed)`, `bumps(x, y, z)`, `scatter({ count, radius, gap, seed, keep })` | The same numbers in every run |

`paint` is a colour, or a function of the place `(x, y, z)` that gives one. Colours go from 0 to 1.

| `src/textures.ts` | What it makes |
| --- | --- |
| `ground()`, `stone()`, `wood()` | Colour, normal and surface maps of 512 pixels |
| `bake(size, metres, (i, x, y) => ({ height, shade, roughness, metal }))` | Your own, from a height in metres and a shade for each pixel |
| `noise(size, cells, seed)`, `step(from, to, value)` | What `bake` functions are made of. `noise(…)[i]` is 0 to 1 and repeats |
| `await dress(model, maps, material?)` | Puts them on a model |

## Place many copies

Make a model once and `spawn` it. Copies share their triangles, so a thousand cost little. `scatter` keeps them apart and gives each its own turn and size.

```ts
import { Build, hex, scatter } from './build';

const rock = new Build().blob([0.6, 0.4, 0.5], hex('#7d7a74'), { seed: 3 }).model(renderer, 'rock');
for (const { x, z, yaw, size } of scatter({ count: 200, radius: 40, gap: 1.5, keep: (x, z) => Math.hypot(x, z) > 6 })) {
  const one = renderer.spawn(rock, { position: [x, -0.08 * size, z], scale: size }); // Sunk a little, so it does not float.
  one.rotation.setAxisAngle([0, 1, 0], yaw);
}
```

Merge what never moves apart, such as the grass of one square of a meadow, into one `Build`. Keep a model below about 30 m, so that what is out of view is not drawn.

## Make signs, windows and screens glow

`base` and `tint` stop at 1. Light that a surface gives off is `emissive`, which goes far above. `bloom` makes it shine, and a lamp beside it lights the wall.

```ts
const board = new OffscreenCanvas(1024, 256), pen = board.getContext('2d')!;
pen.font = '700 170px system-ui, sans-serif';
pen.textAlign = 'center';
pen.fillStyle = '#fff';
pen.fillText('NOODLES', 512, 190, 980);

// The cutoff leaves only the letters.
const sign = renderer.createShape('plane', { width: 2.4, height: 0.6, name: 'neon sign', material: { emissive: [9, 1.1, 2.4], cutoff: 0.5, doubleSided: true } });
await sign.setTexture(sign.materials[0]!, board);
const neon = renderer.spawn(sign, { position: [0, 2.6, -1.9] });
renderer.addLight({ position: [0, 2.5, -1.5], intensity: [5, 0.7, 1.4], range: 6, radius: 0.3 });
renderer.effects.finish.bloom = 0.14;
neon.glow = [0.5, 0, 0.1]; // More light for this copy alone, for example while it flickers.
```

For a picture on a screen use `unlit: true` and `setTexture` with an image, a canvas or a video.

## Show the beam of a lamp

For a lighthouse, a torch, a headlight or a stage. A cone looks solid, because its edge is as bright as its middle. This flat strip fades to every side and always turns towards the camera.

```ts
const lamp = { from: [0, 3, -1], to: [5, 0.4, 1], near: 0.12, far: 1.5, colour: [1, 0.8, 0.5], strength: 0.55 };
const columns = 16, rows = 24, places = new Float32Array((columns + 1) * (rows + 1) * 3), colours: number[] = [], indices: number[] = [];
for (let row = 0; row <= rows; ++row) for (let column = 0; column <= columns; ++column) {
  const across = (column / columns) * 2 - 1, along = row / rows, here = row * (columns + 1) + column;
  colours.push(...lamp.colour, lamp.strength * (1 - across ** 2) ** 2 * (1 - along) ** 1.5);
  if (row < rows && column < columns) indices.push(here, here + 1, here + columns + 1, here + 1, here + columns + 2, here + columns + 1);
}
const aim = (): Float32Array => {
  const { from, to, near, far } = lamp, eye = renderer.camera.position.toArray(), way = to.map((value, i) => value - from[i]!), look = eye.map((value, i) => value - from[i]!);
  const side = [way[1]! * look[2]! - way[2]! * look[1]!, way[2]! * look[0]! - way[0]! * look[2]!, way[0]! * look[1]! - way[1]! * look[0]!], length = Math.hypot(...side) || 1;
  for (let i = 0; i < places.length; ++i) {
    const vertex = Math.floor(i / 3), along = Math.floor(vertex / (columns + 1)) / rows, across = ((vertex % (columns + 1)) / columns) * 2 - 1;
    places[i] = from[i % 3]! + way[i % 3]! * along + (side[i % 3]! / length) * across * (near + (far - near) * along);
  }
  return places;
};
const beam = renderer.createMesh({ name: 'beam', positions: aim(), colours, indices, material: { unlit: true, blend: true, doubleSided: true } });
renderer.spawn(beam, { pickable: false });
renderer.addLight({ position: [0, 3, -1], direction: [5, -2.6, 2], intensity: [60, 48, 30], range: 12, outer: 0.28, inner: 0.1 });
renderer.start(() => beam.reshape(aim())); // Change lamp.to to turn it.
```

Two or three beams at `strength` 0.3 to 0.6 look like light in haze. More looks like plastic. In [fog](fog.md) every lamp draws its own beam, at a higher cost.

## Wet ground, puddles and mirrors

Water makes a surface darker and smoother. A reflection plane mirrors the scene on it, sharp where the roughness is low.

```ts
import { bake, dress, noise, step } from './textures';

const size = 512, pools = noise(size, 3, 7, 5), grain = noise(size, 96, 8, 2);
const asphalt = bake(size, 6, (i) => {
  const dry = step(0.44, 0.56, pools[i]!); // 0 in a puddle.
  return { height: dry * (0.01 + grain[i]! * 0.012), shade: 0.35 + dry * 0.65 * (0.6 + 0.4 * grain[i]!), roughness: 0.03 + dry * 0.5 };
});
const street = await dress(renderer.createMesh({
  name: 'street', positions: [-12, 0, 12, 12, 0, 12, 12, 0, -12, -12, 0, -12], uvs: [0, 0, 4, 0, 4, 4, 0, 4], indices: [0, 1, 2, 0, 2, 3],
  material: { base: [0.09, 0.09, 0.1, 1] },
}), asphalt);
renderer.spawn(street);
await renderer.setReflectionPlanes([{ center: [0, 0.002, 0], halfExtent: [12, 12], maxRoughness: 0.4 }]);
```

`renderer.stats.reflections?.technique` says what draws. It is `screen` at the level `low` and with `effects.screenReflections.quality = 'low'`. Then only what the picture already shows is mirrored.

With a mirror in view `renderer.stats.temporal?.technique` is `stock`. Edges are still smoothed over time, a little coarser than without one, so that moving reflections stay sharp. For finer edges start with `pipeline: { sceneSamples: 4 }`. It costs a lot, and it stays for as long as the renderer lives.

## Glass, car paint, cloth and skin

```ts
const materials = {
  glass: { base: [1, 1, 1, 1], roughness: 0.03, lobes: { transmission: 1, thickness: 0.4, attenuationColour: [0.7, 0.9, 0.85], attenuationDistance: 1 } },
  'car paint': { base: [0.5, 0.02, 0.03, 1], roughness: 0.35, metallic: 0.6, coat: 1, lobes: { coatRoughness: 0.04 } },
  'brushed steel': { base: [0.62, 0.62, 0.64, 1], roughness: 0.35, metallic: 1, lobes: { anisotropy: 0.7 } },
  gold: { base: [1, 0.77, 0.34, 1], roughness: 0.22, metallic: 1 },
  velvet: { base: [0.12, 0.02, 0.05, 1], roughness: 0.9, lobes: { sheenColour: [0.6, 0.2, 0.3], sheenRoughness: 0.35 } },
  skin: { base: [0.72, 0.45, 0.35, 1], roughness: 0.45, lobes: { scatter: 0.8, scatterDistance: [0.006, 0.0025, 0.0012] } },
} as const;
Object.entries(materials).forEach(([name, material], i) => {
  renderer.spawn(renderer.createShape('sphere', { name, radius: 0.4, segments: 64, material }), { position: [(i - 2.5) * 0.95, 0.4, 0] });
});
```

Metal is only as good as what it reflects, so give it a sky with light and dark in it. [Glass, cloth and car paint](surfaces.md) and [skin](skin.md) say what each number does.

## Water that shows its ground

A lake that moves, gets darker with depth and foams at its shore. Save this as `src/shaders/water.slang`:

```hlsl
// parameters: x = seconds, y = metres that light gets through the water
float waves(float2 at, float t) { return .06 * sin(at.x * .9 + t * 1.4) + .04 * sin(at.y * 1.4 - t * 1.9); }
void materialVertex(MaterialVertexInput i, inout MaterialVertex v) { v.position.z += waves(i.origin.xz + i.position.xy * float2(1, -1), i.parameters.x); }

void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float t = i.parameters.x;
    float2 at = i.position.xz, way = float2(.8, .6), slope = float2(.054 * cos(at.x * .9 + t * 1.4), .056 * cos(at.y * 1.4 - t * 1.9));
    for (float k = 2.6; k < 28; k *= 1.6) { // Ripples that only bend the light, each finer than the last.
        slope += .03 * way * cos(dot(at, way) * k - t * sqrt(9.8 * k));
        way = float2(-.74 * way.x - .67 * way.y, .67 * way.x - .74 * way.y);
    }
    Behind below = behind();
    float3 look = normalize(below.position - i.position), up = normalize(float3(-slope.x, 1, -slope.y));
    s.normal = normalize(up - look * max(0, dot(up, look) - .6 * look.y)); // Far off, no ripple mirrors the ground.
    float foam = saturate(1.3 - below.depth / .05);
    s.color = lerp(float3(.01, .05, .055) * (1 - exp(-below.distance / i.parameters.y)), .7, foam);
    s.roughness = lerp(.06, .7, foam);
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) {
    Behind seen = behindAlong(refract(-view, s.normal, 1 / 1.33), 2 * i.parameters.y);
    float3 through = exp(-seen.distance / i.parameters.y * float3(2.6, .8, .6)); // Red goes first.
    float mirrored = pow(1 - saturate(dot(s.normal, view)), 5), foam = saturate(s.roughness / .7 - .1);
    return lit + seen.color * through * (1 - mirrored) * (1 - foam);
}
```

Compile it with `npx raysynapse shaders`, give `createRenderer` the option `shaders: './shaders.json'`, and lay it over your ground:

```ts
const water = renderer.createShape('plane', { name: 'water', width: 16, height: 10, segments: 120, material: { base: [0, 0, 0, 1], blend: true, shader: 'water', displacement: 0.12 } });
renderer.spawn(water, { position: [0, 0.6, -4], rotation: [-Math.SQRT1_2, 0, 0, Math.SQRT1_2] });
for (let i = 0; i < 9; ++i) renderer.spawn(renderer.createShape('sphere', { name: `stone ${i}`, radius: 0.35 + (i % 3) * 0.2, segments: 32, material: { base: [0.35, 0.32, 0.28, 1], roughness: 0.8 } }), { position: [i * 1.7 - 7, 0.15 + (i % 2) * 0.2, -2 - (i % 4)] });
renderer.start((seconds, time) => { water.material().parameters = [time, 2.5, 0, 0]; });
```

Without `blend` the lake throws a shadow on its own ground. Black water has nothing solid below it. [The scene behind a surface](shaders.md#look-behind-the-surface) lists what a shader can ask.

## Dissolve, scan and shimmer

One shader for a thing that burns away, with a glowing edge. Each copy has its own numbers, so one enemy goes and the others stay. Save it as `src/shaders/dissolve.slang`:

```hlsl
// parameters: x = 0 whole to 1 gone, y = grains a metre, z = glow of the edge
float grain(float3 p) { p = frac(p * .1031); p += dot(p, p.zyx + 31.32); return frac((p.x + p.y) * p.z); }
float cloud(float3 p) {
    float3 c = floor(p), f = frac(p), w = f * f * (3 - 2 * f);
    float4 a = lerp(float4(grain(c), grain(c + float3(1, 0, 0)), grain(c + float3(0, 1, 0)), grain(c + float3(1, 1, 0))),
                    float4(grain(c + float3(0, 0, 1)), grain(c + float3(1, 0, 1)), grain(c + float3(0, 1, 1)), grain(c + 1)), w.z);
    float2 b = lerp(a.xz, a.yw, w.x);
    return lerp(b.x, b.y, w.y);
}
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    if (i.parameters.x <= 0) return;
    float left = cloud(i.local * i.parameters.y) * .7 + cloud(i.local * i.parameters.y * 2.7) * .3 - i.parameters.x * 1.05;
    if (left < 0) discard; // Its shadow gets the same holes.
    s.emissive += float3(1, .32, .06) * (i.parameters.z * (1 - smoothstep(0, .06, left)));
}
float3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }
```

```ts
const crate = renderer.createShape('box', { name: 'crate', size: [1, 1, 1], material: { base: [0.5, 0.36, 0.2, 1], roughness: 0.7, shader: 'dissolve', parameters: [0, 7, 30, 0] } });
const crates = [-1.6, 0, 1.6].map((x) => renderer.spawn(crate, { position: [x, 0.5, 0] }));
renderer.start((seconds, time) => {
  crates[1]!.parameters = [0.45 - 0.45 * Math.cos(time), 7, 30, 0]; // This copy alone comes and goes. At 1 nothing is left of it.
});
```

For a scanner or a shield start from the same file: `frac(i.position.y * 4 - i.parameters.x)` makes lines that climb, and `pow(1 - saturate(dot(s.normal, view)), 3)` in `materialColor` makes the rim shine. The [shader guide](shaders.md#what-the-functions-receive) lists what you can read and change.

## See through the player's eyes

```ts
import { createDevices, cross } from 'raysynapse/input';

const devices = await createDevices({ canvas }), player = devices.actions({
  walk: { type: 'stick', bindings: [cross('KeyW', 'KeyA', 'KeyS', 'KeyD'), 'Pad.leftStick', 'Touch.stick'] },
  look: { type: 'look', bindings: ['Mouse.move', 'Pad.rightStick', 'Touch.look'] },
});
canvas.addEventListener('click', () => devices.capture(true)); // Escape lets the mouse go. Show your menu then.
let yaw = 0, pitch = 0, x = 0, z = 6;
renderer.camera.fov = 1.1;

renderer.start((seconds) => {
  devices.poll();
  player.update();
  const [turn, tilt] = player.look('look'), [right, forward] = player.stick('walk'), metres = 4 * seconds;
  yaw += turn;
  pitch = Math.max(-1.5, Math.min(1.5, pitch + tilt));
  x += (right * Math.cos(yaw) + forward * Math.sin(yaw)) * metres;
  z += (right * Math.sin(yaw) - forward * Math.cos(yaw)) * metres;
  renderer.camera.position = [x, 1.65, z];
  renderer.camera.direction = [Math.sin(yaw) * Math.cos(pitch), Math.sin(pitch), -Math.cos(yaw) * Math.cos(pitch)];
});
```

With walls use `world.character` of `raysynapse/physics` and put the camera at its position, 1.65 m up.

## Click, highlight and collect things

```ts
import type { SceneObject } from 'raysynapse';

const gem = renderer.createShape('octahedron', { name: 'gem', radius: 0.25, material: { base: [0.1, 0.6, 0.35, 1], emissive: [0.05, 0.5, 0.25], roughness: 0.15 } }), gems = new Set<SceneObject>();
for (let i = 0; i < 5; ++i) gems.add(renderer.spawn(gem, { position: [i - 2, 1, 0], scale: [0.7, 1, 0.7] }));

renderer.effects.outlines = [{ line: [1, 0.85, 0.3, 1], hiddenLine: [1, 0.85, 0.3, 0.35], width: 3 }];
let under: SceneObject | null = null;
canvas.addEventListener('pointermove', (event) => {
  if (under?.alive) under.outline = 0;
  const object = renderer.pick(event)?.object ?? null;
  under = object && gems.has(object) ? object : null;
  if (under) under.outline = 1; // The first entry of the list above.
});
canvas.addEventListener('click', () => { if (under && gems.delete(under)) under.remove(), under = null; });

const me = { x: 0, y: 1, z: 3 };
renderer.start((seconds, time) => {
  for (const one of gems) {
    one.rotation.setAxisAngle([0, 1, 0], time * 2);
    const { x, y, z } = one.position;
    if (Math.hypot(x - me.x, y - me.y, z - me.z) < 0.6) gems.delete(one), one.remove(); // Walked into it.
  }
});
```

Set `pickable: false` on grass and other things that a click should go through.

## Put words, menus and labels over the picture

Use HTML. It is sharp, it takes your fonts and a screen reader can read it.

```ts
const hud = Object.assign(document.createElement('div'), { textContent: 'Coins 0' }), label = Object.assign(document.createElement('div'), { textContent: 'Old mill' });
hud.style.cssText = 'position:fixed;left:24px;top:20px;font:600 20px system-ui;color:#fff;text-shadow:0 1px 4px #000;pointer-events:none';
label.style.cssText = 'position:fixed;left:0;top:0;font:14px system-ui;color:#fff;pointer-events:none';
document.body.append(hud, label);

let paused = false;
renderer.start((seconds) => {
  const step = paused ? 0 : seconds; // Give this to your game. The picture goes on behind the menu.
  hud.textContent = `Coins ${Math.floor(step)}`;
  const at = renderer.project([0, 3, -4]);
  label.hidden = !at?.inside;
  if (at) label.style.transform = `translate(${at.x}px, ${at.y}px) translate(-50%, -100%)`;
});
addEventListener('keydown', ({ code }) => { if (code === 'Escape') paused = !paused; });
```

## Make sounds in code

`load` takes the bytes of a WAV file, and a WAV file is a short header and numbers.

```ts
import { createSounds } from 'raysynapse/sound';

/** `wave` gives the sound at a time in seconds, from -1 to 1. */
function wav(seconds: number, wave: (time: number) => number, rate = 44100): ArrayBuffer {
  const count = Math.floor(seconds * rate), bytes = new DataView(new ArrayBuffer(44 + count * 2)), text = (at: number, word: string) => [...word].forEach((letter, i) => bytes.setUint8(at + i, letter.charCodeAt(0)));
  text(0, 'RIFF'), bytes.setUint32(4, 36 + count * 2, true), text(8, 'WAVEfmt '), bytes.setUint32(16, 16, true), bytes.setUint16(20, 1, true), bytes.setUint16(22, 1, true);
  bytes.setUint32(24, rate, true), bytes.setUint32(28, rate * 2, true), bytes.setUint16(32, 2, true), bytes.setUint16(34, 16, true), text(36, 'data'), bytes.setUint32(40, count * 2, true);
  for (let i = 0; i < count; ++i) bytes.setInt16(44 + i * 2, Math.max(-1, Math.min(1, wave(i / rate))) * 32767, true);
  return bytes.buffer as ArrayBuffer;
}

const sounds = await createSounds(), fade = (time: number, length: number) => Math.exp((-5 * time) / length);
await sounds.load('coin', wav(0.5, (t) => Math.sin(t * Math.PI * 2 * (t < 0.07 ? 988 : 1319)) * 0.4 * fade(t, 0.5)));
await sounds.load('step', wav(0.12, (t) => (Math.random() * 2 - 1) * 0.3 * fade(t, 0.08)));
sounds.play('coin'); // Heard after the first click or key.
renderer.start((seconds) => sounds.update(seconds));
```

Recorded sounds are better for wind, water and voices.

## Say a line to the player

She turns to the player, says the line, and smiles when it is over. The words are shown as long as they are heard.

```ts
import { createSounds, groups } from 'raysynapse/sound';

const sounds = await createSounds(), speaker = renderer.spawn(await renderer.load('/speaker.glb'));
await sounds.load('welcome', '/sounds/welcome.mp3');
speaker.play('Idle');
const words = document.body.appendChild(Object.assign(document.createElement('p'), { style: 'position:fixed;bottom:8%;width:100%;text-align:center;color:white' }));

const voice = sounds.play('welcome', { at: speaker.position, group: groups.speech });
let smiled = false;
renderer.start((seconds) => {
  const face = speaker.face, speaks = sounds.playing(voice);
  words.textContent = speaks ? 'Welcome! The gate is open today.' : '';
  face.look(renderer.camera.position).mouth(sounds.mouth(voice));
  if (!speaks && !smiled) smiled = true, face.set('mouthSmile', 0.6, 0.5);
  sounds.listen(renderer.camera), sounds.update(seconds);
});
```

A clean recording without music gives the best lips. Mix music in the game instead.

## Shake, freeze and flash on a hit

```ts
const { cameras } = renderer, target = renderer.spawn(renderer.createShape('box', { material: { base: [0.6, 0.2, 0.15, 1] } }), { position: [0, 0.5, 0] });
let slow = 0, flash = 0;
const hit = (): void => { slow = 0.07; flash = 1; cameras.shake(0.35); };
addEventListener('keydown', ({ code }) => { if (code === 'KeyF') hit(); });

renderer.start((seconds) => {
  const step = (slow -= seconds) > 0 ? 0 : seconds; // The game stands still for a moment, the camera does not.
  target.rotation.setAxisAngle([0, 1, 0], performance.now() / 1000);
  flash = Math.max(0, flash - seconds * 6);
  target.glow = [flash * 3, flash * 2.4, flash * 2];
  cameras.offer('view', cameras.look([3, 2, 5], [0, 0.5, 0]));
  cameras.step(seconds);
  void step;
});
hit();
```

## Find what makes a frame slow

`npx raysynapse shot --profile` lists the longest passes. The usual causes, first the most common:

1. **Too many pixels.** `'auto'` lowers the resolution and the level by itself. Test with `quality: 'medium'` too.
2. **Many lamps with a large `range`.** Give each lamp the smallest one that looks right.
3. **Thousands of separate models.** Merge what never moves, and `spawn` one model many times.
4. **Fog.** `pipeline: { fogTile: 16 }` makes its grid coarser.
5. **Your own code.** `renderer.profiler.measure('Enemies', () => …)` puts it in the same list.

```ts
renderer.profiler.start();
setTimeout(() => {
  const report = renderer.profiler.report();
  if (report) console.log(report.limit, report.medianMs, report.graphics.slice(0, 5).map(({ name, ms }) => `${name} ${ms.toFixed(1)}`));
}, 3000);
```
