# Load packs from memory or in the background

Load scenes and characters from files or memory. [Stream native texture levels](../raysynapse/assets/README.md#stream-pack-mip-levels-in-stage) with `streamTextureBytes` or prepare an entire level in the background.

## Use it

### Load a scene from bytes

`raysynapse::assets::loadScene` and `raysynapse::animation::appendActor` accept a file path or caller-owned bytes, with the same validation and error messages. Nothing keeps a reference to your buffer after the call returns. Save this as `from-memory.cpp`. The file read stands in for bytes from an archive, a download or an embedded resource.

```cpp
#include <raysynapse/assets/pack.hpp>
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
        auto scene = raysynapse::assets::loadScene(std::as_bytes(std::span(raw)));
        std::cout << scene.nodes.size() << " nodes, " << scene.draws.size() << " draws, "
                  << scene.textures.size() << " textures\n";
    } catch (const std::runtime_error& error) {
        std::cerr << "Rejected pack. " << error.what() << '\n';
        return 1;
    }
}
```

Add an actor the same way. It leaves your scene unchanged if the rig is rejected.

```cpp
auto actor = raysynapse::animation::appendActor(scene, std::as_bytes(std::span(rigBytes)));
```

### Leave large textures in the pack

For a [Pipeline](../raysynapse/device/README.md) that borrows a fixed scene, set the smallest mip chain to leave on disk, in bytes. Here the threshold is 1 MiB. Link `RaySynapse::assets` and `RaySynapse::device`.

```cpp
#include <raysynapse/assets/pack.hpp>
#include <raysynapse/device/pipeline.hpp>

auto scene = raysynapse::assets::loadScene(path, {.deferTextureBytes = 1u << 20});
raysynapse::gpu::Pipeline pipeline(scene, config);
```

`animation::appendActor` takes the same option. Keep the scene alive and its files unchanged. Each new pipeline reads the images again, including after device loss. A deferred texture has a `source` and empty `bytes`. Call `texture.materialize()` before using its pixels on the CPU. [Try it in Night Shift](../examples/game/README.md#load-the-hall-with-less-memory).

### Load in the background

The opt-in `RaySynapse::assets-stream` library decodes packs on a worker thread where the build has one, and in bounded steps inside your frame loop otherwise. You publish the finished scene on the render thread. Save this as `background.cpp`.

```cpp
#include <raysynapse/assets/stream.hpp>
#include <chrono>
#include <iostream>
#include <thread>

namespace assets = raysynapse::assets;

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: background scene.pack\n";
        return 2;
    }
    raysynapse::render::Scene live; // What the renderer draws. Starts empty.
    assets::Stream<raysynapse::render::Scene> loads;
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

Put both files beside a copy of [raysynapse/](../raysynapse/README.md) and save this as `CMakeLists.txt`.

```cmake
cmake_minimum_required(VERSION 3.28)
project(LoadDemo LANGUAGES CXX)
set(RAYSYNAPSE_BUILD_ASSETS ON)
add_subdirectory(raysynapse)
add_executable(from-memory from-memory.cpp)
target_link_libraries(from-memory PRIVATE RaySynapse::assets)
add_executable(background background.cpp)
target_link_libraries(background PRIVATE RaySynapse::assets-stream)
```

Make a test pack with `node raysynapse/assets/studio.mjs studio.pack` and run the commands below, adding `.exe` on Windows. `from-memory` prints `2 nodes, 2 draws, 1 textures` and `background` prints the frame that published two draws.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/from-memory studio.pack
./build/background studio.pack
```

### Load a level and an actor together

`submitAll` hands several inputs to one decode, so the whole next scene publishes in one swap. Bind players after publishing, because a `Player` keeps the address of its rig. Link `RaySynapse::animation` as well.

```cpp
struct Level {
    raysynapse::render::Scene scene;
    raysynapse::animation::Actor actor;
};
assets::Stream<Level> levels;
levels.submitAll({assets::Source::file("level.pack"), assets::Source::file("hero.rig")},
                 [](std::span<const assets::Source> in) {
                     Level next;
                     next.scene = in[0].visit([](const auto& pack) { return assets::loadScene(pack); });
                     next.actor = in[1].visit(
                         [&](const auto& rig) { return raysynapse::animation::appendActor(next.scene, rig); });
                     return next;
                 });
```

`Source::visit` calls the path overload for files and the byte overload for memory.

### Choose a schedule

| Schedule | What it does |
|---|---|
| `Schedule::automatic` (default) | A worker when the build has threads, cooperative otherwise. Configure with `-DRAYSYNAPSE_ASSETS_THREADS=OFF` to build without the worker |
| `Schedule::worker` | Requests a thread. If none can start, the stream runs cooperatively and `fallback()` says why |
| `Schedule::cooperative` | All work inside `poll()`. Each call reads at most `chunkBytes` of one file or runs the decode once |

A new `submit` replaces any queued job and cancels the running one without waiting for it. Results from replaced jobs never reach `poll()`. `cancel()` drops the current request and reports `LoadStatus::cancelled` until `take()`. Never touch the live scene in the decode. Throw to fail the load. In a long host step call `assets::CancelScope::check()` so cancellation and shutdown stop promptly.

### Keep deferred inputs alive

Capture values that own their data, not a pointer, span or `string_view`. The text fields in both `ReadOptions` types are views, so capture a `std::string` and set the view inside the call. `sceneDecoder` already copies `magic`.

```cpp
std::string signature = readSignature(); // Your own eight-byte pack signature.
loads.submit(assets::Source::file("level.pack"),
             [signature](const assets::Source& source) {
                 const assets::ReadOptions options{.magic = signature};
                 return source.visit([&](const auto& input) { return assets::loadScene(input, options); });
             });
```

Do the same for `signature` and `meshSignature` in `raysynapse::animation::ReadOptions`.

A `CancelScope` you add inside a decode hides the stream's own cancellation until it ends. Keep scopes on the stack and each flag alive until its scope ends.

### Compressed textures at upload

Packs compiled with `--textures compressed` store block-aligned images as **UASTC 4×4** (`Format::uastc` / `Format::uastcsrgb`, 1 byte/texel). With `-DRAYSYNAPSE_BASIS_TRANSCODER=ON`, `RaySynapse::device` transcodes them for the active GPU. It is off by default in standalone `raysynapse/` builds. The starter, District and viewer turn it on when `--textures compressed` is used or the unified cache holds `transcoder/basisu_transcoder.cpp`.

| GPU reports | Uploaded as |
|---|---|
| `texture-compression-astc` (Apple Silicon, iOS, Android) | ASTC 4×4, preferred even if BC is also reported |
| `texture-compression-bc` (Windows D3D12, desktop WebGPU) | BC7 |
| ETC2 only, no block compression, or `gpu::Config::forceUncompressedTextures = true` | RGBA8 |

`--uncompressed-textures` on Windows and `?textures=uncompressed` in the browser force RGBA8. Pre-encoded `Format::etc2`/`etc2srgb` textures still upload natively.

To keep transcoding off the render thread, call `raysynapse::gpu::prepareTexture(texture, support)` or `raysynapse::gpu::prepareSceneTextures(scene, support)` (`raysynapse/device/transcode.hpp`) inside your worker decoder with `pipeline.compressionSupport()`, as [District](../examples/district/main.cpp) does in `assets::Stream`.

Every new Pipeline transcodes the scene's UASTC textures again. If your game makes a new one for another quality level, prepare the scene once before the first. `gpu::compressionSupport` gives the answer without a Pipeline:

```cpp
gpu::prepareSceneTextures(scene, gpu::compressionSupport(config)); // Once for each scene.
pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
```

Check the [cost of a quality change](progress.md#change-the-quality-level-without-a-pause). `Device::textureStats()` and `Pipeline::textureStats()` report formats, fallback and [byte counts](memory.md#check-a-scene-upload). `Stage` counts uncompressed bytes against `Budget::textureBytes` until `stage.setTextureSupport(pipeline.compressionSupport())` or `stage.sync(pipeline)`.

### Browser builds

Without `-pthread` the stream is cooperative and needs no extra link flags. Files in the Wasm filesystem load in `chunkBytes` steps. For network content fetch the bytes in the host and submit them.

```cpp
#include <emscripten.h>

void onFetched(void* user, void* data, int size) {
    auto& loads = *static_cast<assets::Stream<raysynapse::render::Scene>*>(user);
    const auto* begin = static_cast<const std::byte*>(data);
    // Emscripten frees the fetch buffer after this call, so the stream keeps its own copy.
    loads.submit(assets::Source::memory(std::vector<std::byte>(begin, begin + size)), assets::sceneDecoder());
}
void onFetchFailed(void*) {
    // Keep the running scene and offer a retry.
}

emscripten_async_wget_data("levels/next.pack", &loads, onFetched, onFetchFailed);
```

With `-pthread` on the whole application each stream starts one worker. Set `-sPTHREAD_POOL_SIZE` to at least the number of live streams so the thread starts without waiting on the main thread.

### Test it

```sh
cmake -S raysynapse -B out/standalone-assets -G Ninja -DRAYSYNAPSE_BUILD_ASSETS=ON -DRAYSYNAPSE_BUILD_ANIMATION=ON -DBUILD_TESTING=ON
cmake --build out/standalone-assets
ctest --test-dir out/standalone-assets -R "raysynapse-(stream|rig-byte)-tests" --output-on-failure
```

## Cost

- **Two scenes at once.** Budget the old and new content until the replacement finishes.
- **Reading.** Deferral saves CPU memory between uploads. Each upload needs temporary pixels and the same graphics memory. Preparing UASTC images early keeps the resolved bytes in the scene.
- **Cooperative loads.** The decode is one step on your thread, so a large pack makes one long frame. Cooperative file loads also hold the whole file until decode finishes. The worker streams files without that copy.
- **Transcoding.** It allocates a temporary buffer per mip. Direct3D 12 prepares UASTC images on up to 16 threads with a [read-ahead budget](engineering/how-it-works.md#loading). Edits and browser uploads transcode on the caller's thread and can stall a frame.

## Limits

Keep drawing a loading state until the new scene is ready.

- **One job at a time.** Each stream holds one running and one queued job. Use one stream per independent load.
- **Fixed textures only.** Stage reads deferred images into memory on admission. Use owned bytes for edits. Memory input, browser builds and loads with `pages` keep owned bytes at every threshold.
- **Cancellation waits for a safe point.** It takes effect at the next read of up to 8 MiB or the next `CancelScope::check()`. Validation passes after a read and host code without checks run to completion. Destroying a stream cancels its work and waits for that point.
- **The decode is copied.** It must be copyable, and views it captures must outlive the job.
- **One calling thread.** Call stream methods from one thread. Bytes in a `Source` must not change while it is queued.
- **Browser builds are single-threaded by default.** Without `-pthread`, `assets::Stream` runs on the main thread, so browser District still transcodes there.
- **ETC2-only devices get RGBA8.** UASTC to ETC2 misses the quality bar on mipmaps, so those adapters upload uncompressed RGBA8. `TextureStats::fallbackReason` reports `"ETC2 RGBA8 falls below quality bar on mipmaps; using uncompressed RGBA8"`.
- **Path overloads, pack formats and limits are unchanged.** `SCENE002` / `SKIN0002` (v2) and `SCENE001` / `SKIN0001` (v1) packs load. Packs written before compressed textures (`Format` 0 to 4) load identically.
- **Direct3D 12 sharing scope.** Sharing covers owned 2D textures. It skips 1×1 placeholders, volumes, deferred sources and streamed images. Editing one slot gives it a separate resource.

## When it fails

- **`The scene pack ... was changed, moved or deleted`.** Restore the original file or reload the scene before creating the next pipeline. A failed `materialize()` keeps the source for retry.
- **A pack is rejected.** Loads throw `std::runtime_error`, for example `Truncated asset pack` or `Trailing data in asset pack`. Your scene is untouched. Correct the bytes and call again.
- **A pack is too new.** Newer format versions (`v3+`), unknown `requiredFeatures` bits or unknown required extension chunks throw a message naming the file (`ReadOptions::sourceName` or the loaded path), its version, the reader's supported versions (`v1..v2`) and the rebuild command. See [Compiled asset format stability](releases.md#compiled-asset-format-stability-0x).
- **An unknown texture format.** Pack reading rejects it with a message naming `unknown(N)`.
- **A background load fails.** `poll()` reports `LoadStatus::failed` and `error()` holds the message. A missing file reports `Cannot read asset source` with its path. An oversized input reports `Asset source exceeds the stream byte limit`, so raise `StreamOptions::maxBytes` if the pack is trusted. Call `take()` to clear the status and submit again.
- **A call throws `std::invalid_argument`.** An empty path, a null buffer, no sources, or a zero byte limit or chunk size. The stream is unchanged.
- **A UASTC texture will not upload.** In a build with `RAYSYNAPSE_BASIS_TRANSCODER=OFF` it throws `std::invalid_argument` naming the format and option. Turn the option on.
- **No worker started.** If `threaded()` is false and `fallback()` is not empty, loads still complete in `poll()`.
- **A reader was cancelled.** After `Cancelled`, discard a partly parsed reader and open a new one.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#loading)
