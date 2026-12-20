# Versions, stability and checksums

For C++ dependency installation see [SDK versions and package managers](distribution.md). The following tags cover the full renderer and viewer.

[Download v0.1.0-alpha.4](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.4) · [Changelog](../CHANGELOG.md) · [All releases](https://github.com/georgevibing/raysynapse/releases)

## Pick a version

The project uses [Semantic Versioning](https://semver.org/). A tag such as `v0.1.0-alpha.4` identifies the fourth prerelease of 0.1.0. Higher numeric alpha suffixes are newer. Pin a tag or commit in `raysynapse.json` (or clone a tag) and rebuild the host, shaders and compiled assets together when upgrading.

Check the [changelog](../CHANGELOG.md) for migration instructions and the [drawing guide](drawing.md) for API coverage.

```sh
git clone --branch v0.1.0-alpha.4 --depth 1 https://github.com/georgevibing/raysynapse.git
```

## Compiled asset format stability (0.x)

Every compiled asset written by RaySynapse identifies itself with a **magic signature**, a **format version**, the **required feature bits or feature names** a reader must understand, and the **tool revision** that wrote it:

| Compiled asset | Current format | Previous version read | Self-identification fields | Rebuild command |
| --- | --- | --- | --- | --- |
| Scene pack (`.pack`) | `SCENE002` (v2) | `SCENE001` (v1, including `Format` 0–10 UASTC) | 8-byte magic, `uint32 version`, `uint32 requiredFeatures`, `uint32 headerFlags`, UTF-8 `toolRevision`, trailing TLV `extensions` | `node engine/assets/compile.mjs <source.glb> <out.pack>` (or `./dev build --clean`) |
| Rig pack (`.rig`) | `SKIN0002` (v2) + `SCENE002` | `SKIN0001` (v1) + `SCENE001` | 8-byte magic, `uint32 version`, `uint32 requiredFeatures`, `uint32 headerFlags`, UTF-8 `toolRevision`, rig `extensions`, embedded scene header | `node engine/animation/compile.mjs <source.glb> <out.rig>` (or `./dev build --clean`) |
| Material library (`.materials.json`) | `engine.materials.v2` | `engine.materials.v1` | `"format"`, `"version"`, `"requiredFeatures"` string array, `"toolRevision"`, optional per-material `"extensions"` | `node engine/materials/from-gltf.mjs <source.glb> <out.materials.json> <project> <scene>` |
| Material snapshot | `engine.material-snapshot.v2` | `engine.material-snapshot.v1` | `"format"`, `"version"`, `"requiredFeatures"` string array, `"toolRevision"`, optional per-material `"extensions"` | Re-export snapshot with matching renderer or reload original pack |
| Baked environment atlas | `RSE2` (v2) | `RSE1` (v1) | 4-byte magic, `uint32 version`, `uint32 requiredFeatures`, `uint32 headerFlags`, `width`, `height`, CRC-32, UTF-8 `toolRevision` | Rebake from source radiance with `engine::materials::bakeEnvironment` |
| Level (`.level`) | `LEVEL001` (v1) | None (new in this release) | 8-byte magic, `uint32 version`, `uint32 requiredFeatures`, `uint32 headerFlags`, UTF-8 `toolRevision`, embedded `SCENE002` models, TLV `extensions` after the nodes | `node engine/animation/level.mjs <level.glb> <out.level>` (or `./dev build` in a game) |

### What stays stable within 0.x

- **Texture format IDs (`engine::render::Format` 0–10)** are frozen: `0..4` (`rgba8`, `srgb8`, `rgba16f`, `bc7`, `bc7srgb`), `5..8` (`astc4x4`, `astc4x4srgb`, `etc2`, `etc2srgb`) and `9..10` (`uastc`, `uastcsrgb`). New formats append higher IDs and set a required feature bit in `SCENE002` (`SceneFeature::uastcTextures = 1 << 0`, `SceneFeature::mobileBlockTextures = 1 << 1`).
- **One previous format version stays readable.** From v2 onward, every compiled asset reader reads both the current version (`vN`) and the previous version (`v(N-1)`). Immutable golden fixtures from `v0.1.0-alpha.3` and `stock-baseline` (`tests/fixtures/golden/`) are loaded and verified in `make portable` and CI.
- **Readers fail by name, never silently or with a crash.** A file newer than the reader (`SCENE003`, `SKIN0003`, `engine.materials.v3`, `RSE3`), with an unknown bit in `requiredFeatures`, or with an unknown required extension chunk throws an exception naming the file (when known), its format version, the unknown feature or extension, the reader's supported version range (`v1..v2`), and the command that rebuilds it. Truncated or damaged files are rejected cleanly without crashing or reading out of bounds.

### When a format version changes and how additive fields work

- **Additive optional data (stays on `v2`)**: New optional per-material or per-scene fields (such as material lobes for transmission, sheen or anisotropy) use a trailing `SCENE002` / `SKIN0002` TLV extension chunk (`char tag[4]`, `uint32 version >= 1`, `uint32 flags = 0`, `uint32 byteLength`, `payload` — for example, tag `"LOBE"`), or an optional `"extensions"` object inside a `v2` JSON material entry. A new section is always a chunk in the extension table, never an untagged trailer, and `v1` files never carry extension chunks.
  - **Old reader meets newer pack:** the old `v2` reader validates the chunk header (`tag`, `version >= 1`, known `flags`) and length, skips the unknown optional chunk cleanly (`PackInfo::skippedOptionalExtensions`), and draws the base PBR scene without error.
  - **A known tag with a newer chunk version** is treated like an unknown optional chunk: skipped and counted, unless marked required. Material lobes are the first such chunk: `LOBE` version 1 ([layout](../engine/assets/README.md#material-lobes-the-lobe-chunk)); a reader without it draws the base material.
  - **New reader meets older pack (`v1` or `v2` with `extensionCount == 0`):** the new reader loads the pack cleanly and fills neutral defaults (such as `0`) for the missing fields.
- **Additive required capability (stays on `v2` with feature bit or required chunk)**: If a pack cannot be drawn meaningfully without a new feature, the writer sets a new bit in `requiredFeatures` (or sets `ExtensionFlag::required` on the chunk, or adds the feature name to `"requiredFeatures"` in JSON). Nonzero `headerFlags` or unknown chunk flag bits are also rejected by name. An older reader rejects the file immediately instead of rendering wrong data.
- **Breaking record layout change (increments format version to `v3`)**: Changing the fixed layout or semantics of existing core node, draw, material, vertex, index, bone or clip records increments the format version (`SCENE003`, `SKIN0003`, `engine.materials.v3`, `RSE3`). The `v3` reader continues to read `v2` until `v4`.

### What `./dev upgrade` does and what to commit

- **Commit source assets, never compiled packs.** Commit `models/*.glb`, `game.json`, `shaders/*.slang`, `fonts/`, `raysynapse.json` and any source material JSON definitions you author. Never commit compiled `.pack`, `.rig`, `.rse2` files, `out/`, `dist/` or `.raysynapse/` (compiled outputs are already in `.gitignore`).
- **Upgrading rebuilds compiled assets from source.** `./dev upgrade [REV]` fetches the target renderer commit, updates `raysynapse.json` and lists template files that changed without editing your own files. The starter build tracks `models/*.glb`, `game.json` and the engine pack writers (`engine/assets/pack.mjs`, `engine/assets/tool-revision.mjs`, `engine/animation/pack.mjs`, `engine/animation/model.mjs`) in its CMake model-import step, so your next `./dev`, `./dev build` or `./dev package` reimports models whenever the source, texture mode or pack writer changes. Run `./dev build --clean` if you want a full rebuild from scratch after an upgrade.

## Public C++ API stability (0.x)

- **Documented public headers (`engine/render/`, `engine/assets/`, `engine/animation/`, `engine/materials/`, `engine/stage/`, `engine/text/`, `engine/device/`)**:
  - Within 0.x, non-experimental public types, defaults, units and signatures remain source-compatible across patch updates where practical. New options are added with neutral off-by-default fields so existing callers keep the exact previous rendering output.
  - When a breaking API change is unavoidable during 0.x, it is announced under **Changed** or **Removed** in [CHANGELOG.md](../CHANGELOG.md) with the exact affected versions, the removed or changed symbol name and the exact replacement call. Where practical, the previous overload or default stays working for one release.
- **Experimental paths**: Features explicitly marked **Experimental** in the [roadmap](roadmap.md) or module guides (such as `surfaceFiltering`, custom photometric surface passes and `ENGINE_MATERIAL_MAPS` live overrides) may change signatures, defaults or limits between prereleases. Every change is still recorded in [CHANGELOG.md](../CHANGELOG.md) with migration instructions and updated tests.

## Check a download

Use the named `raysynapse-…-web.zip` to run the viewer or `raysynapse-…-source.zip` for the repository contents. Download `SHA256SUMS.txt` from the same release. The automatically generated GitHub archives have different bytes.

On Windows, run this in the download folder and compare each hash with the line for that filename.

```powershell
Get-FileHash -Algorithm SHA256 .\raysynapse-0.1.0-alpha.4-*.zip
Get-Content .\SHA256SUMS.txt
```

With both archives present, use `sha256sum --check SHA256SUMS.txt` on Linux or `shasum -a 256 --check SHA256SUMS.txt` on macOS. Stop if a hash differs. These checks detect a changed download. They do not authenticate the publisher.

## Maintain a release

1. Set the version in [package.json](../package.json). Update the release links, badge and [dated changelog](../CHANGELOG.md). Document breaking changes and how to migrate.
2. Build the viewer in a clean directory. Package the web player with license texts and a working local server. Record its version and SHA-256 in [viewer.json](../website/viewer.json). Put the candidate ZIP in `out/` for local testing.
3. Run `make check`, `make portable` and `make site`. Verify an extracted source build against the web bundle, then test on both backends. Check the archive manifests for private assets and unnecessary files.
4. Tag the exact tested commit with an annotated `v` tag. Wait for tag CI. Upload the named ZIPs and checksums together as a prerelease. Verify the downloads before pointing the main site at the new viewer.
5. Check Pages and the hosted viewer. Never replace published artifacts or move an existing tag. Ship corrections under a new version.
