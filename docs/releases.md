# Versions and checksums

[Download v0.1.0-alpha.2](https://github.com/georgevibing/raysynapse-renderer/releases/tag/v0.1.0-alpha.2) · [Changelog](../CHANGELOG.md) · [All releases](https://github.com/georgevibing/raysynapse-renderer/releases)

## Pick a version

The project uses [Semantic Versioning](https://semver.org/). A tag such as `v0.1.0-alpha.2` identifies the second prerelease of 0.1.0. Higher numeric alpha suffixes are newer. During initial development, APIs, layouts and pack formats can change. Pin a tag or commit and rebuild the host, shaders and dependent tools together.

For this release, check the [many-light changes](many-lights.md). The standard viewer keeps the same controls. Existing consumers can leave all new lighting options disabled.

```sh
git clone --branch v0.1.0-alpha.2 --depth 1 https://github.com/georgevibing/raysynapse-renderer.git
```

## Check a download

Use the named `raysynapse-…-web.zip` to run the viewer or `raysynapse-…-source.zip` for the repository contents. Download `SHA256SUMS.txt` from the same release. The automatically generated GitHub archives have different bytes.

On Windows, run this in the download folder and compare each hash with the line for that filename.

```powershell
Get-FileHash -Algorithm SHA256 .\raysynapse-0.1.0-alpha.2-*.zip
Get-Content .\SHA256SUMS.txt
```

With both archives present, use `sha256sum --check SHA256SUMS.txt` on Linux or `shasum -a 256 --check SHA256SUMS.txt` on macOS. Stop if a hash differs. These checks detect a changed download. They do not authenticate the publisher.

## Maintain a release

1. Set the version in [package.json](../package.json). Update the release links, badge and [dated changelog](../CHANGELOG.md). Document breaking changes and how to migrate.
2. Build the viewer in a clean directory. Package the web player with license texts and a working local server. Record its version and SHA-256 in [viewer.json](../website/viewer.json). Put the candidate ZIP in `out/` for local testing.
3. Run `make check` and `make site`. Verify an extracted source build against the web bundle, then test on both backends. Check the archive manifests for private assets and unnecessary files.
4. Tag the exact tested commit with an annotated `v` tag. Wait for tag CI. Upload the named ZIPs and checksums together as a prerelease. Verify the downloads before pointing the main site at the new viewer.
5. Check Pages and the hosted viewer. Never replace published artifacts or move an existing tag. Ship corrections under a new version.
