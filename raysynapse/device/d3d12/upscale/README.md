# Optional D3D12 reconstruction

[`RaySynapse::upscale`](vendor.hpp) exposes DLSS Super Resolution and AMD's signed upscaler through one
caller-owned D3D12 interface. On Windows Direct3D 12, `Pipeline` connects these adapters when
`Config::vendorUpscaling` supplies a verified runtime lock, and falls back to built-in FSR 3.1 or
stock rendering when a provider is absent or refused. The existing [`Session`](upscale.hpp) API also
supports one-view DLSS Ray Reconstruction.

## Use it

On Windows set `RAYSYNAPSE_BUILD_DEVICE=ON` before adding the [raysynapse directory](../../../README.md),
then link `RaySynapse::upscale`. Enable either optional provider or both:

```cmake
set(RAYSYNAPSE_BUILD_DEVICE ON CACHE BOOL "")
set(RAYSYNAPSE_ENABLE_STREAMLINE ON CACHE BOOL "")
set(RAYSYNAPSE_ENABLE_FSR_SIGNED ON CACHE BOOL "")
add_subdirectory(raysynapse)
add_executable(game main.cpp)
target_link_libraries(game PRIVATE RaySynapse::upscale)
raysynapse_stage_upscale_notices(game)
```

The switches fetch only the fixed-hash MIT interfaces: [Streamline 2.14.16](streamline.cmake) and
[the four FidelityFX SDK v2.4.0 headers](amd.cmake), the latter pinned to commit
`7539ae8b6568ad29ed78a753404351daf3b5cca7`. No vendor DLL is fetched. The build retains both full
notices in `licenses/`; `raysynapse_stage_upscale_notices` copies enabled providers' notices beside the
actual executable, including multi-configuration builds. It is also called for the adapter tests
and proof. Review the separate runtime redistribution terms before supplying vendor programs.

For an offline configure, set `RAYSYNAPSE_STREAMLINE_INTERFACE_DIR` to a folder containing the pinned
`include/` files and `license.txt`, or `RAYSYNAPSE_FSR_SIGNED_INTERFACE_DIR` to the SDK's `Kits/FidelityFX`
folder containing the four pinned headers. Every supplied file is checked before use. A missing file
or hash mismatch stops configuration; a supplied folder is never repaired online. With no supplied
folder, a verified build-cache copy is reused before fetching. An existing GLM checkout can be reused
with `FETCHCONTENT_SOURCE_DIR_GLM`.

Include `<raysynapse/device/d3d12/upscale/dlss.hpp>` or `<raysynapse/device/d3d12/upscale/amd.hpp>` and use
`raysynapse::gpu::d3d12::upscale::vendor`. These public headers contain no vendor or Windows headers.
With both switches off, the classes compile as portable stubs and report `UpscaleReason::notBuilt`.
The ordinary WebGPU target does not link native adapters. A portable test parent can add `raysynapse`
with `RAYSYNAPSE_BUILD_DEVICE=OFF`, then add `raysynapse/device/d3d12/upscale` separately.

### Supply an exact runtime lock

Both configurations accept a caller-owned `Runtime`: an absolute directory and one `RuntimeFile`
per required DLL, with its exact filename, certificate display name, four-component Windows file
version and SHA-256. Supply these values from the game's reviewed runtime lock. There is no runtime
discovery, download, environment-variable lookup or automatic acceptance of vendor terms.

| Provider | Required files |
|---|---|
| `Dlss` | `sl.interposer.dll`, `sl.common.dll`, `sl.dlss.dll`, `nvngx_dlss.dll` |
| `Amd` | `amd_fidelityfx_loader_dx12.dll`, `amd_fidelityfx_upscaler_dx12.dll` |

Use a dedicated directory on a local fixed drive. Verification requires embedded signatures and a
cached Windows trust chain, then checks the exact signer, version and hash. Reparse paths, unexpected
DLLs, conflicting loaded modules and same-name files beside the executable are refused. Verified
files stay locked against replacement until their modules unload. Streamline OTA is disabled.
The common verifier uses Windows embedded-signature and trust APIs; it does not depend on NVIDIA's
optional signature-helper source.

`DlssConfig` also needs the game's project UUID and engine version, or an assigned nonzero
`applicationId`. Construct `Dlss` **before any DXGI or D3D call**, call `bind(device)` once, then
`attach(chain)` before first Present. `attach` replaces the caller's owned `IDXGISwapChain3*` reference
with a proxy; use that proxy for every resize and presentation. `AmdConfig` takes the borrowed device
pointer at construction and needs no presentation proxy. Serialize adapter calls on one render thread.

