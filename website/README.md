# RaySynapse site

The [site](https://georgevibing.github.io/raysynapse/) combines three custom WebGPU flights, a motion reel, the alpha model viewer and documentation generated from the repository. No analytics, account or running server is required on Pages.

## Develop locally

Use Node 24, pnpm 12.29.0, GNU Make, CMake 3.28+, Ninja and an activated Emscripten 7.0.5 environment. Windows uses the system `tar`. Linux and macOS use `unzip`. Run from the repository root.

```sh
pnpm install --frozen-lockfile
make docs PORT=8080
```

Open [localhost](http://127.0.0.1:8080/). Stop with Ctrl+C. The first build fetches GLM and the public alpha viewer. It verifies the ZIP by SHA-256 before extraction. A local copy at `out/raysynapse-0.1.0-alpha.2-web.zip` is verified the same way.

Without Make, run the underlying commands.

```sh
emcmake cmake -S examples/worlds -B out/flight -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build out/flight
node website/build.mjs
node --test website/site.test.mjs
node website/serve.mjs 8080
```

## Keep the guides current

Edit the relevant module README or [first steps](guides/start.md). Add new chapters to [docs.mjs](docs.mjs). Local Markdown links become site links or links to the repository. Heading changes update navigation and search. Run `make site` for a fresh build and checks.

The output directory is `out/site`. With the local server running, rebuild with `node website/build.mjs` after a page, WGSL or route change. Rebuild the CMake target for C++ changes. Check narrow and wide layouts, the slash search shortcut, pause and reset, keyboard focus, free flight and the reel fallback. Details are in [World flights](../examples/worlds/README.md).

## Publication

The [Pages workflow](../.github/workflows/pages.yml) builds public pull requests and publishes successful main builds. The example uses relative resource URLs for both a project subpath and a domain root. The site reads its repository and homepage from [package.json](../package.json). If you configure a custom domain, set `homepage` to the new URL with a trailing slash and update site links in the guides, README, issue templates and [release checks](release.test.mjs).

Keep the [viewer pin](viewer.json) in sync with [the release](../docs/releases.md). The landing page loads WebP stills, the MP4 only loads on play, and the WebGPU code and Wasm only load on entry. The three previews were captured at 2560 × 1440 at route time zero and resized. The 30 fps reel uses the same scene code with titles and an original score. Recheck the visuals and refresh the media when the worlds change.
