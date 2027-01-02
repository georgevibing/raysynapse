# Versions, stability and checksums

One version covers the renderer, the web viewer, the C++ SDK and the TypeScript package. Each release has one tag and one page with every download. To add the SDK with vcpkg or Conan, see [Install the C++ SDK](distribution.md). For npm see [Use it from TypeScript](typescript.md).

[Download v0.1.0-alpha.14](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.14) · [Changelog](../CHANGELOG.md) · [All releases](https://github.com/georgevibing/raysynapse/releases)

## Pick a version

The project uses [Semantic Versioning](https://semver.org/). A tag such as `v0.2.0-alpha.3` identifies the third alpha of 0.2.0. A higher number is newer, and the [channels](#channels) say what each kind of version promises. Pin a tag or commit in `raysynapse.json` (or clone a tag) and rebuild the host, shaders and compiled assets together when upgrading.

Check the [changelog](../CHANGELOG.md) for migration instructions and the [drawing guide](drawing.md) for API coverage.

A release page holds these files. The version in every name is the version of the tag.

| File | Use it to |
| --- | --- |
| `raysynapse-<version>-web.zip` | Run the model viewer on your computer |
| `raysynapse-<version>-source.zip` | Build the renderer, the examples and a game without Git |
| `raysynapse-<version>-sdk.tar.gz` | [Install the C++ library](distribution.md) with CMake or Conan. The vcpkg port downloads it |
| `raysynapse-<version>-vcpkg.zip` | Start from two ready-to-build vcpkg projects with exact pins |
| `raysynapse-<version>-npm.tgz` | [Draw from TypeScript](typescript.md) in the browser. `npm install raysynapse` gets the same file |
| `SHA256SUMS.txt` | [Check a download](#check-a-download) |

Every release since alpha 5 has the SDK and vcpkg files. Earlier ones hold the web and source archives only. The npm file starts with alpha 8.

```sh
git clone --branch v0.1.0-alpha.14 --depth 1 https://github.com/georgevibing/raysynapse.git
```

## Channels

There is one line of versions. A version moves through three channels and the channel is part of its name. Version order follows it: `0.2.0-alpha.3` is older than `0.2.0-beta.1`, which is older than `0.2.0`.

| Channel | Looks like | What you can rely on | Use it when |
| --- | --- | --- | --- |
| Alpha | `0.2.0-alpha.3` | Each feature works where the [feature matrix](features.md) says. The API, compiled formats and defaults can change in any release. The changelog says how to migrate | You want the newest work and can rebuild |
| Beta | `0.2.0-beta.1` | The features of this version are fixed. Later betas only fix defects. An API or format changes only when a defect requires it. Every claim passes its [release gates](qualification.md) on both players | You are building a game to ship on the coming stable version |
| Stable | `0.2.0` | No known blocker. Patch releases such as `0.2.1` only fix defects and keep the API and compiled assets compatible | You ship |

Every release so far is an alpha. GitHub marks alpha and beta releases as prereleases and shows the newest stable release as the latest. To follow a channel, pin its newest tag in `raysynapse.json`, the commit of that tag as the vcpkg registry baseline, or that version in Conan. Nothing moves you to another channel on its own.

## Compiled asset format stability (0.x)

Every compiled asset written by RaySynapse identifies itself with a **magic signature**, a **format version**, the **required feature bits or feature names** a reader must understand, and the **tool revision** that wrote it:

| Compiled asset | Current format | Previous version read | Self-identification fields | Rebuild command |
| --- | --- | --- | --- | --- |
| Scene pack (`.pack`) | `SCENE002` (v2) | `SCENE001` (v1, including `Format` 0–10 UASTC) | 8-byte magic, `uint32 version`, `uint32 requiredFeatures`, `uint32 headerFlags`, UTF-8 `toolRevision`, trailing TLV `extensions` | `node raysynapse/assets/compile.mjs <source.glb> <out.pack>` (or `./dev build --clean`) |
| Rig pack (`.rig`) | `SKIN0002` (v2) + `SCENE002` | `SKIN0001` (v1) + `SCENE001` | 8-byte magic, `uint32 version`, `uint32 requiredFeatures`, `uint32 headerFlags`, UTF-8 `toolRevision`, rig `extensions`, embedded scene header | `node raysynapse/animation/compile.mjs <source.glb> <out.rig>` (or `./dev build --clean`) |
| Material library (`.materials.json`) | `engine.materials.v2` | `engine.materials.v1` | `"format"`, `"version"`, `"requiredFeatures"` string array, `"toolRevision"`, optional per-material `"extensions"` | `node raysynapse/materials/from-gltf.mjs <source.glb> <out.materials.json> <project> <scene>` |
| Material snapshot | `engine.material-snapshot.v2` | `engine.material-snapshot.v1` | `"format"`, `"version"`, `"requiredFeatures"` string array, `"toolRevision"`, optional per-material `"extensions"` | Re-export snapshot with matching renderer or reload original pack |
| Baked environment atlas | `RSE2` (v2) | `RSE1` (v1) | 4-byte magic, `uint32 version`, `uint32 requiredFeatures`, `uint32 headerFlags`, `width`, `height`, CRC-32, UTF-8 `toolRevision` | Rebake from source radiance with `raysynapse::materials::bakeEnvironment` |
| Level (`.level`) | `LEVEL001` (v1) | None (new in this release) | 8-byte magic, `uint32 version`, `uint32 requiredFeatures`, `uint32 headerFlags`, UTF-8 `toolRevision`, embedded `SCENE002` models, their textures once when feature bit 0 (`sharedTextures`) is set, TLV `extensions` after the nodes, with [film shots](film-shots.md#animate-the-camera-in-blender) in the optional part `SHOT` (v1), which older readers skip | `node raysynapse/animation/level.mjs <level.glb> <out.level>` (or `./dev build` in a game) |

### What stays stable within 0.x

- **Texture format IDs (`raysynapse::render::Format` 0–10)** are frozen: `0..4` (`rgba8`, `srgb8`, `rgba16f`, `bc7`, `bc7srgb`), `5..8` (`astc4x4`, `astc4x4srgb`, `etc2`, `etc2srgb`) and `9..10` (`uastc`, `uastcsrgb`). New formats append higher IDs and set a required feature bit in `SCENE002` (`SceneFeature::uastcTextures = 1 << 0`, `SceneFeature::mobileBlockTextures = 1 << 1`).
- **One previous format version stays readable.** From v2 onward, every compiled asset reader reads both the current version (`vN`) and the previous version (`v(N-1)`). Immutable golden fixtures from `v0.1.0-alpha.3` and `stock-baseline` (`tests/fixtures/golden/`) are loaded and verified in `make portable` and CI.
- **Readers fail by name, never silently or with a crash.** A file newer than the reader (`SCENE003`, `SKIN0003`, `engine.materials.v3`, `RSE3`), with an unknown bit in `requiredFeatures`, or with an unknown required extension chunk throws an exception naming the file (when known), its format version, the unknown feature or extension, the reader's supported version range (`v1..v2`), and the command that rebuilds it. Truncated or damaged files are rejected cleanly without crashing or reading out of bounds.

### When a format version changes and how additive fields work

- **Additive optional data (stays on `v2`)**: New optional per-material or per-scene fields (such as material lobes for transmission, sheen or anisotropy) use a trailing `SCENE002` / `SKIN0002` TLV extension chunk (`char tag[4]`, `uint32 version >= 1`, `uint32 flags = 0`, `uint32 byteLength`, `payload` — for example, tag `"LOBE"`), or an optional `"extensions"` object inside a `v2` JSON material entry. A new section is always a chunk in the extension table, never an untagged trailer, and `v1` files never carry extension chunks.
  - **Old reader meets newer pack:** the old `v2` reader validates the chunk header (`tag`, `version >= 1`, known `flags`) and length, skips the unknown optional chunk cleanly (`PackInfo::skippedOptionalExtensions`), and draws the base PBR scene without error.
  - **A known tag with a newer chunk version** is treated like an unknown optional chunk: skipped and counted, unless marked required. Material lobes are the first such chunk: `LOBE` version 1 ([layout](../raysynapse/assets/README.md#material-lobes-the-lobe-chunk)); a reader without it draws the base material. `COAT` version 1 holds [clear coats](../raysynapse/assets/README.md#clear-coat-the-coat-chunk); a reader without it draws those materials uncoated. `LODS` version 1 holds [simpler versions of a static mesh](lod.md#models-on-a-stage); a reader without it draws every triangle. `WETS` version 1 holds [how a material takes water](../raysynapse/assets/README.md#how-a-material-gets-wet-the-wets-chunk); a reader without it treats those materials as `automatic`.
  - **New reader meets older pack (`v1` or `v2` with `extensionCount == 0`):** the new reader loads the pack cleanly and fills neutral defaults (such as `0`) for the missing fields.
- **Additive required capability (stays on `v2` with feature bit or required chunk)**: If a pack cannot be drawn meaningfully without a new feature, the writer sets a new bit in `requiredFeatures` (or sets `ExtensionFlag::required` on the chunk, or adds the feature name to `"requiredFeatures"` in JSON). Nonzero `headerFlags` or unknown chunk flag bits are also rejected by name. An older reader rejects the file immediately instead of rendering wrong data.
- **Breaking record layout change (increments format version to `v3`)**: Changing the fixed layout or semantics of existing core node, draw, material, vertex, index, bone or clip records increments the format version (`SCENE003`, `SKIN0003`, `engine.materials.v3`, `RSE3`). The `v3` reader continues to read `v2` until `v4`.

### What `./dev upgrade` does and what to commit

- **Commit source assets, never compiled packs.** Commit `models/`, `game.json`, `shaders/*.slang`, `fonts/`, `raysynapse.json` and any source material JSON definitions you author. Never commit compiled `.pack`, `.rig`, `.rse2` files, `out/`, `dist/` or `.raysynapse/` (compiled outputs are already in `.gitignore`).
- **Upgrading rebuilds compiled assets from source.** `./dev upgrade [REV]` fetches the target renderer commit, updates `raysynapse.json` and lists template files that changed without editing your own files. The starter build tracks `models/*.glb`, `game.json` and the engine pack writers (`raysynapse/assets/pack.mjs`, `raysynapse/assets/tool-revision.mjs`, `raysynapse/animation/pack.mjs`, `raysynapse/animation/model.mjs`) in its CMake model-import step, so your next `./dev`, `./dev build` or `./dev package` reimports models whenever the source, texture mode or pack writer changes. Run `./dev build --clean` if you want a full rebuild from scratch after an upgrade.

### Change `engine` to `raysynapse` in your game

Releases before January 2027 call the library `engine` in code. Now it is `raysynapse` everywhere, and the earlier names are gone. Only names changed.

| Before | Now |
| --- | --- |
| `#include <engine/stage/stage.hpp>` | `#include <raysynapse/stage/stage.hpp>` |
| `engine::gpu::Pipeline`, `using namespace engine;` | `raysynapse::gpu::Pipeline`, `using namespace raysynapse;` |
| `target_link_libraries(game PRIVATE engine::device)` | `target_link_libraries(game PRIVATE RaySynapse::device)`, as with an installed package |
| `engine_stage_pipeline(game)` and the other CMake functions | `raysynapse_stage_pipeline(game)` |
| `ENGINE_BUILD_DEVICE`, `ENGINE_VULKAN` and the other options and macros | `RAYSYNAPSE_BUILD_DEVICE`, `RAYSYNAPSE_VULKAN` |
| `add_subdirectory(path/to/raysynapse/engine)`, `SOURCE_SUBDIR engine` | `add_subdirectory(path/to/raysynapse/raysynapse)`, `SOURCE_SUBDIR raysynapse` |
| `engine/assets/compile.mjs` and the other tools | `raysynapse/assets/compile.mjs` |
| Targets, tests and library files such as `engine-device` | `raysynapse-device` |

Commit your game. Then run this in a checkout of the new version, with the folder of the game:

```sh
node tools/new-names.mjs ../my-game
```

It lists the files that it changed, the files that it could not read and the lines that you should look at. Files, targets and namespaces that your game has itself stay. Add `--dry-run` to see the list first. Then set the new version where your build names one: `GIT_TAG`, `vcpkg-configuration.json` or the Conan file. A game made with the starter has the new version in `.raysynapse/renderer-<commit>` after `./dev upgrade`.

Search your scripts, presets and build servers for `ENGINE_` too. Nothing stops at an earlier name there: CMake only warns about `-DENGINE_VULKAN=ON`, and `#if ENGINE_VULKAN` is false. Build into a new folder, because CMake keeps options under their earlier names.

Packs, levels, saves and material files stay valid. A material file still says `engine.materials.v2`, which is the name of its format.

## Public C++ API stability (0.x)

- **Documented public headers (`raysynapse/render/`, `raysynapse/assets/`, `raysynapse/animation/`, `raysynapse/materials/`, `raysynapse/stage/`, `raysynapse/text/`, `raysynapse/device/`)**:
  - An alpha may change any public type, default, unit or signature when the new one is the better contract. A beta changes one only when a defect requires it.
  - Each breaking change stands under **Changed** or **Removed** in [CHANGELOG.md](../CHANGELOG.md) with the affected versions, the symbol and its replacement. Pin a version and rebuild host, shaders and compiled assets together when you move to another one.
- **Experimental paths**: Features explicitly marked **Experimental** in the [roadmap](roadmap.md) or module guides (such as `surfaceFiltering`, custom photometric surface passes and `RAYSYNAPSE_MATERIAL_MAPS` live overrides) may change signatures, defaults or limits between prereleases. Every change is still recorded in [CHANGELOG.md](../CHANGELOG.md) with migration instructions and updated tests.

## Check a download

Download `SHA256SUMS.txt` from the same release as the files. It lists every named file on that page. The automatically generated GitHub archives have different bytes.

On Windows, run this in the download folder and compare each hash with the line for that filename.

```powershell
Get-FileHash -Algorithm SHA256 .\raysynapse-0.1.0-alpha.14-*.zip
Get-Content .\SHA256SUMS.txt
```

On Linux use `sha256sum --check --ignore-missing SHA256SUMS.txt`, which checks the files you downloaded. On macOS use `shasum -a 256 --check SHA256SUMS.txt` with every listed file present. Stop if a hash differs. These checks detect a changed download. They do not authenticate the publisher.

## Maintain a release

**One release is one version, one annotated `v<version>` tag and one release page.** That is a [project decision](engineering/decisions.md#one-version-one-release). The renderer, the viewer, the source archive, the C++ SDK, its vcpkg port, its Conan recipe and the TypeScript package all carry that version. [names.mjs](../packaging/names.mjs) fixes the tag and file names. [The release test](../packaging/release.test.mjs) fails when a version, link or registry entry disagrees. A new place that names the version joins it in the same change. This is the only release procedure. Extend it for a new package or language. Do not start a second one.

Release only when the maintainers ask. Work on a local branch named `release/<version>` from a commit of `main` with green CI. Push nothing until step 7.

1. **Set the version.** Choose the [channel](#channels) first. An alpha needs the checks in step 4. A beta also needs every claim in the feature matrix to pass its [release gates](qualification.md) and no parked issue that contradicts one. A stable release is the last beta with only its version changed and its checks run again. Moving up a channel is a decision of the maintainers, and a version never moves back. Run `node packaging/release.mjs version <version>`. It writes the version in every file that names the current release: the package, the SDK, the Conan recipe, the vcpkg port, the revision files, the links, the badge and the download names. It also dates the [changelog](../CHANGELOG.md) section. It leaves the changelog history, the test log and the registry versions alone. Read the diff. Document each breaking change and how to migrate.
2. **Build the viewer once.** Fetch the Basis Universal tools with `node raysynapse/assets/basis.mjs --fetch`, or set `RAYSYNAPSE_BASIS_DIR` to them, so the viewer can decode KTX2. Use a clean folder, for example `make viewer-web BUILD=out/candidate`. Run `node packaging/release.mjs web out/candidate/viewer-web`. Record the version and the printed SHA-256 in [viewer.json](../packaging/viewer.json). Every later step uses this build.
3. **Register the SDK.** The port of a published version never changes, so a module that is new since the last release gets its feature now, in the [portfile](../ports/raysynapse/portfile.cmake) and its `vcpkg.json`, with the licence of any library it brings, and a row in the [install guide](distribution.md#choose-components). Stage all changes. Run `node packaging/archive.mjs --index` and write the printed SHA-512 into the [portfile](../ports/raysynapse/portfile.cmake). Commit. vcpkg reads the committed port, so only now run `vcpkg x-add-version raysynapse --x-builtin-ports-root=./ports --x-builtin-registry-versions-dir=./versions`. It adds the new version above the earlier entries, which stay as they are. Stage the two version files and amend the commit. Then set the registry `baseline` in the [install guide](distribution.md) to that commit and commit again. A commit cannot name itself, so a release is these two commits and the tag goes on the second. The SDK archive holds no guides, so its hash still holds.
4. **Check the commit.** Run `make check`, `make portable`, `make games`, `pnpm lint`, `node --test tools/boundary.test.mjs` and `cmake -P packaging/test.cmake`. Run kit-check on Direct3D 12 with `--debug` and in Chromium WebGPU. Always test all applicable backends and record the [Vulkan checks](progress.md#bring-up-native-vulkan) for changed renderer features on the same commit, including any untested platforms. A change after this point means a new commit and these checks again.
5. **Make the files.** Run `make npm BUILD=out/candidate`, which compiles the TypeScript package from the commit. Then run `node packaging/release.mjs out/candidate/viewer-web`. It writes the five archives and `SHA256SUMS.txt` to `out/release` from the commit. It stops on uncommitted changes, a viewer hash that [viewer.json](../packaging/viewer.json) does not record, a port that names another archive or a registry that points at another port.
6. **Test the files before anyone can download them.**
   - Source: extract it outside the checkout and build the portable suite. `tools/revision.txt` holds the commit.
   - Web: extract it, run its own `serve.mjs` and open it in hardware Chromium. Drop a model. Check the page without WebGPU explains itself before the download.
   - TypeScript: run `node packaging/npm.mjs check out/release/raysynapse-<version>-npm.tgz`. It installs the file in a new project, compiles strictly and bundles. Build the [example](../examples/typescript/README.md) with that file and play it in hardware Chromium and Safari.
   - Packages: run `node packaging/candidate.mjs` on Windows in an x64 developer shell with Ninja, Conan 2 and `VCPKG_ROOT` set to a vcpkg at the built-in baseline of the [install guide](distribution.md#start-with-vcpkg). It installs the port from the archive with vcpkg and builds the first frame against it. It does the same with the `device` feature and draws one frame on the GPU. With an empty Conan cache it creates the package with and without the device and builds the project of the [Conan guide](../packaging/conan/README.md) as written. Each step leaves a log in `out/package-test`. Every line must say `ok`.
   - On Linux, CI makes the SDK archive from every commit and installs it with vcpkg and Conan. The run on the tag in step 7 is that test for the release commit. It does not replace the Windows run above.
   - List every archive. Remove private assets, build output and local paths at the source, then start again from step 3.
7. **Tag and publish.** Push the branch as `release/<version>` and run `gh workflow run ci.yml --ref release/<version>`. On Linux it rebuilds the SDK archive, which must match the hash in the port byte for byte, and checks the registry. Fix a failure in a new commit and repeat from step 3. When it is green, create the annotated tag `v<version>` on that commit and push the tag. Wait for tag CI. Create the release with all six files in one step, as a prerelease for an alpha or a beta. Publishing the page starts the *npm package* workflow, which checks the hash and publishes that same file to npm. Never publish to npm from a tag, a branch or a computer. [The first version](#the-first-npm-release) was the only exception. A tag without a release is still a candidate: if its CI fails, delete it, fix and tag the new commit. Once the release is published the tag never moves.
8. **Verify the published files.** Download every file and check it against `SHA256SUMS.txt`. Wait for the *npm package* workflow. It installs the version from npm in a new project. Run it again with the tag if npm did not answer.
9. **Point `main` at the release.** Add the result to the [test log](progress.md). Commit, merge the latest `main` and push. The site build downloads the published web archive, so `main` cannot go first. vcpkg reads the list of versions from `main`, so the public registry serves the release from this push on. The push starts the *C++ package downloads* workflow, which installs from the public registry and builds the Conan recipe from the published files. Wait for it. Check Pages and the hosted viewer.

### The first npm release

npm lets only a person publish a package that does not exist yet, and shows the e-mail address of that account to everybody. Do this once, by the owner. Steps 1 to 4 are done, so step 5 is next:

1. Create the release as above. The *npm package* workflow ends with a warning that the package is not there yet.
2. In the folder with the downloaded files run `npm login`, then `npm publish raysynapse-<version>-npm.tgz --access public --tag latest` and approve it with the second factor within five minutes. npm shows a placeholder `0.0.0-stage` until it serves the version, which took four minutes.
3. Run the workflow again with the tag. It compares the bytes and installs the version.
4. Take the note about npm out of the [guide](typescript.md) and update the [tracker](distribution.md#distribution-tracker).
5. On the day of the next release, before its page goes live, run `npm trust github raysynapse --file npm.yml --repo georgevibing/raysynapse --allow-publish` with npm 11.15 or newer. npm drops this trust when nothing is published within two days. From then on the workflow publishes every release and no token is stored.

`npm install raysynapse` installs the tag `latest`. Until there is a stable version that is the newest alpha or beta. Afterwards those get the tags `alpha` and `beta`. [names.mjs](../packaging/names.mjs) decides it.

**Published means frozen.** Never replace a file, move a tag or change a published registry entry. Ship a correction as a new version. A fix to the vcpkg port alone keeps the version, raises `port-version` and adds a registry entry.
