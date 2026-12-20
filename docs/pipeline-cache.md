# Keep D3D12 pipelines between runs

The Direct3D 12 backend can store compiled pipeline states on disk and reuse them the next time your program starts. The cache is off by default. Set the environment variable `RAYSYNAPSE_PSO_CACHE` to an absolute directory to enable it. WebGPU builds ignore the setting.

## Try it

In PowerShell, start your player twice with the same directory.

```powershell
$env:RAYSYNAPSE_PSO_CACHE = "$env:LOCALAPPDATA\MyGame\pipelines"
.\my-player.exe
.\my-player.exe
Remove-Item Env:RAYSYNAPSE_PSO_CACHE
```

The first run creates the directory and writes one `.pso` file for each distinct pipeline. The second run loads them. Remove the variable to return to normal compilation.

## Set it from a host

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

The counters cover the whole process and are safe to read from any thread. They stay at zero while the cache is off. The first failure also prints one line to standard error.

## What is covered

Every graphics pipeline built through `build()` in the [pipeline helpers](../engine/device/d3d12/pipeline.hpp) uses the cache. That includes the forward `Device`, the HUD and the light, scene, shadow page and resolve passes of `Pipeline`. The built-in compute passes for culling, skinning, bends, visibility and particles create their states directly and are not cached.

A custom D3D12 pass can call the compute overload.

```cpp
D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
desc.pRootSignature = root.Get(); // From signature().
desc.CS = shader.code();
auto pipeline = build(context, desc, "Create my compute pass");
```

Root signatures from `signature()` already carry the content the key needs. If you call `CreateRootSignature` yourself, pass the serialized bytes to `identify()` once before building. Otherwise the pipeline compiles normally and raises `bypassed`.

## When an entry is reused

The file name is a SHA-256 key over the following content.

- All shader bytes and the serialized root signature
- Every field of the pipeline description, including the input layout, blend, raster, depth, sample and target formats
- The GPU vendor, device, subsystem and revision
- The user-mode driver version

A change to any of these selects a different file, so a shader edit or driver update needs no manual cleanup. The Direct3D runtime and driver then check the blob again when it is loaded. If they refuse it, the entry is deleted and the pipeline compiles normally.

## Recover from a problem

| Problem | What happens and what to do |
|---|---|
| The path is relative | `failures` rises and the cache stays off. Use an absolute path |
| The directory cannot be created or written | Pipelines compile normally and `failures` rises. Choose a directory the user can write |
| A file is damaged or truncated | Its checksum fails, `rejected` rises and the entry is compiled and written again |
| The second run still reports misses | Check `stores` and `failures` from the first run, then `evicted`. Confirm that both runs use the same directory, GPU and shaders |
| You suspect the cache | Remove the variable, or close the program and delete the directory. Entries are always rebuilt |

A cache problem never prevents rendering. A pipeline that fails to compile still throws as it does without the cache.

## Check it

The [file tests](../engine/device/d3d12/cache-tests.cpp) cover hashing, replacement, corruption, limits and unusable paths without a GPU. A passing run prints `pipeline-cache: all checks passed`.

The [hardware proof](../engine/device/d3d12/cache-proof.cpp) builds real graphics and compute pipelines and checks the counters for misses, hits, changed state, damaged files and refused blobs. Give it a directory that contains the forward and culling shaders. Add `--debug` to run it with the Direct3D debug layer. It uses its own temporary directory.

## Cost

Caching can save repeated startup work. The first compilation still costs time.

## Limits

Recreate an incompatible cache for the active adapter.

- One entry holds at most 16 MiB. The directory holds at most 1,024 entries and 256 MiB, headers included. After each write the oldest written entries are removed first. Two processes writing together can exceed the limits until the next write.
- Only files named like cache entries are removed. Use a separate directory anyway.
- Each entry is written to a temporary file and renamed, so other processes never read a partial entry. Writes are not flushed to the physical disk. The checksum catches an entry damaged by a power loss.
- The checksum detects damage and gives no protection against tampering. Blobs go to the graphics driver, so use a directory that only the current user can write. Do not ship or download entries.
- A hit means the driver accepted the blob. The driver may still do some work, and it often keeps its own shader cache, so the saving varies. Measure startup on your target hardware.
- Files are read and written on the thread that creates the renderer. The first run takes extra time to save its entries.
- Capture tools and debug layers can withhold or refuse blobs. Those builds fall back to normal compilation.

[Compiled example](../examples/kit-check/main.cpp) · [How this was measured](progress.md)
