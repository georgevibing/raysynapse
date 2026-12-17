# Contributing to RaySynapse

Bug reports with minimal reproductions, portability fixes and focused pull requests for `engine/` and `examples/` are welcome during the `0.1.0-alpha.1` preview. Open an issue before starting large changes, as public APIs, shader bindings and pack formats can still evolve.

Do not report suspected security vulnerabilities in public issues. Follow [`SECURITY.md`](SECURITY.md) instead.

## Reporting a bug

Copy the template below into your issue and fill in each applicable section.

````markdown
### Summary
One sentence describing the failure.

### Version and environment
- Release tag or commit hash (`0.1.0-alpha.1` or commit)
- OS, CPU architecture and compiler version
- CMake, Ninja, Node and `slangc` versions

### Backend and GPU (if applicable)
- Backend (`CPU only`, `Direct3D 12` or `WebGPU`)
- Reported GPU adapter name and whether it is hardware or software fallback
- GPU driver version and browser version (for WebGPU)

### Reproduction commands
```sh
# paste exact configure, build and run commands here
```

### Input asset
- Reproduces on `examples/first-frame` or generated `example.pack` (Yes or No)
- Details of any custom `.glb` or `.pack` (only share assets you have rights to distribute)

### Observed and expected result
- Full stderr output or unedited screenshot
- Expected behavior
````

## Local verification

Run the portable no-GPU suite before opening a pull request.

```sh
make check
```

Without GNU Make, run the CMake core tests, build and run `examples/first-frame`, and run `node --test "examples/model-viewer/*.test.mjs"`.

If your change affects `engine/device/`, shaders or `examples/model-viewer/`, also test `make viewer` on Windows Direct3D 12 or `make viewer-web` with `make serve` in desktop Chromium WebGPU when you have the toolchain and hardware. Record the exact commands, reported GPU adapter and any untested paths in the pull request.

## Guidelines

- Keep `engine/` buildable on its own with `engine::render` GLM-only and optional modules off by default.
- Keep `examples/` on stock public `engine::*` targets without modifying engine internals for one example.
- Update the nearest `engine/**/README.md` or root guide and add a focused test alongside behavior changes.
- Keep [the published documentation](website/README.md) and its examples in sync with each feature. Run `make site` to validate the guides, camera paths and media budgets.
- Keep dependencies minimal and hash-pinned, and never commit build artifacts (`.exe`, `.dll`, `.wasm`, `.pack`, `.rig`) or assets with unclear rights.
- Contributions are accepted under the [MIT License](LICENSE). Note any new third-party dependency in [`NOTICES.md`](NOTICES.md).
