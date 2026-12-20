# Keep D3D12 pipelines between runs

The Direct3D 12 backend can store compiled pipeline states on disk and reuse them the next time your program starts, which can save repeated startup work. One environment variable turns it on. WebGPU builds ignore it.

## Turn it on

The cache is off by default. Set `RAYSYNAPSE_PSO_CACHE` to an absolute directory. In PowerShell, start your player twice with the same directory.

```powershell
$env:RAYSYNAPSE_PSO_CACHE = "$env:LOCALAPPDATA\MyGame\pipelines"
.\my-player.exe
.\my-player.exe
Remove-Item Env:RAYSYNAPSE_PSO_CACHE
```

The first run creates the directory and writes one `.pso` file for each distinct pipeline. The second run loads them. Remove the variable to return to normal compilation.

### Set it from a host

Set the variable before you create a `Device` or `Pipeline`, then read the counters afterwards. The directory is read again for each pipeline, so change it only while no renderer is being created.

```cpp
#include <windows.h>
#include <engine/device/d3d12/cache.hpp>
#include <engine/device/device.hpp>
#include <filesystem>
#include <iostream>

void enablePipelineCache(const std::filesystem::path& directory) {
    if (!SetEnvironmentVariableW(L"RAYSYNAPSE_PSO_CACHE", directory.c_str()))
        std::cerr << "The pipeline cache stays off\n";
}

void reportPipelineCache() {
    const auto s = engine::gpu::d3d12::cache::stats();
    std::cout << s.hits << " hits, " << s.misses << " misses, " << s.rejected << " rejected, "
              << s.failures << " failures\n";
}
```

Define `NOMINMAX` for the target, link `engine::device` and call `reportPipelineCache()` after constructing your renderer. `cache.hpp` itself needs only the standard library.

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

Every graphics pipeline built through `build()` in the [pipeline helpers](../engine/device/d3d12/pipeline.hpp) uses the cache. That includes the forward `Device`, the HUD and the light, scene, shadow page and resolve passes of `Pipeline`. A custom D3D12 pass can call the compute overload.

```cpp
D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
desc.pRootSignature = root.Get(); // From signature().
desc.CS = shader.code();
auto pipeline = build(context, desc, "Create my compute pass");
```

Root signatures from `signature()` already carry the content the key needs. If you call `CreateRootSignature` yourself, pass the serialized bytes to `identify()` once before building.

## Cost

- **First run.** The first compilation still costs time, and the first run takes extra time to save its entries.
- **Later runs.** A hit means the driver accepted the blob. The driver may still do some work, and it often keeps its own shader cache, so the saving varies. Measure startup on your target hardware.
- **Thread.** Files are read and written on the thread that creates the renderer.
- **Disk.** One entry holds at most 16 MiB. The directory holds at most 1,024 entries and 256 MiB, headers included. After each write the oldest written entries are removed first.

## Limits

- **Windows only.** WebGPU builds ignore the setting.
- **Built-in compute passes are not cached.** Culling, skinning, bends, visibility and particles create their states directly.
- **Entries match one setup.** Each file is keyed on the shaders, the pipeline state, the GPU and the driver version, so a shader edit or driver update needs no manual cleanup. The runtime and driver check the blob again when it is loaded.
- **Limits can be exceeded briefly.** Two processes writing together can exceed them until the next write.
- **Use a separate directory.** Only files named like cache entries are removed.
- **Not flushed to disk.** Each entry is written to a temporary file and renamed, so other processes never read a partial entry. The checksum catches an entry damaged by a power loss.
- **No protection against tampering.** The checksum detects damage only. Blobs go to the graphics driver, so use a directory that only the current user can write. Do not ship or download entries.
- **Capture tools and debug layers** can withhold or refuse blobs. Those builds fall back to normal compilation.

## When it fails

A cache problem never prevents rendering. A pipeline that fails to compile still throws as it does without the cache. The first failure prints one line to standard error.

| Problem | What happens and what to do |
|---|---|
| The path is relative | `failures` rises and the cache stays off. Use an absolute path |
| The directory cannot be created or written | Pipelines compile normally and `failures` rises. Choose a directory the user can write |
| A file is damaged or truncated | Its checksum fails, `rejected` rises and the entry is compiled and written again |
| The driver refuses a blob | The entry is deleted and the pipeline compiles normally. `rejected` rises |
| `bypassed` rises | A root signature was made with `CreateRootSignature` and not passed to `identify()`. The pipeline compiles normally |
| The second run still reports misses | Check `stores` and `failures` from the first run, then `evicted`. Confirm that both runs use the same directory, GPU and shaders |

**Turn it off.** Remove the variable, or close the program and delete the directory. Entries are always rebuilt.

[Compiled example](../examples/kit-check/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#faster-starts-on-windows)
