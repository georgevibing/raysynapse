# Contributing to RaySynapse

You can help without a GPU. Try a [first build](docs/build.md#run-the-portable-no-gpu-check), fix a confusing step in a guide or narrow down a bug in the [issue tracker](https://github.com/georgevibing/raysynapse/issues). Please follow our [code of conduct](CODE_OF_CONDUCT.md).

## What makes a good renderer change?

Start with the game action that should look better or become easier. A useful report might show a character losing a shadow when a camera cuts, or a model that loads in the viewer and fails in a game. Include the input, the smallest replay, the expected result and the first frame where it goes wrong.

For an API change, show the call in a game loop, name the owner of the data and demonstrate what happens after a failed edit. Prefer one simple path with an explicit way to take control of cost. The [API guide](docs/game-api.md) lists the available paths. Check the [current priorities](docs/roadmap.md#work-order) before starting a large change and use the [review checklist](AGENTS.md#keep-one-way-to-start).

## Get help or share an idea

- **Need help?** [Search the guides](https://georgevibing.github.io/raysynapse/docs/) or [ask a question](https://github.com/georgevibing/raysynapse/issues/new). Tell us what you tried and where you got stuck.
- **Found a bug?** [Send a bug report](https://github.com/georgevibing/raysynapse/issues/new?template=bug.yml). For a rendering issue, the built-in [viewer model](examples/model-viewer/README.md) or a [flight](examples/worlds/README.md) with a timeline position makes a useful test case.
- **Have a feature in mind?** [Describe your use case](https://github.com/georgevibing/raysynapse/issues/new?template=feature.yml) before starting a large change, especially one affecting public APIs, shader bindings or pack formats.
- **Suspect a vulnerability?** [Report it privately](SECURITY.md). Keep sensitive details out of public issues and pull requests.

## Open a pull request

Fork the repository, create a branch from `main` and keep the change focused. A small documentation fix can go straight to a pull request.

1. For a behavior change, update the affected guide, runnable example and test together. Explain how to try it, what to expect, limits and how to undo it.
2. Keep `engine/` usable on its own with GLM as the only dependency of `engine::render`. Keep optional modules off by default. Put application logic in the host or example.
3. Keep builds under `out/`. Remove credentials and private data from logs and captures. Share only material you can publish. Pin new dependencies by hash and record third-party dependencies and assets in [NOTICES.md](NOTICES.md).
4. Open the pull request against `main`. Link any related issue, describe the result and list checks you ran or could not run. Contributions use the [MIT license](LICENSE).

## Check your change

Run commands from the repository root. See the [build guide](docs/build.md#run-the-portable-no-gpu-check) for prerequisites and commands without GNU Make.

For a quick check with Node 24, run `pnpm lint` or `node tools/lint.mjs`. No package install is required. The command checks JavaScript syntax, local Markdown file links and release metadata, including the version on tag builds. It checks tracked files in a checkout and scans the sources directly in an extracted ZIP. Expect file and link counts followed by passing release tests. Fix any reported path or syntax error and rerun the command.

| Change | What to check |
| --- | --- |
| Code or examples | Run `make check` for the CPU core, first frame and viewer tests. Look for `Opaque draws: 1`. |
| Assets, animation or materials | Also run `make portable` for the optional CPU modules. |
| Guides or site | Follow [site setup](website/README.md), run `make site` and preview the page with `make docs`. |
| Rendering | Build the [viewer](examples/model-viewer/README.md) from the `make start` menu for Windows or WebGPU. For a custom flight shader, use `make docs`. |

For visual changes, compare the same view in motion before and after the change. Include the backend, GPU, quality setting and any experimental options. Identify custom shaders and use actual renderer captures. If you lack the hardware, describe the check another contributor can run. A technique may need hardware that one backend or a weaker device lacks. Land it with a fallback that runs on both, as [build once, run everywhere, scale up](AGENTS.md#build-once-run-everywhere-scale-up) describes.