### Prepare and encode

1. Call `query(outputSize)` for menu support and vendor-recommended scene dimensions. It creates no
   view history. All six modes have an answer; `off` is menu state and is not passed to `prepare`.
2. Give each target generation a nonzero `View` identifier. Call `prepare(view, settings)` before
   allocating its scene inputs, then read `selected(view).render`. `selected` also reports that view's
   actual provider and version. Unchanged settings return without rebuilding history. A changed size,
   mode or depth convention requires affected work to be GPU-idle and the previous Present complete.
3. Fill a [`Frame`](vendor.hpp) from caller-owned resources and camera data. Call
   `encode(view, list, frame)` on a separate, open graphics list after HDR lighting, before tone mapping
   and overlays. Check the return. On success submit that list and call `submitted(view)`; otherwise
   discard the list and ignore its output. If a successfully encoded list is abandoned, call
   `discarded(view)`. Rebind the host's heaps, root signature, pipeline and other graphics state.
4. Use the same increasing `Frame::presentedFrame` serial for every subview of one presented frame.
   DLSS acquires one token for that serial and supports at most four views, subject to the runtime's
   reported cap. Present once through its proxy. Keep all borrowed resources alive through both
   presentation and GPU completion.
5. Call `reset(view)` after a skipped frame or discontinuity, or set `Frame::reset`. Before teardown,
   drain outstanding work and call `shutdown()` **while the device and chain still exist**. Then
   destroy native resources and proxies, and finally the adapter. `release(view)` requires the same
   GPU-idle and presentation precondition for that view.

Preparing a replacement is transactional: failure retains the old description and the caller's last
completed picture. At the four-view DLSS cap, rebuilding an occupied slot may retire its idle vendor
history first; recovery starts that history with a reset. Keep the last picture in a separate resource
until the replacement has completed successfully. The adapter never submits, waits, presents or draws
a fallback on the caller's behalf.

### Input contract

Supply single-sample, one-layer, one-mip 2D textures on the bound device. Inputs are in
`PIXEL_SHADER_RESOURCE` for DLSS and `NON_PIXEL_SHADER_RESOURCE` for AMD. The distinct output is
`UNORDERED_ACCESS` with `ALLOW_UNORDERED_ACCESS`. State transitions belong to the host.

| Input | Format and meaning |
|---|---|
| Colour and output | `R16G16B16A16_FLOAT`, exposed linear Rec.709 before tone mapping |
| Depth | D32/R32 device depth, standard or reversed as specified in `Settings` |
| Motion | `R16G16_FLOAT` or `R16G16B16A16_FLOAT`, current-to-previous top-left UV without jitter |
| Exposure | A 1 × 1 `R32_FLOAT` texture containing 1; `preExposure` is the actual colour gain (DLSS also sets `exposureScale = preExposure`) |
| AMD reactive/composition | Separate optional `R8_UNORM` planes; a packed RG8 mask is not accepted |
| DLSS bias hint | Optional render-sized `R8_UNORM` current-color bias mask (`kBufferTypeBiasCurrentColorHint`) for blended transparency, sprites and gas |

Depth and motion may be larger than the scene viewport; both adapters read their top-left
`Frame::render` rectangle. AMD also accepts larger reactive and composition masks with that same
rectangle. Colour matches the scene viewport, exposure is 1 × 1, and output matches the display
extent. The output must never alias the last completed picture. Each adapter validates resource
descriptions before recording work.

Matrices are column-major, jittered GLM-compatible world-to-clip transforms for a finite perspective
camera. `jitter` is the projected image's displacement in UV; `previousJitter` is the previous value.
AMD and DLSS receive that displacement in render pixels. The DLSS adapter converts the opposite
pixel sample offset in `NormalizedImages` back to projected displacement at the Streamline call. Camera
motion belongs in motion vectors; jitter does not. Near/far distances, eye, field of view, frame time,
pre-exposure and world-unit scale are explicit fields. See [vendor.hpp](vendor.hpp) for units and defaults.

### Existing one-view SR and RR hosts

The Windows-only [`Session`](upscale.hpp) interface remains available with its original `Config`,
`configure`, `Camera`, `Images`, `Guides` and `evaluate` calls. Its legacy motion is **current minus
previous UV including jitter**, and depth is `R32_TYPELESS`, standard near-zero/far-one. Do not mix that
contract with the normalized adapter inputs above. RR requires all five guides: diffuse and specular
albedo, world normal/roughness, specular hit distance and colour before transparency. The existing
[proof](../../tests/d3d12/upscale-proof.cpp) shows that path and the normalized multi-view Session path.

