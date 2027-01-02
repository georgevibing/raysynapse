# Compressed textures

Pack universal UASTC textures with `./dev package`, inspect uploaded GPU formats via `Pipeline::textureStats()`, or pre-transcode off-thread.

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <string>

// Inspect uploaded compression formats and memory usage on D3D12 or WebGPU.
inline std::string describeTextures(const raysynapse::gpu::Pipeline& pipeline) {
    const raysynapse::gpu::TextureStats stats = pipeline.textureStats();
    std::string summary = stats.uploadedFormats() + " (" + std::to_string(stats.compressedCount) + "/" +
                          std::to_string(stats.count) + " compressed, " +
                          std::to_string(stats.gpuBytes / 1024u) + " KiB)";
    if (!stats.fallbackReason.empty()) summary += " [" + stats.fallbackReason + "]";
    return summary;
}

// Optional: pre-transcode UASTC textures on a worker thread before uploading to Pipeline.
inline std::uint32_t pretranscodeForDevice(raysynapse::render::Scene& scene,
                                           const raysynapse::gpu::Pipeline& pipeline) {
    return raysynapse::gpu::prepareSceneTextures(scene, pipeline.compressionSupport());
}
```

## What you should see

`./dev package` encodes `.pack` textures as universal UASTC 4×4; at startup, desktop GPUs transcode to `bc7`/`bc7srgb`, Apple/mobile GPUs to `astc4x4`/`astc4x4srgb`, and adapters without BC/ASTC fall back cleanly to `rgba8`/`srgb8` with `fallbackReason` set. Set `Config::forceUncompressedTextures = true` to compare uncompressed output.

## Likely mistakes

- **Passing `-DGAME_TEXTURES=compressed` without the Basis C++ cache (`RAYSYNAPSE_BASIS_DIR`)**: `./dev package` fails with `RS-BUILD-BASIS-CACHE`; fetch the pinned cache with `node raysynapse/assets/basis.mjs`.
- **Expecting `./dev` or `./dev check` to compress every build**: interactive development uses `-DGAME_TEXTURES=fast` (`srgb8`/`rgba8`) for fast iteration; `./dev package` enables compressed UASTC packs.
