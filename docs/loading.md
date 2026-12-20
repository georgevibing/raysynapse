# Load packs from memory or in the background

`engine::assets::loadScene` and `engine::animation::appendActor` accept a file path or caller-owned bytes. Both forms share one parser with the same format, validation, limits and error messages. A path streams straight into the scene buffers. Bytes are read in place and never copied as a whole. Nothing keeps a reference to your buffer after the call returns.

The opt-in `engine::assets-stream` library decodes packs away from the frame. It uses a worker thread where the build has one and bounded steps inside your frame loop otherwise. You publish the finished scene on the render thread. A failed load never touches the running scene.

## Load a scene from bytes

Save this as `from-memory.cpp`. The file read stands in for bytes from an archive, a download or an embedded resource.

```cpp
#include <engine/assets/pack.hpp>
#include <iostream>
#include <iterator>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: from-memory scene.pack\n";
        return 2;
    }
    std::ifstream file(argv[1], std::ios::binary);
    const std::vector<char> raw(std::istreambuf_iterator<char>(file), {});
    try {
        auto scene = engine::assets::loadScene(std::as_bytes(std::span(raw)));
        std::cout << scene.nodes.size() << " nodes, " << scene.draws.size() << " draws, "
                  << scene.textures.size() << " textures\n";
    } catch (const std::runtime_error& error) {
        std::cerr << "Rejected pack. " << error.what() << '\n';
        return 1;
    }
}
```

Add an actor from bytes the same way. The call appends to a scene you own and leaves it unchanged if the rig is rejected.

```cpp
auto actor = engine::animation::appendActor(scene, std::as_bytes(std::span(rigBytes)));
```

## Load in the background

Save this as `background.cpp`. It submits one load, keeps drawing the current scene and swaps when the result is ready.

```cpp
#include <engine/assets/stream.hpp>
#include <chrono>
#include <iostream>
#include <thread>

namespace assets = engine::assets;

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: background scene.pack\n";
        return 2;
    }
    engine::render::Scene live; // What the renderer draws. Starts empty.
    assets::Stream<engine::render::Scene> loads;
    if (!loads.threaded())
        std::cout << loads.fallback() << '\n';
    loads.submit(assets::Source::file(argv[1]), assets::sceneDecoder());

    for (int frame = 0; frame < 600; ++frame) {
        switch (loads.poll()) {
        case assets::LoadStatus::ready:
            live = std::move(*loads.take());
            // Recreate the renderer and device for the new topology here.
            std::cout << "frame " << frame << " published " << live.draws.size() << " draws\n";
            return 0;
        case assets::LoadStatus::failed:
        case assets::LoadStatus::cancelled:
            std::cerr << "frame " << frame << " kept the running scene. " << loads.error() << '\n';
            (void)loads.take();
            return 1;
        default:
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(16)); // Draw `live` here.
    }
    std::cerr << "Still loading after 600 frames\n";
    return 1;
}
```

Put both files beside a copy of [engine/](../engine/README.md) and save this as `CMakeLists.txt`.

```cmake
cmake_minimum_required(VERSION 3.28)
project(LoadDemo LANGUAGES CXX)
set(ENGINE_BUILD_ASSETS ON)
add_subdirectory(engine)
add_executable(from-memory from-memory.cpp)
target_link_libraries(from-memory PRIVATE engine::assets)
add_executable(background background.cpp)
target_link_libraries(background PRIVATE engine::assets-stream)
```

Make a test pack with `node engine/assets/studio.mjs studio.pack` and run the commands below. On Windows add `.exe` to the programs. With the card fixture `from-memory` prints `2 nodes, 2 draws, 1 textures` and `background` prints the frame that published two draws.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/from-memory studio.pack
./build/background studio.pack
```

## Load a level and an actor together

`submitAll` hands several inputs to one decode. Build the whole next scene there and publish it in one swap. Bind players after publishing because a `Player` keeps the address of its rig. Link `engine::animation` as well.

```cpp
struct Level {
    engine::render::Scene scene;
    engine::animation::Actor actor;
};
assets::Stream<Level> levels;
levels.submitAll({assets::Source::file("level.pack"), assets::Source::file("hero.rig")},
                 [](std::span<const assets::Source> in) {
                     Level next;
                     next.scene = in[0].visit([](const auto& pack) { return assets::loadScene(pack); });
                     next.actor = in[1].visit(
                         [&](const auto& rig) { return engine::animation::appendActor(next.scene, rig); });
                     return next;
                 });