Legacy `Config` uses a trusted runtime directory and NVIDIA signer checks without the common exact
manifest. New integrations should use `DlssConfig` and its runtime lock. SR and RR preserve their
existing identity requirements; the library supplies no application identity. Legacy hosts must also
call `shutdown()` before releasing the device or proxy and keep the Session alive until they are gone.

## Cost

Construction verifies and locks runtime files and loads the enabled program. `query` performs support
and size queries without view history. `prepare` may allocate history; a changed configuration can
create replacement history. Steady `encode` records vendor GPU work and may trigger lazy allocation.
No adapter creates a scene, command list, fence, presentation loop or input texture.

`Memory` sets an admission limit and optional nonthrowing, thread-safe reserve/release callbacks.
Providers serialize callback admission, but a vendor may invoke it from its own thread. Keep callback
user data alive through adapter destruction. `bytes()` reports accounted live allocations or the
larger available driver estimate; a zero estimate means unreported. Opaque runtime allocations can
escape callbacks, so the host must also budget its own textures and observe total device memory.
Support estimates are not allocation guarantees.

## Limits

These adapters require Windows D3D12 and caller-supplied signed programs. Menu support, provider
selection and version are observable; hardware refusals are not hidden. AMD reports the actual
provider selected by its runtime, including analytical FSR 3.1 or FSR 4. FSR 4 has **not been tried on
a card that runs it**. No native image-quality or motion claim follows from portable tests or CI.
Ray Reconstruction is available only through the existing one-view Session API. No frame generation
is used. The [forward
pass](../README.md) alone does not produce all required inputs.

When using `RaySynapse::upscale` directly without `Pipeline`, the host must retain a completed picture
during edits and provide its own ordinary rendering or spatial resolve when a provider is
unavailable. A lost device requires device recovery; do not dispatch a fallback on that device.

## When it fails

Check every boolean result and read `reason()` plus `detail()`. File, signature and version refusals
name the affected runtime input. A fifth DLSS view reports `viewLimit`. Invalid frame inputs or an
unpaired submission report their named refusal before reuse. Fix caller inputs, retain the last
completed picture, and reset temporal history before resuming. `selected(view)` remains the committed
view description after a refused replacement.

After an evaluation failure, discard the isolated list and its scratch output. A fatal vendor failure
requires a new adapter after safe teardown. `deviceLost` is sticky and requires device recovery.
Inspect shutdown errors too: failed vendor shutdown keeps its module and native objects resident to
avoid unloading live runtime state. Such quarantined state is deliberately retained until process
exit; do not treat it as a successful shutdown or reuse that session.

### Verify from a copy of the engine

For the portable recording tests, run `node --test tools/upscaling-vendors.test.mjs`. They exercise
production conversion and lifecycle policy, refusals, header-cache checks and disabled adapters without
vendor programs or a card. Windows CI additionally compiles both enabled adapters against the real
pinned interfaces and runs `raysynapse-upscale-tests` and `raysynapse-upscale-vendor-tests` without a card.

For the existing hardware proof, use Windows x64 with CMake, Ninja, Slang and authorized runtime files:

```powershell
cmake -S raysynapse -B out/neural -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_BUILD_DEVICE=ON -DBUILD_TESTING=ON `
    -DRAYSYNAPSE_ENABLE_STREAMLINE=ON -DRAYSYNAPSE_BUILD_UPSCALE_PROOF=ON
cmake --build out/neural --parallel 2 --target raysynapse-upscale-tests raysynapse-upscale-vendor-tests raysynapse-upscale-proof
ctest --test-dir out/neural -R 'raysynapse-upscale-(tests|vendor-tests)$' --no-tests=error --output-on-failure
$env:RAYSYNAPSE_STREAMLINE_PROJECT_ID = '86e6f4a1-8561-4abd-96d2-8b5a023dc5e2'
$env:RAYSYNAPSE_STREAMLINE_DIR = Read-Host 'Absolute path to the signed runtime DLLs'
.\out\neural\proof\raysynapse-upscale-proof.exe multi --debug
```

That GUID belongs only to the standalone proof; use your own identity in a game. `--debug` needs
Windows Graphics Tools. Modes `sr` and `rr` retain the one-view tests. `multi` exercises four views,
shared tokens, rejected inputs and fifth-view admission, size/mode changes, exposure and shutdown.
Synthetic readback and timing checks establish plumbing; real scenes in motion are still required.
