# This game

A small WebGPU game in TypeScript. Metres, seconds, radians, linear colours, +Y up.

| File | What it holds |
| --- | --- |
| `src/main.ts` | The start, the hero, the camera and the loop |
| `src/look.ts` | Sun, sky, fog, exposure and colour of the picture. Eight looks to start from |
| `src/skies.ts` | Fifteen real skies with clouds and weather, from fair weather to a blizzard and a deep blue night. Not used yet |
| `src/scene.ts` | The place. Replace it with yours |
| `src/controls.ts` | Names of what the player can do, with keys, pad and fingers |
| `src/build.ts` | Make shapes in code: boxes, tubes, lathed forms, blobs, leaves, and `scatter` |
| `src/textures.ts`, `src/sky.ts` | Pictures made in code |
| `public/` | Files the page loads. `robot.glb` has the clips Idle, Walk and Turn |

`npm run dev` plays it. `npm run check` checks the types, walks for two seconds and takes pictures into `out/shots/`.
The calls of `build.ts` and `textures.ts` are in one table in `node_modules/raysynapse/docs/recipes.md`, so you need not read the files.
Delete what your game does not need.