```

`Source::visit` calls the path overload for files and the byte overload for memory. Use it so one decode works with either schedule.

## Choose a schedule

- `Schedule::automatic` is the default. It uses a worker when the build has threads and runs cooperatively otherwise. Configure with `-DENGINE_ASSETS_THREADS=OFF` to build without the worker.
- `Schedule::worker` requests a thread. If none can start, the stream runs cooperatively and `fallback()` says why.
- `Schedule::cooperative` does all work inside `poll()`. Each call reads at most `chunkBytes` of one file or runs the decode once.

A new `submit` replaces any queued job and cancels the running one. It returns at once and never waits for the old decode. Results from replaced tickets are discarded and never reach `poll()`. `cancel()` drops the current request and reports `LoadStatus::cancelled` until `take()`.

The decode runs on the worker or inside `poll()`. Never touch the live scene there. Throw to fail the load. In a long host step call `assets::CancelScope::check()` so cancellation and shutdown stop promptly.

## Keep deferred inputs alive

Capture values that own their data. Capturing a pointer, span or `string_view` by value copies the view and leaves its target behind. The text fields in both `ReadOptions` types are views.

`sceneDecoder` copies `magic` before it returns. You can change or free your string straight away and copy or move the decoder. In your own decoder capture a `std::string` and set the view inside the call.

```cpp
std::string signature = readSignature(); // Your own eight-byte pack signature.
loads.submit(assets::Source::file("level.pack"),
             [signature](const assets::Source& source) {
                 const assets::ReadOptions options{.magic = signature};
                 return source.visit([&](const auto& input) { return assets::loadScene(input, options); });
             });
```

Do the same for `signature` and `meshSignature` in `engine::animation::ReadOptions`.

`CancelScope` applies to every read on its thread while it is alive, including reads from a `Reader` opened earlier. A `Reader` that leaves the scope no longer observes the flag. The innermost scope applies, so a scope you add inside a decode hides the stream's own cancellation until it ends. Keep scopes on the stack and keep each flag alive until its scope ends. After `Cancelled`, discard a partly parsed reader and open a new one.

## Compressed textures at upload

Packs compiled with `--textures compressed` store block-aligned images as universal **UASTC 4×4** (`Format::uastc` / `Format::uastcsrgb`, 1 byte/texel). Enable `-DENGINE_BASIS_TRANSCODER=ON` (off by default in standalone `engine/` builds; enabled automatically in starter/District/viewer when `--textures compressed` is used or the unified cache holds `transcoder/basisu_transcoder.cpp`) so `engine::device` transcodes universal textures to the best format supported by the active GPU:

- **ASTC 4×4** when `texture-compression-astc` is available (Apple Silicon, iOS, Android; preferred even if BC is also reported)
- **BC7** on Windows D3D12 and desktop WebGPU adapters reporting `texture-compression-bc`
- **RGBA8 fallback** on ETC2-only adapters without ASTC or BC (UASTC→ETC2 RGBA8 misses the mip-1+ quality gates; `TextureStats::fallbackReason` reports `"ETC2 RGBA8 falls below quality bar on mipmaps; using uncompressed RGBA8"`), on adapters with no block compression, or when `gpu::Config::forceUncompressedTextures = true` (`--uncompressed-textures` on Windows, `?textures=uncompressed` in the browser). Pre-encoded `Format::etc2`/`etc2srgb` textures still upload natively.

**Cost and threading.** Transcoding allocates a temporary buffer of the resolved GPU format size per mip. Measured in Release on one desktop CPU (`engine-transcode-tests`, varied multi-mode UASTC 4×4 blocks covering modes 12, 19, 27, 28, 31): **16.79 ms** on first use (includes one-time `basisu_transcoder_init` lookup table setup), then steady-state **11.25 ms/MP** (BC7), **5.17 ms/MP** (ASTC 4×4) and **6.56 ms/MP** (RGBA8) single-threaded. Submitting unresolved `uastc`/`uastcsrgb` textures to `Device`/`Pipeline` construction, `Pipeline::edit`, `stage.retexture`, `MeshStream` or `setMaterialMaps` transcodes synchronously on the caller's thread and can stall a frame on large packs. To move transcoding off the render thread, call `engine::gpu::prepareTexture(texture, support)` or `engine::gpu::prepareSceneTextures(scene, support)` (`engine/device/transcode.hpp`) inside your worker decoder using `pipeline.compressionSupport()` (as [District](../examples/district/main.cpp) does in `assets::Stream`; note that in default browser builds without `-pthread`, `assets::Stream` runs cooperatively on the main thread, so browser District still transcodes on the main thread).

Query the actually uploaded formats, preferred format, fallback reason and GPU texture byte totals via `Device::textureStats()` or `Pipeline::textureStats()` (`uploadedFormats()`, `preferredFormat`, `fallbackReason`, `compressedCount`, `gpuBytes`). `Stage` counts resolved GPU texture bytes against `Budget::textureBytes` (conservative uncompressed bytes until `stage.setTextureSupport(pipeline.compressionSupport())` or `stage.sync(pipeline)`). Packs written before this change (`Format` 0–4) load identically; unknown format IDs are rejected during pack reading with a message naming `unknown(N)`. Uploading a UASTC texture in a build with `ENGINE_BASIS_TRANSCODER=OFF` throws `std::invalid_argument` naming the format and option. See [Compressed textures for every WebGPU device](../engine/assets/README.md#compressed-textures-for-every-webgpu-device) for the design rationale, byte budgets and limits.

## Browser builds

Without `-pthread` the stream is cooperative and needs no extra link flags. Files already in the Wasm filesystem load in `chunkBytes` steps. For network content fetch the bytes in the host and submit them. The fetch runs during gameplay and the stream decodes on a later frame.

```cpp
#include <emscripten.h>

