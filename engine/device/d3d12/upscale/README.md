# Optional D3D12 reconstruction

Use [`engine::upscale`](upscale.hpp) with a D3D12 host that produces HDR, depth and motion. It provides
DLSS Super Resolution (SR) or Ray Reconstruction (RR) for one presented view. The host chooses how to
generate those inputs and how to display a frame when the feature is unavailable. The [forward
pass](../README.md) alone does not generate them. [proof.cpp](proof.cpp) is a complete standalone host.

## Build and identity

On Windows set `ENGINE_BUILD_DEVICE=ON` before adding the [engine directory](../../../README.md).
Link `engine::upscale` and include `<engine/device/d3d12/upscale/upscale.hpp>`. Link `engine::device`
too when using [Context](../context.hpp) or [Display](../display.hpp). With `ENGINE_ENABLE_STREAMLINE`
off, the same interface compiles without vendor dependencies. `Session::compiled()` returns false
and a feature request returns `Status::notBuilt`. The target is absent on WebGPU.

Enabling `ENGINE_ENABLE_STREAMLINE` fetches [hash-pinned](streamline.cmake) Streamline 2.14.16 interface
headers and the [MIT notice](https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/license.txt) only.
Look for `licenses/streamline.txt` under `CMAKE_RUNTIME_OUTPUT_DIRECTORY` or the build root.
For an offline configure pass `-DENGINE_STREAMLINE_INTERFACE_DIR=<cache>` with the pinned
`include/` files and `license.txt` at that location. A missing file or hash mismatch stops the
build without a network retry. Reuse an existing GLM checkout via `FETCHCONTENT_SOURCE_DIR_GLM`.
Keep the adapter, proof and DLLs out of normal distributions. Review the
[NVIDIA RTX SDK terms](https://github.com/NVIDIA/DLSS/blob/main/LICENSE.txt) separately before use.

For local testing with an authorized [2.14.16 release](https://github.com/NVIDIA-RTX/Streamline/releases/tag/v2.14.16),
verify `streamline-sdk-v2.14.16.zip` against the [published release
digest](https://api.github.com/repos/NVIDIA-RTX/Streamline/releases/tags/v2.14.16). Extract production
`bin/x64` files to a dedicated trusted directory on a local fixed drive outside the source and build
trees. SR needs `sl.interposer.dll`, `sl.common.dll`, `sl.dlss.dll` and `nvngx_dlss.dll`.
For RR add `sl.dlss_d.dll` and `nvngx_dlssd.dll`. Keep unrelated DLLs out. The adapter checks the
cached Windows trust chain and NVIDIA signer of every DLL, disables Streamline OTA and omits downloaded
plugins. The host controls access to the directory. Use a compatible driver and GPU. RR also checks DXR 1.1.

Give `Config` an explicit `mode` and absolute `runtime` path. For a custom engine supply your own stable
nonzero project GUID and `engineVersion` following [NVIDIA's project
identification](https://github.com/NVIDIA/DLSS/blob/main/include/nvsdk_ngx.h#L173-L208). An assigned
nonzero `applicationId` takes precedence. An explicit zero fails. The library reads no environment
variables and contains no host identity.

## Integrate a view

1. Construct one `Session` **before** creating DXGI or D3D12 objects. Serialize use on the render thread.
   A second owner reports `Status::busy`. Check each boolean return and inspect `status()` for failure.
2. Call `bind(device)` once, then `attach(chain)` before first presentation. This replaces the
   `ComPtr<IDXGISwapChain3>` with a proxy. Use that chain for every resize and Present. Keep the
   session alive through destruction of the chain and all D3D12 objects.
3. Call `configure(outputWidth, outputHeight, quality)` and allocate scene inputs at `renderSize()`.
   Quality is the default. Balanced, Performance, Ultra Performance and DLAA also query the driver
   for optimal extents. A rejected configuration leaves the feature inactive and permits retry.
   RR selects transformer preset F for Quality. It dispatches RR in place of SR.
4. Prepare the [frame](../../../render/README.md) at the queried input size with temporal sampling.
   Pass `Camera::from(frame.view, lens.nearClip, lens.farClip)` and `Images` to `evaluate` once on
   the open graphics list after HDR lighting, before tone mapping and overlays. A successful call
   records GPU work. Transition the output for sampling and rebind the host's command state including
   heaps, root signature and pipeline after every attempt. Submit and present through the proxy once.
5. On a cut reset the renderer's history. `Camera::from` forwards its reset flag. After skipping
   evaluation call `resetHistory()` for the next frame. Before resize or changing quality, drain the GPU,
   resize the display, reconfigure and recreate your textures. A resize before the first evaluation
   works too. Drain outstanding work before shutdown.

On startup failure use native rendering. On `invalidFrame` or `evaluationFailed` ignore the output,
display the input using a spatial resolve for that frame, then drain and rebuild native targets.
`disable()` permanently opts out for this session. The proxy stays live for presentation until teardown.
The library performs no implicit submission, fences, fallback draw or retries. Use a new session and
device to change feature or recover after an evaluation failure.

### Input contract

Supply single-sample, one-layer, one-mip 2D textures on the bound device. Keep them alive through
Present **and** GPU completion. Inputs need shader read access in `PIXEL_SHADER_RESOURCE`. The
separate output needs `ALLOW_UNORDERED_ACCESS` and `UNORDERED_ACCESS` at display resolution.
The adapter validates dimensions, formats and access flags. State transitions belong to the host.

| Image | DXGI format | Meaning |
|---|---|---|
| `color`, `output` | `R16G16B16A16_FLOAT` | Exposed linear HDR before tone mapping |
| `depth` | `R32_TYPELESS` | D32 device depth, near 0 and far 1 |
| `velocity` | `R16G16_FLOAT` | Current minus previous top-left UV, including camera motion and jitter |
| RR `diffuse`, `specular` | `R11G11B10_FLOAT` | Linear diffuse and specular albedo |
| RR `normalRoughness` | `R16G16B16A16_FLOAT` | World normal xyz and roughness w |
| RR `hitDistance` | `R16_FLOAT` | First specular hit distance in scene units, zero on miss |
| RR `beforeTransparency` | `R16G16B16A16_FLOAT` | HDR before transparency, same exposure as `color` |

Supply all five `Guides` for RR. SR ignores them. For custom cameras use right-handed perspective,
a finite positive clip interval, jittered current and previous GLM view-projection matrices and a
world-space eye. Set `jitter.xy` to the current UV offset, `jitter.zw` to current minus previous UV
offset and `screen` to input dimensions. The adapter derives stable clip transforms, applies motion
sign conversion and updates both RR camera transforms each frame. See the [manual hooking
guide](https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/docs/ProgrammingGuideManualHooking.md),
[SR guide](https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/docs/ProgrammingGuideDLSS.md) and
[RR guide](https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/docs/ProgrammingGuideDLSS_RR.md).

## Verify from a copy of the engine

Use a Windows x64 developer PowerShell with CMake, Ninja and Slang on the path. From the parent of
`engine`, test the default build first. [CPU tests](tests.cpp) exercise identity, absent runtime,
descriptor validation, camera motion, clip transforms, jitter and invalid history without loading a DLL.

```powershell
cmake -S engine -B out/plain -G Ninja -DCMAKE_BUILD_TYPE=Release -DENGINE_BUILD_DEVICE=ON -DBUILD_TESTING=ON
cmake --build out/plain --target engine-upscale-tests
ctest --test-dir out/plain -R engine-upscale-tests --no-tests=error --output-on-failure
```

For the optional hardware check, use a separate build tree. `--debug` requires Windows Graphics
Tools. The following GUID belongs to the standalone test. Use your own project identity in your host.

```powershell
cmake -S engine -B out/neural -G Ninja -DCMAKE_BUILD_TYPE=Release -DENGINE_BUILD_DEVICE=ON -DBUILD_TESTING=ON `
    -DENGINE_ENABLE_STREAMLINE=ON -DENGINE_BUILD_UPSCALE_PROOF=ON
cmake --build out/neural --target engine-upscale-tests engine-upscale-proof
ctest --test-dir out/neural -R engine-upscale-tests --no-tests=error --output-on-failure
$env:ENGINE_STREAMLINE_PROJECT_ID = '86e6f4a1-8561-4abd-96d2-8b5a023dc5e2'
$env:ENGINE_STREAMLINE_DIR = Read-Host 'Absolute path to the six signed DLLs'
foreach ($mode in 'sr', 'rr') {
    & .\out\neural\proof\engine-upscale-proof.exe $mode --debug
    if ($LASTEXITCODE) { throw "$mode failed" }
}
```

The proof creates a hidden window, rejects concurrent ownership, configures before initial resize
and runs ten evaluations each at 1600 × 900 Quality, 1920 × 1080 Balanced and 1600 × 900 Quality.
It changes the color fields on a history reset halfway through each run. Require three `10/10` lines
per mode, successful HDR readback on both sides, positive GPU timestamps and clean validation.
A fallback fails. The synthetic timing includes cold dispatches. Use a real scene to judge frame cost,
motion, disocclusion and image quality. Close the shell and return to `out/plain` for the default build.
