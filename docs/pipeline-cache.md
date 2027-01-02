# Keep native pipelines between runs

Direct3D 12 and [native Vulkan](../raysynapse/device/README.md#try-vulkan) can save pipeline data between runs. This can reduce startup work. WebGPU ignores the setting. Use a private, writable directory for each application. Only load data created locally by the driver.

## Turn it on

The cache is off by default. Set `RAYSYNAPSE_PSO_CACHE` to an absolute directory. In PowerShell, start your player twice with the same directory.

```powershell
$env:RAYSYNAPSE_PSO_CACHE = "$env:LOCALAPPDATA\MyGame\pipelines"
.\my-player.exe
.\my-player.exe
Remove-Item Env:RAYSYNAPSE_PSO_CACHE
```

Remove the variable to return to normal compilation. D3D12 writes a `.pso` file per distinct supported pipeline. Vulkan uses a separate `vulkan/` subdirectory.

<a id="experimental-vulkan"></a>
### Vulkan

Set the same variable before creating a device. On Linux, try the [forward check](../raysynapse/device/tests/pictures/forward-tests.cpp) twice from a Vulkan build's `device` directory. Choose fresh capture folders.

```sh
export RAYSYNAPSE_PSO_CACHE="$HOME/.cache/my-game/pipelines"
./raysynapse-vulkan-compare shaders cold
./raysynapse-vulkan-compare shaders warm
unset RAYSYNAPSE_PSO_CACHE
```

Build the `raysynapse-vulkan-compare` target first. On Windows use the PowerShell setting above and run `.\raysynapse-vulkan-compare.exe shaders cold`, then repeat with `warm`. On Android choose an absolute path under the app's cache directory.

One logical device uses one driver cache for graphics and compute. Startup reads the file and teardown saves changed data after the device becomes idle. Separate devices or processes using the same GPU and driver can replace each other's data. The last successful write wins. A new driver, GPU or incompatible build starts fresh. Header-only caches and blobs larger than 16 MiB stay in memory.

Include [`raysynapse/device/vulkan/cache.hpp`](../raysynapse/device/vulkan/cache.hpp) and call `raysynapse::gpu::vk::cache::stats()` after the renderer is destroyed. The forward check prints these process totals when enabled.

- `created` counts device caches and `pipelines` counts requests using them. `loaded` counts successful creations with validated initial data. The driver can still ignore it. Measure startup separately.
- `stores` counts new or changed files. `skipped` counts empty or oversized results and `evicted` counts old files removed.
- `rejected` counts corrupt or refused entries. The device retries with an empty cache. A file, setting or driver error increments `failures`. Rendering can continue without caching. Device loss still requires [recovery](graphics-failures.md).

### Set it from a D3D12 host

Set the variable before you create a `Device` or `Pipeline`, then read the counters afterwards. The directory is read again for each pipeline, so change it only while no renderer is being created.

```cpp
#include <windows.h>
#include <raysynapse/device/d3d12/cache.hpp>
#include <raysynapse/device/device.hpp>
#include <filesystem>
#include <iostream>

void enablePipelineCache(const std::filesystem::path& directory) {
    if (!SetEnvironmentVariableW(L"RAYSYNAPSE_PSO_CACHE", directory.c_str()))
        std::cerr << "The pipeline cache stays off\n";
}

void reportPipelineCache() {
    const auto s = raysynapse::gpu::d3d12::cache::stats();
    std::cout << s.hits << " hits, " << s.misses << " misses, " << s.rejected << " rejected, "
              << s.failures << " failures\n";
}
```

Define `NOMINMAX` for the target, link `RaySynapse::device` and call `reportPipelineCache()` after constructing your renderer. `cache.hpp` itself needs only the standard library.

| Counter | Meaning |
|---|---|
| `hits` | Pipelines created from a stored blob that the driver accepted |
| `misses` | Pipelines compiled normally with the cache enabled, including after a rejected blob |
| `stores` | Entries written |
| `rejected` | Corrupt files and blobs refused by the runtime or driver |
| `evicted` | Entries removed to respect the limits |
| `bypassed` | Pipelines compiled normally because their state had no complete key |
| `failures` | Problems with the setting, the files or the driver query |

The counters cover the whole process and are safe to read from any thread. They stay at zero while the cache is off.

### Cache a custom pass

Every graphics pipeline built through `build()` in the [pipeline helpers](../raysynapse/device/d3d12/pipeline.hpp) uses the cache. That includes the forward `Device`, the HUD and the light, scene, shadow page and resolve passes of `Pipeline`. A custom D3D12 pass can call the compute overload.

```cpp
D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
desc.pRootSignature = root.Get(); // From signature().
desc.CS = shader.code();
auto pipeline = build(context, desc, "Create my compute pass");
```

Root signatures from `signature()` already carry the content the key needs. If you call `CreateRootSignature` yourself, pass the serialized bytes to `identify()` once before building.

## Cost

The native loader checks the fixed header and file size before allocating the payload. A hit reads directly into the returned buffer. A write streams the header and the caller's bytes to a temporary file. Neither operation needs a second payload-sized file buffer. The cache format and its limits stay the same.

- **First run.** The first compilation still costs time, and the first run takes extra time to save its entries.
- **Later runs.** A hit means the driver accepted the blob. The driver may still do some work, and it often keeps its own shader cache, so the saving varies. Measure startup on your target hardware.
- **Thread.** D3D12 accesses files during pipeline creation. Vulkan reads during device creation and writes during destruction.
- **Disk.** One entry holds at most 16 MiB. Each backend directory holds at most 1,024 entries and 256 MiB, headers included. After each write the oldest written entries are removed first.

## Limits

- **D3D12 compute exceptions.** Culling, skinning, bends, visibility and particles create their states directly.
- **D3D12 entries match one setup.** Each file is keyed on the shaders, the pipeline state, the GPU and the driver version, so a shader edit or driver update needs no manual cleanup. The runtime and driver check the blob again when it is loaded.
- **Limits can be exceeded briefly.** Two processes writing together can exceed them until the next write.
- **Use a separate directory.** Only files named like cache entries are removed.
- **Not flushed to disk.** Each entry is written to a temporary file and renamed, so other processes never read a partial entry. The checksum catches an entry damaged by a power loss.
- **No protection against tampering.** The checksum detects damage only. Blobs go to the graphics driver, so use a directory that only the current user can write. Do not ship or download entries.
- **Capture tools and debug layers** can withhold or refuse blobs. Those builds fall back to normal compilation.

## When it fails

For Vulkan, [check the device counters](#vulkan). On D3D12 a cache problem never prevents rendering. A pipeline that fails to compile still throws as it does without the cache. The first failure prints one line to standard error.

| Problem | What happens and what to do |
|---|---|
| The path is relative | `failures` rises and the cache stays off. Use an absolute path |
| The directory cannot be created or written | Pipelines compile normally and `failures` rises. Choose a directory the user can write |
| A file is damaged or truncated | Its checksum fails, `rejected` rises and the entry is compiled and written again |
| The driver refuses a blob | The entry is deleted and the pipeline compiles normally. `rejected` rises |
| `bypassed` rises | A root signature was made with `CreateRootSignature` and not passed to `identify()`. The pipeline compiles normally |
| The second run still reports misses | Check `stores` and `failures` from the first run, then `evicted`. Confirm that both runs use the same directory, GPU and shaders |

**Turn it off.** Remove the variable, or close the program and delete the directory. Entries are always rebuilt.

[Compiled example](../examples/kit-check/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#native-pipeline-caches)