void onFetched(void* user, void* data, int size) {
    auto& loads = *static_cast<assets::Stream<engine::render::Scene>*>(user);
    const auto* begin = static_cast<const std::byte*>(data);
    // Emscripten frees the fetch buffer after this call, so the stream keeps its own copy.
    loads.submit(assets::Source::memory(std::vector<std::byte>(begin, begin + size)), assets::sceneDecoder());
}
void onFetchFailed(void*) {
    // Keep the running scene and offer a retry.
}

emscripten_async_wget_data("levels/next.pack", &loads, onFetched, onFetchFailed);
```

When the whole application compiles and links with `-pthread`, each stream starts one worker. Link with `-sPTHREAD_POOL_SIZE` at least equal to the number of live streams so the thread starts without waiting on the main thread.

## Recovery

- Byte and file loads throw `std::runtime_error` with matching messages on identical options, for example `Truncated asset pack` or `Trailing data in asset pack`. Both `SCENE002` (v2) / `SKIN0002` (v2) and previous `SCENE001` (v1) / `SKIN0001` (v1) packs load cleanly; newer format versions (`v3+`), unknown `requiredFeatures` bits or unknown required extension chunks throw a message naming the file (`ReadOptions::sourceName` or the loaded path), its version, the reader's supported versions (`v1..v2`) and the rebuild command. See [Compiled asset format stability](releases.md#compiled-asset-format-stability-0x). Your scene is untouched. Correct the bytes and call again.
- A failed stream load reports `LoadStatus::failed` and the message in `error()`. A missing file reports `Cannot read asset source` with its path. An oversized input reports `Asset source exceeds the stream byte limit`, so raise `StreamOptions::maxBytes` if the pack is trusted. Call `take()` to clear the status and submit again.
- An empty path, a null buffer, no sources, or a zero byte limit or chunk size throw `std::invalid_argument` at the call without changing the stream.
- If `threaded()` is false and `fallback()` is not empty, loads still complete in `poll()`.

## Test it

The [stream test](../engine/assets/stream-tests.cpp) compares byte and file loads, rejects truncated and trailing data, checks bounded cooperative steps, stale replacement, scoped cancellation, decoder ownership, byte limits and failed loads that keep the running scene, and runs the worker cases when threads exist. The [actor byte test](../engine/animation/byte-tests.cpp) does the same for `appendActor`.

```sh
cmake -S engine -B out/standalone-assets -G Ninja -DENGINE_BUILD_ASSETS=ON -DENGINE_BUILD_ANIMATION=ON -DBUILD_TESTING=ON
cmake --build out/standalone-assets
ctest --test-dir out/standalone-assets -R "engine-(stream|rig-byte)-tests" --output-on-failure
```

## Cost

Budget the old and new content until the replacement finishes.

## Limits

Keep drawing a loading state until the new scene is ready.

- Each stream holds one running and one queued job. Use one stream per independent load.
- A cooperative decode is a single step on your thread, so a large pack makes one long frame. Cooperative file loads also hold the whole file until decode finishes. The worker streams files without that copy.
- Cancellation takes effect at the next read of up to 8 MiB or the next `CancelScope::check()`. Validation passes after a read and host code without checks run to completion. Destroying a stream cancels its work and waits for that point.
- The decode callable must be copyable. Views it captures must refer to storage that outlives the job.
- Call stream methods from one thread. Bytes in a `Source` must not change while it is queued.
- Path overloads, pack formats and limits are unchanged.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md)
