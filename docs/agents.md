# Build with an AI agent

Your coding agent can build the game, play it, look at the picture and fix what is wrong, without your help. Every project comes with short notes for agents, guides they can search offline, and one command that plays the game and reports what it sees. It works with Claude Code, Codex, Gemini CLI, Cursor and others.

## Use it

### In TypeScript, for the browser

```sh
npx raysynapse new my-game
cd my-game
npm install
```

Open your agent in that folder and say what you want. The new game already has a sky, light, ground, trees, a hero, a camera and controls, so the agent changes something that works. It needs no compiler and no browser tools.

In a project that you have, `npx raysynapse init` adds a few lines to its `AGENTS.md` that lead agents to the guides.

| Command | What the agent gets |
| --- | --- |
| `npx raysynapse docs glowing sign` | The best piece of the guides, the recipes or the settings, for the installed version |
| `npx raysynapse shot start hold:w:2 walked top` | The game played without a window. Pictures, errors with file and line, and a list of what floats, sinks or is too dark |
| `npx raysynapse shaders` | Your own [surface shaders](shaders.md#use-it-in-typescript) compiled for the page. A mistake comes with file, line and column |
| `npx raysynapse model robot.glb` | Size, clips, joints and materials of a model, and a picture of it beside a person |

### In C++, for Windows and the browser

```sh
./dev new ../my-game
cd ../my-game
```

| Command | What the agent gets |
| --- | --- |
| `./dev check --json` | A build, 60 frames of play, a picture, the state of the scene, and each problem with its fix |
| `./dev shot --input script.json --json` | A scripted walk through the game, with a picture and a state file for each stop |
| `./dev docs load-a-level` | A recipe that compiles, or the lines of the API that hold a name |
| `./dev measure --against before --json` | Whether a change made the game slower |
| `./dev doctor --json` | Which tools are missing and how to get them |

[Command output and input scripts](agent-json.md) has every field.

### Ask for what you want to see

Name the place, the time of day, the weather and the feeling. "A fishing harbour after rain, low sun, calm" gives a better first picture than "a harbour". Agents that read [Make it look good](look.md) choose one main light and one mood, look at their own picture and repair the worst thing first. If the first result is plain, say so. Asking for a second look costs little.

Keep your own rules below the marked part of `AGENTS.md`. An update changes only the marked part. `CLAUDE.md` points to the same file.

### Read these guides from an agent

[llms.txt](https://raysynapse.com/llms.txt) lists every guide, and each page has a Markdown copy: put `index.md` behind its address. [llms-full.txt](https://raysynapse.com/llms-full.txt) has the whole C++ API and all recipes in one file.

## Cost

Nothing of this is in the game that you ship. The notes for agents are about 800 words in TypeScript and 1,100 in C++, and an answer of `docs` is at most a page, so little of the agent's memory goes to them. `shot` takes about five seconds on a laptop, plus the time to load your game.

## Limits

- **A graphics card is needed** to play the game. In a container without one, building, importing, `docs` and the compiler checks work. See [the parked work](roadmap.md#parked-issues).
- **WebGPU only.** `shot` starts an installed Chrome, Edge, Brave or Chromium. `./dev check --web` needs Playwright's Chromium.
- **Numbers do not see beauty.** The checks find black pictures, lost contrast and things that float. Whether the picture is good, you or the agent has to see.
- **Agents remember old versions.** The package is an alpha and names change. The notes tell agents to trust the installed guides.
- **Windows pictures need Windows.** On Linux an agent can also check [native Vulkan](../examples/vulkan/README.md#desktop). Record hardware and software runs separately.

## When it fails

| What you see | What to do |
| --- | --- |
| The agent invents functions | Run `npx raysynapse init`, or check that `AGENTS.md` still has the marked part |
| `No browser was found` | Install Chrome, or name one in `RAYSYNAPSE_BROWSER` |
| `This took longer than 60 s` | Another program uses the graphics card, or the game loads long. Add `--timeout 180` |
| `RS-RUN-SOFTWARE-ADAPTER` | The computer has no graphics card that WebGPU can use |
| `RS-CLI-BUSY` | Another command still works in this project. Wait for it |
| `RS-RUN-WEBGPU-UNAVAILABLE` | The answer has the steps for this browser |
| Any other `RS-` code | [Error codes](errors.md) says what each one means |
