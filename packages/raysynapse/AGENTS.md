# RaySynapse for AI agents

You are reading the notes of the installed version. The package is young and changes often, so trust these files over what you remember.
It draws with WebGPU only. Every option is typed, and an error says what to change.

## Work in this loop

1. `npx raysynapse new my-game` writes a small game that already looks good: light, sky, ground, trees, a hero, a camera and controls. In a project with a `package.json` use `new .`. Change it instead of starting from nothing.
2. Read `docs/look.md` once before you design a scene. It is one page.
3. Ask before you guess: `npx raysynapse docs <words>`, for example `docs glowing sign`, `docs Exposure` or `docs renderer.addLight`. It prints a short answer with code. Without words it lists everything.
4. `npx raysynapse shot start hold:w:2 walked corner` plays the page without a window and takes pictures. It prints errors with your file and line, the size and place of everything, and what floats, sinks or is too dark. You need no browser tools of your own.
5. Look at the pictures. Name the worst thing, fix it, take the same picture again. Do this at least twice before you call it done.

`npx raysynapse model <file>` says how large a model is, which clips it has and shows it. `npx raysynapse help` lists every step, such as `press:space`, `drag:200,0`, `until:code` and `eval:code`. In `eval` and `until` the name `renderer` is there. Count time with the `seconds` that `renderer.start` hands you. Timers and `Date.now` do not follow the steps of `shot`.

## What you cannot guess

- **Units.** Metres, seconds, radians. +Y is up. A model faces +Z, and a camera at rest looks to -Z.
- **Colours are linear light.** `[0.5, 0.5, 0.5]` looks brighter than `#808080`. `base`, `tint` and vertex colours stop at 1. For something that shines set `emissive` in the material or `glow` on a copy, up to thousands.
- **Set fields directly.** `renderer.effects.fog.extinction = 0.01` counts from the next frame. There is no `update()` to call.
- **`renderer.start(callback)` draws by itself** after your callback. Do not call `render` too.
- **The level changes what draws.** `quality: 'auto'` picks `low`, `medium` or `high`. When frames are slow it lowers the resolution, then the level. Bounce light draws from `medium`, mirrors on flat ground only at `high`, whatever you set. `shot` keeps the level that `'auto'` picks for this computer. Look at `--quality low` once too, for players with less.
- **Textures share 512 MB.** One picture of 1024 x 1024 takes 6 MB, and a `dress` has three. The same picture on many models counts once. Draw signs into one large canvas, or make small ones small.
- **The exposure adapts** and evens out brightness, at every level. To make the whole picture brighter use `effects.exposure.compensation`, in steps of the camera dial. More lamps only change the balance.
- **`setSky`, `load`, `setTexture` and the `create…` functions return promises.** Load at the start, not in the frame.
- **Physics, sound, input, animation graphs, particles, pathfinding and saves** are separate imports, such as `raysynapse/physics`. Use them before you write your own.
- **Looks that no setting gives** are surface shaders: water, a dissolve, a shield, a flag in the wind. Write `src/shaders/name.slang` in Slang, which reads like HLSL. Run `npx raysynapse shaders`, load the file with `createRenderer({ shaders: './shaders.json' })` and set `shader: 'name'` on a material. `shot` compiles changed ones again by itself. Start from `docs water` or `docs dissolve`.
- **Not in this package:** WebGL, passes over the whole picture and a second view. Words and menus are HTML over the canvas.

## Files

| Path | What it holds |
| --- | --- |
| `docs/guide.md` | How to use every part, with code, and what each level draws |
| `docs/recipes.md` | A table of every call that makes shapes and textures, then glowing signs, soft beams, wet streets, water, a dissolve, first person, picking, sounds from code and more |
| `docs/shaders.md` | Your own surfaces: what the functions of a shader get and may change, looking behind a surface, moving vertices |
| `docs/look.md` | How to make it look good, and which look to start from |
| `docs/settings/*.md` | Every setting and method in one line each, with defaults. They say what `dist/*.d.ts` says in a third of the length |
| `template/src/*.ts` | The starter. `scene.ts` and `main.ts` show how it goes together. You need not read `build.ts`, `textures.ts` and `sky.ts`: the recipes list their calls |

`npx raysynapse init` adds a pointer to these notes to the `AGENTS.md` of a project.
